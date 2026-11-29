// The expressions toolset of slice E1: expression.validate and
// expression.dependencies (contract w6-structure E1, scene-structure §5.3).

#include "automation_expression.h"

#include "automation.h"
#include "automation_animation.h"
#include "automation_animation_keys.h"
#include "automation_expression_graph.h"
#include "automation_scene_host.h"
#include "automation_scene_shared.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/txsheet.h"
#include "toonz/txshcolumn.h"

#include <QSet>

#include <cmath>
#include <map>

namespace GroundzeroAutomation {
using namespace SceneShared;
namespace {

constexpr int MaxDependencyEdges = 512;

const std::map<QString, int>& channelByName() {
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

int readChannel(const QJsonObject& params) {
  const auto found = channelByName().find(requiredString(params, "channel"));
  if (found == channelByName().end())
    throw Error("unsupported_channel", "Unsupported animation channel.");
  return found->second;
}

Document& readDocument(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error(
        "stale_revision", "Refresh scene.summary before continuing.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
  return document;
}

QJsonObject referenceUnits() {
  return {{"length", "mm"},
          {"angle", "degree"},
          {"scale", "percent"},
          {"path_position", "percent"}};
}

QJsonValue handleOf(Document& document, TStageObject* object) {
  return object ? QJsonValue(document.idForObject(object)) : QJsonValue();
}

QJsonObject referenceRow(Document& document, const ExpressionReference& ref,
                         TStageObject* target) {
  QJsonValue column;
  if (ref.object == ExpressionReference::Object::Column)
    if (TXshColumn* native = document.scene->getXsheet()->getColumn(ref.index))
      column = document.idForColumn(native);
  return {{"token", ref.nativeToken()},
          {"object_id", handleOf(document, target)},
          {"column_id", column},
          {"channel", ref.channel},
          {"frame_argument", ref.frameArgument}};
}

QJsonArray referenceRows(Document& document, const ExpressionSegment& segment) {
  QJsonArray rows;
  const auto& references = segment.scan.references;
  for (std::size_t r = 0; r < references.size(); ++r)
    rows.append(referenceRow(
        document, references[r],
        r < segment.targets.size() ? segment.targets[r] : nullptr));
  return rows;
}

QJsonArray pathRows(Document& document,
                    const std::vector<ExpressionCurveId>& path) {
  QJsonArray rows;
  for (const ExpressionCurveId& id : path)
    rows.append(QJsonObject{{"object_id", document.idForObject(id.object)},
                            {"channel", expressionChannelName(id.channel)}});
  return rows;
}

// Checked evaluation of an admitted segment of the prospective curve.
QJsonValue sampled(const TDoubleParam& curve, const ExpressionSegment& segment,
                   double cost) {
  if ((segment.end - segment.start) * cost > MaxExpressionEvaluations)
    return QJsonValue();
  double minimum = 0, maximum = 0;
  QJsonValue failing;
  for (int frame = int(segment.start); frame < int(segment.end); ++frame) {
    double value = 0;
    std::string error;
    if (!curve.getValueChecked(frame, value, error) || !std::isfinite(value)) {
      failing = frame;
      break;
    }
    minimum = frame == int(segment.start) ? value : std::min(minimum, value);
    maximum = frame == int(segment.start) ? value : std::max(maximum, value);
  }
  return QJsonObject{{"start_frame", int(segment.start)},
                     {"end_frame", int(segment.end) - 1},
                     {"minimum", minimum},
                     {"maximum", maximum},
                     {"first_failing_frame", failing}};
}

QJsonObject keyDiagnostic(Document& document, const ExpressionCurveInfo* curve,
                          const TDoubleParam& prospective, int frame) {
  QJsonObject result{{"frame", frame}, {"status", "ok"}, {"message", ""}};
  if (!curve) return result;
  for (const ExpressionSegment& segment : curve->segments) {
    if (int(segment.start) != frame) continue;
    QString status = segment.status;
    QJsonValue sample;
    if (status == "ok" && !document.readOnly) {
      sample = sampled(prospective, segment, curve->cost);
      if (sample.isObject() &&
          !sample.toObject().value("first_failing_frame").isNull())
        status = "non_finite";
    }
    result["status"]      = status;
    result["message"]     = status == "non_finite" && segment.status == "ok"
                                ? QString(
                                      "The expression has no finite value at a "
                                      "frame of its segment.")
                                : segment.message;
    // A file segment (E3) has no text.
    if (!segment.text.empty())
      result["native_text"] = QString::fromStdString(segment.text);
    result["references"]  = referenceRows(document, segment);
    result["position"]    = segment.position < 0
                                ? QJsonValue()
                                : QJsonObject{{"start", segment.position},
                                              {"end", segment.position}};
    result["cycle_path"]  = pathRows(document, curve->cyclePath);
    result["sampled"]     = sample;
    result["depth"]       = std::min(curve->depth, 64);
    result["cost"]        = int(std::min(curve->cost, MaxExpressionCost));
    return result;
  }
  return result;
}

QJsonValue expressionValidate(Context& context, const QJsonObject& params) {
  Document& document   = readDocument(context, params);
  TStageObject* object = document.object(requiredString(params, "object_id"));
  const int channel    = readChannel(params);
  if (!expressionChannel(channel))
    throw Error("unsupported_interpolation",
                "Expression keys are admitted on x, y, rotation and the "
                "scales of stage channels only.",
                {{"reason", "expression_target"}});
  TDoubleParam* curve   = object->getParam(TStageObject::Channel(channel));
  const QJsonArray keys = bindExpressionKeys(document, params);
  const ExpressionKeys kinds{true, expressionUnits(channel),
                             document.curveData.get()};
  const AnimationKeyEdit edit = prepareAnimationKeyEdit(
      *curve, keys, stageChannelCyclePolicy(channel), kinds);
  TDoubleParamP prospective(new TDoubleParam(*curve));
  applyAnimationKeyEdit(*prospective, edit);
  const ExpressionCurveId id{object, channel};
  const ExpressionGraph graph(*document.scene->getXsheet(),
                              {{id, prospective.getPointer()}});
  QJsonArray diagnostics;
  bool valid = true;
  for (const QJsonValue& key : keys) {
    const int frame = key.toObject().value("frame").toInt();
    const QJsonObject diagnostic =
        keyDiagnostic(document, graph.curveOf(id), *prospective, frame);
    valid = valid && diagnostic.value("status") == "ok";
    diagnostics.append(diagnostic);
  }
  if (graph.expressionCurveCount() > MaxExpressionCurves) valid = false;
  return QJsonObject{{"document_id", document.id},
                     {"revision", document.revisionText()},
                     {"valid", valid},
                     {"diagnostics", diagnostics},
                     {"reference_units", referenceUnits()}};
}

// ---- dependencies ---------------------------------------------------------

struct Focus final {
  QString kind;
  TStageObject* object = nullptr;
  int channel          = -1;
};

Focus readFocus(Document& document, const QJsonObject& params) {
  const QJsonObject target = params.value("target").toObject();
  Focus focus;
  focus.kind = requiredString(target, "kind");
  if (focus.kind == "object" || focus.kind == "channel")
    focus.object = document.object(requiredString(target, "object_id"));
  if (focus.kind == "channel") focus.channel = readChannel(target);
  if (focus.kind == "column") {
    TXshColumn* column = document.column(requiredString(target, "column_id"));
    focus.object       = document.scene->getXsheet()->getStageObject(
        TStageObjectId::ColumnId(columnIndex(document, column)));
  }
  return focus;
}

bool focusMatches(const Focus& focus, TStageObject* object, int channel) {
  if (focus.kind == "sheet") return true;
  if (object != focus.object) return false;
  return focus.kind != "channel" || channel == focus.channel;
}

int referencedChannel(const QString& name) {
  for (const auto& [key, value] : channelByName())
    if (key == name) return value;
  return -1;
}

QJsonObject curveRow(Document& document, const ExpressionCurveInfo& curve) {
  QJsonValue reason;
  for (const ExpressionSegment& segment : curve.segments)
    if (segment.status != "ok") {
      reason = segment.reason.isEmpty() ? segment.status : segment.reason;
      break;
    }
  return {{"object_id", document.idForObject(curve.id.object)},
          {"channel", expressionChannelName(curve.id.channel)},
          {"status", reason.isNull() ? "valid" : "invalid"},
          {"reason", reason},
          {"depth", std::min(curve.depth, 64)},
          {"cost", int(std::min(curve.cost, MaxExpressionCost))}};
}

QJsonValue expressionDependencies(Context& context, const QJsonObject& params) {
  Document& document      = readDocument(context, params);
  const Focus focus       = readFocus(document, params);
  const QString direction = requiredString(params, "direction");
  const bool outgoing     = direction != "incoming";
  const bool incoming     = direction != "outgoing";
  const int offset        = integerParam(params, "offset", 0, 65535, 0);
  const int limit = integerParam(params, "limit", 1, MaxDependencyEdges, 256);
  const ExpressionGraph graph(*document.scene->getXsheet());
  QJsonArray edges, curves;
  int total = 0;
  for (const ExpressionCurveInfo& curve : graph.curves()) {
    bool listed = focusMatches(focus, curve.id.object, curve.id.channel);
    for (const ExpressionSegment& segment : curve.segments)
      for (std::size_t r = 0; r < segment.targets.size(); ++r) {
        const ExpressionReference& ref = segment.scan.references[r];
        const bool from =
            outgoing && focusMatches(focus, curve.id.object, curve.id.channel);
        const bool to =
            incoming && focusMatches(focus, segment.targets[r],
                                     referencedChannel(ref.channel));
        if (!from && !to) continue;
        listed = true;
        if (total++ < offset || edges.size() >= limit) continue;
        QJsonObject target = referenceRow(document, ref, segment.targets[r]);
        target.remove("token");
        target.remove("frame_argument");
        edges.append(QJsonObject{
            {"from",
             QJsonObject{{"object_id", document.idForObject(curve.id.object)},
                         {"channel", expressionChannelName(curve.id.channel)},
                         {"frame", int(segment.start)}}},
            {"to", target},
            {"token", ref.nativeToken()}});
      }
    if (listed && curves.size() < MaxExpressionCurves)
      curves.append(curveRow(document, curve));
  }
  const int next = offset + edges.size();
  return QJsonObject{
      {"document_id", document.id},
      {"revision", document.revisionText()},
      {"edges", edges},
      {"curves", curves},
      {"ignored", QJsonArray()},
      {"complete", true},
      {"total", total},
      {"next_offset", next < total ? QJsonValue(next) : QJsonValue()}};
}

QJsonObject channelEnum() {
  return enumSchema({"x", "y", "z", "rotation", "scale_x", "scale_y", "scale",
                     "path_position"});
}

}  // namespace

QJsonArray expressionOperations() {
  const QJsonObject handle{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  const QJsonObject document{{"document_id", handle},
                             {"expected_revision", handle}};
  QJsonArray catalog;
  catalog.append(operation(
      "expression.validate",
      "Dry-run animation.set_keys keys on one stage channel: one diagnostic "
      "per key with status, native text, references, cycle path, depth, "
      "cost and the values checked at every integer frame of each "
      "expression segment. Nothing changes. $name in a text is replaced by "
      "the object bindings names.",
      merge(document, {{"object_id", handle},
                       {"sheet_path", sheetPathSchema()},
                       {"channel", channelEnum()},
                       {"keys", QJsonObject{{"type", "array"},
                                            {"minItems", 1},
                                            {"maxItems", 10000},
                                            {"items", animationKeySchema()}}},
                       {"bindings", expressionBindingsSchema()}}),
      {"document_id", "expected_revision", "object_id", "channel", "keys"}));
  const QJsonObject target{
      {"type", "object"},
      {"additionalProperties", false},
      {"properties", QJsonObject{{"kind", enumSchema({"sheet", "object",
                                                      "column", "channel"})},
                                 {"object_id", handle},
                                 {"column_id", handle},
                                 {"channel", channelEnum()}}},
      {"required", QJsonArray{"kind"}}};
  catalog.append(operation(
      "expression.dependencies",
      "Report the expression references of the sheet, an object, a column "
      "or one channel: edges from each expression curve to the channel its "
      "text names, with the native token, and the status, depth and cost of "
      "each expression curve. Paged by offset and limit.",
      merge(document,
            {{"target", target},
             {"sheet_path", sheetPathSchema()},
             {"direction", enumSchema({"incoming", "outgoing", "both"})},
             {"offset", integerSchema(0, 65535)},
             {"limit", integerSchema(1, MaxDependencyEdges)}}),
      {"document_id", "expected_revision", "target", "direction"}));
  addExpressionEditOperations(catalog);
  return catalog;
}

QJsonValue executeExpression(Context& context, const QString& method,
                             const QJsonObject& params) {
  if (method == "expression.validate")
    return expressionValidate(context, params);
  if (method == "expression.dependencies")
    return expressionDependencies(context, params);
  if (method == "expression.bake" || method == "expression.rebind")
    return executeExpressionEdit(context, method, params);
  throw Error("unknown_method", "Unknown expression operation: " + method);
}

}  // namespace GroundzeroAutomation
