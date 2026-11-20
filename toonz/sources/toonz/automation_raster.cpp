#include "automation_consequences.h"
#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_files.h"
#include "automation_level_lifecycle.h"

#include "timage_io.h"
#include "timageinfo.h"
#include "tpalette.h"
#include "trasterimage.h"
#include "tcolorstyles.h"
#include "tpixelutils.h"
#include "trop.h"
#include "tropcm.h"
#include "tsimplecolorstyles.h"
#include "ttoonzimage.h"
#include "toonz/fill.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <set>
#include <typeinfo>
#include <vector>

namespace GroundzeroAutomation {
namespace DrawingCommon {

namespace {

struct PixelRect final {
  int x, y, width, height;
};

class RasterLock final {
  TRasterP m_raster;

public:
  explicit RasterLock(TRasterP raster) : m_raster(raster) { m_raster->lock(); }
  ~RasterLock() { m_raster->unlock(); }
  RasterLock(const RasterLock&)            = delete;
  RasterLock& operator=(const RasterLock&) = delete;
};

PixelRect pixelRect(const QJsonObject& params, const TImageP& image) {
  if (requiredString(params, "coordinate_space") != "raster_pixels_lower_left")
    invalid("Pixels use raster_pixels_lower_left coordinates");
  imageFormat(image);
  if (!image->raster()) invalid("Pixel operations require a raster drawing");
  const int width = image->raster()->getLx(), height = image->raster()->getLy();
  PixelRect result{
      integer(params, "x", 0, width - 1), integer(params, "y", 0, height - 1),
      integer(params, "width", 1, width), integer(params, "height", 1, height)};
  if (result.width > width - result.x || result.height > height - result.y ||
      static_cast<qint64>(result.width) * result.height > kMaxPatch)
    invalid(
        "Pixel rectangle must fit the drawing and contain at most 16384 "
        "pixels");
  return result;
}

QJsonObject readPixels(Context&, Document& document,
                       const QJsonObject& params) {
  auto* level                = simpleLevel(document, params);
  const auto image           = imageFor(level, frameId(params));
  const auto rect            = pixelRect(params, image);
  const TRaster32P rgba      = image->raster();
  const TRasterCM32P indexed = image->raster();
  RasterLock lock(image->raster());
  QJsonArray pixels;
  for (int y = rect.y; y < rect.y + rect.height; ++y) {
    for (int x = rect.x; x < rect.x + rect.width; ++x) {
      if (rgba)
        pixels.append(colorJson(rgba->pixels(y)[x]));
      else {
        const auto pixel = indexed->pixels(y)[x];
        pixels.append(QJsonObject{{"ink", pixel.getInk()},
                                  {"paint", pixel.getPaint()},
                                  {"tone", pixel.getTone()}});
      }
    }
  }
  return {{"pixels", pixels},
          {"row_order", "bottom_to_top"},
          {"channels", rgba ? "rgba8_premultiplied" : "ink_paint_tone"}};
}

void validatePixels(const QJsonArray& pixels, bool rgba, TPalette* palette) {
  for (const auto value : pixels) {
    if (!value.isObject()) invalid("Each pixel must be a typed pixel object");
    const auto pixel = value.toObject();
    if (rgba) {
      keys(pixel, {"r", "g", "b", "a"});
      color(pixel, true);
    } else {
      keys(pixel, {"ink", "paint", "tone"});
      styleId(pixel, palette, "ink");
      styleId(pixel, palette, "paint");
      integer(pixel, "tone", 0, 255);
    }
  }
}

bool pixelsMatch(const TImageP& image, const PixelRect& rect,
                 const QJsonArray& pixels) {
  const TRaster32P rgba      = image->raster();
  const TRasterCM32P indexed = image->raster();
  RasterLock lock(image->raster());
  int offset = 0;
  for (int y = rect.y; y < rect.y + rect.height; ++y) {
    for (int x = rect.x; x < rect.x + rect.width; ++x) {
      const auto current =
          rgba ? colorJson(rgba->pixels(y)[x])
               : QJsonObject{{"ink", indexed->pixels(y)[x].getInk()},
                             {"paint", indexed->pixels(y)[x].getPaint()},
                             {"tone", indexed->pixels(y)[x].getTone()}};
      if (current != pixels.at(offset++).toObject()) return false;
    }
  }
  return true;
}

QJsonObject patchPixels(Context& context, Document& document,
                        const QJsonObject& params) {
  sharing(params);
  auto* level          = simpleLevel(document, params);
  const auto frame     = frameId(params);
  const auto original  = imageFor(level, frame);
  const auto rect      = pixelRect(params, original);
  const auto pixels    = array(params, "pixels", rect.width * rect.height,
                               rect.width * rect.height);
  const bool fullcolor = bool(TRaster32P(original->raster()));
  validatePixels(pixels, fullcolor, fullcolor ? nullptr : paletteFor(level));
  if (pixelsMatch(original, rect, pixels))
    return {{"pixels_changed", 0},
            {"sharing", "all_exposures"},
            {"changed", false}};
  const TImageP image(original->cloneImage());
  const TRaster32P rgba      = image->raster();
  const TRasterCM32P indexed = image->raster();
  RasterLock lock(image->raster());
  int offset = 0;
  for (int y = rect.y; y < rect.y + rect.height; ++y) {
    for (int x = rect.x; x < rect.x + rect.width; ++x) {
      const auto pixel = pixels.at(offset++).toObject();
      if (rgba)
        rgba->pixels(y)[x] = color(pixel, true);
      else
        indexed->pixels(y)[x] =
            TPixelCM32(pixel.value("ink").toInt(), pixel.value("paint").toInt(),
                       pixel.value("tone").toInt());
    }
  }
  const TRasterImageP rasterImage = image;
  if (rasterImage)
    rasterImage->setSavebox(image->raster()->getBounds());
  else
    TToonzImageP(image)->setSavebox(image->raster()->getBounds());
  publish(context, level, frame, image);
  return {{"pixels_changed", pixels.size()}, {"sharing", "all_exposures"}};
}

QString pngPath(Context& context, const QJsonObject& params, bool write) {
  const QString path =
      context.resolvePath(requiredString(params, "path"), write);
  if (QFileInfo(path).suffix().toLower() != "png")
    invalid("Only PNG artifacts are supported");
  if (write && QFileInfo::exists(path))
    throw Error("already_exists", "PNG destination exists");
  return path;
}

constexpr qint64 MaxPngInputBytes = 256 * 1024 * 1024;

QByteArray stagePng(const Context& context, const QString& source,
                    QTemporaryFile& staged) {
  QFile file;
  const auto opened = openApprovedFile(file, source);
  if (opened != OpenResult::Opened)
    throw Error("asset_unavailable",
                opened == OpenResult::NotRegular
                    ? "Cannot open PNG input: not a regular file"
                    : "Cannot open PNG input: " + file.errorString());
  if (file.size() > MaxPngInputBytes)
    throw Error("resource_limit", "PNG input exceeds 256 MiB");
  if (!staged.open())
    throw Error("io_error", "Cannot stage PNG input: " + staged.errorString());
  QByteArray header;
  while (!file.atEnd()) {
    const QByteArray block = file.read(1024 * 1024);
    if (block.isEmpty() || staged.write(block) != block.size() ||
        writeFaultFires(context, "import:png-copy"))
      throw Error("io_error",
                  "Cannot stage PNG input: " + staged.errorString());
    if (header.size() < 33) header.append(block.left(33 - header.size()));
  }
  staged.close();
  return header;
}

void validatePngHeader(const QByteArray& header) {
  if (header.size() != 33 ||
      header.left(8) != QByteArray::fromHex("89504e470d0a1a0a") ||
      header.mid(12, 4) != "IHDR")
    invalid("Input does not have a valid PNG signature and IHDR header");
  const auto* bytes = reinterpret_cast<const uchar*>(header.constData());
  const auto width  = qFromBigEndian<quint32>(bytes + 16);
  const auto height = qFromBigEndian<quint32>(bytes + 20);
  if (width > 8192 || height > 8192)
    invalid("PNG dimensions exceed 8192 pixels per axis");
  rasterDimensions(static_cast<int>(width), static_cast<int>(height));
  if (bytes[24] > 8)
    throw Error("unsupported_precision",
                "PNG import rejects source channels deeper than 8 bits");
}

QJsonObject importPng(Context& context, Document& document,
                      const QJsonObject& params) {
  auto* level = simpleLevel(document, params);
  if (level->getType() != OVL_XSHLEVEL)
    invalid("PNG import requires an RGBA8 level");
  const auto frame = frameId(params);
  if (level->isFid(frame))
    throw Error("already_exists", "Drawing identity already exists");
  if (level->getFrameCount() >= 4096)
    throw Error("resource_limit", "Level already has 4096 drawings");
  const QString path = pngPath(context, params, false);
  QTemporaryFile staged(context.runtimeDirectory + "/import-XXXXXX.png");
  validatePngHeader(stagePng(context, path, staged));
  TImageReaderP reader(TFilePath(staged.fileName().toStdWString()));
  const auto* info = reader->getImageInfo();
  if (!info || info->m_bitsPerSample > 8)
    throw Error("unsupported_precision",
                "PNG import accepts only source precision of 8 bits or less");
  rasterDimensions(info->m_lx, info->m_ly);
  const double dpi = number(params, "dpi", 1.0, 2400.0);
  compatibleRaster(level, TDimension(info->m_lx, info->m_ly), dpi);
  requireAssetGrowth(*document.scene,
                     automationRasterBytes(info->m_lx, info->m_ly), 1);
  const TRasterImageP image = reader->load();
  if (!image || !TRaster32P(image->getRaster()))
    throw Error("unsupported_type",
                "PNG decoder did not produce an RGBA8 drawing");
  image->setDpi(dpi, dpi);
  image->setSavebox(image->getRaster()->getBounds());
  initializeRaster(context, level, image->getRaster()->getSize(), dpi);
  publish(context, level, frame, TImageP(image.getPointer()));
  return imageSummary(level, frame);
}

QJsonObject exportPng(Context& context, Document& document,
                      const QJsonObject& params) {
  auto* level      = simpleLevel(document, params);
  const auto image = imageFor(level, frameId(params));
  if (imageFormat(image) != "rgba8")
    invalid("PNG export requires an RGBA8 drawing");
  const QString path = pngPath(context, params, true);
  const QFileInfo parent(QFileInfo(path).absolutePath());
  if (!parent.isDir() || !parent.isWritable())
    throw Error("io_error",
                "Cannot stage PNG output: the destination folder is missing "
                "or not writable");
  QTemporaryFile temporary(context.runtimeDirectory + "/export-XXXXXX.png");
  if (!temporary.open())
    throw Error("io_error",
                "Cannot stage PNG output: " + temporary.errorString());
  const QString temporaryPath = temporary.fileName();
  temporary.close();
  {
    TImageWriterP writer(TFilePath(temporaryPath.toStdWString()));
    writer->save(image);
  }
  publishStaged(context, temporaryPath, path, "io_error",
                "Cannot publish PNG output; destination may already exist");
  return {{"path", path},
          {"format", "png"},
          {"source_precision", "rgba8"},
          {"alpha_conversion", "native_png_codec"}};
}

// ------------------------------------------------- raster editing (R1)

constexpr qint64 kRasterDeadlineMs = 10000;
constexpr int kMaxPolygonPoints    = 1024;
constexpr int kMaxMaskStyles       = 64;

// One rgba8 or Toonz raster drawing a raster edit writes.
struct RasterTarget final {
  TXshSimpleLevel* level;
  TFrameId frame;
  TImageP image;
  QString format;
};

// The raster format of an editable drawing; 16-bit and float rasters are
// named, never narrowed (w5-styles-raster D-SR-20).
QString editableRasterFormat(const TImageP& image) {
  const TRasterP raster = image ? image->raster() : TRasterP();
  if (TRaster64P(raster))
    throw Error("unsupported_precision", "16-bit rasters are not edited.",
                {{"format", "rgba16"}, {"bit_depth", 16}});
  if (TRasterFP(raster))
    throw Error("unsupported_precision", "Float rasters are not edited.",
                {{"format", "rgba_float"}, {"bit_depth", 32}});
  const QString format = imageFormat(image);
  if (format == "vector")
    throw Error("unsupported_type",
                "Raster editing requires an rgba8 or Toonz raster drawing.");
  return format;
}

// A drawing whose level is read-only, or that a locked column shows, is
// locked: the edit reaches every exposure.
void requireWritableDrawing(Document& document, TXshSimpleLevel* level,
                            const TFrameId& frame) {
  if (level->isReadOnly())
    throw Error("locked", "The drawing's level is read-only.");
  const std::set<TFrameId> one{frame};
  requireEditableUsage(document, scanLevelUsage(document, level, &one));
}

RasterTarget rasterTarget(Document& document, const QJsonObject& params) {
  sharing(params);
  if (requiredString(params, "coordinate_space") != "raster_pixels_lower_left")
    invalid("Pixels use raster_pixels_lower_left coordinates");
  RasterTarget target{simpleLevel(document, params), frameId(params), {}, {}};
  target.image  = imageFor(target.level, target.frame);
  target.format = editableRasterFormat(target.image);
  return target;
}

// The pixels a request selects (w5-styles-raster D-SR-10): a pixel is inside
// when its centre is inside the rectangle or the polygon (even-odd), or when
// its Toonz raster ink or paint is one of the listed styles.
class PixelMask final {
public:
  PixelMask(int width, int height)
      : m_width(width), m_inside(size_t(width) * height, 0) {}

