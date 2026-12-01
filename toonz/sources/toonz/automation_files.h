#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QTemporaryDir>
#include <QStringList>
#include <QVector>

#ifdef _WIN32
#include <cstdint>
#include <string>
#include <utility>
#endif

class QFile;

namespace GroundzeroAutomation {
class Context;
class Error;
}

namespace GroundzeroAutomation {

// Opening, listing and publishing files at paths that Context::resolvePath or
// a shared root walk approved, without trusting those paths a second time. A
// path that was approved can be replaced by a link before it is used, so the
// directory that holds the file is opened by descriptor (a handle on Windows),
// proven to be the approved directory, and only then is the file opened,
// listed or published relative to it. Where the platform cannot do that, the
// call fails; it never falls back to a path-based open.

// A canonical path of an existing entry spelled as the file system stores it.
// Windows keeps the case and the 8.3 short names of a name as given even in
// Qt's canonical path, so there each name is taken in its stored case and long
// form; elsewhere the canonical path already is that spelling.
QString storedSpelling(const QString& canonicalPath);

enum class OpenResult { Opened, NotRegular, Failed };

// Open the regular file at an approved absolute path for reading.
//
// The directory is opened without following links and must still be the
// approved directory; the name is opened without following a link and without
// blocking, so a named pipe or a device is reported as NotRegular.
//
// Throws:
//   Error: path_denied when a component of the path was redirected; every
//   such refusal of this module carries details.step, check and path. Where
//   the open really arrived is written to the worker's error output only.
OpenResult openApprovedFile(QFile& file, const QString& path);

enum class PublishResult { Published, Exists, Unsupported, Failed };

// Move a staged file or directory to the approved, not yet existing path.
//
// The destination directory is pinned as for openApprovedFile and nothing is
// ever replaced. The move is one atomic create-if-absent step: an exclusive
// rename where the platform has one (macOS, Linux), otherwise, for a single
// file, a hard link of the finished file followed by dropping the staged name.
// A destination that appears at any moment yields Exists. Where neither
// primitive is available on the destination's file system (and always for a
// folder without an exclusive rename) the result is Unsupported and nothing
// is written; there is no check-then-rename fallback. Failed covers every other
// reason: another volume, no permission, no space.
//
// Throws:
//   Error: path_denied when a component of the path was redirected.
//
// With `flushed` given, the pinned destination folder is flushed to the disk
// after a publication and *flushed says whether that succeeded.
PublishResult publishApproved(const QString& staged, const QString& path,
                              bool* flushed = nullptr);

// Why the last publishApproved on this thread did not publish, for an error's
// details: {step (pin_directory or move), system_error (errno, or the Win32
// error of the move), system_message, path}; empty after a publication.
QJsonObject lastPublishFailure();

// Record the publication as started and publish, or throw: failureCode when
// the destination exists or the move fails, publication_unsupported (with the
// mutation mark taken back, since nothing was written) when the file system
// has no atomic way to create the name. In a write whose effect class is
// publication the staged tree is flushed to disk before the move and the
// destination's folder after it, so a published name survives a power loss.
// Every error names its stage (publish or flush) and whether the output was
// published; a failed move adds details.system (lastPublishFailure).
// `intent` adds fields to the publication's journal intent, such as a
// package's registration.
void publishStaged(Context& context, const QString& staged, const QString& path,
                   const QString& failureCode, const QString& failureMessage,
                   const QJsonObject& intent = {});

// Whether a publication into the volume with device number `volume` was
// refused as publication_unsupported earlier in this process.
bool exclusivePublicationRefused(qint64 volume);
// Remember that the volume refused a publication as publication_unsupported.
void noteExclusivePublicationRefused(qint64 volume);

// An error of a staged write: details.stage names the step that failed,
// details.file the staged file (relative to the staged folder) or null, and
// details.published whether anything appeared at the destination.
Error stagedWriteError(const QString& code, const QString& message,
                       const QString& stage, const QString& file,
                       bool published);

// Flush every file and folder under a staged path, or the one staged file, to
// the disk itself (F_FULLFSYNC on macOS, fdatasync on Linux, FlushFileBuffers
// on Windows); false when a flush failed.
bool flushTree(const QString& path);
// Flush a folder's entries, such as a name just published in it; false when
// the flush failed. Windows has no folder flush and returns true.
bool flushDirectory(const QString& directory);

// Exit code of a process ended by a test write fault in crash mode.
constexpr int WriteFaultCrashExitCode = 86;
// At an armed test write fault point: in crash mode the process ends at once
// with WriteFaultCrashExitCode and no destructor runs, as under SIGKILL; in
// fail mode the call returns true and the caller throws its typed error; in
// hold mode the thread sleeps ten seconds first.
// Always false outside test builds.
bool writeFaultFires(const Context& context, const char* point);

// One entry of a pinned directory, described without following links. A
// symbolic link, a junction or any other reparse point is a link: it is
// neither a file nor a directory here.
class EntryInfo final {
public:
  enum class Kind { File, Directory, Link, Other };

