#include "tests/mcp_live_sheet_test.h"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QSaveFile>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>

#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_domains.h"
#include "automation_live_history.h"
#include "menubarcommandids.h"
#include "nativeuiintegrationtest.h"
#include "tapp.h"
#include "tdoubleparam.h"
#include "tfilepath.h"
#include "tests/mcp_live_sheet_fixture.h"
#include "toonz/preferences.h"
#include "toonz/stageobjectutil.h"
#include "toonz/toonzscene.h"
#include "toonz/tobjecthandle.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectcmd.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonzqt/menubarcommand.h"
#include "tundo.h"
#include "xshcellviewer.h"
#include "xsheetviewer.h"

// Slice S5 of the W4 live sheet contract: the proofs of R-O7 for the seven
// live stage object tools, and probe P-LS9 (each command once with undo and
// redo inside one block: entries, signals, digests). The objects fixture adds
// to the sheet fixture "Child peg" (pegbar 1) under "Sheet peg" (pegbar 0,
// rotated 30 degrees by its default value) and "Other peg" (pegbar 2) under
// the table. The retry, modal and shutdown cells are the SDK journey's
// (tools/mcp/fixtures/live-objects.mjs). Probe results go to
// mcp-live/objects-probes.json.
//
// live.object.delete waits on the core helper for R-X5 (core commit
// 853ccae19): its final behaviour is written below and skipped with that
// reason until GZ_LIVE_CORE_CONTEXT_HELPERS is 1 here and in
// automation_live_objects.cpp; what runs before then is its refusal before
// any change.
#define GZ_LIVE_CORE_CONTEXT_HELPERS 0

