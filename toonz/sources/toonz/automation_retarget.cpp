#include "automation_retarget.h"
#include "automation.h"
#include "automation_animation.h"
#include "automation_consequences.h"
#include "automation_rig.h"

#include "tdoubleparam.h"
#include "toonz/rigmapping.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshlevel.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

// The editor's Rig Mapping command (toonz/rigmappingcommand.cpp) without its
// dialog: the rigs are collected and named as the command does, paired by
// RigMapping::match, and the keys copied by the command's rules on the seven
// exposed channels (contract w6-rigs RA-14). The proposal is not kept: the
// caller sends the accepted pairs back with the digest of both rigs.
namespace GroundzeroAutomation {
namespace {

constexpr int MaxParts = 4096;

[[noreturn]] void invalid(const QString& message, const QString& reason) {
  throw Error("invalid_params", message, {{"reason", reason}});
}

// A stage object of a rig, as the command's RigPart: parents first,
// children in stage object id order.
struct Part final {
  TStageObject* object = nullptr;
  std::string matchName;   // case folded; empty without a name
  bool levelName = false;  // the name is the column's single level's
  int parent     = -1;
};

using Rig = std::vector<Part>;

// The name of the only level a column shows, or an empty string.
QString singleLevelName(TXsheet& sheet, int index) {
  TXshColumn* column    = sheet.getColumn(index);
  TXshCellColumn* cells = column ? column->getCellColumn() : nullptr;
  if (!cells) return {};
  int first = 0;
  int last  = -1;
  cells->getRange(first, last);
  TXshLevel* single = nullptr;
  for (int row = first; row <= last; ++row) {
    const TXshCell& cell = cells->getCell(row);
    if (cell.isEmpty()) continue;
    TXshLevel* level = cell.m_level.getPointer();
    if (single && single != level) return {};
    single = level;
  }
  return single ? QString::fromStdWString(single->getName()) : QString();
}

Part namedPart(TXsheet& sheet, TStageObject* object, int parent) {
  Part part;
  part.object = object;
  part.parent = parent;
  QString name;
  if (object->hasSpecifiedName())
    name = QString::fromStdString(object->getName());
  else if (object->getId().isColumn()) {
    name           = singleLevelName(sheet, object->getId().getIndex());
    part.levelName = !name.isEmpty();
  }
  part.matchName = name.trimmed().toCaseFolded().toStdString();
  return part;
}

void collectPart(TXsheet& sheet, TStageObject* object, int parent, Rig& rig,
                 std::set<TStageObjectId>& seen) {
  if (!seen.insert(object->getId()).second) return;
  if (int(rig.size()) >= MaxParts)
    throw Error("resource_limit", "A rig holds at most 4096 parts.");
  const int index = int(rig.size());
  rig.push_back(namedPart(sheet, object, parent));
  std::vector<TStageObject*> children(object->getChildren().begin(),
                                      object->getChildren().end());
  std::sort(children.begin(), children.end(),
            [](TStageObject* left, TStageObject* right) {
              return left->getId() < right->getId();
            });
  for (TStageObject* child : children)
    if (child) collectPart(sheet, child, index, rig, seen);
}

Rig collectRig(Document& document, const QString& handle) {
  TStageObject* root = document.object(handle);
  if (!root->getId().isColumn() && !root->getId().isPegbar())
    invalid("A rig root is a column or a pegbar.", "rig_root");
  Rig rig;
  std::set<TStageObjectId> seen;
  collectPart(*document.scene->getXsheet(), root, -1, rig, seen);
  return rig;
}

struct Rigs final {
  Rig source;
  Rig target;
};

Rigs collectRigs(Document& document, const QJsonObject& params) {
  Rigs rigs{collectRig(document, requiredString(params, "source_root_id")),
            collectRig(document, requiredString(params, "target_root_id"))};
  std::set<const TStageObject*> source;
  for (const Part& part : rigs.source) source.insert(part.object);
  for (const Part& part : rigs.target)
    if (source.count(part.object))
      invalid(
          "One root is attached to the other; choose the roots of two "
          "separate rigs.",
          "overlapping_rigs");
  return rigs;
}

std::vector<RigMapping::Node> nodes(const Rig& rig) {
  std::vector<RigMapping::Node> result;
  for (const Part& part : rig)
    result.push_back(RigMapping::Node(part.matchName, part.parent));
  return result;
}

// ------------------------------------------------------------ curves

struct Channel final {
  TStageObject::Channel native;
  const char* name;
  RigMapping::ValueRule rule;
};

// The exposed channels of rigmappingcommand.cpp's cChannels, with their
// relative rule; so, shear and tilt stay at zero in the profile.
const std::vector<Channel>& channels() {
  static const std::vector<Channel> list{
      {TStageObject::T_X, "x", RigMapping::ValueRule::Offset},
      {TStageObject::T_Y, "y", RigMapping::ValueRule::Offset},
      {TStageObject::T_Z, "z", RigMapping::ValueRule::Offset},
      {TStageObject::T_Angle, "rotation", RigMapping::ValueRule::Offset},
      {TStageObject::T_ScaleX, "scale_x", RigMapping::ValueRule::Scale},
      {TStageObject::T_ScaleY, "scale_y", RigMapping::ValueRule::Scale},
      {TStageObject::T_Scale, "scale", RigMapping::ValueRule::Scale}};
  return list;
}

// Why the command leaves a curve out: an expression, file or similar-shape
// key on either side; empty when it copies it.
QString segmentReason(const TDoubleParam& curve) {
  for (int index = 0; index < curve.getKeyframeCount(); ++index)
    switch (curve.getKeyframe(index).m_type) {
    case TDoubleKeyframe::Expression:
      return "expression";
    case TDoubleKeyframe::File:
      return "file";
    case TDoubleKeyframe::SimilarShape:
      return "similar_shape";
    default:
      break;
    }
  return {};
}

QJsonObject skipped(Document& document, TStageObject& object,
                    const QString& channel, const QString& reason) {
  return {{"object_id", document.idForObject(&object)},
          {"channel", channel},
          {"reason", reason}};
}

bool keyed(const TStageObject& object, TStageObject::Channel channel) {
  const TDoubleParam* curve = object.getParam(channel);
  return curve && curve->hasKeyframes();
}

// What a copy from `source` leaves out beside the curves: the path
// position, offset layers, published controls and camera focus.
void appendUncopied(Document& document, TStageObject& source,
                    QJsonArray& list) {
  if (keyed(source, TStageObject::T_Path))
    list.append(skipped(document, source, "path_position", "path"));
  if (source.getOffsetLayerCount() > 0)
    list.append(skipped(document, source, "offset_layers", "offset_layer"));
  if (source.getPublishedChannelCount() > 0)
    list.append(skipped(document, source, "controls", "published_control"));
  if (!source.getId().isCamera()) return;
  if (keyed(source, TStageObject::T_FocusZ))
    list.append(skipped(document, source, "focus_z", "focus_aperture"));
  if (keyed(source, TStageObject::T_Aperture))
    list.append(skipped(document, source, "aperture", "focus_aperture"));
}

QJsonArray skippedCurves(Document& document, const Rigs& rigs,
                         const std::vector<RigMapping::Pair>& pairs) {
  QJsonArray list;
  for (const RigMapping::Pair& pair : pairs) {
    TStageObject& source       = *rigs.source[pair.source].object;
    const TStageObject& target = *rigs.target[pair.target].object;
    for (const Channel& channel : channels()) {
      const TDoubleParam& from = *source.getParam(channel.native);
      if (!from.hasKeyframes()) continue;
      QString reason = segmentReason(from);
      if (reason.isEmpty())
        reason = segmentReason(*target.getParam(channel.native));
      if (!reason.isEmpty())
        list.append(skipped(document, source, channel.name, reason));
    }
    appendUncopied(document, source, list);
  }
  return list;
}

// ------------------------------------------------------------ digest

QJsonArray curveRecord(const TDoubleParam& curve) {
  QJsonArray keys{curve.isCycleEnabled(), curve.getDefaultValue()};
  for (int index = 0; index < curve.getKeyframeCount(); ++index) {
    const TDoubleKeyframe& key = curve.getKeyframe(index);
    keys.append(QJsonArray{key.m_frame, key.m_value, int(key.m_type),
                           key.m_speedIn.x, key.m_speedIn.y, key.m_speedOut.x,
                           key.m_speedOut.y, key.m_step,
                           QString::fromStdString(key.m_expressionText)});
  }
  return keys;
}

QJsonArray rigRecord(Document& document, const Rig& rig) {
  QJsonArray parts;
  for (const Part& part : rig) {
    QJsonArray curves;
    for (const Channel& channel : channels())
      curves.append(curveRecord(*part.object->getParam(channel.native)));
    parts.append(QJsonArray{document.idForObject(part.object), part.parent,
                            QString::fromStdString(part.matchName),
                            part.levelName, part.object->getOffsetLayerCount(),
                            part.object->getPublishedChannelCount(), curves});
  }
  return parts;
}

// The digest of both rigs: their parts, names and the curves a copy reads
// and writes. Any change to either rig changes it.
QString mappingDigest(Document& document, const Rigs& rigs) {
  return planDigest({{"source", rigRecord(document, rigs.source)},
                     {"target", rigRecord(document, rigs.target)}});
}

// ------------------------------------------------------------ propose

QString confidenceName(const RigMapping::Pair& pair, const Rigs& rigs) {
  if (pair.source == 0 && pair.target == 0) return "root";
  if (pair.confidence == RigMapping::Position) return "position";
  if (rigs.source[pair.source].levelName || rigs.target[pair.target].levelName)
    return "level_name";
  if (pair.confidence == RigMapping::Exact) return "exact_casefold";
  if (pair.confidence == RigMapping::Normalized) return "normalized";
  return "ignoring_number";
}

std::string nameKey(const std::string& matchName) {
  return RigMapping::compactName(RigMapping::normalizeName(matchName));
}

// Names one side uses more than once (but for case and separators), which
// the matcher passes over: those of the unmatched parts.
void appendAmbiguous(const Rig& rig, const std::vector<bool>& matched,
                     std::set<QString>& names) {
  std::map<std::string, int> uses;
  for (const Part& part : rig)
    if (!RigMapping::isDefaultName(part.matchName))
      ++uses[nameKey(part.matchName)];
  for (std::size_t index = 0; index < rig.size(); ++index)
    if (!matched[index] && !RigMapping::isDefaultName(rig[index].matchName) &&
        uses[nameKey(rig[index].matchName)] > 1)
      names.insert(QString::fromStdString(rig[index].matchName));
}

QJsonValue retargetPropose(Context& context, const QJsonObject& params) {
  Document& document = automationRigDocument(context, params);
  const Rigs rigs    = collectRigs(document, params);
  const auto pairs = RigMapping::match(nodes(rigs.source), nodes(rigs.target));
  std::vector<bool> sourceMatched(rigs.source.size(), false);
  std::vector<bool> targetMatched(rigs.target.size(), false);
  QJsonArray listed;
  for (const RigMapping::Pair& pair : pairs) {
    sourceMatched[pair.source] = true;
    targetMatched[pair.target] = true;
    listed.append(
        QJsonObject{{"source_object_id",
                     document.idForObject(rigs.source[pair.source].object)},
                    {"target_object_id",
                     document.idForObject(rigs.target[pair.target].object)},
                    {"confidence", confidenceName(pair, rigs)}});
  }
  QJsonArray unmatched;
  QJsonArray defaults;
  for (std::size_t index = 0; index < rigs.source.size(); ++index) {
    if (sourceMatched[index]) continue;
    const Part& part     = rigs.source[index];
    const QString handle = document.idForObject(part.object);
    unmatched.append(handle);
    if (RigMapping::isDefaultName(part.matchName)) defaults.append(handle);
  }
  std::set<QString> ambiguous;
  appendAmbiguous(rigs.source, sourceMatched, ambiguous);
  appendAmbiguous(rigs.target, targetMatched, ambiguous);
  QJsonArray names;
  for (const QString& name : ambiguous) names.append(name);
  return QJsonObject{{"document_id", document.id},
                     {"revision", document.revisionText()},
                     {"pairs", listed},
                     {"unmatched", unmatched},
                     {"default_names_unmatched", defaults},
                     {"ambiguous_names", names},
                     {"skipped_curves", skippedCurves(document, rigs, pairs)},
                     {"mapping_digest", mappingDigest(document, rigs)}};
}

// ------------------------------------------------------------ apply

struct Range final {
  bool limited = false;
  int first    = 0;
  int last     = 0;