  EntryInfo() = default;
  EntryInfo(const QString& directory, const QString& name, Kind kind,
            qint64 size, qint64 modifiedMs, bool writable)
      : m_directory(directory)
      , m_name(name)
      , m_kind(kind)
      , m_size(size)
      , m_modifiedMs(modifiedMs)
      , m_writable(writable) {}

  QString fileName() const { return m_name; }
  QString absolutePath() const { return m_directory; }
  QString absoluteFilePath() const { return m_directory + '/' + m_name; }
  QString suffix() const {
    const int dot = m_name.lastIndexOf('.');
    return dot < 0 ? QString() : m_name.mid(dot + 1);
  }
  bool isDir() const { return m_kind == Kind::Directory; }
  bool isFile() const { return m_kind == Kind::File; }
  bool isSymLink() const { return m_kind == Kind::Link; }
  bool isJunction() const { return m_kind == Kind::Link; }
  bool isWritable() const { return m_writable; }
  qint64 size() const { return m_size; }
  QDateTime lastModified() const {
    return QDateTime::fromMSecsSinceEpoch(m_modifiedMs);
  }

private:
  QString m_directory;
  QString m_name;
  Kind m_kind         = Kind::Other;
  qint64 m_size       = 0;
  qint64 m_modifiedMs = 0;
  bool m_writable     = false;
};

// Remove a folder and everything under it, entry by entry through descriptors
// pinned to each level, never following a link. Companion files that a file
// system creates and removes with their owner (the "._" files macOS keeps on
// FAT and exFAT) vanish while the folder is being emptied, so each folder is
// listed again until it is empty. A missing folder counts as removed. Returns
// false when something could not be removed.
//
// Throws:
//   Error: path_denied when a component of the path was redirected.
bool removeApprovedTree(const QString& directory);

// A private folder made from a QTemporaryDir template and removed with
// removeApprovedTree, unless kept, so a refusal leaves nothing on any file
// system.
class PrivateDirectory final {
public:
  explicit PrivateDirectory(const QString& pattern) : m_directory(pattern) {
    m_directory.setAutoRemove(false);
  }
  PrivateDirectory(const PrivateDirectory&)            = delete;
  PrivateDirectory& operator=(const PrivateDirectory&) = delete;
  ~PrivateDirectory();

