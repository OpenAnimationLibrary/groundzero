#include "automation_pose.h"
#include "automation.h"
#include "automation_animation.h"
#include "automation_rig.h"

#include "tdoubleparam.h"
#include "toonz/poselibrary.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"

#include <QSet>
#include <QUuid>

#include <cmath>
#include <map>
#include <set>

// The scene's pose library (toonzlib/poselibrary.cpp) as the editor's Poses
// pane edits it (toonz/posespane.cpp: Set Base, Add Pose, apply), with
// unique names (rigging D10), explicit key types and no thumbnails
// (contract w6-rigs RA-11 to RA-13). Pose sets are the Library's (W7:15).
namespace GroundzeroAutomation {
namespace {

constexpr int MaxObjects   = 256;
constexpr int MaxPoses     = 1024;
constexpr int MaxEntries   = 65536;
constexpr double MaxValue  = 1000000;
constexpr double MaxWeight = 10;
constexpr double NoChange  = 1e-9;

using Entry   = PoseLibrary::Entry;
using Entries = std::vector<Entry>;

[[noreturn]] void invalid(const QString& message,
                          const QJsonObject& details = {}) {
  throw Error("invalid_params", message, details);
}

TXsheet& topSheet(ToonzScene& scene) { return *scene.getTopXsheet(); }

PoseLibrary& libraryOf(ToonzScene& scene) {
  PoseLibrary* library = scene.getPoseLibrary();
  if (!library) throw Error("native_error", "The scene has no pose library.");
  return *library;
}

TStageObject* topObject(ToonzScene& scene, const TStageObjectId& id) {
  return topSheet(scene).getStageObjectTree()->getStageObject(id, false);
}

// The channels the worker writes: the seven it exposes. so, shx and shy stay
// at zero in its profile and pos needs a motion path.
const char* exposedName(const std::string& channel) {
  static const std::map<std::string, const char*> names{
      {"x", "x"},        {"y", "y"},        {"z", "z"},     {"rot", "rotation"},
      {"sx", "scale_x"}, {"sy", "scale_y"}, {"sc", "scale"}};
  const auto found = names.find(channel);
  return found == names.end() ? nullptr : found->second;
}

// An entry names a top-sheet pegbar, column or camera; a library an editor
// saved can name the table, which scene admission refuses like the tools do
// (W8-10).
void requireEntry(ToonzScene& scene, const Entry& entry) {
  requireAutomationPoseTarget(entry.m_objectId);
  if (!topObject(scene, entry.m_objectId))
    invalid("A pose entry names a stage object the top sheet lacks.",
            {{"object", QString::fromStdString(entry.m_objectId.toString())}});
  if (PoseLibrary::getStageObjectChannel(entry.m_channel) < 0)
    throw Error("unsupported_target",
                "Pose entries name native stage channels; Plastic channels "
                "need Plastic deformations, which this profile lacks.",
                {{"channel", QString::fromStdString(entry.m_channel)}});
  if (!std::isfinite(entry.m_value) || std::abs(entry.m_value) > MaxValue)
    invalid("A pose value is outside +-1000000.",
            {{"channel", QString::fromStdString(entry.m_channel)}});
}

QString poseId(Document& document, const QString& name) {
  for (auto it = document.poses.constBegin(); it != document.poses.constEnd();
       ++it)
    if (it.value() == name) return it.key();
  const QString id =
      "pose_" + QUuid::createUuid().toString(QUuid::WithoutBraces);
  document.poses.insert(id, name);
  return id;
}

int poseIndex(const PoseLibrary& library, const QString& name) {
  for (int index = 0; index < library.getPoseCount(); ++index)
    if (library.getPose(index).m_name == name) return index;
  return -1;
}

int resolvePose(Document& document, const QString& id) {
  const auto found = document.poses.constFind(id);
  const int index  = found == document.poses.constEnd()
                         ? -1
                         : poseIndex(libraryOf(*document.scene), found.value());
  if (index < 0)
    throw Error("invalid_handle",
                "The pose handle is unknown, deleted or belongs to another "
                "document.");
  return index;
}

QJsonArray entriesJson(Document& document, const Entries& entries,
                       const QString& valueKey) {
  QJsonArray list;
  for (const Entry& entry : entries)
    list.append(QJsonObject{
        {"object_id",
         document.idForObject(topObject(*document.scene, entry.m_objectId))},
        {"channel", QString::fromStdString(entry.m_channel)},
        {valueKey, entry.m_value}});
  return list;
}

QJsonObject poseJson(Document& document, const PoseLibrary::Pose& pose) {
  return {{"pose_id", poseId(document, pose.m_name)},
          {"name", pose.m_name},
          {"entries", entriesJson(document, pose.m_entries, "offset")}};
}

QString poseName(const QJsonObject& params) {
  const QString name = params.value("name").toString();
  requireAutomationName(name);
  return name;
}

void requireFreePoseName(const PoseLibrary& library, const QString& name) {
  if (poseIndex(library, name) >= 0)
    throw Error("name_conflict", "The scene already has a pose named so.",
                {{"name", name}});
}

int entryCount(const PoseLibrary& library) {
  int count = int(library.getBase().size());
  for (int index = 0; index < library.getPoseCount(); ++index)
    count += int(library.getPose(index).m_entries.size());
  return count;
}

[[noreturn]] void refusePoseTarget() {
  throw Error("unsupported_target",
              "Poses name the top sheet's pegbars, columns and cameras.");
}

// The stage object a pose names: one of the top sheet's pegbars, columns and
// cameras, never the table.
TStageObject* poseObject(Document& document, const QString& handle) {
  TStageObject* object = document.object(handle);
  if (object->getId().isTable() ||
      topObject(*document.scene, object->getId()) != object)
    refusePoseTarget();
  return object;
}

std::vector<TStageObjectId> requestedObjects(Document& document,
                                             const QJsonArray& ids) {
  std::vector<TStageObjectId> objects;
  QSet<QString> seen;
  for (const QJsonValue& value : ids) {
    if (seen.contains(value.toString())) invalid("object_ids must be unique.");
    seen.insert(value.toString());
    objects.push_back(poseObject(document, value.toString())->getId());
  }
  return objects;
}

bool sameEntries(const Entries& left, const Entries& right) {
  if (left.size() != right.size()) return false;
  for (std::size_t index = 0; index < left.size(); ++index)
    if (left[index].m_objectId != right[index].m_objectId ||
        left[index].m_channel != right[index].m_channel ||
        left[index].m_value != right[index].m_value)
      return false;
  return true;
}

// A pose stores offsets from the base value of each entry it names, so a base
// that changes or drops one of those values would give the pose another
// meaning. Like any call whose basis moved since the caller read it, it is
// refused with revision_conflict, naming the poses it would break (W7CL-65).
// Base values no pose names, and new objects, may change freely.
void requireBaseKeepsPoses(Document& document, const PoseLibrary& library,
                           const Entries& next) {
  std::map<std::pair<TStageObjectId, std::string>, double> before, after;
  for (const Entry& entry : library.getBase())
    before[{entry.m_objectId, entry.m_channel}] = entry.m_value;
  for (const Entry& entry : next)
    after[{entry.m_objectId, entry.m_channel}] = entry.m_value;
  QJsonArray stale;
  for (int index = 0; index < library.getPoseCount(); ++index) {
    const auto& pose = library.getPose(index);
    for (const Entry& entry : pose.m_entries) {
      const auto key   = std::make_pair(entry.m_objectId, entry.m_channel);
      const auto was   = before.find(key);
      const auto found = after.find(key);
      if (was == before.end()) continue;
      if (found != after.end() &&
          std::abs(found->second - was->second) <= NoChange)
        continue;
      stale.append(poseId(document, pose.m_name));
      break;
    }
  }
  if (stale.isEmpty()) return;
  throw Error("revision_conflict",
              "Stored poses are offsets from the current base pose, and this "
              "base would change or drop a value they name; delete or update "
              "those poses first.",
              {{"reason", "base_changed"},
               {"poses", stale},
               {"document_id", document.id},
               {"revision", document.revisionText()}});
}

QJsonValue setBase(Context& context, const QJsonObject& params) {
  auto& document = automationRigDocument(context, params);
  auto& scene    = *document.scene;
  const auto ids =
      requestedObjects(document, params.value("object_ids").toArray());
  Entries values;
  PoseLibrary::captureValues(&topSheet(scene), ids,
                             params.value("frame").toInt(), values);
  for (const Entry& entry : values) requireEntry(scene, entry);
  PoseLibrary& library = libraryOf(scene);
  requireBaseKeepsPoses(document, library, values);
  if (entryCount(library) - int(library.getBase().size()) + int(values.size()) >
      MaxEntries)
    throw Error("resource_limit",
                "A pose library holds at most 65536 entries.");
  if (!sameEntries(values, library.getBase())) {
    context.markMutationStarted();
    library.setBase(values);
  }
  return QJsonObject{{"objects", int(ids.size())},
                     {"entries", int(values.size())}};
}

// Objects whose enabled offset layers add to a base channel at the frame:
// the native capture reads base curves only (RA-11).
QJsonArray layersIgnored(Document& document,
                         const std::vector<TStageObjectId>& ids, int frame) {
  QJsonArray objects;
  for (const TStageObjectId& id : ids) {
    TStageObject* object = topObject(*document.scene, id);
    for (const auto& channel : automationRigChannels())
      if (object->getOffsetValue(
              static_cast<TStageObject::Channel>(channel.native), frame) != 0) {
        objects.append(document.idForObject(object));
        break;
      }
  }
  return objects;
}

QJsonValue capturePose(Context& context, const QJsonObject& params) {
  auto& document       = automationRigDocument(context, params);
  auto& scene          = *document.scene;
  PoseLibrary& library = libraryOf(scene);
  const QString name   = poseName(params);
  requireFreePoseName(library, name);
  const Entries& base = library.getBase();
  if (base.empty())
    invalid("Set a base pose first (pose.base.set).", {{"reason", "no_base"}});
  if (library.getPoseCount() >= MaxPoses)
    throw Error("resource_limit", "A pose library holds at most 1024 poses.");
  std::vector<TStageObjectId> ids;
  for (const Entry& entry : base)
    if (std::find(ids.begin(), ids.end(), entry.m_objectId) == ids.end())
      ids.push_back(entry.m_objectId);
  const int frame = params.value("frame").toInt();
  Entries current;
  PoseLibrary::captureValues(&topSheet(scene), ids, frame, current);
  std::map<std::pair<TStageObjectId, std::string>, double> values;
  for (const Entry& entry : current)
    values[{entry.m_objectId, entry.m_channel}] = entry.m_value;
  PoseLibrary::Pose pose;
  pose.m_name = name;
  for (const Entry& entry : base) {
    const auto found = values.find({entry.m_objectId, entry.m_channel});
    if (found == values.end()) continue;
    const double offset = found->second - entry.m_value;
    if (std::abs(offset) > NoChange)
      pose.m_entries.push_back(
          Entry(entry.m_objectId, entry.m_channel, offset));
  }
  if (pose.m_entries.empty())
    invalid("The pose at the frame does not differ from the base.",
            {{"reason", "no_difference"}});
  for (const Entry& entry : pose.m_entries) requireEntry(scene, entry);
  if (entryCount(library) + int(pose.m_entries.size()) > MaxEntries)
    throw Error("resource_limit",
                "A pose library holds at most 65536 entries.");
  context.markMutationStarted();
  library.addPose(pose);
  return QJsonObject{
      {"pose", poseJson(document, pose)},
      {"offset_layers_ignored", layersIgnored(document, ids, frame)}};
}

QJsonValue inspectPoses(Context& context, const QJsonObject& params) {
  auto& document       = automationRigDocument(context, params);
  PoseLibrary& library = libraryOf(*document.scene);
  QJsonArray poses;
  for (int index = 0; index < library.getPoseCount(); ++index) {
    const auto& pose = library.getPose(index);
    poses.append(QJsonObject{{"pose_id", poseId(document, pose.m_name)},
                             {"name", pose.m_name},
                             {"entry_count", int(pose.m_entries.size())}});
  }
  QJsonObject result{
      {"document_id", document.id},
      {"revision", document.revisionText()},
      {"poses", poses},
      {"base", entriesJson(document, library.getBase(), "value")}};
  if (params.contains("pose_id"))
    result.insert(
        "pose",
        poseJson(document, library.getPose(resolvePose(
                               document, params.value("pose_id").toString()))));
  return result;
}

Entries requestedEntries(Document& document, const QJsonArray& values) {
  Entries entries;
  std::set<std::pair<TStageObjectId, std::string>> seen;
  for (const QJsonValue& value : values) {
    const auto item = value.toObject();
    const Entry entry(
        poseObject(document, item.value("object_id").toString())->getId(),
        item.value("channel").toString().toStdString(),
        item.value("offset").toDouble());
    requireEntry(*document.scene, entry);
    if (!seen.insert({entry.m_objectId, entry.m_channel}).second)
      invalid("A pose names one object channel once.");
    entries.push_back(entry);
  }
  return entries;
}

void replacePose(PoseLibrary& library, int index,
                 const PoseLibrary::Pose& pose) {
  PoseLibrary next;
  next.setBase(library.getBase());
  for (int other = 0; other < library.getPoseCount(); ++other)
    next.addPose(other == index ? pose : library.getPose(other));
  library = next;
}

QJsonValue updatePose(Context& context, const QJsonObject& params) {
  auto& document       = automationRigDocument(context, params);
  PoseLibrary& library = libraryOf(*document.scene);
  const QString id     = requiredString(params, "pose_id");
  const int index      = resolvePose(document, id);
  if (!params.contains("name") && !params.contains("entries"))
    invalid("Supply name, entries or both.");
  PoseLibrary::Pose pose = library.getPose(index);
  if (params.contains("name")) {
    const QString name = poseName(params);
    if (name != pose.m_name) requireFreePoseName(library, name);
    pose.m_name = name;
  }
  if (params.contains("entries")) {
    pose.m_entries =
        requestedEntries(document, params.value("entries").toArray());
    if (entryCount(library) - int(library.getPose(index).m_entries.size()) +
            int(pose.m_entries.size()) >
        MaxEntries)
      throw Error("resource_limit",
                  "A pose library holds at most 65536 entries.");
  }
  const auto& old = library.getPose(index);
  if (pose.m_name != old.m_name ||
      !sameEntries(pose.m_entries, old.m_entries)) {
    context.markMutationStarted();
    replacePose(library, index, pose);
    document.poses[id] = pose.m_name;
  }
  return QJsonObject{{"pose", poseJson(document, library.getPose(index))}};
}

QJsonValue deletePose(Context& context, const QJsonObject& params) {
  auto& document   = automationRigDocument(context, params);
  const QString id = requiredString(params, "pose_id");
  const int index  = resolvePose(document, id);
  context.markMutationStarted();
  libraryOf(*document.scene).removePose(index);
  document.poses.remove(id);
  return QJsonObject{{"pose_id", id}};
}

// ------------------------------------------------------------ apply

struct Write final {
  TStageObject* object;
  TDoubleParam* curve;
  std::string channel;
  double before;
  double after;
  bool created;
};

QJsonObject skippedJson(Document& document, TStageObject* object,
                        const std::string& channel, const QString& reason) {
  return {{"object_id", document.idForObject(object)},
          {"channel", QString::fromStdString(channel)},
          {"reason", reason}};
}

void requirePoseWritable(const TDoubleParam& curve, int frame,
                         const std::string& channel) {
  if (curve.isEditorLocked())
    throw Error("locked", "A pose channel is locked.",
                {{"channel", QString::fromStdString(channel)}});
  for (int index = 0; index < curve.getKeyframeCount(); ++index)
    if (!TDoubleKeyframe::isKeyframeBased(curve.getKeyframe(index).m_type))
      throw Error("unsupported_interpolation",
                  "A pose channel has an expression, file or similar-shape "
                  "segment.",
                  {{"reason", "non_keyframe_segment"},
                   {"channel", QString::fromStdString(channel)}});
  if (curve.isCycleEnabled() && !curve.isKeyframe(frame))
    throw Error("unsupported_interpolation",
                "A new key would change a cyclic channel's cycle.",
                {{"reason", "cyclic_curve"},
                 {"channel", QString::fromStdString(channel)}});
}

void writePoseKey(TDoubleParam& curve, int frame, double value,
                  TDoubleKeyframe::Type type) {
  AnimationCurveEdit edit;
  edit.defaultValue = curve.getDefaultValue();
  edit.cycle        = curve.isCycleEnabled();
  bool found        = false;
  for (int index = 0; index < curve.getKeyframeCount(); ++index) {
    TDoubleKeyframe key = curve.getKeyframe(index);
    if (key.m_frame == frame) {
      key.m_value = value;
      found       = true;
    }
    edit.keys.push_back(key);
  }
  if (!found) {
    TDoubleKeyframe key(frame, value);
    key.m_type          = type;
    key.m_isKeyframe    = true;
    key.m_linkedHandles = true;
    edit.keys.push_back(key);
    std::sort(edit.keys.begin(), edit.keys.end());
  }
  applyAnimationCurveEdit(curve, edit);
}

struct ApplyPlan final {
  std::vector<Write> writes;
  QJsonArray skipped;
  std::vector<TStageObject*> layerOwners;
};

// Keys mode: current + weight x offset on the base curve (posespane.cpp
// applyPoseKeys); layer mode: weight x offset on a new layer's curve.
ApplyPlan planApply(Document& document, const PoseLibrary::Pose& pose,
                    int frame, double weight, bool layer) {
  ApplyPlan plan;
  for (const Entry& entry : pose.m_entries) {
    TStageObject* object = topObject(*document.scene, entry.m_objectId);
    if (!object)
      throw Error("stale_target", "A pose entry's stage object is gone.",
                  {{"reason", "missing_object"}});
    const int native = PoseLibrary::getStageObjectChannel(entry.m_channel);
    if (native < 0)
      throw Error("stale_target", "A pose entry's channel is gone.",
                  {{"reason", "missing_channel"}});
    if (entry.m_channel == "pos") {
      plan.skipped.append(skippedJson(document, object, entry.m_channel,
                                      layer ? "no_offset_curve" : "path"));
      continue;
    }
    if (!exposedName(entry.m_channel)) {
      plan.skipped.append(
          skippedJson(document, object, entry.m_channel, "unexposed_channel"));
      continue;
    }
    TDoubleParam* curve =
        layer ? nullptr
              : object->getParam(static_cast<TStageObject::Channel>(native));
    const double before = curve ? curve->getValue(frame) : 0;
    if (curve) requirePoseWritable(*curve, frame, entry.m_channel);
    if (layer && std::find(plan.layerOwners.begin(), plan.layerOwners.end(),
                           object) == plan.layerOwners.end())
      plan.layerOwners.push_back(object);
    plan.writes.push_back({object, curve, entry.m_channel, before,
                           before + weight * entry.m_value,
                           !curve || !curve->isKeyframe(frame)});
  }
  if (plan.writes.empty())
    invalid("None of the pose's channels can be written in this mode.",
            {{"reason", "nothing_applicable"}});
  return plan;
}

TDoubleParam* layerCurve(const TStageObject& object, const QString& name,
                         const std::string& channel) {
  return object.getOffsetParam(
      object.findOffsetLayer(name.toStdWString()),
      static_cast<TStageObject::Channel>(
          PoseLibrary::getStageObjectChannel(channel)));
}

void addLayers(Document& document, ApplyPlan& plan, const QString& name) {
  for (TStageObject* object : plan.layerOwners) {
    requireAutomationLayerRoom(*document.scene, *object);
    if (object->findOffsetLayer(name.toStdWString()) >= 0)
      throw Error("name_conflict",
                  "An object already has an offset layer named so.",
                  {{"object_id", document.idForObject(object)}});
  }
}

QJsonValue applyPose(Context& context, const QJsonObject& params) {
  auto& document  = automationRigDocument(context, params);
  const int index = resolvePose(document, requiredString(params, "pose_id"));
  const auto pose = libraryOf(*document.scene).getPose(index);
  const int frame = params.value("frame").toInt();
  const double weight = params.value("weight").toDouble();
  if (weight == 0 || std::abs(weight) > MaxWeight)
    invalid("weight is between -10 and 10 and not 0.");
  const auto mode    = params.value("mode").toObject();
  const bool layer   = mode.value("kind") == "offset_layer";
  const QString name = mode.value("layer_name").toString();
  if (layer) requireAutomationName(name);
  const auto type = mode.value("new_key_interpolation") == "constant"
                        ? TDoubleKeyframe::Constant
                        : TDoubleKeyframe::Linear;
  ApplyPlan plan  = planApply(document, pose, frame, weight, layer);
  if (layer) addLayers(document, plan, name);
  context.markMutationStarted();
  for (TStageObject* object : plan.layerOwners) {
    TStageObject::OffsetLayer created =
        object->createOffsetLayer(name.toStdWString());
    object->insertOffsetLayer(object->getOffsetLayerCount(), created);
    registerAutomationLayers(document, *object);
  }
  QJsonArray written;
  for (Write& write : plan.writes) {
    if (layer) write.curve = layerCurve(*write.object, name, write.channel);
    writePoseKey(*write.curve, frame, write.after, type);
    written.append(
        QJsonObject{{"object_id", document.idForObject(write.object)},
                    {"channel", QString::fromStdString(write.channel)},
                    {"before", write.before},
                    {"after", write.after},
                    {"key_created", write.created}});
  }
  return QJsonObject{{"pose_id", params.value("pose_id")},
                     {"written", written},
                     {"skipped", plan.skipped}};
}

QJsonObject entrySchema() {
  return automationStrictSchema(
      {{"object_id", automationIdSchema()},
       {"channel",
        QJsonObject{{"type", "string"},
                    {"enum", QJsonArray{"x", "y", "z", "so", "sx", "sy", "sc",
                                        "rot", "pos", "shx", "shy"}}}},
       {"offset", QJsonObject{{"type", "number"},
                              {"minimum", -MaxValue},
                              {"maximum", MaxValue}}}},
      {"object_id", "channel", "offset"});
}

QJsonObject poseFrameSchema() {
  return {{"type", "integer"}, {"minimum", 0}, {"maximum", 1000000}};
}

// The entries a save keeps: none on a column at or after `firstFree`.
Entries savedEntries(const Entries& entries, int firstFree) {
  Entries kept;
  for (const Entry& entry : entries)
    if (!entry.m_objectId.isColumn() || entry.m_objectId.getIndex() < firstFree)
      kept.push_back(entry);
  return kept;
}

}  // namespace

QJsonArray poseOperations() {
  QJsonArray catalog;
  const auto id   = automationIdSchema();
  const auto name = boundedNameSchema(256, true);
  addAutomationRigTool(
      catalog, "pose.base.set",
      "Set the scene's base pose: the values of the native pose channels of "
      "up to 256 top-sheet objects at a frame, as the Poses pane's Set Base.",
      {{"object_ids", QJsonObject{{"type", "array"},
                                  {"items", id},
                                  {"minItems", 1},
                                  {"maxItems", MaxObjects}}},
       {"frame", poseFrameSchema()}},
      {"object_ids", "frame"}, true);
  addAutomationRigTool(
      catalog, "pose.capture",
      "Store the pose at a frame as offsets from the base, under a unique "
      "name. Base curves are read; offset layers are ignored and reported.",
      {{"name", name}, {"frame", poseFrameSchema()}}, {"name", "frame"}, true);
  addAutomationRigTool(
      catalog, "pose.inspect",
      "List the scene's poses and base, or read one pose's entries.",
      {{"pose_id", id}}, {}, false);
  addAutomationRigTool(catalog, "pose.update",
                       "Rename a pose or replace its entries.",
                       {{"pose_id", id},
                        {"name", name},
                        {"entries", QJsonObject{{"type", "array"},
                                                {"items", entrySchema()},
                                                {"minItems", 1},
                                                {"maxItems", MaxEntries}}}},
                       {"pose_id"}, true);
  addAutomationRigTool(catalog, "pose.delete",
                       "Remove a pose from the scene's library.",
                       {{"pose_id", id}}, {"pose_id"}, true);
  const QJsonObject keys = automationStrictSchema(
      {{"kind", QJsonObject{{"const", "keys"}}},
       {"new_key_interpolation",
        QJsonObject{{"type", "string"},
                    {"enum", QJsonArray{"linear", "constant"}}}}},
      {"kind", "new_key_interpolation"});
  const QJsonObject layer = automationStrictSchema(
      {{"kind", QJsonObject{{"const", "offset_layer"}}}, {"layer_name", name}},
      {"kind", "layer_name"});
  addAutomationRigTool(
      catalog, "pose.apply",
      "Key current + weight x offset of a pose's channels at a frame, or "
      "weight x offset on a new offset layer. A retry with the same "
      "operation_id replays its result and never adds the offset twice.",
      {{"pose_id", id},
       {"frame", poseFrameSchema()},
       {"weight", QJsonObject{{"type", "number"},
                              {"minimum", -MaxWeight},
                              {"maximum", MaxWeight}}},
       {"mode", QJsonObject{{"oneOf", QJsonArray{keys, layer}}}}},
      {"pose_id", "frame", "weight", "mode"}, true);
  return catalog;
}

QJsonValue executePose(Context& context, const QString& method,
                       const QJsonObject& params) {
  static const std::map<QString, QJsonValue (*)(Context&, const QJsonObject&)>
      handlers{{"pose.base.set", setBase},     {"pose.capture", capturePose},
               {"pose.inspect", inspectPoses}, {"pose.update", updatePose},
               {"pose.delete", deletePose},    {"pose.apply", applyPose}};
  const auto found = handlers.find(method);
  if (found == handlers.end())
    throw Error("unknown_method", "Unknown pose operation.");
  return found->second(context, params);
}

void requireAutomationPoseTarget(const TStageObjectId& id) {
  if (id.isTable()) refusePoseTarget();
}

void validateAutomationPoses(ToonzScene& scene) {
  const PoseLibrary* library = scene.getPoseLibrary();
  if (!library || library->isEmpty()) return;
  if (library->getBase().empty())
    invalid("Saved poses need a base pose.", {{"reason", "no_base"}});
  if (library->getPoseCount() > MaxPoses || entryCount(*library) > MaxEntries)
    throw Error("resource_limit",
                "A pose library holds at most 1024 poses and 65536 entries.");
  for (const Entry& entry : library->getBase()) requireEntry(scene, entry);
  QSet<QString> names;
  for (int index = 0; index < library->getPoseCount(); ++index) {
    const auto& pose = library->getPose(index);
    requireAutomationName(pose.m_name);
    if (names.contains(pose.m_name))
      invalid("Pose names must be unique.", {{"name", pose.m_name}});
    names.insert(pose.m_name);
    for (const Entry& entry : pose.m_entries) requireEntry(scene, entry);
  }
}

AutomationSavedPoses::AutomationSavedPoses(ToonzScene& scene)
    : m_library(scene.getPoseLibrary()) {
  if (!m_library || m_library->isEmpty()) return;
  const int firstFree = topSheet(scene).getFirstFreeColumnIndex();
  PoseLibrary saved;
  saved.setBase(savedEntries(m_library->getBase(), firstFree));
  if (saved.getBase().empty() && !m_library->getBase().empty())
    throw Error("unsupported_column",
                "The pose base names only empty columns after the last used "
                "one, which a save drops; expose a cell in one of them or set "
                "the base on other objects with pose.base.set.",
                {{"reason", "pose_base_dropped"}});
  for (int index = 0; index < m_library->getPoseCount(); ++index) {
    PoseLibrary::Pose pose = m_library->getPose(index);
    pose.m_entries         = savedEntries(pose.m_entries, firstFree);
    saved.addPose(pose);
  }
  m_kept     = std::make_unique<PoseLibrary>(*m_library);
  *m_library = saved;
}

AutomationSavedPoses::~AutomationSavedPoses() {
  if (m_kept) *m_library = *m_kept;
}

}  // namespace GroundzeroAutomation
