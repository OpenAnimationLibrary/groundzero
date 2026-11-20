#include "tests/mcp_live_sheet_test.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_history.h"
#include "automation_live_sheet.h"
#include "automation_live_sheet_undo.h"
#include "tapp.h"
#include "tdoubleparam.h"
#include "tests/mcp_live_sheet_fixture.h"
#include "toonz/toonzscene.h"
#include "toonz/tfxhandle.h"
#include "toonz/tobjecthandle.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobjectcmd.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshsimplelevel.h"
#include "tundo.h"

// The shared undo classes of S1: each edit is one owned history entry, its
// undo and redo restore the exact saved scene and send the edit's signals
// once each; then probe P-LS12, the commit cost at the contract's limits.

namespace {

using LiveSheetTest::require;
namespace Live = GroundzeroAutomation::Live;

TStageObjectTree* tree() {
  return LiveSheetTest::rootSheet()->getStageObjectTree();
}

TStageObject* peg() {
  return tree()->getStageObject(TStageObjectId::PegbarId(0), false);
}

// Counts TXsheetHandle::xsheetChanged while it lives.
class XsheetSignals final {
public:
  XsheetSignals() {
    m_connection = QObject::connect(TApp::instance()->getCurrentXsheet(),
                                    &TXsheetHandle::xsheetChanged,
                                    [this]() { ++m_count; });
  }
  ~XsheetSignals() { QObject::disconnect(m_connection); }
  int take() { return std::exchange(m_count, 0); }

private:
  QMetaObject::Connection m_connection;
  int m_count = 0;
};

// Commits `edit` as one owned entry, then requires native undo and redo to
// restore the exact saved scenes and send one xsheetChanged each.
void exactRoundTrip(
    const char* name,
    const std::function<std::unique_ptr<Live::LiveUndo>()>& edit,
    const std::function<void(bool undone)>& check) {
  std::cerr << "mcp-live-sheet: undo round trip " << name << std::endl;
  LiveSheetTest::Session session;
  session.epoch();
  const QString before            = LiveSheetTest::savedDigest();
  LiveSheetTest::keepScene(QString("undo-%1-before").arg(name));
  const LiveSheetTest::History at = LiveSheetTest::history();
  const QJsonObject history       = Live::commitUndo(
      session.state(), {"sheet", LiveSheetTest::operation(1), "Sheet test"},
      edit);
  require(history.value("entries_added").toInt() == 1 &&
              LiveSheetTest::history().count == at.count + 1,
          "A sheet undo was not exactly one history entry");
  require(!history.value("entry_id").isNull(),
          "The sheet undo entry is not owned");
  const QString after = LiveSheetTest::savedDigest();
  require(after != before, "The sheet edit changed nothing");
  XsheetSignals signals_;
  TUndoManager::manager()->undo();
  require(signals_.take() == 1, "Undo did not notify the xsheet once");
  LiveSheetTest::keepScene(QString("undo-%1-undone").arg(name));
  require(LiveSheetTest::savedDigest() == before,
          "Undo did not restore the exact saved scene");
  check(true);
  TUndoManager::manager()->redo();
  require(signals_.take() == 1, "Redo did not notify the xsheet once");
  require(LiveSheetTest::savedDigest() == after,
          "Redo did not restore the exact saved scene");
  check(false);
}

const unsigned sheetSignals = Live::XsheetChanged | Live::SceneDirty;

void curveImages() {
  TDoubleParam* curve = peg()->getParam(TStageObject::T_X);
  curve->setValue(0, 1);
  exactRoundTrip(
      "curve",
      [curve]() {
        auto undo = std::make_unique<Live::LiveCurveUndo>(
            "sheet", "Sheet curve", LiveSheetTest::scene(),
            LiveSheetTest::rootSheet(), sheetSignals);
        undo->addCurve(curve);
        curve->clearKeyframes();
        for (int frame : {0, 4, 12}) {
          TDoubleKeyframe key(frame, frame * 2);
          key.m_type       = TDoubleKeyframe::SpeedInOut;
          key.m_isKeyframe = true;
          key.m_step       = 3;
          key.m_speedOut   = TPointD(1, 1);
          key.m_speedIn    = TPointD(-1, -1);
          curve->setKeyframe(key);
        }
        curve->setDefaultValue(5);
        curve->enableCycle(true);
        undo->captureAfter();
        require(undo->changed(), "The curve image did not change");
        return undo;
      },
      [curve](bool undone) {
        require(curve->isCycleEnabled() != undone &&
                    curve->getKeyframeCount() == (undone ? 1 : 3),
                "The curve image was not restored");
      });
}

void insertedObject() {
  const TStageObjectId id = TStageObjectId::PegbarId(1);
  exactRoundTrip(
      "insert",
      [id]() {
        TStageObject* created = tree()->getStageObject(id, true);
        created->setName("Inserted peg");
        created->setParent(peg()->getId());
        created->setParentHandle("B");
        return std::make_unique<Live::LiveStageObjectInsertUndo>(
            "sheet", "Sheet insert", LiveSheetTest::scene(),
            LiveSheetTest::rootSheet(), Live::XsheetChanged, created);
      },
      [id](bool undone) {
        TStageObject* object = tree()->getStageObject(id, false);
        require(undone ? !object
                       : object && object->getParent() == peg()->getId() &&
                             object->getParentHandle() == "B",
                "The inserted object was not removed or restored exactly");
      });
}

void groupStacks() {
  TStageObject* camera =
      tree()->getStageObject(TStageObjectId::CameraId(1), false);
  exactRoundTrip(
      "groups",
      [camera]() {
        auto undo = std::make_unique<Live::LiveGroupStackUndo>(
            "sheet", "Sheet group", LiveSheetTest::scene(),
            LiveSheetTest::rootSheet(), sheetSignals);
        undo->addObject(peg()->getId());
        undo->addObject(camera->getId());
        for (TStageObject* object : {peg(), camera}) {
          object->setGroupId(5);
          object->setGroupName(L"Group 5");
        }
        peg()->setGroupId(6);
        peg()->setGroupName(L"Group 6");
        peg()->editGroup();
        undo->captureAfter();
        require(undo->changed(), "The group stacks did not change");
        return undo;
      },
      [camera](bool undone) {
        require(undone ? !peg()->isGrouped() && !camera->isGrouped()
                       : peg()->getGroupIdStack().size() == 2 &&
                             peg()->getEditingGroupId() == 6 &&
                             camera->getGroupId() == 5,
                "The group stacks were not restored exactly");
      });
}

// The pegbar's state the editor's delete undo does not restore.
struct NodeState final {
  QStack<int> groups;
  int editing;
  bool opened, locked;
  TPointD position;
  bool operator==(const NodeState& other) const {
    return groups == other.groups && editing == other.editing &&
           opened == other.opened && locked == other.locked &&
           position == other.position;
  }
};

NodeState nodeState(TStageObject* object) {
  return {object->getGroupIdStack(), object->getEditingGroupId(),
          object->isOpened(), object->isLocked(), object->getDagNodePos()};
}

// The editor's delete undo recreates the object from its parameters; a
// LiveGroupStackUndo added before the delete in the same block restores the
// groups, open group, node state, position and lock on the recreated object.
void deletedObjectKeepsItsState() {
  const TStageObjectId id = peg()->getId();
  peg()->removeFromAllGroup();
  peg()->setGroupId(5);
  peg()->setGroupName(L"Group 5");
  peg()->setGroupId(6);
  peg()->setGroupName(L"Group 6");
  peg()->editGroup();
  peg()->setIsOpened(false);
  peg()->setDagNodePos(TPointD(120, -40));
  peg()->lock(true);
  TUndoManager::manager()->reset();
  const NodeState state = nodeState(peg());
  const QString before  = LiveSheetTest::savedDigest();
  LiveSheetTest::Session session;
  session.epoch();
  auto* app                 = TApp::instance();
  const QJsonObject history = Live::commitBlock(
      session.state(), {"sheet", LiveSheetTest::operation(2), "Sheet delete"},
      [&]() {
        auto* groups = new Live::LiveGroupStackUndo(
            "sheet", "Sheet delete groups", LiveSheetTest::scene(),
            LiveSheetTest::rootSheet(), Live::XsheetChanged);
        groups->addObject(id);
        TUndoManager::manager()->add(groups);
        TStageObjectCmd::deleteSelection({id}, {}, {}, app->getCurrentXsheet(),
                                         app->getCurrentObject(),
                                         app->getCurrentFx(), true);
        groups->captureAfter();
      });
  require(history.value("entries_added").toInt() == 1 &&
              !tree()->getStageObject(id, false),
          "The live delete was not one entry removing the pegbar");
  const QString after = LiveSheetTest::savedDigest();
  TUndoManager::manager()->undo();
  TStageObject* restored = tree()->getStageObject(id, false);
  require(restored && nodeState(restored) == state,
          "Undo of a delete lost the pegbar's groups, node state or lock");
  require(LiveSheetTest::savedDigest() == before,
          "Undo of a delete did not restore the exact saved scene");
  TUndoManager::manager()->redo();
  require(!tree()->getStageObject(id, false) &&
              LiveSheetTest::savedDigest() == after,
          "Redo of a delete did not remove the pegbar again");
  TUndoManager::manager()->undo();
}

double milliseconds(const std::function<void()>& action) {
  QElapsedTimer timer;
  timer.start();
  action();
  return timer.nsecsElapsed() / 1e6;
}

}  // namespace

