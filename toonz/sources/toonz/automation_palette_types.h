#pragma once

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>

class TPalette;
class TColorStyle;

namespace GroundzeroAutomation {

/// The tools of the style types contract (w5-styles-raster, items S1 to S4):
/// the class catalog, typed parameters, type replacement, texture styles and
/// remap. They run in the core toolset beside the palette tools.
QJsonArray paletteTypeOperations();
QJsonValue executePaletteTypes(Context& context, const QString& method,
                               const QJsonObject& params);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationPaletteTypesTests(Context& context);
#endif

namespace PaletteTypes {

/// The type fields palette.inspect reports for one style: kind, type
/// {tag, admission}, params, colors, paged, removed and texture.
///
/// Throws:
///   Error: resource_limit when the style has more than 64 parameters.
QJsonObject inspectFields(TPalette* palette, int id);

}  // namespace PaletteTypes
}  // namespace GroundzeroAutomation
