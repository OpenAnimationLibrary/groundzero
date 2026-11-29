#include "tests/mcp_live_sheet_test.h"

#include <QAction>
#include <QApplication>
#include <QElapsedTimer>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QJsonDocument>
#include <QMainWindow>
#include <QMouseEvent>
#include <QSaveFile>
#include <QDir>
#include <functional>
#include <iostream>
#include <stdexcept>

#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_domains.h"
#include "automation_live_history.h"
#include "automation_live_sheet.h"
#include "automation_live_sheet_undo.h"
#include "automation_schema_check.h"
#include "menubarcommandids.h"
#include "nativeuiintegrationtest.h"
#include "tapp.h"
#include "tdoubleparam.h"
#include "tests/mcp_live_sheet_fixture.h"
#include "toonz/childstack.h"
#include "toonz/sceneproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "toonzqt/menubarcommand.h"
#include "toonzqt/schematicnode.h"
#include "toutputproperties.h"
#include "tundo.h"
#include "xshcellviewer.h"
#include "xsheetviewer.h"

namespace {

using GroundzeroAutomation::Error;
using LiveSheetTest::require;
namespace Live = GroundzeroAutomation::Live;

QJsonObject probes;

QString errorCode(const std::function<void()>& action) {
  try {
    action();
  } catch (const Error& error) {
    return error.code;
  }
  return {};
}

// ------------------------------------------------------- input projection

// Every detached tool the S2 to S6 slices mirror, with the narrowing the
// contract names (D-LS-18).
const QStringList& mirroredTools() {
  static const QStringList tools{
      "cells.set",          "cells.insert",     "cells.remove",
      "cells.replace",      "cells.retime",     "column.create",
      "column.delete",      "column.move",      "column.update",
      "column.duplicate",   "scene.settings",   "scene.output.set",
      "object.create",      "object.rename",    "object.parent",
      "object.delete",      "object.group",     "object.pivot.set",
      "object.handles.set", "camera.create",    "camera.update",
      "camera.select",      "camera.duplicate", "camera.remove"};
  return tools;
}

QJsonObject projected(const QString& tool,
                      const QList<Live::SchemaNarrowing>& narrowing) {
  return Live::projectInput(
      Live::detachedDescriptor(tool).value("inputSchema").toObject(),
      narrowing);
}

void projectionKeepsTheDetachedInput() {
  const QStringList live{"instance_id", "scene_epoch", "operation_id",
                         "expected_fingerprint"};
  for (const QString& tool : mirroredTools()) {
    const QJsonObject schema     = projected(tool, {});
    const QJsonObject properties = schema.value("properties").toObject();
    for (const char* dropped :
         {"document_id", "expected_revision", "sheet_path"})
      require(!properties.contains(dropped) &&
                  !schema.value("required").toArray().contains(dropped),
              "A projected live input kept a detached document field");
    for (const QString& field : live)
      require(properties.contains(field) &&
                  schema.value("required").toArray().contains(field),
              "A projected live input lacks a live write field");
    require(properties.value("operation_id").toObject().contains("pattern"),
            "The live operation_id did not replace the detached one");
  }
  for (const Live::SheetTool& tool : Live::sheetTools())
    require(Live::domainCatalog().contains(Live::sheetDescriptor(tool)),
            "The domain catalog does not list a sheet tool");
}

// A live twin drops a detached kind or property it does not qualify: the
// value leaves the enumeration, the property leaves the object and its
// required list, and the alternative leaves the oneOf; naming what the
// detached input lacks, or emptying an enumeration or a oneOf, is refused.
void narrowingRemovesValuesAndProperties() {
  const QJsonObject parent =
      projected("object.parent",
                {{{"placement_policy"}, "enum", 0, {"preserve_world"}},
                 {{}, "properties", 0, {"world_policy", "parent_handle"}}});
  require(parent["properties"]["placement_policy"]["enum"].toArray() ==
              QJsonArray{"preserve_local"},
          "object.parent placement_policy kept preserve_world");
  const QJsonObject properties = parent["properties"].toObject();
  require(!properties.contains("world_policy") &&
              !properties.contains("parent_handle") &&
              properties.contains("placement_policy"),
          "object.parent kept a dropped property or lost a kept one");
  require(parent["required"].toArray().contains("placement_policy"),
          "Dropping properties changed an unrelated required field");
  const auto refused = [](const QList<Live::SchemaNarrowing>& narrowing,
                          const char* message) {
    require(errorCode([&]() { projected("object.parent", narrowing); }) ==
                "native_error",
            message);
  };
  refused({{{"placement_policy"}, "enum", 0, {"teleport"}}},
          "Removing a value the enumeration lacks was accepted");
  refused(
      {{{"placement_policy"}, "enum", 0, {"preserve_local", "preserve_world"}}},
      "Emptying an enumeration was accepted");
  refused({{{}, "properties", 0, {"no_such_field"}}},
          "Dropping a property the object lacks was accepted");
  const QJsonObject pegOnly =
      projected("object.parent", {{{"parent_handle"}, "oneOf", 0, {"hook"}}});
  const QJsonArray kept =
      pegOnly["properties"]["parent_handle"]["oneOf"].toArray();
  require(kept.size() == 1 &&
              kept[0]["properties"]["kind"]["const"] == "peg_hole",
          "object.parent parent_handle kept the hook alternative");
  refused({{{"parent_handle"}, "oneOf", 0, {"skeleton"}}},
          "Removing an alternative the oneOf lacks was accepted");
  refused({{{"parent_handle"}, "oneOf", 0, {"peg_hole", "hook"}}},
          "Emptying a oneOf was accepted");
}

void narrowingOnlyNarrows() {
  const QJsonObject set =
      projected("cells.set", {{{"columns"}, "maxItems", 16}});
  require(set["properties"]["columns"]["maxItems"].toInt() == 16,
          "cells.set columns were not narrowed to 16");
  const QJsonObject replace =
      projected("cells.replace", {{{"mapping", "pairs"}, "maxItems", 256}});
  const QJsonArray choices =
      replace["properties"]["mapping"]["oneOf"].toArray();
  bool narrowed = false;
  for (const QJsonValue& choice : choices)
    narrowed |= choice["properties"]["pairs"]["maxItems"].toInt() == 256;
  require(narrowed, "A narrowing inside oneOf was not applied");
  require(errorCode([]() {
            projected("cells.set", {{{"columns"}, "maxItems", 100000}});
          }) == "native_error",
          "A widening narrowing was accepted");
  require(errorCode([]() {
            projected("cells.set", {{{"no_such_field"}, "maxItems", 1}});
          }) == "native_error",
          "A narrowing that matches nothing was accepted");
  require(errorCode([]() { Live::detachedDescriptor("cells.nothing"); }) ==
              "native_error",
          "An unknown detached tool was accepted");
  narrowingRemovesValuesAndProperties();
  QJsonObject input{{"instance_id", "00000000-0000-4000-8000-000000000001"},
                    {"scene_epoch", "1"},
                    {"operation_id", "00000000-0000-4000-8000-000000000002"},
                    {"expected_fingerprint", QString(64, 'a')},
                    {"overwrite", true},
                    {"columns", QJsonArray{}}};
  require(errorCode([&]() {
            GroundzeroAutomation::validate(input, set, "params", 0);
          }) == "invalid_params",
          "The projected schema accepted an empty columns list");
  input["document_id"] = "document_1";
  require(errorCode([&]() {
            GroundzeroAutomation::validate(input, set, "params", 0);
          }) == "invalid_params",
          "The projected schema accepted a detached document_id");
}

// ------------------------------------------------------ snapshot sections

QJsonObject column(const QJsonObject& snapshot, int index) {
  for (const QJsonValue& value : snapshot.value("columns").toArray())
    if (value["index"].toInt() == index) return value.toObject();
  throw std::runtime_error("The snapshot lacks a fixture column");
}

QJsonObject stageNamed(const QJsonObject& snapshot, const QString& name) {
  for (const QJsonValue& value : snapshot.value("stage_objects").toArray())
    if (value["name"].toString() == name) return value.toObject();
  throw std::runtime_error("The snapshot lacks a fixture stage object");
}

QJsonObject run(int start, int length, const QString& level, int drawing) {
  return {{"start", start},
          {"length", length},
          {"level_id", level},
          {"drawing_id", QJsonObject{{"number", drawing}, {"suffix", ""}}}};
}

void exposureRuns(LiveSheetTest::Session& session) {
  const QJsonObject snapshot = session.inspect();
  const QString level =
      snapshot.value("levels").toArray().at(0)["level_id"].toString();
  require(column(snapshot, 0).value("exposures").toArray() ==
              QJsonArray{run(0, 2, level, 1), run(2, 1, level, 2),
                         run(5, 3, level, 3)},
          "Column 0's exposures are not its three runs");
  require(column(snapshot, 1).value("exposures").toArray() ==
              QJsonArray{run(0, 6, level, 1)},
          "Column 1's hold is not one run");
  require(snapshot.value("unsupported").toArray().isEmpty(),
          "The sheet fixture is outside the qualified profile");
  auto* level0 = LiveSheetTest::rootSheet()->getCell(0, 0).getSimpleLevel();
  for (int row = 0; row < 5000; ++row)
    LiveSheetTest::rootSheet()->setCell(row, 2, TXshCell(level0, TFrameId(1)));
  require(column(session.inspect(), 2).value("exposures").toArray().size() == 1,
          "A 5000-row hold is not one run");
  for (int row = 0; row < 1100; ++row)
    LiveSheetTest::rootSheet()->setCell(
        row, 2, TXshCell(level0, TFrameId(1 + row % 2)));
  require(errorCode([&]() { session.inspect(); }) == "resource_limit",
          "More than 1024 exposure runs did not refuse the inspection");
  LiveSheetTest::rootSheet()->removeColumn(2);
}

// R-S3: each new section is inside the document fingerprint.
void sectionsAreFingerprinted(LiveSheetTest::Session& session) {
  TXsheet* sheet               = LiveSheetTest::rootSheet();
  TSceneProperties& properties = *LiveSheetTest::scene()->getProperties();
  auto* tree                   = sheet->getStageObjectTree();
  auto* peg = tree->getStageObject(TStageObjectId::PegbarId(0), false);
  const std::vector<std::pair<std::function<void()>, std::function<void()>>>
      changes{
          {[&]() { sheet->getColumn(0)->setOpacity(128); },
           [&]() { sheet->getColumn(0)->setOpacity(255); }},
          {[&]() { sheet->getColumn(1)->setCamstandVisible(false); },
           [&]() { sheet->getColumn(1)->setCamstandVisible(true); }},
          {[&]() { properties.getOutputProperties()->setRange(1, 3, 1); },
           [&]() { properties.getOutputProperties()->setRange(0, -1, 1); }},
          {[&]() { properties.setBgColor(TPixel32(10, 20, 30, 255)); },
           [&, color = properties.getBgColor()]() {
             properties.setBgColor(color);
           }},
          {[&]() { peg->setGroupId(7); }, [&]() { peg->removeFromAllGroup(); }},
          {[&]() {
             tree->setCurrentPreviewCameraId(TStageObjectId::CameraId(1));
           },
           [&, id = tree->getCurrentPreviewCameraId()]() {
             tree->setCurrentPreviewCameraId(id);
           }}};
  for (const auto& change : changes) {
    const QString before =
        session.inspect().value("document_fingerprint").toString();
    change.first();
    require(
        session.inspect().value("document_fingerprint").toString() != before,
        "A sheet snapshot section is outside the document fingerprint");
    change.second();
  }
  const QJsonObject snapshot = session.inspect();
  const QJsonObject camera   = stageNamed(snapshot, "Sheet camera 2");
  require(camera.contains("x_prevalence") && camera.contains("interest_rect"),
          "A camera lacks its full TCamera fields");
  const QJsonObject pegRecord = stageNamed(snapshot, "Sheet peg");
  require(pegRecord.value("group_stack")["ids"].toArray().isEmpty(),
          "A restored group stack is not empty");
  require(
      snapshot.value("camera_roles")["output_camera_id"].isString() &&
          snapshot.value("scene_properties")["output"]["frame_rate"].isDouble(),
      "The camera roles or scene properties are missing");
}

void setEaseKeys(TDoubleParam* curve) {
  curve->clearKeyframes();
  for (int frame : {0, 10}) {
    TDoubleKeyframe key(frame, frame);
    key.m_type       = TDoubleKeyframe::EaseInOut;
    key.m_isKeyframe = true;
    key.m_step       = 2;
    curve->setKeyframe(key);
  }
}

// AM-LS-2: detached key kinds keep the scene qualified.
void readableCurveProfile(LiveSheetTest::Session& session) {
  auto* peg = LiveSheetTest::rootSheet()->getStageObjectTree()->getStageObject(
      TStageObjectId::PegbarId(0), false);
  TDoubleParam* curve = peg->getParam(TStageObject::T_Y);
  setEaseKeys(curve);
  const QJsonObject snapshot = session.inspect();
  require(snapshot.value("unsupported").toArray().isEmpty(),
          "Ease keys with step 2 left the qualified profile");
  // The core follows the detached cycle policy (stageChannelCyclePolicy): a
  // base channel may cycle; its own scene test covers the path position.
  curve->enableCycle(true);
  require(session.inspect()["unsupported"].toArray().isEmpty(),
          "A cycle on a base stage channel left the qualified profile");
  curve->enableCycle(false);
  curve->clearKeyframes();
}

// ---------------------------------------------------------------- admission

QJsonObject anyWrite(LiveSheetTest::Session& session) {
  return session.params({});
}

void admissionOrder(LiveSheetTest::Session& session) {
  const auto admit = [&](const QJsonObject& params,
                         const QStringList& reasons = {}) {
    return errorCode(
        [&]() { Live::admitSheetWrite(session.state(), reasons, params); });
  };
  const LiveSheetTest::History before = LiveSheetTest::history();
  const QString digest                = LiveSheetTest::savedDigest();
  require(admit(anyWrite(session)).isEmpty(),
          "A fresh sheet write was not admitted");
  QJsonObject params    = anyWrite(session);
  params["scene_epoch"] = "999999";
  require(admit(params) == "scene_changed", "A retired epoch was admitted");
  params = anyWrite(session);
  LiveSheetTest::rootSheet()->getColumn(0)->setOpacity(100);
  require(admit(params) == "stale_target",
          "A write after the person's change was not stale");
  LiveSheetTest::rootSheet()->getColumn(0)->setOpacity(255);
  auto* peg = LiveSheetTest::rootSheet()->getStageObjectTree()->getStageObject(
      TStageObjectId::PegbarId(0), false);
  // A cycle on the path position is outside the profile (the detached
  // cycle policy); one on a base channel is not.
  peg->getParam(TStageObject::T_Path)->setValue(0, 1);
  peg->getParam(TStageObject::T_Path)->enableCycle(true);
  require(admit(anyWrite(session)) == "unsupported_target",
          "A scene outside the profile was admitted");
  peg->getParam(TStageObject::T_Path)->enableCycle(false);
  peg->getParam(TStageObject::T_Path)->clearKeyframes();
  require(admit(anyWrite(session), {"no_such_reason"}) == "native_error",
          "An unknown busy reason was accepted");
  require(LiveSheetTest::history() == before &&
              LiveSheetTest::savedDigest() == digest,
          "Admission changed the scene or the history");
}

// --------------------------------------------- busy reasons (probe P-LS10)

void trigger(const char* command) {
  QAction* action = CommandManager::instance()->getAction(command, false);
  require(action, "A native window command is missing");
  action->trigger();
  QApplication::processEvents();
}

template <typename T>
T* visibleWidget() {
  for (QWidget* widget : QApplication::allWidgets())
    if (auto* found = qobject_cast<T*>(widget))
      if (found->isVisible()) return found;
  return nullptr;
}

QWidget* visibleNamed(const char* className) {
  for (QWidget* widget : QApplication::allWidgets())
    if (widget->isVisible() && widget->inherits(className)) return widget;
  return nullptr;
}

void mouse(QWidget* target, QEvent::Type type, const QPoint& at) {
  const Qt::MouseButtons held =
      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
  QMouseEvent event(type, at, target->mapToGlobal(at), Qt::LeftButton, held,
                    Qt::NoModifier);
  QApplication::sendEvent(target, &event);
}

// Closes a window the test opened, never the editor's main window (a docked
// panel's window is the main window).
void closeFloating(QWidget* widget) {
  if (widget->window() != TApp::instance()->getMainWindow())
    widget->window()->close();
}

bool detected(const QString& reason) {
  return Live::sheetBusyReasons({reason}) == QStringList{reason};
}

void xsheetDrag(const char* command, const QString& name) {
  trigger(command);
  auto* viewer = visibleWidget<XsheetViewer>();
  require(viewer, "No visible Xsheet or Timeline viewer");
  auto* cells = viewer->findChild<XsheetGUI::CellArea*>();
  require(cells, "The viewer has no cell area");
  require(!detected("xsheet_drag"), "xsheet_drag held before the press");
  const QPoint at = viewer->positionToXY(CellPosition(1, 0)) + QPoint(4, 4);
  mouse(cells, QEvent::MouseButtonPress, at);
  const bool during = viewer->getDragTool() && detected("xsheet_drag");
  mouse(cells, QEvent::MouseButtonRelease, at);
  probes[name] =
      QJsonObject{{"drag_tool_during_press", during},
                  {"cleared_after_release", !detected("xsheet_drag")}};
  require(during && !detected("xsheet_drag"),
          "A cell press drag was not seen as xsheet_drag");
  auto* field = viewer->findChild<XsheetGUI::RenameCellField*>();
  require(field, "The viewer has no cell rename field");
  field->showInRowCol(1, 0);
  const bool open = detected("cell_editor_open");
  field->hide();
  probes[name + "_rename"] = open;
  require(open && !detected("cell_editor_open"),
          "An open cell rename field was not seen as cell_editor_open");
  closeFloating(viewer);
}

void schematicDrag() {
  trigger(MI_OpenSchematic);
  QGraphicsView* view = nullptr;
  for (QWidget* widget : QApplication::allWidgets())
    if (widget->isVisible() && widget->inherits("SchematicSceneViewer"))
      view = qobject_cast<QGraphicsView*>(widget);
  require(view && view->scene(), "No visible schematic");
  SchematicNode* node = nullptr;
  for (QGraphicsItem* item : view->scene()->items())
    if ((node = dynamic_cast<SchematicNode*>(item))) break;
  require(node, "The schematic shows no node");
  view->centerOn(node);
  const QPoint at = view->mapFromScene(node->sceneBoundingRect().center());
  mouse(view->viewport(), QEvent::MouseButtonPress, at);
  const bool during = detected("schematic_drag");
  mouse(view->viewport(), QEvent::MouseButtonRelease, at);
  probes["schematic"] =
      QJsonObject{{"grabbed_during_press", during},
                  {"cleared_after_release", !detected("schematic_drag")}};
  require(during && !detected("schematic_drag"),
          "A schematic node press was not seen as schematic_drag");
  closeFloating(view);
}

void settingsWindows(LiveSheetTest::Session& session) {
  const std::vector<std::tuple<const char*, const char*, QString>> windows{
      {MI_SceneSettings, "SceneSettingsPopup", "scene_settings_open"},
      {MI_OutputSettings, "OutputSettingsPopup", "output_settings_open"},
      {MI_CameraSettings, "CameraSettingsPopup", "camera_settings_open"}};
  QJsonObject seen;
  for (const auto& [command, className, reason] : windows) {
    require(!detected(reason), "A settings reason held before its window");
    trigger(command);
    QWidget* window = visibleNamed(className);
    require(window && detected(reason), "An open settings window was missed");
    const QJsonObject params = anyWrite(session);
    QString refusal;
    try {
      Live::admitSheetWrite(session.state(), {reason}, params);
    } catch (const Error& error) {
      refusal = error.code + ":" +
                error.details.value("reasons").toArray().at(0).toString();
    }
    window->close();
    seen[reason] = refusal;
    require(refusal == "gui_busy:" + reason && !detected(reason),
            "An open settings window did not make the write gui_busy");
  }
  probes["settings_windows"] = seen;
}

// R-O8 is the core's; the probe records what the editor's sub-xsheet state
// does to the live root sheet (reported, see the w4-sheet report).
void subSheetState(LiveSheetTest::Session& session) {
  ToonzScene* scene = LiveSheetTest::scene();
  auto* child       = scene->createNewLevel(CHILD_XSHLEVEL)->getChildLevel();
  require(child, "The sub-xsheet level was not created");
  LiveSheetTest::rootSheet()->setCell(0, 3, TXshCell(child, TFrameId(1)));
  const QJsonObject params = anyWrite(session);
  scene->getChildStack()->openChild(0, 3);
  TApp::instance()->getCurrentXsheet()->setXsheet(scene->getXsheet());
  QString first, second;
  try {
    Live::requireWritable(session.state(), params);
  } catch (const Error& error) {
    first = error.code;
  }
  QJsonObject retried    = params;
  retried["scene_epoch"] = session.epoch();
  try {
    Live::requireWritable(session.state(), retried);
  } catch (const Error& error) {
    second = error.code;
  }
  int row = 0, col = 0;
  scene->getChildStack()->closeChild(row, col);
  TApp::instance()->getCurrentXsheet()->setXsheet(scene->getXsheet());
  probes["sub_xsheet"] =
      QJsonObject{{"rule", "gui_busy sub_xsheet_open (R-O8)"},
                  {"first_write", first},
                  {"after_reinspect", second.isEmpty() ? "admitted" : second}};
}

void busyReasons(LiveSheetTest::Session& session) {
  require(Live::sheetBusyReasonNames().size() == 7,
          "The sheet guards do not know the contract's seven reasons");
  xsheetDrag(MI_OpenXshView, "xsheet");
  xsheetDrag(MI_OpenTimelineView, "timeline");
  schematicDrag();
  settingsWindows(session);
  subSheetState(session);
}

}  // namespace

