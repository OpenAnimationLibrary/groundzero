#pragma once

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace GroundzeroAutomation {

/// The brush-presets toolset (drawing-tools slices P1 and P2): the editor's
/// brush preset files in the granted brush_presets root, read through the
/// native serializer in the parse helper.
QJsonArray brushPresetOperations();
QJsonValue executeBrushPreset(Context& context, const QString& method,
                              const QJsonObject& params);

/// The parse helper's side: every record of the preset file
/// <workspace>/input.txt of `engine` (vector, toonz_raster, fullcolor), each
/// with its typed parameters and record_digest, whether reading stopped at a
/// damaged record and whether the editor writes the file back byte for byte.
QJsonObject brushPresetSummary(Context& context, const QString& engine);

}  // namespace GroundzeroAutomation
