#pragma once

// The timing planner shared by timeline.retime (w6-structure Part B, T3) and
// the storyboard interval move (W7:9): one row map, one classification of
// curves and one reason vocabulary (D-TR-10), so both tools treat the same
// curve the same way.

#include "automation_animation.h"
#include "automation_bake_report.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

class TDoubleParam;

namespace GroundzeroAutomation {

/// Track kinds of a timing plan.
namespace TimingKind {
inline const QString Cells          = "cells";
inline const QString StageCurve     = "stage_curve";
inline const QString FxCurve        = "fx_curve";
inline const QString OffsetLayer    = "offset_layer";
inline const QString Remap          = "remap";
inline const QString Sound          = "sound";
inline const QString Pins           = "pins";
inline const QString Notes          = "notes";
inline const QString CellMarks      = "cell_marks";
inline const QString Tags           = "tags";
inline const QString NestedInstance = "nested_instance";
}  // namespace TimingKind

/// Treatments of a track.
namespace TimingTreatment {
inline const QString Exact    = "exact";
inline const QString Bake     = "bake";
inline const QString Blocked  = "blocked";
inline const QString Excluded = "excluded";
}  // namespace TimingTreatment

/// Reasons: the S2 vocabulary of the audio-dialogue contract, then the ones
/// timeline.retime adds (w6-structure 5.1, amendment-w6-structure-6).
namespace TimingReason {
inline const QString Expression         = "expression";
inline const QString Cycle              = "cycle";
inline const QString TimeRemap          = "time_remap";
inline const QString NonKeyframeSegment = "non_keyframe_segment";
inline const QString StepNotOne         = "step_not_one";
inline const QString UnrepresentableCut = "unrepresentable_cut";
inline const QString OffsetLayer        = "offset_layer";
inline const QString Locked             = "locked";
inline const QString SoundStretch       = "sound_stretch";
inline const QString PinStretch         = "pin_stretch";
inline const QString NestedDefinition   = "nested_definition";
inline const QString ExcludedByCaller   = "excluded_by_caller";
}  // namespace TimingReason

/// Loss kinds of a timing plan (the consequence protocol's kinds).
QStringList timingLossKinds();

/// How rows move in one coordinated retime (D-TR-8: an interval is a start
/// row and a length). Rows before `start` never move.
///
/// - insert: `rows` blank rows appear at `start`; rows from `start` on move
///   down by `rows`.
/// - remove: rows `start..start+rows-1` go; later rows move up by `rows`.
/// - stretch: rows `start..start+length-1` become `newLength` rows; a frame
///   f inside maps to start + (f - start) * newLength / length; later rows
///   move by newLength - length.
class TimingRowMap final {
public:
  enum class Kind { Insert, Remove, Stretch };

  static TimingRowMap insert(int start, int rows);
  static TimingRowMap remove(int start, int rows);
  static TimingRowMap stretch(int start, int length, int newLength);

  Kind kind() const { return m_kind; }
  int start() const { return m_start; }
  /// Old rows the edit spans: 0 for insert, the removed rows, the length.
  int oldLength() const { return m_oldLength; }
  /// New rows the edit spans: the inserted rows, 0 for remove, newLength.
  int newLength() const { return m_newLength; }
  /// How far rows after the edit move.
  int delta() const { return m_newLength - m_oldLength; }

  /// Whether an old row is removed.
  bool removes(qint64 row) const;
  /// The exact image of an old integer frame; false when the frame is
  /// removed or its image is not an integer frame.
  bool image(qint64 frame, qint64& result) const;
  /// The continuous image of an old frame; a removed frame maps to start.
  double continuousImage(double frame) const;
  /// The old frame a new frame shows: inverse of continuousImage, inserted
  /// rows show `start`.
  double preimage(double frame) const;
  /// The row an old row's annotation moves to: removed rows go to start,
  /// stretched rows to the floor of their image.
  int place(int row) const;
  /// How long a segment from old frame a to old frame b becomes, divided by
  /// its old length (1 when a == b).
  double segmentRatio(double a, double b) const;
  /// The map that undoes this one when nothing was lost.
  TimingRowMap inverse() const;

private:
  Kind m_kind     = Kind::Insert;
  int m_start     = 0;
  int m_oldLength = 0;
  int m_newLength = 0;
};

/// How a timing plan treats curves that cannot move exactly.
struct TimingCurvePolicy final {
  bool bakeInexact = false;
  /// Baked keys are constant instead of linear.
  bool constantKeys = false;
};

/// The plan of one curve under a row map.
struct TimingCurvePlan final {
  /// True when the map changes neither the keys nor what the curve reads.
  bool unchanged = true;
  /// exact, bake or blocked (meaningful when not unchanged).
  QString treatment;
  QStringList reasons;
  /// The replacement records (exact and bake).
  AnimationCurveEdit edit;
  bool baked = false;
  BakeReport report;
  /// Rows the bake writes (0 unless baked).
  int bakedRows = 0;
};

/// Plan one curve: exact when every key lands on an integer row and no key
/// is removed (keys move, speed and ease handles scale with their segment,
/// steps scale with a stretched segment); a curve whose keys do not land,
/// whose step would not stay whole, or that loses a key in a removed span
/// is baked under policy.bakeInexact (at every integer row from its first to
/// its last moved key, the default kept) and blocked otherwise. A segment
/// that reads time (an expression or similar-shape text using the frame or
/// cycle(), a similar-shape offset, a file key) and reaches a moved row
/// blocks the curve (expression, non_keyframe_segment); so does a bake of a
/// cyclic curve (cycle) or of a curve with any live segment. Nothing is
/// changed.
///
/// Throws:
///   Error: resource_limit when a bake would span more than MaxBakeRows.
TimingCurvePlan planTimingCurve(const TDoubleParam& curve,
                                const TimingRowMap& map,
                                const TimingCurvePolicy& policy);

/// Whether an exact plan's edit, applied to a copy of `curve` and moved back
/// by map.inverse(), gives back every stored key of `curve` exactly.
bool timingCurveRoundTrips(const TDoubleParam& curve, const TimingRowMap& map,
                           const AnimationCurveEdit& edit);

/// Domain tests of the planner (tests/automation_timeline_retime_test.cpp).
void runAutomationTimingPlanTests();

}  // namespace GroundzeroAutomation
