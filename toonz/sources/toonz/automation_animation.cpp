#include "automation_animation.h"
#include "automation.h"
#include "automation_curve_data.h"

#include "tdoubleparam.h"
#include "texpression.h"
#include "toonz/tstageobject.h"

#include <QDir>
#include <QJsonObject>
#include <QMap>
#include <QSet>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace GroundzeroAutomation {

CyclePolicy stageChannelCyclePolicy(int channel) {
  return channel >= 0 && channel < TStageObject::T_ChannelCount &&
                 channel != TStageObject::T_Path
             ? CyclePolicy::Allow
             : CyclePolicy::Refuse;
}
std::string expressionNativeUnit(const QString& unit) {
  static const QMap<QString, std::string> names{
      {"inch", "inch"},       {"cm", "cm"},     {"mm", "mm"},
      {"degree", "\xc2\xb0"}, {"percent", "%"}, {"factor", "*"}};
  return names.value(unit);
}

QString expressionApiUnit(const std::string& native) {
  static const std::map<std::string, QString> names{
      {"inch", "inch"},
      {"in", "inch"},
      {"\"", "inch"},
      {"''", "inch"},
      {"cm", "cm"},
      {"mm", "mm"},
      {"%", "percent"},
      {"\xc2\xb0", "degree"},
      {"*", "factor"}};
  const auto found = names.find(native);
  return found == names.end() ? QString::fromStdString(native) : found->second;
}

