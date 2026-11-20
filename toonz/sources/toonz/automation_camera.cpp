#include "automation_camera.h"

#include "automation_object.h"
#include "automation_path.h"
#include "automation_rig.h"
#include "automation_scene_host.h"
#include "automation_scene_shared.h"

#include "tdoubleparam.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"

#include <QRegularExpression>

#include <algorithm>
#include <memory>
#include <vector>

namespace GroundzeroAutomation {
namespace SceneShared {

QJsonObject describeCamera(Document& document) {
  TStageObjectTree* objects = tree(document);
  TCamera* camera           = objects->getCurrentCamera();
  TStageObject* object =
      objects->getStageObject(objects->getCurrentCameraId(), false);
  return {{"object_id", document.idForObject(object)},
          {"width_px", camera->getRes().lx},
          {"height_px", camera->getRes().ly},
          {"width_in", camera->getSize().lx},
          {"height_in", camera->getSize().ly}};
}

namespace {

constexpr int MaxCameras = 64;
constexpr int MaxListed  = 64;

void requireTopSheet(const QJsonObject& params) {
  if (!params.value("sheet_path").toArray().isEmpty())
    throw Error("unsupported_target",
                "Camera tools address the top sheet; nested sheets are not "
                "editable yet.",
                {{"reason", "nested_sheet_editing"}});
}

// Reads never create a stage object; native getStageObject(id) would.
TStageObject* cameraById(TStageObjectTree& objects, const TStageObjectId& id) {
  return objects.getStageObject(id, false);
}

TStageObject* readCamera(CameraStage& stage, const QString& handle) {
  TStageObject* object = stage.object(handle);
  if (!object->getId().isCamera())
    throw Error("invalid_handle", "The handle does not name a camera.",
                {{"camera_id", handle}});
  return object;
}

// A camera is never a column, so requireEditable reduces to its own lock.
void requireUnlocked(TStageObject* camera) {
  if (camera->isLocked())
    throw Error("locked", "Unlock the target before modifying it.");
}

QJsonValue interestRecord(TCamera& camera) {
  const TRect rect = camera.getInterestRect();
  if (rect.isEmpty()) return QJsonValue();
  return QJsonObject{{"x", rect.x0},
                     {"y", rect.y0},
                     {"width", rect.getLx()},
                     {"height", rect.getLy()}};
}

int animatedChannels(TStageObject& object) {
  int animated = 0;
  for (int channel = 0; channel < TStageObject::T_ChannelCount; ++channel)
    if (object.getParam(TStageObject::Channel(channel))->getKeyframeCount())
      ++animated;
  return animated;
}

QJsonArray roles(TStageObjectTree& objects, TStageObject* object) {
  QJsonArray result;
  if (objects.getCurrentCameraId() == object->getId()) result.append("output");
  if (objects.getCurrentPreviewCameraId() == object->getId())
    result.append("preview");
  return result;
}

TStageObject* parentOf(TStageObjectTree& objects, TStageObject* object) {
  if (object->getParent() == TStageObjectId::NoneId) return nullptr;
  return objects.getStageObject(object->getParent(), false);
}

TStageObject* targetCamera(CameraStage& stage, const QJsonObject& params) {
  if (params.contains("camera_id"))
    return readCamera(stage, params.value("camera_id").toString());
  return cameraById(stage.tree(), stage.tree().getCurrentCameraId());
}

// The detached tools' stage: a document's top sheet and its handles.
class DocumentCameras final : public CameraStage {
public:
  explicit DocumentCameras(Document& document) : m_document(document) {}
  ToonzScene& scene() override { return *m_document.scene; }
  TStageObjectTree& tree() override { return *SceneShared::tree(m_document); }
  TStageObject* object(const QString& id) override {
    return m_document.object(id);
  }
  QJsonValue handle(TStageObject* object) override {
    return object ? QJsonValue(m_document.idForObject(object)) : QJsonValue();
  }
  void requireRemovable(TStageObject& camera) override {
    automationRequireRemovable(m_document, camera);
  }
  QJsonArray layerMap(TStageObject* source, TStageObject* copy) override {
    const QJsonArray from = automationLayerSummaries(m_document, *source);
    const QJsonArray to   = automationLayerSummaries(m_document, *copy);
    QJsonArray map;
    for (int index = 0; index < std::min(from.size(), to.size()); ++index)
      map.append(QJsonObject{
          {"source_layer_id", from.at(index).toObject().value("layer_id")},
          {"layer_id", to.at(index).toObject().value("layer_id")}});
    return map;
  }

private:
  Document& m_document;
};

QJsonValue inspectCamera(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  requireTopSheet(params);
  DocumentCameras stage(document);
  TStageObject* camera = targetCamera(stage, params);
  if (!camera) return describeCamera(document);
  QJsonObject record = cameraRecord(stage, camera);
  record.insert("object_id", record.value("camera_id"));
  return record;
}

// ------------------------------------------------------------------ list

void requireRevision(Document& document, const QJsonObject& params) {
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error(
        "stale_revision", "Refresh scene.summary before continuing.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
}

QJsonValue listCameras(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  requireRevision(document, params);
  requireTopSheet(params);
  DocumentCameras stage(document);
  const std::vector<TStageObject*> all = stageCameras(stage.tree());
  const int offset = integerParam(params, "offset", 0, 4096, 0);
  const int limit  = integerParam(params, "limit", 1, MaxListed, MaxListed);
  QJsonArray page;
  for (int index = offset; index < int(all.size()) && page.size() < limit;
       ++index)
    page.append(cameraRecord(stage, all[index]));
  const int next = offset + page.size();
  TStageObject* preview =
      cameraById(stage.tree(), stage.tree().getCurrentPreviewCameraId());
  QJsonObject result = cameraRoles(stage);
  result.insert("cameras", page);
  result.insert("preview_camera_status", preview ? "ok" : "dangling");
  result.insert("total", int(all.size()));
  result.insert("offset", offset);
  result.insert("limit", limit);
  result.insert("next_offset",
                next < int(all.size()) ? QJsonValue(next) : QJsonValue());
  return result;
}

// ---------------------------------------------------------------- update

QString readCameraName(CameraStage& stage, const QJsonObject& params,
                       TStageObject* self) {
  const QString name = nameParam(params);
  static const QRegularExpression reserved("^Camera[0-9]+$");
  if (reserved.match(name).hasMatch())
    throw Error("invalid_params",
                "Camera<digits> names follow camera numbers; choose another.",
                {{"reason", "reserved_name"}});
  for (TStageObject* camera : stageCameras(stage.tree()))
    if (camera != self && QString::fromStdString(camera->getName()) == name)
      throw Error("name_conflict", "Another camera has that name.",
                  {{"name", name}});
  return name;
}

CameraValues readValues(const QJsonObject& params, const TCamera& camera) {
  CameraValues values{camera.getRes(), camera.getSize()};
  values.res.lx = integerParam(params, "width_px", 1, 8192, values.res.lx);
  values.res.ly = integerParam(params, "height_px", 1, 8192, values.res.ly);
  values.size.lx =
      numberParam(params, "width_in", 0.001, 10000, values.size.lx);
  values.size.ly =
      numberParam(params, "height_in", 0.001, 10000, values.size.ly);
  if (qint64(values.res.lx) * values.res.ly > MaxPixels)
    throw Error("resource_limit",
                "Camera resolution exceeds the 16 megapixel limit.");
  return values;
}

// The interest rectangle after the edit: native setRes clears it when the
// resolution changes, so a set rectangle must then be restated or cleared.
TRect readInterest(const QJsonObject& params, TCamera& camera,
                   const TDimension& res) {
  if (!params.contains("interest_rect")) {
    const TRect current = camera.getInterestRect();
    if (!current.isEmpty() && res != camera.getRes())
      throw Error("invalid_params",
                  "The resolution change clears the interest rectangle; give "
                  "interest_rect, or null to clear it.",
                  {{"reason", "interest_rect_reset"}});
    return current;
  }
  if (params.value("interest_rect").isNull()) return TRect();
  const QJsonObject value = params.value("interest_rect").toObject();
  const int x             = value.value("x").toInt();
  const int y             = value.value("y").toInt();
  const TRect rect(x, y, x + value.value("width").toInt() - 1,
                   y + value.value("height").toInt() - 1);
  if (rect.x1 >= res.lx || rect.y1 >= res.ly)
    throw Error("invalid_params",
                "The interest rectangle must lie inside the resolution.",
                {{"reason", "interest_rect_bounds"}});
  return rect;
}

QJsonValue updateCamera(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  requireTopSheet(params);
  DocumentCameras stage(document);
  const CameraUpdatePlan plan = planCameraUpdate(stage, params);
  if (plan.changed) {
    context.markMutationStarted();
    applyCameraUpdate(plan);
  }
  return inspectCamera(context, params);
}

// --------------------------------------------------------- create and copy

void requireCameraRoom(CameraStage& stage) {
  if (int(stageCameras(stage.tree()).size()) >= MaxCameras)
    throw Error("resource_limit", "A sheet holds at most 64 cameras.");
  requireAutomationPathObjectGrowth(stage.scene());
}

TStageObject* newCamera(TStageObjectTree& objects) {
  int index = 0;
  while (cameraById(objects, TStageObjectId::CameraId(index))) ++index;
  return objects.getStageObject(TStageObjectId::CameraId(index), true);
}

QJsonValue createCamera(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  requireTopSheet(params);
  DocumentCameras stage(document);
  const CameraCreatePlan plan = planCameraCreate(stage, params);
  context.markMutationStarted();
  TStageObject* object = applyCameraCreate(stage, plan);
  return QJsonObject{{"camera", cameraRecord(stage, object)}};
}

// The rigging profile's bound of 1024 offset layers per scene.
void requireLayerRoom(TStageObjectTree& objects, TStageObject& source) {
  int layers = source.getOffsetLayerCount();
  for (int index = 0; index < objects.getStageObjectCount(); ++index)
    layers += objects.getStageObject(index)->getOffsetLayerCount();
  if (layers > 1024)
    throw Error("resource_limit", "A scene holds at most 1024 offset layers.",
                {{"reason", "offset_layers"}});
}

QJsonValue duplicateCamera(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  requireTopSheet(params);
  DocumentCameras stage(document);
  const CameraDuplicatePlan plan = planCameraDuplicate(stage, params);
  context.markMutationStarted();
  TStageObject* copy = applyCameraDuplicate(stage, plan);
  return describeCameraDuplicate(stage, plan, copy);
}

// ---------------------------------------------------------------- select

QJsonValue selectCamera(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  requireTopSheet(params);
  DocumentCameras stage(document);
  const CameraSelectPlan plan = planCameraSelect(stage, params);
  if (plan.changed) {
    context.markMutationStarted();
    applyCameraSelect(stage, plan);
  }
  return cameraRoles(stage);
}

// ---------------------------------------------------------------- remove

template <typename Handles, typename Value>
void forgetHandles(Handles& handles, const Value& value) {
  for (auto entry = handles.begin(); entry != handles.end();) {
    if (entry.value() == value)
      entry = handles.erase(entry);
    else
      ++entry;
  }
}

void forgetCamera(Document& document, TStageObject* camera) {
  for (int index = 0; index < camera->getOffsetLayerCount(); ++index)
    forgetHandles(document.offsetLayers,
                  camera->getOffsetLayer(index).m_weight);
  forgetHandles(document.objects, camera);
}

std::vector<TStageObject*> childrenOf(TStageObjectTree& objects,
                                      TStageObject* object) {
  std::vector<TStageObject*> children;
  for (int index = 0; index < objects.getStageObjectCount(); ++index) {
    TStageObject* other = objects.getStageObject(index);
    if (other != object && other->getParent() == object->getId())
      children.push_back(other);
  }
  return children;
}

TStageObject* readReplacement(CameraStage& stage, const QJsonObject& value,
                              const QString& role, bool held,
                              TStageObject* removed) {
  if (!value.contains(role)) {
    if (held)
      throw Error(
          "in_use",
          "The camera holds the " + role + " role; name its replacement.",
          {{"reason", "role"}, {"roles", QJsonArray{role}}});
    return nullptr;
  }
  if (!held)
    throw Error("invalid_params",
                "The camera does not hold the " + role + " role.",
                {{"reason", "replacement"}});
  TStageObject* camera = readCamera(stage, value.value(role).toString());
  if (camera == removed)
    throw Error("invalid_params", "A camera cannot replace itself.",
                {{"reason", "replacement"}});
  return camera;
}

void requireChildren(CameraStage& stage, TStageObject* camera,
                     const QString& policy) {
  const std::vector<TStageObject*> children = childrenOf(stage.tree(), camera);
  QJsonArray listed;
  for (TStageObject* child : children)
    if (listed.size() < MaxListed) listed.append(stage.handle(child));
  if (!children.empty() && policy != "reattach_to_parent")
    throw Error("has_dependents",
                "The camera has stage children; give children_policy "
                "reattach_to_parent or reparent them first.",
                {{"reason", "children"},
                 {"children", listed},
                 {"count", int(children.size())}});
  // A child hung on a hook keeps that handle only under a parent that has
  // it; the table, which children of a parentless camera join, has none.
  for (TStageObject* child : children)
    if (child->getParentHandle() != "B" &&
        camera->getParent() == TStageObjectId::NoneId)
      throw Error(
          "has_dependents", "A child uses a handle the table does not have.",
          {{"reason", "hook_handle"}, {"object_id", stage.handle(child)}});
}

int unnamedAbove(const std::vector<TStageObject*>& all, TStageObject* removed) {
  int count = 0;
  for (TStageObject* camera : all)
    if (camera->getId().getIndex() > removed->getId().getIndex() &&
        camera->getName() == camera->getId().toString())
      ++count;
  return count;
}

QJsonValue removeCamera(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  requireTopSheet(params);
  DocumentCameras stage(document);
  const CameraRemovePlan plan = planCameraRemove(stage, params);
  context.markMutationStarted();
  forgetCamera(document, plan.camera);
  const int renumbered = applyCameraRemove(stage, plan);
  return describeCameraRemove(stage, plan, renumbered);
}

QJsonObject interestSchema() {
  return {
      {"oneOf",
       QJsonArray{
           QJsonObject{
               {"type", "object"},
               {"additionalProperties", false},
               {"properties", QJsonObject{{"x", integerSchema(0, 8191)},
                                          {"y", integerSchema(0, 8191)},
                                          {"width", integerSchema(1, 8192)},
                                          {"height", integerSchema(1, 8192)}}},
               {"required", QJsonArray{"x", "y", "width", "height"}}},
           QJsonObject{{"type", "null"}}}}};
}

void addCameraLifecycle(QJsonArray& catalog, const QJsonObject& sheet,
                        const QJsonObject& camera) {
  catalog.append(operation(
      "camera.create",
      "Create a camera with an explicit name, resolution and size in inches; "
      "it has no parent and no role.",
      merge(merge(sheet, cameraSchema()), {{"name", boundedNameSchema(128)}}),
      {"document_id", "name", "width_px", "height_px", "width_in", "height_in"},
      true));
  catalog.append(operation(
      "camera.duplicate",
      "Copy a camera with independent curves and offset layers, keeping its "
      "parent or none.",
      merge(camera, {{"name", boundedNameSchema(128)},
                     {"parent_policy", enumSchema({"same_parent", "none"})}}),
      {"document_id", "camera_id", "name", "parent_policy"}, true));
  catalog.append(operation(
      "camera.select",
      "Make a camera the output (render) camera, the preview camera, or both.",
      merge(camera,
            {{"roles", QJsonObject{{"type", "array"},
                                   {"items", enumSchema({"output", "preview"})},
                                   {"minItems", 1},
                                   {"maxItems", 2}}}}),
      {"document_id", "camera_id", "roles"}, true));
  const QJsonObject replacement{
      {"type", "object"},
      {"additionalProperties", false},
      {"properties",
       QJsonObject{{"output", textSchema()}, {"preview", textSchema()}}}};
  catalog.append(operation(
      "camera.remove",
      "Remove a camera that is not the sheet's last; a held role needs a "
      "replacement and stage children need children_policy. Camera numbers "
      "stay packed and the other cameras keep their handles.",
      merge(camera,
            {{"replacement", replacement},
             {"children_policy", enumSchema({"refuse", "reattach_to_parent"})},
             {"report_frames", automationReportFramesSchema()}}),
      {"document_id", "camera_id", "children_policy"}, true));
}

}  // namespace

void addCameraOperations(QJsonArray& catalog) {
  const QJsonObject sheet =
      merge(documentSchema(), {{"sheet_path", sheetPathSchema()}});
  const QJsonObject camera = merge(sheet, {{"camera_id", textSchema()}});
  catalog.append(operation(
      "camera.inspect",
      "Inspect a camera, the output camera by default: size, resolution, "
      "DPI, interest rectangle, parent and roles.",
      camera, {"document_id"}));
  catalog.append(operation(
      "camera.update",
      "Set a camera's resolution, size in inches, name or interest "
      "rectangle, the output camera by default. A resolution change while an "
      "interest rectangle is set needs interest_rect (null clears it).",
      merge(merge(camera, cameraSchema()),
            {{"name", boundedNameSchema(128)},
             {"interest_rect", interestSchema()}}),
      {"document_id"}, true));
}

// The sheet toolset's camera tools; inspect and update stay in core.
void addCameraSheetOperations(QJsonArray& catalog) {
  const QJsonObject sheet =
      merge(documentSchema(), {{"sheet_path", sheetPathSchema()}});
  const QJsonObject camera = merge(sheet, {{"camera_id", textSchema()}});
  catalog.append(operation(
      "camera.list",
      "Page through the sheet's cameras in native order with their roles; "
      "next_offset is null on the last page.",
      merge(sheet, {{"expected_revision", textSchema()},
                    {"offset", integerSchema(0, 4096)},
                    {"limit", integerSchema(1, MaxListed)}}),
      {"document_id", "expected_revision"}));
  addCameraLifecycle(catalog, sheet, camera);
}

void addCameraHandlers(SceneHandlers& handlers) {
  handlers.insert(
      {{"camera.inspect", inspectCamera}, {"camera.update", updateCamera}});
}

void addCameraSheetHandlers(SceneHandlers& handlers) {
  handlers.insert({{"camera.list", listCameras},
                   {"camera.create", createCamera},
                   {"camera.duplicate", duplicateCamera},
                   {"camera.select", selectCamera},
                   {"camera.remove", removeCamera}});
}

}  // namespace SceneShared
using namespace SceneShared;

std::vector<TStageObject*> stageCameras(TStageObjectTree& objects) {
  std::vector<TStageObject*> result;
  for (int index = 0; index < objects.getStageObjectCount(); ++index)
    if (objects.getStageObject(index)->getId().isCamera())
      result.push_back(objects.getStageObject(index));
  std::sort(result.begin(), result.end(),
            [](TStageObject* left, TStageObject* right) {
              return left->getId().getIndex() < right->getId().getIndex();
            });
  return result;
}

QJsonObject cameraRecord(CameraStage& stage, TStageObject* object) {
  TCamera& camera   = *object->getCamera();
  const TPointD dpi = camera.getDpi();
  return {{"camera_id", stage.handle(object)},
          {"name", QString::fromStdString(object->getName())},
          {"width_px", camera.getRes().lx},
          {"height_px", camera.getRes().ly},
          {"width_in", camera.getSize().lx},
          {"height_in", camera.getSize().ly},
          {"dpi_x", dpi.x},
          {"dpi_y", dpi.y},
          {"square_pixels", camera.isPixelSquared()},
          {"x_prevalence", camera.isXPrevalence()},
          {"interest_rect", interestRecord(camera)},
          {"parent_id", stage.handle(parentOf(stage.tree(), object))},
          {"roles", roles(stage.tree(), object)},
          {"animated_channels", animatedChannels(*object)},
          {"follows_path", object->isPathEnabled()},
          {"offset_layers", object->getOffsetLayerCount()}};
}

QJsonObject cameraRoles(CameraStage& stage) {
  TStageObjectTree& objects = stage.tree();
  return {
      {"output_camera_id",
       stage.handle(cameraById(objects, objects.getCurrentCameraId()))},
      {"preview_camera_id",
       stage.handle(cameraById(objects, objects.getCurrentPreviewCameraId()))}};
}

CameraCreatePlan planCameraCreate(CameraStage& stage,
                                  const QJsonObject& params) {
  CameraCreatePlan plan;
  plan.name = readCameraName(stage, params, nullptr);
  requireCameraRoom(stage);
  plan.values = readValues(params, TCamera());
  return plan;
}

TStageObject* applyCameraCreate(CameraStage& stage,
                                const CameraCreatePlan& plan) {
  TStageObject* object = newCamera(stage.tree());
  object->getCamera()->setSize(plan.values.size);
  object->getCamera()->setRes(plan.values.res);
  object->setName(plan.name.toStdString());
  return object;
}

CameraUpdatePlan planCameraUpdate(CameraStage& stage,
                                  const QJsonObject& params) {
  CameraUpdatePlan plan;
  plan.camera     = targetCamera(stage, params);
  TCamera& camera = *plan.camera->getCamera();
  plan.values     = readValues(params, camera);
  plan.interest   = readInterest(params, camera, plan.values.res);
  plan.name    = params.contains("name")
                     ? readCameraName(stage, params, plan.camera).toStdString()
                     : plan.camera->getName();
  plan.changed = !(plan.values.res == camera.getRes() &&
                   plan.values.size.lx == camera.getSize().lx &&
                   plan.values.size.ly == camera.getSize().ly &&
                   plan.interest == camera.getInterestRect() &&
                   plan.name == plan.camera->getName());
  if (plan.changed) requireUnlocked(plan.camera);
  return plan;
}

void applyCameraUpdate(const CameraUpdatePlan& plan) {
  TCamera& camera = *plan.camera->getCamera();
  camera.setSize(plan.values.size);
  camera.setRes(plan.values.res);
  camera.setInterestRect(plan.interest);
  plan.camera->setName(plan.name);
}

CameraDuplicatePlan planCameraDuplicate(CameraStage& stage,
                                        const QJsonObject& params) {
  CameraDuplicatePlan plan;
  plan.source = readCamera(stage, requiredString(params, "camera_id"));
  if (plan.source->isPathEnabled())
    throw Error("unsupported_target",
                "Cameras that follow a motion path are not duplicated here.",
                {{"reason", "follows_path"}});
  plan.name = readCameraName(stage, params, nullptr);
  requireCameraRoom(stage);
  requireLayerRoom(stage.tree(), *plan.source);
  plan.keepParent = params.value("parent_policy").toString() == "same_parent";
  return plan;
}

TStageObject* applyCameraDuplicate(CameraStage& stage,
                                   const CameraDuplicatePlan& plan) {
  TStageObject* source = plan.source;
  TStageObject* copy   = newCamera(stage.tree());
  std::unique_ptr<TStageObjectParams> state(source->getParams());
  // assignParams deep-copies curves, cycle flags included, and offset layers.
  copy->assignParams(state.get());
  *copy->getCamera() = *source->getCamera();
  copy->setName(plan.name.toStdString());
  copy->setParent(plan.keepParent ? source->getParent()
                                  : TStageObjectId::NoneId);
  copy->setParentHandle(plan.keepParent ? source->getParentHandle() : "B");
  return copy;
}

QJsonObject describeCameraDuplicate(CameraStage& stage,
                                    const CameraDuplicatePlan& plan,
                                    TStageObject* copy) {
  return {{"camera", cameraRecord(stage, copy)},
          {"source_camera_id", stage.handle(plan.source)},
          {"layer_map", stage.layerMap(plan.source, copy)},
          {"independent_curves", true}};
}

CameraSelectPlan planCameraSelect(CameraStage& stage,
                                  const QJsonObject& params) {
  CameraSelectPlan plan;
  plan.camera = readCamera(stage, requiredString(params, "camera_id"));
  const QJsonArray wanted = params.value("roles").toArray();
  plan.output             = wanted.contains("output");
  plan.preview            = wanted.contains("preview");
  if (wanted.size() != int(plan.output) + int(plan.preview))
    throw Error("invalid_params", "Name each role once.",
                {{"reason", "roles"}});
  const TStageObjectId id   = plan.camera->getId();
  TStageObjectTree& objects = stage.tree();
  plan.changed =
      !((!plan.output || objects.getCurrentCameraId() == id) &&
        (!plan.preview || objects.getCurrentPreviewCameraId() == id));
  return plan;
}

void applyCameraSelect(CameraStage& stage, const CameraSelectPlan& plan) {
  const TStageObjectId id = plan.camera->getId();
  if (plan.output) stage.tree().setCurrentCameraId(id);
  if (plan.preview) stage.tree().setCurrentPreviewCameraId(id);
}

CameraRemovePlan planCameraRemove(CameraStage& stage,
                                  const QJsonObject& params) {
  CameraRemovePlan plan;
  plan.cameraId = requiredString(params, "camera_id");
  plan.camera   = readCamera(stage, plan.cameraId);
  requireUnlocked(plan.camera);
  const std::vector<TStageObject*> all = stageCameras(stage.tree());
  if (all.size() <= 1)
    throw Error("in_use", "A sheet keeps at least one camera.",
                {{"reason", "last_camera"}});
  const QJsonObject replacement = params.value("replacement").toObject();
  const TStageObjectId id       = plan.camera->getId();
  TStageObjectTree& objects     = stage.tree();
  plan.output =
      readReplacement(stage, replacement, "output",
                      objects.getCurrentCameraId() == id, plan.camera);
  plan.preview =
      readReplacement(stage, replacement, "preview",
                      objects.getCurrentPreviewCameraId() == id, plan.camera);
  requireChildren(stage, plan.camera,
                  params.value("children_policy").toString());
  stage.requireRemovable(*plan.camera);
  plan.frames   = automationReportFrames(params);
  plan.children = childrenOf(objects, plan.camera);
  for (TStageObject* child : plan.children)
    plan.before.push_back(
        automationPlacements(stage.scene(), *child, plan.frames));
  plan.materialized = unnamedAbove(all, plan.camera);
  return plan;
}

int applyCameraRemove(CameraStage& stage, const CameraRemovePlan& plan) {
  TStageObjectTree& objects = stage.tree();
  objects.removeStageObject(plan.camera->getId());
  const int renumbered = objects.compactCameraIds();
  if (plan.output) objects.setCurrentCameraId(plan.output->getId());
  if (plan.preview) objects.setCurrentPreviewCameraId(plan.preview->getId());
  // Children of a parentless camera go to the table, as the editor's unlink
  // does.
  for (TStageObject* child : plan.children)
    if (child->getParent() == TStageObjectId::NoneId) {
      child->setParent(TStageObjectId::TableId);
      child->setParentHandle("B");
    }
  return renumbered;
}

QJsonObject describeCameraRemove(CameraStage& stage,
                                 const CameraRemovePlan& plan, int renumbered) {
  QJsonArray reattached;
  for (size_t index = 0; index < plan.children.size(); ++index) {
    TStageObject* child = plan.children[index];
    QJsonObject row{
        {"object_id", stage.handle(child)},
        {"new_parent_id", stage.handle(parentOf(stage.tree(), child))}};
    insertAutomationWorldChanges(
        row, plan.frames, plan.before[index],
        automationPlacements(stage.scene(), *child, plan.frames));
    reattached.append(row);
  }
  QJsonObject result = cameraRoles(stage);
  result.insert("removed_camera_id", plan.cameraId);
  result.insert("children_reattached", reattached);
  result.insert("cameras_renumbered", renumbered);
  result.insert("names_materialized", plan.materialized);
  return result;
}

}  // namespace GroundzeroAutomation
