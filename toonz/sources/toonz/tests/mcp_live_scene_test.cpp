#include "tests/mcp_live_scene_test.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QString>
#include <QtGlobal>
#include <algorithm>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>

#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_limits.h"
#include "tapp.h"
#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tfx.h"
#include "tparamcontainer.h"
#include "tundo.h"
#include "toonz/fxdag.h"
#include "toonz/levelset.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

namespace {

using GroundzeroAutomation::Error;
namespace Live = GroundzeroAutomation::Live;

const QString instance = "00000000-0000-4000-8000-0000000000e1";

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

QString operation(int value) {
  return "00000000-0000-4000-8000-" +
         QString::number(value, 16).rightJustified(12, '0');
}

ToonzScene* scene() { return TApp::instance()->getCurrentScene()->getScene(); }

TXsheet* sheet() { return scene()->getTopXsheet(); }

TStageObjectTree* tree() { return sheet()->getStageObjectTree(); }

class Session final {
public:
  Session() : m_state(Live::createSceneState(instance)) {}

  QString epoch() {
    return Live::refreshScene(*m_state).value("scene_epoch").toString();
  }

  QJsonObject inspect() {
    return Live::inspectScene(*m_state, {{"scene_epoch", epoch()}});
  }

  // The refusal code of an inspection that must fail.
  QString refusedInspect() {
    try {
      inspect();
    } catch (const Error& error) {
      return error.code;
    }
    return "accepted";
  }

  QString digest() {
    epoch();
    return Live::documentDigest(*m_state);
  }

