#include "automation_live_discovery.h"

#include "automation.h"
#include "automation_build_identity.h"
#include "automation_live_security.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

#include <algorithm>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#endif

namespace GroundzeroAutomation {
namespace Live {
namespace {

constexpr int maximumListed = 8;

bool processAlive(qint64 pid) {
  if (pid <= 0) return false;
#ifdef Q_OS_WIN
  HANDLE process =
      OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
  if (!process) return GetLastError() == ERROR_ACCESS_DENIED;
  DWORD code      = 0;
  const bool live = GetExitCodeProcess(process, &code) && code == STILL_ACTIVE;
  CloseHandle(process);
  return live;
#else
  return ::kill(pid_t(pid), 0) == 0 || errno == EPERM;
#endif
}

QJsonObject readSession(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly) || file.size() > 4096) return {};
  return QJsonDocument::fromJson(file.readAll()).object();
}

// Removes a dead editor's session file and its endpoint, both of which must
// lie in the discovery directory.
void removeStale(const QString& directory, const QString& path,
                 const QJsonObject& session) {
  QFile::remove(path);
  const QString endpoint = session.value("endpoint").toString();
  const QFileInfo socket(endpoint);
  if (socket.absolutePath() == directory &&
      socket.fileName().startsWith("gz-live-") &&
      socket.fileName().endsWith(".sock"))
    QFile::remove(endpoint);
}

}  // namespace

QString discoveryDirectory() {
#ifdef Q_OS_WIN
  const QString directory =
      QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) +
      "/GroundZero/live";
  if (!QDir().mkpath(directory))
    throw Error("live_security", "Cannot create the live discovery folder.");
  return QDir::cleanPath(directory);
#else
#ifdef Q_OS_MACOS
  const QString base = "/private/tmp";
#else
  const QString base = "/tmp";
#endif
  const QString directory =
      QString("%1/gz-live-%2").arg(base).arg(qulonglong(::getuid()));
  const QByteArray encoded = QFile::encodeName(directory);
  if (::mkdir(encoded.constData(), 0700) != 0 && errno != EEXIST)
    throw Error("live_security", "Cannot create the live discovery folder.");
  return directory;
#endif
}

QString newDiscoverySessionPath() {
  return discoveryDirectory() + "/session-" +
         QString::fromLatin1(secureRandomBytes(8).toHex()) + ".json";
}

QList<DiscoveredInstance> discoverInstances() {
  const QString directory = discoveryDirectory();
  const QString digest    = buildIdentity().value("build_digest").toString();
  QList<DiscoveredInstance> found;
  const QStringList names = QDir(directory).entryList(
      {"session-*.json"}, QDir::Files | QDir::Hidden, QDir::Name);
  for (const QString& name : names) {
    const QString path        = directory + "/" + name;
    const QJsonObject session = readSession(path);
    const qint64 pid          = qint64(session.value("pid").toDouble());
    // A file being written is skipped; only a dead editor's file is removed.
    if (session.isEmpty()) continue;
    if (!processAlive(pid)) {
      removeStale(directory, path, session);
      continue;
    }
    DiscoveredInstance instance;
    instance.sessionPath = path;
    instance.instanceId  = session.value("instance_id").toString();
    instance.mode        = session.value("mode").toString();
    instance.pid         = pid;
    const QFileInfo info(path);
    instance.since =
        (info.birthTime().isValid() ? info.birthTime() : info.lastModified())
            .toMSecsSinceEpoch();
    instance.buildMatches =
        session.value("build").toObject().value("build_digest").toString() ==
        digest;
    found.append(instance);
  }
  std::sort(found.begin(), found.end(),
            [](const DiscoveredInstance& a, const DiscoveredInstance& b) {
              return a.since < b.since;
            });
  return found;
}

QJsonArray describeInstances(const QList<DiscoveredInstance>& instances) {
  QJsonArray result;
  for (const auto& instance : instances) {
    if (result.size() >= maximumListed) break;
    result.append(
        QJsonObject{{"instance_id", instance.instanceId.left(64)},
                    {"pid", double(instance.pid)},
                    {"mode", instance.mode.left(16)},
                    {"connected_since",
                     QDateTime::fromMSecsSinceEpoch(instance.since, Qt::UTC)
                         .toString(Qt::ISODate)},
                    {"build_matches", instance.buildMatches}});
  }
  return result;
}

}  // namespace Live
}  // namespace GroundzeroAutomation
