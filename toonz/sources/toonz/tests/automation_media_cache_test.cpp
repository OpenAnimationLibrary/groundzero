#include "automation_media_cache.h"

#include "automation.h"
#include "automation_dispatch.h"

#include "toonz/mediacache.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSet>

#include <iostream>
#include <memory>
#include <stdexcept>

namespace GroundzeroAutomation {
namespace {

constexpr qint64 Day = 86400LL * 1000;

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

QJsonObject request(Dispatcher& dispatcher, const QJsonObject& params) {
  return dispatcher.dispatch({{"id", "cache"},
                              {"method", "media_cache.preview"},
                              {"params", params}});
}

QJsonObject result(Dispatcher& dispatcher, const QJsonObject& params) {
  const QJsonObject response = request(dispatcher, params);
  if (!response.contains("result"))
    throw std::runtime_error(
        QJsonDocument(response).toJson(QJsonDocument::Compact).toStdString());
  return response.value("result").toObject();
}

void writeFile(const QString& path, const QByteArray& bytes,
               const QDateTime& modified = QDateTime()) {
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "Cannot write a media cache fixture file");
  // The bytes are written before the date is set; written at close they would
  // date the file now (every fixture generation then had the same age).
  if (modified.isValid())
    require(file.flush() &&
                file.setFileTime(modified, QFileDevice::FileModificationTime),
            "Cannot date a media cache fixture file");
}

QString generationName(const char* label) {
  return "import-v2-" +
         QString::fromLatin1(
             QCryptographicHash::hash(label, QCryptographicHash::Sha256).toHex());
}

// One generation of `size` bytes last read `ageDays` days ago.
QString makeGeneration(const QString& root, const char* label, int size,
                       int ageDays, bool complete = true) {
  const QString name   = generationName(label);
  const QString folder = root + '/' + name +
                         (complete ? QString(".frames") : QString(".partial-abc123"));
  require(QDir().mkpath(folder), "Cannot make a generation folder");
  writeFile(folder + "/1.png", QByteArray(size - 100, 'x'));
  writeFile(folder + "/2.png", QByteArray(100, 'x'));
  if (complete) {
    writeFile(root + '/' + name + ".txt", "0123456789");
    writeFile(root + '/' + name + ".access", "access",
              QDateTime::currentDateTime().addMSecs(-ageDays * Day));
  }
  return name;
}

// The editor's cache layout with the five kinds of generation, a retired
// folder, a policy and two entries the cache never writes.
struct Cache final {
  QString root;
  QString old, leased, stale, foreign, partial;
  // The reader of `leased`, which holds its lease for the whole test.
  std::unique_ptr<QLockFile> reader;
};

void writeLockFile(const QString& path, const QString& pid,
                   const QString& host) {
  writeFile(path, (pid + "\nGroundZero\n" + host + "\n").toUtf8());
}

void buildCache(Cache& cache) {
  require(QDir().mkpath(cache.root), "Cannot make the cache fixture");
  cache.old     = makeGeneration(cache.root, "old", 3000, 5);
  cache.leased  = makeGeneration(cache.root, "leased", 2000, 4);
  cache.stale   = makeGeneration(cache.root, "stale", 1000, 3);
  cache.foreign = makeGeneration(cache.root, "foreign", 1000, 2);
  cache.partial = makeGeneration(cache.root, "partial", 500, 1, false);
  cache.reader.reset(
      new QLockFile(cache.root + '/' + cache.leased + ".lease-held"));
  cache.reader->setStaleLockTime(0);
  require(cache.reader->tryLock(0), "Cannot take the fixture's reader lease");
  writeLockFile(cache.root + '/' + cache.stale + ".lease-dead", "2147483646", "");
  writeLockFile(cache.root + '/' + cache.foreign + ".lease-away",
                "4242", "elsewhere.example");
  const QString retired = cache.root + "/.retired-import-v2-" +
                          QString(64, '0') +
                          "-11111111-1111-1111-1111-111111111111";
  require(QDir().mkpath(retired), "Cannot make a retired folder");
  writeFile(retired + "/frame.png", QByteArray(700, 'x'));
  writeFile(cache.root + "/.policy.json",
            "{\"version\": 1, \"budgetBytes\": \"4000\"}");
  writeFile(cache.root + "/movie.mov", QByteArray(12345, 'x'));
  require(QDir().mkpath(cache.root + "/export-scratch"), "Cannot make a folder");
}

void copyTree(const QString& from, const QString& to) {
  require(QDir().mkpath(to), "Cannot make the scratch copy");
  const QDir base(from);
  QDirIterator walk(from,
                    QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden,
                    QDirIterator::Subdirectories);
  while (walk.hasNext()) {
    const QString path     = walk.next();
    const QString target   = to + '/' + base.relativeFilePath(path);
    if (QFileInfo(path).isDir()) {
      require(QDir().mkpath(target), "Cannot copy a folder");
      continue;
    }
    require(QFile::copy(path, target), "Cannot copy a file");
    QFile copy(target);
    require(copy.open(QIODevice::ReadWrite) &&
                copy.setFileTime(QFileInfo(path).lastModified(),
                                QFileDevice::FileModificationTime),
            "Cannot date a copied file");
  }
}

QSet<QString> folders(const QString& root) {
  QSet<QString> names;
  for (const QFileInfo& info :
       QDir(root).entryInfoList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot))
    names.insert(info.fileName());
  return names;
}

