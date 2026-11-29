#include "automation_live_sheet.h"

#include "automation_camera.h"
#include "automation_live_core.h"
#include "automation_live_history.h"
#include "automation_live_sheet_undo.h"
#include "automation_object.h"

#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"

#include <QSet>

#include <memory>
#include <vector>

// Live cameras: slice S6 of the W4 live sheet contract (gap item 10). Each
// tool plans with the detached camera service on the live root sheet (the
// same checks and errors as camera.*), applies it with the same native calls
// and adds one live-owned undo (shape (a) of R-U2) holding exact before and
// after images. Equality with the detached tool holds by construction; the
// three-way case compares it with the editor's commands.
//
// R-X5: live.camera.remove runs inside the core's withEditorContext with the
// camera ids the edit changed (removed camera -> NoneId, CameraN -> its packed
// id), so the person's current object follows; its undo and redo follow too.

namespace GroundzeroAutomation {
namespace Live {
namespace {

constexpr int MaxObjectsAfterEdit = 128;
constexpr unsigned CameraSignals  = XsheetChanged | SceneDirty;

// The live root sheet and live handles, as the camera service reads them.
class LiveCameras final : public CameraStage {
public:
  explicit LiveCameras(SceneState& state) : m_state(state) {}
  ToonzScene& scene() override { return *sceneOf(m_state); }
  TStageObjectTree& tree() override {
    return *rootSheet(m_state)->getStageObjectTree();
  }
  TStageObject* object(const QString& id) override {
    TStageObject* object    = resolveObject(m_state, id);
    TStageObjectTree& stage = tree();
    for (int index = 0; index < stage.getStageObjectCount(); ++index)
      if (stage.getStageObject(index) == object) return object;
    throw Error("target_deleted",
                "The object left the root sheet; inspect the current scene.");
  }
  QJsonValue handle(TStageObject* object) override {
    return object ? QJsonValue(objectHandle(m_state, object)) : QJsonValue();
  }
  void requireRemovable(TStageObject& camera) override;
  // live.inspect issues no layer handles, so a source with offset layers is
  // refused before this runs (R-S3).
  QJsonArray layerMap(TStageObject*, TStageObject*) override { return {}; }
  QJsonArray dependents(TStageObject& object) override {
    LiveNames names(m_state);
    return automationObjectDependents(*sceneOf(m_state), names, object);
  }

private:
  SceneState& m_state;
};

// Replace the detached handles a borrowed document issued in error details
// with the live handles of the same objects.
QJsonValue liveDetails(const QJsonValue& value, const Document& document,
                       CameraStage& stage) {
  if (value.isString()) {
    TStageObject* object = document.objects.value(value.toString());
    return object ? stage.handle(object) : value;
  }
  if (value.isArray()) {
    QJsonArray result;
    for (const QJsonValue& item : value.toArray())
      result.append(liveDetails(item, document, stage));
    return result;
  }
  if (!value.isObject()) return value;
  QJsonObject result = value.toObject();
  for (auto it = result.begin(); it != result.end(); ++it)
    it.value() = liveDetails(it.value(), document, stage);
  return result;
}

// automationRequireRemovable takes a detached Document. The live check runs
// it on a document that borrows the live scene for the call and never owns
// it, so the live tool refuses exactly what camera.remove refuses.
void LiveCameras::requireRemovable(TStageObject& camera) {
  Document borrowed(std::unique_ptr<ToonzScene>(sceneOf(m_state)), QString(),
                    nullptr);
  struct Release final {
    Document& document;
    ~Release() { (void)document.scene.release(); }
  } release{borrowed};
  try {
    automationRequireRemovable(borrowed, camera);
  } catch (const Error& error) {
    throw Error(error.code, error.message,
                liveDetails(error.details, borrowed, *this).toObject());
  }
}

// The name an object stores: none when it shows its id's text.
std::string rawName(TStageObject& object) {
  return object.hasSpecifiedName() ? object.getName() : std::string();
}

// setName stores no name when the name is the id's own text, but a scene
// file can hold that name explicitly; restore it with the id moved aside.
void restoreRawName(TStageObject& object, const std::string& raw) {
  const TStageObjectId id = object.getId();
  if (raw.empty() || raw != id.toString()) {
    object.setName(raw);
    return;
  }
  object.setId(TStageObjectId::TableId);
  object.setName(raw);
  object.setId(id);
}

// --------------------------------------------------------------- undos

// The full TCamera and name of one camera (camera.update); the camera
// settings popup writes these with no undo (D-LS-7).
class LiveCameraUndo final : public SheetUndo {
public:
  LiveCameraUndo(ToonzScene* scene, TXsheet* sheet, TStageObject* camera)
      : SheetUndo("camera", "Update camera", scene, sheet, CameraSignals)
      , m_camera(camera)
      , m_before{*camera->getCamera(), rawName(*camera)} {}
  void captureAfter() {
    m_after = {*m_camera->getCamera(), rawName(*m_camera)};
  }
  void undo() const override { write(m_before); }
  void redo() const override { write(m_after); }

private:
  struct Image final {
    TCamera camera;
    std::string name;
  };
  void write(const Image& image) const {
    *m_camera->getCamera() = image.camera;
    restoreRawName(*m_camera, image.name);
    notify();
  }
  TStageObjectP m_camera;
  Image m_before, m_after;
};

// Both role ids (camera.select), modelled on SetActiveCameraUndo without its
// tie of the preview role to the output role.
class LiveCameraRolesUndo final : public SheetUndo {
public:
  LiveCameraRolesUndo(ToonzScene* scene, TXsheet* sheet)
      : SheetUndo("camera", "Select camera", scene, sheet, CameraSignals)
      , m_before(read(*sheet)) {}
  void captureAfter() { m_after = read(*sheet()); }
  void undo() const override { write(m_before); }
  void redo() const override { write(m_after); }

private:
  struct Roles final {
    TStageObjectId output, preview;
  };
  static Roles read(TXsheet& sheet) {
    TStageObjectTree* tree = sheet.getStageObjectTree();
    return {tree->getCurrentCameraId(), tree->getCurrentPreviewCameraId()};
  }
  void write(const Roles& roles) const {
    TStageObjectTree* tree = sheet()->getStageObjectTree();
    tree->setCurrentCameraId(roles.output);
    tree->setCurrentPreviewCameraId(roles.preview);
    notify();
  }
  Roles m_before, m_after;
};

// camera.remove (D-LS-11): the stage as it was and as it is after, held by
// smart pointer, so the removed camera keeps its TCamera, curves, lock and
// groups. Each image lists every stage object with its id, parent, parent
// handle and stored name, and both role ids. Writing an image removes the
// objects it lacks or holds under another id, inserts the ones it has under
// their ids, then restores links, names and roles: this reverses the removal
// and compactCameraIds' renumbering exactly, and redoes them.
class LiveCameraRemoveUndo final : public SheetUndo {
public:
  LiveCameraRemoveUndo(ToonzScene* scene, TXsheet* sheet)
      : SheetUndo("camera", "Remove camera", scene, sheet, CameraSignals)
      , m_before(read(*sheet)) {}
  // Also records every id the removal changed, for the person's context.
  void captureAfter() {
    m_after = read(*sheet());
    for (const Entry& was : m_before.entries) {
      const Entry* now = find(m_after, was.object.getPointer());
      const TStageObjectId id = now ? now->id : TStageObjectId::NoneId;
      if (id == was.id) continue;
      m_remap.objects[was.id] = id;
      if (now) m_inverse.objects[id] = was.id;
    }
  }
  const ContextRemap& remap() const { return m_remap; }
  void undo() const override {
    write(m_before);
    followContext(scene(), m_inverse);
    notify();
  }
  void redo() const override {
    write(m_after);
    followContext(scene(), m_remap);
    notify();
  }
  int getSize() const override {
    return int(sizeof(*this) +
               (m_before.entries.size() + m_after.entries.size()) *
                   sizeof(Entry));
  }

private:
  struct Entry final {
    TStageObjectP object;
    TStageObjectId id;
    TStageObject* parent = nullptr;
    std::string parentHandle;
    std::string name;
  };
  struct Image final {
    std::vector<Entry> entries;
    TStageObjectId output, preview;
  };

