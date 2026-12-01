#include "automation.h"
#include "automation_files.h"
#include "automation_ownership.h"
#include "automation_root_publish.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QSet>
#include <QTemporaryDir>

#include <algorithm>
#include <atomic>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#include <qt_windows.h>

#include <io.h>
#include <winioctl.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

void write(const QString& path, const QByteArray& bytes) {
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "Cannot write a fixture");
}

QSet<QString> names(const QVector<EntryInfo>& entries) {
  QSet<QString> result;
  for (const EntryInfo& entry : entries) result.insert(entry.fileName());
  return result;
}

QString sandbox(QTemporaryDir& directory, const QString& name) {
  const QString path = directory.filePath(name);
  require(QDir().mkpath(path), "Cannot create a fixture folder");
  return QFileInfo(path).canonicalFilePath();
}

bool throwsDenied(const std::function<void()>& call) {
  try {
    call();
  } catch (const Error& error) {
    return error.code == "path_denied";
  }
  return false;
}

void checkListing(const QString& root) {
  QTemporaryDir temporary(root + "/files-XXXXXX");
  const QString folder = sandbox(temporary, "list");
  write(folder + "/a.txt", "a");
  QDir().mkpath(folder + "/sub");
  QVector<EntryInfo> entries;
  require(listApprovedDirectory(folder, entries) == ListResult::Listed,
          "A folder must list");
  require(names(entries) == QSet<QString>({"a.txt", "sub"}),
          "A listing holds every entry and no dot entries");
  for (const EntryInfo& entry : entries)
    require(entry.isDir() == (entry.fileName() == "sub") &&
                entry.isFile() == (entry.fileName() == "a.txt") &&
                !entry.isSymLink(),
            "An entry is described by its own kind");
  QVector<EntryInfo> limited;
  require(listApprovedDirectory(folder, limited, 1) == ListResult::TooMany &&
              limited.size() == 1,
          "A listing stops at its bound");
  require(
      listApprovedDirectory(folder + "/missing", limited) == ListResult::Failed,
      "A missing folder does not list");
}

