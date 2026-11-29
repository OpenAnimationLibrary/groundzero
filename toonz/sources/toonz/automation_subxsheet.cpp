#include "automation_subxsheet.h"
#include "automation_subxsheet_structure.h"
#include "automation_expression.h"
#include "automation_scene_host.h"
#include "automation_scene_shared.h"

#include "toonz/levelset.h"
#include "toonz/navigationtags.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshnoteset.h"
#include "toonz/fxdag.h"
#include "toonz/tcolumnfxset.h"

#include <algorithm>
#include <map>

namespace GroundzeroAutomation {
using SceneShared::enumSchema;
using SceneShared::getDocument;
using SceneShared::integerSchema;

namespace {

constexpr int MaxRunsPage    = 512;
constexpr int MaxSegments    = 4096;
constexpr int MaxRowsPerCall = 10000;
constexpr int MaxRow         = 999999;

using SceneHandler = QJsonValue (*)(Context&, const QJsonObject&);

// ------------------------------------------------------------------ reading

void requireDefinitionRevision(Document& document, const QJsonObject& params) {
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error(
        "stale_revision", "Refresh scene.summary before continuing.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
}

// Every sheet that shows the definition, with each instance column.
struct Instance final {
  TXsheet* sheet;
  int column;
};

std::vector<Instance> instancesOf(const NestGraph& graph,
                                  TXshChildLevel* definition) {
  std::vector<Instance> result;
  for (TXsheet* sheet : graph.sheets)
    for (const NestEdge& edge : graph.edges.at(sheet))
      if (edge.level == definition) result.push_back({sheet, edge.column});
  return result;
}

QJsonArray nestedDefinitions(Document& document, const NestGraph& graph,
                             TXsheet* sheet) {
  QJsonArray ids;
  for (const NestEdge& edge : graph.edges.at(sheet)) {
    const QString id = document.idForLevel(edge.level);
    if (!ids.contains(id)) ids.append(id);
  }
  return ids;
}

QJsonObject describeDefinition(Document& document, TXshChildLevel* definition) {
  const NestGraph graph = nestGraph(*document.scene);
  TXsheet* sheet        = definition->getXsheet();
  sheet->updateFrameCount();
  QStringList reasons;
  const QHash<TXsheet*, QJsonArray> paths = sheetPaths(document, reasons);
  const int instances = int(instancesOf(graph, definition).size());
  return {
      {"level_id", document.idForLevel(definition)},
      {"name", QString::fromStdWString(definition->getName())},
      {"frame_count", sheet->getFrameCount()},
      {"column_count", sheet->getColumnCount()},
      {"instance_columns", instances},
      {"depth", paths.contains(sheet) ? QJsonValue(paths.value(sheet).size())
                                      : QJsonValue()},
      {"orphan", instances == 0},
      {"nested_definitions", nestedDefinitions(document, graph, sheet)},
      {"library_origin", QJsonValue()}};
}

QString definitionColumnKind(TXshColumn* column) {
  if (column->getSoundColumn()) return "sound";
  if (column->getSoundTextColumn()) return "annotation";
  if (column->getZeraryFxColumn()) return "generator";
  if (!column->getLevelColumn()) return "other";
  for (TXshLevel* level : columnLevels(column))
    if (level->getChildLevel()) return "subxsheet";
  return "level";
}

QJsonObject definitionColumn(Document& document, TXsheet* sheet, int index) {
  TXshColumn* column   = sheet->getColumn(index);
  TStageObject* object = sheet->getStageObject(TStageObjectId::ColumnId(index));
  QJsonObject row{{"column_id", document.idForColumn(column)},
                  {"object_id", document.idForObject(object)},
                  {"position", index},
                  {"name", QString::fromStdString(object->getName())},
                  {"kind", definitionColumnKind(column)},
                  {"visible", column->isPreviewVisible()},
                  {"locked", column->isLocked()},
                  {"last_frame", column->getMaxFrame()}};
  for (TXshLevel* level : columnLevels(column))
    if (level->getChildLevel()) {
      row.insert("instance_of", document.idForLevel(level));
      break;
    }
  return row;
}

QJsonObject definitionCamera(Document& document, TXsheet* sheet) {
  const TStageObjectId id = sheet->getStageObjectTree()->getCurrentCameraId();
  TStageObject* object    = sheet->getStageObject(id);
  TCamera* camera         = object->getCamera();
  int first = 0, last = -1;
  const bool animated = object->getKeyframeRange(first, last);
  return {{"object_id", document.idForObject(object)},
          {"width_px", camera->getRes().lx},
          {"height_px", camera->getRes().ly},
          {"width_in", camera->getSize().lx},
          {"height_in", camera->getSize().ly},
          {"animated", animated},
          {"identity_placement",
           !animated && object->getPlacement(0) == TAffine()}};
}

QJsonObject definitionSheet(Document& document, TXsheet* sheet) {
  QJsonArray columns;
  for (int index = 0; index < sheet->getColumnCount(); ++index)
    if (sheet->getColumn(index))
      columns.append(definitionColumn(document, sheet, index));
  return {{"columns", columns},
          {"camera", definitionCamera(document, sheet)},
          {"stage_objects", sheet->getStageObjectTree()->getStageObjectCount()},
          {"fx_nodes", sheet->getFxDag()->getInternalFxs()->getFxCount()},
          {"notes", sheet->getNotes()->getCount()},
          {"tags", sheet->getNavigationTags()->getCount()}};
}

// Segments of child frames shown by consecutive rows: play (+1 a row), hold
// (constant) or reverse (-1 a row); any other step starts a segment.
QJsonArray timingSegments(const std::vector<int>& frames, int firstRow) {
  QJsonArray segments;
  size_t start = 0;
  while (start < frames.size()) {
    if (frames[start] < 0) {  // An empty row belongs to no segment.
      ++start;
      continue;
    }
    int step = 1;
    if (start + 1 < frames.size() && frames[start + 1] >= 0) {
      const int delta = frames[start + 1] - frames[start];
      if (delta >= -1 && delta <= 1) step = delta;
    }
    size_t end = start + 1;
    while (end < frames.size() && frames[end] >= 0 &&
           frames[end] - frames[end - 1] == step)
      ++end;
    segments.append(QJsonObject{{"parent_start_row", firstRow + int(start)},
                                {"length", int(end - start)},
                                {"child_start_frame", frames[start]},
                                {"mode", step == 0  ? "hold"
                                         : step < 0 ? "reverse"
                                                    : "play"}});
    start = end;
  }
  return segments;
}

struct Run final {
  int first;
  std::vector<int> frames;
};

std::vector<Run> instanceRunsOf(TXsheet* sheet, int column, TXshLevel* level) {
  std::vector<Run> runs;
  TXshLevelColumn* cells = sheet->getColumn(column)->getLevelColumn();
  int first = 0, last = -1;
  if (!cells || !cells->getRange(first, last)) return runs;
  for (int row = first; row <= last; ++row) {
    const TXshCell cell = cells->getCell(row);
    if (cell.m_level.getPointer() != level) continue;
    if (runs.empty() ||
        runs.back().first + int(runs.back().frames.size()) != row)
      runs.push_back({row, {}});
    runs.back().frames.push_back(cell.m_frameId.getNumber() - 1);
  }
  return runs;
}

QJsonObject instanceRun(Document& document, const QJsonArray& path,
                        TXsheet* sheet, int column, const Run& run,
                        int frameCount) {
  const QJsonArray segments = timingSegments(run.frames, run.first);
  if (segments.size() > MaxSegments)
    throw Error("resource_limit",
                "An instance run has more than 4096 timing segments.",
                {{"column_id", document.idForColumn(sheet->getColumn(column))},
                 {"start_row", run.first}});
  int beyond = 0;
  for (int frame : run.frames)
    if (frame >= frameCount) ++beyond;
  return {{"parent_sheet_path", path},
          {"column_id", document.idForColumn(sheet->getColumn(column))},
          {"start_row", run.first},
          {"end_row", run.first + int(run.frames.size()) - 1},
          {"segments", segments},
          {"rows_beyond_definition", beyond},
          {"segments_truncated", false}};
}

QJsonValue inspectDefinition(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  requireDefinitionRevision(document, params);
  TXshChildLevel* definition =
      definitionOf(document, requiredString(params, "level_id"));
  const int offset      = integerParam(params, "offset", 0, 65535, 0);
  const int limit       = integerParam(params, "limit", 1, MaxRunsPage, 64);
  const NestGraph graph = nestGraph(*document.scene);
  QStringList reasons;
  const QHash<TXsheet*, QJsonArray> paths = sheetPaths(document, reasons);
  const int frameCount = definition->getXsheet()->getFrameCount();
  QJsonArray page;
  int total = 0;
  for (const Instance& instance : instancesOf(graph, definition)) {
    if (!paths.contains(instance.sheet)) continue;
    for (const Run& run :
         instanceRunsOf(instance.sheet, instance.column, definition)) {
      if (total >= offset && page.size() < limit)
        page.append(instanceRun(document, paths.value(instance.sheet),
                                instance.sheet, instance.column, run,
                                frameCount));
      ++total;
    }
  }
  if (offset > total)
    throw Error("invalid_params", "offset exceeds the instance runs.");
  const int end = offset + int(page.size());
  return QJsonObject{
      {"document_id", document.id},
      {"revision", document.revisionText()},
      {"definition", describeDefinition(document, definition)},
      {"sheet", definitionSheet(document, definition->getXsheet())},
      {"instances", page},
      {"total_instance_runs", total},
      {"next_offset", end < total ? QJsonValue(end) : QJsonValue()},
      {"row_space", "parent_sheet_local"}};
}

// ------------------------------------------------------------------ writing

void requireFreeName(ToonzScene& scene, const QString& name,
                     TXshLevel* except = nullptr) {
  TXshLevel* other = scene.getLevelSet()->getLevel(name.toStdWString());
  if (other && other != except)
    throw Error("name_conflict", "A level of this document has that name.",
                {{"name", name}});
}

TXsheet* parentSheet(Document& document, const QJsonValue& path) {
  return resolveSheetPath(document, path.toArray());
}

void requireNewInstance(const NestGraph& graph, const NestStats& stats,
                        TXsheet* parent, TXsheet* child) {
  if (reaches(graph, child, parent))
    throw Error("cycle", "The sub-xsheet would contain itself.",
                {{"reason", "containment_cycle"}});
  const qint64 added =
      stats.occurrences.value(parent) * (1 + stats.expanded.value(child));
  if (stats.totalExpanded + added > MaxExpandedInstances)
    throw Error("resource_limit",
                "The scene would expand to more than 4096 sheet instances.",
                {{"limit", MaxExpandedInstances}});
}

void requireDepth(const NestStats& stats, int parentDepth, TXsheet* child) {
  if (parentDepth + 1 + stats.height.value(child) > SheetDepthLimit)
    throw Error("resource_limit", "Sub-xsheets nest at most 16 deep.",
                {{"limit", SheetDepthLimit}});
}

QJsonValue createDefinition(Context& context, const QJsonObject& params) {
  Document& document       = getDocument(context, params);
  ToonzScene& scene        = *document.scene;
  const QString name       = requiredString(params, "name");
  const QJsonObject source = params.value("source").toObject();
  const bool package       = source.value("kind") == "package";
  if (!package &&
      (source.value("camera") != "match_parent" || source.contains("path") ||
       source.contains("root") || source.contains("level_collision")))
    throw Error("invalid_params",
                "An empty source takes camera match_parent and no path, root "
                "or level_collision.");
  const QJsonArray path = params.value("parent_sheet_path").toArray();
  TXsheet* parent       = parentSheet(document, path);
  const int position    = params.value("column_position").toInt();
  const int startRow    = params.value("start_row").toInt();
  requireFreeName(scene, name);
  if (package) return createFromPackage(context, document, params, parent);
  const NestGraph graph = nestGraph(scene);
  const NestStats stats = nestStats(graph);
  if (graph.definitions + 1 > MaxDefinitions)
    throw Error("resource_limit",
                "A document holds at most 64 sub-xsheet definitions.",
                {{"limit", MaxDefinitions}});
  if (path.size() + 1 > SheetDepthLimit)
    throw Error("resource_limit", "Sub-xsheets nest at most 16 deep.",
                {{"limit", SheetDepthLimit}});
  if (stats.totalExpanded + stats.occurrences.value(parent) >
      MaxExpandedInstances)
    throw Error("resource_limit",
                "The scene would expand to more than 4096 sheet instances.",
                {{"limit", MaxExpandedInstances}});
  if (position > parent->getColumnCount())
    throw Error("invalid_params",
                "column_position is past the sheet's last column.",
                {{"column_position", position}});
  const auto rewrites = planColumnRenumbering(
      &document, *parent, columnInsertRenumbering(position));
  context.markMutationStarted();
  const int shifted = insertColumnAt(parent, position);
  const int rewritten = applyExpressionTextRewrites(rewrites);
  TXshLevel* level  = scene.createNewLevel(CHILD_XSHLEVEL, name.toStdWString());
  if (!level || !level->getChildLevel() ||
      QString::fromStdWString(level->getName()) != name)
    throw Error("native_error", "The native sub-xsheet was not created.");
  TXsheet* child = level->getChildLevel()->getXsheet();
  matchParentCamera(parent, child);
  parent->setCell(startRow, position, TXshCell(level, TFrameId(1)));
  child->updateFrameCount();
  parent->updateFrameCount();
  return QJsonObject{
      {"definition", describeDefinition(document, level->getChildLevel())},
      {"instance_column_id", document.idForColumn(parent->getColumn(position))},
      {"instance_rows",
       QJsonObject{{"start_row", startRow}, {"end_row", startRow}}},
      {"shifted_columns", shifted},
      {"expressions_rewritten", rewritten},
      {"level_map", QJsonArray()},
      {"dropped_source_data", QJsonArray()}};
}

// The child frame each row of the interval shows (-1: empty).
std::vector<int> timedFrames(const QJsonObject& timing, int length,
                             int frameCount) {
  if (frameCount < 1)
    throw Error("invalid_params", "An empty sub-xsheet cannot be timed.",
                {{"reason", "empty_definition"}});
  const QString mode = timing.value("mode").toString();
  const int last     = frameCount - 1;
  std::vector<int> frames;
  if (mode == "explicit") {
    const QJsonArray listed = timing.value("frames").toArray();
    if (listed.size() != length)
      throw Error("invalid_params", "frames must list length entries.",
                  {{"length", length}, {"frames", int(listed.size())}});
    for (const QJsonValue& value : listed)
      frames.push_back(value.isNull() ? -1 : value.toInt());
  } else if (mode == "hold") {
    frames.assign(length, timing.value("frame").toInt());
  } else {
    const int start = timing.value("start_frame").toInt();
    const int end   = timing.value("end_frame").toInt(last);
    if (mode == "loop" && end < start)
      throw Error("invalid_params", "end_frame precedes start_frame.",
                  {{"start_frame", start}, {"end_frame", end}});
    for (int index = 0; index < length; ++index)
      frames.push_back(mode == "loop" ? start + index % (end - start + 1)
                                      : std::min(start + index, last));
  }
  for (int frame : frames)
    if (frame > last)
      throw Error("invalid_params",
                  "A requested child frame is past the definition's last "
                  "frame.",
                  {{"frame", frame}, {"frame_count", frameCount}});
  return frames;
}

struct Target final {
  TXsheet* sheet;
  QJsonArray path;
  int column   = -1;
  bool created = false;
};

Target existingTarget(Document& document, const QJsonObject& target) {
  const QJsonArray path = target.value("parent_sheet_path").toArray();
  TXsheet* sheet        = parentSheet(document, path);
  TXshColumn* column =
      document.columns.value(target.value("column_id").toString());
  int index = -1;
  for (int at = 0; at < sheet->getColumnCount() && column; ++at)
    if (sheet->getColumn(at) == column) index = at;
  if (index < 0)
    throw Error("invalid_handle", "The column is not in that sheet.",
                {{"column_id", target.value("column_id")}});
  if (!column->getLevelColumn())
    throw Error("incompatible_column",
                "Sub-xsheet instances live in level columns.",
                {{"column_id", target.value("column_id")}});
  if (column->isLocked())
    throw Error("locked", "The column is locked.",
                {{"column_id", target.value("column_id")}});
  return {sheet, path, index, false};
}

// Levels other than the definition that the interval's cells show.
QJsonArray occupants(Document& document, const Target& target, int startRow,
                     int length, TXshLevel* definition) {
  QJsonArray levels;
  if (target.created || !target.sheet->getColumn(target.column)) return levels;
  for (int row = startRow; row < startRow + length; ++row) {
    const TXshCell cell = target.sheet->getCell(row, target.column);
    if (cell.isEmpty() || cell.m_level.getPointer() == definition) continue;
    const QString id = document.idForLevel(cell.m_level.getPointer());
    if (!levels.contains(id)) levels.append(id);
  }
  return levels;
}

int writeInterval(TXsheet* sheet, int column, int startRow,
                  const std::vector<int>& frames, TXshLevel* level,
                  Context& context, bool started) {
  int changed = 0;
  for (size_t index = 0; index < frames.size(); ++index) {
    const int row         = startRow + int(index);
    const TXshCell wanted = frames[index] < 0
                                ? TXshCell()
                                : TXshCell(level, TFrameId(frames[index] + 1));
    if (sheet->getColumn(column) && sheet->getCell(row, column) == wanted)
      continue;
    if (!started) {
      context.markMutationStarted();
      started = true;
    }
    sheet->setCell(row, column, wanted);
    ++changed;
  }
  return changed;
}

QJsonValue setInstance(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  TXshChildLevel* definition =
      definitionOf(document, requiredString(params, "level_id"));
  const QJsonObject targetParams = params.value("target").toObject();
  const int startRow             = params.value("start_row").toInt();
  const int length               = params.value("length").toInt();
  if (startRow + length - 1 > MaxRow)
    throw Error("invalid_params", "The interval ends past row 999999.");
  const std::vector<int> frames =
      timedFrames(params.value("timing").toObject(), length,
                  definition->getXsheet()->getFrameCount());
  const bool create = targetParams.value("kind") == "new_column";
  Target target =
      create ? Target{parentSheet(document,
                                  targetParams.value("parent_sheet_path")),
                      targetParams.value("parent_sheet_path").toArray(),
                      targetParams.value("column_position").toInt(), true}
             : existingTarget(document, targetParams);
  if (create && target.column > target.sheet->getColumnCount())
    throw Error("invalid_params",
                "column_position is past the sheet's last column.");
  const NestGraph graph = nestGraph(*document.scene);
  const NestStats stats = nestStats(graph);
  const bool shown =
      !create && firstShowing(target.sheet, target.column, definition);
  if (!shown) {
    requireNewInstance(graph, stats, target.sheet, definition->getXsheet());
    requireDepth(stats, int(target.path.size()), definition->getXsheet());
  }
  const QJsonArray replaced =
      occupants(document, target, startRow, length, definition);
  if (!replaced.isEmpty() && !params.value("overwrite").toBool(false))
    throw Error("occupied_cells",
                "The interval shows other levels; pass overwrite true.",
                {{"levels", replaced}});
  if (create) {
    const auto rewrites = planColumnRenumbering(
        &document, *target.sheet, columnInsertRenumbering(target.column));
    context.markMutationStarted();
    insertColumnAt(target.sheet, target.column);
    applyExpressionTextRewrites(rewrites);
    target.sheet->getStageObject(TStageObjectId::ColumnId(target.column))
        ->setName(targetParams.value("name").toString().toStdString());
  }
  const int changed = writeInterval(target.sheet, target.column, startRow,
                                    frames, definition, context, create);
  target.sheet->updateFrameCount();
  return QJsonObject{{"column_id", document.idForColumn(
                                       target.sheet->getColumn(target.column))},
                     {"parent_sheet_path", target.path},
                     {"rows", QJsonObject{{"start_row", startRow},
                                          {"end_row", startRow + length - 1}}},
                     {"segments", timingSegments(frames, startRow)},
                     {"cells_changed", changed},
                     {"replaced_levels", replaced}};
}

QJsonValue renameDefinition(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  TXshChildLevel* definition =
      definitionOf(document, requiredString(params, "level_id"));
  const QString name = requiredString(params, "name");
  if (QString::fromStdWString(definition->getName()) != name) {
    requireFreeName(*document.scene, name, definition);
    context.markMutationStarted();
    if (!document.scene->getLevelSet()->renameLevel(definition,
                                                    name.toStdWString()))
      throw Error("native_error", "The native rename was refused.");
  }
  return QJsonObject{{"definition", describeDefinition(document, definition)}};
}

QJsonArray instanceRows(Document& document, const NestGraph& graph,
                        TXshChildLevel* definition) {
  QStringList reasons;
  const QHash<TXsheet*, QJsonArray> paths = sheetPaths(document, reasons);
  QJsonArray rows;
  for (const Instance& instance : instancesOf(graph, definition))
    for (const Run& run :
         instanceRunsOf(instance.sheet, instance.column, definition))
      if (rows.size() < 256)
        rows.append(QJsonObject{
            {"parent_sheet_path", paths.value(instance.sheet)},
            {"reachable", paths.contains(instance.sheet)},
            {"column_id",
             document.idForColumn(instance.sheet->getColumn(instance.column))},
            {"start_row", run.first},
            {"end_row", run.first + int(run.frames.size()) - 1}});
  return rows;
}

// Forget every handle that names the sheet's columns, objects or effects.
int dropSheetHandles(Document& document, TXsheet* sheet) {
  int dropped = 0;
  for (auto it = document.columns.begin(); it != document.columns.end();) {
    bool inside = false;
    for (int index = 0; index < sheet->getColumnCount() && !inside; ++index)
      inside = sheet->getColumn(index) == it.value();
    if (inside) {
      it = document.columns.erase(it);
      ++dropped;
    } else
      ++it;
  }
  TStageObjectTree* tree = sheet->getStageObjectTree();
  for (auto it = document.objects.begin(); it != document.objects.end();) {
    bool inside = false;
    for (int index = 0; index < tree->getStageObjectCount() && !inside; ++index)
      inside = tree->getStageObject(index) == it.value();
    if (inside) {
      it = document.objects.erase(it);
      ++dropped;
    } else
      ++it;
  }
  return dropped;
}

QJsonValue deleteDefinition(Context& context, const QJsonObject& params) {
  Document& document         = getDocument(context, params);
  const QString id           = requiredString(params, "level_id");
  TXshChildLevel* definition = definitionOf(document, id);
  const NestGraph graph      = nestGraph(*document.scene);
  if (!instancesOf(graph, definition).empty())
    throw Error("in_use", "Instance cells still show the sub-xsheet.",
                {{"instances", instanceRows(document, graph, definition)}});
  TXsheet* sheet = definition->getXsheet();
  QJsonArray orphaned;
  for (const NestEdge& edge : graph.edges.at(sheet)) {
    bool elsewhere = false;
    for (const Instance& use : instancesOf(graph, edge.level))
      elsewhere = elsewhere || use.sheet != sheet;
    const QString nested = document.idForLevel(edge.level);
    if (!elsewhere && !orphaned.contains(nested)) orphaned.append(nested);
  }
  context.markMutationStarted();
  const int invalidated = removeDefinition(document, definition);
  return QJsonObject{{"removed_level_id", id},
                     {"orphaned_definitions", orphaned},
                     {"invalidated_handles", invalidated}};
}

// ------------------------------------------------------------------ schemas

QJsonObject subxsheetIdSchema() {
  return {{"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
}

QJsonObject subxsheetPathSchema() { return sheetPathSchema(); }

QJsonObject subxsheetObjectSchema(const QJsonObject& properties,
                                  const QJsonArray& required) {
  return {{"type", "object"},
          {"properties", properties},
          {"required", required},
          {"additionalProperties", false}};
}

QJsonObject timingSchema() {
  const QJsonObject frame = integerSchema(0, MaxRow);
  QJsonArray frames{frame, QJsonObject{{"type", "null"}}};
  return {
      {"oneOf",
       QJsonArray{
           subxsheetObjectSchema({{"mode", QJsonObject{{"const", "play_once"}}},
                                  {"start_frame", frame}},
                                 {"mode", "start_frame"}),
           subxsheetObjectSchema({{"mode", QJsonObject{{"const", "loop"}}},
                                  {"start_frame", frame},
                                  {"end_frame", frame}},
                                 {"mode", "start_frame"}),
           subxsheetObjectSchema(
               {{"mode", QJsonObject{{"const", "hold"}}}, {"frame", frame}},
               {"mode", "frame"}),
           subxsheetObjectSchema(
               {{"mode", QJsonObject{{"const", "explicit"}}},
                {"frames",
                 QJsonObject{{"type", "array"},
                             {"items", QJsonObject{{"oneOf", frames}}},
                             {"minItems", 1},
                             {"maxItems", MaxRowsPerCall}}}},
               {"mode", "frames"})}}};
}

QJsonObject instanceTargetSchema() {
  return {{"oneOf",
           QJsonArray{subxsheetObjectSchema(
                          {{"kind", QJsonObject{{"const", "existing_column"}}},
                           {"column_id", subxsheetIdSchema()},
                           {"parent_sheet_path", subxsheetPathSchema()}},
                          {"kind", "column_id"}),
                      subxsheetObjectSchema(
                          {{"kind", QJsonObject{{"const", "new_column"}}},
                           {"column_position", integerSchema(0, 4096)},
                           {"name", boundedNameSchema(128, true)},
                           {"parent_sheet_path", subxsheetPathSchema()}},
                          {"kind", "column_position", "name"})}}};
}

// One object for both sources, so the path catalog finds source.path; the
// handler refuses the fields of the other kind.
QJsonObject createSourceSchema() {
  return subxsheetObjectSchema(
      {{"kind", enumSchema({"empty", "package"})},
       {"camera", enumSchema({"match_parent", "keep_source"})},
       {"path",
        QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 4096}}},
       {"root", QJsonObject{{"type", "string"},
                            {"minLength", 1},
                            {"maxLength", 32},
                            {"pattern", "^[a-z][a-z0-9_-]{0,31}$"}}},
       {"level_collision", enumSchema({"rename", "reject"})}},
      {"kind", "camera"});
}

QJsonObject readTool(const QString& name, const QString& description,
                     QJsonObject properties, QJsonArray required) {
  properties.insert("document_id", subxsheetIdSchema());
  properties.insert("expected_revision", subxsheetIdSchema());
  required.append("document_id");
  required.append("expected_revision");
  return operation(name, description, properties, required, false);
}

QJsonObject writeTool(const QString& name, const QString& description,
                      QJsonObject properties, QJsonArray required) {
  properties.insert("document_id", subxsheetIdSchema());
  required.append("document_id");
  return operation(name, description, properties, required, true);
}

}  // namespace

TXshChildLevel* definitionOf(Document& document, const QString& id) {
  TXshLevel* level      = document.level(id);
  TXshChildLevel* child = level->getChildLevel();
  if (!child || !child->getXsheet())
    throw Error("unsupported_level", "The level is not a sub-xsheet.",
                {{"level_id", id}});
  return child;
}

void matchParentCamera(TXsheet* parent, TXsheet* child) {
  TCamera* from =
      parent->getStageObject(parent->getStageObjectTree()->getCurrentCameraId())
          ->getCamera();
  TCamera* to =
      child->getStageObject(child->getStageObjectTree()->getCurrentCameraId())
          ->getCamera();
  to->setSize(from->getSize());
  to->setRes(from->getRes());
}

int insertColumnAt(TXsheet* sheet, int position) {
  if (position > sheet->getColumnCount())
    throw Error("invalid_params",
                "column_position is past the sheet's last column.",
                {{"column_position", position},
                 {"column_count", sheet->getColumnCount()}});
  const int shifted = sheet->getColumnCount() - position;
  sheet->insertColumn(position);
  return shifted;
}

int removeDefinition(Document& document, TXshChildLevel* definition) {
  int invalidated = dropSheetHandles(document, definition->getXsheet());
  const TXshLevelP keep(definition);
  document.scene->getLevelSet()->removeLevel(definition, false);
  for (auto it = document.levels.begin(); it != document.levels.end();) {
    if (it.value() == definition) {
      it = document.levels.erase(it);
      ++invalidated;
    } else
      ++it;
  }
  return invalidated;
}

QJsonObject definitionRecord(Document& document, TXshChildLevel* definition) {
  return describeDefinition(document, definition);
}

bool firstShowing(TXsheet* sheet, int column, TXshLevel* level) {
  TXshLevelColumn* cells = sheet->getColumn(column)
                              ? sheet->getColumn(column)->getLevelColumn()
                              : nullptr;
  int first = 0, last = -1;
  if (!cells || !cells->getRange(first, last)) return false;
  for (int row = first; row <= last; ++row)
    if (cells->getCell(row).m_level.getPointer() == level) return true;
  return false;
}

QJsonArray subxsheetOperations() {
  const QJsonObject level = subxsheetIdSchema();
  const QJsonObject name  = boundedNameSchema(128, true);
  return {
      readTool("subxsheet.inspect",
               "Inspect a sub-xsheet definition: its sheet and every instance "
               "run with parent-row to child-frame timing.",
               {{"level_id", level},
                {"offset", integerSchema(0, 65535)},
                {"limit", integerSchema(1, MaxRunsPage)}},
               {"level_id"}),
      writeTool("subxsheet.create",
                "Create a sub-xsheet, empty or from a registered package, and "
                "one instance column in a parent sheet.",
                {{"name", name},
                 {"column_position", integerSchema(0, 4096)},
                 {"start_row", integerSchema(0, MaxRow)},
                 {"source", createSourceSchema()},
                 {"parent_sheet_path", subxsheetPathSchema()}},
                {"name", "column_position", "start_row", "source"}),
      writeTool("subxsheet.instance.set",
                "Write which child frame each parent row of an interval "
                "shows: play once, loop, hold or explicit.",
                {{"level_id", level},
                 {"target", instanceTargetSchema()},
                 {"start_row", integerSchema(0, MaxRow)},
                 {"length", integerSchema(1, MaxRowsPerCall)},
                 {"timing", timingSchema()},
                 {"overwrite", QJsonObject{{"type", "boolean"}}}},
                {"level_id", "target", "start_row", "length", "timing"}),
      writeTool("subxsheet.rename", "Rename a sub-xsheet definition.",
                {{"level_id", level}, {"name", name}}, {"level_id", "name"}),
      writeTool("subxsheet.clone",
                "Copy a definition into an independent one whose curves "
                "evaluate in the copy.",
                cloneSchemaProperties(), {"level_id", "name", "nested_policy"}),
      writeTool("subxsheet.delete",
                "Remove a sub-xsheet definition that no instance shows.",
                {{"level_id", level}}, {"level_id"}),
      collapseOperation(),
      explodeOperation(),
      exportPackageOperation(level)};
}

QJsonValue executeSubxsheet(Context& context, const QString& method,
                            const QJsonObject& params) {
  static const std::map<QString, SceneHandler> handlers{
      {"subxsheet.inspect", inspectDefinition},
      {"subxsheet.create", createDefinition},
      {"subxsheet.instance.set", setInstance},
      {"subxsheet.rename", renameDefinition},
      {"subxsheet.clone", cloneDefinition},
      {"subxsheet.delete", deleteDefinition},
      {"subxsheet.collapse", collapseColumns},
      {"subxsheet.explode", explodeInstance},
      {"subxsheet.export_package", exportSubxsheetPackage}};
  const auto found = handlers.find(method);
  if (found == handlers.end())
    throw Error("unknown_method", "Unknown sub-xsheet operation.");
  return found->second(context, params);
}

}  // namespace GroundzeroAutomation
