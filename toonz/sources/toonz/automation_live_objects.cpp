#include "automation_live_sheet.h"

#include "automation_live_core.h"
#include "automation_live_history.h"
#include "automation_live_sheet_undo.h"
#include "automation_object.h"
#include "automation_path.h"
#include "automation_rig.h"
#include "automation_scene_shared.h"

#include "tapp.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectcmd.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"

#include <QDir>
#include <QSet>
#include <QStack>

#include <memory>
#include <string>
#include <utility>
#include <vector>

// Live stage objects (W4 gap item 10): slice S5 of the W4 live sheet
// contract. Every tool runs the detached tool's checks on the live root sheet
// (the exported plan functions of automation_object, automation_rig and
// automation_world) before any change, then either the editor's own
// TStageObjectCmd command inside one core block (shape (b) of R-U2: rename,
// parent, delete, group, handles) or the detached step with a live-owned image
// undo (shape (a): create, pivot).
//
// Core helper seam (R-X5, R-C4): the editor's TObjectHandle and
// notifyObjectIdChanged(false) reach a domain only through the core's
// withEditorContext(), followContext() and notifyObjectChanged() (core commit
// 853ccae19, not in this branch's base). GZ_LIVE_CORE_CONTEXT_HELPERS turns
// them on; it is set to 1 here and in tests/mcp_live_objects_test.cpp when
// the branch is fitted onto that core. Until then live.object.delete refuses
// before any change and the object signal is not sent; the places are
// marked "core helper".
#define GZ_LIVE_CORE_CONTEXT_HELPERS 0

