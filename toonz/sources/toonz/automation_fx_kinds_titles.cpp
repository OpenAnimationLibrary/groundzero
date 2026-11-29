#include "automation.h"
#include "automation_fx_kinds_titles.h"
#include "automation_fx_parameter_kinds.h"
#include "automation_fx_profile.h"
#include "automation_fx_profile_types.h"
#include "automation_text.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tnotanimatableparam.h"
#include "tparamset.h"
#include "tspectrumparam.h"

#include <QFont>
#include <QFontDatabase>
#include <QJsonArray>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <limits>

// The kinds of w8-fx-families S4 / fx-finishing S4:
// - range: [min, max] of a TRangeParam, both ends keyed at the same frames
//   and ordered at every frame;
// - spectrum: 2 to 16 stops {position, color}, static (NOT_ANIMATABLE);
// - text: 1 to 1000 UTF-16 units with one non-whitespace character, or the
//   length a row's bound on the parameter states (a style name prefix is 0 to
//   64 units; empty is then admitted);
// - font: {family, style, pixel_size}, an installed family and style only;
// - style_index_list: palette style indexes and ranges, as the native
//   comma list (common/tfx/ttzpimagefx.cpp parseIndexes).

namespace GroundzeroAutomation {
namespace {

constexpr int kMinimumStops      = 2;
constexpr int kMaximumStops      = 16;
constexpr int kMaximumTextUnits  = 1000;
constexpr int kMinimumPixelSize  = 4;
constexpr int kMaximumPixelSize  = 512;
constexpr int kMaximumFontName   = 256;
constexpr int kMaximumStyleId    = 4095;
constexpr int kMaximumIndexItems = 256;

bool named(const char* candidate, const std::string& name) {
  return name == candidate;
}

QJsonObject numberRange(double minimum, double maximum, bool integer) {
  return {{"type", integer ? "integer" : "number"},
          {"minimum", minimum},
          {"maximum", maximum}};
}

double checkedValue(TDoubleParam* curve, double frame) {
  double value;
  std::string error;
  if (!curve->getValueChecked(frame, value, error))
    throw Error("PARAMETER_EVALUATION_FAILED", QString::fromStdString(error));
  return value;
}

QJsonArray requireArray(const QJsonValue& value, const QString& what) {
  if (!value.isArray())
    throw Error("INVALID_PARAMS", what + " must be a JSON array.");
  return value.toArray();
}

// --- range -------------------------------------------------------------------

TRangeParam* rangeOf(TParam* param) { return static_cast<TRangeParam*>(param); }

TDoubleParam* rangeEnd(TParam* param, int end) {
  return end == 0 ? rangeOf(param)->getMin().getPointer()
                  : rangeOf(param)->getMax().getPointer();
}

bool isRange(TParam* param) { return dynamic_cast<TRangeParam*>(param); }

// One end's admitted range: the row's bound of the parameter, else its
// measure's bound within the native range, else the end's native range.
QJsonObject rangeEndSchema(const AutomationFxTypeProfile& profile,
                           const std::string& name, TDoubleParam* curve) {
  for (const AutomationFxParameterBound& bound : profile.bounds)
    if (named(bound.name, name))
      return numberRange(bound.minimum, bound.maximum, false);
  double minimum, maximum, step;
  const bool native = curve->getValueRange(minimum, maximum, step);
  for (const AutomationFxMeasureBound& bound : profile.measureBounds)
    if (named(bound.measure, curve->getMeasureName()))
      return numberRange(
          native ? std::max(minimum, bound.minimum) : bound.minimum,
          native ? std::min(maximum, bound.maximum) : bound.maximum, false);
  if (!native) return {};
  return numberRange(minimum, maximum, false);
}

QJsonObject rangeSchema(const AutomationFxTypeProfile& profile,
                        const std::string& name, TParam* param) {
  const QJsonObject low  = rangeEndSchema(profile, name, rangeEnd(param, 0));
  const QJsonObject high = rangeEndSchema(profile, name, rangeEnd(param, 1));
  if (low.isEmpty() || high.isEmpty()) return {};
  const QJsonObject items =
      numberRange(std::min(low.value("minimum").toDouble(),
                           high.value("minimum").toDouble()),
                  std::max(low.value("maximum").toDouble(),
                           high.value("maximum").toDouble()),
                  false);
  return {{"type", "array"},
          {"minItems", 2},
          {"maxItems", 2},
          {"items", items},
          {"prefixItems", QJsonArray{low, high}},
          {"ordered", true},
          {"measure",
           QString::fromStdString(rangeEnd(param, 0)->getMeasureName())}};
}

AutomationFxCurveScope endScope(const AutomationFxCurveScope& scope, int end) {
  return {scope.parameter, scope.parameter + (end == 0 ? ".min" : ".max"),
          scope.keys};
}

bool easedOrSpeed(TDoubleKeyframe::Type type) {
  return type == TDoubleKeyframe::SpeedInOut ||
         type == TDoubleKeyframe::EaseInOut ||
         type == TDoubleKeyframe::EaseInOutPercentage;
}

// Both ends share each key's frame, interpolation, step and handle frames, so
// at every frame each end is the same weighting of its control values.
bool sameShape(const TDoubleKeyframe& low, const TDoubleKeyframe& high) {
  if (low.m_frame != high.m_frame || low.m_type != high.m_type ||
      low.m_prevType != high.m_prevType || low.m_step != high.m_step)
    return false;
  if (easedOrSpeed(low.m_type) && low.m_speedOut.x != high.m_speedOut.x)
    return false;
  return !easedOrSpeed(low.m_prevType) || low.m_speedIn.x == high.m_speedIn.x;
}

void requireOrdered(double low, double high, const QString& parameter,
                    const QJsonValue& frame) {
  if (low <= high) return;
  QJsonObject details{{"constraint", "range_order"}};
  if (!parameter.isEmpty()) details.insert("parameter", parameter);
  if (!frame.isNull()) details.insert("frame", frame);
  throw Error("OUT_OF_RANGE",
              "A range's minimum must not exceed its maximum at any frame.",
              details);
}

// With a shared key shape, the minimum stays at or below the maximum at every
// frame when it does at every control point: the keys and, on a speed
// segment, the handle points (each segment is in the hull of its points).
void requireOrderedKeys(TDoubleParam* low, TDoubleParam* high,
                        const AutomationFxCurveScope& scope) {
  requireOrdered(low->getDefaultValue(), high->getDefaultValue(),
                 scope.parameter, QJsonValue());
  const int count = low->getKeyframeCount();
  for (int index = 0; index < count; ++index) {
    const TDoubleKeyframe& a = low->getKeyframe(index);
    const TDoubleKeyframe& b = high->getKeyframe(index);
    requireOrdered(a.m_value, b.m_value, scope.parameter, a.m_frame);
    if (a.m_type == TDoubleKeyframe::SpeedInOut && index + 1 < count)
      requireOrdered(a.m_value + a.m_speedOut.y, b.m_value + b.m_speedOut.y,
                     scope.parameter, a.m_frame);
    if (a.m_prevType == TDoubleKeyframe::SpeedInOut)
      requireOrdered(a.m_value + a.m_speedIn.y, b.m_value + b.m_speedIn.y,
                     scope.parameter, a.m_frame);
  }
}

void validateRangeStored(TParam* param, const QJsonObject& schema,
                         const AutomationFxCurveScope& scope) {
  const QJsonArray ends = schema.value("prefixItems").toArray();
  for (int end = 0; end < 2; ++end)
    automationFxValidateCurve(rangeEnd(param, end), ends[end].toObject(),
                              endScope(scope, end));
  TDoubleParam* low  = rangeEnd(param, 0);
  TDoubleParam* high = rangeEnd(param, 1);
  bool shared        = low->getKeyframeCount() == high->getKeyframeCount();
  for (int index = 0; shared && index < low->getKeyframeCount(); ++index)
    shared = sameShape(low->getKeyframe(index), high->getKeyframe(index));
  if (!shared)
    throw Error("UNSUPPORTED_PARAMETER",
                "Both ends of a range are keyed at the same frames with the "
                "same interpolation; set range keys with "
                "fx.parameter.set_key.",
                {{"parameter", scope.parameter}});
  requireOrderedKeys(low, high, scope);
}

void clampRange(TParam* param, const QJsonObject& schema) {
  const QJsonArray ends = schema.value("prefixItems").toArray();
  for (int end = 0; end < 2; ++end) {
    TDoubleParam* curve      = rangeEnd(param, end);
    const QJsonObject bounds = ends[end].toObject();
    curve->setDefaultValue(
        automationFxClampedNumber(curve->getDefaultValue(), bounds));
    for (int index = 0; index < curve->getKeyframeCount(); ++index) {
      TDoubleKeyframe key = curve->getKeyframe(index);
      key.m_value         = automationFxClampedNumber(key.m_value, bounds);
      curve->setKeyframe(index, key);
    }
  }
}

QJsonValue rangeDefault(TParam* param) {
  const DoublePair value = rangeOf(param)->getDefaultValue();
  return QJsonArray{value.first, value.second};
}

QJsonValue rangeValue(TParam* param, double frame) {
  return QJsonArray{checkedValue(rangeEnd(param, 0), frame),
                    checkedValue(rangeEnd(param, 1), frame)};
}

void validateRangeValue(const QJsonValue& value, const QJsonObject& schema,
                        const AutomationFxEdit& edit) {
  const QJsonArray ends = requireArray(value, "A range");
  if (ends.size() != 2)
    throw Error("INVALID_PARAMS", "A range is [minimum, maximum].",
                {{"size", 2}});
  const QJsonArray bounds = schema.value("prefixItems").toArray();
  for (int end = 0; end < 2; ++end)
    validateAutomationFxNumber(ends[end], bounds[end].toObject());
  requireOrdered(ends[0].toDouble(), ends[1].toDouble(), QString(),
                 edit.key ? QJsonValue(edit.frame) : QJsonValue());
}

TDoubleKeyframe::Type keyType(AutomationFxKeyShape keys) {
  return keys == AutomationFxKeyShape::Constant ? TDoubleKeyframe::Constant
                                                : TDoubleKeyframe::Linear;
}

// A key sets both ends at its frame (fx-finishing S4).
void applyRange(TParam* param, const QJsonValue& value,
                const AutomationFxEdit& edit) {
  const QJsonArray ends = value.toArray();
  for (int end = 0; end < 2; ++end) {
    TDoubleParam* curve = rangeEnd(param, end);
    if (!edit.key) {
      curve->setDefaultValue(ends[end].toDouble());
      continue;
    }
    TDoubleKeyframe key(edit.frame, ends[end].toDouble());
    key.m_isKeyframe = true;
    key.m_type       = keyType(edit.keys);
    curve->setKeyframe(key);
  }
}

bool unchangedRange(TParam* param, const QJsonValue& value,
                    const AutomationFxEdit& edit) {
  const QJsonArray ends = value.toArray();
  for (int end = 0; end < 2; ++end) {
    TDoubleParam* curve   = rangeEnd(param, end);
    const double expected = ends[end].toDouble();
    if (!edit.key) {
      if (curve->getDefaultValue() != expected) return false;
      continue;
    }
    if (!curve->isKeyframe(edit.frame)) return false;
    const TDoubleKeyframe& key = curve->getKeyframeAt(edit.frame);
    if (key.m_value != expected || key.m_type != keyType(edit.keys) ||
        key.m_step != 1)
      return false;
  }
  return true;
}

// --- spectrum ----------------------------------------------------------------

TSpectrumParam* spectrumOf(TParam* param) {
  return static_cast<TSpectrumParam*>(param);
}

bool isSpectrum(TParam* param) { return dynamic_cast<TSpectrumParam*>(param); }

// A spectrum's colors share the matte state of its first stop.
bool spectrumMatte(TParam* param) {
  return spectrumOf(param)->getColor(0)->isMatteEnabled();
}

QJsonObject colorSchema(bool matte) {
  const QJsonObject channel{
      {"type", "integer"}, {"minimum", 0}, {"maximum", 255}};
  QJsonObject schema{
      {"type", "array"}, {"minItems", 4}, {"maxItems", 4}, {"items", channel}};
  if (!matte) {
    QJsonObject alpha     = channel;
    alpha["const"]        = 255;
    schema["prefixItems"] = QJsonArray{channel, channel, channel, alpha};
  }
  return schema;
}

QJsonObject spectrumSchema(const AutomationFxTypeProfile&, const std::string&,
                           TParam* param) {
  if (spectrumOf(param)->getKeyCount() < 1) return {};
  const QJsonObject stop{
      {"type", "object"},
      {"additionalProperties", false},
      {"required", QJsonArray{"position", "color"}},
      {"properties",
       QJsonObject{{"position", numberRange(0, 1, false)},
                   {"color", colorSchema(spectrumMatte(param))}}}};
  return {{"type", "array"},
          {"minItems", kMinimumStops},
          {"maxItems", kMaximumStops},
          {"items", stop},
          {"positions", "non_decreasing"},
          {"static", true}};
}

void requireStatic(TDoubleParam* curve, const AutomationFxCurveScope& scope) {
  if (curve->hasKeyframes())
    throw Error("NOT_ANIMATABLE",
                "A spectrum is static: its stops have no keys.",
                {{"parameter", scope.parameter}});
}

void requireUnit(TDoubleParam* curve, const AutomationFxCurveScope& scope,
                 const QString& field) {
  requireStatic(curve, scope);
  const double value = curve->getDefaultValue();
  if (!std::isfinite(value) || value < 0 || value > 1)
    throw Error("OUT_OF_RANGE", "A spectrum stop lies outside its range.",
                {{"parameter", scope.parameter}, {"field", field}});
}

void validateSpectrumStored(TParam* param, const QJsonObject&,
                            const AutomationFxCurveScope& scope) {
  TSpectrumParam* spectrum = spectrumOf(param);
  const int count          = spectrum->getKeyCount();
  if (count < kMinimumStops || count > kMaximumStops)
    throw Error("OUT_OF_RANGE", "A spectrum holds 2 to 16 stops.",
                {{"parameter", scope.parameter}, {"stops", count}});
  const bool matte = spectrumMatte(param);
  for (int index = 0; index < count; ++index) {
    requireUnit(spectrum->getPosition(index).getPointer(), scope, "position");
    TPixelParam* color = spectrum->getColor(index).getPointer();
    if (color->isMatteEnabled() != matte)
      throw Error("UNSUPPORTED_PARAMETER",
                  "A spectrum's stops must all keep or all drop alpha.",
                  {{"parameter", scope.parameter}});
    for (int channel = 0; channel < 3; ++channel)
      requireUnit(automationFxSetChannel(color, channel), scope, "color");
    if (matte) requireUnit(color->getMatte().getPointer(), scope, "color");
    requireStatic(color->getMatte().getPointer(), scope);
  }
}

QJsonObject stopObject(double position, const TPixel32& color) {
  return {{"position", position},
          {"color", QJsonArray{color.r, color.g, color.b, color.m}}};
}

// Stops ordered by position, as the native spectrum evaluates them; stops at
// one position keep their stored order.
QJsonArray sortedStops(std::vector<std::pair<double, TPixel32>> stops) {
  std::stable_sort(
      stops.begin(), stops.end(),
      [](const auto& a, const auto& b) { return a.first < b.first; });
  QJsonArray result;
  for (const auto& stop : stops)
    result.append(stopObject(stop.first, stop.second));
  return result;
}

QJsonValue spectrumDefault(TParam* param) {
  TSpectrumParam* spectrum = spectrumOf(param);
  std::vector<std::pair<double, TPixel32>> stops;
  for (int index = 0; index < spectrum->getKeyCount(); ++index)
    stops.emplace_back(spectrum->getPosition(index)->getDefaultValue(),
                       spectrum->getColor(index)->getDefaultValue());
  return sortedStops(stops);
}

QJsonValue spectrumValue(TParam* param, double frame) {
  TSpectrumParam* spectrum = spectrumOf(param);
  std::vector<std::pair<double, TPixel32>> stops;
  for (int index = 0; index < spectrum->getKeyCount(); ++index) {
    TPixelParam* color = spectrum->getColor(index).getPointer();
    for (int channel = 0; channel < color->getParamCount(); ++channel)
      checkedValue(automationFxSetChannel(color, channel), frame);
    stops.emplace_back(
        checkedValue(spectrum->getPosition(index).getPointer(), frame),
        color->getValue(frame));
  }
  return sortedStops(stops);
}

void validateStop(const QJsonValue& value, const QJsonObject& schema,
                  double& previous) {
  const QJsonObject stop = value.toObject();
  if (!value.isObject() || stop.size() != 2 || !stop.contains("position") ||
      !stop.contains("color"))
    throw Error("INVALID_PARAMS",
                "A spectrum stop is {position, color} and nothing else.");
  const QJsonObject fields = schema.value("properties").toObject();
  validateAutomationFxNumber(stop.value("position"),
                             fields.value("position").toObject());
  const double position = stop.value("position").toDouble();
  if (position < previous)
    throw Error("INVALID_PARAMS", "Spectrum stop positions must not decrease.");
  previous                  = position;
  const QJsonObject color   = fields.value("color").toObject();
  const QJsonArray channels = requireArray(stop.value("color"), "A stop color");
  if (channels.size() != 4)
    throw Error("INVALID_PARAMS", "A stop color is [r, g, b, m].");
  const QJsonArray prefix = color.value("prefixItems").toArray();
  for (int index = 0; index < 4; ++index) {
    validateAutomationFxNumber(channels[index],
                               color.value("items").toObject());
    const QJsonObject item = prefix.at(index).toObject();
    if (item.contains("const") && channels[index] != item.value("const"))
      throw Error("OUT_OF_RANGE",
                  "This spectrum has no native matte; its alpha must be 255.",
                  {{"index", index}, {"const", item.value("const")}});
  }
}

void validateSpectrumValue(const QJsonValue& value, const QJsonObject& schema,
                           const AutomationFxEdit& edit) {
  if (edit.key)
    throw Error("NOT_ANIMATABLE",
                "A spectrum is static; set it with fx.parameter.set.");
  const QJsonArray stops = requireArray(value, "A spectrum");
  if (stops.size() < kMinimumStops || stops.size() > kMaximumStops)
    throw Error("OUT_OF_RANGE", "A spectrum holds 2 to 16 stops.",
                {{"stops", stops.size()}});
  double previous = 0;
  for (const QJsonValue& stop : stops)
    validateStop(stop, schema.value("items").toObject(), previous);
}

TPixel32 pixelOf(const QJsonArray& channels) {
  return TPixel32(channels[0].toInt(), channels[1].toInt(), channels[2].toInt(),
                  channels[3].toInt());
}

void applySpectrum(TParam* param, const QJsonValue& value,
                   const AutomationFxEdit&) {
  TSpectrumParam* spectrum = spectrumOf(param);
  const QJsonArray stops   = value.toArray();
  const bool matte         = spectrumMatte(param);
  while (spectrum->getKeyCount() > stops.size())
    spectrum->removeKey(spectrum->getKeyCount() - 1);
  while (spectrum->getKeyCount() < stops.size()) {
    spectrum->addKey(1.0, TPixel32::Black);
    spectrum->getColor(spectrum->getKeyCount() - 1)->enableMatte(matte);
  }
  for (int index = 0; index < stops.size(); ++index) {
    const QJsonObject stop = stops[index].toObject();
    spectrum->getPosition(index)->setDefaultValue(
        stop.value("position").toDouble());
    spectrum->getColor(index)->setDefaultValue(
        pixelOf(stop.value("color").toArray()));
  }
}

bool unchangedSpectrum(TParam* param, const QJsonValue& value,
                       const AutomationFxEdit& edit) {
  return spectrumValue(param, edit.frame) == value;
}

// --- text --------------------------------------------------------------------

TStringParam* stringOf(TParam* param) {
  return static_cast<TStringParam*>(param);
}

// The length limits of a text parameter: a row's bound on it, else 1 to 1000.
struct TextLimits final {
  int minimum = 1;
  int maximum = kMaximumTextUnits;
};

TextLimits textLimits(const AutomationFxTypeProfile& profile,
                      const std::string& name) {
  TextLimits limits;
  for (const AutomationFxParameterBound& bound : profile.bounds)
    if (named(bound.name, name)) {
      limits.minimum = static_cast<int>(bound.minimum);
      limits.maximum = static_cast<int>(bound.maximum);
    }
  return limits;
}

TextLimits textLimitsOf(const QJsonObject& schema) {
  return {schema.value("minLength").toInt(1),
          schema.value("maxLength").toInt(kMaximumTextUnits)};
}

QJsonObject textSchema(const AutomationFxTypeProfile& profile,
                       const std::string& name, TParam* param) {
  if (!dynamic_cast<TStringParam*>(param)) return {};
  const TextLimits limits = textLimits(profile, name);
  return {{"type", "string"},
          {"minLength", limits.minimum},
          {"maxLength", limits.maximum},
          {"length_unit", "utf16"},
          {"rule",
           "At least one non-whitespace character (none when empty is "
           "admitted); paired surrogates; no control character other than "
           "LF."}};
}

void requireText(const QString& text, const TextLimits& limits) {
  if (text.size() < limits.minimum || text.size() > limits.maximum)
    throw Error("OUT_OF_RANGE",
                QString("Text holds %1 to %2 UTF-16 units.")
                    .arg(limits.minimum)
                    .arg(limits.maximum),
                {{"length", text.size()}});
  bool visible = false;
  for (int index = 0; index < text.size(); ++index) {
    const QChar character = text[index];
    if (character.isHighSurrogate() && index + 1 < text.size() &&
        text[index + 1].isLowSurrogate()) {
      visible = true;
      ++index;
      continue;
    }
    if (character.isSurrogate())
      throw Error("INVALID_PARAMS", "Text contains an unpaired surrogate.",
                  {{"index", index}});
    if (character != '\n' && character.category() == QChar::Other_Control)
      throw Error("INVALID_PARAMS",
                  "Text contains a control character other than LF.",
                  {{"index", index}});
    visible = visible || !character.isSpace();
  }
  if (!text.isEmpty() && !visible)
    throw Error("INVALID_PARAMS",
                "Text needs at least one non-whitespace character.");
}

void validateTextStored(TParam* param, const QJsonObject& schema,
                        const AutomationFxCurveScope& scope) {
  try {
    requireText(QString::fromStdWString(stringOf(param)->getValue()),
                textLimitsOf(schema));
  } catch (Error& error) {
    error.details.insert("parameter", scope.parameter);
    throw;
  }
}

QJsonValue textDefault(TParam* param) {
  return QString::fromStdWString(stringOf(param)->getDefaultValue());
}

QJsonValue textValue(TParam* param, double) {
  return QString::fromStdWString(stringOf(param)->getValue());
}

void validateTextValue(const QJsonValue& value, const QJsonObject& schema,
                       const AutomationFxEdit&) {
  if (!value.isString())
    throw Error("INVALID_PARAMS", "Text must be a JSON string.");
  requireText(value.toString(), textLimitsOf(schema));
}

void applyText(TParam* param, const QJsonValue& value,
               const AutomationFxEdit&) {
  stringOf(param)->setValue(value.toString().toStdWString());
}

bool unchangedText(TParam* param, const QJsonValue& value,
                   const AutomationFxEdit&) {
  return textValue(param, 0) == value;
}

// --- font --------------------------------------------------------------------

TFontParam* fontOf(TParam* param) { return static_cast<TFontParam*>(param); }

bool isFont(TParam* param) { return dynamic_cast<TFontParam*>(param); }

QJsonObject fontSchema(const AutomationFxTypeProfile&, const std::string&,
                       TParam*) {
  const QJsonObject name{
      {"type", "string"}, {"minLength", 1}, {"maxLength", kMaximumFontName}};
  return {{"type", "object"},
          {"additionalProperties", false},
          {"required", QJsonArray{"family", "style", "pixel_size"}},
          {"properties",
           QJsonObject{{"family", name},
                       {"style", name},
                       {"pixel_size", numberRange(kMinimumPixelSize,
                                                  kMaximumPixelSize, true)}}},
          {"installed_only", true}};
}

// The stored native QFont::toString() as {family, style, pixel_size}; the
// style is the stored style name, else the database's name for the font.
QJsonObject fontObject(const std::wstring& stored) {
  QFont font;
  if (!font.fromString(QString::fromStdWString(stored)))
    throw Error("UNSUPPORTED_PARAMETER", "The stored font is not readable.");
  const QString style = font.styleName().isEmpty()
                            ? QFontDatabase().styleString(font)
                            : font.styleName();
  return {{"family", font.family()},
          {"style", style},
          {"pixel_size", font.pixelSize()}};
}

void requireFontSize(const QJsonValue& size) {
  validateAutomationFxNumber(
      size, numberRange(kMinimumPixelSize, kMaximumPixelSize, true));
}

void validateFontStored(TParam* param, const QJsonObject&,
                        const AutomationFxCurveScope& scope) {
  try {
    const QJsonObject font = fontObject(fontOf(param)->getValue());
    if (font.value("family").toString().isEmpty())
      throw Error("UNSUPPORTED_PARAMETER", "The stored font has no family.");
    requireFontSize(font.value("pixel_size"));
  } catch (Error& error) {
    error.details.insert("parameter", scope.parameter);
    throw;
  }
}

QJsonValue fontDefault(TParam* param) {
  return fontObject(fontOf(param)->getDefaultValue());
}

QJsonValue fontValue(TParam* param, double) {
  return fontObject(fontOf(param)->getValue());
}

QString requireName(const QJsonObject& font, const char* field) {
  const QJsonValue value = font.value(field);
  if (!value.isString() || value.toString().isEmpty() ||
      value.toString().size() > kMaximumFontName)
    throw Error("INVALID_PARAMS",
                QString("Font %1 must be a non-empty string of at most 256 "
                        "UTF-16 units.")
                    .arg(field));
  return value.toString();
}

// Fonts are never files: the family and style must already be installed
// (w8-fx-families section 4, D-FF-6).
void validateFontValue(const QJsonValue& value, const QJsonObject&,
                       const AutomationFxEdit&) {
  const QJsonObject font = value.toObject();
  if (!value.isObject() || font.size() != 3 || !font.contains("pixel_size"))
    throw Error("INVALID_PARAMS",
                "A font is {family, style, pixel_size} and nothing else.");
  const QString family = requireName(font, "family");
  const QString style  = requireName(font, "style");
  requireFontSize(font.value("pixel_size"));
  const QString missing = automationFontUnavailable(family, style);
  if (!missing.isEmpty())
    throw Error("FONT_UNAVAILABLE",
                "The font " + missing +
                    " is not installed on the worker host; text.fonts lists "
                    "the installed families and styles.",
                {{"family", family}, {"style", style}, {"field", missing}});
}

// As the editor's font field writes it (toonzqt/paramfield.cpp
// FontParamField::onChange).
void applyFont(TParam* param, const QJsonValue& value,
               const AutomationFxEdit&) {
  const QJsonObject request = value.toObject();
  QFont font = QFontDatabase().font(request.value("family").toString(),
                                    request.value("style").toString(), 10);
  font.setPixelSize(request.value("pixel_size").toInt());
  fontOf(param)->setValue(font.toString().toStdWString());
}

bool unchangedFont(TParam* param, const QJsonValue& value,
                   const AutomationFxEdit&) {
  return fontValue(param, 0) == value;
}

// --- style_index_list --------------------------------------------------------

QJsonObject indexListSchema(const AutomationFxTypeProfile&, const std::string&,
                            TParam* param) {
  if (!dynamic_cast<TStringParam*>(param)) return {};
  return {{"type", "array"},
          {"minItems", 1},
          {"maxItems", kMaximumIndexItems},
          {"items", numberRange(0, kMaximumStyleId, true)},
          {"item_forms", QJsonArray{"index", "[first, last]"}}};
}

QJsonValue indexToken(const QString& token) {
  static const QRegularExpression grammar("^([0-9]{1,4})(?:-([0-9]{1,4}))?$");
  const QRegularExpressionMatch match = grammar.match(token);
  if (!match.hasMatch())
    throw Error("OUT_OF_RANGE",
                "A style index list holds indexes and first-last ranges.",
                {{"item", token}});
  const int first = match.captured(1).toInt();
  const int last =
      match.captured(2).isEmpty() ? first : match.captured(2).toInt();
  if (last > kMaximumStyleId || first > last)
    throw Error("OUT_OF_RANGE",
                "Style indexes lie in 0..4095 and ranges run upwards.",
                {{"item", token}});
  if (match.captured(2).isEmpty()) return first;
  return QJsonArray{first, last};
}

// The stored list as the native parser reads it: items separated by spaces,
// commas or semicolons, and "all" for every index. Items the native parser
// would skip are refused.
QJsonArray parseIndexList(const std::wstring& stored) {
  QString text = QString::fromStdWString(stored);
  if (text == "all" || text == "All" || text == "ALL") text = "0-4095";
  const QStringList tokens =
      text.split(QRegularExpression("[ ,;]"), Qt::SkipEmptyParts);
  if (tokens.isEmpty() || tokens.size() > kMaximumIndexItems)
    throw Error("OUT_OF_RANGE", "A style index list holds 1 to 256 items.",
                {{"items", tokens.size()}});
  QJsonArray items;
  for (const QString& token : tokens) items.append(indexToken(token));
  return items;
}

void validateIndexListStored(TParam* param, const QJsonObject&,
                             const AutomationFxCurveScope& scope) {
  try {
    parseIndexList(stringOf(param)->getValue());
  } catch (Error& error) {
    error.details.insert("parameter", scope.parameter);
    throw;
  }
}

QJsonValue indexListDefault(TParam* param) {
  return parseIndexList(stringOf(param)->getDefaultValue());
}

QJsonValue indexListValue(TParam* param, double) {
  return parseIndexList(stringOf(param)->getValue());
}

void requireStyleId(const QJsonValue& value) {
  validateAutomationFxNumber(value, numberRange(0, kMaximumStyleId, true));
}

void validateIndexItem(const QJsonValue& item) {
  if (!item.isArray()) return requireStyleId(item);
  const QJsonArray range = item.toArray();
  if (range.size() != 2)
    throw Error("INVALID_PARAMS", "A style index range is [first, last].");
  requireStyleId(range[0]);
  requireStyleId(range[1]);
  if (range[0].toInt() > range[1].toInt())
    throw Error("OUT_OF_RANGE", "A style index range runs upwards.",
                {{"item", item}});
}

void validateIndexListValue(const QJsonValue& value, const QJsonObject&,
                            const AutomationFxEdit&) {
  const QJsonArray items = requireArray(value, "A style index list");
  if (items.isEmpty() || items.size() > kMaximumIndexItems)
    throw Error("OUT_OF_RANGE", "A style index list holds 1 to 256 items.",
                {{"items", items.size()}});
  for (const QJsonValue& item : items) validateIndexItem(item);
}

void applyIndexList(TParam* param, const QJsonValue& value,
                    const AutomationFxEdit&) {
  QStringList items;
  for (const QJsonValue& item : value.toArray())
    items.append(item.isArray() ? QString("%1-%2")
                                      .arg(item.toArray()[0].toInt())
                                      .arg(item.toArray()[1].toInt())
                                : QString::number(item.toInt()));
  stringOf(param)->setValue(items.join(',').toStdWString());
}

bool unchangedIndexList(TParam* param, const QJsonValue& value,
                        const AutomationFxEdit&) {
  return indexListValue(param, 0) == value;
}

const AutomationFxParameterKind kRange{
    "range",    isRange,       rangeSchema, validateRangeStored,
    clampRange, rangeDefault,  rangeValue,  validateRangeValue,
    applyRange, unchangedRange};
const AutomationFxParameterKind kSpectrum{
    "spectrum",    isSpectrum,       spectrumSchema, validateSpectrumStored,
    nullptr,       spectrumDefault,  spectrumValue,  validateSpectrumValue,
    applySpectrum, unchangedSpectrum};
const AutomationFxParameterKind kText{
    "text",    nullptr,      textSchema, validateTextStored,
    nullptr,   textDefault,  textValue,  validateTextValue,
    applyText, unchangedText};
const AutomationFxParameterKind kFont{
    "font",    isFont,       fontSchema, validateFontStored,
    nullptr,   fontDefault,  fontValue,  validateFontValue,
    applyFont, unchangedFont};
const AutomationFxParameterKind kStyleIndexList{"style_index_list",
                                                nullptr,
                                                indexListSchema,
                                                validateIndexListStored,
                                                nullptr,
                                                indexListDefault,
                                                indexListValue,
                                                validateIndexListValue,
                                                applyIndexList,
                                                unchangedIndexList};

}  // namespace

const std::vector<const AutomationFxParameterKind*>& automationFxTitleKinds() {
  static const std::vector<const AutomationFxParameterKind*> kinds{
      &kRange, &kSpectrum, &kText, &kFont, &kStyleIndexList};
  return kinds;
}

}  // namespace GroundzeroAutomation
