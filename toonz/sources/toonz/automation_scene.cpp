#include "automation.h"
#include "automation_kept_opaque.h"
#include "automation_animation.h"
#include "automation_animation_keys.h"
#include "automation_animation_targets.h"
#include "automation_audio.h"
#include "automation_path.h"
#include "automation_drawing.h"
#include "automation_expression.h"
#include "automation_files.h"
#include "automation_object.h"
#include "automation_projects.h"
#include "automation_resources.h"
#include "automation_rig.h"
#include "automation_scene_host.h"
#include "automation_subxsheet.h"
#include "automation_scene_settings.h"
#include "automation_scene_shared.h"

#include "tdoubleparam.h"
#include "toutputproperties.h"
#include "toonz/levelset.h"
#include "toonz/sceneproperties.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"

#include <QDir>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QSet>

#include <cmath>
#include <functional>
#include <map>
#include <vector>

namespace GroundzeroAutomation {
using namespace SceneShared;
namespace {

QJsonObject summaryOffsetSchema() {
  return {{"type", "integer"}, {"minimum", 0}, {"maximum", 16384}};
}

QJsonObject arraySchema(const QJsonObject& items) {
  return {{"type", "array"},
          {"items", items},
          {"minItems", 1},
          {"maxItems", MaxSpan}};
}

QJsonObject describeObject(Document& document, TStageObject* object) {
  const TStageObjectId id = object->getId();
  QString kind            = "table";
  if (id.isColumn()) kind = "column";
  if (id.isCamera()) kind = "camera";
  if (id.isPegbar()) kind = "pegbar";
  TStageObject* parent =
      tree(document)->getStageObject(object->getParent(), false);
  return {{"object_id", document.idForObject(object)},
          {"kind", kind},
          {"name", QString::fromStdString(object->getName())},
          {"parent_id",
           parent ? QJsonValue(document.idForObject(parent)) : QJsonValue()},
          {"locked", object->isLocked()}};
}

constexpr int DefaultSummaryLimit = 256;
constexpr qint64 MaxSummaryBytes  = 1024 * 1024;
constexpr int MaxSummaryLimit     = 1024;
constexpr int MaxSummaryOffset    = 16384;
// Records stop being added to a page once it holds this many bytes; a page
// always carries the first record of each list it continues.
constexpr qint64 SummaryPageBytes = 256 * 1024;

// Which part of each of the summary's three lists a call returns.
struct SummaryPage final {
  int limit   = DefaultSummaryLimit;
  int columns = 0;
  int levels  = 0;
  int objects = 0;
};

SummaryPage summaryPage(const QJsonObject& params) {
  return {
      integerParam(params, "limit", 1, MaxSummaryLimit, DefaultSummaryLimit),
      integerParam(params, "columns_offset", 0, MaxSummaryOffset, 0),
      integerParam(params, "levels_offset", 0, MaxSummaryOffset, 0),
      integerParam(params, "objects_offset", 0, MaxSummaryOffset, 0)};
}

// One list page: records [offset, next) of total, within the limit and the
// shared byte budget. A null record (an empty column slot) is skipped.
QJsonObject listPage(const QString& name, int total, int offset, int limit,
                     qint64& bytes,
                     const std::function<QJsonValue(int)>& record,
                     QJsonArray& items) {
  if (offset > total)
    throw Error("invalid_params", name + "_offset is beyond the list.",
                {{"total", total}});
  int index = offset;
  for (; index < total && items.size() < limit; ++index) {
    const QJsonValue value = record(index);
    if (value.isNull()) continue;
    const qint64 size =
        QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact).size();
    if (!items.isEmpty() && bytes + size > SummaryPageBytes) break;
    bytes += size;
    items.append(value);
  }
  return {{"offset", offset},
          {"total", total},
          {"next_offset", index < total ? QJsonValue(index) : QJsonValue()}};
}

QJsonObject describeScene(Document& document, bool includeDrawings = true,
                          const SummaryPage& page = SummaryPage()) {
  QJsonArray columns, levels, objects;
  TXsheet* sheet          = document.scene->getXsheet();
  TLevelSet* cast         = document.scene->getLevelSet();
  TStageObjectTree* stage = tree(document);
  qint64 bytes            = 0;
  QJsonObject pages{
      {"columns",
       listPage(
           "columns", sheet->getColumnCount(), page.columns, page.limit, bytes,
           [&](int index) -> QJsonValue {
             TXshColumn* column = sheet->getColumn(index);
             return column ? QJsonValue(describeColumn(document, column))
                           : QJsonValue();
           },
           columns)},
      {"levels",
       listPage(
           "levels", cast->getLevelCount(), page.levels, page.limit, bytes,
           [&](int index) -> QJsonValue {
             return describeLevel(document, cast->getLevel(index),
                                  includeDrawings);
           },
           levels)},
      {"objects", listPage(
                      "objects", stage->getStageObjectCount(), page.objects,
                      page.limit, bytes,
                      [&](int index) -> QJsonValue {
                        return describeObject(document,
                                              stage->getStageObject(index));
                      },
                      objects)}};
  if (bytes > MaxSummaryBytes)
    throw Error("resource_limit",
                "One summary record exceeds 1 MiB; pass include_drawings "
                "false or use level.inspect.",
                {{"limit", "page_bytes"}});
  return {
      {"document_id", document.id},
      {"revision", document.revisionText()},
      {"name", QString::fromStdWString(document.scene->getSceneName())},
      {"frame_rate",
       document.scene->getProperties()->getOutputProperties()->getFrameRate()},
      {"frame_count", document.scene->getFrameCount()},
      {"frame_origin", 0},
      {"camera", describeCamera(document)},
      {"columns", columns},
      {"levels", levels},
      {"objects", objects},
      {"mode", "detached"},
      {"access", document.readOnly ? "read_only" : "editable"},
      {"source", document.readOnly
                     ? QJsonValue(document.readOnly->summarySource())
                     : QJsonValue()},
      {"limit", page.limit},
      {"pages", pages},
      {"project", document.project.isEmpty() ? QJsonValue()
                                             : QJsonValue(document.project)}};
}

using Settings = SceneSettings;

Settings readSettings(const QJsonObject& params, ToonzScene& scene) {
  TCamera* camera = scene.getCurrentCamera();
  Settings settings;
  settings.width =
      integerParam(params, "width_px", 1, 8192, camera->getRes().lx);
  settings.height =
      integerParam(params, "height_px", 1, 8192, camera->getRes().ly);
  if (qint64(settings.width) * settings.height > MaxPixels)
    throw Error("resource_limit",
                "Camera resolution exceeds the 16 megapixel limit.");
  settings.widthIn =
      numberParam(params, "width_in", 0.001, 10000, camera->getSize().lx);
  settings.heightIn =
      numberParam(params, "height_in", 0.001, 10000, camera->getSize().ly);
  const double fps =
      scene.getProperties()->getOutputProperties()->getFrameRate();
  settings.fps = numberParam(params, "frame_rate", 1, 240, fps);
  return settings;
}

void applySettings(ToonzScene& scene, const Settings& settings) {
  scene.getCurrentCamera()->setSize(
      TDimensionD(settings.widthIn, settings.heightIn));
  scene.getCurrentCamera()->setRes(TDimension(settings.width, settings.height));
  scene.getProperties()->getOutputProperties()->setFrameRate(settings.fps);
  scene.getProperties()->getPreviewProperties()->setFrameRate(settings.fps);
  setAutomationSoundFrameRate(scene, settings.fps);
}

// A project's scene defaults as explicit settings; a project without a
// camera keeps the scene's.
Settings projectSettings(const QJsonValue& defaults, ToonzScene& scene) {
  const QJsonObject value = defaults.toObject();
  QJsonObject params;
  const std::pair<const char*, const char*> fields[]{
      {"camera_width_px", "width_px"},
      {"camera_height_px", "height_px"},
      {"camera_width_in", "width_in"},
      {"camera_height_in", "height_in"},
      {"frame_rate", "frame_rate"}};
  for (const auto& field : fields)
    if (value.contains(field.first))
      params.insert(field.second, value.value(field.first));
  return readSettings(params, scene);
}

QJsonValue createScene(Context& context, const QJsonObject& params) {
  context.requireDocumentCapacity();
  const QString name = nameParam(params);
  if (name.contains('/') || name.contains('\\') || name == "." || name == "..")
    throw Error("invalid_argument",
                "Scene name must be a name without path separators.");
  auto scene = std::make_unique<ToonzScene>();
  scene->setProject(context.project());
  scene->setScenePath(TFilePath(
      QDir(context.workspace()).filePath(name + ".tnz").toStdWString()));
  applySettings(*scene, {1920, 1080, 16.0, 9.0, 24.0});
  DraftProject project;
  if (params.contains("project_id")) {
    project = draftProject(context, requiredString(params, "project_id"));
    applySettings(*scene, projectSettings(project.sceneDefaults, *scene));
  }
  applySettings(*scene, readSettings(params, *scene));
  applyBackgroundColor(*scene, params);
  context.markMutationStarted();
  Document& document = context.addDocument(std::move(scene));
  document.project   = project.binding;
  return describeScene(document);
}

QJsonValue sceneSummary(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  QJsonObject result =
      describeScene(document, boolParam(params, "include_drawings", true),
                    summaryPage(params));
  const QJsonObject nesting = nestingSummary(*document.scene);
  for (auto it = nesting.begin(); it != nesting.end(); ++it)
    result.insert(it.key(), it.value());
  result.insert("kept_opaque", keptOpaqueItems(document));
  result.insert("left_in_source_copy", leftInSourceCopyOf(document));
  return result;
}

}  // namespace

