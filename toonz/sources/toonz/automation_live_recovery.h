#pragma once

// live.recovery.status and live.recovery.retry (contract w7-recovery-export,
// slice RX-L): the editor's recovery-copy status for its current scene, and an
// explicit retry that works only while the person's recovery mode is on. Neither
// changes the document, its history or any preference.

#include "automation.h"

#include <QJsonObject>

namespace GroundzeroAutomation {
namespace Live {

class SceneState;

// live.recovery.status: AutosaveRecovery::status() as information. Writes
// nothing and takes no lock; GUI thread.
//
// Throws:
//   Error: scene_changed when scene_epoch is not the current epoch.
QJsonObject recoveryStatus(SceneState& state, const QJsonObject& params);

// live.recovery.retry: retryRecoveryCopy() when recovery mode is on. The
// result is a receipt: whether the copy is now complete and the status after
// the attempt, a bounded part of it.
//
// Throws:
//   Error: unsupported_target (details.reason recovery_mode_disabled) while
//   the mode is off, the preference is never turned on; native_error, after
//   marking the mutation, if the attempt changed the document's digest.
QJsonObject recoveryRetry(SceneState& state, const QJsonObject& params);

}  // namespace Live
}  // namespace GroundzeroAutomation
