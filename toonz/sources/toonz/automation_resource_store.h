#pragma once

// Retirement of the content-addressed resource store (BUGS W7CL-66).
//
// An entry of <workspace>/.groundzero-resources lives while something holds
// it: an open document of a live worker of the workspace (each worker lists
// them in <store>/.holds/<worker instance>), or a render job folder whose
// snapshot manifest lists it with location "store". A sweep, under an
// exclusive OS lock on <store>/.lock, renames every entry nothing holds to
// .retired-<entry>-<uuid>, releases the lock and then removes those folders.
// The rename is the plan; a crash after it leaves a folder the next sweep
// removes, and never a half-removed entry under its own name.

#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>

namespace GroundzeroAutomation {

constexpr const char* StoreLockName  = ".lock";
constexpr const char* StoreHoldsName = ".holds";
// How long a worker waits for the store lock before it gives up; the lock is
// held only to publish a pin or to plan a sweep.
constexpr int StoreLockWaitMs = 5000;

// <sha256> or <sha256>.<ext>: a name a store entry can have.
bool isStoreEntryName(const QString& name);
// .retired-<entry>-<uuid>: an entry renamed away by a sweep.
bool isRetiredName(const QString& name);
// The name a sweep gives a retired entry.
QString retiredName(const QString& entry);
// .staging-<runtime uuid>-<uuid>: the staging folder of the worker whose
// runtime folder is `runtime` ("runtime_<uuid>"); without one, an unowned name
// no sweep removes.
QString storeStagingName(const QString& runtime);
// Whether `name` is a staging folder name; *runtime then names its owner.
bool isStoreStagingName(const QString& name, QString* runtime = nullptr);

// Whether the worker that owns the runtime folder `runtime` of `workspace`
// is alive: its folder exists and carries a claim some process holds. A name
// that is no runtime folder, or a folder that cannot be examined, counts as
// alive: when liveness cannot be decided the worker is assumed to hold.
bool storeWorkerAlive(const QString& workspace, const QString& runtime);

// An exclusive OS lock (flock) on <store>/.lock, as the journal and the media
// cache take theirs: the system drops it when its holder dies. The lock waits
// up to `waitMs`; held() says whether it was taken.
class StoreLock final {
public:
  explicit StoreLock(const QString& store, int waitMs = StoreLockWaitMs);
  ~StoreLock();
  StoreLock(const StoreLock&)            = delete;
  StoreLock& operator=(const StoreLock&) = delete;

  bool held() const { return m_descriptor >= 0; }

private:
  int m_descriptor = -1;
};

// What one worker keeps in <store>/.holds/<instance>: the entries of its open
// documents and of the admissions in flight, and the runtime folder whose
// claim says whether the worker is alive.
struct WorkerHolds final {
  QString instance;
  QString runtime;
  QSet<QString> entries;
};

// Writes the worker's holds file (replacing it in one rename), or removes it
// when `holds` lists nothing. The caller holds the store lock.
bool writeWorkerHolds(const QString& store, const WorkerHolds& holds);

struct StoreSweep final {
  QString workspace;
  QString store;
  // What this worker holds, written to its holds file under the lock.
  WorkerHolds self;
  // How long the sweep waits for the store lock.
  int lockWaitMs = StoreLockWaitMs;
  // Called after the lock is released and before anything is removed, when the
  // sweep renamed at least one entry; true stops the sweep there (the test
  // fault point resources:retire).
  std::function<bool()> beforeRemoval;
};

struct StoreSweepResult final {
  // The entry names renamed away, now to be removed.
  QStringList retired;
  // Whether the worker's holds file was rewritten from StoreSweep::self.
  bool wroteHolds = false;
  // Why the plan was abandoned (nothing, or what was renamed so far, is
  // removed): store_busy, holds_unwritable, holds_unreadable,
  // manifest_unreadable, store_unreadable, too_many_entries, rename_failed or
  // path_denied. Empty when the sweep ran.
  QString incomplete;
};

// Retires every entry of the store that no live worker's holds file and no
// render job manifest lists, removes what earlier sweeps left retired and the
// staging folders of dead workers. Never throws.
StoreSweepResult sweepResourceStore(const StoreSweep& sweep);

}  // namespace GroundzeroAutomation