QSet<QString> wouldRemove(const QJsonObject& preview) {
  QSet<QString> names;
  for (const QJsonValue& row : preview.value("would_remove").toArray())
    names.insert(row.toObject().value("folder").toString());
  return names;
}

// The preview names what MediaCache::trim removes from a copy of the cache,
// for the policy's budget and for two other targets.
void matchesNativeTrim(Context& context) {
  Dispatcher dispatcher(context);
  Cache cache;
  cache.root = QDir(context.workspace()).filePath("cache-fixture");
  QDir(cache.root).removeRecursively();
  buildCache(cache);
  const QJsonObject preview =
      result(dispatcher, {{"cache_directory", cache.root}, {"limit", 256}});
  require(preview.value("complete").toBool() &&
              preview.value("budget_bytes").toDouble() ==
                  double(MediaCache::budget(cache.root)),
          "The preview did not read the cache's budget");
  const QString scratch = QDir(context.workspace()).filePath("cache-scratch");
  for (const qint64 target : {qint64(4000), qint64(0), qint64(3000)}) {
    QDir(scratch).removeRecursively();
    copyTree(cache.root, scratch);
    const QJsonObject planned = result(
        dispatcher,
        {{"cache_directory", cache.root}, {"target_bytes", double(target)}});
    const QSet<QString> before = folders(scratch);
    MediaCache::trim(scratch, target);
    const QSet<QString> removed = before - folders(scratch);
    const auto names = [](const QSet<QString>& set) {
      QStringList list(set.begin(), set.end());
      list.sort();
      return list.join(", ");
    };
    require(wouldRemove(planned) == removed,
            ("would_remove differs from what MediaCache::trim removed (target " +
             QString::number(target) + "): preview " + names(wouldRemove(planned)) +
             "; trim " + names(removed) + "; plan " +
             QString::fromUtf8(QJsonDocument(planned).toJson(QJsonDocument::Compact)))
                .toUtf8()
                .constData());
  }
  QDir(scratch).removeRecursively();
  copyTree(cache.root, scratch);
  const MediaCache::Report usage = MediaCache::usage(scratch);
  require(usage.generations == preview.value("total_generations").toInt() &&
              double(usage.bytes) == preview.value("total_bytes").toDouble() &&
              double(usage.activeBytes) ==
                  preview.value("active_bytes").toDouble(),
          "The preview counted other generations or bytes than the native cache");
  require(!QFileInfo::exists(cache.root + "/.manage.lock") &&
              !QFileInfo::exists(cache.root + "/.cleanup.lock"),
          "The preview created a lock file in the cache");
}

QString leaseOf(const QJsonObject& preview, const QString& name) {
  for (const QJsonValue& row : preview.value("generations").toArray())
    if (row.toObject().value("name").toString() == name)
      return row.toObject().value("lease").toString();
  throw std::runtime_error("A generation is not listed");
}

// An active, a dead and a foreign-host lease, and a held gate.
void leaseAndGateStates(Context& context) {
  Dispatcher dispatcher(context);
  Cache cache;
  cache.root = QDir(context.workspace()).filePath("cache-leases");
  QDir(cache.root).removeRecursively();
  buildCache(cache);
  const QJsonObject preview =
      result(dispatcher, {{"cache_directory", cache.root}, {"limit", 256}});
  require(leaseOf(preview, cache.leased) == "active" &&
              leaseOf(preview, cache.stale) == "stale" &&
              leaseOf(preview, cache.foreign) == "foreign_host" &&
              leaseOf(preview, cache.old) == "none",
          "A lease was classified wrongly");
  require(preview.value("gate") == "free" &&
              preview.value("foreign_entries").toInt() == 2 &&
              preview.value("execution") == "editor_only",
          "The gate or the foreign entries were wrong");
  QLockFile gate(cache.root + "/.manage.lock");
  gate.setStaleLockTime(0);
  require(gate.tryLock(0), "Cannot hold the fixture's gate");
  require(result(dispatcher, {{"cache_directory", cache.root}})
                  .value("gate") == "held",
          "A held gate was not reported");
  gate.unlock();
  writeLockFile(cache.root + "/.manage.lock", "2147483646", "");
  require(result(dispatcher, {{"cache_directory", cache.root}})
                  .value("gate") == "stale",
          "A dead holder's gate was not reported stale");
}

}  // namespace

void runAutomationMediaCacheTests(Context& context) {
  matchesNativeTrim(context);
  leaseAndGateStates(context);
  std::cout << "automation-media-cache-test: native trim, leases and gate PASS\n";
}

}  // namespace GroundzeroAutomation