  static Image read(TXsheet& sheet) {
    TStageObjectTree* tree = sheet.getStageObjectTree();
    Image image{
        {}, tree->getCurrentCameraId(), tree->getCurrentPreviewCameraId()};
    for (int index = 0; index < tree->getStageObjectCount(); ++index) {
      TStageObject* object = tree->getStageObject(index);
      image.entries.push_back({object, object->getId(),
                               tree->getStageObject(object->getParent(), false),
                               object->getParentHandle(), rawName(*object)});
    }
    return image;
  }

  static const Entry* find(const Image& image, TStageObject* object) {
    for (const Entry& entry : image.entries)
      if (entry.object.getPointer() == object) return &entry;
    return nullptr;
  }

  void write(const Image& image) const {
    TStageObjectTree* tree = sheet()->getStageObjectTree();
    std::vector<TStageObjectP> leaving;
    for (int index = 0; index < tree->getStageObjectCount(); ++index) {
      TStageObject* object = tree->getStageObject(index);
      const Entry* entry   = find(image, object);
      if (!entry || entry->id != object->getId()) leaving.push_back(object);
    }
    for (const TStageObjectP& object : leaving)
      tree->removeStageObject(object->getId());
    for (const Entry& entry : image.entries)
      if (!tree->getStageObject(entry.id, false)) {
        entry.object->setId(entry.id);
        tree->insertStageObject(entry.object.getPointer());
      }
    for (const Entry& entry : image.entries) {
      const TStageObjectId parent =
          entry.parent ? entry.parent->getId() : TStageObjectId::NoneId;
      if (entry.object->getParent() != parent) entry.object->setParent(parent);
      if (entry.object->getParentHandle() != entry.parentHandle)
        entry.object->setParentHandle(entry.parentHandle);
      if (rawName(*entry.object) != entry.name)
        restoreRawName(*entry.object, entry.name);
    }
    tree->setCurrentCameraId(image.output);
    tree->setCurrentPreviewCameraId(image.preview);
  }