  void add(int x, int y) {
    uint8_t& cell = m_inside[size_t(y) * m_width + x];
    if (cell) return;
    cell = 1;
    ++m_count;
  }
  bool contains(int x, int y) const {
    return m_inside[size_t(y) * m_width + x] != 0;
  }
  qint64 count() const { return m_count; }

private:
  int m_width;
  std::vector<uint8_t> m_inside;
  qint64 m_count = 0;
};

TRect maskRect(const QJsonObject& rect) {
  keys(rect, {"x", "y", "width", "height"});
  const int x = integer(rect, "x", 0, 8191), y = integer(rect, "y", 0, 8191);
  return TRect(TPoint(x, y), TDimension(integer(rect, "width", 1, 8192),
                                        integer(rect, "height", 1, 8192)));
}

void addRect(PixelMask& mask, const TRect& rect, const TRect& bounds) {
  const TRect clipped = rect * bounds;
  for (int y = clipped.y0; y <= clipped.y1 && !clipped.isEmpty(); ++y)
    for (int x = clipped.x0; x <= clipped.x1; ++x) mask.add(x, y);
}

std::vector<TPointD> polygonPoints(const QJsonObject& mask) {
  std::vector<TPointD> points;
  for (const QJsonValue& value : array(mask, "points", 3, kMaxPolygonPoints)) {
    if (!value.isObject()) invalid("Each polygon point must be an object");
    const QJsonObject point = value.toObject();
    keys(point, {"x", "y"});
    points.emplace_back(number(point, "x", -16384, 16384),
                        number(point, "y", -16384, 16384));
  }
  return points;
}

// Scanline even-odd fill at pixel centres: on the row through y + 0.5 every
// edge crossing toggles inside and outside.
void addPolygon(PixelMask& mask, const std::vector<TPointD>& points,
                const TRect& bounds) {
  for (int y = bounds.y0; y <= bounds.y1; ++y) {
    const double row = y + 0.5;
    std::vector<double> crossings;
    for (size_t index = 0; index < points.size(); ++index) {
      const TPointD& a = points[index];
      const TPointD& b = points[(index + 1) % points.size()];
      if ((a.y <= row) == (b.y <= row)) continue;
      crossings.push_back(a.x + (row - a.y) * (b.x - a.x) / (b.y - a.y));
    }
    std::sort(crossings.begin(), crossings.end());
    for (size_t pair = 0; pair + 1 < crossings.size(); pair += 2) {
      const int first =
          std::max(bounds.x0, int(std::ceil(crossings[pair] - 0.5)));
      const int last =
          std::min(bounds.x1, int(std::ceil(crossings[pair + 1] - 0.5)) - 1);
      for (int x = first; x <= last; ++x) mask.add(x, y);
    }
  }
}

void addStyles(PixelMask& mask, const QJsonObject& request,
               const TRasterCM32P& raster, const TRect& bounds) {
  const QString channel = requiredString(request, "channel");
  if (channel != "ink" && channel != "paint" && channel != "ink_or_paint")
    invalid("channel must be ink, paint or ink_or_paint");
  std::set<int> styles;
  for (const QJsonValue& value :
       array(request, "style_ids", 1, kMaxMaskStyles)) {
    const double id = value.toDouble(-1);
    if (!value.isDouble() || id != std::floor(id) || id < 0 || id > 4095)
      invalid("style_ids are integers 0 to 4095");
    styles.insert(int(id));
  }
  TRect area = bounds;
  if (!request.value("within").isNull())
    area = bounds * maskRect(request.value("within").toObject());
  const bool ink = channel != "paint", paint = channel != "ink";
  for (int y = area.y0; y <= area.y1 && !area.isEmpty(); ++y) {
    const TPixelCM32* row = raster->pixels(y);
    for (int x = area.x0; x <= area.x1; ++x) {
      const TPixelCM32& pixel = row[x];
      if ((ink && !pixel.isPurePaint() && styles.count(pixel.getInk())) ||
          (paint && styles.count(pixel.getPaint())))
        mask.add(x, y);
    }
  }
}

PixelMask readMask(const QJsonValue& value, const TImageP& image) {
  if (!value.isObject()) invalid("mask must be an object");
  const QJsonObject request = value.toObject();
  const QString kind        = requiredString(request, "kind");
  const TRasterP raster     = image->raster();
  const TRect bounds        = raster->getBounds();
  PixelMask mask(raster->getLx(), raster->getLy());
  RasterLock lock(raster);
  if (kind == "rect") {
    keys(request, {"kind", "rect"});
    addRect(mask, maskRect(request.value("rect").toObject()), bounds);
  } else if (kind == "polygon") {
    keys(request, {"kind", "points"});
    addPolygon(mask, polygonPoints(request), bounds);
  } else if (kind == "styles") {
    keys(request, {"kind", "channel", "style_ids", "within"});
    const TRasterCM32P indexed = raster;
    if (!indexed)
      throw Error("invalid_params", "Style masks select Toonz raster pixels.",
                  {{"reason", "mask_format"}});
    addStyles(mask, request, indexed, bounds);
  } else {
    invalid("mask kind must be rect, polygon or styles");
  }
  return mask;
}

// The pixels that differ between two rasters of one size and kind.
struct RasterChange final {
  qint64 pixels = 0;
  TRect box;
};

template <class Pixel>
RasterChange changedPixels(const TRasterPT<Pixel>& before,
                           const TRasterPT<Pixel>& after) {
  RasterChange change;
  for (int y = 0; y < before->getLy(); ++y) {
    const Pixel* old = before->pixels(y);
    const Pixel* now = after->pixels(y);
    for (int x = 0; x < before->getLx(); ++x) {
      if (old[x] == now[x]) continue;
      change.box =
          change.pixels ? change.box + TRect(x, y, x, y) : TRect(x, y, x, y);
      ++change.pixels;
    }
  }
  return change;
}

RasterChange rasterChange(const TImageP& before, const TImageP& after) {
  RasterLock first(before->raster()), second(after->raster());
  if (const TRasterCM32P indexed = before->raster())
    return changedPixels<TPixelCM32>(indexed, TRasterCM32P(after->raster()));
  return changedPixels<TPixel32>(TRaster32P(before->raster()),
                                 TRaster32P(after->raster()));
}

QJsonValue rectJson(const TRect& rect, bool present) {
  if (!present || rect.isEmpty()) return QJsonValue();
  return QJsonObject{{"x", rect.x0},
                     {"y", rect.y0},
                     {"width", rect.getLx()},
                     {"height", rect.getLy()}};
}

// The savebox a write publishes (D-SR-15): computed for Toonz raster, the
// full raster for rgba8, which is what a PNG reload gives.
TRect publishedSavebox(const TImageP& image) {
  const TRasterP raster = image->raster();
  if (const TToonzImageP toonz = image) {
    TRect box;
    TRop::computeBBox(raster, box);
    if (box.isEmpty()) box = TRect(0, 0, 0, 0);
    toonz->setSavebox(box);
    return box;
  }
  TRasterImageP(image)->setSavebox(raster->getBounds());
  return raster->getBounds();
}

void requireDeadline(const QElapsedTimer& timer) {
  if (timer.elapsed() > kRasterDeadlineMs)
    throw Error("deadline_exceeded",
                "The raster edit took longer than 10 s; nothing changed.",
                {{"deadline_ms", kRasterDeadlineMs}});
}

// Publish the candidate when it differs from the drawing, and describe it.
QJsonObject publishRasterEdit(Context& context, const RasterTarget& target,
                              const TImageP& candidate,
                              const QElapsedTimer& timer) {
  const RasterChange change = rasterChange(target.image, candidate);
  requireDeadline(timer);
  const bool changed  = change.pixels > 0;
  const TImageP shown = changed ? candidate : target.image;
  const TRect savebox = changed ? publishedSavebox(candidate)
                                : target.image->raster()->getBounds();
  if (changed) publish(context, target.level, target.frame, candidate);
  return {{"changed", changed},
          {"format", target.format},
          {"changed_rect", rectJson(change.box, changed)},
          {"changed_pixels", double(change.pixels)},
          {"savebox", rectJson(savebox, true)},
          {"content_digest", drawingContentDigest(shown)},
          {"sharing", "all_exposures"}};
}

// The options object of the drawing's format; the other must be null.
QJsonObject fillOptions(const QJsonObject& params, const QString& format) {
  const QString own   = format == "rgba8" ? "rgba8" : "toonz_raster";
  const QString other = format == "rgba8" ? "toonz_raster" : "rgba8";
  if (!params.value(own).isObject() || !params.value(other).isNull())
    throw Error("invalid_params",
                "Give the options of the drawing's format and null for the "
                "other.",
                {{"reason", "options_format"}, {"format", format}});
  return params.value(own).toObject();
}

int fillStyle(const QJsonObject& options, TPalette* palette,
              const QString& fillTarget) {
  const int style = styleId(options, palette);
  if (style == 0 && fillTarget != "areas")
    throw Error("invalid_params", "Style 0 clears paint; it fills areas only.",
                {{"reason", "style_zero"}});
  if (!palette->getStylePage(style))
    throw Error("unsupported_style", "The style is not on a palette page.",
                {{"style_id", style},
                 {"native_tag", palette->getStyle(style)->getTagId()},
                 {"kind", "unpaged"},
                 {"reason", "not_paged"}});
  return style;
}

struct ToonzFill final {
  int style = 0;
  QString target;
  bool emptyOnly = false;
  int minDepth = 0, maxDepth = 0;
  bool prevailing = true, regionByPaint = true;
};

ToonzFill toonzFill(const QJsonObject& options, TPalette* palette) {
  keys(options, {"style_id", "target", "empty_only", "fill_depth", "prevailing",
                 "region_defined_by_paint"});
  ToonzFill fill;
  fill.target = requiredString(options, "target");
  if (fill.target != "areas" && fill.target != "lines" &&
      fill.target != "lines_and_areas")
    invalid("target must be areas, lines or lines_and_areas");
  fill.style              = fillStyle(options, palette, fill.target);
  fill.emptyOnly          = boolean(options, "empty_only");
  const QJsonObject depth = options.value("fill_depth").toObject();
  keys(depth, {"min", "max"});
  fill.minDepth = integer(depth, "min", 0, 15);
  fill.maxDepth = integer(depth, "max", 0, 15);
  if (fill.minDepth > fill.maxDepth)
    invalid("fill_depth min must not exceed max");
  fill.prevailing    = boolean(options, "prevailing", true);
  fill.regionByPaint = boolean(options, "region_defined_by_paint", true);
  return fill;
}

// The native point fill with every option set from the request, so no
// preference decides it (the constructor's preference reads are overwritten).
void toonzPointFill(const TRasterCM32P& raster, const ToonzFill& fill,
                    const TPoint& point, TPalette* palette) {
  FillParameters params;
  params.m_styleId                = fill.style;
  params.m_emptyOnly              = fill.emptyOnly;
  params.m_minFillDepth           = fill.minDepth;
  params.m_maxFillDepth           = fill.maxDepth;
  params.m_prevailing             = fill.prevailing;
  params.m_defRegionWithPaint     = fill.regionByPaint;
  params.m_usePrevailingReferFill = false;
  params.m_shiftFill              = false;
  params.m_segment                = false;
  params.m_extendFill             = false;
  params.m_palette                = palette;
  params.m_p                      = point;
  if (fill.target != "lines") ::fill(raster, params);
  if (fill.target != "areas") inkFill(raster, point, fill.style, 2);
}

// The area rule: paint goes on every masked pixel that is not pure ink
// (only unpainted ones with empty_only), ink on every masked inked pixel.
void toonzAreaFill(const TRasterCM32P& raster, const ToonzFill& fill,
                   const PixelMask& mask) {
  for (int y = 0; y < raster->getLy(); ++y) {
    TPixelCM32* row = raster->pixels(y);
    for (int x = 0; x < raster->getLx(); ++x) {
      if (!mask.contains(x, y)) continue;
      TPixelCM32& pixel = row[x];
      if (fill.target != "lines" && !pixel.isPureInk() &&
          (!fill.emptyOnly || pixel.getPaint() == 0))
        pixel.setPaint(fill.style);
      if (fill.target != "areas" && !pixel.isPurePaint())
        pixel.setInk(fill.style);
    }
  }
}

struct RgbaFill final {
  TPixel32 straight;
  int depth      = 0;
  bool emptyOnly = false;
};

RgbaFill rgbaFill(const QJsonObject& options) {
  keys(options, {"color", "fill_depth", "empty_only"});
  if (!options.value("color").isObject()) invalid("color must be an object");
  const QJsonObject colour = options.value("color").toObject();
  keys(colour, {"r", "g", "b", "a"});
  return {color(colour, false), integer(options, "fill_depth", 0, 15),
          boolean(options, "empty_only")};
}

// The native full colour fill, with the colour written premultiplied: the
// native fill stores the straight colour into transparent pixels
// (fill.cpp fullColorFill), which a premultiplied raster cannot hold.
void rgbaPointFill(const TRaster32P& raster, const RgbaFill& fill,
                   const TPoint& point) {
  const TPixel32 clicked = raster->pixels(point.y)[point.x];
  if (fill.emptyOnly && clicked.m != 0) return;
  TPaletteP palette(new TPalette);
  FillParameters params;
  params.m_styleId        = palette->addStyle(fill.straight);
  params.m_palette        = palette.getPointer();
  params.m_minFillDepth   = fill.depth;
  params.m_maxFillDepth   = fill.depth;
  params.m_shiftFill      = false;
  params.m_p              = point;
  const TRaster32P before = raster->clone();
  fullColorFill(raster, params);
  const TPixel32 premultiplied = premultiply(fill.straight);
  for (int y = 0; y < raster->getLy(); ++y)
    for (int x = 0; x < raster->getLx(); ++x)
      if (raster->pixels(y)[x] == fill.straight &&
          before->pixels(y)[x] != fill.straight)
        raster->pixels(y)[x] = premultiplied;
}

// The area rule for rgba8: the colour goes behind the masked pixels, as the
// native rectangle fill puts it (FullColorAreaFiller), premultiplied; with
// empty_only only transparent pixels take it.
void rgbaAreaFill(const TRaster32P& raster, const RgbaFill& fill,
                  const PixelMask& mask) {
  const TPixel32 colour = premultiply(fill.straight);
  for (int y = 0; y < raster->getLy(); ++y) {
    TPixel32* row = raster->pixels(y);
    for (int x = 0; x < raster->getLx(); ++x)
      if (mask.contains(x, y) && (!fill.emptyOnly || row[x].m == 0))
        row[x] = overPix(colour, row[x]);
  }
}

TPoint fillPoint(const QJsonObject& mode, const TRasterP& raster) {
  keys(mode, {"kind", "x", "y"});
  const TPoint point(integer(mode, "x", 0, 8191), integer(mode, "y", 0, 8191));
  if (!raster->getBounds().contains(point))
    throw Error("invalid_params", "The fill point is outside the drawing.",
                {{"reason", "point_outside"}});
  return point;
}

void applyFill(const RasterTarget& target, const QJsonObject& params,
               const TImageP& candidate) {
  if (!params.value("mode").isObject()) invalid("mode must be an object");
  const QJsonObject mode    = params.value("mode").toObject();
  const QString kind        = requiredString(mode, "kind");
  const QJsonObject options = fillOptions(params, target.format);
  if (kind == "area")
    keys(mode, {"kind", "mask"});
  else if (kind != "point")
    invalid("mode kind must be point or area");
  const TRasterP raster = candidate->raster();
  if (target.format == "rgba8") {
    const RgbaFill fill = rgbaFill(options);
    RasterLock lock(raster);
    if (kind == "point")
      rgbaPointFill(raster, fill, fillPoint(mode, raster));
    else
      rgbaAreaFill(raster, fill, readMask(mode.value("mask"), candidate));
    return;
  }
  TPalette* palette    = paletteFor(target.level);
  const ToonzFill fill = toonzFill(options, palette);
  RasterLock lock(raster);
  if (kind == "point")
    toonzPointFill(raster, fill, fillPoint(mode, raster), palette);
  else
    toonzAreaFill(raster, fill, readMask(mode.value("mask"), candidate));
}

QJsonObject fillRaster(Context& context, Document& document,
                       const QJsonObject& params) {
  QElapsedTimer timer;
  timer.start();
  const RasterTarget target = rasterTarget(document, params);
  requireWritableDrawing(document, target.level, target.frame);
  const TImageP candidate(target.image->cloneImage());
  applyFill(target, params, candidate);
  return publishRasterEdit(context, target, candidate, timer);
}

// What the selection's Delete leaves (tnztools/rasterselection.cpp): the
// empty Toonz raster pixel or transparent; by channel, the eraseRect rule
// (toonzimageutils.cpp): ink_only leaves (0, paint, 255), paint_only paint 0.
void clearToonz(const TRasterCM32P& raster, const PixelMask& mask,
                const QString& channels) {
  for (int y = 0; y < raster->getLy(); ++y) {
    TPixelCM32* row = raster->pixels(y);
    for (int x = 0; x < raster->getLx(); ++x) {
      if (!mask.contains(x, y)) continue;
      TPixelCM32& pixel = row[x];
      if (channels == "all")
        pixel = TPixelCM32();
      else if (channels == "paint_only")
        pixel.setPaint(0);
      else if (!pixel.isPurePaint())
        pixel = TPixelCM32(0, pixel.getPaint(), TPixelCM32::getMaxTone());
    }
  }
}

QJsonObject clearRaster(Context& context, Document& document,
                        const QJsonObject& params) {
  QElapsedTimer timer;
  timer.start();
  const RasterTarget target = rasterTarget(document, params);
  const QString channels    = requiredString(params, "channels");
  if (channels != "all" && channels != "paint_only" && channels != "ink_only")
    invalid("channels must be all, paint_only or ink_only");
  if (channels != "all" && target.format == "rgba8")
    throw Error("invalid_params", "Channels are Toonz raster only.",
                {{"reason", "channels"}});
  requireWritableDrawing(document, target.level, target.frame);
  const TImageP candidate(target.image->cloneImage());
  const PixelMask mask  = readMask(params.value("mask"), candidate);
  const TRasterP raster = candidate->raster();
  RasterLock lock(raster);
  if (const TRasterCM32P indexed = raster)
    clearToonz(indexed, mask, channels);
  else
    for (int y = 0; y < raster->getLy(); ++y)
      for (int x = 0; x < raster->getLx(); ++x)
        if (mask.contains(x, y))
          TRaster32P(raster)->pixels(y)[x] = TPixel32::Transparent;
  return publishRasterEdit(context, target, candidate, timer);
}

QJsonObject pixelRectSchema() {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", QJsonObject{{"x", range(0, 8191)},
                                     {"y", range(0, 8191)},
                                     {"width", range(1, 8192)},
                                     {"height", range(1, 8192)}}},
          {"required", QJsonArray{"x", "y", "width", "height"}}};
}

