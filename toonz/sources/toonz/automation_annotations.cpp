#include "automation_annotations.h"
#include "automation_notes.h"
#include "automation_scene_host.h"
#include "automation_scene_shared.h"

#include "toonz/sceneproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsoundtextcolumn.h"
#include "toonz/txshsoundtextlevel.h"
#include "toonz/txsheet.h"

#include <algorithm>
#include <map>
#include <set>

namespace GroundzeroAutomation {
namespace {

using namespace SceneShared;

constexpr int MaxRowsPerCall    = 10000;
constexpr int MaxRunsPerCall    = 1024;
constexpr int MaxTextChars      = 1024;
constexpr int MaxTextsPerColumn = 10000;
constexpr int MaxMarkColumns    = 64;
constexpr int CellMarkCount     = 12;
constexpr int MaxMarkNameChars  = 64;

[[noreturn]] void annotationInvalid(const QString& message,
                                    const QString& reason,
                                    QJsonObject details = {}) {
  details.insert("reason", reason);
  throw Error("invalid_params", message, details);
}

void annotationRevision(Document& document, const QJsonObject& params) {
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error(
        "stale_revision", "Refresh scene.summary before continuing.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
}

int positionIn(TXsheet* sheet, TXshColumn* column) {
  for (int index = 0; index < sheet->getColumnCount(); ++index)
    if (sheet->getColumn(index) == column) return index;
  throw Error("invalid_handle", "The column is not in this sheet.",
              {{"reason", "not_in_sheet"}});
}

// ---------------------------------------------------- annotation columns

using RowTexts = std::map<int, QString>;

TXshSoundTextLevel* textLevelOf(const TXshCell& cell) {
  return cell.m_level ? cell.getSoundTextLevel() : nullptr;
}

QString textOf(const TXshCell& cell) {
  TXshSoundTextLevel* level = textLevelOf(cell);
  const int index           = cell.m_frameId.getNumber() - 1;
  return level && index >= 0 ? level->getFrameText(index) : QString();
}

RowTexts columnTexts(TXshCellColumn* column) {
  RowTexts rows;
  int first = 0, last = -1;
  if (!column->getRange(first, last)) return rows;
  for (int row = first; row <= last; ++row) {
    const TXshCell& cell = column->getCell(row);
    if (!cell.isEmpty()) rows[row] = textOf(cell);
  }
  return rows;
}

std::wstring firstLevelName(TXshCellColumn* column) {
  int first = 0, last = -1;
  if (!column->getRange(first, last)) return std::wstring();
  for (int row = first; row <= last; ++row)
    if (TXshSoundTextLevel* level = textLevelOf(column->getCell(row)))
      return level->getName();
  return std::wstring();
}

int textCount(TXshCellColumn* column) {
  int first = 0, last = -1;
  if (!column->getRange(first, last)) return 0;
  for (int row = first; row <= last; ++row)
    if (TXshSoundTextLevel* level = textLevelOf(column->getCell(row)))
      return level->m_framesText.size();
  return 0;
}

// The column's cells become exactly `rows`, each on a frame of one text level
// the column owns: a text shared by several rows is one frame, in order of
// first appearance. A level a native clone shares with another column is
// never edited (probe P-17): the column gets a new one.
void rebuildColumn(TXshSoundTextColumn* column, const RowTexts& rows) {
  const std::wstring name = firstLevelName(column);
  int first = 0, last = -1;
  if (column->getRange(first, last))
    column->clearCells(first, last - first + 1);
  if (rows.empty()) return;
  TSmartPointerT<TXshSoundTextLevel> level = new TXshSoundTextLevel(name);
  level->setType(SND_TXT_XSHLEVEL);
  std::map<QString, int> frames;
  for (const auto& row : rows) {
    auto found = frames.find(row.second);
    if (found == frames.end()) {
      const int index = int(frames.size());
      level->setFrameText(index, row.second);
      found = frames.emplace(row.second, index).first;
    }
    column->setCell(row.first,
                    TXshCell(level.getPointer(), TFrameId(found->second + 1)));
  }
}

QJsonObject annotationRecord(Document& document, TXshColumn* column) {
  TXsheet* sheet       = document.scene->getXsheet();
  const int index      = positionIn(sheet, column);
  TStageObject* object = sheet->getStageObjectTree()->getStageObject(
      TStageObjectId::ColumnId(index), false);
  return {{"column_id", document.idForColumn(column)},
          {"object_id",
           object ? QJsonValue(document.idForObject(object)) : QJsonValue()},
          {"position", index},
          {"name", object ? QString::fromStdString(object->getName())
                          : QString("Col%1").arg(index + 1)},
          {"kind", "annotation"},
          {"texts", textCount(column->getCellColumn())},
          {"last_frame", column->getMaxFrame()}};
}

struct TextRun final {
  int start;
  int length;
  bool clears;
  QString text;
};

std::vector<TextRun> readTextRuns(const QJsonObject& params) {
  std::vector<TextRun> runs;
  qint64 rows = 0;
  for (const QJsonValue& value : params.value("runs").toArray()) {
    const QJsonObject item = value.toObject();
    TextRun run;
    run.start  = item.value("start_row").toInt();
    run.length = item.value("length").toInt();
    run.clears = item.value("text").isNull();
    run.text   = run.clears ? QString() : item.value("text").toString();
    if (run.start + qint64(run.length) - 1 > MaxNoteRow)
      annotationInvalid("A run reaches past row 999999.", "row_limit",
                        {{"start_row", run.start}});
    if (!run.clears && run.text.toUcs4().size() > MaxTextChars)
      annotationInvalid("A text holds at most 1024 characters.", "text_length");
    for (uint point : run.text.toUcs4())
      if ((point < 0x20 && point != '\n' && point != '\t') ||
          (point >= 0x7F && point <= 0x9F))
        annotationInvalid(
            "A text may not hold control characters other than LF and TAB.",
            "control_character");
    rows += run.length;
    runs.push_back(run);
  }
  if (rows > MaxRowsPerCall)
    annotationInvalid("A call sets at most 10000 rows.", "rows_per_call",
                      {{"limit", MaxRowsPerCall}});
  std::sort(runs.begin(), runs.end(), [](const TextRun& a, const TextRun& b) {
    return a.start < b.start;
  });
  for (size_t index = 1; index < runs.size(); ++index)
    if (runs[index].start < runs[index - 1].start + runs[index - 1].length)
      annotationInvalid("Runs may not overlap.", "overlapping_runs",
                        {{"start_row", runs[index].start}});
  return runs;
}

// The rows the runs change in `rows` (applied in place); the occupied rows
// that differ and `overwrite` does not allow are returned.
int applyTextRuns(RowTexts& rows, const std::vector<TextRun>& runs,
                  bool overwrite, QJsonArray& occupied) {
  int changed = 0;
  for (const TextRun& run : runs) {
    for (int row = run.start; row < run.start + run.length; ++row) {
      const auto found = rows.find(row);
      if (run.clears) {
        if (found == rows.end()) continue;
        rows.erase(found);
        ++changed;
        continue;
      }
      if (found != rows.end() && found->second == run.text) continue;
      if (found != rows.end() && !overwrite) {
        if (occupied.size() < 64) occupied.append(row);
        continue;
      }
      rows[row] = run.text;
      ++changed;
    }
  }
  return changed;
}

TXshSoundTextColumn* annotationColumn(Document& document,
                                      const QJsonObject& params, bool writes) {
  TXshColumn* column = document.column(requiredString(params, "column_id"));
  positionIn(document.scene->getXsheet(), column);
  TXshSoundTextColumn* annotation = column->getSoundTextColumn();
  if (!annotation)
    throw Error("incompatible_column",
                "The column is not an annotation column.",
                {{"reason", "not_annotation"}});
  if (writes && column->isLocked())
    throw Error("locked", "Unlock the column before changing it.");
  return annotation;
}

QJsonValue setText(Context& context, const QJsonObject& params) {
  Document& document              = getDocument(context, params);
  TXshSoundTextColumn* annotation = annotationColumn(document, params, true);
  const std::vector<TextRun> runs = readTextRuns(params);
  RowTexts rows                   = columnTexts(annotation);
  QJsonArray occupied;
  const int changed =
      applyTextRuns(rows, runs, params.value("overwrite").toBool(), occupied);
  if (!occupied.isEmpty())
    throw Error("occupied_cells",
                "Rows of the column already hold other text; give overwrite "
                "to replace it.",
                {{"rows", occupied}});
  std::set<QString> distinct;
  for (const auto& row : rows) distinct.insert(row.second);
  if (distinct.size() > size_t(MaxTextsPerColumn))
    throw Error("resource_limit",
                "A column holds at most 10000 distinct texts.",
                {{"limit", MaxTextsPerColumn}});
  if (changed > 0) {
    context.markMutationStarted();
    rebuildColumn(annotation, rows);
  }
  return QJsonObject{{"column", annotationRecord(document, annotation)},
                     {"rows_changed", changed}};
}

// ------------------------------------------------------------ cell marks

QJsonObject markDefinition(int id, const TSceneProperties::CellMark& mark) {
  return {{"mark_id", id},
          {"name", mark.name},
          {"color", QJsonObject{{"r", int(mark.color.r)},
                                {"g", int(mark.color.g)},
                                {"b", int(mark.color.b)}}}};
}

QJsonObject cellMarkDefinition(ToonzScene& scene, int id) {
  return markDefinition(id, scene.getProperties()->getCellMarks().at(id));
}

void requireDefinitions(ToonzScene& scene) {
  if (scene.getProperties()->getCellMarks().size() != CellMarkCount)
    throw Error("unsupported_content",
                "The scene does not list 12 cell-mark definitions.",
                {{"reason", "cell_mark_definitions"}});
}

TXshCellColumn* markColumn(Document& document, const QString& id) {
  TXshColumn* column = document.column(id);
  positionIn(document.scene->getXsheet(), column);
  TXshCellColumn* cells = column->getCellColumn();
  if (!cells)
    throw Error("incompatible_column", "The column holds no cells.",
                {{"reason", "no_cells"}});
  return cells;
}

QJsonArray marksIn(TXshCellColumn* column, int start, int length) {
  QJsonArray marks;
  const QMap<int, int> all = column->getCellMarks();
  for (auto it = all.lowerBound(start);
       it != all.end() && it.key() < start + length; ++it) {
    if (it.value() < 0 || it.value() >= CellMarkCount)
      throw Error("unsupported_content",
                  "A cell mark names a definition outside 0 to 11.",
                  {{"row", it.key()}, {"reason", "mark_id"}});
    marks.append(QJsonObject{{"row", it.key()}, {"mark_id", it.value()}});
  }
  return marks;
}

QJsonArray markColumns(Document& document, const QJsonObject& params) {
  TXsheet* sheet = document.scene->getXsheet();
  QJsonArray handles;
  if (params.contains("column_ids")) {
    handles = params.value("column_ids").toArray();
  } else {
    for (int index = 0;
         index < sheet->getColumnCount() && handles.size() < MaxMarkColumns;
         ++index)
      if (TXshColumn* column = sheet->getColumn(index))
        if (column->getCellColumn())
          handles.append(document.idForColumn(column));
  }
  return handles;
}

QJsonValue listMarks(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  annotationRevision(document, params);
  requireDefinitions(*document.scene);
  const int start  = params.value("start_row").toInt();
  const int length = params.value("length").toInt();
  QJsonArray definitions;
  for (int id = 0; id < CellMarkCount; ++id)
    definitions.append(cellMarkDefinition(*document.scene, id));
  QJsonArray columns;
  for (const QJsonValue& handle : markColumns(document, params)) {
    TXshCellColumn* cells = markColumn(document, handle.toString());
    columns.append(QJsonObject{{"column_id", handle},
                               {"marks", marksIn(cells, start, length)}});
  }
  TXshColumn* camera = document.scene->getXsheet()->getColumn(-1);
  const int cameraMarks =
      camera && camera->getCellColumn()
          ? int(marksIn(camera->getCellColumn(), start, length).size())
          : 0;
  return QJsonObject{{"document_id", document.id},
                     {"revision", document.revisionText()},
                     {"definitions", definitions},
                     {"columns", columns},
                     {"camera_column_marks", cameraMarks}};
}

QJsonValue setMarks(Context& context, const QJsonObject& params) {
  Document& document    = getDocument(context, params);
  const QString handle  = requiredString(params, "column_id");
  TXshCellColumn* cells = markColumn(document, handle);
  if (document.column(handle)->isLocked())
    throw Error("locked", "Unlock the column before changing it.");
  std::map<int, int> wanted;
  for (const QJsonValue& value : params.value("marks").toArray()) {
    const QJsonObject mark = value.toObject();
    const int row          = mark.value("row").toInt();
    if (!wanted
             .emplace(row, mark.value("mark_id").isNull()
                               ? -1
                               : mark.value("mark_id").toInt())
             .second)
      annotationInvalid("A row is named twice.", "duplicate_row",
                        {{"row", row}});
  }
  int changed = 0;
  for (const auto& mark : wanted)
    if (cells->getCellMark(mark.first) != mark.second) ++changed;
  if (changed > 0) {
    context.markMutationStarted();
    for (const auto& mark : wanted) cells->setCellMark(mark.first, mark.second);
  }
  return QJsonObject{{"column_id", handle}, {"changed", changed}};
}

QJsonValue defineMark(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  ToonzScene& scene  = *document.scene;
  requireDefinitions(scene);
  if (!params.contains("name") && !params.contains("color"))
    annotationInvalid("Give at least one of name or color.",
                      "nothing_to_change");
  const int id                    = params.value("mark_id").toInt();
  TSceneProperties::CellMark mark = scene.getProperties()->getCellMark(id);
  if (params.contains("name")) mark.name = params.value("name").toString();
  if (params.contains("color")) {
    const QJsonObject color = params.value("color").toObject();
    mark.color = TPixel32(color.value("r").toInt(), color.value("g").toInt(),
                          color.value("b").toInt());
  }
  if (!(mark == scene.getProperties()->getCellMark(id))) {
    context.markMutationStarted();
    scene.getProperties()->setCellMark(mark, id);
  }
  return QJsonObject{
      {"definition", cellMarkDefinition(scene, id)},
      {"is_default_set", scene.getProperties()->hasDefaultCellMarks()}};
}

// ------------------------------------------------------------- admission

[[noreturn]] void outside(const QString& reason, QJsonObject details = {}) {
  annotationInvalid("Annotation content is outside the detached profile.",
                    reason, details);
}

void checkMarks(TXshCellColumn* column, int position) {
  const QMap<int, int> marks = column->getCellMarks();
  for (auto it = marks.begin(); it != marks.end(); ++it)
    if (it.key() < 0 || it.key() > MaxNoteRow || it.value() < 0 ||
        it.value() >= CellMarkCount)
      outside("cell_mark", {{"column_position", position}, {"row", it.key()}});
}

void checkTexts(TXshSoundTextColumn* column, int position) {
  int first = 0, last = -1;
  if (!column->getRange(first, last)) return;
  std::set<TXshSoundTextLevel*> seen;
  for (int row = first; row <= last; ++row) {
    const TXshCell& cell = column->getCell(row);
    if (cell.isEmpty()) continue;
    TXshSoundTextLevel* level = textLevelOf(cell);
    if (!level) outside("annotation_level", {{"column_position", position}});
    const int number = cell.m_frameId.getNumber();
    if (number < 1 || number > level->m_framesText.size())
      outside("annotation_frame",
              {{"column_position", position}, {"row", row}});
    if (!seen.insert(level).second) continue;
    if (level->m_framesText.size() > MaxTextsPerColumn)
      outside("annotation_texts", {{"column_position", position}});
    for (const QString& text : level->m_framesText)
      if (text.toUcs4().size() > MaxTextChars)
        outside("annotation_text_length", {{"column_position", position}});
  }
}

// ---------------------------------------------------------------- schemas

QJsonObject runsSchema() {
  const QJsonObject text{{"oneOf", QJsonArray{annotationText(1, MaxTextChars),
                                              QJsonObject{{"type", "null"}}}}};
  return {
      {"type", "array"},
      {"items", annotationObject({{"start_row", integerSchema(0, MaxNoteRow)},
                                  {"length", integerSchema(1, MaxRowsPerCall)},
                                  {"text", text}},
                                 {"start_row", "length", "text"})},
      {"minItems", 1},
      {"maxItems", MaxRunsPerCall}};
}

QJsonObject marksSchema() {
  const QJsonObject mark{
      {"oneOf", QJsonArray{integerSchema(0, CellMarkCount - 1),
                           QJsonObject{{"type", "null"}}}}};
  return {{"type", "array"},
          {"items", annotationObject({{"row", integerSchema(0, MaxNoteRow)},
                                      {"mark_id", mark}},
                                     {"row", "mark_id"})},
          {"minItems", 1},
          {"maxItems", MaxRowsPerCall}};
}

}  // namespace

QJsonObject annotationId() {
  return {{"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
}

QJsonObject annotationText(int minLength, int maxLength) {
  return {
      {"type", "string"}, {"minLength", minLength}, {"maxLength", maxLength}};
}

QJsonObject annotationColor() {
  return annotationObject({{"r", integerSchema(0, 255)},
                           {"g", integerSchema(0, 255)},
                           {"b", integerSchema(0, 255)}},
                          {"r", "g", "b"});
}

QJsonObject annotationObject(const QJsonObject& properties,
                             const QJsonArray& required) {
  return {{"type", "object"},
          {"properties", properties},
          {"required", required},
          {"additionalProperties", false}};
}

QJsonObject annotationTool(const QString& name, const QString& description,
                           QJsonObject properties, QJsonArray required,
                           bool writes, bool scoped) {
  properties.insert("document_id", annotationId());
  properties.insert("expected_revision", annotationId());
  required.append("document_id");
  required.append("expected_revision");
  if (scoped) properties.insert("sheet_path", sheetPathSchema());
  return operation(name, description, properties, required, writes);
}

bool isAnnotationColumn(TXshColumn* column) {
  return column && column->getSoundTextColumn();
}

void insertAutomationAnnotationColumn(TXsheet& sheet, int index,
                                      const std::string& name) {
  auto* column = new TXshSoundTextColumn();
  column->setXsheet(&sheet);
  sheet.insertColumn(index, column);
  sheet.getStageObject(TStageObjectId::ColumnId(index))->setName(name);
}

QJsonArray annotationTextRuns(TXshColumn* column, int start, int length) {
  QJsonArray runs;
  TXshCellColumn* cells = column->getCellColumn();
  int first             = start;
  for (int row = start; row <= start + length; ++row) {
    const bool end = row == start + length;
    if (!end && row > start && cells->getCell(row) == cells->getCell(first))
      continue;
    const TXshCell& held = cells->getCell(first);
    if (row > start && !held.isEmpty())
      runs.append(QJsonObject{
          {"start_row", first}, {"end_row", row - 1}, {"text", textOf(held)}});
    first = row;
  }
  return runs;
}

void validateAutomationAnnotations(ToonzScene& scene) {
  validateAutomationNotes(scene);
  if (scene.getProperties()->getCellMarks().size() != CellMarkCount)
    outside("cell_mark_definitions");
  TXsheet* sheet = scene.getXsheet();
  if (TXshColumn* camera = sheet->getColumn(-1))
    if (camera->getCellColumn()) checkMarks(camera->getCellColumn(), -1);
  for (int index = 0; index < sheet->getColumnCount(); ++index) {
    TXshColumn* column = sheet->getColumn(index);
    if (!column || !column->getCellColumn()) continue;
    checkMarks(column->getCellColumn(), index);
    if (column->getSoundTextColumn())
      checkTexts(column->getSoundTextColumn(), index);
  }
}

QJsonArray annotationOperations() {
  QJsonArray catalog       = noteOperations();
  const QJsonObject column = annotationId();
  catalog.append(annotationTool(
      "annotation_column.set_text",
      "Set or clear the text of row intervals of an annotation column; a "
      "held note is one run of rows with one text.",
      {{"column_id", column},
       {"runs", runsSchema()},
       {"overwrite", QJsonObject{{"type", "boolean"}}}},
      {"column_id", "runs"}, true));
  catalog.append(annotationTool(
      "cell_mark.list",
      "List the scene's 12 cell-mark definitions and the marks set on the "
      "columns of a sheet over an interval.",
      {{"start_row", integerSchema(0, MaxNoteRow)},
       {"length", integerSchema(1, MaxRowsPerCall)},
       {"column_ids", QJsonObject{{"type", "array"},
                                  {"items", column},
                                  {"minItems", 1},
                                  {"maxItems", MaxMarkColumns}}}},
      {"start_row", "length"}, false));
  catalog.append(annotationTool(
      "cell_mark.set",
      "Set or clear cell marks on rows of one column. Marks belong to rows "
      "and do not move with cells.",
      {{"column_id", column}, {"marks", marksSchema()}}, {"column_id", "marks"},
      true));
  catalog.append(annotationTool(
      "cell_mark.define",
      "Rename or recolor one of the scene's 12 cell-mark definitions.",
      {{"mark_id", integerSchema(0, CellMarkCount - 1)},
       {"name", boundedNameSchema(MaxMarkNameChars, true)},
       {"color", annotationColor()}},
      {"mark_id"}, true, false));
  return catalog;
}

QJsonValue executeAnnotations(Context& context, const QString& method,
                              const QJsonObject& params) {
  if (method.startsWith("note.")) return executeNote(context, method, params);
  static const std::map<QString, QJsonValue (*)(Context&, const QJsonObject&)>
      handlers{{"annotation_column.set_text", setText},
               {"cell_mark.list", listMarks},
               {"cell_mark.set", setMarks},
               {"cell_mark.define", defineMark}};
  const auto found = handlers.find(method);
  if (found == handlers.end())
    throw Error("unknown_method", "Unknown detached annotation operation.");
  return found->second(context, params);
}

}  // namespace GroundzeroAutomation