  bool isValid() const { return m_directory.isValid(); }
  QString path() const { return m_directory.path(); }
  QString filePath(const QString& name) const {
    return m_directory.filePath(name);
  }
  // False keeps the folder, as after its contents were published elsewhere.
  void setAutoRemove(bool remove) { m_remove = remove; }

private:
  QTemporaryDir m_directory;
  bool m_remove = true;
};

// Why a path relative to an output root breaks the grammar, or empty: at most
// 1,024 characters and 16 components, forward slashes, no "." or "..", and a
// component to be created matching [A-Za-z0-9][A-Za-z0-9._-]{0,127} and not
// starting with ".groundzero-". `creating` is the number of trailing
// components that will be created. On Windows such a component also must not
// end with a dot or be a device name (CON, nul.txt), which no Windows program
// can open.
QString rootPathProblem(const QString& relative, int creating);

// The directory at a root-relative path, opened component by component from
// the root's own descriptor without following any link, each existing
// component named exactly as stored. Returns an open descriptor, or -1 when a
// component is missing or not a directory. On Windows the walk is
// HeldFolders::openRoot and the descriptor a C runtime one (_open_osfhandle)
// on the held folder's handle, closed by _close.
//
// Throws:
//   Error: path_denied when a component is a link or a case or normalization
//   variant of the stored name; root_unavailable when the root cannot be
//   opened as the granted canonical directory.
int openRootDirectory(const QString& root, const QString& relative);

// The path below `root` of the directory at `relative` as the file system
// stores its names (which may differ from `relative` in Unicode
// normalization), reached as openRootDirectory reaches it; empty when it is
// missing. Throws as openRootDirectory.
QString storedPathBelow(const QString& root, const QString& relative);

#ifndef _WIN32
// The path below `root` of the directory open at `descriptor`, in its stored
// spelling; empty for the root itself or a directory outside it.
QString storedRelativePath(const QString& root, int descriptor);

// What an entry is, read without following a link: device, inode, link
// count, size, modification time and kind.
struct FileIdentity final {
  qint64 device   = 0;
  qint64 inode    = 0;
  qint64 links    = 0;
  qint64 size     = 0;
  qint64 modified = 0;  // nanoseconds since the epoch
  bool regular    = false;
  bool directory  = false;
};
// False when `name` is absent from the directory (or cannot be read).
bool identityAt(int directory, const QString& name, FileIdentity* identity);
// A new file under a directory descriptor, never an existing name or a link:
// an open write descriptor, or -1 with errno.
int createExclusive(int directory, const QString& name);
// What an open descriptor is, as identityAt reads an entry.
bool identityOf(int descriptor, FileIdentity* identity);
// An entry a caller named for a content-addressed import (contract
// w8-resources §2), opened so that no alias, ".." or link can redirect it.
// `given` must be absolute and spelled exactly as `approved`, the path
// Context::resolvePath returned for it, which lies under one of `roots`.
// Below that root every component is read with lstat and none may be a
// link; the last is opened with O_NOFOLLOW (O_DIRECTORY for `directory`) and
// must be the entry the walk saw (device and inode).
//
// Returns:
//   An open read-only descriptor; *identity describes the opened entry.
// Throws:
//   Error: path_denied with details.reason alias, parent_reference, link or
//   changed; not_found when the entry is absent; invalid_asset with
//   details.reason not_regular or not_directory for the wrong kind.
int openUnaliasedEntry(const QString& given, const QString& approved,
                       const QStringList& roots, bool directory,
                       FileIdentity* identity);
// A new directory under a directory descriptor, opened: a descriptor, or -1.
int makeDirectoryAt(int directory, const QString& name);
// Rename between two pinned directories without ever replacing: Exists when
// the name is taken, Unsupported when the file system has no such rename.
PublishResult renameBetween(int fromDirectory, const QString& from,
                            int toDirectory, const QString& to);
// Flush a file or directory descriptor to the device (F_FULLFSYNC on macOS).
bool fullSync(int descriptor);
#endif

enum class ListResult { Listed, Failed, TooMany };

// List the entries of the approved directory, in no particular order and
// without "." and "..", through a descriptor pinned to it. At most `maximum`
// entries are returned when it is positive; more yield TooMany. Failed means
// the directory cannot be opened or read.
//
// Throws:
//   Error: path_denied when a component of the path was redirected.
ListResult listApprovedDirectory(const QString& directory,
                                 QVector<EntryInfo>& entries, int maximum = 0);

#ifdef _WIN32
// Output roots on Windows: the folders of a walk are held open without sharing
// deletion, so while one is held neither it nor any folder above it can be
// renamed, removed or turned into a junction, and its path keeps naming it.
// An entry in a held folder is then opened by its full path, never following
// a reparse point in the last place, and proven by its handle to be what was
// asked for. Paths are given to the system in their "\\?\" form, which it
// takes literally and without the MAX_PATH limit. The names here are kept
// apart from the descriptor functions above, which are POSIX only.
namespace HeldFolders {

inline void* invalidHandle() {
  return reinterpret_cast<void*>(static_cast<std::intptr_t>(-1));
}

// A system handle, closed when it goes out of scope.
class Held final {
public:
  explicit Held(void* handle = invalidHandle()) : m_handle(handle) {}
  Held(Held&& other) noexcept : m_handle(other.take()) {}
  Held& operator=(Held&& other) noexcept {
    if (this != &other) {
      release();
      m_handle = other.take();
    }
    return *this;
  }
  Held(const Held&)            = delete;
  Held& operator=(const Held&) = delete;
  ~Held() { release(); }
  void* get() const { return m_handle; }
  bool valid() const { return m_handle != invalidHandle(); }
  void* take() {
    void* const handle = m_handle;
    m_handle           = invalidHandle();
    return handle;
  }
  void release();

private:
  void* m_handle;
};

// A held folder and its path: '/' separators, each name as the file system
// stores it.
class Folder final {
public:
  Folder() = default;
  Folder(Held handle, const QString& path)
      : m_handle(std::move(handle)), m_path(path) {}
  bool valid() const { return m_handle.valid(); }
  void* handle() const { return m_handle.get(); }
  const QString& path() const { return m_path; }
  QString pathOf(const QString& name) const {
    return m_path.endsWith('/') ? m_path + name : m_path + '/' + name;
  }
  // Lets go of the folder; its path stays.
  void release() { m_handle.release(); }
  // Hands the handle over to the caller; the folder no longer holds it.
  Held takeHandle() { return Held(m_handle.take()); }

private:
  Held m_handle;
  QString m_path;
};

// The "\\?\" form of a path, made absolute and clean, with native separators.
std::wstring systemName(const QString& path);

// The folder at `relative` below the output root `root`, each component held
// and checked in turn. Invalid when a component is missing or not a folder.
//
// Throws:
//   Error: root_unavailable when the root cannot be opened as the granted
//   directory; path_denied when a component is a reparse point, lies
//   elsewhere than its path says or is a case or short-name variant of the
//   stored name.
Folder openRoot(const QString& root, const QString& relative);
// One existing folder in a held one, checked as openRoot checks a component.
Folder openChild(const Folder& parent, const QString& name);
// A new folder in a held one, held. Invalid, with the system's error in
// *error, when it cannot be created; throws as openChild when what was
// created is replaced before it is held.
Folder makeChild(const Folder& parent, const QString& name,
                 unsigned long* error);
// Another handle on the same held folder.
Folder duplicate(const Folder& folder);

// An entry of a held folder opened as itself, never through a reparse point:
// `access` and FILE_READ_ATTRIBUTES with `share`. Invalid, with the system's
// error in *error, when it is absent, cannot be opened or does not lie in the
// folder.
Held openEntry(const Folder& parent, const QString& name, unsigned long access,
               unsigned long share, unsigned long* error);

// What an open entry is: volume serial number, file index, link count, size,
// last write time in nanoseconds since the epoch and kind.
struct Identity final {
  qint64 volume  = 0;
  qint64 index   = 0;
  qint64 links   = 0;
  qint64 size    = 0;
  qint64 modified = 0;
  bool directory = false;
  bool link      = false;  // any reparse point
};
bool identityOf(void* handle, Identity* identity);

// Deletes the entry open at `handle` (opened with DELETE) once the handle
// closes, even when it is read-only; a folder must be empty.
bool removeOpened(void* handle);

// Renames the entry open at `handle` (opened with DELETE) to `name` in the
// held folder `to`, never replacing: Exists when the name is taken,
// Unsupported when the volume has no such rename. A program that holds an
// entry inside a folder for a moment (a scanner, an indexer) is waited for.
// *error is the system's error of the last try.
PublishResult renameOpened(void* handle, const Folder& to, const QString& name,
                           unsigned long* error);
// The plain rename of an open entry to a path, replacing or not, without the
// waiting and the test faults of renameOpened: ERROR_SUCCESS or the error.
unsigned long renameHandle(void* handle, const QString& path, bool replace);

// The entries of a held folder, as listApprovedDirectory lists them.
ListResult list(const Folder& folder, QVector<EntryInfo>& entries,
                int maximum = 0);

// Whether the folder admits new entries: its access control list grants it
// and its volume is not read-only.
bool writable(const Folder& folder);
// Whether a file, a folder or a link holds `name` in the folder: 1, 0, or -1
// when it cannot be told.
int present(const Folder& folder, const QString& name);
// The name of the folder's file system (NTFS, ReFS, exFAT...), and its
// volume's serial number in *volume; empty when the system cannot tell.
QString fileSystem(const Folder& folder, qint64* volume);

}  // namespace HeldFolders

// MoveFileExW with the given flags, tried again for a short while when
// another program (a scanner, an indexer) holds the new file for a moment.
// Returns ERROR_SUCCESS or the error of the last try.
unsigned long moveFileSettled(const QString& from, const QString& to,
                              unsigned long flags);

// Whether this process's token has SeChangeNotifyPrivilege (bypass traverse
// checking) enabled, as every token has it at start. A library that disables
// it (the 2013 OpenBLAS did; see ci-scripts/install_openblas_windows.ps1) leaves
// the process, and every process it starts later, unable to normalize a final
// path.
// True when the token cannot be read.
bool processTraverseBypassEnabled();

#ifdef BUILD_UI_PORT_TESTS
// Test-only: while armed, the approvals of this process act as in an
// AppContainer that refuses every drive letter name of an open file and the
// drive's device: they prove an approved path by walking it (no reparse
// point, each folder held, the entry found again by the path) instead of
// comparing names. DeviceName leaves the name with its device path, as the
// CI runners' AppContainer does; NoName refuses that too.
enum class ContainedNames { Off = 0, DeviceName = 1, NoName = 2 };
void armContainedNames(ContainedNames names);
#endif
#endif

enum class ReplaceResult {
  Replaced,
  Missing,
  TargetChanged,
  Unsupported,
  Failed
};

// Replace the existing regular file at an approved path with a staged file
// in the same folder, keeping the replaced bytes at an approved recovery
// path (N-F1 of the drawing-tools contract).
//
// Both folders are pinned as for openApprovedFile. The target is opened
// without following a link, locked (flock, exclusive, not waiting; on Windows
// the handle's share mode, which admits readers but no writer and is refused
// while another program writes to the file or holds it without sharing its
// deletion) and hashed: a lock held elsewhere or a hash other than
// `expectedSha256` ("sha256:<hex>") is TargetChanged, an absent target
// Missing, and nothing is changed. The recovery name is then created, never
// replaced, as a hard link to the target or, across volumes or without hard
// links, as a flushed copy; the staged file is renamed over the target and the
// folder flushed. On Windows the staged file is flushed before the rename and
// renamed through its handle with POSIX semantics while the target is still
// held; a volume without them (FAT, exFAT) gets an ordinary replacing rename
// right after the hold ends, and a read-only target is Failed before any
// effect. Unsupported where the platform has no such replace (no build lacks
// it now); Failed for every other failure, with the target unchanged unless
// the final rename happened.
//
// Throws:
//   Error: path_denied when a component of either path was redirected.
ReplaceResult replaceApproved(const QString& staged, const QString& path,
                              const QString& recovery,
                              const QString& expectedSha256);

// Why the last replaceApproved on this thread did not replace, for an error's
// details, in the form of lastPublishFailure: {step, system_error (errno, or
// the Win32 error of that step; null when the step is a check, such as
// read_only_target), system_message, path}; empty after a replace. Steps:
// same_folder, pin_directory, pin_recovery_directory, open_target,
// target_not_regular, lock_target, hash_target, read_only_target,
// open_staged (on Windows, a sharing violation: a handle of this or another
// process still holds the staged file without sharing its deletion),
// flush_staged, recovery_link, recovery_copy, recheck_target, rename, flush.
QJsonObject lastReplaceFailure();

#ifdef BUILD_UI_PORT_TESTS
// Test-only: the next time `stage` is reached with a path at or below `path`
// (stages: validated, after a path is approved; pinned, after its directory is
// pinned), replace `path` with a symbolic link to `target`, once, and leave a
// `.fired` witness beside it.
void armPathSwap(const QString& path, const QString& target,
                 const QString& stage);
void firePathSwap(const QString& stage, const QString& path);
// Test-only publication faults, any of: exclusive_rename_refused (the kernel
// refuses the exclusive rename), hard_link_refused (also the recovery link of
// replaceApproved), racing_destination (another party creates the destination
// right before the move), posix_replace_refused (Windows: replaceApproved
// finds no POSIX rename on the volume).
void armPublishFaults(const QStringList& faults);
// Native domain test of this module.
class Context;
void runAutomationFilesTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