namespace {

constexpr int MaxAnimationFrame    = 1000000;
constexpr int MaxAnimationKeys     = 10000;
constexpr double MaxAnimationValue = 1000000;
constexpr double MaxCycleFolds     = 2000000;

enum class IncomingKind { None, Speed, Ease };

struct ProposedKey final {
  TDoubleKeyframe native;
  IncomingKind incoming = IncomingKind::None;
};

[[noreturn]] void invalid(const QString& message, double frame,
                          const QString& field) {
  throw Error("invalid_argument", message,
              {{"frame", frame}, {"field", field}});
}

[[noreturn]] void refuse(const QString& reason, const QString& message,
                         double frame, const QString& field) {
  throw Error("invalid_argument", message,
              {{"frame", frame}, {"field", field}, {"reason", reason}});
}

double number(const QJsonObject& object, const QString& field, double minimum,
              double maximum, double frame) {
  const auto value    = object.value(field);
  const double result = value.toDouble();
  if (!value.isDouble() || !std::isfinite(result) || result < minimum ||
      result > maximum)
    invalid("Expected a finite number within the declared bounds.", frame,
            field);
  return result;
}

void fields(const QJsonObject& object, const QStringList& allowed, double frame,
            const QString& owner) {
  for (auto item = object.begin(); item != object.end(); ++item)
    if (!allowed.contains(item.key()))
      invalid("The record contains an inapplicable field.", frame,
              owner + item.key());
}

QJsonObject record(const QJsonValue& value, double frame,
                   const QString& field) {
  if (!value.isObject()) invalid("Expected an object.", frame, field);
  return value.toObject();
}

IncomingKind controlKind(TDoubleKeyframe::Type type) {
  if (type == TDoubleKeyframe::SpeedInOut) return IncomingKind::Speed;
  if (type == TDoubleKeyframe::EaseInOut) return IncomingKind::Ease;
  return IncomingKind::None;
}

TPointD speed(const QJsonObject& object, double frame, bool incoming) {
  fields(object,
         incoming ? QStringList{"kind", "frame_delta", "value_delta"}
                  : QStringList{"frame_delta", "value_delta"},
         frame, incoming ? "incoming." : "outgoing.");
  return {number(object, "frame_delta", incoming ? -MaxAnimationFrame : 0,
                 incoming ? 0 : MaxAnimationFrame, frame),
          number(object, "value_delta", -MaxAnimationValue, MaxAnimationValue,
                 frame)};
}

IncomingKind incomingControl(const QJsonObject& object, TDoubleKeyframe& key) {
  const auto value = object.value("incoming");
  if (value.isUndefined()) return IncomingKind::None;
  const auto incoming = record(value, key.m_frame, "incoming");
  const auto kind     = incoming.value("kind").toString();
  if (kind == "none") {
    fields(incoming, {"kind"}, key.m_frame, "incoming.");
    return IncomingKind::None;
  }
  if (kind == "speed") {
    key.m_speedIn = speed(incoming, key.m_frame, true);
    return IncomingKind::Speed;
  }
  if (kind == "ease") {
    fields(incoming, {"kind", "frames"}, key.m_frame, "incoming.");
    key.m_speedIn.x =
        -number(incoming, "frames", 0, MaxAnimationFrame, key.m_frame);
    return IncomingKind::Ease;
  }
  invalid("Incoming kind must be none, speed or ease.", key.m_frame,
          "incoming.kind");
}

void outgoingControl(const QJsonObject& object, TDoubleKeyframe& key) {
  const auto value = object.value("outgoing");
  if (controlKind(key.m_type) == IncomingKind::None) {
    if (!value.isUndefined())
      invalid("Constant and linear keys have no outgoing control.", key.m_frame,
              "outgoing");
    return;
  }
  const auto outgoing = record(value, key.m_frame, "outgoing");
  if (key.m_type == TDoubleKeyframe::SpeedInOut) {
    key.m_speedOut = speed(outgoing, key.m_frame, false);
    return;
  }
  fields(outgoing, {"frames"}, key.m_frame, "outgoing.");
  key.m_speedOut.x =
      number(outgoing, "frames", 0, MaxAnimationFrame, key.m_frame);
}

TDoubleKeyframe::Type interpolation(const QJsonObject& object, double frame) {
  const QString value = object.value("interpolation").toString();
  static const std::map<QString, TDoubleKeyframe::Type> types{
      {"constant", TDoubleKeyframe::Constant},
      {"linear", TDoubleKeyframe::Linear},
      {"ease_in_out", TDoubleKeyframe::EaseInOut},
      {"speed_in_out", TDoubleKeyframe::SpeedInOut},
      {"expression", TDoubleKeyframe::Expression},
      {"similar_shape", TDoubleKeyframe::SimilarShape},
      {"file", TDoubleKeyframe::File}};
  const auto found = types.find(value);
  if (found == types.end())
    invalid("Interpolation is not in the supported native profile.", frame,
            "interpolation");
  return found->second;
}

bool expressionKind(TDoubleKeyframe::Type type) {
  return type == TDoubleKeyframe::Expression ||
         type == TDoubleKeyframe::SimilarShape;
}

[[noreturn]] void misshapen(double frame, const QString& field) {
  throw Error("invalid_params",
              "The key record does not fit its interpolation.",
              {{"frame", frame}, {"field", field}});
}

bool sameFields(const QJsonObject& object, QStringList expected) {
  QStringList present = object.keys();
  present.sort();
  expected.sort();
  return present == expected;
}

// The fields of each interpolation, as the input schema's per-kind key
// records once listed them: a field of another kind or a missing one is
// invalid_params naming the field, whatever the listing's shape.
void requireKeyShape(const QJsonObject& object, double frame) {
  struct Shape {
    QStringList allowed, required, outgoing, expression, expressionRequired;
  };
  const QStringList common{"frame", "interpolation", "step", "incoming"};
  static const std::map<QString, Shape> shapes{
      {"constant", {common + QStringList{"value"}, {"value"}, {}, {}, {}}},
      {"linear", {common + QStringList{"value"}, {"value"}, {}, {}, {}}},
      {"speed_in_out",
       {common + QStringList{"value", "outgoing"},
        {"value", "outgoing"},
        {"frame_delta", "value_delta"},
        {},
        {}}},
      {"ease_in_out",
       {common + QStringList{"value", "outgoing"},
        {"value", "outgoing"},
        {"frames"},
        {},
        {}}},
      {"expression",
       {common + QStringList{"expression"},
        {"expression"},
        {},
        {"text", "unit", "language"},
        {"text", "unit"}}},
      {"similar_shape",
       {common + QStringList{"value", "expression", "offset_frames"},
        {"value", "expression", "offset_frames"},
        {},
        {"text", "language"},
        {"text"}}},
      {"file", {common + QStringList{"file"}, {"file"}, {}, {}, {}}}};
  const auto found = shapes.find(object.value("interpolation").toString());
  if (found == shapes.end()) return;
  const Shape& shape = found->second;
  for (const QString& field : object.keys())
    if (!shape.allowed.contains(field)) misshapen(frame, field);
  for (const QString& field : shape.required)
    if (!object.contains(field)) misshapen(frame, field);
  if (found->first == "file" &&
      (!object.value("file").isObject() ||
       !sameFields(object.value("file").toObject(),
                   {"curve_data_id", "field", "unit"})))
    misshapen(frame, "file");
  if (!shape.outgoing.isEmpty() &&
      (!object.value("outgoing").isObject() ||
       !sameFields(object.value("outgoing").toObject(), shape.outgoing)))
    misshapen(frame, "outgoing");
  if (shape.expression.isEmpty()) return;
  const QJsonObject expression = object.value("expression").toObject();
  if (!object.value("expression").isObject()) misshapen(frame, "expression");
  for (const QString& field : expression.keys())
    if (!shape.expression.contains(field))
      misshapen(frame, "expression." + field);
  for (const QString& field : shape.expressionRequired)
    if (!expression.contains(field)) misshapen(frame, "expression." + field);
}

// The text, unit and offset of an expression or similar-shape record.
void readExpression(const QJsonObject& object, TDoubleKeyframe& key,
                    const ExpressionKeys& expressions) {
  if (!expressions.admitted)
    throw Error("unsupported_interpolation",
                "Expression and similar-shape keys are admitted on x, y, "
                "rotation and the scales of stage base channels only.",
                {{"frame", key.m_frame},
                 {"field", "interpolation"},
                 {"reason", "expression_target"}});
  const QJsonObject expression = object.value("expression").toObject();
  if (expression.contains("language") &&
      expression.value("language") != "native")
    misshapen(key.m_frame, "expression.language");
  if (!expression.value("text").isString())
    misshapen(key.m_frame, "expression.text");
  key.m_expressionText = expression.value("text").toString().toStdString();
  if (key.m_type == TDoubleKeyframe::SimilarShape) {
    const double offset =
        number(object, "offset_frames", -10000, 10000, key.m_frame);
    if (offset != std::floor(offset))
      invalid("offset_frames must be an integer.", key.m_frame,
              "offset_frames");
    key.m_similarShapeOffset = offset;
    // The key records the channel's first unit, which cycle() inside its text
    // converts with, so it reads the same after a reload whatever length unit
    // the user prefers (W6E-7).
    if (!expressions.units.isEmpty())
      key.m_unitName = expressionNativeUnit(expressions.units.first());
    return;
  }
  const QString unit = expression.value("unit").toString();
  key.m_unitName     = expressionNativeUnit(unit);
  if (key.m_unitName.empty() || !expressions.units.contains(unit))
    throw Error("invalid_unit",
                "This channel's expression keys take one of the units "
                "animation.channels lists in expression_units.",
                {{"frame", key.m_frame},
                 {"field", "expression.unit"},
                 {"units", QJsonArray::fromStringList(expressions.units)}});
}

// The curve data, field and unit of a file record (E3): the native key
// names the worker's canonical copy, never a caller's path.
void readFileKey(const QJsonObject& object, TDoubleKeyframe& key,
                 const ExpressionKeys& expressions) {
  if (!expressions.admitted || !expressions.curveData)
    throw Error("unsupported_interpolation",
                "File keys are admitted on x, y, rotation and the scales of "
                "stage base channels only.",
                {{"frame", key.m_frame},
                 {"field", "interpolation"},
                 {"reason", "expression_target"}});
  const QJsonObject file      = object.value("file").toObject();
  const QString id            = file.value("curve_data_id").toString();
  const CurveDataset* dataset = expressions.curveData->byId(id);
  if (!dataset)
    throw Error("invalid_handle", "No curve data of this document has that id.",
                {{"frame", key.m_frame},
                 {"field", "file.curve_data_id"},
                 {"curve_data_id", id}});
  const double field =
      number(file, "field", 0, MaxCurveDataFields - 1, key.m_frame);
  if (field != std::floor(field) || field >= dataset->fields)
    invalid("file.field must name a field of the curve data.", key.m_frame,
            "file.field");
  const QString unit = file.value("unit").toString();
  key.m_unitName     = expressionNativeUnit(unit);
  if (key.m_unitName.empty() || !expressions.units.contains(unit))
    throw Error("invalid_unit",
                "This channel's file keys take one of the units "
                "animation.channels lists in expression_units.",
                {{"frame", key.m_frame},
                 {"field", "file.unit"},
                 {"units", QJsonArray::fromStringList(expressions.units)}});
  key.m_fileParams.m_path       = TFilePath(dataset->path.toStdWString());
  key.m_fileParams.m_fieldIndex = static_cast<int>(field);
}

ProposedKey proposedKey(const QJsonValue& value,
                        const ExpressionKeys& expressions) {
  const auto object  = record(value, -1, "keys");
  const double frame = number(object, "frame", 0, MaxAnimationFrame, -1);
  if (frame != std::floor(frame))
    invalid("Key frames must be integers.", frame, "frame");
  requireKeyShape(object, frame);
  fields(object,
         {"frame", "value", "interpolation", "step", "incoming", "outgoing",
          "expression", "offset_frames", "file"},
         frame, "");
  ProposedKey result;
  auto& key        = result.native;
  key.m_frame      = frame;
  key.m_type       = interpolation(object, frame);
  key.m_value      = key.m_type == TDoubleKeyframe::Expression ||
                             key.m_type == TDoubleKeyframe::File
                         ? 0
                         : number(object, "value", -MaxAnimationValue,
                                  MaxAnimationValue, frame);
  key.m_isKeyframe = true;
  if (expressionKind(key.m_type)) readExpression(object, key, expressions);
  if (key.m_type == TDoubleKeyframe::File)
    readFileKey(object, key, expressions);
  if (object.contains("step")) {
    const double step = number(object, "step", 1, 1000, frame);
    if (step != std::floor(step))
      invalid("Step must be an integer.", frame, "step");
    key.m_step = static_cast<int>(step);
  }
  result.incoming = incomingControl(object, key);
  outgoingControl(object, key);
  key.m_linkedHandles = controlKind(key.m_type) == IncomingKind::None &&
                        result.incoming == IncomingKind::None;
  return result;
}

bool supportedType(TDoubleKeyframe::Type type) {
  return type == TDoubleKeyframe::Linear || type == TDoubleKeyframe::Constant ||
         type == TDoubleKeyframe::EaseInOut ||
         type == TDoubleKeyframe::SpeedInOut;
}

// A file key names a canonical copy of the document's curve data.
bool admittedFileKey(const TDoubleKeyframe& key,
                     const ExpressionKeys& expressions) {
  if (key.m_type != TDoubleKeyframe::File || !expressions.admitted ||
      !expressions.curveData)
    return false;
  const CurveDataset* dataset = expressions.curveData->byPath(
      QDir::cleanPath(key.m_fileParams.m_path.getQString()));
  return dataset && key.m_fileParams.m_fieldIndex >= 0 &&
         key.m_fileParams.m_fieldIndex < dataset->fields;
}

void validateNativeKey(const TDoubleKeyframe& key,
                       const ExpressionKeys& expressions) {
  const bool expression = expressionKind(key.m_type);
  const bool file       = admittedFileKey(key, expressions);
  if (!supportedType(key.m_type) && !(expression && expressions.admitted) &&
      !file)
    throw Error("unsupported_interpolation",
                "The curve contains an unsupported key.",
                {{"frame", key.m_frame}});
  if (expression && TExpression::isSeExprText(key.m_expressionText))
    throw Error("unsupported_interpolation", "SeExpr keys are read only.",
                {{"frame", key.m_frame}, {"reason", "seexpr"}});
  const bool controls = controlKind(key.m_type) != IncomingKind::None ||
                        controlKind(key.m_prevType) != IncomingKind::None;
  if (controls && key.m_linkedHandles)
    throw Error("unsupported_interpolation",
                "Linked rich controls are not writable.",
                {{"frame", key.m_frame}});
  if ((!expression && !key.m_expressionText.empty()) ||
      (!file && !key.m_fileParams.m_path.isEmpty()))
    throw Error("unsupported_interpolation",
                "The curve contains external key metadata.");
}

void validateNumbers(const TDoubleKeyframe& key) {
  const std::array<double, 6> values{key.m_frame,      key.m_value,
                                     key.m_speedIn.x,  key.m_speedIn.y,
                                     key.m_speedOut.x, key.m_speedOut.y};
  for (const double value : values)
    if (!std::isfinite(value) || std::abs(value) > MaxAnimationValue)
      invalid("Native key or control exceeds finite profile bounds.",
              key.m_frame, "key");
  if (key.m_frame < 0 || key.m_frame != std::floor(key.m_frame))
    invalid("Native key frames must be nonnegative integers.", key.m_frame,
            "frame");
  if (key.m_step < 1 || key.m_step > 1000)
    invalid("Native step is outside 1 through 1000.", key.m_frame, "step");
}

bool controlsFit(const TDoubleKeyframe& first, const TDoubleKeyframe& last,
                 double span) {
  return first.m_speedOut.x >= 0 && first.m_speedOut.x <= span &&
         last.m_speedIn.x <= 0 && last.m_speedIn.x >= -span;
}

void validateInterval(const TDoubleKeyframe& first,
                      const TDoubleKeyframe& last) {
  const double span = last.m_frame - first.m_frame;
  if (span <= 0)
    invalid("Keys must be strictly ordered.", first.m_frame, "frame");
  if (controlKind(first.m_type) == IncomingKind::None) return;
  if (!controlsFit(first, last, span))
    invalid("A control extends beyond its native segment.", first.m_frame,
            "controls");
  if (first.m_type == TDoubleKeyframe::EaseInOut &&
      first.m_speedOut.x - last.m_speedIn.x > span)
    invalid("Ease durations overlap within their segment.", first.m_frame,
            "controls");
}

void validateCurve(const TDoubleParam& curve,
                   CyclePolicy policy                = CyclePolicy::Refuse,
                   const ExpressionKeys& expressions = {}) {
  if (policy == CyclePolicy::Refuse && curve.isCycleEnabled())
    throw Error("unsupported_interpolation",
                "Cyclic curve editing is not qualified.");
  if (curve.getKeyframeCount() > MaxAnimationKeys)
    throw Error("resource_limit", "A channel may contain at most 10000 keys.");
  for (int index = 0; index < curve.getKeyframeCount(); ++index) {
    const auto& key = curve.getKeyframe(index);
    validateNativeKey(key, expressions);
    validateNumbers(key);
    if (index > 0) validateInterval(curve.getKeyframe(index - 1), key);
  }
}

bool sameControl(const TPointD& left, const TPointD& right, IncomingKind kind) {
  if (kind == IncomingKind::None) return true;
  if (kind == IncomingKind::Ease) return left.x == right.x;
  return left == right;
}

bool sameControls(const TDoubleKeyframe& left, const TDoubleKeyframe& right) {
  const auto incoming = controlKind(right.m_prevType);
  const auto outgoing = controlKind(right.m_type);
  if (incoming == IncomingKind::None && outgoing == IncomingKind::None)
    return true;
  return left.m_linkedHandles == right.m_linkedHandles &&
         sameControl(left.m_speedIn, right.m_speedIn, incoming) &&
         sameControl(left.m_speedOut, right.m_speedOut, outgoing);
}

bool sameExpression(const TDoubleKeyframe& left, const TDoubleKeyframe& right) {
  if (left.m_type == TDoubleKeyframe::File)
    return left.m_fileParams.m_path == right.m_fileParams.m_path &&
           left.m_fileParams.m_fieldIndex == right.m_fileParams.m_fieldIndex &&
           left.m_unitName == right.m_unitName;
  if (!expressionKind(left.m_type)) return true;
  return left.m_expressionText == right.m_expressionText &&
         left.m_unitName == right.m_unitName &&
         left.m_similarShapeOffset == right.m_similarShapeOffset;
}

bool sameKey(const TDoubleKeyframe& left, const TDoubleKeyframe& right) {
  return left.m_frame == right.m_frame && left.m_value == right.m_value &&
         sameExpression(left, right) && left.m_type == right.m_type &&
         left.m_step == right.m_step &&
         controlKind(left.m_prevType) == controlKind(right.m_prevType) &&
         sameControls(left, right);
}

const TDoubleKeyframe& exactKey(const TDoubleParam& curve, double frame) {
  const int index = curve.getClosestKeyframe(frame);
  if (index < 0 || curve.keyframeIndexToFrame(index) != frame)
    throw Error("native_error", "A prepared curve lost an expected key.",
                {{"frame", frame}});
  // getKeyframeAt returns shared scratch storage, which cannot compare two
  // curves.
  return curve.getKeyframe(index);
}

void validateTransition(const TDoubleParam& original, const TDoubleParam& next,
                        const QSet<int>& replaced, bool deleting = false) {
  for (int index = 0; index < next.getKeyframeCount(); ++index) {
    const auto& key = next.getKeyframe(index);
    if (replaced.contains(static_cast<int>(key.m_frame))) continue;
    if (deleting && index == 0) continue;
    const auto& before = exactKey(original, key.m_frame);
    if (controlKind(before.m_prevType) != controlKind(key.m_prevType))
      refuse("incoming_kind_changed",
             "Supply this end key's incoming control when changing its "
             "segment kind.",
             key.m_frame, "incoming");
  }
}

std::vector<ProposedKey> prepareRecords(TDoubleParam& prospective,
                                        const QJsonArray& keys,
                                        QSet<int>& replaced,
                                        const ExpressionKeys& expressions) {
  std::vector<ProposedKey> parsed;
  for (const auto& value : keys) {
    auto proposed   = proposedKey(value, expressions);
    const int frame = static_cast<int>(proposed.native.m_frame);
    if (replaced.contains(frame))
      invalid("Key frames must be unique.", frame, "frame");
    replaced.insert(frame);
    prospective.setKeyframe(proposed.native);
    parsed.push_back(proposed);
  }
  return parsed;
}

QJsonObject speedJson(const TPointD& value) {
  return {{"frame_delta", value.x}, {"value_delta", value.y}};
}

QJsonObject incomingJson(const TDoubleKeyframe& key) {
  const auto kind = controlKind(key.m_prevType);
  if (kind == IncomingKind::Ease)
    return {{"kind", "ease"}, {"frames", -key.m_speedIn.x}};
  if (kind == IncomingKind::Speed) {
    auto result = speedJson(key.m_speedIn);
    result.insert("kind", "speed");
    return result;
  }
  return {{"kind", "none"}};
}

QString interpolationName(TDoubleKeyframe::Type type) {
  switch (type) {
  case TDoubleKeyframe::Constant:
    return "constant";
  case TDoubleKeyframe::Linear:
    return "linear";
  case TDoubleKeyframe::EaseInOut:
    return "ease_in_out";
  case TDoubleKeyframe::SpeedInOut:
    return "speed_in_out";
  case TDoubleKeyframe::Expression:
    return "expression";
  case TDoubleKeyframe::SimilarShape:
    return "similar_shape";
  case TDoubleKeyframe::File:
    return "file";
  default:
    return "unsupported";
  }
}

QJsonObject keyJson(const TDoubleKeyframe& key,
                    const ExpressionKeys& admitted) {
  const bool expressions = admitted.admitted;
  const bool file        = admittedFileKey(key, admitted);
  QJsonObject result{{"frame", key.m_frame},
                     {"value", key.m_value},
                     {"step", key.m_step},
                     {"linked_handles", key.m_linkedHandles}};
  const bool previous =
      key.m_prevType == TDoubleKeyframe::None ||
      supportedType(key.m_prevType) ||
      (expressions && (expressionKind(key.m_prevType) ||
                       key.m_prevType == TDoubleKeyframe::File));
  const bool reported = supportedType(key.m_type) || file ||
                        (expressions && expressionKind(key.m_type));
  if (!reported || !previous) {
    result.insert("interpolation", "unsupported");
    result.insert("native_type", int(key.m_type));
    result.insert("speed_in", speedJson(key.m_speedIn));
    result.insert("speed_out", speedJson(key.m_speedOut));
    return result;
  }
  result.insert("interpolation", interpolationName(key.m_type));
  result.insert("incoming", incomingJson(key));
  if (key.m_type == TDoubleKeyframe::Expression) {
    result.remove("value");
    result.insert(
        "expression",
        QJsonObject{{"text", QString::fromStdString(key.m_expressionText)},
                    {"unit", expressionApiUnit(key.m_unitName)}});
  }
  if (file) {
    result.remove("value");
    const CurveDataset* dataset = admitted.curveData->byPath(
        QDir::cleanPath(key.m_fileParams.m_path.getQString()));
    result.insert(
        "file", QJsonObject{{"curve_data_id", dataset->id},
                            {"field", key.m_fileParams.m_fieldIndex},
                            {"field_number", key.m_fileParams.m_fieldIndex + 1},
                            {"unit", expressionApiUnit(key.m_unitName)}});
  }
  if (key.m_type == TDoubleKeyframe::SimilarShape) {
    result.insert(
        "expression",
        QJsonObject{{"text", QString::fromStdString(key.m_expressionText)}});
    result.insert("offset_frames", key.m_similarShapeOffset);
  }
  if (key.m_type == TDoubleKeyframe::SpeedInOut)
    result.insert("outgoing", speedJson(key.m_speedOut));
  if (key.m_type == TDoubleKeyframe::EaseInOut)
    result.insert("outgoing", QJsonObject{{"frames", key.m_speedOut.x}});
  return result;
}

void validateWholeCurve(const TDoubleParam& curve, bool writable) {
  if (writable && curve.isEditorLocked())
    throw Error("locked", "The destination animation channel is locked.");
  validateCurve(curve, CyclePolicy::Allow);
  for (int index = 0; index < curve.getKeyframeCount(); ++index) {
    const double offset = curve.getKeyframe(index).m_similarShapeOffset;
    if (!std::isfinite(offset))
      throw Error("invalid_params",
                  "Stored inactive key metadata must remain finite.");
  }
  const double value = curve.getDefaultValue();
  if (!std::isfinite(value) || std::abs(value) > MaxAnimationValue)
    throw Error("invalid_params",
                "The curve default value exceeds finite profile bounds.");
}

bool sameStoredControls(const TDoubleKeyframe& left,
                        const TDoubleKeyframe& right) {
  return left.m_speedIn == right.m_speedIn &&
         left.m_speedOut == right.m_speedOut &&
         left.m_linkedHandles == right.m_linkedHandles &&
         left.m_expressionText == right.m_expressionText &&
         left.m_fileParams.m_fieldIndex == right.m_fileParams.m_fieldIndex &&
         left.m_unitName == right.m_unitName &&
         left.m_similarShapeOffset == right.m_similarShapeOffset;
}

bool sameStoredKey(const TDoubleKeyframe& left, const TDoubleKeyframe& right) {
  return left.m_frame == right.m_frame && left.m_value == right.m_value &&
         left.m_type == right.m_type && left.m_prevType == right.m_prevType &&
         left.m_isKeyframe == right.m_isKeyframe &&
         left.m_step == right.m_step && sameStoredControls(left, right);
}

bool matchesCurveEdit(const TDoubleParam& curve,
                      const AnimationCurveEdit& edit) {
  if (curve.getDefaultValue() != edit.defaultValue ||
      curve.isCycleEnabled() != edit.cycle ||
      curve.getKeyframeCount() != static_cast<int>(edit.keys.size()))
    return false;
  for (int index = 0; index < curve.getKeyframeCount(); ++index)
    if (!sameStoredKey(curve.getKeyframe(index), edit.keys[index]))
      return false;
  return true;
}

void validateCurveEdit(const TDoubleParam& destination,
                       AnimationCurveEdit& edit) {
  TDoubleParamP prospective(new TDoubleParam(destination));
  applyAnimationCurveEdit(*prospective, edit);
  validateWholeCurve(*prospective, false);
  if (!matchesCurveEdit(*prospective, edit))
    throw Error("invalid_params",
                "Native curve replacement would alter stored key metadata.");
  edit.changed = !matchesCurveEdit(destination, edit);
}

qint64 mappingInteger(const QJsonObject& object, const QString& field,
                      int minimum, int maximum) {
  const auto value    = object.value(field);
  const double number = value.toDouble();
  if (!value.isDouble() || !std::isfinite(number) ||
      number != std::floor(number) || number < minimum || number > maximum)
    throw Error("invalid_params", "Time mapping requires a bounded integer.",
                {{"field", field}});
  return static_cast<qint64>(number);
}

struct TimeMapping final {
  qint64 origin;
  qint64 shift;
  qint64 numerator;
  qint64 denominator;
};

TimeMapping readTimeMapping(const QJsonObject& mapping) {
  const auto scale = mapping.value("scale").toObject();
  return {mappingInteger(mapping, "origin_frame", 0, MaxAnimationFrame),
          mappingInteger(mapping, "shift_frames", -MaxAnimationFrame,
                         MaxAnimationFrame),
          mappingInteger(scale, "numerator", 1, MaxAnimationFrame),
          mappingInteger(scale, "denominator", 1, MaxAnimationFrame)};
}

qint64 scaleExactly(qint64 value, const TimeMapping& mapping) {
  const qint64 product = value * mapping.numerator;
  if (product % mapping.denominator != 0)
    throw Error("invalid_params",
                "Time mapping produces a nonintegral key time or step; "
                "bake_policy bake samples the curve instead.",
                {{"reason", "inexact_map"}});
  return product / mapping.denominator;
}

TDoubleKeyframe retimedKey(TDoubleKeyframe key, const TimeMapping& mapping) {
  const qint64 frame =
      mapping.origin + mapping.shift +
      scaleExactly(static_cast<qint64>(key.m_frame) - mapping.origin, mapping);
  if (frame < 0 || frame > MaxAnimationFrame)
    throw Error("invalid_params",
                "Retimed key lies outside the supported frame range.");
  key.m_frame = static_cast<double>(frame);
  if (key.m_step > 1) {
    const qint64 step = scaleExactly(key.m_step, mapping);
    if (step < 2 || step > 1000)
      throw Error("invalid_params",
                  "Retimed quantized step must remain between 2 and 1000.");
    key.m_step = static_cast<int>(step);
  }
  const double ratio =
      static_cast<double>(mapping.numerator) / mapping.denominator;
  key.m_speedIn.x *= ratio;
  key.m_speedOut.x *= ratio;
  return key;
}

struct BreakdownRequest final {
  int frame;
  bool favoured;
  double favourPercent;
  double value;
};

BreakdownRequest readBreakdown(const QJsonObject& request) {
  const double frame = number(request, "frame", 0, MaxAnimationFrame, -1);
  if (frame != std::floor(frame))
    invalid("Breakdown frames must be integers.", frame, "frame");
  const bool favoured = request.contains("favour_percent");
  if (favoured == request.contains("value"))
    refuse("favour_percent_or_value",
           "Give exactly one of favour_percent and value.", frame,
           "favour_percent");
  BreakdownRequest result{static_cast<int>(frame), favoured, 0, 0};
  if (favoured)
    result.favourPercent = number(request, "favour_percent", -100, 200, frame);
  else
    result.value =
        number(request, "value", -MaxAnimationValue, MaxAnimationValue, frame);
  return result;
}

struct SplitSegment final {
  TDoubleKeyframe first;
  TDoubleKeyframe key;
  TDoubleKeyframe last;
};

// The editor's KeyframeSetter::createKeyframe for a key inside a segment. A
// speed segment is cut so the shape is kept; an ease segment gives the new key
// no ease and clamps its neighbours' eases to the new span (the editor clamps
// the wrong key's ease on the right side).
SplitSegment splitSegment(const TDoubleKeyframe& previous,
                          const TDoubleKeyframe& next, int frame) {
  SplitSegment split{previous, TDoubleKeyframe(frame, 0), next};
  auto& key        = split.key;
  key.m_isKeyframe = true;
  key.m_type       = previous.m_type;
  key.m_step       = previous.m_step;
  if (previous.m_type == TDoubleKeyframe::SpeedInOut) {
    splitSpeedInOutSegment(key, split.first, split.last);
  } else if (previous.m_type == TDoubleKeyframe::EaseInOut) {
    split.first.m_speedOut.x =
        std::min(split.first.m_speedOut.x, frame - previous.m_frame);
    split.last.m_speedIn.x =
        std::max(split.last.m_speedIn.x, frame - next.m_frame);
  }
  key.m_linkedHandles = controlKind(previous.m_type) == IncomingKind::None;
  return split;
}

// Validates a curve built by an edit, naming a handle that no longer fits its
// segment as a reason.
void validateProspective(const TDoubleParam& curve, CyclePolicy policy) {
  try {
    validateCurve(curve, policy);
  } catch (Error& error) {
    if (error.code == "invalid_argument" &&
        error.details.value("field") == "controls")
      error.details.insert("reason", "controls");
    throw;
  }
}

void requireWritable(const TDoubleParam& curve) {
  if (curve.isEditorLocked())
    throw Error("locked", "The animation channel is locked.");
}

std::vector<int> selectedIndices(const TDoubleParam& curve,
                                 const std::vector<int>& frames) {
  if (frames.empty() || frames.size() > MaxAnimationKeys)
    throw Error("resource_limit", "frames must name 1 through 10000 keys.");
  std::vector<int> result;
  QSet<int> seen;
  for (const int frame : frames) {
    if (!curve.isKeyframe(frame))
      throw Error("missing_key", "Every requested key must exist.",
                  {{"frame", frame}});
    if (seen.contains(frame))
      refuse("duplicate_frame", "frames must not repeat a key.", frame,
             "frames");
    seen.insert(frame);
    result.push_back(curve.getClosestKeyframe(frame));
  }
  std::sort(result.begin(), result.end());
  return result;
}

void requireOffsets(int frameOffset, double valueOffset) {
  if (std::abs(frameOffset) > MaxAnimationFrame)
    refuse("frame_out_of_range", "frame_offset leaves the frame range.", 0,
           "frame_offset");
  if (!std::isfinite(valueOffset) ||
      std::abs(valueOffset) > 2 * MaxAnimationValue)
    refuse("value_out_of_bounds", "value_offset leaves the bounds.", 0,
           "value_offset");
}

// The record shifted by the offsets, within the profile's frame and value
// bounds.
TDoubleKeyframe shifted(TDoubleKeyframe record, int frameOffset,
                        double valueOffset) {
  const double frame = record.m_frame + frameOffset;
  if (frame < 0 || frame > MaxAnimationFrame)
    refuse("frame_out_of_range", "A shifted key leaves the frame range.",
           record.m_frame, "frame_offset");
  record.m_frame = frame;
  record.m_value += valueOffset;
  if (!std::isfinite(record.m_value) ||
      std::abs(record.m_value) > MaxAnimationValue)
    refuse("value_out_of_bounds", "A shifted key leaves the value bounds.",
           frame, "value_offset");
  return record;
}

}  // namespace