SettingsChange SceneShared::planSceneSettings(ToonzScene& scene,
                                              const QJsonObject& params) {
  SettingsChange change;
  change.next               = readSettings(params, scene);
  change.current            = readSettings({}, scene);
  change.cameraChanged      = change.next.width != change.current.width ||
                              change.next.height != change.current.height ||
                              change.next.widthIn != change.current.widthIn ||
                              change.next.heightIn != change.current.heightIn ||
                              change.next.fps != change.current.fps;
  change.backgroundChanged  = !sameBackgroundColor(scene, params);
  TStageObjectTree* objects = scene.getXsheet()->getStageObjectTree();
  change.camera = objects->getStageObject(objects->getCurrentCameraId(), false);
  return change;
}

void SceneShared::requireSettingsTiming(ToonzScene& scene,
                                        const SettingsChange& change) {
  // Native clip positions are rounded when the frame rate changes.
  if (change.next.fps != change.current.fps &&
      automationSceneHasSoundClips(scene))
    throw Error("timing_conflict",
                "Remove every sound clip before changing the frame rate.",
                {{"frame_rate", change.current.fps}});
}

void SceneShared::applySceneSettings(ToonzScene& scene,
                                     const SettingsChange& change,
                                     const QJsonObject& params) {
  if (change.cameraChanged) applySettings(scene, change.next);
  applyBackgroundColor(scene, params);
}

QJsonValue SceneShared::updateSettings(Context& context,
                                       const QJsonObject& params) {
  Document& document          = getDocument(context, params);
  const SettingsChange change = planSceneSettings(*document.scene, params);
  if (!change.changed()) return describeScene(document);
  if (change.cameraChanged) requireEditable(document, change.camera);
  requireSettingsTiming(*document.scene, change);
  context.markMutationStarted();
  applySceneSettings(*document.scene, change, params);
  return describeScene(document);
}