  QJsonObject editCameraX(const QJsonObject& target, double value) {
    return Live::editStage(
        *m_state,
        {{"instance_id", instance},
         {"scene_epoch", epoch()},
         {"operation_id", operation(++m_operations)},
         {"expected_fingerprint", target.value("expected_fingerprint")},
         {"object_id", target.value("object_id")},
         {"channel", "x"},
         {"unit", "inch"},
         {"frame", 10},
         {"value", value}});
  }

private:
  std::shared_ptr<Live::SceneState> m_state;
  int m_operations = 0;
};

TDoubleParam* cameraX() {
  return tree()
      ->getStageObject(tree()->getCurrentCameraId(), false)
      ->getParam(TStageObject::T_X);
}

void setLinearKey(TDoubleParam* curve, int frame, double value) {
  TDoubleKeyframe key(frame, value);
  key.m_type       = TDoubleKeyframe::Linear;
  key.m_isKeyframe = true;
  curve->setKeyframe(key);
}

TXshSimpleLevel* addLevel(int index) {
  auto* level =
      new TXshSimpleLevel(QString("Limit level %1").arg(index).toStdWString());
  level->setScene(scene());
  level->setType(OVL_XSHLEVEL);
  scene()->getLevelSet()->insertLevel(level);
  return level;
}

TFx* addBlur() {
  std::unique_ptr<TPersist> created(TPersist::create("STD_blurFx"));
  auto* effect = dynamic_cast<TFx*>(created.get());
  require(effect != nullptr, "The native Blur factory is unavailable");
  created.release();
  auto* graph = sheet()->getFxDag();
  graph->assignUniqueId(effect);
  effect->setNewIdentifier();
  graph->getInternalFxs()->addFx(effect);
  return effect;
}

int documentObjects() {
  int count = 0;
  for (int index = 0; index < tree()->getStageObjectCount(); ++index) {
    const auto id = tree()->getStageObject(index)->getId();
    if (!id.isColumn() || id.getIndex() < sheet()->getColumnCount()) ++count;
  }
  return count;
}

// Keys already in the scene: stage channels and the FX's scalar parameters.
int sceneKeys() {
  int keys = 0;
  for (int index = 0; index < tree()->getStageObjectCount(); ++index)
    for (int channel = 0; channel < TStageObject::T_ChannelCount; ++channel)
      keys += tree()
                  ->getStageObject(index)
                  ->getParam(TStageObject::Channel(channel))
                  ->getKeyframeCount();
  auto* effects = sheet()->getFxDag()->getInternalFxs();
  for (int index = 0; index < effects->getFxCount(); ++index) {
    auto* params = effects->getFx(index)->getParams();
    for (int param = 0; param < params->getParamCount(); ++param)
      if (auto* curve = dynamic_cast<TDoubleParam*>(params->getParam(param)))
        keys += curve->getKeyframeCount();
  }
  return keys;
}

// Rows each column of the limit scene exposes and keys.
constexpr int LimitRows = 64;

// Every root limit reached at once: 64 columns with 1024 exposure runs, 256
// levels, 128 stage objects, 3072 curve keys and 64 effect nodes.
void buildSceneAtLimits() {
  for (int index = scene()->getLevelSet()->getLevelCount();
       index < Live::MaxLevels; ++index)
    addLevel(index);
  auto* levels   = scene()->getLevelSet();
  const int rows = LimitRows;
  const int hold = rows / (Live::MaxExposureRuns / Live::MaxRootColumns);
  for (int column = 0; column < Live::MaxRootColumns; ++column) {
    auto* level = levels->getLevel(column);
    for (int row = 0; row < rows; ++row)
      sheet()->setCell(row, column,
                       TXshCell(level, TFrameId(1 + (row / hold) % 2)));
    // Every column's stage object counts against the object limit, keyed or
    // not.
    sheet()->getStageObject(TStageObjectId::ColumnId(column));
  }
  require(sheet()->getColumnCount() == Live::MaxRootColumns,
          "The limit scene does not have exactly the column limit");
  cameraX()->clearKeyframes();
  setLinearKey(cameraX(), 0, 0);
  setLinearKey(cameraX(), 10, 1);
  int keys = sceneKeys();
  for (int column = 0; keys < Live::MaxCurveKeys; ++column) {
    auto* curve = sheet()
                      ->getStageObject(TStageObjectId::ColumnId(column))
                      ->getParam(TStageObject::T_X);
    for (int frame = 0; frame < rows && keys < Live::MaxCurveKeys; ++frame) {
      setLinearKey(curve, frame, frame);
      ++keys;
    }
  }
  for (int peg = 1; documentObjects() < Live::MaxStageObjects; ++peg)
    tree()->getStageObject(TStageObjectId::PegbarId(peg), true);
  while (sheet()->getFxDag()->getInternalFxs()->getFxCount() < Live::MaxFxNodes)
    addBlur();
  TUndoManager::manager()->reset();
}

double elapsedMs(const QElapsedTimer& timer) {
  return timer.nsecsElapsed() / 1e6;
}

// The fastest of three runs: one slow run on a busy machine is not the cost.
template <typename Body>
double fastestMs(Body&& body) {
  double best = 1e9;
  for (int run = 0; run < 3; ++run) {
    QElapsedTimer timer;
    timer.start();
    body();
    best = std::min(best, elapsedMs(timer));
  }
  return best;
}

QJsonObject cameraTarget(const QJsonObject& inspected) {
  QString camera;
  for (const QJsonValue& item : inspected.value("stage_objects").toArray())
    if (item.toObject().value("kind") == "camera")
      camera = item.toObject().value("object_id").toString();
  for (const QJsonValue& item : inspected.value("editable_targets").toArray()) {
    const QJsonObject target = item.toObject();
    if (target.value("object_id") == camera && target.value("channel") == "x")
      return target;
  }
  throw std::runtime_error("The limit scene's camera x is not editable");
}

void requireOneOverRefused(Session& session, const char* what,
                           const std::function<void()>& add,
                           const std::function<void()>& remove) {
  add();
  const QString code = session.refusedInspect();
  remove();
  require(code == "resource_limit",
          std::string("One ") + what +
              " over the limit was not refused: " + code.toStdString());
}

void requireRefusalsPastLimits(Session& session) {
  requireOneOverRefused(
      session, "column",
      [] {
        sheet()->setCell(
            0, Live::MaxRootColumns,
            TXshCell(scene()->getLevelSet()->getLevel(0), TFrameId(1)));
      },
      [] { sheet()->removeColumn(Live::MaxRootColumns); });
  requireOneOverRefused(
      session, "stage object",
      [] { tree()->getStageObject(TStageObjectId::PegbarId(900), true); },
      [] { tree()->removeStageObject(TStageObjectId::PegbarId(900)); });
  requireOneOverRefused(
      session, "curve key", [] { setLinearKey(cameraX(), 20, 2); },
      [] { cameraX()->deleteKeyframe(20); });
  TFx* extra = nullptr;
  requireOneOverRefused(
      session, "effect node", [&] { extra = addBlur(); },
      [&] { sheet()->getFxDag()->getInternalFxs()->removeFx(extra); });
  TXshLevel* level = nullptr;
  requireOneOverRefused(
      session, "level", [&] { level = addLevel(Live::MaxLevels); },
      [&] { scene()->getLevelSet()->removeLevel(level); });
}

// AM-LC-1-2: a root scene at every declared limit can be inspected within
// the inspection deadline, its document fingerprint is cheap, a scalar edit
// at the limits fits the commit-time rule, and one past any limit is refused.
void inspectAtDeclaredLimits() {
  buildSceneAtLimits();
  Session session;
  QJsonObject inspected;
  const double inspectMs = fastestMs([&] { inspected = session.inspect(); });
  require(inspected.value("unsupported").toArray().isEmpty(),
          "The limit scene is not qualified: " +
              QJsonDocument(inspected.value("unsupported").toArray())
                  .toJson(QJsonDocument::Compact)
                  .toStdString());
  require(inspected.value("columns").toArray().size() == Live::MaxRootColumns &&
              inspected.value("stage_objects").toArray().size() ==
                  Live::MaxStageObjects &&
              inspected.value("levels").toArray().size() == Live::MaxLevels,
          "The limit scene's inspection does not list every member");
  require(session.inspect().value("document_fingerprint") ==
              inspected.value("document_fingerprint"),
          "A second inspection of an unchanged scene moved its fingerprint");
  const double digestMs    = fastestMs([&] { session.digest(); });
  // Five edits, each from a fresh read: the rule holds for the slowest.
  double fastestEdit = 1e9, editMs = 0;
  for (int value = 5; value < 10; ++value) {
    const QJsonObject target = cameraTarget(session.inspect());
    QElapsedTimer timer;
    timer.start();
    const QJsonObject edited = session.editCameraX(target, value);
    const double elapsed     = elapsedMs(timer);
    require(edited.value("changed") == true,
            "The scalar edit at the limits did not change the key");
    fastestEdit = std::min(fastestEdit, elapsed);
    editMs      = std::max(editMs, elapsed);
  }
  qInfo(
      "live limits: inspect %.2f ms, fingerprint %.2f ms, edit %.2f to %.2f "
      "ms over five, inspection %d bytes",
      inspectMs, digestMs, fastestEdit, editMs,
      int(QJsonDocument(inspected).toJson(QJsonDocument::Compact).size()));
  requireRefusalsPastLimits(session);
  // What each part of the scene costs the fingerprint, to say which limit
  // to lower if the edit is too slow.
  for (int column = 0; column < Live::MaxRootColumns; ++column)
    sheet()
        ->getStageObject(TStageObjectId::ColumnId(column))
        ->getParam(TStageObject::T_X)
        ->clearKeyframes();
  const double withoutKeys = fastestMs([&] { session.digest(); });
  for (int column = 0; column < Live::MaxRootColumns; ++column)
    sheet()->clearCells(0, column, LimitRows);
  const double withoutCells = fastestMs([&] { session.digest(); });
  qInfo(
      "live limits: fingerprint without column keys %.2f ms, also without "
      "exposures %.2f ms",
      withoutKeys, withoutCells);
  require(editMs <= 20,
          "A scalar edit at the declared limits took more than 20 ms: " +
              std::to_string(editMs));
}

// P-LC-7, COV-05 F4: the editor creates stage objects lazily, for an existing
// column the first time anything asks and for a column past the last one when
// an empty Xsheet column is painted. Neither changes the document, its
// fingerprint, its handles, its history or its dirty flag.
void lazyStageObjectsKeepDocument() {
  auto* level      = scene()->getLevelSet()->getLevel(0);
  const int column = sheet()->getColumnCount();
  sheet()->setCell(0, column, TXshCell(level, TFrameId(1)));
  TUndoManager::manager()->reset();
  TApp::instance()->getCurrentScene()->setDirtyFlag(false);
  Session session;
  const QJsonObject before = session.inspect();
  const int count          = TUndoManager::manager()->getHistoryCount();
  sheet()->getStageObject(TStageObjectId::ColumnId(column));
  sheet()->getStageObject(TStageObjectId::ColumnId(column + 5));
  const QJsonObject after = session.inspect();
  require(after.value("document_fingerprint") ==
              before.value("document_fingerprint"),
          "A lazily created stage object moved the document fingerprint");
  require(after.value("stage_objects") == before.value("stage_objects") &&
              after.value("columns") == before.value("columns"),
          "A lazily created stage object re-issued the handles");
  require(TUndoManager::manager()->getHistoryCount() == count &&
              !TApp::instance()->getCurrentScene()->getDirtyFlag(),
          "Observing the scene added history or dirtied it");
  sheet()->removeColumn(column);
}

QJsonObject cameraRecord(const QJsonObject& inspected) {
  for (const QJsonValue& item : inspected.value("stage_objects").toArray())
    if (item.toObject().value("kind") == "camera") return item.toObject();
  throw std::runtime_error("The inspection lists no camera");
}

// AM-LC-1-2: a channel with no key, lock or cycle is its default in
// channel_defaults; other channels keep their full record; keys list only
// fields that differ from the native default. The fingerprint covers both.
void compactCurvesStayCovered() {
  TUndoManager::manager()->reset();
  Session session;
  cameraX()->clearKeyframes();
  setLinearKey(cameraX(), 0, 0);
  TDoubleKeyframe eased(10, 1);
  eased.m_type       = TDoubleKeyframe::SpeedInOut;
  eased.m_isKeyframe = true;
  eased.m_speedIn    = TPointD(-2, 0);
  cameraX()->setKeyframe(eased);
  const QJsonObject first  = session.inspect();
  const QJsonObject record = cameraRecord(first);
  require(record.value("channel_defaults").toObject().size() ==
              Live::MaxStageChannels,
          "A stage object does not list every channel's default");
  const QJsonArray curves = record.value("curves").toArray();
  require(curves.size() == 1 && curves.at(0).toObject().value("channel") == "x",
          "A plain channel has a full record, or a keyed one has none");
  const QJsonArray keys   = curves.at(0).toObject().value("keys").toArray();
  const QJsonObject plain = keys.at(0).toObject();
  bool defaultsLeftOut    = plain.contains("frame") && plain.contains("type") &&
                            plain.contains("value");
  for (const char* field : {"previous_type", "is_keyframe", "step", "speed_in",
                            "speed_out", "linked_handles", "expression", "file",
                            "file_field", "similar_shape_offset"})
    defaultsLeftOut &= !plain.contains(field);
  require(defaultsLeftOut && keys.at(1).toObject().contains("speed_in"),
          "Key records do not list exactly their non-default fields: " +
              QJsonDocument(keys).toJson(QJsonDocument::Compact).toStdString());
  auto* y = tree()
                ->getStageObject(tree()->getCurrentCameraId(), false)
                ->getParam(TStageObject::T_Y);
  const double previous = y->getDefaultValue();
  y->setDefaultValue(previous + 1);
  const QJsonObject moved = session.inspect();
  y->setDefaultValue(previous);
  require(moved.value("document_fingerprint") !=
              first.value("document_fingerprint"),
          "A plain channel's default is outside the document fingerprint");
  y->setEditorLocked(true);
  const QJsonObject locked = session.inspect();
  y->setEditorLocked(false);
  require(cameraRecord(locked).value("curves").toArray().size() == 2 &&
              locked.value("document_fingerprint") !=
                  first.value("document_fingerprint"),
          "A locked channel lost its full record or its fingerprint");
}

// The curves contract (D-LS-21, AM-LS-2): a cycle on a stage base channel is
// what the detached tools admit (stageChannelCyclePolicy), so the scene stays
// qualified and other live writes go on; a cycle on the path position leaves
// the profile; the scalar tools still refuse a cycling curve.
void cyclesFollowTheDetachedPolicy() {
  TUndoManager::manager()->reset();
  Session session;
  cameraX()->clearKeyframes();
  setLinearKey(cameraX(), 0, 0);
  setLinearKey(cameraX(), 10, 1);
  auto* camera = tree()->getStageObject(tree()->getCurrentCameraId(), false);
  auto* y      = camera->getParam(TStageObject::T_Y);
  y->enableCycle(true);
  const QJsonObject cycling = session.inspect();
  require(cycling.value("unsupported").toArray().isEmpty(),
          "A cycle on a stage base channel left the qualified profile");
  const QJsonObject edited = session.editCameraX(cameraTarget(cycling), 4);
  require(edited.value("changed") == true,
          "A live write was refused in a scene with a stage cycle");
  y->enableCycle(false);
  cameraX()->enableCycle(true);
  bool listed = true;
  try {
    cameraTarget(session.inspect());
  } catch (const std::runtime_error&) {
    listed = false;
  }
  QString code;
  try {
    session.editCameraX(cameraTarget(cycling), 5);
  } catch (const Error& error) {
    code = error.code;
  }
  cameraX()->enableCycle(false);
  require(!listed && code == "unsupported_target",
          "A cycling curve was offered to, or not refused by, the scalar tool");
  camera->getParam(TStageObject::T_Path)->enableCycle(true);
  const QJsonObject path = session.inspect();
  camera->getParam(TStageObject::T_Path)->enableCycle(false);
  require(!path.value("unsupported").toArray().isEmpty(),
          "A cycle on the path position stayed inside the profile");
}

void named(const char* name, void (*test)()) {
  try {
    test();
  } catch (const Error& error) {
    throw std::runtime_error(std::string(name) + ": " +
                             error.message.toStdString() + " " +
                             QJsonDocument(error.details)
                                 .toJson(QJsonDocument::Compact)
                                 .toStdString());
  } catch (const std::exception& error) {
    throw std::runtime_error(std::string(name) + ": " + error.what());
  }
}

}  // namespace

void runNativeLiveSceneTests() {
  named("compactCurvesStayCovered", compactCurvesStayCovered);
  named("lazyStageObjectsKeepDocument", lazyStageObjectsKeepDocument);
  named("cyclesFollowTheDetachedPolicy", cyclesFollowTheDetachedPolicy);
  named("inspectAtDeclaredLimits", inspectAtDeclaredLimits);
  TUndoManager::manager()->reset();
}
