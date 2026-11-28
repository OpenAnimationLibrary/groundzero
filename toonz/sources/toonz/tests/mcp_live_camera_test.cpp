#include "tests/mcp_live_sheet_test.h"

#include <QAction>
#include <QApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <functional>
#include <iostream>
#include <list>
#include <memory>
#include <set>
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
#include "toonz/preferences.h"
#include "toonz/tcamera.h"
#include "toonz/tfxhandle.h"
#include "toonz/tobjecthandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectcmd.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonzqt/menubarcommand.h"
#include "toonzqt/stageobjectsdata.h"
#include "tundo.h"

// Slice S6 of the W4 live sheet contract: probe P-LS8 and the proofs of R-O7
// for the five live camera tools on the sheet fixture (camera 0 "Camera1"
// holds both roles, camera 1 "Sheet camera 2", pegbar "Sheet peg"). The
// retry, modal and shutdown cells are the SDK journey's
// (tools/mcp/fixtures/live-camera.mjs).

namespace {

using GroundzeroAutomation::Error;
using LiveSheetTest::require;
namespace Live = GroundzeroAutomation::Live;

const std::string secondCamera = "Sheet camera 2";

TStageObjectTree* stage() {
  return LiveSheetTest::rootSheet()->getStageObjectTree();
}

TStageObject* camera(int index) {
  return stage()->getStageObject(TStageObjectId::CameraId(index), false);
}

TXsheetHandle* xsheetHandle() { return TApp::instance()->getCurrentXsheet(); }

TObjectHandle* currentObject() { return TApp::instance()->getCurrentObject(); }

void undoOnce() { TUndoManager::manager()->undo(); }

// The history after one new entry: it is the head, and the redo branch it
// discarded is gone.
LiveSheetTest::History oneMore(const LiveSheetTest::History& at) {
  return {at.index + 1, at.index + 1};
}

// The editor makes a column's missing stage object on its first
// xsheetChanged (seen in the saved scene: "Col1" appears); the fixture's
// columns get theirs before any digest is taken, so every route starts from
// the scene the editor itself settles on.
void settleFixture() {
  currentObject()->setObjectId(TStageObjectId::TableId);
  xsheetHandle()->notifyXsheetChanged();
  QApplication::processEvents();
  TUndoManager::manager()->reset();
  TApp::instance()->getCurrentScene()->setDirtyFlag(false);
}

void freshFixture() {
  QString error;
  require(resetNativeUiIntegrationScene(&error), error.toUtf8().constData());
  LiveSheetTest::buildSheetScene();
  settleFixture();
}

// The live handle of the current epoch of the object with this name.
QString handleOf(LiveSheetTest::Session& session, const std::string& name) {
  for (const QJsonValue& object :
       session.inspect().value("stage_objects").toArray())
    if (object["name"].toString() == QString::fromStdString(name))
      return object["object_id"].toString();
  throw std::runtime_error("A camera fixture object is missing from inspect");
}

QJsonObject reference(const std::string& name) {
  return {{"$object", QString::fromStdString(name)}};
}

// Counts TXsheetHandle::xsheetChanged while it lives.
class XsheetSignals final {
public:
  XsheetSignals() {
    m_connection = QObject::connect(
        xsheetHandle(), &TXsheetHandle::xsheetChanged, [this]() { ++m_count; });
  }
  ~XsheetSignals() { QObject::disconnect(m_connection); }
  int take() { return std::exchange(m_count, 0); }

private:
  QMetaObject::Connection m_connection;
  int m_count = 0;
};

// One case: the live input (live handles), the detached input (oracle
// references), the editor's route and how to take that route back.
struct Case final {
  QString tool;
  QJsonObject live;
  QJsonObject detached;
  std::function<void()> editor;
  std::function<void()> undoEditor;
};

// The camera settings window's setters with every field explicit: the
// editor's new camera copies the current camera.
void setCamera(TCamera& target, const TDimensionD& size,
               const TDimension& res) {
  TCamera defaults;
  target.setXPrevalence(defaults.isXPrevalence());
  target.setInterestRect(TRect());
  target.setSize(size);
  target.setRes(res);
}

void editorCreate() {
  TUndoManager::manager()->beginBlock();
  TStageObjectCmd::addNewCamera(xsheetHandle(), currentObject());
  setCamera(*camera(2)->getCamera(), TDimensionD(16, 12), TDimension(640, 480));
  TStageObjectCmd::rename(TStageObjectId::CameraId(2), "Oracle camera",
                          xsheetHandle());
  TUndoManager::manager()->endBlock();
  currentObject()->setObjectId(TStageObjectId::TableId);
}

// The settings window writes size and resolution with no undo; the rename
// field adds one entry.
Case updateCase(LiveSheetTest::Session& session) {
  auto saved     = std::make_shared<TCamera>();
  const auto set = [](const QJsonValue& id) {
    return QJsonObject{{"camera_id", id},
                       {"width_px", 800},
                       {"height_px", 600},
                       {"name", "Renamed camera"}};
  };
  return {"camera.update", set(handleOf(session, secondCamera)),
          set(reference(secondCamera)),
          [saved]() {
            TCamera& target = *camera(1)->getCamera();
            *saved          = target;
            target.setSize(target.getSize());
            target.setRes(TDimension(800, 600));
            TStageObjectCmd::rename(TStageObjectId::CameraId(1),
                                    "Renamed camera", xsheetHandle());
          },
          [saved]() {
            undoOnce();
            *camera(1)->getCamera() = *saved;
          }};
}

// setAsActiveCamera reads the current object: the oracle makes the camera
// current and puts the person's object back afterwards.
void editorSelect() {
  const TStageObjectId previous = currentObject()->getObjectId();
  currentObject()->setObjectId(TStageObjectId::CameraId(1));
  TStageObjectCmd::setAsActiveCamera(xsheetHandle(), currentObject());
  currentObject()->setObjectId(previous);
}

// D-LS-9: the editor setters by hand (P-LS8 records whether the schematic's
// copy and paste gives the same scene).
void editorDuplicate() {
  TUndoManager::manager()->beginBlock();
  TStageObjectCmd::addNewCamera(xsheetHandle(), currentObject());
  TStageObject* source = camera(1);
  TStageObject* copy   = camera(2);
  std::unique_ptr<TStageObjectParams> params(source->getParams());
  copy->assignParams(params.get());
  *copy->getCamera() = *source->getCamera();
  copy->setParent(TStageObjectId::NoneId);
  copy->setParentHandle("B");
  TStageObjectCmd::rename(TStageObjectId::CameraId(2), "Copy camera",
                          xsheetHandle());
  TUndoManager::manager()->endBlock();
  currentObject()->setObjectId(TStageObjectId::TableId);
}

// The schematic's Delete on the highest camera, which holds no role and has
// no children: no renumbering, no role change.
void editorRemove() {
  TStageObjectCmd::deleteSelection({TStageObjectId::CameraId(1)}, {}, {},
                                   xsheetHandle(), currentObject(),
                                   TApp::instance()->getCurrentFx());
}

std::vector<Case> cases(LiveSheetTest::Session& session) {
  const QString second  = handleOf(session, secondCamera);
  const auto withCamera = [](const QJsonValue& id, QJsonObject fields) {
    fields["camera_id"] = id;
    return fields;
  };
  const QJsonObject create{{"name", "Oracle camera"},
                           {"width_px", 640},
                           {"height_px", 480},
                           {"width_in", 16},
                           {"height_in", 12}};
  const QJsonObject select{{"roles", QJsonArray{"output", "preview"}}};
  const QJsonObject duplicate{{"name", "Copy camera"},
                              {"parent_policy", "none"}};
  const QJsonObject remove{{"children_policy", "refuse"}};
  return {
      {"camera.create", create, create, editorCreate, undoOnce},
      updateCase(session),
      {"camera.select", withCamera(second, select),
       withCamera(reference(secondCamera), select), editorSelect, undoOnce},
      {"camera.duplicate", withCamera(second, duplicate),
       withCamera(reference(secondCamera), duplicate), editorDuplicate,
       undoOnce},
      {"camera.remove", withCamera(second, remove),
       withCamera(reference(secondCamera), remove), editorRemove, undoOnce}};
}

// A session and the case `index` with that session's handles.
struct Fixture final {
  LiveSheetTest::Session session;
  Case edit;
  explicit Fixture(int index) : edit(cases(session).at(index)) {}
};

// one_entry, notifications_once, same_edit_three_ways and the exact undo:
// the live edit is one owned entry; native undo and redo restore the saved
// scene exactly; the editor's route gives the same saved scene; the
// detached tool's comparison runs in ci-scripts/mcp_live_sheet_oracle.py.
void oneEntryAndThreeWays(int index) {
  Fixture fixture(index);
  const Case& edit = fixture.edit;
  LiveSheetTest::OracleCase oracle(edit.tool);
  oracle.saveBefore();
  const QString before            = LiveSheetTest::savedDigest();
  const LiveSheetTest::History at = LiveSheetTest::history();
  XsheetSignals signals_;
  const QJsonObject result =
      fixture.session.write("live." + edit.tool, edit.live);
  const QJsonObject history = result.value("history").toObject();
  require(result.value("changed").toBool() &&
              result.value("undo_entry_added").toBool() &&
              history.value("entries_added").toInt() == 1 &&
              !history.value("entry_id").isNull() &&
              LiveSheetTest::history() == oneMore(at),
          "A live camera edit was not exactly one owned history entry");
  require(signals_.take() == 1, "A live camera edit did not notify once");
  require(
      result.value("before_fingerprint") != result.value("after_fingerprint"),
      "A live camera edit kept its fingerprint");
  const QString after = LiveSheetTest::savedDigest();
  require(after != before, "A live camera edit changed nothing");
  oracle.saveRoute("live");
  undoOnce();
  require(LiveSheetTest::savedDigest() == before && signals_.take() == 1,
          "Undo of a live camera edit was not exact or did not notify once");
  TUndoManager::manager()->redo();
  require(LiveSheetTest::savedDigest() == after && signals_.take() == 1,
          "Redo of a live camera edit was not exact or did not notify once");
  undoOnce();
  edit.editor();
  require(LiveSheetTest::history() == oneMore(at),
          "The editor's camera route was not one history entry");
  const QString editor = LiveSheetTest::savedDigest();
  oracle.saveRoute("editor");
  edit.undoEditor();
  require(LiveSheetTest::savedDigest() == before,
          "The editor's camera route did not undo to the fixture");
  std::cout << "mcp-live-camera three ways " << edit.tool.toStdString()
            << ": live " << after.left(12).toStdString() << " editor "
            << editor.left(12).toStdString() << std::endl;
  require(editor == after,
          "The editor's camera route and the live tool saved different "
          "scenes");
  oracle.finish(edit.tool, edit.detached);
}

// agent_undo_owned_only: the agent undoes its own head step, and is refused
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
          "Agent undo of a live camera edit was not exact");
  step(true);
  TStageObjectCmd::rename(TStageObjectId::PegbarId(0), "Person peg",
                          xsheetHandle());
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
          "The person's undo did not restore the camera fixture");
}