namespace GroundzeroAutomation {
namespace Live {
namespace {

// D-LS-18: the stage objects a scene holds after a live edit.
constexpr int MaxLiveObjects = 128;
// The forward, undo and redo notifications of the stage object tools.
constexpr unsigned ObjectSignals = XsheetChanged | SceneDirty;
// Core helper (R-X5): live.object.delete refuses before any change until
// the core runs its route with the editor's object handle.
constexpr bool CurrentObjectFallback = GZ_LIVE_CORE_CONTEXT_HELPERS;

// Live handles in the detached checks' results and refusals.
class LiveNames final : public AutomationNames {
public:
  explicit LiveNames(SceneState& state) : m_state(state) {}
  QString object(TStageObject* object) override {
    return objectHandle(m_state, object);
  }
  QString level(TXshLevel* level) override {
    return levelHandle(m_state, level);
  }

private:
  SceneState& m_state;
};

// Center and offset of one stage object before and after (modelled on
// ResetCenterAndOffsetUndo, tstageobjectcmd.cpp). The object is found by id
// in the sheet it was edited in, as the editor's stage object undos do.
class LiveStageObjectUndo final : public SheetUndo {
public:
  LiveStageObjectUndo(ToonzScene* scene, TXsheet* sheet, TStageObject& object)
      : SheetUndo("objects", "Pivot", scene, sheet, ObjectSignals)
      , m_owner(scene)
      , m_id(object.getId()) {
    object.getCenterAndOffset(m_before.first, m_before.second);
  }
  void captureAfter() {
    if (TStageObject* object = target())
      object->getCenterAndOffset(m_after.first, m_after.second);
  }
  void undo() const override { write(m_before); }
  void redo() const override { write(m_after); }

private:
  using Pivot = std::pair<TPointD, TPointD>;
  TStageObject* target() const {
    return sheet()->getStageObjectTree()->getStageObject(m_id, false);
  }
  void write(const Pivot& pivot) const {
    if (TStageObject* object = target())
      object->setCenterAndOffset(pivot.first, pivot.second);
    notify();
#if GZ_LIVE_CORE_CONTEXT_HELPERS
    notifyObjectChanged(m_owner);
#endif
  }
  ToonzScene* m_owner;
  TStageObjectId m_id;
  Pivot m_before, m_after;
};

// What RemovePegbarNodeUndo does not keep (TStageObject::getParams): group
// stack, schematic position, open state and lock. Added to the delete block
// before the editor's command, so its undo runs after the native undo has
// recreated the object under the same id. Redo has nothing to do: the
// command's own redo removes the object. S1's id-keyed LiveGroupStackUndo
// (mcp/w4-sheet 94dd49877) does the same and replaces this class at
// integration.
class LiveRemovedObjectUndo final : public SheetUndo {
public:
  LiveRemovedObjectUndo(ToonzScene* scene, TXsheet* sheet, TStageObject& object)
      : SheetUndo("objects", "Delete pegbar", scene, sheet, 0u)
      , m_owner(scene)
      , m_id(object.getId())
      , m_ids(object.getGroupIdStack())
      , m_names(object.getGroupNameStack())
      , m_dagPosition(object.getDagNodePos())
      , m_opened(object.isOpened())
      , m_locked(object.isLocked()) {
    const int editing = object.getEditingGroupId();
    m_selector = editing < 0 ? m_ids.size() - 1 : m_ids.indexOf(editing) - 1;
  }
  void undo() const override {
    TStageObject* object =
        sheet()->getStageObjectTree()->getStageObject(m_id, false);
    if (!object) return;
    // The group stack as LiveGroupStackUndo writes it, found by id.
    object->removeFromAllGroup();
    for (int position = 0; position < m_ids.size(); ++position)
      object->setGroupId(m_ids.at(position), position);
    for (int position = 0; position < m_names.size(); ++position)
      object->setGroupName(m_names.at(position), position);
    for (int open = m_ids.size() - 1; open > m_selector; --open)
      object->editGroup();
    object->setDagNodePos(m_dagPosition);
    object->setIsOpened(m_opened);
    object->lock(m_locked);
  }
  // The person may have made the restored pegbar current since the undo;
  // the command's redo removes it again, so the editor's fallback applies.
  void redo() const override {
#if GZ_LIVE_CORE_CONTEXT_HELPERS
    ContextRemap removed;
    removed.objects[m_id] = TStageObjectId::NoneId;
    followContext(m_owner, removed);
#endif
  }

private:
  ToonzScene* m_owner;
  TStageObjectId m_id;
  QStack<int> m_ids;
  QStack<std::wstring> m_names;
  int m_selector = -1;
  TPointD m_dagPosition;
  bool m_opened = false;
  bool m_locked = false;
};

#if GZ_LIVE_CORE_CONTEXT_HELPERS
// The editor's object signal on undo and redo of a block of TStageObjectCmd
// undos, which send only xsheetChanged (R-C4); the block's last native child.
class LiveObjectSignalUndo final : public SheetUndo {
public:
  LiveObjectSignalUndo(ToonzScene* scene, TXsheet* sheet)
      : SheetUndo("objects", "Object signal", scene, sheet, 0u)
      , m_owner(scene) {}
  void undo() const override { notifyObjectChanged(m_owner); }
  void redo() const override { notifyObjectChanged(m_owner); }

private:
  ToonzScene* m_owner;
};
#endif

ToonzScene& sceneIn(SceneState& state) { return *sceneOf(state); }

// The editor's xsheet handle the TStageObjectCmd routes act through. R-O8 has
// already refused a write while the person is inside a sub-xsheet; this
// checks again, before any change, that the handle names the live root sheet.
TXsheetHandle* rootHandle(SceneState& state) {
  TXsheetHandle* handle = TApp::instance()->getCurrentXsheet();
  if (handle->getXsheet() != rootSheet(state) ||
      sceneIn(state).getXsheet() != rootSheet(state))
    throw Error("gui_busy", "The person is not on the scene's root sheet.",
                {{"reasons", QJsonArray{"sub_xsheet_open"}}});
  return handle;
}

TStageObject* objectParam(SceneState& state, const QJsonObject& params,
                          const QString& field) {
  return resolveObject(state, requiredString(params, field));
}

CommitLabel label(const QJsonObject& params, const QString& text) {
  return {"objects", params.value("operation_id").toString(), text};
}

// R-C4: what the editor's callers send after a stage object command. Core
// helper: notifyObjectChanged is TObjectHandle::notifyObjectIdChanged(false),
// which the schematic callers also send.
void notifyObjects(SceneState& state, unsigned notifications) {
  notifySheet(sceneOf(state), rootSheet(state), notifications);
#if GZ_LIVE_CORE_CONTEXT_HELPERS
  notifyObjectChanged(sceneOf(state));
#endif
}

// Core helper: the object signal of a shape (b) block's undo and redo.
void addObjectSignal(SceneState& state) {
#if GZ_LIVE_CORE_CONTEXT_HELPERS
  TUndoManager::manager()->add(
      new LiveObjectSignalUndo(sceneOf(state), rootSheet(state)));
#else
  static_cast<void>(state);
#endif
}

// R-C3, the scope half: outside the declared objects' stage records (and,
// when `groups`, every column's group stack) the snapshot is as it was.
void requireScope(SceneState& state, const QJsonObject& before,
                  const QSet<QString>& objects, bool groups = false) {
  const auto outside = [&](QJsonObject snapshot) {
    QJsonObject scene = snapshot.value("scene").toObject();
    scene.remove("dirty");
    snapshot["scene"] = scene;
    QJsonArray kept;
    for (const QJsonValue& value : snapshot.value("stage_objects").toArray())
      if (!objects.contains(value["object_id"].toString())) kept.append(value);
    snapshot["stage_objects"] = kept;
    if (!groups) return snapshot;
    QJsonArray columns;
    for (const QJsonValue& value : snapshot.value("columns").toArray()) {
      QJsonObject column = value.toObject();
      column.remove("group_stack");
      columns.append(column);
    }
    snapshot["columns"] = columns;
    return snapshot;
  };
  const QJsonObject was = outside(before);
  const QJsonObject now = outside(snapshotValue(state));
  QStringList sections;
  for (const QString& key : was.keys() + now.keys())
    if (was.value(key) != now.value(key) && !sections.contains(key))
      sections.append(key);
  if (!sections.isEmpty())
    throw Error(
        "native_error",
        "The live edit changed scene data outside its declared scope: " +
            sections.join(", ") + ".",
        {{"sections", QJsonArray::fromStringList(sections)}});
}

// The detached describeObject with live handles.
QJsonObject describeObject(SceneState& state, TStageObject* object) {
  const TStageObjectId id = object->getId();
  QString kind            = "table";
  if (id.isColumn()) kind = "column";
  if (id.isCamera()) kind = "camera";
  if (id.isPegbar()) kind = "pegbar";
  TStageObject* parent = rootSheet(state)->getStageObjectTree()->getStageObject(
      object->getParent(), false);
  return {{"object_id", objectHandle(state, object)},
          {"kind", kind},
          {"name", QString::fromStdString(object->getName())},
          {"parent_id",
           parent ? QJsonValue(objectHandle(state, parent)) : QJsonValue()},
          {"locked", object->isLocked()}};
}

// --------------------------------------------------------------- create

SheetOutcome applyCreate(SceneState& state, const QJsonObject& params) {
  ToonzScene& scene = sceneIn(state);
  requireAutomationPathObjectGrowth(scene);
  const QString name = SceneShared::nameParam(params);
  if (requiredString(params, "kind") != "pegbar")
    throw Error("unsupported_kind",
                "Only pegbar creation is currently supported.");
  TStageObjectTree* tree = rootSheet(state)->getStageObjectTree();
  if (tree->getStageObjectCount() >= SceneShared::MaxEntities)
    throw Error("resource_limit",
                "The document already contains 4096 stage objects.");
  if (tree->getStageObjectCount() + 1 > MaxLiveObjects)
    throw Error("resource_limit",
                "A live edit leaves at most 128 stage objects in the scene.");
  rootHandle(state);
  const QJsonObject before = snapshotValue(state);
  TStageObject* created    = nullptr;
  const QJsonObject history =
      commitUndo(state, label(params, "Create pegbar"), [&]() {
        created = automationCreatePegbar(scene, name);
        return std::unique_ptr<LiveUndo>(new LiveStageObjectInsertUndo(
            "objects", "Create pegbar", &scene, rootSheet(state), ObjectSignals,
            created));
      });
  requireScope(state, before, {objectHandle(state, created)});
  notifyObjects(state, ObjectSignals);
  TStageObjectP kept(created);
  return {history, [kept](SceneState& after) {
            return describeObject(after, kept.getPointer());
          }};
}

// --------------------------------------------------------------- rename

SheetOutcome applyRename(SceneState& state, const QJsonObject& params) {
  TStageObject* object = objectParam(state, params, "object_id");
  const QString name   = params.value("name").toString();
  automationRequireRenamable(sceneIn(state), *object, name);
  TStageObjectP kept(object);
  const auto describe = [kept](SceneState& after) {
    return QJsonObject{{"object_id", objectHandle(after, kept.getPointer())},
                       {"name", QString::fromStdString(kept->getName())}};
  };
  if (QString::fromStdString(object->getName()) == name)
    return {unchangedHistory(state), describe};
  TXsheetHandle* sheet     = rootHandle(state);
  const QJsonObject before = snapshotValue(state);
  const QJsonObject history =
      commitBlock(state, label(params, "Rename object"), [&]() {
        TStageObjectCmd::rename(object->getId(), name.toStdString(), sheet);
        if (QString::fromStdString(object->getName()) != name)
          throw Error("native_error", "The native object kept another name.");
        addObjectSignal(state);
      });
  requireScope(state, before, {objectHandle(state, object)});
  notifyObjects(state, ObjectSignals);
  return {history, describe};
}

// --------------------------------------------------------------- parent

// SetParentUndo, then the compensation's curve image (no notifications of
// its own: the block's SetParentUndo sends them), then verification.
void reparent(SceneState& state, TXsheetHandle* sheet,
              const AutomationParentPlan& plan, QJsonObject& world) {
  std::unique_ptr<LiveCurveUndo> curves;
  const std::vector<TDoubleParam*> rewritten = automationParentCurves(plan);
  if (!rewritten.empty()) {
    curves =
        std::make_unique<LiveCurveUndo>("objects", "Reparent compensation",
                                        sceneOf(state), rootSheet(state), 0u);
    for (TDoubleParam* curve : rewritten) curves->addCurve(curve);
  }
  TStageObjectCmd::setParent(plan.object->getId(), plan.parent->getId(),
                             plan.handle, sheet, true);
  if (curves) {
    automationCompensateParent(plan);
    curves->captureAfter();
    // A child of the core's open block, after the editor's SetParentUndo.
    TUndoManager::manager()->add(curves.release());
  }
  addObjectSignal(state);
  world = automationVerifyParent(plan);
}

SheetOutcome applyParent(SceneState& state, const QJsonObject& params) {
  TStageObject* object = objectParam(state, params, "object_id");
  TStageObject* parent = objectParam(state, params, "parent_id");
  LiveNames names(state);
  const AutomationParentPlan plan =
      automationPlanParent(sceneIn(state), names, *object, *parent, params);
  QJsonObject world;
  QJsonObject history;
  if (!plan.changed) {
    world   = automationVerifyParent(plan);
    history = unchangedHistory(state);
  } else {
    TXsheetHandle* sheet     = rootHandle(state);
    const QJsonObject before = snapshotValue(state);
    history = commitBlock(state, label(params, "Reparent object"),
                          [&]() { reparent(state, sheet, plan, world); });
    requireScope(state, before, {objectHandle(state, object)});
    notifyObjects(state, ObjectSignals);
  }
  TStageObjectP kept(object);
  return {history, [kept, plan, world](SceneState& after) {
            QJsonObject result = describeObject(after, kept.getPointer());
            result.insert("parent_handle", automationHandleRecord(plan.handle));
            if (!world.isEmpty()) result.insert("world_preservation", world);
            insertAutomationWorldChanges(
                result, plan.frames, plan.before,
                automationPlacements(*sceneOf(after), *kept, plan.frames));
            return result;
          }};
}

// --------------------------------------------------------------- delete

struct Reattached final {
  TStageObjectP child;
  std::vector<TAffine> before;
};

// Core helper (R-X5): the editor's own delete with the editor's own handles,
// so a removed current object falls back to the table and is reported as
// context_reset.
QJsonObject deleteRoute(SceneState& state, const TStageObjectId& id) {
#if GZ_LIVE_CORE_CONTEXT_HELPERS
  return withEditorContext(state, [&](const EditorContext& editor) {
    TStageObjectCmd::deleteSelection({id}, {}, {}, editor.xsheet, editor.object,
                                     editor.fx, true);
    ContextRemap remap;
    remap.objects[id] = TStageObjectId::NoneId;
    return remap;
  });
#else
  static_cast<void>(state);
  static_cast<void>(id);
  throw Error("native_error", "The live delete route needs the core helper.");
#endif
}

QJsonObject describeDelete(SceneState& state, const QString& objectId,
                           const std::vector<Reattached>& children,
                           const std::vector<int>& frames,
                           const QJsonObject& reset) {
  QJsonArray reattached;
  for (const Reattached& entry : children) {
    TStageObject* child = entry.child.getPointer();
    QJsonObject changes;
    insertAutomationWorldChanges(
        changes, frames, entry.before,
        automationPlacements(*sceneOf(state), *child, frames));
    TStageObject* parent =
        rootSheet(state)->getStageObjectTree()->getStageObject(
            child->getParent(), false);
    reattached.append(
        QJsonObject{{"object_id", objectHandle(state, child)},
                    {"parent_id", objectHandle(state, parent)},
                    {"world_changes", changes.value("world_changes")}});
  }
  return {{"object_id", objectId},
          {"reattached", reattached},
          {"context_reset", reset}};
}

SheetOutcome applyDelete(SceneState& state, const QJsonObject& params) {
  TStageObject* object = objectParam(state, params, "object_id");
  LiveNames names(state);
  automationRequireDeletable(sceneIn(state), names, *object, params);
  // Core helper (R-X5): without the editor's object handle the command could
  // leave the person's current object on the removed pegbar.
  if (!CurrentObjectFallback)
    throw Error("unsupported_target",
                "Deleting a pegbar in the open editor waits on the editor's "
                "current-object fallback; use object.delete on a detached "
                "document.",
                {{"reason", "current_object_fallback_unavailable"}});
  const std::vector<int> frames = automationReportFrames(params);
  std::vector<Reattached> children;
  for (TStageObject* child : automationChildren(*object))
    children.push_back(
        {child, automationPlacements(sceneIn(state), *child, frames)});
  const QString objectId = params.value("object_id").toString();
  rootHandle(state);
  const QJsonObject before = snapshotValue(state);
  const TStageObjectId id  = object->getId();
  QJsonObject reset;
  const QJsonObject history =
      commitBlock(state, label(params, "Delete pegbar"), [&]() {
        TUndoManager::manager()->add(new LiveRemovedObjectUndo(
            sceneOf(state), rootSheet(state), *object));
        reset = deleteRoute(state, id);
        if (rootSheet(state)->getStageObjectTree()->getStageObject(id, false))
          throw Error("native_error", "The native pegbar was not removed.");
        addObjectSignal(state);
      });
  // deleteSelection notifies the xsheet itself.
  QSet<QString> scope{objectId};
  for (const Reattached& entry : children)
    scope.insert(objectHandle(state, entry.child.getPointer()));
  requireScope(state, before, scope);
  notifyObjects(state, SceneDirty);
  return {history, [objectId, children, frames, reset](SceneState& after) {
            return describeDelete(after, objectId, children, frames, reset);
          }};
}

// ---------------------------------------------------------------- group

SheetOutcome applyGroup(SceneState& state, const QJsonObject& params) {
  const std::vector<TStageObject*> objects = automationGroupedObjects(
      params.value("object_ids").toArray(),
      [&](const QString& id) { return resolveObject(state, id); });
  const QString name = params.value("name").toString();
  requireAutomationName(name);
  LiveNames names(state);
  automationRequireWholeGroups(sceneIn(state), names, objects);
  TXsheetHandle* sheet     = rootHandle(state);
  const QJsonObject before = snapshotValue(state);
  QList<TStageObjectId> ids;
  QList<TStageObject*> members;
  QSet<QString> scope;
  for (TStageObject* object : objects) {
    ids.append(object->getId());
    members.append(object);
    scope.insert(objectHandle(state, object));
  }
  int group = 0;
  const QJsonObject history =
      commitBlock(state, label(params, "Group objects"), [&]() {
        TStageObjectCmd::group(ids, sheet);
        group = objects.front()->getGroupId();
        TStageObjectCmd::renameGroup(members, name.toStdWString(), false,
                                     sheet);
        addObjectSignal(state);
      });
  requireScope(state, before, scope, true);
  notifyObjects(state, ObjectSignals);
  return {history, [group](SceneState& after) {
            LiveNames names(after);
            return QJsonObject{{"group", automationGroupRecord(*sceneOf(after),
                                                               names, group)}};
          }};
}

// ---------------------------------------------------------------- pivot

SheetOutcome applyPivot(SceneState& state, const QJsonObject& params) {
  TStageObject* object  = objectParam(state, params, "object_id");
  ToonzScene& scene     = sceneIn(state);
  const QString scratch = QDir::tempPath();
  const AutomationPivotPlan plan =
      automationPlanPivot(scene, *object, params, scratch);
  TStageObjectP kept(object);
  const auto describe = [kept, plan](SceneState& after) {
    QJsonObject result = automationPivotResult(*sceneOf(after), *kept, plan);
    result.insert("object_id", objectHandle(after, kept.getPointer()));
    return result;
  };
  if (!plan.changed) return {unchangedHistory(state), describe};
  rootHandle(state);
  const QJsonObject before  = snapshotValue(state);
  const QJsonObject history = commitUndo(state, label(params, "Pivot"), [&]() {
    auto undo = std::make_unique<LiveStageObjectUndo>(&scene, rootSheet(state),
                                                      *object);
    automationApplyPivot(scene, *object, plan, scratch);
    undo->captureAfter();
    return std::unique_ptr<LiveUndo>(std::move(undo));
  });
  requireScope(state, before, {objectHandle(state, object)});
  notifyObjects(state, ObjectSignals);
  return {history, describe};
}

// -------------------------------------------------------------- handles

SheetOutcome applyHandles(SceneState& state, const QJsonObject& params) {
  TStageObject* object = objectParam(state, params, "object_id");
  LiveNames names(state);
  const AutomationHandlesPlan plan =
      automationPlanHandles(sceneIn(state), names, *object, params);
  TStageObjectP kept(object);
  const auto describe = [kept, plan](SceneState& after) {
    QJsonObject result = automationHandlesResult(*sceneOf(after), *kept, plan);
    result.insert("object_id", objectHandle(after, kept.getPointer()));
    return result;
  };
  if (!plan.ownChanged && !plan.parentChanged)
    return {unchangedHistory(state), describe};
  TXsheetHandle* sheet     = rootHandle(state);
  const QJsonObject before = snapshotValue(state);
  const TStageObjectId id  = object->getId();
  const QJsonObject history =
      commitBlock(state, label(params, "Set handles"), [&]() {
        if (plan.ownChanged) TStageObjectCmd::setHandle(id, plan.own, sheet);
        if (plan.parentChanged)
          TStageObjectCmd::setParentHandle({id}, plan.parent, sheet);
        addObjectSignal(state);
      });
  requireScope(state, before, {objectHandle(state, object)});
  notifyObjects(state, ObjectSignals);
  return {history, describe};
}

SheetTool objectTool(const QString& mirrors, const QString& description,
                     QStringList busy, SheetApply apply) {
  SheetTool tool;
  tool.mirrors     = mirrors;
  tool.description = description;
  tool.busyReasons = std::move(busy);
  tool.apply       = std::move(apply);
  return tool;
}

}  // namespace

QList<SheetTool> objectsTools() {
  const QStringList stage{"sub_xsheet_open", "schematic_drag"};
  return {
      objectTool("object.create",
                 "Create a pegbar in the open scene's root sheet as one undo "
                 "step, named as given, under the table; at most 128 stage "
                 "objects after the edit.",
                 stage, applyCreate),
      objectTool("object.rename",
                 "Rename a pegbar or column stage object of the open scene as "
                 "one undo step, with the editor's rename command.",
                 stage + QStringList{"cell_editor_open"}, applyRename),
      objectTool("object.parent",
                 "Reparent a stage object of the open scene as one undo step "
                 "with the editor's command. preserve_local keeps local keys; "
                 "preserve_world also rewrites the object's own channels in "
                 "the same step, exactly or by an explicit bake.",
                 stage, applyParent),
      objectTool("object.delete",
                 "Delete a pegbar of the open scene as one undo step with the "
                 "editor's command; children are refused or re-attached to "
                 "its parent with their local keys. Refused until the editor's "
                 "current-object fallback is available "
                 "(current_object_fallback_unavailable).",
                 stage, applyDelete),
      objectTool("object.group",
                 "Group stage objects of the open scene's stage schematic "
                 "under a name as one undo step; whole existing groups only.",
                 stage, applyGroup),
      objectTool("object.pivot.set",
                 "Set a pegbar's or column's stored pivot center in the open "
                 "scene as one undo step, keeping its placement at one frame "
                 "or keeping the offset.",
                 stage + QStringList{"viewer_drag"}, applyPivot),
      objectTool("object.handles.set",
                 "Set a stage object's own handle and/or parent handle in the "
                 "open scene as one undo step with the editor's commands; no "
                 "compensation.",
                 stage, applyHandles)};
}

}  // namespace Live
}  // namespace GroundzeroAutomation
