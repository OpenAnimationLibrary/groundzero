#include "automation_remap.h"
#include "automation.h"
#include "automation_scene_host.h"
#include "automation_scene_shared.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "toonz/levelset.h"
#include "toonz/timeremap.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshlevelcolumn.h"

#include <cmath>
#include <map>
#include <vector>

namespace GroundzeroAutomation {
namespace {

constexpr int MaxRow     = 999999;
constexpr int MaxKeys    = 1024;
constexpr int MaxRequest = 10000;
constexpr int MaxRuns    = 256;
constexpr int MaxSheets  = 4096;

// The whole remap state of a column, as every native remap command writes it.
struct RemapState final {
  bool enabled = false;
  bool cycle   = false;
  std::vector<TDoubleKeyframe> keys;
};

RemapState readState(const TXshLevelColumn& column) {
  const TDoubleParam& curve = *column.getTimeRemapParam();
  RemapState state;
  state.enabled = column.isTimeRemapEnabled();
  state.cycle   = curve.isCycleEnabled();
  for (int index = 0; index < curve.getKeyframeCount(); ++index)
    state.keys.push_back(curve.getKeyframe(index));
  return state;
}

bool sameState(const RemapState& left, const RemapState& right) {
  if (left.enabled != right.enabled || left.cycle != right.cycle ||
      left.keys.size() != right.keys.size())
    return false;
  for (std::size_t index = 0; index < left.keys.size(); ++index) {
    const TDoubleKeyframe& a = left.keys[index];
    const TDoubleKeyframe& b = right.keys[index];
    if (a.m_frame != b.m_frame || a.m_value != b.m_value ||
        a.m_type != b.m_type)
      return false;
  }
  return true;
}

bool wholeNumber(double value, double minimum, double maximum) {
  return std::isfinite(value) && value == std::floor(value) &&
         value >= minimum && value <= maximum;
}

// Why a key of an active remap is outside R-2 and R-5, or empty.
QString keyIssue(const TDoubleKeyframe& key) {
  if (key.m_type != TDoubleKeyframe::Constant &&
      key.m_type != TDoubleKeyframe::Linear)
    return "a key is neither constant nor linear";
  // Linked handles act on speed segments only; the editor's presets keep the
  // default (linked), so the flag is not part of the profile (P-TR-1).
  if (key.m_step != 1) return "a key has a step";
  if (!wholeNumber(key.m_frame, 0, MaxRow))
    return "a key row is not a whole row from 0 through 999999";
  if (!wholeNumber(key.m_value, 1, MaxRow + 1))
    return "a key value is not a whole frame number from 1 through 1000000";
  return {};
}

// Why a state is neither active nor cleared (R-3), or empty.
QString stateIssue(bool enabled, const TDoubleParam& curve) {
  if (curve.getDefaultValue() != 1) return "the default value is not 1";
  const int count = curve.getKeyframeCount();
  if (!enabled) {
    if (count != 0 || curve.isCycleEnabled())
      return "a disabled remap keeps keys or a cycle";
    return {};
  }
  if (count == 0) return "an enabled remap has no keys";
  if (count > MaxKeys) return "a remap has more than 1024 keys";
  for (int index = 0; index < count; ++index) {
    const QString issue = keyIssue(curve.getKeyframe(index));
    if (!issue.isEmpty()) return issue;
  }
  return {};
}

[[noreturn]] void invalid(const QString& reason, const QString& message,
                          QJsonObject details = {}) {
  details.insert("reason", reason);
  throw Error("invalid_params", message, details);
}

int requiredRow(const QJsonObject& remap, const QString& field, int minimum) {
  const QJsonValue value = remap.value(field);
  if (!value.isDouble() || !wholeNumber(value.toDouble(), minimum, MaxRow))
    invalid("missing_field", "This remap kind needs " + field + ".",
            {{"field", field}});
  return value.toInt();
}

struct Column final {
  TXshLevelColumn* cells;
  QString id;
  int first = 0;
  int last  = -1;
};

Column readColumn(Document& document, const QJsonObject& params) {
  const QString id       = requiredString(params, "column_id");
  TXshColumn* column     = document.column(id);
  TXshLevelColumn* cells = column->getLevelColumn();
  if (!cells || column->getColumnType() != TXshColumn::eLevelType)
    throw Error("unsupported_target", "Only level columns have a time remap.",
                {{"column_id", id}, {"reason", "not_a_level_column"}});
  const int index      = SceneShared::columnIndex(document, column);
  TStageObject* object = SceneShared::tree(document)->getStageObject(
      TStageObjectId::ColumnId(index), false);
  if (column->isLocked() || (object && object->isLocked()))
    throw Error("locked", "Unlock the column and its object first.",
                {{"column_id", id}});
  Column result{cells, id};
  if (!cells->getRange(result.first, result.last)) result.last = -1;
  return result;
}

std::vector<TDoubleKeyframe> nativeKeys(
    const std::vector<TimeRemap::Key>& keys) {
  std::vector<TDoubleKeyframe> result;
  for (const auto& key : keys) {
    TDoubleKeyframe native(key.first, key.second);
    native.m_type = TDoubleKeyframe::Linear;
    result.push_back(native);
  }
  return result;
}

// A loop or reverse run must lie inside the stored cells (the native clamps;
// the worker refuses).
void requireInsideCells(const Column& column, int start, int last) {
  if (column.last < column.first || start < column.first ||
      last > column.last || last + 1 > MaxRow)
    invalid("outside_cells", "The run must lie inside the column's cells.",
            {{"first_row", column.first}, {"last_row", column.last}});
}

RemapState presetState(const Column& column, const QJsonObject& remap) {
  const QString preset = remap.value("preset").toString();
  RemapState state;
  state.enabled = true;
  if (preset == "hold") {
    const int row    = requiredRow(remap, "row", 0);
    const int last   = row + requiredRow(remap, "length", 1) - 1;
    const int source = requiredRow(remap, "source_row", 0);
    if (last > MaxRow)
      invalid("outside_rows", "The hold ends past row 999999.");
    if (column.cells->getCell(source).isEmpty())
      invalid("empty_source", "The held source row is empty.",
              {{"source_row", source}});
    state.keys = nativeKeys(TimeRemap::holdKeys(row, last, source));
    return state;
  }
  if (preset != "loop" && preset != "reverse")
    invalid("missing_field", "A preset is hold, loop or reverse.",
            {{"field", "preset"}});
  const int start = requiredRow(remap, "start_row", 0);
  const int last  = start + requiredRow(remap, "length", 1) - 1;
  requireInsideCells(column, start, last);
  state.cycle = preset == "loop";
  state.keys  = nativeKeys(state.cycle ? TimeRemap::loopKeys(start, last)
                                       : TimeRemap::reverseKeys(start, last));
  return state;
}

RemapState keysState(const QJsonObject& remap) {
  const QJsonArray keys = remap.value("keys").toArray();
  if (keys.isEmpty())
    invalid("missing_field", "keys needs at least one key.",
            {{"field", "keys"}});
  if (keys.size() > MaxKeys)
    throw Error("resource_limit", "A remap holds at most 1024 keys.");
  RemapState state;
  state.enabled = true;
  state.cycle   = remap.value("cycle").toBool();
  for (const QJsonValue& value : keys) {
    const QJsonObject key = value.toObject();
    const int row         = requiredRow(key, "row", 0);
    if (!state.keys.empty() && row <= state.keys.back().m_frame)
      invalid("keys_not_increasing", "Key rows must strictly increase.",
              {{"row", row}});
    TDoubleKeyframe native(
        row, TimeRemap::rowToValue(requiredRow(key, "source_row", 0)));
    native.m_type = key.value("interpolation").toString() == "constant"
                        ? TDoubleKeyframe::Constant
                        : TDoubleKeyframe::Linear;
    state.keys.push_back(native);
  }
  return state;
}

RemapState requestedState(const Column& column, const QJsonObject& remap) {
  const QString kind = remap.value("kind").toString();
  if (kind == "preset") return presetState(column, remap);
  if (kind == "keys") return keysState(remap);
  return {};
}

TDoubleParamP prospectiveCurve(const TXshLevelColumn& column,
                               const RemapState& state) {
  TDoubleParamP curve(new TDoubleParam(*column.getTimeRemapParam()));
  curve->clearKeyframes();
  for (const auto& key : state.keys) curve->setKeyframe(key);
  curve->enableCycle(state.cycle);
  const QString issue = stateIssue(state.enabled, *curve);
  if (!issue.isEmpty()) invalid("time_remap_state", "The remap " + issue + ".");
  return curve;
}

QJsonObject stateJson(const RemapState& state) {
  if (!state.enabled) return {{"kind", "clear"}};
  QJsonArray keys;
  for (const auto& key : state.keys)
    keys.append(QJsonObject{
        {"row", key.m_frame},
        {"source_row", key.m_value - 1},
        {"interpolation",
         key.m_type == TDoubleKeyframe::Constant ? "constant" : "linear"}});
  return {{"kind", "keys"}, {"keys", keys}, {"cycle", state.cycle}};
}

// The cell the render shows at each row of the column's cells.
std::vector<TXshCell> shownCells(const Column& column) {
  std::vector<TXshCell> cells;
  for (int row = column.first; row <= column.last; ++row)
    cells.push_back(column.cells->getRemappedCell(row));
  return cells;
}

// Runs of rows of the column's cells that `wanted` selects, at most 256.
struct Runs final {
  QJsonArray runs;
  bool truncated = false;
};

template <class Wanted>
Runs runsOf(const Column& column, Wanted wanted) {
  Runs result;
  int start        = -1;
  const auto close = [&](int end) {
    if (start < 0) return;
    if (result.runs.size() < MaxRuns)
      result.runs.append(
          QJsonObject{{"start_row", start}, {"length", end - start}});
    else
      result.truncated = true;
    start = -1;
  };
  for (int row = column.first; row <= column.last; ++row) {
    if (!wanted(row))
      close(row);
    else if (start < 0)
      start = row;
  }
  close(column.last + 1);
  return result;
}

QJsonValue setColumnRemap(Context& context, const QJsonObject& params) {
  Document& document      = SceneShared::getDocument(context, params);
  const Column column     = readColumn(document, params);
  const RemapState before = readState(*column.cells);
  const RemapState after =
      requestedState(column, params.value("remap").toObject());
  const TDoubleParamP curve = prospectiveCurve(*column.cells, after);
  const auto shownBefore    = shownCells(column);
  if (!sameState(before, after)) {
    context.markMutationStarted();
    column.cells->getTimeRemapParam()->copy(curve.getPointer());
    column.cells->setTimeRemapEnabled(after.enabled);
  }
  const auto shownAfter = shownCells(column);
  const Runs changed    = runsOf(column, [&](int row) {
    const int index = row - column.first;
    return !(shownBefore[index] == shownAfter[index]);
  });
  const Runs empty      = runsOf(column, [&](int row) {
    return shownAfter[row - column.first].isEmpty();
  });
  return QJsonObject{
      {"column_id", column.id},
      {"remap", stateJson(after)},
      {"remap_active", automationRemapActive(*column.cells)},
      {"previous", stateJson(before)},
      {"rows_changed", changed.runs},
      {"rows_changed_truncated", changed.truncated},
      {"rows_showing_empty", empty.runs},
      {"rows_showing_empty_truncated", empty.truncated},
      {"raw_cells_changed", 0},
      {"scene_frame_count", document.scene->getFrameCount()},
      {"followers",
       QJsonArray{"render", "hooks", "stroke_deformers", "plastic_texture"}},
      {"raw_readers", QJsonArray{"deformer_bake", "plastic_mesh", "tracker"}}};
}

QJsonObject rowSchema(int minimum) {
  return {{"type", "integer"}, {"minimum", minimum}, {"maximum", MaxRow}};
}

QJsonObject remapSchema() {
  const QJsonObject key{
      {"type", "object"},
      {"properties",
       QJsonObject{{"row", rowSchema(0)},
                   {"source_row", rowSchema(0)},
                   {"interpolation",
                    QJsonObject{{"type", "string"},
                                {"enum", QJsonArray{"constant", "linear"}}}}}},
      {"required", QJsonArray{"row", "source_row", "interpolation"}},
      {"additionalProperties", false}};
  return {{"type", "object"},
          {"properties",
           QJsonObject{
               {"kind",
                QJsonObject{{"type", "string"},
                            {"enum", QJsonArray{"preset", "keys", "clear"}}}},
               {"preset",
                QJsonObject{{"type", "string"},
                            {"enum", QJsonArray{"hold", "loop", "reverse"}}}},
               {"row", rowSchema(0)},
               {"start_row", rowSchema(0)},
               {"length", rowSchema(1)},
               {"source_row", rowSchema(0)},
               {"keys", QJsonObject{{"type", "array"},
                                    {"items", key},
                                    {"minItems", 1},
                                    {"maxItems", MaxRequest}}},
               {"cycle", QJsonObject{{"type", "boolean"}}}}},
          {"required", QJsonArray{"kind"}},
          {"additionalProperties", false}};
}

void validateSheet(TXsheet& sheet) {
  for (int index = 0; index < sheet.getColumnCount(); ++index) {
    TXshColumn* column     = sheet.getColumn(index);
    TXshLevelColumn* cells = column ? column->getLevelColumn() : nullptr;
    if (!cells) continue;
    const QString issue =
        stateIssue(cells->isTimeRemapEnabled(), *cells->getTimeRemapParam());
    if (!issue.isEmpty())
      invalid(
          "time_remap_state",
          "A column's time remap is neither active nor cleared: " + issue + ".",
          {{"column_index", index}});
  }
}

}  // namespace

QJsonArray remapOperations() {
  QJsonArray catalog;
  catalog.append(operation(
      "column.remap.set",
      "Replace a level column's render-time remap: a hold, loop or reverse "
      "preset, keys (zero-based row to zero-based source_row) or clear. Raw "
      "cells never change; previous is the inverse.",
      {{"document_id", QJsonObject{{"type", "string"}}},
       {"column_id",
        QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 128}}},
       {"sheet_path", sheetPathSchema()},
       {"remap", remapSchema()}},
      {"document_id", "column_id", "remap"}, true));
  return catalog;
}

