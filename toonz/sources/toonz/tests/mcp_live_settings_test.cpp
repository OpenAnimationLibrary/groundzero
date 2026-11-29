#include "tests/mcp_live_sheet_test.h"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QSaveFile>
#include <QTimer>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "automation_live_domains.h"
#include "automation_live_history.h"
#include "automation_scene_settings.h"
#include "iocommand.h"
#include "menubarcommandids.h"
#include "nativeuiintegrationtest.h"
#include "tapp.h"
#include "tests/mcp_live_sheet_fixture.h"
#include "toonz/preferences.h"
#include "toonz/sceneproperties.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectcmd.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonzqt/menubarcommand.h"
#include "toutputproperties.h"
#include "tundo.h"

// Slice S4 of the W4 live sheet contract: the proofs of R-O7 for
// live.scene.settings and live.scene.output.set on the sheet fixture, probe
// P-LS7 and SCN-09 #1 (two shots under different real preferences). The
// retry and modal cells are also the SDK journey's
// (tools/mcp/fixtures/live-settings.mjs).

namespace {

using GroundzeroAutomation::Error;
using LiveSheetTest::require;
namespace Live = GroundzeroAutomation::Live;

TSceneProperties& properties() {
  return *LiveSheetTest::scene()->getProperties();
}

TStageObject* cameraObject() {
  TStageObjectTree* tree = LiveSheetTest::rootSheet()->getStageObjectTree();
  return tree->getStageObject(tree->getCurrentCameraId(), false);
}

QJsonObject color(int r, int g, int b) {
  return {{"r", r}, {"g", g}, {"b", b}, {"a", 255}};
}

// What the settings windows send after a change (scenesettingspopup.cpp).
void notifyEditor() {
  TApp* app = TApp::instance();
  app->getCurrentScene()->notifySceneChanged();
  app->getCurrentXsheet()->getXsheet()->updateFrameCount();
  app->getCurrentXsheet()->notifyXsheetChanged();
}

// One case: the input (the same for the live and the detached tool: these
// tools take no handle) and the editor's route, the setters the settings
// windows call (D-LS-9).
struct Case final {
  QString tool;
  QJsonObject input;
  std::function<void()> editor;
};

const std::vector<Case>& cases() {
  static const std::vector<Case> result{
      {"scene.settings",
       {{"width_px", 1280},
        {"height_px", 720},
        {"width_in", 12.8},
        {"height_in", 7.2},
        {"frame_rate", 30},
        {"background_color", color(10, 20, 30)}},
       []() {
         // CameraSettingsPopup::onChanged (CameraSettingsWidget::getFields).
         TCamera* camera = cameraObject()->getCamera();
         camera->setSize(TDimensionD(12.8, 7.2));
         camera->setRes(TDimension(1280, 720));
         // SceneSettingsPopup::onFrameRateEditingFinished. The window sets
         // the output rate only; scene.settings sets the preview rate too,
         // and live follows the detached tool (D-LS-5).
         properties().getOutputProperties()->setFrameRate(30);
         LiveSheetTest::scene()->updateSoundColumnFrameRate();
         properties().getPreviewProperties()->setFrameRate(30);
         // SceneSettingsPopup::setBgColor.
         properties().setBgColor(TPixel32(10, 20, 30, 255));
         notifyEditor();
       }},
      {"scene.output.set",
       {{"apply_to", QJsonArray{"output"}},
        {"settings", QJsonObject{{"range", QJsonObject{{"kind", "frames"},
                                                       {"start_frame", 1},
                                                       {"end_frame", 4}}},
                                 {"step", 2},
                                 {"shrink", 2}}},
        {"column_filters_on_render", true}},
       []() {
         // OutputSettingsPopup::onFrameFldEditFinished, inside the fixture's
         // eight frames so the window does not clamp the range.
         TOutputProperties& output = *properties().getOutputProperties();
         output.setRange(1, 4, 2);
         TRenderSettings render = output.getRenderSettings();
         render.m_shrinkX = render.m_shrinkY = 2;
         output.setRenderSettings(render);
         // SceneSettingsPopup::onColorFilterOnRenderChanged.
         properties().enableColumnColorFilterOnRender(true);
         notifyEditor();
       }}};
  return result;
}

// Counts TSceneHandle::sceneChanged and TXsheetHandle::xsheetChanged while
// it lives, with what the editor's own slots send in reply to them.
class Signals final {
public:
  Signals() {
    m_scene  = QObject::connect(TApp::instance()->getCurrentScene(),
                                &TSceneHandle::sceneChanged,
                                [this]() { ++m_sceneCount; });
    m_xsheet = QObject::connect(TApp::instance()->getCurrentXsheet(),
                                &TXsheetHandle::xsheetChanged,
                                [this]() { ++m_xsheetCount; });
  }
  ~Signals() {
    QObject::disconnect(m_scene);
    QObject::disconnect(m_xsheet);
  }
  // "sceneChanged N, xsheetChanged M" since the last call.
  std::string take() {
    const std::string counts = "sceneChanged " + std::to_string(m_sceneCount) +
                               ", xsheetChanged " +
                               std::to_string(m_xsheetCount);
    m_sceneCount = m_xsheetCount = 0;
    return counts;
  }

private:
  QMetaObject::Connection m_scene, m_xsheet;
  int m_sceneCount = 0, m_xsheetCount = 0;
};

// The editor creates a column's stage object the first time a panel reads
// it, which a settings notification can cause; the cases start with every
// column's object made, as the editor's own panels leave a scene.
void materializeColumnObjects() {
  TXsheet* sheet = LiveSheetTest::rootSheet();
  for (int index = 0; index < sheet->getColumnCount(); ++index)
    sheet->getStageObjectTree()->getStageObject(TStageObjectId::ColumnId(index),
                                                true);
}

void clean() { TApp::instance()->getCurrentScene()->setDirtyFlag(false); }

// one_entry, notifications_once, same_edit_three_ways and the exact undo:
// the live edit is one owned entry; native undo and redo restore the saved
// scene exactly and notify once; the windows' setters give the same saved
// scene; the detached tool's comparison runs in
// ci-scripts/mcp_live_sheet_oracle.py.
void oneEntryAndThreeWays(const Case& edit) {
  materializeColumnObjects();
  LiveSheetTest::Session session;
  LiveSheetTest::OracleCase oracle(edit.tool);
  oracle.saveBefore();
  const QString before            = LiveSheetTest::savedDigest();
  const LiveSheetTest::History at = LiveSheetTest::history();
  // Settle the editor first: its first xsheetChanged after the fixture is
  // built switches the current level, whose palette switch sends four more
  // sceneChanged (TApp::updateXshLevel, invalidateIcons). The counts below
  // are then the edit's own. To be dropped at integration if the base's
  // buildSheetScene settles the scene.
  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  QApplication::processEvents();
  Signals spy;
  const QJsonObject result  = session.write("live." + edit.tool, edit.input);
  const QJsonObject history = result.value("history").toObject();
  if (!result.value("changed").toBool() ||
      !result.value("undo_entry_added").toBool() ||
      history.value("entries_added").toInt() != 1 ||
      history.value("entry_id").isNull() ||
      // An edit discards the redo branch an earlier case left; the cursor
      // moves by one.
      LiveSheetTest::history().index != at.index + 1)
    throw std::runtime_error(
        ("A live settings edit was not exactly one owned history entry: " +
         edit.tool + " " +
         QString::fromUtf8(
             QJsonDocument(result).toJson(QJsonDocument::Compact)))
            .toStdString());
  const std::string edited = spy.take();
  require(
      result.value("before_fingerprint") != result.value("after_fingerprint"),
      "A live settings edit kept its fingerprint");
  require(QJsonDocument(result).toJson(QJsonDocument::Compact).size() <= 4096,
          "A live settings receipt exceeds 4096 bytes");
  const QString after = LiveSheetTest::savedDigest();
  require(after != before, "A live settings edit changed nothing");
  oracle.saveRoute("live");
  // Each step is counted from a clean scene, as the edit is: the first
  // change of the dirty flag makes the editor's panels send more.
  clean();
  TUndoManager::manager()->undo();
  const std::string undoneSignals = spy.take();
  require(LiveSheetTest::savedDigest() == before,
          "Undo of a live settings edit was not exact");
  clean();
  TUndoManager::manager()->redo();
  const std::string redone = spy.take();
  require(LiveSheetTest::savedDigest() == after,
          "Redo of a live settings edit was not exact");
  TUndoManager::manager()->undo();
  const LiveSheetTest::History undone = LiveSheetTest::history();
  clean();
  spy.take();
  edit.editor();
  const std::string windows = spy.take();
  require(LiveSheetTest::history() == undone,
          "The settings windows' setters added a history entry");
  const QString editor = LiveSheetTest::savedDigest();
  oracle.saveRoute("editor");
  // The live redo writes the same fields; its undo brings the fixture back.
  TUndoManager::manager()->redo();
  TUndoManager::manager()->undo();
  require(LiveSheetTest::savedDigest() == before,
          "The live undo did not restore the fixture after the editor route");
  require(editor == after,
          "The settings windows and the live tool saved different scenes");
  // notifications_once (R-C4): the edit, its undo and its redo each send
  // what the settings windows send, counted with the editor's replies.
  if (edited != windows || undoneSignals != windows || redone != windows)
    throw std::runtime_error(
        "Live settings notifications differ from the "
        "settings windows': windows " +
        windows + "; edit " + edited + "; undo " + undoneSignals + "; redo " +
        redone);
  oracle.finish(edit.tool, edit.input);
}

// agent_undo_owned_only: the agent undoes its own head step, and is refused
// once the person's step is on top.
void agentUndoOwnedOnly(const Case& edit) {
  materializeColumnObjects();
  LiveSheetTest::Session session;
  const QString before     = LiveSheetTest::savedDigest();
  const QJsonObject result = session.write("live." + edit.tool, edit.input);
  const QString entry      = result["history"]["entry_id"].toString();
  const auto step          = [&](bool redo) {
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
          "Agent undo of a live settings edit was not exact");
  step(true);
  TStageObjectCmd::rename(TStageObjectId::PegbarId(0), "Person peg",
                          TApp::instance()->getCurrentXsheet());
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
          "The person's undo did not restore the fixture");
}

