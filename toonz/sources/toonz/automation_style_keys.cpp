#include "automation_style_keys.h"

#include "automation_drawing.h"
#include "automation_drawing_common.h"
#include "automation_gradient.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "tsimplecolorstyles.h"
#include "toonz/toonzscene.h"
#include "toonz/txshlevel.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <set>
#include <typeinfo>
#include <vector>

namespace GroundzeroAutomation {
namespace StyleKeys {

using Timing = TPaletteKeyInterpolation::Timing;
using Space  = TPaletteKeyInterpolation::Space;

QString timingName(Timing timing) {
  switch (timing) {
  case Timing::Hold:
    return "hold";
  case Timing::EaseIn:
    return "slow_start";
  case Timing::EaseOut:
    return "slow_end";
  case Timing::EaseInOut:
    return "slow_both";
  case Timing::Linear:
    break;
  }
  return "linear";
}

QString spaceName(Space space) {
  return space == Space::LinearLight ? "linear_light" : "palette_rgb";
}

QJsonObject styleValue(const TColorStyle& style) {
  if (Gradients::isGradient(style)) return Gradients::value(style);
  if (typeid(style) == typeid(TSolidColorStyle))
    return {{"kind", "solid"},
            {"color", DrawingCommon::colorJson(style.getMainColor())}};
  return {{"kind", "not_admitted"}, {"native_tag", style.getTagId()}};
}

QJsonObject keyJson(int frame, const TPalette::StyleKey& key) {
  return {{"frame", frame},
          {"value", styleValue(*key.style)},
          {"timing", timingName(key.interpolation.timing)},
          {"color_space", spaceName(key.interpolation.space)}};
}

QJsonArray animationJson(const TPalette::StyleAnimation& animation) {
  QJsonArray keys;
  for (const auto& [frame, key] : animation) keys.append(keyJson(frame, key));
  return keys;
}

QJsonArray keysJson(TPalette* palette, int id) {
  return animationJson(palette->getStyleAnimation(id));
}

}  // namespace StyleKeys

namespace {

using namespace DrawingCommon;
using namespace StyleKeys;
using Animation = TPalette::StyleAnimation;

constexpr int kMaxKeys    = 4096;
constexpr int kMaxSamples = 4096;

const QStringList& timingNames() {
  static const QStringList names{"linear", "hold", "slow_start", "slow_end",
                                 "slow_both"};
  return names;
}

Timing timingOf(const QString& name) {
  return Timing(timingNames().indexOf(name));
}

Space spaceOf(const QString& name) {
  return name == "linear_light" ? Space::LinearLight : Space::PaletteRgb;
}

int frameLimit(TXshSimpleLevel* level) {
  return level->getType() == PLI_XSHLEVEL ? kMaxVectorFrame : 999999;
}

[[noreturn]] void refuseFrames(const QString& code, const QString& message,
                               const std::vector<int>& frames) {
  QJsonArray list;
  for (int frame : frames) list.append(frame);
  throw Error(code, message, {{"frames", list}});
}

// Frames of a request: unique and inside the level format's range.
std::vector<int> frameList(const QJsonArray& values, int maximum,
                           const QString& what) {
  std::vector<int> frames;
  std::set<int> seen;
  std::vector<int> outside;
  for (const QJsonValue& value : values) {
    const int frame = value.toInt();
    if (!seen.insert(frame).second)
      throw Error("invalid_params",
                  what + " lists frame " + QString::number(frame) + " twice.");
    if (frame > maximum) outside.push_back(frame);
    frames.push_back(frame);
  }
  if (!outside.empty())
    refuseFrames("invalid_params",
                 what +
                     " has frames past the level format's last palette "
                     "frame " +
                     QString::number(maximum) + ".",
                 outside);
  return frames;
}

void requireCurrentRevision(const Document& document,
                            const QJsonObject& params) {
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error("stale_revision",
                "The document changed; inspect the palette again.",
                {{"revision", document.revisionText()}});
}

TColorStyle* existingStyle(TPalette* palette, int id) {
  TColorStyle* style =
      id < palette->getStyleCount() ? palette->getStyle(id) : nullptr;
  if (!style)
    throw Error("not_found", "The palette has no style " + QString::number(id),
                {{"style_id", id}});
  return style;
}

// A style whose keys the tools may change: admitted kind, not linked to a
// studio palette.
TColorStyle* keyedStyle(TPalette* palette, int id) {
  TColorStyle* style = existingStyle(palette, id);
  const QString kind = styleValue(*style).value("kind").toString();
  if (kind == "not_admitted")
    throw Error("unsupported_style",
                "Style keys are edited on solid and gradient styles only.",
                {{"style_id", id}, {"native_tag", style->getTagId()}});
  if (!style->getGlobalName().empty() || !style->getOriginalName().empty())
    throw Error("unsupported_style",
                "The style is linked to a studio palette; its keys are not "
                "edited here.",
                {{"style_id", id}, {"reason", "linked"}});
  return style;
}

}  // namespace

QJsonObject StyleKeys::styleRecord(TPalette* palette, int id) {
  const TColorStyle& style = *palette->getStyle(id);
  const bool animated      = palette->getKeyframeCount(id) > 0;
  return {{"style_id", id},
          {"name", QString::fromStdWString(style.getName())},
          {"kind", styleValue(style).value("kind")},
          {"native_tag", style.getTagId()},
          {"animated", animated},
          {"static_value", animated ? QJsonValue() : styleValue(style)},
          {"keys", keysJson(palette, id)}};
}

namespace {

// A key snapshot that carries the style's identity.
TColorStyleP snapshot(const TColorStyle& base, const TColorStyle& identity) {
  TColorStyleP style(base.clone());
  style->assignNames(&identity);
  return style;
}

// Requested values as styles: kind checked against the style, built on
// `base` so settings the value does not name are kept. Gradient values are
// made canonical through the palette serializer (D-DT-9) and need
// param_policy and max_param_error; `observed` is the largest change made.
struct ValueBuilder final {
  const Context& context;
  const QJsonObject& params;
  double observed = 0.0;