AnimationKeyEdit prepareAnimationKeyEdit(const TDoubleParam& curve,
                                         const QJsonArray& keys,
                                         CyclePolicy policy,
                                         const ExpressionKeys& expressions) {
  requireWritable(curve);
  validateCurve(curve, policy, expressions);
  if (keys.isEmpty() || keys.size() > MaxAnimationKeys)
    throw Error("resource_limit", "keys must contain 1 through 10000 records.");
  TDoubleParamP prospective(new TDoubleParam(curve));
  QSet<int> replaced;
  const auto parsed = prepareRecords(*prospective, keys, replaced, expressions);
  validateTransition(curve, *prospective, replaced);
  AnimationKeyEdit result;
  for (const auto& proposed : parsed) {
    const auto& key = exactKey(*prospective, proposed.native.m_frame);
    if (controlKind(key.m_prevType) != proposed.incoming)
      invalid("Incoming kind must match the prospective preceding segment.",
              key.m_frame, "incoming");
    const bool changed = !curve.isKeyframe(key.m_frame) ||
                         !sameKey(exactKey(curve, key.m_frame), key);
    if (changed) result.keys.push_back(key);
  }
  validateCurve(*prospective, policy, expressions);
  result.changed = !result.keys.empty();
  std::sort(result.keys.begin(), result.keys.end());
  return result;
}

