#include "automation_drawing_common.h"
#include "automation_plastic.h"
#include "automation_audio.h"
#include "automation_files.h"
#include "automation_meta_model.h"
#include "automation_vector_opacity.h"

#include "tmetaimage.h"
#include "tpalette.h"
#include "trasterimage.h"
#include "tstroke.h"
#include "ttoonzimage.h"
#include "tvectorimage.h"
#include "toonz/levelproperties.h"
#include "toonz/levelset.h"
#include "toonz/toonzscene.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <map>

namespace GroundzeroAutomation {
namespace DrawingCommon {

[[noreturn]] void invalid(const QString& message) {
  throw Error("invalid_params", message);
}

void keys(const QJsonObject& object, const QStringList& allowed) {
  for (auto it = object.begin(); it != object.end(); ++it)
    if (!allowed.contains(it.key())) invalid("Unknown field: " + it.key());
}

double number(const QJsonObject& object, const QString& key, double minimum,
              double maximum) {
  const auto value    = object.value(key);
  const double result = value.toDouble();
  if (!value.isDouble() || !std::isfinite(result) || result < minimum ||
      result > maximum)
    invalid(key + " must be a finite number in the advertised range");
  return result;
}

int integer(const QJsonObject& object, const QString& key, int minimum,
            int maximum) {
  const double value = number(object, key, minimum, maximum);
  if (value != std::floor(value)) invalid(key + " must be an integer");
  return static_cast<int>(value);
}

bool boolean(const QJsonObject& object, const QString& key, bool fallback) {
  if (!object.contains(key)) return fallback;
  if (!object.value(key).isBool()) invalid(key + " must be a boolean");
  return object.value(key).toBool();
}

QJsonArray array(const QJsonObject& object, const QString& key, int minimum,
                 int maximum) {
  const auto value = object.value(key);
  if (!value.isArray()) invalid(key + " must be an array");
  const auto result = value.toArray();
  if (result.size() < minimum || result.size() > maximum)
    invalid(key + " has an unsupported item count");
  return result;
}

TFrameId frameId(const QJsonObject& params, const QString& key) {
  if (!params.value(key).isObject())
    invalid(key + " must be a drawing identity object");
  const auto value = params.value(key).toObject();
  keys(value, {"number", "suffix"});
  const int frame   = integer(value, "number", 1, 999999);
  const auto suffix = value.value("suffix");
  if (!suffix.isString() ||
      !QRegularExpression(QRegularExpression::anchoredPattern("[a-z]{0,8}"))
           .match(suffix.toString())
           .hasMatch())
    invalid(
        "Drawing suffix must contain zero to eight lowercase ASCII letters");
  return TFrameId(frame, suffix.toString());
}

void validateFrameNumber(TXshSimpleLevel* level, const TFrameId& frame) {
  if (level->getType() == PLI_XSHLEVEL && frame.getNumber() > kMaxVectorFrame)
    throw Error("unsupported_drawing_id",
                "Native PLI drawing numbers must be between 1 and 65535");
}

QJsonObject frameJson(const TFrameId& frame) {
  return {{"number", frame.getNumber()}, {"suffix", frame.getLetter()}};
}

TXshSimpleLevel* simpleLevel(Document& document, const QJsonObject& params) {
  auto* level =
      document.level(requiredString(params, "level_id"))->getSimpleLevel();
  if (!level)
    throw Error("unsupported_type",
                "Drawing operations require a simple level");
  return level;
}

TImageP imageFor(TXshSimpleLevel* level, const TFrameId& frame) {
  if (!level->isFid(frame))
    throw Error("not_found", "Drawing identity does not exist");
  const auto image = level->getFrame(frame, false);
  if (!image)
    throw Error("asset_unavailable", "The native drawing could not be loaded");
  return image;
}

void sharing(const QJsonObject& params) {
  if (requiredString(params, "sharing") != "all_exposures")
    invalid(
        "sharing must be all_exposures; clone the drawing to edit an "
        "independent use");
}

TPalette* paletteFor(TXshSimpleLevel* level, bool write) {
  if (level->getType() != PLI_XSHLEVEL && level->getType() != TZP_XSHLEVEL)
    throw Error("unsupported_type",
                "Palette operations require a vector or Toonz raster level");
  auto* palette = level->getPalette();
  if (!palette)
    throw Error("unsupported_type", "This level has no native palette");
  if (write && palette->isLocked())
    throw Error("locked", "The level palette is locked");
  return palette;
}

int styleId(const QJsonObject& params, TPalette* palette, const QString& key) {
  const int id = integer(params, key, 0,
                         std::min(kMaxStyles, palette->getStyleCount()) - 1);
  if (!palette->getStyle(id)) invalid("The palette style does not exist");
  return id;
}

int pagedStyleId(const QJsonObject& params, TPalette* palette,
                 const QString& key) {
  const int id = styleId(params, palette, key);
  if (!palette->getStylePage(id))
    throw Error("unsupported_style", "The style is not on a palette page.",
                {{"style_id", id},
                 {"native_tag", palette->getStyle(id)->getTagId()},
                 {"kind", "unpaged"},
                 {"reason", "not_paged"}});
  return id;
}

QString imageFormat(const TImageP& image) {
  if (TVectorImageP(image)) return "vector";
  if (TToonzImageP(image)) return "toonzRaster";
  const TRasterImageP raster = image;
  if (raster && TRaster32P(raster->getRaster())) return "rgba8";
  throw Error("unsupported_type",
              "Only vector, RGBA8 and Toonz raster drawings are admitted");
}

QJsonObject imageSummary(TXshSimpleLevel* level, const TFrameId& frame) {
  const auto image     = imageFor(level, frame);
  const QString format = imageFormat(image);
  QJsonObject result{{"drawing_id", frameJson(frame)},
                     {"format", format},
                     {"sharing", "all_exposures"}};
  const TVectorImageP vector = image;
  if (vector) {
    result.insert("coordinate_space", "drawing_native");
    result.insert("stroke_count", static_cast<int>(vector->getStrokeCount()));
    result.insert("thickness", "native_radius");
    return result;
  }
  double dx = 0.0, dy = 0.0;
  const TRasterImageP raster = image;
  if (raster)
    raster->getDpi(dx, dy);
  else
    TToonzImageP(image)->getDpi(dx, dy);
  result.insert("width", image->raster()->getLx());
  result.insert("height", image->raster()->getLy());
  result.insert("dpi", QJsonArray{dx, dy});
  result.insert("coordinate_space", "raster_pixels_lower_left");
  result.insert("channels",
                format == "rgba8" ? "rgba8_premultiplied" : "ink_paint_tone");
  return result;
}

namespace {

// A native call that returns nothing can still refuse: the drawing is checked
// to be in the level afterwards, and a refusal that changed nothing is not
// reported as a partial change.
void setDrawing(Context& context, TXshSimpleLevel* level, const TFrameId& frame,
                const TImageP& image) {
  const bool changed = context.mutationStarted();
  context.markMutationStarted();
  if (!writeFaultFires(context, "native:set-frame"))
    level->setFrame(frame, image);
  if (!level->isFid(frame) || !level->getFrame(frame, false)) {
    if (!changed) context.resetMutationStarted();
    throw Error("native_error",
                "The native level did not take the drawing; nothing changed.",
                {{"reason", "silent_refusal"},
                 {"drawing", QString::fromStdString(frame.expand())}});
  }
  level->touchFrame(frame);
}

}  // namespace

void publish(Context& context, TXshSimpleLevel* level, const TFrameId& frame,
             const TImageP& image) {
  if (const TVectorImageP vector = image) {
    publish(
        context, level, frame,
        VectorBase::canonicalVector(context, vector, paletteFor(level), frame));
    return;
  }
  setDrawing(context, level, frame, image);
}

void publish(Context& context, TXshSimpleLevel* level, const TFrameId& frame,
             const VectorBase::CanonicalVector& canonical) {
  setDrawing(context, level, frame, TImageP(canonical.image.getPointer()));
}

void rasterDimensions(int width, int height) {
  if (width < 1 || height < 1 || width > 8192 || height > 8192 ||
      static_cast<qint64>(width) * height > kMaxPixels)
    invalid(
        "Raster dimensions must be at most 8192 per axis and 16777216 pixels");
}

void compatibleRaster(TXshSimpleLevel* level, const TDimension& size,
                      double dpi) {
  if (level->isEmpty()) return;
  const auto* properties = level->getProperties();
  const auto levelDpi =
      properties->getDpiPolicy() == LevelProperties::DP_CustomDpi
          ? properties->getDpi()
          : properties->getImageDpi();
  if (properties->getImageRes() != size || levelDpi != TPointD(dpi, dpi))
    invalid(
        "Raster drawings in this level must have identical dimensions and DPI");
}

void initializeRaster(Context& context, TXshSimpleLevel* level,
                      const TDimension& size, double dpi) {
  if (!level->isEmpty()) return;
  context.markMutationStarted();
  auto* properties = level->getProperties();
  properties->setImageRes(size);
  properties->setImageDpi(TPointD(dpi, dpi));
  properties->setDpi(TPointD(dpi, dpi));
  properties->setDpiPolicy(LevelProperties::DP_ImageDpi);
}

TVectorImageP vectorFor(TXshSimpleLevel* level, const TFrameId& frame) {
  const TVectorImageP vector = imageFor(level, frame);
  if (!vector)
    throw Error("unsupported_type", "This operation requires a vector drawing");
  if (vector->getStrokeCount() > kMaxStrokes)
    throw Error("resource_limit",
                "Vector operation is limited to 4096 strokes per drawing");
  int pointCount = 0;
  for (UINT i = 0; i < vector->getStrokeCount(); ++i) {
    pointCount += vector->getStroke(i)->getControlPointCount();
    if (pointCount > 32768)
      throw Error(
          "resource_limit",
          "Vector operation is limited to 32768 control points per drawing");
  }
  return vector;
}

TPixel32 color(const QJsonObject& params, bool premultiplied) {
  const int r = integer(params, "r", 0, 255), g = integer(params, "g", 0, 255);
  const int b = integer(params, "b", 0, 255), a = integer(params, "a", 0, 255);
  if (premultiplied && (r > a || g > a || b > a))
    invalid("Premultiplied pixel RGB channels must not exceed alpha");
  return TPixel32(r, g, b, a);
}

QJsonObject colorJson(const TPixel32& pixel) {
  return {{"r", pixel.r}, {"g", pixel.g}, {"b", pixel.b}, {"a", pixel.m}};
}

QJsonObject typed(const QString& type) { return {{"type", type}}; }

QJsonObject range(int minimum, int maximum) {
  return {{"type", "integer"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject choice(const QStringList& values) {
  QJsonArray items;
  for (const auto& value : values) items.append(value);
  return {{"type", "string"}, {"enum", items}};
}

QJsonObject drawingIdentity(int maximum) {
  return {{"type", "object"},
          {"description",
           "Drawing number: 1..65535 for vector PLI, 1..999999 for raster; "
           "suffixes are zero to eight lowercase ASCII letters"},
          {"additionalProperties", false},
          {"properties",
           QJsonObject{{"number", range(1, maximum)},
                       {"suffix", QJsonObject{{"type", "string"},
                                              {"pattern", "^[a-z]{0,8}$"}}}}},
          {"required", QJsonArray{"number", "suffix"}}};
}

QJsonObject target(bool drawing) {
  QJsonObject result{{"document_id", typed("string")},
                     {"level_id", typed("string")}};
  if (drawing) result.insert("drawing_id", drawingIdentity());
  return result;
}

QJsonObject rgbaSchema() {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", QJsonObject{{"r", range(0, 255)},
                                     {"g", range(0, 255)},
                                     {"b", range(0, 255)},
                                     {"a", range(0, 255)}}},
          {"required", QJsonArray{"r", "g", "b", "a"}}};
}

QJsonObject boundedArray(const QJsonObject& items, int minimum, int maximum) {
  return {{"type", "array"},
          {"items", items},
          {"minItems", minimum},
          {"maxItems", maximum}};
}

}  // namespace DrawingCommon

namespace {

using namespace DrawingCommon;

void validateVectorProfile(TXshSimpleLevel* level, const TFrameId& frame) {
  const auto vector = vectorFor(level, frame);
  validateVectorOpacity(vector);
  for (UINT index = 0; index < vector->getStrokeCount(); ++index)
    validateNativeStroke(*vector->getStroke(index), paletteFor(level));
}

void validateDrawingId(TXshSimpleLevel* level, const TFrameId& frame) {
  if (frame.getNumber() < 1 || frame.getNumber() > 999999 ||
      !QRegularExpression(QRegularExpression::anchoredPattern("[a-z]{0,8}"))
           .match(frame.getLetter())
           .hasMatch())
    throw Error("unsupported_drawing_id",
                "Persistence requires drawing numbers 1..999999 and lowercase "
                "ASCII suffixes");
  validateFrameNumber(level, frame);
}

void validateFrameProfile(TXshSimpleLevel* level, const TFrameId& frame) {
  validateDrawingId(level, frame);
  const auto image  = imageFor(level, frame);
  const auto format = imageFormat(image);
  static const std::map<int, QString> formats{{PLI_XSHLEVEL, "vector"},
                                              {TZP_XSHLEVEL, "toonzRaster"},
                                              {OVL_XSHLEVEL, "rgba8"}};
  if (formats.at(level->getType()) != format)
    throw Error("unsupported_type",
                "Drawing image type does not match its level type");
  if (image->raster())
    rasterDimensions(image->raster()->getLx(), image->raster()->getLy());
  else
    validateVectorProfile(level, frame);
}

// A sub-xsheet or annotation text level holds no drawings or files: it costs
// nothing here.
bool budgetFree(TLevelSet* levels, int index) {
  TXshLevel* level = levels->getLevel(index);
  return level->getSoundLevel() || level->getChildLevel() ||
         level->getSoundTextLevel();
}

TXshSimpleLevel* budgetLevel(TLevelSet* levels, int index) {
  auto* level = levels->getLevel(index)->getSimpleLevel();
  if (!level)
    throw Error("unsupported_type",
                "Asset accounting requires native simple drawing levels");
  return level;
}

qint64 paletteAssetBytes(TPalette* palette) {
  if (!palette) return 0;
  const int styles = palette->getStyleCount();
  if (styles > kMaxStyles)
    throw Error("resource_limit", "Palette exceeds the 4096-style limit");
  qint64 snapshots = styles;
  for (int id = 0; id < styles; ++id) {
    const int keys = palette->getKeyframeCount(id);
    if (keys > 4096)
      throw Error("resource_limit", "A style has more than 4096 keyframes");
    snapshots += keys;
  }
  if (palette->getPageCount() > kMaxPages)
    throw Error("resource_limit", "Palette exceeds the 128-page limit");
  return snapshots * AutomationStyleBytes +
         qint64(palette->getPageCount()) * AutomationPageBytes;
}

void requireAssetCounts(TLevelSet* levels, int additionalDrawings,
                        int additionalLevels) {
  const qint64 levelCount = qint64(levels->getLevelCount()) + additionalLevels;
  if (levelCount < 0 || levelCount > 256)
    throw Error("resource_limit", "The document admits at most 256 levels");
  qint64 drawings = additionalDrawings;
  for (int index = 0; index < levels->getLevelCount(); ++index)
    if (!budgetFree(levels, index))
      drawings += budgetLevel(levels, index)->getFrameCount();
  if (drawings < 0 || drawings > 4096)
    throw Error("resource_limit", "The document admits at most 4096 drawings");
}

qint64 sceneAssetBytes(TLevelSet* levels) {
  qint64 bytes = 0;
  for (int index = 0; index < levels->getLevelCount(); ++index) {
    if (auto* sound = levels->getLevel(index)->getSoundLevel()) {
      bytes += automationSoundBytes(*sound);
      continue;
    }
    if (budgetFree(levels, index)) continue;
    bytes += automationLevelBytes(*budgetLevel(levels, index));
  }
  return bytes;
}

}  // namespace

using namespace DrawingCommon;

qint64 automationRasterBytes(int width, int height) {
  rasterDimensions(width, height);
  return qint64(width) * height * 4 + AutomationDrawingOverheadBytes;
}

qint64 automationImageBytes(const TImageP& image) {
  if (!image)
    throw Error("asset_unavailable",
                "Cannot estimate a missing native drawing");
  if (dynamic_cast<const TMetaImage*>(image.getPointer()))
    return AutomationDrawingOverheadBytes +
           Meta::serializedBytes(Meta::objectsOf(image));
  if (image->getType() == TImage::MESH)
    return AutomationDrawingOverheadBytes + automationMeshBytes(image);
  imageFormat(image);
  if (const TRasterP raster = image->raster())
    return automationRasterBytes(raster->getLx(), raster->getLy());
  const TVectorImageP vector = image;
  qint64 bytes               = AutomationDrawingOverheadBytes;
  for (UINT index = 0; index < vector->getStrokeCount(); ++index)
    bytes += qint64(vector->getStroke(index)->getControlPointCount()) * 64 +
             1024 +
             qint64(vector->getStroke(index)->getOpacityProfile().size()) *
                 sizeof(TPointD);
  return bytes;
}

qint64 automationLevelBytes(TXshSimpleLevel& level) {
  qint64 bytes = paletteAssetBytes(level.getPalette());
  for (const auto& frame : level.getFids())
    bytes += automationImageBytes(imageFor(&level, frame));
  return bytes;
}

void requireAssetGrowth(ToonzScene& scene, qint64 additionalBytes,
                        int additionalDrawings, int additionalLevels) {
  auto* levels = scene.getLevelSet();
  requireAssetCounts(levels, additionalDrawings, additionalLevels);
  const qint64 bytes = sceneAssetBytes(levels);
  if (additionalBytes < -bytes ||
      additionalBytes > AutomationAssetLimitBytes - bytes)
    throw Error("resource_limit",
                "The document exceeds the 256 MiB native asset estimate; "
                "reduce drawing dimensions, geometry, or palette keys");
}

void validateDrawingProfile(TXshSimpleLevel* level) {
  if (level->getType() != PLI_XSHLEVEL && level->getType() != TZP_XSHLEVEL &&
      level->getType() != OVL_XSHLEVEL)
    throw Error(
        "unsupported_type",
        "Persistence admits only vector, Toonz raster and RGBA8 levels");
  if (level->getFrameCount() > 4096)
    throw Error("resource_limit",
                "Persistence admits at most 4096 drawings per level");
  if (level->getType() != OVL_XSHLEVEL)
    validatePaletteProfile(paletteFor(level), level->getType() == PLI_XSHLEVEL
                                                  ? kMaxVectorFrame
                                                  : 999999);
  for (const auto& frame : level->getFids()) validateFrameProfile(level, frame);
}

QString drawingProfileLimit(TXshSimpleLevel* level, TPalette* palette,
                            QString& detail) {
  if (level->getType() != PLI_XSHLEVEL && level->getType() != TZP_XSHLEVEL &&
      level->getType() != OVL_XSHLEVEL) {
    detail = "Only vector, Toonz raster and RGBA8 levels are admitted.";
    return "format";
  }
  if (level->getFrameCount() > 4096) {
    detail = QString("The level has %1 drawings; at most 4096 are admitted.")
                 .arg(level->getFrameCount());
    return "drawing_limit";
  }
  try {
    for (const auto& frame : level->getFids()) validateDrawingId(level, frame);
  } catch (const Error& error) {
    detail = error.message;
    return "format";
  }
  if (level->getType() != PLI_XSHLEVEL) {
    const TDimension size = level->getProperties()->getImageRes();
    try {
      rasterDimensions(size.lx, size.ly);
    } catch (const Error&) {
      detail = QString(
                   "Drawings are %1 by %2 pixels; at most 8192 per axis "
                   "and 16777216 pixels are admitted.")
                   .arg(size.lx)
                   .arg(size.ly);
      return "raster_size";
    }
  }
  if (level->getType() == OVL_XSHLEVEL) return QString();
  try {
    if (!palette)
      throw Error("unsupported_palette", "The level has no palette.");
    validatePaletteProfile(
        palette, level->getType() == PLI_XSHLEVEL ? kMaxVectorFrame : 999999);
  } catch (const Error& error) {
    detail = error.message;
    return "palette_limit";
  }
  return QString();
}

}  // namespace GroundzeroAutomation
