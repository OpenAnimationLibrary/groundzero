#pragma once

#include "automation.h"

#include "tfilepath.h"
#include "toonz/txshcell.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <set>
#include <vector>

class ToonzScene;
class TXsheet;
class TXshCellColumn;
class TXshChildLevel;
class TXshSimpleLevel;

namespace GroundzeroAutomation {

/// The exposures of one level in one column of one sheet.
struct LevelUsageColumn final {
  TXsheet* sheet = nullptr;
  /// The sub-xsheet level that owns the sheet; null for the top sheet.
  TXshChildLevel* sheetLevel = nullptr;
  int index                  = 0;
  TXshCellColumn* column     = nullptr;
  bool locked                = false;
  /// Rows whose cell exposes the level (and one of the frames, when given).
  std::vector<int> rows;
};

/// Every exposure of a level under the top sheet and in every sub-xsheet of
/// the cast. The scan stops at 1,000,000 cells or 128 sheets and then says
/// it is incomplete; no write may rely on an incomplete scan.
struct LevelUsage final {
  bool complete = true;
  QString reason;
  qint64 cells = 0;
  int sheets   = 0;
  std::vector<LevelUsageColumn> columns;
  bool locked() const;
};

/// Scan the exposures of a level, optionally of some of its drawings only.
///
/// Args:
///   document: The document whose top sheet and cast are walked.
///   level: The level whose exposures are collected.
///   frames: When not null, only exposures of these drawings count.
/// Returns:
///   The exposures per column with locks and the scan's completeness.
LevelUsage scanLevelUsage(Document& document, TXshLevel* level,
                          const std::set<TFrameId>* frames = nullptr);
/// The same scan from a scene's current sheet, for callers without a
/// Document (the live service, on the root sheet).
LevelUsage scanLevelUsage(ToonzScene& scene, TXshLevel* level,
                          const std::set<TFrameId>* frames = nullptr);

/// The usage report of the contract: complete, cells, columns, sheets and at
/// most 256 rows; top-sheet rows carry the column handle.
QJsonObject levelUsageJson(Document& document, const LevelUsage& usage);

/// Require a complete scan with no locked exposing column.
///
/// Throws:
///   Error: resource_limit for an incomplete scan; locked with every locked
///     exposing column listed.
void requireEditableUsage(Document& document, const LevelUsage& usage);

/// Rewrite every exposure a scan found, without shifting other cells: to an
/// empty cell when `replacement` is empty, else to `replacement`'s level
/// with the same drawing id (or `frame` when it is not empty). The caller
/// has checked every bound and marked the mutation started.
///
/// Returns:
///   The number of cells rewritten.
/// Throws:
///   Error: native_error when a native write is refused or the column
///     differs from the expected cells afterwards.
qint64 rewriteLevelUsage(const LevelUsage& usage, TXshLevel* replacement,
                         const TFrameId& frame = TFrameId());

/// The `settings` record of level.inspect for a simple level.
QJsonObject levelSettingsReport(Document& document, TXshSimpleLevel* level,
                                const LevelUsage& usage);
/// The same record without a Document; `readOnlyDocument` marks every field
/// unwritable as a read-only document does.
QJsonObject levelSettingsRecord(TXshSimpleLevel* level, const LevelUsage& usage,
                                bool readOnlyDocument);

/// What a level.settings.set request changes, decided by the tool's rules
/// before anything changes.
struct LevelSettingsPlan final {
  /// Every requested field plus a coupled clear, with its value.
  QJsonObject target;
  /// The fields whose value differs from the level's, in `target` order.
  QStringList changed;
  /// The coupled field turned off (premultiply or white_transparent), or none.
  QStringList cleared;
};

/// Plan the `settings` and `coupling` of a level.settings.set request.
///
/// Throws:
///   Error: invalid_params (nothing to change, both premultiply and white
///     transparency on, coupling required); locked (read-only level);
///     unsupported_target (a field inapplicable to the format, or subsampling
///     and gamma on a level with unsaved drawings).
LevelSettingsPlan planLevelSettings(const TXshSimpleLevel& level,
                                    const QJsonObject& params);
/// Write one planned field to the level's properties as level.settings.set
/// does.
void applyLevelSetting(TXshSimpleLevel& level, const QString& name,
                       const QJsonValue& value);
/// The level's size on the stage in inches, or null for vector levels and
/// levels without a DPI.
QJsonValue levelStageSize(const TXshSimpleLevel& level);
/// The hooks of a level, which a DPI change moves in inches.
int levelHookCount(const TXshSimpleLevel& level);

/// Descriptors of level.settings.set, level.rename, level.duplicate and
/// level.remove (toolset sheet).
QJsonArray levelLifecycleOperations();

/// Run one of the level lifecycle tools.
QJsonValue executeLevelLifecycle(Context& context, const QString& method,
                                 const QJsonObject& params);

/// Run the level lifecycle domain tests.
void runAutomationLevelLifecycleTests(Context& context);

}  // namespace GroundzeroAutomation