AnimationKeyEdit prepareAnimationBreakdown(const TDoubleParam& curve,
                                           const QJsonObject& request,
                                           CyclePolicy policy) {
  requireWritable(curve);
  validateCurve(curve, policy);
  const auto read = readBreakdown(request);
  if (curve.isKeyframe(read.frame))
    refuse("key_exists", "A key already exists at this frame.", read.frame,
           "frame");
  const int previousIndex = curve.getPrevKeyframe(read.frame);
  const int nextIndex     = curve.getNextKeyframe(read.frame);
  if (previousIndex < 0 || nextIndex < 0)
    refuse("outside_segment", "The frame must lie between two existing keys.",
           read.frame, "frame");
  if (curve.getKeyframeCount() >= MaxAnimationKeys)
    throw Error("resource_limit", "A channel may contain at most 10000 keys.");
  const auto& previous = curve.getKeyframe(previousIndex);
  const auto& next     = curve.getKeyframe(nextIndex);
  auto split           = splitSegment(previous, next, read.frame);
  split.key.m_value =
      read.favoured ? previous.m_value + (next.m_value - previous.m_value) *
                                             (read.favourPercent / 100.0)
                    : read.value;
  if (!std::isfinite(split.key.m_value) ||
      std::abs(split.key.m_value) > MaxAnimationValue)
    refuse("value_out_of_bounds", "The breakdown value leaves the bounds.",
           read.frame, "value");
  AnimationKeyEdit result;
  if (split.first.m_speedOut != previous.m_speedOut)
    result.keys.push_back(split.first);
  result.keys.push_back(split.key);
  if (split.last.m_speedIn != next.m_speedIn) result.keys.push_back(split.last);
  std::sort(result.keys.begin(), result.keys.end());
  TDoubleParamP prospective(new TDoubleParam(curve));
  applyAnimationKeyEdit(*prospective, result);
  validateProspective(*prospective, policy);
  validateTransition(curve, *prospective, {read.frame});
  result.changed = true;
  return result;
}

