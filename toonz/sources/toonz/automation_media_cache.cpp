#include "automation_media_cache.h"

#include "automation_files.h"

#include <QByteArray>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QSysInfo>
#include <QVector>

#include <algorithm>
#include <cerrno>
#include <cmath>
#ifdef _WIN32
#include <windows.h>
#else
#include <csignal>
#include <unistd.h>
#endif

namespace GroundzeroAutomation {
namespace {

constexpr int MaxGenerations      = 4096;
constexpr qint64 MaxFiles         = 200000;
constexpr qint64 SizingMilliseconds = 30000;
constexpr int MaxFolderEntries    = 200000;
constexpr int MaxRootEntries      = 16384;
constexpr int MaxWouldRemoveShown = 256;
constexpr int MaxRetirementsShown = 64;
constexpr int MaxForeignShown     = 16;
constexpr int MaxDepth            = 64;
constexpr qint64 MaxPolicyBytes   = 4096;
constexpr qint64 MaxLockBytes     = 1024;
constexpr double MaxTargetBytes   = 9007199254740991.0;

// Whose lock file this is. The preview reads the file QLockFile wrote and
// never takes the lock: a held lock and an unreadable one both mean a reader.
enum class Holder { Alive, Dead, Foreign, Unknown };

struct Retired final {
  QString name;
  qint64 bytes = 0;
  bool held    = false;
};

struct Generation final {
  QString name;
  QString directory;
  bool complete        = true;
  qint64 bytes         = 0;
  qint64 accessedMs    = 0;
  QString lease        = "none";
  // A lease the native cleaner could not take: it never removes the generation.
  bool active() const { return lease == "active" || lease == "foreign_host"; }
};

struct Removal final {
  QString kind;
  QString folder;
  qint64 bytes      = 0;
  qint64 accessedMs = -1;
};

// What the root holds, sorted into the kinds the native cache writes.
struct Root final {
  QString path;
  QVector<EntryInfo> generations;
  QVector<EntryInfo> retired;
  QHash<QString, QVector<EntryInfo>> locks;  // lease and .lock files by generation
  QHash<QString, EntryInfo> files;           // the other files by name
  int foreign = 0;
  QStringList foreignSample;
};

struct Scan final {
  QVector<Generation> generations;  // in the native trim order
  QVector<Retired> retirements;
  QString gate        = "free";
  qint64 budget       = 0;
  bool complete       = true;
  QStringList reasons;
  int foreign = 0;
  QStringList foreignSample;

