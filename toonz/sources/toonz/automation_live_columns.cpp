#include "automation_live_sheet.h"

#include "automation_columns.h"
#include "automation_expression.h"
#include "automation_live_core.h"
#include "automation_live_history.h"
#include "automation_live_sheet_undo.h"
#include "automation_live_w6.h"
#include "automation_path.h"
#include "automation_object.h"
#include "automation_remap.h"
#include "automation_rig.h"
#include "automation_scene_shared.h"
#include "columncommand.h"

#include "tapp.h"
#include "tfx.h"
#include "toonz/fxdag.h"
#include "toonz/sceneproperties.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelcolumn.h"
#include "tundo.h"

#include <QSet>

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <vector>

// Live columns: slice S3 of the W4 live sheet contract (gap item 9). Create,
// move, update and duplicate run the detached tools' native steps
// (automation_columns.h) on the live root sheet with one live-owned undo each
// (shape (a) of R-U2). Delete runs the editor's own ColumnCmd::deleteColumns
// in one block (shape (b)) with the state its DeleteColumnsUndo does not keep
// (D-LS-6, probe P-LS3).

namespace GroundzeroAutomation {
namespace Live {
namespace {

constexpr int MaxColumns      = 16;
constexpr int MaxRootColumns  = 64;
constexpr int MaxStageObjects = 128;
constexpr int MaxFxNodes      = 64;
constexpr int MaxSharedLevels = 256;
const unsigned ColumnSignals  = XsheetChanged | SceneDirty;

const QStringList& columnBusyReasons() {
  static const QStringList reasons{"sub_xsheet_open", "xsheet_drag",
                                   "column_settings_open"};
  return reasons;
}

int indexOf(TXsheet& sheet, TXshColumn* column) {
  for (int index = 0; index < sheet.getColumnCount(); ++index)
    if (sheet.getColumn(index) == column) return index;
  throw Error("target_deleted",
              "The column left the root sheet; inspect the current scene.");
}

TXshColumn* liveColumn(SceneState& state, const QString& id) {
  TXshColumn* column = resolveColumn(state, id);
  indexOf(*rootSheet(state), column);
  return column;
}

TStageObject* columnObject(TXsheet& sheet, TXshColumn* column) {
  return sheet.getStageObject(TStageObjectId::ColumnId(indexOf(sheet, column)));
}

std::vector<TXshColumn*> columnOrder(TXsheet& sheet) {
  std::vector<TXshColumn*> order;
  for (int index = 0; index < sheet.getColumnCount(); ++index)
    order.push_back(sheet.getColumn(index));
  return order;
}

ColumnNames liveNames(SceneState& state) {
  return {
      [&state](TFx* fx) { return fxHandle(state, fx); },
      [&state](TStageObject* object) { return objectHandle(state, object); },
      [&state](TStageObject* object) {
        LiveNames names(state);
        return automationObjectDependents(*sceneOf(state), names, *object);
      }};
}

QJsonArray fxHandles(SceneState& state, const std::vector<TFx*>& effects) {
  QJsonArray handles;
  for (TFx* fx : effects) handles.append(fxHandle(state, fx));
  return handles;
}

// A created or duplicated column with its stage object and the effects
// cloned onto it (modelled on InsertEmptyColumnsUndo, columncommand.cpp:785,
// without its selection, and on PasteColumnsUndo's FX primitives).
class LiveColumnInsertUndo final : public SheetUndo {
public:
  LiveColumnInsertUndo(ToonzScene* scene, TXsheet* sheet, int index,
                       const QString& label, unsigned notifications)
      : SheetUndo("columns", label, scene, sheet, notifications)
      , m_column(sheet->getColumn(index))
      , m_object(sheet->getStageObject(TStageObjectId::ColumnId(index)))
      , m_index(index)
      , m_terminal(sheet->getFxDag()->getTerminalFxs()->containsFx(
            m_column->getFx())) {}
  void addClone(TFx* clone) {
    Clone entry{
        clone, sheet()->getFxDag()->getTerminalFxs()->containsFx(clone), {}};
    for (int port = 0; port < clone->getInputPortCount(); ++port)
      entry.inputs.push_back(clone->getInputPort(port)->getFx());
    m_clones.push_back(entry);
  }
  void undo() const override {
    const int count = sheet()->getColumnCount();
    FxDag* dag      = sheet()->getFxDag();
    sheet()->removeColumn(m_index);
    for (auto it = m_clones.rbegin(); it != m_clones.rend(); ++it) {
      dag->removeFromXsheet(it->fx.getPointer());
      dag->getInternalFxs()->removeFx(it->fx.getPointer());
    }
    followContext(scene(), columnRemoved(m_index, count));
    notify();
  }
  void redo() const override {
    const int count = sheet()->getColumnCount();
    FxDag* dag      = sheet()->getFxDag();
    sheet()->insertColumn(m_index, m_column.getPointer(),
                          m_object.getPointer());
    if (!m_terminal) dag->removeFromXsheet(m_column->getFx());
    for (const Clone& clone : m_clones) {
      dag->getInternalFxs()->addFx(clone.fx.getPointer());
      if (clone.terminal) dag->addToXsheet(clone.fx.getPointer());
    }
    for (const Clone& clone : m_clones)
      for (int port = 0; port < int(clone.inputs.size()); ++port)
        clone.fx->getInputPort(port)->setFx(clone.inputs[port].getPointer());
    followContext(scene(), columnsInserted(m_index, count));
    notify();
  }

private:
  struct Clone final {
    TFxP fx;
    bool terminal = false;
    std::vector<TFxP> inputs;
  };
  TXshColumnP m_column;
  TStageObjectP m_object;
  int m_index;
  bool m_terminal;
  std::vector<Clone> m_clones;
};

// The column order before and after (modelled on ColumnMoveUndo,
// xsheetdragtool.cpp:1651, without its selectNone).
class LiveColumnOrderUndo final : public SheetUndo {
public:
  LiveColumnOrderUndo(ToonzScene* scene, TXsheet* sheet,
                      const std::vector<TXshColumn*>& before,
                      const std::vector<TXshColumn*>& after)
      : SheetUndo("columns", "Column Move", scene, sheet, ColumnSignals)
      , m_before(before.begin(), before.end())
      , m_after(after.begin(), after.end()) {}
  void undo() const override { restore(m_after, m_before); }
  void redo() const override { restore(m_before, m_after); }

private:
  void restore(const std::vector<TXshColumnP>& from,
               const std::vector<TXshColumnP>& order) const {
    std::vector<TXshColumn*> before, columns;
    for (const TXshColumnP& column : from)
      before.push_back(column.getPointer());
    for (const TXshColumnP& column : order)
      columns.push_back(column.getPointer());
    applyColumnOrder(*sheet(), columns);
    followContext(scene(), columnsReordered(before, columns));
    notify();
  }
  std::vector<TXshColumnP> m_before, m_after;
};

// The written fields before and after (modelled on ColumnFlagUndo,
// columncommand.cpp:1723; the editor's own flag changes have none).
class LiveColumnUpdateUndo final : public SheetUndo {
public:
  LiveColumnUpdateUndo(ToonzScene* scene, TXsheet* sheet, TXshColumn* column,
                       const ColumnState& before, const ColumnState& after)
      : SheetUndo("columns", "Column Update", scene, sheet, ColumnSignals)
      , m_column(column)
      , m_before(before)
      , m_after(after) {}
  void undo() const override { write(m_before); }
  void redo() const override { write(m_after); }

private:
  void write(const ColumnState& state) const {
    TXshColumn* column = m_column.getPointer();
    writeColumnState(column, columnObject(*sheet(), column), state);
    notify();
  }
  TXshColumnP m_column;
  ColumnState m_before, m_after;
};

QJsonObject describe(SceneState& state, TXshColumn* column) {
  TXsheet& sheet       = *rootSheet(state);
  const int index      = indexOf(sheet, column);
  TStageObject* object = columnObject(sheet, column);
  return {{"column_id", columnHandle(state, column)},
          {"kind", "level"},
          {"object_id", objectHandle(state, object)},
          {"position", index},
          {"name", QString::fromStdString(object->getName())},
          {"visible", column->isPreviewVisible()},
          {"preview_visible", column->isPreviewVisible()},
          {"camstand_visible", column->isCamstandVisible()},
          {"color_filter_id", column->getColorFilterId()},
          {"locked", column->isLocked()},
          {"opacity", column->getOpacity() / 255.0},
          {"last_frame", column->getMaxFrame()}};
}

QJsonObject rootScope() {
  return {{"sheet_path", QJsonArray()},
          {"definition_level_id", QJsonValue()},
          {"instance_columns", 0},
          {"shared", false}};
}

// R-C3, the scope half: an edit that inserts, removes or moves a column may
// change the columns, their stage objects and their column effects, and the
// pose entries the native column edit keeps on their columns
// (scene_content), and nothing else.
EditScope structureScope() {
  EditScope scope;
  scope.sections = {"columns", "stage_objects", "fx", "scene_content"};
  return scope;
}

// ------------------------------------------------- W6 data (AM-LC-2-2)

// A column that shows a sub-xsheet: its delete may orphan a definition and
// its copy adds instances, which the twin neither reports nor bounds.
void refuseInstanceColumn(SceneState& state, TXshColumn* column) {
  TXsheet& sheet  = *rootSheet(state);
  const int index = indexOf(sheet, column);
  int first = 0, last = -1;
  if (!column->isEmpty()) column->getRange(first, last);
  for (int row = first; row <= last; ++row) {
    const TXshCell cell = sheet.getCell(row, index);
    if (!cell.isEmpty() && cell.m_level->getChildLevel())
      throw Error("unsupported_target",
                  "The column shows a sub-xsheet; edit its instances with the "
                  "detached tools.",
                  {{"reason", "sub_xsheet_instance"},
                   {"column_id", columnHandle(state, column)}});
  }
}

// What a live duplicate does not copy as the detached tool does: an active
// time remap and a Plastic deformation.
void refuseUncopiedW6(SceneState& state, TXshColumn* column,
                      TStageObject* object) {
  const TXshLevelColumn* levels = column->getLevelColumn();
  if (levels && automationRemapActive(*levels))
    throw Error("unsupported_target",
                "The column has an active time remap; duplicate it with the "
                "detached column.duplicate.",
                {{"reason", "time_remap_active"},
                 {"column_id", columnHandle(state, column)}});
  if (object->getPlasticSkeletonDeformation())
    throw Error("unsupported_target",
                "The column's object holds a Plastic deformation; duplicate "
                "it with the detached column.duplicate.",
                {{"reason", "plastic_deformation"},
                 {"column_id", columnHandle(state, column)}});
}

CommitLabel label(const QJsonObject& params, const QString& name) {
  return {"columns", params.value("operation_id").toString(), name};
}

int readPosition(const QJsonObject& params, const QString& key, int fallback,
                 int count) {
  const int position =
      params.contains(key) ? params.value(key).toInt() : fallback;
  if (position < 0 || position > count)
    throw Error("invalid_params", key + " lies past the last column.",
                {{"reason", "position"}, {"column_count", count}});
  return position;
}

// ---------------------------------------------------------------- create

SheetOutcome createColumn(SceneState& state, const QJsonObject& params) {
  if (params.value("kind").toString() == "annotation")
    throw Error("invalid_params",
                "Annotation columns are not created live; use the detached "
                "column.create.",
                {{"reason", "annotation_not_live"}});
  TXsheet* sheet  = rootSheet(state);
  const int count = sheet->getColumnCount();
  if (count >= MaxRootColumns)
    throw Error("resource_limit",
                "A live root sheet holds at most 64 columns.");
  const int index = readPosition(params, "position", count, count);
  requireAutomationPathObjectGrowth(*sceneOf(state));
  requireNoLiveExpressionRewrite(state, columnInsertRenumbering(index));
  const std::string name = params.value("name").toString().toStdString();
  TXshColumnP created;
  QJsonObject reset;
  const QJsonObject history =
      commitUndo(state, label(params, "Column Create"), [&]() {
        std::unique_ptr<LiveUndo> undo;
        changeOrRestoreCreated(state, undo, [&]() {
          reset   = withEditorContext(state, [&](const EditorContext&) {
            insertAutomationColumn(*sheet, index, name);
            return columnsInserted(index, count);
          });
          created = sheet->getColumn(index);
          if (sheet->getColumnCount() != count + 1)
            throw Error("native_error", "The native column was not inserted.");
          undo.reset(new LiveColumnInsertUndo(sceneOf(state), sheet, index,
                                              "Column Create", ColumnSignals));
        });
        return undo;
      });
  notifySheet(sceneOf(state), sheet, ColumnSignals);
  ScopeCheck::verifyAfter(state, structureScope());
  return {history,
          [created](SceneState& now) {
            return describe(now, created.getPointer());
          },
          reset};
}

// ------------------------------------------------------------------ move

SheetOutcome moveColumns(SceneState& state, const QJsonObject& params) {
  TXsheet* sheet                        = rootSheet(state);
  const std::vector<TXshColumn*> before = columnOrder(*sheet);
  const int target =
      readPosition(params, "before_position", 0, int(before.size()));
  std::set<TXshColumn*> moving;
  for (const QJsonValue& value : params.value("column_ids").toArray()) {
    TXshColumn* column = liveColumn(state, value.toString());
    if (!moving.insert(column).second)
      throw Error("invalid_params", "A column is named twice.",
                  {{"reason", "duplicate_column"}});
  }
  const std::vector<TXshColumn*> after =
      plannedColumnOrder(before, moving, target);
  std::vector<std::pair<TXshColumnP, int>> moved;
  std::map<int, int> positions;
  for (int index = 0; index < int(after.size()); ++index) {
    const int from = int(std::find(before.begin(), before.end(), after[index]) -
                         before.begin());
    if (from != index) moved.push_back({after[index], from});
    if (from != index) positions[from] = index;
  }
  requireNoLiveExpressionRewrite(state, columnOrderRenumbering(positions));
  const auto fields = [moved](SceneState& now) {
    QJsonArray list;
    for (const auto& entry : moved)
      list.append(QJsonObject{
          {"column_id", columnHandle(now, entry.first.getPointer())},
          {"position_before", entry.second},
          {"position_after",
           indexOf(*rootSheet(now), entry.first.getPointer())}});
    return QJsonObject{{"moved", list},
                       {"expressions_rewritten", 0},
                       {"notes_reanchored", 0},
                       {"scope", rootScope()}};
  };
  if (moved.empty()) return {unchangedHistory(state), fields};
  QJsonObject reset;
  auto undo = std::make_unique<LiveColumnOrderUndo>(sceneOf(state), sheet,
                                                    before, after);
  const QJsonObject history =
      commitUndo(state, label(params, "Column Move"), [&]() {
        changeOrRestore(state, *undo, [&]() {
          reset = withEditorContext(state, [&](const EditorContext&) {
            applyColumnOrder(*sheet, after);
            return columnsReordered(before, after);
          });
        });
        return std::unique_ptr<LiveUndo>(std::move(undo));
      });
  notifySheet(sceneOf(state), sheet, ColumnSignals);
  ScopeCheck::verifyAfter(state, structureScope());
  return {history, fields, reset};
}

// ---------------------------------------------------------------- update

SheetOutcome updateColumn(SceneState& state, const QJsonObject& params) {
  TXsheet* sheet     = rootSheet(state);
  TXshColumn* column = liveColumn(state, params.value("column_id").toString());
  TStageObject* object      = columnObject(*sheet, column);
  const ColumnState current = columnState(column, object);
  const ColumnState next    = plannedColumnState(
      column, current, params,
      sceneOf(state)->getProperties()->getColorFilters().size());
  if (changesColumnContent(params) &&
      (object->isLocked() || column->isLocked()))
    throw Error("locked", "Unlock the target before modifying it.");
  const TXshColumnP kept(column);
  const auto fields = [kept](SceneState& now) {
    return describe(now, kept.getPointer());
  };
  if (current == next) return {unchangedHistory(state), fields};
  // Only this column's record and its stage object's (name, lock).
  EditScope scope;
  scope.members["columns"]       = {columnHandle(state, column)};
  scope.members["stage_objects"] = {objectHandle(state, object)};
  const QJsonObject history =
      commitUndo(state, label(params, "Column Update"), [&]() {
        auto undo = std::make_unique<LiveColumnUpdateUndo>(
            sceneOf(state), sheet, column, current, next);
        changeOrRestore(state, *undo, [&]() {
          writeColumnState(column, object, next);
          if (!(columnState(column, object) == next))
            throw Error("native_error", "The native column fields differ.");
        });
        return std::unique_ptr<LiveUndo>(std::move(undo));
      });
  notifySheet(sceneOf(state), sheet, ColumnSignals);
  ScopeCheck::verifyAfter(state, scope);
  return {history, fields};
}

// ---------------------------------------------------------------- delete

// Live deletes level columns only: a sound column's delete also changes the
// cast and sound signals the contract's notifications leave out.
void requireLiveDeletable(TXshColumn* column, TStageObject* object) {
  if (column->getSoundColumn())
    throw Error("unsupported_target",
                "Delete sound columns with the detached column.delete.",
                {{"reason", "sound_column"}});
  if (column->getColumnType() != TXshColumn::eLevelType)
    throw Error("incompatible_column",
                "Use the owning subsystem to delete this column type.");
  if (object->isLocked() || column->isLocked())
    throw Error("locked", "Unlock the target before modifying it.");
}

struct Reattached final {
  TStageObjectP child;
  std::vector<TAffine> before;
};

QJsonArray reportReattached(SceneState& state,
                            const std::vector<Reattached>& children,
                            const std::vector<int>& frames) {
  QJsonArray result;
  TStageObjectTree* stage = rootSheet(state)->getStageObjectTree();
  for (const Reattached& entry : children) {
    TStageObject* child  = entry.child.getPointer();
    TStageObject* parent = stage->getStageObject(child->getParent(), false);
    QJsonObject row{
        {"object_id", objectHandle(state, child)},
        {"parent_id",
         parent ? QJsonValue(objectHandle(state, parent)) : QJsonValue()}};
    insertAutomationWorldChanges(
        row, frames, entry.before,
        automationPlacements(*sceneOf(state), *child, frames));
    result.append(row);
  }
  return result;
}

// R-C3: the column is gone, the branch left the graph and the consumers
// kept no port on the removed column.
void verifyDeleted(TXsheet& sheet, TXshColumn* column, TFx* fx,
                   const ColumnDeleteFx& plan) {
  bool gone = true;
  for (int index = 0; index < sheet.getColumnCount(); ++index)
    gone &= sheet.getColumn(index) != column;
  TFxSet* internal = sheet.getFxDag()->getInternalFxs();
  for (TFx* removed : plan.removed) gone &= !internal->containsFx(removed);
  for (TFx* consumer : plan.disconnected) {
    gone &= internal->containsFx(consumer);
    for (int port = 0; port < consumer->getInputPortCount(); ++port)
      gone &= !fx || consumer->getInputPort(port)->getFx() != fx;
  }
  if (!gone)
    throw Error("native_error",
                "The editor's column delete differs from the planned one.");
}

// The editor's command as the column header's Delete runs it
// (columnselection.cpp:153, after its reference check), in one block: before
// it a LiveGroupStackUndo, whose undo runs after DeleteColumnsUndo has
// recreated the column object, for the groups, node and lock that undo drops
// (P-LS3), and the context entries.
void deleteInBlock(SceneState& state, int index, bool onlyColumns) {
  TXsheet* sheet    = rootSheet(state);
  ToonzScene* scene = sceneOf(state);
  const int count   = sheet->getColumnCount();
  auto* manager     = TUndoManager::manager();
  auto* groups      = new LiveGroupStackUndo("columns", "Column Delete groups",
                                             scene, sheet, 0u);
  groups->addObject(TStageObjectId::ColumnId(index));
  manager->add(groups);
  manager->add(new LiveContextUndo("columns", scene, sheet,
                                   columnsInserted(index, count - 1), {}));
  std::set<int> indices{index};
  ColumnCmd::deleteColumns(indices, onlyColumns, false);
  groups->captureAfter();
  manager->add(new LiveContextUndo("columns", scene, sheet, {},
                                   columnRemoved(index, count)));
}

SheetOutcome deleteColumn(SceneState& state, const QJsonObject& params) {
  TXsheet* sheet       = rootSheet(state);
  const QString id     = params.value("column_id").toString();
  TXshColumn* column   = liveColumn(state, id);
  TStageObject* object = columnObject(*sheet, column);
  requireLiveDeletable(column, object);
  refuseInstanceColumn(state, column);
  TFx* fx                 = column->getFx();
  const ColumnNames names = liveNames(state);
  requireColumnDeletePolicies(*sheet, object, fx, params, names);
  LiveNames objectNames(state);
  automationRequireRemovable(*sceneOf(state), objectNames, *object);
  automationRequireIkCoverAfter(*sceneOf(state), {{object->getId()}, {}, {}});
  requireNoLiveExpressionRewrite(
      state, columnRemovalRenumbering(indexOf(*sheet, column)), object);
  const std::vector<int> frames = automationReportFrames(params);
  std::vector<Reattached> children;
  for (TStageObject* child : columnChildren(*sheet, object))
    children.push_back(
        {child, automationPlacements(*sceneOf(state), *child, frames)});
  const QString policy      = params.value("fx_policy").toString();
  const ColumnDeleteFx plan = planColumnDeleteFx(*sheet, fx, policy, names);
  const QJsonArray removed  = fxHandles(state, plan.removed);
  const QJsonArray detached = fxHandles(state, plan.disconnected);
  // The editor's command edits the current sheet; R-O8 makes it the root.
  if (TApp::instance()->getCurrentXsheet()->getXsheet() != sheet)
    throw Error("gui_busy", "The editor's current sheet is not the root sheet.",
                {{"reasons", QJsonArray{"sub_xsheet_open"}}});
  const int index = indexOf(*sheet, column);
  const int count = sheet->getColumnCount();
  const TXshColumnP kept(column);
  QJsonObject reset;
  const QJsonObject history =
      commitBlock(state, label(params, "Column Delete"), [&]() {
        reset = withEditorContext(state, [&](const EditorContext&) {
          deleteInBlock(state, index, policy != "delete_exclusive");
          return columnRemoved(index, count);
        });
        verifyDeleted(*sheet, kept.getPointer(), fx, plan);
      });
  const auto fields = [=](SceneState& now) {
    return QJsonObject{
        {"column_id", id},
        {"deleted", true},
        {"fx_removed", removed},
        {"fx_disconnected", detached},
        {"children_reattached", reportReattached(now, children, frames)},
        {"expressions_blocking", QJsonArray()},
        {"notes_reanchored", 0}};
  };
  ScopeCheck::verifyAfter(state, structureScope());
  return {history, fields, reset};
}

// ------------------------------------------------------------- duplicate

// The levels in the order the column first exposes them: the list is capped,
// and a set of pointers would keep an address-dependent part of it.
QJsonArray sharedLevels(SceneState& state, TXsheet& sheet, int index) {
  std::vector<TXshLevel*> levels;
  std::set<TXshLevel*> seen;
  int first = 0, last = -1;
  TXshColumn* column = sheet.getColumn(index);
  if (!column->isEmpty()) column->getRange(first, last);
  for (int row = first; row <= last; ++row)
    if (TXshLevel* level = sheet.getCell(row, index).m_level.getPointer())
      if (seen.insert(level).second) levels.push_back(level);
  QJsonArray handles;
  for (TXshLevel* level : levels)
    if (handles.size() < MaxSharedLevels)
      handles.append(levelHandle(state, level));
  return handles;
}

// The live bounds of a duplicate (contract limits).
void requireDuplicateRoom(TXsheet& sheet, size_t branch) {
  if (sheet.getColumnCount() >= MaxRootColumns)
    throw Error("resource_limit",
                "A live root sheet holds at most 64 columns.");
  if (sheet.getStageObjectTree()->getStageObjectCount() >= MaxStageObjects)
    throw Error("resource_limit",
                "A live root sheet holds at most 128 stage objects.");
  if (sheet.getFxDag()->getInternalFxs()->getFxCount() + int(branch) >
      MaxFxNodes)
    throw Error("resource_limit", "A live root sheet holds at most 64 FX.");
}

// R-C3: the copy is at its place and exposes the source's cells.
void verifyCopy(TXsheet& sheet, const ColumnCopy& copy, int index,
                TXshColumn* source) {
  bool same = sheet.getColumn(index) == copy.column;
  int first = 0, last = -1, copyFirst = 0, copyLast = -1;
  if (!source->isEmpty()) source->getRange(first, last);
  if (!copy.column->isEmpty()) copy.column->getRange(copyFirst, copyLast);
  same &= first == copyFirst && last == copyLast;
  const int from = indexOf(sheet, source);
  for (int row = first; same && row <= last; ++row)
    same &= sheet.getCell(row, from) == sheet.getCell(row, index);
  if (!same)
    throw Error("native_error",
                "The duplicated column differs from its source.");
}

SheetOutcome duplicateColumn(SceneState& state, const QJsonObject& params) {
  TXsheet* sheet     = rootSheet(state);
  TXshColumn* source = liveColumn(state, params.value("column_id").toString());
  const int from     = indexOf(*sheet, source);
  TStageObject* sourceObject = columnObject(*sheet, source);
  requireDuplicableColumn(source, sourceObject);
  refuseInstanceColumn(state, source);
  refuseUncopiedW6(state, source, sourceObject);
  ColumnCopyOptions options;
  options.name    = SceneShared::nameParam(params).toStdString();
  const int count = sheet->getColumnCount();
  requireAutomationPathObjectGrowth(*sceneOf(state));
  const int index = readPosition(params, "position", from + 1, count);
  options.keepParent =
      params.value("parent_policy").toString() == "same_parent";
  automationRequireIkCoverAfter(
      *sceneOf(state), {{},
                        {},
                        {{sourceObject->getId(),
                          options.keepParent ? sourceObject->getParent()
                                             : TStageObjectId::TableId}}});
  requireNoLiveExpressionRewrite(state, columnInsertRenumbering(index));
  options.branch = planColumnDuplicateFx(
      *sheet, source, params.value("fx_policy").toString(), liveNames(state));
  requireDuplicateRoom(*sheet, options.branch.size());
  const QJsonArray levels = sharedLevels(state, *sheet, from);
  const int children =
      int(columnChildren(*sheet, columnObject(*sheet, source)).size());
  const unsigned signals_ = ColumnSignals | FrameCount |
                            (options.branch.empty() ? 0u : unsigned(FxChanged));
  ColumnCopy copy;
  QJsonObject reset;
  const QJsonObject history =
      commitUndo(state, label(params, "Column Duplicate"), [&]() {
        std::unique_ptr<LiveUndo> undo;
        changeOrRestoreCreated(state, undo, [&]() {
          reset = withEditorContext(state, [&](const EditorContext&) {
            copy = duplicateAutomationColumn(*sheet, from, index, options);
            return columnsInserted(index, count);
          });
          if (sheet->getColumn(index) != copy.column)
            throw Error("native_error",
                        "The duplicated column differs from its source.");
          auto inserted = std::make_unique<LiveColumnInsertUndo>(
              sceneOf(state), sheet, index, "Column Duplicate", signals_);
          for (const auto& clone : copy.clones)
            inserted->addClone(clone.second);
          undo = std::move(inserted);
          verifyCopy(*sheet, copy, index, source);
        });
        return undo;
      });
  notifySheet(sceneOf(state), sheet, signals_);
  const TXshColumnP created(copy.column), kept(source);
  std::vector<std::pair<TFxP, TFxP>> clones;
  for (const auto& clone : copy.clones)
    clones.push_back({clone.first, clone.second});
  const auto fields = [=](SceneState& now) {
    QJsonArray map;
    for (const auto& clone : clones)
      map.append(
          QJsonObject{{"source_fx_id", fxHandle(now, clone.first.getPointer())},
                      {"fx_id", fxHandle(now, clone.second.getPointer())}});
    return QJsonObject{
        {"column", describe(now, created.getPointer())},
        {"source_column_id", columnHandle(now, kept.getPointer())},
        {"fx_map", map},
        {"shared_levels", levels},
        {"children_not_copied", children},
        {"independent_curves", true},
        {"scope", rootScope()}};
  };
  ScopeCheck::verifyAfter(state, structureScope());
  return {history, fields, reset};
}

SheetTool columnTool(const QString& mirrors, const QString& description,
                     QList<SchemaNarrowing> narrowing, SheetApply apply) {
  SheetTool tool;
  tool.mirrors     = mirrors;
  tool.description = description;
  tool.narrowing   = std::move(narrowing);
  tool.busyReasons = columnBusyReasons();
  tool.apply       = std::move(apply);
  return tool;
}

}  // namespace

QList<SheetTool> columnsTools() {
  return {
      columnTool("column.create",
                 "Insert an empty level column, named, at a position of the "
                 "open scene's root sheet as one undo step. Annotation "
                 "columns are made with the detached column.create.",
                 {{{}, "properties", 0, {"kind"}}}, createColumn),
      columnTool("column.move",
                 "Move up to 16 columns of the open scene as one block before "
                 "a position, as one undo step.",
                 {{{"column_ids"}, "maxItems", MaxColumns}}, moveColumns),
      columnTool("column.update",
                 "Set a column's name, visibility (camera stand and preview "
                 "apart), lock, opacity or color filter in the open scene as "
                 "one undo step; the editor's own changes of these have none.",
                 {}, updateColumn),
      columnTool("column.delete",
                 "Delete an unlocked level column of the open scene as the "
                 "editor's Delete does, as one undo step that restores its "
                 "groups too. A column feeding effects needs fx_policy, one "
                 "with stage children children_policy reattach_to_parent.",
                 {}, deleteColumn),
      columnTool("column.duplicate",
                 "Duplicate a level column of the open scene as one undo "
                 "step: cells share their levels, the stage object and its "
                 "curves are copied, and exclusive_branch copies the effects "
                 "fed only by the column.",
                 {}, duplicateColumn)};
}

}  // namespace Live
}  // namespace GroundzeroAutomation