AnimationKeyEdit prepareAnimationKeyMove(const TDoubleParam& curve,
                                         const std::vector<int>& frames,
                                         int frameOffset, double valueOffset,
                                         CyclePolicy policy) {
  requireWritable(curve);
  validateCurve(curve, policy);
  const auto indices = selectedIndices(curve, frames);
  requireOffsets(frameOffset, valueOffset);
  AnimationKeyEdit result;
  if (frameOffset == 0 && valueOffset == 0) return result;
  QSet<int> oldFrames, newFrames;
  std::vector<double> order;
  for (int index = 0; index < curve.getKeyframeCount(); ++index) {
    auto record = curve.getKeyframe(index);
    if (std::binary_search(indices.begin(), indices.end(), index)) {
      oldFrames.insert(static_cast<int>(record.m_frame));
      record = shifted(record, frameOffset, valueOffset);
      newFrames.insert(static_cast<int>(record.m_frame));
      result.keys.push_back(record);
    }
    if (!order.empty() && record.m_frame <= order.back())
      refuse(record.m_frame == order.back() ? "key_exists" : "order_changed",
             "A moved key may not land on or cross another key.",
             record.m_frame, "frame_offset");
    order.push_back(record.m_frame);
  }
  for (const int frame : oldFrames)
    if (!newFrames.contains(frame)) result.deletedFrames.push_back(frame);
  std::sort(result.deletedFrames.begin(), result.deletedFrames.end());
  std::sort(result.keys.begin(), result.keys.end());
  TDoubleParamP prospective(new TDoubleParam(curve));
  applyAnimationKeyEdit(*prospective, result);
  validateProspective(*prospective, policy);
  validateTransition(curve, *prospective, newFrames);
  result.changed = true;
  return result;
}