void runNativeLiveSheetUndoTests() {
  curveImages();
  insertedObject();
  groupStacks();
  deletedObjectKeepsItsState();
}

// P-LS12: GUI-thread cost of the shared parts of the largest admitted edits:
// the admission (three snapshots at the 4096-run limit), 16 columns of 4096
// rows written natively, a 64-column reorder and a 512-key curve image.
// Milliseconds an action took, or the refusal it ended with (a probe
// records what happens at the limits; it does not assert).
QJsonValue timed(const std::function<void()>& action) {
  try {
    return milliseconds(action);
  } catch (const GroundzeroAutomation::Error& error) {
    return error.code + ": " + error.message;
  }
}

// The outcome of one inspection: "admitted" or the refusal.
QString inspection(LiveSheetTest::Session& session) {
  try {
    session.inspect();
  } catch (const GroundzeroAutomation::Error& error) {
    return error.code + ": " + error.message;
  }
  return "admitted";
}

void runNativeLiveSheetTimingProbe(QJsonObject& probes) {
  TXsheet* sheet = LiveSheetTest::rootSheet();
  auto* level    = sheet->getCell(0, 0).getSimpleLevel();
  std::vector<TXshCell> hold(4096, TXshCell(level, TFrameId(1)));
  QJsonObject measured;
  // Inspection cost by exposure runs (AM-LS-1 allowed 4096; the limit is
  // now 1024, so the larger counts record the refusal).
  for (int runs : {256, 512, 1000, 2048}) {
    for (int row = 0; row < runs; ++row)
      sheet->setCell(row, 2, TXshCell(level, TFrameId(1 + row % 2)));
    LiveSheetTest::Session session;
    measured[QString("inspect_%1_runs").arg(runs)] =
        timed([&]() { session.inspect(); });
    sheet->removeColumn(2);
  }
  measured["write_16x4096_cells"] = milliseconds([&]() {
    for (int column = 2; column < 18; ++column)
      sheet->setCells(0, column, 4096, hold.data());
  });
  for (int row = 0; row < 1000; ++row)
    sheet->setCell(row, 18, TXshCell(level, TFrameId(1 + row % 2)));
  {
    // The core reads 15 curves of every stage object into a 256-parameter
    // budget: record where the inspection stops.
    LiveSheetTest::Session session;
    measured["inspect_19_columns"] = inspection(session);
  }
  // Remove hold columns, keeping the 4000-run column last, until it reads.
  while (sheet->getColumnCount() > 3) {
    LiveSheetTest::Session session;
    if (inspection(session) == "admitted") break;
    sheet->removeColumn(sheet->getColumnCount() - 2);
  }
  measured["inspectable_columns"] = sheet->getColumnCount();
  {
    LiveSheetTest::Session session;
    measured["inspect_at_limit"] = timed([&]() { session.inspect(); });
    measured["admission_at_limit"] = timed([&]() {
      Live::admitSheetWrite(session.state(),
                            {"xsheet_drag", "cell_editor_open"},
                            session.params({}));
    });
  }
  for (int column = sheet->getColumnCount(); column < 64; ++column)
    sheet->setCell(0, column, TXshCell(level, TFrameId(1)));
  measured["move_64_columns"] = milliseconds([&]() {
    for (int column = 0; column < 64; ++column) sheet->moveColumn(0, 63);
  });
  TDoubleParam* curve = peg()->getParam(TStageObject::T_Y);
  Live::LiveCurveUndo image("sheet", "Probe", LiveSheetTest::scene(), sheet, 0);
  image.addCurve(curve);
  for (int frame = 0; frame < 512; ++frame) curve->setValue(frame, frame);
  image.captureAfter();
  measured["curve_image_512_keys"] = milliseconds([&]() {
    image.undo();
    image.redo();
  });
  measured["budget_ms"]    = 20;
  probes["commit_time_ms"] = measured;
}