  void incomplete(const QString& reason) {
    complete = false;
    if (!reasons.contains(reason)) reasons.append(reason);
  }
};

bool processAlive(qint64 pid) {
  if (pid <= 0) return false;
#ifdef _WIN32
  const HANDLE process =
      OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
  if (!process) return GetLastError() == ERROR_ACCESS_DENIED;
  DWORD code = 0;
  const bool running =
      GetExitCodeProcess(process, &code) && code == STILL_ACTIVE;
  CloseHandle(process);
  return running;
#else
  return ::kill(pid_t(pid), 0) == 0 || errno == EPERM;
#endif
}

// QLockFile's content: process id, application, host, host id, boot id, one
// per line. A lock of another host is never stale, a lock of an earlier boot
// always is, and a local one is as old as its process.
Holder holderOf(const QString& path, const EntryInfo& entry) {
  if (entry.isSymLink()) return Holder::Alive;
  QFile file;
  if (openApprovedFile(file, path) != OpenResult::Opened) return Holder::Unknown;
  const QStringList lines =
      QString::fromUtf8(file.read(MaxLockBytes)).split('\n');
  bool valid       = false;
  const qint64 pid = lines.value(0).toLongLong(&valid);
  if (!valid) return Holder::Unknown;
  const QString host = lines.value(2);
  if (!host.isEmpty() && host != QSysInfo::machineHostName())
    return Holder::Foreign;
  const QString boot    = lines.value(4);
  const QString current = QString::fromLatin1(QSysInfo::bootUniqueId());
  if (!boot.isEmpty() && !current.isEmpty() && boot != current)
    return Holder::Dead;
  return processAlive(pid) ? Holder::Alive : Holder::Dead;
}

// The capture groups of `pattern` in `name`, or none when it does not match.
bool matches(const QRegularExpression& pattern, const QString& name,
             QString* first = nullptr, QString* second = nullptr) {
  const QRegularExpressionMatch match = pattern.match(name);
  if (!match.hasMatch()) return false;
  if (first) *first = match.captured(1);
  if (second) *second = match.captured(2);
  return true;
}

bool isGeneration(const QString& name) {
  static const QRegularExpression frames(
      "^import-v2-[0-9a-f]{64}\\.frames$");
  static const QRegularExpression partial(
      "^import-v2-[0-9a-f]{64}\\.partial-[A-Za-z0-9]{6}$");
  return matches(frames, name) || matches(partial, name);
}

bool isRetired(const QString& name) {
  static const QRegularExpression retired(
      "^\\.retired-import-v2-[0-9a-f]{64}-[0-9a-f-]{36}$");
  return matches(retired, name);
}

// The generation a .frames or .partial folder belongs to.
QString generationOf(const QString& directory) {
  static const QRegularExpression folder(
      "^(import-v2-[0-9a-f]{64})\\.(?:frames|partial-[A-Za-z0-9]{6})$");
  QString name;
  matches(folder, directory, &name);
  return name;
}

bool isLock(const QString& name, QString* owner) {
  static const QRegularExpression lock(
      "^(import-v2-[0-9a-f]{64})\\.(lock|lease-.+)$");
  return matches(lock, name, owner);
}

bool nativeFile(const QString& name) {
  static const QRegularExpression generationFile(
      "^import-v2-[0-9a-f]{64}\\.(txt|access)$");
  static const QRegularExpression removeLock(
      "^\\.retired-import-v2-[0-9a-f]{64}-[0-9a-f-]{36}\\.remove-lock$");
  return name == ".policy.json" || name == ".manage.lock" ||
         name == ".cleanup.lock" || matches(generationFile, name) ||
         matches(removeLock, name);
}

// Sorts one entry of the root; anything the native cache never writes is
// counted and named, never sized.
void sortEntry(const EntryInfo& entry, Root& root) {
  const QString name = entry.fileName();
  QString owner;
  if (entry.isDir() && isGeneration(name)) {
    root.generations.append(entry);
  } else if (entry.isDir() && isRetired(name)) {
    root.retired.append(entry);
  } else if (isLock(name, &owner)) {
    root.locks[owner].append(entry);
  } else if (nativeFile(name)) {
    root.files.insert(name, entry);
  } else {
    ++root.foreign;
    if (root.foreignSample.size() < MaxForeignShown)
      root.foreignSample.append(name.left(128));
  }
}

// The bytes under a folder as the native cache counts them: regular files at
// any depth, links never followed, within the file and time bounds.
class Sizer final {
public:
  explicit Sizer(Scan& scan) : m_scan(scan) { m_timer.start(); }

  qint64 tree(const QString& directory, int depth) {
    if (stopped() || depth > MaxDepth) return 0;
    QVector<EntryInfo> entries;
    const ListResult listed =
        listApprovedDirectory(directory, entries, MaxFolderEntries);
    if (listed != ListResult::Listed) {
      m_scan.incomplete(listed == ListResult::TooMany ? "files"
                                                      : "unreadable_folder");
      return 0;
    }
    m_files += entries.size();
    qint64 total = 0;
    for (const EntryInfo& entry : entries) {
      if (entry.isFile())
        total += entry.size();
      else if (entry.isDir())
        total += tree(directory + '/' + entry.fileName(), depth + 1);
    }
    return total;
  }

private:
  bool stopped() {
    if (m_stopped) return true;
    if (m_files > MaxFiles) {
      m_scan.incomplete("files");
      m_stopped = true;
    } else if (m_timer.elapsed() > SizingMilliseconds) {
      m_scan.incomplete("time");
      m_stopped = true;
    }
    return m_stopped;
  }