QJsonObject variant(const QJsonObject& properties, const QJsonArray& required) {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", properties},
          {"required", required}};
}

QJsonObject maskSchema() {
  const QJsonObject coordinate{
      {"type", "number"}, {"minimum", -16384}, {"maximum", 16384}};
  const QJsonObject point =
      variant(QJsonObject{{"x", coordinate}, {"y", coordinate}}, {"x", "y"});
  const QJsonObject styles = variant(
      QJsonObject{
          {"kind", choice({"styles"})},
          {"channel", choice({"ink", "paint", "ink_or_paint"})},
          {"style_ids", boundedArray(range(0, 4095), 1, kMaxMaskStyles)},
          {"within", QJsonObject{{"oneOf", QJsonArray{pixelRectSchema(),
                                                      typed("null")}}}}},
      {"kind", "channel", "style_ids", "within"});
  return {{"oneOf",
           QJsonArray{
               variant(QJsonObject{{"kind", choice({"rect"})},
                                   {"rect", pixelRectSchema()}},
                       {"kind", "rect"}),
               variant(QJsonObject{{"kind", choice({"polygon"})},
                                   {"points",
                                    boundedArray(point, 3, kMaxPolygonPoints)}},
                       {"kind", "points"}),
               styles}}};
}

QJsonObject fillModeSchema() {
  return {{"oneOf", QJsonArray{variant(QJsonObject{{"kind", choice({"point"})},
                                                   {"x", range(0, 8191)},
                                                   {"y", range(0, 8191)}},
                                       {"kind", "x", "y"}),
                               variant(QJsonObject{{"kind", choice({"area"})},
                                                   {"mask", maskSchema()}},
                                       {"kind", "mask"})}}};
}

