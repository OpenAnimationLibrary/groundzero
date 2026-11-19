#include "automation_drawing_common.h"
#include "automation_files.h"

#include "timage_io.h"
#include "timageinfo.h"
#include "tpalette.h"
#include "trasterimage.h"
#include "ttoonzimage.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QFile>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QtEndian>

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
                   {"raster.export_png", exportPng}});
}

}  // namespace DrawingCommon
}  // namespace GroundzeroAutomation
