#include "automation.h"
#include "automation_animation.h"
#include "automation_fx_parameter_kinds.h"
#include "automation_fx_profile.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tnotanimatableparam.h"
#include "tparamset.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace GroundzeroAutomation {
namespace {

constexpr int kMaximumKeys        = 4096;
constexpr int kMaximumSteppedKeys = 64;

bool named(const char* candidate, const std::string& name) {
  return name == candidate;
}

bool listed(const std::vector<const char*>& names, const std::string& name) {
  return std::any_of(names.begin(), names.end(),
                     [&name](const char* entry) { return named(entry, name); });
}

const AutomationFxParameterBound* findBound(
    const AutomationFxTypeProfile& profile, const std::string& name) {
  for (const AutomationFxParameterBound& bound : profile.bounds)
    if (named(bound.name, name)) return &bound;
  return nullptr;
}

const AutomationFxMeasureBound* findMeasureBound(
    const AutomationFxTypeProfile& profile, const TDoubleParam* curve) {
  const std::string measure = curve->getMeasureName();
  for (const AutomationFxMeasureBound& bound : profile.measureBounds)
    if (named(bound.measure, measure)) return &bound;
  return nullptr;
}

struct AdmittedRange final {
  double minimum = 0;
  double maximum = 0;
  bool profile   = false;
};

// The parameter's own bound, else its measure's bound within the native
// range, else the native range; false when there is none.
bool admittedRange(const AutomationFxTypeProfile& profile,
                   const std::string& name, TDoubleParam* curve,
                   AdmittedRange& range) {
  if (const AutomationFxParameterBound* bound = findBound(profile, name)) {
    range = {bound->minimum, bound->maximum, true};
    return true;
  }
  double minimum, maximum, step;
  const bool native = curve->getValueRange(minimum, maximum, step);
  if (const AutomationFxMeasureBound* bound =
          findMeasureBound(profile, curve)) {
    range = {native ? std::max(minimum, bound->minimum) : bound->minimum,
             native ? std::min(maximum, bound->maximum) : bound->maximum, true};
    return true;
  }
  if (!native) return false;
  range = {minimum, maximum, false};
  return true;
}

QJsonObject rangeSchema(double minimum, double maximum, bool integer) {
  return {{"type", integer ? "integer" : "number"},
          {"minimum", minimum},
          {"maximum", maximum}};
}

QJsonObject fixedArraySchema(int size, const QJsonObject& items) {
  return {{"type", "array"},
          {"minItems", size},
          {"maxItems", size},
          {"items", items}};
}

TDoubleParam* channel(TParam* param, int index) {
  return static_cast<TDoubleParam*>(
      static_cast<TParamSet*>(param)->getParam(index).getPointer());
}

AutomationFxCurveScope componentScope(const AutomationFxCurveScope& scope,
                                      TParam* param, int index) {
  auto* set = static_cast<TParamSet*>(param);
  return {
      scope.parameter,
      scope.parameter + "." + QString::fromStdString(set->getParamName(index)),
      scope.keys};
}

double checkedNumber(TDoubleParam* param, double frame) {
  double value;
  std::string error;
  if (!param->getValueChecked(frame, value, error))
    throw Error("PARAMETER_EVALUATION_FAILED", QString::fromStdString(error));
  return value;
}

// --- Curves ------------------------------------------------------------------

void clampCurve(TDoubleParam* curve, const QJsonObject& schema) {
  if (std::isfinite(curve->getDefaultValue()))
    curve->setDefaultValue(
        automationFxClampedNumber(curve->getDefaultValue(), schema));
  for (int index = 0; index < curve->getKeyframeCount(); ++index) {
    TDoubleKeyframe key = curve->getKeyframe(index);
    if (!std::isfinite(key.m_value)) continue;
    key.m_value = automationFxClampedNumber(key.m_value, schema);
    curve->setKeyframe(index, key);
  }
}

// Validates value against schema; a refusal names the channel and, for a key
// or a speed handle, its frame. Handles are points of the curve's convex hull,
// not stored values, so only their range is checked.
void requireCurveValue(double value, QJsonObject schema,
                       const AutomationFxCurveScope& scope,
                       const QJsonValue& frame, bool handle = false) {
  if (handle) schema["type"] = "number";
  try {
    validateAutomationFxNumber(value, schema);
  } catch (Error& error) {
    error.details.insert("parameter", scope.parameter);
    error.details.insert("channel", scope.channel);
    if (!frame.isNull()) error.details.insert("frame", frame);
    if (handle) error.details.insert("field", "speed_handle");
    throw;
  }
}

TDoubleKeyframe::Type keyType(AutomationFxKeyShape keys) {
  return keys == AutomationFxKeyShape::Constant ? TDoubleKeyframe::Constant
                                                : TDoubleKeyframe::Linear;
}

// Linear-only parameters keep linear keys with step 1; seeds and holds keep
// constant keys with step 1, at most 64, so provenance can list them.
void requireKeyShape(TDoubleParam* curve, const AutomationFxCurveScope& scope) {
  if (scope.keys == AutomationFxKeyShape::Any) return;
  const bool constant = scope.keys == AutomationFxKeyShape::Constant;
  if (constant && curve->getKeyframeCount() > kMaximumSteppedKeys)
    throw Error(
        "RESOURCE_LIMIT", "A seed or hold parameter holds at most 64 keys.",
        {{"parameter", scope.parameter}, {"limit", kMaximumSteppedKeys}});
  const TDoubleKeyframe::Type type = keyType(scope.keys);
  for (int index = 0; index < curve->getKeyframeCount(); ++index) {
    const TDoubleKeyframe& key = curve->getKeyframe(index);
    const auto previous        = index == 0 ? TDoubleKeyframe::None : type;
    if (key.m_type == type && key.m_prevType == previous && key.m_step == 1)
      continue;
    throw Error("UNSUPPORTED_PARAMETER",
                constant ? "This parameter is a seed or a hold: it accepts "
                           "only constant keys with step 1."
                         : "This parameter's constraint is checked on linear "
                           "segments, so it accepts only linear keys with "
                           "step 1.",
                {{"parameter", scope.parameter},
                 {"channel", scope.channel},
                 {"frame", key.m_frame}});
  }
}

// --- Numbers -----------------------------------------------------------------

bool isNumber(TParam* param) {
  auto* number = dynamic_cast<TDoubleParam*>(param);
  return number && number->getUIChoices().empty();
}

bool isIntegerChoice(TParam* param) {
  auto* number = dynamic_cast<TDoubleParam*>(param);
  return number && !number->getUIChoices().empty();
}

QJsonObject numberSchema(const AutomationFxTypeProfile& profile,
                         const std::string& name, TParam* param) {
  auto* curve        = static_cast<TDoubleParam*>(param);
  const bool integer = !curve->getUIChoices().empty() ||
                       listed(profile.holds, name) ||
                       listed(profile.seeds, name);
  AdmittedRange range;
  if (!admittedRange(profile, name, curve, range)) return {};
  QJsonObject schema = rangeSchema(range.minimum, range.maximum, integer);
  schema["measure"]  = QString::fromStdString(curve->getMeasureName());
  if (!curve->getUIChoices().empty()) {
    QJsonArray choices;
    for (const auto& choice : curve->getUIChoices())
      choices.append(QString::fromStdString(choice));
    schema["choices"] = choices;
  }
  return schema;
}

void validateNumber(TParam* param, const QJsonObject& schema,
                    const AutomationFxCurveScope& scope) {
  automationFxValidateCurve(static_cast<TDoubleParam*>(param), schema, scope);
}

void clampNumber(TParam* param, const QJsonObject& schema) {
  clampCurve(static_cast<TDoubleParam*>(param), schema);
}

QJsonValue numberDefault(TParam* param) {
  return static_cast<TDoubleParam*>(param)->getDefaultValue();
}

QJsonValue numberValue(TParam* param, double frame) {
  return checkedNumber(static_cast<TDoubleParam*>(param), frame);
}

void setNumber(TDoubleParam* param, double value,
               const AutomationFxEdit& edit) {
  if (!edit.key) {
    param->setDefaultValue(value);
    return;
  }
  TDoubleKeyframe keyframe(edit.frame, value);
  keyframe.m_isKeyframe = true;
  keyframe.m_type       = keyType(edit.keys);
  param->setKeyframe(keyframe);
}

void applyNumber(TParam* param, const QJsonValue& value,
                 const AutomationFxEdit& edit) {
  setNumber(static_cast<TDoubleParam*>(param), value.toDouble(), edit);
}

bool unchangedCurve(TDoubleParam* param, double value,
                    const AutomationFxEdit& edit) {
  if (!edit.key) return param->getDefaultValue() == value;
  if (!param->isKeyframe(edit.frame)) return false;
  const TDoubleKeyframe& current = param->getKeyframeAt(edit.frame);
  return current.m_value == value && current.m_type == keyType(edit.keys) &&
         current.m_step == 1;
}

bool unchangedNumber(TParam* param, const QJsonValue& value,
                     const AutomationFxEdit& edit) {
  return unchangedCurve(static_cast<TDoubleParam*>(param), value.toDouble(),
                        edit);
}

// --- Composite curves: colors and points
// --------------------------------------

bool isPixel(TParam* param) { return dynamic_cast<TPixelParam*>(param); }

bool isPoint(TParam* param) { return dynamic_cast<TPointParam*>(param); }

QJsonObject pixelSchema(const AutomationFxTypeProfile&, const std::string&,
                        TParam* param) {
  const QJsonObject channel{
      {"type", "integer"}, {"minimum", 0}, {"maximum", 255}};
  QJsonObject schema = fixedArraySchema(4, channel);
  if (!static_cast<TPixelParam*>(param)->isMatteEnabled()) {
    QJsonObject matte     = channel;
    matte["const"]        = 255;
    schema["prefixItems"] = QJsonArray{channel, channel, channel, matte};
  }
  return schema;
}

// Reads the channels the native color evaluates: disabling the matte replaces
// the matte curve with one that the parameter set's children do not list.
void validatePixel(TParam* param, const QJsonObject&,
                   const AutomationFxCurveScope& scope) {
  auto* pixel = static_cast<TPixelParam*>(param);
  const QJsonObject unit{{"type", "number"}, {"minimum", 0}, {"maximum", 1}};
  for (int index = 0; index < 3; ++index)
    automationFxValidateCurve(channel(pixel, index), unit,
                              componentScope(scope, pixel, index));
  const AutomationFxCurveScope matte = componentScope(scope, pixel, 3);
  if (pixel->isMatteEnabled())
    return automationFxValidateCurve(pixel->getMatte().getPointer(), unit,
                                     matte);
  // A disabled matte stores 255.0 natively and is read clamped to 255.
  try {
    automationFxValidateCurve(
        pixel->getMatte().getPointer(),
        {{"type", "number"}, {"minimum", 1}, {"maximum", 255}}, matte);
  } catch (const Error& error) {
    if (error.code != "OUT_OF_RANGE") throw;
    throw Error("OUT_OF_RANGE",
                "This color has no native matte; its alpha must be 255.",
                error.details);
  }
}

QJsonValue pixelDefault(TParam* param) {
  const TPixel32 color = static_cast<TPixelParam*>(param)->getDefaultValue();
  return QJsonArray{color.r, color.g, color.b, color.m};
}

QJsonValue pixelValue(TParam* param, double frame) {
  auto* pixel = static_cast<TPixelParam*>(param);
  // Check every channel before using the native clamping/rounding conversion.
  for (int index = 0; index < pixel->getParamCount(); ++index)
    checkedNumber(channel(pixel, index), frame);
  const TPixel32 value = pixel->getValue(frame);
  return QJsonArray{value.r, value.g, value.b, value.m};
}

// A point is editable only with a bound from the profile: native points have
// no range.
QJsonObject pointSchema(const AutomationFxTypeProfile& profile,
                        const std::string& name, TParam* param) {
  auto* point = static_cast<TPointParam*>(param);
  AdmittedRange range;
  if (!admittedRange(profile, name, point->getX().getPointer(), range) ||
      !range.profile)
    return {};
  QJsonObject schema =
      fixedArraySchema(2, rangeSchema(range.minimum, range.maximum, false));
  schema["measure"] = QString::fromStdString(point->getX()->getMeasureName());
  return schema;
}

void validatePoint(TParam* param, const QJsonObject& schema,
                   const AutomationFxCurveScope& scope) {
  for (int axis = 0; axis < 2; ++axis)
    automationFxValidateCurve(channel(param, axis),
                              schema.value("items").toObject(),
                              componentScope(scope, param, axis));
}

void clampPoint(TParam* param, const QJsonObject& schema) {
  clampCurve(channel(param, 0), schema.value("items").toObject());
  clampCurve(channel(param, 1), schema.value("items").toObject());
}

QJsonValue pointDefault(TParam* param) {
  const TPointD value = static_cast<TPointParam*>(param)->getDefaultValue();
  return QJsonArray{value.x, value.y};
}

QJsonValue pointValue(TParam* param, double frame) {
  auto* point = static_cast<TPointParam*>(param);
  return QJsonArray{checkedNumber(point->getX().getPointer(), frame),
                    checkedNumber(point->getY().getPointer(), frame)};
}

double channelScale(TParam* param) { return isPixel(param) ? 255.0 : 1.0; }

void applyChannels(TParam* param, const QJsonValue& value,
                   const AutomationFxEdit& edit) {
  const QJsonArray values = value.toArray();
  for (int index = 0; index < values.size(); ++index)
    setNumber(channel(param, index),
              values[index].toDouble() / channelScale(param), edit);
}

bool unchangedChannels(TParam* param, const QJsonValue& value,
                       const AutomationFxEdit& edit) {
  const QJsonArray values = value.toArray();
  for (int index = 0; index < values.size(); ++index)
    if (!unchangedCurve(channel(param, index),
                        values[index].toDouble() / channelScale(param), edit))
      return false;
  return true;
}

// --- Discrete values: integers, enumerations, booleans
// ------------------------

bool isInteger(TParam* param) { return dynamic_cast<TIntParam*>(param); }

bool isEnum(TParam* param) { return dynamic_cast<TEnumParam*>(param); }

bool isBoolean(TParam* param) { return dynamic_cast<TBoolParam*>(param); }

// The native integer range, or the profile's bound of an integer parameter.
QJsonObject integerSchema(const AutomationFxTypeProfile& profile,
                          const std::string& name, TParam* param) {
  if (const AutomationFxParameterBound* bound = findBound(profile, name))
    return rangeSchema(bound->minimum, bound->maximum, true);
  int minimum, maximum;
  static_cast<TIntParam*>(param)->getValueRange(minimum, maximum);
  return {{"type", "integer"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject enumSchema(const AutomationFxTypeProfile&, const std::string&,
                       TParam* param) {
  auto* enumeration = static_cast<TEnumParam*>(param);
  QJsonArray values, captions;
  for (int index = 0; index < enumeration->getItemCount(); ++index) {
    int value;
    std::string caption;
    enumeration->getItem(index, value, caption);
    values.append(value);
    captions.append(QString::fromStdString(caption));
  }
  return {{"type", "integer"}, {"enum", values}, {"captions", captions}};
}

QJsonObject booleanSchema(const AutomationFxTypeProfile&, const std::string&,
                          TParam*) {
  return {{"type", "boolean"}};
}

void validateInteger(TParam* param, const QJsonObject& schema,
                     const AutomationFxCurveScope&) {
  validateAutomationFxNumber(static_cast<TIntParam*>(param)->getValue(),
                             schema);
}

void validateEnum(TParam* param, const QJsonObject& schema,
                  const AutomationFxCurveScope&) {
  if (!schema.value("enum").toArray().contains(
          static_cast<TEnumParam*>(param)->getValue()))
    throw Error("OUT_OF_RANGE",
                "Parameter value is not a native enumeration choice.");
}

void validateBoolean(TParam* param, const QJsonObject& schema,
                     const AutomationFxCurveScope&) {
  if (schema.contains("const") && static_cast<TBoolParam*>(param)->getValue() !=
                                      schema.value("const").toBool())
    throw Error("OUT_OF_RANGE", "Parameter value must equal its constant.",
                {{"const", schema.value("const")}});
}

void clampInteger(TParam* param, const QJsonObject& schema) {
  auto* integer = static_cast<TIntParam*>(param);
  integer->setValue(
      int(automationFxClampedNumber(integer->getValue(), schema)));
}

QJsonValue integerDefault(TParam* param) {
  return static_cast<TIntParam*>(param)->getDefaultValue();
}

QJsonValue enumDefault(TParam* param) {
  return static_cast<TEnumParam*>(param)->getDefaultValue();
}

QJsonValue booleanDefault(TParam* param) {
  return static_cast<TBoolParam*>(param)->getDefaultValue();
}

QJsonValue integerValue(TParam* param, double) {
  return static_cast<TIntParam*>(param)->getValue();
}

QJsonValue enumValue(TParam* param, double) {
  return static_cast<TEnumParam*>(param)->getValue();
}

QJsonValue booleanValue(TParam* param, double) {
  return static_cast<TBoolParam*>(param)->getValue();
}

void applyInteger(TParam* param, const QJsonValue& value,
                  const AutomationFxEdit&) {
  static_cast<TIntParam*>(param)->setValue(value.toInt());
}

void applyEnum(TParam* param, const QJsonValue& value,
               const AutomationFxEdit&) {
  static_cast<TEnumParam*>(param)->setValue(value.toInt());
}

void applyBoolean(TParam* param, const QJsonValue& value,
                  const AutomationFxEdit&) {
  static_cast<TBoolParam*>(param)->setValue(value.toBool());
}

bool unchangedInteger(TParam* param, const QJsonValue& value,
                      const AutomationFxEdit&) {
  return integerValue(param, 0) == value;
}

bool unchangedEnum(TParam* param, const QJsonValue& value,
                   const AutomationFxEdit&) {
  return enumValue(param, 0) == value;
}

bool unchangedBoolean(TParam* param, const QJsonValue& value,
                      const AutomationFxEdit&) {
  return booleanValue(param, 0) == value;
}

// --- Requested values
// ----------------------------------------------------------

void requireConst(const QJsonValue& value, const QJsonObject& schema) {
  if (schema.contains("const") && value != schema.value("const"))
    throw Error("OUT_OF_RANGE", "Parameter value must equal its constant.",
                {{"const", schema.value("const")}});
}

void validateScalar(const QJsonValue& value, const QJsonObject& schema,
                    const AutomationFxEdit&) {
  validateAutomationFxNumber(value, schema);
  if (schema.contains("enum") &&
      !schema.value("enum").toArray().contains(value))
    throw Error("OUT_OF_RANGE",
                "Parameter value is not a native enumeration choice.");
  requireConst(value, schema);
}

void validateBooleanValue(const QJsonValue& value, const QJsonObject& schema,
                          const AutomationFxEdit&) {
  if (!value.isBool())
    throw Error("INVALID_PARAMS", "Parameter value must be a boolean.");
  requireConst(value, schema);
}

void validateArray(const QJsonValue& value, const QJsonObject& schema,
                   const AutomationFxEdit&) {
  const int count = schema.value("minItems").toInt();
  if (!value.isArray() || value.toArray().size() != count)
    throw Error("INVALID_PARAMS", "Parameter array has the wrong size.",
                {{"size", count}});
  const QJsonArray components = value.toArray();
  const QJsonArray prefix     = schema.value("prefixItems").toArray();
  for (int index = 0; index < components.size(); ++index) {
    validateAutomationFxNumber(components[index],
                               schema.value("items").toObject());
    const QJsonObject item = prefix.at(index).toObject();
    if (item.contains("const") && components[index] != item.value("const"))
      throw Error("OUT_OF_RANGE",
                  "Parameter component must equal its constant.",
                  {{"index", index}, {"const", item.value("const")}});
  }
}

const AutomationFxParameterKind kNumber{
    "number",    isNumber,       numberSchema, validateNumber,
    clampNumber, numberDefault,  numberValue,  validateScalar,
    applyNumber, unchangedNumber};
const AutomationFxParameterKind kIntegerChoice{
    "integer_choice", isIntegerChoice, numberSchema, validateNumber,
    clampNumber,      numberDefault,   numberValue,  validateScalar,
    applyNumber,      unchangedNumber};
const AutomationFxParameterKind kInteger{
    "integer",    isInteger,       integerSchema, validateInteger,
    clampInteger, integerDefault,  integerValue,  validateScalar,
    applyInteger, unchangedInteger};
const AutomationFxParameterKind kEnum{
    "enum",      isEnum,    enumSchema,     validateEnum, nullptr,
    enumDefault, enumValue, validateScalar, applyEnum,    unchangedEnum};
const AutomationFxParameterKind kBoolean{
    "boolean",    isBoolean,       booleanSchema, validateBoolean,
    nullptr,      booleanDefault,  booleanValue,  validateBooleanValue,
    applyBoolean, unchangedBoolean};
const AutomationFxParameterKind kColor{
    "color",      isPixel,    pixelSchema,   validatePixel, nullptr,
    pixelDefault, pixelValue, validateArray, applyChannels, unchangedChannels};
const AutomationFxParameterKind kPoint{
    "point",      isPoint,    pointSchema,   validatePoint, clampPoint,
    pointDefault, pointValue, validateArray, applyChannels, unchangedChannels};

}  // namespace

const AutomationFxParameterKind* automationFxParameterKind(
    const AutomationFxTypeProfile* profile, const std::string& name,
    TParam* param) {
  if (profile)
    for (const AutomationFxNamedKind& entry : profile->namedKinds)
      if (named(entry.parameter, name))
        return findAutomationFxParameterKind(entry.kind);
  for (const AutomationFxParameterKind* kind :
       automationFxFamilyParameterKinds())
    if (kind->matches && kind->matches(param)) return kind;
  for (const AutomationFxParameterKind* kind :
       {&kNumber, &kIntegerChoice, &kInteger, &kEnum, &kBoolean, &kColor,
        &kPoint})
    if (kind->matches(param)) return kind;
  return nullptr;
}

TDoubleParam* automationFxSetChannel(TParam* param, int index) {
  return channel(param, index);
}

void validateAutomationFxNumber(const QJsonValue& value,
                                const QJsonObject& schema) {
  if (!value.isDouble() || !std::isfinite(value.toDouble()))
    throw Error("INVALID_PARAMS",
                "Parameter value must be a finite JSON number.");
  const double number = value.toDouble();
  if (schema.value("type") == "integer" && std::floor(number) != number)
    throw Error("INVALID_PARAMS", "Parameter value must be an integer.");
  const double minimum =
      schema.value("minimum").toDouble(-std::numeric_limits<double>::max());
  const double maximum =
      schema.value("maximum").toDouble(std::numeric_limits<double>::max());
  if (number < minimum)
    throw Error("OUT_OF_RANGE",
                "Parameter value is below its admitted minimum.");
  if (number > maximum)
    throw Error("OUT_OF_RANGE",
                "Parameter value exceeds its admitted maximum.");
}

// An admitted curve holds keys the animation tools can write (constant,
// linear, ease_in_out, speed_in_out; no cycle) whose values, and the handle
// points of every speed segment, lie in the admitted bounds: ease and constant
// segments stay between their key values and a speed segment inside the hull
// of its four points, so the whole curve stays in bounds at every frame.
void automationFxValidateCurve(TDoubleParam* curve, const QJsonObject& schema,
                               const AutomationFxCurveScope& scope) {
  if (curve->getKeyframeCount() > kMaximumKeys)
    throw Error("RESOURCE_LIMIT", "Effect parameter exceeds 4096 scalar keys.");
  requireCurveValue(curve->getDefaultValue(), schema, scope, QJsonValue());
  requireKeyShape(curve, scope);
  const QString reason = animationUnsupportedReason(*curve);
  if (!reason.isEmpty())
    throw Error("UNSUPPORTED_PARAMETER",
                "Effect keys must be ones the animation tools write: " + reason,
                {{"parameter", scope.parameter}, {"channel", scope.channel}});
  const int count = curve->getKeyframeCount();
  for (int index = 0; index < count; ++index) {
    const TDoubleKeyframe& key = curve->getKeyframe(index);
    requireCurveValue(key.m_value, schema, scope, key.m_frame);
    if (key.m_type != TDoubleKeyframe::SpeedInOut || index + 1 == count)
      continue;
    const TDoubleKeyframe& next = curve->getKeyframe(index + 1);
    requireCurveValue(key.m_value + key.m_speedOut.y, schema, scope,
                      key.m_frame, true);
    requireCurveValue(next.m_value + next.m_speedIn.y, schema, scope,
                      next.m_frame, true);
  }
}

double automationFxClampedNumber(double value, const QJsonObject& schema) {
  const double lowest  = std::numeric_limits<double>::lowest();
  const double minimum = schema.value("minimum").toDouble(lowest);
  const double maximum =
      schema.value("maximum").toDouble(std::numeric_limits<double>::max());
  double result = std::clamp(value, minimum, maximum);
  if (schema.value("type") == "integer")
    result =
        std::clamp(std::round(result), std::ceil(minimum), std::floor(maximum));
  return result;
}

}  // namespace GroundzeroAutomation
