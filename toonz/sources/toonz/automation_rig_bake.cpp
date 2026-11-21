#include "automation_rig_bake.h"
#include "automation.h"
#include "automation_animation.h"
#include "automation_bake_report.h"
#include "automation_rig.h"
#include "automation_rig_controls.h"

#include "tdoubleparam.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>

// Offset layer bake and train (contract w6-rigs RA-3, RA-4): the native rules
// of TStageObjectCmd::bakeOffsetLayer and trainOffsetLayerFromKeys
// (toonzlib/tstageobjectcmd.cpp), with explicit key types instead of the
// GUI preferences, refusals where the native commands change animation
// silently, and the shared bake report measured at every integer frame.
namespace GroundzeroAutomation {
namespace {

constexpr int MaxKeys        = 10000;
constexpr double MaxValue    = 1000000;
constexpr int ReferenceFrame = 0;

using Channel = TStageObject::Channel;
using Layer   = TStageObject::OffsetLayer;

[[noreturn]] void unsupported(const QString& message, const QString& reason,
                              const QString& channel) {
  throw Error("unsupported_interpolation", message,
              {{"reason", reason}, {"channel", channel}});
}

bool layerContributes(const TDoubleParam& curve) {
  return curve.getKeyframeCount() != 0 || curve.getDefaultValue() != 0;
}

// Native bake and train turn expression, file and similar-shape segments
// into something else without saying so (D-W6R-6), and a cyclic base would
// fold a repeating layer into it.
void requireKeyframeCurve(const TDoubleParam& curve, const QString& channel) {
  for (int index = 0; index < curve.getKeyframeCount(); ++index)
    if (!TDoubleKeyframe::isKeyframeBased(curve.getKeyframe(index).m_type))
      unsupported(
          "An expression, file or similar-shape segment cannot be baked or "
          "trained without losing what it reads.",
          "non_keyframe_segment", channel);
}

void requireBakeableBase(const TDoubleParam& base, const QString& channel) {
  if (base.isCycleEnabled())
    unsupported("A cyclic base curve cannot take or give an offset layer.",
                "cyclic_base", channel);
  if (base.isEditorLocked())
    throw Error("locked", "The base channel is locked.",
                {{"channel", channel}});
  requireKeyframeCurve(base, channel);
}

struct Sampling final {
  bool everyFrame = false;
  int start       = 0;
  int end         = 0;
  TDoubleKeyframe::Type type;
};

Sampling samplingOf(const QJsonObject& params) {
  const auto sampling = params.value("sampling").toObject();
  Sampling result;
  result.type = params.value("new_key_interpolation") == "constant"
                    ? TDoubleKeyframe::Constant
                    : TDoubleKeyframe::Linear;
  if (sampling.value("kind") != "every_frame") return result;
  result.everyFrame = true;
  result.start      = sampling.value("start_frame").toInt();
  result.end        = sampling.value("end_frame").toInt();
  if (result.end < result.start)
    throw Error("invalid_params", "end_frame precedes start_frame.");
  if (result.end - result.start + 1 > MaxBakeRows)
    throw Error("resource_limit", "A bake samples at most 10000 frames.");
  return result;
}

void addKeyFrames(const TDoubleParam& curve, std::set<double>& frames) {
  for (int index = 0; index < curve.getKeyframeCount(); ++index)
    frames.insert(curve.getKeyframe(index).m_frame);
}

struct ChannelBake final {
  const AutomationRigChannel* channel = nullptr;
  TDoubleParam* base                  = nullptr;
  TDoubleParam* curve                 = nullptr;
  AnimationCurveEdit edit;
  int created = 0;
  int updated = 0;
  bool folded = false;
  BakeReport report;
};

// The base keys after the bake: the old ones with the summed value at the
// sampled frames, and new keys of the requested type where the base had none.
void planKeys(ChannelBake& bake, const std::set<double>& frames,
              const TDoubleParam& weight, TDoubleKeyframe::Type type) {
  const TDoubleParam& base  = *bake.base;
  const TDoubleParam& curve = *bake.curve;
  std::map<double, TDoubleKeyframe> keys;
  for (int index = 0; index < base.getKeyframeCount(); ++index)
    keys[base.getKeyframe(index).m_frame] = base.getKeyframe(index);
  for (const double frame : frames) {
    const double value =
        base.getValue(frame) + weight.getValue(frame) * curve.getValue(frame);
    auto found = keys.find(frame);
    if (found != keys.end()) {
      found->second.m_value = value;
      ++bake.updated;
      continue;
    }
    TDoubleKeyframe key(frame, value);
    key.m_type          = type;
    key.m_isKeyframe    = true;
    key.m_linkedHandles = true;
    keys[frame]         = key;
    ++bake.created;
  }
  if (keys.size() > static_cast<std::size_t>(MaxKeys))
    throw Error("resource_limit",
                "The bake would leave a channel with more than 10000 keys.",
                {{"channel", bake.channel->name}});
  for (const auto& entry : keys) {
    if (!std::isfinite(entry.second.m_value) ||
        std::abs(entry.second.m_value) > MaxValue)
      throw Error("invalid_params",
                  "A baked value is outside the channel's bounds.",
                  {{"channel", bake.channel->name}, {"frame", entry.first}});
    bake.edit.keys.push_back(entry.second);
  }
}

// The integer frames the report compares: every sampled frame and every key
// of the base, the layer curve and the weight (rigging R2 "exactness").
BakeRange verificationRange(const std::set<double>& sampled,
                            const ChannelBake& bake,
                            const TDoubleParam& weight) {
  std::set<double> frames = sampled;
  addKeyFrames(*bake.base, frames);
  addKeyFrames(*bake.curve, frames);
  addKeyFrames(weight, frames);
  if (frames.empty()) return {0, 0};
  const int start = std::max(0, int(std::floor(*frames.begin())));
  const int end   = std::min(MaxBakeRow, int(std::ceil(*frames.rbegin())));
  if (end - start + 1 > MaxBakeRows)
    throw Error("resource_limit",
                "The keys and samples of a bake span more than 10000 frames; "
                "bake a range of every_frame instead.",
                {{"channel", bake.channel->name},
                 {"start_frame", start},
                 {"end_frame", end}});
  return {start, end};
}

ChannelBake planChannel(const AutomationRigChannel& channel,
                        TStageObject& object, const Layer& layer,
                        const Sampling& sampling) {
  ChannelBake bake;
  bake.channel = &channel;
  bake.base    = object.getParam(static_cast<Channel>(channel.native));
  bake.curve   = layer.m_channels[channel.native].getPointer();
  const TDoubleParam& weight = *layer.m_weight;
  requireBakeableBase(*bake.base, channel.name);
  requireKeyframeCurve(*bake.curve, channel.name);
  requireKeyframeCurve(weight, channel.name);
  std::set<double> frames;
  if (sampling.everyFrame) {
    for (int frame = sampling.start; frame <= sampling.end; ++frame)
      frames.insert(frame);
  } else {
    addKeyFrames(*bake.base, frames);
    addKeyFrames(*bake.curve, frames);
    addKeyFrames(weight, frames);
  }
  bake.edit.defaultValue = bake.base->getDefaultValue();
  if (frames.empty()) {
    // Nothing is keyed: the offset is a constant, folded into the default.
    bake.edit.defaultValue +=
        weight.getDefaultValue() * bake.curve->getDefaultValue();
    bake.folded = true;
  } else {
    planKeys(bake, frames, weight, sampling.type);
  }
  TDoubleParamP baked(new TDoubleParam(*bake.base));
  applyAnimationCurveEdit(*baked, bake.edit);
  const TDoubleParam* base    = bake.base;
  const TDoubleParam* curve   = bake.curve;
  const TDoubleParam* scale   = &weight;
  const BakeSampler effective = [base, curve, scale](double frame) {
    return base->getValue(frame) +
           scale->getValue(frame) * curve->getValue(frame);
  };
  bake.report = measureBake(effective, {base, curve, scale}, *baked,
                            verificationRange(frames, bake, weight));
  return bake;
}

struct SourceCopy final {
  bool wanted = false;
  QString name;
};

SourceCopy sourceCopyOf(ToonzScene& scene, const TStageObject& object,
                        const QJsonObject& params) {
  const auto copy = params.value("source_copy").toObject();
  if (copy.value("kind") != "disabled_copy") return {};
  SourceCopy result{true, copy.value("name").toString()};
  requireAutomationName(result.name);
  if (object.findOffsetLayer(result.name.toStdWString()) >= 0)
    throw Error("name_conflict", "The object already has a layer named so.",
                {{"name", result.name}});
  requireAutomationLayerRoom(scene, object);
  return result;
}

QJsonObject channelResult(const ChannelBake& bake) {
  return {{"channel", bake.channel->name},
          {"keys_created", bake.created},
          {"keys_updated", bake.updated},
          {"bake_report", bake.report.toJsonObject()}};
}

QJsonValue bakeLayer(Context& context, const QJsonObject& params) {
  auto& document       = automationRigDocument(context, params);
  const QString id     = requiredString(params, "layer_id");
  const auto target    = automationLayer(document, id);
  TStageObject& object = *target.object;
  requireAutomationUnlocked(*document.scene, object);
  const Layer layer = object.getOffsetLayer(target.index);
  if (!layer.m_enabled)
    throw Error("invalid_params",
                "The layer is disabled; native bake ignores that and would "
                "add it to the base. Enable it first or delete it.",
                {{"reason", "layer_disabled"}});
  const Sampling sampling = samplingOf(params);
  const SourceCopy copy   = sourceCopyOf(*document.scene, object, params);
  std::vector<ChannelBake> bakes;
  for (const auto& channel : automationRigChannels())
    if (layerContributes(*layer.m_channels[channel.native]))
      bakes.push_back(planChannel(channel, object, layer, sampling));
  QJsonValue copyId;
  if (!bakes.empty() || copy.wanted) context.markMutationStarted();
  if (copy.wanted) {
    Layer kept     = object.cloneOffsetLayer(layer);
    kept.m_name    = copy.name.toStdWString();
    kept.m_enabled = false;
    object.insertOffsetLayer(object.getOffsetLayerCount(), kept);
    registerAutomationLayers(document, object);
    copyId =
        automationLayerId(document, object, object.getOffsetLayerCount() - 1);
  }
  QJsonArray channels;
  bool folded = false;
  for (ChannelBake& bake : bakes) {
    applyAnimationCurveEdit(*bake.base, bake.edit);
    bake.curve->clearKeyframes();
    bake.curve->setDefaultValue(0);
    folded = folded || bake.folded;
    channels.append(channelResult(bake));
  }
  return QJsonObject{{"layer_id", id},
                     {"channels", channels},
                     {"default_folded", folded},
                     {"layer_cleared", true},
                     {"source_copy_layer_id", copyId}};
}

// The layer repeats the base keys as offsets from their value at frame 0,
// at weight 0, so it changes nothing until its weight is raised.
void trainChannel(const TDoubleParam& base, TDoubleParam& curve,
                  const QString& channel) {
  const double start = base.getValue(0);
  for (int index = 0; index < base.getKeyframeCount(); ++index) {
    TDoubleKeyframe key = base.getKeyframe(index);
    key.m_value         = base.getValue(key.m_frame) - start;
    if (!std::isfinite(key.m_value) || std::abs(key.m_value) > MaxValue)
      throw Error("invalid_params",
                  "A trained offset is outside the channel's bounds.",
                  {{"channel", channel}, {"frame", key.m_frame}});
    curve.setKeyframe(key);
  }
}

QJsonValue trainLayer(Context& context, const QJsonObject& params) {
  auto& document       = automationRigDocument(context, params);
  TStageObject& object = *document.object(requiredString(params, "object_id"));
  requireAutomationLayerRoom(*document.scene, object);
  const QString name = params.value("name").toString();
  requireAutomationName(name);
  if (object.findOffsetLayer(name.toStdWString()) >= 0)
    throw Error("name_conflict", "The object already has a layer named so.",
                {{"name", name}});
  Layer layer = object.createOffsetLayer(name.toStdWString());
  layer.m_weight->setDefaultValue(0);
  QJsonArray trained;
  for (const auto& channel : automationRigChannels()) {
    const TDoubleParam& base =
        *object.getParam(static_cast<Channel>(channel.native));
    if (!base.hasKeyframes()) continue;
    requireBakeableBase(base, channel.name);
    trainChannel(base, *layer.m_channels[channel.native], channel.name);
    trained.append(channel.name);
  }
  if (trained.isEmpty())
    throw Error("not_found", "No exposed base channel of the object has keys.");
  context.markMutationStarted();
  const int index = object.getOffsetLayerCount();
  object.insertOffsetLayer(index, layer);
  registerAutomationLayers(document, object);
  return QJsonObject{{"layer", automationLayerRecord(document, object, index)},
                     {"trained_channels", trained}};
}

QJsonObject bakeVariants(const QJsonArray& variants) {
  return {{"oneOf", variants}};
}

QJsonObject bakeFrameSchema() {
  return {{"type", "integer"}, {"minimum", 0}, {"maximum", MaxBakeRow}};
}

}  // namespace

QJsonArray rigBakeOperations() {
  QJsonArray catalog;
  const auto id   = automationIdSchema();
  const auto kind = [](const QString& value) {
    return QJsonObject{{"const", value}};
  };
  addAutomationRigTool(
      catalog, "offset_layer.bake",
      "Add an enabled offset layer into its object's base curves and clear "
      "the layer, keeping it and its weight. Samples at the native key union "
      "or every frame of a range; the bake report gives the deviation "
      "measured at every integer frame.",
      {{"layer_id", id},
       {"sampling",
        bakeVariants(
            {automationStrictSchema({{"kind", kind("native_keys")}}, {"kind"}),
             automationStrictSchema({{"kind", kind("every_frame")},
                                     {"start_frame", bakeFrameSchema()},
                                     {"end_frame", bakeFrameSchema()}},
                                    {"kind", "start_frame", "end_frame"})})},
       {"new_key_interpolation",
        QJsonObject{{"type", "string"},
                    {"enum", QJsonArray{"linear", "constant"}}}},
       {"source_copy",
        bakeVariants(
            {automationStrictSchema({{"kind", kind("none")}}, {"kind"}),
             automationStrictSchema({{"kind", kind("disabled_copy")},
                                     {"name", boundedNameSchema(256, true)}},
                                    {"kind", "name"})})}},
      {"layer_id", "sampling", "new_key_interpolation", "source_copy"}, true);
  addAutomationRigTool(
      catalog, "offset_layer.train",
      "Add a layer at weight 0 that repeats the object's base keys as "
      "offsets from their value at frame 0, as the editor's Train does.",
      {{"object_id", id},
       {"name", boundedNameSchema(256, true)},
       {"reference_frame", QJsonObject{{"const", ReferenceFrame}}}},
      {"object_id", "name", "reference_frame"}, true);
  return catalog;
}

QJsonValue executeRigBake(Context& context, const QString& method,
                          const QJsonObject& params) {
  if (method == "offset_layer.bake") return bakeLayer(context, params);
  if (method == "offset_layer.train") return trainLayer(context, params);
  return executeRigControls(context, method, params);
}

}  // namespace GroundzeroAutomation