// stale_rejected: the person's change to a camera since the read makes the
// edit stale before any change.
void staleRejected(int index) {
  Fixture fixture(index);
  const QJsonObject params = fixture.session.params(fixture.edit.live);
  TCamera& target          = *camera(0)->getCamera();
  const TDimension res     = target.getRes();
  target.setRes(TDimension(res.lx + 2, res.ly));
  const QString code =
      fixture.session.refused("live." + fixture.edit.tool, params);
  target.setRes(res);
  require(code == "stale_target",
          "A live camera edit after the person's change was not stale");
}

// busy: the camera settings window, which writes every field from its
// widgets with no undo, refuses every camera tool before any change.
void busyWithCameraSettings(int index) {
  Fixture fixture(index);
  QAction* open =
      CommandManager::instance()->getAction(MI_CameraSettings, false);
  require(open, "The camera settings command is missing");
  open->trigger();
  QApplication::processEvents();
  QWidget* window = nullptr;
  for (QWidget* widget : QApplication::allWidgets())
    if (widget->isVisible() && widget->inherits("CameraSettingsPopup"))
      window = widget;
  require(window, "The camera settings window did not open");
  QString code;
  try {
    const QJsonObject params = fixture.session.params(fixture.edit.live);
    code = fixture.session.refused("live." + fixture.edit.tool, params);
  } catch (...) {
    window->close();
    throw;
  }
  window->close();
  require(code == "gui_busy",
          "A live camera edit with camera settings open was not gui_busy");
}

