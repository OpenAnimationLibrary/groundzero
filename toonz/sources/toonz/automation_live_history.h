#pragma once

// The live core's history model (shared rules R-U and R-C of the W4 live core
// contract). Every live edit that changes the scene becomes exactly one
// top-level entry in TUndoManager::manager(), and the owned-entry table proves
// which entries this service instance added. Domains never call
// beginBlock()/endBlock() or TUndoManager::add() themselves: they call
// commitUndo() or commitBlock() after their preflight.

#include "automation.h"
#include "tundo.h"

#include <QObject>

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>

namespace GroundzeroAutomation {
namespace Live {

class SceneState;
class OwnedEntries;

// Base of every undo entry the live service adds itself (shape (a) of R-U2).
// Its destructor marks the owned record dead, so a freed pointer is never
// mistaken for a live owned entry. Undo and redo never read the service.
class LiveUndo : public TUndo {
public:
  LiveUndo(QString domain, QString label, std::shared_ptr<void> lease);
  ~LiveUndo() override;
  LiveUndo(const LiveUndo&)            = delete;
  LiveUndo& operator=(const LiveUndo&) = delete;

  const QString& domain() const { return m_domain; }
  const QString& label() const { return m_label; }
  QString getHistoryString() override;
  // Called by the core once the entry is in the history.
  void attach(std::weak_ptr<OwnedEntries> owner, QString entryId);

private:
  QString m_domain;
  QString m_label;
  std::shared_ptr<void> m_lease;
  std::weak_ptr<OwnedEntries> m_owner;
  QString m_entryId;
};

// The last child of a native block (shape (b) of R-U2): labels the entry and
// proves its ownership. Its undo and redo do nothing.
class LiveMark final : public LiveUndo {
public:
  using LiveUndo::LiveUndo;
  void undo() const override {}
  void redo() const override {}
  int getSize() const override { return static_cast<int>(sizeof(*this)); }
};

struct OwnedRecord final {
  QString entryId;
  QString operationId;
  QString domain;
  QString clientId;
  QString label;
  qint64 createdAt = 0;
  // The top-level history entry while the record is alive; never read after.
  const TUndo* pointer = nullptr;
  // in_history, undone, discarded, trimmed or reset.
  QString state;
  bool alive                    = false;
  std::uint64_t resetGeneration = 0;
};

// GUI thread only. One table per service instance (D-LC-25); entries hold it
// by weak pointer, so records end with their instance.
class OwnedEntries final : public QObject,
                           public std::enable_shared_from_this<OwnedEntries> {
public:
  static constexpr int maximumRecords = 4096;
  OwnedEntries();
  QString add(const TUndo* head, LiveUndo* owner, OwnedRecord record);
  void released(const QString& entryId);
  // Recompute in_history/undone from the native cursor.
  void observe();
  const OwnedRecord* find(const QString& entryId) const;
  const OwnedRecord* findAlive(const TUndo* pointer) const;
  // Newest first, at most `count` records.
  QJsonArray recent(int count) const;
  quint64 version() const { return m_version; }

private:
  std::deque<OwnedRecord> m_records;
  quint64 m_version = 0;
};

// What one commit is: the caller's operation, domain and a short label shown
// in the person's History panel as "Live Automation: <label>".
struct CommitLabel final {
  QString domain;
  QString operationId;
  QString label;
};

// Shape (a): `apply` performs the change and returns its one LiveUndo, which
// the core adds. Preflight belongs before the call: the core marks the
// mutation started before `apply`, so a throw from it is partially_applied
// with the `history` it left. Returns the `history` result object (R-T3).
QJsonObject commitUndo(SceneState& state, const CommitLabel& label,
                       const std::function<std::unique_ptr<LiveUndo>()>& apply);
// Inside the `apply` of commitUndo, for an undo built before the change (the
// sheet undos hold their before images, "add what it touches" first): makes
// the change as `change`. When a step of it throws, the undo's own inverse
// restores what it touched and the error goes on, so a failed edit leaves the
// scene as it was and adds no entry, not a half-applied edit nobody can undo.
// An Error gains details.restored; when it is true the edit is an ordinary
// failure (the commit's started mark is cleared, so the answer is not
// partially_applied and writes stay on), and when false the inverse itself
// threw: the partial change stays, with no entry, as the commit reports it.
// Any other exception becomes native_error. An undo built from the object the
// change creates cannot be prepared first: changeOrRestoreCreated below is for
// those.
void changeOrRestore(SceneState& state, const LiveUndo& undo,
                     const std::function<void()>& change);
// The same for an edit that creates what its undo captures (a column, a
// camera, a pegbar, a duplicate): `change` makes the change and sets `undo`
// as soon as the created object exists, before any check of the result.
// A throw after that restores the scene by the undo's inverse and reports
// details.restored as above; a throw before it leaves the partial change,
// with `restored` false, as an edit without an undo did before.
void changeOrRestoreCreated(SceneState& state,
                            const std::unique_ptr<LiveUndo>& undo,
                            const std::function<void()>& change);

// Shape (b): the core opens one native block, runs `run` (editor commands that
// add their own undos), adds a LiveMark as the block's last child only when the
// block received a native entry, and closes the block. On a failure after the
// first native change the block still closes with its marker and the error
// carries `history` (compound-edit rule).
QJsonObject commitBlock(SceneState& state, const CommitLabel& label,
                        const std::function<void()>& run);
// The no-change result: no block, no entry, nothing discarded (R-U4).
QJsonObject unchangedHistory(SceneState& state);

// {token, index, count, head_entry_id, redo_entry_id} for status and inspect.
QJsonObject historyStatus(SceneState& state);
QString historyToken(SceneState& state);

// live.history.undo / live.history.redo (R-U6).
QJsonObject historyStep(SceneState& state, const QJsonObject& params,
                        bool redo);

// Test hooks: a commit observes events dispatched while it runs (R-C2).
int eventsDuringLastCommit();

// Where the test fault of setLiveCommitFault fires (test builds only).
enum class LiveFaultStage { AfterEntry, BeforeEntry };

#ifdef BUILD_UI_PORT_TESTS
// Test hook of the GUI suite (QLT-05 #4): the next commit of `domain` (the
// CommitLabel's) fails once, as a later step of a multi-step edit would.
// AfterEntry: after its native change and its history entry exist; the commit
// throws native_error with the `history` of the entry it left, and nothing is
// rolled back. BeforeEntry: after the change that changeOrRestore runs, before
// any entry exists; the change is restored and no entry is added. Empty
// clears.
void setLiveCommitFault(const QString& domain,
                        LiveFaultStage stage = LiveFaultStage::AfterEntry);
#endif

}  // namespace Live
}  // namespace GroundzeroAutomation