namespace {

QJsonValue discardScene(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  const QString id   = document.id;
  const bool held    = automationDocumentHoldsResources(document);
  context.markMutationStarted();
  context.removeDocument(id);
  if (held) retireUnheldResources(context);
  return QJsonObject{{"document_id", id}, {"discarded", true}};
}

QJsonValue inspectProject(Context& context, const QJsonObject& params) {
  if (params.contains("project_id"))
    return inspectGrantedProject(context, requiredString(params, "project_id"));
  return QJsonObject{{"mode", "private_workspace"},
                     {"documents", documentRows(context)},
                     {"arbitrary_scene_open", true},
                     {"read_only_documents",
                      QJsonObject{{"open", readOnlyDocumentCount(context)},
                                  {"max", ReadOnlyDocumentLimit}}},
                     {"live_gui_mutation", false}};
}

QJsonValue createObject(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  requireAutomationPathObjectGrowth(*document.scene);
  const QString name = nameParam(params);
  if (requiredString(params, "kind") != "pegbar")
    throw Error("unsupported_kind",
                "Only pegbar creation is currently supported.");
  TStageObjectTree* objects = tree(document);
  if (objects->getStageObjectCount() >= MaxEntities)
    throw Error("resource_limit",
                "The document already contains 4096 stage objects.");
  context.markMutationStarted();
  TStageObject* object = automationCreatePegbar(*document.scene, name);
  return describeObject(document, object);
}

QJsonValue parentObject(Context& context, const QJsonObject& params) {
  Document& document   = getDocument(context, params);
  TStageObject* object = document.object(requiredString(params, "object_id"));
  TStageObject* parent = document.object(requiredString(params, "parent_id"));
  DocumentNames names(document);
  const AutomationParentPlan plan =
      automationPlanParent(*document.scene, names, *object, *parent, params);
  automationRequireIkCoverAfter(*document.scene,
                                {{}, {{object->getId(), parent->getId()}}, {}});
  if (plan.changed) {
    context.markMutationStarted();
    automationAttachParent(plan);
    automationCompensateParent(plan);
  }
  const QJsonObject world = automationVerifyParent(plan);
  QJsonObject result      = describeObject(document, object);
  result.insert("parent_handle", automationHandleRecord(plan.handle));
  if (!world.isEmpty()) result.insert("world_preservation", world);
  insertAutomationWorldChanges(
      result, plan.frames, plan.before,
      automationPlacements(*document.scene, *object, plan.frames));
  return result;
}

// One channel of an effect parameter named by fx_id: its curve is the
// effect's own, shared by every member of its linked group.
struct AnimationFxTarget final {
  AnimationKeyTarget target;
  AutomationFxChannel fx;
};

AnimationFxTarget readFxTarget(Document& document, const QJsonObject& params) {
  if (params.contains("column_id"))
    throw Error("unsupported_target",
                "Time remap curves are written by column.remap.set, which "
                "replaces the whole remap.",
                {{"edit_via", "column.remap.set"}});
  const AutomationFxChannel channel = automationFxChannel(document, params);
  AnimationKeyTarget target;
  target.curve      = channel.curve;
  target.valueSpace = "fx_parameter";
  target.effect     = true;
  return {target, channel};
}

AnimationKeyTarget readTarget(Document& document, const QJsonObject& params) {
  TStageObject* object = document.object(requiredString(params, "object_id"));
  const AnimationChannel channel = readAnimationChannel(params);
  if (!params.contains("layer_id")) {
    AnimationKeyTarget target = animationBaseTarget(object, channel);
    target.curveData          = document.curveData.get();
    return target;
  }
  const auto layer =
      automationLayer(document, requiredString(params, "layer_id"));
  if (layer.object != object)
    throw Error("invalid_params", "layer_id belongs to another object.");
  if (channel.native == TStageObject::T_Path)
    throw Error("unsupported_channel",
                "Offset layers have no path_position curve.");
  if (channel.native == TStageObject::T_ChannelCount)
    return {object, object->getOffsetLayer(layer.index).m_weight.getPointer(),
            channel, "offset_layer_weight", layer.index};
  return {object, object->getOffsetParam(layer.index, channel.native), channel,
          "offset_layer_curve", layer.index};
}

QString curveAdmission(Document& document, const AnimationKeyTarget& target) {
  try {
    if (target.channel.native == TStageObject::T_Path)
      requireAutomationPathTarget(*document.scene, *target.object, true);
    else
      requireEditable(document, target.object);
    if (target.curve->isEditorLocked()) return "The channel is editor-locked.";
    return animationUnsupportedReason(*target.curve,
                                      animationCyclePolicy(target),
                                      animationExpressionKeys(target));
  } catch (const Error& error) {
    return error.message;
  }
}

QJsonObject channelDescriptor(Document& document, const QString& name,
                              const AnimationKeyTarget& target,
                              const QJsonObject& identity) {
  const QString reason = curveAdmission(document, target);
  const bool path      = target.channel.native == TStageObject::T_Path;
  const int bound      = isAnimationWeight(target) ? 10 : 1000000;
  QJsonObject address  = identity;
  address.insert("channel", name);
  address.insert("unit", target.channel.unit);
  QJsonObject result{
      {"channel", name},
      {"unit", target.channel.unit},
      {"kind", target.layer < 0            ? "stage_channel"
               : isAnimationWeight(target) ? "offset_layer_weight"
                                           : "offset_layer_channel"},
      {"target", address},
      {"edit_via", "animation.set_keys"},
      {"editor_locked", target.curve->isEditorLocked()},
      {"cycle", target.curve->isCycleEnabled()},
      {"cycle_supported", animationCyclePolicy(target) == CyclePolicy::Allow},
      {"key_count", target.curve->getKeyframeCount()},
      {"writable", reason.isEmpty()},
      {"unsupported_reason",
       reason.isEmpty() ? QJsonValue() : QJsonValue(reason)},
      {"interpolations",
       path ? QJsonArray{"constant", "linear"}
            : QJsonArray{"constant", "linear", "ease_in_out", "speed_in_out"}},
      {"frame_bounds", QJsonArray{0, MaxFrame}},
      {"value_bounds", path ? QJsonArray{0, 100} : QJsonArray{-bound, bound}},
      {"step_bounds", path ? QJsonArray{1, 1} : QJsonArray{1, 1000}},
      {"key_time", "integer"},
      {"sample_time", "fractional"}};
  const QJsonObject expression = expressionChannelFields(
      target.channel.native, target.layer >= 0 || isAnimationWeight(target));
  for (auto field = expression.begin(); field != expression.end(); ++field)
    result.insert(field.key(), field.value());
  return result;
}

QJsonValue inspectAnimationChannels(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  if (isAnimationExternalRequest(params))
    return describeAnimationExternalChannels(document, params);
  TStageObject* object = document.object(requiredString(params, "object_id"));
  const bool layered   = params.contains("layer_id");
  QJsonObject identity{{"object_id", document.idForObject(object)}};
  if (layered) identity.insert("layer_id", params.value("layer_id"));
  QJsonArray result;
  for (const auto& item : animationChannels()) {
    if (layered && item.second.native == TStageObject::T_Path) continue;
    QJsonObject request = params;
    request.insert("channel", item.first);
    request.insert("unit", item.second.unit);
    result.append(channelDescriptor(document, item.first,
                                    readTarget(document, request), identity));
  }
  if (layered) {
    QJsonObject request = params;
    request.insert("channel", "weight");
    request.insert("unit", "scalar");
    result.append(channelDescriptor(document, "weight",
                                    readTarget(document, request), identity));
  }
  return QJsonObject{
      {"object_id", document.idForObject(object)},
      {"channels", result},
      {"value_space", layered ? "offset_layer" : "base_channel"},
      {"offset_layers", automationLayerSummaries(document, *object)}};
}

QJsonValue inspectKeys(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  if (isAnimationExternalRequest(params))
    return inspectAnimationExternalKeys(document, params);
  const AnimationKeyTarget target = readTarget(document, params);
  QJsonObject result              = describeAnimationTarget(
      target, *document.scene, document.idForObject(target.object), params);
  addExpressionReferences(document, target.object, result);
  return result;
}

// A key tool on one channel of an effect parameter (fx_id), or on a Plastic
// channel of a mesh column_id (editAnimationPlasticKeys): the write check,
// the edit run on a detached copy of the effect, whose profile (bounds, speed
// handles, constraints) must admit it, and the result that also names every
// effect sharing the curve. set_cycle refuses an effect channel in its plan.
QJsonValue editFxKeys(Context& context, Document& document,
                      const QJsonObject& params, AnimationKeyTool tool) {
  if (isAnimationPlasticRequest(document, params))
    return editAnimationPlasticKeys(context, document, params, tool);
  const AnimationFxTarget effect = readFxTarget(document, params);
  if (tool != AnimationKeyTool::SetCycle)
    automationRequireFxChannelWritable(document, effect.fx);
  const AnimationKeyPlan plan = planAnimationKeys(
      tool, *document.scene, effect.target, params,
      [&](const AnimationKeyEdit& edit) {
        automationValidateFxChannelEdit(
            document, effect.fx,
            [&edit](TDoubleParam& curve) { applyAnimationKeyEdit(curve, edit); });
      });
  if (plan.changed) {
    context.markMutationStarted();
    applyAnimationKeys(plan);
  }
  QJsonObject result = inspectAnimationExternalKeys(document, params);
  automationAddFxAffected(document, effect.fx.fx, result);
  addAnimationToolFields(plan, result);
  return result;
}

QJsonValue editKeys(Context& context, const QJsonObject& params,
                    AnimationKeyTool tool) {
  Document& document = getDocument(context, params);
  if (isAnimationExternalRequest(params))
    return editFxKeys(context, document, params, tool);
  const AnimationKeyTarget target = readTarget(document, params);
  requireEditable(document, target.object);
  QJsonObject request = params;
  if (tool == AnimationKeyTool::SetKeys)
    request.insert("keys", bindExpressionKeys(document, params));
  const AnimationKeyPlan plan =
      planAnimationKeys(tool, *document.scene, target, request);
  if (plan.changed && animationExpressionKeys(target).admitted) {
    TDoubleParamP prospective(new TDoubleParam(*target.curve));
    applyAnimationKeyEdit(*prospective, plan.edit);
    requireExpressionWrite(document, target.object, target.channel.native,
                           *prospective);
  }
  if (plan.changed) {
    context.markMutationStarted();
    applyAnimationKeys(plan);
  }
  QJsonObject result = describeAnimationKeys(
      plan, *document.scene, document.idForObject(target.object), params);
  addExpressionReferences(document, target.object, result);
  return result;
}

QJsonValue setKeys(Context& context, const QJsonObject& params) {
  return editKeys(context, params, AnimationKeyTool::SetKeys);
}

QJsonValue deleteKeys(Context& context, const QJsonObject& params) {
  return editKeys(context, params, AnimationKeyTool::DeleteKeys);
}

QJsonValue insertBreakdown(Context& context, const QJsonObject& params) {
  return editKeys(context, params, AnimationKeyTool::InsertBreakdown);
}

QJsonValue moveKeys(Context& context, const QJsonObject& params) {
  return editKeys(context, params, AnimationKeyTool::MoveKeys);
}

QJsonValue duplicateKeys(Context& context, const QJsonObject& params) {
  return editKeys(context, params, AnimationKeyTool::DuplicateKeys);
}

QJsonValue setCycle(Context& context, const QJsonObject& params) {
  return editKeys(context, params, AnimationKeyTool::SetCycle);
}

// One whole curve named by a copy or retime target: a stage base channel or
// an effect channel.
struct WholeCurve final {
  TDoubleParam* curve;
  AutomationFxChannel fx;
};

WholeCurve wholeCurveTarget(Document& document, const QJsonObject& target,
                            bool writable) {
  if (isAnimationExternalRequest(target)) {
    const AnimationFxTarget effect = readFxTarget(document, target);
    if (writable) automationRequireFxChannelWritable(document, effect.fx);
    return {effect.target.curve, effect.fx};
  }
  auto* object = document.object(requiredString(target, "object_id"));
  const AnimationChannel channel = readAnimationChannel(target);
  if (channel.native == TStageObject::T_Path ||
      channel.native == TStageObject::T_ChannelCount)
    throw Error("unsupported_channel",
                "Whole-curve copy and retime admit stage base channels and "
                "effect channels, not path_position or weight.");
  if (writable) requireEditable(document, object);
  if (object->getOffsetLayerCount() != 0)
    throw Error("unsupported_interpolation",
                "Whole-curve edits do not admit offset layers.");
  return {object->getParam(channel.native), {}};
}

// Validates a whole-curve edit of an effect channel on a detached copy of the
// effect, and names the effects that share the curve in the result.
void validateWholeFxEdit(Document& document, const WholeCurve& target,
                         const AnimationCurveEdit& edit) {
  if (!target.fx.fx) return;
  automationValidateFxChannelEdit(
      document, target.fx,
      [&edit](TDoubleParam& curve) { applyAnimationCurveEdit(curve, edit); });
}

void addWholeFxAffected(Document& document, const WholeCurve& target,
                        QJsonObject& result) {
  if (!target.fx.fx) return;
  QJsonObject affected;
  automationAddFxAffected(document, target.fx.fx, affected);
  result.insert("affected_fx_ids", affected.value("affected_fx_ids"));
  result.insert("linked_group_id", affected.value("linked_group_id"));
}

QJsonValue copyAnimationCurve(Context& context, const QJsonObject& params) {
  Document& document     = getDocument(context, params);
  const auto source      = params.value("source").toObject();
  const auto destination = params.value("destination").toObject();
  if (source.value("unit") != destination.value("unit"))
    throw Error("invalid_params",
                "Curve copy requires matching source and destination units.");
  const WholeCurve from = wholeCurveTarget(document, source, false);
  const WholeCurve to   = wholeCurveTarget(document, destination, true);
  const auto edit       = prepareAnimationCurveCopy(*from.curve, *to.curve);
  validateWholeFxEdit(document, to, edit);
  if (edit.changed) {
    context.markMutationStarted();
    applyAnimationCurveEdit(*to.curve, edit);
  }
  QJsonObject result{{"source", source},
                     {"destination", destination},
                     {"default_value", to.curve->getDefaultValue()},
                     {"cycle", to.curve->isCycleEnabled()},
                     {"keys", inspectAnimationKeys(*to.curve)},
                     {"independent", true},
                     {"affected_domains", QJsonArray{"destination_channel"}}};
  addWholeFxAffected(document, to, result);
  return result;
}

// The bake_policy of a retime: absent or {kind: refuse}, or {kind: bake} with
// the rows and the interpolation of the baked keys.
struct RetimeBakePolicy final {
  bool bake = false;
  BakeRange range;
  bool constant = false;
};

RetimeBakePolicy readRetimeBakePolicy(const QJsonObject& params) {
  const QJsonObject policy = params.value("bake_policy").toObject();
  const QString kind       = policy.value("kind").toString("refuse");
  if (kind == "refuse") {
    if (policy.size() > 1)
      throw Error("invalid_params",
                  "bake_policy refuse takes no rows or interpolation.");
    return {};
  }
  const QString interpolation =
      policy.value("new_key_interpolation").toString();
  if (!policy.value("start_row").isDouble() ||
      !policy.value("end_row").isDouble() ||
      (interpolation != "linear" && interpolation != "constant"))
    throw Error("invalid_params",
                "bake_policy bake needs start_row, end_row and "
                "new_key_interpolation linear or constant.");
  return {true,
          {policy.value("start_row").toInt(), policy.value("end_row").toInt()},
          interpolation == "constant"};
}

// The exact retime, or the bake bake_policy asks for when the map is not
// exact.
AnimationCurveEdit retimeEdit(const TDoubleParam& curve,
                              const QJsonObject& mapping,
                              const RetimeBakePolicy& policy,
                              QJsonValue& report) {
  const bool live = animationCurveHasLiveSegment(curve);
  if (live && !policy.bake)
    throw Error("invalid_params",
                "The curve has expression, similar-shape or file segments, "
                "which no retime moves exactly; bake_policy bake samples it "
                "instead.",
                {{"reason", "non_keyframe_segment"}});
  if (!live) {
    try {
      return prepareAnimationCurveRetime(curve, mapping);
    } catch (const Error& error) {
      if (!policy.bake ||
          error.details.value("reason").toString() != "inexact_map")
        throw;
    }
  }
  const auto baked = prepareAnimationCurveRetimeBake(
      curve, mapping, policy.range, policy.constant);
  report = baked.report.toJsonObject();
  return baked.edit;
}

QJsonValue retimeAnimationCurve(Context& context, const QJsonObject& params) {
  Document& document     = getDocument(context, params);
  const WholeCurve curve = wholeCurveTarget(document, params, true);
  const QJsonObject mapping{{"origin_frame", params.value("origin_frame")},
                            {"shift_frames", params.value("shift_frames")},
                            {"scale", params.value("scale")}};
  QJsonValue report;
  const RetimeBakePolicy policy = readRetimeBakePolicy(params);
  // A bake evaluates the expression segments at every row: E1's budget.
  if (policy.bake && !curve.fx.fx && animationCurveHasLiveSegment(*curve.curve))
    requireExpressionSample(
        document, document.object(requiredString(params, "object_id")),
        readAnimationChannel(params).native,
        policy.range.endRow - policy.range.startRow + 1);
  const auto edit = retimeEdit(*curve.curve, mapping, policy, report);
  validateWholeFxEdit(document, curve, edit);
  if (edit.changed) {
    context.markMutationStarted();
    applyAnimationCurveEdit(*curve.curve, edit);
  }
  const char* owner = curve.fx.fx ? "fx_id" : "object_id";
  QJsonObject result{{owner, params.value(owner)},
                     {"channel", params.value("channel")},
                     {"unit", params.value("unit")},
                     {"default_value", curve.curve->getDefaultValue()},
                     {"cycle", curve.curve->isCycleEnabled()},
                     {"keys", inspectAnimationKeys(*curve.curve)},
                     {"time_mapping", mapping},
                     {"bake_report", report},
                     {"affected_domains", QJsonArray{"target_channel"}}};
  addWholeFxAffected(document, curve, result);
  return result;
}

// animation.sample stops a request that runs longer than this.
constexpr qint64 SampleDeadlineMs = 2000;

void requireSampledLayers(const AnimationKeyTarget& target) {
  requireSupportedAnimationCurve(*target.curve, animationCyclePolicy(target),
                                 animationExpressionKeys(target));
  if (target.layer >= 0) {
    requireSupportedAnimationCurve(
        *target.object->getOffsetLayer(target.layer).m_weight);
    return;
  }
  if (!TStageObject::isOffsetChannel(target.channel.native)) return;
  for (int index = 0; index < target.object->getOffsetLayerCount(); ++index) {
    requireSupportedAnimationCurve(
        *target.object->getOffsetLayer(index).m_weight);
    requireSupportedAnimationCurve(
        *target.object->getOffsetParam(index, target.channel.native));
  }
}

QJsonObject sampleValue(const AnimationKeyTarget& target, double frame) {
  double value = 0;
  std::string error;
  if (!target.curve->getValueChecked(frame, value, error) ||
      !std::isfinite(value))
    throw Error(
        "invalid_argument",
        "Native animation evaluation failed: " + QString::fromStdString(error),
        {{"frame", frame}});
  if (target.layer < 0) {
    const double offset =
        target.object->getOffsetValue(target.channel.native, frame);
    return {{"frame", frame},
            {"value", value + offset},
            {"base_value", value},
            {"offset_value", offset}};
  }
  const auto& layer   = target.object->getOffsetLayer(target.layer);
  const double weight =
      isAnimationWeight(target) ? 1 : layer.m_weight->getValue(frame);
  return {{"frame", frame},
          {"value", value},
          {"weighted_value", layer.m_enabled ? weight * value : 0.0}};
}

QJsonValue sampleAnimation(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  if (isAnimationExternalRequest(params))
    return sampleAnimationExternal(document, params);
  const AnimationKeyTarget target = readTarget(document, params);
  const QJsonArray frames         = readAnimationArray(params, "frames");
  requireSampledLayers(target);
  if (target.channel.native == TStageObject::T_Path)
    requireAutomationPathTarget(*document.scene, *target.object, false);
  QSet<double> seen;
  std::vector<double> requested;
  for (const auto& value : frames) {
    const double frame = numberParam({{"frame", value}}, "frame", 0, MaxFrame, 0);
    if (seen.contains(frame))
      throw Error("invalid_argument", "frames must not contain duplicates.");
    seen.insert(frame);
    requested.push_back(frame);
  }
  requireAnimationSampleBudget(*target.curve, requested);
  if (animationExpressionKeys(target).admitted)
    requireExpressionSample(document, target.object, target.channel.native,
                            int(requested.size()));
  QElapsedTimer clock;
  clock.start();
  QJsonArray values;
  for (const double frame : requested) {
    values.append(sampleValue(target, frame));
    if (clock.elapsed() > SampleDeadlineMs)
      throw Error("deadline_exceeded",
                  "Sampling took more than 2 seconds; sample fewer frames.",
                  {{"limit_seconds", SampleDeadlineMs / 1000},
                   {"sampled", values.size()}});
  }
  return QJsonObject{
      {"object_id", document.idForObject(target.object)},
      {"channel", params.value("channel")},
      {"unit", target.channel.unit},
      {"value_space", target.layer < 0 ? QString("effective_local_channel")
                                       : target.valueSpace},
      {"values", values}};
}

void addSceneOperations(QJsonArray& catalog) {
  QJsonObject settings = cameraSchema();
  settings.insert("frame_rate", numberSchema(1, 240));
  settings.insert("background_color", backgroundColorSchema());
  catalog.append(operation(
      "project.inspect",
      "Inspect the worker's private project and documents; with a project_id "
      "from project.list, parse that project file and report its folders.",
      {{"project_id",
        QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 64}}}},
      {}));
  catalog.append(operation(
      "scene.create",
      "Create an isolated native scene. Timeline frames start at 0. "
      "project_id (from project.list or project.create) binds the "
      "draft to that project: its scene defaults become the "
      "settings unless given explicitly, and summaries report the "
      "binding; files are still written only as worker packages.",
      merge(settings, {{"name", boundedNameSchema(128)},
                       {"project_id", QJsonObject{{"type", "string"},
                                                  {"minLength", 1},
                                                  {"maxLength", 64}}}}),
      {"name"}, true));
  catalog.append(
      operation("scene.summary",
                "Inspect native scene, levels, columns and stage objects; "
                "include_drawings false omits per-level drawing lists. Each "
                "list is paged: at most limit records (default 256) and "
                "256 KiB per call; pages names each list's next_offset, "
                "null on its last page, to pass back as columns_offset, "
                "levels_offset or objects_offset.",
                merge(documentSchema(),
                      {{"include_drawings", QJsonObject{{"type", "boolean"}}},
                       {"limit", QJsonObject{{"type", "integer"},
                                             {"minimum", 1},
                                             {"maximum", MaxSummaryLimit}}},
                       {"columns_offset", summaryOffsetSchema()},
                       {"levels_offset", summaryOffsetSchema()},
                       {"objects_offset", summaryOffsetSchema()}}),
                {"document_id"}));
  catalog.append(operation(
      "scene.settings",
      "Set explicit frame rate, pixels, physical inches and background color.",
      merge(documentSchema(), settings), {"document_id"}, true));
  catalog.append(
      operation("scene.discard",
                "Discard a detached document and invalidate its handles. The "
                "resource store entries no other open document, running job or "
                "worker holds are retired.",
                documentSchema(), {"document_id"}, true));
}