// W8-13: a step after the native change of a live settings edit fails before
// its entry exists: the settings are restored and no entry is added.
void faultedEditIsRestored(const Case& edit) {
  materializeColumnObjects();
  LiveSheetTest::Session session;
  LiveSheetTest::faultedEditIsRestored(session, "settings", edit.tool,
                                       edit.input);
}

// stale_rejected: the person's change in a settings window since the read
// makes the edit stale; nothing changes.
void staleRejected(const Case& edit) {
  materializeColumnObjects();
  LiveSheetTest::Session session;
  const QJsonObject params  = session.params(edit.input);
  const TPixel32 background = properties().getBgColor();
  properties().setBgColor(TPixel32(200, 100, 50, 255));
  TApp::instance()->getCurrentScene()->notifySceneChanged(false);
  require(session.refused("live." + edit.tool, params) == "stale_target",
          "A live settings edit after the person's change was not stale");
  properties().setBgColor(background);
  TApp::instance()->getCurrentScene()->notifySceneChanged(false);
}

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

struct Window final {
  const char* command;
  const char* className;
  QString reason;
};

const std::vector<Window>& windows() {
  static const std::vector<Window> result{
      {MI_SceneSettings, "SceneSettingsPopup", "scene_settings_open"},
      {MI_OutputSettings, "OutputSettingsPopup", "output_settings_open"},
      {MI_CameraSettings, "CameraSettingsPopup", "camera_settings_open"}};
  return result;
}

