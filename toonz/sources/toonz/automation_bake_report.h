#pragma once

#include "automation.h"

#include <QJsonObject>
#include <QStringList>

#include <functional>
#include <vector>

class TDoubleParam;

namespace GroundzeroAutomation {

/// Rows of a bake, inclusive and zero-based: row r is curve frame r.
struct BakeRange final {
  int startRow = 0;
  int endRow   = 0;
};

/// The shared bake report of W6 (w6-structure SA-11), returned by every tool
/// that replaces a curve with sampled keys: offset_layer.bake (w6-rigs RA-3),
/// expression.bake (E2), animation.retime_curve with bake_policy (T2),
/// timeline.retime (T3) and subxsheet.collapse with a bake (X2).
struct BakeReport final {
  BakeRange sampledRange;
  /// The largest |original - baked| over every integer frame of the range.
  double maxAbsDeviation = 0;
  /// Interpolation kinds of the original over the range that the baked curve
  /// no longer has there, in TDoubleKeyframe::Type order ("constant",
  /// "linear", "speed_in_out", "ease_in_out", "ease_in_out_percentage",
  /// "exponential", "expression", "file", "similar_shape"), then "cycle" when
  /// the original repeats and the baked curve does not.
  QStringList interpolationLost;
  /// Whether the bake dropped a curve that reads something else: an
  /// expression, file or similar-shape segment is in interpolationLost.
  bool liveLinkLost = false;

  /// "all_integer_frames_in_range" when maxAbsDeviation is 0, else
  /// "sampled_frames_only".
  QString exactAt() const;
  /// The report as bakeReportSchema() describes it.
  QJsonObject toJsonObject() const;
};

/// The value of an original at a curve frame, for a bake whose original is
/// not one curve (an offset layer's effective channel: base, layers and
/// weights together).
using BakeSampler = std::function<double(double frame)>;

/// The largest number of rows one report samples.
constexpr int MaxBakeRows = 10000;
/// The last row a report may name.
constexpr int MaxBakeRow = 999999;

/// Compare `original` (a clone taken before the bake) with `baked` at every
/// integer frame of `range`. Neither curve is changed.
///
/// Throws:
///   Error: invalid_params when the range is inverted or outside rows
///   0..999999; resource_limit when it spans more than 10,000 rows, or when a
///   cyclic curve would need more than 2,000,000 repeats over it
///   (requireAnimationSampleBudget); native_error with details.reason
///   sample_outside_profile, the row and the curve ("original" or "baked")
///   when a sample is not finite or outside +-1,000,000.
BakeReport measureBake(const TDoubleParam& original, const TDoubleParam& baked,
                       const BakeRange& range);

/// The same for an original given as a sampler: `curves` are the curves it
/// reads (for interpolationLost and liveLinkLost). The caller bounds the
/// sampler's cost; the cycle budget is checked on `curves` and `baked`.
BakeReport measureBake(const BakeSampler& original,
                       const std::vector<const TDoubleParam*>& curves,
                       const TDoubleParam& baked, const BakeRange& range);

/// The output-schema fragment of one bake report, for the success shape of a
/// tool that returns it (w6-structure shared_objects.bake_report, with
/// exact_at limited to the two values a sampled comparison can establish).
QJsonObject bakeReportSchema();

/// Domain tests of the measurer (tests/automation_bake_report_test.cpp).
void runAutomationBakeReportTests();

}  // namespace GroundzeroAutomation
