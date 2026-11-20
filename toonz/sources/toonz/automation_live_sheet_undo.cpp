#include "automation_live_sheet_undo.h"

#include "tapp.h"
#include "toonz/tfxhandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"

#include <algorithm>
#include <utility>

namespace GroundzeroAutomation {
namespace Live {

void notifySheet(ToonzScene* scene, TXsheet* sheet, unsigned notifications) {
  if (notifications & FrameCount) sheet->updateFrameCount();
  auto* app = TApp::instance();
  if (app->getCurrentScene()->getScene() != scene) return;
  if (notifications & FxChanged) app->getCurrentFx()->notifyFxChanged();
  if (notifications & XsheetChanged)
    app->getCurrentXsheet()->notifyXsheetChanged();
  if (notifications & SceneChanged)
    app->getCurrentScene()->notifySceneChanged(notifications & SceneDirty);
  else if (notifications & SceneDirty)
    app->getCurrentScene()->setDirtyFlag(true);
  if (notifications & ObjectChanged) notifyObjectChanged(scene);
}

SheetUndo::SheetUndo(const QString& domain, const QString& label,
                     ToonzScene* scene, TXsheet* sheet, unsigned notifications)
    : LiveUndo(domain, label, TSceneHandle::retainScene(scene))
    , m_scene(scene)
    , m_sheet(sheet)
    , m_notifications(notifications) {}

void SheetUndo::notify() const {
  notifySheet(m_scene, m_sheet, m_notifications);
}

// --------------------------------------------------------------- context

ContextRemap columnsInserted(int index, int count) {
  ContextRemap remap;
  for (int column = index; column < count; ++column) {
    remap.columns[column] = column + 1;
    remap.objects[TStageObjectId::ColumnId(column)] =
        TStageObjectId::ColumnId(column + 1);
  }
  return remap;
}

ContextRemap columnRemoved(int index, int count) {
  ContextRemap remap;
  remap.columns[index]                           = -1;
  remap.objects[TStageObjectId::ColumnId(index)] = TStageObjectId::NoneId;
  for (int column = index + 1; column < count; ++column) {
    remap.columns[column] = column - 1;
    remap.objects[TStageObjectId::ColumnId(column)] =
        TStageObjectId::ColumnId(column - 1);
  }
  return remap;
}

ContextRemap columnsReordered(const std::vector<TXshColumn*>& before,
                                   const std::vector<TXshColumn*>& after) {
  ContextRemap remap;
  for (int from = 0; from < int(before.size()); ++from) {
    const int to = int(std::find(after.begin(), after.end(), before[from]) -
                       after.begin());
    if (to == from || to >= int(after.size())) continue;
    remap.columns[from] = to;
    remap.objects[TStageObjectId::ColumnId(from)] =
        TStageObjectId::ColumnId(to);
  }
  return remap;
}

LiveContextUndo::LiveContextUndo(const QString& domain, ToonzScene* scene,
                                 TXsheet* sheet, ContextRemap undoRemap,
                                 ContextRemap redoRemap)
    : SheetUndo(domain, "Context", scene, sheet, 0u)
    , m_undo(std::move(undoRemap))
    , m_redo(std::move(redoRemap)) {}

void LiveContextUndo::undo() const { followContext(scene(), m_undo); }

void LiveContextUndo::redo() const { followContext(scene(), m_redo); }

// ---------------------------------------------------------------- curves

namespace {

bool sameKey(const TDoubleKeyframe& left, const TDoubleKeyframe& right) {
  return left.m_type == right.m_type && left.m_prevType == right.m_prevType &&
         left.m_frame == right.m_frame && left.m_value == right.m_value &&
         left.m_isKeyframe == right.m_isKeyframe &&
         left.m_step == right.m_step && left.m_speedIn == right.m_speedIn &&
         left.m_speedOut == right.m_speedOut &&
         left.m_linkedHandles == right.m_linkedHandles &&
         left.m_expressionText == right.m_expressionText &&
         left.m_fileParams.m_path == right.m_fileParams.m_path &&
         left.m_fileParams.m_fieldIndex == right.m_fileParams.m_fieldIndex &&
         left.m_unitName == right.m_unitName &&
         left.m_similarShapeOffset == right.m_similarShapeOffset;
}

}  // namespace

bool LiveCurveUndo::Image::operator==(const Image& other) const {
  if (defaultValue != other.defaultValue || cycle != other.cycle ||
      keys.size() != other.keys.size())
    return false;
  for (size_t index = 0; index < keys.size(); ++index)
    if (!sameKey(keys[index], other.keys[index])) return false;
  return true;
}

LiveCurveUndo::Image LiveCurveUndo::read(const TDoubleParam& curve) {
  Image image;
  for (int index = 0; index < curve.getKeyframeCount(); ++index)
    image.keys.push_back(curve.getKeyframe(index));
  image.defaultValue = curve.getDefaultValue();
  image.cycle        = curve.isCycleEnabled();
  image.exact        = new TDoubleParam(curve);
  return image;
}

void LiveCurveUndo::write(TDoubleParam& curve, const Image& image) {
  // The native whole-curve copy: every key setter gives a key the measure's
  // current unit name, so keys written one by one would not be the image's
  // (a key the person made by dragging has none).
  curve.copy(image.exact.getPointer());
}

void LiveCurveUndo::addCurve(TDoubleParam* curve) {
  for (const Entry& entry : m_curves)
    if (entry.curve.getPointer() == curve) return;
  m_curves.push_back({curve, read(*curve), {}});
}

void LiveCurveUndo::captureAfter() {
  for (Entry& entry : m_curves) entry.after = read(*entry.curve);
}

bool LiveCurveUndo::changed() const {
  for (const Entry& entry : m_curves)
    if (!(entry.before == entry.after)) return true;
  return false;
}

void LiveCurveUndo::undo() const {
  for (auto it = m_curves.rbegin(); it != m_curves.rend(); ++it)
    write(*it->curve, it->before);
  notify();
}

void LiveCurveUndo::redo() const {
  for (const Entry& entry : m_curves) write(*entry.curve, entry.after);
  notify();
}

// --------------------------------------------------------- stage objects

LiveStageObjectInsertUndo::LiveStageObjectInsertUndo(
    const QString& domain, const QString& label, ToonzScene* scene,
    TXsheet* sheet, unsigned notifications, TStageObject* created)
    : SheetUndo(domain, label, scene, sheet, notifications)
    , m_object(created)
    , m_parent(created->getParent())
    , m_parentHandle(created->getParentHandle()) {}

void LiveStageObjectInsertUndo::undo() const {
  sheet()->getStageObjectTree()->removeStageObject(m_object->getId());
  notify();
}

void LiveStageObjectInsertUndo::redo() const {
  sheet()->getStageObjectTree()->insertStageObject(m_object.getPointer());
  m_object->setParent(m_parent);
  m_object->setParentHandle(m_parentHandle);
  notify();
}

// ---------------------------------------------------------- group stacks

bool LiveGroupStackUndo::Image::operator==(const Image& other) const {
  return present == other.present && ids == other.ids && names == other.names &&
         selector == other.selector && opened == other.opened &&
         position == other.position && locked == other.locked;
}

// The open group is the editor's m_groupSelector: one below the stack top,
// or below the group getEditingGroupId() names.
LiveGroupStackUndo::Image LiveGroupStackUndo::read(
    const TStageObjectId& id) const {
  Image image;
  TStageObject* object =
      sheet()->getStageObjectTree()->getStageObject(id, false);
  if (!object) return image;
  image.present     = true;
  image.ids         = object->getGroupIdStack();
  image.names       = object->getGroupNameStack();
  const int editing = object->getEditingGroupId();
  image.selector =
      editing < 0 ? image.ids.size() - 1 : image.ids.indexOf(editing) - 1;
  image.opened   = object->isOpened();
  image.position = object->getDagNodePos();
  image.locked   = object->isLocked();
  return image;
}

void LiveGroupStackUndo::write(const TStageObjectId& id,
                               const Image& image) const {
  TStageObject* object =
      sheet()->getStageObjectTree()->getStageObject(id, false);
  if (!image.present || !object) return;
  object->removeFromAllGroup();
  for (int position = 0; position < image.ids.size(); ++position)
    object->setGroupId(image.ids.at(position), position);
  for (int position = 0; position < image.names.size(); ++position)
    object->setGroupName(image.names.at(position), position);
  for (int open = image.ids.size() - 1; open > image.selector; --open)
    object->editGroup();
  object->setIsOpened(image.opened);
  object->setDagNodePos(image.position);
  object->lock(image.locked);
}

void LiveGroupStackUndo::addObject(const TStageObjectId& id) {
  for (const Entry& entry : m_objects)
    if (entry.id == id) return;
  m_objects.push_back({id, read(id), {}});
}

void LiveGroupStackUndo::captureAfter() {
  for (Entry& entry : m_objects) entry.after = read(entry.id);
}

bool LiveGroupStackUndo::changed() const {
  for (const Entry& entry : m_objects)
    if (!(entry.before == entry.after)) return true;
  return false;
}

void LiveGroupStackUndo::undo() const {
  for (auto it = m_objects.rbegin(); it != m_objects.rend(); ++it)
    write(it->id, it->before);
  notify();
}

void LiveGroupStackUndo::redo() const {
  for (const Entry& entry : m_objects) write(entry.id, entry.after);
  notify();
}

}  // namespace Live
}  // namespace GroundzeroAutomation
