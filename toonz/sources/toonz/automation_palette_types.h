#pragma once

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>

#include "tpalette.h"
#include "tpixel.h"

#include <memory>
#include <vector>

class TColorStyle;
class TXshSimpleLevel;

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

namespace DrawingCommon {

/// The JSON of one palette style as palette.create_style returns it; defined
/// with the palette tools.
QJsonObject styleJson(TPalette* palette, int id);
/// Put an edited copy of a level's palette into the level and its drawings;
/// defined with the palette tools.
void publishPalette(Context& context, TXshSimpleLevel* level,
                    const TPaletteP& palette);

}  // namespace DrawingCommon

namespace PaletteTypes {

enum Palettes : unsigned { Vector = 1, Raster = 2, Cleanup = 4 };

/// One row of the contract's style kind table. `refusal` is null for a class
/// the profile styles-v1 admits.
struct Kind final {
  int tag;
  const char* name;
  const char* category;
  unsigned palettes;
  const char* file;
  const char* refusal;
  const char* writers;
};

/// The kind of a native tag, or null for a class outside the table.
const Kind* kindOfTag(int tag);
/// The kind with this name, or null.
const Kind* kindOfName(const QString& name);
/// Whether a tool can create or change styles of this kind: admitted, and
/// procedural (not solid, texture or gradient).
bool isProcedural(const Kind& kind);
/// The names of the kinds palette.create_style takes.
QStringList creatableKindNames();

/// The type fields palette.inspect reports for one style: kind, type
/// {tag, admission}, params, colors, paged, removed and texture.
///
/// Throws:
///   Error: resource_limit when the style has more than 64 parameters.
QJsonObject inspectFields(TPalette* palette, int id);
/// The page of palette.style_types.
QJsonObject describeTypes(const QJsonObject& params);
/// The current parameters of a style as [{index, native_name, value}].
QJsonArray styleParams(const TColorStyle& style);
/// The current color parameters of a style as RGBA objects.
QJsonArray styleColors(const TColorStyle& style);

/// Whether a palette of the given kind may hold this style: a profile class
/// that suits the palette, unlinked, with every parameter storable (a finite number, an
/// enum item).
bool admitsStyle(const TColorStyle* style, bool vectorPalette);
/// Why admitsStyle refuses a style (a refusal reason of palette.style_types,
/// `linked`, `palette_kind`, `param_not_storable:<index>`...), or empty.
QString admissionProblem(const TColorStyle* style, bool vectorPalette);

/// The canonical record of a style, of a palette, and the SHA-256 digest of
/// the palette record. Non-solid styles carry their tag, parameters and
/// colors; a solid style keeps the record packages have always held.
QJsonObject styleRecord(const TColorStyle& style);
QJsonObject paletteRecord(TPalette* palette);
QString paletteDigest(TPalette* palette);

/// The catalog and the handlers of the tools that edit styles (S2 to S4).
void editCatalog(QJsonArray& tools);
QJsonValue executeEdit(Context& context, const QString& method,
                       const QJsonObject& params);
/// palette.create_style for a kind other than solid.
QJsonObject createProcedural(Context& context, Document& document,
                             const QJsonObject& params, const QString& name,
                             const TPixel32& main);
/// The input properties palette.create_style gains: kind, params, colors and
/// page_index.
QJsonObject createInputProperties();

/// The styles as the native palette writer and reader of the level kind give
/// them back: what a saved package reopens to.
///
/// Throws:
///   Error: native_error with details.reason canonical_round_trip when the
///   native writer or reader refuses a style.
std::vector<std::unique_ptr<TColorStyle>> canonicalStyles(
    const Context& context, const std::vector<const TColorStyle*>& styles,
    bool vectorPalette);

}  // namespace PaletteTypes
}  // namespace GroundzeroAutomation
