#include "automation_live_sheet.h"

#include "xshcellviewer.h"
#include "xshcolumnviewer.h"
#include "xsheetviewer.h"

#include <QApplication>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QWidget>

#include <map>

// The sheet domain's busy reasons (R-O3; contract D-LS-16, probe P-LS10).
// Each is read from public editor state on the GUI thread, never from the
// person's selection or current objects (R-X1):
//   xsheet_drag        an Xsheet or Timeline viewer holds a drag tool (cell,
//                      column, keyframe and drop drags, both orientations)
//   cell_editor_open   a cell rename field is open
//   schematic_drag     a schematic scene has a mouse grabber item (node drag)
//   *_settings_open    a settings window that writes every field from its
//                      widgets with no undo is visible
// viewer_drag is the core's interactive_tool: a viewer drag sets the tool
// busy, which refuses every live call already. function_editor_drag is the
// core's native_history for function curve drags, which hold an open undo
// block; no S2 to S6 tool waits for it (the curve slice is not built).

namespace GroundzeroAutomation {
namespace Live {
namespace {

bool visibleOf(const QWidget* widget, const char* className) {
  return widget->isVisible() && widget->inherits(className);
}

template <typename T>
bool visible(const QWidget* widget) {
  return widget->isVisible() && qobject_cast<const T*>(widget);
}

bool xsheetDrag(const QWidget* widget) {
  const auto* viewer = qobject_cast<const XsheetViewer*>(widget);
  return viewer && viewer->getDragTool();
}

bool schematicDrag(const QWidget* widget) {
  if (!widget->inherits("SchematicSceneViewer")) return false;
  const auto* view = qobject_cast<const QGraphicsView*>(widget);
  return view && view->scene() && view->scene()->mouseGrabberItem();
}

using Detector = bool (*)(const QWidget*);

const std::map<QString, Detector>& detectors() {
  static const std::map<QString, Detector> result{
      {"xsheet_drag", xsheetDrag},
      {"cell_editor_open", visible<XsheetGUI::RenameCellField>},
      {"schematic_drag", schematicDrag},
      {"scene_settings_open",
       [](const QWidget* widget) {
         return visibleOf(widget, "SceneSettingsPopup");
       }},
      {"output_settings_open",
       [](const QWidget* widget) {
         return visibleOf(widget, "OutputSettingsPopup");
       }},
      {"camera_settings_open",
       [](const QWidget* widget) {
         return visibleOf(widget, "CameraSettingsPopup");
       }},
      {"column_settings_open", visible<XsheetGUI::ColumnTransparencyPopup>}};
  return result;
}

// Reasons the core refuses already: requireWritable refuses sub_xsheet_open,
// the service's busy probe a viewer drag and an open undo block.
const QStringList& coreReasons() {
  static const QStringList result{"sub_xsheet_open", "viewer_drag",
                                  "function_editor_drag"};
  return result;
}

}  // namespace

QStringList sheetBusyReasonNames() {
  QStringList result;
  for (const auto& entry : detectors()) result.append(entry.first);
  return result;
}

QStringList sheetBusyReasons(const QStringList& wanted) {
  std::map<QString, Detector> active;
  for (const QString& reason : wanted) {
    if (coreReasons().contains(reason)) continue;
    const auto found = detectors().find(reason);
    if (found == detectors().end())
      throw Error(
          "native_error",
          "The live sheet tool names an unknown busy reason: " + reason + ".");
    active.insert(*found);
  }
  QStringList result;
  if (active.empty()) return result;
  for (QWidget* widget : QApplication::allWidgets()) {
    for (auto it = active.begin(); it != active.end();) {
      if (it->second(widget)) {
        result.append(it->first);
        it = active.erase(it);
      } else
        ++it;
    }
    if (active.empty()) break;
  }
  result.sort();
  return result;
}

}  // namespace Live
}  // namespace GroundzeroAutomation