  Image m_before, m_after;
  ContextRemap m_remap, m_inverse;
};

// -------------------------------------------------------- verification

// What one camera edit may change (R-C3, the scope half): the objects it
// creates, changes or removes, the objects whose parent link may change, and
// whether the roles or the output camera's record may change. Each tool checks
// before it notifies: the editor's views react to the notification (one makes
// a column's missing stage object), which is not the edit's change.
struct Scope final {
  QSet<QString> objects;
  QSet<QString> links;
  bool roles        = false;
  bool outputCamera = false;
};

QJsonObject outsideScope(QJsonObject snapshot, const Scope& scope) {
  QJsonObject scene = snapshot.value("scene").toObject();
  scene.remove("dirty");
  if (scope.roles || scope.outputCamera) scene.remove("camera");
  snapshot["scene"] = scene;
  if (scope.roles) snapshot.remove("camera_roles");
  // Keyed by handle: the stage list follows camera numbers, which a removal
  // packs.
  QJsonObject objects;
  for (const QJsonValue& value : snapshot.value("stage_objects").toArray()) {
    QJsonObject object = value.toObject();
    const QString id   = object.value("object_id").toString();
    if (scope.objects.contains(id)) continue;
    if (scope.links.contains(id)) {
      object.remove("parent_id");
      object.remove("parent_handle");
    }
    objects.insert(id, object);
  }
  snapshot["stage_objects"] = objects;
  return snapshot;
}

// What the core is told before the commit: the scene record and the linked
// objects in part (outsideScope() leaves out what may change), the roles and
// the edit's own objects whole.
EditScope declared(const Scope& scope) {
  EditScope result;
  result.partSections.insert("scene");
  if (scope.roles) result.sections.insert("camera_roles");
  if (!scope.objects.isEmpty()) result.members["stage_objects"] = scope.objects;
  if (!scope.links.isEmpty()) result.partMembers["stage_objects"] = scope.links;
  return result;
}

// After the commit and its notifications; `scope` may name objects the edit
// created.
void verifyScope(ScopeCheck& check, const Scope& scope) {
  for (const QString& object : scope.objects)
    check.allowMember("stage_objects", object);
  check.verify(
      [&](QJsonObject value) { return outsideScope(std::move(value), scope); });
}

// R-C3, the result half: the scene holds what the detached plan asked for.
void requirePlanned(bool holds) {
  if (!holds)
    throw Error("native_error",
                "The live camera edit left the scene other than planned.");
}

bool sameValues(TCamera& camera, const CameraValues& values) {
  return camera.getRes() == values.res &&
         camera.getSize().lx == values.size.lx &&
         camera.getSize().ly == values.size.ly;
}

void requireObjectRoom(CameraStage& stage) {
  if (stage.tree().getStageObjectCount() >= MaxObjectsAfterEdit)
    throw Error("resource_limit",
                "A live camera edit leaves at most 128 stage objects.");
}

CommitLabel label(const QJsonObject& params, const QString& text) {
  return {"camera", params.value("operation_id").toString(), text};
}

Scope objectScope(SceneState& state, TStageObject* object) {
  Scope scope;
  scope.objects.insert(objectHandle(state, object));
  return scope;
}

// ----------------------------------------------------------------- tools

SheetOutcome applyCreate(SceneState& state, const QJsonObject& params) {
  LiveCameras stage(state);
  const CameraCreatePlan plan = planCameraCreate(stage, params);
  requireObjectRoom(stage);
  ScopeCheck check(state, declared(Scope()));
  TXsheet* sheet           = rootSheet(state);
  TStageObject* created    = nullptr;
  const QJsonObject history =
      commitUndo(state, label(params, "Create camera"), [&]() {
        std::unique_ptr<LiveUndo> undo;
        changeOrRestoreCreated(state, undo, [&]() {
          created = applyCameraCreate(stage, plan);
          undo.reset(new LiveStageObjectInsertUndo("camera", "Create camera",
                                                   sceneOf(state), sheet,
                                                   CameraSignals, created));
        });
        return undo;
      });
  requirePlanned(created->getName() == plan.name.toStdString() &&
                 sameValues(*created->getCamera(), plan.values));
  const Scope scope = objectScope(state, created);
  notifySheet(sceneOf(state), sheet, CameraSignals);
  verifyScope(check, scope);
  return {history, [created](SceneState& after) {
            LiveCameras described(after);
            return QJsonObject{{"camera", cameraRecord(described, created)}};
          }};
}

SheetOutcome applyUpdate(SceneState& state, const QJsonObject& params) {
  LiveCameras stage(state);
  const CameraUpdatePlan plan = planCameraUpdate(stage, params);
  TStageObject* camera        = plan.camera;
  const auto describe         = [camera](SceneState& after) {
    LiveCameras described(after);
    QJsonObject record = cameraRecord(described, camera);
    record.insert("object_id", record.value("camera_id"));
    return record;
  };
  if (!plan.changed) return {unchangedHistory(state), describe};
  TXsheet* sheet     = rootSheet(state);
  Scope scope        = objectScope(state, camera);
  scope.outputCamera = stage.tree().getCurrentCameraId() == camera->getId();
  ScopeCheck check(state, declared(scope));
  auto undo = std::make_unique<LiveCameraUndo>(sceneOf(state), sheet, camera);
  const QJsonObject history =
      commitUndo(state, label(params, "Update camera"), [&]() {
        changeOrRestore(state, *undo, [&]() {
          applyCameraUpdate(plan);
          undo->captureAfter();
        });
        return std::unique_ptr<LiveUndo>(std::move(undo));
      });
  requirePlanned(camera->getName() == plan.name &&
                 sameValues(*camera->getCamera(), plan.values) &&
                 camera->getCamera()->getInterestRect() == plan.interest);
  notifySheet(sceneOf(state), sheet, CameraSignals);
  verifyScope(check, scope);
  return {history, describe};
}

SheetOutcome applyDuplicate(SceneState& state, const QJsonObject& params) {
  LiveCameras stage(state);
  const CameraDuplicatePlan plan = planCameraDuplicate(stage, params);
  if (plan.source->getOffsetLayerCount() > 0)
    throw Error("unsupported_target",
                "live.inspect names no offset layers; duplicate a camera with "
                "offset layers with camera.duplicate.",
                {{"reason", "offset_layers"}});
  requireObjectRoom(stage);
  ScopeCheck check(state, declared(Scope()));
  TXsheet* sheet           = rootSheet(state);
  TStageObject* copy       = nullptr;
  const QJsonObject history =
      commitUndo(state, label(params, "Duplicate camera"), [&]() {
        std::unique_ptr<LiveUndo> undo;
        changeOrRestoreCreated(state, undo, [&]() {
          copy = applyCameraDuplicate(stage, plan);
          undo.reset(new LiveStageObjectInsertUndo("camera", "Duplicate camera",
                                                   sceneOf(state), sheet,
                                                   CameraSignals, copy));
        });
        return undo;
      });
  requirePlanned(copy->getName() == plan.name.toStdString() &&
                 copy->getCamera()->getRes() ==
                     plan.source->getCamera()->getRes());
  const Scope scope = objectScope(state, copy);
  notifySheet(sceneOf(state), sheet, CameraSignals);
  verifyScope(check, scope);
  return {history, [plan, copy](SceneState& after) {
            LiveCameras described(after);
            return describeCameraDuplicate(described, plan, copy);
          }};
}

SheetOutcome applySelect(SceneState& state, const QJsonObject& params) {
  LiveCameras stage(state);
  const CameraSelectPlan plan = planCameraSelect(stage, params);
  const auto describe         = [](SceneState& after) {
    LiveCameras described(after);
    return cameraRoles(described);
  };
  if (!plan.changed) return {unchangedHistory(state), describe};
  Scope scope;
  scope.roles = true;
  ScopeCheck check(state, declared(scope));
  TXsheet* sheet = rootSheet(state);
  auto undo = std::make_unique<LiveCameraRolesUndo>(sceneOf(state), sheet);
  const QJsonObject history =
      commitUndo(state, label(params, "Select camera"), [&]() {
        changeOrRestore(state, *undo, [&]() {
          applyCameraSelect(stage, plan);
          undo->captureAfter();
        });
        return std::unique_ptr<LiveUndo>(std::move(undo));
      });
  const TStageObjectId id = plan.camera->getId();
  requirePlanned(
      (!plan.output || stage.tree().getCurrentCameraId() == id) &&
      (!plan.preview || stage.tree().getCurrentPreviewCameraId() == id));
  notifySheet(sceneOf(state), sheet, CameraSignals);
  verifyScope(check, scope);
  return {history, describe};
}

SheetOutcome applyRemove(SceneState& state, const QJsonObject& params) {
  LiveCameras stage(state);
  const CameraRemovePlan plan = planCameraRemove(stage, params);
  TXsheet* sheet              = rootSheet(state);
  Scope scope                 = objectScope(state, plan.camera);
  scope.roles                 = true;
  for (TStageObject* child : plan.children)
    scope.links.insert(objectHandle(state, child));
  ScopeCheck check(state, declared(scope));
  const int cameras = int(stageCameras(stage.tree()).size());
  auto undo = std::make_unique<LiveCameraRemoveUndo>(sceneOf(state), sheet);
  int renumbered = 0;
  QJsonObject reset;
  const QJsonObject history =
      commitUndo(state, label(params, "Remove camera"), [&]() {
        changeOrRestore(state, *undo, [&]() {
          reset = withEditorContext(state, [&](const EditorContext&) {
            renumbered = applyCameraRemove(stage, plan);
            undo->captureAfter();
            return undo->remap();
          });
        });
        return std::unique_ptr<LiveUndo>(std::move(undo));
      });
  TStageObjectTree& tree = stage.tree();
  requirePlanned(
      int(stageCameras(tree).size()) == cameras - 1 &&
      (!plan.output || tree.getCurrentCameraId() == plan.output->getId()) &&
      (!plan.preview ||
       tree.getCurrentPreviewCameraId() == plan.preview->getId()));
  notifySheet(sceneOf(state), sheet, CameraSignals);
  verifyScope(check, scope);
  return {history,
          [plan, renumbered](SceneState& after) {
            LiveCameras described(after);
            return describeCameraRemove(described, plan, renumbered);
          },
          reset};
}

SheetTool cameraTool(const QString& mirrors, const QString& description,
                     SheetApply apply) {
  SheetTool tool;
  tool.mirrors     = mirrors;
  tool.description = description;
  tool.busyReasons =
      QStringList{"sub_xsheet_open", "schematic_drag", "camera_settings_open"};
  tool.apply = std::move(apply);
  return tool;
}

}  // namespace

QList<SheetTool> cameraTools() {
  return {
      cameraTool("camera.create",
                 "Create a camera in the open scene as one undo step, with an "
                 "explicit name, resolution and size in inches; it has no "
                 "parent and no role.",
                 applyCreate),
      cameraTool("camera.update",
                 "Set a camera's resolution, size in inches, name or interest "
                 "rectangle in the open scene as one undo step, the output "
                 "camera by default. A resolution change while an interest "
                 "rectangle is set needs interest_rect (null clears it).",
                 applyUpdate),
      cameraTool("camera.select",
                 "Make a camera the output (render) camera, the preview "
                 "camera, or both, in the open scene as one undo step. The "
                 "output role changes what the person's viewer shows; Undo "
                 "restores it.",
                 applySelect),
      cameraTool("camera.duplicate",
                 "Copy a camera of the open scene with independent curves as "
                 "one undo step, keeping its parent or none. Cameras with "
                 "offset layers are refused.",
                 applyDuplicate),
      cameraTool("camera.remove",
                 "Remove a camera that is not the scene's last as one undo "
                 "step; a held role needs a replacement and stage children "
                 "need children_policy. Camera numbers stay packed; Undo "
                 "restores the camera, its numbers, children and roles.",
                 applyRemove)};
}

}  // namespace Live
}  // namespace GroundzeroAutomation
