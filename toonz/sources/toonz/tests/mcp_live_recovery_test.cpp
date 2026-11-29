#include "tests/mcp_live_recovery_test.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <stdexcept>

#include "autosaverecovery.h"
#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_recovery.h"
#include "tapp.h"
#include "toonz/preferences.h"
#include "toonz/tscenehandle.h"
#include "tundo.h"

namespace {

using GroundzeroAutomation::Error;
namespace Live = GroundzeroAutomation::Live;

const QString instance = "00000000-0000-4000-8000-0000000000d1";

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

QString operation() { return "00000000-0000-4000-8000-0000000000d2"; }

// What the document and the recovery preferences are.
struct Observed final {
  int index, count;
  std::uint64_t change;
  bool dirty;
  QString digest;
  bool autosave, toRecovery;
  bool operator==(const Observed& other) const {
    return index == other.index && count == other.count &&
           change == other.change && dirty == other.dirty &&
           digest == other.digest && autosave == other.autosave &&
           toRecovery == other.toRecovery;
  }
};

Observed observe(Live::SceneState& state) {
  auto* history      = TUndoManager::manager();
  auto* preferences  = Preferences::instance();
  return {history->getCurrentHistoryIndex(),
          history->getHistoryCount(),
          history->changeGeneration(),
          TApp::instance()->getCurrentScene()->getDirtyFlag(),
          Live::documentDigest(state),
          preferences->isAutosaveEnabled(),
          preferences->isAutosaveToRecoveryFolderEnabled()};
}

// P-RX-7: reading the status writes nothing and touches no preference.
void statusReadsOnly() {
  auto state = Live::createSceneState(instance);
  const QString epoch =
      Live::refreshScene(*state).value("scene_epoch").toString();
  const Observed before = observe(*state);
  const QJsonObject status =
      Live::recoveryStatus(*state, {{"scene_epoch", epoch}});
  require(status.value("state") == "disabled" &&
              status.value("recovery_mode_enabled").isBool() &&
              !status.value("recovery_mode_enabled").toBool() &&
              status.value("folder").isNull() &&
              status.value("missing_resources").toArray().isEmpty(),
          "The status of a disabled recovery mode was not reported");
  require(observe(*state) == before,
          "live.recovery.status changed the document or a preference");
}

// RX-L: a retry with the mode off is refused by name and turns nothing on.
void retryRespectsRecoveryMode() {
  auto state = Live::createSceneState(instance);
  const QString epoch =
      Live::refreshScene(*state).value("scene_epoch").toString();
  const Observed before = observe(*state);
  QString code, reason;
  try {
    Live::recoveryRetry(*state, {{"instance_id", instance},
                                 {"scene_epoch", epoch},
                                 {"operation_id", operation()}});
  } catch (const Error& error) {
    code   = error.code;
    reason = error.details.value("reason").toString();
  }
  require(code == "unsupported_target" && reason == "recovery_mode_disabled",
          "A retry with recovery mode off was not refused by name");
  require(observe(*state) == before,
          "A refused retry changed the document or turned a preference on");
}

}  // namespace

void runNativeLiveRecoveryTests() {
  statusReadsOnly();
  retryRespectsRecoveryMode();
}
