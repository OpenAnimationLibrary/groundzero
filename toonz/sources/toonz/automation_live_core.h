#pragma once

// Shared admission of the live core, used by every live domain. Each shared
// rule of the W4 live core contract is enforced in exactly one function here
// or in automation_live_history.h:
//   R-O1, R-O8  requireWritable()      instance, epoch, history, root sheet
//   R-S1, R-S2  requireDocumentFresh() document fingerprint, stale reasons
//   R-U, R-C    commitUndo()/commitBlock()/historyStep() (history header)
// SceneState stays opaque; these accessors are the core's only window on it.

#include "automation_live.h"

#include <functional>
#include <memory>

class TFx;
class TStageObject;
class TXsheet;
class TXshColumn;
class TXshLevel;
class ToonzScene;
class TSelection;

namespace GroundzeroAutomation {
namespace Live {

class OwnedEntries;

// R-O1: the request's instance and scene epoch are current and no native
// history callback or block is open. Used by reads and writes.
void requireEpoch(SceneState& state, const QJsonObject& params);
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

// R-X2, COV-05 #4: run a native route that needs a current selection with a
// private one, then restore the person's selection. Must be called inside a
// commit (no event processing). Throws native_error, after the route ran, when
// the person's selection object or value is not the one saved.
void withTemporarySelection(SceneState& state, TSelection* temporary,
                            const std::function<void()>& route);

}  // namespace Live
}  // namespace GroundzeroAutomation
