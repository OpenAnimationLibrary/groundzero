#include "automation_live_sheet.h"

#include "automation_cells.h"
#include "automation_live_core.h"
#include "automation_live_history.h"
#include "automation_live_sheet_undo.h"

#include "toonz/levelset.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"

#include <QSet>

#include <algorithm>
#include <limits>
#include <memory>
#include <vector>

// Live cells and exposure: slice S2 of the W4 live sheet contract (gap item
// 8). Each tool plans with the detached cell planner on the live root sheet
// (planCellCall, the same checks and errors as cells.*), applies the plans
// with the same native primitives (applyCellPlan) and adds one
// LiveCellsUndo (shape (a) of R-U2). Equality with the detached tool holds by
// construction; the three-way case compares it with the editor's commands.

namespace GroundzeroAutomation {
namespace Live {
namespace {

constexpr int MaxColumns        = 16;
constexpr int MaxRowsPerColumn  = 4096;
constexpr int MaxChangedPerCall = 16384;
constexpr int MaxRetimeRows     = 4096;
constexpr int MaxReplacePairs   = 256;

// The live root sheet and live handles, as the cell planner reads them.
class LiveCells final : public CellSheet {
public:
  explicit LiveCells(SceneState& state) : m_state(state) {}
  TXsheet& sheet() override { return *rootSheet(m_state); }
  TXshColumn* column(const QString& id) override {
    TXshColumn* column = resolveColumn(m_state, id);
    columnIndex(column);
    return column;
  }
  int columnIndex(TXshColumn* column) override {
    TXsheet& root = sheet();
    for (int index = 0; index < root.getColumnCount(); ++index)
      if (root.getColumn(index) == column) return index;
    throw Error("target_deleted",
                "The column left the root sheet; inspect the current scene.");
  }
  TXshLevel* level(const QString& id) override {
    TXshLevel* level      = resolveLevel(m_state, id);
    const TLevelSet* cast = sceneOf(m_state)->getLevelSet();
    for (int index = 0; index < cast->getLevelCount(); ++index)
      if (cast->getLevel(index) == level) return level;
    throw Error("target_deleted",
                "The level left the scene; inspect the current scene.");
  }

private:
  SceneState& m_state;
};

// Per column, the rows [first, last] that one edit changes, before and after,
// and the column's name (modelled on RenameCellsUndo and DeleteCellsUndo,
// cellselection.cpp). Restores with clearCells then setCells per held run.
class LiveCellsUndo final : public SheetUndo {
public:
  LiveCellsUndo(ToonzScene* scene, TXsheet* sheet)
      : SheetUndo("cells", "Cells", scene, sheet,
                  FrameCount | XsheetChanged | SceneDirty) {}

  void addPlan(const CellPlan& plan) {
    Image image;
    image.column = plan.column;
    image.first  = std::min(rangeFirst(plan.before), rangeFirst(plan.after));
    image.last   = std::max(plan.before.last(), plan.after.last());
    image.before = read(image);
    image.nameBefore = name(image);
    m_images.push_back(image);
  }
  // cells.insert and cells.remove shift later rows: the person's frame
  // follows (core context helpers; a no-op until the seam is wired).
  void setRows(int at, int delta) {
    m_rows.rowsAt    = at;
    m_rows.rowsDelta = delta;
  }
  void captureAfter() {
    for (Image& image : m_images) {
      image.after     = read(image);
      image.nameAfter = name(image);
    }
  }
  void undo() const override {
    for (auto it = m_images.rbegin(); it != m_images.rend(); ++it)
      write(*it, it->before, it->nameBefore);
    SheetContextRemap back = m_rows;
    back.rowsDelta         = -m_rows.rowsDelta;
    followSheetContext(scene(), back);
    notify();
  }
  void redo() const override {
    for (const Image& image : m_images)
      write(image, image.after, image.nameAfter);
    followSheetContext(scene(), m_rows);
    notify();
  }
  int getSize() const override {
    int cells = 0;
    for (const Image& image : m_images)
      cells += int(image.before.size() + image.after.size());
    return int(sizeof(*this)) + cells * int(sizeof(TXshCell));
  }

private:
  struct Image final {
    TXshColumnP column;
    int first = 0, last = -1;
    std::vector<TXshCell> before, after;
    std::string nameBefore, nameAfter;
  };

  static int rangeFirst(const CellModel& cells) {
    return cells.empty() ? std::numeric_limits<int>::max() : cells.first();
  }
  int index(const Image& image) const {
    for (int column = 0; column < sheet()->getColumnCount(); ++column)
      if (sheet()->getColumn(column) == image.column.getPointer())
        return column;
    throw Error("native_error", "A live cell undo lost its column.");
  }
  TStageObject* object(const Image& image) const {
    return sheet()->getStageObjectTree()->getStageObject(
        TStageObjectId::ColumnId(index(image)), false);
  }
  std::string name(const Image& image) const {
    TStageObject* owner = object(image);
    return owner ? owner->getName() : std::string();
  }
  std::vector<TXshCell> read(const Image& image) const {
    std::vector<TXshCell> cells;
    const int column = index(image);
    for (int row = image.first; row <= image.last; ++row)
      cells.push_back(sheet()->getCell(row, column));
    return cells;
  }
  void write(const Image& image, const std::vector<TXshCell>& cells,
             const std::string& columnName) const {
    const int column = index(image);
    const int count  = image.last - image.first + 1;
    if (count > 0) sheet()->clearCells(image.first, column, count);
    for (int at = 0; at < count;) {
      if (cells[at].isEmpty()) {
        ++at;
        continue;
      }
      int end = at;
      while (end < count && !cells[end].isEmpty()) ++end;
      sheet()->setCells(image.first + at, column, end - at, &cells[at]);
      at = end;
    }
    TStageObject* owner = object(image);
    if (owner && owner->getName() != columnName) owner->setName(columnName);
  }

