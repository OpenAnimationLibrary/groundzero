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

#include <cstdint>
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

// An exclusive OS lock (flock; on Windows LockFileEx on the first byte) on
// <store>/.lock, as the journal and the media cache take theirs: the system
// drops it when its holder dies. The lock file is opened without following a
// link. The lock waits up to `waitMs`; held() says whether it was taken.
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
  // The unheld entries that kept their names because they could not be
  // renamed, each as "<entry> (error <system error>)"; the next sweep tries
  // them again.
  QStringList kept;
  // Why the sweep is incomplete: store_busy, holds_unwritable,
  // holds_unreadable, manifest_unreadable, store_unreadable or
  // too_many_entries abandon the plan (nothing, or what was renamed so far, is
  // removed); rename_failed says entries were kept (`kept`) while the others
  // were retired; path_denied says a removal met a redirected folder. Empty
  // when the sweep ran whole.
  QString incomplete;
};

// Retires every entry of the store that no live worker's holds file and no
// render job manifest lists, removes what earlier sweeps left retired and the
// staging folders of dead workers. Never throws.
//
// On Windows a folder cannot be renamed while any file beneath it is open, by
// any program and whatever it shares: a folder entry (an EXR sequence, a
// particle cache) that something reads keeps its name after a short wait
// (rename_failed, listed in `kept`), every other unheld entry is retired, and
// the next sweep tries the kept one again.
StoreSweepResult sweepResourceStore(const StoreSweep& sweep);

#ifdef _WIN32
// The Windows file primitives of the store and of resource.import. An entry is
// opened through a handle that never follows a reparse point at its name (a
// symbolic link, a junction, a mount point), and is then known by that handle.
// A folder held open without delete sharing is pinned, and with it every
// folder above it: Windows renames no folder while anything beneath it is
// open, so a path below a pinned folder reaches what it reached when the folder
// was proven. Paths are spelled with forward slashes, as in the rest of the
// worker.
namespace StoreFiles {

// An owned Win32 handle. HANDLE is spelled void* so that this header needs no
// windows.h; INVALID_HANDLE_VALUE is the invalid value.
class Handle final {
public:
  Handle() = default;
  explicit Handle(void* handle) : m_handle(handle) {}
  Handle(Handle&& other) noexcept : m_handle(other.take()) {}
  Handle& operator=(Handle&& other) noexcept {
    if (this != &other) {
      release();
      m_handle = other.take();
    }
    return *this;
  }
  Handle(const Handle&)            = delete;
  Handle& operator=(const Handle&) = delete;
  ~Handle() { release(); }

  static void* invalid() {
    return reinterpret_cast<void*>(static_cast<std::intptr_t>(-1));
  }
  void* get() const { return m_handle; }
  bool valid() const { return m_handle != invalid() && m_handle != nullptr; }
  void* take() {
    void* const handle = m_handle;
    m_handle           = invalid();
    return handle;
  }
  // Closes the handle, if it is open.
  void release();

private:
  void* m_handle = invalid();
};

// What an entry is, read through a handle: volume serial number and file
// index (named device and inode, as FileIdentity names them elsewhere), link
// count, size, last write time in 100 ns units, and kind. A reparse point is
// neither regular nor a directory.
struct Identity final {
  qint64 device   = 0;
  qint64 inode    = 0;
  qint64 links    = 0;
  qint64 size     = 0;
  qint64 modified = 0;
  bool regular    = false;
  bool directory  = false;
};

enum class Want { File, Folder };
// What openEntry found at the name: Missing (no such name, or a folder of the
// path is missing), Denied (no access, or another program holds it without
// sharing), Link (a reparse point), WrongKind (a folder for a file, a file for
// a folder, or a file that is no disk file) or Failed (anything else).
enum class Found { Opened, Missing, Denied, Link, WrongKind, Failed };

// The entry at `path`, opened for reading (a file) or listing (a folder)
// without following a reparse point at its own name, sharing reading and
// writing but not deletion, so that the name cannot be renamed or removed
// while the handle lives. *found says what was there; the handle is valid only
// when it is Opened, and then *identity (when given) describes the entry.
Handle openEntry(const QString& path, Want want, Found* found,
                 Identity* identity = nullptr);

// Where the open handle lies, as the system names it now: the normalized path
// (stored case and long names) or, when this process may not normalize, the
// name the open reached; with forward slashes and without the \\?\ prefix.
// Empty when the system answers neither.
QString locationOf(void* handle);
// Whether a location (locationOf) is `path`, ignoring case as Windows does.
bool sameLocation(const QString& location, const QString& path);

// The folder at `path`, opened as openEntry opens one and proven to lie at
// `path`; invalid when it is missing, a link, no folder or elsewhere.
Handle pinFolder(const QString& path);

// Whether a reparse point (a link of any kind) has the name `path`. The last
// name is not followed; false when nothing has it.
bool isLinkName(const QString& path);
// Whether anything, a link included, has the name `path`.
bool nameTaken(const QString& path);

// The identity of the regular file at `path`, which must lie there (no folder
// of the path redirected) and is not followed when it is a link; false when it
// is absent, a link or no regular file.
bool regularIdentity(const QString& path, Identity* identity);
// The SHA-256 (lower-case hex) of the regular file at `path`, read without
// following a link at its name; empty when it cannot be read.
QString sha256Of(const QString& path);

// Copies the open file `source`, from its start, into `target`: a new name
// created exclusively (never an existing name, never through a link) and
// proven to lie at `target`. The bytes are hashed as they are written; the
// copy is flushed to the disk and, with `readOnly`, given the read-only
// attribute. Returns the lower-case hex SHA-256 of what was copied.
//
// Throws:
//   Error: io_error when the copy cannot be made; a copy made elsewhere than
//   `target` is removed again.
QString copyHashed(void* source, const QString& target, bool readOnly);

// Creates the folders of `relative` ('/'-separated, "." ignored) below the
// folder `base`, keeping one that exists as a real folder. Returns the deepest
// folder's path, or empty when one cannot be made or is a link or elsewhere.
QString makeFolders(const QString& base, const QString& relative);

// Removes the name `path` without following it: a file (read-only too), a link
// itself, or a folder and everything under it, each name opened in its \\?\
// form, so a name past MAX_PATH (a retired entry's name alone is 110
// characters) is removed too. True when nothing has the name afterwards.
//
// Throws:
//   Error: path_denied when a folder of the tree was redirected.
bool removeName(const QString& path);

}  // namespace StoreFiles
#endif

}  // namespace GroundzeroAutomation
