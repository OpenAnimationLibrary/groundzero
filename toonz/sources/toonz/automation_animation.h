#pragma once

#include "automation_bake_report.h"
#include "tdoublekeyframe.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <QString>

#include <string>
#include <vector>

class TDoubleParam;

namespace GroundzeroAutomation {

// Whether a cyclic curve is inside the profile of the caller's target. Stage
// base channels qualify cycles; weights, path positions and offset-layer
// curves keep refusing them.
enum class CyclePolicy { Refuse, Allow };

// The policy of one base channel of a stage object (a TStageObject::Channel):
// every base channel but the path position admits a cycle. The detached
// animation tools and the live snapshot both ask here.
CyclePolicy stageChannelCyclePolicy(int channel);

// Whether a key edit admits expression and similar-shape keys: only stage
// channels that admit them do (automation_expression.h); every other caller
// keeps refusing a curve that holds one. File keys and SeExpr texts are
// refused either way.
// The native unit name of an expression key's unit (inch, cm, mm, degree,
// percent, factor); empty for any other name.
std::string expressionNativeUnit(const QString& unit);

// The API name of a stored unit name, or the stored name when it has none.
QString expressionApiUnit(const std::string& native);

struct CurveDataRegistry;

struct ExpressionKeys final {
  bool admitted = false;
  // The units an expression key on the channel may name (expression_units).
  QStringList units;
  // The document's curve data, which file keys name (E3); null where file
  // keys are not admitted.
  const CurveDataRegistry* curveData = nullptr;
};

struct AnimationKeyEdit final {
  // Replacement or new records, ascending by frame.
  std::vector<TDoubleKeyframe> keys;
  // Key frames removed before the records are written.
  std::vector<int> deletedFrames;
  bool changed = false;
};

struct AnimationCurveEdit final {
  std::vector<TDoubleKeyframe> keys;
  double defaultValue = 0;
  bool cycle          = false;
  bool changed        = false;
};

// Prepare a whole-curve copy without changing either native parameter.
//
// Args:
//   source: Supported source curve, which may be editor-locked.
//   destination: Writable supported curve whose identity stays intact.
// Returns:
//   Independently owned key records and default value, fully validated.
// Throws:
//   Error: Unsupported, locked or out-of-bounds native content.
AnimationCurveEdit prepareAnimationCurveCopy(const TDoubleParam& source,
                                             const TDoubleParam& destination);

// Prepare exact rational time mapping, preserving values and native metadata.
//
// Args:
//   curve: Writable supported curve.
//   mapping: Bounded origin_frame, shift_frames and positive rational scale.
// Returns:
//   Validated replacement records without mutating the source curve.
// Throws:
//   Error: Nonintegral frame/step mapping or unsupported prospective content.
AnimationCurveEdit prepareAnimationCurveRetime(const TDoubleParam& curve,
                                               const QJsonObject& mapping);

// A whole-curve retime that bakes: the replacement records and the shared
// bake report (w6-structure SA-11) of the original against them.
struct AnimationCurveBake final {
  AnimationCurveEdit edit;
  BakeReport report;
};

// Prepare a retime whose map is not exact as a bake: one key at every integer
// row of `range`, valued as the retimed original there, with `constant` or
// linear interpolation and step 1; the default value stays, the cycle is
// dropped. The range must cover the retimed keys, so the baked curve holds
// the same values as the retimed original before and after it.
//
// Args:
//   curve: Writable supported curve.
//   mapping: Bounded origin_frame, shift_frames and positive rational scale.
//   range: Rows to bake, at most MaxBakeRows.
//   constant: Constant instead of linear interpolation between baked keys.
// Returns:
//   Validated replacement records and the report, the source unchanged.
// Throws:
//   Error: invalid_params with details.reason range_short_of_keys and the
//   rows the retimed keys span; resource_limit beyond MaxBakeRows or the
//   cycle budget; the errors of measureBake and of the whole-curve checks.
AnimationCurveBake prepareAnimationCurveRetimeBake(const TDoubleParam& curve,
                                                   const QJsonObject& mapping,
                                                   const BakeRange& range,
                                                   bool constant);

// Whether the curve has an expression, similar-shape or file segment: keys
// whose values a retime cannot move exactly.
bool animationCurveHasLiveSegment(const TDoubleParam& curve);

// Apply prepared records to the existing destination, preserving its identity.
void applyAnimationCurveEdit(TDoubleParam& destination,
                             const AnimationCurveEdit& edit);

// Prepare a complete sparse key edit without modifying the source curve.
//
// Args:
//   curve: Native base curve whose current metadata must be preserved.
//   keys: Proposed records with independent incoming and outgoing controls.
// Returns:
//   Validated replacements and whether applying them changes native key state.
// Throws:
//   Error: Unsupported content, locked curve, invalid records or interval
//   bounds.
AnimationKeyEdit prepareAnimationKeyEdit(
    const TDoubleParam& curve, const QJsonArray& keys,
    CyclePolicy policy                = CyclePolicy::Refuse,
    const ExpressionKeys& expressions = {});

// Validate deletion on an isolated prospective curve before changing native
// data.
void validateAnimationKeyDeletion(const TDoubleParam& curve,
                                  const std::vector<int>& frames,
                                  CyclePolicy policy = CyclePolicy::Refuse);

// Prepare the editor's Set Breakdown Key: split the segment containing
// request.frame and give the new key either request.favour_percent of the way
// from the previous key's value to the next one's, or request.value.
//
// Args:
//   curve: Writable native base curve; it is not modified.
//   request: frame, and exactly one of favour_percent or value.
// Returns:
//   The new key and the segment ends whose facing handle changed, ascending.
// Throws:
//   Error: locked, unsupported content, a frame that is a key or lies outside
//   the keys, or a result outside the profile.
AnimationKeyEdit prepareAnimationBreakdown(
    const TDoubleParam& curve, const QJsonObject& request,
    CyclePolicy policy = CyclePolicy::Refuse);

// Prepare a shift of whole key records by frame_offset frames and value_offset.
// The key order is kept and every unselected key is left unchanged; a shift
// that would cross or land on another key, leave a handle outside its segment
// or change a key's incoming control kind is refused.
AnimationKeyEdit prepareAnimationKeyMove(
    const TDoubleParam& curve, const std::vector<int>& frames, int frameOffset,
    double valueOffset, CyclePolicy policy = CyclePolicy::Refuse);

// Prepare verbatim copies of key records at frame_offset frames and
// value_offset. No existing key is replaced and no key's incoming control kind
// changes.
AnimationKeyEdit prepareAnimationKeyDuplicate(
    const TDoubleParam& curve, const std::vector<int>& frames, int frameOffset,
    double valueOffset = 0, CyclePolicy policy = CyclePolicy::Refuse);

// Delete the prepared frames, then write the prepared records to the curve.
void applyAnimationKeyEdit(TDoubleParam& curve, const AnimationKeyEdit& edit);

// Validate a cycle flag change on a stage base channel curve; returns whether
// it changes the curve. The curve's keys must be inside the profile.
bool prepareAnimationCycle(const TDoubleParam& curve, bool enabled);

// Refuse an animation.sample request whose cyclic folds, summed over the
// frames, would take too long.
void requireAnimationSampleBudget(const TDoubleParam& curve,
                                  const std::vector<double>& frames);

// Return an empty string for supported content, or its concrete admission
// reason.
QString animationUnsupportedReason(const TDoubleParam& curve,
                                   CyclePolicy policy = CyclePolicy::Refuse,
                                   const ExpressionKeys& expressions = {});

// Inspect native keys without substituting editable records for unsupported
// types. Expression keys report expression {text, unit}; similar-shape keys
// expression {text} and offset_frames.
// Only a curve whose target admits expression keys reports them (and their
// texts); any other reports them as unsupported, without the text.
QJsonArray inspectAnimationKeys(const TDoubleParam& curve,
                                const ExpressionKeys& expressions = {});

// Require the bounded native curve profile before evaluating samples.
void requireSupportedAnimationCurve(const TDoubleParam& curve,
                                    CyclePolicy policy = CyclePolicy::Refuse,
                                    const ExpressionKeys& expressions = {});

}  // namespace GroundzeroAutomation
