// The person's session in the editor: frame, selection, current objects,
// onion skin, open panels and the Reference panel's view (W4 live core, item
// 15; the Reference panel lifts D-SS-11 for live sessions). This is the one live
// file that reads and sets the editor's current context (R-X1 to R-X3); no
// creative edit reads it. A set never touches the document: it adds no
// history entry, does not dirty the scene and keeps the document fingerprint.

#include "automation_live.h"
#include "automation_live_core.h"

#include "cellkeyframeselection.h"
#include "cellselection.h"
#include "columnselection.h"
#include "keyframeselection.h"
#include "floatingpanelcommand.h"
#include "pane.h"
#include "referencepanel.h"
#include "sceneviewer.h"
#include "tools/strokeselection.h"
#include "tstroke.h"
#include "tapp.h"
#include "tundo.h"
#include "xsheetviewer.h"
#include "toonz/onionskinmask.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tfxhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/tobjecthandle.h"
#include "toonz/tonionskinmaskhandle.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/fxdag.h"
#include "toonz/levelset.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/txshcolumn.h"
#include "toonz/tcolumnfx.h"
#include "toonz/toonzscene.h"
#include "toonz/txshlevelhandle.h"
#include "toonzqt/fxselection.h"
#include "toonzqt/tselectionhandle.h"
#include "../toonzqt/stageobjectselection.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMainWindow>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>
#include <typeinfo>
#include <utility>
#include <vector>