namespace {

using GroundzeroAutomation::Error;
using LiveSheetTest::require;
namespace Live = GroundzeroAutomation::Live;

constexpr bool CoreHelperLanded = GZ_LIVE_CORE_CONTEXT_HELPERS;
const char* const WaitingOnCore =
    "waiting on the core helper for R-X5 "
    "(current_object_fallback_unavailable)";

QJsonObject probes;
QJsonArray skipped;

TStageObjectTree* tree() {
  return LiveSheetTest::rootSheet()->getStageObjectTree();
}

TStageObject* peg(int index) {
  return tree()->getStageObject(TStageObjectId::PegbarId(index), false);
}

TXsheetHandle* xsheet() { return TApp::instance()->getCurrentXsheet(); }

void buildObjectsScene() {
  LiveSheetTest::buildSheetScene();
  // The editor creates the columns' stage objects on its first redraw after
  // a change; made here, a live edit's undo can be compared by saved digest.
  for (int column = 0; column < LiveSheetTest::rootSheet()->getColumnCount();
       ++column)
    tree()->getStageObject(TStageObjectId::ColumnId(column), true);
  peg(0)->getParam(TStageObject::T_Angle)->setDefaultValue(30);
  TStageObject* child =
      tree()->getStageObject(TStageObjectId::PegbarId(1), true);
  child->setName("Child peg");
  child->setParent(TStageObjectId::PegbarId(0));
  child->getParam(TStageObject::T_X)->setDefaultValue(1);
  child->getParam(TStageObject::T_Y)->setDefaultValue(0.5);
  tree()
      ->getStageObject(TStageObjectId::PegbarId(2), true)
      ->setName("Other peg");
  TUndoManager::manager()->reset();
  TApp::instance()->getCurrentScene()->setDirtyFlag(false);
}

void fresh() {
  QString error;
  require(resetNativeUiIntegrationScene(&error), error.toUtf8().constData());
  buildObjectsScene();
}

// Live object handles of the current epoch by name.
QMap<QString, QString> handles(LiveSheetTest::Session& session) {
  QMap<QString, QString> result;
  for (const QJsonValue& object :
       session.inspect().value("stage_objects").toArray())
    result.insert(object["name"].toString(), object["object_id"].toString());
  for (const char* name : {"Sheet peg", "Child peg", "Other peg"})
    require(result.contains(name), "An objects fixture handle is missing");
  return result;
}

QJsonObject ref(const QString& name) { return {{"$object", name}}; }

QJsonObject pegHole(const char* letter) {
  return {{"kind", "peg_hole"}, {"letter", letter}};
}

// One case: the live input with live handles, the detached input with oracle
// references, and the editor's own command as one history entry (null when
// the editor has none: D-LS-9).
struct Case final {
  QString name;
  QString tool;
  QJsonObject live;
  QJsonObject detached;
  std::function<void()> editor;
  bool waitsOnCore = false;
  // When set, the live and editor routes are compared by this text instead
  // of the saved digest, and the editor route is not an oracle route: a
  // native counter that no undo rewinds (the tree's next group id) gives the
  // editor's route, run after the live one, the next number.
  std::function<QString()> sameAs;
};

// Group stacks of the grouped pegbars with each id relative to the first.
QString groupStacks() {
  QStringList text;
  const int first = peg(0)->getGroupIdStack().value(0);
  for (TStageObject* object : {peg(0), peg(2)}) {
    for (int id : object->getGroupIdStack())
      text.append(QString::number(id - first));
    for (const std::wstring& name : object->getGroupNameStack())
      text.append(QString::fromStdWString(name));
  }
  return text.join(' ');
}

// Runs `route` as one history entry, as one gesture of the person would.
std::function<void()> oneStep(std::function<void()> route) {
  return [route]() {
    TUndoManager::manager()->beginBlock();
    route();
    TUndoManager::manager()->endBlock();
  };
}

QJsonObject withObjects(
    QJsonObject input, const std::vector<std::pair<QString, QJsonValue>>& add) {
  for (const auto& entry : add) input.insert(entry.first, entry.second);
  return input;
}

std::vector<Case> structureCases(const QMap<QString, QString>& live) {
  const QJsonObject parent{{"placement_policy", "preserve_local"}};
  return {
      {"objects-create", "object.create",
       QJsonObject{{"name", "New peg"}, {"kind", "pegbar"}},
       QJsonObject{{"name", "New peg"}, {"kind", "pegbar"}}, oneStep([]() {
         TStageObjectCmd::addNewPegbar(
             xsheet(), TApp::instance()->getCurrentObject(), QPointF());
         TStageObjectCmd::rename(TStageObjectId::PegbarId(3), "New peg",
                                 xsheet());
       })},
      {"objects-rename", "object.rename",
       QJsonObject{{"object_id", live["Sheet peg"]}, {"name", "Renamed peg"}},
       QJsonObject{{"object_id", ref("Sheet peg")}, {"name", "Renamed peg"}},
       []() {
         TStageObjectCmd::rename(TStageObjectId::PegbarId(0), "Renamed peg",
                                 xsheet());
       }},
      {"objects-parent", "object.parent",
       withObjects(parent, {{"object_id", live["Child peg"]},
                            {"parent_id", live["Other peg"]}}),
       withObjects(parent, {{"object_id", ref("Child peg")},
                            {"parent_id", ref("Other peg")}}),
       []() {
         TStageObjectCmd::setParent(TStageObjectId::PegbarId(1),
                                    TStageObjectId::PegbarId(2), "B", xsheet(),
                                    true);
       }},
      {"objects-delete", "object.delete",
       QJsonObject{{"object_id", live["Sheet peg"]},
                   {"children_policy", "reattach_to_parent"},
                   {"report_frames", QJsonArray{0}}},
       QJsonObject{{"object_id", ref("Sheet peg")},
                   {"children_policy", "reattach_to_parent"},
                   {"report_frames", QJsonArray{0}}},
       []() {
         TStageObjectCmd::deleteSelection(
             {TStageObjectId::PegbarId(0)}, {}, {}, xsheet(),
             TApp::instance()->getCurrentObject(),
             TApp::instance()->getCurrentFx(), true);
       },
       !CoreHelperLanded}};
}

std::vector<Case> rigCases(const QMap<QString, QString>& live) {
  const QJsonObject world{
      {"placement_policy", "preserve_world"},
      {"world_policy", QJsonObject{{"kind", "exact_or_reject"}}}};
  const auto pivot = [](const QJsonValue& object, const QJsonObject& policy) {
    return QJsonObject{{"object_id", object},
                       {"unit", "inch"},
                       {"center", QJsonObject{{"x", 0.5}, {"y", -0.25}}},
                       {"policy", policy},
                       {"coordinate_policy", "native_roundtrip"},
                       {"max_coordinate_error_inch", 0.001},
                       {"report_frames", QJsonArray{3}}};
  };
  const QJsonObject atFrame{{"kind", "preserve_world_at_frame"}, {"frame", 3}};
  const QJsonObject keep{{"kind", "keep_offset"}};
  const auto handlesInput = [](const QJsonValue& object) {
    return QJsonObject{{"object_id", object},
                       {"placement_policy", "native_no_compensation"},
                       {"report_frames", QJsonArray{0}},
                       {"handle", pegHole("C")},
                       {"parent_handle", pegHole("A")}};
  };
  const auto group = [](const QJsonValue& a, const QJsonValue& b) {
    return QJsonObject{{"object_ids", QJsonArray{a, b}}, {"name", "Rig"}};
  };
  return {
      {"objects-parent-world", "object.parent",
       withObjects(world, {{"object_id", live["Child peg"]},
                           {"parent_id", live["Other peg"]}}),
       withObjects(world, {{"object_id", ref("Child peg")},
                           {"parent_id", ref("Other peg")}}),
       nullptr},
      {"objects-group", "object.group",
       group(live["Sheet peg"], live["Other peg"]),
       group(ref("Sheet peg"), ref("Other peg")), oneStep([]() {
         TStageObjectCmd::group(
             {TStageObjectId::PegbarId(0), TStageObjectId::PegbarId(2)},
             xsheet());
         TStageObjectCmd::renameGroup({peg(0), peg(2)}, L"Rig", false,
                                      xsheet());
       }),
       false, groupStacks},
      {"objects-pivot", "object.pivot.set", pivot(live["Child peg"], atFrame),
       pivot(ref("Child peg"), atFrame),
       []() {
         // The edit tool's center move (edittool.cpp).
         const TStageObjectId id = TStageObjectId::PegbarId(1);
         const TPointD before    = peg(1)->getCenter(3);
         const TPointD after(0.5, -0.25);
         LiveSheetTest::rootSheet()->setCenter(id, 3, after);
         auto* undo = new UndoStageObjectCenterMove(id, 3, before, after);
         undo->setObjectHandle(TApp::instance()->getCurrentObject());
         undo->setXsheetHandle(xsheet());
         TUndoManager::manager()->add(undo);
       }},
      {"objects-pivot-keep", "object.pivot.set", pivot(live["Sheet peg"], keep),
       pivot(ref("Sheet peg"), keep), nullptr},
      {"objects-handles", "object.handles.set", handlesInput(live["Child peg"]),
       handlesInput(ref("Child peg")), oneStep([]() {
         TStageObjectCmd::setHandle(TStageObjectId::PegbarId(1), "C", xsheet());
         TStageObjectCmd::setParentHandle({TStageObjectId::PegbarId(1)}, "A",
                                          xsheet());
       })}};
}

std::vector<Case> cases(LiveSheetTest::Session& session) {
  const QMap<QString, QString> live = handles(session);
  std::vector<Case> result          = structureCases(live);
  for (Case& entry : rigCases(live)) result.push_back(std::move(entry));
  return result;
}

int caseCount() {
  LiveSheetTest::Session session;
  return static_cast<int>(cases(session).size());
}

int caseIndex(const QString& name) {
  LiveSheetTest::Session session;
  const std::vector<Case> all = cases(session);
  for (std::size_t index = 0; index < all.size(); ++index)
    if (all[index].name == name) return static_cast<int>(index);
  throw std::runtime_error("An objects case name is unknown");
}

// A session and the case `index` with that session's handles.
struct Fixture final {
  LiveSheetTest::Session session;
  Case edit;
  explicit Fixture(int index) : edit(cases(session).at(index)) {}
};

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

// What one route did, for probe P-LS9.
// The scenes after the undo and the redo are kept beside the oracle case
// (scenes/<route>-undone.tnz, <route>-redone.tnz) for a failure's diagnosis.
void keepScene(const QString& name, const QString& file) {
  LiveSheetTest::scene()->saveCopy(TFilePath(
      QDir::current()
          .filePath("mcp-live/sheet-oracle/" + name + "/scenes/" + file)
          .toStdWString()));
}

QJsonObject undoProbe(const QString& name, const QString& route,
                      const QString& before, const QString& after,
                      XsheetSignals& signals_) {
  TUndoManager::manager()->undo();
  const bool undoExact  = LiveSheetTest::savedDigest() == before;
  const int undoSignals = signals_.take();
  keepScene(name, route + "-undone.tnz");
  TUndoManager::manager()->redo();
  const bool redoExact = LiveSheetTest::savedDigest() == after;
  keepScene(name, route + "-redone.tnz");
  const int redoSignals = signals_.take();
  return {{"undo_exact", undoExact},
          {"redo_exact", redoExact},
          {"undo_xsheet_changed", undoSignals},
          {"redo_xsheet_changed", redoSignals}};
}

// one_entry, notifications_once, same_edit_three_ways and the exact undo:
// the live edit is one owned entry that notifies once; native undo and redo
// restore the saved scene exactly; the editor's command, where it has one,
// saves the same scene; the detached comparison runs in
// ci-scripts/mcp_live_sheet_oracle.py.
void oneEntryAndThreeWays(int index) {
  Fixture fixture(index);
  const Case& edit = fixture.edit;
  LiveSheetTest::OracleCase oracle(edit.name);
  oracle.saveBefore();
  const QString before            = LiveSheetTest::savedDigest();
  const LiveSheetTest::History at = LiveSheetTest::history();
  XsheetSignals signals_;
  const QJsonObject result =
      fixture.session.write("live." + edit.tool, edit.live);
  const QJsonObject history = result.value("history").toObject();
  require(result.value("changed").toBool() &&
              history.value("entries_added").toInt() == 1 &&
              !history.value("entry_id").isNull() &&
              LiveSheetTest::history().count == at.count + 1,
          "A live object edit was not exactly one owned history entry");
  require(signals_.take() == 1, "A live object edit did not notify once");
  const QString after    = LiveSheetTest::savedDigest();
  const QString liveText = edit.sameAs ? edit.sameAs() : after;
  require(after != before, "A live object edit changed nothing");
  oracle.saveRoute("live");
  const QJsonObject live =
      undoProbe(edit.name, "live", before, after, signals_);
  const std::string seen =
      (edit.name + ": " + QJsonDocument(live).toJson(QJsonDocument::Compact))
          .toStdString();
  require(
      live["undo_exact"].toBool() && live["redo_exact"].toBool() &&
          live["undo_xsheet_changed"].toInt() >= 1 &&
          live["redo_xsheet_changed"].toInt() >= 1,
      ("Undo or redo of a live object edit was not exact or silent: " + seen)
          .c_str());
  TUndoManager::manager()->undo();
  QJsonObject record{{"live", live}};
  if (edit.editor) {
    // The live entry is undone; the editor's command replaces its redo.
    edit.editor();
    require(LiveSheetTest::history().count == at.count + 1,
            "The editor's command was not one history entry");
    const QString editor = LiveSheetTest::savedDigest();
    if (!edit.sameAs) oracle.saveRoute("editor");
    const QString editorText = edit.sameAs ? edit.sameAs() : editor;
    signals_.take();
    const QJsonObject native =
        undoProbe(edit.name, "editor", before, editor, signals_);
    record["editor"] = native;
    require(editorText == liveText,
            "The editor's command and the live tool saved different scenes");
    // Shape (b) reuses the editor's undo classes, so they notify alike.
    require(live["undo_xsheet_changed"] == native["undo_xsheet_changed"] ||
                edit.tool == "object.create" || edit.tool == "object.pivot.set",
            "A live object undo notified unlike the editor's own");
  }
  probes[edit.name] = record;
  oracle.finish(edit.tool, edit.detached);
}

// agent_undo_owned_only: the agent undoes its own head step and is refused
// once the person's step is on top.
void agentUndoOwnedOnly(int index) {
  Fixture fixture(index);
  LiveSheetTest::Session& session = fixture.session;
  const QString before            = LiveSheetTest::savedDigest();
  const QJsonObject result =
      session.write("live." + fixture.edit.tool, fixture.edit.live);
  const QString entry = result["history"]["entry_id"].toString();
  const auto step     = [&](bool redo) {
    return Live::historyStep(
        session.state(),
        {{"instance_id", session.params({}).value("instance_id")},
         {"scene_epoch", session.epoch()},
         {"operation_id", LiveSheetTest::operation(900 + int(redo))},
         {"entry_id", entry},
         {"history_token",
          Live::historyStatus(session.state()).value("token")}},
        redo);
  };
  step(false);
  require(LiveSheetTest::savedDigest() == before,
          "Agent undo of a live object edit was not exact");
  step(true);
  TStageObjectCmd::rename(TStageObjectId::PegbarId(2), "Person peg", xsheet());
  QString refusal;
  try {
    step(false);
  } catch (const Error& error) {
    refusal = error.code;
  }
  require(refusal == "history_not_owned",
          "Agent undo over the person's step was not history_not_owned");
  TUndoManager::manager()->undo();
  TUndoManager::manager()->undo();
  require(LiveSheetTest::savedDigest() == before,
          "The person's undo did not restore the objects fixture");
}

// stale_rejected: a person's change since the read makes the edit stale and
// changes nothing.
void staleRejected(int index) {
  Fixture fixture(index);
  const QJsonObject params = fixture.session.params(fixture.edit.live);
  peg(2)->setName("Person peg");
  require(fixture.session.refused("live." + fixture.edit.tool, params) ==
              "stale_target",
          "A live object edit after the person's change was not stale");
  peg(2)->setName("Other peg");
}

void runCase(int index) {
  bool waits = false;
  QString name;
  {
    LiveSheetTest::Session session;
    const Case edit = cases(session).at(index);
    waits           = edit.waitsOnCore;
    name            = edit.name;
  }
  if (waits) {
    skipped.append(QJsonObject{{"case", name}, {"reason", WaitingOnCore}});
    std::cout << "mcp-live-objects: SKIP " << name.toStdString() << ": "
              << WaitingOnCore << std::endl;
    return;
  }
  fresh();
  oneEntryAndThreeWays(index);
  fresh();
  agentUndoOwnedOnly(index);
  staleRejected(index);
}

}  // namespace

