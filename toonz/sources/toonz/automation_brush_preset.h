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

/// The parse helper's side of a preset file edit (create, update, delete,
/// import): the edit and the file's bytes in <workspace>/input.txt; the
/// edited file as the editor's manager writes it.
QJsonObject brushPresetEdit(Context& context, const QString& engine);

/// brush.preset.apply: a preset's style and settings for a level.
QJsonArray brushApplyOperations();
QJsonValue executeBrushApply(Context& context, const QString& method,
                             const QJsonObject& params);

/// brush.resource.import and brush.tip.import_abr (slice R1): copies into
/// the writable library root, never replacing.
QJsonArray brushImportOperations();
QJsonValue executeBrushImport(Context& context, const QString& method,
                              const QJsonObject& params);
/// The parse helper's side: the sampled tips of <workspace>/input.abr as
/// PNG images, with what was skipped.
QJsonObject abrTipsSummary(Context& context);

/// brush.resource.list and brush.resource.inspect, in the same toolset.
QJsonArray brushResourceOperations();
QJsonValue executeBrushResource(Context& context, const QString& method,
                                const QJsonObject& params);
/// The parse helper's side: version and setting count of the MyPaint brush
/// <workspace>/input.myb.
QJsonObject brushResourceSummary(Context& context);

}  // namespace GroundzeroAutomation