AnimationKeyEdit prepareAnimationKeyDuplicate(const TDoubleParam& curve,
                                              const std::vector<int>& frames,
                                              int frameOffset,
                                              double valueOffset,
                                              CyclePolicy policy) {
  requireWritable(curve);
  validateCurve(curve, policy);
  const auto indices = selectedIndices(curve, frames);
  requireOffsets(frameOffset, valueOffset);
  AnimationKeyEdit result;
  QSet<int> created;
  std::map<int, IncomingKind> sourceKinds;
  for (const int index : indices) {
    const auto& source = curve.getKeyframe(index);
    auto record        = shifted(source, frameOffset, valueOffset);
    if (curve.isKeyframe(record.m_frame))
      refuse("key_exists", "A copy may not land on an existing key.",
             record.m_frame, "frame_offset");
    created.insert(static_cast<int>(record.m_frame));
    sourceKinds[static_cast<int>(record.m_frame)] =
        controlKind(source.m_prevType);
    result.keys.push_back(record);
  }
  TDoubleParamP prospective(new TDoubleParam(curve));
  applyAnimationKeyEdit(*prospective, result);
  validateProspective(*prospective, policy);
  validateTransition(curve, *prospective, created);
  for (const auto& [frame, kind] : sourceKinds)
    if (controlKind(exactKey(*prospective, frame).m_prevType) != kind)
      refuse("incoming_kind_changed",
             "A copy would change its incoming control kind; use "
             "animation.set_keys to state it.",
             frame, "incoming");
  result.changed = true;
  return result;
}