namespace {

// The interim refusal of live.object.delete: unsupported_target with its
// reason, before any change, after the detached checks.
void deleteRefusedUntilCoreHelper() {
  if (CoreHelperLanded) return;
  LiveSheetTest::Session session;
  const QMap<QString, QString> live = handles(session);
  const QJsonObject params =
      session.params({{"object_id", live["Sheet peg"]},
                      {"children_policy", "reattach_to_parent"},
                      {"report_frames", QJsonArray{0}}});
  require(session.refused("live.object.delete", params) == "unsupported_target",
          "live.object.delete was not refused before the core helper");
  const QJsonObject refusing =
      session.params({{"object_id", live["Sheet peg"]},
                      {"children_policy", "refuse"},
                      {"report_frames", QJsonArray{0}}});
  require(session.refused("live.object.delete", refusing) == "has_dependents",
          "live.object.delete skipped the detached dependents check");
}

// Final behaviour of live.object.delete, skipped until the core helper: a
// grouped pegbar's undo restores its group stack, and deleting the person's
// current object resets it to the table and reports context_reset (R-X5).
void deleteFinalBehaviour() {
  if (!CoreHelperLanded) {
    for (const char* name : {"objects-delete-groups", "objects-delete-current"})
      skipped.append(QJsonObject{{"case", name}, {"reason", WaitingOnCore}});
    return;
  }
  LiveSheetTest::Session session;
  const QMap<QString, QString> live = handles(session);
  TStageObjectCmd::group(
      {TStageObjectId::PegbarId(0), TStageObjectId::PegbarId(2)}, xsheet());
  TUndoManager::manager()->reset();
  const QString before = LiveSheetTest::savedDigest();
  TApp::instance()->getCurrentObject()->setObjectId(
      TStageObjectId::PegbarId(0));
  const QJsonObject result = session.write(
      "live.object.delete", {{"object_id", live["Sheet peg"]},
                             {"children_policy", "reattach_to_parent"},
                             {"report_frames", QJsonArray{0}}});
  require(result["context_reset"].toObject().contains("object_id") &&
              TApp::instance()->getCurrentObject()->getObjectId() ==
                  TStageObjectId::TableId,
          "Deleting the current pegbar did not apply the editor's fallback");
  TUndoManager::manager()->undo();
  require(LiveSheetTest::savedDigest() == before,
          "Undo of a live delete lost the pegbar's group stack");
}

// No change, no entry (R-U4): renaming to the same name, setting the same
// handles, the same parent and the same pivot add nothing.
void unchangedEditsAddNothing() {
  LiveSheetTest::Session session;
  const QMap<QString, QString> live = handles(session);
  const LiveSheetTest::History at   = LiveSheetTest::history();
  const QJsonObject pivot{{"object_id", live["Other peg"]},
                          {"unit", "inch"},
                          {"center", QJsonObject{{"x", 0}, {"y", 0}}},
                          {"policy", QJsonObject{{"kind", "keep_offset"}}},
                          {"coordinate_policy", "native_roundtrip"},
                          {"max_coordinate_error_inch", 0.001},
                          {"report_frames", QJsonArray{0}}};
  const std::vector<std::pair<QString, QJsonObject>> same{
      {"live.object.rename",
       {{"object_id", live["Other peg"]}, {"name", "Other peg"}}},
      {"live.object.parent",
       {{"object_id", live["Child peg"]},
        {"parent_id", live["Sheet peg"]},
        {"placement_policy", "preserve_world"}}},
      {"live.object.handles.set",
       {{"object_id", live["Child peg"]},
        {"placement_policy", "native_no_compensation"},
        {"report_frames", QJsonArray{0}},
        {"handle", pegHole("B")}}},
      {"live.object.pivot.set", pivot}};
  for (const auto& entry : same) {
    const QJsonObject result = session.write(entry.first, entry.second);
    require(!result.value("changed").toBool() &&
                !result.value("undo_entry_added").toBool() &&
                LiveSheetTest::history() == at,
            "A live object edit that changes nothing added a history entry");
  }
}

// busy: an open cell rename field refuses live.object.rename before any
// change (cell_editor_open); the S1 tests cover the other detectors.
void busyCellEditor() {
  LiveSheetTest::Session session;
  const QMap<QString, QString> live = handles(session);
  QAction* open = CommandManager::instance()->getAction(MI_OpenXshView, false);
  require(open, "The Xsheet window command is missing");
  open->trigger();
  XsheetViewer* viewer = nullptr;
  for (QWidget* widget : QApplication::allWidgets())
    if (auto* found = qobject_cast<XsheetViewer*>(widget))
      if (found->isVisible()) viewer = found;
  require(viewer, "No visible Xsheet viewer");
  auto* field = viewer->findChild<XsheetGUI::RenameCellField*>();
  require(field, "The viewer has no cell rename field");
  field->showInRowCol(0, 0);
  const QJsonObject params =
      session.params({{"object_id", live["Sheet peg"]}, {"name", "Busy peg"}});
  const QString refusal = session.refused("live.object.rename", params);
  field->hide();
  require(refusal == "gui_busy",
          "A live rename with the cell editor open was not gui_busy");
}

// preference_independent: the editor's keyframe type and animation step
// preferences, which the editor's own key commands read, do not change the
// keys a baked preserve_world reparent writes.
// Every channel of an object: default value and each key's frame, value,
// type and step. Saved digests differ between fixtures (level file names).
QString channels(TStageObject& object) {
  QStringList text;
  for (int channel = 0; channel < TStageObject::T_ChannelCount; ++channel) {
    const TDoubleParam& curve =
        *object.getParam(TStageObject::Channel(channel));
    text.append(QString::number(curve.getDefaultValue(), 'g', 17));
    for (int index = 0; index < curve.getKeyframeCount(); ++index) {
      const TDoubleKeyframe& key = curve.getKeyframe(index);
      text.append(QString("%1:%2:%3:%4")
                      .arg(key.m_frame)
                      .arg(key.m_value, 0, 'g', 17)
                      .arg(int(key.m_type))
                      .arg(key.m_step));
    }
  }
  return text.join(' ');
}

void preferenceIndependent() {
  Preferences* preferences = Preferences::instance();
  const int type           = preferences->getKeyframeType();
  const int step           = preferences->getAnimationStep();
  QStringList saved;
  for (const std::pair<int, int>& value :
       std::vector<std::pair<int, int>>{{type, step}, {(type + 1) % 4, 3}}) {
    fresh();
    preferences->setValue(keyframeType, value.first);
    preferences->setValue(animationStep, value.second);
    Fixture fixture(caseIndex("objects-parent-world"));
    // A bake writes new keys, the part the editor's own key commands take
    // from these preferences.
    QJsonObject input     = fixture.edit.live;
    input["world_policy"] = QJsonObject{{"kind", "bake"},
                                        {"start_frame", 0},
                                        {"end_frame", 4},
                                        {"new_key_interpolation", "linear"}};
    fixture.session.write("live." + fixture.edit.tool, input);
    saved.append(channels(*peg(1)));
  }
  preferences->setValue(keyframeType, type);
  preferences->setValue(animationStep, step);
  require(saved.at(0) == saved.at(1),
          "A live reparent depended on the keyframe preferences");
}

// scene_switch: an edit read in one scene epoch is refused after the scene
// is replaced; nothing changes in the new scene.
void sceneSwitch() {
  Fixture fixture(caseIndex("objects-rename"));
  const QJsonObject params = fixture.session.params(fixture.edit.live);
  fresh();
  require(fixture.session.refused("live." + fixture.edit.tool, params) ==
              "scene_changed",
          "A live object edit across a scene switch was not scene_changed");
}

void writeProbes() {
  probes["skipped"] = skipped;
  QSaveFile file(QDir::current().filePath("mcp-live/objects-probes.json"));
  const QByteArray bytes =
      QJsonDocument(probes).toJson(QJsonDocument::Indented);
  require(file.open(QIODevice::WriteOnly) &&
              file.write(bytes) == bytes.size() && file.commit(),
          "Cannot write the objects probe evidence");
}

}  // namespace