QJsonObject nullable(const QJsonObject& schema) {
  return {{"oneOf", QJsonArray{schema, typed("null")}}};
}

QJsonObject fillOptionSchemas(QJsonObject& rgba) {
  const QJsonObject depth =
      variant(QJsonObject{{"min", range(0, 15)}, {"max", range(0, 15)}},
              {"min", "max"});
  rgba = variant(QJsonObject{{"color", rgbaSchema()},
                             {"fill_depth", range(0, 15)},
                             {"empty_only", typed("boolean")}},
                 {"color", "fill_depth", "empty_only"});
  return variant(
      QJsonObject{{"style_id", range(0, 4095)},
                  {"target", choice({"areas", "lines", "lines_and_areas"})},
                  {"empty_only", typed("boolean")},
                  {"fill_depth", depth},
                  {"prevailing", typed("boolean")},
                  {"region_defined_by_paint", typed("boolean")}},
      {"style_id", "target", "empty_only", "fill_depth", "prevailing",
       "region_defined_by_paint"});
}

void rasterEditCatalog(QJsonArray& tools) {
  auto properties = target();
  properties.insert("sharing", choice({"all_exposures"}));
  properties.insert("coordinate_space", choice({"raster_pixels_lower_left"}));
  properties.insert("mode", fillModeSchema());
  QJsonObject rgba;
  properties.insert("toonz_raster", nullable(fillOptionSchemas(rgba)));
  properties.insert("rgba8", nullable(rgba));
  tools.append(operation(
      "raster.fill",
      "Fill one rgba8 or Toonz raster drawing. mode point flood-fills from a "
      "pixel with the native fill: Toonz raster areas, lines or both with "
      "every option explicit (empty_only, fill_depth, prevailing, "
      "region_defined_by_paint); rgba8 with a straight colour written "
      "premultiplied and fill_depth. mode area fills a mask (rect, polygon "
      "by pixel centres even-odd, or Toonz raster styles): paint on every "
      "masked pixel that is not pure ink, ink on masked inked pixels, or "
      "the colour behind masked rgba8 pixels; fill_depth, prevailing and "
      "region_defined_by_paint apply to point fills. Give the options of the "
      "drawing's format and null for the other. No preference is read.",
      properties,
      {"document_id", "level_id", "drawing_id", "sharing", "coordinate_space",
       "mode", "toonz_raster", "rgba8"},
      true));
  properties = target();
  properties.insert("sharing", choice({"all_exposures"}));
  properties.insert("coordinate_space", choice({"raster_pixels_lower_left"}));
  properties.insert("mask", maskSchema());
  properties.insert("channels", choice({"all", "paint_only", "ink_only"}));
  tools.append(operation(
      "raster.area.clear",
      "Clear the pixels of a mask as the Selection tool's Delete does: "
      "transparent for rgba8, the empty Toonz raster pixel, or by channel "
      "only paint (paint_only) or only ink (ink_only: ink 0, tone 255, paint "
      "kept). Not an eraser: no soft edge or gesture. A mask that selects no "
      "pixel changes nothing.",
      properties,
      {"document_id", "level_id", "drawing_id", "sharing", "coordinate_space",
       "mask", "channels"},
      true));
}