QJsonObject strictObjectSchema(const QJsonObject& properties, const QJsonArray& required) {
  return {{"type", "object"}, {"additionalProperties", false},
          {"properties", properties}, {"required", required}};
}

QJsonObject speedSchema(bool incoming) {
  return strictObjectSchema(
      {{"frame_delta", numberSchema(incoming ? -MaxFrame : 0, incoming ? 0 : MaxFrame)},
       {"value_delta", numberSchema(-1000000, 1000000)}},
      {"frame_delta", "value_delta"});
}

QJsonObject incomingSchema() {
  QJsonObject speed = speedSchema(true);
  auto properties = speed.value("properties").toObject();
  properties.insert("kind", enumSchema({"speed"}));
  speed["properties"] = properties;
  speed["required"] = QJsonArray{"kind", "frame_delta", "value_delta"};
  return {{"oneOf", QJsonArray{
      strictObjectSchema({{"kind", enumSchema({"none"})}}, {"kind"}), speed,
      strictObjectSchema({{"kind", enumSchema({"ease"})},
                          {"frames", numberSchema(0, MaxFrame)}}, {"kind", "frames"})}}};
}

// One key record for every interpolation: the fields each kind takes
// (value; outgoing for speed and ease; expression for expression and
// similar-shape keys; offset_frames for similar-shape keys; file for file
// keys) are checked by the handler, which refuses a misfit as invalid_params
// naming the field.
QJsonObject keyRecordSchema() {
  const QJsonObject outgoing{
      {"oneOf",
       QJsonArray{speedSchema(false),
                  strictObjectSchema({{"frames", numberSchema(0, MaxFrame)}},
                                     {"frames"})}}};
  const QJsonObject expression = strictObjectSchema(
      {{"text",
        QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 4096}}},
       {"unit",
        enumSchema({"inch", "cm", "mm", "degree", "percent", "factor"})},
       {"language", QJsonObject{{"const", "native"}}}},
      {"text"});
  const QJsonObject handle{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  const QJsonObject file = strictObjectSchema(
      {{"curve_data_id", handle},
       {"field", integerSchema(0, 63)},
       {"unit",
        enumSchema({"inch", "cm", "mm", "degree", "percent", "factor"})}},
      {"curve_data_id", "field", "unit"});
  return strictObjectSchema(
      {{"frame", integerSchema(0, MaxFrame)},
       {"value", numberSchema(-1000000, 1000000)},
       {"interpolation",
        enumSchema({"constant", "linear", "ease_in_out", "speed_in_out",
                    "expression", "similar_shape", "file"})},
       {"step", integerSchema(1, 1000)},
       {"incoming", incomingSchema()},
       {"outgoing", outgoing},
       {"expression", expression},
       {"offset_frames", integerSchema(-10000, 10000)},
       {"file", file}},
      {"frame", "interpolation"});
}