void runNativeLiveObjectsTests() {
  probes  = {};
  skipped = {};
  for (const char* tool :
       {"live.object.create", "live.object.rename", "live.object.parent",
        "live.object.delete", "live.object.group", "live.object.pivot.set",
        "live.object.handles.set"})
    require(Live::isDomainTool(tool),
            "A live object tool is missing from the catalog");
  fresh();
  const int count = caseCount();
  for (int index = 0; index < count; ++index) runCase(index);
  fresh();
  deleteRefusedUntilCoreHelper();
  deleteFinalBehaviour();
  unchangedEditsAddNothing();
  busyCellEditor();
  preferenceIndependent();
  sceneSwitch();
  writeProbes();
  std::cout << "mcp-live-objects-native: PASS (" << skipped.size()
            << " skipped: " << WaitingOnCore << ")" << std::endl;
}

namespace {

TStageObject* journeyPeg() {
  for (int index = 0; index < tree()->getStageObjectCount(); ++index) {
    TStageObject* object = tree()->getStageObject(index);
    if (object->getName() == "Journey peg") return object;
  }
  throw std::runtime_error("The objects journey peg is missing");
}

// The pegbar the SDK journey edits, "Journey peg" under the table; the
// journey creates the second one it needs.
void journeyFixture() {
  int index = 0;
  while (peg(index)) ++index;
  tree()
      ->getStageObject(TStageObjectId::PegbarId(index), true)
      ->setName("Journey peg");
  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
}

void journeyPersonEdit() {
  journeyPeg()->getParam(TStageObject::T_X)->setDefaultValue(2);
}

}  // namespace

LivePhases liveObjectsPhases() {
  return {{"objects-fixture", journeyFixture},
          {"objects-person-edit", journeyPersonEdit}};
}
