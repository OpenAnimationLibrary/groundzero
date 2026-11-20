#include "automation_live_files.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>

#include <map>
#include <mutex>

namespace GroundzeroAutomation {
namespace Live {
namespace {

struct CachedDigest final {
  FileStamp stamp;
  QString sha256;
};

std::mutex& cacheMutex() {
  static std::mutex mutex;
  return mutex;
}

std::map<QString, CachedDigest>& cache() {
  static std::map<QString, CachedDigest> digests;
  return digests;
}

bool sameStamp(const FileStamp& a, const FileStamp& b) {
  return a.exists && b.exists && a.size == b.size && a.modified == b.modified;
}

QJsonObject hashOne(const QList<LiveRoot>& roots, const QJsonObject& item,
                    const QElapsedTimer& timer) {
  QJsonObject result{{"root", item.value("root")}, {"path", item.value("path")}};
  QString file;
  try {
    file = grantedFile(roots, item.value("root").toString(),
                       item.value("path").toString());
  } catch (const Error& error) {
    result.insert("hash_state", error.code == "permission_denied"
                                    ? QString("denied")
                                    : QString("invalid"));
    result.insert("content_sha256", QJsonValue());
    return result;
  }
  const FileStamp stamp = fileStamp(file);
  result.insert("size", double(stamp.size));
  result.insert("modified", double(stamp.modified));
  QString digest = cachedSha256(file);
  QString state  = "cached";
  if (digest.isEmpty()) {
    if (stamp.size > MaxHashedBytes)
      state = "too_large";
    else if (timer.elapsed() >= HashDeadlineMs)
      state = "deadline";
    else {
      digest = computeSha256(file);
      state  = digest.isEmpty() ? "unreadable" : "computed";
    }
  }
  result.insert("hash_state", state);
  result.insert("content_sha256",
                digest.isEmpty() ? QJsonValue() : QJsonValue(digest));
  return result;
}

}  // namespace

FileStamp fileStamp(const QString& path) {
  const QFileInfo info(path);
  if (!info.isFile()) return {};
  return {true, info.size(), info.lastModified().toMSecsSinceEpoch()};
}

QString cachedSha256(const QString& path) {
  const FileStamp now = fileStamp(path);
  std::lock_guard<std::mutex> lock(cacheMutex());
  const auto found = cache().find(path);
  if (found == cache().end() || !sameStamp(found->second.stamp, now)) return {};
  return found->second.sha256;
}

QString computeSha256(const QString& path) {
  const FileStamp before = fileStamp(path);
  if (!before.exists || before.size > MaxHashedBytes) return {};
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return {};
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!hash.addData(&file)) return {};
  const QString digest = QString::fromLatin1(hash.result().toHex());
  // A file that changed while it was read keeps no digest.
  if (!sameStamp(before, fileStamp(path))) return digest;
  std::lock_guard<std::mutex> lock(cacheMutex());
  cache()[path] = {before, digest};
  return digest;
}

QString grantedFile(const QList<LiveRoot>& roots, const QString& label,
                    const QString& relative) {
  const LiveRoot* root = nullptr;
  for (const LiveRoot& candidate : roots)
    if (candidate.label == label) root = &candidate;
  if (!root)
    throw Error("invalid_params", "No granted folder has that root label.",
                {{"root", label}});
  if (relative.isEmpty() || QDir::isAbsolutePath(relative) ||
      relative.contains('\\'))
    throw Error("invalid_params",
                "The path must be relative to its root, with '/' separators.");
  const QFileInfo info(root->path + "/" + relative);
  const QString canonical = info.canonicalFilePath();
  if (canonical.isEmpty() || !info.isFile())
    throw Error("permission_denied", "The file does not exist.",
                {{"root", label}, {"path", relative}});
  if (!canonical.startsWith(root->path + "/") || info.isSymLink())
    throw Error("permission_denied",
                "The file lies outside the granted folder.",
                {{"root", label}, {"path", relative}});
  return canonical;
}

QJsonObject hashFiles(const QList<LiveRoot>& roots, const QJsonObject& params) {
  const QJsonArray files = params.value("files").toArray();
  if (files.isEmpty() || files.size() > MaxHashedFiles)
    throw Error("invalid_params",
                QString("Name between 1 and %1 files.").arg(MaxHashedFiles));
  QElapsedTimer timer;
  timer.start();
  QJsonArray result;
  for (const QJsonValue& item : files)
    result.append(hashOne(roots, item.toObject(), timer));
  return {{"files", result}, {"elapsed_ms", double(timer.elapsed())}};
}

}  // namespace Live
}  // namespace GroundzeroAutomation