// ---------------------------------------------------- raster.area.copy (R2)

constexpr double kMaxCopyScale = 16.0;

const QStringList& rasterLossKinds() {
  static const QStringList kinds{"cropped_pixels", "clipped_pixels",
                                 "discarded_keys", "removed_style",
                                 "hooks_left_behind"};
  return kinds;
}

struct CopyEnds final {
  RasterTarget source;
  RasterTarget target;
  bool sameDrawing = false;
};

RasterTarget copyEnd(Document& document, const QJsonValue& value,
                     const QStringList& allowed) {
  if (!value.isObject()) invalid("source and target must be objects");
  const QJsonObject end = value.toObject();
  keys(end, allowed);
  RasterTarget result{simpleLevel(document, end), frameId(end), {}, {}};
  result.image  = imageFor(result.level, result.frame);
  result.format = editableRasterFormat(result.image);
  return result;
}

CopyEnds copyEnds(Document& document, const QJsonObject& params) {
  sharing(params);
  if (requiredString(params, "coordinate_space") != "raster_pixels_lower_left")
    invalid("Pixels use raster_pixels_lower_left coordinates");
  CopyEnds ends{
      copyEnd(document, params.value("source"),
              {"level_id", "drawing_id", "mask"}),
      copyEnd(document, params.value("target"), {"level_id", "drawing_id"}),
      false};
  ends.sameDrawing = ends.source.level == ends.target.level &&
                     ends.source.frame == ends.target.frame;
  if (ends.source.format == "rgba8" && ends.target.format == "toonzRaster")
    throw Error("unsupported_type",
                "rgba8 pixels are not pasted into a Toonz raster drawing, as "
                "the editor refuses it; convert the drawing first.",
                {{"reason", "rgba8_into_toonz_raster"}});
  requireWritableDrawing(document, ends.target.level, ends.target.frame);
  return ends;
}

TAffine copyAffine(const QJsonObject& params) {
  if (!params.value("transform").isObject())
    invalid("transform must be an object");
  const QJsonObject t = params.value("transform").toObject();
  keys(t, {"a11", "a12", "a13", "a21", "a22", "a23"});
  const TAffine affine(number(t, "a11", -64, 64), number(t, "a12", -64, 64),
                       number(t, "a13", -16384, 16384),
                       number(t, "a21", -64, 64), number(t, "a22", -64, 64),
                       number(t, "a23", -16384, 16384));
  const double first  = std::hypot(affine.a11, affine.a21);
  const double second = std::hypot(affine.a12, affine.a22);
  if (std::abs(affine.det()) < 1.0 / 256 || first > kMaxCopyScale ||
      second > kMaxCopyScale)
    throw Error("unsupported_transform",
                "The transform must keep each axis between 1/256 of an area "
                "and 16 times a length.",
                {{"determinant", affine.det()},
                 {"column_lengths", QJsonArray{first, second}}});
  return affine;
}