// preference_independent: the camera units preference, which the camera
// settings window reads, does not change the live result.
void preferenceIndependent(int index) {
  const QString before     = LiveSheetTest::savedDigest();
  Preferences* preferences = Preferences::instance();
  const QString units      = preferences->getCameraUnits();
  const auto run           = [index]() {
    Fixture fixture(index);
    fixture.session.write("live." + fixture.edit.tool, fixture.edit.live);
    const QString digest = LiveSheetTest::savedDigest();
    undoOnce();
    return digest;
  };
  preferences->setValue(cameraUnits, units == "mm" ? "inch" : "mm");
  const QString flipped = run();
  preferences->setValue(cameraUnits, units);
  require(run() == flipped,
          "A live camera edit depended on the camera units preference");
  require(LiveSheetTest::savedDigest() == before,
          "The preference cases did not undo to the fixture");
}

// R-U4: an edit that changes nothing opens nothing and adds nothing.
void unchangedEditsAddNothing() {
  LiveSheetTest::Session session;
  const LiveSheetTest::History at = LiveSheetTest::history();
  const QJsonObject select        = session.write(
      "live.camera.select", {{"camera_id", handleOf(session, "Camera1")},
                             {"roles", QJsonArray{"output", "preview"}}});
  const QJsonObject update =
      session.write("live.camera.update",
                    {{"width_px", camera(0)->getCamera()->getRes().lx}});
  for (const QJsonObject& result : {select, update})
    require(!result.value("changed").toBool() &&
                !result.value("undo_entry_added").toBool() &&
                LiveSheetTest::history() == at,
            "A live camera edit that changes nothing added a history entry");
}

