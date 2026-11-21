#include "automation_bake_report.h"

#include "automation_animation.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"

#include <QJsonArray>

#include <algorithm>
#include <cmath>
#include <set>

namespace GroundzeroAutomation {
namespace {

constexpr double MaxSample = 1000000;

// The report's name of each segment type, indexed by TDoubleKeyframe::Type.
const char* segmentKindName(TDoubleKeyframe::Type type) {
  switch (type) {
  case TDoubleKeyframe::Constant:
    return "constant";
  case TDoubleKeyframe::Linear:
    return "linear";
  case TDoubleKeyframe::SpeedInOut:
    return "speed_in_out";
  case TDoubleKeyframe::EaseInOut:
    return "ease_in_out";
  case TDoubleKeyframe::EaseInOutPercentage:
    return "ease_in_out_percentage";
  case TDoubleKeyframe::Exponential:
    return "exponential";
  case TDoubleKeyframe::Expression:
    return "expression";
  case TDoubleKeyframe::File:
    return "file";
  case TDoubleKeyframe::SimilarShape:
    return "similar_shape";
  case TDoubleKeyframe::None:
    break;
  }
  return nullptr;
}

bool readsOtherData(TDoubleKeyframe::Type type) {
  return type == TDoubleKeyframe::Expression || type == TDoubleKeyframe::File ||
         type == TDoubleKeyframe::SimilarShape;
}

void requireBakeRange(const BakeRange& range) {
  const QJsonObject details{{"start_row", range.startRow},
                            {"end_row", range.endRow}};
  if (range.startRow < 0 || range.endRow > MaxBakeRow ||
      range.startRow > range.endRow)
    throw Error("invalid_params",
                "A bake range needs 0 <= start_row <= end_row <= 999999.",
                details);
  if (range.endRow - range.startRow + 1 > MaxBakeRows)
    throw Error("resource_limit",
                "A bake range covers at most 10000 rows; bake a shorter range.",
                details);
}

std::vector<double> bakeRows(const BakeRange& range) {
  std::vector<double> rows;
  rows.reserve(range.endRow - range.startRow + 1);
  for (int row = range.startRow; row <= range.endRow; ++row)
    rows.push_back(row);
  return rows;
}

// The segment types a curve shows at the frames of `range`: a segment counts
// when the open interval between its keys meets the range in curve time (at a
// key frame the curve is the key's value), the part of the range past the
// last key folded back into the key span when the curve repeats.
std::set<TDoubleKeyframe::Type> segmentKindsOver(const TDoubleParam& curve,
                                                 const BakeRange& range) {
  std::set<TDoubleKeyframe::Type> kinds;
  const int count = curve.getKeyframeCount();
  if (count < 2) return kinds;
  const double first = curve.getKeyframe(0).m_frame;
  const double last  = curve.getKeyframe(count - 1).m_frame;
  std::vector<std::pair<double, double>> spans{
      {double(range.startRow), double(range.endRow)}};
  if (curve.isCycleEnabled() && range.endRow > last) {
    const double past = range.endRow - std::max(last, double(range.startRow));
    spans.push_back({first, std::min(last, first + past)});
  }
  for (int index = 0; index + 1 < count; ++index) {
    const TDoubleKeyframe& key = curve.getKeyframe(index);
    const double end           = curve.getKeyframe(index + 1).m_frame;
    for (const auto& [from, to] : spans)
      if (key.m_frame < to && end > from) kinds.insert(key.m_type);
  }
  return kinds;
}

bool repeatsPast(const TDoubleParam& curve, const BakeRange& range) {
  const int count = curve.getKeyframeCount();
  return curve.isCycleEnabled() && count >= 2 &&
         range.endRow > curve.getKeyframe(count - 1).m_frame;
}

double bakeSample(const BakeSampler& curve, int row, const char* name) {
  const double value = curve(row);
  if (!std::isfinite(value) || std::abs(value) > MaxSample)
    throw Error(
        "native_error", "A bake sample is not finite or outside +-1000000.",
        {{"reason", "sample_outside_profile"}, {"row", row}, {"curve", name}});
  return value;
}

BakeReport measureAgainst(const BakeSampler& original,
                          const std::vector<const TDoubleParam*>& curves,
                          const TDoubleParam& baked, const BakeRange& range) {
  requireBakeRange(range);
  const std::vector<double> rows = bakeRows(range);
  for (const TDoubleParam* curve : curves)
    requireAnimationSampleBudget(*curve, rows);
  requireAnimationSampleBudget(baked, rows);
  const BakeSampler replacement = [&baked](double frame) {
    return baked.getValue(frame);
  };
  BakeReport report;
  report.sampledRange = range;
  for (int row = range.startRow; row <= range.endRow; ++row) {
    const double was = bakeSample(original, row, "original");
    const double now = bakeSample(replacement, row, "baked");
    report.maxAbsDeviation =
        std::max(report.maxAbsDeviation, std::abs(was - now));
  }
  std::set<TDoubleKeyframe::Type> before;
  bool repeated = false;
  for (const TDoubleParam* curve : curves) {
    const auto kinds = segmentKindsOver(*curve, range);
    before.insert(kinds.begin(), kinds.end());
    repeated = repeated || repeatsPast(*curve, range);
  }
  const auto after = segmentKindsOver(baked, range);
  for (const TDoubleKeyframe::Type type : before) {
    const char* name = segmentKindName(type);
    if (name == nullptr || after.count(type) != 0) continue;
    report.interpolationLost.append(name);
    report.liveLinkLost = report.liveLinkLost || readsOtherData(type);
  }
  if (repeated && !repeatsPast(baked, range))
    report.interpolationLost.append("cycle");
  return report;
}

}  // namespace

QString BakeReport::exactAt() const {
  return maxAbsDeviation == 0 ? "all_integer_frames_in_range"
                              : "sampled_frames_only";
}

QJsonObject BakeReport::toJsonObject() const {
  return {{"sampled_range", QJsonObject{{"start_row", sampledRange.startRow},
                                        {"end_row", sampledRange.endRow}}},
          {"exact_at", exactAt()},
          {"max_abs_deviation", maxAbsDeviation},
          {"interpolation_lost", QJsonArray::fromStringList(interpolationLost)},
          {"live_link_lost", liveLinkLost}};
}

BakeReport measureBake(const TDoubleParam& original, const TDoubleParam& baked,
                       const BakeRange& range) {
  return measureAgainst(
      [&original](double frame) { return original.getValue(frame); },
      {&original}, baked, range);
}

BakeReport measureBake(const BakeSampler& original,
                       const std::vector<const TDoubleParam*>& curves,
                       const TDoubleParam& baked, const BakeRange& range) {
  return measureAgainst(original, curves, baked, range);
}

QJsonObject bakeReportSchema() {
  const QJsonObject row{
      {"type", "integer"}, {"minimum", 0}, {"maximum", MaxBakeRow}};
  return {
      {"type", "object"},
      {"additionalProperties", false},
      {"required",
       QJsonArray{"exact_at", "interpolation_lost", "live_link_lost",
                  "max_abs_deviation", "sampled_range"}},
      {"properties",
       QJsonObject{
           {"sampled_range",
            QJsonObject{{"type", "object"},
                        {"additionalProperties", false},
                        {"required", QJsonArray{"end_row", "start_row"}},
                        {"properties",
                         QJsonObject{{"start_row", row}, {"end_row", row}}}}},
           {"exact_at",
            QJsonObject{{"type", "string"},
                        {"enum", QJsonArray{"sampled_frames_only",
                                            "all_integer_frames_in_range"}}}},
           {"max_abs_deviation", QJsonObject{{"type", "number"},
                                             {"minimum", 0},
                                             {"maximum", 2 * MaxSample}}},
           {"interpolation_lost",
            QJsonObject{
                {"type", "array"},
                {"minItems", 0},
                {"maxItems", 16},
                {"items", QJsonObject{{"type", "string"}, {"maxLength", 32}}}}},
           {"live_link_lost", QJsonObject{{"type", "boolean"}}}}}};
}

}  // namespace GroundzeroAutomation
