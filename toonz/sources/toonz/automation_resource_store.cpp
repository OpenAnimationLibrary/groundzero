#include "automation_resource_store.h"

#include "automation.h"
#include "automation_files.h"
#include "automation_ownership.h"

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
#include <thread>
#include <vector>

#ifndef _WIN32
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

bool storeWorkerAlive(const QString& workspace, const QString& runtime) {
#ifdef _WIN32
  Q_UNUSED(workspace);
  Q_UNUSED(runtime);
  return true;
#else
  if (!validRuntimeName(runtime)) return true;
  const QString directory = QDir(workspace).filePath(runtime);
  struct stat status{};
  if (::lstat(QFile::encodeName(directory).constData(), &status) != 0)
    return errno != ENOENT;
  if (!S_ISDIR(status.st_mode)) return true;
  return !OwnershipClaim::abandoned(directory);
#endif
}

#ifdef _WIN32

StoreLock::StoreLock(const QString&, int) {}
StoreLock::~StoreLock() {}

bool writeWorkerHolds(const QString&, const WorkerHolds&) { return true; }

StoreSweepResult sweepResourceStore(const StoreSweep&) { return {}; }

#else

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
  if (written && ::rename(QFile::encodeName(temporary).constData(),
                          QFile::encodeName(path).constData()) == 0)
    return true;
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

// Renames the entry `name` away; false when the rename failed for a reason
// other than the entry being gone already.
bool retireEntry(int directory, const StoreSweep& sweep, const EntryInfo& entry,
                 StoreSweepResult* result, std::vector<Doomed>* doomed) {
  const QString name    = entry.fileName();
  const QString retired = retiredName(name);
  if (::renameat(directory, QFile::encodeName(name).constData(), directory,
                 QFile::encodeName(retired).constData()) != 0)
    return errno == ENOENT;
  result->retired.append(name);
  doomed->push_back({QDir(sweep.store).filePath(retired), entry.isDir()});
  return true;
}

// Renames every unheld entry of the store away and lists what is left to
// remove. Empty on success; on a failure the renames made so far stay listed.
QString planRetirement(const StoreSweep& sweep, const QSet<QString>& held,
                       StoreSweepResult* result, std::vector<Doomed>* doomed) {
  QVector<EntryInfo> entries;
  const ListResult listed =
      listApprovedDirectory(sweep.store, entries, MaxStoreEntries);
  if (listed != ListResult::Listed)
    return listed == ListResult::TooMany ? "too_many_entries"
                                         : "store_unreadable";
  const int directory = ::open(QFile::encodeName(sweep.store).constData(),
                               O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (directory < 0) return "store_unreadable";
  struct Close final {
    int descriptor;
    ~Close() { ::close(descriptor); }
  } closer{directory};
  for (const EntryInfo& entry : entries) {
    const QString name = entry.fileName();
    if (isStoreEntryName(name)) {
      if (!held.contains(name) &&
          !retireEntry(directory, sweep, entry, result, doomed))
        return "rename_failed";
    } else if (isRetiredName(name) || staleStaging(sweep, name)) {
      doomed->push_back({entry.absoluteFilePath(), entry.isDir()});
    }
  }
  return {};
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
  if (doomed.directory)
    removeApprovedTree(doomed.path);
  else
    QFile::remove(doomed.path);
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

#endif

}  // namespace GroundzeroAutomation
