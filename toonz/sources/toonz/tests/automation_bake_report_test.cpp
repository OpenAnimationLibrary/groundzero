#include "automation_bake_report.h"
#include "automation_schema_check.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tgrammar.h"

#include <QJsonArray>

#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

namespace GroundzeroAutomation {
namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error("Bake report: " + message);
}

TDoubleKeyframe key(double frame, double value, TDoubleKeyframe::Type type) {
  TDoubleKeyframe result(frame, value);
  result.m_type       = type;
  result.m_isKeyframe = true;
  return result;
}

TDoubleParamP curveOf(const std::vector<TDoubleKeyframe>& keys) {
  TDoubleParamP curve(new TDoubleParam());
  for (const TDoubleKeyframe& each : keys) curve->setKeyframe(each);
  return curve;
}

// A bake as every user writes it: one linear key per integer frame of the
// range, valued as the original there.
TDoubleParamP bakedEveryFrame(const BakeSampler& original,
                              const BakeRange& range) {
  TDoubleParamP baked(new TDoubleParam());
  for (int row = range.startRow; row <= range.endRow; ++row)
    baked->setKeyframe(key(row, original(row), TDoubleKeyframe::Linear));
  return baked;
}

BakeSampler samplerOf(const TDoubleParamP& curve) {
  return [curve](double frame) { return curve->getValue(frame); };
}

// The report fits the schema fragment the tools put in their success shape.
void requireSchema(const BakeReport& report) {
  validate(report.toJsonObject(), bakeReportSchema(), "report", 0);
}

QStringList lost(const BakeReport& report) { return report.interpolationLost; }

void exactBake() {
  const TDoubleParamP original =
      curveOf({key(0, 0, TDoubleKeyframe::SpeedInOut),
               key(12, 60, TDoubleKeyframe::Linear),
               key(24, 30, TDoubleKeyframe::Linear)});
  const BakeRange range{0, 24};
  const TDoubleParamP baked = bakedEveryFrame(samplerOf(original), range);
  const BakeReport report   = measureBake(*original, *baked, range);
  requireSchema(report);
  require(report.maxAbsDeviation == 0, "a bake at every frame deviates");
  require(report.exactAt() == "all_integer_frames_in_range",
          "an exact bake is not exact at every integer frame");
  require(lost(report) == QStringList{"speed_in_out"},
          "an exact bake does not report the speed segment it replaced");
  require(!report.liveLinkLost, "a keyframe bake reports a lost live link");
  const QJsonObject json = report.toJsonObject();
  require(json.value("sampled_range").toObject() ==
              QJsonObject{{"start_row", 0}, {"end_row", 24}},
          "the sampled range is not the bake range");
}

// Linear 0..100 over ten frames, baked as two constant keys: the bake holds 0
// until frame 10, so frame 9 is 90 away.
void inexactBake() {
  const TDoubleParamP original =
      curveOf({key(0, 0, TDoubleKeyframe::Linear),
               key(10, 100, TDoubleKeyframe::Linear)});
  const TDoubleParamP baked =
      curveOf({key(0, 0, TDoubleKeyframe::Constant),
               key(10, 100, TDoubleKeyframe::Constant)});
  const BakeReport report = measureBake(*original, *baked, {0, 10});
  requireSchema(report);
  require(report.maxAbsDeviation == 90,
          "the known deviation of 90 is not measured");
  require(report.exactAt() == "sampled_frames_only",
          "an inexact bake claims exactness");
  require(lost(report) == QStringList{"linear"},
          "the lost linear segment is missing");
  const BakeReport inner = measureBake(*original, *baked, {10, 10});
  require(inner.maxAbsDeviation == 0 && inner.interpolationLost.isEmpty(),
          "a range past the keys reports the segments before it");
}

// A cycle repeats past the last key adding the last value minus the first;
// a bake keyed at every frame of the range matches it there and loses only
// the repetition.
void cycledSource() {
  const TDoubleParamP original = curveOf(
      {key(0, 0, TDoubleKeyframe::Linear), key(4, 8, TDoubleKeyframe::Linear)});
  original->enableCycle(true);
  require(original->getValue(11) == 22, "the cycled source does not repeat");
  const BakeRange range{0, 11};
  const TDoubleParamP baked = bakedEveryFrame(samplerOf(original), range);
  const BakeReport report   = measureBake(*original, *baked, range);
  requireSchema(report);
  require(report.maxAbsDeviation == 0, "the cycled source is not matched");
  require(lost(report) == QStringList{"cycle"},
          "the lost cycle is not reported");
  const BakeReport inside = measureBake(*original, *baked, {0, 4});
  require(inside.interpolationLost.isEmpty(),
          "a range inside the key span reports a lost cycle");
  const TDoubleParamP tight = curveOf(
      {key(0, 0, TDoubleKeyframe::Linear), key(1, 1, TDoubleKeyframe::Linear)});
  tight->enableCycle(true);
  try {
    measureBake(*tight, *tight, {990000, 999999});
    require(false, "a range past two million repeats is measured");
  } catch (const Error& error) {
    require(error.code == "resource_limit", "the repeat budget is not refused");
  }
}

