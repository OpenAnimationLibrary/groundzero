#pragma once

// The stage key tools' services (animation.set_keys, delete_keys,
// insert_breakdown, move_keys, duplicate_keys and set_cycle), split into a
// plan that checks everything and changes nothing, an apply that makes the
// native change, and a description of the result. The detached tools run
// them on a document; the live tools of the W4 live sheet contract (slice S7)
// run the same services on the editor's root sheet, so the two give the same
// curve by construction. Each owner resolves its own handles and runs its own
// lock check before the plan.

#include "automation.h"
#include "automation_animation.h"

#include "toonz/tstageobject.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <functional>
#include <map>

class TDoubleParam;
class ToonzScene;

namespace GroundzeroAutomation {

/// A stage channel the key tools name, with the unit it requires.
/// T_ChannelCount stands for an offset layer's weight.
struct AnimationChannel final {
  TStageObject::Channel native = TStageObject::T_ChannelCount;
  QString unit;
};

/// The stage channels by name; the weight of an offset layer is not listed.
const std::map<QString, AnimationChannel>& animationChannels();
/// The channel of a request and its unit check.
///
/// Throws:
///   Error: unsupported_channel for an unknown name, invalid_unit when the
///   unit is not the channel's.
AnimationChannel readAnimationChannel(const QJsonObject& params);

/// The curve a key tool edits: an object's base channel, one curve or the
/// weight of one of its offset layers, or (`effect`: no object and no stage
/// channel) one channel of an effect parameter, which its owner resolves,
/// checks and describes.
struct AnimationKeyTarget final {
  TStageObject* object = nullptr;
  TDoubleParam* curve  = nullptr;
  AnimationChannel channel;
  QString valueSpace;
  int layer   = -1;
  bool effect = false;
  // The document's curve data, which file keys on the channel name.
  const CurveDataRegistry* curveData = nullptr;
};

/// A check the owner of an effect channel adds to the plan: the edit, run on
/// a copy of the effect, must stay inside its profile. Throws to refuse.
using AnimationEditCheck = std::function<void(const AnimationKeyEdit&)>;

/// An object's base channel as a target.
///
/// Throws:
///   Error: invalid_params for the weight channel, which needs an offset
///   layer.
AnimationKeyTarget animationBaseTarget(TStageObject* object,
                                       const AnimationChannel& channel);
bool isAnimationWeight(const AnimationKeyTarget& target);
/// Cycles are qualified on stage base channels only (stageChannelCyclePolicy);
/// weights, path positions, offset-layer and effect curves refuse them.
CyclePolicy animationCyclePolicy(const AnimationKeyTarget& target);

/// Expression and similar-shape keys are admitted on the x, y, rotation and
/// scale base channels of a stage object (automation_expression.h); weights,
/// path positions, offset-layer and effect curves refuse them.
ExpressionKeys animationExpressionKeys(const AnimationKeyTarget& target);

/// The input schema of one key record of animation.set_keys and
/// expression.validate.
QJsonObject animationKeySchema();

/// The input schema of the bindings of animation.set_keys and
/// expression.validate.
QJsonObject expressionBindingsSchema();

/// A non-empty array of at most 10000 items.
///
/// Throws:
///   Error: invalid_argument when absent or not an array, resource_limit when
///   empty or longer.
QJsonArray readAnimationArray(const QJsonObject& params, const QString& name);

enum class AnimationKeyTool {
  SetKeys,
  DeleteKeys,
  InsertBreakdown,
  MoveKeys,
  DuplicateKeys,
  SetCycle
};

/// What one key tool does to its target, checked in full; nothing changed.
struct AnimationKeyPlan final {
  AnimationKeyTool tool = AnimationKeyTool::SetKeys;
  AnimationKeyTarget target;
  /// The records the edit writes and the frames it deletes (every tool but
  /// set_cycle).
  AnimationKeyEdit edit;
  /// set_cycle: the cycle flag after the edit.
  bool cycle = false;
  /// insert_breakdown: the inserted frame.
  int frame    = 0;
  bool changed = false;
};

/// The plan of `tool` for `params` on `target`, whose owner has resolved it
/// and run its lock check. `scene` holds the target (path position checks).
///
/// Throws:
///   Error: the detached tool's refusals, before anything changes.
AnimationKeyPlan planAnimationKeys(AnimationKeyTool tool, ToonzScene& scene,
                                   const AnimationKeyTarget& target,
                                   const QJsonObject& params,
                                   const AnimationEditCheck& check = {});
/// Makes the planned change; nothing when the plan changes nothing.
void applyAnimationKeys(const AnimationKeyPlan& plan);
/// The animation.keys record of a stage target: `objectId` (the owner's
/// handle of the target object), channel, unit, value space, lock, cycle and
/// keys. A path_position target's path must still be readable.
QJsonObject describeAnimationTarget(const AnimationKeyTarget& target,
                                    ToonzScene& scene,
                                    const QJsonValue& objectId,
                                    const QJsonObject& params);
/// The tool's result after the plan: the target's record and each tool's own
/// fields (inserted_frame and inserted_value, moved_frames, created_frames).
QJsonObject describeAnimationKeys(const AnimationKeyPlan& plan,
                                  ToonzScene& scene, const QJsonValue& objectId,
                                  const QJsonObject& params);
/// Each tool's own result fields, added to `result` (an effect channel's
/// record is its owner's).
void addAnimationToolFields(const AnimationKeyPlan& plan, QJsonObject& result);

}  // namespace GroundzeroAutomation