// The detached refusals hold live, before any change.
void refusals() {
  LiveSheetTest::Session session;
  const auto code = [&](const QString& tool, const QJsonObject& fields) {
    return session.refused(tool, session.params(fields));
  };
  require(
      code("live.camera.remove", {{"camera_id", handleOf(session, "Camera1")},
                                  {"children_policy", "refuse"}}) == "in_use",
      "Removing the output camera without a replacement was not in_use");
  require(code("live.camera.select",
               {{"camera_id", handleOf(session, "Sheet peg")},
                {"roles", QJsonArray{"output"}}}) == "invalid_handle",
          "Selecting a pegbar as a camera was not invalid_handle");
  require(code("live.camera.create", {{"name", "Camera7"},
                                      {"width_px", 10},
                                      {"height_px", 10},
                                      {"width_in", 1},
                                      {"height_in", 1}}) == "invalid_params",
          "A reserved camera name was not refused");
  camera(1)->lock(true);
  QString locked;
  try {
    locked = code(
        "live.camera.update",
        {{"camera_id", handleOf(session, secondCamera)}, {"width_px", 320}});
  } catch (...) {
    camera(1)->lock(false);
    throw;
  }
  camera(1)->lock(false);
  require(locked == "locked", "A locked camera was updated");
}

// scene_switch: an edit read in one epoch is refused in the next scene.
void sceneSwitch() {
  Fixture fixture(0);
  const QJsonObject params = fixture.session.params(fixture.edit.live);
  freshFixture();
  require(fixture.session.refused("live." + fixture.edit.tool, params) ==
              "scene_changed",
          "A live camera edit across a scene switch was not scene_changed");
}

// ------------------------------------------------------------- P-LS8

// Cameras 1 to 4 (ids 0 to 3): camera 2 holds the preview role, a changed
// TCamera, a changed curve and a pegbar child; camera 3 is named and camera
// 4 keeps its default name. Removing camera 2 renumbers cameras 3 and 4 and
// stores camera 4's name; undo must give the saved scene back exactly.
void buildRenumberScene() {
  TStageObject* second = camera(1);
  second->getCamera()->setRes(TDimension(1000, 500));
  second->getParam(TStageObject::T_X)->setDefaultValue(2.5);
  stage()
      ->getStageObject(TStageObjectId::CameraId(2), true)
      ->setName("Sheet camera 3");
  stage()->getStageObject(TStageObjectId::CameraId(3), true);
  TStageObject* child =
      stage()->getStageObject(TStageObjectId::PegbarId(1), true);
  child->setName("Camera child");
  child->setParent(TStageObjectId::CameraId(1));
  stage()->setCurrentPreviewCameraId(TStageObjectId::CameraId(1));
  TUndoManager::manager()->reset();
  TApp::instance()->getCurrentScene()->setDirtyFlag(false);
}

QJsonObject removeInput(const QJsonValue& camera, const QJsonValue& preview) {
  return {{"camera_id", camera},
          {"replacement", QJsonObject{{"preview", preview}}},
          {"children_policy", "reattach_to_parent"},
          {"report_frames", QJsonArray{0}}};
}