  Scan& m_scan;
  QElapsedTimer m_timer;
  qint64 m_files = 0;
  bool m_stopped = false;
};

// The strongest claim any lease file of a generation makes.
QString leaseOf(const Root& root, const QString& name) {
  QString state = "none";
  for (const EntryInfo& lock : root.locks.value(name)) {
    const Holder holder = holderOf(root.path + '/' + lock.fileName(), lock);
    if (holder == Holder::Alive || holder == Holder::Unknown) return "active";
    if (holder == Holder::Foreign)
      state = "foreign_host";
    else if (state == "none")
      state = "stale";
  }
  return state;
}

qint64 sizeOfFile(const Root& root, const QString& name) {
  const auto found = root.files.constFind(name);
  return found != root.files.constEnd() && found->isFile() ? found->size() : 0;
}

Generation describe(const Root& root, Sizer& sizer, const EntryInfo& folder) {
  Generation generation;
  generation.directory = folder.fileName();
  generation.complete  = generation.directory.endsWith(".frames");
  generation.name      = generationOf(generation.directory);
  generation.bytes     = sizer.tree(root.path + '/' + generation.directory, 0);
  if (generation.complete)
    generation.bytes += sizeOfFile(root, generation.name + ".txt");
  const auto access = root.files.constFind(generation.name + ".access");
  const bool marked = access != root.files.constEnd() && access->isFile();
  generation.accessedMs =
      (marked ? access->lastModified() : folder.lastModified())
          .toMSecsSinceEpoch();
  generation.lease = leaseOf(root, generation.name);
  return generation;
}

Retired describeRetired(const Root& root, Sizer& sizer, const EntryInfo& folder) {
  Retired retired;
  retired.name  = folder.fileName();
  retired.bytes = sizer.tree(root.path + '/' + retired.name, 0);
  const auto lock = root.files.constFind(retired.name + ".remove-lock");
  retired.held =
      lock != root.files.constEnd() &&
      holderOf(root.path + '/' + lock->fileName(), *lock) != Holder::Dead;
  return retired;
}

QString gateOf(const Root& root) {
  const auto gate = root.files.constFind(".manage.lock");
  if (gate == root.files.constEnd()) return "free";
  return holderOf(root.path + "/.manage.lock", *gate) == Holder::Dead ? "stale"
                                                                       : "held";
}

// The budget of .policy.json as MediaCache::budget reads it; zero for none.
qint64 policyBudget(const Root& root) {
  const auto found = root.files.constFind(".policy.json");
  if (found == root.files.constEnd() || !found->isFile()) return 0;
  QFile file;
  if (openApprovedFile(file, root.path + "/.policy.json") != OpenResult::Opened)
    return 0;
  const QByteArray bytes = file.read(MaxPolicyBytes + 1);
  if (bytes.size() > MaxPolicyBytes) return 0;
  bool valid = false;
  const qint64 value = QJsonDocument::fromJson(bytes)
                           .object()
                           .value("budgetBytes")
                           .toString()
                           .toLongLong(&valid);
  return valid && value > 0 ? value : 0;
}

QVector<EntryInfo> rootEntries(const QString& directory) {
  const QFileInfo info(directory);
  if (!info.exists())
    throw Error("not_found", "The cache folder does not exist.",
                {{"path", directory}});
  if (!info.isDir())
    throw Error("invalid_path", "The cache folder is not a directory.",
                {{"path", directory}});
  QVector<EntryInfo> entries;
  const ListResult listed =
      listApprovedDirectory(directory, entries, MaxRootEntries);
  if (listed == ListResult::TooMany)
    throw Error("resource_limit", "The cache folder holds too many entries.",
                {{"limit", "directory_entries"}, {"maximum", MaxRootEntries}});
  if (listed == ListResult::Failed)
    throw Error("io_error", "Cannot list the cache folder.",
                {{"path", directory}});
  return entries;
}

// MediaCache::trim sorts by last access, then by name.
void sortLikeTrim(QVector<Generation>& generations) {
  std::sort(generations.begin(), generations.end(),
            [](const Generation& left, const Generation& right) {
              if (left.accessedMs != right.accessedMs)
                return left.accessedMs < right.accessedMs;
              if (left.name != right.name) return left.name < right.name;
              return left.directory < right.directory;
            });
}

Scan scanRoot(const QString& directory) {
  Root root;
  root.path = directory;
  for (const EntryInfo& entry : rootEntries(directory)) sortEntry(entry, root);
  Scan scan;
  scan.gate   = gateOf(root);
  scan.budget = policyBudget(root);
  if (root.generations.size() > MaxGenerations ||
      root.retired.size() > MaxGenerations) {
    scan.incomplete("generations");
    return scan;
  }
  Sizer sizer(scan);
  for (const EntryInfo& folder : root.generations)
    scan.generations.append(describe(root, sizer, folder));
  for (const EntryInfo& folder : root.retired)
    scan.retirements.append(describeRetired(root, sizer, folder));
  sortLikeTrim(scan.generations);
  scan.foreign       = root.foreign;
  scan.foreignSample = root.foreignSample;
  return scan;
}

struct Plan final {
  QVector<Removal> removals;
  qint64 bytesAfter = 0;
};

// What MediaCache::trim does to this cache for `target`: every retirement
// whose removal lock is free, then inactive generations in order while the
// held bytes exceed the target. A negative target removes only retirements.
Plan simulate(const Scan& scan, qint64 target) {
  Plan plan;
  for (const Generation& generation : scan.generations)
    plan.bytesAfter += generation.bytes;
  for (const Retired& retired : scan.retirements) {
    if (retired.held) {
      plan.bytesAfter += retired.bytes;
      continue;
    }
    plan.removals.append(Removal{"retired", retired.name, retired.bytes, -1});
  }
  if (target < 0) return plan;
  for (const Generation& generation : scan.generations) {
    if (generation.active() || plan.bytesAfter <= target) continue;
    plan.removals.append(
        Removal{generation.complete ? QString("generation") : QString("partial"),
                generation.directory, generation.bytes, generation.accessedMs});
    plan.bytesAfter -= generation.bytes;
  }
  return plan;
}

QString isoTime(qint64 milliseconds) {
  return QDateTime::fromMSecsSinceEpoch(milliseconds)
      .toUTC()
      .toString(Qt::ISODateWithMs);
}

QJsonObject generationRow(const Generation& generation, bool removed) {
  return {{"name", generation.name},
          {"folder", generation.directory},
          {"kind", generation.complete ? "complete" : "partial"},
          {"bytes", double(generation.bytes)},
          {"last_access", isoTime(generation.accessedMs)},
          {"lease", generation.lease},
          {"would_remove", removed}};
}

QJsonObject removalRow(const Removal& removal) {
  return {{"kind", removal.kind},
          {"folder", removal.folder},
          {"bytes", double(removal.bytes)},
          {"last_access", removal.accessedMs < 0
                              ? QJsonValue()
                              : QJsonValue(isoTime(removal.accessedMs))}};
}

QJsonArray generationPage(const Scan& scan, const Plan& plan, int offset,
                          int limit) {
  QSet<QString> removed;
  for (const Removal& removal : plan.removals) removed.insert(removal.folder);
  QJsonArray rows;
  for (int index = offset; index < scan.generations.size() && rows.size() < limit;
       ++index) {
    const Generation& generation = scan.generations.at(index);
    rows.append(generationRow(generation, removed.contains(generation.directory)));
  }
  return rows;
}

QJsonArray retirementRows(const Scan& scan) {
  QJsonArray rows;
  for (const Retired& retired : scan.retirements) {
    if (rows.size() >= MaxRetirementsShown) break;
    rows.append(QJsonObject{{"name", retired.name},
                            {"bytes", double(retired.bytes)},
                            {"remove_lock", retired.held ? "held" : "free"}});
  }
  return rows;
}

QJsonArray removalRows(const Plan& plan) {
  QJsonArray rows;
  for (const Removal& removal : plan.removals) {
    if (rows.size() >= MaxWouldRemoveShown) break;
    rows.append(removalRow(removal));
  }
  return rows;
}

qint64 targetOf(const QJsonObject& params, qint64 budget) {
  if (!params.contains("target_bytes")) return budget > 0 ? budget : -1;
  const double value = params.value("target_bytes").toDouble(-1);
  if (!(value >= 0) || std::floor(value) != value || value > MaxTargetBytes)
    throw Error("invalid_params", "target_bytes is not a whole number of bytes.");
  return qint64(value);
}

qint64 totalBytes(const Scan& scan) {
  qint64 total = 0;
  for (const Generation& generation : scan.generations) total += generation.bytes;
  for (const Retired& retired : scan.retirements) total += retired.bytes;
  return total;
}

qint64 activeBytes(const Scan& scan) {
  qint64 total = 0;
  for (const Generation& generation : scan.generations)
    if (generation.active()) total += generation.bytes;
  return total;
}

QJsonValue nullable(bool present, qint64 value) {
  return present ? QJsonValue(double(value)) : QJsonValue();
}

QJsonValue previewCache(Context& context, const QJsonObject& params) {
  const QString directory =
      context.resolvePath(requiredString(params, "cache_directory"), false);
  const int offset = integerParam(params, "offset", 0, 4096, 0);
  const int limit  = integerParam(params, "limit", 1, 256, 64);
  const Scan scan  = scanRoot(directory);
  const qint64 target = targetOf(params, scan.budget);
  // A cache that could not be measured in full gets no plan: a plan from part
  // of the cache would name the wrong generations.
  const Plan plan = scan.complete ? simulate(scan, target) : Plan();
  const int end   = std::min(int(scan.generations.size()), offset + limit);
  const QJsonArray reasons = QJsonArray::fromStringList(scan.reasons);
  qint64 removedBytes = 0;
  for (const Removal& removal : plan.removals) removedBytes += removal.bytes;
  return QJsonObject{
      {"cache_directory", directory},
      {"generations", generationPage(scan, plan, offset, limit)},
      {"total_generations", int(scan.generations.size())},
      {"offset", offset},
      {"next_offset",
       end < scan.generations.size() ? QJsonValue(end) : QJsonValue()},
      {"retirements", retirementRows(scan)},
      {"retirement_total", int(scan.retirements.size())},
      {"total_bytes", double(totalBytes(scan))},
      {"active_bytes", double(activeBytes(scan))},
      {"budget_bytes", nullable(scan.budget > 0, scan.budget)},
      {"target_bytes", nullable(target >= 0, target)},
      {"bytes_after", nullable(scan.complete, plan.bytesAfter)},
      {"gate", scan.gate},
      {"would_remove", removalRows(plan)},
      {"would_remove_total", int(plan.removals.size())},
      {"would_remove_bytes", double(removedBytes)},
      {"foreign_entries", scan.foreign},
      {"foreign_sample", QJsonArray::fromStringList(scan.foreignSample)},
      {"execution", "editor_only"},
      {"advisory", true},
      {"complete", scan.complete},
      {"reasons", reasons}};
}

}  // namespace

QJsonArray mediaCacheOperations() {
  const auto integer = [](double minimum, double maximum) {
    return QJsonObject{
        {"type", "integer"}, {"minimum", minimum}, {"maximum", maximum}};
  };
  return {operation(
      "media_cache.preview",
      "Preview what the editor's media-cache cleanup would remove from a "
      "granted cache folder: generations with size, last access and lease, "
      "and the ones a target size would evict. Removes and locks nothing; "
      "readers can start after the snapshot.",
      {{"cache_directory", QJsonObject{{"type", "string"},
                                       {"minLength", 1},
                                       {"maxLength", 4096}}},
       {"target_bytes", integer(0, MaxTargetBytes)},
       {"offset", integer(0, 4096)},
       {"limit", integer(1, 256)}},
      {"cache_directory"}, false)};
}

QJsonValue executeMediaCache(Context& context, const QString& method,
                             const QJsonObject& params) {
  if (method == "media_cache.preview") return previewCache(context, params);
  throw Error("unknown_method", "Unknown media cache operation: " + method);
}

}  // namespace GroundzeroAutomation
