#include "automation_cast.h"

#include "automation.h"
#include "automation_scene_shared.h"

#include "toonz/toonzscene.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshlevel.h"
#include "toonz/txsheet.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QList>

#include <algorithm>
#include <vector>

namespace GroundzeroAutomation {

using namespace SceneShared;

namespace {

constexpr int MaxColumns       = 256;
constexpr int MaxRuns          = 64;
constexpr int MaxLevelsPerRow  = 16;
constexpr int MaxMembers       = 64;
constexpr qint64 MaxCellsRead  = 1000000;
const QString RevisionPattern  = "^(0|[1-9][0-9]*)$";

// A reference column is the native flag state preview off, camera stand on.
bool isReference(TXshColumn* column) {
  return column && !column->getSoundColumn() && column->getCellColumn() &&
         !column->isPreviewVisible() && column->isCamstandVisible();
}

struct Shown final {
  QJsonArray runs;
  bool truncated   = false;
  int cells        = 0;
  int first        = -1;
  int last         = -1;
  QList<TXshLevel*> levels;
};

void addRun(Document& document, Shown& shown, int first, int last,
            const TXshCell& cell) {
  if (shown.runs.size() >= MaxRuns) {
    shown.truncated = true;
    return;
  }
  shown.runs.append(
      QJsonObject{{"first_frame", first},
                  {"last_frame", last},
                  {"level_id", document.idForLevel(cell.m_level.getPointer())},
                  {"drawing_id", drawingId(cell.m_frameId)}});
}

// The runs of equal cells of one column, within the shared cell budget.
Shown shownCells(Document& document, TXshCellColumn* column, qint64& budget,
                 bool& complete) {
  Shown shown;
  int first = 0, last = -1;
  if (!column->getRange(first, last)) return shown;
  if (qint64(last) - first + 1 > budget) {
    complete = false;
    return shown;
  }
  budget -= qint64(last) - first + 1;
  shown.first = first;
  shown.last  = last;
  int start   = -1;
  TXshCell open;
  for (int row = first; row <= last + 1; ++row) {
    const TXshCell cell = row <= last ? column->getCell(row) : TXshCell();
    if (start >= 0 && !(cell == open)) {
      addRun(document, shown, start, row - 1, open);
      start = -1;
    }
    if (cell.isEmpty()) continue;
    ++shown.cells;
    if (start < 0) {
      start = row;
      open  = cell;
    }
    TXshLevel* level = cell.m_level.getPointer();
    if (!shown.levels.contains(level)) shown.levels.append(level);
  }
  return shown;
}

QJsonArray memberRows(const QJsonObject& record) {
  QJsonArray members;
  for (const QJsonValue& value : record.value("sources").toArray()) {
    if (members.size() >= MaxMembers) break;
    const QJsonObject source = value.toObject();
    members.append(QJsonObject{
        {"drawing_id", source.value("drawing_id")},
        {"name", source.value("name")},
        {"label", source.value("label").isString() ? source.value("label")
                                                    : QJsonValue()},
        {"sha256", source.value("sha256")},
        {"bytes", source.value("bytes")}});
  }
  return members;
}

// Where a level's drawings came from: its intake record, when it has one.
QJsonObject levelProvenance(Document& document, TXshLevel* level) {
  const QString id         = document.idForLevel(level);
  const QJsonObject record = document.intake.value(id);
  const bool recorded      = !record.isEmpty();
  QJsonValue kind;
  if (recorded)
    kind = record.value("source_kind").isString() ? record.value("source_kind")
                                                  : QJsonValue("files");
  return {{"level_id", id},
          {"name", QString::fromStdWString(level->getName())},
          {"recorded", recorded},
          {"storage", recorded ? record.value("storage") : QJsonValue()},
          {"source_kind", kind},
          {"source_directory",
           recorded ? record.value("source_directory") : QJsonValue()},
          {"member_total", record.value("sources").toArray().size()},
          {"members", memberRows(record)}};
}

QJsonObject rowOf(Document& document, TXshColumn* column, qint64& budget,
                  bool& complete) {
  const QJsonObject base = describeColumn(document, column);
  const Shown shown =
      shownCells(document, column->getCellColumn(), budget, complete);
  QJsonArray levels;
  for (TXshLevel* level : shown.levels) {
    if (levels.size() >= MaxLevelsPerRow) break;
    levels.append(levelProvenance(document, level));
  }
  return {{"column_id", base.value("column_id")},
          {"position", base.value("position")},
          {"name", base.value("name")},
          {"locked", column->isLocked()},
          {"preview_visible", column->isPreviewVisible()},
          {"camstand_visible", column->isCamstandVisible()},
          {"render_excluded", !column->isPreviewVisible()},
          {"opacity", base.value("opacity")},
          {"opacity_byte", int(column->getOpacity())},
          {"first_frame",
           shown.first < 0 ? QJsonValue() : QJsonValue(shown.first)},
          {"last_frame", shown.last < 0 ? QJsonValue() : QJsonValue(shown.last)},
          {"cell_count", shown.cells},
          {"shown", shown.runs},
          {"shown_truncated", shown.truncated},
          {"levels", levels}};
}

QJsonObject viewOperations() {
  return {{"member", "cells.set"},
          {"span", "cells.*"},
          {"opacity", "column.update"},
          {"viewer_visibility", "column.update"},
          {"lock", "column.update"},
          {"placement", "object.*"},
          {"panel_view", "live.session.set"}};
}

QJsonValue listReferences(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error(
        "stale_revision", "Refresh scene.summary before listing references.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
  const int offset = integerParam(params, "offset", 0, 4096, 0);
  const int limit  = integerParam(params, "limit", 1, MaxColumns, 64);
  TXsheet* sheet   = document.scene->getXsheet();
  std::vector<TXshColumn*> columns;
  for (int index = 0; index < sheet->getColumnCount(); ++index)
    if (isReference(sheet->getColumn(index)))
      columns.push_back(sheet->getColumn(index));
  QJsonArray rows;
  qint64 budget = MaxCellsRead;
  bool complete = true;
  for (int index = offset;
       index < int(columns.size()) && rows.size() < limit; ++index)
    rows.append(rowOf(document, columns[size_t(index)], budget, complete));
  const int end = offset + rows.size();
  return QJsonObject{
      {"document_id", document.id},
      {"revision", document.revisionText()},
      {"scope", "scene"},
      {"sheets", "top"},
      {"complete", complete},
      {"references", rows},
      {"total", int(columns.size())},
      {"offset", offset},
      {"next_offset",
       end < int(columns.size()) ? QJsonValue(end) : QJsonValue()},
      {"user_profile_reference_panel", "not_accessible_from_worker"},
      {"board_editing", "external_pureref_only"},
      {"view_operations", viewOperations()},
      {"external_only",
       QJsonArray{"text", "layout", "groups", "board_editing"}}};
}

}  // namespace

QJsonArray castReferenceOperations() {
  const QJsonObject handle{{"type", "string"},
                           {"minLength", 1},
                           {"maxLength", 128},
                           {"pattern", "^[A-Za-z0-9_-]+$"}};
  return {operation(
      "reference.list",
      "List the top sheet's reference columns (preview off, camera stand "
      "on): what each shows per frame range, its opacity, lock and the "
      "intake record of its levels. Reference columns never render.",
      {{"document_id", handle},
       {"expected_revision", QJsonObject{{"type", "string"},
                                         {"minLength", 1},
                                         {"maxLength", 20},
                                         {"pattern", RevisionPattern}}},
       {"offset", integerSchema(0, 4096)},
       {"limit", integerSchema(1, MaxColumns)}},
      {"document_id", "expected_revision"}, false)};
}

QJsonValue executeCastReference(Context& context, const QString& method,
                                const QJsonObject& params) {
  if (method != "reference.list")
    throw Error("unknown_method", "Unknown reference operation: " + method);
  return listReferences(context, params);
}

}  // namespace GroundzeroAutomation