  std::vector<Image> m_images;
  SheetContextRemap m_rows;
};

// The rows cells.insert and cells.remove shift: rowsAt and rowsDelta.
SheetContextRemap shiftedRows(const QString& method,
                              const QJsonObject& params) {
  SheetContextRemap remap;
  const int sign = method == "cells.insert"   ? 1
                   : method == "cells.remove" ? -1
                                              : 0;
  if (sign == 0) return remap;
  remap.rowsAt    = params.value("start_frame").toInt();
  remap.rowsDelta = sign * params.value("length").toInt();
  return remap;
}

// The live bounds of D-LS-18 on a planned call.
void requireLiveBounds(const std::vector<const CellPlan*>& changed) {
  int cells = 0;
  for (const CellPlan* plan : changed) {
    cells += plan->before.changedRows(plan->after);
    if (plan->after.span() > MaxRowsPerColumn)
      throw Error("resource_limit",
                  "A live cell edit leaves at most 4096 rows in a column.",
                  {{"column_id", plan->columnId}});
  }
  if (cells > MaxChangedPerCall)
    throw Error("resource_limit",
                "A live cell edit changes at most 16384 cells.");
}

// R-C3: outside the changed columns' exposures the scene is as it was.
QJsonObject outsideCells(QJsonObject snapshot, const QSet<QString>& columns) {
  QJsonObject scene = snapshot.value("scene").toObject();
  scene.remove("dirty");
  snapshot["scene"] = scene;
  QJsonArray kept;
  for (const QJsonValue& value : snapshot.value("columns").toArray()) {
    QJsonObject column = value.toObject();
    if (columns.contains(column.value("column_id").toString()))
      column.remove("exposures");
    kept.append(column);
  }
  snapshot["columns"] = kept;
  return snapshot;
}

SheetOutcome applyCells(SceneState& state, const QString& method,
                        const QJsonObject& params) {
  LiveCells cells(state);
  const CellCall call = planCellCall(cells, method, params);
  std::vector<const CellPlan*> changed;
  QSet<QString> changedIds;
  for (const CellPlan& plan : call.plans)
    if (!plan.before.equals(plan.after)) {
      changed.push_back(&plan);
      changedIds.insert(plan.columnId);
    }
  requireLiveBounds(changed);
  const QJsonObject fields = describeCellCall(call);
  const auto describe      = [fields](SceneState&) { return fields; };
  if (changed.empty()) return {unchangedHistory(state), describe};
  const QJsonObject before = snapshotValue(state);
  TXsheet* sheet           = rootSheet(state);
  auto undo = std::make_unique<LiveCellsUndo>(sceneOf(state), sheet);
  for (const CellPlan* plan : changed) undo->addPlan(*plan);
  const SheetContextRemap rows = shiftedRows(method, params);
  undo->setRows(rows.rowsAt, rows.rowsDelta);
  QJsonObject reset;
  const QJsonObject history = commitUndo(
      state, {"cells", params.value("operation_id").toString(), "Cells"},
      [&]() {
        reset = runInEditorContext(state, [&]() {
          for (const CellPlan* plan : changed) applyCellPlan(*sheet, *plan);
          return rows;
        });
        undo->captureAfter();
        return std::unique_ptr<LiveUndo>(std::move(undo));
      });
  // Checked before the notification: the editor answers it by creating any
  // missing column stage objects, which is not this edit's change.
  requireOutsideUnchanged(
      before, snapshotValue(state), [&](QJsonObject snapshot) {
        return outsideCells(std::move(snapshot), changedIds);
      });
  notifySheet(sceneOf(state), sheet, FrameCount | XsheetChanged | SceneDirty);
  return {history, describe, reset};
}

SheetTool cellTool(const QString& mirrors, const QString& description,
                   QList<SchemaNarrowing> narrowing) {
  SheetTool tool;
  tool.mirrors     = mirrors;
  tool.description = description;
  tool.narrowing   = std::move(narrowing);
  tool.busyReasons =
      QStringList{"sub_xsheet_open", "xsheet_drag", "cell_editor_open"};
  const QString method = mirrors;
  tool.apply = [method](SceneState& state, const QJsonObject& params) {
    return applyCells(state, method, params);
  };
  return tool;
}

}  // namespace

QList<SheetTool> cellsTools() {
  const SchemaNarrowing columns{{"column_ids"}, "maxItems", MaxColumns};
  return {
      cellTool("cells.set",
               "Write explicit runs of drawings and blanks into up to 16 level "
               "columns of the open scene as one undo step; later rows never "
               "shift. overwrite false refuses an occupied row.",
               {{{"columns"}, "maxItems", MaxColumns}}),
      cellTool("cells.insert",
               "Insert blank rows at a frame in up to 16 level columns of the "
               "open scene as one undo step, shifting their later cells down.",
               {columns}),
      cellTool("cells.remove",
               "Remove an interval of rows from up to 16 level columns of the "
               "open scene as one undo step, shifting their later cells up.",
               {columns}),
      cellTool("cells.replace",
               "Replace exposure references in an interval of up to 16 level "
               "columns of the open scene as one undo step: a whole level by "
               "another, or up to 256 drawing pairs. Timing does not change.",
               {columns, {{"mapping", "pairs"}, "maxItems", MaxReplacePairs}}),
      cellTool("cells.retime",
               "Apply one native timing operation to the same interval of up "
               "to 16 level columns of the open scene as one undo step.",
               {columns, {{"length"}, "maximum", MaxRetimeRows}})};
}

}  // namespace Live
}  // namespace GroundzeroAutomation