bool integerTranslation(const TAffine& affine) {
  return affine.a11 == 1 && affine.a22 == 1 && affine.a12 == 0 &&
         affine.a21 == 0 && affine.a13 == std::floor(affine.a13) &&
         affine.a23 == std::floor(affine.a23);
}

// The ids the selected Toonz raster pixels use: ink where there is ink,
// paint where there is paint.
std::set<int> selectedStyles(const TRasterCM32P& raster,
                             const PixelMask& mask) {
  std::set<int> styles;
  for (int y = 0; y < raster->getLy(); ++y)
    for (int x = 0; x < raster->getLx(); ++x) {
      if (!mask.contains(x, y)) continue;
      const TPixelCM32& pixel = raster->pixels(y)[x];
      if (!pixel.isPurePaint()) styles.insert(pixel.getInk());
      if (pixel.getPaint() != 0) styles.insert(pixel.getPaint());
    }
  return styles;
}

QJsonArray styleRows(const std::set<int>& styles) {
  QJsonArray rows;
  for (int id : styles) rows.append(id);
  return rows;
}

[[noreturn]] void mappingRefused(const QString& message,
                                 const QString& reason) {
  throw Error("invalid_params", message, {{"reason", reason}});
}

std::map<int, int> explicitMap(const QJsonObject& mapping,
                               const std::set<int>& used, TPalette* target) {
  std::map<int, int> map;
  for (const QJsonValue& value : array(mapping, "map", 1, 4096)) {
    const QJsonObject entry = value.toObject();
    keys(entry, {"from", "to"});
    const int to = integer(entry, "to", 0, 4095);
    if (to >= target->getStyleCount() || !target->getStyle(to) ||
        !target->getStylePage(to))
      throw Error("unsupported_style",
                  "A map target is not a paged style of the target palette.",
                  {{"style_id", to}, {"reason", "not_in_target"}});
    if (!map.emplace(integer(entry, "from", 0, 4095), to).second)
      mappingRefused("A style appears twice in map.", "duplicate_style");
  }
  QJsonArray missing;
  for (int id : used)
    if (!map.count(id) && id != 0) missing.append(id);
  if (!missing.isEmpty())
    throw Error("unsupported_style",
                "The map must cover every style the selected pixels use; the "
                "target palette never changes.",
                {{"reason", "missing_in_map"}, {"styles", missing}});
  map.emplace(0, 0);
  return map;
}

void remapStyles(const TRasterCM32P& raster, const std::map<int, int>& map) {
  for (int y = 0; y < raster->getLy(); ++y)
    for (int x = 0; x < raster->getLx(); ++x) {
      TPixelCM32& pixel = raster->pixels(y)[x];
      const auto ink    = map.find(pixel.getInk());
      const auto paint  = map.find(pixel.getPaint());
      if (ink != map.end()) pixel.setInk(ink->second);
      if (paint != map.end()) pixel.setPaint(paint->second);
    }
}

// The source palette's colours at palette_frame on a copy; every used style
// must be solid, the colour the editor's paste would show.
TRasterP flattened(const TRasterCM32P& indexed, const QJsonObject& mapping,
                   TPalette* palette, const std::set<int>& styles) {
  keys(mapping, {"mode", "palette_frame"});
  std::unique_ptr<TPalette> frame(palette->clone());
  frame->setFrame(integer(mapping, "palette_frame", 0, 999999));
  for (int id : styles) {
    const TColorStyle* style = frame->getStyle(id);
    if (!style || typeid(*style) != typeid(TSolidColorStyle))
      throw Error("unsupported_style",
                  "Only solid styles flatten to rgba8 colours.",
                  {{"style_id", id},
                   {"native_tag", style ? style->getTagId() : -1},
                   {"kind", "non_solid"},
                   {"reason", "flatten_non_solid"}});
  }
  TRaster32P colours(indexed->getSize());
  TRop::convert(colours, indexed, TPaletteP(frame.release()));
  return colours;
}

// The selected pixels as the target format holds them, with styles already
// the target palette's: a remapped Toonz raster copy, or the source's
// colours at palette_frame for rgba8 (the editor's paste into full colour).
TRasterP liftedPixels(const CopyEnds& ends, const PixelMask& mask,
                      const QJsonObject& mapping, std::set<int>& styles) {
  const QString mode    = requiredString(mapping, "mode");
  const TRasterP source = ends.source.image->raster();
  if (mode != "explicit" && mode != "flatten") keys(mapping, {"mode"});
  if (ends.source.format == "rgba8") {
    if (mode != "none")
      mappingRefused("rgba8 sources take palette_mapping none.",
                     "palette_mapping");
    return source->clone();
  }
  const TRasterCM32P indexed = source;
  styles                     = selectedStyles(indexed, mask);
  if (ends.target.format == "rgba8") {
    if (mode != "flatten")
      mappingRefused("Toonz raster into rgba8 takes palette_mapping flatten.",
                     "palette_mapping");
    return flattened(indexed, mapping, paletteFor(ends.source.level), styles);
  }
  TPalette* sourcePalette = paletteFor(ends.source.level);
  TPalette* targetPalette = paletteFor(ends.target.level);
  if (mode == "identity" && sourcePalette != targetPalette)
    mappingRefused(
        "identity needs one palette; give an explicit map for drawings of "
        "levels with their own palettes.",
        "palette_mapping");
  if (mode != "identity" && mode != "explicit")
    mappingRefused("Toonz raster copies take identity or explicit.",
                   "palette_mapping");
  TRasterCM32P lifted = indexed->clone();
  if (mode == "explicit") {
    keys(mapping, {"mode", "map"});
    const auto map = explicitMap(mapping, styles, targetPalette);
    remapStyles(lifted, map);
    std::set<int> mapped;
    for (int id : styles) mapped.insert(map.at(id));
    styles = mapped;
  }
  return lifted;
}

// The selected pixels placed on the target grid: for every target pixel
// whose centre maps (through the inverse transform) into a selected source
// pixel, closest_pixel takes that pixel; triangle interpolates the four
// nearest source pixels (rgba8 premultiplied channels; Toonz raster tone,
// with the ink and paint ids of the nearest pixel). Unselected neighbours
// count as empty. An integer translation gives identical pixels both ways.
struct PlacedLayer final {
  TRasterP layer;
  PixelMask covered;
  TRect box;
};

class Sampler final {
public:
  Sampler(const TRasterP& lifted, const PixelMask& mask, bool triangle)
      : m_lifted(lifted)
      , m_rgba(lifted)
      , m_indexed(lifted)
      , m_mask(mask)
      , m_triangle(triangle) {}

  bool selected(int x, int y) const {
    return x >= 0 && y >= 0 && x < m_lifted->getLx() && y < m_lifted->getLy() &&
           m_mask.contains(x, y);
  }

  void sample(const TPointD& at, const TRasterP& layer, int x, int y) const {
    const int nx = int(std::floor(at.x)), ny = int(std::floor(at.y));
    if (m_rgba) {
      TRaster32P(layer)->pixels(y)[x] =
          m_triangle ? rgbaBlend(at) : rgba(nx, ny);
      return;
    }
    TPixelCM32 pixel = indexed(nx, ny);
    if (m_triangle) pixel.setTone(toneBlend(at));
    TRasterCM32P(layer)->pixels(y)[x] = pixel;
  }

private:
  TPixel32 rgba(int x, int y) const {
    return selected(x, y) ? m_rgba->pixels(y)[x] : TPixel32::Transparent;
  }
  TPixelCM32 indexed(int x, int y) const {
    return selected(x, y) ? m_indexed->pixels(y)[x] : TPixelCM32();
  }

