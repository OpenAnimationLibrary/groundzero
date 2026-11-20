#pragma once

// The live intake domain (W4 live contract w4-live-fx, item 13): level
// settings and PNG import in the open editor, each one undo step.

#include "automation.h"

#include <QJsonObject>

class TXshSimpleLevel;

namespace GroundzeroAutomation {
namespace Live {

class SceneState;
class SnapshotWriter;

// The level settings live.inspect reports for a simple level, so the
// document fingerprint covers what live.level.settings.set reads and writes
// (R-S3). The level's unsaved-drawings flag is left out with the pixels.
QJsonObject liveLevelProperties(const TXshSimpleLevel& level);
// The same record as the level's `properties` in the snapshot, written
// without building JSON for a digest.
void writeLiveLevelProperties(SnapshotWriter& writer,
                              const TXshSimpleLevel& level);

// live.level.settings.set: level.settings.set's rules through the Level
// Settings popup's undo entries, as one history step.
QJsonObject levelSettingsSet(SceneState& state, const QJsonObject& params);

// live.intake.import: an 8-bit PNG sequence or file from a granted folder,
// checked by intake.import's own functions and loaded through the editor's
// Load with every question answered, as one history step.
QJsonObject intakeImport(SceneState& state, const QJsonObject& params);

}  // namespace Live
}  // namespace GroundzeroAutomation