  TColorStyleP build(TPalette* palette, int id, const QJsonObject& value,
                     const TColorStyle& base) {
    const QString kind       = value.value("kind").toString();
    const TColorStyle& style = *palette->getStyle(id);
    if (kind == "sample_at_frame")
      return snapshot(*palette->sampleStyle(id, value.value("frame").toInt()),
                      style);
    const QString styleKind = styleValue(style).value("kind").toString();
    if (kind != styleKind)
      throw Error("unsupported_style",
                  "The value kind " + kind + " differs from the style kind " +
                      styleKind + ".",
                  {{"style_id", id}, {"kind", styleKind}});
    if (kind != "solid") return gradient(base, style, value);
    TColorStyleP result = snapshot(base, style);
    result->setMainColor(color(value.value("color").toObject(), false));
    return result;
  }

  TColorStyleP gradient(const TColorStyle& base, const TColorStyle& identity,
                        const QJsonObject& value) {
    if (!params.contains("param_policy") || !params.contains("max_param_error"))
      throw Error("invalid_params",
                  "Gradient values need param_policy native_roundtrip and "
                  "max_param_error.",
                  {{"reason", "param_policy_missing"}});
    const auto canonical =
        Gradients::canonicalValue(context, *snapshot(base, identity), value,
                                  params.value("max_param_error").toDouble());
    observed = std::max(observed, canonical.error);
    return canonical.style;
  }
};

bool sameKey(const TPalette::StyleKey& left, const TPalette::StyleKey& right) {
  return left.interpolation == right.interpolation &&
         styleValue(*left.style) == styleValue(*right.style);
}

bool sameAnimation(const Animation& left, const Animation& right) {
  return animationJson(left) == animationJson(right);
}

// Put a style's new keys in place; with no keys, `unkeyed` becomes its value.
void install(Context& context, TXshSimpleLevel* level, TPalette* palette,
             int id, const Animation& keys, const TColorStyle& unkeyed) {
  context.markMutationStarted();
  palette->replaceStyleAnimation(id, keys, unkeyed);
  palette->getStyle(id)->invalidateIcon();
  palette->setDirtyFlag(true);
  level->setDirtyFlag(true);
}

void requireKeyCount(const Animation& keys, int id) {
  if (int(keys.size()) > kMaxKeys)
    throw Error("resource_limit", "A style holds at most 4096 keys.",
                {{"style_id", id}, {"limit", kMaxKeys}});
}

void growKeys(Document& document, const Animation& before,
              const Animation& after) {
  const qint64 added = qint64(after.size()) - qint64(before.size());
  requireAssetGrowth(*document.scene,
                     std::max<qint64>(added, 0) * AutomationStyleBytes);
}

QJsonArray framesJson(const std::vector<int>& frames) {
  QJsonArray result;
  for (int frame : frames) result.append(frame);
  return result;
}

// ---------------------------------------------------------------- sample

QJsonValue segmentJson(const Animation& keys, int frame) {
  if (keys.empty() || keys.count(frame) || frame < keys.begin()->first ||
      frame > keys.rbegin()->first)
    return QJsonValue();
  const auto right = keys.upper_bound(frame);
  const auto left  = std::prev(right);
  return QJsonObject{
      {"from_frame", left->first},
      {"to_frame", right->first},
      {"timing", timingName(left->second.interpolation.timing)},
      {"color_space", spaceName(left->second.interpolation.space)}};
}

std::vector<int> sampledIds(TPalette* palette, const QJsonArray& values) {
  std::vector<int> ids;
  std::set<int> seen;
  for (const QJsonValue& value : values) {
    if (!seen.insert(value.toInt()).second)
      throw Error("invalid_params", "style_ids lists a style twice.",
                  {{"style_id", value.toInt()}});
    existingStyle(palette, value.toInt());
    ids.push_back(value.toInt());
  }
  return ids;
}

QJsonObject sampleStyles(Context&, Document& document,
                         const QJsonObject& params) {
  requireCurrentRevision(document, params);
  auto* level       = simpleLevel(document, params);
  TPalette* palette = paletteFor(level);
  const auto ids    = sampledIds(palette, params.value("style_ids").toArray());
  const auto frames =
      frameList(params.value("frames").toArray(), frameLimit(level), "frames");
  if (ids.size() * frames.size() > size_t(kMaxSamples))
    throw Error("resource_limit",
                "A call samples at most 4096 style and frame pairs.",
                {{"limit", kMaxSamples}});
  QJsonArray samples;
  for (int id : ids) {
    const Animation keys = palette->getStyleAnimation(id);
    for (int frame : frames)
      samples.append(
          QJsonObject{{"style_id", id},
                      {"frame", frame},
                      {"value", styleValue(*palette->sampleStyle(id, frame))},
                      {"keyed", keys.count(frame) > 0},
                      {"segment", segmentJson(keys, frame)}});
  }
  return {{"document_id", document.id},
          {"revision", document.revisionText()},
          {"level_id", params.value("level_id")},
          {"samples", samples}};
}

// ---------------------------------------------------------------- set

struct KeyEdit final {
  std::vector<int> created;
  std::vector<int> changed;
};

TPalette::StyleKey editedKey(ValueBuilder& values, TPalette* palette, int id,
                             int frame, const QJsonObject& request,
                             const Animation& before) {
  const auto existing = before.find(frame);
  const bool isNew    = existing == before.end();
  QStringList missing;
  for (const char* name : {"value", "timing", "color_space"})
    if (!request.contains(name)) missing.append(name);
  if (isNew && !missing.isEmpty())
    throw Error(
        "invalid_params", "A new key needs value, timing and color_space.",
        {{"frame", frame}, {"missing", QJsonArray::fromStringList(missing)}});
  if (!isNew && missing.size() == 3)
    throw Error("invalid_params",
                "An existing key needs at least one of value, timing and "
                "color_space.",
                {{"frame", frame}});
  TPalette::StyleKey key = isNew ? TPalette::StyleKey{} : existing->second;
  if (request.contains("value")) {
    const TColorStyleP base =
        isNew ? palette->sampleStyle(id, frame) : existing->second.style;
    key.style =
        values.build(palette, id, request.value("value").toObject(), *base);
  }
  if (request.contains("timing"))
    key.interpolation.timing = timingOf(request.value("timing").toString());
  if (request.contains("color_space"))
    key.interpolation.space = spaceOf(request.value("color_space").toString());
  return key;
}

QJsonObject setKeys(Context& context, Document& document,
                    const QJsonObject& params) {
  auto* level       = simpleLevel(document, params);
  TPalette* palette = paletteFor(level, true);
  const int id      = params.value("style_id").toInt();
  keyedStyle(palette, id);
  const QJsonArray requests = params.value("keys").toArray();
  QJsonArray frameValues;
  for (const QJsonValue& request : requests)
    frameValues.append(request.toObject().value("frame"));
  const auto frames      = frameList(frameValues, frameLimit(level), "keys");
  const Animation before = palette->getStyleAnimation(id);
  Animation after        = before;
  KeyEdit edit;
  ValueBuilder values{context, params};
  for (int index = 0; index < requests.size(); ++index) {
    const int frame = frames[size_t(index)];
    const auto key      = editedKey(values, palette, id, frame,
                                    requests[index].toObject(), before);
    const auto existing = before.find(frame);
    if (existing != before.end() && sameKey(existing->second, key)) continue;
    (existing == before.end() ? edit.created : edit.changed).push_back(frame);
    after[frame] = key;
  }
  requireKeyCount(after, id);
  if (!edit.created.empty() || !edit.changed.empty()) {
    growKeys(document, before, after);
    install(context, level, palette, id, after, *palette->getStyle(id));
  }
  return {{"level_id", params.value("level_id")},
          {"style", styleRecord(palette, id)},
          {"created_frames", framesJson(edit.created)},
          {"changed_frames", framesJson(edit.changed)},
          {"max_param_error", values.observed}};
}

// ---------------------------------------------------------------- delete

// The static value a style takes when its last key goes, and its source.
TColorStyleP lastKeyValue(ValueBuilder& values, TPalette* palette, int id,
                          const QJsonObject& policy, const Animation& before,
                          const std::vector<int>& removed) {
  const TColorStyle& style = *palette->getStyle(id);
  if (policy.value("kind").toString() == "explicit")
    return values.build(palette, id, policy.value("value").toObject(), style);
  const int frame = policy.value("frame").toInt();
  if (std::find(removed.begin(), removed.end(), frame) == removed.end())
    throw Error("invalid_params",
                "keep_value_of_frame must name one of the deleted keys.",
                {{"frame", frame}});
  return snapshot(*before.at(frame).style, style);
}

QJsonObject deleteKeys(Context& context, Document& document,
                       const QJsonObject& params) {
  auto* level       = simpleLevel(document, params);
  TPalette* palette = paletteFor(level, true);
  const int id      = params.value("style_id").toInt();
  keyedStyle(palette, id);
  const auto frames =
      frameList(params.value("frames").toArray(), frameLimit(level), "frames");
  const Animation before = palette->getStyleAnimation(id);
  std::vector<int> missing;
  Animation after = before;
  for (int frame : frames)
    if (!after.erase(frame)) missing.push_back(frame);
  if (!missing.empty())
    refuseFrames("missing_key", "These frames are not keys of the style.",
                 missing);
  const bool policy = params.contains("when_last_key_removed");
  if (!after.empty() && policy)
    throw Error("invalid_params",
                "when_last_key_removed applies only when no key remains.");
  if (after.empty() && !policy)
    throw Error("invalid_params",
                "Removing every key needs when_last_key_removed: the value of "
                "a deleted key or an explicit value.",
                {{"reason", "last_key"}});
  const QJsonObject rule = params.value("when_last_key_removed").toObject();
  ValueBuilder values{context, params};
  const TColorStyleP unkeyed =
      policy ? lastKeyValue(values, palette, id, rule, before, frames)
             : TColorStyleP(palette->getStyle(id)->clone());
  growKeys(document, before, after);
  install(context, level, palette, id, after, *unkeyed);
  const QJsonValue source =
      !policy ? QJsonValue()
              : QJsonValue(rule.value("kind").toString() == "explicit"
                               ? "explicit"
                               : "deleted_key");
  return {{"level_id", params.value("level_id")},
          {"style", styleRecord(palette, id)},
          {"removed_frames", framesJson(frames)},
          {"static_value_source", source}};
}

// ---------------------------------------------------------------- retime

QJsonObject retimeKeys(Context& context, Document& document,
                       const QJsonObject& params) {
  auto* level       = simpleLevel(document, params);
  TPalette* palette = paletteFor(level, true);
  const int id      = params.value("style_id").toInt();
  keyedStyle(palette, id);
  QJsonArray sources, targets;
  for (const QJsonValue& move : params.value("moves").toArray()) {
    sources.append(move.toObject().value("frame"));
    targets.append(move.toObject().value("to_frame"));
  }
  const auto from = frameList(sources, 999999, "moves (frame)");
  const auto to   = frameList(targets, frameLimit(level), "moves (to_frame)");
  const Animation before = palette->getStyleAnimation(id);
  const std::set<int> moving(from.begin(), from.end());
  std::vector<int> missing, occupied;
  int moved = 0;
  for (size_t index = 0; index < from.size(); ++index) {
    if (!before.count(from[index])) missing.push_back(from[index]);
    if (before.count(to[index]) && !moving.count(to[index]))
      occupied.push_back(to[index]);
    moved += from[index] != to[index] ? 1 : 0;
  }
  if (!missing.empty())
    refuseFrames("missing_key", "These frames are not keys of the style.",
                 missing);
  if (!occupied.empty())
    refuseFrames("already_exists",
                 "A key that does not move holds these destinations.",
                 occupied);
  if (moved > 0) {
    Animation after = before;
    for (int frame : from) after.erase(frame);
    for (size_t index = 0; index < from.size(); ++index)
      after[to[index]] = before.at(from[index]);
    install(context, level, palette, id, after, *palette->getStyle(id));
  }
  return {{"level_id", params.value("level_id")},
          {"style", styleRecord(palette, id)},
          {"moved", moved}};
}

// ---------------------------------------------------------------- copy

struct CopyPlan final {
  Animation after;
  std::vector<int> copied;
  std::vector<int> replaced;
};

std::vector<int> copiedFrames(const QJsonObject& source,
                              const Animation& keys) {
  std::vector<int> frames =
      frameList(source.value("frames").toArray(), 999999, "source.frames");
  if (frames.empty())
    for (const auto& entry : keys) frames.push_back(entry.first);
  std::vector<int> missing;
  for (int frame : frames)
    if (!keys.count(frame)) missing.push_back(frame);
  if (!missing.empty())
    refuseFrames("missing_key", "These frames are not keys of the source.",
                 missing);
  if (frames.empty())
    throw Error("missing_key", "The source style has no keys to copy.");
  return frames;
}

CopyPlan copyPlan(const QJsonObject& params, const Animation& source,
                  const Animation& target, const TColorStyle& identity,
                  int maximum) {
  const auto frames  = copiedFrames(params.value("source").toObject(), source);
  const int offset   = params.value("frame_offset").toInt();
  const QString mode = params.value("mode").toString();
  CopyPlan plan;
  plan.after = mode == "replace_all" ? Animation{} : target;
  std::vector<int> outside, conflicts;
  for (int frame : frames) {
    const int shifted = frame + offset;
    if (shifted < 0 || shifted > maximum) outside.push_back(shifted);
    if (target.count(shifted)) conflicts.push_back(shifted);
    const auto& key     = source.at(frame);
    plan.after[shifted] = {snapshot(*key.style, identity), key.interpolation};
    plan.copied.push_back(shifted);
  }
  if (!outside.empty())
    refuseFrames("invalid_params",
                 "Shifted frames fall outside the target level's palette "
                 "frames.",
                 outside);
  if (mode == "merge_reject_conflicts" && !conflicts.empty())
    refuseFrames("already_exists", "The target already has keys here.",
                 conflicts);
  if (mode == "replace_all")
    for (const auto& entry : target) plan.replaced.push_back(entry.first);
  else
    plan.replaced = conflicts;
  return plan;
}

QJsonObject copyKeys(Context& context, Document& document,
                     const QJsonObject& params) {
  const QJsonObject source = params.value("source").toObject();
  const QJsonObject target = params.value("target").toObject();
  auto* sourceLevel        = simpleLevel(document, source);
  auto* targetLevel        = simpleLevel(document, target);
  TPalette* from           = paletteFor(sourceLevel);
  TPalette* to             = paletteFor(targetLevel, true);
  const int sourceId       = source.value("style_id").toInt();
  const int targetId       = target.value("style_id").toInt();
  if (from == to && sourceId == targetId)
    throw Error("invalid_params", "Copy keys to another style.",
                {{"reason", "same_style"}});
  const QString sourceKind =
      styleValue(*keyedStyle(from, sourceId)).value("kind").toString();
  const QString targetKind =
      styleValue(*keyedStyle(to, targetId)).value("kind").toString();
  if (sourceKind != targetKind)
    throw Error("unsupported_style", "Keys copy between styles of one kind.",
                {{"source_kind", sourceKind}, {"target_kind", targetKind}});
  const Animation before = to->getStyleAnimation(targetId);
  const CopyPlan plan =
      copyPlan(params, from->getStyleAnimation(sourceId), before,
               *to->getStyle(targetId), frameLimit(targetLevel));
  requireKeyCount(plan.after, targetId);
  if (!sameAnimation(before, plan.after)) {
    growKeys(document, before, plan.after);
    install(context, targetLevel, to, targetId, plan.after,
            *to->getStyle(targetId));
  }
  return {{"target_level_id", target.value("level_id")},
          {"style", styleRecord(to, targetId)},
          {"copied_frames", framesJson(plan.copied)},
          {"replaced_frames", framesJson(plan.replaced)}};
}

// ---------------------------------------------------------------- catalog

QJsonObject object(const QJsonObject& properties, const QJsonArray& required) {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", properties},
          {"required", required}};
}

QJsonObject constant(const QString& value) { return {{"const", value}}; }

QJsonObject frameSchema() { return range(0, 999999); }

QJsonObject solidValue() {
  return object({{"kind", constant("solid")}, {"color", rgbaSchema()}},
                {"kind", "color"});
}

// Solid and gradient values, and `extra` alternatives.
QJsonObject valueSchema(const QJsonArray& extra = {}) {
  QJsonArray alternatives{solidValue(),
                          Gradients::valueSchema("linear_gradient"),
                          Gradients::valueSchema("radial_gradient")};
  for (const QJsonValue& alternative : extra) alternatives.append(alternative);
  return {{"oneOf", alternatives}};
}

// The canonicalization inputs gradient values need (D-DT-9).
void insertParamPolicy(QJsonObject& properties) {
  properties.insert("param_policy", constant("native_roundtrip"));
  properties.insert(
      "max_param_error",
      QJsonObject{{"type", "number"}, {"minimum", 0}, {"maximum", 1}});
}

QJsonObject frames(int minimum, int maximum) {
  return boundedArray(frameSchema(), minimum, maximum);
}

QJsonObject styleTarget() {
  auto properties = target(false);
  properties.insert("style_id", range(1, kMaxStyles - 1));
  return properties;
}

QJsonArray required(QJsonArray names) {
  names.prepend("style_id");
  names.prepend("level_id");
  names.prepend("document_id");
  return names;
}

void sampleCatalog(QJsonArray& tools) {
  auto properties = target(false);
  properties.insert("expected_revision", typed("string"));
  properties.insert("style_ids", boundedArray(range(0, kMaxStyles - 1), 1, 64));
  properties.insert("frames", frames(1, 256));
  tools.append(operation(
      "palette.style.sample",
      "Sample styles at zero-based palette frames without changing the "
      "palette. Each sample has the evaluated value, whether the frame is a "
      "key, and the segment in use between two keys (null on a key or "
      "outside the keys). At most 4096 style and frame pairs.",
      properties,
      {"document_id", "expected_revision", "level_id", "style_ids", "frames"}));
}

void setCatalog(QJsonArray& tools) {
  auto properties = styleTarget();
  const QJsonObject sampled =
      object({{"kind", constant("sample_at_frame")}, {"frame", frameSchema()}},
             {"kind", "frame"});
  const QJsonObject key =
      object({{"frame", frameSchema()},
              {"value", valueSchema({sampled})},
              {"timing", choice(timingNames())},
              {"color_space", choice({"palette_rgb", "linear_light"})}},
             {"frame"});
  properties.insert("keys", boundedArray(key, 1, 256));
  insertParamPolicy(properties);
  tools.append(operation(
      "palette.keys.set",
      "Add or change keys of one style in one edit. A new key needs value "
      "(or sample_at_frame, the animation before this edit), timing and "
      "color_space; an existing key keeps what the request omits. Timing: "
      "slow_start is t squared, slow_end t(2-t), slow_both t squared (3-2t). "
      "Frames are zero-based: 0..65535 vector, 0..999999 Toonz raster.",
      properties, required({"keys"}), true));
}

void deleteCatalog(QJsonArray& tools) {
  auto properties = styleTarget();
  properties.insert("frames", frames(1, 256));
  const QJsonObject keep = object(
      {{"kind", constant("keep_value_of_frame")}, {"frame", frameSchema()}},
      {"kind", "frame"});
  const QJsonObject given =
      object({{"kind", constant("explicit")}, {"value", valueSchema()}},
             {"kind", "value"});
  properties.insert("when_last_key_removed",
                    QJsonObject{{"oneOf", QJsonArray{keep, given}}});
  insertParamPolicy(properties);
  tools.append(operation(
      "palette.keys.delete",
      "Delete keys of one style. Removing every key requires "
      "when_last_key_removed: the value of one deleted key, or an explicit "
      "value; the native command would keep whatever the palette's current "
      "frame evaluated.",
      properties, required({"frames"}), true));
}

void retimeCatalog(QJsonArray& tools) {
  auto properties = styleTarget();
  const QJsonObject move =
      object({{"frame", frameSchema()}, {"to_frame", frameSchema()}},
             {"frame", "to_frame"});
  properties.insert("moves", boundedArray(move, 1, kMaxKeys));
  tools.append(operation(
      "palette.keys.retime",
      "Move keys of one style to new frames at once; swaps and cycles are "
      "allowed. A key keeps its value, timing and color space, so segments "
      "follow the new frame order.",
      properties, required({"moves"}), true));
}

void copyCatalog(QJsonArray& tools) {
  const QJsonObject source = object({{"level_id", typed("string")},
                                     {"style_id", range(1, kMaxStyles - 1)},
                                     {"frames", frames(0, kMaxKeys)}},
                                    {"level_id", "style_id", "frames"});
  const QJsonObject destination = object(
      {{"level_id", typed("string")}, {"style_id", range(1, kMaxStyles - 1)}},
      {"level_id", "style_id"});
  QJsonObject properties{
      {"document_id", typed("string")},
      {"source", source},
      {"target", destination},
      {"frame_offset", range(-999999, 999999)},
      {"mode", choice({"merge_reject_conflicts", "merge_replace_conflicts",
                       "replace_all"})}};
  tools.append(operation(
      "palette.keys.copy",
      "Copy keys to another style of the same kind, in this or another level "
      "of the document, shifted by frame_offset. source.frames empty copies "
      "every key; the target keeps its name and identity.",
      properties, {"document_id", "source", "target", "frame_offset", "mode"},
      true));
}

}  // namespace

QJsonArray styleKeyOperations() {
  QJsonArray tools;
  sampleCatalog(tools);
  setCatalog(tools);
  deleteCatalog(tools);
  retimeCatalog(tools);
  copyCatalog(tools);
  return tools;
}

QJsonValue executeStyleKeys(Context& context, const QString& method,
                            const QJsonObject& params) {
  static const DrawingHandlers handlers{{"palette.style.sample", sampleStyles},
                                        {"palette.keys.set", setKeys},
                                        {"palette.keys.delete", deleteKeys},
                                        {"palette.keys.retime", retimeKeys},
                                        {"palette.keys.copy", copyKeys}};
  const auto handler = handlers.find(method);
  if (handler == handlers.end())
    throw Error("method_not_found", "Unknown style key operation: " + method);
  auto& document = context.document(requiredString(params, "document_id"));
  return handler->second(context, document, params);
}

}  // namespace GroundzeroAutomation
