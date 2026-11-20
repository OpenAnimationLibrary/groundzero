#pragma once

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>

#include "tpalette.h"
#include "tpixel.h"

#include <memory>
#include <vector>

class TColorStyle;
class ToonzScene;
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
/// {tag, admission}, params, colors, paged, removed and texture (the file of a
/// texture style, read from the scene's folder).
///
/// Throws:
///   Error: resource_limit when the style has more than 64 parameters.
QJsonObject inspectFields(TPalette* palette, int id, ToonzScene* scene);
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

/// Check every entry of params and colors against a style, then apply them
/// all.
///
/// Throws:
///   Error: invalid_params naming the first 64 refused entries; the style is
///   not changed.
void editStyle(TColorStyle& style, const QJsonArray& params,
               const QJsonArray& colors, const QString& what);
/// The style as a saved package reopens it, with its name.
std::unique_ptr<TColorStyle> canonicalCopy(const Context& context,
                                           const TColorStyle& style,
                                           bool vectorPalette);
/// The result of the style tools for one style of a palette.
QJsonObject describeStyle(TPalette* palette, int id, bool changed);

/// While in scope, native texture styles decode their files against this
/// scene's folder (the native current scene is process-global); the scene is
/// forgotten again when the scope ends, so no pointer outlives its scene.
class SceneScope final {
public:
  explicit SceneScope(ToonzScene* scene);
  ~SceneScope();
  SceneScope(const SceneScope&)            = delete;
  SceneScope& operator=(const SceneScope&) = delete;
};

/// The coded path of a document-owned texture file,
/// `$scenefolder/assets/textures/<sha256>.png`, the same in a draft, a saved
/// package and its reopened copy.
QString texturePathFor(const QByteArray& hexSha256);
/// The SHA-256 (64 hex digits) a document-owned texture path names, or empty
/// for any other path.
QString textureHash(const QString& codedPath);
/// {file_sha256, width, height} of a texture style whose file is present and
/// hashes to its name, else null.
QJsonValue textureInfo(ToonzScene* scene, const TColorStyle& style);
/// Copy every document-owned texture file of the scene's palettes into a
/// package directory, verified against its name.
///
/// Throws:
///   Error: package_write_failed when a file is missing or changed.
void writeTextureFiles(ToonzScene& scene, const QString& directory);
/// Check that every texture file of a reopened scene is present and hashes
/// to its name.
///
/// Throws:
///   Error: invalid_package with details.section textures.
void requireTextureFiles(ToonzScene& scene);
/// palette.texture_style.create.
QJsonObject createTextureStyle(Context& context, Document& document,
                               const QJsonObject& params);

/// Whether a style is the solid placeholder palette.style.remap leaves in the
/// slot of a removed style: unpaged, native deleted color, no keys, unlinked.
bool isTombstone(const TColorStyle& style);
/// palette.style.remap and its input properties.
QJsonObject remapStyles(Context& context, Document& document,
                        const QJsonObject& params);
QJsonObject remapInputProperties();
/// Check that no drawing of the level refers to a removed style.
///
/// Throws:
///   Error: unsupported_style with reason tombstone_in_use.
void requireTombstonesUnused(TXshSimpleLevel& level);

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