  // The four neighbours of a centre-relative position and their weights.
  template <class Read>
  std::array<double, 4> blend(const TPointD& at, const Read& read) const {
    const double fx = at.x - 0.5, fy = at.y - 0.5;
    const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
    const double wx = fx - x0, wy = fy - y0;
    std::array<double, 4> sum{0, 0, 0, 0};
    const std::array<std::pair<int, int>, 4> corners{
        {{0, 0}, {1, 0}, {0, 1}, {1, 1}}};
    for (const auto& [dx, dy] : corners) {
      const double weight = (dx ? wx : 1 - wx) * (dy ? wy : 1 - wy);
      const std::array<double, 4> value = read(x0 + dx, y0 + dy);
      for (int channel = 0; channel < 4; ++channel)
        sum[channel] += weight * value[channel];
    }
    return sum;
  }

  TPixel32 rgbaBlend(const TPointD& at) const {
    const auto sum     = blend(at, [this](int x, int y) {
      const TPixel32 pixel = rgba(x, y);
      return std::array<double, 4>{double(pixel.r), double(pixel.g),
                                   double(pixel.b), double(pixel.m)};
    });
    const auto channel = [](double value) {
      return UCHAR(std::min(255.0, std::max(0.0, std::round(value))));
    };
    TPixel32 result(channel(sum[0]), channel(sum[1]), channel(sum[2]),
                    channel(sum[3]));
    result.r = std::min(result.r, result.m);
    result.g = std::min(result.g, result.m);
    result.b = std::min(result.b, result.m);
    return result;
  }

  int toneBlend(const TPointD& at) const {
    const auto sum = blend(at, [this](int x, int y) {
      return std::array<double, 4>{double(indexed(x, y).getTone()), 0, 0, 0};
    });
    return int(std::min(255.0, std::max(0.0, std::round(sum[0]))));
  }

  TRasterP m_lifted;
  TRaster32P m_rgba;
  TRasterCM32P m_indexed;
  const PixelMask& m_mask;
  bool m_triangle;
};

TRect maskBox(const PixelMask& mask, const TRect& bounds) {
  TRect box;
  bool any = false;
  for (int y = bounds.y0; y <= bounds.y1; ++y)
    for (int x = bounds.x0; x <= bounds.x1; ++x)
      if (mask.contains(x, y)) {
        box = any ? box + TRect(x, y, x, y) : TRect(x, y, x, y);
        any = true;
      }
  return any ? box : TRect();
}

PlacedLayer placeSelection(const TRasterP& lifted, const PixelMask& mask,
                           const TAffine& affine, bool triangle,
                           const TRasterP& target) {
  PlacedLayer placed{target->create(target->getLx(), target->getLy()),
                     PixelMask(target->getLx(), target->getLy()), TRect()};
  placed.layer->clear();
  if (TRasterCM32P(placed.layer))
    TRasterCM32P(placed.layer)->fill(TPixelCM32());
  const TRect source = maskBox(mask, lifted->getBounds());
  if (source.isEmpty()) return placed;
  const TRectD corners(source.x0, source.y0, source.x1 + 1, source.y1 + 1);
  const TRectD mapped = affine * corners;
  const TRect area =
      TRect(int(std::floor(mapped.x0)), int(std::floor(mapped.y0)),
            int(std::ceil(mapped.x1)), int(std::ceil(mapped.y1))) *
      target->getBounds();
  const TAffine inverse = affine.inv();
  const Sampler sampler(lifted, mask, triangle);
  for (int y = area.y0; y <= area.y1 && !area.isEmpty(); ++y)
    for (int x = area.x0; x <= area.x1; ++x) {
      const TPointD at = inverse * TPointD(x + 0.5, y + 0.5);
      if (!sampler.selected(int(std::floor(at.x)), int(std::floor(at.y))))
        continue;
      sampler.sample(at, placed.layer, x, y);
      placed.covered.add(x, y);
      placed.box = placed.covered.count() == 1 ? TRect(x, y, x, y)
                                               : placed.box + TRect(x, y, x, y);
    }
  return placed;
}

// Selected pixels whose centre lands outside the target: the clipped loss.
qint64 clippedPixels(const PixelMask& mask, const TRect& sourceBounds,
                     const TAffine& affine, const TRect& target) {
  qint64 clipped = 0;
  for (int y = sourceBounds.y0; y <= sourceBounds.y1; ++y)
    for (int x = sourceBounds.x0; x <= sourceBounds.x1; ++x) {
      if (!mask.contains(x, y)) continue;
      const TPointD at = affine * TPointD(x + 0.5, y + 0.5);
      if (at.x < target.x0 || at.y < target.y0 || at.x >= target.x1 + 1 ||
          at.y >= target.y1 + 1)
        ++clipped;
    }
  return clipped;
}

void clearSelection(const TRasterP& raster, const PixelMask& mask) {
  const TRaster32P rgba      = raster;
  const TRasterCM32P indexed = raster;
  for (int y = 0; y < raster->getLy(); ++y)
    for (int x = 0; x < raster->getLx(); ++x) {
      if (!mask.contains(x, y)) continue;
      if (rgba)
        rgba->pixels(y)[x] = TPixel32::Transparent;
      else
        indexed->pixels(y)[x] = TPixelCM32();
    }
}

// replace puts the placed pixels in; over composites them with the native
// over of the format (TRop::over).
void composeLayer(const TRasterP& target, const PlacedLayer& placed,
                  bool over) {
  if (over) {
    TRop::over(target, placed.layer);
    return;
  }
  const TRaster32P rgba      = target;
  const TRasterCM32P indexed = target;
  for (int y = 0; y < target->getLy(); ++y)
    for (int x = 0; x < target->getLx(); ++x) {
      if (!placed.covered.contains(x, y)) continue;
      if (rgba)
        rgba->pixels(y)[x] = TRaster32P(placed.layer)->pixels(y)[x];
      else
        indexed->pixels(y)[x] = TRasterCM32P(placed.layer)->pixels(y)[x];
    }
}

struct CopyRequest final {
  CopyEnds ends;
  TAffine affine;
  bool triangle    = false;
  bool over        = false;
  bool clearSource = false;
};

CopyRequest copyRequest(Document& document, const QJsonObject& params) {
  CopyRequest request{copyEnds(document, params), copyAffine(params)};
  const QString resampling = requiredString(params, "resampling");
  const QString compose    = requiredString(params, "compose");
  const QString after      = requiredString(params, "source_after");
  if ((resampling != "closest_pixel" && resampling != "triangle") ||
      (compose != "replace" && compose != "over") ||
      (after != "keep" && after != "clear"))
    invalid("resampling, compose or source_after is not one of its values");
  request.triangle    = resampling == "triangle";
  request.over        = compose == "over";
  request.clearSource = after == "clear";
  if (request.clearSource && !request.ends.sameDrawing)
    throw Error("invalid_params",
                "source_after clear moves pixels within one drawing; the "
                "source and target must be the same drawing.",
                {{"reason", "source_after"}});
  if (!params.value("palette_mapping").isObject())
    invalid("palette_mapping must be an object");
  return request;
}

QJsonObject copyPlan(const CopyRequest& request, qint64 selected,
                     qint64 clipped, const PlacedLayer& placed,
                     const std::set<int>& styles) {
  QJsonArray losses;
  if (clipped > 0) losses.append("clipped_pixels");
  return {{"losses", losses},
          {"exact", integerTranslation(request.affine)},
          {"selected_pixels", double(selected)},
          {"clipped_pixels", double(clipped)},
          {"target_rect", rectJson(placed.box, placed.covered.count() > 0)},
          {"styles_used", styleRows(styles)}};
}

QJsonObject drawingRecord(const QJsonObject& end, const TImageP& image) {
  return {{"level_id", end.value("level_id")},
          {"drawing_id", end.value("drawing_id")},
          {"content_digest", drawingContentDigest(image)},
          {"savebox", rectJson(publishedSavebox(image), true)}};
}

