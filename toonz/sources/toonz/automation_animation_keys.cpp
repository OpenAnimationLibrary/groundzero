#include "automation_animation_keys.h"

#include "automation_animation_targets.h"
#include "automation_expression.h"
#include "automation_path.h"
#include "automation_scene_shared.h"

#include "tdoubleparam.h"

#include <QSet>

#include <cmath>
#include <vector>

namespace GroundzeroAutomation {
using namespace SceneShared;
namespace {

const AnimationChannel WeightChannel{TStageObject::T_ChannelCount, "scalar"};

bool isPath(const AnimationKeyTarget& target) {
  return !target.effect && target.channel.native == TStageObject::T_Path;
}

std::vector<int> readFrames(const QJsonObject& params) {
  std::vector<int> frames;
  QSet<int> seen;
  for (const QJsonValue& value : readAnimationArray(params, "frames")) {
    const int frame =
        integerParam({{"frame", value}}, "frame", 0, MaxFrame, -1);
    if (seen.contains(frame))
      throw Error("invalid_argument", "frames must not contain duplicates.");
    seen.insert(frame);
    frames.push_back(frame);
  }
  return frames;
}

void requireWeightKeys(const AnimationKeyTarget& target,
                       const std::vector<TDoubleKeyframe>& keys) {
  if (!isAnimationWeight(target)) return;
  for (const auto& key : keys)
    if (std::abs(key.m_value) > 10)
      throw Error("invalid_argument",
                  "Layer weights must stay within -10 and 10.",
                  {{"frame", key.m_frame}, {"field", "value"}});
}

// Key edits that split, move or copy keys address a stage base channel or an
// effect channel; set_cycle addresses stage base channels only.
void requireKeyChannel(const AnimationKeyTarget& target, const QString& tool,
                       bool effects = true) {
  if (target.layer >= 0 || isAnimationWeight(target) || isPath(target) ||
      (target.effect && !effects))
    throw Error("unsupported_channel",
                tool + (effects ? " edits stage base channels and effect "
                                  "channels; use animation.set_keys for "
                                  "path_position, weights and offset layers."
                                : " edits stage base channels only."));
}

void planSet(AnimationKeyPlan& plan, ToonzScene& scene,
             const QJsonObject& params) {
  const AnimationKeyTarget& target = plan.target;
  if (isPath(target)) requireAutomationPathTarget(scene, *target.object, true);
  plan.edit = prepareAnimationKeyEdit(
      *target.curve, readAnimationArray(params, "keys"),
      animationCyclePolicy(target), animationExpressionKeys(target));
  requireWeightKeys(target, plan.edit.keys);
  if (isPath(target)) {
    TDoubleParamP prospective(new TDoubleParam(*target.curve));
    for (const auto& key : plan.edit.keys) prospective->setKeyframe(key);
    validateAutomationPathPosition(*prospective);
  }
  plan.changed = plan.edit.changed;
}

void planDelete(AnimationKeyPlan& plan, ToonzScene& scene,
                const QJsonObject& params) {
  const AnimationKeyTarget& target = plan.target;
  const std::vector<int> frames    = readFrames(params);
  if (isPath(target)) requireAutomationPathTarget(scene, *target.object, true);
  validateAnimationKeyDeletion(*target.curve, frames,
                               animationCyclePolicy(target));
  plan.edit.deletedFrames = frames;
  plan.changed            = true;
}

void planBreakdown(AnimationKeyPlan& plan, const QJsonObject& params) {
  requireKeyChannel(plan.target, "animation.insert_breakdown");
  plan.edit    = prepareAnimationBreakdown(*plan.target.curve, params,
                                           animationCyclePolicy(plan.target));
  plan.frame   = params.value("frame").toInt();
  plan.changed = true;
}

void planShift(AnimationKeyPlan& plan, const QJsonObject& params) {
  const bool duplicate = plan.tool == AnimationKeyTool::DuplicateKeys;
  requireKeyChannel(plan.target, duplicate ? "animation.duplicate_keys"
                                           : "animation.move_keys");
  const std::vector<int> frames = readFrames(params);
  const int frameOffset =
      integerParam(params, "frame_offset", -MaxFrame, MaxFrame, 0);
  const double valueOffset =
      numberParam(params, "value_offset", -2000000, 2000000, 0);
  const CyclePolicy policy = animationCyclePolicy(plan.target);
  if (duplicate)
    plan.edit = prepareAnimationKeyDuplicate(*plan.target.curve, frames,
                                             frameOffset, valueOffset, policy);
  else
    plan.edit = prepareAnimationKeyMove(*plan.target.curve, frames, frameOffset,
                                        valueOffset, policy);
  plan.changed = plan.edit.changed;
}

void planCycle(AnimationKeyPlan& plan, const QJsonObject& params) {
  requireKeyChannel(plan.target, "animation.set_cycle", false);
  if (!params.value("enabled").isBool())
    throw Error("invalid_argument", "enabled must be a boolean.");
  plan.cycle   = params.value("enabled").toBool();
  plan.changed = prepareAnimationCycle(*plan.target.curve, plan.cycle);
}

QJsonArray editedFrames(const AnimationKeyEdit& edit) {
  QJsonArray frames;
  for (const auto& key : edit.keys) frames.append(key.m_frame);
  return frames;
}

}  // namespace

const std::map<QString, AnimationChannel>& animationChannels() {
  static const std::map<QString, AnimationChannel> channels = {
      {"x", {TStageObject::T_X, "inch"}},
      {"y", {TStageObject::T_Y, "inch"}},
      {"z", {TStageObject::T_Z, "native_z"}},
      {"rotation", {TStageObject::T_Angle, "degree"}},
      {"scale_x", {TStageObject::T_ScaleX, "scalar"}},
      {"scale_y", {TStageObject::T_ScaleY, "scalar"}},
      {"scale", {TStageObject::T_Scale, "scalar"}},
      {"path_position", {TStageObject::T_Path, "percent"}}};
  return channels;
}

AnimationChannel readAnimationChannel(const QJsonObject& params) {
  const auto& channels = animationChannels();
  const QString name   = requiredString(params, "channel");
  requireExposedStageChannel(name);
  const auto channel   = channels.find(name);
  if (channel == channels.end() && name != "weight")
    throw Error("unsupported_channel", "Unsupported animation channel.");
  const AnimationChannel result =
      name == "weight" ? WeightChannel : channel->second;
  if (requiredString(params, "unit") != result.unit)
    throw Error("invalid_unit",
                "This channel requires unit " + result.unit + ".");
  return result;
}

AnimationKeyTarget animationBaseTarget(TStageObject* object,
                                       const AnimationChannel& channel) {
  if (channel.native == TStageObject::T_ChannelCount)
    throw Error("invalid_params", "The weight channel requires layer_id.");
  return {object, object->getParam(channel.native), channel, "base_channel"};
}

bool isAnimationWeight(const AnimationKeyTarget& target) {
  return !target.effect &&
         target.channel.native == TStageObject::T_ChannelCount;
}

CyclePolicy animationCyclePolicy(const AnimationKeyTarget& target) {
  return !target.effect && target.layer < 0 && !isAnimationWeight(target)
             ? stageChannelCyclePolicy(target.channel.native)
             : CyclePolicy::Refuse;
}

ExpressionKeys animationExpressionKeys(const AnimationKeyTarget& target) {
  if (target.effect || target.layer >= 0 || isAnimationWeight(target) ||
      !expressionChannel(target.channel.native))
    return {};
  return {true, expressionUnits(target.channel.native), target.curveData};
}

QJsonArray readAnimationArray(const QJsonObject& params, const QString& name) {
  if (!params.value(name).isArray())
    throw Error("invalid_argument", name + " must be an array.");
  const QJsonArray values = params.value(name).toArray();
  if (values.isEmpty() || values.size() > MaxSpan)
    throw Error("resource_limit",
                name + " must contain between 1 and 10000 items.");
  return values;
}

AnimationKeyPlan planAnimationKeys(AnimationKeyTool tool, ToonzScene& scene,
                                   const AnimationKeyTarget& target,
                                   const QJsonObject& params,
                                   const AnimationEditCheck& check) {
  AnimationKeyPlan plan;
  plan.tool   = tool;
  plan.target = target;
  switch (tool) {
  case AnimationKeyTool::SetKeys:
    planSet(plan, scene, params);
    break;
  case AnimationKeyTool::DeleteKeys:
    planDelete(plan, scene, params);
    break;
  case AnimationKeyTool::InsertBreakdown:
    planBreakdown(plan, params);
    break;
  case AnimationKeyTool::MoveKeys:
  case AnimationKeyTool::DuplicateKeys:
    planShift(plan, params);
    break;
  case AnimationKeyTool::SetCycle:
    planCycle(plan, params);
    return plan;
  }
  if (check) check(plan.edit);
  return plan;
}

void applyAnimationKeys(const AnimationKeyPlan& plan) {
  if (!plan.changed) return;
  if (plan.tool == AnimationKeyTool::SetCycle)
    plan.target.curve->enableCycle(plan.cycle);
  else
    applyAnimationKeyEdit(*plan.target.curve, plan.edit);
}

QJsonObject describeAnimationTarget(const AnimationKeyTarget& target,
                                    ToonzScene& scene,
                                    const QJsonValue& objectId,
                                    const QJsonObject& params) {
  if (isPath(target)) requireAutomationPathTarget(scene, *target.object, false);
  return {{"object_id", objectId},
          {"channel", params.value("channel")},
          {"unit", target.channel.unit},
          {"value_space", target.valueSpace},
          {"editor_locked", target.curve->isEditorLocked()},
          {"cycle", target.curve->isCycleEnabled()},
          {"keys", inspectAnimationKeys(*target.curve,
                                        animationExpressionKeys(target))}};
}

QJsonObject describeAnimationKeys(const AnimationKeyPlan& plan,
                                  ToonzScene& scene, const QJsonValue& objectId,
                                  const QJsonObject& params) {
  QJsonObject result =
      describeAnimationTarget(plan.target, scene, objectId, params);
  addAnimationToolFields(plan, result);
  return result;
}

void addAnimationToolFields(const AnimationKeyPlan& plan, QJsonObject& result) {
  if (plan.tool == AnimationKeyTool::InsertBreakdown) {
    result.insert("inserted_frame", plan.frame);
    result.insert("inserted_value", plan.target.curve->getValue(plan.frame));
  }
  if (plan.tool == AnimationKeyTool::MoveKeys)
    result.insert("moved_frames", editedFrames(plan.edit));
  if (plan.tool == AnimationKeyTool::DuplicateKeys)
    result.insert("created_frames", editedFrames(plan.edit));
}

}  // namespace GroundzeroAutomation
