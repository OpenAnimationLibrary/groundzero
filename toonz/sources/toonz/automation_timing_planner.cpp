#include "automation_timing_planner.h"

#include "automation.h"
#include "automation_expression_scan.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"

#include <algorithm>
#include <cmath>

namespace GroundzeroAutomation {

QStringList timingLossKinds() {
  return {"baked_curves", "excluded_tracks", "dropped_cell_marks"};
}

// ------------------------------------------------------------------ row map

TimingRowMap TimingRowMap::insert(int start, int rows) {
  TimingRowMap map;
  map.m_kind      = Kind::Insert;
  map.m_start     = start;
  map.m_newLength = rows;
  return map;
}

TimingRowMap TimingRowMap::remove(int start, int rows) {
  TimingRowMap map;
  map.m_kind      = Kind::Remove;
  map.m_start     = start;
  map.m_oldLength = rows;
  return map;
}

TimingRowMap TimingRowMap::stretch(int start, int length, int newLength) {
  TimingRowMap map;
  map.m_kind      = Kind::Stretch;
  map.m_start     = start;
  map.m_oldLength = length;
  map.m_newLength = newLength;
  return map;
}

TimingRowMap TimingRowMap::move(int first, int last, int insertion) {
  TimingRowMap map;
  map.m_kind      = Kind::Move;
  map.m_first     = first;
  map.m_last      = last;
  map.m_insertion = insertion;
  map.m_start     = first;
  if (insertion > last + 1) {
    map.m_oldLength = map.m_newLength = insertion - first;
  } else if (insertion < first) {
    map.m_start     = insertion;
    map.m_oldLength = map.m_newLength = last - insertion + 1;
  }
  return map;
}

qint64 TimingRowMap::moveSource(qint64 row) const {
  if (row < m_start || row >= qint64(m_start) + m_oldLength) return row;
  const int length = m_last - m_first + 1;
  if (m_insertion > m_last + 1) {
    const int between = m_insertion - m_last - 1;
    return row < qint64(m_first) + between ? row + length : row - between;
  }
  return row < qint64(m_insertion) + length ? row + (m_first - m_insertion)
                                            : row - length;
}

qint64 TimingRowMap::moveDestination(qint64 row) const {
  if (row < m_start || row >= qint64(m_start) + m_oldLength) return row;
  const int length = m_last - m_first + 1;
  if (m_insertion > m_last + 1) {
    const int between = m_insertion - m_last - 1;
    return row <= m_last ? row + between : row - length;
  }
  return row >= m_first ? row - (m_first - m_insertion) : row + length;
}

bool TimingRowMap::removes(qint64 row) const {
  return m_kind == Kind::Remove && row >= m_start &&
         row < qint64(m_start) + m_oldLength;
}

bool TimingRowMap::image(qint64 frame, qint64& result) const {
  if (m_kind == Kind::Move) {
    result = moveDestination(frame);
    return true;
  }
  if (frame < m_start) {
    result = frame;
    return true;
  }
  if (removes(frame)) return false;
  const qint64 end = qint64(m_start) + m_oldLength;
  if (m_kind != Kind::Stretch || frame >= end) {
    result = frame + delta();
    return true;
  }
  const qint64 scaled = (frame - m_start) * m_newLength;
  if (scaled % m_oldLength != 0) return false;
  result = m_start + scaled / m_oldLength;
  return true;
}

double TimingRowMap::continuousImage(double frame) const {
  if (m_kind == Kind::Move) {
    const double whole = std::floor(frame);
    return double(moveDestination(qint64(whole))) + (frame - whole);
  }
  if (frame < m_start) return frame;
  const double end = double(m_start) + m_oldLength;
  if (m_kind == Kind::Remove && frame < end) return m_start;
  if (m_kind != Kind::Stretch || frame >= end) return frame + delta();
  return m_start + (frame - m_start) * m_newLength / m_oldLength;
}

double TimingRowMap::preimage(double frame) const {
  if (m_kind == Kind::Move) {
    const double whole = std::floor(frame);
    return double(moveSource(qint64(whole))) + (frame - whole);
  }
  if (frame < m_start) return frame;
  const double end = double(m_start) + m_newLength;
  if (m_kind == Kind::Insert && frame < end) return m_start;
  if (m_kind != Kind::Stretch || frame >= end) return frame - delta();
  return m_start + (frame - m_start) * m_oldLength / m_newLength;
}

int TimingRowMap::place(int row) const {
  return int(std::floor(continuousImage(row)));
}

double TimingRowMap::segmentRatio(double a, double b) const {
  if (b <= a) return 1;
  return (continuousImage(b) - continuousImage(a)) / (b - a);
}

TimingRowMap TimingRowMap::inverse() const {
  switch (m_kind) {
  case Kind::Insert:
    return remove(m_start, m_newLength);
  case Kind::Remove:
    return insert(m_start, m_oldLength);
  case Kind::Stretch:
    return stretch(m_start, m_newLength, m_oldLength);
  case Kind::Move: {
    if (m_oldLength == 0) return *this;
    const int length = m_last - m_first + 1;
    if (m_insertion > m_last + 1)
      return move(m_insertion - length, m_insertion - 1, m_first);
    return move(m_insertion, m_insertion + length - 1, m_last + 1);
  }
  }
  return *this;
}

// ------------------------------------------------------------------- curves

namespace {

constexpr qint64 MaxCurveFrame = 1000000;

bool isLiveKey(const TDoubleKeyframe& key) {
  return key.m_type == TDoubleKeyframe::Expression ||
         key.m_type == TDoubleKeyframe::SimilarShape ||
         key.m_type == TDoubleKeyframe::File;
}

bool scalesHandles(TDoubleKeyframe::Type type) {
  return type == TDoubleKeyframe::SpeedInOut ||
         type == TDoubleKeyframe::EaseInOut;
}

// Why a live segment's values depend on the frame it is read at: its text
// reads the frame or calls cycle(), a reference takes a frame argument, a
// similar-shape key reads its reference at an offset, a file key indexes its
// table by frame. Empty when it reads only other curves at the same frame.
QString timeReason(const TDoubleKeyframe& key) {
  if (key.m_type == TDoubleKeyframe::File)
    return TimingReason::NonKeyframeSegment;
  if (key.m_type == TDoubleKeyframe::SimilarShape &&
      key.m_similarShapeOffset != 0)
    return TimingReason::Expression;
  const ExpressionScan scan = scanExpression(key.m_expressionText);
  bool frameArgument        = false;
  for (const ExpressionReference& reference : scan.references)
    frameArgument = frameArgument || reference.frameArgument;
  if (!scan.admitted() || scan.usesFrame || frameArgument)
    return TimingReason::Expression;
  return {};
}

struct KeyImages final {
  std::vector<qint64> frames;
  bool moved   = false;
  bool cut     = false;  // a key in a removed span
  bool inexact = false;  // a key lands between rows
};

KeyImages keyImages(const TDoubleParam& curve, const TimingRowMap& map) {
  KeyImages images;
  for (int index = 0; index < curve.getKeyframeCount(); ++index) {
    const double frame = curve.keyframeIndexToFrame(index);
    qint64 image       = 0;
    if (frame != std::floor(frame)) {
      images.inexact = true;
      image          = qint64(std::floor(map.continuousImage(frame)));
    } else if (map.removes(qint64(frame))) {
      images.cut = true;
      image      = map.start();
    } else if (!map.image(qint64(frame), image)) {
      images.inexact = true;
      image          = qint64(std::floor(map.continuousImage(frame)));
    }
    images.moved = images.moved || double(image) != frame;
    images.frames.push_back(image);
  }
  return images;
}

// Whether a segment from key `index` reaches a row the map moves.
bool segmentReachesEdit(const TDoubleParam& curve, int index,
                        const TimingRowMap& map) {
  if (curve.isCycleEnabled()) return true;
  const int last = curve.getKeyframeCount() - 1;
  const double end =
      index < last ? curve.keyframeIndexToFrame(index + 1) : 1e18;
  return end > map.start();
}

QStringList liveReasons(const TDoubleParam& curve, const TimingRowMap& map) {
  QStringList reasons;
  for (int index = 0; index < curve.getKeyframeCount(); ++index) {
    const TDoubleKeyframe key = curve.getKeyframe(index);
    if (!isLiveKey(key) || !segmentReachesEdit(curve, index, map)) continue;
    const QString reason = timeReason(key);
    if (!reason.isEmpty() && !reasons.contains(reason)) reasons.append(reason);
  }
  return reasons;
}

bool hasLiveKey(const TDoubleParam& curve) {
  for (int index = 0; index < curve.getKeyframeCount(); ++index)
    if (isLiveKey(curve.getKeyframe(index))) return true;
  return false;
}

// The moved records: frames from the images, handles scaled with their
// segment, steps scaled with a stretched segment. False when a step would
// not stay whole.
bool movedKeys(const TDoubleParam& curve, const TimingRowMap& map,
               const KeyImages& images, std::vector<TDoubleKeyframe>& keys) {
  const int count = curve.getKeyframeCount();
  for (int index = 0; index < count; ++index)
    keys.push_back(curve.getKeyframe(index));
  for (int index = 0; index < count; ++index) {
    TDoubleKeyframe& key = keys[index];
    const double old     = key.m_frame;
    key.m_frame          = double(images.frames[index]);
    if (index + 1 >= count) continue;
    const double next = curve.keyframeIndexToFrame(index + 1);
    const double ratio =
        (double(images.frames[index + 1]) - key.m_frame) / (next - old);
    if (scalesHandles(key.m_type)) {
      key.m_speedOut.x *= ratio;
      keys[index + 1].m_speedIn.x *= ratio;
    }
    if (key.m_step > 1 && map.kind() == TimingRowMap::Kind::Stretch &&
        ratio != 1) {
      const double step = key.m_step * ratio;
      if (step != std::floor(step) || step < 2 || step > 1000) return false;
      key.m_step = int(step);
    }
  }
  return true;
}

// Whether the moved curve stays inside the profile the curve is in now.
bool keepsProfile(const TDoubleParam& curve, const AnimationCurveEdit& edit) {
  TDoubleParamP moved(new TDoubleParam(curve));
  applyAnimationCurveEdit(*moved, edit);
  const ExpressionKeys live{true, {}};
  return animationUnsupportedReason(*moved, CyclePolicy::Allow, live) ==
         animationUnsupportedReason(curve, CyclePolicy::Allow, live);
}

void blockPlan(TimingCurvePlan& plan, const QStringList& reasons) {
  plan.treatment = TimingTreatment::Blocked;
  for (const QString& reason : reasons)
    if (!plan.reasons.contains(reason)) plan.reasons.append(reason);
}

// Bake every integer row from the first to the last moved key, valued as the
// original at the row's preimage; the default stays, the cycle is off.
void bakeCurve(const TDoubleParam& curve, const TimingRowMap& map,
               const TimingCurvePolicy& policy, TimingCurvePlan& plan) {
  const double first = curve.keyframeIndexToFrame(0);
  const double last  = curve.keyframeIndexToFrame(curve.getKeyframeCount() - 1);
  const qint64 lo    = qint64(std::floor(map.continuousImage(first)));
  const qint64 hi    = qint64(std::ceil(map.continuousImage(last)));
  if (hi - lo + 1 > MaxBakeRows)
    throw Error("resource_limit",
                "A retime bakes at most 10,000 rows of one curve.",
                {{"first_row", lo}, {"last_row", hi}});
  if (lo < 0 || hi > MaxBakeRow)
    throw Error("scene_limit", "A baked key would lie past row 999999.");
  plan.edit.defaultValue = curve.getDefaultValue();
  plan.edit.cycle        = false;
  for (qint64 row = lo; row <= hi; ++row) {
    TDoubleKeyframe key(double(row), curve.getValue(map.preimage(row)));
    key.m_type = policy.constantKeys ? TDoubleKeyframe::Constant
                                     : TDoubleKeyframe::Linear;
    plan.edit.keys.push_back(key);
  }
  TDoubleParamP baked(new TDoubleParam(curve));
  applyAnimationCurveEdit(*baked, plan.edit);
  const BakeSampler original = [&curve, &map](double frame) {
    return curve.getValue(map.preimage(frame));
  };
  plan.report    = measureBake(original, {&curve}, *baked, {int(lo), int(hi)});
  plan.baked     = true;
  plan.bakedRows = int(hi - lo + 1);
  plan.treatment = TimingTreatment::Bake;
}

}  // namespace

TimingCurvePlan planTimingCurve(const TDoubleParam& curve,
                                const TimingRowMap& map,
                                const TimingCurvePolicy& policy) {
  TimingCurvePlan plan;
  if (curve.getKeyframeCount() == 0) return plan;
  if (map.kind() == TimingRowMap::Kind::Move) {
    if (map.oldLength() == 0) return plan;
    plan.unchanged = false;
    blockPlan(plan, {TimingReason::UnrepresentableCut});
    return plan;
  }
  const KeyImages images  = keyImages(curve, map);
  const QStringList live  = liveReasons(curve, map);
  const bool segmentMoves = images.moved || !live.isEmpty();
  if (!segmentMoves) return plan;
  plan.unchanged = false;
  if (!live.isEmpty()) {
    blockPlan(plan, live);
    return plan;
  }
  std::vector<TDoubleKeyframe> keys;
  const bool stepsWhole = movedKeys(curve, map, images, keys);
  QStringList inexact;
  if (images.cut || images.inexact)
    inexact.append(TimingReason::UnrepresentableCut);
  if (!stepsWhole) inexact.append(TimingReason::StepNotOne);
  for (const qint64 frame : images.frames)
    if (frame < 0 || frame > MaxCurveFrame)
      inexact.append(TimingReason::UnrepresentableCut);
  if (inexact.isEmpty()) {
    plan.edit.keys         = keys;
    plan.edit.defaultValue = curve.getDefaultValue();
    plan.edit.cycle        = curve.isCycleEnabled();
    plan.edit.changed      = true;
    plan.treatment         = TimingTreatment::Exact;
    if (!keepsProfile(curve, plan.edit))
      blockPlan(plan, {TimingReason::UnrepresentableCut});
    return plan;
  }
  plan.reasons = inexact;
  plan.reasons.removeDuplicates();
  if (!policy.bakeInexact) {
    blockPlan(plan, {});
    return plan;
  }
  if (curve.isCycleEnabled()) {
    blockPlan(plan, {TimingReason::Cycle});
    return plan;
  }
  if (hasLiveKey(curve)) {
    blockPlan(plan, {TimingReason::Expression});
    return plan;
  }
  bakeCurve(curve, map, policy, plan);
  plan.edit.changed = true;
  return plan;
}

namespace {

bool sameTimingKey(const TDoubleKeyframe& a, const TDoubleKeyframe& b) {
  return a.m_frame == b.m_frame && a.m_value == b.m_value &&
         a.m_type == b.m_type && a.m_step == b.m_step &&
         a.m_speedIn == b.m_speedIn && a.m_speedOut == b.m_speedOut &&
         a.m_linkedHandles == b.m_linkedHandles &&
         a.m_expressionText == b.m_expressionText &&
         a.m_similarShapeOffset == b.m_similarShapeOffset;
}

}  // namespace

bool timingCurveRoundTrips(const TDoubleParam& curve, const TimingRowMap& map,
                           const AnimationCurveEdit& edit) {
  TDoubleParamP moved(new TDoubleParam(curve));
  applyAnimationCurveEdit(*moved, edit);
  const TimingCurvePlan back =
      planTimingCurve(*moved, map.inverse(), TimingCurvePolicy{});
  TDoubleParamP restored(new TDoubleParam(*moved));
  if (!back.unchanged) {
    if (back.treatment != TimingTreatment::Exact) return false;
    applyAnimationCurveEdit(*restored, back.edit);
  }
  if (restored->getKeyframeCount() != curve.getKeyframeCount() ||
      restored->isCycleEnabled() != curve.isCycleEnabled())
    return false;
  for (int index = 0; index < curve.getKeyframeCount(); ++index)
    if (!sameTimingKey(restored->getKeyframe(index), curve.getKeyframe(index)))
      return false;
  return true;
}

}  // namespace GroundzeroAutomation