void runNativeLiveSheetTests() {
  QString error;
  const auto fresh = [&error]() {
    require(resetNativeUiIntegrationScene(&error), error.toUtf8().constData());
    LiveSheetTest::buildSheetScene();
  };
  probes = {};
  fresh();
  projectionKeepsTheDetachedInput();
  narrowingOnlyNarrows();
  // A session per test: each scene membership change re-issues every handle
  // of the epoch (see the w4-sheet report on the core's handle budget).
  for (const auto& test :
       {exposureRuns, sectionsAreFingerprinted, readableCurveProfile,
        admissionOrder, busyReasons}) {
    LiveSheetTest::Session session;
    test(session);
  }
  fresh();
  runNativeLiveSheetUndoTests();
  fresh();
  runNativeLiveSheetTimingProbe(probes);
  fresh();
  runNativeLiveSheetOracleTests();
  for (const auto& domain :
       {runNativeLiveCellsTests, runNativeLiveColumnsTests,
        runNativeLiveSettingsTests, runNativeLiveObjectsTests,
        runNativeLiveCameraTests, runNativeLiveCurvesTests,
        runNativeLiveCurvesFxTests}) {
    fresh();
    domain();
  }
  QSaveFile file(QDir::current().filePath("mcp-live/sheet-probes.json"));
  const QByteArray bytes =
      QJsonDocument(probes).toJson(QJsonDocument::Indented);
  require(file.open(QIODevice::WriteOnly) &&
              file.write(bytes) == bytes.size() && file.commit(),
          "Cannot write the sheet probe evidence");
  std::cout << "mcp-live-sheet-native: PASS" << std::endl;
}

LivePhases liveSheetPhases() {
  LivePhases phases;
  for (const auto& domain :
       {liveCellsPhases, liveColumnsPhases, liveSettingsPhases,
        liveObjectsPhases, liveCameraPhases, liveCurvesPhases,
        liveCurvesFxPhases})
    for (auto& entry : domain()) {
      require(!phases.count(entry.first), "Two sheet slices share a phase");
      phases.insert(entry);
    }
  return phases;
}
