#include "automation.h"
#include "automation_animation.h"
#include "automation_ik.h"
#include "automation_rig.h"

#include "tdoubleparam.h"
#include "tstream.h"
#include "toonz/skeleton.h"
#include "toonz/stageunits.h"
#include "toonz/toonzscene.h"
#include "toonz/tpinnedrangeset.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"

#include <QTemporaryDir>

#include <algorithm>
#include <map>
#include <memory>

// Pins of the Skeleton tool (tnztools/skeletontool.cpp togglePinnedStatus,
// skeletonsubtools.cpp clearPinnedRanges), re-implemented on the toonzlib
// Skeleton and TPinnedRangeSet without the tool's undo and GUI state
// (contract w6-rigs RA-6 to RA-8).
namespace GroundzeroAutomation {
namespace {

constexpr int LastPinFrame = 1000000;
constexpr int MaxPinRanges = 256;
constexpr int MaxBones     = 4096;

using Bone = Skeleton::Bone;

[[noreturn]] void invalid(const QString& message,
                          const QJsonObject& details = {}) {
  throw Error("invalid_params", message, details);
}

TXsheet& pinSheet(ToonzScene& scene) { return *scene.getXsheet(); }

bool isIkStatus(const TStageObject& object) {
  return (object.getStatus() & TStageObject::STATUS_MASK) == TStageObject::IK;
}

// The top column ancestor of a column, as Skeleton::build finds it.
TStageObjectId skeletonRootId(TXsheet& sheet, TStageObjectId id) {
  for (int depth = 0; depth <= MaxBones; ++depth) {
    const TStageObjectId parent = sheet.getStageObjectParent(id);
    if (!parent.isColumn()) return id;
    id = parent;
  }
  throw Error("resource_limit", "A column chain is deeper than the profile.");
}

QJsonObject rangeJson(int first, int last) {
  return {{"first", first}, {"last", last}};
}

QJsonObject pinRangeJson(int first, int last) {
  return {{"start_frame", first}, {"end_frame", last}};
}

using FrameRanges = std::vector<std::pair<int, int>>;

FrameRanges pinnedRanges(const TStageObject& object) {
  FrameRanges ranges;
  const TPinnedRangeSet* set = object.getPinnedRangeSet();
  for (int index = 0; index < set->getRangeCount(); ++index)
    ranges.push_back({set->getRangeByIndex(index)->first,
                      set->getRangeByIndex(index)->second});
  return ranges;
}

[[noreturn]] void uncovered(const QString& message, int frame) {
  throw Error("unsupported_target",
              "An IK root needs exactly one pinned bone at every frame from "
              "0 to 1000000 (IK-COVER): " +
                  message + " rig.pin.clear can clear the skeleton's pins.",
              {{"reason", "ik_cover"}, {"frame", frame}});
}

// What breaks IK-COVER in one skeleton; an empty reason when it holds.
struct CoverFault final {
  QString reason;
  QString message;
  int frame = 0;
};

CoverFault coverFault(FrameRanges ranges) {
  std::sort(ranges.begin(), ranges.end());
  int next = 0;
  for (const auto& range : ranges) {
    if (range.first > next)
      return {"ik_cover", "a frame has no pinned bone.", next};
    if (range.first < next)
      return {"ik_cover", "two bones are pinned at one frame.", range.first};
    next = range.second + 1;
  }
  if (next <= LastPinFrame)
    return {"ik_cover", "the pins end before frame 1000000.", next};
  return {};
}

void requireCover(ToonzScene& scene, TStageObject& root) {
  FrameRanges ranges;
  for (const TStageObject* bone : automationSkeletonBones(scene, root))
    for (const auto& range : pinnedRanges(*bone)) ranges.push_back(range);
  const CoverFault fault = coverFault(ranges);
  if (!fault.reason.isEmpty()) uncovered(fault.message, fault.frame);
}

// The current sheet's stage objects as automationRequireIkCoverAfter plays
// an edit on them: parents as node indices (-1 for none), pins and status.
struct StageNode final {
  int parent  = -1;
  bool column = false;
  bool ik     = false;
  bool live   = true;
  FrameRanges ranges;
};

struct StageModel final {
  std::vector<StageNode> nodes;
  std::map<TStageObjectId, int> index;

