#include "automation_live_recovery.h"

#include "automation_live.h"
#include "automation_live_core.h"

#include "autosaverecovery.h"

#include <QDateTime>
#include <QDir>
#include <QJsonArray>

namespace GroundzeroAutomation {
namespace Live {
namespace {

constexpr int MaxStatusRows     = 64;
constexpr int MaxReceiptRows    = 8;
constexpr int MaxShownCharacters = 160;
constexpr int MaxPathCharacters  = 512;

QString stateName(AutosaveRecovery::State state) {
  switch (state) {
  case AutosaveRecovery::State::Disabled:
    return "disabled";
  case AutosaveRecovery::State::Pending:
    return "pending";
  case AutosaveRecovery::State::Saving:
    return "saving";
  case AutosaveRecovery::State::Complete:
    return "complete";
  case AutosaveRecovery::State::Partial:
    return "partial";
  case AutosaveRecovery::State::Failed:
    return "failed";
  }
  return "failed";
}

QJsonValue timeOf(const QDateTime& time) {
  return time.isValid() ? QJsonValue(time.toUTC().toString(Qt::ISODateWithMs))
                        : QJsonValue();
}

// The recovery folder below the granted live root that holds it; null when no
// root does, so a path outside the grants is never reported.
QJsonValue folderOf(const SceneState& state, const QString& folder) {
  if (folder.isEmpty()) return QJsonValue();
  const QString clean = QDir::cleanPath(folder);
  for (const LiveRoot& root : liveRoots(state)) {
    if (!clean.startsWith(root.path + '/')) continue;
    return QJsonObject{
        {"root", root.label},
        {"path", clean.mid(root.path.size() + 1).left(MaxPathCharacters)}};
  }
  return QJsonValue();
}

QJsonArray missingRows(const QStringList& missing, int maximum) {
  QJsonArray rows;
  for (const QString& text : missing) {
    if (rows.size() >= maximum) break;
    rows.append(text.left(MaxShownCharacters));
  }
  return rows;
}

QJsonObject statusObject(const SceneState& state, int maximumRows) {
  const AutosaveRecovery::Status status = AutosaveRecovery::status();
  return {{"state", stateName(status.state)},
          {"recovery_mode_enabled",
           status.state != AutosaveRecovery::State::Disabled},
          {"attempted_at", timeOf(status.attemptedAt)},
          {"saved_at", timeOf(status.savedAt)},
          {"scene_name", status.sceneName.left(MaxShownCharacters)},
          {"folder", folderOf(state, status.folder)},
          {"missing_total", int(status.missingResources.size())},
          {"missing_resources",
           missingRows(status.missingResources, maximumRows)},
          {"error", status.error.isEmpty()
                        ? QJsonValue()
                        : QJsonValue(status.error.left(MaxShownCharacters))}};
}

}  // namespace

QJsonObject recoveryStatus(SceneState& state, const QJsonObject& params) {
  requireEpoch(state, params);
  return statusObject(state, MaxStatusRows);
}

QJsonObject recoveryRetry(SceneState& state, const QJsonObject& params) {
  requireWritable(state, params);
  if (AutosaveRecovery::status().state == AutosaveRecovery::State::Disabled)
    throw Error("unsupported_target",
                "Recovery mode is off in the editor's preferences; a retry "
                "never turns it on.",
                {{"reason", "recovery_mode_disabled"}});
  const QString before = documentDigest(state);
  const bool complete  = AutosaveRecovery::retryRecoveryCopy();
  if (documentDigest(state) != before) {
    markMutationStarted(state);
    throw Error("native_error",
                "A recovery retry changed the document. Inspect editor state "
                "and restart.");
  }
  return {{"complete", complete},
          {"status", statusObject(state, MaxReceiptRows)},
          {"history_unchanged", true},
          {"document_unchanged", true}};
}

}  // namespace Live
}  // namespace GroundzeroAutomation