// busy: each open settings window refuses the tool with its reason before
// any change (D-LS-16; P-LS7 keeps the reasons, see
// amendment-w4-live-sheet-1).
void busyWindows(const Case& edit) {
  for (const Window& window : windows()) {
    LiveSheetTest::Session session;
    trigger(window.command);
    QWidget* open = visibleNamed(window.className);
    require(open, "A settings window did not open");
    const QJsonObject params        = session.params(edit.input);
    const QString digest            = LiveSheetTest::savedDigest();
    const LiveSheetTest::History at = LiveSheetTest::history();
    QString refusal;
    try {
      Live::runDomainTool(session.state(), "live." + edit.tool, params);
    } catch (const Error& error) {
      // The output settings window holds a camera settings widget, so it
      // also holds camera_settings_open.
      refusal =
          error.code + ":" +
          error.details.value("reasons").toVariant().toStringList().join(",");
    }
    open->close();
    QApplication::processEvents();
    if (!refusal.startsWith("gui_busy:") || !refusal.contains(window.reason) ||
        LiveSheetTest::savedDigest() != digest ||
        !(LiveSheetTest::history() == at))
      throw std::runtime_error(
          ("An open settings window did not make the live edit gui_busy "
           "with nothing changed: " +
           window.reason + " gave '" + refusal + "'")
              .toStdString());
  }
}