  int of(const TStageObjectId& id) const {
    const auto found = index.find(id);
    return found == index.end() ? -1 : found->second;
  }
};

StageModel stageModel(ToonzScene& scene) {
  TStageObjectTree* tree = pinSheet(scene).getStageObjectTree();
  StageModel model;
  const int count = tree->getStageObjectCount();
  for (int index = 0; index < count; ++index)
    model.index[tree->getStageObject(index)->getId()] = index;
  for (int index = 0; index < count; ++index) {
    const TStageObject* object = tree->getStageObject(index);
    StageNode node;
    node.parent = model.of(object->getParent());
    node.column = object->getId().isColumn();
    node.ik     = isIkStatus(*object);
    node.ranges = pinnedRanges(*object);
    model.nodes.push_back(node);
  }
  return model;
}

void playEdit(StageModel& model, const AutomationStageEdit& edit) {
  std::vector<StageNode>& nodes = model.nodes;
  for (const TStageObjectId& id : edit.removed) {
    const int removed = model.of(id);
    if (removed < 0) continue;
    nodes[removed].live = false;
    for (StageNode& node : nodes)
      if (node.parent == removed) node.parent = nodes[removed].parent;
  }
  for (const auto& [object, parent] : edit.reparented) {
    const int node = model.of(object);
    if (node >= 0) nodes[node].parent = model.of(parent);
  }
  for (const auto& [object, parent] : edit.copied) {
    const int source = model.of(object);
    if (source < 0) continue;
    StageNode copy = nodes[source];
    copy.parent    = model.of(parent);
    nodes.push_back(copy);
  }
}

// The top column ancestor of each node, as Skeleton::build finds it.
std::vector<int> boneRoots(const std::vector<StageNode>& nodes) {
  std::vector<int> roots(nodes.size());
  for (int node = 0; node < int(nodes.size()); ++node) {
    int root = node;
    for (int depth = 0; depth < int(nodes.size()); ++depth) {
      const int parent = nodes[root].parent;
      if (!nodes[root].column || parent < 0 || !nodes[parent].column) break;
      root = parent;
    }
    roots[node] = root;
  }
  return roots;
}

std::map<int, CoverFault> coverFaults(const std::vector<StageNode>& nodes) {
  const std::vector<int> roots = boneRoots(nodes);
  std::map<int, FrameRanges> skeletons;
  for (int node = 0; node < int(nodes.size()); ++node)
    if (nodes[node].live && nodes[node].column)
      for (const auto& range : nodes[node].ranges)
        skeletons[roots[node]].push_back(range);
  std::map<int, CoverFault> faults;
  for (int node = 0; node < int(nodes.size()); ++node) {
    if (!nodes[node].live || !nodes[node].ik) continue;
    const CoverFault fault = roots[node] != node
                                 ? CoverFault{"ik_root", QString(), 0}
                                 : coverFault(skeletons[node]);
    if (!fault.reason.isEmpty()) faults[node] = fault;
  }
  return faults;
}

bool coverHolds(ToonzScene& scene, TStageObject& root) {
  try {
    requireCover(scene, root);
  } catch (const Error&) {
    return false;
  }
  return true;
}

TStageObject* pinColumnObject(Document& document, const QString& id) {
  TXshColumn* column = document.column(id);
  TXsheet& sheet     = pinSheet(*document.scene);
  return sheet.getStageObject(TStageObjectId::ColumnId(column->getIndex()));
}

int pinColumnIndex(const TStageObject& object) {
  return object.getId().getIndex();
}

QJsonValue pinColumnHandle(Document& document, const TStageObject& object) {
  return document.idForColumn(
      pinSheet(*document.scene).getColumn(pinColumnIndex(object)));
}

TAffine canonicalPlacement(const QString& scratch, const TAffine& placement) {
  QTemporaryDir directory(scratch + "/pin-placement-XXXXXX");
  if (!directory.isValid())
    throw Error("io_error", "Cannot create private pin preparation storage.");
  TAffine value = placement;
  for (const char* name : {"first.xml", "second.xml"}) {
    const TFilePath path(directory.filePath(name).toStdWString());
    {
      TOStream output(path);
      output.child("placement") << value.a11 << value.a12 << value.a13
                                << value.a21 << value.a22 << value.a23;
    }
    TIStream input(path);
    std::string tag;
    if (!input || !input.matchTag(tag) || tag != "placement")
      throw Error("native_error", "Native placement serialization failed.");
    TAffine read;
    input >> read.a11 >> read.a12 >> read.a13 >> read.a21 >> read.a22 >>
        read.a23;
    if (name[0] == 's' && read != value)
      throw Error("native_error", "The native placement is not stable.");
    value = read;
  }
  return value;
}

// ------------------------------------------------------------ keys

struct PlannedKey final {
  TDoubleParam* curve;
  TStageObject* object;
  const char* channel;
  AnimationCurveEdit edit;
};

AnimationCurveEdit withKey(const TDoubleParam& curve, int frame,
                           TDoubleKeyframe::Type type) {
  AnimationCurveEdit edit;
  edit.defaultValue = curve.getDefaultValue();
  edit.cycle        = curve.isCycleEnabled();
  for (int index = 0; index < curve.getKeyframeCount(); ++index)
    edit.keys.push_back(curve.getKeyframe(index));
  TDoubleKeyframe key(frame, curve.getValue(frame));
  key.m_type          = type;
  key.m_isKeyframe    = true;
  key.m_linkedHandles = true;
  edit.keys.push_back(key);
  std::sort(edit.keys.begin(), edit.keys.end());
  return edit;
}

// The tool keys every bone of the skeleton at the pinned frame
// (skeletontool.cpp: setKeyframeWithoutUndo); the worker keys the seven
// exposed channels with the stated type, and refuses curves a new key would
// change elsewhere: cycles and segments that read something else.
std::vector<PlannedKey> plannedKeys(const std::vector<TStageObject*>& bones,
                                    int frame, TDoubleKeyframe::Type type) {
  std::vector<PlannedKey> keys;
  for (TStageObject* bone : bones)
    for (const auto& channel : automationRigChannels()) {
      TDoubleParam* curve =
          bone->getParam(static_cast<TStageObject::Channel>(channel.native));
      if (curve->isKeyframe(frame)) continue;
      if (curve->isCycleEnabled())
        throw Error("unsupported_interpolation",
                    "A pin would key a cyclic curve and change its cycle.",
                    {{"reason", "cyclic_curve"}, {"channel", channel.name}});
      for (int index = 0; index < curve->getKeyframeCount(); ++index)
        if (!TDoubleKeyframe::isKeyframeBased(curve->getKeyframe(index).m_type))
          throw Error(
              "unsupported_interpolation",
              "A pin would key a curve with an expression, file or "
              "similar-shape segment.",
              {{"reason", "non_keyframe_segment"}, {"channel", channel.name}});
      if (curve->isEditorLocked())
        throw Error("locked", "A bone's channel is locked.",
                    {{"channel", channel.name}});
      keys.push_back({curve, bone, channel.name, withKey(*curve, frame, type)});
    }
  return keys;
}

// ------------------------------------------------------------ tools

struct SkeletonAt final {
  Skeleton skeleton;
  TStageObject* column = nullptr;
  Bone* bone           = nullptr;
  TStageObject* root   = nullptr;
};

void buildSkeleton(Document& document, const QJsonObject& params, int frame,
                   SkeletonAt& at) {
  at.column = pinColumnObject(document, requiredString(params, "column_id"));
  automationRefreshPlacements(*document.scene);
  at.skeleton.build(document.scene->getXsheet(), frame,
                    pinColumnIndex(*at.column));
  at.bone = at.skeleton.getBoneByColumnIndex(pinColumnIndex(*at.column));
  if (!at.bone || !at.skeleton.getRootBone())
    throw Error("native_error", "The native skeleton has no such bone.");
  at.root = at.skeleton.getRootBone()->getStageObject();
}

QString pinnedName(const Skeleton& skeleton, const Bone& bone, int frame) {
  if (bone.getPinnedStatus() != Bone::PINNED) return "free";
  return bone.getStageObject()->getPinnedRangeSet()->isPinned(frame) ||
                 &bone != skeleton.getRootBone()
             ? "pinned"
             : "root_implicit";
}

QJsonValue inspectSkeleton(Context& context, const QJsonObject& params) {
  auto& document  = automationRigDocument(context, params);
  const int frame = params.value("frame").toInt();
  SkeletonAt at;
  buildSkeleton(document, params, frame, at);
  if (at.skeleton.getBoneCount() > MaxBones)
    throw Error("resource_limit", "A skeleton holds at most 4096 bones.");
  QJsonArray bones;
  for (int index = 0; index < at.skeleton.getBoneCount(); ++index) {
    const Bone& bone     = *at.skeleton.getBone(index);
    TStageObject* object = bone.getStageObject();
    const TPointD joint  = bone.getCenter() * (1.0 / Stage::inch);
    QJsonValue parent;
    if (bone.getParent())
      parent = document.idForObject(bone.getParent()->getStageObject());
    bones.append(QJsonObject{
        {"object_id", document.idForObject(object)},
        {"column_id", pinColumnHandle(document, *object)},
        {"parent_object_id", parent},
        {"joint_stage", QJsonObject{{"x", joint.x}, {"y", joint.y}}},
        {"pinned", pinnedName(at.skeleton, bone, frame)},
        {"pinned_ranges", automationPinnedRanges(*object)}});
  }
  const bool ik = isIkStatus(*at.root);
  return QJsonObject{
      {"document_id", document.id},
      {"revision", document.revisionText()},
      {"root_object_id", document.idForObject(at.root)},
      {"ik_enabled", ik},
      {"ik_cover", ik && coverHolds(*document.scene, *at.root)},
      {"pins_inert", automationPinsInert(*document.scene, *at.root)},
      {"bones", bones}};
}

void requirePinnable(ToonzScene& scene, const SkeletonAt& at) {
  if (at.root->getOffsetLayerCount() != 0 || automationFollowsPath(*at.root))
    throw Error("unsupported_target",
                "A skeleton whose root has offset layers or follows a path "
                "cannot take pins.",
                {{"reason", "root_profile"}});
  for (int index = 0; index < at.skeleton.getBoneCount(); ++index)
    requireAutomationUnlocked(scene,
                              *at.skeleton.getBone(index)->getStageObject());
}

struct PinPlan final {
  std::vector<PlannedKey> keys;
  TStageObject* shortened = nullptr;
  int shortenedFirst      = 0;
  int last                = LastPinFrame;
  TAffine placement;
};

PinPlan planPin(const SkeletonAt& at, int frame, TDoubleKeyframe::Type type) {
  PinPlan plan;
  std::vector<TStageObject*> bones;
  for (int index = 0; index < at.skeleton.getBoneCount(); ++index)
    bones.push_back(at.skeleton.getBone(index)->getStageObject());
  plan.keys = plannedKeys(bones, frame, type);
  for (TStageObject* bone : bones) {
    const auto* range = bone->getPinnedRangeSet()->getRange(frame);
    if (range) {
      plan.shortened      = bone;
      plan.shortenedFirst = range->first;
      plan.last           = range->second;
      break;
    }
  }
  if (!plan.shortened)
    for (TStageObject* bone : bones)
      if (const auto* next = bone->getPinnedRangeSet()->getNextRange(frame))
        plan.last = std::min(plan.last, next->first - 1);
  if (at.column->getPinnedRangeSet()->getRangeCount() >= MaxPinRanges)
    throw Error("resource_limit", "An object holds at most 256 pinned ranges.");
  plan.placement = at.column->getPlacement(frame);
  return plan;
}

QJsonArray applyPinKeys(Document& document, const std::vector<PlannedKey>& keys,
                        int frame) {
  QJsonArray created;
  for (const PlannedKey& key : keys) {
    applyAnimationCurveEdit(*key.curve, key.edit);
    created.append(
        QJsonObject{{"column_id", pinColumnHandle(document, *key.object)},
                    {"channel", key.channel},
                    {"frame", frame}});
  }
  return created;
}

QJsonValue setPin(Context& context, const QJsonObject& params) {
  auto& document  = automationRigDocument(context, params);
  auto& scene     = *document.scene;
  const int frame = params.value("frame").toInt();
  SkeletonAt at;
  buildSkeleton(document, params, frame, at);
  requirePinnable(scene, at);
  QJsonObject result{{"column_id", params.value("column_id")},
                     {"keys_created", QJsonArray()},
                     {"shortened", QJsonArray()},
                     {"placement_captured", false}};
  if (at.bone->getPinnedStatus() == Bone::PINNED) {
    // The tool does nothing for a bone that is pinned already, the root
    // included when no bone is pinned (it is then the implicit pin).
    const auto* range = at.column->getPinnedRangeSet()->getRange(frame);
    result.insert("range",
                  range ? QJsonValue(rangeJson(range->first, range->second))
                        : QJsonValue());
    result.insert("ik_enabled", isIkStatus(*at.root));
    return result;
  }
  const auto type    = params.value("new_key_interpolation") == "constant"
                           ? TDoubleKeyframe::Constant
                           : TDoubleKeyframe::Linear;
  const PinPlan plan = planPin(at, frame, type);
  TAffine captured;
  if (frame == 0) {
    // skeletontool.cpp: the bone's placement relative to the root's own
    // (XY) placement at frame 0.
    const bool ik = isIkStatus(*at.root);
    at.root->setStatus(TStageObject::XY);
    automationRefreshPlacements(scene);
    const TAffine base = at.root->getPlacement(0);
    at.root->setStatus(ik ? TStageObject::IK : TStageObject::XY);
    automationRefreshPlacements(scene);
    captured = canonicalPlacement(context.scratchDirectory(),
                                  base.inv() * plan.placement);
  }
  context.markMutationStarted();
  result.insert("keys_created", applyPinKeys(document, plan.keys, frame));
  if (plan.shortened) {
    plan.shortened->getPinnedRangeSet()->removeRange(frame, plan.last);
    plan.shortened->invalidate();
    if (plan.shortenedFirst < frame)
      result.insert(
          "shortened",
          QJsonArray{QJsonObject{
              {"column_id", pinColumnHandle(document, *plan.shortened)},
              {"range", rangeJson(plan.shortenedFirst, frame - 1)}}});
  }
  TPinnedRangeSet* set = at.column->getPinnedRangeSet();
  set->setRange(frame, plan.last);
  if (frame == 0) {
    set->setPlacement(captured);
    at.root->setStatus(TStageObject::IK);
    result.insert("placement_captured", true);
  }
  automationRefreshPlacements(scene);
  const auto* range = set->getRange(frame);
  result.insert("range", rangeJson(range->first, range->second));
  result.insert("ik_enabled", isIkStatus(*at.root));
  return result;
}

QJsonValue clearSkeleton(Context& context, Document& document, SkeletonAt& at) {
  QJsonArray removed;
  for (TStageObject* bone : automationSkeletonBones(*document.scene, *at.root))
    for (const QJsonValue& value : automationPinnedRanges(*bone)) {
      const auto range = value.toObject();
      removed.append(
          QJsonObject{{"column_id", pinColumnHandle(document, *bone)},
                      {"range", rangeJson(range.value("start_frame").toInt(),
                                          range.value("end_frame").toInt())}});
    }
  if (!removed.isEmpty() || isIkStatus(*at.root)) {
    context.markMutationStarted();
    // Reset Pinned Center (skeletonsubtools.cpp clearPinnedRanges).
    at.skeleton.clearAllPinnedRanges();
    at.root->setStatus(TStageObject::XY);
    automationRefreshPlacements(*document.scene);
  }
  return QJsonObject{
      {"removed", removed}, {"extended", QJsonValue()}, {"ik_enabled", false}};
}

// Remove one range; under IK the previous range of the skeleton takes its
// frames, which is the inverse of the cut rig.pin.set makes (D-W6R-3).
QJsonValue clearRange(Context& context, Document& document, SkeletonAt& at,
                      int frame) {
  TPinnedRangeSet* set = at.column->getPinnedRangeSet();
  const auto* range    = set->getRange(frame);
  if (!range)
    throw Error("not_found", "The column is not pinned at that frame.",
                {{"frame", frame}});
  const int first = range->first, last = range->second;
  if (first == 0 && isIkStatus(*at.root))
    invalid(
        "The pin from frame 0 holds the IK placement; clear the "
        "skeleton scope instead.",
        {{"reason", "first_pin"}});
  TStageObject* previous = nullptr;
  if (isIkStatus(*at.root))
    for (TStageObject* bone :
         automationSkeletonBones(*document.scene, *at.root))
      if (bone->getPinnedRangeSet()->getRange(first - 1)) previous = bone;
  context.markMutationStarted();
  set->removeRange(first, last);
  at.column->invalidate();
  QJsonValue extended;
  if (previous) {
    TPinnedRangeSet* before = previous->getPinnedRangeSet();
    const int start         = before->getRange(first - 1)->first;
    before->setRange(first, last);
    extended = QJsonObject{{"column_id", pinColumnHandle(document, *previous)},
                           {"range", rangeJson(start, last)}};
  }
  automationRefreshPlacements(*document.scene);
  return QJsonObject{
      {"removed", QJsonArray{QJsonObject{
                      {"column_id", pinColumnHandle(document, *at.column)},
                      {"range", rangeJson(first, last)}}}},
      {"extended", extended},
      {"ik_enabled", isIkStatus(*at.root)}};
}

QJsonValue clearPin(Context& context, const QJsonObject& params) {
  // A skeleton that lost IK-COVER (a pinned column deleted, say) is
  // refused by every other rig tool; this one clears it.
  auto& document   = automationRigDocument(context, params, false);
  const auto scope = params.value("scope").toObject();
  SkeletonAt at;
  const int frame = scope.value("frame").toInt();
  buildSkeleton(document, scope, frame, at);
  for (int index = 0; index < at.skeleton.getBoneCount(); ++index)
    requireAutomationUnlocked(*document.scene,
                              *at.skeleton.getBone(index)->getStageObject());
  if (scope.value("kind") == "skeleton")
    return clearSkeleton(context, document, at);
  return clearRange(context, document, at, frame);
}

QJsonObject pinFrameSchema() {
  return {{"type", "integer"}, {"minimum", 0}, {"maximum", LastPinFrame}};
}

}  // namespace

QJsonArray rigPinOperations() {
  QJsonArray catalog;
  const auto id = automationIdSchema();
  addAutomationRigTool(
      catalog, "rig.skeleton.inspect",
      "Read the column skeleton holding a column at a frame: bones with "
      "their joints in stage inches, pin state and ranges, and whether the "
      "root is in IK mode with every frame covered.",
      {{"column_id", id}, {"frame", pinFrameSchema()}}, {"column_id", "frame"},
      false);
  addAutomationRigTool(
      catalog, "rig.pin.set",
      "Pin a column bone from a frame as the Skeleton tool does: keys every "
      "bone there, cuts another bone's pin, and at frame 0 captures the "
      "placement and turns IK on. Reverse with rig.pin.clear.",
      {{"column_id", id},
       {"frame", pinFrameSchema()},
       {"new_key_interpolation",
        QJsonObject{{"type", "string"},
                    {"enum", QJsonArray{"linear", "constant"}}}}},
      {"column_id", "frame", "new_key_interpolation"}, true);
  const QJsonObject skeleton = automationStrictSchema(
      {{"kind", QJsonObject{{"const", "skeleton"}}}, {"column_id", id}},
      {"kind", "column_id"});
  const QJsonObject range =
      automationStrictSchema({{"kind", QJsonObject{{"const", "range"}}},
                              {"column_id", id},
                              {"frame", pinFrameSchema()}},
                             {"kind", "column_id", "frame"});
  addAutomationRigTool(
      catalog, "rig.pin.clear",
      "Clear every pin of a skeleton (IK off), or one pinned range; under IK "
      "the previous pin takes its frames.",
      {{"scope", QJsonObject{{"oneOf", QJsonArray{skeleton, range}}}}},
      {"scope"}, true);
  return catalog;
}

QJsonValue executeRigPins(Context& context, const QString& method,
                          const QJsonObject& params) {
  if (method == "rig.skeleton.inspect") return inspectSkeleton(context, params);
  if (method == "rig.pin.set") return setPin(context, params);
  if (method == "rig.pin.clear") return clearPin(context, params);
  return executeRigIk(context, method, params);
}

void validateAutomationPins(const TStageObject& object) {
  const TPinnedRangeSet* set = object.getPinnedRangeSet();
  const int count            = set->getRangeCount();
  if (count != 0 && !object.getId().isColumn())
    throw Error("unsupported_target", "Only column bones can be pinned.");
  if (count > MaxPinRanges)
    throw Error("resource_limit", "An object holds at most 256 pinned ranges.");
  int next = 0;
  for (int index = 0; index < count; ++index) {
    const auto* range = set->getRangeByIndex(index);
    if (range->first < next || range->second < range->first ||
        range->second > LastPinFrame)
      invalid(
          "Pinned ranges must be sorted, disjoint and within frames 0 "
          "to 1000000.");
    next = range->second + 1;
  }
  if (!isIkStatus(object)) return;
  if (!object.getId().isColumn() || object.getOffsetLayerCount() != 0)
    throw Error("unsupported_target",
                "IK status is admitted only on a column skeleton root without "
                "offset layers.",
                {{"reason", "ik_root"}});
}

void validateAutomationIkCover(ToonzScene& scene) {
  TXsheet& sheet = pinSheet(scene);
  for (int index = 0; index < sheet.getColumnCount(); ++index) {
    const TStageObjectId id = TStageObjectId::ColumnId(index);
    TStageObject* object =
        sheet.getStageObjectTree()->getStageObject(id, false);
    if (!object || !isIkStatus(*object)) continue;
    if (skeletonRootId(sheet, id) != id)
      throw Error("unsupported_target",
                  "IK status is admitted only on a skeleton root.",
                  {{"reason", "ik_root"}});
    requireCover(scene, *object);
  }
}

void automationRequireIkCoverAfter(ToonzScene& scene,
                                   const AutomationStageEdit& edit) {
  StageModel model  = stageModel(scene);
  const auto before = coverFaults(model.nodes);
  playEdit(model, edit);
  for (const auto& [node, fault] : coverFaults(model.nodes)) {
    if (before.count(node)) continue;
    if (fault.reason == "ik_root")
      throw Error("unsupported_target",
                  "The edit would place an IK root under a column; IK status "
                  "is admitted only on a skeleton root. rig.pin.clear can "
                  "clear the skeleton's pins first.",
                  {{"reason", "ik_root"}});
    uncovered(fault.message, fault.frame);
  }
}

std::vector<TStageObject*> automationSkeletonBones(ToonzScene& scene,
                                                   const TStageObject& object) {
  if (!object.getId().isColumn()) return {};
  TXsheet& sheet          = pinSheet(scene);
  const TStageObjectId id = skeletonRootId(sheet, object.getId());
  std::vector<TStageObject*> bones{sheet.getStageObject(id)};
  for (int index = 0; index < sheet.getColumnCount(); ++index) {
    const TStageObjectId column = TStageObjectId::ColumnId(index);
    if (column != id && skeletonRootId(sheet, column) == id)
      bones.push_back(sheet.getStageObject(column));
  }
  return bones;
}

bool automationPinsInert(ToonzScene& scene, const TStageObject& object) {
  const auto bones = automationSkeletonBones(scene, object);
  if (bones.empty() || isIkStatus(*bones.front())) return false;
  for (TStageObject* bone : bones)
    if (bone->getPinnedRangeSet()->getRangeCount() != 0) return true;
  return false;
}

TAffine automationCanonicalPlacement(const QString& scratch,
                                     const TAffine& placement) {
  return canonicalPlacement(scratch, placement);
}

QJsonArray automationPinnedRanges(const TStageObject& object) {
  QJsonArray ranges;
  const TPinnedRangeSet* set = object.getPinnedRangeSet();
  for (int index = 0; index < set->getRangeCount(); ++index) {
    const auto* range = set->getRangeByIndex(index);
    ranges.append(pinRangeJson(range->first, range->second));
  }
  return ranges;
}

}  // namespace GroundzeroAutomation
