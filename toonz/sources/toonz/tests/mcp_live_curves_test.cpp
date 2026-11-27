#include "tests/mcp_live_sheet_test.h"

#include <QAction>
#include <QApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMainWindow>
#include <QMouseEvent>
#include <QSaveFile>
#include <QDir>
#include <QElapsedTimer>
#include <QSet>
#include <functional>
#include <iostream>
#include <random>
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
#include "tests/mcp_live_sheet_fixture.h"
#include "toonz/doubleparamcmd.h"
#include "toonz/preferences.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectcmd.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonzqt/functionselection.h"
#include "toonzqt/menubarcommand.h"
#include "tundo.h"
#include "xshcellviewer.h"
#include "xsheetviewer.h"

// Slice S7 of the W4 live sheet contract: probe P-LS11 and the proofs of R-O7
// for the six live curve tools on the sheet fixture, whose pegbar "Sheet peg"
// gets a rich x curve: linear 0 -> ease 10 -> speed 20 -> linear step 2 at 30
// -> 40. No speed handle has zero length: the editor's evaluation of such a
// segment is fixed only after this base (tcubicbezier.cpp). The retry, modal
// and shutdown cells are the SDK journey's
// (tools/mcp/fixtures/live-curves.mjs).

namespace {

using GroundzeroAutomation::Error;
using LiveSheetTest::require;
namespace Live = GroundzeroAutomation::Live;

const std::string pegName = "Sheet peg";
QJsonObject probes;

TStageObject* peg() {
  return LiveSheetTest::rootSheet()->getStageObjectTree()->getStageObject(
      TStageObjectId::PegbarId(0), false);
}

TDoubleParam* xCurve() { return peg()->getParam(TStageObject::T_X); }

int indexAt(TDoubleParam* curve, double frame) {
  const int index = curve->getClosestKeyframe(frame);
  require(index >= 0 && curve->keyframeIndexToFrame(index) == frame,
          "A curve fixture key is missing");
  return index;
}

TDoubleKeyframe key(double frame, double value, TDoubleKeyframe::Type type,
                    TPointD in = TPointD(), TPointD out = TPointD(),
                    int step = 1) {
  TDoubleKeyframe result(frame, value);
  result.m_type          = type;
  result.m_step          = step;
  result.m_speedIn       = in;
  result.m_speedOut      = out;
  result.m_linkedHandles = in == TPointD() && out == TPointD() &&
                           type != TDoubleKeyframe::EaseInOut &&
                           type != TDoubleKeyframe::SpeedInOut;
  return result;
}

// History reset and a clean scene, so a case starts with no redo branch:
// the shared one-entry check counts a new entry by the history count.
void settle() {
  TUndoManager::manager()->reset();
  TApp::instance()->getCurrentScene()->setDirtyFlag(false);
}

void buildCurveScene() {
  TDoubleParam* curve = xCurve();
  curve->setKeyframe(key(0, 0, TDoubleKeyframe::Linear));
  curve->setKeyframe(
      key(10, 5, TDoubleKeyframe::EaseInOut, TPointD(), TPointD(3, 0)));
  curve->setKeyframe(
      key(20, 2, TDoubleKeyframe::SpeedInOut, TPointD(-2, 0), TPointD(4, 1)));
  curve->setKeyframe(
      key(30, 8, TDoubleKeyframe::Linear, TPointD(-3, -1), TPointD(), 2));
  curve->setKeyframe(key(40, 6, TDoubleKeyframe::Linear));
  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  QApplication::processEvents();
  settle();
}

void freshFixture() {
  QString error;
  require(resetNativeUiIntegrationScene(&error), error.toUtf8().constData());
  LiveSheetTest::buildSheetScene();
  buildCurveScene();
}

void undoOnce() { TUndoManager::manager()->undo(); }

QString handleOf(LiveSheetTest::Session& session, const std::string& name) {
  for (const QJsonValue& object :
       session.inspect().value("stage_objects").toArray())
    if (object["name"].toString() == QString::fromStdString(name))
      return object["object_id"].toString();
  throw std::runtime_error("A curve fixture object is missing from inspect");
}

QJsonObject target(const QJsonValue& object, QJsonObject fields,
                   const QString& channel = "x", const QString& unit = "inch") {
  fields["object_id"] = object;
  fields["channel"]   = channel;
  fields["unit"]      = unit;
  return fields;
}

// The keyframe type and animation step preferences KeyframeSetter reads.
void setPreferences(int type, int step) {
  Preferences::instance()->setValue(keyframeType, type);
  Preferences::instance()->setValue(animationStep, step);
}

struct KeptPreferences final {
  int type = Preferences::instance()->getKeyframeType();
  int step = Preferences::instance()->getAnimationStep();
  ~KeptPreferences() { setPreferences(type, step); }
};

// ------------------------------------------------------------- the cases

struct Case final {
  QString tool;
  QJsonObject fields;
  std::function<void()> editor;
  std::function<void()> restore = nullptr;
};

// The editor's KeyframeSetter with every field explicit: change the value of
// the key at 30, then create a key after the last and set all its fields.
void editorSetKeys() {
  TDoubleParam* curve = xCurve();
  {
    KeyframeSetter setter(curve, indexAt(curve, 30));
    setter.setValue(9);
  }
  KeyframeSetter setter(curve);
  setter.createKeyframe(50);
  setter.setValue(3);
  setter.setAllParams(1, TDoubleKeyframe::Linear, TPointD(), TPointD(), "", "",
                      TDoubleKeyframe::FileParams(), 0);
}

void editorDeleteKeys() {
  KeyframeSetter::removeKeyframeAt(xCurve(), 0);
  KeyframeSetter::removeKeyframeAt(xCurve(), 40);
}

void editorMoveKeys() {
  KeyframeSetter setter(xCurve(), indexAt(xCurve(), 30));
  setter.moveKeyframes(2, 1.0);
}

// D-LS-9: the function editor's paste data (FunctionKeyframesData, which
// KeyframesPasteUndo replays) by hand; its undo class is private.
void editorDuplicateKeys() {
  FunctionKeyframesData data;
  data.setColumnCount(1);
  data.getData(0, xCurve(), 10, QSet<int>{indexAt(xCurve(), 10)});
  data.setData(0, xCurve(), 45);
}

// In a linear segment: in a speed segment the editor's new key keeps linked
// handles, which the detached tool clears (P-LS11 records it).
void editorInsertBreakdown() {
  require(KeyframeSetter::insertBreakdown(xCurve(), 5, 0.5),
          "The editor's breakdown was refused");
}

std::vector<Case> cases() {
  const QJsonArray setKeys{
      QJsonObject{{"frame", 30},
                  {"value", 9},
                  {"interpolation", "linear"},
                  {"step", 2},
                  {"incoming", QJsonObject{{"kind", "speed"},
                                           {"frame_delta", -3},
                                           {"value_delta", -1}}}},
      QJsonObject{{"frame", 50}, {"value", 3}, {"interpolation", "linear"}}};
  return {
      {"animation.set_keys", {{"keys", setKeys}}, editorSetKeys},
      {"animation.delete_keys",
       {{"frames", QJsonArray{0, 40}}},
       editorDeleteKeys},
      {"animation.move_keys",
       {{"frames", QJsonArray{30}}, {"frame_offset", 2}, {"value_offset", 1}},
       editorMoveKeys},
      {"animation.duplicate_keys",
       {{"frames", QJsonArray{10}}, {"frame_offset", 35}},
       editorDuplicateKeys,
       []() { xCurve()->deleteKeyframe(45); }},
      {"animation.insert_breakdown",
       {{"frame", 5}, {"favour_percent", 50}},
       editorInsertBreakdown}};
}

QJsonObject liveInput(LiveSheetTest::Session& session, const Case& edit) {
  return target(handleOf(session, pegName), edit.fields);
}

QJsonObject detachedInput(const Case& edit) {
  return target(QJsonObject{{"$object", QString::fromStdString(pegName)}},
                edit.fields);
}

// ------------------------------------------------------------ the proofs

// one_entry, notifications_once and same_edit_three_ways through the base's
// shared check, with the keyframe preferences at their defaults so the
// editor's KeyframeSetter route is explicit (P-LS11 records where it is not).
void threeWays(const Case& edit) {
  KeptPreferences kept;
  setPreferences(TDoubleKeyframe::Linear, 1);
  settle();
  LiveSheetTest::Session session;
  LiveSheetTest::oneEntryThreeWays(
      session, LiveSheetTest::ThreeWayCase{edit.tool, liveInput(session, edit),
                                           detachedInput(edit), edit.editor,
                                           edit.restore});
  LiveSheetTest::keepScene("curves-" + edit.tool);
}

// Counts TSceneHandle::sceneChanged while it lives: set_cycle's native undo
// (EnableCycleUndo) notifies the scene, not the xsheet.
class SceneSignals final {
public:
  SceneSignals() {
    m_connection =
        QObject::connect(TApp::instance()->getCurrentScene(),
                         &TSceneHandle::sceneChanged, [this]() { ++m_count; });
  }
  ~SceneSignals() { QObject::disconnect(m_connection); }
  int take() { return std::exchange(m_count, 0); }

private:
  QMetaObject::Connection m_connection;
  int m_count = 0;
};

QJsonObject cycleInput(const QJsonValue& object, bool enabled) {
  return target(object, {{"enabled", enabled}});
}

// The same proofs for set_cycle, a shape (b) block whose native undo signals
// sceneChanged; the editor's route is the function sheet's own call.
void cycleThreeWays() {
  settle();
  LiveSheetTest::Session session;
  LiveSheetTest::OracleCase oracle("animation.set_cycle");
  oracle.saveBefore();
  const QString before            = LiveSheetTest::savedDigest();
  const LiveSheetTest::History at = LiveSheetTest::history();
  SceneSignals signals_;
  const QJsonObject result = session.write(
      "live.animation.set_cycle", cycleInput(handleOf(session, pegName), true));
  const QJsonObject history = result.value("history").toObject();
  require(result.value("changed").toBool() &&
              history.value("entries_added").toInt() == 1 &&
              !history.value("entry_id").isNull() &&
              LiveSheetTest::history().count == at.count + 1,
          "live.animation.set_cycle was not exactly one owned entry");
  require(signals_.take() == 1, "live.animation.set_cycle did not notify once");
  const QString after = LiveSheetTest::savedDigest();
  require(after != before && xCurve()->isCycleEnabled(),
          "live.animation.set_cycle changed nothing");
  oracle.saveRoute("live");
  undoOnce();
  require(LiveSheetTest::savedDigest() == before && signals_.take() == 1,
          "Undo of live.animation.set_cycle was not exact or not one signal");
  TUndoManager::manager()->redo();
  require(LiveSheetTest::savedDigest() == after && signals_.take() == 1,
          "Redo of live.animation.set_cycle was not exact or not one signal");
  undoOnce();
  KeyframeSetter::enableCycle(xCurve(), true,
                              TApp::instance()->getCurrentScene());
  const QString editor = LiveSheetTest::savedDigest();
  oracle.saveRoute("editor");
  undoOnce();
  require(LiveSheetTest::savedDigest() == before,
          "The function sheet's cycle toggle did not undo to the fixture");
  require(editor == after,
          "The function sheet's cycle toggle and the live tool differ");
  oracle.finish(
      "animation.set_cycle",
      cycleInput(QJsonObject{{"$object", QString::fromStdString(pegName)}},
                 true));
}

void liveWrite(const Case& edit) {
  LiveSheetTest::Session session;
  session.write("live." + edit.tool, liveInput(session, edit));
}

// agent_undo_owned_only: the agent undoes its own head step, and is refused
// once the person's step is on top.
void agentUndoOwnedOnly(const QString& tool, const QJsonObject& fields) {
  LiveSheetTest::Session session;
  const QString before = LiveSheetTest::savedDigest();
  QJsonObject input    = fields;
  input["object_id"]   = handleOf(session, pegName);
  const QString entry  = session.write("live." + tool, input)
                             .value("history")
                             .toObject()
                             .value("entry_id")
                             .toString();
  const auto step      = [&](bool redo) {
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
          "Agent undo of a live curve edit was not exact");
  step(true);
  TStageObjectCmd::rename(TStageObjectId::CameraId(1), "Person camera",
                          TApp::instance()->getCurrentXsheet());
  QString refusal;
  try {
    step(false);
  } catch (const Error& error) {
    refusal = error.code;
  }
  require(refusal == "history_not_owned",
          "Agent undo over the person's step was not history_not_owned");
  undoOnce();
  undoOnce();
  require(LiveSheetTest::savedDigest() == before,
          "The person's undo did not restore the curve fixture");
}

// stale_rejected: the person's key change since the read makes the edit
// stale before any change.
void staleRejected(const QString& tool, const QJsonObject& fields) {
  LiveSheetTest::Session session;
  QJsonObject input        = fields;
  input["object_id"]       = handleOf(session, pegName);
  const QJsonObject params = session.params(input);
  TDoubleParam* rotation   = peg()->getParam(TStageObject::T_Angle);
  rotation->setValue(5, 12);
  QString code;
  try {
    code = session.refused("live." + tool, params);
  } catch (...) {
    rotation->deleteKeyframe(5);
    throw;
  }
  rotation->deleteKeyframe(5);
  require(code == "stale_target",
          "A live curve edit after the person's change was not stale");
}

// ------------------------------------------------------------------ busy

void trigger(const char* command) {
  QAction* action = CommandManager::instance()->getAction(command, false);
  require(action, "A native window command is missing");
  action->trigger();
  QApplication::processEvents();
}

QWidget* visibleNamed(const char* className) {
  for (QWidget* widget : QApplication::allWidgets())
    if (widget->isVisible() && widget->inherits(className)) return widget;
  return nullptr;
}

void mouse(QWidget* widget, QEvent::Type type, const QPoint& at) {
  const Qt::MouseButtons held =
      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
  QMouseEvent event(type, at, widget->mapToGlobal(at), Qt::LeftButton, held,
                    Qt::NoModifier);
  QApplication::sendEvent(widget, &event);
}

void closeFloating(QWidget* widget) {
  if (widget->window() !=
      static_cast<QWidget*>(TApp::instance()->getMainWindow()))
    widget->window()->close();
}

// The function spreadsheet, shown (the function editor may open on its
// graph).
QWidget* functionSheetCells() {
  trigger(MI_OpenFunctionEditor);
  if (QWidget* cells = visibleNamed("FunctionSheetCellViewer")) return cells;
  QWidget* viewer = visibleNamed("FunctionViewer");
  require(viewer, "The function editor did not open");
  QMetaObject::invokeMethod(viewer, "toggleMode");
  QApplication::processEvents();
  QWidget* cells = visibleNamed("FunctionSheetCellViewer");
  require(cells, "The function spreadsheet is not shown");
  return cells;
}

// The refusal of every curve tool while `held` lasts, then the admission
// after it.
QJsonObject refusedWhile(const QString& reason,
                         const std::function<void()>& press,
                         const std::function<void()>& release) {
  QJsonObject seen;
  for (const Case& edit : cases()) {
    LiveSheetTest::Session session;
    const QJsonObject params = session.params(liveInput(session, edit));
    press();
    QString detail, seenDetails;
    try {
      Live::runDomainTool(session.state(), "live." + edit.tool, params);
    } catch (const Error& error) {
      detail = error.code + ":" +
               error.details.value("reasons").toArray().at(0).toString();
      // Kept for the failure message: which busy source answered.
      seenDetails = QString::fromUtf8(
          QJsonDocument(error.details).toJson(QJsonDocument::Compact));
    }
    release();
    seen[edit.tool] = detail;
    // A drag that has opened a native undo block is refused by the core
    // first (native_history); the domain's own reason answers otherwise.
    if (detail != "gui_busy:" + reason && detail != "gui_busy:native_history")
      throw std::runtime_error(
          (edit.tool + " during " + reason + " was not gui_busy: " + detail +
           " " + seenDetails)
              .toStdString());
  }
  return seen;
}

void busy() {
  trigger(MI_OpenXshView);
  auto* viewer = qobject_cast<XsheetViewer*>(visibleNamed("XsheetViewer"));
  require(viewer, "No visible Xsheet viewer");
  auto* cells = viewer->findChild<XsheetGUI::CellArea*>();
  require(cells, "The viewer has no cell area");
  const QPoint at = viewer->positionToXY(CellPosition(1, 0)) + QPoint(4, 4);
  probes["xsheet_drag"] = refusedWhile(
      "xsheet_drag", [&]() { mouse(cells, QEvent::MouseButtonPress, at); },
      [&]() { mouse(cells, QEvent::MouseButtonRelease, at); });
  closeFloating(viewer);
  QWidget* sheet                 = functionSheetCells();
  const QPoint inside            = sheet->rect().center();
  probes["function_editor_drag"] = refusedWhile(
      "function_editor_drag",
      [&]() { mouse(sheet, QEvent::MouseButtonPress, inside); },
      [&]() { mouse(sheet, QEvent::MouseButtonRelease, inside); });
  // Admitted again once released: one edit goes through and is undone.
  const Case edit = cases().front();
  LiveSheetTest::Session session;
  session.write("live." + edit.tool, liveInput(session, edit));
  undoOnce();
  closeFloating(sheet);
}

// ------------------------------------------------------------ probe P-LS11

QString digestOf(const std::function<void()>& route,
                 const std::function<void()>& back) {
  const LiveSheetTest::History at = LiveSheetTest::history();
  route();
  const QString digest = LiveSheetTest::savedDigest();
  const int steps      = LiveSheetTest::history().index - at.index;
  for (int step = 0; step < steps; ++step) undoOnce();
  if (steps == 0 && back) back();
  return digest;
}

// preference_independent and P-LS11: under every keyframe type and animation
// step preference the live result is the same; KeyframeSetter's route is
// recorded against it, which shows where the editor depends on them.
void preferences() {
  KeptPreferences kept;
  const QString fixture = LiveSheetTest::savedDigest();
  QJsonObject records;
  for (const Case& edit : cases()) {
    QString live;
    QJsonObject editor;
    for (int type : {1, 2, 3, 4})
      for (int step : {1, 4}) {
        setPreferences(type, step);
        const QString digest = digestOf([&]() { liveWrite(edit); }, nullptr);
        require(live.isEmpty() || digest == live,
                "A live curve edit depended on the keyframe preferences");
        live = digest;
        editor[QString("type_%1_step_%2").arg(type).arg(step)] =
            digestOf(edit.editor, edit.restore) == live;
      }
    records[edit.tool] = editor;
  }
  require(LiveSheetTest::savedDigest() == fixture,
          "The preference cases did not undo to the fixture");
  probes["keyframe_setter_equal_by_preference"] = records;
}

// P-LS11: a breakdown in a speed segment, live and by the editor. The
// detached split clears the new key's linked handles (rich controls are
// written unlinked); KeyframeSetter::createKeyframe keeps the default.
void speedSplitDifference() {
  const QString live = digestOf(
      [&]() {
        liveWrite({"animation.insert_breakdown",
                   {{"frame", 24}, {"favour_percent", 50}},
                   nullptr});
      },
      nullptr);
  const QString editor = digestOf(
      []() { KeyframeSetter::insertBreakdown(xCurve(), 24, 0.5); }, nullptr);
  bool editorLinked = false;
  {
    KeyframeSetter::insertBreakdown(xCurve(), 24, 0.5);
    editorLinked = xCurve()->getKeyframe(indexAt(xCurve(), 24)).m_linkedHandles;
    undoOnce();
  }
  probes["speed_split"] = QJsonObject{{"editor_equals_live", editor == live},
                                      {"editor_key_linked", editorLinked}};
}

// P-LS11: LiveCurveUndo exactness over generated edits on the rich curve.
void generatedEdits() {
  std::mt19937 random(11);
  const auto pick = [&](int low, int high) {
    return std::uniform_int_distribution<int>(low, high)(random);
  };
  int applied = 0, refused = 0;
  for (int attempt = 0; attempt < 80; ++attempt) {
    TDoubleParam* curve = xCurve();
    const int frame     = int(
        curve->keyframeIndexToFrame(pick(0, curve->getKeyframeCount() - 1)));
    QJsonObject fields;
    QString tool;
    switch (pick(0, 3)) {
    case 0:
      tool   = "animation.set_keys";
      fields = {
          {"keys", QJsonArray{QJsonObject{
                       {"frame", pick(0, 70)},
                       {"value", pick(-50, 50) / 4.0},
                       {"interpolation", pick(0, 1) ? "linear" : "constant"},
                       {"step", pick(1, 3)}}}}};
      break;
    case 1:
      tool   = "animation.delete_keys";
      fields = {{"frames", QJsonArray{frame}}};
      break;
    case 2:
      tool   = "animation.move_keys";
      fields = {{"frames", QJsonArray{frame}},
                {"frame_offset", pick(-3, 3)},
                {"value_offset", pick(-4, 4)}};
      break;
    default:
      tool   = "animation.duplicate_keys";
      fields = {{"frames", QJsonArray{frame}}, {"frame_offset", pick(1, 25)}};
    }
    LiveSheetTest::Session session;
    const QString before = LiveSheetTest::savedDigest();
    try {
      session.write("live." + tool, target(handleOf(session, pegName), fields));
    } catch (const Error&) {
      ++refused;
      require(LiveSheetTest::savedDigest() == before,
              "A refused generated curve edit changed the scene");
      continue;
    }
    const QString after = LiveSheetTest::savedDigest();
    undoOnce();
    require(LiveSheetTest::savedDigest() == before,
            "Undo of a generated live curve edit was not exact");
    TUndoManager::manager()->redo();
    require(LiveSheetTest::savedDigest() == after,
            "Redo of a generated live curve edit was not exact");
    ++applied;
  }
  probes["generated_edits"] =
      QJsonObject{{"applied_and_exact", applied}, {"refused", refused}};
  require(applied >= 20, "Too few generated curve edits applied");
}

// ------------------------------------------------------------- the rest

// R-U4: an edit that changes nothing opens nothing and adds nothing.
void unchangedEditsAddNothing() {
  LiveSheetTest::Session session;
  const QString peg               = handleOf(session, pegName);
  const LiveSheetTest::History at = LiveSheetTest::history();
  const QJsonObject results[]     = {
      session.write("live.animation.set_cycle", cycleInput(peg, false)),
      session.write("live.animation.move_keys",
                    target(peg, {{"frames", QJsonArray{10}}})),
      session.write(
          "live.animation.set_keys",
          target(peg, {{"keys", QJsonArray{QJsonObject{
                                    {"frame", 40},
                                    {"value", 6},
                                    {"interpolation", "linear"}}}}}))};
  for (const QJsonObject& result : results)
    require(!result.value("changed").toBool() &&
                !result.value("undo_entry_added").toBool() &&
                LiveSheetTest::history() == at,
            "A live curve edit that changes nothing added a history entry");
}

QString refusal(const QString& tool, const QJsonObject& fields) {
  LiveSheetTest::Session session;
  QJsonObject input  = fields;
  input["object_id"] = handleOf(session, pegName);
  return session.refused("live." + tool, session.params(input));
}

// The detached refusals and the live target limits hold before any change.
void refusals() {
  const QJsonObject frames{{"frames", QJsonArray{10}}};
  QJsonObject layered = frames;
  layered["layer_id"] = "layer";
  require(refusal("animation.delete_keys", target(QJsonValue(), layered)) ==
              "unsupported_target",
          "A layer_id target was not unsupported_target");
  require(refusal("animation.delete_keys",
                  target(QJsonValue(), frames, "path_position", "percent")) ==
              "unsupported_target",
          "A path_position target was not unsupported_target");
  require(refusal("animation.delete_keys",
                  target(QJsonValue(), frames, "weight", "scalar")) ==
              "invalid_params",
          "A weight target without a layer was not invalid_params");
  require(refusal("animation.delete_keys",
                  target(QJsonValue(), {{"frames", QJsonArray{11}}})) ==
              "missing_key",
          "Deleting a frame with no key was not missing_key");
  require(refusal("animation.insert_breakdown",
                  target(QJsonValue(), {{"frame", 10}, {"value", 1}})) ==
              "invalid_argument",
          "A breakdown on a key was not refused");
  peg()->lock(true);
  const QString locked =
      refusal("animation.delete_keys", target(QJsonValue(), frames));
  peg()->lock(false);
  xCurve()->setEditorLocked(true);
  const QString editorLocked =
      refusal("animation.set_cycle", target(QJsonValue(), {{"enabled", true}}));
  xCurve()->setEditorLocked(false);
  require(locked == "locked" && editorLocked == "locked",
          "A locked object or curve was edited");
}

// R-T3: a result over a long curve stays a receipt of at most 4096 bytes.
// P-LS12: the time of set_keys in the domain tool by key count.
double setKeysMs(int count, QJsonObject* result) {
  QJsonArray keys;
  for (int frame = 100; frame < 100 + count; ++frame)
    keys.append(QJsonObject{
        {"frame", frame}, {"value", frame % 7}, {"interpolation", "linear"}});
  LiveSheetTest::Session session;
  const QJsonObject params =
      session.params(target(handleOf(session, pegName), {{"keys", keys}}));
  QElapsedTimer timer;
  timer.start();
  *result =
      Live::runDomainTool(session.state(), "live.animation.set_keys", params);
  const double ms = double(timer.nsecsElapsed()) / 1e6;
  undoOnce();
  return ms;
}

// R-T3 and P-LS12: a long edit stays a receipt of at most 4096 bytes; the
// time of each size is recorded.
void receiptIsBounded() {
  QJsonObject timings, result;
  for (int count : {64, 128, 256, 512})
    timings[QString::number(count)] = setKeysMs(count, &result);
  probes["set_keys_ms_by_keys"] = timings;
  const int bytes =
      int(QJsonDocument(result).toJson(QJsonDocument::Compact).size());
  probes["receipt_bytes"] = bytes;
  require(bytes <= 4096 && !result.value("keys_complete").toBool() &&
              result.value("key_count").toInt() == 517,
          "A long curve's result was not a bounded receipt");
}

// The admission of a live write after a live cycle was enabled.
QString writeAfterCycle() {
  {
    LiveSheetTest::Session session;
    session.write("live.animation.set_cycle",
                  cycleInput(handleOf(session, pegName), true));
  }
  QString next = "admitted";
  try {
    LiveSheetTest::Session again;
    again.write("live.animation.set_cycle",
                cycleInput(handleOf(again, pegName), false));
    undoOnce();
  } catch (const Error& error) {
    next = error.code;
  }
  undoOnce();
  return next;
}

// The final behaviour: with a cycle on, the scene stays writable; the cycle
// is turned off live as one entry, and keys of the cycling curve move live.
void cycleStaysWritable() {
  const QString before = LiveSheetTest::savedDigest();
  LiveSheetTest::Session session;
  const QString peg = handleOf(session, pegName);
  session.write("live.animation.set_cycle", cycleInput(peg, true));
  const QJsonObject moved = session.write(
      "live.animation.move_keys",
      target(peg, {{"frames", QJsonArray{40}}, {"frame_offset", 2}}));
  const QJsonObject off =
      session.write("live.animation.set_cycle", cycleInput(peg, false));
  require(moved.value("changed").toBool() && off.value("changed").toBool() &&
              !xCurve()->isCycleEnabled(),
          "A cycling curve was not writable live");
  for (int step = 0; step < 3; ++step) undoOnce();
  require(LiveSheetTest::savedDigest() == before,
          "The cycle cases did not undo to the fixture");
}

// scene_switch: an edit read in one epoch is refused in the next scene.
void sceneSwitch() {
  LiveSheetTest::Session session;
  const Case edit          = cases().front();
  const QJsonObject params = session.params(liveInput(session, edit));
  freshFixture();
  require(session.refused("live." + edit.tool, params) == "scene_changed",
          "A live curve edit across a scene switch was not scene_changed");
}

// QLT-05 #4: a step after the native change of a live cycle toggle fails:
// one owned entry, one Undo restores the sheet.
void faultedCycleIsOneUndoableEntry() {
  freshFixture();
  LiveSheetTest::Session session;
  LiveSheetTest::faultedEditIsOneUndoableEntry(
      session, "curves", "animation.set_cycle",
      cycleInput(handleOf(session, pegName), true));
}

// W7CL-55: a step after the native change of a live key edit fails before its
// entry exists: the curve is restored and no entry is added.
void faultedKeysAreRestored() {
  freshFixture();
  LiveSheetTest::Session session;
  const Case edit = cases().front();
  require(edit.tool == "animation.set_keys",
          "The restored curve case is not the key edit");
  LiveSheetTest::faultedEditIsRestored(session, "curves", edit.tool,
                                       liveInput(session, edit));
}

void writeProbes() {
  std::cout
      << "mcp-live-curves P-LS11: "
      << QJsonDocument(probes).toJson(QJsonDocument::Compact).toStdString()
      << std::endl;
  QSaveFile file(QDir::current().filePath("mcp-live/curves-probes.json"));
  const QByteArray bytes =
      QJsonDocument(probes).toJson(QJsonDocument::Indented);
  require(file.open(QIODevice::WriteOnly) &&
              file.write(bytes) == bytes.size() && file.commit(),
          "Cannot write the curve probe evidence");
}

}  // namespace