// R-U4 and the detached tool's refusals: an edit to the current values adds
// nothing; a locked output camera is `locked`; a bad block list is
// invalid_params; none of them changes anything.
void unchangedAndRefused() {
  materializeColumnObjects();
  LiveSheetTest::Session session;
  const LiveSheetTest::History at = LiveSheetTest::history();
  const double fps = properties().getOutputProperties()->getFrameRate();
  const QJsonObject same =
      session.write("live.scene.settings", {{"frame_rate", fps}});
  int first = 0, last = -1, step = 1;
  properties().getOutputProperties()->getRange(first, last, step);
  const QJsonObject sameOutput = session.write(
      "live.scene.output.set", {{"apply_to", QJsonArray{"output"}},
                                {"settings", QJsonObject{{"step", step}}}});
  require(!same.value("changed").toBool() &&
              !sameOutput.value("changed").toBool() &&
              sameOutput.value("changed_fields").toArray().isEmpty() &&
              LiveSheetTest::history() == at,
          "A live settings edit that changes nothing added a history entry");
  cameraObject()->lock(true);
  const QString locked = session.refused("live.scene.settings",
                                         session.params({{"width_px", 640}}));
  cameraObject()->lock(false);
  require(locked == "locked", "A locked output camera was not locked");
  require(
      session.refused(
          "live.scene.output.set",
          session.params({{"apply_to", QJsonArray{"output", "output"}},
                          {"settings", QJsonObject{{"step", 3}}}})) ==
              "invalid_params" &&
          session.refused("live.scene.output.set",
                          session.params({{"apply_to", QJsonArray{"output"}},
                                          {"sync_color_settings", true}})) ==
              "invalid_params",
      "A live output edit did not refuse what the detached tool refuses");
}

// scene_switch: an edit read in one scene epoch is refused after the scene
// is replaced; nothing changes in the new scene.
void sceneSwitch() {
  LiveSheetTest::Session session;
  const QJsonObject params = session.params(cases().front().input);
  QString error;
  require(resetNativeUiIntegrationScene(&error), error.toUtf8().constData());
  LiveSheetTest::buildSheetScene();
  require(session.refused("live.scene.settings", params) == "scene_changed",
          "A live settings edit across a scene switch was not scene_changed");
}

QString fixturePath(const QString& relative) {
  const QString path = QDir::current().filePath("mcp-live/" + relative);
  require(QDir().mkpath(QFileInfo(path).absolutePath()),
          "Cannot create a settings test folder");
  return path;
}

// Fails the run instead of hanging when a native command opens a modal.
class ModalWatch final {
public:
  explicit ModalWatch(const char* what) {
    QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [what]() {
      if (QApplication::activeModalWidget()) {
        std::cerr << "mcp-live-settings: a modal opened during " << what
                  << std::endl;
        qFatal("mcp-live-settings: unexpected modal");
      }
    });
    m_timer.start(200);
  }

private:
  QTimer m_timer;
};

// reopen: the agent's settings are saved with the scene and read back after
// the editor reopens it; a write read before the reopen is scene_changed,
// and a new read writes again.
void reopen() {
  materializeColumnObjects();
  LiveSheetTest::Session session;
  session.write("live.scene.settings", {{"frame_rate", 12}});
  const QJsonObject stale = session.params({{"frame_rate", 15}});
  const TFilePath path    = LiveSheetTest::scene()->decodeFilePath(
      TFilePath("+scenes/live-settings-reopen.tnz"));
  require(QDir().mkpath(path.getParentDir().getQString()),
          "Cannot create the project scene folder");
  LiveSheetTest::scene()->saveCopy(path);
  TApp::instance()->getCurrentScene()->setDirtyFlag(false);
  {
    ModalWatch watch("reopen");
    require(IoCmd::loadScene(path, false, false),
            "The editor did not reopen the saved scene");
  }
  require(session.refused("live.scene.settings", stale) == "scene_changed",
          "A live settings edit read before the reopen was not refused");
  LiveSheetTest::Session reopened;
  const QJsonObject snapshot = reopened.inspect();
  require(snapshot["scene"]["fps"].toDouble() == 12,
          "The reopened scene lost the agent's frame rate");
  const QJsonObject again =
      reopened.write("live.scene.settings", {{"frame_rate", 15}});
  require(again["history"]["entries_added"].toInt() == 1,
          "A live settings edit after the reopen was not one entry");
}

