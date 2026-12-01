#include "automation_files.h"
#include "automation.h"
#include "automation_journal.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <qt_windows.h>

#include <fcntl.h>
#include <io.h>

#include <mutex>
#else
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <climits>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#endif

namespace GroundzeroAutomation {
namespace {

#ifdef BUILD_UI_PORT_TESTS
struct PublishFaults final {
  bool exclusiveRenameRefused = false;
  bool hardLinkRefused        = false;
  bool racingDestination      = false;
  bool posixReplaceRefused    = false;
};

PublishFaults& publishFaults() {
  static PublishFaults faults;
  return faults;
}

struct PathSwap final {
  QString path;
  QString target;
  QString stage;
};

PathSwap& pendingSwap() {
  static PathSwap swap;
  return swap;
}

bool beneath(const QString& path, const QString& root) {
#ifdef _WIN32
  // Windows names are compared without regard to case.
  const Qt::CaseSensitivity sensitivity = Qt::CaseInsensitive;
#else
  const Qt::CaseSensitivity sensitivity = Qt::CaseSensitive;
#endif
  return path.compare(root, sensitivity) == 0 ||
         path.startsWith(root.endsWith('/') ? root : root + '/', sensitivity);
}

// The swap replaces the path with a symbolic link; QFile::link makes a
// shortcut file on Windows, which no path walk follows.
bool linkSwap(const QString& target, const QString& path) {
#ifdef _WIN32
  const DWORD directory =
      QFileInfo(target).isDir() ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0;
  return CreateSymbolicLinkW(
             reinterpret_cast<LPCWSTR>(
                 QDir::toNativeSeparators(path).utf16()),
             reinterpret_cast<LPCWSTR>(
                 QDir::toNativeSeparators(target).utf16()),
             directory | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0;
#else
  return QFile::link(target, path);
#endif
}
#endif

// What a redirect refusal says: the step that found it (pin_directory,
// open_file, open_root, open_root_component), the check that failed (link,
// reparse_point, not_directory, location, open_failed) and the approved path.
// Where the open really arrived can lie outside every granted root, so the
// caller is not told; the worker's own error output records it.
// The system error of the last failed final-path query on this thread.
unsigned long& finalPathError() {
  thread_local unsigned long error = 0;
  return error;
}

// What the last failed lookup of where a handle lies tried on this thread,
// each query with its system error (Windows; empty elsewhere).
QString& finalPathNote() {
  thread_local QString note;
  return note;
}

[[noreturn]] void redirected(const char* step, const char* check,
                             const QString& path,
                             const QString& reached = QString()) {
  // Written straight to standard error: a Qt message handler can route
  // qWarning elsewhere, and the worker's log is where a run keeps this.
  const QString where =
      !reached.isEmpty() ? reached.left(1024)
      : finalPathNote().isEmpty()
          ? QString("<no final path, system error %1>").arg(finalPathError())
          : QString("<no final path: %1>").arg(finalPathNote());
  std::fprintf(stderr, "automation-redirect: %s %s approved=%s reached=%s\n",
               step, check, path.left(1024).toUtf8().constData(),
               where.toUtf8().constData());
  std::fflush(stderr);
  throw Error(
      "path_denied", "A component of the path changed after it was approved.",
      {{"step", QString::fromLatin1(step)},
       {"check", QString::fromLatin1(check)},
       {"path", path.left(1024)}});
}

// Why the last publishApproved on this thread did not publish.
QJsonObject& publishFailure() {
  thread_local QJsonObject failure;
  return failure;
}

// Why the last replaceApproved on this thread did not replace.
QJsonObject& replaceFailure() {
  thread_local QJsonObject failure;
  return failure;
}

// `error` is the system's number for it: errno, or a Win32 error code, as the
// system last reported it; 0 means the step left none, and is not recorded.
QJsonObject systemFailure(const char* step, unsigned long error,
                          const QString& path) {
  if (error == 0)
    return QJsonObject{{"step", QString::fromLatin1(step)},
                       {"system_error", QJsonValue()},
                       {"system_message", QJsonValue()},
                       {"path", path.left(1024)}};
  QString message;
#ifdef _WIN32
  wchar_t buffer[256] = {};
  const DWORD length = FormatMessageW(
      FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
      DWORD(error), 0, buffer, DWORD(sizeof(buffer) / sizeof(buffer[0])),
      nullptr);
  message = QString::fromWCharArray(buffer, int(length)).trimmed();
#else
  message = QString::fromLocal8Bit(std::strerror(int(error)));
#endif
  return QJsonObject{{"step", QString::fromLatin1(step)},
                     {"system_error", double(error)},
                     {"system_message", message.left(256)},
                     {"path", path.left(1024)}};
}

void notePublishFailure(const char* step, unsigned long error,
                        const QString& path) {
  publishFailure() = systemFailure(step, error, path);
}

// The step of replaceApproved that ended it without a replace; returns
// `result`, so a refusal reads `return noteReplace(...);`.
ReplaceResult noteReplace(ReplaceResult result, const char* step,
                          unsigned long error, const QString& path) {
  replaceFailure() = systemFailure(step, error, path);
  return result;
}

#ifndef _WIN32

QString descriptorPath(int descriptor) {
  char buffer[PATH_MAX] = {};
#ifdef __APPLE__
  if (fcntl(descriptor, F_GETPATH, buffer) != 0) return QString();
  return QString::fromUtf8(buffer);
#else
  const QByteArray link = "/proc/self/fd/" + QByteArray::number(descriptor);
  const ssize_t length = readlink(link.constData(), buffer, sizeof(buffer) - 1);
  return length > 0 ? QString::fromUtf8(buffer, int(length)) : QString();
#endif
}

bool sameDirectory(const QString& opened, const QString& approved) {
  const auto form = QString::NormalizationForm_C;
  return !opened.isEmpty() &&
         opened.normalized(form) == QDir::cleanPath(approved).normalized(form);
}

// -1 when the directory cannot be opened for a reason other than a redirect.
int pinDirectory(const QString& directory) {
  const int descriptor =
      ::open(QFile::encodeName(directory).constData(),
             O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (descriptor < 0) {
    if (errno == ELOOP || errno == ENOTDIR)
      redirected("pin_directory", errno == ELOOP ? "link" : "not_directory",
                 directory);
    return -1;
  }
  const QString reached = descriptorPath(descriptor);
  if (!sameDirectory(reached, directory)) {
    ::close(descriptor);
    redirected("pin_directory", "location", directory, reached);
  }
  return descriptor;
}

// Pushes a descriptor's data to the device; on macOS only F_FULLFSYNC also
// empties the drive's own cache.
bool flushDescriptor(int descriptor, bool device) {
#ifdef __APPLE__
  if (device && fcntl(descriptor, F_FULLFSYNC) == 0) return true;
  return fsync(descriptor) == 0;
#else
  Q_UNUSED(device);
  return fdatasync(descriptor) == 0;
#endif
}

#ifdef BUILD_UI_PORT_TESTS
// Plays the other party at the decisive moment: a destination that appears
// after the directory was pinned and right before the final atomic step.
QString& racingStaged() {
  static QString staged;
  return staged;
}

void raceDestination(int directory, const QByteArray& name) {
  if (!publishFaults().racingDestination) return;
  publishFaults().racingDestination = false;
  const QString& staged             = racingStaged();
  struct stat source{};
  if (lstat(QFile::encodeName(staged).constData(), &source) == 0 &&
      S_ISDIR(source.st_mode)) {
    mkdirat(directory, name.constData(), 0700);
    return;
  }
  const int created =
      ::openat(directory, name.constData(), O_WRONLY | O_CREAT | O_EXCL, 0600);
  if (created < 0) return;
  const char text[] = "other party\n";
  if (::write(created, text, sizeof(text) - 1) < 0) {
  }
  ::close(created);
}
#endif

// The kernel call that renames without ever replacing: renameatx_np with
// RENAME_EXCL on macOS, renameat2 with RENAME_NOREPLACE on Linux.
int exclusiveRename(int source, const QByteArray& from, int directory,
                    const QByteArray& name) {
#ifdef BUILD_UI_PORT_TESTS
  if (publishFaults().exclusiveRenameRefused) {
    errno = ENOTSUP;
    return -1;
  }
  raceDestination(directory, name);
#endif
#ifdef __APPLE__
  return renameatx_np(source, from.constData(), directory, name.constData(),
                      RENAME_EXCL);
#elif defined(__linux__)
  return int(syscall(SYS_renameat2, source, from.constData(), directory,
                     name.constData(), 1u));
#else
  Q_UNUSED(source);
  Q_UNUSED(from);
  Q_UNUSED(directory);
  Q_UNUSED(name);
  errno = ENOTSUP;
  return -1;
#endif
}

bool refusedForLackOfSupport(int error) {
  return error == ENOTSUP || error == EOPNOTSUPP || error == EINVAL ||
         error == ENOSYS;
}

// Hard-link the finished file to its name, which fails if the name exists,
// then drop the staged name. The name appears complete or not at all.
PublishResult linkPublish(const QByteArray& from, int directory,
                          const QByteArray& name) {
#ifdef BUILD_UI_PORT_TESTS
  if (publishFaults().hardLinkRefused) return PublishResult::Unsupported;
  raceDestination(directory, name);
#endif
  if (linkat(AT_FDCWD, from.constData(), directory, name.constData(), 0) == 0) {
    ::unlink(from.constData());
    return PublishResult::Published;
  }
  if (errno == EEXIST) return PublishResult::Exists;
  return refusedForLackOfSupport(errno) || errno == EPERM
             ? PublishResult::Unsupported
             : PublishResult::Failed;
}

// Atomic create-if-absent publication, or a refusal; never a check followed by
// a rename. A folder has no atomic alternative to the exclusive rename.
PublishResult exclusivePublish(const QString& staged, int directory,
                               const QByteArray& name) {
  const QByteArray from = QFile::encodeName(staged);
  struct stat source{};
  const bool folder =
      lstat(from.constData(), &source) == 0 && S_ISDIR(source.st_mode);
  if (exclusiveRename(AT_FDCWD, from, directory, name) == 0)
    return PublishResult::Published;
  if (errno == EEXIST) return PublishResult::Exists;
  if (!refusedForLackOfSupport(errno)) return PublishResult::Failed;
  return folder ? PublishResult::Unsupported
                : linkPublish(from, directory, name);
}

// Empties the folder behind a pinned descriptor, however many passes the
// companion files take to disappear.
bool emptyFolder(int directory, int depth) {
  if (depth > 64) return false;
  for (int pass = 0; pass < 4; ++pass) {
    const int reader = fcntl(directory, F_DUPFD_CLOEXEC, 0);
    DIR* stream      = reader < 0 ? nullptr : fdopendir(reader);
    if (!stream) {
      if (reader >= 0) ::close(reader);
      return false;
    }
    QVector<QByteArray> names;
    while (const dirent* item = readdir(stream)) {
      const QByteArray name = item->d_name;
      if (name != "." && name != "..") names.append(name);
    }
    closedir(stream);
    if (names.isEmpty()) return true;
    for (const QByteArray& name : names) {
      struct stat status{};
      if (fstatat(directory, name.constData(), &status, AT_SYMLINK_NOFOLLOW) !=
          0)
        continue;
      if (S_ISDIR(status.st_mode)) {
        const int inner =
            ::openat(directory, name.constData(),
                     O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (inner < 0) return false;
        const bool emptied = emptyFolder(inner, depth + 1);
        ::close(inner);
        if (!emptied ||
            (unlinkat(directory, name.constData(), AT_REMOVEDIR) != 0 &&
             errno != ENOENT))
          return false;
      } else if (unlinkat(directory, name.constData(), 0) != 0 &&
                 errno != ENOENT) {
        return false;
      }
    }
  }
  return false;
}

EntryInfo::Kind entryKind(mode_t mode) {
  if (S_ISLNK(mode)) return EntryInfo::Kind::Link;
  if (S_ISDIR(mode)) return EntryInfo::Kind::Directory;
  return S_ISREG(mode) ? EntryInfo::Kind::File : EntryInfo::Kind::Other;
}

qint64 modifiedMs(const struct stat& status) {
#ifdef __APPLE__
  return qint64(status.st_mtimespec.tv_sec) * 1000 +
         status.st_mtimespec.tv_nsec / 1000000;
#else
  return qint64(status.st_mtim.tv_sec) * 1000 +
         status.st_mtim.tv_nsec / 1000000;
#endif
}

ListResult readEntries(int directory, const QString& path,
                       QVector<EntryInfo>& entries, int maximum) {
  const int reader = fcntl(directory, F_DUPFD_CLOEXEC, 0);
  if (reader < 0) return ListResult::Failed;
  DIR* stream = fdopendir(reader);
  if (!stream) {
    ::close(reader);
    return ListResult::Failed;
  }
  ListResult result = ListResult::Listed;
  while (const dirent* item = readdir(stream)) {
    const QByteArray name = item->d_name;
    if (name == "." || name == "..") continue;
    if (maximum > 0 && entries.size() >= maximum) {
      result = ListResult::TooMany;
      break;
    }
    struct stat status{};
    if (fstatat(directory, name.constData(), &status, AT_SYMLINK_NOFOLLOW) != 0)
      continue;
    const bool writable = faccessat(directory, name.constData(), W_OK, 0) == 0;
    entries.append({path, QFile::decodeName(name), entryKind(status.st_mode),
                    qint64(status.st_size), modifiedMs(status), writable});
  }
  closedir(stream);
  return result;
}

#endif

}  // namespace

#ifdef BUILD_UI_PORT_TESTS
void armPathSwap(const QString& path, const QString& target,
                 const QString& stage) {
  // The worker compares cleaned paths with '/' separators.
  pendingSwap() = {QDir::cleanPath(path), QDir::cleanPath(target), stage};
}

void armPublishFaults(const QStringList& faults) {
  PublishFaults& active         = publishFaults();
  active.exclusiveRenameRefused = faults.contains("exclusive_rename_refused");
  active.hardLinkRefused        = faults.contains("hard_link_refused");
  active.racingDestination      = faults.contains("racing_destination");
  active.posixReplaceRefused    = faults.contains("posix_replace_refused");
}

void firePathSwap(const QString& stage, const QString& path) {
  PathSwap& swap = pendingSwap();
  if (swap.path.isEmpty() || stage != swap.stage || !beneath(path, swap.path))
    return;
  const PathSwap taken = swap;
  swap                 = {};
  const QFileInfo existing(taken.path);
  const bool present = existing.exists() || existing.isSymLink();
#ifdef _WIN32
  // The pinned folder is open without FILE_SHARE_DELETE, so Windows refuses
  // to rename it or an ancestor of it: the pin keeps it in place. The hook
  // leaves ".held" for the case to find and lets the call go on.
  bool movedAside = false;
  if (present && stage == "pinned") {
    movedAside =
        MoveFileExW(
            reinterpret_cast<LPCWSTR>(
                QDir::toNativeSeparators(taken.path).utf16()),
            reinterpret_cast<LPCWSTR>(
                QDir::toNativeSeparators(taken.path + ".swapped").utf16()),
            0) != 0;
    if (!movedAside) {
      const DWORD error = GetLastError();
      QFile held(taken.path + ".held");
      if ((error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED) ||
          !held.open(QIODevice::WriteOnly))
        throw Error("internal_error", "The test path swap failed.");
      return;
    }
  }
#else
  const bool movedAside = false;
#endif
  QFile witness(taken.path + ".fired");
  if ((present && !movedAside &&
       !QFile::rename(taken.path, taken.path + ".swapped")) ||
      !linkSwap(taken.target, taken.path) ||
      !witness.open(QIODevice::WriteOnly))
    throw Error("internal_error", "The test path swap failed.");
}
#endif

#ifdef _WIN32

// Handle-based implementation. It is written for Windows only and has not been
// compiled or run in the environment this file was written in. Every step that
// cannot be completed fails the call: a path-based open is never the fallback.
namespace HeldFolders {

void Held::release() {
  if (valid()) CloseHandle(m_handle);
  m_handle = invalidHandle();
}

}  // namespace HeldFolders

namespace {

using Handle = HeldFolders::Held;

std::wstring nativeName(const QString& path) {
  const QString native = QDir::toNativeSeparators(path);
  // Past MAX_PATH less a file name (248, the folder limit) the system opens
  // only the extended-length form, which takes no '.', '..' or '/': the
  // worker's private copies (staging, reopened packages) lie that deep. A
  // path given to a person is still held to 259 where it is published.
  if (native.size() < MAX_PATH - 12 || native.startsWith("\\\\?\\"))
    return native.toStdWString();
  const QString clean = QDir::toNativeSeparators(QDir::cleanPath(path));
  if (clean.startsWith("\\\\"))
    return (QStringLiteral("\\\\?\\UNC\\") + clean.mid(2)).toStdWString();
  if (clean.size() > 2 && clean.at(1) == QLatin1Char(':'))
    return (QStringLiteral("\\\\?\\") + clean).toStdWString();
  return native.toStdWString();
}

// One final-path query of the handle, as the system spells it; empty, with
// finalPathError set, when the system refuses it.
QString queryFinalPath(HANDLE handle, DWORD flags) {
  std::wstring buffer(1024, L'\0');
  DWORD length = GetFinalPathNameByHandleW(handle, buffer.data(),
                                           DWORD(buffer.size()), flags);
  if (length >= buffer.size()) {
    buffer.assign(length + 1, L'\0');
    length = GetFinalPathNameByHandleW(handle, buffer.data(),
                                       DWORD(buffer.size()), flags);
  }
  if (length == 0 || length >= buffer.size()) {
    finalPathError() = length == 0 ? GetLastError() : ERROR_INSUFFICIENT_BUFFER;
    return QString();
  }
  return QString::fromWCharArray(buffer.data(), int(length));
}

// A VOLUME_NAME_DOS answer in the spelling of this module.
QString dosSpelling(QString text) {
  if (text.startsWith("\\\\?\\UNC\\"))
    text = "\\\\" + text.mid(8);
  else if (text.startsWith("\\\\?\\"))
    text = text.mid(4);
  return QDir::fromNativeSeparators(text);
}

// The location the handle really refers to, in the spelling of this module.
QString finalPath(HANDLE handle) {
  return dosSpelling(
      queryFinalPath(handle, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS));
}

// The kernel object name of a handle (\Device\HarddiskVolume3 for a volume);
// empty when the system does not give it. Asking a name needs no access right
// on the object.
QString objectName(HANDLE handle) {
  using Query = LONG(NTAPI*)(HANDLE, int, PVOID, ULONG, PULONG);
  static const Query query = reinterpret_cast<Query>(reinterpret_cast<void*>(
      GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryObject")));
  struct Name final {
    USHORT length;
    USHORT maximumLength;
    PWSTR buffer;
  };
  constexpr int ObjectNameInformation = 1;
  alignas(8) unsigned char bytes[2048] = {};
  ULONG returned                       = 0;
  if (!query ||
      query(handle, ObjectNameInformation, bytes, ULONG(sizeof(bytes)),
            &returned) != 0)
    return QString();
  const auto* name = reinterpret_cast<const Name*>(bytes);
  if (!name->buffer) return QString();
  return QString::fromWCharArray(name->buffer,
                                 int(name->length / sizeof(wchar_t)));
}

// The NT device a drive ("D:") names now, such as \Device\HarddiskVolume3;
// empty, with why added to `note`, when neither way below answers. The DOS
// device table answers first: its first name is the device. A process in an
// AppContainer is refused that table (QueryDosDeviceW fails with
// ERROR_ACCESS_DENIED there), and also the root folder of every drive, but it
// may open the volume itself with no access right at all: the name of that
// handle is the device the drive letter led the open to, as it leads every
// other open spelled with that letter.
QString driveDevice(const QString& drive, QStringList& note) {
  const std::wstring letter = drive.toStdWString();
  std::wstring target(1024, L'\0');
  if (QueryDosDeviceW(letter.c_str(), target.data(), DWORD(target.size())))
    return QString::fromWCharArray(target.c_str());
  note << QString("drive table: system error %1").arg(GetLastError());
  const Handle volume(CreateFileW(
      (L"\\\\.\\" + letter).c_str(), 0,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, 0, nullptr));
  if (!volume.valid()) {
    note << QString("volume: system error %1").arg(GetLastError());
    return QString();
  }
  const QString device = objectName(volume.get());
  if (device.isEmpty()) note << QString("volume: no object name");
  return device;
}

// A VOLUME_NAME_NT answer (\Device\HarddiskVolume3\a\b) spelled with the
// drive letter of the approved path, when that drive is the device the answer
// starts with; empty otherwise, with why added to `note`, and then the
// location does not match. `undetermined` is set when the drive's device
// could not be learned, cleared when it was and is another.
QString approvedDriveSpelling(const QString& nt, const QString& approved,
                              QStringList& note, bool& undetermined) {
  undetermined         = true;
  const QString native = QDir::toNativeSeparators(approved);
  if (native.size() < 2 || native.at(1) != ':' || !native.at(0).isLetter()) {
    note << QString("device: the approved path names no drive");
    return QString();
  }
  const QString device = driveDevice(native.left(2), note);
  if (device.isEmpty()) return QString();
  undetermined       = false;
  const QString rest = nt.mid(device.size());
  if (!nt.startsWith(device, Qt::CaseInsensitive) ||
      (!rest.isEmpty() && !rest.startsWith('\\'))) {
    note << QString("device: %1 is not on %2 (%3)")
                .arg(nt.left(512), native.left(2), device.left(128));
    return QString();
  }
  return QDir::fromNativeSeparators(native.left(2) +
                                    (rest.isEmpty() ? QString("\\") : rest));
}

// Said once on standard error: approvals of this process compare opened
// names because the system refuses to normalize them.
void noteOpenedNames(const QString& why) {
  static std::once_flag once;
  std::call_once(once, [&why] {
    std::fprintf(stderr,
                 "automation-files: the system refuses normalized final paths "
                 "(%s); approvals compare the name the open reached\n",
                 why.toUtf8().constData());
    std::fflush(stderr);
  });
}

// Where an approval finds the handle: its normalized final path or, when the
// system refuses to normalize, the name the open reached. Normalizing walks
// the folders above the entry and needs SeChangeNotifyPrivilege (bypass
// traverse checking); a process without it, or a contained helper the system
// does not let walk there, is refused although the open succeeded. The opened
// name needs neither. It is the name after every symbolic link, junction and
// mount point the open went through: the system rewrites the name each time
// it follows a reparse point, so a redirected component shows in it as it
// does in the normalized path (checked inside an AppContainer: a path through
// a junction or a directory symbolic link reports the target's name in every
// opened form). It only keeps the letter case and short names of the approved
// spelling, which is the spelling the open was given. The opened name is asked
// with its drive letter, and when the system cannot give that (a contained
// helper may be refused the volume mount manager) as a device path spelled
// with the drive of the approved path when that drive names the device
// (driveDevice), which needs neither the mount manager nor the DOS device
// table. Empty when every query is refused or the device is another;
// finalPathNote says why, query by query. In an AppContainer that refuses all
// of them, the approved path is proven by walking it (walkContained) and is
// what this returns.
QString reachedPath(HANDLE handle, const QString& approved);

bool attributes(HANDLE handle, DWORD& value);

#ifdef BUILD_UI_PORT_TESTS
// Test-only (armContainedNames): approvals act as in an AppContainer that
// refuses every drive letter form of a name and the drive's device; 2 refuses
// the device form of the name too.
QAtomicInt& containedNamesArmed() {
  static QAtomicInt armed(0);
  return armed;
}
#endif

// Whether this process runs in an AppContainer; false when its token cannot
// be read, which keeps the approvals of an ordinary process.
bool processInAppContainer() {
  static const bool contained = [] {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
      return false;
    DWORD value = 0, size = 0;
    const bool read = GetTokenInformation(token, TokenIsAppContainer, &value,
                                          sizeof(value), &size) != FALSE;
    CloseHandle(token);
    return read && value != 0;
  }();
  return contained;
}

// The volume and file id of an open entry.
struct EntryIdentity final {
  ULONGLONG volume = 0;
  FILE_ID_128 id{};
  bool operator==(const EntryIdentity& other) const {
    return volume == other.volume &&
           std::memcmp(&id, &other.id, sizeof(id)) == 0;
  }
};

bool identify(HANDLE handle, EntryIdentity& identity) {
  FILE_ID_INFO info{};
  if (GetFileInformationByHandleEx(handle, FileIdInfo, &info, sizeof(info))) {
    identity.volume = info.VolumeSerialNumber;
    identity.id     = info.FileId;
    return true;
  }
  // A file system without 128-bit ids still has the 64-bit index.
  BY_HANDLE_FILE_INFORMATION basic{};
  if (!GetFileInformationByHandle(handle, &basic)) return false;
  const ULONGLONG index =
      (ULONGLONG(basic.nFileIndexHigh) << 32) | basic.nFileIndexLow;
  identity.volume = basic.dwVolumeSerialNumber;
  identity.id     = FILE_ID_128{};
  std::memcpy(identity.id.Identifier, &index, sizeof(index));
  return true;
}

// The part of a VOLUME_NAME_NT answer below its device: \a\b of
// \Device\HarddiskVolume3\a\b, \server\share\a of \Device\Mup\server\share\a;
// empty for another form.
QString belowDevice(const QString& nt) {
  const QString prefix("\\Device\\");
  if (!nt.startsWith(prefix, Qt::CaseInsensitive)) return QString();
  const int end = nt.indexOf('\\', prefix.size());
  return end < 0 ? QString("\\") : nt.mid(end);
}

// The approved path below its drive, in the same form: \a\b of D:/a/b,
// \server\share\a of //server/share/a; empty for neither.
QString belowDrive(const QString& clean) {
  const QString native = QDir::toNativeSeparators(clean);
  if (native.size() >= 2 && native.at(1) == ':' && native.at(0).isLetter())
    return native.size() == 2 ? QString("\\") : native.mid(2);
  if (native.startsWith("\\\\") && !native.startsWith("\\\\?\\") &&
      !native.startsWith("\\\\.\\"))
    return native.mid(1);
  return QString();
}

// Said once on standard error: approvals of this process prove the approved
// path by walking it.
void noteContainedWalk(const QString& why) {
  static std::once_flag once;
  std::call_once(once, [&why] {
    std::fprintf(stderr,
                 "automation-files: in an AppContainer that refuses every "
                 "drive letter name of an open file (%s); approvals walk the "
                 "approved path from the entry up to the first folder the "
                 "container is not granted\n",
                 why.toUtf8().constData());
    std::fflush(stderr);
  });
}

// A component of a walked path, opened as itself, never through it.
Handle openWalked(const QString& path, DWORD access, DWORD share) {
  return Handle(CreateFileW(
      HeldFolders::systemName(path).c_str(), access, share, nullptr,
      OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
      nullptr));
}

// A walked folder must be a folder, no reparse point, on the entry's volume.
bool plainFolder(HANDLE folder, const QString& path,
                 const EntryIdentity& entry, QStringList& note) {
  DWORD flags = 0;
  EntryIdentity identity;
  if (!attributes(folder, flags) || !identify(folder, identity)) {
    note << QString("contained: %1: system error %2")
                .arg(path.left(512))
                .arg(GetLastError());
    return false;
  }
  const char* const refusal =
      (flags & FILE_ATTRIBUTE_REPARSE_POINT) ? "is a reparse point"
      : !(flags & FILE_ATTRIBUTE_DIRECTORY)  ? "is not a folder"
      : identity.volume != entry.volume      ? "is on another volume"
                                             : nullptr;
  if (refusal) note << QString("contained: %1 %2").arg(path.left(512), refusal);
  return !refusal;
}

// The proof of an approved path for a process in an AppContainer that refuses
// every drive letter name of an open file and the drive's device (its own
// DOS device table, the mount manager, the volume). Its grants are the
// boundary there, and the folders above them are the worker's, which made and
// granted them: an open the container is denied is where the walk ends. Below
// that, every folder of the path must be a folder and no reparse point, on
// the entry's volume; they are found going up from the entry, then held from
// the highest down, each opened by its full path and without sharing its
// deletion, so that none can be renamed or replaced once checked, and the
// path through them must open the entry the handle holds. The entry itself
// is the caller's to check. When the system gives the opened name with its
// device (`nt`), the path below the device must be the approved path below
// its drive too, which covers the folders above the grants as well. True
// when the path is proven; else false, with why added to `note`.
bool walkContained(HANDLE handle, const QString& approved, const QString& nt,
                   QStringList& note) {
  noteContainedWalk(note.join("; "));
  const QString clean = QDir::cleanPath(approved);
  if (!nt.isEmpty()) {
    const QString reached = belowDevice(nt);
    const QString wanted  = belowDrive(clean);
    if (reached.isEmpty() || wanted.isEmpty() ||
        reached.compare(wanted, Qt::CaseInsensitive) != 0) {
      note << QString("contained: the opened name %1 is not the approved path")
                  .arg(nt.left(512));
      return false;
    }
  }
  EntryIdentity entry;
  if (!identify(handle, entry)) {
    note << QString("contained: the entry: system error %1")
                .arg(GetLastError());
    return false;
  }
  // The folders of the path, nearest first; a drive's root or a share's is
  // no component.
  QStringList folders;
  for (QString current = clean;;) {
    const int slash = current.lastIndexOf('/');
    if (slash <= 0) break;
    const QString parent = current.left(slash);
    if (parent.endsWith(':') ||
        (parent.startsWith("//") && parent.count('/') <= 3))
      break;
    folders << parent;
    current = parent;
  }
  constexpr DWORD Access =
      FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE;
  constexpr DWORD ShareAll =
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
  int granted = 0;
  for (; granted < folders.size(); ++granted) {
    const QString& folder = folders.at(granted);
    const Handle probe    = openWalked(folder, Access, ShareAll);
    if (!probe.valid()) {
      const DWORD error = GetLastError();
      if (error == ERROR_ACCESS_DENIED) break;
      note << QString("contained: %1: system error %2")
                  .arg(folder.left(512))
                  .arg(error);
      return false;
    }
    if (!plainFolder(probe.get(), folder, entry, note)) return false;
  }
  std::vector<Handle> held;
  held.reserve(size_t(granted));
  for (int index = granted - 1; index >= 0; --index) {
    const QString& folder = folders.at(index);
    Handle holding =
        openWalked(folder, Access, FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (!holding.valid()) {
      note << QString("contained: %1 cannot be held: system error %2")
                  .arg(folder.left(512))
                  .arg(GetLastError());
      return false;
    }
    if (!plainFolder(holding.get(), folder, entry, note)) return false;
    held.push_back(std::move(holding));
  }
  const Handle again = openWalked(clean, FILE_READ_ATTRIBUTES, ShareAll);
  EntryIdentity found;
  if (!again.valid() || !identify(again.get(), found) || !(found == entry)) {
    note << QString("contained: %1 opens another entry now")
                .arg(clean.left(512));
    return false;
  }
  return true;
}

QString reachedPath(HANDLE handle, const QString& approved) {
  finalPathNote().clear();
#ifdef BUILD_UI_PORT_TESTS
  if (const int armed = containedNamesArmed().loadAcquire()) {
    QStringList note{QString("test: names refused")};
    const QString device =
        armed == 2 ? QString()
                   : queryFinalPath(handle, FILE_NAME_OPENED | VOLUME_NAME_NT);
    if (walkContained(handle, approved, device, note))
      return QDir::cleanPath(approved);
    finalPathNote() = note.join("; ");
    return QString();
  }
#endif
  const QString normalized = finalPath(handle);
  if (!normalized.isEmpty()) return normalized;
  QStringList note{
      QString("normalized: system error %1%2")
          .arg(finalPathError())
          .arg(processTraverseBypassEnabled()
                   ? QString()
                   : QString(" (SeChangeNotifyPrivilege disabled)"))};
  noteOpenedNames(note.first());
  const QString opened =
      queryFinalPath(handle, FILE_NAME_OPENED | VOLUME_NAME_DOS);
  if (!opened.isEmpty()) return dosSpelling(opened);
  note << QString("opened: system error %1").arg(finalPathError());
  const QString device =
      queryFinalPath(handle, FILE_NAME_OPENED | VOLUME_NAME_NT);
  bool undetermined = true;
  if (device.isEmpty()) {
    note << QString("device: system error %1").arg(finalPathError());
  } else {
    const QString spelled =
        approvedDriveSpelling(device, approved, note, undetermined);
    if (!spelled.isEmpty()) return spelled;
  }
  // A device found to be another is a redirect, never walked.
  if (undetermined && processInAppContainer() &&
      walkContained(handle, approved, device, note))
    return QDir::cleanPath(approved);
  finalPathNote() = note.join("; ");
  return QString();
}

bool attributes(HANDLE handle, DWORD& value) {
  FILE_ATTRIBUTE_TAG_INFO info{};
  if (!GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &info,
                                    sizeof(info)))
    return false;
  value = info.FileAttributes;
  return true;
}

bool sameLocation(const QString& opened, const QString& approved) {
  return !opened.isEmpty() &&
         opened.compare(QDir::cleanPath(approved), Qt::CaseInsensitive) == 0;
}

// Opened without FILE_SHARE_DELETE, so while the handle lives neither the
// directory nor any ancestor can be renamed or replaced.
Handle pinDirectory(const QString& directory, DWORD access) {
  Handle handle(CreateFileW(
      nativeName(directory).c_str(),
      access | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  if (!handle.valid()) return Handle();
  DWORD flags = 0;
  if (!attributes(handle.get(), flags)) return Handle();
  const QString reached = reachedPath(handle.get(), directory);
  if (flags & FILE_ATTRIBUTE_REPARSE_POINT)
    redirected("pin_directory", "reparse_point", directory, reached);
  if (!(flags & FILE_ATTRIBUTE_DIRECTORY))
    redirected("pin_directory", "not_directory", directory, reached);
  if (!sameLocation(reached, directory))
    redirected("pin_directory", "location", directory, reached);
  return handle;
}

qint64 modifiedMsOf(const LARGE_INTEGER& time) {
  const qint64 ticks = time.QuadPart;
  return ticks / 10000 - 11644473600000LL;
}

// Whether a file or a directory holds the name.
bool nameTaken(const QString& path) {
  return GetFileAttributesW(nativeName(path).c_str()) !=
         INVALID_FILE_ATTRIBUTES;
}

EntryInfo::Kind kindOf(DWORD flags) {
  if (flags & FILE_ATTRIBUTE_REPARSE_POINT) return EntryInfo::Kind::Link;
  return flags & FILE_ATTRIBUTE_DIRECTORY ? EntryInfo::Kind::Directory
                                          : EntryInfo::Kind::File;
}

// The entries of the folder open at `pinned`, whose path is `clean`.
ListResult listPinned(HANDLE pinned, const QString& clean,
                      QVector<EntryInfo>& entries, int maximum) {
  alignas(8) char buffer[64 * 1024];
  FILE_INFO_BY_HANDLE_CLASS request = FileIdBothDirectoryRestartInfo;
  for (;;) {
    if (!GetFileInformationByHandleEx(pinned, request, buffer, sizeof(buffer)))
      return GetLastError() == ERROR_NO_MORE_FILES ? ListResult::Listed
                                                   : ListResult::Failed;
    request            = FileIdBothDirectoryInfo;
    const char* cursor = buffer;
    for (;;) {
      const auto* item = reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(cursor);
      const QString name = QString::fromWCharArray(
          item->FileName, int(item->FileNameLength / sizeof(wchar_t)));
      if (name != "." && name != "..") {
        if (maximum > 0 && entries.size() >= maximum)
          return ListResult::TooMany;
        entries.append({clean, name, kindOf(item->FileAttributes),
                        qint64(item->EndOfFile.QuadPart),
                        modifiedMsOf(item->LastWriteTime),
                        !(item->FileAttributes & FILE_ATTRIBUTE_READONLY)});
      }
      if (item->NextEntryOffset == 0) break;
      cursor += item->NextEntryOffset;
    }
  }
}

}  // namespace

bool processTraverseBypassEnabled() {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return true;
  bool enabled = true;
  LUID wanted{};
  DWORD size = 0;
  if (LookupPrivilegeValueW(nullptr, L"SeChangeNotifyPrivilege", &wanted)) {
    GetTokenInformation(token, TokenPrivileges, nullptr, 0, &size);
    QByteArray bytes(int(size), '\0');
    if (size > 0 && GetTokenInformation(token, TokenPrivileges, bytes.data(),
                                        size, &size)) {
      const auto* held =
          reinterpret_cast<const TOKEN_PRIVILEGES*>(bytes.constData());
      enabled = false;
      for (DWORD index = 0; index < held->PrivilegeCount; ++index) {
        const LUID_AND_ATTRIBUTES& entry = held->Privileges[index];
        if (entry.Luid.LowPart == wanted.LowPart &&
            entry.Luid.HighPart == wanted.HighPart)
          enabled = (entry.Attributes & SE_PRIVILEGE_ENABLED) != 0;
      }
    }
  }
  CloseHandle(token);
  return enabled;
}

#ifdef BUILD_UI_PORT_TESTS
void armContainedNames(ContainedNames names) {
  containedNamesArmed().storeRelease(int(names));
}
#endif

QString storedSpelling(const QString& canonicalPath) {
  const Handle entry(
      CreateFileW(nativeName(canonicalPath).c_str(), FILE_READ_ATTRIBUTES,
                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                  nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
  const QString stored = entry.valid() ? finalPath(entry.get()) : QString();
  if (!stored.isEmpty()) return stored;
  // An entry that cannot be opened still has its short names expanded, and
  // so has one in an AppContainer that refuses the normalized name. There the
  // folders above the grants cannot be listed, so the path may stay as
  // given; the approvals there walk the spelling they are given
  // (walkContained), so no spelling this returns mismatches them.
  std::wstring buffer(32768, L'\0');
  const DWORD length = GetLongPathNameW(nativeName(canonicalPath).c_str(),
                                        buffer.data(), DWORD(buffer.size()));
  if (length == 0 || length >= buffer.size()) return canonicalPath;
  return QDir::fromNativeSeparators(
      QString::fromWCharArray(buffer.data(), int(length)));
}

unsigned long moveFileSettled(const QString& from, const QString& to,
                              unsigned long flags) {
  constexpr int Tries       = 6;
  constexpr DWORD BetweenMs = 40;
  const std::wstring source = nativeName(from);
  const std::wstring target = nativeName(to);
  DWORD error               = ERROR_SUCCESS;
  for (int attempt = 0; attempt < Tries; ++attempt) {
    if (MoveFileExW(source.c_str(), target.c_str(), flags))
      return ERROR_SUCCESS;
    error = GetLastError();
    // A name that is taken refuses a move without replace the same way; it
    // does not pass by waiting.
    const bool passing =
        error == ERROR_SHARING_VIOLATION ||
        (error == ERROR_ACCESS_DENIED &&
         ((flags & MOVEFILE_REPLACE_EXISTING) || !nameTaken(to)));
    if (!passing) return error;
    Sleep(BetweenMs);
  }
  return error;
}

OpenResult openApprovedFile(QFile& file, const QString& path) {
  const QFileInfo target(path);
  const Handle directory =
      pinDirectory(target.absolutePath(), FILE_LIST_DIRECTORY);
  if (!directory.valid()) return OpenResult::Failed;
#ifdef BUILD_UI_PORT_TESTS
  firePathSwap("pinned", path);
#endif
  Handle opened(CreateFileW(nativeName(path).c_str(), GENERIC_READ,
                            FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  if (!opened.valid()) return OpenResult::Failed;
  DWORD flags = 0;
  if (!attributes(opened.get(), flags)) return OpenResult::Failed;
  if (flags & FILE_ATTRIBUTE_REPARSE_POINT)
    redirected("open_file", "reparse_point", path,
               reachedPath(opened.get(), path));
  if ((flags & FILE_ATTRIBUTE_DIRECTORY) ||
      GetFileType(opened.get()) != FILE_TYPE_DISK)
    return OpenResult::NotRegular;
  const QString reached = reachedPath(opened.get(), path);
  if (!sameLocation(reached, path))
    redirected("open_file", "location", path, reached);
  const int descriptor =
      _open_osfhandle(reinterpret_cast<intptr_t>(opened.get()), _O_RDONLY);
  if (descriptor < 0) return OpenResult::Failed;
  opened.take();
  if (!file.open(descriptor, QIODevice::ReadOnly,
                 QFileDevice::AutoCloseHandle)) {
    _close(descriptor);
    return OpenResult::Failed;
  }
  return OpenResult::Opened;
}

PublishResult publishApproved(const QString& staged, const QString& path,
                              bool* flushed) {
  // Windows has no folder flush; NTFS journals the name with the move.
  if (flushed) *flushed = true;
  publishFailure() = QJsonObject();
  const QFileInfo target(path);
  const Handle directory = pinDirectory(target.absolutePath(), FILE_ADD_FILE);
  if (!directory.valid()) {
    notePublishFailure("pin_directory", GetLastError(), path);
    return PublishResult::Failed;
  }
#ifdef BUILD_UI_PORT_TESTS
  firePathSwap("pinned", path);
#endif
  // Without MOVEFILE_REPLACE_EXISTING the move fails when the name exists,
  // and the file system decides that atomically.
  const DWORD error = moveFileSettled(staged, path, 0);
  if (error == ERROR_SUCCESS) return PublishResult::Published;
  notePublishFailure("move", error, path);
  return error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS ||
                 (error == ERROR_ACCESS_DENIED && nameTaken(path))
             ? PublishResult::Exists
             : PublishResult::Failed;
}

bool removeApprovedTree(const QString& directory) {
  const QString clean = QDir::cleanPath(directory);
  QVector<EntryInfo> entries;
  const ListResult listed = listApprovedDirectory(clean, entries);
  if (listed == ListResult::Failed) return !QFileInfo::exists(clean);
  bool removed = true;
  for (const EntryInfo& entry : entries) {
    const QString path = entry.absoluteFilePath();
    if (entry.isDir()) {
      removed = removeApprovedTree(path) && removed;
      continue;
    }
    // DeleteFile refuses a file with the read-only attribute.
    SetFileAttributesW(nativeName(path).c_str(), FILE_ATTRIBUTE_NORMAL);
    removed = (QFile::remove(path) || QDir().rmdir(path)) && removed;
  }
  return QDir().rmdir(clean) && removed;
}

ListResult listApprovedDirectory(const QString& directory,
                                 QVector<EntryInfo>& entries, int maximum) {
  const QString clean = QDir::cleanPath(directory);
  const Handle pinned = pinDirectory(clean, FILE_LIST_DIRECTORY);
  if (!pinned.valid()) return ListResult::Failed;
#ifdef BUILD_UI_PORT_TESTS
  firePathSwap("pinned", clean);
#endif
  return listPinned(pinned.get(), clean, entries, maximum);
}

#else

QString storedSpelling(const QString& canonicalPath) { return canonicalPath; }

OpenResult openApprovedFile(QFile& file, const QString& path) {
  const QFileInfo target(path);
  const int directory = pinDirectory(target.absolutePath());
  if (directory < 0) return OpenResult::Failed;
#ifdef BUILD_UI_PORT_TESTS
  firePathSwap("pinned", path);
#endif
  const int descriptor =
      ::openat(directory, QFile::encodeName(target.fileName()).constData(),
               O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  const int failure = errno;
  ::close(directory);
  if (descriptor < 0) {
    if (failure == ELOOP) redirected("open_file", "link", path);
    return OpenResult::Failed;
  }
  struct stat status{};
  if (fstat(descriptor, &status) != 0 || !S_ISREG(status.st_mode)) {
    ::close(descriptor);
    return OpenResult::NotRegular;
  }
  if (!file.open(descriptor, QIODevice::ReadOnly,
                 QFileDevice::AutoCloseHandle)) {
    ::close(descriptor);
    return OpenResult::Failed;
  }
  return OpenResult::Opened;
}

PublishResult publishApproved(const QString& staged, const QString& path,
                              bool* flushed) {
  publishFailure() = QJsonObject();
  const QFileInfo target(path);
  const int directory = pinDirectory(target.absolutePath());
  if (directory < 0) {
    notePublishFailure("pin_directory", errno, path);
    return PublishResult::Failed;
  }
  const QByteArray name = QFile::encodeName(target.fileName());
#ifdef BUILD_UI_PORT_TESTS
  firePathSwap("pinned", path);
  racingStaged() = staged;
#endif
  const PublishResult result = exclusivePublish(staged, directory, name);
  if (result != PublishResult::Published)
    notePublishFailure("move", errno, path);
  // The folder that received the name, through the descriptor pinned to it.
  if (flushed && result == PublishResult::Published)
    *flushed = flushDescriptor(directory, true);
  ::close(directory);
  return result;
}

bool removeApprovedTree(const QString& directory) {
  const QString clean = QDir::cleanPath(directory);
  const QFileInfo target(clean);
  const int parent = pinDirectory(target.absolutePath());
  if (parent < 0) return !QFileInfo::exists(clean);
  const QByteArray name = QFile::encodeName(target.fileName());
  const int inner = ::openat(parent, name.constData(),
                             O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  bool removed    = inner < 0 && errno == ENOENT;
  if (inner >= 0) {
    removed = emptyFolder(inner, 0);
    ::close(inner);
    removed = removed && unlinkat(parent, name.constData(), AT_REMOVEDIR) == 0;
  }
  ::close(parent);
  return removed;
}

ListResult listApprovedDirectory(const QString& directory,
                                 QVector<EntryInfo>& entries, int maximum) {
  const QString clean = QDir::cleanPath(directory);
  const int pinned    = pinDirectory(clean);
  if (pinned < 0) return ListResult::Failed;
#ifdef BUILD_UI_PORT_TESTS
  firePathSwap("pinned", clean);
#endif
  const ListResult result = readEntries(pinned, clean, entries, maximum);
  ::close(pinned);
  return result;
}

#endif

#ifdef _WIN32

namespace {

bool flushFile(const QString& path) {
  const Handle file(CreateFileW(nativeName(path).c_str(), GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT,
                                nullptr));
  return file.valid() && FlushFileBuffers(file.get());
}

}  // namespace

bool flushTree(const QString& path) {
  const QFileInfo root(path);
  if (!root.isDir()) return flushFile(path);
  QDirIterator files(path, QDir::Files | QDir::Hidden | QDir::System,
                     QDirIterator::Subdirectories);
  while (files.hasNext())
    if (!flushFile(files.next())) return false;
  return true;
}

bool flushDirectory(const QString&) { return true; }

#else

namespace {

bool flushPath(const QString& path, bool directory, bool device) {
  const int descriptor =
      ::open(QFile::encodeName(path).constData(),
             O_RDONLY | O_NOFOLLOW | O_CLOEXEC | (directory ? O_DIRECTORY : 0));
  if (descriptor < 0) return false;
  const bool flushed = flushDescriptor(descriptor, device);
  ::close(descriptor);
  return flushed;
}

}  // namespace

// Every entry is pushed to the device, then one F_FULLFSYNC empties the
// drive's cache for all of them at once.
bool flushTree(const QString& path) {
  const QFileInfo root(path);
  if (root.isSymLink()) return false;
  if (!root.isDir()) return flushPath(path, false, true);
  QDirIterator entries(path,
                       QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot |
                           QDir::Hidden | QDir::System,
                       QDirIterator::Subdirectories);
  while (entries.hasNext()) {
    const QFileInfo entry(entries.next());
    if (entry.isSymLink() || !flushPath(entry.filePath(), entry.isDir(), false))
      return false;
  }
  return flushPath(path, true, true);
}

bool flushDirectory(const QString& directory) {
  return flushPath(directory, true, true);
}

#endif

QString rootPathProblem(const QString& relative, int creating) {
  static const QRegularExpression created("^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$");
  if (relative.isEmpty() || relative.size() > 1024) return "length";
  if (relative.contains('\\') || relative.startsWith('/') ||
      relative.contains(QChar::Null))
    return "separator";
  const QStringList parts = relative.split('/');
  if (parts.size() > 16) return "components";
  for (int index = 0; index < parts.size(); ++index) {
    const QString& part = parts.at(index);
    if (part.isEmpty() || part == "." || part == "..") return "component";
    if (part.startsWith(".groundzero-")) return "reserved";
    if (index >= parts.size() - creating && !created.match(part).hasMatch())
      return "name";
#ifdef _WIN32
    // Windows strips a trailing dot and opens a device for a reserved stem,
    // whatever its extension: a name no Windows program could open again.
    static const QRegularExpression device(
        "^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\\..*)?$",
        QRegularExpression::CaseInsensitiveOption);
    if (index >= parts.size() - creating &&
        (part.endsWith('.') || device.match(part).hasMatch()))
      return "name";
#endif
  }
  return {};
}

#ifdef _WIN32

int openRootDirectory(const QString& root, const QString& relative) {
  HeldFolders::Folder folder = HeldFolders::openRoot(root, relative);
  if (!folder.valid()) return -1;
  // The descriptor owns the handle from here; it is closed with it.
  HeldFolders::Held handle = folder.takeHandle();
  const int descriptor =
      _open_osfhandle(reinterpret_cast<intptr_t>(handle.get()), _O_RDONLY);
  if (descriptor >= 0) handle.take();
  return descriptor;
}

QString storedPathBelow(const QString& root, const QString& relative) {
  const HeldFolders::Folder folder = HeldFolders::openRoot(root, relative);
  const QString clean              = QDir::cleanPath(root);
  if (!folder.valid() || folder.path().size() <= clean.size()) return {};
  // Every component was checked to be the stored name.
  return folder.path().mid(clean.endsWith('/') ? clean.size()
                                               : clean.size() + 1);
}

#else

int openRootDirectory(const QString& root, const QString& relative) {
  int current = ::open(QFile::encodeName(root).constData(),
                       O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (current < 0 || !sameDirectory(descriptorPath(current), root)) {
    if (current >= 0) ::close(current);
    throw Error("root_unavailable",
                "The output root is not the granted directory.");
  }
  QString reached = QDir::cleanPath(root);
  for (const QString& part : relative.split('/', Qt::SkipEmptyParts)) {
    const QByteArray name = QFile::encodeName(part);
    const int next = ::openat(current, name.constData(),
                              O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    struct stat status{};
    const bool link =
        next < 0 &&
        fstatat(current, name.constData(), &status, AT_SYMLINK_NOFOLLOW) == 0 &&
        S_ISLNK(status.st_mode);
    ::close(current);
    if (link) redirected("open_root_component", "link", reached + '/' + part);
    if (next < 0) return -1;
    reached += '/' + part;
    // A case-insensitive volume opens a variant spelling: refuse it.
    const QString opened = descriptorPath(next);
    if (!sameDirectory(opened, reached)) {
      ::close(next);
      redirected("open_root_component", "location", reached, opened);
    }
    current = next;
  }
  return current;
}

QString storedRelativePath(const QString& root, int descriptor) {
  const QStringList parts = descriptorPath(descriptor).split('/');
  const QStringList above = QDir::cleanPath(root).split('/');
  if (parts.size() <= above.size()) return {};
  const auto form = QString::NormalizationForm_C;
  for (int index = 0; index < above.size(); ++index)
    if (parts.at(index).normalized(form) != above.at(index).normalized(form))
      return {};
  return parts.mid(above.size()).join('/');
}

QString storedPathBelow(const QString& root, const QString& relative) {
  const int directory = openRootDirectory(root, relative);
  if (directory < 0) return {};
  const QString stored = storedRelativePath(root, directory);
  ::close(directory);
  return stored;
}

bool identityAt(int directory, const QString& name, FileIdentity* identity) {
  struct stat status{};
  if (::fstatat(directory, QFile::encodeName(name).constData(), &status,
                AT_SYMLINK_NOFOLLOW) != 0)
    return false;
  identity->device = qint64(status.st_dev);
  identity->inode  = qint64(status.st_ino);
  identity->links  = qint64(status.st_nlink);
  identity->size   = qint64(status.st_size);
#ifdef __APPLE__
  identity->modified = qint64(status.st_mtimespec.tv_sec) * 1000000000 +
                       status.st_mtimespec.tv_nsec;
#else
  identity->modified =
      qint64(status.st_mtim.tv_sec) * 1000000000 + status.st_mtim.tv_nsec;
#endif
  identity->regular   = S_ISREG(status.st_mode);
  identity->directory = S_ISDIR(status.st_mode);
  return true;
}

namespace {

void fillIdentity(const struct stat& status, FileIdentity* identity) {
  identity->device = qint64(status.st_dev);
  identity->inode  = qint64(status.st_ino);
  identity->links  = qint64(status.st_nlink);
  identity->size   = qint64(status.st_size);
#ifdef __APPLE__
  identity->modified = qint64(status.st_mtimespec.tv_sec) * 1000000000 +
                       status.st_mtimespec.tv_nsec;
#else
  identity->modified =
      qint64(status.st_mtim.tv_sec) * 1000000000 + status.st_mtim.tv_nsec;
#endif
  identity->regular   = S_ISREG(status.st_mode);
  identity->directory = S_ISDIR(status.st_mode);
}

[[noreturn]] void deniedEntry(const QString& reason, const QString& message) {
  throw Error("path_denied", message, {{"reason", reason}});
}

// The root of `roots` that holds `path`, or empty.
QString holdingRoot(const QString& path, const QStringList& roots) {
  for (const QString& root : roots) {
    const QString clean = QDir::cleanPath(root);
    if (path == clean || path.startsWith(clean + '/')) return clean;
  }
  return {};
}

void requireNoParent(const QString& given) {
  for (const QString& part : given.split('/'))
    if (part == "..")
      deniedEntry("parent_reference",
                  "Name the file without a parent (..) component.");
}

// The given spelling, refused unless it is exactly the approved path.
void requireUnaliased(const QString& given, const QString& approved) {
  const auto form = QString::NormalizationForm_C;
  if (!QDir::isAbsolutePath(given) || given.contains('$') ||
      given.normalized(form) != approved.normalized(form))
    deniedEntry("alias",
                "Name the file by its absolute path as it is stored, with no "
                "alias, '.', repeated separator, link or case variant.");
}

// The next directory of a walk, once lstat says it is no link.
int walkInto(int current, const QByteArray& name) {
  struct stat status{};
  if (::fstatat(current, name.constData(), &status, AT_SYMLINK_NOFOLLOW) != 0)
    throw Error("not_found", "The named path does not exist.");
  if (S_ISLNK(status.st_mode))
    deniedEntry("link", "A component of the path is a symbolic link.");
  if (!S_ISDIR(status.st_mode))
    throw Error("not_found", "A component of the path is not a directory.");
  const int next = ::openat(current, name.constData(),
                            O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (next < 0 && errno == EACCES)
    throw Error("io_error", "A folder of the path cannot be read.");
  struct stat opened{};
  if (next < 0 || ::fstat(next, &opened) != 0 ||
      opened.st_dev != status.st_dev || opened.st_ino != status.st_ino) {
    if (next >= 0) ::close(next);
    deniedEntry("changed",
                "A component of the path changed while it was opened.");
  }
  return next;
}

// The last component, opened without following a link and checked against
// what lstat saw.
int openWalkedEntry(int parent, const QByteArray& name, bool directory,
                    FileIdentity* identity) {
  struct stat walked{};
  if (::fstatat(parent, name.constData(), &walked, AT_SYMLINK_NOFOLLOW) != 0)
    throw Error("not_found", "The named path does not exist.");
  if (S_ISLNK(walked.st_mode))
    deniedEntry("link", "The named path is a symbolic link.");
  if (directory ? !S_ISDIR(walked.st_mode) : !S_ISREG(walked.st_mode))
    throw Error("invalid_asset",
                directory ? "The named path is not a directory."
                          : "The named path is not a regular file.",
                {{"reason", directory ? "not_directory" : "not_regular"}});
  const int flags = O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC |
                    (directory ? O_DIRECTORY : 0);
  const int entry = ::openat(parent, name.constData(), flags);
  if (entry < 0 && errno == EACCES)
    throw Error("io_error", "The named path cannot be read.");
  struct stat opened{};
  if (entry < 0 || ::fstat(entry, &opened) != 0 ||
      opened.st_dev != walked.st_dev || opened.st_ino != walked.st_ino) {
    if (entry >= 0) ::close(entry);
    deniedEntry("changed", "The named path changed while it was opened.");
  }
  if (identity) fillIdentity(opened, identity);
  return entry;
}

}  // namespace

bool identityOf(int descriptor, FileIdentity* identity) {
  struct stat status{};
  if (::fstat(descriptor, &status) != 0) return false;
  fillIdentity(status, identity);
  return true;
}

int openUnaliasedEntry(const QString& given, const QString& approved,
                       const QStringList& roots, bool directory,
                       FileIdentity* identity) {
  requireNoParent(given);
  const QString root = holdingRoot(approved, roots);
  if (root.isEmpty() || root == approved)
    throw Error("path_denied", "The path is outside the allowed roots.");
  int current = ::open(QFile::encodeName(root).constData(),
                       O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  const QString opened = current < 0 ? QString() : descriptorPath(current);
  if (current < 0 || !sameDirectory(opened, root)) {
    if (current >= 0) ::close(current);
    redirected("open_root", current < 0 ? "open_failed" : "location", root,
               opened);
  }
  const QStringList parts =
      approved.mid(root.size() + 1).split('/', Qt::SkipEmptyParts);
  try {
    for (int index = 0; index + 1 < parts.size(); ++index) {
      const int next = walkInto(current, QFile::encodeName(parts.at(index)));
      ::close(current);
      current = next;
    }
#ifdef BUILD_UI_PORT_TESTS
    firePathSwap("pinned", approved);
#endif
    const int entry = openWalkedEntry(current, QFile::encodeName(parts.last()),
                                      directory, identity);
    ::close(current);
    try {
      requireUnaliased(given, approved);
    } catch (...) {
      ::close(entry);
      throw;
    }
    return entry;
  } catch (...) {
    ::close(current);
    throw;
  }
}

int createExclusive(int directory, const QString& name) {
  return ::openat(directory, QFile::encodeName(name).constData(),
                  O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
}

int makeDirectoryAt(int directory, const QString& name) {
  const QByteArray encoded = QFile::encodeName(name);
  if (::mkdirat(directory, encoded.constData(), 0755) != 0) return -1;
  return ::openat(directory, encoded.constData(),
                  O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
}

PublishResult renameBetween(int fromDirectory, const QString& from,
                            int toDirectory, const QString& to) {
  if (exclusiveRename(fromDirectory, QFile::encodeName(from), toDirectory,
                      QFile::encodeName(to)) == 0)
    return PublishResult::Published;
  if (errno == EEXIST) return PublishResult::Exists;
  return refusedForLackOfSupport(errno) ? PublishResult::Unsupported
                                        : PublishResult::Failed;
}

bool fullSync(int descriptor) { return flushDescriptor(descriptor, true); }

#endif

QJsonObject lastPublishFailure() { return publishFailure(); }

QJsonObject lastReplaceFailure() { return replaceFailure(); }

PrivateDirectory::~PrivateDirectory() {
  if (m_remove && m_directory.isValid()) removeApprovedTree(m_directory.path());
}

Error stagedWriteError(const QString& code, const QString& message,
                       const QString& stage, const QString& file,
                       bool published) {
  return Error(code, message,
               {{"stage", stage},
                {"file", file.isEmpty() ? QJsonValue() : QJsonValue(file)},
                {"published", published}});
}

bool writeFaultFires(const Context& context, const char* point) {
#ifdef BUILD_UI_PORT_TESTS
  if (!context.writeFaultArmed(point)) return false;
  if (context.writeFaultMode == "crash") std::_Exit(WriteFaultCrashExitCode);
  if (context.writeFaultMode == "hold")
    std::this_thread::sleep_for(std::chrono::seconds(10));
  return true;
#else
  Q_UNUSED(context);
  Q_UNUSED(point);
  return false;
#endif
}

namespace {

QSet<qint64>& refusedVolumes() {
  static QSet<qint64> volumes;
  return volumes;
}

qint64 volumeOf(const QString& directory) {
#ifdef _WIN32
  Q_UNUSED(directory);
  return -1;
#else
  struct stat info{};
  if (::stat(QFile::encodeName(directory).constData(), &info) != 0) return -1;
  return qint64(info.st_dev);
#endif
}

}  // namespace

bool exclusivePublicationRefused(qint64 volume) {
  return refusedVolumes().contains(volume);
}

void noteExclusivePublicationRefused(qint64 volume) {
  refusedVolumes().insert(volume);
}

void publishStaged(Context& context, const QString& staged, const QString& path,
                   const QString& failureCode, const QString& failureMessage,
                   const QJsonObject& intent) {
  context.markMutationStarted();
  const bool durable = context.writeClass == "publication";
  if (durable) recordPublicationIntent(context, staged, path, intent);
  if (durable &&
      (writeFaultFires(context, "publish:flush") || !flushTree(staged)))
    throw stagedWriteError(failureCode,
                           "Cannot flush the staged output to disk; nothing "
                           "was published.",
                           "flush", QString(), false);
  if (writeFaultFires(context, "publish"))
    throw stagedWriteError(failureCode, failureMessage, "publish", QString(),
                           false);
  bool flushed = true;
  switch (publishApproved(staged, path, durable ? &flushed : nullptr)) {
  case PublishResult::Published:
    break;
  case PublishResult::Unsupported:
    context.resetMutationStarted();
    if (const qint64 volume = volumeOf(QFileInfo(path).absolutePath());
        volume >= 0)
      refusedVolumes().insert(volume);
    throw Error("publication_unsupported",
                "This file system can neither create a name exclusively nor "
                "hard-link a finished file to it, so the output would risk "
                "replacing a file; nothing was written.",
                {{"reason", "exclusive_publication_unavailable"},
                 {"stage", "publish"},
                 {"file", QJsonValue()},
                 {"published", false}});
  case PublishResult::Exists:
  case PublishResult::Failed: {
    Error error = stagedWriteError(failureCode, failureMessage, "publish",
                                   QString(), false);
    // What the system said of the move (lastPublishFailure).
    const QJsonObject failure = lastPublishFailure();
    if (!failure.isEmpty()) error.details.insert("system", failure);
    throw error;
  }
  }
  writeFaultFires(context, "publish:renamed");
  if (!flushed)
    throw stagedWriteError(failureCode,
                           "The output was published but its folder could not "
                           "be flushed to disk.",
                           "flush", QString(), true);
}

#ifdef _WIN32

namespace {

// FileRenameInfoEx and its flags, which the SDK declares only for Windows 10
// 1607 and later targets, and FILE_SUPPORTS_POSIX_UNLINK_RENAME: the volume
// lets a rename replace a file that is still open.
constexpr auto RenameInfoEx = static_cast<FILE_INFO_BY_HANDLE_CLASS>(22);
constexpr DWORD RenameReplaceIfExists   = 0x1;
constexpr DWORD RenamePosixSemantics    = 0x2;
constexpr DWORD VolumePosixUnlinkRename = 0x400;

// Read an open file from its start to its end, writing each byte to `copy`
// when that is open: "sha256:<hex>" of what was read, or empty on a failure.
QString readThrough(HANDLE file, HANDLE copy) {
  LARGE_INTEGER start{};
  if (!SetFilePointerEx(file, start, nullptr, FILE_BEGIN)) return QString();
  QCryptographicHash hash(QCryptographicHash::Sha256);
  std::vector<char> buffer(64 * 1024);
  for (;;) {
    DWORD read = 0;
    if (!ReadFile(file, buffer.data(), DWORD(buffer.size()), &read, nullptr))
      return QString();
    if (read == 0) break;
    for (DWORD done = 0; copy != INVALID_HANDLE_VALUE && done < read;) {
      DWORD wrote = 0;
      if (!WriteFile(copy, buffer.data() + done, read - done, &wrote,
                     nullptr) ||
          wrote == 0)
        return QString();
      done += wrote;
    }
    hash.addData(buffer.data(), int(read));
  }
  return "sha256:" + QString::fromLatin1(hash.result().toHex());
}

// Whether two handles are open on the same file (its volume and file id).
bool sameFile(HANDLE one, HANDLE other) {
  FILE_ID_INFO first{}, second{};
  if (GetFileInformationByHandleEx(one, FileIdInfo, &first, sizeof(first)) &&
      GetFileInformationByHandleEx(other, FileIdInfo, &second, sizeof(second)))
    return first.VolumeSerialNumber == second.VolumeSerialNumber &&
           std::memcmp(&first.FileId, &second.FileId, sizeof(first.FileId)) ==
               0;
  // A file system without 128-bit ids still has the 64-bit index.
  BY_HANDLE_FILE_INFORMATION a{}, b{};
  return GetFileInformationByHandle(one, &a) &&
         GetFileInformationByHandle(other, &b) &&
         a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
         a.nFileIndexHigh == b.nFileIndexHigh &&
         a.nFileIndexLow == b.nFileIndexLow;
}

// Remove a name this call created, through its own handle: the name goes
// when the handle closes, which this does.
void discard(Handle& created) {
  FILE_DISPOSITION_INFO disposition{TRUE};
  SetFileInformationByHandle(created.get(), FileDispositionInfo, &disposition,
                             sizeof(disposition));
  created.release();
}

// Remove a name this call created and has let go of: opened again without
// following a link, and deleted at once with POSIX semantics even when the
// file it names is read-only or held by another program (sharing deletion).
// The classic disposition is the fallback where the volume has no POSIX
// semantics. Best effort: what cannot be removed is left.
void removeCreatedName(const QString& path) {
  Handle name(CreateFileW(
      nativeName(path).c_str(), DELETE | FILE_READ_ATTRIBUTES,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
      nullptr));
  if (!name.valid()) return;
  // FileDispositionInfoEx (21): DELETE | POSIX_SEMANTICS |
  // IGNORE_READONLY_ATTRIBUTE, spelled here as the rename flags are.
  const auto dispositionEx = static_cast<FILE_INFO_BY_HANDLE_CLASS>(21);
  DWORD flags              = 0x1 | 0x2 | 0x10;
  if (!SetFileInformationByHandle(name.get(), dispositionEx, &flags,
                                  sizeof(flags))) {
    FILE_DISPOSITION_INFO disposition{TRUE};
    SetFileInformationByHandle(name.get(), FileDispositionInfo, &disposition,
                               sizeof(disposition));
  }
}

// A flushed copy of an open file under a name that must not exist yet (it is
// never replaced, nor a link at it followed). ERROR_SUCCESS when every byte
// was copied and they hash to `expected`, else the system's error
// (ERROR_INVALID_DATA for bytes that hash otherwise); a failed copy is
// removed.
DWORD copyInto(HANDLE source, const QString& path, const QString& expected) {
  Handle copy(CreateFileW(nativeName(path).c_str(), GENERIC_WRITE | DELETE, 0,
                          nullptr, CREATE_NEW,
                          FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                          nullptr));
  if (!copy.valid()) return GetLastError();
  const QString copied = readThrough(source, copy.get());
  DWORD error = copied.isEmpty() ? GetLastError() : ERROR_INVALID_DATA;
  if (copied == expected) {
    if (FlushFileBuffers(copy.get())) return ERROR_SUCCESS;
    error = GetLastError();
  }
  discard(copy);
  return error == ERROR_SUCCESS ? ERROR_INVALID_DATA : error;
}

// Rename an open file to `path`. `klass` is FileRenameInfo, whose first field
// is the BOOLEAN ReplaceIfExists, or FileRenameInfoEx, whose first field is a
// DWORD of flags; `flags` fills either. ERROR_SUCCESS or the system's error.
DWORD renameOpenFileTo(HANDLE file, const std::wstring& name,
                       FILE_INFO_BY_HANDLE_CLASS klass, DWORD flags) {
  const size_t nameBytes  = name.size() * sizeof(wchar_t);
  const size_t offset     = offsetof(FILE_RENAME_INFO, FileName);
  // Whole 8-byte words keep the HANDLE field aligned; the rest is zero, so
  // the name ends with a terminator.
  std::vector<std::uint64_t> words(
      (offset + nameBytes + sizeof(wchar_t) + 7) / 8, 0);
  char* bytes = reinterpret_cast<char*>(words.data());
  auto* info  = reinterpret_cast<FILE_RENAME_INFO*>(bytes);
  std::memcpy(bytes, &flags, sizeof(flags));
  info->RootDirectory  = nullptr;
  info->FileNameLength = DWORD(nameBytes);
  std::memcpy(bytes + offset, name.data(), nameBytes);
  return SetFileInformationByHandle(file, klass, info,
                                    DWORD(words.size() * sizeof(words[0])))
             ? ERROR_SUCCESS
             : GetLastError();
}

DWORD renameOpenFile(HANDLE file, const QString& path,
                     FILE_INFO_BY_HANDLE_CLASS klass, DWORD flags) {
  return renameOpenFileTo(file, nativeName(path), klass, flags);
}

// An approved file in a pinned folder, opened without following a reparse
// point, then proven to be a regular file at the approved location. Backup
// semantics let a folder or a junction at the name open, so that it is
// reported as what it is. Throws path_denied for a redirect; an invalid
// handle, with the system's error in *error, when it cannot be opened or is
// not a regular disk file (then *error is ERROR_SUCCESS).
Handle openPinnedFile(const QString& path, DWORD access, DWORD share,
                      DWORD* error) {
  Handle opened(CreateFileW(
      nativeName(path).c_str(), access | FILE_READ_ATTRIBUTES, share, nullptr,
      OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
      nullptr));
  *error = opened.valid() ? ERROR_SUCCESS : GetLastError();
  if (!opened.valid()) return Handle();
  DWORD flags = 0;
  if (!attributes(opened.get(), flags)) {
    *error = GetLastError();
    return Handle();
  }
  if (flags & FILE_ATTRIBUTE_REPARSE_POINT)
    redirected("open_file", "reparse_point", path,
               reachedPath(opened.get(), path));
  if ((flags & FILE_ATTRIBUTE_DIRECTORY) ||
      GetFileType(opened.get()) != FILE_TYPE_DISK)
    return Handle();
  const QString reached = reachedPath(opened.get(), path);
  if (!sameLocation(reached, path))
    redirected("open_file", "location", path, reached);
  return opened;
}

// The staged file of a replace, open to be flushed and renamed. A program (a
// scanner, an indexer) that holds the new file for a moment is waited for, as
// moveFileSettled waits. A handle the caller still holds is not waited out: a
// QTemporaryFile keeps its own open after close(), without sharing deletion.
// *error is the system's error of the last attempt (ERROR_SUCCESS for an
// entry that is not a regular file).
Handle openStagedFile(const QString& staged, DWORD* error) {
  for (int attempt = 0;; ++attempt) {
    Handle opened =
        openPinnedFile(staged, GENERIC_WRITE | DELETE, FILE_SHARE_READ, error);
    if (opened.valid() || *error != ERROR_SHARING_VIOLATION || attempt == 5)
      return opened;
    Sleep(40);
  }
}

}  // namespace

// The Windows form of the replace (N-F1). The share mode of the target's
// handle is the lock: it admits readers but no writer, and is refused while
// another program holds the file for writing or without sharing its deletion,
// so neither can happen during the call. The replace is a rename of the staged
// file with POSIX semantics, which the volume allows while the target is open;
// on a volume without them (FAT, exFAT, some network shares) the hold ends
// just before an ordinary replacing rename, as close to the lock as the file
// system allows, which is what an advisory lock gives there too.
ReplaceResult replaceApproved(const QString& staged, const QString& path,
                              const QString& recovery,
                              const QString& expectedSha256) {
  replaceFailure() = QJsonObject();
  constexpr auto Failed = ReplaceResult::Failed;
  const QFileInfo target(path), copy(recovery), source(staged);
  if (QDir::cleanPath(target.absolutePath())
          .compare(QDir::cleanPath(source.absolutePath()),
                   Qt::CaseInsensitive) != 0)
    return noteReplace(Failed, "same_folder", 0, staged);
  const Handle directory = pinDirectory(target.absolutePath(), FILE_ADD_FILE);
  if (!directory.valid())
    return noteReplace(Failed, "pin_directory", GetLastError(),
                       target.absolutePath());
  const Handle recoveryDirectory =
      pinDirectory(copy.absolutePath(), FILE_ADD_FILE);
  if (!recoveryDirectory.valid())
    return noteReplace(Failed, "pin_recovery_directory", GetLastError(),
                       copy.absolutePath());
#ifdef BUILD_UI_PORT_TESTS
  firePathSwap("pinned", path);
#endif
  DWORD error = ERROR_SUCCESS;
  Handle current = openPinnedFile(path, GENERIC_READ | DELETE,
                                  FILE_SHARE_READ | FILE_SHARE_DELETE, &error);
  if (!current.valid()) {
    if (error == ERROR_FILE_NOT_FOUND)
      return noteReplace(ReplaceResult::Missing, "open_target", error, path);
    // Another handle writes to it or does not let it be renamed over.
    if (error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION)
      return noteReplace(ReplaceResult::TargetChanged, "lock_target", error,
                         path);
    return noteReplace(
        Failed, error == ERROR_SUCCESS ? "target_not_regular" : "open_target",
        error, path);
  }
  if (readThrough(current.get(), INVALID_HANDLE_VALUE) != expectedSha256)
    return noteReplace(ReplaceResult::TargetChanged, "hash_target", 0, path);
  // No rename replaces a read-only file: refused before any effect.
  DWORD targetFlags = 0;
  if (!attributes(current.get(), targetFlags))
    return noteReplace(Failed, "open_target", GetLastError(), path);
  if (targetFlags & FILE_ATTRIBUTE_READONLY)
    return noteReplace(Failed, "read_only_target", 0, path);
  // The staged file, held until it is renamed; it is written to disk before
  // the target's name can point at it.
  const Handle replacement = openStagedFile(staged, &error);
  if (!replacement.valid())
    return noteReplace(Failed, "open_staged", error, staged);
  if (!FlushFileBuffers(replacement.get()))
    return noteReplace(Failed, "flush_staged", GetLastError(), staged);
  // The recovery name: a hard link to the held file, which must be the file
  // that was hashed (the link is made by name), or a flushed copy of its
  // bytes where the volume has no hard links.
  bool linked = true;
#ifdef BUILD_UI_PORT_TESTS
  linked = !publishFaults().hardLinkRefused;
#endif
  linked = linked && CreateHardLinkW(nativeName(recovery).c_str(),
                                     nativeName(path).c_str(),
                                     nullptr) != FALSE;
  if (linked) {
    // Read only to compare: a file another program holds without sharing its
    // deletion still opens, so a wrong link is always found and removed.
    bool same = false;
    {
      const Handle kept(CreateFileW(nativeName(recovery).c_str(),
                                    FILE_READ_ATTRIBUTES,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE |
                                        FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING,
                                    FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
      same = kept.valid() && sameFile(kept.get(), current.get());
    }
    if (!same) {
      removeCreatedName(recovery);
      return noteReplace(ReplaceResult::TargetChanged, "recovery_link", 0,
                         recovery);
    }
  } else {
    error = copyInto(current.get(), recovery, expectedSha256);
    if (error != ERROR_SUCCESS)
      return noteReplace(Failed, "recovery_copy", error, recovery);
  }
  // The name must still be the held file just before it is replaced: holding
  // the file lets another program rename it away (the replace needs it shared
  // for deletion) and put another at its name. This narrows that window to
  // the rename itself; the recovery made for it is removed.
  {
    const Handle again(CreateFileW(
        nativeName(path).c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
        nullptr));
    if (!again.valid() || !sameFile(again.get(), current.get())) {
      const DWORD againError = again.valid() ? 0 : GetLastError();
      removeCreatedName(recovery);
      return noteReplace(ReplaceResult::TargetChanged, "recheck_target",
                         againError, path);
    }
  }
  DWORD volumeFlags = 0;
  bool posix =
      GetVolumeInformationByHandleW(current.get(), nullptr, 0, nullptr, nullptr,
                                    &volumeFlags, nullptr, 0) != FALSE &&
      (volumeFlags & VolumePosixUnlinkRename) != 0;
#ifdef BUILD_UI_PORT_TESTS
  if (publishFaults().posixReplaceRefused) posix = false;
#endif
  error = ERROR_NOT_SUPPORTED;
  if (posix)
    error = renameOpenFile(replacement.get(), path, RenameInfoEx,
                           RenameReplaceIfExists | RenamePosixSemantics);
  if (error == ERROR_NOT_SUPPORTED || error == ERROR_INVALID_PARAMETER ||
      error == ERROR_INVALID_FUNCTION) {
    // Without POSIX semantics a rename refuses to replace an open file.
    current.release();
    error = renameOpenFile(replacement.get(), path, FileRenameInfo, TRUE);
  }
  if (error != ERROR_SUCCESS) return noteReplace(Failed, "rename", error, path);
  // The renamed file's data and its new name, through the handle that renamed
  // it (Windows has no folder flush).
  if (!FlushFileBuffers(replacement.get()))
    return noteReplace(Failed, "flush", GetLastError(), path);
  return ReplaceResult::Replaced;
}

// Output roots. The walk holds each folder, without sharing its deletion,
// before it opens the next by its full path, so the prefix the next open goes
// through cannot change: Windows refuses to rename or remove a folder while
// anything inside it is open, and to turn a folder that holds anything into a
// junction.
namespace {

constexpr DWORD FolderAccess =
    FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE;
constexpr DWORD FolderShare = FILE_SHARE_READ | FILE_SHARE_WRITE;
// Opens a folder, and a reparse point as itself.
constexpr DWORD EntryFlags =
    FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS;

// The name its folder stores for the last component of `path`, which may
// differ from it in case or be its long form; empty when it cannot be looked
// up.
QString storedName(const QString& path) {
  const std::wstring name = HeldFolders::systemName(path);
  WIN32_FIND_DATAW found{};
  const HANDLE search = FindFirstFileExW(name.c_str(), FindExInfoBasic, &found,
                                         FindExSearchNameMatch, nullptr, 0);
  if (search == INVALID_HANDLE_VALUE) return QString();
  FindClose(search);
  return QString::fromWCharArray(found.cFileName);
}

// The folder at `path`, held: no reparse point, a folder, where its path
// says. Invalid when it cannot be opened or is not a folder.
HeldFolders::Folder holdFolder(const QString& path, const char* step) {
  const std::wstring name = HeldFolders::systemName(path);
  Handle opened(CreateFileW(name.c_str(), FolderAccess, FolderShare, nullptr,
                            OPEN_EXISTING, EntryFlags, nullptr));
  if (!opened.valid()) return HeldFolders::Folder();
  DWORD flags = 0;
  if (!attributes(opened.get(), flags)) return HeldFolders::Folder();
  if (flags & FILE_ATTRIBUTE_REPARSE_POINT)
    redirected(step, "reparse_point", path, reachedPath(opened.get(), path));
  if (!(flags & FILE_ATTRIBUTE_DIRECTORY)) return HeldFolders::Folder();
  const QString reached = reachedPath(opened.get(), path);
  if (!sameLocation(reached, path)) redirected(step, "location", path, reached);
  return HeldFolders::Folder(std::move(opened), path);
}

bool takenName(const QString& path) {
  return GetFileAttributesW(HeldFolders::systemName(path).c_str()) !=
         INVALID_FILE_ATTRIBUTES;
}

#ifdef BUILD_UI_PORT_TESTS
// Plays the other party at the decisive moment of a rename into a held
// folder: a file appears under the name right before it.
void raceName(const QString& path) {
  if (!publishFaults().racingDestination) return;
  publishFaults().racingDestination = false;
  const std::wstring name           = HeldFolders::systemName(path);
  const Handle created(CreateFileW(
      name.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
      FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  if (!created.valid()) return;
  const char text[] = "other party\n";
  DWORD wrote       = 0;
  WriteFile(created.get(), text, DWORD(sizeof(text) - 1), &wrote, nullptr);
}
#endif

}  // namespace

namespace HeldFolders {

std::wstring systemName(const QString& path) {
  // The prefix is only for an absolute path; the system resolves nothing in
  // the rest of the text.
  const QString absolute =
      QDir::isAbsolutePath(path) ? path : QFileInfo(path).absoluteFilePath();
  const QString native = QDir::toNativeSeparators(QDir::cleanPath(absolute));
  if (native.startsWith("\\\\?\\")) return native.toStdWString();
  if (native.startsWith("\\\\"))
    return ("\\\\?\\UNC\\" + native.mid(2)).toStdWString();
  return ("\\\\?\\" + native).toStdWString();
}

Folder openRoot(const QString& root, const QString& relative) {
  const QString clean     = QDir::cleanPath(root);
  const std::wstring name = systemName(clean);
  Handle opened(CreateFileW(name.c_str(), FolderAccess, FolderShare, nullptr,
                            OPEN_EXISTING, EntryFlags, nullptr));
  DWORD flags = 0;
  if (!opened.valid() || !attributes(opened.get(), flags) ||
      (flags & FILE_ATTRIBUTE_REPARSE_POINT) ||
      !(flags & FILE_ATTRIBUTE_DIRECTORY) ||
      !sameLocation(reachedPath(opened.get(), clean), clean))
    throw Error("root_unavailable",
                "The output root is not the granted directory.");
  Folder current(std::move(opened), clean);
  for (const QString& part : relative.split('/', Qt::SkipEmptyParts)) {
    Folder next = openChild(current, part);
    if (!next.valid()) return Folder();
    current = std::move(next);
  }
  return current;
}

Folder openChild(const Folder& parent, const QString& name) {
  const QString path = parent.pathOf(name);
  Folder child       = holdFolder(path, "open_root_component");
  if (!child.valid()) return child;
  // A case variant or a short name reaches the stored entry, at the same
  // location: refused, as a variant spelling is on a case-insensitive volume
  // elsewhere, so that a path names one entry in one spelling.
  const QString stored = storedName(path);
  if (stored != name)
    redirected("open_root_component", "location", path,
               stored.isEmpty() ? QString() : parent.pathOf(stored));
  return child;
}

Folder makeChild(const Folder& parent, const QString& name,
                 unsigned long* error) {
  const std::wstring made = systemName(parent.pathOf(name));
  if (!CreateDirectoryW(made.c_str(), nullptr)) {
    *error = GetLastError();
    return Folder();
  }
  Folder child = openChild(parent, name);
  *error       = child.valid() ? ERROR_SUCCESS : ERROR_PATH_NOT_FOUND;
  return child;
}

Folder duplicate(const Folder& folder) {
  HANDLE copy = nullptr;
  if (!folder.valid() ||
      !DuplicateHandle(GetCurrentProcess(), folder.handle(),
                       GetCurrentProcess(), &copy, 0, FALSE,
                       DUPLICATE_SAME_ACCESS))
    return Folder();
  return Folder(Held(copy), folder.path());
}

Held openEntry(const Folder& parent, const QString& name, unsigned long access,
               unsigned long share, unsigned long* error) {
  const QString path      = parent.pathOf(name);
  const std::wstring wide = systemName(path);
  Handle opened(CreateFileW(wide.c_str(), access | FILE_READ_ATTRIBUTES, share,
                            nullptr, OPEN_EXISTING, EntryFlags, nullptr));
  if (!opened.valid()) {
    *error = GetLastError();
    return Held();
  }
  // The folder is held, so only a drive letter defined anew meanwhile could
  // have sent the open elsewhere.
  if (!sameLocation(reachedPath(opened.get(), path), path)) {
    *error = ERROR_ACCESS_DENIED;
    return Held();
  }
  *error = ERROR_SUCCESS;
  return opened;
}

bool identityOf(void* handle, Identity* identity) {
  BY_HANDLE_FILE_INFORMATION info{};
  if (!GetFileInformationByHandle(handle, &info)) return false;
  const auto wide = [](DWORD high, DWORD low) {
    return qint64((quint64(high) << 32) | quint64(low));
  };
  identity->volume = qint64(info.dwVolumeSerialNumber);
  identity->index  = wide(info.nFileIndexHigh, info.nFileIndexLow);
  identity->links  = qint64(info.nNumberOfLinks);
  identity->size   = wide(info.nFileSizeHigh, info.nFileSizeLow);
  // 100-nanosecond ticks since 1601.
  identity->modified = (wide(info.ftLastWriteTime.dwHighDateTime,
                             info.ftLastWriteTime.dwLowDateTime) -
                        116444736000000000LL) *
                       100;
  identity->directory = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
  identity->link = (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
  return true;
}

bool removeOpened(void* handle) {
  // FileDispositionInfoEx (21): DELETE | POSIX_SEMANTICS |
  // IGNORE_READONLY_ATTRIBUTE, as removeCreatedName spells it.
  const auto dispositionEx = static_cast<FILE_INFO_BY_HANDLE_CLASS>(21);
  DWORD flags              = 0x1 | 0x2 | 0x10;
  if (SetFileInformationByHandle(handle, dispositionEx, &flags, sizeof(flags)))
    return true;
  FILE_DISPOSITION_INFO disposition{TRUE};
  return SetFileInformationByHandle(handle, FileDispositionInfo, &disposition,
                                    sizeof(disposition)) != FALSE;
}

unsigned long renameHandle(void* handle, const QString& path, bool replace) {
  return renameOpenFileTo(handle, systemName(path), FileRenameInfo,
                          replace ? 1u : 0u);
}

PublishResult renameOpened(void* handle, const Folder& to, const QString& name,
                           unsigned long* error) {
  const QString path = to.pathOf(name);
#ifdef BUILD_UI_PORT_TESTS
  if (publishFaults().exclusiveRenameRefused) {
    *error = ERROR_NOT_SUPPORTED;
    return PublishResult::Unsupported;
  }
  raceName(path);
#endif
  // A rename without replacing fails when the name exists, and the file
  // system decides that atomically. A folder is not renamed while a program
  // (a scanner, an indexer) has anything inside it open: waited for, up to a
  // second, unless the name is taken, which does not pass by waiting.
  DWORD failure = ERROR_SUCCESS;
  for (int attempt = 0; attempt < 25; ++attempt) {
    failure = renameHandle(handle, path, false);
    if (failure == ERROR_SUCCESS ||
        (failure != ERROR_SHARING_VIOLATION &&
         failure != ERROR_ACCESS_DENIED) ||
        takenName(path))
      break;
    Sleep(40);
  }
  *error = failure;
  if (failure == ERROR_SUCCESS) return PublishResult::Published;
  if (failure == ERROR_ALREADY_EXISTS || failure == ERROR_FILE_EXISTS ||
      (failure == ERROR_ACCESS_DENIED && takenName(path)))
    return PublishResult::Exists;
  if (failure == ERROR_NOT_SUPPORTED || failure == ERROR_INVALID_FUNCTION ||
      failure == ERROR_INVALID_PARAMETER)
    return PublishResult::Unsupported;
  return PublishResult::Failed;
}

ListResult list(const Folder& folder, QVector<EntryInfo>& entries,
                int maximum) {
  return folder.valid()
             ? listPinned(folder.handle(), folder.path(), entries, maximum)
             : ListResult::Failed;
}

bool writable(const Folder& folder) {
  DWORD volumeFlags = 0;
  if (GetVolumeInformationByHandleW(folder.handle(), nullptr, 0, nullptr,
                                    nullptr, &volumeFlags, nullptr, 0) &&
      (volumeFlags & FILE_READ_ONLY_VOLUME))
    return false;
  // The access control list decides; the read-only attribute of a folder
  // means nothing to Windows.
  const std::wstring name = systemName(folder.path());
  const Handle probe(CreateFileW(
      name.c_str(), FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY | SYNCHRONIZE,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, EntryFlags, nullptr));
  return probe.valid();
}

int present(const Folder& folder, const QString& name) {
  const std::wstring entry = systemName(folder.pathOf(name));
  if (GetFileAttributesW(entry.c_str()) != INVALID_FILE_ATTRIBUTES) return 1;
  const DWORD error = GetLastError();
  return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? 0
                                                                        : -1;
}

QString fileSystem(const Folder& folder, qint64* volume) {
  DWORD serial                 = 0;
  wchar_t system[MAX_PATH + 1] = {};
  if (!folder.valid() ||
      !GetVolumeInformationByHandleW(folder.handle(), nullptr, 0, &serial,
                                     nullptr, nullptr, system, MAX_PATH + 1))
    return QString();
  *volume = qint64(serial);
  return QString::fromWCharArray(system);
}

}  // namespace HeldFolders

#else

namespace {

class Descriptor final {
  int m_fd;

public:
  explicit Descriptor(int fd) : m_fd(fd) {}
  ~Descriptor() {
    if (m_fd >= 0) ::close(m_fd);
  }
  Descriptor(const Descriptor&)            = delete;
  Descriptor& operator=(const Descriptor&) = delete;
  int get() const { return m_fd; }
  bool valid() const { return m_fd >= 0; }
};

QString sha256Of(int descriptor) {
  QCryptographicHash hash(QCryptographicHash::Sha256);
  char buffer[64 * 1024];
  if (::lseek(descriptor, 0, SEEK_SET) != 0) return QString();
  for (;;) {
    const ssize_t read = ::read(descriptor, buffer, sizeof(buffer));
    if (read < 0) return QString();
    if (read == 0) break;
    hash.addData(buffer, int(read));
  }
  return "sha256:" + QString::fromLatin1(hash.result().toHex());
}

// A copy of an open file under a new name in a pinned directory, flushed.
bool copyTo(int source, int directory, const QString& name) {
  Descriptor target(createExclusive(directory, name));
  if (!target.valid() || ::lseek(source, 0, SEEK_SET) != 0) return false;
  char buffer[64 * 1024];
  for (;;) {
    const ssize_t read = ::read(source, buffer, sizeof(buffer));
    if (read < 0) return false;
    if (read == 0) break;
    for (ssize_t done = 0; done < read;) {
      const ssize_t wrote = ::write(target.get(), buffer + done, read - done);
      if (wrote <= 0) return false;
      done += wrote;
    }
  }
  return flushDescriptor(target.get(), true);
}

}  // namespace

ReplaceResult replaceApproved(const QString& staged, const QString& path,
                              const QString& recovery,
                              const QString& expectedSha256) {
  replaceFailure() = QJsonObject();
  constexpr auto Failed = ReplaceResult::Failed;
  const QFileInfo target(path), copy(recovery), source(staged);
  if (target.absolutePath() != source.absolutePath())
    return noteReplace(Failed, "same_folder", 0, staged);
  Descriptor directory(pinDirectory(target.absolutePath()));
  if (!directory.valid())
    return noteReplace(Failed, "pin_directory", errno, target.absolutePath());
  Descriptor recoveryDirectory(pinDirectory(copy.absolutePath()));
  if (!recoveryDirectory.valid())
    return noteReplace(Failed, "pin_recovery_directory", errno,
                       copy.absolutePath());
#ifdef BUILD_UI_PORT_TESTS
  firePathSwap("pinned", path);
#endif
  const QByteArray name = QFile::encodeName(target.fileName());
  Descriptor current(::openat(directory.get(), name.constData(),
                              O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
  if (!current.valid()) {
    const int error = errno;
    if (error == ELOOP) redirected("open_file", "link", path);
    return noteReplace(error == ENOENT ? ReplaceResult::Missing : Failed,
                       "open_target", error, path);
  }
  struct stat status{};
  if (fstat(current.get(), &status) != 0)
    return noteReplace(Failed, "open_target", errno, path);
  if (!S_ISREG(status.st_mode))
    return noteReplace(Failed, "target_not_regular", 0, path);
  // Another writer that takes the same lock waits; the lock ends with the
  // descriptor.
  if (flock(current.get(), LOCK_EX | LOCK_NB) != 0)
    return noteReplace(ReplaceResult::TargetChanged, "lock_target", errno,
                       path);
  if (sha256Of(current.get()) != expectedSha256)
    return noteReplace(ReplaceResult::TargetChanged, "hash_target", 0, path);
  const QByteArray recoveryName = QFile::encodeName(copy.fileName());
  bool linked = true;
#ifdef BUILD_UI_PORT_TESTS
  linked = !publishFaults().hardLinkRefused;
#endif
  linked = linked &&
           ::linkat(directory.get(), name.constData(), recoveryDirectory.get(),
                    recoveryName.constData(), 0) == 0;
  if (!linked &&
      !copyTo(current.get(), recoveryDirectory.get(), copy.fileName()))
    return noteReplace(Failed, "recovery_copy", errno, recovery);
  // The link is of the name: it must still be the file that was hashed.
  FileIdentity kept;
  if (!identityAt(recoveryDirectory.get(), copy.fileName(), &kept))
    return noteReplace(Failed, linked ? "recovery_link" : "recovery_copy",
                       errno, recovery);
  if (linked && (kept.device != qint64(status.st_dev) ||
                 kept.inode != qint64(status.st_ino))) {
    ::unlinkat(recoveryDirectory.get(), recoveryName.constData(), 0);
    return noteReplace(ReplaceResult::TargetChanged, "recovery_link", 0,
                       recovery);
  }
  if (!fullSync(recoveryDirectory.get()))
    return noteReplace(Failed, "flush", errno, copy.absolutePath());
  if (::renameat(directory.get(),
                 QFile::encodeName(source.fileName()).constData(),
                 directory.get(), name.constData()) != 0)
    return noteReplace(Failed, "rename", errno, path);
  if (!fullSync(directory.get()))
    return noteReplace(Failed, "flush", errno, target.absolutePath());
  return ReplaceResult::Replaced;
}

#endif

}  // namespace GroundzeroAutomation