void runNativeLiveCurvesTests() {
  for (const char* tool : {"set_keys", "delete_keys", "move_keys",
                           "duplicate_keys", "insert_breakdown", "set_cycle"})
    require(Live::isDomainTool(QString("live.animation.") + tool),
            "A live curve tool is missing from the catalog");
  probes = {};
  buildCurveScene();
  // P-LS11 first: undo exactness and the editor's preference dependence.
  generatedEdits();
  std::cout << "mcp-live-curves generated edits PASS" << std::endl;
  freshFixture();
  preferences();
  speedSplitDifference();
  std::cout << "mcp-live-curves preferences PASS" << std::endl;
  for (const Case& edit : cases()) {
    threeWays(edit);
    agentUndoOwnedOnly(edit.tool, target(QJsonValue(), edit.fields));
    staleRejected(edit.tool, target(QJsonValue(), edit.fields));
    std::cout << "mcp-live-curves " << edit.tool.toStdString() << " PASS"
              << std::endl;
  }
  cycleThreeWays();
  agentUndoOwnedOnly("animation.set_cycle", cycleInput(QJsonValue(), true));
  staleRejected("animation.set_cycle", cycleInput(QJsonValue(), true));
  busy();
  unchangedEditsAddNothing();
  refusals();
  receiptIsBounded();
  probes["write_after_cycle_enabled"] = writeAfterCycle();
  cycleStaysWritable();
  faultedCycleIsOneUndoableEntry();
  faultedKeysAreRestored();
  sceneSwitch();
  writeProbes();
  std::cout << "mcp-live-curves-native: PASS" << std::endl;
}

namespace {

// The person's edit of the SDK journey (tools/mcp/fixtures/live-curves.mjs):
// a key on the live fixture peg's y channel, with no undo.
void journeyPersonEdit() {
  TStageObjectTree* tree = LiveSheetTest::rootSheet()->getStageObjectTree();
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    TStageObject* object = tree->getStageObject(index);
    if (object->getName() != "Live fixture peg") continue;
    TDoubleParam* y = object->getParam(TStageObject::T_Y);
    y->setValue(7, y->getValue(7) + 0.5);
    TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
    return;
  }
  throw std::runtime_error("The curve journey's peg is missing");
}

}  // namespace

LivePhases liveCurvesPhases() {
  return {{"curves-person-edit", journeyPersonEdit}};
}
