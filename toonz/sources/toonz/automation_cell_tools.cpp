#include "automation_cell_retime.h"
#include "automation_cells.h"
#include "automation_remap.h"
#include "automation_scene_host.h"
#include "automation_scene_shared.h"

#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txsheet.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"

#include <QSet>

#include <algorithm>
#include <map>
#include <vector>

namespace GroundzeroAutomation {
namespace SceneShared {
namespace {

constexpr int LastRow           = 999999;
constexpr int MaxCallColumns    = 64;
constexpr int MaxColumnCells    = 10000;
constexpr int MaxCallCells      = 100000;
constexpr qint64 MaxBlockCells  = 1000000;
constexpr qint64 MaxStoredCells = 1000000;
constexpr int MaxReportedRows   = 64;
constexpr int MaxPairs          = 4096;
constexpr int MaxReportedRuns   = 256;

// ----------------------------------------------------------------- targets

struct Target {
  TXshColumn* column;
  int index;
  QString id;
};

bool showsSubSheet(TXsheet& sheet, int index) {
  const CellModel cells = CellModel::read(sheet, index);
  for (int row = cells.first(); row <= cells.last(); ++row) {
    const TXshCell cell = cells.at(row);
    if (!cell.isEmpty() && cell.m_level->getChildLevel()) return true;
  }
  return false;
}

void requireLevelColumn(CellSheet& cells, const Target& target) {
  QString kind  = "level";
  QString owner = "";
  switch (target.column->getColumnType()) {
  case TXshColumn::eLevelType:
    if (!showsSubSheet(cells.sheet(), target.index)) return;
    kind  = "sub_xsheet";
    owner = "subxsheet.instance.set";
    break;
  case TXshColumn::eSoundType:
    kind  = "sound";
    owner = "audio.clip.place";
    break;
  case TXshColumn::eZeraryFxType:
    kind  = "generator";
    owner = "fx.create";
    break;
  default:
    kind = "unsupported";
    break;
  }
  throw Error("incompatible_column",
              "Cell tools edit level columns; use the column's own tools.",
              {{"column_id", target.id},
               {"kind", kind},
               {"owner_tool", owner.isEmpty() ? QJsonValue() : owner}});
}

bool isLocked(CellSheet& cells, const Target& target) {
  if (target.column->isLocked()) return true;
  TStageObject* object = cells.sheet().getStageObjectTree()->getStageObject(
      TStageObjectId::ColumnId(target.index), false);
  return object && object->isLocked();
}

void requireUnlocked(CellSheet& cells, const std::vector<Target>& targets) {
  QJsonArray locked;
  for (const Target& target : targets)
    if (isLocked(cells, target)) locked.append(target.id);
  if (!locked.isEmpty())
    throw Error("locked", "Unlock every target column before editing cells.",
                {{"column_ids", locked}});
}

// Resolve distinct level columns; `unlocked` also refuses locked ones.
std::vector<Target> readTargets(CellSheet& cells, const QJsonArray& ids,
                                bool unlocked) {
  std::vector<Target> targets;
  QSet<QString> seen;
  for (const QJsonValue& value : ids) {
    const QString id = value.toString();
    if (seen.contains(id))
      throw Error("invalid_params", "A column is named twice.",
                  {{"reason", "duplicate_column"}, {"column_id", id}});
    seen.insert(id);
    TXshColumn* column = cells.column(id);
    targets.push_back({column, cells.columnIndex(column), id});
  }
  for (const Target& target : targets) requireLevelColumn(cells, target);
  if (unlocked) requireUnlocked(cells, targets);
  return targets;
}

std::vector<Target> readTargets(CellSheet& cells, const QJsonObject& params,
                                bool unlocked) {
  return readTargets(cells, params.value("column_ids").toArray(), unlocked);
}

// --------------------------------------------------------------- drawings

TXshLevel* readCellLevel(CellSheet& cells, const QString& id) {
  TXshLevel* level = nullptr;
  try {
    level = cells.level(id);
  } catch (const Error&) {
    throw Error("missing_level", "No level of this document has that handle.",
                {{"level_id", id}});
  }
  if (level->getSoundLevel())
    throw Error("incompatible_column", "Sound levels are placed as clips.",
                {{"level_id", id}, {"owner_tool", "audio.clip.place"}});
  if (level->getChildLevel())
    throw Error("unsupported_level",
                "Sub-xsheet levels are exposed by their own tools.",
                {{"level_id", id}});
  const int type = level->getType();
  if (type != PLI_XSHLEVEL && type != TZP_XSHLEVEL && type != OVL_XSHLEVEL)
    throw Error("unsupported_level", "Cell tools expose drawing levels only.",
                {{"level_id", id}});
  return level;
}

bool hasDrawing(TXshLevel* level, const TFrameId& frame) {
  std::vector<TFrameId> drawings;
  level->getFids(drawings);
  return std::find(drawings.begin(), drawings.end(), frame) != drawings.end();
}

TFrameId readFrame(const QJsonObject& drawing) {
  return readDrawingId({{"drawing_id", drawing}});
}

void requireSettable(const Target& target, const TXshCell& cell) {
  if (cell.isEmpty()) return;
  TXshLevelColumn* column = target.column->getLevelColumn();
  if (!column || !column->canSetCell(cell))
    throw Error("incompatible_column",
                "The column cannot expose a cell of this level type.",
                {{"column_id", target.id},
                 {"kind", "level"},
                 {"owner_tool", QJsonValue()}});
}

// ------------------------------------------------------------------ plans

CellPlan newPlan(CellSheet& cells, const Target& target) {
  CellPlan plan;
  plan.column   = target.column;
  plan.index    = target.index;
  plan.columnId = target.id;
  plan.before   = CellModel::read(cells.sheet(), target.index);
  return plan;
}

void requireFrameRange(int last) {
  if (last > LastRow)
    throw Error("invalid_params",
                "The edit would place a cell past frame 999999.",
                {{"reason", "frame_range"}, {"frame", last}});
}

void requireBlock(qint64 columns, qint64 length) {
  if (columns * length > MaxBlockCells)
    throw Error("resource_limit",
                "One call edits at most 1,000,000 rows times columns.");
}

// The save profile's bounds on the cells the document would store.
void requireStoredCells(CellSheet& cells, const std::vector<CellPlan>& plans) {
  TXsheet& sheet = cells.sheet();
  std::map<int, const CellPlan*> planned;
  for (const CellPlan& plan : plans) planned[plan.index] = &plan;
  qint64 stored = 0;
  for (int index = 0; index < sheet.getColumnCount(); ++index) {
    const auto found = planned.find(index);
    if (found != planned.end()) {
      if (found->second->after.last() > LastRow)
        throw Error("scene_limit", "No cell may be stored past frame 999999.");
      stored += found->second->after.span();
      continue;
    }
    TXshColumn* column = sheet.getColumn(index);
    if (column && column->getLevelColumn())
      stored += CellModel::read(sheet, index).span();
  }
  if (stored > MaxStoredCells)
    throw Error("scene_limit",
                "The document would store more than 1,000,000 cells.");
}

QJsonValue cellRange(const CellModel& cells) {
  if (cells.empty()) return QJsonValue();
  return QJsonObject{{"first_frame", cells.first()},
                     {"last_frame", cells.last()}};
}

QJsonObject scope() {
  return {{"sheet_path", QJsonArray()},
          {"definition_level_id", QJsonValue()},
          {"instance_columns", 0},
          {"shared", false}};
}

int noShift(const CellPlan&, int, int) { return 0; }

int insertShift(const CellPlan& plan, int start, int length) {
  return !plan.before.empty() && plan.before.last() >= start ? length : 0;
}

int removeShift(const CellPlan& plan, int start, int length) {
  return !plan.before.empty() && plan.before.last() >= start + length ? -length
                                                                      : 0;
}

// The planned call: every plan modelled and the stored bounds checked.
CellCall planned(CellSheet& cells, std::vector<CellPlan> plans,
                 CellCall::RowsDelta delta, int start, int length) {
  for (CellPlan& plan : plans) modelCellPlan(plan);
  requireStoredCells(cells, plans);
  CellCall call;
  call.plans  = std::move(plans);
  call.delta  = delta;
  call.start  = start;
  call.length = length;
  return call;
}

// Apply every changed plan of a planned call and describe the result.
QJsonObject runCall(Context& context, Document& document, CellCall call) {
  std::vector<CellPlan> changed;
  for (const CellPlan& plan : call.plans)
    if (!plan.before.equals(plan.after)) changed.push_back(plan);
  if (!changed.empty()) {
    applyCellPlans(context, document, changed);
  }
  return describeCellCall(call);
}

// ---------------------------------------------------------------- cells.set

struct Runs {
  std::vector<TXshCell> cells;
  std::vector<std::pair<int, bool>> spans;  // length, drawing run
};

Runs readRuns(CellSheet& cells, const Target& target, const QJsonArray& runs) {
  Runs result;
  for (int index = 0; index < runs.size(); ++index) {
    const QJsonObject run = runs.at(index).toObject();
    const int length      = run.value("length").toInt();
    if (int(result.cells.size()) + length > MaxColumnCells)
      throw Error("resource_limit", "A column takes at most 10000 cells.",
                  {{"column_id", target.id}});
    if (run.contains("empty")) {
      result.cells.insert(result.cells.end(), length, TXshCell());
      result.spans.push_back({length, false});
      continue;
    }
    const QString levelId = run.value("level_id").toString();
    TXshLevel* level      = readCellLevel(cells, levelId);
    const TFrameId frame  = readFrame(run.value("drawing_id").toObject());
    if (!hasDrawing(level, frame))
      throw Error("missing_drawing", "The level has no such drawing.",
                  {{"column_id", target.id},
                   {"run_index", index},
                   {"level_id", levelId},
                   {"drawing_id", drawingId(frame)}});
    const TXshCell cell(level, frame);
    requireSettable(target, cell);
    result.cells.insert(result.cells.end(), length, cell);
    result.spans.push_back({length, true});
  }
  return result;
}

void requireFree(const CellPlan& plan, int start, int length,
                 QJsonArray& occupied) {
  for (int row = start; row < start + length; ++row)
    if (!plan.before.at(row).isEmpty() && occupied.size() < MaxReportedRows)
      occupied.append(
          QJsonObject{{"column_id", plan.columnId}, {"frame", row}});
}

void addRunOps(CellPlan& plan, int start, const Runs& runs) {
  int row = start;
  int at  = 0;
  for (const auto& span : runs.spans) {
    if (span.second)
      plan.ops.push_back(
          {CellOp::Write, row, span.first,
           std::vector<TXshCell>(runs.cells.begin() + at,
                                 runs.cells.begin() + at + span.first)});
    else
      plan.ops.push_back({CellOp::Clear, row, span.first, {}});
    row += span.first;
    at += span.first;
  }
}

CellCall planSet(CellSheet& cells, const QJsonObject& params) {
  const QJsonArray columns = params.value("columns").toArray();
  QJsonArray ids;
  for (const QJsonValue& column : columns)
    ids.append(column.toObject().value("column_id"));
  const std::vector<Target> targets = readTargets(cells, ids, true);
  const bool overwrite              = params.value("overwrite").toBool();
  std::vector<CellPlan> plans;
  QJsonArray occupied;
  int total = 0;
  for (size_t index = 0; index < targets.size(); ++index) {
    const QJsonObject column = columns.at(int(index)).toObject();
    const Runs runs =
        readRuns(cells, targets[index], column.value("runs").toArray());
    const int start  = column.value("start_frame").toInt();
    const int length = int(runs.cells.size());
    total += length;
    if (total > MaxCallCells)
      throw Error("resource_limit", "One call writes at most 100000 cells.");
    requireFrameRange(start + length - 1);
    CellPlan plan = newPlan(cells, targets[index]);
    if (!overwrite) requireFree(plan, start, length, occupied);
    addRunOps(plan, start, runs);
    plans.push_back(plan);
  }
  if (!occupied.isEmpty())
    throw Error("occupied_cells",
                "The intervals contain cells; set overwrite to replace them.",
                {{"rows", occupied}});
  return planned(cells, std::move(plans), noShift, 0, 0);
}

// ------------------------------------------ cells.clear, remove and insert

CellCall planInterval(CellSheet& cells, const QJsonObject& params,
                      CellOp::Kind kind, CellCall::RowsDelta delta) {
  const std::vector<Target> targets = readTargets(cells, params, true);
  const int start                   = params.value("start_frame").toInt();
  const int length                  = params.value("length").toInt();
  requireFrameRange(start + length - 1);
  requireBlock(qint64(targets.size()), length);
  std::vector<CellPlan> plans;
  for (const Target& target : targets) {
    CellPlan plan = newPlan(cells, target);
    plan.ops.push_back({kind, start, length, {}});
    modelCellPlan(plan);
    if (kind == CellOp::Insert && !plan.after.empty())
      requireFrameRange(plan.after.last());
    plans.push_back(plan);
  }
  return planned(cells, std::move(plans), delta, start, length);
}

// --------------------------------------------------------------- cells.copy

struct CopyRequest {
  std::vector<Target> sources, destinations;
  int start, length, destination;
  bool insert, move;
};

CopyRequest readCopy(CellSheet& cells, const QJsonObject& params) {
  const QJsonObject source      = params.value("source").toObject();
  const QJsonObject destination = params.value("destination").toObject();
  CopyRequest request;
  request.move   = params.value("source_after").toString() == "clear";
  request.insert = params.value("placement").toString() == "insert";
  request.sources =
      readTargets(cells, source.value("column_ids").toArray(), request.move);
  request.destinations =
      readTargets(cells, destination.value("column_ids").toArray(), true);
  if (request.sources.size() != request.destinations.size())
    throw Error("invalid_params",
                "Name as many destination columns as source columns.",
                {{"reason", "column_count"}});
  request.start       = source.value("start_frame").toInt();
  request.length      = source.value("length").toInt();
  request.destination = destination.value("start_frame").toInt();
  requireFrameRange(request.start + request.length - 1);
  requireFrameRange(request.destination + request.length - 1);
  requireBlock(qint64(request.sources.size()), request.length);
  return request;
}

void refuseOverlappingMove(const CopyRequest& request) {
  if (!request.insert || !request.move) return;
  for (const Target& source : request.sources)
    for (const Target& destination : request.destinations)
      if (source.column == destination.column)
        throw Error(
            "invalid_params",
            "An inserting move cannot target one of its source "
            "columns: the insert would shift the moved rows.",
            {{"reason", "overlapping_move_insert"}, {"column_id", source.id}});
}

CellPlan& planFor(CellSheet& cells, std::vector<CellPlan>& plans,
                  const Target& target) {
  for (CellPlan& plan : plans)
    if (plan.column == target.column) return plan;
  plans.push_back(newPlan(cells, target));
  return plans.back();
}

CellCall planCopy(CellSheet& cells, const QJsonObject& params) {
  const CopyRequest request = readCopy(cells, params);
  refuseOverlappingMove(request);
  std::vector<std::vector<TXshCell>> blocks;
  int cleared = 0;
  for (size_t index = 0; index < request.sources.size(); ++index) {
    const CellModel source =
        CellModel::read(cells.sheet(), request.sources[index].index);
    std::vector<TXshCell> block;
    for (int row = request.start; row < request.start + request.length; ++row)
      block.push_back(source.at(row));
    for (const TXshCell& cell : block) {
      requireSettable(request.destinations[index], cell);
      cleared += cell.isEmpty() ? 0 : 1;
    }
    blocks.push_back(block);
  }
  std::vector<CellPlan> plans;
  plans.reserve(request.sources.size() * 2);
  if (request.move)
    for (const Target& source : request.sources)
      planFor(cells, plans, source)
          .ops.push_back({CellOp::Clear, request.start, request.length, {}});
  for (size_t index = 0; index < request.destinations.size(); ++index) {
    CellPlan& plan = planFor(cells, plans, request.destinations[index]);
    if (request.insert)
      plan.ops.push_back(
          {CellOp::Insert, request.destination, request.length, {}});
    plan.ops.push_back(
        {CellOp::Write, request.destination, request.length, blocks[index]});
  }
  for (CellPlan& plan : plans) {
    modelCellPlan(plan);
    if (!plan.after.empty()) requireFrameRange(plan.after.last());
  }
  CellCall call =
      planned(cells, std::move(plans), request.insert ? insertShift : noShift,
              request.destination, request.length);
  call.extra = {{"source_cells_cleared", request.move ? cleared : 0},
                {"placement", params.value("placement")}};
  return call;
}

// ------------------------------------------------------------ cells.replace

using CellMap = std::map<std::pair<TXshLevel*, TFrameId>, TXshCell>;

struct Replacement {
  TXshLevel* from = nullptr;
  TXshLevel* to   = nullptr;
  CellMap pairs;
};

std::pair<TXshLevel*, TFrameId> readReference(CellSheet& cells,
                                              const QJsonObject& value) {
  TXshLevel* level = readCellLevel(cells, value.value("level_id").toString());
  return {level, readFrame(value.value("drawing_id").toObject())};
}

Replacement readReplacement(CellSheet& cells, const QJsonObject& mapping) {
  Replacement result;
  if (mapping.value("kind").toString() == "level") {
    result.from =
        readCellLevel(cells, mapping.value("from_level_id").toString());
    result.to = readCellLevel(cells, mapping.value("to_level_id").toString());
    if (result.from == result.to)
      throw Error("invalid_params", "Replace a level by a different level.",
                  {{"reason", "same_level"}});
    return result;
  }
  const QJsonArray pairs = mapping.value("pairs").toArray();
  if (pairs.size() > MaxPairs)
    throw Error("invalid_params", "A mapping holds at most 4096 pairs.");
  for (const QJsonValue& value : pairs) {
    const auto from = readReference(cells, value["from"].toObject());
    const auto to   = readReference(cells, value["to"].toObject());
    if (from == to || result.pairs.count(from))
      throw Error("invalid_params",
                  "Each pair maps one distinct drawing to a different one.",
                  {{"reason", "pairs"}});
    if (!hasDrawing(to.first, to.second))
      throw Error("missing_drawing", "The target level has no such drawing.",
                  {{"drawings", QJsonArray{drawingId(to.second)}}});
    result.pairs[from] = TXshCell(to.first, to.second);
  }
  return result;
}

TXshCell replaced(const Replacement& mapping, const TXshCell& cell,
                  QJsonArray& missing) {
  if (cell.isEmpty()) return cell;
  TXshLevel* level = cell.m_level.getPointer();
  if (!mapping.from) {
    const auto found = mapping.pairs.find({level, cell.m_frameId});
    return found == mapping.pairs.end() ? cell : found->second;
  }
  if (level != mapping.from) return cell;
  if (!hasDrawing(mapping.to, cell.m_frameId)) {
    const QJsonObject id = drawingId(cell.m_frameId);
    if (!missing.contains(id) && missing.size() < MaxReportedRows)
      missing.append(id);
  }
  return TXshCell(mapping.to, cell.m_frameId);
}

void addReplaceOps(CellPlan& plan, const Target& target, int start, int length,
                   const Replacement& mapping, QJsonArray& missing) {
  int row = start;
  while (row < start + length) {
    const TXshCell cell = plan.before.at(row);
    const TXshCell next = replaced(mapping, cell, missing);
    if (next == cell) {
      ++row;
      continue;
    }
    requireSettable(target, next);
    std::vector<TXshCell> run;
    for (; row < start + length; ++row) {
      const TXshCell current = plan.before.at(row);
      const TXshCell swapped = replaced(mapping, current, missing);
      if (swapped == current) break;
      run.push_back(swapped);
    }
    plan.ops.push_back(
        {CellOp::Write, row - int(run.size()), int(run.size()), run});
  }
}

CellCall planReplace(CellSheet& cells, const QJsonObject& params) {
  const std::vector<Target> targets = readTargets(cells, params, true);
  const int start                   = params.value("start_frame").toInt();
  const int length                  = params.value("length").toInt();
  requireFrameRange(start + length - 1);
  requireBlock(qint64(targets.size()), length);
  const Replacement mapping =
      readReplacement(cells, params.value("mapping").toObject());
  std::vector<CellPlan> plans;
  QJsonArray missing;
  for (const Target& target : targets) {
    CellPlan plan = newPlan(cells, target);
    addReplaceOps(plan, target, start, length, mapping, missing);
    plans.push_back(plan);
  }
  if (!missing.isEmpty())
    throw Error("missing_drawing",
                "The target level lacks drawings the interval exposes.",
                {{"drawings", missing}});
  return planned(cells, std::move(plans), noShift, start, length);
}

// ------------------------------------------------------------- cells.retime

constexpr int MaxRowsAdded = 100000;

const std::map<QString, RetimeKind>& retimeKinds() {
  static const std::map<QString, RetimeKind> kinds{
      {"reverse", RetimeKind::Reverse},
      {"swing", RetimeKind::Swing},
      {"step", RetimeKind::Step},
      {"each", RetimeKind::Each},
      {"reframe", RetimeKind::Reframe},
      {"increase_step", RetimeKind::IncreaseStep},
      {"decrease_step", RetimeKind::DecreaseStep},
      {"reset_step", RetimeKind::ResetStep},
      {"repeat", RetimeKind::Repeat},
      {"roll_up", RetimeKind::RollUp},
      {"roll_down", RetimeKind::RollDown},
      {"time_stretch", RetimeKind::TimeStretch}};
  return kinds;
}

void readReframe(const QJsonObject& operation, RetimeRequest& request) {
  const bool keep  = operation.value("blank_entries").toString() == "keep";
  const int blanks = operation.value("inserted_blank_steps").toInt();
  if (keep && blanks > 0)
    throw Error("invalid_params",
                "Inserted blank steps require blank_entries drop.",
                {{"reason", "inconsistent_reframe"}});
  request.factor         = operation.value("step").toInt();
  request.withBlank      = keep ? -1 : blanks;
  request.extendOverHold = operation.value("extend_over_hold").toBool();
}

RetimeRequest readRetime(const QJsonObject& params) {
  const QJsonObject operation = params.value("operation").toObject();
  RetimeRequest request;
  request.kind   = retimeKinds().at(operation.value("kind").toString());
  request.start  = params.value("start_frame").toInt();
  request.length = params.value("length").toInt();
  const int last = request.start + request.length - 1;
  requireFrameRange(last);
  request.factor    = operation.value("factor").toInt(1);
  request.until     = operation.value("until_frame").toInt();
  request.newLength = operation.value("new_length").toInt(1);
  if (request.kind == RetimeKind::Reframe) readReframe(operation, request);
  if (request.kind == RetimeKind::Repeat && request.until <= last)
    throw Error("invalid_params", "until_frame must follow the interval.",
                {{"reason", "until_frame"}});
  if (request.kind == RetimeKind::Swing && request.length < 2)
    throw Error("invalid_params", "A swing needs at least two rows.",
                {{"reason", "swing_length"}});
  return request;
}

int retimeShift(const CellPlan& plan, int start, int length) {
  if (plan.before.empty() || plan.before.last() < start + length) return 0;
  return plan.after.last() - plan.before.last();
}

TXshLevelColumn* remapped(const Target& target) {
  TXshLevelColumn* column = target.column->getLevelColumn();
  return column && automationRemapActive(*column) ? column : nullptr;
}

// D-TR-5: a retime under an active remap is refused unless the caller keeps
// the curve and reads what the render then shows.
void requireRemapPolicy(const std::vector<Target>& targets,
                        const QJsonObject& params) {
  if (params.value("remap_policy").toString("refuse") == "keep_curve") return;
  QJsonArray columns;
  for (const Target& target : targets)
    if (remapped(target)) columns.append(target.id);
  if (!columns.isEmpty())
    throw Error("unsupported_target",
                "A column has an active time remap; pass remap_policy "
                "keep_curve to retime its raw cells under the same curve.",
                {{"reason", "time_remap_active"}, {"column_ids", columns}});
}

// Runs of output rows whose rendered cell differs before and after the plan,
// through the column's unchanged remap curve.
QJsonObject remappedRowsChanged(const CellPlan& plan,
                                const TXshLevelColumn& column) {
  const int first =
      std::min(plan.before.empty() ? plan.after.first() : plan.before.first(),
               plan.after.empty() ? plan.before.first() : plan.after.first());
  const int last = std::max(plan.before.last(), plan.after.last());
  QJsonArray runs;
  bool truncated = false;
  int start      = -1;
  for (int row = first; row <= last + 1; ++row) {
    const int source = row <= last ? column.getRemappedRow(row) : -1;
    const bool differs =
        row <= last && !(plan.before.at(source) == plan.after.at(source));
    if (differs && start < 0) start = row;
    if (differs || start < 0) continue;
    if (runs.size() < MaxReportedRuns)
      runs.append(QJsonObject{{"start_row", start}, {"length", row - start}});
    else
      truncated = true;
    start = -1;
  }
  return {{"column_id", plan.columnId},
          {"rows_changed", runs},
          {"rows_changed_truncated", truncated}};
}

CellCall planRetime(CellSheet& cells, const QJsonObject& params) {
  const std::vector<Target> targets = readTargets(cells, params, true);
  requireRemapPolicy(targets, params);
  const RetimeRequest request       = readRetime(params);
  std::vector<CellPlan> plans;
  qint64 added = 0;
  for (const Target& target : targets) {
    CellPlan plan = newPlan(cells, target);
    if (!plan.before.empty()) added += retimeRowsAdded(request);
    if (added > MaxRowsAdded)
      throw Error("resource_limit",
                  "One retime adds at most 100000 rows over all columns.");
    plan.ops.push_back(retimeOp(request, plan.before));
    modelCellPlan(plan);
    if (!plan.after.empty()) requireFrameRange(plan.after.last());
    plans.push_back(plan);
  }
  QJsonArray remappedRows;
  for (std::size_t index = 0; index < targets.size(); ++index)
    if (const TXshLevelColumn* column = remapped(targets[index]))
      remappedRows.append(remappedRowsChanged(plans[index], *column));
  CellCall call = planned(cells, std::move(plans), retimeShift, request.start,
                          request.length);
  call.extra    = {
      {"operation", params.value("operation").toObject().value("kind")},
      {"remapped_rows_changed", remappedRows}};
  return call;
}

// ------------------------------------------------------ detached handlers

// The detached document's top sheet and handles.
class DocumentCells final : public CellSheet {
public:
  explicit DocumentCells(Document& document) : m_document(document) {}
  TXsheet& sheet() override { return *m_document.scene->getXsheet(); }
  TXshColumn* column(const QString& id) override {
    return m_document.column(id);
  }
  int columnIndex(TXshColumn* column) override {
    return SceneShared::columnIndex(m_document, column);
  }
  TXshLevel* level(const QString& id) override { return m_document.level(id); }

private:
  Document& m_document;
};

template <CellCall (*Plan)(CellSheet&, const QJsonObject&)>
QJsonValue detached(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  DocumentCells cells(document);
  return runCall(context, document, Plan(cells, params));
}

template <CellOp::Kind Kind, CellCall::RowsDelta Delta>
CellCall planIntervalOf(CellSheet& cells, const QJsonObject& params) {
  return planInterval(cells, params, Kind, Delta);
}

// ------------------------------------------------------------------ catalog

QJsonObject handleSchema() {
  return {{"type", "string"},
          {"minLength", 1},
          {"maxLength", 128},
          {"pattern", "^[A-Za-z0-9_-]+$"}};
}

QJsonObject listSchema(const QJsonObject& items, int maximum) {
  return {{"type", "array"},
          {"items", items},
          {"minItems", 1},
          {"maxItems", maximum}};
}

QJsonObject objectSchema(const QJsonObject& properties,
                         const QJsonArray& required) {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", properties},
          {"required", required}};
}

QJsonObject drawingSchema() {
  return objectSchema({{"number", integerSchema(1, 999999)},
                       {"suffix", QJsonObject{{"type", "string"},
                                              {"minLength", 0},
                                              {"maxLength", 8},
                                              {"pattern", "^[a-z]{0,8}$"}}}},
                      {"number", "suffix"});
}

QJsonObject sheetSchema(const QJsonObject& properties) {
  return merge(properties, {{"document_id", handleSchema()},
                            {"sheet_path", sheetPathSchema()}});
}

QJsonObject runSchema() {
  const QJsonObject length = integerSchema(1, MaxColumnCells);
  return {{"oneOf",
           QJsonArray{objectSchema({{"level_id", handleSchema()},
                                    {"drawing_id", drawingSchema()},
                                    {"length", length}},
                                   {"level_id", "drawing_id", "length"}),
                      objectSchema({{"empty", QJsonObject{{"const", true}}},
                                    {"length", length}},
                                   {"empty", "length"})}}};
}

QJsonObject intervalSchema(int maximumLength) {
  return sheetSchema(
      {{"column_ids", listSchema(handleSchema(), MaxCallColumns)},
       {"start_frame", integerSchema(0, LastRow)},
       {"length", integerSchema(1, maximumLength)}});
}

const QJsonArray IntervalRequired{"document_id", "column_ids", "start_frame",
                                  "length"};

void addSetOperation(QJsonArray& catalog) {
  const QJsonObject column =
      objectSchema({{"column_id", handleSchema()},
                    {"start_frame", integerSchema(0, LastRow)},
                    {"runs", listSchema(runSchema(), MaxColumnCells)}},
                   {"column_id", "start_frame", "runs"});
  catalog.append(operation(
      "cells.set",
      "Write explicit runs of drawings and blanks into up to 64 level columns "
      "at once, all or nothing. Rows are zero-based frames; later rows never "
      "shift. overwrite false refuses any occupied target row.",
      sheetSchema({{"columns", listSchema(column, MaxCallColumns)},
                   {"overwrite", QJsonObject{{"type", "boolean"}}}}),
      {"document_id", "columns", "overwrite"}, true));
}

void addIntervalOperations(QJsonArray& catalog) {
  catalog.append(operation(
      "cells.clear",
      "Blank an interval of up to 64 level columns without shifting: later "
      "exposures keep their frame numbers.",
      intervalSchema(MaxCallCells), IntervalRequired, true));
  catalog.append(operation(
      "cells.remove",
      "Remove an interval of rows from up to 64 level columns and shift their "
      "later cells up (delete time). Other columns do not move.",
      intervalSchema(MaxCallCells), IntervalRequired, true));
  catalog.append(operation(
      "cells.insert",
      "Insert blank rows at a frame in up to 64 level columns, shifting their "
      "later cells down; a column with no cell at or after the frame does not "
      "change.",
      intervalSchema(MaxColumnCells), IntervalRequired, true));
}

void addCopyOperation(QJsonArray& catalog) {
  const QJsonObject columns = listSchema(handleSchema(), MaxCallColumns);
  const QJsonObject source =
      objectSchema({{"column_ids", columns},
                    {"start_frame", integerSchema(0, LastRow)},
                    {"length", integerSchema(1, MaxColumnCells)}},
                   {"column_ids", "start_frame", "length"});
  const QJsonObject destination = objectSchema(
      {{"column_ids", columns}, {"start_frame", integerSchema(0, LastRow)}},
      {"column_ids", "start_frame"});
  catalog.append(operation(
      "cells.copy",
      "Copy a block of exposure references (cells, not drawings) from up to "
      "64 columns to as many destination columns, inserting or replacing; "
      "source_after clear makes it a move. The clipboard is not used.",
      sheetSchema({{"source", source},
                   {"destination", destination},
                   {"placement", enumSchema({"insert", "replace"})},
                   {"source_after", enumSchema({"keep", "clear"})}}),
      {"document_id", "source", "destination", "placement", "source_after"},
      true));
}

QJsonObject retimeSchema() {
  const QJsonObject factor = integerSchema(2, 16);
  QJsonArray kinds;
  for (const char* plain :
       {"reverse", "swing", "increase_step", "decrease_step", "reset_step",
        "roll_up", "roll_down"})
    kinds.append(
        objectSchema({{"kind", QJsonObject{{"const", plain}}}}, {"kind"}));
  kinds.append(objectSchema(
      {{"kind", QJsonObject{{"const", "step"}}}, {"factor", factor}},
      {"kind", "factor"}));
  kinds.append(objectSchema(
      {{"kind", QJsonObject{{"const", "each"}}}, {"factor", factor}},
      {"kind", "factor"}));
  kinds.append(
      objectSchema({{"kind", QJsonObject{{"const", "reframe"}}},
                    {"step", integerSchema(1, 16)},
                    {"blank_entries", enumSchema({"keep", "drop"})},
                    {"inserted_blank_steps", integerSchema(0, 16)},
                    {"extend_over_hold", QJsonObject{{"type", "boolean"}}}},
                   {"kind", "step", "blank_entries", "inserted_blank_steps",
                    "extend_over_hold"}));
  kinds.append(objectSchema({{"kind", QJsonObject{{"const", "repeat"}}},
                             {"until_frame", integerSchema(0, LastRow)}},
                            {"kind", "until_frame"}));
  kinds.append(objectSchema({{"kind", QJsonObject{{"const", "time_stretch"}}},
                             {"new_length", integerSchema(1, MaxCallCells)}},
                            {"kind", "new_length"}));
  return {{"oneOf", kinds}};
}

void addRetimeOperation(QJsonArray& catalog) {
  QJsonObject properties = intervalSchema(MaxColumnCells);
  properties.insert("operation", retimeSchema());
  properties.insert("remap_policy",
                    QJsonObject{{"type", "string"},
                                {"enum", QJsonArray{"refuse", "keep_curve"}}});
  QJsonArray required = IntervalRequired;
  required.append("operation");
  catalog.append(operation(
      "cells.retime",
      "Apply one native timing operation to the same interval of up to 64 "
      "level columns: reverse, swing, step, each, reframe, increase, decrease "
      "or reset step, repeat, roll up or down, time stretch. Later cells of "
      "a column shift with it. A remapped column needs remap_policy "
      "keep_curve.",
      properties, required, true));
}

void addReplaceOperation(QJsonArray& catalog) {
  const QJsonObject reference = objectSchema(
      {{"level_id", handleSchema()}, {"drawing_id", drawingSchema()}},
      {"level_id", "drawing_id"});
  const QJsonObject level =
      objectSchema({{"kind", QJsonObject{{"const", "level"}}},
                    {"from_level_id", handleSchema()},
                    {"to_level_id", handleSchema()}},
                   {"kind", "from_level_id", "to_level_id"});
  const QJsonObject pairs = objectSchema(
      {{"kind", QJsonObject{{"const", "drawings"}}},
       {"pairs",
        listSchema(objectSchema({{"from", reference}, {"to", reference}},
                                {"from", "to"}),
                   MaxPairs)}},
      {"kind", "pairs"});
  QJsonObject properties = intervalSchema(MaxCallCells);
  properties.insert("mapping",
                    QJsonObject{{"oneOf", QJsonArray{level, pairs}}});
  QJsonArray required = IntervalRequired;
  required.append("mapping");
  catalog.append(operation(
      "cells.replace",
      "Replace exposure references in an interval of up to 64 level columns: "
      "every cell of one level by the same drawing of another, or explicit "
      "drawing pairs. Timing does not change.",
      properties, required, true));
}

}  // namespace

void addCellToolOperations(QJsonArray& catalog) {
  addSetOperation(catalog);
  addIntervalOperations(catalog);
  addCopyOperation(catalog);
  addRetimeOperation(catalog);
  addReplaceOperation(catalog);
}

void addCellToolHandlers(SceneHandlers& handlers) {
  handlers.insert(
      {{"cells.set", detached<planSet>},
       {"cells.clear", detached<planIntervalOf<CellOp::Clear, noShift>>},
       {"cells.remove", detached<planIntervalOf<CellOp::Remove, removeShift>>},
       {"cells.insert", detached<planIntervalOf<CellOp::Insert, insertShift>>},
       {"cells.copy", detached<planCopy>},
       {"cells.retime", detached<planRetime>},
       {"cells.replace", detached<planReplace>}});
}

}  // namespace SceneShared

