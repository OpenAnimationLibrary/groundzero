#pragma once

// Shared admission of the live core, used by every live domain. Each shared
// rule of the W4 live core contract is enforced in exactly one function here
// or in automation_live_history.h:
//   R-O1, R-O8  requireWritable()      instance, epoch, history, root sheet
//   R-S1, R-S2  requireDocumentFresh() document fingerprint, stale reasons
//   R-U, R-C    commitUndo()/commitBlock()/historyStep() (history header)
// SceneState stays opaque; these accessors are the core's only window on it.

#include "automation_live.h"
#include "toonz/tstageobjectid.h"

#include <functional>
#include <map>
#include <memory>

class TFx;
class TStageObject;
class TXsheet;
class TXshColumn;
class TXshLevel;
class ToonzScene;
class TSelection;
class TXsheetHandle;
class TObjectHandle;
class TColumnHandle;
class TFrameHandle;
class TXshLevelHandle;
class TFxHandle;

namespace GroundzeroAutomation {
namespace Live {

class OwnedEntries;

// R-O1: the request's instance and scene epoch are current and no native
// history callback or block is open. Used by reads and writes.
void requireEpoch(SceneState& state, const QJsonObject& params);
// D-LC-11: a live.document.open question waits for the person's answer;
// every live write is gui_busy (awaiting_person) meanwhile.
bool questionPending(const SceneState& state);
// R-O1 and R-O8: requireEpoch() plus the person is on the scene's root sheet.
// Every live write and agent undo or redo calls it before anything else.
void requireWritable(SceneState& state, const QJsonObject& params);
// R-S1, R-S2: `expected_fingerprint` equals the document fingerprint of the
// current qualified snapshot, else stale_target with reason and
// current_fingerprint. Nothing changes before it passes.
void requireDocumentFresh(SceneState& state, const QJsonObject& params);
// The current document fingerprint (target {"kind": "document"}), recorded so a
// later stale refusal can name its reason.
QString documentFingerprint(SceneState& state);

std::shared_ptr<OwnedEntries> ownedEntries(SceneState& state);
QString instanceOf(const SceneState& state);
quint64 epochOf(const SceneState& state);
QString callerOf(const SceneState& state);
std::shared_ptr<void> sceneLease(const SceneState& state);
// R-F1: the folders the person granted for this service instance.
QList<LiveRoot> liveRoots(const SceneState& state);
void markMutationStarted(SceneState& state);

// The root sheet and scene the live service observes (null when no scene).
TXsheet* rootSheet(const SceneState& state);
ToonzScene* sceneOf(const SceneState& state);
// Handles of the current epoch: issue (as live.inspect does) and resolve.
// Resolving an unknown or retired handle throws target_deleted.
QString columnHandle(SceneState& state, TXshColumn* column);
QString objectHandle(SceneState& state, TStageObject* object);
QString fxHandle(SceneState& state, TFx* fx);
QString levelHandle(SceneState& state, TXshLevel* level);
TXshColumn* resolveColumn(SceneState& state, const QString& id);
TStageObject* resolveObject(SceneState& state, const QString& id);
TFx* resolveFx(SceneState& state, const QString& id);
TXshLevel* resolveLevel(SceneState& state, const QString& id);
// A digest of the qualified root snapshot with the history generation, the
// document fingerprint's content; equal before and after a change that must
// not touch the document.
QString documentDigest(SceneState& state);
// Per-section digests of that snapshot, and the sections that differ from an
// earlier read: to name what a change that must not touch the document did.
QJsonObject documentParts(SceneState& state);
QStringList documentDifferences(SceneState& state, const QJsonObject& before);
// The current qualified root snapshot (what live.inspect reports, without
// targets).
QJsonObject snapshotValue(SceneState& state);

// R-X2, COV-05 #4: run a native route that needs a current selection with a
// private one, then restore the person's selection. Must be called inside a
// commit (no event processing). Throws native_error, after the route ran, when
// the person's selection object or value is not the one saved.
void withTemporarySelection(SceneState& state, TSelection* temporary,
                            const std::function<void()>& route);

// R-X2, R-X5: the editor's own context handles, for a native route that takes
// them (TStageObjectCmd, ColumnCmd, TFxCommand, ...). A domain gets them only
// through withEditorContext(), never by reading the editor.
struct EditorContext final {
  TXsheetHandle* xsheet;
  TObjectHandle* object;
  TColumnHandle* column;
  TFrameHandle* frame;
  TXshLevelHandle* level;
  TFxHandle* fx;
};

// How a live edit renumbers or removes what the person's context names: a
// camera removed or renumbered, columns inserted, deleted or moved, rows
// inserted or removed, a level or FX replaced or deleted. A domain returns it
// from its route and its undo classes pass it (inverted) to followContext().
struct ContextRemap final {
  // Old id to new id; a removed object maps to TStageObjectId::NoneId and
  // the person's current object falls back to the table.
  std::map<TStageObjectId, TStageObjectId> objects;
  // Old column index to new index; -1 when the column was removed.
  std::map<int, int> columns;
  // rowsDelta rows inserted (positive) or removed (negative) at rowsAt; -1
  // when no rows moved. A frame at or after rowsAt moves with them.
  int rowsAt    = -1;
  int rowsDelta = 0;
  // Replaced (or removed: nullptr) levels and FX.
  std::map<TXshLevel*, TXshLevel*> levels;
  std::map<TFx*, TFx*> effects;
};

// R-X2, R-X5: run `route` with the editor's real context handles (and, when
// `temporary` is given, that selection current) and keep the person's whole
// context: frame (and frame type), column, object, level, FX and selection
// are saved, the route runs, and each is put back, followed to where its
// target is now (by pointer, and the frame by the route's ContextRemap). A
// target the route removed keeps the editor's fallback (the table for an
// object). Returns the result's `context_reset`: for each of object_id,
// column_id, level_id and fx_id that is not the person's target any more,
// {before, after, reason: "editor_fallback"} as live handles or null; empty
// when nothing changed. Must be called inside a commit (no event
// processing). Throws native_error when the frame or the selection cannot
// be restored. A route that renumbers nothing returns ContextRemap{}.
QJsonObject withEditorContext(
    SceneState& state,
    const std::function<ContextRemap(const EditorContext&)>& route,
    TSelection* temporary = nullptr);

// The same following without the live service, for a domain's LiveUndo in
// undo() and redo() (R-U6): moves the person's current object, column,
// frame, level and FX along `remap`, only while `scene` is the editor's
// current scene. Undo passes the inverse of the edit's remap.
void followContext(const ToonzScene* scene, const ContextRemap& remap);

// Whether a target is the person's current one, without the domain reading
// the editor's context (R-X1). False for a target outside the root sheet.
bool isCurrentObject(SceneState& state, const TStageObject* object);
bool isCurrentColumn(SceneState& state, const TXshColumn* column);
bool isCurrentLevel(SceneState& state, const TXshLevel* level);
bool isCurrentFx(SceneState& state, const TFx* fx);
bool isCurrentFrame(SceneState& state, int frame);

// R-C4: the editor's context change signals, for a domain's do, undo and
// redo; they take no live state, so a LiveUndo can call them after Stop.
// Each fires once, and only while `scene` is the editor's current scene.
// (The frame has no change signal of its own: setting it emits frameSwitched.)
void notifyObjectChanged(const ToonzScene* scene);   // objectChanged(false)
void notifyObjectSwitched(const ToonzScene* scene);  // objectSwitched
void notifyColumnSwitched(const ToonzScene* scene);  // columnIndexSwitched
void notifyLevelChanged(const ToonzScene* scene);    // xshLevelChanged
void notifyFxChanged(const ToonzScene* scene);       // fxChanged

}  // namespace Live
}  // namespace GroundzeroAutomation