QJsonObject wholeCurveOperation(const QString& name, const QString& description,
                                const QJsonObject& properties,
                                const QJsonArray& required) {
  auto descriptor = operation(name, description, properties, required, true);
  auto schema     = descriptor.value("inputSchema").toObject();
  auto fields     = schema.value("properties").toObject();
  const QJsonObject handle{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  for (const auto& field : {"document_id", "operation_id", "expected_revision"})
    fields.insert(field, handle);
  schema.insert("properties", fields);
  descriptor.insert("inputSchema", schema);
  return descriptor;
}

// The target of a key write: object_id with a stage channel, or fx_id with a
// channel name animation.channels publishes for that effect. Exactly one of
// the two; the worker checks the name and unit.
QJsonObject keyTargetSchema() {
  const QJsonObject handle{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  return {
      {"object_id", handle},
      {"fx_id", handle},
      {"channel",
       QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 160}}},
      {"unit",
       QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 64}}}};
}

// refuse (the default) or bake an inexact retime at every integer row of
// start_row..end_row; the handler checks which fields each kind takes.
QJsonObject bakePolicySchema() {
  return strictObjectSchema(
      {{"kind", enumSchema({"refuse", "bake"})},
       {"start_row", integerSchema(0, MaxBakeRow)},
       {"end_row", integerSchema(0, MaxBakeRow)},
       {"new_key_interpolation", enumSchema({"linear", "constant"})}},
      {"kind"});
}