CellCall planCellCall(CellSheet& sheet, const QString& method,
                      const QJsonObject& params) {
  using namespace SceneShared;
  static const std::map<QString, CellCall (*)(CellSheet&, const QJsonObject&)>
      planners{{"cells.set", planSet},
               {"cells.clear", planIntervalOf<CellOp::Clear, noShift>},
               {"cells.remove", planIntervalOf<CellOp::Remove, removeShift>},
               {"cells.insert", planIntervalOf<CellOp::Insert, insertShift>},
               {"cells.copy", planCopy},
               {"cells.retime", planRetime},
               {"cells.replace", planReplace}};
  const auto found = planners.find(method);
  if (found == planners.end())
    throw Error("invalid_params", "Not a cell tool: " + method + ".");
  return found->second(sheet, params);
}

QJsonObject describeCellCall(const CellCall& call) {
  QJsonArray columns;
  int total = 0;
  for (const CellPlan& plan : call.plans) {
    const int rows = plan.before.changedRows(plan.after);
    total += rows;
    columns.append(
        QJsonObject{{"column_id", plan.columnId},
                    {"changed", rows > 0},
                    {"cells_changed", rows},
                    {"rows_delta",
                     rows > 0 ? call.delta(plan, call.start, call.length) : 0},
                    {"cell_range_before", SceneShared::cellRange(plan.before)},
                    {"cell_range_after", SceneShared::cellRange(plan.after)}});
  }
  QJsonObject result{{"columns", columns},
                     {"cells_changed", total},
                     {"scope", SceneShared::scope()},
                     {"curves_moved", false}};
  for (auto it = call.extra.begin(); it != call.extra.end(); ++it)
    result.insert(it.key(), it.value());
  return result;
}

QJsonArray sheetOperations() {
  QJsonArray catalog;
  SceneShared::addCellToolOperations(catalog);
  SceneShared::addColumnSheetOperations(catalog);
  SceneShared::addCameraSheetOperations(catalog);
  SceneShared::addOutputOperations(catalog);
  return catalog;
}

QJsonValue executeSheet(Context& context, const QString& method,
                        const QJsonObject& params) {
  static const SceneShared::SceneHandlers handlers = [] {
    SceneShared::SceneHandlers result;
    SceneShared::addCellToolHandlers(result);
    SceneShared::addColumnSheetHandlers(result);
    SceneShared::addCameraSheetHandlers(result);
    SceneShared::addOutputHandlers(result);
    return result;
  }();
  const auto handler = handlers.find(method);
  if (handler == handlers.end())
    throw Error("unknown_method", "Unknown sheet operation: " + method);
  return handler->second(context, params);
}

}  // namespace GroundzeroAutomation
