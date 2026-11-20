// Scan cleanup for the conversion lane (contract conversion-production, slice
// V2): the settings a job captures, checked by the worker, and the native
// cleanup run by a conversion helper. TCleanupper is a singleton with static
// state, so each job's settings live only in that job's helper process.

#include "automation_cleanup.h"

#include "automation_drawing.h"

#include "tenv.h"
#include "tpalette.h"
#include "trasterimage.h"
#include "trop.h"
#include "tropcm.h"
#include "ttoonzimage.h"
#include "toonz/cleanupcolorstyles.h"
#include "toonz/cleanupparameters.h"
#include "toonz/tcleanupper.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QImage>

#include <cmath>
#include <map>
#include <memory>

namespace GroundzeroAutomation {
namespace {

// The field guides shipped in stuff/config/fdg, embedded in the executable
// and pinned by digest: no user guide is ever read.
const std::map<QString, QString>& pinnedGuides() {
  static const std::map<QString, QString> guides{
      {"fld_10_4mm_acme",
       "0da641f4cbbf2c753b705482eb2915075c7e815ebf6aef77461bc1a0253f3e92"},
      {"fld_12_4mm_acme",
       "73790dd1e686c176906fd8c5970e58b2196d841dbb110b934fcf631c88aeef5d"},
      {"fld_12_acme",
       "e73b179a644fe1f5fe3855ca765cf6ed1ee0f6504a4514d5e1f1c0275d3c9220"},
      {"fld_12_oxbry",
       "61ac15f990336c0a7a4e0d96fd3738c1cb757d2d9901d898c8d07df1e7a5ccfb"},
      {"fld_15_4mm_acme",
       "be20caf22c5cdef71fc35832717540fef7b552fd3222e558634552d8b5dd7332"},
      {"fld_16_acme",
       "1be2dbe3776bc3222cc67666e7e6cd5127ebd9999dd85c5ee29cfa58a822dd99"},
      {"fld_16_oxbry",
       "dac9ee9da6cc4ff9dedb63b30bd0522dd3c04b68ca1423315f2141cd9523121c"},
      {"jpn_cel_film",
       "e39e08173960c6c6d3885d45711a156fcaf1bae65f089916d3bfc52abd4643a3"},
      {"jpn_cel_tv",
       "32557222a010c4a3f743c9def163f0ea7537c8e68bf02de44e086242099601b8"}};
  return guides;
}

// The embedded guide's bytes, or empty when its digest is not the pinned one.
QByteArray guideBytes(const QString& name) {
  QFile file(":/automation/fdg/" + name + ".fdg");
  if (!file.open(QIODevice::ReadOnly)) return {};
  const QByteArray bytes = file.readAll();
  const QString digest   = QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
  const auto pinned = pinnedGuides().find(name);
  return pinned != pinnedGuides().end() && pinned->second == digest
             ? bytes
             : QByteArray();
}

int holeCount(const QByteArray& guide) {
  int holes = 0;
  for (const QByteArray& line : guide.split('\n'))
    if (line.trimmed().startsWith("HOLE ")) ++holes;
  return holes;
}

[[noreturn]] void invalidField(const QString& field, const QString& message) {
  throw Error("invalid_params", message, {{"field", "settings." + field}});
}

void requireLineSettings(const QJsonObject& settings) {
  const QString mode = settings.value("line_processing").toString();
  const int colors   = settings.value("colors").toArray().size();
  if ((mode == "none") == settings.contains("black"))
    invalidField("black",
                 "black is required with greyscale or color line processing "
                 "and refused with none.");
  if (mode != "color" && settings.contains("colors") && colors > 0)
    invalidField("colors",
                 "colors are cleaned only with color line processing.");
  const bool morphological = settings.value("antialias") == "morphological";
  if (morphological != settings.contains("morphological_intensity"))
    invalidField("morphological_intensity",
                 "morphological_intensity goes with antialias morphological "
                 "and only with it.");
}

void requireAutocenter(const QJsonObject& autocenter) {
  const bool guided = autocenter.value("type") == "field_guide";
  for (const char* field : {"field_guide", "peg_side", "on_failure"})
    if (guided != autocenter.contains(field))
      invalidField(QString("autocenter.") + field,
                   "field_guide, peg_side and on_failure go with autocenter "
                   "type field_guide and only with it.");
}

// ------------------------------------------------------------ helper state

// The parameters of this helper's one job; TCleanupper keeps a pointer to
// them for the life of the process.
CleanupParameters& helperParameters() {
  static CleanupParameters parameters;
  return parameters;
}

CleanupTypes::PEGS_SIDE pegSide(const QString& side) {
  if (side == "top") return CleanupTypes::PEGS_TOP;
  if (side == "left") return CleanupTypes::PEGS_LEFT;
  if (side == "right") return CleanupTypes::PEGS_RIGHT;
  return CleanupTypes::PEGS_BOTTOM;
}

// Write the requested guide into this helper's private configuration
// folder, where the native field guide reader looks, before its first use.
void installGuide(const QString& name) {
  const QByteArray bytes = guideBytes(name);
  if (bytes.isEmpty())
    throw Error("rejected", "The embedded field guide fails its digest.");
  const QString folder = (TEnv::getConfigDir() + "fdg").getQString();
  QFile file(QDir(folder).filePath(name + ".fdg"));
  if (!QDir().mkpath(folder) || !file.open(QIODevice::WriteOnly) ||
      file.write(bytes) != bytes.size())
    throw Error("rejected", "The field guide cannot be installed.");
}

void setBlack(TPalette& palette, const QJsonObject& black) {
  auto* style = dynamic_cast<TBlackCleanupStyle*>(palette.getStyle(1));
  if (!style) throw Error("rejected", "The cleanup palette has no black.");
  style->enableContrast(true);
  style->setBrightness(black.value("brightness").toInt());
  style->setContrast(black.value("contrast").toInt());
  style->setColorThreshold(black.value("color_threshold").toInt());
  style->setWhiteThreshold(black.value("white_threshold").toInt());
}

void addColors(TPalette& palette, const QJsonArray& colors) {
  for (const QJsonValue& value : colors) {
    const QJsonObject color = value.toObject();
    const QJsonArray rgb    = color.value("color").toArray();
    auto* style             = new TColorCleanupStyle(
        TPixel32(rgb.at(0).toInt(), rgb.at(1).toInt(), rgb.at(2).toInt()));
    style->enableContrast(true);
    style->setBrightness(color.value("brightness").toInt());
    style->setContrast(color.value("contrast").toInt());
    style->setHRange(color.value("hue_range").toInt());
    style->setLineWidth(color.value("line_width").toInt());
    palette.getPage(0)->addStyle(palette.addStyle(style));
  }
}

void setCamera(CleanupParameters& parameters, const QJsonObject& camera) {
  const int width   = camera.value("width_px").toInt();
  const int height  = camera.value("height_px").toInt();
  const double inch = camera.value("width_inch").toDouble();
  parameters.m_camera.setRes(TDimension(width, height));
  parameters.m_camera.setSize(TDimensionD(inch, inch * height / width));
}

int lineMode(const QString& mode) {
  if (mode == "none") return lpNone;
  return mode == "color" ? lpColor : lpGrey;
}

QJsonArray affineJson(const TAffine& aff) {
  return {aff.a11, aff.a12, aff.a13, aff.a21, aff.a22, aff.a23};
}

QJsonArray pointJson(const TPointD& point) { return {point.x, point.y}; }

bool emptyIndexed(const TToonzImageP& image) {
  const TRasterCM32P raster = image->getRaster();
  for (int y = 0; y < raster->getLy(); ++y)
    for (int x = 0; x < raster->getLx(); ++x)
      if (raster->pixels(y)[x].getTone() < 255) return false;
  return true;
}

bool emptyFullColor(const TRasterImageP& image) {
  const TRaster32P raster = image->getRaster();
  for (int y = 0; y < raster->getLy(); ++y)
    for (int x = 0; x < raster->getLx(); ++x) {
      const TPixel32 pixel = raster->pixels(y)[x];
      if (pixel.m && (pixel.r < 250 || pixel.g < 250 || pixel.b < 250))
        return false;
    }
  return true;
}

// An 8-bit straight-alpha preview of a native RGBA raster, longest side at
// most ConversionPreviewSide.
QImage previewImage(const TRaster32P& raster) {
  QImage image(raster->getLx(), raster->getLy(),
               QImage::Format_ARGB32_Premultiplied);
  for (int y = 0; y < raster->getLy(); ++y) {
    const TPixel32* row = raster->pixels(raster->getLy() - 1 - y);
    auto* out           = reinterpret_cast<QRgb*>(image.scanLine(y));
    for (int x = 0; x < raster->getLx(); ++x)
      out[x] = qRgba(row[x].r, row[x].g, row[x].b, row[x].m);
  }
  if (std::max(image.width(), image.height()) <= CleanupPreviewSide)
    return image;
  return image.scaled(CleanupPreviewSide, CleanupPreviewSide,
                      Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

TRaster32P renderIndexed(const TToonzImageP& image, TPalette* palette) {
  TRaster32P raster(image->getRaster()->getSize());
  TRop::convert(raster, image->getRaster(), TPaletteP(palette));
  return raster;
}

// The registration of one drawing: the affine from source to output pixels,
// its rotation, and where the output centre comes from.
QJsonObject registration(const TAffine& aff, const TDimension& output,
                         bool requested, bool autocentered, bool empty) {
  const TPointD outputCenter((output.lx - 1) / 2.0, (output.ly - 1) / 2.0);
  const TPointD sourceCenter = aff.inv() * outputCenter;
  return {{"affine", affineJson(aff)},
          {"angle_degrees", std::atan2(aff.a21, aff.a11) * 180.0 / M_PI},
          {"source_center_px", pointJson(sourceCenter)},
          {"output_center_px", pointJson(outputCenter)},
          {"empty_output", empty},
          {"autocenter",
           QJsonObject{{"requested", requested},
                       {"succeeded",
                        requested ? QJsonValue(autocentered) : QJsonValue()},
                       {"holes_found", QJsonValue()}}}};
}

}  // namespace

QJsonArray fieldGuideCatalog() {
  QJsonArray guides;
  for (const auto& [name, digest] : pinnedGuides()) {
    const QByteArray bytes = guideBytes(name);
    if (bytes.isEmpty()) continue;
    guides.append(QJsonObject{
        {"name", name}, {"holes", holeCount(bytes)}, {"sha256", digest}});
  }
  return guides;
}

QStringList fieldGuideNames() {
  QStringList names;
  for (const auto& entry : pinnedGuides()) names.append(entry.first);
  return names;
}

void requireCleanupSettings(const QJsonObject& settings) {
  const QJsonObject camera = settings.value("camera").toObject();
  const qint64 pixels      = qint64(camera.value("width_px").toInt()) *
                             camera.value("height_px").toInt();
  if (pixels > 16777216)
    throw Error("resource_limit",
                "The cleanup camera exceeds 16,777,216 pixels.",
                {{"limit", "output_raster_pixels"}});
  const double dpi = cleanupOutputDpi(settings);
  if (dpi < 10 || dpi > 2400)
    invalidField("camera",
                 "The output DPI (width_px / width_inch) must be 10 to 2400.");
  requireLineSettings(settings);
  requireAutocenter(settings.value("autocenter").toObject());
}

double cleanupOutputDpi(const QJsonObject& settings) {
  const QJsonObject camera = settings.value("camera").toObject();
  return camera.value("width_px").toDouble() /
         camera.value("width_inch").toDouble();
}

QString cleanupOutputFormat(const QJsonObject& settings) {
  return settings.value("line_processing") == "none" ? "rgba8" : "toonzRaster";
}

void prepareCleanupHelper(const QJsonObject& settings) {
  CleanupParameters& parameters = helperParameters();
  const QJsonObject autocenter  = settings.value("autocenter").toObject();
  if (autocenter.value("type") == "field_guide") {
    const QString guide = autocenter.value("field_guide").toString();
    installGuide(guide);
    if (!parameters.setFdgByName(guide.toStdString()))
      throw Error("rejected", "The native reader did not load the guide.");
    parameters.m_autocenterType = CleanupTypes::AUTOCENTER_FDG;
    parameters.m_pegSide = pegSide(autocenter.value("peg_side").toString());
  } else {
    parameters.m_autocenterType = CleanupTypes::AUTOCENTER_NONE;
  }
  setCamera(parameters, settings.value("camera").toObject());
  parameters.m_rotate                   = settings.value("rotate").toInt();
  parameters.m_flipx                    = settings.value("flip_x").toBool();
  parameters.m_flipy                    = settings.value("flip_y").toBool();
  parameters.m_offx                     = settings.value("offset_x").toDouble();
  parameters.m_offy                     = settings.value("offset_y").toDouble();
  parameters.m_closestField             = 999;
  parameters.m_autoAdjustMode           = CleanupTypes::AUTO_ADJ_NONE;
  parameters.m_transparencyCheckEnabled = false;
  parameters.m_lineProcessingMode =
      lineMode(settings.value("line_processing").toString());
  parameters.m_sharpness     = settings.value("sharpness").toInt();
  parameters.m_despeckling   = settings.value("despeckling").toInt();
  parameters.m_noAntialias   = settings.value("antialias") == "none";
  parameters.m_postAntialias = settings.value("antialias") == "morphological";
  parameters.m_aaValue = settings.value("morphological_intensity").toInt();
  TPalette* palette    = parameters.m_cleanupPalette.getPointer();
  if (settings.contains("black"))
    setBlack(*palette, settings.value("black").toObject());
  addColors(*palette, settings.value("colors").toArray());
  TCleanupper::instance()->setParameters(&parameters);
}

TPaletteP cleanupOutputPalette() {
  return TPaletteP(
      TCleanupper::instance()->createToonzPaletteFromCleanupPalette());
}

CleanedDrawing cleanDrawing(const QJsonObject& settings, TRasterImageP source,
                            const TPointD& sourceDpi, bool first,
                            TPalette* palette) {
  TCleanupper* cleanupper = TCleanupper::instance();
  cleanupper->setSourceDpi(sourceDpi);
  const QJsonObject autocenter = settings.value("autocenter").toObject();
  const bool requested         = autocenter.value("type") == "field_guide";
  const bool cameraTest        = settings.value("view") == "camera_test";
  TAffine aff;
  double blur = 0;
  TDimension outDim;
  TPointD outDpi;
  bool sameDpi            = false;
  const bool autocentered = cleanupper->getResampleValues(
      source, aff, blur, outDim, outDpi, cameraTest, sameDpi);
  CleanedDrawing result;
  result.autocenterFailed = requested && !autocentered;
  if (cameraTest || settings.value("line_processing") == "none") {
    TRasterImageP resampled;
    cleanupper->process(source, first, resampled, cameraTest, true, true,
                        nullptr, source->getRaster());
    result.image   = TImageP(resampled.getPointer());
    result.preview = previewImage(resampled->getRaster());
    result.empty   = emptyFullColor(resampled);
  } else {
    TRasterImageP resampled;
    std::unique_ptr<CleanupPreprocessedImage> processed(
        cleanupper->process(source, first, resampled));
    if (!processed) throw Error("native", "The native cleanup failed.");
    const TToonzImageP indexed = cleanupper->finalize(processed.get(), true);
    indexed->setPalette(palette);
    result.image   = TImageP(indexed.getPointer());
    result.preview = previewImage(renderIndexed(indexed, palette));
    result.empty   = emptyIndexed(indexed);
  }
  if (const TRasterImageP fullcolor = result.image)
    fullcolor->setDpi(outDpi.x, outDpi.y);
  result.registration =
      registration(aff, outDim, requested, autocentered, result.empty);
  return result;
}

}  // namespace GroundzeroAutomation