QJsonObject removeSecond() {
  LiveSheetTest::Session session;
  return session.write("live.camera.remove",
                       removeInput(handleOf(session, secondCamera),
                                   handleOf(session, "Camera4")));
}

void removeUndoIsExact(QJsonObject& probe) {
  buildRenumberScene();
  TStageObject* removed = camera(1);
  LiveSheetTest::OracleCase oracle("camera.remove.renumber");
  oracle.saveBefore();
  const QString before     = LiveSheetTest::savedDigest();
  const QJsonObject result = removeSecond();
  const QString after      = LiveSheetTest::savedDigest();
  oracle.saveRoute("live");
  probe["remove_result"] = result;
  require(
      result.value("cameras_renumbered").toInt() == 2 &&
          result.value("names_materialized").toInt() == 1 &&
          result.value("children_reattached").toArray().size() == 1 &&
          !camera(3) && camera(2)->getName() == "Camera4" &&
          stage()->getCurrentPreviewCameraId() == TStageObjectId::CameraId(2),
      "The live remove did not renumber, store names and replace");
  undoOnce();
  const bool exact = LiveSheetTest::savedDigest() == before;
  const bool same  = camera(1) == removed &&
                     camera(1)->getCamera()->getRes() == TDimension(1000, 500);
  TUndoManager::manager()->redo();
  const bool redone = LiveSheetTest::savedDigest() == after;
  undoOnce();
  probe["remove_undo_exact"]       = exact;
  probe["remove_undo_same_object"] = same;
  probe["remove_redo_exact"]       = redone;
  require(exact && same && redone,
          "Undo or redo of a renumbering live camera remove was not exact");
  oracle.finish("camera.remove",
                removeInput(reference(secondCamera), reference("Camera4")));
}

// NewCameraUndo's redo makes the new camera the current object (R-X2), so
// the editor's create is not the live route.
void newCameraRedoSetsCurrent(QJsonObject& probe) {
  TStageObjectCmd::addNewCamera(xsheetHandle(), currentObject());
  currentObject()->setObjectId(TStageObjectId::TableId);
  undoOnce();
  TUndoManager::manager()->redo();
  probe["new_camera_redo_sets_current"] =
      currentObject()->getObjectId() == TStageObjectId::CameraId(2);
  undoOnce();
  currentObject()->setObjectId(TStageObjectId::TableId);
}

// The schematic's copy and paste of camera 2 against the duplicate's
// setters: equal saved scenes would make the paste the oracle.
void pasteAgainstDuplicate(QJsonObject& probe) {
  const QString before = LiveSheetTest::savedDigest();
  editorDuplicate();
  const QString setters = LiveSheetTest::savedDigest();
  undoOnce();
  StageObjectsData data;
  data.storeObjects(
      {TStageObjectId::CameraId(1)}, LiveSheetTest::rootSheet(),
      StageObjectsData::eDoClone | StageObjectsData::eResetFxDagPositions);
  std::set<int> columns;
  std::list<int> splines;
  const std::vector<TStageObjectId> pasted = data.restoreObjects(
      columns, splines, LiveSheetTest::rootSheet(),
      StageObjectsData::eDoClone | StageObjectsData::eRebindReferences);
  require(pasted.size() == 1, "The camera paste made no camera");
  stage()->getStageObject(pasted.front(), false)->setName("Copy camera");
  const QString paste = LiveSheetTest::savedDigest();
  stage()->removeStageObject(pasted.front());
  probe["paste_equals_duplicate"] = paste == setters;
  probe["paste_id"] = QString::fromStdString(pasted.front().toString());
  require(LiveSheetTest::savedDigest() == before,
          "The paste probe did not restore the fixture");
}

void runCameraProbe() {
  QJsonObject probe;
  newCameraRedoSetsCurrent(probe);
  pasteAgainstDuplicate(probe);
  removeUndoIsExact(probe);
  std::cout << "mcp-live-camera P-LS8: "
            << QJsonDocument(probe).toJson(QJsonDocument::Compact).toStdString()
            << std::endl;
}

// ------------------------------------------------------------------ R-X5