void applyAnimationKeyEdit(TDoubleParam& curve, const AnimationKeyEdit& edit) {
  for (const int frame : edit.deletedFrames) curve.deleteKeyframe(frame);
  for (const auto& key : edit.keys) {
    // TDoubleParam::setKeyframe(key) replacing a key re-parses an expression
    // key's text but not a similar-shape key's; the indexed setter does both.
    if (key.m_type == TDoubleKeyframe::SimilarShape &&
        curve.isKeyframe(key.m_frame))
      curve.setKeyframe(curve.getClosestKeyframe(key.m_frame), key);
    else
      curve.setKeyframe(key);
  }
}

void validateAnimationKeyDeletion(const TDoubleParam& curve,
                                  const std::vector<int>& frames,
                                  CyclePolicy policy) {
  requireWritable(curve);
  validateCurve(curve, policy);
  TDoubleParamP prospective(new TDoubleParam(curve));
  for (const int frame : frames) {
    if (!curve.isKeyframe(frame))
      throw Error("missing_key", "Every requested key must exist.",
                  {{"frame", frame}});
    prospective->deleteKeyframe(frame);
  }
  validateTransition(curve, *prospective, {}, true);
  validateCurve(*prospective, policy);
}

AnimationCurveEdit prepareAnimationCurveCopy(const TDoubleParam& source,
                                             const TDoubleParam& destination) {
  validateWholeCurve(source, false);
  validateWholeCurve(destination, true);
  AnimationCurveEdit edit;
  edit.defaultValue = source.getDefaultValue();
  edit.cycle        = source.isCycleEnabled();
  for (int index = 0; index < source.getKeyframeCount(); ++index)
    edit.keys.push_back(source.getKeyframe(index));
  validateCurveEdit(destination, edit);
  return edit;
}

AnimationCurveEdit prepareAnimationCurveRetime(const TDoubleParam& curve,
                                               const QJsonObject& mapping) {
  validateWholeCurve(curve, true);
  const auto time = readTimeMapping(mapping);
  AnimationCurveEdit edit;
  edit.defaultValue = curve.getDefaultValue();
  edit.cycle        = curve.isCycleEnabled();
  for (int index = 0; index < curve.getKeyframeCount(); ++index)
    edit.keys.push_back(retimedKey(curve.getKeyframe(index), time));
  validateCurveEdit(curve, edit);
  return edit;
}