void addWholeCurveOperations(QJsonArray& catalog) {
  const QJsonObject target = keyTargetSchema();
  const auto targetSchema  = strictObjectSchema(target, {"channel", "unit"});
  catalog.append(wholeCurveOperation(
      "animation.copy_curve",
      "Copy a supported whole curve into an independently owned destination "
      "channel. Each side names one of object_id (a stage base channel) or "
      "fx_id (an effect channel from animation.channels).",
      merge(documentSchema(),
            {{"sheet_path", sheetPathSchema()},
             {"source", targetSchema},
             {"destination", targetSchema},
             {"destination_policy", QJsonObject{{"const", "replace_all"}}}}),
      {"document_id", "source", "destination", "destination_policy"}));
  const auto scale =
      strictObjectSchema({{"numerator", integerSchema(1, MaxFrame)},
                          {"denominator", integerSchema(1, MaxFrame)}},
                         {"numerator", "denominator"});
  catalog.append(wholeCurveOperation(
      "animation.retime_curve",
      "Apply exact rational timing to one whole curve, preserving its values "
      "and ownership; name object_id (a stage base channel) or fx_id (an "
      "effect channel).",
      merge(merge(documentSchema(), target),
            {{"sheet_path", sheetPathSchema()},
             {"origin_frame", integerSchema(0, MaxFrame)},
             {"shift_frames", integerSchema(-MaxFrame, MaxFrame)},
             {"scale", scale},
             {"step_policy", QJsonObject{{"const", "scale_exact"}}},
             {"bake_policy", bakePolicySchema()}}),
      {"document_id", "channel", "unit", "origin_frame", "shift_frames",
       "scale", "step_policy"}));
}