// The settings the two tools set, as a reopened scene file holds them.
QJsonObject savedSettings(const QString& path) {
  ToonzScene saved;
  saved.loadNoResources(TFilePath(path.toStdWString()));
  TSceneProperties& stored = *saved.getProperties();
  const auto block         = [](TOutputProperties& output) {
    const auto read =
        GroundzeroAutomation::SceneShared::readOutputBlock(output);
    return QJsonObject{{"first", read.first}, {"last", read.last},
                       {"step", read.step},   {"shrink", read.shrink},
                       {"bpp", read.bpp},     {"aspect", read.aspect},
                       {"ratio", read.ratio}, {"fps", output.getFrameRate()}};
  };
  const TCamera* camera =
      saved.getXsheet()->getStageObjectTree()->getCurrentCamera();
  const TPixel32 background = stored.getBgColor();
  return {{"output", block(*stored.getOutputProperties())},
          {"preview", block(*stored.getPreviewProperties())},
          {"sync", stored.getPreviewProperties()->isColorSettingsSynced()},
          {"filters", stored.isColumnColorFilterOnRenderEnabled()},
          {"background",
           QJsonArray{background.r, background.g, background.b, background.m}},
          {"camera", QJsonArray{camera->getRes().lx, camera->getRes().ly,
                                camera->getSize().lx, camera->getSize().ly}}};
}

struct PreferenceSet final {
  bool pixelsOnly;
  int pathAlias;
  QString linear, camera;
};

void applyPreferences(const PreferenceSet& set) {
  Preferences* preferences = Preferences::instance();
  preferences->setValue(pixelsOnly, set.pixelsOnly);
  preferences->setValue(pathAliasPriority, set.pathAlias);
  preferences->setValue(linearUnits, set.linear);
  preferences->setValue(cameraUnits, set.camera);
}

// SCN-09 #1 and preference_independent: two shots made by the editor's New
// Scene under different real preferences, then the same explicit live
// settings and output edits, save the same settings.
void twoShotsUnderRealPreferences() {
  Preferences* preferences = Preferences::instance();
  const PreferenceSet saved{preferences->getPixelsOnly(),
                            preferences->getIntValue(pathAliasPriority),
                            preferences->getStringValue(linearUnits),
                            preferences->getStringValue(cameraUnits)};
  const PreferenceSet sets[] = {
      {false, Preferences::ProjectFolderAliases, "inch", "inch"},
      {true, Preferences::SceneFolderAlias, "mm", "pixel"}};
  QJsonArray shots;
  for (const PreferenceSet& set : sets) {
    applyPreferences(set);
    QString error;
    require(resetNativeUiIntegrationScene(&error), error.toUtf8().constData());
    LiveSheetTest::buildSheetScene();
    materializeColumnObjects();
    LiveSheetTest::Session session;
    session.write("live.scene.settings",
                  {{"width_px", 1024},
                   {"height_px", 768},
                   {"width_in", 10.24},
                   {"height_in", 7.68},
                   {"frame_rate", 25},
                   {"background_color", color(40, 50, 60)}});
    session.write(
        "live.scene.output.set",
        {{"apply_to", QJsonArray{"output", "preview"}},
         {"settings",
          QJsonObject{{"range", QJsonObject{{"kind", "frames"},
                                            {"start_frame", 2},
                                            {"end_frame", 6}}},
                      {"step", 1},
                      {"shrink", 1},
                      {"bpp", 64},
                      {"aspect_export", QJsonObject{{"mode", "none"}}}}},
         {"sync_color_settings", false},
         {"column_filters_on_render", false}});
    const QString path =
        fixturePath(QString("settings-shots/shot-%1.tnz").arg(shots.size()));
    LiveSheetTest::scene()->saveCopy(TFilePath(path.toStdWString()));
    shots.append(savedSettings(path));
  }
  applyPreferences(saved);
  require(shots.at(0) == shots.at(1),
          "Two shots under different preferences saved different settings");
  require(shots.at(0)["output"]["fps"].toDouble() == 25 &&
              shots.at(0)["camera"].toArray().at(0).toInt() == 1024,
          "The shots did not save the explicit settings");
}

// P-LS7: with each settings window open, a change and its notifications as
// the live edit sends them; then the window's own field handler runs. A
// window that re-read the scene writes nothing back. The camera window is
// also asked to reload under the pixels-only preference. Recorded in
// mcp-live/settings-probes.json; the busy reasons stay (amendment).
QJsonObject windowReload(const Window& window, const QString& handler,
                         const std::function<void()>& change,
                         const std::function<bool()>& kept) {
  trigger(window.command);
  QWidget* open = visibleNamed(window.className);
  require(open, "A settings window did not open for the probe");
  change();
  notifyEditor();
  const QString changed = LiveSheetTest::savedDigest();
  const bool invoked =
      QMetaObject::invokeMethod(open, handler.toLatin1().constData());
  const bool same = LiveSheetTest::savedDigest() == changed;
  const QJsonObject result{{"handler_invoked", invoked},
                           {"change_kept", kept()},
                           {"handler_wrote_nothing", same}};
  open->close();
  QApplication::processEvents();
  return result;
}