namespace GroundzeroAutomation {
namespace Live {
namespace {

constexpr int maximumMembers = 128;
constexpr int maximumPanels  = 64;

TApp* app() { return TApp::instance(); }

// Columns of a selection by index; an index outside the root is gone.
void addColumns(SceneState& state, const std::set<int>& indices,
                QJsonArray& ids, int& gone) {
  TXsheet* sheet = rootSheet(state);
  for (int index : indices) {
    TXshColumn* column = index >= 0 && index < sheet->getColumnCount()
                             ? sheet->getColumn(index)
                             : nullptr;
    if (!column || ids.size() >= maximumMembers) {
      ++gone;
      continue;
    }
    ids.append(columnHandle(state, column));
  }
}

QJsonObject cellsSelection(SceneState& state, TCellSelection* cells) {
  int r0 = 0, c0 = 0, r1 = -1, c1 = -1;
  cells->getSelectedCells(r0, c0, r1, c1);
  std::set<int> indices;
  for (int column = std::min(c0, c1); column <= std::max(c0, c1); ++column)
    indices.insert(column);
  QJsonArray ids;
  int gone = 0;
  addColumns(state, indices, ids, gone);
  return {{"kind", "cells"},
          {"column_ids", ids},
          {"rows", QJsonObject{{"first", std::min(r0, r1)},
                               {"last", std::max(r0, r1)}}},
          {"gone", gone}};
}

QJsonObject keyframeSelection(SceneState& state, TKeyframeSelection* keys) {
  std::set<int> indices;
  int first = 0, last = -1;
  for (const auto& position : keys->getSelection()) {
    indices.insert(position.second);
    first = last < first ? position.first : std::min(first, position.first);
    last  = std::max(last, position.first);
  }
  QJsonArray ids;
  int gone = 0;
  addColumns(state, indices, ids, gone);
  return {{"kind", "keyframes"},
          {"column_ids", ids},
          {"rows", QJsonObject{{"first", first}, {"last", last}}},
          {"gone", gone}};
}

QJsonObject objectSelection(SceneState& state,
                            const QList<TStageObjectId>& objects) {
  auto* tree = rootSheet(state)->getStageObjectTree();
  QJsonArray ids;
  int gone = 0;
  for (const auto& id : objects) {
    TStageObject* object = tree->getStageObject(id, false);
    if (!object || ids.size() >= maximumMembers) {
      ++gone;
      continue;
    }
    ids.append(objectHandle(state, object));
  }
  return {{"kind", "stage_objects"}, {"object_ids", ids}, {"gone", gone}};
}

QJsonObject fxSelection(SceneState& state, const QList<TFxP>& effects) {
  QJsonArray ids;
  int gone = 0;
  for (const auto& fx : effects) {
    if (!fx || ids.size() >= maximumMembers) {
      ++gone;
      continue;
    }
    ids.append(fxHandle(state, fx.getPointer()));
  }
  return {{"kind", "fx"}, {"fx_ids", ids}, {"gone", gone}};
}

QJsonObject selectionJson(SceneState& state) {
  TSelection* selection = app()->getCurrentSelection()->getSelection();
  if (!selection || selection->isEmpty()) return {{"kind", "none"}};
  if (auto* both = dynamic_cast<TCellKeyframeSelection*>(selection))
    return cellsSelection(state, both->getCellSelection());
  if (auto* cells = dynamic_cast<TCellSelection*>(selection))
    return cellsSelection(state, cells);
  if (auto* keys = dynamic_cast<TKeyframeSelection*>(selection))
    return keyframeSelection(state, keys);
  if (auto* columns = dynamic_cast<TColumnSelection*>(selection)) {
    QJsonArray ids;
    int gone = 0;
    addColumns(state, columns->getIndices(), ids, gone);
    return {{"kind", "columns"}, {"column_ids", ids}, {"gone", gone}};
  }
  if (auto* objects = dynamic_cast<StageObjectSelection*>(selection))
    return objectSelection(state, objects->getObjects());
  if (auto* effects = dynamic_cast<FxSelection*>(selection))
    return fxSelection(state, effects->getFxs());
  return {{"kind", "other"},
          {"native_class",
           QString::fromLatin1(typeid(*selection).name()).left(128)}};
}

QJsonValue handleOrNull(const QString& id) {
  return id.isEmpty() ? QJsonValue() : QJsonValue(id);
}

QJsonObject currentJson(SceneState& state) {
  TXsheet* sheet       = rootSheet(state);
  const int index      = app()->getCurrentColumn()->getColumnIndex();
  TXshColumn* column   = index >= 0 && index < sheet->getColumnCount()
                             ? sheet->getColumn(index)
                             : nullptr;
  TStageObject* object = sheet->getStageObjectTree()->getStageObject(
      app()->getCurrentObject()->getObjectId(), false);
  TFx* fx          = app()->getCurrentFx()->getFx();
  TXshLevel* level = app()->getCurrentLevel()->getLevel();
  return {{"column_id", handleOrNull(columnHandle(state, column))},
          {"object_id", handleOrNull(objectHandle(state, object))},
          {"fx_id", handleOrNull(fxHandle(state, fx))},
          {"level_id", handleOrNull(levelHandle(state, level))}};
}

QJsonArray openPanels() {
  std::set<QString> types;
  if (QMainWindow* window = app()->getMainWindow())
    for (TPanel* panel : window->findChildren<TPanel*>())
      if (panel->isVisible())
        types.insert(QString::fromStdString(panel->getPanelType()).left(64));
  QJsonArray result;
  for (const QString& type : types) {
    if (result.size() >= maximumPanels) break;
    result.append(type);
  }
  return result;
}

TPanel* openPanel(const QString& type) {
  if (QMainWindow* window = app()->getMainWindow())
    for (TPanel* panel : window->findChildren<TPanel*>())
      if (panel->isVisible() &&
          QString::fromStdString(panel->getPanelType()) == type)
        return panel;
  return nullptr;
}

// The Reference panel the person has open, or none.
ReferencePanel* referencePanel() {
  TPanel* panel = openPanel("ReferencePanel");
  return panel ? dynamic_cast<ReferencePanel*>(panel->widget()) : nullptr;
}

QJsonObject referenceViewJson(const ReferenceViewState& view) {
  return {{"fit", view.autoFit},
          {"zoom", view.zoom},
          {"pan", QJsonObject{{"x", view.pan.x()}, {"y", view.pan.y()}}},
          {"rotation_degrees", view.rotation * 90},
          {"flip_horizontal", view.flipH},
          {"flip_vertical", view.flipV}};
}

// The Reference panel's shown image and view: the panel's pan, zoom, rotation
// and flip are user-environment state the detached worker cannot reach.
QJsonObject referencePanelJson() {
  ReferencePanel* panel = referencePanel();
  if (!panel || !panel->hasImage())
    return {{"open", panel != nullptr},
            {"image", QJsonValue()},
            {"view", QJsonValue()}};
  return {{"open", true},
          {"image", QJsonObject{{"name", panel->currentFileName().left(255)},
                                {"layer_id", panel->currentLayerId()}}},
          {"view", referenceViewJson(panel->viewState())}};
}

QString sessionToken(SceneState& state, const QJsonObject& view) {
  QJsonObject covered = view;
  covered.insert("instance_id", instanceOf(state));
  covered.insert("scene_epoch", QString::number(epochOf(state)));
  return QString::fromLatin1(
      QCryptographicHash::hash(
          QJsonDocument(covered).toJson(QJsonDocument::Compact),
          QCryptographicHash::Sha256)
          .toHex());
}

// The session as the person left it, and its token (D-LC-18).
QJsonObject observe(SceneState& state) {
  auto* frame = app()->getCurrentFrame();
  QJsonObject view{
      {"frame", frame->getFrame()},
      {"frame_type", frame->isEditingLevel() ? "level" : "scene"},
      {"selection", selectionJson(state)},
      {"current", currentJson(state)},
      {"onion_skin",
       QJsonObject{
           {"enabled",
            app()->getCurrentOnionSkin()->getOnionSkinMask().isEnabled()}}},
      {"panels", openPanels()},
      {"reference_panel", referencePanelJson()}};
  view.insert("session_token", sessionToken(state, view));
  view.insert("scene_epoch", QString::number(epochOf(state)));
  return view;
}

// What the document is, to prove a session change left it alone.
struct DocumentState final {
  int index;
  int count;
  std::uint64_t change;
  bool dirty;
  QString digest;
  bool operator==(const DocumentState& other) const {
    return index == other.index && count == other.count &&
           change == other.change && dirty == other.dirty &&
           digest == other.digest;
  }
};

DocumentState documentState(SceneState& state) {
  auto* history = TUndoManager::manager();
  return {history->getCurrentHistoryIndex(), history->getHistoryCount(),
          history->changeGeneration(), app()->getCurrentScene()->getDirtyFlag(),
          documentDigest(state)};
}

std::set<int> columnIndices(SceneState& state, const QJsonArray& ids) {
  std::set<int> indices;
  TXsheet* sheet = rootSheet(state);
  for (const QJsonValue& id : ids) {
    TXshColumn* column = resolveColumn(state, id.toString());
    const int index    = column->getIndex();
    if (index < 0 || index >= sheet->getColumnCount() ||
        sheet->getColumn(index) != column)
      throw Error("target_deleted", "A selected column left the root sheet.",
                  {{"column_id", id}});
    indices.insert(index);
  }
  return indices;
}

// The Xsheet or Timeline the person last pointed at, else the first one
// shown: the editor records the current one only on mouse enter.
XsheetViewer* xsheetViewer() {
  XsheetViewer* viewer = app()->getCurrentXsheetViewer();
  if (!viewer && app()->getMainWindow())
    for (XsheetViewer* shown :
         app()->getMainWindow()->findChildren<XsheetViewer*>())
      if (shown->isVisible()) {
        viewer = shown;
        break;
      }
  if (!viewer)
    throw Error("unsupported_target",
                "No Xsheet or Timeline is open to show the selection.");
  return viewer;
}

// Checks a selection request completely and returns the change to make, so
// nothing changes before every check passes.
std::function<void()> cellsChange(SceneState& state,
                                  const QJsonObject& selection) {
  const auto indices =
      columnIndices(state, selection.value("column_ids").toArray());
  const QJsonObject rows = selection.value("rows").toObject();
  if (indices.empty() || rows.isEmpty())
    throw Error("invalid_params",
                "A cell selection needs column_ids and rows.");
  const int first = rows.value("first").toInt();
  const int last  = rows.value("last").toInt();
  if (last < first)
    throw Error("invalid_params", "rows.last must not be before rows.first.");
  if (*indices.rbegin() - *indices.begin() + 1 != int(indices.size()))
    throw Error("invalid_params", "A cell selection takes adjacent columns.");
  XsheetViewer* viewer = xsheetViewer();
  const int c0 = *indices.begin(), c1 = *indices.rbegin();
  return [viewer, first, last, c0, c1]() {
    viewer->getCellSelection()->selectCells(first, c0, last, c1);
    viewer->getCellKeyframeSelection()->makeCurrent();
    app()->getCurrentSelection()->notifySelectionChanged();
  };
}

std::function<void()> columnsChange(SceneState& state,
                                    const QJsonObject& selection) {
  const auto indices =
      columnIndices(state, selection.value("column_ids").toArray());
  if (indices.empty())
    throw Error("invalid_params", "A column selection needs column_ids.");
  XsheetViewer* viewer = xsheetViewer();
  return [viewer, indices]() {
    TColumnSelection* columns = viewer->getColumnSelection();
    columns->selectNone();
    for (int index : indices) columns->selectColumn(index, true);
    columns->makeCurrent();
    app()->getCurrentSelection()->notifySelectionChanged();
  };
}

std::function<void()> selectionChange(SceneState& state,
                                      const QJsonObject& selection) {
  const QString kind = selection.value("kind").toString();
  if (kind == "cells") return cellsChange(state, selection);
  if (kind == "columns") return columnsChange(state, selection);
  if (kind != "none")
    throw Error("unsupported_target",
                "Live sessions set none, cells or columns selections.",
                {{"kind", kind}});
  return []() {
    if (TSelection* current = app()->getCurrentSelection()->getSelection())
      current->selectNone();
    app()->getCurrentSelection()->setSelection(nullptr);
  };
}

void requireSessionFields(const QJsonObject& params) {
  for (const char* key : {"frame", "selection", "onion_skin", "panels",
                          "viewer_fit", "reference_panel"})
    if (params.contains(key)) return;
  throw Error("invalid_params",
              "Give at least one of frame, selection, onion_skin, panels, "
              "viewer_fit or reference_panel.");
}

// Presentation actions (S2, D-LC-19): onion skin, panels and viewer fit.
// Each is checked completely before anything changes.
std::function<void()> onionChange(const QJsonObject& onion) {
  const bool enabled = onion.value("enabled").toBool();
  return [enabled]() {
    auto* handle       = app()->getCurrentOnionSkin();
    OnionSkinMask mask = handle->getOnionSkinMask();
    mask.enable(enabled);
    handle->setOnionSkinMask(mask);
    handle->notifyOnionSkinMaskChanged();
  };
}

std::function<void()> panelsChange(const QJsonObject& panels) {
  QStringList open;
  for (const QJsonValue& value : panels.value("open").toArray()) {
    const QString type = value.toString();
    if (!TPanelFactory::hasFactory(type))
      throw Error("invalid_params", "An unknown panel type was requested.",
                  {{"panel", type}});
    open.append(type);
  }
  const QString raise = panels.value("raise").toString();
  if (!raise.isEmpty() && !open.contains(raise) && !openPanel(raise))
    throw Error("invalid_params", "The panel to raise is not open.",
                {{"panel", raise}});
  if (!open.isEmpty() && !app()->getCurrentRoom())
    throw Error("unsupported_target", "No room is shown to open panels in.");
  return [open, raise]() {
    for (const QString& type : open)
      OpenFloatingPanel::getOrOpenFloatingPanel(type.toStdString());
    if (TPanel* panel = raise.isEmpty() ? nullptr : openPanel(raise))
      panel->raise();
  };
}

double finiteNumber(const QJsonValue& value, const char* name, double low,
                    double high) {
  const double number = value.toDouble(std::nan(""));
  if (!value.isDouble() || !(number >= low && number <= high))
    throw Error("invalid_params",
                QString("reference_panel.%1 is outside its range.").arg(name),
                {{"field", name}, {"minimum", low}, {"maximum", high}});
  return number;
}

bool booleanField(const QJsonValue& value, const char* name) {
  if (!value.isBool())
    throw Error("invalid_params",
                QString("reference_panel.%1 is true or false.").arg(name),
                {{"field", name}});
  return value.toBool();
}

// The Reference panel's view after the request: given fields replace the
// current ones; zoom or pan stop the panel fitting the image to its size, and
// fit makes it fit again.
ReferenceViewState requestedReferenceView(const ReferenceViewState& current,
                                          const QJsonObject& request) {
  ReferenceViewState view = current;
  const bool placed = request.contains("zoom") || request.contains("pan");
  if (request.contains("fit") && placed)
    throw Error("invalid_params",
                "reference_panel.fit refits the image; it cannot be given "
                "with zoom or pan.");
  if (request.contains("zoom"))
    view.zoom = finiteNumber(request.value("zoom"), "zoom", 0.01, 64);
  if (request.contains("pan")) {
    const QJsonObject pan = request.value("pan").toObject();
    view.pan = QPointF(finiteNumber(pan.value("x"), "pan.x", -1e6, 1e6),
                       finiteNumber(pan.value("y"), "pan.y", -1e6, 1e6));
  }
  if (request.contains("rotation_degrees")) {
    const double degrees =
        finiteNumber(request.value("rotation_degrees"), "rotation_degrees", 0,
                     270);
    if (std::fmod(degrees, 90.0) != 0.0)
      throw Error("invalid_params",
                  "reference_panel.rotation_degrees is 0, 90, 180 or 270.",
                  {{"field", "rotation_degrees"}});
    view.rotation = int(degrees / 90.0);
  }
  if (request.contains("flip_horizontal"))
    view.flipH = booleanField(request.value("flip_horizontal"),
                              "flip_horizontal");
  if (request.contains("flip_vertical"))
    view.flipV = booleanField(request.value("flip_vertical"), "flip_vertical");
  if (request.contains("fit") && booleanField(request.value("fit"), "fit"))
    view.autoFit = true;
  else if (placed)
    view.autoFit = false;
  return view;
}

// The Reference panel's view as a request says, checked before any change.
std::function<void()> referencePanelChange(const QJsonObject& request) {
  static const QSet<QString> known{"zoom",           "pan",
                                   "rotation_degrees", "flip_horizontal",
                                   "flip_vertical",  "fit"};
  if (request.isEmpty())
    throw Error("invalid_params",
                "reference_panel gives at least one of zoom, pan, "
                "rotation_degrees, flip_horizontal, flip_vertical or fit.");
  for (const QString& key : request.keys())
    if (!known.contains(key))
      throw Error("invalid_params",
                  "reference_panel does not take that field.",
                  {{"field", key.left(64)}});
  ReferencePanel* panel = referencePanel();
  if (!panel)
    throw Error("unsupported_target",
                "The Reference panel is not open; open it with panels.open "
                "ReferencePanel.");
  if (!panel->hasImage())
    throw Error("unsupported_target", "The Reference panel shows no image.");
  const ReferenceViewState view =
      requestedReferenceView(panel->viewState(), request);
  return [panel, view]() {
    if (!panel->setViewState(view))
      throw Error("unsupported_target", "The Reference panel shows no image.");
    const ReferenceViewState applied = panel->viewState();
    if (applied.rotation != view.rotation || applied.flipH != view.flipH ||
        applied.flipV != view.flipV || applied.autoFit != view.autoFit)
      throw Error("native_error",
                  "The Reference panel did not take the requested view.");
  };
}

std::function<void()> fitChange() {
  SceneViewer* viewer = app()->getActiveViewer();
  if (!viewer) throw Error("unsupported_target", "No viewer is open to fit.");
  return [viewer]() { viewer->fitToCamera(); };
}

// Every requested change, checked; applied in a fixed order.
std::vector<std::pair<QString, std::function<void()>>> sessionChanges(
    SceneState& state, const QJsonObject& params) {
  std::vector<std::pair<QString, std::function<void()>>> changes;
  if (params.contains("frame")) {
    const int frame = params.value("frame").toInt();
    changes.emplace_back(
        "frame", [frame]() { app()->getCurrentFrame()->setFrame(frame); });
  }
  if (params.contains("selection"))
    changes.emplace_back(
        "selection",
        selectionChange(state, params.value("selection").toObject()));
  if (params.contains("onion_skin"))
    changes.emplace_back("onion_skin",
                         onionChange(params.value("onion_skin").toObject()));
  if (params.contains("panels"))
    changes.emplace_back("panels",
                         panelsChange(params.value("panels").toObject()));
  if (params.value("viewer_fit").toBool())
    changes.emplace_back("viewer_fit", fitChange());
  if (params.contains("reference_panel"))
    changes.emplace_back(
        "reference_panel",
        referencePanelChange(params.value("reference_panel").toObject()));
  return changes;
}

}  // namespace

void withTemporarySelection(SceneState& state, TSelection* temporary,
                            const std::function<void()>& route) {
  TSelectionHandle* handle = app()->getCurrentSelection();
  TSelection* saved        = handle->getSelection();
  const QJsonObject value  = selectionJson(state);
  handle->pushSelection();
  handle->setSelection(temporary);
  try {
    route();
  } catch (...) {
    handle->setSelection(nullptr);
    handle->popSelection();
    throw;
  }
  const bool intact = handle->getSelection() == temporary;
  handle->setSelection(nullptr);
  handle->popSelection();
  if (!intact || handle->getSelection() != saved ||
      selectionJson(state) != value)
    throw Error("native_error",
                "The person's selection changed while the route held a "
                "temporary one.");
}

namespace {

// What the person's context is, by live handle (frame as a number).
QJsonObject contextIds(SceneState& state) {
  QJsonObject result = currentJson(state);
  result.insert("frame", app()->getCurrentFrame()->getFrame());
  return result;
}

bool currentScene(const ToonzScene* scene) {
  return scene && app()->getCurrentScene()->getScene() == scene;
}

}  // namespace

namespace {

// The person's context as the editor holds it, kept alive while a route runs.
struct SavedContext final {
  TFrameHandle::FrameType frameType;
  int frame;
  TFrameId fid;
  TXshColumnP column;
  int columnIndex;
  TStageObjectP object;
  TStageObjectId objectId;
  TXshLevelP level;
  TFxP fx;
  TSelection* selection;
  QJsonObject ids;
};

SavedContext saveContext(SceneState& state) {
  TFrameHandle* frame           = app()->getCurrentFrame();
  TXsheet* sheet                = rootSheet(state);
  const int columnIndex         = app()->getCurrentColumn()->getColumnIndex();
  const TStageObjectId objectId = app()->getCurrentObject()->getObjectId();
  return {frame->getFrameType(),
          frame->getFrame(),
          frame->getFid(),
          columnIndex >= 0 && columnIndex < sheet->getColumnCount()
              ? sheet->getColumn(columnIndex)
              : nullptr,
          columnIndex,
          sheet->getStageObjectTree()->getStageObject(objectId, false),
          objectId,
          app()->getCurrentLevel()->getLevel(),
          app()->getCurrentFx()->getFx(),
          app()->getCurrentSelection()->getSelection(),
          contextIds(state)};
}

int columnIndexOf(TXsheet* sheet, const TXshColumn* column) {
  for (int index = 0; index < sheet->getColumnCount(); ++index)
    if (sheet->getColumn(index) == column) return index;
  return -1;
}

bool levelPresent(ToonzScene* scene, TXshLevel* level) {
  std::vector<TXshLevel*> levels;
  scene->getLevelSet()->listLevels(levels);
  return std::find(levels.begin(), levels.end(), level) != levels.end();
}

bool fxPresent(TXsheet* sheet, TFx* fx) {
  FxDag* graph = sheet->getFxDag();
  if (graph->getInternalFxs()->containsFx(fx) || fx == graph->getXsheetFx())
    return true;
  for (int index = 0; index < graph->getOutputFxCount(); ++index)
    if (graph->getOutputFx(index) == fx) return true;
  for (int index = 0; index < sheet->getColumnCount(); ++index)
    if (sheet->getColumn(index) && sheet->getColumn(index)->getFx() == fx)
      return true;
  return false;
}

int followRows(int frame, const ContextRemap& remap) {
  if (remap.rowsAt < 0 || frame < remap.rowsAt) return frame;
  return std::max(remap.rowsAt, frame + remap.rowsDelta);
}

void restoreFrame(const SavedContext& saved, const ContextRemap& remap) {
  TFrameHandle* frame = app()->getCurrentFrame();
  if (saved.frameType == TFrameHandle::LevelFrame) {
    if (frame->getFrameType() != saved.frameType ||
        frame->getFid() != saved.fid)
      frame->setFid(saved.fid);
    return;
  }
  const int wanted = followRows(saved.frame, remap);
  if (frame->getFrameType() != saved.frameType || frame->getFrame() != wanted)
    frame->setFrame(wanted);
}

// The object the person had, followed to its id now; a removed one falls
// back to the table, as the editor's own delete does (R-X5).
void restoreObject(TXsheet* sheet, const SavedContext& saved) {
  TObjectHandle* object = app()->getCurrentObject();
  auto* tree            = sheet->getStageObjectTree();
  if (saved.object && tree->getStageObject(saved.object->getId(), false) ==
                          saved.object.getPointer()) {
    if (object->getObjectId() != saved.object->getId())
      object->setObjectId(saved.object->getId());
    return;
  }
  if (!saved.object) {
    if (object->getObjectId() != saved.objectId)
      object->setObjectId(saved.objectId);
    return;
  }
  if (!tree->getStageObject(object->getObjectId(), false))
    object->setObjectId(TStageObjectId::TableId);
}

// Put back every part of the context whose target still exists, followed to
// where it is now; a target the route removed keeps the editor's fallback.
void restoreContext(SceneState& state, const SavedContext& saved,
                    const ContextRemap& remap) {
  // In the editor's own coupling order: switching the column switches the
  // current object, switching the frame resets the current level to the
  // cell's; so column, frame, level, FX, and the object last.
  TXsheet* sheet        = rootSheet(state);
  TColumnHandle* column = app()->getCurrentColumn();
  const int index       = saved.column
                              ? columnIndexOf(sheet, saved.column.getPointer())
                              : saved.columnIndex;
  if (index >= 0 && column->getColumnIndex() != index)
    column->setColumnIndex(index);
  restoreFrame(saved, remap);
  TXshLevelHandle* level = app()->getCurrentLevel();
  if (!saved.level || levelPresent(sceneOf(state), saved.level.getPointer())) {
    if (level->getLevel() != saved.level.getPointer())
      level->setLevel(saved.level.getPointer());
  } else if (level->getLevel() &&
             !levelPresent(sceneOf(state), level->getLevel()))
    level->setLevel(nullptr);
  TFxHandle* fx = app()->getCurrentFx();
  if (!saved.fx || fxPresent(sheet, saved.fx.getPointer())) {
    if (fx->getFx() != saved.fx.getPointer())
      fx->setFx(saved.fx.getPointer(), false);
  } else if (fx->getFx() && !fxPresent(sheet, fx->getFx()))
    fx->setFx(nullptr, false);
  restoreObject(sheet, saved);
}

}  // namespace

QJsonObject withEditorContext(
    SceneState& state,
    const std::function<ContextRemap(const EditorContext&)>& route,
    TSelection* temporary) {
  const SavedContext saved    = saveContext(state);
  TSelectionHandle* selection = app()->getCurrentSelection();
  selection->pushSelection();
  if (temporary) selection->setSelection(temporary);
  ContextRemap remap;
  try {
    remap = route({app()->getCurrentXsheet(), app()->getCurrentObject(),
                   app()->getCurrentColumn(), app()->getCurrentFrame(),
                   app()->getCurrentLevel(), app()->getCurrentFx()});
  } catch (...) {
    selection->setSelection(nullptr);
    selection->popSelection();
    restoreContext(state, saved, remap);
    throw;
  }
  selection->setSelection(nullptr);
  selection->popSelection();
  restoreContext(state, saved, remap);
  const QJsonObject after = contextIds(state);
  QJsonObject reset;
  for (const char* field : {"object_id", "column_id", "level_id", "fx_id"})
    if (after.value(field) != saved.ids.value(field))
      reset.insert(field, QJsonObject{{"before", saved.ids.value(field)},
                                      {"after", after.value(field)},
                                      {"reason", "editor_fallback"}});
  if (after.value("frame").toInt() != followRows(saved.frame, remap) &&
      saved.frameType != TFrameHandle::LevelFrame)
    reset.insert("frame", QJsonObject{{"before", saved.ids.value("frame")},
                                      {"after", after.value("frame")},
                                      {"reason", "not_restored"}});
  if (reset.contains("frame") || selection->getSelection() != saved.selection)
    throw Error("native_error",
                "The person's frame or selection could not be restored after "
                "a native route.",
                {{"context_reset", reset}});
  return reset;
}

void followContext(const ToonzScene* scene, const ContextRemap& remap) {
  if (!currentScene(scene)) return;
  TObjectHandle* object = app()->getCurrentObject();
  const auto moved      = remap.objects.find(object->getObjectId());
  if (moved != remap.objects.end())
    object->setObjectId(moved->second == TStageObjectId::NoneId
                            ? TStageObjectId::TableId
                            : moved->second);
  TColumnHandle* column = app()->getCurrentColumn();
  const auto shifted    = remap.columns.find(column->getColumnIndex());
  if (shifted != remap.columns.end() && shifted->second >= 0)
    column->setColumnIndex(shifted->second);
  TFrameHandle* frame = app()->getCurrentFrame();
  if (frame->isEditingScene()) {
    const int wanted = followRows(frame->getFrame(), remap);
    if (wanted != frame->getFrame()) frame->setFrame(wanted);
  }
  TXshLevelHandle* level = app()->getCurrentLevel();
  const auto replaced    = remap.levels.find(level->getLevel());
  if (replaced != remap.levels.end()) level->setLevel(replaced->second);
  TFxHandle* fx      = app()->getCurrentFx();
  const auto swapped = remap.effects.find(fx->getFx());
  if (swapped != remap.effects.end()) fx->setFx(swapped->second, false);
}

std::vector<int> selectedStrokeIds(const TVectorImage* image) {
  auto* selection = dynamic_cast<StrokeSelection*>(
      app()->getCurrentSelection()->getSelection());
  std::vector<int> ids;
  if (!image || !selection || selection->getImage().getPointer() != image)
    return ids;
  for (int index : selection->getSelection())
    if (index >= 0 && index < int(image->getStrokeCount()))
      ids.push_back(image->getStroke(UINT(index))->getId());
  return ids;
}

QJsonValue followStrokeSelection(TVectorImage* image,
                                 const std::vector<int>& ids) {
  if (ids.empty()) return QJsonValue();
  auto* selection = dynamic_cast<StrokeSelection*>(
      app()->getCurrentSelection()->getSelection());
  if (!selection || !image) return "lost";
  // The selection tool clears its selection when it sees a new drawing
  // object; a selection left on the replaced object moves with it.
  if (selection->getImage().getPointer() != image) {
    selection->selectNone();
    selection->setImage(TVectorImageP(image));
  }
  const std::set<int> wanted(ids.begin(), ids.end());
  int found = 0;
  for (UINT index = 0; index < image->getStrokeCount(); ++index)
    if (wanted.count(image->getStroke(index)->getId())) {
      selection->select(int(index), true);
      ++found;
    }
  selection->notifyView();
  app()->getCurrentSelection()->notifySelectionChanged();
  return found == int(wanted.size()) ? "same" : "partial";
}

bool isCurrentObject(SceneState& state, const TStageObject* object) {
  TXsheet* sheet = rootSheet(state);
  return object && sheet &&
         sheet->getStageObjectTree()->getStageObject(
             app()->getCurrentObject()->getObjectId(), false) == object;
}

bool isCurrentColumn(SceneState& state, const TXshColumn* column) {
  TXsheet* sheet  = rootSheet(state);
  const int index = app()->getCurrentColumn()->getColumnIndex();
  return column && sheet && index >= 0 && index < sheet->getColumnCount() &&
         sheet->getColumn(index) == column;
}

bool isCurrentLevel(SceneState& state, const TXshLevel* level) {
  return level && currentScene(sceneOf(state)) &&
         app()->getCurrentLevel()->getLevel() == level;
}

bool isCurrentFx(SceneState& state, const TFx* fx) {
  if (!fx || !currentScene(sceneOf(state))) return false;
  TFx* current = app()->getCurrentFx()->getFx();
  if (current == fx) return true;
  auto* wrapper = dynamic_cast<TZeraryColumnFx*>(current);
  return wrapper && wrapper->getZeraryFx() == fx;
}

bool isCurrentFrame(SceneState& state, int frame) {
  return currentScene(sceneOf(state)) &&
         app()->getCurrentFrame()->getFrame() == frame;
}

void notifyObjectSwitched(const ToonzScene* scene) {
  if (currentScene(scene)) app()->getCurrentObject()->notifyObjectIdSwitched();
}

void notifyObjectChanged(const ToonzScene* scene) {
  if (currentScene(scene))
    app()->getCurrentObject()->notifyObjectIdChanged(false);
}

void notifyColumnSwitched(const ToonzScene* scene) {
  if (currentScene(scene))
    app()->getCurrentColumn()->notifyColumnIndexSwitched();
}

void notifyLevelChanged(const ToonzScene* scene) {
  if (currentScene(scene)) app()->getCurrentLevel()->notifyLevelChange();
}

void notifyFxChanged(const ToonzScene* scene) {
  if (currentScene(scene)) app()->getCurrentFx()->notifyFxChanged();
}

/// Read the person's session as information; no tool acts on it.
/// Args:
///   state: The service's GUI-thread registry.
///   params: The expected scene epoch.
/// Returns:
///   Frame, selection by live handle, current objects, onion skin, panels and
///   the session token over all of them.
QJsonObject sessionGet(SceneState& state, const QJsonObject& params) {
  requireEpoch(state, params);
  return observe(state);
}

/// Set the person's frame or selection if nothing changed since their read.
/// Args:
///   state: The service's GUI-thread registry and mutation marker.
///   params: Instance, epoch, operation, expected session token and fields.
/// Returns:
///   The new session token and the fields applied; the document is untouched.
QJsonObject sessionSet(SceneState& state, const QJsonObject& params) {
  requireWritable(state, params);
  requireSessionFields(params);
  const QJsonObject before = observe(state);
  if (requiredString(params, "expected_session_token") !=
      before.value("session_token").toString())
    throw Error("session_changed",
                "The person changed the session since it was read; read "
                "live.session.get again.",
                {{"session_token", before.value("session_token")}});
  const auto changes           = sessionChanges(state, params);
  const DocumentState document = documentState(state);
  const QJsonObject parts      = documentParts(state);
  QJsonArray applied;
  markMutationStarted(state);
  for (const auto& change : changes) {
    change.second();
    applied.append(change.first);
  }
  const DocumentState after = documentState(state);
  if (!(after == document))
    throw Error("native_error",
                "A session change touched the document, its history or its "
                "dirty flag.",
                {{"history_moved", after.index != document.index ||
                                       after.count != document.count ||
                                       after.change != document.change},
                 {"dirty_changed", after.dirty != document.dirty},
                 {"content_changed", QJsonArray::fromStringList(
                                         documentDifferences(state, parts))}});
  return {{"session_token", observe(state).value("session_token")},
          {"applied", applied},
          {"history_unchanged", true},
          {"dirty_unchanged", true},
          {"fingerprint_unchanged", true}};
}

}  // namespace Live
}  // namespace GroundzeroAutomation