void addAnimationOperations(QJsonArray& catalog) {
  const QJsonObject scoped =
      merge(documentSchema(), {{"sheet_path", sheetPathSchema()}});
  QJsonObject object = merge(scoped, {{"object_id", textSchema()}});
  catalog.append(operation(
      "object.create", "Create a native pegbar with a stable object handle.",
      merge(scoped, {{"name", boundedNameSchema(128)},
                     {"kind", enumSchema({"pegbar"})}}),
      {"document_id", "name", "kind"}, true));
  catalog.append(operation(
      "object.parent",
      "Reparent an object and optionally set its parent handle. "
      "preserve_local keeps local keys, so stage placement may move; "
      "preserve_world rewrites the object's own channels so it stays put, "
      "exactly or by an explicit world_policy bake, and refuses with a bake "
      "proposal otherwise. report_frames returns the world changes.",
      merge(object, {{"parent_id", textSchema()},
                     {"placement_policy",
                      QJsonObject{{"type", "string"},
                                  {"enum", QJsonArray{"preserve_local",
                                                      "preserve_world"}}}},
                     {"world_policy", automationWorldPolicySchema()},
                     {"parent_handle", automationHandleInputSchema()},
                     {"report_frames", automationReportFramesSchema()}}),
      {"document_id", "object_id", "parent_id", "placement_policy"}, true));
  const QJsonObject layer{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  // A Plastic vertex of a mesh column_id (PA-8).
  const QJsonObject vertex{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 256}};
  const QJsonObject readTargets{{"object_id", textSchema()},
                                {"layer_id", layer},
                                {"fx_id", textSchema()},
                                {"column_id", textSchema()},
                                {"plastic_vertex", vertex},
                                {"sheet_path", sheetPathSchema()}};
  catalog.append(operation(
      "animation.channels",
      "Discover animation channels, units, bounds, edit admission and the "
      "target and tool for each: the stage channels of object_id (layer_id "
      "lists that offset layer's channels and weight), the numeric parameters "
      "of fx_id, or the time remap curve of a level column_id; a mesh "
      "column_id lists its Plastic channels. Name exactly "
      "one of object_id, fx_id and column_id. Effect channels are written by "
      "the key tools named in edit_via; remaps by column.remap.set.",
      merge(documentSchema(), readTargets), {"document_id"}));
  QJsonObject animation = merge(
      object,
      {{"channel", enumSchema({"x", "y", "z", "rotation", "scale_x", "scale_y",
                               "scale", "path_position", "weight"})},
       {"unit",
        enumSchema({"inch", "degree", "scalar", "native_z", "percent"})},
       {"layer_id", layer}});
  QJsonObject readable =
      merge(documentSchema(),
            merge(readTargets, {{"channel", QJsonObject{{"type", "string"},
                                                        {"minLength", 1},
                                                        {"maxLength", 128}}},
                                {"unit", QJsonObject{{"type", "string"},
                                                     {"minLength", 1},
                                                     {"maxLength", 64}}}}));
  catalog.append(operation(
      "animation.keys",
      "Read native curve keys with explicit units, for a stage channel, an "
      "offset layer curve, an effect parameter (fx_id) or a time remap curve "
      "(column_id); take channel and unit from animation.channels.",
      readable, {"document_id", "channel", "unit"}));
  catalog.append(operation(
      "animation.sample",
      "Sample effective local channel values with their base and offset-layer "
      "parts at integral or fractional frames; layer_id samples one layer "
      "curve; fx_id and column_id sample an effect parameter or a time remap "
      "curve.",
      merge(readable, {{"frames", arraySchema(numberSchema(0, MaxFrame))}}),
      {"document_id", "channel", "unit", "frames"}));
  // The key writes take object_id, fx_id (an effect channel) or a mesh
  // column_id (a Plastic channel).
  const QJsonObject keyed = merge(merge(documentSchema(), keyTargetSchema()),
                                  {{"sheet_path", sheetPathSchema()},
                                   {"column_id", textSchema()},
                                   {"plastic_vertex", vertex}});
  const QJsonArray keyRequired{"document_id", "channel", "unit"};
  QJsonArray keyFramesRequired = keyRequired;
  keyFramesRequired.append("frames");
  catalog.append(operation(
      "animation.delete_keys",
      "Delete existing keys after complete validation, from a stage channel "
      "(object_id, layer_id) or an effect channel (fx_id); other keys and "
      "the default value are unchanged.",
      merge(keyed, {{"layer_id", layer},
                    {"frames", arraySchema(integerSchema(0, MaxFrame))}}),
      keyFramesRequired, true));
  QJsonObject stage = animation;
  stage.remove("layer_id");
  stage.insert("channel", enumSchema({"x", "y", "z", "rotation", "scale_x",
                                      "scale_y", "scale"}));
  stage.insert("unit", enumSchema({"inch", "degree", "scalar", "native_z"}));
  catalog.append(operation(
      "animation.insert_breakdown",
      "Insert a key inside a segment as the editor's Set Breakdown Key: "
      "favour_percent (-100 to 200) of the way from the previous key's value "
      "to the next one's, or an explicit value. The segment keeps its "
      "interpolation and step; other keys are unchanged. Name a stage base "
      "channel (object_id) or an effect channel (fx_id).",
      merge(keyed, {{"frame", integerSchema(0, MaxFrame)},
                    {"favour_percent", numberSchema(-100, 200)},
                    {"value", numberSchema(-1000000, 1000000)}}),
      {"document_id", "channel", "unit", "frame"}, true));
  const QJsonObject keyFrames{
      {"frames", arraySchema(integerSchema(0, MaxFrame))},
      {"frame_offset", integerSchema(-MaxFrame, MaxFrame)},
      {"value_offset", numberSchema(-2000000, 2000000)}};
  catalog.append(operation(
      "animation.move_keys",
      "Shift existing keys by frame_offset frames and value_offset, as the "
      "editor's key drag: each moved key keeps its interpolation, step and "
      "handles, the key order is kept, and every other key is unchanged. A "
      "shift that lands on or crosses another key, leaves a handle outside "
      "its segment or leaves the bounds is refused. Name a stage base "
      "channel (object_id) or an effect channel (fx_id).",
      merge(keyed, keyFrames), keyFramesRequired, true));
  catalog.append(operation(
      "animation.duplicate_keys",
      "Copy existing keys verbatim to frame_offset frames later (or earlier) "
      "with value_offset added, as the editor's copy and paste. A copy may "
      "not land on an existing key, and no key's incoming control kind may "
      "change; existing keys are unchanged. Name a stage base channel "
      "(object_id) or an effect channel (fx_id).",
      merge(keyed, keyFrames),
      {"document_id", "channel", "unit", "frames", "frame_offset"}, true));
  catalog.append(operation(
      "animation.set_cycle",
      "Turn the editor's Cycle on or off for a stage base channel curve: past "
      "its last key the curve repeats its key span, adding the last-minus-"
      "first key value each repeat. Keys, default value and every sample "
      "inside the key span are unchanged; the result reports cycle.",
      merge(stage, {{"enabled", QJsonObject{{"type", "boolean"}}}}),
      {"document_id", "object_id", "channel", "unit", "enabled"}, true));
  QJsonArray withKeys = keyRequired;
  withKeys.append("keys");
  catalog.append(operation(
      "animation.set_keys",
      "Replace sparse keys with explicit steps and independent "
      "incoming/outgoing "
      "controls, on a stage channel (object_id, layer_id) or an effect channel "
      "(fx_id and a channel animation.channels lists). An effect key, and "
      "both handle points of an effect speed segment, must lie in the "
      "parameter's admitted bounds; a write to one linked effect changes and "
      "reports every member. Each record takes the fields of its "
      "interpolation: value (not for expression keys), outgoing for "
      "speed_in_out and ease_in_out, expression {text, unit} for expression "
      "keys, and value, expression {text} and offset_frames for "
      "similar_shape keys. Expression and similar-shape keys are admitted on "
      "the x, y, rotation and scale base channels of an object; $name in a "
      "text stands for the native token of the object bindings names. "
      "References to x and y, random functions and reference cycles are "
      "refused (expression.validate reports why).",
      merge(keyed, {{"layer_id", layer},
                    {"keys", arraySchema(keyRecordSchema())},
                    {"bindings", expressionBindingsSchema()}}),
      withKeys, true));
}

}  // namespace