void popupReloadProbe() {
  QJsonObject probes;
  TOutputProperties& output     = *properties().getOutputProperties();
  probes["scene_settings_open"] = windowReload(
      windows().at(0), "onFrameRateEditingFinished",
      [&]() { output.setFrameRate(18); },
      [&]() { return output.getFrameRate() == 18; });
  probes["output_settings_open"] = windowReload(
      windows().at(1), "onFrameFldEditFinished",
      [&]() { output.setRange(1, 3, 1); },
      [&]() {
        int first = 0, last = -1, step = 1;
        output.getRange(first, last, step);
        return first == 1 && last == 3;
      });
  TCamera* camera                = cameraObject()->getCamera();
  probes["camera_settings_open"] = windowReload(
      windows().at(2), "onChanged",
      [&]() { camera->setRes(TDimension(800, 600)); },
      [&]() { return camera->getRes() == TDimension(800, 600); });
  Preferences* preferences = Preferences::instance();
  const bool pixels        = preferences->getPixelsOnly();
  preferences->setValue(pixelsOnly, true);
  camera->setSize(TDimensionD(3, 3));
  trigger(MI_CameraSettings);
  QWidget* open = visibleNamed("CameraSettingsPopup");
  require(open, "The camera settings window did not open for the probe");
  notifyEditor();
  probes["camera_reload_writes_under_pixels_only"] =
      camera->getSize() != TDimensionD(3, 3);
  open->close();
  QApplication::processEvents();
  preferences->setValue(pixelsOnly, pixels);
  QSaveFile file(fixturePath("settings-probes.json"));
  const QByteArray bytes = QJsonDocument(probes).toJson();
  require(file.open(QIODevice::WriteOnly) &&
              file.write(bytes) == bytes.size() && file.commit(),
          "Cannot write the settings probe evidence");
  QString error;
  require(resetNativeUiIntegrationScene(&error), error.toUtf8().constData());
  LiveSheetTest::buildSheetScene();
}

}  // namespace

namespace {

void runSettingsCases() {
  for (const char* tool : {"scene.settings", "scene.output.set"})
    require(Live::isDomainTool(QString("live.") + tool),
            "A live settings tool is missing from the catalog");
  for (const Case& edit : cases()) {
    oneEntryAndThreeWays(edit);
    agentUndoOwnedOnly(edit);
    staleRejected(edit);
    busyWindows(edit);
    faultedEditIsRestored(edit);
  }
  unchangedAndRefused();
  popupReloadProbe();
  twoShotsUnderRealPreferences();
  reopen();
  sceneSwitch();
}

}  // namespace

void runNativeLiveSettingsTests() {
  // An unexpected refusal carries its code and details into the failure.
  try {
    runSettingsCases();
  } catch (const Error& error) {
    throw std::runtime_error(
        QString("live settings: %1: %2 %3")
            .arg(error.code, error.message,
                 QString::fromUtf8(QJsonDocument(error.details)
                                       .toJson(QJsonDocument::Compact)))
            .toStdString());
  }
}

namespace {

// The person's change in the scene settings window the SDK journey's stale
// case makes (tools/mcp/fixtures/live-settings.mjs): the background flips
// between two colors.
void journeyPersonEdit() {
  const TPixel32 first(201, 202, 203, 255);
  properties().setBgColor(properties().getBgColor() == first
                              ? TPixel32(204, 205, 206, 255)
                              : first);
  TApp::instance()->getCurrentScene()->notifySceneChanged();
}

void journeyWindowOpen() { trigger(MI_SceneSettings); }

void journeyWindowClose() {
  QWidget* open = visibleNamed("SceneSettingsPopup");
  require(open, "The scene settings window is not open");
  open->close();
  QApplication::processEvents();
}

}  // namespace

LivePhases liveSettingsPhases() {
  return {{"settings-person-edit", journeyPersonEdit},
          {"settings-window-open", journeyWindowOpen},
          {"settings-window-close", journeyWindowClose}};
}