  bool holds(double frame) const {
    return !limited || (frame >= first && frame <= last);
  }
};

Range readRange(const QJsonObject& params) {
  const QJsonValue value = params.value("frame_range");
  if (!value.isObject()) return {};
  const QJsonObject range = value.toObject();
  Range result{true, range.value("start_frame").toInt(),
               range.value("end_frame").toInt()};
  if (result.first > result.last)
    invalid("frame_range starts after it ends.", "frame_range");
  return result;
}

struct Settings final {
  bool relative = true;
  bool replace  = true;
  Range range;
  std::vector<const Channel*> channels;
};

Settings readSettings(const QJsonObject& params) {
  Settings settings;
  settings.relative = params.value("value_mode") == "relative";
  settings.replace  = params.value("key_mode") == "replace";
  settings.range    = readRange(params);
  std::set<QString> named;
  for (const QJsonValue& value : params.value("channels").toArray())
    if (!named.insert(value.toString()).second)
      invalid("channels names a channel twice.", "duplicate_channel");
  for (const Channel& channel : channels())
    if (named.count(channel.name)) settings.channels.push_back(&channel);
  return settings;
}

struct CurveCopy final {
  TDoubleParam* curve = nullptr;
  AnimationCurveEdit edit;
  int keys = 0;
};

struct PartPair final {
  TStageObject* source;
  TStageObject* target;
};

int partIndex(const Rig& rig, const TStageObject* object) {
  for (std::size_t index = 0; index < rig.size(); ++index)
    if (rig[index].object == object) return int(index);
  return -1;
}

std::vector<PartPair> readPairs(Document& document, const Rigs& rigs,
                                const QJsonObject& params) {
  std::vector<PartPair> pairs;
  std::set<const TStageObject*> sources;
  std::set<const TStageObject*> targets;
  for (const QJsonValue& value : params.value("pairs").toArray()) {
    const QJsonObject item = value.toObject();
    PartPair pair{document.object(item.value("source_object_id").toString()),
                  document.object(item.value("target_object_id").toString())};
    if (partIndex(rigs.source, pair.source) < 0 ||
        partIndex(rigs.target, pair.target) < 0)
      invalid("A pair names a part outside its rig.", "pair_outside_rig");
    if (!sources.insert(pair.source).second)
      invalid("A source part is named in two pairs.", "duplicate_source");
    if (!targets.insert(pair.target).second)
      invalid("A target part is named in two pairs.", "duplicate_target");
    pairs.push_back(pair);
  }
  return pairs;
}

// The source keys in the range, with the target's values (the command's
// copyCurve: relative values start from the target's value at the first
// copied key; handles scale with the values).
std::vector<TDoubleKeyframe> mappedKeys(const TDoubleParam& from,
                                        const TDoubleParam& to,
                                        const Channel& channel,
                                        const Settings& settings) {
  std::vector<TDoubleKeyframe> keys;
  for (int index = 0; index < from.getKeyframeCount(); ++index)
    if (settings.range.holds(from.getKeyframe(index).m_frame))
      keys.push_back(from.getKeyframe(index));
  if (keys.empty()) return keys;
  const RigMapping::ValueMap map = RigMapping::retargetMap(
      settings.relative ? channel.rule : RigMapping::ValueRule::Absolute,
      keys.front().m_value, to.getValue(keys.front().m_frame));
  for (TDoubleKeyframe& key : keys) {
    key.m_value = map(key.m_value);
    key.m_speedIn.y *= map.factor;
    key.m_speedOut.y *= map.factor;
    key.m_isKeyframe = true;
  }
  return keys;
}

// The target's new keys: the copied ones, plus in merge mode its other
// keys, and in replace mode with a range its keys outside the range.
AnimationCurveEdit mergedEdit(const TDoubleParam& from, TDoubleParam& to,
                              const std::vector<TDoubleKeyframe>& keys,
                              const Settings& settings) {
  std::map<double, TDoubleKeyframe> merged;
  for (int index = 0; index < to.getKeyframeCount(); ++index) {
    const TDoubleKeyframe& key = to.getKeyframe(index);
    if (!settings.replace || !settings.range.holds(key.m_frame))
      merged[key.m_frame] = key;
  }
  for (const TDoubleKeyframe& key : keys) merged[key.m_frame] = key;
  AnimationCurveEdit edit;
  edit.defaultValue = to.getDefaultValue();
  if (settings.range.limited)
    edit.cycle = to.isCycleEnabled();
  else
    edit.cycle = settings.replace
                     ? from.isCycleEnabled()
                     : to.isCycleEnabled() || from.isCycleEnabled();
  for (const auto& entry : merged) edit.keys.push_back(entry.second);
  return edit;
}

// Refuses an edit the profile does not admit, on a copy of the target.
void requireAdmitted(const TDoubleParam& to, const AnimationCurveEdit& edit) {
  if (to.isEditorLocked())
    throw Error("locked", "A target animation channel is locked.");
  TDoubleParamP prospective(new TDoubleParam(to));
  applyAnimationCurveEdit(*prospective, edit);
  requireSupportedAnimationCurve(*prospective, CyclePolicy::Allow);
}

struct ApplyPlan final {
  std::vector<CurveCopy> copies;
  QJsonArray skipped;
};

void planPair(Document& document, const PartPair& pair,
              const Settings& settings, ApplyPlan& plan) {
  for (const Channel* channel : settings.channels) {
    TDoubleParam& from = *pair.source->getParam(channel->native);
    TDoubleParam& to   = *pair.target->getParam(channel->native);
    if (!from.hasKeyframes()) continue;
    QString reason = segmentReason(from);
    if (reason.isEmpty()) reason = segmentReason(to);
    if (reason.isEmpty() && settings.range.limited && from.isCycleEnabled())
      reason = "cycle";
    if (!reason.isEmpty()) {
      plan.skipped.append(
          skipped(document, *pair.source, channel->name, reason));
      continue;
    }
    const auto keys = mappedKeys(from, to, *channel, settings);
    if (keys.empty()) continue;
    CurveCopy copy{&to, mergedEdit(from, to, keys, settings), int(keys.size())};
    requireAdmitted(to, copy.edit);
    plan.copies.push_back(copy);
  }
}

QJsonValue retargetApply(Context& context, const QJsonObject& params) {
  Document& document = automationRigDocument(context, params);
  const Rigs rigs    = collectRigs(document, params);
  if (mappingDigest(document, rigs) !=
      params.value("mapping_digest").toString())
    throw Error("stale_target",
                "A rig changed since retarget.propose; propose again.",
                {{"reason", "mapping_changed"}});
  const Settings settings = readSettings(params);
  ApplyPlan plan;
  for (const PartPair& pair : readPairs(document, rigs, params)) {
    requireAutomationUnlocked(*document.scene, *pair.target);
    planPair(document, pair, settings, plan);
    appendUncopied(document, *pair.source, plan.skipped);
  }
  int keys = 0;
  if (!plan.copies.empty()) context.markMutationStarted();
  for (const CurveCopy& copy : plan.copies) {
    applyAnimationCurveEdit(*copy.curve, copy.edit);
    keys += copy.keys;
  }
  if (!plan.copies.empty()) automationRefreshPlacements(*document.scene);
  return QJsonObject{{"curves_written", int(plan.copies.size())},
                     {"keys_written", keys},
                     {"skipped_curves", plan.skipped}};
}

}  // namespace

QJsonArray retargetOperations() {
  QJsonArray catalog;
  const auto id = automationIdSchema();
  const QJsonObject roots{{"source_root_id", id}, {"target_root_id", id}};
  addAutomationRigTool(
      catalog, "retarget.propose",
      "Pair the parts of two rigs (column or pegbar roots) by name, then "
      "position, as the editor's Rig Mapping. Returns mapping_digest for "
      "retarget.apply.",
      roots, {"source_root_id", "target_root_id"}, false);
  const QJsonObject pair = automationStrictSchema(
      {{"source_object_id", id}, {"target_object_id", id}},
      {"source_object_id", "target_object_id"});
  QJsonArray names;
  for (const Channel& channel : channels()) names.append(channel.name);
  const QJsonObject frame{
      {"type", "integer"}, {"minimum", 0}, {"maximum", 1000000}};
  const QJsonObject range =
      automationStrictSchema({{"start_frame", frame}, {"end_frame", frame}},
                             {"start_frame", "end_frame"});
  QJsonObject fields = roots;
  fields.insert(
      "mapping_digest",
      QJsonObject{{"type", "string"}, {"pattern", "^sha256:[0-9a-f]{64}$"}});
  fields.insert("pairs", QJsonObject{{"type", "array"},
                                     {"items", pair},
                                     {"minItems", 1},
                                     {"maxItems", MaxParts}});
  fields.insert("channels", QJsonObject{{"type", "array"},
                                        {"items", QJsonObject{{"enum", names}}},
                                        {"minItems", 1},
                                        {"maxItems", 7}});
  fields.insert("value_mode",
                QJsonObject{{"enum", QJsonArray{"relative", "absolute"}}});
  fields.insert("key_mode",
                QJsonObject{{"enum", QJsonArray{"replace", "merge"}}});
  fields.insert(
      "frame_range",
      QJsonObject{{"oneOf", QJsonArray{QJsonObject{{"type", "null"}}, range}}});
  addAutomationRigTool(
      catalog, "retarget.apply",
      "Copy the keys of each source part's channels to its paired target "
      "part, as Rig Mapping: relative (offset; ratio for scales) or "
      "absolute values, replacing or merging keys, optionally within a frame "
      "range. Refused as stale_target when either rig changed since "
      "retarget.propose.",
      fields,
      {"source_root_id", "target_root_id", "mapping_digest", "pairs",
       "channels", "value_mode", "key_mode", "frame_range"},
      true);
  return catalog;
}

QJsonValue executeRetarget(Context& context, const QString& method,
                           const QJsonObject& params) {
  if (method == "retarget.propose") return retargetPropose(context, params);
  if (method == "retarget.apply") return retargetApply(context, params);
  throw Error("unknown_method", "Unknown retarget operation.");
}

}  // namespace GroundzeroAutomation