void liveLinkLost() {
  TSyntax::Grammar grammar;
  TDoubleParamP original(new TDoubleParam());
  original->setGrammar(&grammar);
  TDoubleKeyframe expression  = key(0, 0, TDoubleKeyframe::Expression);
  expression.m_expressionText = "frame*2";
  original->setKeyframe(expression);
  original->setKeyframe(key(10, 0, TDoubleKeyframe::Linear));
  const BakeRange range{0, 10};
  const TDoubleParamP baked = bakedEveryFrame(samplerOf(original), range);
  const BakeReport report   = measureBake(*original, *baked, range);
  requireSchema(report);
  require(lost(report) == QStringList{"expression"} && report.liveLinkLost,
          "a baked expression does not report the lost live link");
}

// An effective channel read from two curves: the kinds of both count.
void samplerOriginal() {
  const TDoubleParamP base = curveOf(
      {key(0, 0, TDoubleKeyframe::Linear), key(8, 8, TDoubleKeyframe::Linear)});
  const TDoubleParamP layer   = curveOf({key(0, 0, TDoubleKeyframe::EaseInOut),
                                         key(8, 4, TDoubleKeyframe::Linear)});
  const BakeSampler effective = [&](double frame) {
    return base->getValue(frame) + layer->getValue(frame);
  };
  const BakeRange range{0, 8};
  const TDoubleParamP baked = bakedEveryFrame(effective, range);
  const BakeReport report   = measureBake(
      effective, {base.getPointer(), layer.getPointer()}, *baked, range);
  requireSchema(report);
  require(report.maxAbsDeviation == 0, "the effective channel is not matched");
  require(lost(report) == QStringList{"ease_in_out"},
          "the layer's ease segment is not reported");
}

void requireError(const BakeRange& range, const char* code) {
  const TDoubleParamP flat = curveOf({key(0, 1, TDoubleKeyframe::Linear)});
  try {
    measureBake(*flat, *flat, range);
  } catch (const Error& error) {
    require(error.code == code, "range " + std::to_string(range.startRow) +
                                    ".." + std::to_string(range.endRow) +
                                    " refused as " + error.code.toStdString());
    return;
  }
  require(false, "range " + std::to_string(range.startRow) + ".." +
                     std::to_string(range.endRow) + " is measured");
}

void requireOutsideProfile(double value, const char* curve) {
  const TDoubleParamP flat = curveOf({key(0, 1, TDoubleKeyframe::Linear)});
  const BakeSampler bad    = [value](double frame) {
    return frame == 3 ? value : 1.0;
  };
  try {
    if (std::string(curve) == "original")
      measureBake(bad, {flat.getPointer()}, *flat, {0, 5});
    else
      measureBake(samplerOf(flat), {flat.getPointer()},
                  *curveOf({key(0, value, TDoubleKeyframe::Linear)}), {0, 5});
  } catch (const Error& error) {
    require(error.code == "native_error" &&
                error.details.value("reason") == "sample_outside_profile" &&
                error.details.value("curve") == curve,
            "a sample outside the profile is not refused by name");
    return;
  }
  require(false, "a sample outside the profile is measured");
}

void bounds() {
  requireError({-1, 4}, "invalid_params");
  requireError({5, 4}, "invalid_params");
  requireError({0, MaxBakeRow + 1}, "invalid_params");
  requireError({0, MaxBakeRows}, "resource_limit");
  const TDoubleParamP flat = curveOf({key(0, 1, TDoubleKeyframe::Linear)});
  const BakeReport widest =
      measureBake(*flat, *flat, {MaxBakeRow - MaxBakeRows + 1, MaxBakeRow});
  requireSchema(widest);
  require(widest.maxAbsDeviation == 0 && widest.interpolationLost.isEmpty(),
          "the widest range of a flat curve is not exact");
  requireOutsideProfile(std::numeric_limits<double>::quiet_NaN(), "original");
  requireOutsideProfile(1000001, "original");
  requireOutsideProfile(-1000001, "baked");
}

}  // namespace

void runAutomationBakeReportTests() {
  exactBake();
  inexactBake();
  cycledSource();
  liveLinkLost();
  samplerOriginal();
  bounds();
}

}  // namespace GroundzeroAutomation