QJsonObject copyRaster(Context& context, Document& document,
                       const QJsonObject& params) {
  QElapsedTimer timer;
  timer.start();
  const auto consequences   = consequenceRequest(params, rasterLossKinds());
  const CopyRequest request = copyRequest(document, params);
  const CopyEnds& ends      = request.ends;
  const PixelMask mask      = readMask(
      params.value("source").toObject().value("mask"), ends.source.image);
  std::set<int> styles;
  const TRasterP lifted = liftedPixels(
      ends, mask, params.value("palette_mapping").toObject(), styles);
  const TImageP candidate(ends.target.image->cloneImage());
  const TRasterP raster = candidate->raster();
  RasterLock lock(raster);
  if (request.clearSource) clearSelection(raster, mask);
  const PlacedLayer placed =
      placeSelection(lifted, mask, request.affine, request.triangle, raster);
  composeLayer(raster, placed, request.over);
  const qint64 clipped = clippedPixels(mask, lifted->getBounds(),
                                       request.affine, raster->getBounds());
  const QJsonObject reported =
      copyPlan(request, mask.count(), clipped, placed, styles);
  Plan plan{reported, planDigest(reported),
            clipped > 0 ? QStringList{"clipped_pixels"} : QStringList{}};
  QJsonObject result = reported;
  result.insert("dry_run", consequences.dryRun);
  result.insert("plan_digest", plan.digest);
  const RasterChange change = rasterChange(ends.target.image, candidate);
  requireDeadline(timer);
  const bool publishNow = change.pixels > 0 && !consequences.dryRun;
  if (publishNow) requireAcceptedPlan(plan, consequences);
  QJsonArray drawings;
  if (publishNow) {
    drawings.append(
        drawingRecord(params.value("target").toObject(), candidate));
    publish(context, ends.target.level, ends.target.frame, candidate);
  }
  result.insert("changed", publishNow);
  result.insert("drawings", drawings);
  return result;
}

// One object rather than a oneOf of the four modes keeps the listing small;
// liftedPixels checks which fields each mode takes.
QJsonObject paletteMappingSchema() {
  const QJsonObject entry =
      variant(QJsonObject{{"from", range(0, 4095)}, {"to", range(0, 4095)}},
              {"from", "to"});
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", QJsonObject{{"mode", choice({"identity", "explicit",
                                                      "flatten", "none"})},
                                     {"map", boundedArray(entry, 1, 4096)},
                                     {"palette_frame", range(0, 999999)}}},
          {"required", QJsonArray{"mode"}}};
}

void rasterCopyCatalog(QJsonArray& tools) {
  const QJsonObject coefficient{
      {"type", "number"}, {"minimum", -64}, {"maximum", 64}};
  const QJsonObject offset{
      {"type", "number"}, {"minimum", -16384}, {"maximum", 16384}};
  QJsonObject properties{
      {"document_id", typed("string")},
      {"source", variant(QJsonObject{{"level_id", typed("string")},
                                     {"drawing_id", drawingIdentity()},
                                     {"mask", maskSchema()}},
                         {"level_id", "drawing_id", "mask"})},
      {"target", variant(QJsonObject{{"level_id", typed("string")},
                                     {"drawing_id", drawingIdentity()}},
                         {"level_id", "drawing_id"})},
      {"sharing", choice({"all_exposures"})},
      {"coordinate_space", choice({"raster_pixels_lower_left"})},
      {"transform", variant(QJsonObject{{"a11", coefficient},
                                        {"a12", coefficient},
                                        {"a13", offset},
                                        {"a21", coefficient},
                                        {"a22", coefficient},
                                        {"a23", offset}},
                            {"a11", "a12", "a13", "a21", "a22", "a23"})},
      {"resampling", choice({"closest_pixel", "triangle"})},
      {"compose", choice({"replace", "over"})},
      {"source_after", choice({"keep", "clear"})},
      {"palette_mapping", paletteMappingSchema()}};
  const QJsonObject consequences =
      consequenceInputProperties(rasterLossKinds());
  for (auto it = consequences.begin(); it != consequences.end(); ++it)
    properties.insert(it.key(), it.value());
  tools.append(operation(
      "raster.area.copy",
      "Copy the masked pixels of a source drawing into a target drawing "
      "through an affine (target = transform * source, pixel units): move "
      "(same drawing, source_after clear), duplicate, paste between drawings "
      "or composite over. Each target pixel whose centre maps into a "
      "selected source pixel takes it: closest_pixel, or triangle "
      "(interpolated rgba8 channels; Toonz raster tone with the nearest ink "
      "and paint); an integer translation is exact. compose replace or over "
      "(the native over). palette_mapping: Toonz raster to Toonz raster "
      "identity (one palette) or an explicit complete map to paged target "
      "styles; Toonz raster to rgba8 flatten at palette_frame (solid styles "
      "only); rgba8 to rgba8 none; rgba8 into Toonz raster is refused. The "
      "target palette and size never change: selected pixels that land "
      "outside are the loss clipped_pixels, to accept with plan_digest and "
      "accept_losses after a dry_run.",
      properties,
      {"document_id", "source", "target", "sharing", "coordinate_space",
       "transform", "resampling", "compose", "source_after", "palette_mapping",
       "dry_run"},
      true));
}

}  // namespace

void rasterCatalog(QJsonArray& tools) {
  auto properties = target();
  properties.insert("coordinate_space", choice({"raster_pixels_lower_left"}));
  properties.insert("x", range(0, 8191));
  properties.insert("y", range(0, 8191));
  properties.insert("width", range(1, 8192));
  properties.insert("height", range(1, 8192));
  QJsonArray required{
      "document_id", "level_id", "drawing_id", "coordinate_space",
      "x",           "y",        "width",      "height"};
  tools.append(
      operation("raster.read_pixels",
                "Read up to 16384 native pixels in bottom-to-top row order",
                properties, required));
  QJsonObject indexed{{"type", "object"},
                      {"additionalProperties", false},
                      {"properties", QJsonObject{{"ink", range(0, 4095)},
                                                 {"paint", range(0, 4095)},
                                                 {"tone", range(0, 255)}}},
                      {"required", QJsonArray{"ink", "paint", "tone"}}};
  properties.insert(
      "pixels",
      boundedArray(QJsonObject{{"oneOf", QJsonArray{rgbaSchema(), indexed}}}, 1,
                   kMaxPatch));
  properties.insert("sharing", choice({"all_exposures"}));
  required.append("pixels");
  required.append("sharing");
  tools.append(
      operation("raster.patch",
                "Replace bounded native pixels atomically: premultiplied "
                "RGBA8 or palette ink/paint/tone; rows run bottom-to-top",
                properties, required, true));
  properties = target();
  properties.insert("path", typed("string"));
  properties.insert(
      "dpi",
      QJsonObject{{"type", "number"}, {"minimum", 1}, {"maximum", 2400}});
  tools.append(operation(
      "raster.import_png", "Import an at-most-8-bit PNG as a new RGBA8 drawing",
      properties, {"document_id", "level_id", "drawing_id", "path", "dpi"},
      true));
  properties.remove("dpi");
  tools.append(operation(
      "raster.export_png",
      "Write an RGBA8 drawing to a new workspace PNG artifact", properties,
      {"document_id", "level_id", "drawing_id", "path"}, true));
}

void addRasterHandlers(DrawingHandlers& handlers) {
  handlers.insert({{"raster.read_pixels", readPixels},
                   {"raster.patch", patchPixels},
                   {"raster.import_png", importPng},
                   {"raster.export_png", exportPng},
                   {"raster.fill", fillRaster},
                   {"raster.area.clear", clearRaster},
                   {"raster.area.copy", copyRaster}});
}

}  // namespace DrawingCommon

QJsonArray rasterToolsetOperations() {
  QJsonArray tools;
  DrawingCommon::rasterEditCatalog(tools);
  DrawingCommon::rasterCopyCatalog(tools);
  return tools;
}
}  // namespace GroundzeroAutomation
