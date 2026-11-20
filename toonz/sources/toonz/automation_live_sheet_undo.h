#pragma once

// Undo classes the sheet domain slices share (W4 live sheet contract §4,
// shape (a) of R-U2). Each holds exact before and after images, so "undo
// restores exactly" is a digest comparison, and restores them with the native
// primitives of the editor undo class it is modelled on. None reads the live
// service (R-U6) or the person's current objects (R-X1); each holds the
// sheet it edited under a scene lease (R-O5, R-O8).
//
// Use: construct before the change, add what it touches, change the scene,
// call captureAfter(), and return the undo from commitUndo's apply.

#include "automation_live_history.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectid.h"

#include <QStack>

#include <map>
#include <string>
#include <vector>

class ToonzScene;
class TXsheet;
class TXshColumn;

namespace GroundzeroAutomation {
namespace Live {

// R-C4: the editor notifications one sheet edit, its undo and its redo send.
// They go out only while the edited scene is the editor's current scene.
enum SheetSignal : unsigned {
  XsheetChanged = 1u << 0,  // TXsheetHandle::notifyXsheetChanged
  SceneChanged  = 1u << 1,  // TSceneHandle::notifySceneChanged
  SceneDirty    = 1u << 2,  // TSceneHandle::setDirtyFlag(true)
  FrameCount    = 1u << 3,  // TXsheet::updateFrameCount
  FxChanged     = 1u << 4,  // TFxHandle::notifyFxChanged
};
void notifySheet(ToonzScene* scene, TXsheet* sheet, unsigned notifications);

// SEAM(w4-core 853ccae19, context helpers; records/w4-core-context-helpers.md):
// how an edit renumbers what the person's context names. This base predates
// the core's ContextRemap, withEditorContext and followContext. At merge:
// replace this struct with `using SheetContextRemap = ContextRemap;` and the
// body of followSheetContext with `followContext(scene, remap)`; see also
// runInEditorContext and sheetContextFollows (automation_live_sheet.h).
struct SheetContextRemap final {
  // Old id to new id; a removed object maps to TStageObjectId::NoneId.
  std::map<TStageObjectId, TStageObjectId> objects;
  // Old column index to new index; -1 when the column was removed.
  std::map<int, int> columns;
  // rowsDelta rows inserted (positive) or removed (negative) at rowsAt; -1
  // when no rows moved.
  int rowsAt    = -1;
  int rowsDelta = 0;
};
// Columns [index, count) move one place right, their objects with them.
SheetContextRemap columnsInserted(int index, int count);
// Column `index` of `count` is removed; later columns move one place left.
SheetContextRemap columnRemoved(int index, int count);
// A reorder: each column of `before` goes to its place in `after`.
SheetContextRemap columnsReordered(const std::vector<TXshColumn*>& before,
                                   const std::vector<TXshColumn*>& after);
// Moves the person's current object, column and frame along `remap` while
// `scene` is the editor's current scene. Does nothing at this base (SEAM).
void followSheetContext(const ToonzScene* scene,
                        const SheetContextRemap& remap);

// Base of the image undos: the scene and sheet it edited, and the notifications
// its undo and redo send.
class SheetUndo : public LiveUndo {
public:
  SheetUndo(const QString& domain, const QString& label, ToonzScene* scene,
            TXsheet* sheet, unsigned notifications);
  int getSize() const override { return static_cast<int>(sizeof(*this)); }

protected:
  void notify() const;
  TXsheet* sheet() const { return m_sheet; }
  const ToonzScene* scene() const { return m_scene; }

private:
  ToonzScene* m_scene;
  TXsheet* m_sheet;
  unsigned m_notifications;
};

// Per curve: keys, default value and cycle flag (modelled on KeyframesUndo,
// doubleparamcmd.cpp). Restores with clearKeyframes, setKeyframe,
// setDefaultValue and enableCycle.
class LiveCurveUndo final : public SheetUndo {
public:
  using SheetUndo::SheetUndo;
  void addCurve(TDoubleParam* curve);
  void captureAfter();
  // Whether any curve's image changed.
  bool changed() const;
  void undo() const override;
  void redo() const override;

private:
  struct Image final {
    std::vector<TDoubleKeyframe> keys;
    double defaultValue = 0;
    bool cycle          = false;
    bool operator==(const Image& other) const;
  };
  struct Entry final {
    TDoubleParamP curve;
    Image before, after;
  };
  static Image read(const TDoubleParam& curve);
  static void write(TDoubleParam& curve, const Image& image);
  std::vector<Entry> m_curves;
};

// A stage object the edit created (modelled on NewPegbarUndo and
// NewCameraUndo without their setObjectId, which sets the current object).
// Undo removes it from the tree; redo inserts it under its parent and hook.
class LiveStageObjectInsertUndo final : public SheetUndo {
public:
  LiveStageObjectInsertUndo(const QString& domain, const QString& label,
                            ToonzScene* scene, TXsheet* sheet,
                            unsigned notifications, TStageObject* created);
  void undo() const override;
  void redo() const override;

private:
  TStageObjectP m_object;
  TStageObjectId m_parent;
  std::string m_parentHandle;
};

// The object state the editor's stage-object undos do not keep: the group
// stack (ids, names and the open group), the schematic node's open state and
// position, and the lock (fills NF-LS-2's gap; TStageObject::getParams copies
// none of them). Keyed by TStageObjectId and looked up at undo and redo time,
// because a native delete's undo recreates the object: add it to a block
// before the delete command, so that its undo runs after the native undo has
// recreated the object. An image of an object that does not exist is not
// written.
class LiveGroupStackUndo final : public SheetUndo {
public:
  using SheetUndo::SheetUndo;
  void addObject(const TStageObjectId& id);
  void captureAfter();
  bool changed() const;
  void undo() const override;
  void redo() const override;

private:
  struct Image final {
    bool present = false;
    QStack<int> ids;
    QStack<std::wstring> names;
    int selector = -1;
    bool opened  = false;
    TPointD position;
    bool locked = false;
    bool operator==(const Image& other) const;
  };
  struct Entry final {
    TStageObjectId id;
    Image before, after;
  };
  Image read(const TStageObjectId& id) const;
  void write(const TStageObjectId& id, const Image& image) const;
  std::vector<Entry> m_objects;
};

// A block child that only follows the person's context (shape (b) of R-U2).
// Added before an editor command, its undo runs after the command's own undo
// and follows `undoRemap`; added after it, its redo runs after the command's
// own redo and follows `redoRemap`. It sends no notification.
class LiveContextUndo final : public SheetUndo {
public:
  LiveContextUndo(const QString& domain, ToonzScene* scene, TXsheet* sheet,
                  SheetContextRemap undoRemap, SheetContextRemap redoRemap);
  void undo() const override;
  void redo() const override;

private:
  SheetContextRemap m_undo, m_redo;
};

}  // namespace Live
}  // namespace GroundzeroAutomation