namespace {

// Requires the bake range to hold every retimed key: rows a and b with
// a <= map(first key) and map(last key) <= b, in exact integer arithmetic.
void requireBakeCovers(const TDoubleParam& curve, const TimeMapping& time,
                       const BakeRange& range) {
  const auto scaled = [&time](double frame) {
    return (static_cast<qint64>(frame) - time.origin) * time.numerator;
  };
  const auto row = [&time](qint64 value) {
    return (value - time.origin - time.shift) * time.denominator;
  };
  const double first = curve.getKeyframe(0).m_frame;
  const double last  = curve.getKeyframe(curve.getKeyframeCount() - 1).m_frame;
  if (row(range.startRow) <= scaled(first) && scaled(last) <= row(range.endRow))
    return;
  const double ratio = static_cast<double>(time.numerator) / time.denominator;
  throw Error(
      "invalid_params", "The bake range must cover the retimed keys.",
      {{"reason", "range_short_of_keys"},
       {"first_row",
        std::floor(time.origin + time.shift + (first - time.origin) * ratio)},
       {"last_row",
        std::ceil(time.origin + time.shift + (last - time.origin) * ratio)}});
}

}  // namespace

bool animationCurveHasLiveSegment(const TDoubleParam& curve) {
  for (int index = 0; index < curve.getKeyframeCount(); ++index) {
    const auto type = curve.getKeyframe(index).m_type;
    if (expressionKind(type) || type == TDoubleKeyframe::File) return true;
  }
  return false;
}

namespace {

// The original of a bake: a curve with expression, similar-shape or file
// segments was admitted when it was written (E1) and the bake replaces every
// key, so only the lock, the key count and the default are checked here.
void validateBakeOriginal(const TDoubleParam& curve) {
  if (!animationCurveHasLiveSegment(curve)) {
    validateWholeCurve(curve, true);
    return;
  }
  if (curve.isEditorLocked())
    throw Error("locked", "The destination animation channel is locked.");
  if (curve.getKeyframeCount() > MaxAnimationKeys)
    throw Error("resource_limit", "A channel may contain at most 10000 keys.");
  const double value = curve.getDefaultValue();
  if (!std::isfinite(value) || std::abs(value) > MaxAnimationValue)
    throw Error("invalid_params",
                "The curve default value exceeds finite profile bounds.");
}

}  // namespace

AnimationCurveBake prepareAnimationCurveRetimeBake(const TDoubleParam& curve,
                                                   const QJsonObject& mapping,
                                                   const BakeRange& range,
                                                   bool constant) {
  validateBakeOriginal(curve);
  const auto time = readTimeMapping(mapping);
  if (range.startRow < 0 || range.endRow < range.startRow ||
      range.endRow > MaxBakeRow)
    throw Error("invalid_params",
                "bake_policy needs 0 <= start_row <= end_row <= 999999.");
  if (range.endRow - range.startRow + 1 > MaxBakeRows)
    throw Error("resource_limit", "bake_policy bakes at most 10000 rows.");
  if (curve.getKeyframeCount() > 0) requireBakeCovers(curve, time, range);
  const auto source = [&time](double row) {
    return time.origin + (row - time.origin - time.shift) * time.denominator /
                             static_cast<double>(time.numerator);
  };
  std::vector<double> frames;
  for (int row = range.startRow; row <= range.endRow; ++row)
    frames.push_back(source(row));
  requireAnimationSampleBudget(curve, frames);
  TDoubleParamP original(new TDoubleParam(curve));
  const BakeSampler sampler = [&original, &source](double row) {
    return original->getValue(source(row));
  };
  TDoubleParamP baked(new TDoubleParam(curve));
  baked->clearKeyframes();
  baked->enableCycle(false);
  for (int row = range.startRow; row <= range.endRow; ++row) {
    TDoubleKeyframe key(row, sampler(row));
    key.m_type = constant ? TDoubleKeyframe::Constant : TDoubleKeyframe::Linear;
    key.m_step = 1;
    baked->setKeyframe(key);
  }
  AnimationCurveBake result;
  result.report = measureBake(sampler, {original.getPointer()}, *baked, range);
  result.edit.defaultValue = curve.getDefaultValue();
  result.edit.cycle        = false;
  for (int index = 0; index < baked->getKeyframeCount(); ++index)
    result.edit.keys.push_back(baked->getKeyframe(index));
  validateCurveEdit(curve, result.edit);
  return result;
}

void applyAnimationCurveEdit(TDoubleParam& destination,
                             const AnimationCurveEdit& edit) {
  destination.clearKeyframes();
  destination.setDefaultValue(edit.defaultValue);
  destination.enableCycle(edit.cycle);
  for (const auto& key : edit.keys) destination.setKeyframe(key);
}

QString animationUnsupportedReason(const TDoubleParam& curve,
                                   CyclePolicy policy,
                                   const ExpressionKeys& expressions) {
  try {
    validateCurve(curve, policy, expressions);
  } catch (const Error& error) {
    return error.message;
  }
  return {};
}

QJsonArray inspectAnimationKeys(const TDoubleParam& curve,
                                const ExpressionKeys& expressions) {
  if (curve.getKeyframeCount() > MaxAnimationKeys)
    throw Error("resource_limit", "Inspection exceeds 10000 native keys.");
  QJsonArray result;
  for (int index = 0; index < curve.getKeyframeCount(); ++index) {
    const auto& key = curve.getKeyframe(index);
    validateNumbers(key);
    result.append(keyJson(key, expressions));
  }
  return result;
}

void requireSupportedAnimationCurve(const TDoubleParam& curve,
                                    CyclePolicy policy,
                                    const ExpressionKeys& expressions) {
  validateCurve(curve, policy, expressions);
}

bool prepareAnimationCycle(const TDoubleParam& curve, bool enabled) {
  requireWritable(curve);
  validateCurve(curve, CyclePolicy::Allow);
  return curve.isCycleEnabled() != enabled;
}

void requireAnimationSampleBudget(const TDoubleParam& curve,
                                  const std::vector<double>& frames) {
  if (!curve.isCycleEnabled() || curve.getKeyframeCount() < 2) return;
  const double first = curve.getKeyframe(0).m_frame;
  const double last  = curve.getKeyframe(curve.getKeyframeCount() - 1).m_frame;
  double folds       = 0;
  for (const double frame : frames)
    if (frame >= last) folds += std::floor((frame - last) / (last - first)) + 1;
  if (folds > MaxCycleFolds)
    throw Error("resource_limit",
                "Sampling this cyclic curve at these frames needs more than "
                "2000000 cycle folds; sample fewer or earlier frames.",
                {{"folds", folds}});
}

}  // namespace GroundzeroAutomation
