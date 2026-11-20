// The person's session in the editor: frame, selection, current objects,
// onion skin and open panels (W4 live core, item 15). This is the one live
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
#include "sceneviewer.h"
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
#include "toonz/txshlevelhandle.h"
#include "toonzqt/fxselection.h"
#include "toonzqt/tselectionhandle.h"
#include "../toonzqt/stageobjectselection.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMainWindow>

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
      {"panels", openPanels()}};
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
  for (const char* key :
       {"frame", "selection", "onion_skin", "panels", "viewer_fit"})
    if (params.contains(key)) return;
  throw Error("invalid_params",
              "Give at least one of frame, selection, onion_skin, panels or "
              "viewer_fit.");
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

TPanel* openPanel(const QString& type) {
  if (QMainWindow* window = app()->getMainWindow())
    for (TPanel* panel : window->findChildren<TPanel*>())
      if (panel->isVisible() &&
          QString::fromStdString(panel->getPanelType()) == type)
        return panel;
  return nullptr;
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
