#include "automation_resource_store.h"

#include "automation.h"
#include "automation_files.h"
#include "automation_ownership.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUuid>
#include <QVector>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <qt_windows.h>

#include <fcntl.h>
#include <io.h>
#else
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace GroundzeroAutomation {
namespace {

const char* const UuidPattern =
    "[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}";
const char* const EntryPattern = "[0-9a-f]{64}(?:\\.[a-z0-9]{1,5})?";

bool matches(const QString& pattern, const QString& name) {
  return QRegularExpression("^(?:" + pattern + ")$").match(name).hasMatch();
}

bool validRuntimeName(const QString& name) {
  return matches(QString("runtime_") + UuidPattern, name);
}

}  // namespace

bool isStoreEntryName(const QString& name) {
  static const QRegularExpression pattern(QString("^") + EntryPattern + "$");
  return pattern.match(name).hasMatch();
}

bool isRetiredName(const QString& name) {
  static const QRegularExpression pattern(
      QString("^\\.retired-") + EntryPattern + "-" + UuidPattern + "$");
  return pattern.match(name).hasMatch();
}

QString retiredName(const QString& entry) {
  return ".retired-" + entry + '-' +
         QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QString storeStagingName(const QString& runtime) {
  const QString unique = QUuid::createUuid().toString(QUuid::Id128);
  if (!validRuntimeName(runtime)) return ".staging-" + unique;
  return ".staging-" + runtime.mid(QString("runtime_").size()) + '-' + unique;
}

bool isStoreStagingName(const QString& name, QString* runtime) {
  static const QRegularExpression pattern(QString("^\\.staging-(") +
                                          UuidPattern + ")-[0-9a-f]{32}$");
  const QRegularExpressionMatch match = pattern.match(name);
  if (match.hasMatch() && runtime) *runtime = "runtime_" + match.captured(1);
  return match.hasMatch();
}

#ifdef _WIN32

// ---------------------------------------------------------------------------
// Windows file primitives (automation_resource_store.h).

namespace StoreFiles {
namespace {

constexpr DWORD ShareReadWrite = FILE_SHARE_READ | FILE_SHARE_WRITE;
constexpr DWORD ShareAll       = ShareReadWrite | FILE_SHARE_DELETE;
// Backup semantics let a folder open; a reparse point opens as itself.
constexpr DWORD NoFollow =
    FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS;
// The attributes FileBasicInfo may set.
constexpr DWORD SettableAttributes =
    FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM |
    FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_TEMPORARY | FILE_ATTRIBUTE_OFFLINE |
    FILE_ATTRIBUTE_NOT_CONTENT_INDEXED;

// The name the system is given for an absolute path: its \\?\ form, which
// the system takes literally (the path is clean) and without the MAX_PATH
// limit. A retired name alone is 110 characters, so a store below a workspace
// path of some length holds names a plain path cannot reach.
std::wstring native(const QString& path) {
  const QString clean = QDir::toNativeSeparators(QDir::cleanPath(path));
  if (clean.size() >= 3 && clean.at(0).isLetter() && clean.at(1) == ':' &&
      clean.at(2) == '\\')
    return (QString("\\\\?\\") + clean).toStdWString();
  if (clean.startsWith("\\\\") && !clean.startsWith("\\\\?\\") &&
      !clean.startsWith("\\\\.\\"))
    return (QString("\\\\?\\UNC\\") + clean.mid(2)).toStdWString();
  return clean.toStdWString();
}

// CreateFileW on an existing name, never following a reparse point at it;
// *error is the system's error of a failed open.
HANDLE openRaw(const QString& path, DWORD access, DWORD share, DWORD* error) {
  const std::wstring name = native(path);
  const HANDLE handle =
      CreateFileW(name.c_str(), access | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                  share, nullptr, OPEN_EXISTING, NoFollow, nullptr);
  *error = handle == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
  return handle;
}

bool attributesOf(HANDLE handle, DWORD* attributes) {
  FILE_ATTRIBUTE_TAG_INFO info{};
  if (!GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &info,
                                    sizeof(info)))
    return false;
  *attributes = info.FileAttributes;
  return true;
}

qint64 joined(DWORD high, DWORD low) {
  return qint64((quint64(high) << 32) | quint64(low));
}

bool fillIdentity(HANDLE handle, Identity* identity) {
  BY_HANDLE_FILE_INFORMATION info{};
  if (!GetFileInformationByHandle(handle, &info)) return false;
  const bool link = (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
  const bool folder   = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
  identity->device    = qint64(info.dwVolumeSerialNumber);
  identity->inode     = joined(info.nFileIndexHigh, info.nFileIndexLow);
  identity->links     = qint64(info.nNumberOfLinks);
  identity->size      = joined(info.nFileSizeHigh, info.nFileSizeLow);
  identity->modified  = joined(info.ftLastWriteTime.dwHighDateTime,
                              info.ftLastWriteTime.dwLowDateTime);
  identity->directory = folder && !link;
  identity->regular = !folder && !link && GetFileType(handle) == FILE_TYPE_DISK;
  return true;
}

bool setAttributes(HANDLE handle, DWORD attributes) {
  FILE_BASIC_INFO info{};
  // Zero times are left as they are; zero attributes would be too, so a file
  // that keeps none is given FILE_ATTRIBUTE_NORMAL.
  info.FileAttributes = attributes ? attributes : FILE_ATTRIBUTE_NORMAL;
  return SetFileInformationByHandle(handle, FileBasicInfo, &info,
                                    sizeof(info)) != FALSE;
}

// The name of the handle as GetFinalPathNameByHandleW gives it with `flags`;
// empty, with *error set, when the system refuses it.
QString finalName(HANDLE handle, DWORD flags, DWORD* error) {
  std::wstring buffer(1024, L'\0');
  DWORD length = GetFinalPathNameByHandleW(handle, &buffer[0],
                                           DWORD(buffer.size()), flags);
  if (length >= buffer.size()) {
    buffer.assign(length + 1, L'\0');
    length = GetFinalPathNameByHandleW(handle, &buffer[0], DWORD(buffer.size()),
                                       flags);
  }
  if (length == 0 || length >= buffer.size()) {
    *error = length == 0 ? GetLastError() : DWORD(ERROR_INSUFFICIENT_BUFFER);
    return QString();
  }
  *error = ERROR_SUCCESS;
  return QString::fromWCharArray(buffer.data(), int(length));
}

// A DOS answer of GetFinalPathNameByHandleW spelled as the worker spells paths.
QString dosSpelling(QString text) {
  if (text.startsWith("\\\\?\\UNC\\"))
    text = "\\\\" + text.mid(8);
  else if (text.startsWith("\\\\?\\"))
    text = text.mid(4);
  return QDir::fromNativeSeparators(text);
}

// Remove a name this module created and holds open with DELETE access.
void discard(HANDLE created) {
  FILE_DISPOSITION_INFO disposition{TRUE};
  SetFileInformationByHandle(created, FileDispositionInfo, &disposition,
                             sizeof(disposition));
}

}  // namespace

void Handle::release() {
  if (valid()) CloseHandle(m_handle);
  m_handle = invalid();
}

Handle openEntry(const QString& path, Want want, Found* found,
                 Identity* identity) {
  // Listing a folder is reading a file's data, so a file asked for as a
  // folder (or the reverse) still opens and is reported as the wrong kind.
  const DWORD access =
      want == Want::Folder ? DWORD(FILE_LIST_DIRECTORY) : DWORD(GENERIC_READ);
  DWORD error = ERROR_SUCCESS;
  Handle opened(openRaw(path, access, ShareReadWrite, &error));
  if (!opened.valid()) {
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
      *found = Found::Missing;
    else if (error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION)
      *found = Found::Denied;
    else
      *found = Found::Failed;
    return Handle();
  }
  DWORD attributes = 0;
  Identity read;
  if (!attributesOf(opened.get(), &attributes)) {
    *found = Found::Failed;
    return Handle();
  }
  if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) {
    *found = Found::Link;
    return Handle();
  }
  if (!fillIdentity(opened.get(), &read)) {
    *found = Found::Failed;
    return Handle();
  }
  if (want == Want::Folder ? !read.directory : !read.regular) {
    *found = Found::WrongKind;
    return Handle();
  }
  if (identity) *identity = read;
  *found = Found::Opened;
  return opened;
}

QString locationOf(void* handle) {
  DWORD error = ERROR_SUCCESS;
  QString name =
      finalName(handle, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS, &error);
  // Normalizing walks the folders above the entry and needs bypass traverse
  // checking; without it the name the open reached is the answer, as
  // automation_files.cpp takes it.
  if (name.isEmpty() && error == ERROR_ACCESS_DENIED)
    name = finalName(handle, FILE_NAME_OPENED | VOLUME_NAME_DOS, &error);
  return name.isEmpty() ? QString() : dosSpelling(name);
}

bool sameLocation(const QString& location, const QString& path) {
  return !location.isEmpty() &&
         location.compare(QDir::cleanPath(path), Qt::CaseInsensitive) == 0;
}

Handle pinFolder(const QString& path) {
  Found found   = Found::Failed;
  Handle folder = openEntry(path, Want::Folder, &found);
  if (!folder.valid() || !sameLocation(locationOf(folder.get()), path))
    return Handle();
  return folder;
}

bool isLinkName(const QString& path) {
  const std::wstring name = native(path);
  const DWORD attributes  = GetFileAttributesW(name.c_str());
  return attributes != INVALID_FILE_ATTRIBUTES &&
         (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

bool nameTaken(const QString& path) {
  const std::wstring name = native(path);
  return GetFileAttributesW(name.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool regularIdentity(const QString& path, Identity* identity) {
  DWORD error = ERROR_SUCCESS;
  // Attributes only, sharing everything: a reader never stands in the way of
  // another program.
  const Handle file(openRaw(path, 0, ShareAll, &error));
  DWORD attributes = 0;
  if (!file.valid() || !attributesOf(file.get(), &attributes) ||
      (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
    return false;
  if (!fillIdentity(file.get(), identity) || !identity->regular) return false;
  return sameLocation(locationOf(file.get()), path);
}

QString sha256Of(const QString& path) {
  Found found       = Found::Failed;
  const Handle file = openEntry(path, Want::File, &found);
  if (!file.valid()) return QString();
  QCryptographicHash hash(QCryptographicHash::Sha256);
  std::vector<char> buffer(1 << 20);
  for (;;) {
    DWORD read = 0;
    if (!ReadFile(file.get(), buffer.data(), DWORD(buffer.size()), &read,
                  nullptr))
      return QString();
    if (read == 0) break;
    hash.addData(buffer.data(), int(read));
  }
  return QString::fromLatin1(hash.result().toHex());
}

QString copyHashed(void* source, const QString& target, bool readOnly) {
  const std::wstring name = native(target);
  // CREATE_NEW never opens an existing name, a link at it included.
  Handle out(CreateFileW(
      name.c_str(),
      GENERIC_WRITE | DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, 0,
      nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
      nullptr));
  if (!out.valid())
    throw Error("io_error", "Cannot write the resource store copy.");
  if (!sameLocation(locationOf(out.get()), target)) {
    discard(out.get());
    throw Error("io_error", "Cannot write the resource store copy.");
  }
  LARGE_INTEGER start{};
  if (!SetFilePointerEx(source, start, nullptr, FILE_BEGIN))
    throw Error("io_error", "Cannot write the resource store copy.");
  QCryptographicHash hash(QCryptographicHash::Sha256);
  std::vector<char> buffer(1 << 20);
  for (;;) {
    DWORD read = 0;
    if (!ReadFile(source, buffer.data(), DWORD(buffer.size()), &read, nullptr))
      throw Error("io_error", "Cannot read the resource source.");
    if (read == 0) break;
    hash.addData(buffer.data(), int(read));
    for (DWORD done = 0; done < read;) {
      DWORD wrote = 0;
      if (!WriteFile(out.get(), buffer.data() + done, read - done, &wrote,
                     nullptr) ||
          wrote == 0)
        throw Error("io_error", "Cannot write the resource store copy.");
      done += wrote;
    }
  }
  if (!FlushFileBuffers(out.get()) ||
      (readOnly && !setAttributes(out.get(), FILE_ATTRIBUTE_READONLY)))
    throw Error("io_error", "Cannot finish the resource store copy.");
  return QString::fromLatin1(hash.result().toHex());
}

QString makeFolders(const QString& base, const QString& relative) {
  QString current = QDir::cleanPath(base);
  for (const QString& part : relative.split('/', Qt::SkipEmptyParts)) {
    if (part == ".") continue;
    current += '/' + part;
    const std::wstring name = native(current);
    if (!CreateDirectoryW(name.c_str(), nullptr) &&
        GetLastError() != ERROR_ALREADY_EXISTS)
      return QString();
    if (!pinFolder(current).valid()) return QString();
  }
  return current;
}

namespace {

// The deepest folder a store tree is emptied to. An entry is a few levels deep
// (an EXR sequence, a particle cache with its frames and artwork).
constexpr int MaxTreeDepth = 32;

// Marks the open name for removal, never what a link at it points to:
// FileDispositionInfoEx (21) with DELETE | POSIX_SEMANTICS |
// IGNORE_READONLY_ATTRIBUTE, as automation_files.cpp spells it, removes it at
// once; without it (FAT, older systems) the read-only attribute goes first and
// the name goes when the last handle closes.
void markRemoved(HANDLE entry) {
  const auto dispositionEx = static_cast<FILE_INFO_BY_HANDLE_CLASS>(21);
  DWORD flags              = 0x1 | 0x2 | 0x10;
  if (SetFileInformationByHandle(entry, dispositionEx, &flags, sizeof(flags)))
    return;
  DWORD current = 0;
  if (attributesOf(entry, &current) && (current & FILE_ATTRIBUTE_READONLY))
    setAttributes(
        entry, current & SettableAttributes & ~DWORD(FILE_ATTRIBUTE_READONLY));
  discard(entry);
}

// The names in the open folder, "." and ".." left out, read through the
// handle; false when the folder cannot be listed.
bool listOpenFolder(HANDLE folder, QStringList* names) {
  // 64 KiB, aligned for the records the system writes into it.
  std::vector<std::uint64_t> buffer(8192);
  FILE_INFO_BY_HANDLE_CLASS kind = FileIdBothDirectoryRestartInfo;
  for (;;) {
    if (!GetFileInformationByHandleEx(
            folder, kind, buffer.data(),
            DWORD(buffer.size() * sizeof(buffer.front()))))
      return GetLastError() == ERROR_NO_MORE_FILES;
    kind               = FileIdBothDirectoryInfo;
    const char* record = reinterpret_cast<const char*>(buffer.data());
    for (;;) {
      const auto* info = reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(record);
      const QString name = QString::fromWCharArray(
          info->FileName, int(info->FileNameLength / sizeof(WCHAR)));
      if (name != "." && name != "..") names->append(name);
      if (info->NextEntryOffset == 0) break;
      record += info->NextEntryOffset;
    }
  }
}

// Removes the name `path` without following it: a file or a link itself, or a
// folder after everything under it. Each name is opened through its \\?\ form
// (a retired entry's name alone is 110 characters) without delete sharing, so
// a folder cannot be renamed while it is emptied, and Windows renames no folder
// above an open one: the names below a held folder stay where it is. The folder
// `path` names itself must lie there (depth 0); one below it is reached through
// held folders.
bool removeEntry(const QString& path, int depth) {
  if (depth > MaxTreeDepth) return false;
  DWORD error = ERROR_SUCCESS;
  Handle entry(openRaw(path,
                       DELETE | FILE_WRITE_ATTRIBUTES | FILE_LIST_DIRECTORY,
                       ShareReadWrite, &error));
  if (!entry.valid()) return !nameTaken(path);
  DWORD attributes = 0;
  if (!attributesOf(entry.get(), &attributes)) return false;
  if ((attributes & FILE_ATTRIBUTE_DIRECTORY) &&
      !(attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
    if (depth == 0 && !sameLocation(locationOf(entry.get()), path))
      throw Error("path_denied", "A folder of the resource store was moved.",
                  {{"reason", "redirected"}});
    QStringList names;
    if (!listOpenFolder(entry.get(), &names)) return false;
    bool emptied = true;
    for (const QString& name : names)
      emptied = removeEntry(path + '/' + name, depth + 1) && emptied;
    if (!emptied) return false;
  }
  markRemoved(entry.get());
  entry.release();
  return !nameTaken(path);
}

}  // namespace

bool removeName(const QString& path) {
  return removeEntry(QDir::cleanPath(path), 0);
}

namespace {

// Rename the store name `from` to `to` without replacing anything, through a
// handle on the entry that does not follow a link at its name. The store is
// pinned by the caller, so both names lie in it. A program that holds the
// entry for a moment (a scanner, an indexer, a reader of a folder entry's
// file) is waited for, as moveFileSettled waits. ERROR_SUCCESS or the
// system's error.
DWORD renameInStore(const QString& from, const QString& to) {
  const std::wstring target = native(to);
  const size_t nameBytes    = target.size() * sizeof(wchar_t);
  const size_t offset       = offsetof(FILE_RENAME_INFO, FileName);
  // Whole 8-byte words keep the HANDLE field aligned; the rest is zero, so the
  // name ends with a terminator and ReplaceIfExists is false. The kernel32
  // call refuses a RootDirectory, so the target is a full path.
  std::vector<std::uint64_t> words(
      (offset + nameBytes + sizeof(wchar_t) + 7) / 8, 0);
  char* bytes          = reinterpret_cast<char*>(words.data());
  auto* info           = reinterpret_cast<FILE_RENAME_INFO*>(bytes);
  info->RootDirectory  = nullptr;
  info->FileNameLength = DWORD(nameBytes);
  std::memcpy(bytes + offset, target.data(), nameBytes);
  const std::wstring source = native(from);
  DWORD error               = ERROR_SUCCESS;
  for (int attempt = 0; attempt < 6; ++attempt) {
    if (attempt > 0) Sleep(40);
    const StoreFiles::Handle entry(CreateFileW(
        source.c_str(), DELETE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!entry.valid()) {
      error = GetLastError();
      if (error == ERROR_SHARING_VIOLATION) continue;
      return error;
    }
    if (SetFileInformationByHandle(entry.get(), FileRenameInfo, info,
                                   DWORD(words.size() * sizeof(words[0]))))
      return ERROR_SUCCESS;
    error = GetLastError();
    // A folder with an open file beneath it refuses with access denied.
    if (error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION)
      return error;
  }
  return error;
}

}  // namespace
}  // namespace StoreFiles

bool storeWorkerAlive(const QString& workspace, const QString& runtime) {
  if (!validRuntimeName(runtime)) return true;
  const QString directory = QDir(workspace).filePath(runtime);
  const std::wstring name = StoreFiles::native(directory);
  const DWORD attributes  = GetFileAttributesW(name.c_str());
  if (attributes == INVALID_FILE_ATTRIBUTES) {
    const DWORD error = GetLastError();
    return error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND;
  }
  if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
      !(attributes & FILE_ATTRIBUTE_DIRECTORY))
    return true;
  return !OwnershipClaim::abandoned(directory);
}

// The lock file is opened without delete sharing, so that nobody renames or
// removes it while a worker holds it, and without following a link; the lock
// is the first byte, as the journal locks its own (LockFileEx). A byte lock
// of another handle of this process refuses as one of another process does.
StoreLock::StoreLock(const QString& store, int waitMs) {
  const std::wstring name =
      StoreFiles::native(QDir(store).filePath(StoreLockName));
  StoreFiles::Handle file(CreateFileW(
      name.c_str(), GENERIC_READ | GENERIC_WRITE,
      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
      FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  if (!file.valid()) return;
  FILE_ATTRIBUTE_TAG_INFO tag{};
  if (!GetFileInformationByHandleEx(file.get(), FileAttributeTagInfo, &tag,
                                    sizeof(tag)) ||
      (tag.FileAttributes &
       (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
    return;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(waitMs);
  for (;;) {
    OVERLAPPED overlapped{};
    if (LockFileEx(file.get(),
                   LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0,
                   &overlapped)) {
      const int descriptor =
          _open_osfhandle(reinterpret_cast<intptr_t>(file.get()), _O_RDWR);
      if (descriptor < 0) {
        OVERLAPPED unlock{};
        UnlockFileEx(file.get(), 0, 1, 0, &unlock);
        return;
      }
      // The descriptor owns the handle from here on.
      file.take();
      m_descriptor = descriptor;
      return;
    }
    const DWORD error = GetLastError();
    if (error != ERROR_LOCK_VIOLATION && error != ERROR_IO_PENDING) return;
    if (std::chrono::steady_clock::now() >= deadline) return;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

StoreLock::~StoreLock() {
  if (m_descriptor < 0) return;
  OVERLAPPED overlapped{};
  UnlockFileEx(reinterpret_cast<HANDLE>(_get_osfhandle(m_descriptor)), 0, 1, 0,
               &overlapped);
  _close(m_descriptor);
}

#else

bool storeWorkerAlive(const QString& workspace, const QString& runtime) {
  if (!validRuntimeName(runtime)) return true;
  const QString directory = QDir(workspace).filePath(runtime);
  struct stat status{};
  if (::lstat(QFile::encodeName(directory).constData(), &status) != 0)
    return errno != ENOENT;
  if (!S_ISDIR(status.st_mode)) return true;
  return !OwnershipClaim::abandoned(directory);
}

StoreLock::StoreLock(const QString& store, int waitMs) {
  const int descriptor =
      ::open(QFile::encodeName(QDir(store).filePath(StoreLockName)).constData(),
             O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (descriptor < 0) return;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(waitMs);
  for (;;) {
    if (::flock(descriptor, LOCK_EX | LOCK_NB) == 0) {
      m_descriptor = descriptor;
      return;
    }
    if (errno != EWOULDBLOCK && errno != EINTR) break;
    if (std::chrono::steady_clock::now() >= deadline) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ::close(descriptor);
}

StoreLock::~StoreLock() {
  if (m_descriptor < 0) return;
  ::flock(m_descriptor, LOCK_UN);
  ::close(m_descriptor);
}

#endif

namespace {

constexpr int MaxStoreEntries     = 200000;
constexpr int MaxHoldsFiles       = 4096;
constexpr qint64 MaxHoldsBytes    = 1024 * 1024;
constexpr qint64 MaxManifestBytes = 2 * 1024 * 1024;

bool isInstanceName(const QString& name) { return matches(UuidPattern, name); }

bool isHoldsTemporary(const QString& name) {
  return name.endsWith(".new") && isInstanceName(name.chopped(4));
}

// A removal the sweep owes after it released the lock.
struct Doomed final {
  QString path;
  bool directory = false;
};

QString holdsFilePath(const QString& store, const QString& instance) {
  return QDir(QDir(store).filePath(StoreHoldsName)).filePath(instance);
}

// Puts the written temporary in place of the holds file in one step.
bool replaceHoldsFile(const QString& temporary, const QString& path) {
#ifdef _WIN32
  return moveFileSettled(temporary, path,
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ==
         ERROR_SUCCESS;
#else
  return ::rename(QFile::encodeName(temporary).constData(),
                  QFile::encodeName(path).constData()) == 0;
#endif
}

}  // namespace

bool writeWorkerHolds(const QString& store, const WorkerHolds& holds) {
  const QString path = holdsFilePath(store, holds.instance);
  if (holds.entries.isEmpty()) {
    QFile::remove(path);
    return !QFileInfo::exists(path);
  }
  if (!QDir().mkpath(QFileInfo(path).path())) return false;
  QStringList names = holds.entries.values();
  std::sort(names.begin(), names.end());
  const QByteArray bytes =
      QJsonDocument(QJsonObject{{"runtime", holds.runtime},
                                {"entries", QJsonArray::fromStringList(names)}})
          .toJson(QJsonDocument::Compact);
  const QString temporary = path + ".new";
  QFile file(temporary);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  const bool written = file.write(bytes) == bytes.size() && file.flush();
  file.close();
  if (written && replaceHoldsFile(temporary, path)) return true;
  QFile::remove(temporary);
  return false;
}

namespace {

bool readWorkerHolds(const QString& path, WorkerHolds* holds) {
  QFile file;
  if (openApprovedFile(file, path) != OpenResult::Opened) return false;
  const QByteArray bytes = file.read(MaxHoldsBytes + 1);
  if (bytes.size() > MaxHoldsBytes) return false;
  QJsonParseError error;
  const QJsonDocument document = QJsonDocument::fromJson(bytes, &error);
  if (error.error != QJsonParseError::NoError || !document.isObject())
    return false;
  holds->runtime = document.object().value("runtime").toString();
  for (const QJsonValue& value : document.object().value("entries").toArray()) {
    if (!isStoreEntryName(value.toString())) return false;
    holds->entries.insert(value.toString());
  }
  return true;
}

// The entries every live worker's holds file lists, added to `held`; the
// holds files of dead workers (and the temporary a crashed write left) are
// removed. Empty on success, else why the plan cannot be trusted.
QString workerHolds(const StoreSweep& sweep, QSet<QString>* held) {
  const QString directory = QDir(sweep.store).filePath(StoreHoldsName);
  if (!QFileInfo(directory).isDir()) return {};
  QVector<EntryInfo> files;
  if (listApprovedDirectory(directory, files, MaxHoldsFiles) !=
      ListResult::Listed)
    return "holds_unreadable";
  for (const EntryInfo& file : files) {
    const QString name = file.fileName();
    if (name == sweep.self.instance) continue;
    // Holds files are written under the store lock, which this sweep holds:
    // a temporary here was left by a crash.
    if (isHoldsTemporary(name)) {
      QFile::remove(file.absoluteFilePath());
      continue;
    }
    if (!isInstanceName(name)) continue;
    WorkerHolds other;
    if (!file.isFile() || !readWorkerHolds(file.absoluteFilePath(), &other))
      return "holds_unreadable";
    if (storeWorkerAlive(sweep.workspace, other.runtime))
      held->unite(other.entries);
    else
      QFile::remove(file.absoluteFilePath());
  }
  return {};
}

// The entries one snapshot manifest leaves in the store; false when it cannot
// be read.
bool manifestHolds(const QString& manifest, QSet<QString>* held) {
  QFile file;
  if (openApprovedFile(file, manifest) != OpenResult::Opened) return false;
  const QByteArray bytes = file.read(MaxManifestBytes + 1);
  if (bytes.size() > MaxManifestBytes) return false;
  QJsonParseError error;
  const QJsonDocument document = QJsonDocument::fromJson(bytes, &error);
  if (error.error != QJsonParseError::NoError || !document.isObject())
    return false;
  for (const QJsonValue& value :
       document.object().value("resources").toArray()) {
    const QJsonObject resource = value.toObject();
    const QString entry        = resource.value("entry").toString();
    if (resource.value("location").toString() == "store" &&
        isStoreEntryName(entry))
      held->insert(entry);
  }
  return true;
}

// The entries the render job folders of the workspace read from the store,
// added to `held`: <workspace>/renders/<job>/snapshot/manifest.json, except in
// a folder whose owner is gone (the next worker removes it). Empty on
// success, else why the plan cannot be trusted.
QString jobHolds(const StoreSweep& sweep, QSet<QString>* held) {
  const QString renders = QDir(sweep.workspace).filePath("renders");
  if (!QFileInfo(renders).isDir()) return {};
  QVector<EntryInfo> jobs;
  if (listApprovedDirectory(renders, jobs) != ListResult::Listed)
    return "manifest_unreadable";
  for (const EntryInfo& job : jobs) {
    if (!job.isDir() || OwnershipClaim::abandoned(job.absoluteFilePath()))
      continue;
    const QString manifest = job.absoluteFilePath() + "/snapshot/manifest.json";
    if (QFileInfo::exists(manifest) && !manifestHolds(manifest, held))
      return "manifest_unreadable";
  }
  return {};
}

bool staleStaging(const StoreSweep& sweep, const QString& name) {
  QString owner;
  return isStoreStagingName(name, &owner) && owner != sweep.self.runtime &&
         !storeWorkerAlive(sweep.workspace, owner);
}

#ifdef _WIN32
// Renames the entry `name` away; false, with the entry and the system's error
// in result->kept, when the rename failed for a reason other than the entry
// being gone already. `directory` pins the store, and with it every folder
// above it, for the whole plan.
bool retireEntry(const StoreFiles::Handle& directory, const StoreSweep& sweep,
                 const EntryInfo& entry, StoreSweepResult* result,
                 std::vector<Doomed>* doomed) {
  Q_UNUSED(directory);
  const QString name    = entry.fileName();
  const QString retired = retiredName(name);
  const QString from    = QDir(sweep.store).filePath(name);
  const QString to      = QDir(sweep.store).filePath(retired);
  const DWORD error     = StoreFiles::renameInStore(from, to);
  if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
    return true;
  if (error != ERROR_SUCCESS) {
    result->kept.append(name + " (error " + QString::number(error) + ')');
    return false;
  }
  result->retired.append(name);
  doomed->push_back({to, entry.isDir()});
  return true;
}
#else
// Renames the entry `name` away; false, with the entry and the errno value in
// result->kept, when the rename failed for a reason other than the entry being
// gone already.
bool retireEntry(int directory, const StoreSweep& sweep, const EntryInfo& entry,
                 StoreSweepResult* result, std::vector<Doomed>* doomed) {
  const QString name    = entry.fileName();
  const QString retired = retiredName(name);
  if (::renameat(directory, QFile::encodeName(name).constData(), directory,
                 QFile::encodeName(retired).constData()) != 0) {
    const int error = errno;
    if (error == ENOENT) return true;
    result->kept.append(name + " (error " + QString::number(error) + ')');
    return false;
  }
  result->retired.append(name);
  doomed->push_back({QDir(sweep.store).filePath(retired), entry.isDir()});
  return true;
}
#endif

// Renames every unheld entry of the store away and lists what is left to
// remove. An entry that cannot be renamed keeps its name for the next sweep
// and the plan goes on with the others, so that one entry in use never keeps
// the rest of the store: rename_failed then. Another failure stops the plan;
// the renames made so far stay listed.
QString planRetirement(const StoreSweep& sweep, const QSet<QString>& held,
                       StoreSweepResult* result, std::vector<Doomed>* doomed) {
  QVector<EntryInfo> entries;
  const ListResult listed =
      listApprovedDirectory(sweep.store, entries, MaxStoreEntries);
  if (listed != ListResult::Listed)
    return listed == ListResult::TooMany ? "too_many_entries"
                                         : "store_unreadable";
#ifdef _WIN32
  const StoreFiles::Handle directory = StoreFiles::pinFolder(sweep.store);
  if (!directory.valid()) return "store_unreadable";
#else
  const int directory = ::open(QFile::encodeName(sweep.store).constData(),
                               O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (directory < 0) return "store_unreadable";
  struct Close final {
    int descriptor;
    ~Close() { ::close(descriptor); }
  } closer{directory};
#endif
  bool renamed = true;
  for (const EntryInfo& entry : entries) {
    const QString name = entry.fileName();
    if (isStoreEntryName(name)) {
      if (!held.contains(name) &&
          !retireEntry(directory, sweep, entry, result, doomed))
        renamed = false;
    } else if (isRetiredName(name) || staleStaging(sweep, name)) {
      doomed->push_back({entry.absoluteFilePath(), entry.isDir()});
    }
  }
  return renamed ? QString() : QString("rename_failed");
}

// The plan, under the store lock: this worker's holds written, everything that
// holds an entry read, every unheld entry renamed.
QString planUnderLock(const StoreSweep& sweep, StoreSweepResult* result,
                      std::vector<Doomed>* doomed) {
  result->wroteHolds = writeWorkerHolds(sweep.store, sweep.self);
  if (!result->wroteHolds) return "holds_unwritable";
  QSet<QString> held = sweep.self.entries;
  QString problem    = workerHolds(sweep, &held);
  if (problem.isEmpty()) problem = jobHolds(sweep, &held);
  if (!problem.isEmpty()) return problem;
  return planRetirement(sweep, held, result, doomed);
}

void removeDoomed(const Doomed& doomed) {
#ifdef _WIN32
  // A retired file entry is read-only, which DeleteFile refuses, and a retired
  // name is longer than a plain path below a workspace of some depth reaches:
  // removeName opens every name in its \\?\ form.
  StoreFiles::removeName(doomed.path);
#else
  if (doomed.directory)
    removeApprovedTree(doomed.path);
  else
    QFile::remove(doomed.path);
#endif
}

}  // namespace

StoreSweepResult sweepResourceStore(const StoreSweep& sweep) {
  StoreSweepResult result;
  if (!QFileInfo(sweep.store).isDir()) return result;
  std::vector<Doomed> doomed;
  try {
    const StoreLock lock(sweep.store, sweep.lockWaitMs);
    if (!lock.held()) {
      result.incomplete = "store_busy";
      return result;
    }
    result.incomplete = planUnderLock(sweep, &result, &doomed);
  } catch (const Error& error) {
    result.incomplete = error.code;
  }
  if (!result.retired.isEmpty() && sweep.beforeRemoval && sweep.beforeRemoval())
    return result;
  for (const Doomed& entry : doomed) {
    try {
      removeDoomed(entry);
    } catch (const Error& error) {
      result.incomplete = error.code;
    }
  }
  return result;
}

}  // namespace GroundzeroAutomation