QJsonObject animationKeySchema() { return keyRecordSchema(); }

// Names an object for $name in expression texts (expression.validate and
// animation.set_keys); the handler requires an identifier.
QJsonObject expressionBindingsSchema() {
  const QJsonObject handle{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  const QJsonObject binding{
      {"type", "object"},
      {"additionalProperties", false},
      {"properties", QJsonObject{{"name", boundedNameSchema(32, true)},
                                 {"object_id", handle}}},
      {"required", QJsonArray{"name", "object_id"}}};
  return {
      {"type", "array"}, {"minItems", 1}, {"maxItems", 32}, {"items", binding}};
}

/// Return the typed catalog for detached scene and animation operations.
QJsonArray sceneOperations() {
  QJsonArray catalog;
  addSceneOperations(catalog);
  addCameraOperations(catalog);
  addLevelOperations(catalog);
  addColumnOperations(catalog);
  addCellOperations(catalog);
  addAnimationOperations(catalog);
  addWholeCurveOperations(catalog);
  return catalog;
}

/// Execute one scene operation against its explicitly addressed document.
///
/// Args:
///   context: Worker-owned project, document registry and path authority.
///   method: Catalog operation name.
///   params: Validated JSON arguments including document-scoped handles.
///
/// Returns:
///   Native inspection data or a typed mutation result.
///
/// Throws:
///   Error: A preflight constraint or native operation fails.
QJsonValue executeScene(Context& context, const QString& method,
                        const QJsonObject& params) {
  static const SceneHandlers handlers = [] {
    SceneHandlers result = {{"project.inspect", inspectProject},
                            {"scene.create", createScene},
                            {"scene.summary", sceneSummary},
                            {"scene.settings", updateSettings},
                            {"scene.discard", discardScene},
                            {"object.create", createObject},
                            {"object.parent", parentObject},
                            {"animation.channels", inspectAnimationChannels},
                            {"animation.keys", inspectKeys},
                            {"animation.copy_curve", copyAnimationCurve},
                            {"animation.retime_curve", retimeAnimationCurve},
                            {"animation.set_keys", setKeys},
                            {"animation.delete_keys", deleteKeys},
                            {"animation.insert_breakdown", insertBreakdown},
                            {"animation.move_keys", moveKeys},
                            {"animation.set_cycle", setCycle},
                            {"animation.duplicate_keys", duplicateKeys},
                            {"animation.sample", sampleAnimation}};
    addCameraHandlers(result);
    addLevelHandlers(result);
    addColumnHandlers(result);
    addCellHandlers(result);
    return result;
  }();
  const auto handler = handlers.find(method);
  if (handler == handlers.end())
    throw Error("unknown_method", "Unknown scene operation: " + method);
  return handler->second(context, params);
}

}  // namespace GroundzeroAutomation