QByteArray contents(const QString& path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QString digestOf(const QByteArray& bytes) {
  return "sha256:" + QString::fromLatin1(QCryptographicHash::hash(
                                             bytes, QCryptographicHash::Sha256)
                                             .toHex());
}

#ifndef _WIN32
void swapFolder(const QString& folder, const QString& target) {
  require(
      QFile::rename(folder, folder + ".kept") && QFile::link(target, folder),
      "Cannot swap a fixture folder");
}

void checkLinks(const QString& root) {
  QTemporaryDir temporary(root + "/files-XXXXXX");
  const QString base    = sandbox(temporary, "links");
  const QString outside = sandbox(temporary, "outside");
  write(base + "/real.txt", "real");
  write(outside + "/secret.txt", "secret");
  require(QFile::link(outside + "/secret.txt", base + "/link.txt"),
          "Cannot link a fixture");
  QVector<EntryInfo> entries;
  require(listApprovedDirectory(base, entries) == ListResult::Listed,
          "A folder with links must list");
  for (const EntryInfo& entry : entries)
    require(entry.isSymLink() == (entry.fileName() == "link.txt") &&
                !(entry.isSymLink() && (entry.isFile() || entry.isDir())),
            "A link is only a link");
  QFile file;
  require(throwsDenied([&] { openApprovedFile(file, base + "/link.txt"); }),
          "A link is never opened");
  require(openApprovedFile(file, base + "/real.txt") == OpenResult::Opened &&
              file.readAll() == "real",
          "A regular file opens");
}

void checkSwaps(const QString& root) {
  QTemporaryDir temporary(root + "/files-XXXXXX");
  const QString base    = sandbox(temporary, "swaps");
  const QString outside = sandbox(temporary, "outside");
  write(outside + "/decoy.txt", "decoy");
  QDir().mkpath(outside + "/deep");
  QDir().mkpath(base + "/inner/deep");
  write(base + "/inner/deep/real.txt", "real");
  QVector<EntryInfo> entries;
  swapFolder(base + "/inner", outside);
  require(
      throwsDenied([&] { listApprovedDirectory(base + "/inner", entries); }),
      "A folder replaced before it is pinned is refused");
  require(throwsDenied(
              [&] { listApprovedDirectory(base + "/inner/deep", entries); }),
          "A folder below a replaced ancestor is refused");
  require(entries.isEmpty(), "A refused listing returns nothing");
  QFile::remove(base + "/inner");
  QFile::rename(base + "/inner.kept", base + "/inner");
#ifdef BUILD_UI_PORT_TESTS
  armPathSwap(base + "/inner/deep", outside, "pinned");
  entries.clear();
  require(listApprovedDirectory(base + "/inner/deep", entries) ==
              ListResult::Listed,
          "A folder swapped after it was pinned still lists");
  require(QFileInfo(base + "/inner/deep.fired").exists(),
          "The swap hook must fire");
  require(names(entries) == QSet<QString>({"real.txt"}),
          "A pinned listing never shows the replacement");
#endif
}

// Watches a destination name while it is published: every look must find it
// absent or complete, never partly written.
class Observer final {
public:
  Observer(const QString& path, qint64 whole) : m_path(path), m_whole(whole) {
    m_thread = std::thread([this] {
      while (!m_stop) {
        const qint64 size =
            QFileInfo(m_path).exists() ? QFileInfo(m_path).size() : -1;
        if (size >= 0 && size != m_whole) m_partial = true;
      }
    });
  }
  ~Observer() { finish(); }
  bool sawPartial() {
    finish();
    return m_partial;
  }

private:
  void finish() {
    m_stop = true;
    if (m_thread.joinable()) m_thread.join();
  }
  QString m_path;
  qint64 m_whole;
  std::atomic<bool> m_stop{false};
  std::atomic<bool> m_partial{false};
  std::thread m_thread;
};

void checkPublicationPrimitives(const QString& root) {
  QTemporaryDir temporary(root + "/files-XXXXXX");
  const QString base = sandbox(temporary, "publish");
  const QByteArray big(8 * 1024 * 1024, 'x');
  const auto stage = [&](const QString& name) {
    write(base + "/" + name, big);
    return base + "/" + name;
  };
  for (const QStringList& faults :
       {QStringList{}, QStringList{"exclusive_rename_refused"}}) {
    armPublishFaults(faults);
    const QString destination = base + "/out-" + QString::number(faults.size());
    Observer observer(destination, big.size());
    require(publishApproved(stage("a-" + QString::number(faults.size())),
                            destination) == PublishResult::Published,
            "A free name is published whichever primitive is available");
    require(!observer.sawPartial(),
            "A destination is never visible partly written");
    require(contents(destination) == big, "The published file is complete");
  }
  armPublishFaults({"racing_destination"});
  require(
      publishApproved(stage("b"), base + "/raced") == PublishResult::Exists &&
          contents(base + "/raced") == "other party\n",
      "A destination created at the last moment is never replaced");
  armPublishFaults({"racing_destination", "exclusive_rename_refused"});
  require(publishApproved(stage("c"), base + "/raced-link") ==
                  PublishResult::Exists &&
              contents(base + "/raced-link") == "other party\n",
          "The hard-link primitive never replaces a destination either");
  armPublishFaults({"exclusive_rename_refused", "hard_link_refused"});
  require(publishApproved(stage("d"), base + "/refused") ==
                  PublishResult::Unsupported &&
              !QFileInfo(base + "/refused").exists(),
          "Without an atomic primitive the publication is refused");
  QDir().mkpath(base + "/folder-staged");
  armPublishFaults({"exclusive_rename_refused"});
  require(publishApproved(base + "/folder-staged", base + "/folder") ==
                  PublishResult::Unsupported &&
              !QFileInfo(base + "/folder").exists(),
          "A folder has no atomic fallback and is refused");
  armPublishFaults({"racing_destination"});
  require(publishApproved(base + "/folder-staged", base + "/folder-raced") ==
                  PublishResult::Exists &&
              QDir(base + "/folder-raced")
                  .entryList(QDir::NoDotAndDotDot)
                  .isEmpty(),
          "A folder created at the last moment is never replaced");
  armPublishFaults({});
}

void checkTreeRemoval(const QString& root) {
  QTemporaryDir temporary(root + "/files-XXXXXX");
  const QString base    = sandbox(temporary, "tree");
  const QString outside = sandbox(temporary, "outside");
  write(outside + "/keep.txt", "keep");
  QDir().mkpath(base + "/staging/a/b");
  write(base + "/staging/a/b/deep.txt", "deep");
  write(base + "/staging/top.txt", "top");
  write(base + "/staging/._top.txt", "companion");
  require(QFile::link(outside, base + "/staging/link"),
          "Cannot link a fixture");
  require(removeApprovedTree(base + "/staging"),
          "A tree with links must be removed");
  require(!QFileInfo(base + "/staging").exists(), "The tree is gone");
  require(contents(outside + "/keep.txt") == "keep",
          "Removing a tree never follows a link out of it");
  require(removeApprovedTree(base + "/staging"),
          "A missing tree counts as removed");
  QDir().mkpath(base + "/swapped/inner");
  write(outside + "/inner-keep.txt", "keep");
  require(QFile::rename(base + "/swapped", base + "/swapped.kept") &&
              QFile::link(outside, base + "/swapped"),
          "Cannot swap a fixture");
  require(throwsDenied([&] { removeApprovedTree(base + "/swapped/inner"); }) ||
              !removeApprovedTree(base + "/swapped/inner"),
          "A redirected tree is refused");
  require(contents(outside + "/inner-keep.txt") == "keep",
          "A redirected removal leaves the target alone");
}

void checkHardLinks(const QString& root) {
  QTemporaryDir temporary(root + "/files-XXXXXX");
  const QString base    = sandbox(temporary, "hard");
  const QString outside = sandbox(temporary, "outside");
  write(outside + "/target.txt", "outside original");
  require(::link(QFile::encodeName(outside + "/target.txt").constData(),
                 QFile::encodeName(base + "/dest.txt").constData()) == 0,
          "Cannot hard link a fixture");
  write(base + "/staged.txt", "replacement");
  require(publishApproved(base + "/staged.txt", base + "/dest.txt") ==
              PublishResult::Exists,
          "A publication never replaces an existing name");
  QFile target(outside + "/target.txt");
  require(target.open(QIODevice::ReadOnly) &&
              target.readAll() == "outside original",
          "A hard link must not let a publication change the file behind it");
  require(publishApproved(base + "/staged.txt", base + "/fresh.txt") ==
                  PublishResult::Published &&
              QFile(base + "/fresh.txt").exists(),
          "A publication to a free name succeeds");
}

// Output-root paths: the grammar, and a walk that never follows a link or a
// case variant of a stored name.
void checkRootWalk(const QString& workspace) {
  require(rootPathProblem("renders/shot-01", 1).isEmpty(),
          "valid path refused");
  for (const QString& bad :
       {QString(), QString("/abs"), QString("a/../b"), QString("a/./b"),
        QString("a\\b"), QString(".groundzero-staging/x"), QString("a//b"),
        QString(QString("c/").repeated(17))})
    require(!rootPathProblem(bad, 0).isEmpty(), "invalid root path admitted");
  require(!rootPathProblem("ok/-dash", 1).isEmpty(),
          "a new name starting with a dash was admitted");
  QTemporaryDir directory(workspace + "/root-walk-XXXXXX");
  const QString root = QFileInfo(directory.path()).canonicalFilePath();
  require(QDir(root).mkpath("Shots/One"), "cannot create the fixture");
  const int reached = openRootDirectory(root, "Shots/One");
  require(reached >= 0, "an existing directory was not reached");
  ::close(reached);
  require(openRootDirectory(root, "Shots/Missing") < 0, "a missing one was");
  require(QFile::link(root + "/Shots", root + "/Linked"), "cannot link");
  bool refused = false;
  try {
    openRootDirectory(root, "Linked/One");
  } catch (const Error& error) {
    refused = error.code == "path_denied";
  }
  require(refused, "a linked component was followed");
  refused = false;
  try {
    const int variant = openRootDirectory(root, "shots/One");
    if (variant >= 0) ::close(variant);
    // A case-sensitive volume has no such name: also not reached.
    refused = variant < 0;
  } catch (const Error& error) {
    refused = error.code == "path_denied";
  }
  require(refused, "a case variant of a stored name was reached");
}
#endif

#ifdef _WIN32
const wchar_t* wide(const QString& path) {
  return reinterpret_cast<const wchar_t*>(path.utf16());
}

// A junction at `path` to the folder `target`, made as mklink /J makes one
// (an unprivileged process may make it, unlike a symbolic link).
void makeJunction(const QString& path, const QString& target) {
  require(QDir().mkpath(path), "Cannot create a junction fixture");
  const QString substitute = "\\??\\" + QDir::toNativeSeparators(target);
  const QString printable  = QDir::toNativeSeparators(target);
  struct Header {
    DWORD tag;
    WORD length;
    WORD reserved;
    WORD substituteOffset;
    WORD substituteLength;
    WORD printOffset;
    WORD printLength;
  };
  static_assert(sizeof(Header) == 16, "REPARSE_DATA_BUFFER mount point header");
  const Header header{IO_REPARSE_TAG_MOUNT_POINT,
                      WORD(8 + (substitute.size() + printable.size() + 2) * 2),
                      0,
                      0,
                      WORD(substitute.size() * 2),
                      WORD((substitute.size() + 1) * 2),
                      WORD(printable.size() * 2)};
  QByteArray data(reinterpret_cast<const char*>(&header), sizeof(header));
  data.append(reinterpret_cast<const char*>(substitute.utf16()),
              substitute.size() * 2);
  data.append(2, '\0');
  data.append(reinterpret_cast<const char*>(printable.utf16()),
              printable.size() * 2);
  data.append(2, '\0');
  const QString native = QDir::toNativeSeparators(path);
  const HANDLE folder  = CreateFileW(
      wide(native), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
      OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
      nullptr);
  require(folder != INVALID_HANDLE_VALUE, "Cannot open a junction fixture");
  DWORD returned  = 0;
  const bool made = DeviceIoControl(folder, FSCTL_SET_REPARSE_POINT,
                                    data.data(), DWORD(data.size()), nullptr,
                                    0, &returned, nullptr) != FALSE;
  CloseHandle(folder);
  require(made, "Cannot make a junction fixture");
}

// Remove a junction itself, never what it points at.
void removeJunction(const QString& path) {
  RemoveDirectoryW(wide(QDir::toNativeSeparators(path)));
}

// Another program's handle on a fixture file.
HANDLE holdFile(const QString& path, DWORD access, DWORD share) {
  const HANDLE held =
      CreateFileW(wide(QDir::toNativeSeparators(path)), access, share, nullptr,
                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  require(held != INVALID_HANDLE_VALUE, "Cannot hold a fixture open");
  return held;
}

// Windows: the share mode of the replace's handle is its lock, a read-only
// target is refused before any effect, and a junction is a link.
void checkReplaceWindows(const QString& base, const QString& outside) {
  const QString staged = base + "/staged.txt";
  write(base + "/held.txt", "held");
  write(staged, "staged");
  const HANDLE writer =
      holdFile(base + "/held.txt", GENERIC_WRITE,
               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
  const ReplaceResult whileWritten =
      replaceApproved(staged, base + "/held.txt", base + "/recovery-held.txt",
                      digestOf("held"));
  CloseHandle(writer);
  require(whileWritten == ReplaceResult::TargetChanged &&
              contents(base + "/held.txt") == "held" &&
              !QFile::exists(base + "/recovery-held.txt") &&
              contents(staged) == "staged",
          "A target another program holds for writing is TargetChanged and "
          "untouched");
  const HANDLE unsharing =
      holdFile(base + "/held.txt", GENERIC_READ, FILE_SHARE_READ);
  const ReplaceResult whileUnshared =
      replaceApproved(staged, base + "/held.txt", base + "/recovery-held.txt",
                      digestOf("held"));
  CloseHandle(unsharing);
  require(whileUnshared == ReplaceResult::TargetChanged &&
              contents(base + "/held.txt") == "held" &&
              !QFile::exists(base + "/recovery-held.txt"),
          "A reader that does not share deletion makes the target "
          "TargetChanged");
  // Replacing a file another program reads needs POSIX rename semantics from
  // the volume (NTFS has them); a volume without them refuses that rename.
  DWORD volumeFlags   = 0;
  const HANDLE folder = CreateFileW(
      wide(QDir::toNativeSeparators(base)), FILE_READ_ATTRIBUTES,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  const bool posixRename =
      folder != INVALID_HANDLE_VALUE &&
      GetVolumeInformationByHandleW(folder, nullptr, 0, nullptr, nullptr,
                                    &volumeFlags, nullptr, 0) != FALSE &&
      (volumeFlags & 0x400) != 0;  // FILE_SUPPORTS_POSIX_UNLINK_RENAME
  if (folder != INVALID_HANDLE_VALUE) CloseHandle(folder);
  if (posixRename) {
    const HANDLE reader =
        holdFile(base + "/held.txt", GENERIC_READ,
                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
    const ReplaceResult whileRead = replaceApproved(
        staged, base + "/held.txt", base + "/recovery-held.txt",
        digestOf("held"));
    CloseHandle(reader);
    require(whileRead == ReplaceResult::Replaced &&
                contents(base + "/held.txt") == "staged" &&
                contents(base + "/recovery-held.txt") == "held" &&
                !QFile::exists(staged),
            "A reader that shares deletion does not stop a replace");
  }

  write(base + "/read-only.txt", "read-only");
  write(staged, "staged");
  require(SetFileAttributesW(
              wide(QDir::toNativeSeparators(base + "/read-only.txt")),
              FILE_ATTRIBUTE_READONLY) != FALSE,
          "Cannot mark a fixture read-only");
  const ReplaceResult readOnly = replaceApproved(
      staged, base + "/read-only.txt", base + "/recovery-read-only.txt",
      digestOf("read-only"));
  SetFileAttributesW(wide(QDir::toNativeSeparators(base + "/read-only.txt")),
                     FILE_ATTRIBUTE_NORMAL);
  require(readOnly == ReplaceResult::Failed &&
              lastReplaceFailure().value("step").toString() ==
                  "read_only_target" &&
              contents(base + "/read-only.txt") == "read-only" &&
              !QFile::exists(base + "/recovery-read-only.txt") &&
              contents(staged) == "staged",
          "A read-only target is refused before any effect");

  // A staged file still held without sharing its deletion, as a
  // QTemporaryFile holds its own after close(), cannot be renamed: refused
  // before any effect, naming the step and the system's error.
  const HANDLE stagedHeld = holdFile(staged, GENERIC_READ | GENERIC_WRITE,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE);
  const ReplaceResult whileStagedHeld = replaceApproved(
      staged, base + "/read-only.txt", base + "/recovery-read-only.txt",
      digestOf("read-only"));
  CloseHandle(stagedHeld);
  const QJsonObject stagedFailure = lastReplaceFailure();
  require(whileStagedHeld == ReplaceResult::Failed &&
              stagedFailure.value("step").toString() == "open_staged" &&
              stagedFailure.value("system_error").toInt() ==
                  ERROR_SHARING_VIOLATION &&
              contents(base + "/read-only.txt") == "read-only" &&
              !QFile::exists(base + "/recovery-read-only.txt") &&
              contents(staged) == "staged",
          "A staged file held without sharing deletion is refused at "
          "open_staged with the system's error, before any effect");

  // The studio palette layout: the recovery in another folder, and names
  // with spaces.
  const QString palettes = base + "/Global Palettes";
  const QString keptFolder =
      base + "/.groundzero-recovery/stamp/Global Palettes";
  require(QDir().mkpath(palettes) && QDir().mkpath(keptFolder),
          "Cannot make the palette folders");
  write(palettes + "/Warm.tpl", "warm");
  write(palettes + "/.gz-stage-1.tpl", "warmer");
  const QString kept = keptFolder + "/Warm.tpl.gzrecovery";
  const ReplaceResult across =
      replaceApproved(palettes + "/.gz-stage-1.tpl", palettes + "/Warm.tpl",
                      kept, digestOf("warm"));
  require(across == ReplaceResult::Replaced &&
              lastReplaceFailure().isEmpty() &&
              contents(palettes + "/Warm.tpl") == "warmer" &&
              contents(kept) == "warm" &&
              !QFile::exists(palettes + "/.gz-stage-1.tpl"),
          "A replace keeps its recovery in another folder");

  // A junction at the target's name, and a junction as its folder.
  makeJunction(base + "/linked.txt", outside);
  const bool namedRefused = throwsDenied([&] {
    replaceApproved(staged, base + "/linked.txt", base + "/recovery-2.txt",
                    digestOf("real"));
  });
  removeJunction(base + "/linked.txt");
  require(namedRefused && contents(outside + "/real.txt") == "real" &&
              !QFile::exists(base + "/recovery-2.txt"),
          "A replace must refuse a target that is a junction");
  write(outside + "/staged.txt", "staged");
  makeJunction(base + "/folder", outside);
  const bool folderRefused = throwsDenied([&] {
    replaceApproved(base + "/folder/staged.txt", base + "/folder/real.txt",
                    base + "/recovery-3.txt", digestOf("real"));
  });
  removeJunction(base + "/folder");
  require(folderRefused && contents(outside + "/real.txt") == "real" &&
              contents(outside + "/staged.txt") == "staged" &&
              !QFile::exists(base + "/recovery-3.txt"),
          "A replace must refuse a target whose folder is a junction");
}

// Output-root paths on Windows: the walk refuses a junction, a case variant
// and a short name of a stored name, holds what it reached in place, and the
// names Windows programs cannot open are not created.
void checkRootWalkWindows(const QString& workspace) {
  for (const QString& bad : {QString("renders/CON"), QString("renders/nul.txt"),
                             QString("renders/shot.")})
    require(!rootPathProblem(bad, 1).isEmpty(),
            "a name Windows cannot open was admitted");
  require(rootPathProblem("CON/shot", 1).isEmpty(),
          "an existing component was held to the names to create");
  QTemporaryDir directory(workspace + "/root-walk-XXXXXX");
  const QString root =
      storedSpelling(QFileInfo(directory.path()).canonicalFilePath());
  require(QDir(root).mkpath("Shots/One") &&
              QDir(root).mkpath("A long folder name/One"),
          "cannot create the fixture");
  const int reached = openRootDirectory(root, "Shots/One");
  require(reached >= 0, "an existing directory was not reached");
  _close(reached);
  require(openRootDirectory(root, "Shots/Missing") < 0, "a missing one was");
  require(
      storedPathBelow(root, "A long folder name/One") == "A long folder name/One",
      "the stored path below the root differs");
  makeJunction(root + "/Linked", root + "/Shots");
  const bool linked = throwsDenied([&] { openRootDirectory(root, "Linked/One"); });
  removeJunction(root + "/Linked");
  require(linked, "a junction component was followed");
  require(throwsDenied([&] { openRootDirectory(root, "shots/One"); }),
          "a case variant of a stored name was reached");
  // An 8.3 name exists only where the volume makes them.
  wchar_t shortName[MAX_PATH] = {};
  const QString longFolder =
      QDir::toNativeSeparators(root + "/A long folder name");
  const DWORD shortLength = GetShortPathNameW(
      reinterpret_cast<const wchar_t*>(longFolder.utf16()), shortName, MAX_PATH);
  const QString shortFolder = QFileInfo(QDir::fromNativeSeparators(
                                            QString::fromWCharArray(
                                                shortName, int(shortLength))))
                                  .fileName();
  if (shortLength > 0 && shortLength < MAX_PATH &&
      shortFolder != "A long folder name")
    require(throwsDenied([&] { openRootDirectory(root, shortFolder + "/One"); }),
            "a short name of a stored name was reached");
  bool unavailable = false;
  try {
    openRootDirectory(root + "/absent", QString());
  } catch (const Error& error) {
    unavailable = error.code == "root_unavailable";
  }
  require(unavailable, "an absent root was not refused as unavailable");
  {
    const HeldFolders::Folder held = HeldFolders::openRoot(root, "Shots/One");
    require(held.valid() && held.path() == root + "/Shots/One",
            "a held folder was not reached at its stored path");
    require(!QDir().rename(root + "/Shots", root + "/Moved"),
            "a folder above a held one was renamed");
  }
  require(QDir().rename(root + "/Shots", root + "/Moved"),
          "a folder no longer held could not be renamed");
}
#endif

// A link at `path` to the folder `target`: a junction on Windows, which an
// unprivileged process may make.
void linkFolder(const QString& path, const QString& target) {
#ifdef _WIN32
  makeJunction(path, target);
#else
  require(QFile::link(target, path), "Cannot link a fixture folder");
#endif
}

void unlinkFolder(const QString& path) {
#ifdef _WIN32
  removeJunction(path);
#else
  QFile::remove(path);
#endif
}

// N-F1: an in-place replace keeps the old bytes, refuses a changed or
// absent target and never follows a link.
void checkReplace(const QString& root) {
  QTemporaryDir temporary(root + "/files-XXXXXX");
  // The spelling the location checks compare (Windows' long names).
  const QString base = storedSpelling(sandbox(temporary, "replace"));
  write(base + "/presets.txt", "old presets");
  write(base + "/staged.txt", "new presets");
  require(replaceApproved(base + "/staged.txt", base + "/presets.txt",
                          base + "/recovery-1.txt",
                          digestOf("other")) == ReplaceResult::TargetChanged &&
              contents(base + "/presets.txt") == "old presets" &&
              !QFile::exists(base + "/recovery-1.txt"),
          "A replace of a changed target must change nothing");
  require(replaceApproved(base + "/staged.txt", base + "/absent.txt",
                          base + "/recovery-1.txt",
                          digestOf("x")) == ReplaceResult::Missing,
          "A replace of an absent target is Missing");
  require(replaceApproved(base + "/staged.txt", base + "/presets.txt",
                          base + "/recovery-1.txt",
                          digestOf("old presets")) == ReplaceResult::Replaced,
          "A replace of the expected target succeeds");
  require(contents(base + "/presets.txt") == "new presets" &&
              contents(base + "/recovery-1.txt") == "old presets" &&
              !QFile::exists(base + "/staged.txt"),
          "A replace must leave the new bytes and a recovery of the old");
  write(base + "/staged.txt", "third");
  require(replaceApproved(base + "/staged.txt", base + "/presets.txt",
                          base + "/recovery-1.txt",
                          digestOf("new presets")) == ReplaceResult::Failed &&
              lastReplaceFailure().value("step").toString() ==
                  "recovery_copy" &&
              !lastReplaceFailure().value("system_error").isNull() &&
              contents(base + "/presets.txt") == "new presets" &&
              contents(base + "/recovery-1.txt") == "old presets" &&
              contents(base + "/staged.txt") == "third",
          "A replace never overwrites an existing recovery name");
  // The copy where no hard link can be made and, on Windows, the replacing
  // rename after the hold where the volume has no POSIX rename.
  const QStringList faults{"hard_link_refused", "posix_replace_refused"};
  for (const QString& fault : faults) {
    const QString target = base + "/" + fault + ".txt";
    write(target, "before " + fault.toUtf8());
    write(base + "/staged.txt", "after " + fault.toUtf8());
    armPublishFaults({fault});
    const ReplaceResult result =
        replaceApproved(base + "/staged.txt", target,
                        base + "/recovery-" + fault + ".txt",
                        digestOf("before " + fault.toUtf8()));
    armPublishFaults({});
    require(result == ReplaceResult::Replaced &&
                contents(target) == "after " + fault.toUtf8() &&
                contents(base + "/recovery-" + fault + ".txt") ==
                    "before " + fault.toUtf8() &&
                !QFile::exists(base + "/staged.txt"),
            "A replace keeps the old bytes and lands the new ones on every "
            "primitive");
  }
  write(base + "/staged.txt", "staged");
  const QString outside = storedSpelling(sandbox(temporary, "elsewhere"));
  write(outside + "/real.txt", "real");
#ifdef _WIN32
  checkReplaceWindows(base, outside);
#else
  require(::symlink(QFile::encodeName(outside + "/real.txt").constData(),
                    QFile::encodeName(base + "/linked.txt").constData()) == 0,
          "Cannot make a link fixture");
  require(throwsDenied([&] {
            replaceApproved(base + "/staged.txt", base + "/linked.txt",
                            base + "/recovery-2.txt", digestOf("real"));
          }) && contents(outside + "/real.txt") == "real",
          "A replace must refuse a target that is a link");
#endif
}

StagedEntry stagedEntry(const QString& tree, const QString& relative) {
  QFile file(tree + '/' + relative);
  require(file.open(QIODevice::ReadOnly), "Cannot read a staged fixture");
  const QByteArray bytes = file.readAll();
  return {relative, bytes.size(),
          QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()};
}

Error publishError(const std::function<void()>& call) {
  try {
    call();
  } catch (const Error& error) {
    return error;
  }
  return Error("none", "The call was not refused.");
}

QStringList entriesOf(const QString& directory) {
  return QDir(directory).entryList(
      QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
      QDir::Name);
}

void checkContainerRecovery(const QString& root) {
  const QString name      = ".groundzero-staging-0123456789abcdef";
  const QString container = root + '/' + name;
  require(QDir().mkpath(container + "/pkg/assets"),
          "Cannot create a container");
  write(container + "/pkg/assets/a.png", "a");
  write(container + "/pkg/extra.txt", "x");
  const QSet<QString> listed{"assets/a.png"};
  {
    OwnershipClaim live;
    require(live.acquire(container), "Cannot claim the container");
    const ContainerCleanup held =
        removeAbandonedContainer(root, QString(), name, "pkg", listed);
    require(held.held && !held.removed &&
                QFileInfo::exists(container + "/pkg/assets/a.png"),
            "a container a live worker holds was touched");
  }
  const ContainerCleanup partial =
      removeAbandonedContainer(root, QString(), name, "pkg", listed);
  require(!partial.removed && !QFileInfo::exists(container + "/pkg/assets") &&
              partial.residue == QStringList({"pkg", "pkg/extra.txt"}),
          "recovery removed an unlisted file or kept a listed one");
  require(QFile::remove(container + "/pkg/extra.txt"), "Cannot clear residue");
  require(
      removeAbandonedContainer(root, QString(), name, "pkg", listed).removed &&
          !QFileInfo::exists(container),
      "an abandoned container stayed");
}

// A published package proven by its manifest, moved aside and removed file by
// file (package.remove), and one with an unlisted file refused.
void checkPackageRemoval(const QString& root,
                         const QVector<StagedEntry>& entries,
                         const std::function<Error(const QString&)>& publish) {
  require(publish("removable").code == "none", "publication failed");
  write(root + "/shots/removable/extra.txt", "x");
  const Error unlisted =
      publishError([&] { verifyPackageFiles(root, "shots/removable", entries); });
  require(unlisted.code == "invalid_package" &&
              unlisted.details.value("reason") == "unlisted_entry",
          "an unlisted file was not refused");
  require(QFile::remove(root + "/shots/removable/extra.txt"),
          "Cannot remove a fixture file");
  const QJsonObject identities =
      verifyPackageFiles(root, "shots/removable", entries);
  require(identities.size() == entries.size(),
          "a listed file has no identity");
  const QString trash = ".groundzero-trash-0123456789abcdef";
  trashPackage(root, "shots/removable", trash);
  require(!QFileInfo::exists(root + "/shots/removable") &&
              QFileInfo(root + "/shots/" + trash).isDir(),
          "the package was not moved aside");
  const TrashCleanup cleanup =
      finishTrash(root, "shots", trash, identities, nullptr);
  require(cleanup.found && cleanup.removed && cleanup.residue.isEmpty() &&
              cleanup.filesRemoved == entries.size() &&
              !QFileInfo::exists(root + "/shots/" + trash),
          "the removal left files or its trash");
}

void checkRootPublication(Context& context) {
  QTemporaryDir directory(context.workspace() + "/root-publish-XXXXXX");
  // The spelling the location checks compare (Windows' long names).
  const QString root    = storedSpelling(sandbox(directory, "root"));
  const QString staged  = sandbox(directory, "staged");
  const QString outside = storedSpelling(sandbox(directory, "outside"));
  require(QDir().mkpath(staged + "/assets") && QDir().mkpath(root + "/shots"),
          "Cannot create the publication fixture");
  write(staged + "/scene.tnz", "scene");
  write(staged + "/assets/a.png", QByteArray(3 * 1024 * 1024 + 7, 'a'));
  const QVector<StagedEntry> entries{stagedEntry(staged, "assets/a.png"),
                                     stagedEntry(staged, "scene.tnz")};
  const auto publish = [&](const QString& parent, const QString& name) {
    return publishError([&] {
      publishToRoot(context, staged, {"renders", root, parent, name}, entries,
                    {}, "package_write_failed");
    });
  };
  require(publish("shots", "pkg").code == "none", "publication failed");
  require(entriesOf(root + "/shots") == QStringList{"pkg"} &&
              stagedEntry(root + "/shots/pkg", "assets/a.png").sha256 ==
                  entries.first().sha256,
          "the published copy differs or its container stayed");
  checkPackageRemoval(root, entries, [&](const QString& name) {
    return publish("shots", name);
  });
  require(entriesOf(root + "/shots") == QStringList{"pkg"},
          "a removal touched another package");
  require(publish("shots", "pkg").code == "already_exists",
          "an existing package was not refused");
  require(publish("absent", "pkg").code == "missing_parent",
          "a missing parent was not refused");
  linkFolder(root + "/linked", outside);
  const Error linked = publish("linked", "pkg");
  unlinkFolder(root + "/linked");
  require(linked.code == "path_denied" && entriesOf(outside).isEmpty(),
          "a parent that is a link was followed");
#ifdef _WIN32
  // Every file must open at its published path; the staging container's
  // longer paths need not.
  const QString deep(std::max(1, 240 - int(root.size())), QLatin1Char('d'));
  require(QDir(root).mkpath(deep), "Cannot create a deep fixture folder");
  const Error tooLong = publish(deep, QString(128, QLatin1Char('n')));
  require(tooLong.code == "path_denied" &&
              tooLong.details.value("reason") == "length" &&
              entriesOf(root + "/" + deep).isEmpty(),
          "a package that Windows could not open was published");
  require(QDir(root).rmdir(deep), "Cannot remove a deep fixture folder");
#endif
  write(staged + "/scene.tnz", "changed");
  const Error changed = publish("shots", "pkg2");
  require(changed.details.value("reason") == "staged_changed" &&
              entriesOf(root + "/shots") == QStringList{"pkg"},
          "a changed staged file was published or left a container");
  checkContainerRecovery(root);
}

// publishToRoot's steps apart: nothing appears under the final name before
// the commit, the copy may run on another thread, and a publication that is
// cancelled or dropped leaves nothing, not even its container.
void checkSteppedPublication(Context& context) {
  QTemporaryDir directory(context.workspace() + "/stepped-publish-XXXXXX");
  const QString root   = storedSpelling(sandbox(directory, "root"));
  const QString staged = sandbox(directory, "staged");
  require(QDir().mkpath(staged) && QDir().mkpath(root + "/shots"),
          "Cannot create the stepped publication fixture");
  write(staged + "/scene.tnz", "scene");
  write(staged + "/a.bin", QByteArray(2 * 1024 * 1024 + 3, 'b'));
  const QVector<StagedEntry> entries{stagedEntry(staged, "a.bin"),
                                     stagedEntry(staged, "scene.tnz")};
  const auto begin = [&](const QString& name) {
    return RootPublication::begin(context, staged,
                                  {"renders", root, "shots", name}, entries, {},
                                  "package_write_failed");
  };
  {
    const auto publication  = begin("stepped");
    const QStringList begun = entriesOf(root + "/shots");
    require(
        begun.size() == 1 && begun.first().startsWith(".groundzero-staging-"),
        "a begun publication made no staging container");
    Error copied("not run", "The copy did not run.");
    std::thread copying(
        [&] { copied = publishError([&] { publication->copy(); }); });
    copying.join();
    require(copied.code == "none" && entriesOf(root + "/shots") == begun,
            "the copy on another thread failed or published early");
    require(publication->commit(context) == "shots/stepped" &&
                stagedEntry(root + "/shots/stepped", "a.bin").sha256 ==
                    entries.first().sha256 &&
                entriesOf(root + "/shots") == QStringList{"stepped"},
            "the commit did not publish the copy and remove its container");
  }
  {
    const auto publication = begin("cancelled");
    publication->cancel();
    const Error error = publishError([&] { publication->copy(); });
    require(error.code == "package_write_failed" &&
                error.details.value("reason") == "cancelled",
            "a cancelled copy was not refused as cancelled");
  }
  require(entriesOf(root + "/shots") == QStringList{"stepped"},
          "a cancelled publication left a container or a package");
  {
    const auto dropped = begin("dropped");
  }
  require(entriesOf(root + "/shots") == QStringList{"stepped"},
          "a begun publication that was dropped left a container");
  require(publishError([&] { begin("stepped"); }).code == "already_exists",
          "a begun publication did not refuse an existing name");
}

#ifdef _WIN32
// As in an AppContainer that refuses every drive letter name of an open file
// (armContainedNames): an approved path is proven by walking it, so a plain
// path lists and opens, and a junction anywhere in it is refused, whether the
// name with its device path answers or not.
void checkContainedWalkWindows(const QString& workspace,
                               ContainedNames mode) {
  QTemporaryDir directory(workspace + "/contained-walk-XXXXXX");
  const QString root =
      storedSpelling(QFileInfo(directory.path()).canonicalFilePath());
  require(QDir(root).mkpath("real/inner") && QDir(root).mkpath("other/inner"),
          "Cannot create the contained walk fixture");
  write(root + "/real/inner/f.txt", "f");
  write(root + "/other/inner/g.txt", "g");
  makeJunction(root + "/linked", root + "/real");
  makeJunction(root + "/real/deep", root + "/other");
  struct Cleanup final {
    QString root;
    ~Cleanup() {
      armContainedNames(ContainedNames::Off);
      removeJunction(root + "/real/deep");
      removeJunction(root + "/linked");
    }
  } cleanup{root};
  armContainedNames(mode);
  QVector<EntryInfo> entries;
  require(listApprovedDirectory(root + "/real/inner", entries) ==
                  ListResult::Listed &&
              names(entries) == QSet<QString>({"f.txt"}),
          "a contained walk did not list a plain folder");
  QFile opened;
  require(openApprovedFile(opened, root + "/real/inner/f.txt") ==
                  OpenResult::Opened &&
              opened.readAll() == "f",
          "a contained walk did not open a plain file");
  opened.close();
  const auto listing = [](const QString& path) {
    return throwsDenied([&] {
      QVector<EntryInfo> listed;
      listApprovedDirectory(path, listed);
    });
  };
  require(listing(root + "/linked"), "a contained walk listed a junction");
  require(listing(root + "/linked/inner"),
          "a contained walk listed through a junction");
  require(listing(root + "/real/deep/inner"),
          "a contained walk listed through a junction below a plain folder");
  require(throwsDenied([&] {
            QFile file;
            openApprovedFile(file, root + "/linked/inner/f.txt");
          }),
          "a contained walk opened a file through a junction");
}
#endif

}  // namespace

void runAutomationFilesTests(Context& context) {
  const QString root = context.workspace();
  checkListing(root);
  checkReplace(root);
#ifdef _WIN32
  checkRootWalkWindows(root);
  checkContainedWalkWindows(root, ContainedNames::DeviceName);
  checkContainedWalkWindows(root, ContainedNames::NoName);
#else
  checkLinks(root);
  checkSwaps(root);
  checkHardLinks(root);
  checkPublicationPrimitives(root);
  checkTreeRemoval(root);
  checkRootWalk(root);
#endif
  checkRootPublication(context);
  checkSteppedPublication(context);
  std::cerr << "automation-files-test: PASS\n";
}

}  // namespace GroundzeroAutomation