// The person's current camera, removed: the current object becomes the
// table, the result reports context_reset, and undo gives the camera back.
void removedCurrentCameraFallsBack() {
  currentObject()->setObjectId(TStageObjectId::CameraId(1));
  LiveSheetTest::Session session;
  const QJsonObject result = session.write(
      "live.camera.remove", {{"camera_id", handleOf(session, secondCamera)},
                             {"children_policy", "refuse"}});
  require(currentObject()->getObjectId() == TStageObjectId::TableId &&
              result.contains("context_reset"),
          "Removing the current camera did not fall back to the table");
  undoOnce();
  currentObject()->setObjectId(TStageObjectId::TableId);
}

// The person's current camera, renumbered by a removal below it: the current
// object follows the camera to its new id, and back on undo.
void renumberedCurrentCameraFollows() {
  buildRenumberScene();
  currentObject()->setObjectId(TStageObjectId::CameraId(3));
  const QJsonObject result = removeSecond();
  // The person's target is the same camera under its new id: nothing fell
  // back, so the result reports no context_reset.
  require(currentObject()->getObjectId() == TStageObjectId::CameraId(2) &&
              !result.contains("context_reset"),
          "The current camera did not follow its renumbering");
  undoOnce();
  require(currentObject()->getObjectId() == TStageObjectId::CameraId(3),
          "Undo did not move the current camera back");
  freshFixture();
}

// QLT-05 #4: a step after the native change of a live camera create fails:
// one owned entry, one Undo restores the sheet.
void faultedCreateIsOneUndoableEntry() {
  Fixture fixture(0);
  require(fixture.edit.tool == "camera.create",
          "The faulted camera case is not the create");
  LiveSheetTest::faultedEditIsOneUndoableEntry(
      fixture.session, "camera", fixture.edit.tool, fixture.edit.live);
}

// W7CL-55: a step after the native change of a live camera update fails
// before its entry exists: the camera is restored and no entry is added.
void faultedUpdateIsRestored() {
  Fixture fixture(1);
  require(fixture.edit.tool == "camera.update",
          "The restored camera case is not the update");
  LiveSheetTest::faultedEditIsRestored(fixture.session, "camera",
                                       fixture.edit.tool, fixture.edit.live);
}

// W8-13: a step after the native change of a live camera create or duplicate
// fails before its entry exists: the camera is removed again and no entry is
// added.
void faultedCreateAndDuplicateAreRestored() {
  for (const char* tool : {"camera.create", "camera.duplicate"}) {
    int found = -1;
    for (int index = 0; found < 0; ++index) {
      Fixture probe(index);
      if (probe.edit.tool == tool) found = index;
    }
    Fixture fixture(found);
    LiveSheetTest::faultedEditIsRestored(
        fixture.session, "camera", tool,
        [&]() { return cases(fixture.session).at(found).live; });
  }
}

}  // namespace

void runNativeLiveCameraTests() {
  for (const char* tool : {"camera.create", "camera.update", "camera.select",
                           "camera.duplicate", "camera.remove"})
    require(Live::isDomainTool(QString("live.") + tool),
            "A live camera tool is missing from the catalog");
  settleFixture();
  // P-LS8 first: the exactness of a renumbering remove is the risk.
  runCameraProbe();
  freshFixture();
  const int tools = 5;
  for (int index = 0; index < tools; ++index) {
    oneEntryAndThreeWays(index);
    agentUndoOwnedOnly(index);
    staleRejected(index);
    busyWithCameraSettings(index);
    preferenceIndependent(index);
  }
  unchangedEditsAddNothing();
  refusals();
  removedCurrentCameraFallsBack();
  renumberedCurrentCameraFollows();
  faultedCreateIsOneUndoableEntry();
  faultedUpdateIsRestored();
  faultedCreateAndDuplicateAreRestored();
  sceneSwitch();
  std::cout << "mcp-live-camera-native: PASS" << std::endl;
}

namespace {

// The person's edit of the SDK journey (tools/mcp/fixtures/live-camera.mjs):
// a resolution change, with no undo, of the journey's camera.
void journeyPersonEdit() {
  TStageObjectTree* tree = stage();
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    TStageObject* object = tree->getStageObject(index);
    if (object->getName() != "Journey camera") continue;
    TCamera& target = *object->getCamera();
    target.setRes(TDimension(target.getRes().lx + 2, target.getRes().ly));
    xsheetHandle()->notifyXsheetChanged();
    return;
  }
  throw std::runtime_error("The camera journey's camera is missing");
}

}  // namespace

LivePhases liveCameraPhases() {
  return {{"camera-person-edit", journeyPersonEdit}};
}
