#pragma once

// Finding running editors without a session path passed by hand (D-LC-20).
// Each live service instance writes its session file into one per-user
// private directory; the connector lists it, never the adapter, so tokens stay
// in native code. Session files of editors that are gone are removed.

#include <QJsonArray>
#include <QList>
#include <QString>

namespace GroundzeroAutomation {
namespace Live {

struct DiscoveredInstance final {
  QString sessionPath;
  QString instanceId;
  QString mode;
  qint64 pid        = 0;
  qint64 since      = 0;  // milliseconds since the epoch, from the file's time
  bool buildMatches = false;
};

// The per-user directory (amendment AM-LC-1-1): /private/tmp/gz-live-<uid> on
// macOS, /tmp/gz-live-<uid> on Linux, the runtime location on Windows.
// Created with mode 0700 when absent; the session code checks its owner and
// mode before using it.
QString discoveryDirectory();
// A new session file path in the discovery directory for one instance.
QString newDiscoverySessionPath();
// The listening instances, oldest first; removes the files of dead editors.
QList<DiscoveredInstance> discoverInstances();
// At most eight instances as {instance_id, pid, mode, connected_since,
// build_matches}; no path, endpoint or token.
QJsonArray describeInstances(const QList<DiscoveredInstance>& instances);

}  // namespace Live
}  // namespace GroundzeroAutomation
