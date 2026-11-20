#include "automation_live_sheet.h"

#include "automation_columns.h"
#include "automation_live_core.h"
#include "automation_live_history.h"
#include "automation_live_sheet_undo.h"
#include "automation_path.h"

#include "toonz/toonzscene.h"
#include "toonz/sceneproperties.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"

#include <QSet>

#include <memory>
#include <set>
#include <vector>

// Live columns: slice S3 of the W4 live sheet contract (gap item 9). Create,
// move and update run the detached tools' native steps (automation_columns.h)
// on the live root sheet with one live-owned undo each (shape (a) of R-U2).
// Delete and duplicate are not built yet (see the w4-sheet report).

namespace GroundzeroAutomation {
namespace Live {
namespace {

constexpr int MaxColumns     = 16;
constexpr int MaxRootColumns = 64;
const unsigned ColumnSignals = XsheetChanged | SceneDirty;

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

// The created column with its stage object (modelled on
// InsertEmptyColumnsUndo, columncommand.cpp:785, without its selection).
class LiveColumnInsertUndo final : public SheetUndo {
public:
  LiveColumnInsertUndo(ToonzScene* scene, TXsheet* sheet, int index)
      : SheetUndo("columns", "Column Create", scene, sheet, ColumnSignals)
      , m_column(sheet->getColumn(index))
      , m_object(sheet->getStageObject(TStageObjectId::ColumnId(index)))
      , m_index(index) {}
  void undo() const override {
    sheet()->removeColumn(m_index);
    notify();
  }
  void redo() const override {
    sheet()->insertColumn(m_index, m_column.getPointer(),
                          m_object.getPointer());
    notify();
  }

private:
  TXshColumnP m_column;
  TStageObjectP m_object;
  int m_index;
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
  void undo() const override { restore(m_before); }
  void redo() const override { restore(m_after); }

private:
  void restore(const std::vector<TXshColumnP>& order) const {
    std::vector<TXshColumn*> columns;
    for (const TXshColumnP& column : order)
      columns.push_back(column.getPointer());
    applyColumnOrder(*sheet(), columns);
    notify();
  }
  std::vector<TXshColumnP> m_before, m_after;
};

// The written fields before and after (modelled on ColumnFlagUndo,
// columncommand.cpp:1723; the editor's own flag changes have no undo).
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

CommitLabel label(const QJsonObject& params, const QString& name) {
  return {"columns", params.value("operation_id").toString(), name};
}

SheetOutcome createColumn(SceneState& state, const QJsonObject& params) {
  TXsheet* sheet  = rootSheet(state);
  const int count = sheet->getColumnCount();
  if (count >= MaxRootColumns)
    throw Error("resource_limit",
                "A live root sheet holds at most 64 columns.");
  const int index =
      params.contains("position") ? params.value("position").toInt() : count;
  if (index < 0 || index > count)
    throw Error("invalid_params", "position lies past the last column.",
                {{"reason", "position"}, {"column_count", count}});
  requireAutomationPathObjectGrowth(*sceneOf(state));
  const std::string name = params.value("name").toString().toStdString();
  TXshColumnP created;
  const QJsonObject history =
      commitUndo(state, label(params, "Column Create"), [&]() {
        insertAutomationColumn(*sheet, index, name);
        created = sheet->getColumn(index);
        if (sheet->getColumnCount() != count + 1)
          throw Error("native_error", "The native column was not inserted.");
        return std::unique_ptr<LiveUndo>(
            new LiveColumnInsertUndo(sceneOf(state), sheet, index));
      });
  notifySheet(sceneOf(state), sheet, ColumnSignals);
  return {history, [created](SceneState& now) {
            return describe(now, created.getPointer());
          }};
}

SheetOutcome moveColumns(SceneState& state, const QJsonObject& params) {
  TXsheet* sheet                        = rootSheet(state);
  const std::vector<TXshColumn*> before = columnOrder(*sheet);
  const int target = params.value("before_position").toInt(0);
  if (target < 0 || target > int(before.size()))
    throw Error("invalid_params", "before_position lies past the last column.",
                {{"reason", "position"}, {"column_count", int(before.size())}});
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
  for (int index = 0; index < int(after.size()); ++index) {
    const int from = int(std::find(before.begin(), before.end(), after[index]) -
                         before.begin());
    if (from != index) moved.push_back({after[index], from});
  }
  const auto fields = [moved](SceneState& now) {
    QJsonArray list;
    for (const auto& entry : moved)
      list.append(QJsonObject{
          {"column_id", columnHandle(now, entry.first.getPointer())},
          {"position_before", entry.second},
          {"position_after",
           indexOf(*rootSheet(now), entry.first.getPointer())}});
    return QJsonObject{
        {"moved", list},
        {"expressions_rewritten", 0},
        {"notes_reanchored", 0},
        {"scope", QJsonObject{{"sheet_path", QJsonArray()},
                              {"definition_level_id", QJsonValue()},
                              {"instance_columns", 0},
                              {"shared", false}}}};
  };
  if (moved.empty()) return {unchangedHistory(state), fields};
  const QJsonObject history =
      commitUndo(state, label(params, "Column Move"), [&]() {
        applyColumnOrder(*sheet, after);
        return std::unique_ptr<LiveUndo>(
            new LiveColumnOrderUndo(sceneOf(state), sheet, before, after));
      });
  notifySheet(sceneOf(state), sheet, ColumnSignals);
  return {history, fields};
}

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
  const QJsonObject history =
      commitUndo(state, label(params, "Column Update"), [&]() {
        writeColumnState(column, object, next);
        if (!(columnState(column, object) == next))
          throw Error("native_error", "The native column fields differ.");
        return std::unique_ptr<LiveUndo>(new LiveColumnUpdateUndo(
            sceneOf(state), sheet, column, current, next));
      });
  notifySheet(sceneOf(state), sheet, ColumnSignals);
  return {history, fields};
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
                 "open scene's root sheet as one undo step.",
                 {}, createColumn),
      columnTool("column.move",
                 "Move up to 16 columns of the open scene as one block before "
                 "a position, as one undo step.",
                 {{{"column_ids"}, "maxItems", MaxColumns}}, moveColumns),
      columnTool("column.update",
                 "Set a column's name, visibility (camera stand and preview "
                 "apart), lock, opacity or color filter in the open scene as "
                 "one undo step; the editor's own changes of these have none.",
                 {}, updateColumn)};
}

}  // namespace Live
}  // namespace GroundzeroAutomation
