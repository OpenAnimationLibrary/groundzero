#include "automation_palette_types.h"

#include "automation_drawing_common.h"

#include "automation_files.h"

#include "tcolorstyles.h"
#include "tlevel.h"
#include "tlevel_io.h"
#include "timage_io.h"
#include "tstream.h"
#include "tvectorimage.h"
#include "tfilepath.h"
#include "tpalette.h"

#include <QCryptographicHash>
#include <QDir>
#include <QJsonDocument>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <vector>

namespace GroundzeroAutomation {

using namespace DrawingCommon;

namespace PaletteTypes {
namespace {

constexpr int kMaxParams  = 64;
constexpr int kMaxColors  = 8;
constexpr int kMaxTypes   = 256;
constexpr int kTypesPage  = 128;
constexpr double kMaxReal = 1.0e9;

constexpr const char* kSolidWriters      = "palette.create_style,palette.update_style";
constexpr const char* kProceduralWriters =
    "palette.create_style,palette.style.set_params,palette.style.replace_type";
constexpr const char* kTextureWriters =
    "palette.texture_style.create,palette.style.set_params";
constexpr const char* kGradientWriters =
    "palette.create_style,palette.gradient.set,palette.style.replace_type";
constexpr const char* kNoWriters = "";

const std::vector<Kind>& kinds() {
  static const std::vector<Kind> table{
      {3, "solid", "solid", Vector | Raster, "none", nullptr, kSolidWriters},
      {2, "centerline", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {1125, "moving_solid", "region_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {1127, "shadow", "region_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {1135, "shadow2", "region_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {1128, "rubber_fill", "region_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {1129, "point_shadow_fill", "region_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {1130, "dotted_fill", "region_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {1131, "checked_fill", "region_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {1132, "artistic_solid", "region_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {1143, "chalk_fill", "region_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {1136, "chess_fill", "region_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {1137, "stripe_fill", "region_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {1140, "circle_stripe_fill", "region_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {1141, "mosaic_fill", "region_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {1142, "patch_fill", "region_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {1138, "linear_gradient", "gradient", Vector, "none", nullptr,
       kGradientWriters},
      {1139, "radial_gradient", "gradient", Vector, "none", nullptr,
       kGradientWriters},
      {103, "fur", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {104, "chain", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {106, "spray", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {107, "graphic_pen", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {111, "dotted_line", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {108, "rope", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {109, "crystallize", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {136, "braid", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {113, "sketch", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {114, "bubble", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {117, "tissue", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {135, "bicolor", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {120, "normal", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {123, "chalk", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {125, "blend", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {126, "twirl", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {127, "saw_tooth", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {138, "multi_line", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {129, "zigzag", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {130, "sin", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {133, "frieze", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {132, "dual_color", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {134, "long_blend", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {141, "matrioska", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {201, "flow_line", "stroke_procedural", Vector, "none", nullptr,
       kProceduralWriters},
      {4, "texture", "texture", Vector, "document_file", nullptr,
       kTextureWriters},
      {2000, "raster_pattern", "pattern", Vector, "library_resource",
       "library_resource", kNoWriters},
      {2800, "vector_pattern", "pattern", Vector, "library_resource",
       "library_resource", kNoWriters},
      {3000, "vector_brush", "brush_resource", Vector, "library_resource",
       "reserved_brush_resources", kNoWriters},
      {4001, "mypaint", "brush_resource", Vector | Raster, "library_resource",
       "reserved_brush_resources", kNoWriters},
      {1150, "airbrush_raster", "raster_special", Raster, "none",
       "not_offered_by_editor", kNoWriters},
      {1151, "no_color_raster", "raster_special", Raster, "none",
       "not_offered_by_editor", kNoWriters},
      {1160, "blend_raster", "raster_special", Raster, "none",
       "not_offered_by_editor", kNoWriters},
      {2001, "cleanup_color", "cleanup", Cleanup, "none",
       "cleanup_palette_only", kNoWriters},
      {2002, "cleanup_black", "cleanup", Cleanup, "none",
       "cleanup_palette_only", kNoWriters},
  };
  return table;
}

const Kind* findKind(int tag) {
  for (const auto& row : kinds())
    if (row.tag == tag) return &row;
  return nullptr;
}

QJsonArray splitList(const char* text) {
  QJsonArray result;
  for (const auto& item : QString(text).split(',', Qt::SkipEmptyParts))
    result.append(item);
  return result;
}

QJsonArray paletteList(unsigned mask) {
  QJsonArray result;
  if (mask & Vector) result.append("vector");
  if (mask & Raster) result.append("toonz_raster");
  if (mask & Cleanup) result.append("cleanup");
  return result;
}

QString kindName(const TColorStyle& style) {
  const Kind* row = findKind(style.getTagId());
  return row ? row->name : "unregistered";
}

const char* typeName(TColorStyle::ParamType type) {
  switch (type) {
  case TColorStyle::BOOL:
    return "bool";
  case TColorStyle::INT:
    return "int";
  case TColorStyle::ENUM:
    return "enum";
  case TColorStyle::DOUBLE:
    return "double";
  case TColorStyle::FILEPATH:
    return "file_path";
  }
  throw Error("internal_error", "Unknown native style parameter type");
}

QJsonValue finite(double value) {
  if (!std::isfinite(value) || std::abs(value) > kMaxReal)
    throw Error("native_error",
                "A style parameter is outside the finite published range");
  return value;
}

// A range limit the published schema cannot hold (beyond 1e9 or not finite)
// is reported as null: no bound.
QJsonValue bound(double limit) {
  if (!std::isfinite(limit) || std::abs(limit) > kMaxReal) return QJsonValue();
  return limit;
}

QStringList enumItems(const TColorStyle& style, int index) {
  QStringList items;
  style.getParamRange(index, items);
  return items;
}

QJsonValue enumValue(const TColorStyle& style, int index) {
  const auto items = enumItems(style, index);
  const int value  = style.getParamValue(TColorStyle::int_tag(), index);
  if (value < 0 || value >= items.size())
    throw Error("native_error", "An enum style parameter is outside its items");
  return items.at(value);
}

QJsonValue paramValue(const TColorStyle& style, int index) {
  switch (style.getParamType(index)) {
  case TColorStyle::BOOL:
    return style.getParamValue(TColorStyle::bool_tag(), index);
  case TColorStyle::INT:
    return style.getParamValue(TColorStyle::int_tag(), index);
  case TColorStyle::ENUM:
    return enumValue(style, index);
  case TColorStyle::DOUBLE:
    return finite(style.getParamValue(TColorStyle::double_tag(), index));
  case TColorStyle::FILEPATH:
    // TFilePath spells the path with '\' on Windows; results use '/'.
    return QDir::fromNativeSeparators(QString::fromStdWString(
        style.getParamValue(TColorStyle::TFilePath_tag(), index)
            .getWideString()));
  }
  throw Error("internal_error", "Unknown native style parameter type");
}

void requireParamCount(const TColorStyle& style) {
  if (style.getParamCount() > kMaxParams ||
      style.getColorParamCount() > kMaxColors)
    throw Error("resource_limit",
                "A style has more than 64 parameters or 8 colors");
}

QString paramName(const TColorStyle& style, int index) {
  const QString name = style.getParamNames(index);
  return name.isEmpty() ? QString("parameter_%1").arg(index) : name;
}

QJsonArray paramsOf(const TColorStyle& style) {
  requireParamCount(style);
  QJsonArray result;
  for (int index = 0; index < style.getParamCount(); ++index)
    result.append(QJsonObject{{"index", index},
                              {"native_name", paramName(style, index)},
                              {"value", paramValue(style, index)}});
  return result;
}

QJsonArray colorsOf(const TColorStyle& style) {
  requireParamCount(style);
  QJsonArray result;
  for (int index = 0; index < style.getColorParamCount(); ++index)
    result.append(colorJson(style.getColorParamValue(index)));
  return result;
}

QJsonValue paramDefault(const TColorStyle& style, int index) {
  if (!style.hasParamDefault(index)) return QJsonValue();
  std::unique_ptr<TColorStyle> copy(style.clone());
  copy->setParamDefault(index);
  return paramValue(*copy, index);
}

QJsonObject paramRecord(const TColorStyle& style, int index) {
  const auto type = style.getParamType(index);
  QJsonValue minimum;
  QJsonValue maximum;
  QJsonArray items;
  if (type == TColorStyle::INT) {
    int low = 0, high = 0;
    style.getParamRange(index, low, high);
    minimum = bound(low);
    maximum = bound(high);
  } else if (type == TColorStyle::DOUBLE) {
    double low = 0, high = 0;
    style.getParamRange(index, low, high);
    minimum = bound(low);
    maximum = bound(high);
  } else if (type == TColorStyle::ENUM || type == TColorStyle::FILEPATH) {
    for (const auto& item : enumItems(style, index)) items.append(item);
  }
  return {{"index", index},
          {"native_name", paramName(style, index)},
          {"type", typeName(type)},
          {"minimum", minimum},
          {"maximum", maximum},
          {"items", items},
          {"default", type == TColorStyle::FILEPATH ? QJsonValue()
                                                    : paramDefault(style, index)},
          {"writable", type != TColorStyle::FILEPATH}};
}

QJsonArray colorParamRecords(const TColorStyle& style) {
  QJsonArray result;
  for (int index = 0; index < style.getColorParamCount(); ++index)
    result.append(QJsonObject{{"index", index},
                              {"native_name", QString("color_%1").arg(index)}});
  return result;
}

QJsonObject typeRecord(int tag, const Kind* row) {
  std::unique_ptr<TColorStyle> prototype(TColorStyle::create(tag));
  requireParamCount(*prototype);
  std::vector<int> obsolete;
  prototype->getObsoleteTagIds(obsolete);
  QJsonArray obsoleteTags;
  for (const int old : obsolete) obsoleteTags.append(old);
  QJsonArray params;
  for (int index = 0; index < prototype->getParamCount(); ++index)
    params.append(paramRecord(*prototype, index));
  const bool refused = row->refusal != nullptr;
  return {{"tag", tag},
          {"kind", row->name},
          {"category", row->category},
          {"obsolete_tags", obsoleteTags},
          {"palettes", paletteList(row->palettes)},
          {"region", prototype->isRegionStyle()},
          {"stroke", prototype->isStrokeStyle()},
          {"raster", prototype->isRasterStyle()},
          {"file_reference", row->file},
          {"admission", refused ? "refused" : "admitted"},
          {"refusal", refused ? QJsonValue(row->refusal) : QJsonValue()},
          {"params", params},
          {"color_params", colorParamRecords(*prototype)},
          {"writer_tools", splitList(row->writers)}};
}

bool suitsPalette(const Kind& row, const QString& palette) {
  if (palette == "vector") return row.palettes & Vector;
  if (palette == "toonz_raster") return row.palettes & Raster;
  return true;
}


[[noreturn]] void refuseRoundTrip(const QString& message) {
  throw Error("native_error", message,
              {{"reason", "canonical_round_trip"}});
}

// Whether a parameter holds a value the native format can store and read
// back: an enum index of its items, a finite number of the published size.
// The native range is checked when a tool sets a value, not here: a class's
// own default can lie outside its declared range, and a stored value sits
// within one 16.16 step of it.
bool paramStorable(const TColorStyle& style, int index) {
  switch (style.getParamType(index)) {
  case TColorStyle::ENUM: {
    const int value = style.getParamValue(TColorStyle::int_tag(), index);
    return value >= 0 && value < enumItems(style, index).size();
  }
  case TColorStyle::DOUBLE: {
    const double value = style.getParamValue(TColorStyle::double_tag(), index);
    return std::isfinite(value) && std::abs(value) <= kMaxReal;
  }
  case TColorStyle::INT:
    return std::abs(style.getParamValue(TColorStyle::int_tag(), index)) <=
           kMaxReal;
  case TColorStyle::BOOL:
  case TColorStyle::FILEPATH:
    return true;
  }
  return false;
}

QString paramsProblem(const TColorStyle& style) {
  if (style.getParamCount() > kMaxParams ||
      style.getColorParamCount() > kMaxColors)
    return "too_many_params";
  for (int index = 0; index < style.getParamCount(); ++index)
    if (!paramStorable(style, index))
      return QString("param_not_storable:%1").arg(index);
  return QString();
}

void saveFrame(const TFilePath& path, const TPaletteP& palette) {
  TLevelWriterP writer(path);
  if (!writer) refuseRoundTrip("The native level writer is unavailable.");
  writer->setPalette(palette.getPointer());
  const TImageWriterP frame = writer->getFrameWriter(TFrameId(1));
  if (!frame) refuseRoundTrip("The native frame writer is unavailable.");
  TVectorImageP image(new TVectorImage());
  image->setPalette(palette.getPointer());
  frame->save(image);
  writer->finalize();
}

TPaletteP throughPli(const PrivateDirectory& scratch, const TPaletteP& palette) {
  const TFilePath path(scratch.filePath("styles.pli").toStdWString());
  saveFrame(path, palette);
  TLevelReaderP reader(path);
  if (!reader) refuseRoundTrip("The native level reader is unavailable.");
  const TLevelP info = reader->loadInfo();
  if (!info || !info->getPalette())
    refuseRoundTrip("The native level reader found no palette.");
  return info->getPalette();
}

TPaletteP throughTpl(const PrivateDirectory& scratch, const TPaletteP& palette) {
  const TFilePath path(scratch.filePath("styles.tpl").toStdWString());
  {
    TOStream os(path);
    os.openChild("palette");
    palette->saveData(os);
    os.closeChild();
    if (!os.checkStatus()) refuseRoundTrip("The native palette writer failed.");
  }
  TIStream is(path);
  std::string tag;
  if (!is || !is.matchTag(tag) || tag != "palette")
    refuseRoundTrip("The native palette reader found no palette.");
  TPaletteP loaded(new TPalette());
  loaded->loadData(is);
  is.matchEndTag();
  return loaded;
}

QJsonObject styleTypes(const QJsonObject& params) {
  const int offset      = integerParam(params, "offset", 0, kMaxTypes, 0);
  const int limit       = integerParam(params, "limit", 1, kTypesPage, kTypesPage);
  const QString palette = params.value("palette").toString("any");
  std::vector<int> tags;
  TColorStyle::getAllTags(tags);
  std::sort(tags.begin(), tags.end());
  std::vector<std::pair<int, const Kind*>> listed;
  QJsonArray unlisted;
  for (const int tag : tags) {
    const Kind* row = findKind(tag);
    if (!row) {
      if (unlisted.size() < 16) unlisted.append(tag);
      continue;
    }
    if (suitsPalette(*row, palette)) listed.emplace_back(tag, row);
  }
  const int total = int(listed.size());
  const int end   = std::min(total, offset + limit);
  QJsonArray types;
  for (int index = std::min(offset, total); index < end; ++index)
    types.append(typeRecord(listed[index].first, listed[index].second));
  return {{"profile", "styles-v1"},
          {"types", types},
          {"total", total},
          {"next_offset", end < total ? QJsonValue(end) : QJsonValue()},
          {"unregistered_tags_seen", unlisted}};
}

}  // namespace

QJsonObject inspectFields(TPalette* palette, int id, ToonzScene* scene) {
  const TColorStyle& style = *palette->getStyle(id);
  const Kind* row          = findKind(style.getTagId());
  const bool paged         = palette->getStylePage(id) != nullptr;
  return {{"kind", kindName(style)},
          {"type", QJsonObject{{"tag", style.getTagId()},
                               {"admission", row && !row->refusal
                                                 ? "admitted"
                                                 : "refused"}}},
          {"params", paramsOf(style)},
          {"colors", colorsOf(style)},
          {"paged", paged},
          {"removed", !paged},
          {"texture", textureInfo(scene, style)}};
}


const Kind* kindOfTag(int tag) { return findKind(tag); }

const Kind* kindOfName(const QString& name) {
  for (const auto& row : kinds())
    if (name == row.name) return &row;
  return nullptr;
}

bool isProcedural(const Kind& kind) {
  const QString category = kind.category;
  return !kind.refusal &&
         (category == "region_procedural" || category == "stroke_procedural" ||
          category == "gradient");
}

QStringList creatableKindNames() {
  QStringList names;
  for (const auto& row : kinds()) {
    const QString category = row.category;
    if (category == "solid" || category == "region_procedural" ||
        category == "stroke_procedural" || category == "gradient")
      names.append(row.name);
  }
  return names;
}

QJsonArray styleParams(const TColorStyle& style) { return paramsOf(style); }

QJsonArray styleColors(const TColorStyle& style) { return colorsOf(style); }

QJsonObject describeTypes(const QJsonObject& params) {
  return styleTypes(params);
}

QString admissionProblem(const TColorStyle* style, bool vectorPalette) {
  if (!style) return "missing";
  const Kind* row = findKind(style->getTagId());
  if (!row) return "not_in_profile";
  if (row->refusal) return row->refusal;
  if (QString(row->category) == "texture" &&
      textureHash(QDir::fromNativeSeparators(QString::fromStdWString(
                      style->getParamValue(TColorStyle::TFilePath_tag(), 7)
                          .getWideString())))
          .isEmpty())
    return "texture_not_document_owned";
  if (!(row->palettes & (vectorPalette ? Vector : Raster)))
    return "palette_kind";
  if (!style->getGlobalName().empty() || !style->getOriginalName().empty())
    return "linked";
  return paramsProblem(*style);
}

bool admitsStyle(const TColorStyle* style, bool vectorPalette) {
  return admissionProblem(style, vectorPalette).isEmpty();
}

QJsonObject styleRecord(const TColorStyle& style) {
  const TPixel32 color = style.getMainColor();
  QJsonObject record{{"name", QString::fromStdWString(style.getName())},
                     {"color", QJsonArray{color.r, color.g, color.b, color.m}}};
  // A texture's main color is the average of its decoded file, not a value of
  // the style; its pattern color is among the colors below.
  if (style.getTagId() == 4) record.remove("color");
  if (style.getTagId() == 3) return record;
  QJsonArray values;
  for (const auto& param : paramsOf(style)) values.append(param.toObject().value("value"));
  QJsonArray colors;
  for (int index = 0; index < style.getColorParamCount(); ++index) {
    const TPixel32 value = style.getColorParamValue(index);
    colors.append(QJsonArray{value.r, value.g, value.b, value.m});
  }
  record.insert("tag", style.getTagId());
  record.insert("params", values);
  record.insert("colors", colors);
  return record;
}

QJsonObject paletteRecord(TPalette* palette) {
  QJsonArray styles;
  for (int index = 0; index < palette->getStyleCount(); ++index) {
    QJsonObject style = styleRecord(*palette->getStyle(index));
    QJsonArray keys;
    for (const auto& key : palette->getStyleAnimation(index)) {
      QJsonObject value = styleRecord(*key.second.style);
      value.insert("frame", key.first);
      value.insert("timing", int(key.second.interpolation.timing));
      value.insert("space", int(key.second.interpolation.space));
      keys.append(value);
    }
    style.insert("keys", keys);
    styles.append(style);
  }
  QJsonArray pages;
  for (int index = 0; index < palette->getPageCount(); ++index) {
    const TPalette::Page* page = palette->getPage(index);
    QJsonArray ids;
    for (int position = 0; position < page->getStyleCount(); ++position)
      ids.append(page->getStyleId(position));
    pages.append(QJsonObject{{"name", QString::fromStdWString(page->getName())},
                             {"styles", ids}});
  }
  return QJsonObject{{"styles", styles}, {"pages", pages}};
}

QString paletteDigest(TPalette* palette) {
  return "sha256:" +
         QString::fromLatin1(
             QCryptographicHash::hash(
                 QJsonDocument(paletteRecord(palette))
                     .toJson(QJsonDocument::Compact),
                 QCryptographicHash::Sha256)
                 .toHex());
}

std::vector<std::unique_ptr<TColorStyle>> canonicalStyles(
    const Context& context, const std::vector<const TColorStyle*>& styles,
    bool vectorPalette) {
  PrivateDirectory scratch(context.scratchDirectory() + "/style-XXXXXX");
  if (!scratch.isValid()) refuseRoundTrip("Cannot create a private folder.");
  try {
    TPaletteP palette(new TPalette());
    std::vector<int> ids;
    for (const TColorStyle* style : styles) {
      std::unique_ptr<TColorStyle> copy(style->clone());
      ids.push_back(palette->addStyle(copy.release()));
      palette->getPage(0)->addStyle(ids.back());
    }
    const TPaletteP back = vectorPalette
                               ? throughPli(scratch, palette)
                               : throughTpl(scratch, palette);
    std::vector<std::unique_ptr<TColorStyle>> result;
    for (std::size_t index = 0; index < ids.size(); ++index) {
      const TColorStyle* read = back->getStyle(ids[index]);
      if (!read || read->getTagId() != styles[index]->getTagId())
        refuseRoundTrip("The native palette reader changed a style's class.");
      result.emplace_back(read->clone());
      result.back()->setName(styles[index]->getName());
      result.back()->setGlobalName(styles[index]->getGlobalName());
      result.back()->setOriginalName(styles[index]->getOriginalName());
    }
    return result;
  } catch (const Error&) {
    throw;
  } catch (const TException& error) {
    refuseRoundTrip(QString::fromStdWString(error.getMessage()));
  } catch (const std::exception& error) {
    refuseRoundTrip(QString::fromLocal8Bit(error.what()));
  }
}

}  // namespace PaletteTypes

QJsonArray paletteTypeOperations() {
  QJsonArray tools;
  QJsonObject properties{{"offset", range(0, PaletteTypes::kMaxTypes)},
                         {"limit", range(1, PaletteTypes::kTypesPage)},
                         {"palette", choice({"any", "vector", "toonz_raster"})}};
  tools.append(operation(
      "palette.style_types",
      "List every color style class this build registers, with typed "
      "parameters and its styles-v1 admission. Each record has the native tag, "
      "kind name, parameter ranges, enum items and defaults, color "
      "parameters, the palettes it suits, any file it refers to and the "
      "reason a class is refused. Reads no document.",
      properties, {}));
  PaletteTypes::editCatalog(tools);
  return tools;
}

QJsonValue executePaletteTypes(Context& context, const QString& method,
                               const QJsonObject& params) {
  if (method == "palette.style_types") return PaletteTypes::describeTypes(params);
  return PaletteTypes::executeEdit(context, method, params);
}

}  // namespace GroundzeroAutomation