QJsonValue executeRemap(Context& context, const QString& method,
                        const QJsonObject& params) {
  static const std::map<QString, QJsonValue (*)(Context&, const QJsonObject&)>
      handlers{{"column.remap.set", setColumnRemap}};
  const auto found = handlers.find(method);
  if (found == handlers.end())
    throw Error("unknown_method", "Unknown remap operation: " + method);
  return found->second(context, params);
}

bool automationRemapActive(const TXshLevelColumn& column) {
  return column.isTimeRemapActive();
}

int automationEffectiveSourceRow(const TXshLevelColumn& column, double frame) {
  const int row = static_cast<int>(std::floor(frame));
  if (!column.isTimeRemapActive()) return row;
  const TDoubleParam& curve = *column.getTimeRemapParam();
  const int count           = curve.getKeyframeCount();
  return TimeRemap::remapRow(row, count, curve.keyframeIndexToFrame(0),
                             curve.keyframeIndexToFrame(count - 1),
                             curve.isCycleEnabled(), curve.getValue(frame));
}

void validateAutomationRemaps(ToonzScene& scene) {
  validateSheet(*scene.getTopXsheet());
  const TLevelSet* cast = scene.getLevelSet();
  for (int index = 0; index < cast->getLevelCount() && index < MaxSheets;
       ++index)
    if (TXshChildLevel* child = cast->getLevel(index)->getChildLevel())
      if (child->getXsheet()) validateSheet(*child->getXsheet());
}

}  // namespace GroundzeroAutomation
