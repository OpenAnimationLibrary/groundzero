#include "automation_brush_common.h"
#include "automation_build_identity.h"
#include "automation_drawing_common.h"

#include "tpalette.h"
#include "trasterimage.h"
#include "tstroke.h"
#include "ttoonzimage.h"
#include "tvectorimage.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"

#include <QCryptographicHash>
#include <QJsonDocument>

#include <algorithm>
#include <cmath>

namespace GroundzeroAutomation {
namespace BrushTool {
using namespace DrawingCommon;

QJsonObject numberRange(double minimum, double maximum) {
  return {{"type", "number"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject strictObject(const QJsonObject& properties,
                         const QStringList& required) {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", properties},
          {"required", QJsonArray::fromStringList(required)}};
}

QJsonObject minMax(double minimum, double maximum, bool integers) {
  const QJsonObject bound = integers ? range(int(minimum), int(maximum))
                                     : numberRange(minimum, maximum);
  return strictObject({{"min", bound}, {"max", bound}}, {"min", "max"});
}

QJsonObject fittingSchema() {
  return strictObject({{"pixel_size", numberRange(0.05, 64)}}, {"pixel_size"});
}

QJsonObject samplesSchema(bool pressure) {
  QJsonObject properties{{"x", numberRange(-kMaxCoordinate, kMaxCoordinate)},
                         {"y", numberRange(-kMaxCoordinate, kMaxCoordinate)},
                         {"t_ms", numberRange(0, 600000)}};
  if (pressure) properties.insert("pressure", numberRange(0, 1));
  return boundedArray(strictObject(properties, {"x", "y", "t_ms"}), 1,
                      BrushEngine::kMaxSamples);
}

QJsonObject polygonSchema() {
  const QJsonObject point =
      strictObject({{"x", numberRange(-kMaxCoordinate, kMaxCoordinate)},
                    {"y", numberRange(-kMaxCoordinate, kMaxCoordinate)}},
                   {"x", "y"});
  return boundedArray(point, 3, 1024);
}

QJsonObject selectiveStyleSchema() {
  return {{"oneOf", QJsonArray{range(1, kMaxStyles - 1),
                               QJsonObject{{"type", "null"}}}}};
}

QString jsonDigest(const QJsonObject& object) {
  return "sha256:" + QString::fromLatin1(
                         QCryptographicHash::hash(QJsonDocument(object).toJson(
                                                      QJsonDocument::Compact),
                                                  QCryptographicHash::Sha256)
                             .toHex());
}

QString inputsDigest(QJsonObject params) {
  for (const char* key :
       {"document_id", "expected_revision", "operation_id", "dry_run"})
    params.remove(key);
  return jsonDigest(params);
}

QString engineVersion(const QString& engine) {
  QString build;
  try {
    build = buildIdentity().value("build_digest").toString().left(16);
  } catch (const Error&) {
    build = "unidentified";
  }
  return engine + "@" + build;
}

void requireRevision(const Document& document, const QJsonObject& params) {
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error("stale_revision",
                "The document changed; read the drawing again.",
                {{"revision", document.revisionText()}});
}

void requireEngineFormat(const QString& engine, const QString& format) {
  const bool matches = (engine == "vector" && format == "vector") ||
                       (engine == "toonz_raster" && format == "toonzRaster") ||
                       (engine == "fullcolor" && format == "rgba8");
  if (!matches)
    throw Error("unsupported_type",
                "The engine does not paint this drawing's format",
                {{"engine", engine}, {"format", format}});
}

BrushEngine::Gesture parseGesture(const QJsonArray& values,
                                  const QString& pressureInput) {
  const bool pressure = pressureInput == "samples";
  BrushEngine::Gesture gesture;
  gesture.hasPressure = pressure;
  double last         = 0.0;
  for (int index = 0; index < values.size(); ++index) {
    const QJsonObject sample = values.at(index).toObject();
    if (sample.contains("pressure") != pressure)
      throw Error("invalid_params",
                  pressure ? "pressure_input samples needs pressure on every "
                             "sample"
                           : "pressure_input none takes no pressure",
                  {{"reason", "pressure_input"}, {"sample", index}});
    BrushEngine::Sample parsed;
    parsed.position =
        TPointD(sample.value("x").toDouble(), sample.value("y").toDouble());
    parsed.tMs      = sample.value("t_ms").toDouble();
    parsed.pressure = sample.value("pressure").toDouble(1.0);
    if (index > 0 && parsed.tMs < last)
      throw Error("invalid_params", "Sample times must not decrease",
                  {{"reason", "decreasing_time"}, {"sample", index}});
    last = parsed.tMs;
    gesture.samples.push_back(parsed);
  }
  return gesture;
}

void preflightPoints(const BrushEngine::Gesture& gesture, double step,
                     int multiplier) {
  double length = 0.0;
  for (size_t i = 1; i < gesture.samples.size(); ++i)
    length +=
        tdistance(gesture.samples[i].position, gesture.samples[i - 1].position);
  const double estimate =
      (length / step + double(gesture.samples.size())) * multiplier;
  if (estimate > BrushEngine::kMaxGeneratedPoints)
    throw Error("resource_limit",
                "The gesture would generate more than 262144 points at this "
                "step; nothing changed.",
                {{"bound", "generated_points"},
                 {"estimate", std::ceil(estimate)},
                 {"limit", BrushEngine::kMaxGeneratedPoints}});
}

std::vector<TPointD> parsePolygon(const QJsonArray& values) {
  std::vector<TPointD> polygon;
  for (const QJsonValue& value : values) {
    const QJsonObject point = value.toObject();
    polygon.emplace_back(point.value("x").toDouble(),
                         point.value("y").toDouble());
  }
  std::vector<TPointD> distinct;
  for (const TPointD& point : polygon)
    if (std::find(distinct.begin(), distinct.end(), point) == distinct.end())
      distinct.push_back(point);
  if (distinct.size() < 3)
    throw Error("unsupported_geometry",
                "An area needs at least three distinct points",
                {{"reason", "degenerate_polygon"}});
  return polygon;
}

int selectiveStyle(const QJsonValue& value, TPalette* palette) {
  if (value.isNull()) return 0;
  const int id = value.toInt();
  if (!palette || id >= palette->getStyleCount() || !palette->getStyle(id))
    throw Error("unsupported_style", "The selective style does not exist",
                {{"style_id", id}});
  return id;
}

void requirePagedStyle(TPalette* palette, int styleId) {
  if (palette->getStylePage(styleId)) return;
  throw Error("unsupported_style", "The style is not on a palette page.",
              {{"style_id", styleId},
               {"native_tag", palette->getStyle(styleId)->getTagId()},
               {"kind", "unpaged"},
               {"reason", "not_paged"}});
}

namespace {

class Locked final {
  TRasterP m_raster;

public:
  explicit Locked(const TRasterP& raster) : m_raster(raster) {
    m_raster->lock();
  }
  ~Locked() { m_raster->unlock(); }
  Locked(const Locked&)            = delete;
  Locked& operator=(const Locked&) = delete;
};

TRect savebox(const TImageP& image) {
  if (const TToonzImageP toonz = image) return toonz->getSavebox();
  if (const TRasterImageP raster = image) return raster->getSavebox();
  return TRect();
}

// The bytes the canonical drawing digest uses for one pixel.
void appendPixel(QByteArray& bytes, const TRasterP& raster, int x, int y) {
  if (const TRasterCM32P toonz = raster) {
    const TPixelCM32 pixel = toonz->pixels(y)[x];
    const int ink = pixel.getInk(), paint = pixel.getPaint();
    bytes.append(char(ink >> 8)).append(char(ink & 255));
    bytes.append(char(paint >> 8)).append(char(paint & 255));
    bytes.append(char(pixel.getTone()));
    return;
  }
  const TPixel32 pixel = TRaster32P(raster)->pixels(y)[x];
  bytes.append(char(pixel.r)).append(char(pixel.g));
  bytes.append(char(pixel.b)).append(char(pixel.m));
}

bool samePixel(const TRasterP& a, const TRasterP& b, int x, int y) {
  if (const TRasterCM32P toonz = a)
    return toonz->pixels(y)[x].getValue() ==
           TRasterCM32P(b)->pixels(y)[x].getValue();
  return TRaster32P(a)->pixels(y)[x] == TRaster32P(b)->pixels(y)[x];
}

}  // namespace

RasterChange rasterChange(const TImageP& before, const TImageP& after) {
  const TRasterP a = before->raster(), b = after->raster();
  if (a->getSize() != b->getSize())
    throw Error("native_error", "The brush engine changed the raster size");
  RasterChange change;
  change.saveboxChanged = savebox(before) != savebox(after);
  Locked lockA(a), lockB(b);
  int x0 = a->getLx(), y0 = a->getLy(), x1 = -1, y1 = -1;
  for (int y = 0; y < a->getLy(); ++y)
    for (int x = 0; x < a->getLx(); ++x) {
      if (samePixel(a, b, x, y)) continue;
      ++change.pixels;
      x0 = std::min(x0, x), y0 = std::min(y0, y);
      x1 = std::max(x1, x), y1 = std::max(y1, y);
    }
  if (change.pixels == 0) return change;
  change.rect = TRect(x0, y0, x1, y1);
  QByteArray bytes;
  for (int y = y0; y <= y1; ++y)
    for (int x = x0; x <= x1; ++x) appendPixel(bytes, b, x, y);
  change.digest = QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
  return change;
}

QJsonObject rasterJson(const RasterChange& change, const QString& engine) {
  const QJsonValue rect = change.pixels == 0
                              ? QJsonValue()
                              : QJsonObject{{"x", change.rect.x0},
                                            {"y", change.rect.y0},
                                            {"width", change.rect.getLx()},
                                            {"height", change.rect.getLy()}};
  return {{"changed_rect", rect},
          {"changed_pixels", change.pixels},
          {"engine_version", engineVersion(engine)}};
}

QString rasterOutputDigest(const QString& engine, const RasterChange& change) {
  QJsonObject output = rasterJson(change, engine);
  output.remove("engine_version");
  output.insert("engine", engine);
  output.insert("pixels", change.digest);
  return jsonDigest(output);
}

void requireVectorBounds(const TVectorImage& image, const std::vector<int>& ids,
                         TPalette* palette) {
  if (image.getStrokeCount() > UINT(kMaxStrokes))
    throw Error("resource_limit", "The drawing would pass 4096 strokes",
                {{"bound", "strokes_per_drawing"}, {"limit", kMaxStrokes}});
  int points = 0;
  for (UINT i = 0; i < image.getStrokeCount(); ++i)
    points += image.getStroke(i)->getControlPointCount();
  if (points > 32768)
    throw Error("resource_limit", "The drawing would pass 32768 control points",
                {{"bound", "control_points_per_drawing"}, {"limit", 32768}});
  for (int id : ids) {
    const int index = image.getStrokeIndexById(id);
    if (index >= 0) validateNativeStroke(*image.getStroke(index), palette);
  }
}

double cameraDpi(Document& document) {
  const double dpi = document.scene->getCurrentCamera()->getDpi().x;
  if (!(dpi > 0.0) || !std::isfinite(dpi))
    throw Error("native_error", "The scene camera has no valid DPI");
  return dpi;
}

}  // namespace BrushTool
}  // namespace GroundzeroAutomation
