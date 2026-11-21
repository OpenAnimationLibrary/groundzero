#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

class TXsheet;
class TXshLevelColumn;
class ToonzScene;

namespace GroundzeroAutomation {
class Context;

/// column.remap.set (w6-structure Part B, T1): the render-time remap of one
/// level column, replaced whole.
QJsonArray remapOperations();

/// Run column.remap.set after dispatcher validation.
///
/// Throws:
///   Error: unsupported_target for a column that is not a level column,
///   locked for a locked column or column object, invalid_params (reasons
///   empty_source, outside_cells, keys_not_increasing, missing_field) and
///   resource_limit before any change.
QJsonValue executeRemap(Context& context, const QString& method,
                        const QJsonObject& params);

/// The zero-based source row the render shows at `frame` of the column:
/// TimeRemap::remapRow at the row floor(frame) with the curve's value at
/// `frame`; the row itself outside the key span or when the remap is not
/// active, -1 for a value that designates no row.
int automationEffectiveSourceRow(const TXshLevelColumn& column, double frame);

/// Whether the column's remap is active (enabled and keyed).
bool automationRemapActive(const TXshLevelColumn& column);

/// Admission (R-3): every level column of the scene's sheets, nested ones
/// included, holds its remap in one of two states: active (enabled, 1 to
/// 1024 constant or linear keys, step 1, unlinked, integer rows 0..999999
/// and values 1..1000000, default 1) or cleared (disabled, no keys, no
/// cycle, default 1).
///
/// Throws:
///   Error: invalid_params with details.reason time_remap_state and the
///   column index.
void validateAutomationRemaps(ToonzScene& scene);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationRemapTests(Context& context);
#endif
}  // namespace GroundzeroAutomation
