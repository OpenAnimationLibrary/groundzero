// The expression writes of slice E2: expression.bake replaces expression and
// similar-shape segments with sampled keys and reports the shared bake
// report (w6-structure SA-11); expression.rebind moves references from one
// object to another (scene-structure §8).

#include "automation_expression.h"

#include "automation.h"
#include "automation_animation.h"
#include "automation_bake_report.h"
#include "automation_expression_graph.h"
#include "automation_scene_host.h"
#include "automation_scene_shared.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectid.h"
#include "toonz/txsheet.h"

#include <QSet>

#include <cmath>
#include <map>
#include <memory>

namespace GroundzeroAutomation {
using namespace SceneShared;
namespace {

constexpr int MaxBakeTargets   = 64;
constexpr int MaxRewrittenKeys = 4096;

const std::map<QString, int>& editChannels() {
  static const std::map<QString, int> channels{
      {"x", TStageObject::T_X},
      {"y", TStageObject::T_Y},
      {"z", TStageObject::T_Z},
      {"rotation", TStageObject::T_Angle},
      {"scale_x", TStageObject::T_ScaleX},
      {"scale_y", TStageObject::T_ScaleY},
      {"scale", TStageObject::T_Scale},
      {"path_position", TStageObject::T_Path}};
  return channels;
}

struct EditTarget final {
  TStageObject* object = nullptr;
  int channel          = 0;
  TDoubleParam* curve  = nullptr;
};

EditTarget readEditTarget(Document& document, const QJsonObject& target) {
  EditTarget result;
  result.object      = document.object(requiredString(target, "object_id"));
  const auto channel = editChannels().find(requiredString(target, "channel"));
  if (channel == editChannels().end())
    throw Error("unsupported_channel", "Unsupported animation channel.");
  result.channel = channel->second;
  result.curve = result.object->getParam(TStageObject::Channel(result.channel));
  requireEditable(document, result.object);
  if (result.curve->isEditorLocked())
    throw Error("locked", "The animation channel is locked.",
                {{"object_id", target.value("object_id")},
                 {"channel", target.value("channel")}});
  return result;
}

std::vector<EditTarget> readEditTargets(Document& document,
                                        const QJsonArray& targets) {
  if (targets.isEmpty() || targets.size() > MaxBakeTargets)
    throw Error("invalid_params", "targets names 1 to 64 channels.");
  std::vector<EditTarget> result;
  QSet<QPair<TStageObject*, int>> seen;
  for (const QJsonValue& value : targets) {
    const EditTarget target = readEditTarget(document, value.toObject());
    if (seen.contains({target.object, target.channel}))
      throw Error("invalid_params", "A channel is named twice in targets.",
                  {{"field", "targets"}});
    seen.insert({target.object, target.channel});
    result.push_back(target);
  }
  return result;
}

bool nonKeyframe(TDoubleKeyframe::Type type) {
  return type == TDoubleKeyframe::Expression ||
         type == TDoubleKeyframe::SimilarShape || type == TDoubleKeyframe::File;
}

QString segmentKind(TDoubleKeyframe::Type type) {
  if (type == TDoubleKeyframe::Expression) return "expression";
  if (type == TDoubleKeyframe::SimilarShape) return "similar_shape";
  return "file";
}

// ---- bake -----------------------------------------------------------------

struct BakeRequest final {
  BakeRange range;
  int step                            = 1;
  TDoubleKeyframe::Type interpolation = TDoubleKeyframe::Linear;
};

BakeRequest readBakeRequest(const QJsonObject& params) {
  const QJsonObject range = params.value("range").toObject();
  BakeRequest request;
  request.range.startRow = integerParam(range, "start_frame", 0, MaxBakeRow, 0);
  request.range.endRow   = integerParam(range, "end_frame", 0, MaxBakeRow, 0);
  if (request.range.endRow < request.range.startRow)
    throw Error("invalid_params", "end_frame precedes start_frame.",
                {{"field", "range"}});
  if (request.range.endRow - request.range.startRow + 1 > MaxBakeRows)
    throw Error("resource_limit", "A bake range spans at most 10,000 frames.",
                {{"limit", MaxBakeRows}});
  request.step = integerParam(params, "step", 1, 100, 1);
  request.interpolation =
      requiredString(params, "new_key_interpolation") == "constant"
          ? TDoubleKeyframe::Constant
          : TDoubleKeyframe::Linear;
  return request;
}

struct BakedCurve final {
  EditTarget target;
  TDoubleParamP original;
  TDoubleParamP baked;
  QJsonArray removed;
  int keysCreated   = 0;
  int sampledFrames = 0;
};

double checkedSample(const TDoubleParam& curve, int frame) {
  double value = 0;
  std::string error;
  if (!curve.getValueChecked(frame, value, error) || !std::isfinite(value) ||
      std::abs(value) > 1000000)
    throw Error("invalid_params",
                "The curve has no value inside the profile at a baked frame.",
                {{"frame", frame}, {"reason", "non_finite"}});
  return value;
}

TDoubleKeyframe sampledKey(const TDoubleKeyframe& first, int frame,
                           double value, TDoubleKeyframe::Type type) {
  TDoubleKeyframe key      = frame == first.m_frame ? first : TDoubleKeyframe();
  const bool incoming      = frame == first.m_frame &&
                             (first.m_prevType == TDoubleKeyframe::SpeedInOut ||
                              first.m_prevType == TDoubleKeyframe::EaseInOut);
  key.m_frame              = frame;
  key.m_value              = value;
  key.m_type               = type;
  key.m_isKeyframe         = true;
  key.m_step               = 1;
  key.m_expressionText     = "";
  key.m_unitName           = "";
  key.m_similarShapeOffset = 0;
  key.m_fileParams         = TDoubleKeyframe::FileParams();
  key.m_speedOut           = TPointD();
  key.m_linkedHandles      = !incoming;
  if (!incoming) key.m_speedIn = TPointD();
  return key;
}

// Replaces the segment of key `index` with keys sampled every `step` frames.
void bakeSegment(BakedCurve& curve, int index, const BakeRequest& request) {
  const TDoubleKeyframe first = curve.original->getKeyframe(index);
  const int start             = int(first.m_frame);
  const int end = int(curve.original->getKeyframe(index + 1).m_frame);
  curve.removed.append(
      QJsonObject{{"frame", start},
                  {"kind", segmentKind(first.m_type)},
                  {"text", QString::fromStdString(first.m_expressionText)}});
  for (int frame = start; frame < end; frame += request.step) {
    const double value = checkedSample(*curve.original, frame);
    const TDoubleKeyframe key =
        sampledKey(first, frame, value, request.interpolation);
    if (frame == start)
      curve.baked->setKeyframe(curve.baked->getClosestKeyframe(frame), key);
    else
      curve.baked->setKeyframe(key);
    ++curve.sampledFrames;
    curve.keysCreated += frame == start ? 0 : 1;
  }
  // A keyframe segment after an expression starts from the expression's value
  // at the shared key, not from the key's stored value; the baked key takes
  // that value so the next segment is unchanged.
  TDoubleKeyframe last = curve.original->getKeyframe(index + 1);
  if (nonKeyframe(last.m_type)) return;
  last.m_value = checkedSample(*curve.original, end);
  curve.baked->setKeyframe(curve.baked->getClosestKeyframe(end), last);
}

BakedCurve bakeCurve(const EditTarget& target, const BakeRequest& request) {
  BakedCurve curve;
  curve.target    = target;
  curve.original  = new TDoubleParam(*target.curve);
  curve.baked     = new TDoubleParam(*target.curve);
  const int count = curve.original->getKeyframeCount();
  for (int index = 0; index < count; ++index) {
    const TDoubleKeyframe& key = curve.original->getKeyframe(index);
    if (!nonKeyframe(key.m_type)) continue;
    const double start = key.m_frame;
    const double end   = index + 1 < count
                             ? curve.original->getKeyframe(index + 1).m_frame
                             : start;
    const bool inside  = start >= request.range.startRow &&
                         end <= request.range.endRow && end > start;
    if (start > request.range.endRow ||
        (end > start && end <= request.range.startRow))
      continue;
    if (!inside)
      throw Error("invalid_params",
                  "An expression segment crosses the bake range; the range "
                  "must hold each segment it bakes from its key to the next.",
                  {{"frame", start}, {"reason", "segment_crosses_range"}});
    bakeSegment(curve, index, request);
  }
  return curve;
}

QJsonObject bakedRow(Document& document, const BakedCurve& curve,
                     const BakeRange& range) {
  const BakeReport report = measureBake(*curve.original, *curve.baked, range);
  return {{"object_id", document.idForObject(curve.target.object)},
          {"channel", expressionChannelName(curve.target.channel)},
          {"segments_removed", curve.removed},
          {"keys_created", curve.keysCreated},
          {"sampled_frames", curve.sampledFrames},
          {"bake_report", report.toJsonObject()}};
}

void replaceCurve(TDoubleParam& destination, const TDoubleParam& source) {
  AnimationCurveEdit edit;
  edit.defaultValue = source.getDefaultValue();
  edit.cycle        = source.isCycleEnabled();
  for (int index = 0; index < source.getKeyframeCount(); ++index)
    edit.keys.push_back(source.getKeyframe(index));
  applyAnimationCurveEdit(destination, edit);
}

QJsonValue expressionBake(Context& context, const QJsonObject& params) {
  Document& document        = getDocument(context, params);
  const BakeRequest request = readBakeRequest(params);
  const auto targets =
      readEditTargets(document, params.value("targets").toArray());
  const int frames = request.range.endRow - request.range.startRow + 1;
  std::vector<BakedCurve> baked;
  std::vector<ExpressionWrite> writes;
  for (const EditTarget& target : targets) {
    requireExpressionSample(document, target.object, target.channel, frames);
    baked.push_back(bakeCurve(target, request));
  }
  for (const BakedCurve& curve : baked)
    writes.push_back(
        {curve.target.object, curve.target.channel, curve.baked.getPointer()});
  requireExpressionWrites(document, writes);
  QJsonArray rows;
  bool changed = false;
  for (const BakedCurve& curve : baked) {
    rows.append(bakedRow(document, curve, request.range));
    changed = changed || !curve.removed.isEmpty();
  }
  if (changed) {
    context.markMutationStarted();
    for (const BakedCurve& curve : baked)
      if (!curve.removed.isEmpty())
        replaceCurve(*curve.target.curve, *curve.baked);
  }
  return QJsonObject{{"baked", rows}};
}

// ---- rebind ---------------------------------------------------------------

TStageObject* readEnd(Document& document, const QJsonObject& end) {
  if (end.contains("object_id"))
    return document.object(requiredString(end, "object_id"));
  TXshColumn* column = document.column(requiredString(end, "column_id"));
  return document.scene->getXsheet()->getStageObject(
      TStageObjectId::ColumnId(columnIndex(document, column)));
}

struct Rewrite final {
  EditTarget target;
  TDoubleParamP prospective;
  QJsonArray rows;
};

// The text with each reference to `from` replaced by `to`'s token; empty
// when the text names `from` nowhere.
std::string rewrittenText(TXsheet& sheet, const std::string& text,
                          TStageObject* from, const QString& token) {
  const ExpressionScan scan = scanExpression(text);
  std::string result        = text;
  bool changed              = false;
  for (auto it = scan.references.rbegin(); it != scan.references.rend(); ++it) {
    if (resolveReference(sheet, *it) != from) continue;
    result.replace(it->position, it->length, token.toStdString());
    changed = true;
  }
  return changed ? result : std::string();
}

Rewrite rewriteCurve(Document& document, const EditTarget& target,
                     TStageObject* from, TStageObject* to) {
  TXsheet& sheet = *document.scene->getXsheet();
  Rewrite rewrite;
  rewrite.target      = target;
  rewrite.prospective = new TDoubleParam(*target.curve);
  for (int index = 0; index < target.curve->getKeyframeCount(); ++index) {
    TDoubleKeyframe key = target.curve->getKeyframe(index);
    if (key.m_type != TDoubleKeyframe::Expression &&
        key.m_type != TDoubleKeyframe::SimilarShape)
      continue;
    const std::string after =
        rewrittenText(sheet, key.m_expressionText, from, nativeObjectToken(to));
    if (after.empty()) continue;
    rewrite.rows.append(
        QJsonObject{{"object_id", document.idForObject(target.object)},
                    {"channel", expressionChannelName(target.channel)},
                    {"frame", int(key.m_frame)},
                    {"before", QString::fromStdString(key.m_expressionText)},
                    {"after", QString::fromStdString(after)}});
    key.m_expressionText = after;
    rewrite.prospective->setKeyframe(index, key);
  }
  return rewrite;
}

std::vector<EditTarget> rebindTargets(Document& document,
                                      const QJsonObject& scope) {
  if (requiredString(scope, "kind") == "curves")
    return readEditTargets(document, scope.value("targets").toArray());
  std::vector<EditTarget> targets;
  const ExpressionGraph graph(*document.scene->getXsheet());
  for (const ExpressionCurveInfo& curve : graph.curves()) {
    EditTarget target;
    target.object  = curve.id.object;
    target.channel = curve.id.channel;
    target.curve =
        curve.id.object->getParam(TStageObject::Channel(curve.id.channel));
    targets.push_back(target);
  }
  return targets;
}

QJsonValue expressionRebind(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  TStageObject* from = readEnd(document, params.value("from").toObject());
  TStageObject* to   = readEnd(document, params.value("to").toObject());
  std::vector<Rewrite> rewrites;
  std::vector<ExpressionWrite> writes;
  QJsonArray rows;
  for (const EditTarget& target :
       rebindTargets(document, params.value("scope").toObject())) {
    if (from == to) break;
    Rewrite rewrite = rewriteCurve(document, target, from, to);
    if (rewrite.rows.isEmpty()) continue;
    requireEditable(document, target.object);
    if (target.curve->isEditorLocked())
      throw Error("locked", "A curve the rebind rewrites is locked.",
                  rewrite.rows.first().toObject());
    for (const QJsonValue& row : rewrite.rows) rows.append(row);
    rewrites.push_back(rewrite);
  }
  if (rows.size() > MaxRewrittenKeys)
    throw Error("resource_limit", "A rebind rewrites at most 4096 keys.",
                {{"limit", MaxRewrittenKeys}, {"value", rows.size()}});
  for (const Rewrite& rewrite : rewrites)
    writes.push_back({rewrite.target.object, rewrite.target.channel,
                      rewrite.prospective.getPointer()});
  requireExpressionWrites(document, writes);
  if (!rewrites.empty()) {
    context.markMutationStarted();
    for (const Rewrite& rewrite : rewrites)
      replaceCurve(*rewrite.target.curve, *rewrite.prospective);
  }
  return QJsonObject{{"rewritten", rows}};
}

QJsonObject editTargetSchema() {
  const QJsonObject handle{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties",
           QJsonObject{
               {"object_id", handle},
               {"channel", enumSchema({"x", "y", "z", "rotation", "scale_x",
                                       "scale_y", "scale", "path_position"})}}},
          {"required", QJsonArray{"object_id", "channel"}}};
}

QJsonObject editTargetsSchema() {
  return {{"type", "array"},
          {"minItems", 1},
          {"maxItems", MaxBakeTargets},
          {"items", editTargetSchema()}};
}

QJsonObject endSchema() {
  const QJsonObject handle{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  const auto one = [&handle](const char* name) {
    return QJsonObject{{"type", "object"},
                       {"additionalProperties", false},
                       {"properties", QJsonObject{{name, handle}}},
                       {"required", QJsonArray{name}}};
  };
  return {{"oneOf", QJsonArray{one("object_id"), one("column_id")}}};
}

QJsonObject scopeSchema() {
  return {
      {"oneOf",
       QJsonArray{QJsonObject{{"type", "object"},
                              {"additionalProperties", false},
                              {"properties",
                               QJsonObject{{"kind", enumSchema({"sheet"})}}},
                              {"required", QJsonArray{"kind"}}},
                  QJsonObject{{"type", "object"},
                              {"additionalProperties", false},
                              {"properties",
                               QJsonObject{{"kind", enumSchema({"curves"})},
                                           {"targets", editTargetsSchema()}}},
                              {"required", QJsonArray{"kind", "targets"}}}}}};
}

}  // namespace

void addExpressionEditOperations(QJsonArray& catalog) {
  const QJsonObject handle{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  const QJsonObject range{
      {"type", "object"},
      {"additionalProperties", false},
      {"properties", QJsonObject{{"start_frame", integerSchema(0, MaxBakeRow)},
                                 {"end_frame", integerSchema(0, MaxBakeRow)}}},
      {"required", QJsonArray{"start_frame", "end_frame"}}};
  catalog.append(operation(
      "expression.bake",
      "Replace the expression and similar-shape segments of channels inside "
      "a frame range with keys sampled every step frames. Each segment must "
      "lie in the range from its key to the next; the live link is lost, and "
      "the bake report gives the deviation at every integer frame.",
      {{"document_id", handle},
       {"sheet_path", sheetPathSchema()},
       {"targets", editTargetsSchema()},
       {"range", range},
       {"step", integerSchema(1, 100)},
       {"new_key_interpolation", enumSchema({"linear", "constant"})}},
      {"document_id", "targets", "range", "step", "new_key_interpolation"},
      true));
  catalog.append(operation(
      "expression.rebind",
      "Rewrite the expression references to one object or column so they "
      "name another, in every expression curve of the sheet or in listed "
      "curves, and check the result as animation.set_keys does. Use it to "
      "move dependents before deleting a referenced object.",
      {{"document_id", handle},
       {"sheet_path", sheetPathSchema()},
       {"from", endSchema()},
       {"to", endSchema()},
       {"scope", scopeSchema()}},
      {"document_id", "from", "to", "scope"}, true));
}

QJsonValue executeExpressionEdit(Context& context, const QString& method,
                                 const QJsonObject& params) {
  if (method == "expression.bake") return expressionBake(context, params);
  return expressionRebind(context, params);
}

}  // namespace GroundzeroAutomation
