#include "automation_conversion.h"

#include "automation_drawing_digest.h"
#include "exportlevelcommand.h"

#include "tcolorstyles.h"
#include "tlevel_io.h"
#include "tpalette.h"
#include "trasterimage.h"
#include "trastercm.h"
#include "tstroke.h"
#include "ttoonzimage.h"
#include "tvectorimage.h"
#include "toonz/levelset.h"
#include "toonz/tcamera.h"
#include "toonz/tcenterlinevectorizer.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/vectorizerparameters.h"

#include <QDir>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error("conversion: " + message);
}

const TPixel32 Ink(200, 40, 40, 255);

// A closed square stroke of style 1 in the palette's ink colour.
TVectorImageP squareDrawing(TPalette* palette) {
  std::vector<TThickPoint> points;
  const double corners[5][2] = {
      {-15, -15}, {15, -15}, {15, 15}, {-15, 15}, {-15, -15}};
  for (int index = 0; index < 4; ++index) {
    const TPointD a(corners[index][0], corners[index][1]);
    const TPointD b(corners[index + 1][0], corners[index + 1][1]);
    points.push_back(TThickPoint(a, 4));
    points.push_back(TThickPoint((a + b) * 0.5, 4));
  }
  points.push_back(TThickPoint(TPointD(-15, -15), 4));
  TVectorImageP image = new TVectorImage;
  auto* stroke        = new TStroke(points);
  stroke->setStyle(1);
  stroke->setSelfLoop(true);
  image->addStroke(stroke);
  image->setPalette(palette);
  return image;
}

TPaletteP inkPalette() {
  TPaletteP palette = new TPalette;
  palette->setStyle(1, Ink);
  return palette;
}

IoCmd::ExportLevelOptions cameraOptions(int size, double dpi,
                                        const TPixel32& ground,
                                        bool antialias) {
  IoCmd::ExportLevelOptions options;
  options.m_camera.setRes(TDimension(size, size));
  options.m_camera.setSize(TDimensionD(size / dpi, size / dpi));
  options.m_bgColor     = ground;
  options.m_noAntialias = !antialias;
  return options;
}

TImageP exported(Context& context, const std::string& extension,
                 TPalette* palette, const IoCmd::ExportLevelOptions& options) {
  static ToonzScene scene;
  scene.setProject(context.project());
  TXshSimpleLevelP level = new TXshSimpleLevel(L"probe");
  level->setScene(&scene);
  level->setType(PLI_XSHLEVEL);
  level->setPalette(palette);
  level->setFrame(TFrameId(1), squareDrawing(palette).getPointer());
  return IoCmd::exportedImage(extension, *level, TFrameId(1), options);
}

// P-9: draw a square over transparent through the export path, write it
// with the native PNG writer and decode the file as straight RGBA. Edge
// pixels whose colour is the ink colour are straight; darker ones would mean
// the premultiplied readback reached the file as straight colour. Transparent
// rasterization is admitted on this result.
//
// An 8-bit premultiplied channel at alpha m holds its straight colour only to
// half a step, 255 / (2 m) of straight colour, so a nearly clear edge pixel
// cannot come back as the exact ink: at alpha 1 the ink's red, 200, becomes
// 255. The tolerance grows by that bound. A premultiplied value written as
// straight is darker by the ink times (1 - m / 255), well outside it.
void probeTransparentReadback(Context& context) {
  TPaletteP palette = inkPalette();
  const TRasterImageP image =
      exported(context, "png", palette.getPointer(),
               cameraOptions(128, 120, TPixel32::Transparent, true));
  require(bool(image), "P-9 export produced no RGBA drawing");
  const TRaster32P raster   = image->getRaster();
  int premultipliedInRaster = 0, partialInRaster = 0;
  for (int y = 0; y < raster->getLy(); ++y)
    for (int x = 0; x < raster->getLx(); ++x) {
      const TPixel32 pixel = raster->pixels(y)[x];
      if (pixel.m == 0 || pixel.m == 255) continue;
      ++partialInRaster;
      if (pixel.r <= pixel.m) ++premultipliedInRaster;
    }
  QTemporaryDir folder;
  const TFilePath path(
      QDir(folder.path()).filePath("probe..png").toStdWString());
  {
    TLevelWriterP writer(path);
    writer->getFrameWriter(TFrameId(1))->save(TImageP(image.getPointer()));
  }
  const QImage decoded(path.withFrame(TFrameId(1)).getQString());
  require(!decoded.isNull(), "P-9 PNG cannot be decoded");
  const QImage straight = decoded.convertToFormat(QImage::Format_ARGB32);
  int clear = 0, opaqueOutside = 0, inkEdges = 0, darkEdges = 0;
  int lowestDarkAlpha = 255;
  for (int y = 0; y < straight.height(); ++y)
    for (int x = 0; x < straight.width(); ++x) {
      const QRgb pixel   = straight.pixel(x, y);
      const int alpha    = qAlpha(pixel);
      const bool outside = x < 8 || y < 8 || x >= straight.width() - 8 ||
                           y >= straight.height() - 8;
      if (outside) (alpha == 0 ? clear : opaqueOutside)++;
      if (alpha == 0 || alpha == 255) continue;
      const int tolerance = 4 + 255 / (2 * alpha);
      if (std::abs(qRed(pixel) - Ink.r) <= tolerance &&
          std::abs(qGreen(pixel) - Ink.g) <= tolerance &&
          std::abs(qBlue(pixel) - Ink.b) <= tolerance) {
        ++inkEdges;
      } else {
        ++darkEdges;
        lowestDarkAlpha = std::min(lowestDarkAlpha, alpha);
      }
    }
  std::cout << "probe P-9: raster partial pixels " << partialInRaster
            << " (premultiplied " << premultipliedInRaster
            << "); PNG outside clear " << clear << ", outside opaque "
            << opaqueOutside << ", straight ink edges " << inkEdges
            << ", other edges " << darkEdges << " (lowest alpha "
            << lowestDarkAlpha << ")\n";
  require(partialInRaster > 0 && premultipliedInRaster == partialInRaster,
          "P-9 the readback has no antialiased premultiplied edge");
  require(clear > 0 && opaqueOutside == 0,
          "P-9 the transparent ground is not transparent in the PNG");
  require(inkEdges == partialInRaster && darkEdges == 0,
          "P-9 antialiased edges are not straight ink colour in the PNG");
}

// P-6: the software Toonz raster export keeps style ids and sets no DPI.
void probeToonzRasterExport(Context& context) {
  TPaletteP palette = inkPalette();
  palette->addStyle(TPixel32(10, 200, 10));
  const TToonzImageP image =
      exported(context, "tlv", palette.getPointer(),
               cameraOptions(128, 120, TPixel32::Transparent, true));
  require(bool(image), "P-6 export produced no Toonz raster drawing");
  double dpiX = 0, dpiY = 0;
  image->getDpi(dpiX, dpiY);
  int inkOne                = 0;
  const TRasterCM32P raster = image->getRaster();
  for (int y = 0; y < raster->getLy(); ++y)
    for (int x = 0; x < raster->getLx(); ++x)
      if (raster->pixels(y)[x].getInk() == 1 &&
          raster->pixels(y)[x].getTone() < 255)
        ++inkOne;
  require(inkOne > 0, "P-6 Toonz raster export lost the stroke's style id");
  std::cout << "probe P-6: Toonz raster export ink-1 pixels " << inkOne
            << ", native DPI " << dpiX << " x " << dpiY << '\n';
}

TToonzImageP ringDrawing() {
  TRasterCM32P raster(64, 64);
  raster->fill(TPixelCM32());
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 64; ++x) {
      const int dx = x - 32, dy = y - 32;
      const int radius = dx * dx + dy * dy;
      if (radius >= 15 * 15 && radius <= 19 * 19)
        raster->pixels(y)[x] = TPixelCM32(1, 0, 0);
    }
  TToonzImageP image(new TToonzImage(raster, raster->getBounds()));
  image->setDpi(96, 96);
  return image;
}

// P-2: the same drawing and settings vectorize to the same drawing.
void vectorizerIsDeterministic() {
  QString digests[2];
  for (QString& digest : digests) {
    TPaletteP palette = inkPalette();
    TToonzImageP ring = ringDrawing();
    ring->setPalette(palette.getPointer());
    VectorizerParameters parameters;
    VectorizerCore core;
    const TVectorImageP result = core.vectorize(
        ring.getPointer(), parameters.getCenterlineConfiguration(0.0),
        palette.getPointer());
    require(bool(result) && result->getStrokeCount() > 0,
            "P-2 vectorization made no strokes");
    result->setPalette(palette.getPointer());
    digest = drawingContentDigest(TImageP(result.getPointer()));
  }
  require(digests[0] == digests[1],
          "P-2 the same input vectorized to different drawings");
  std::cout << "probe P-2: two runs give drawing digest "
            << digests[0].left(16).toStdString() << '\n';
}

void catalogIsPlain() {
  const QJsonArray operations = conversionOperations();
  QStringList names;
  for (const QJsonValue& value : operations) {
    const QJsonObject tool   = value.toObject();
    const QJsonObject schema = tool.value("inputSchema").toObject();
    names.append(tool.value("name").toString());
    require(schema.value("type") == "object" && !schema.contains("oneOf"),
            "a conversion input schema is not a plain object");
  }
  require(
      names == QStringList{"conversion.capabilities", "conversion.vectorize",
                           "conversion.rasterize", "cleanup.preview",
                           "cleanup.submit", "conversion.to_toonz_raster",
                           "conversion.svg_import", "conversion.svg_export",
                           "conversion.publish"},
      "the conversion toolset does not list its tools");
}

// A document with a vector level, an RGBA level and an RGBA level whose
// drawing number exceeds the vector limit.
struct Fixture final {
  Context& context;
  Document& document;
  QString vector;
  QString raster;
  QString numbered;

  explicit Fixture(Context& owner)
      : context(owner)
      , document(owner.addDocument(std::make_unique<ToonzScene>())) {
    ToonzScene& scene = *document.scene;
    scene.setScenePath(context.project()->getScenesPath() + "convert.tnz");
    TPaletteP palette = inkPalette();
    TXshSimpleLevel* ink =
        scene.createNewLevel(PLI_XSHLEVEL, L"Ink")->getSimpleLevel();
    ink->setPalette(palette.getPointer());
    ink->setFrame(TFrameId(1),
                  squareDrawing(palette.getPointer()).getPointer());
    vector = document.idForLevel(ink);
    TXshSimpleLevel* paper =
        scene.createNewLevel(OVL_XSHLEVEL, L"Paper")->getSimpleLevel();
    TRaster32P pixels(16, 16);
    pixels->fill(TPixel32::White);
    paper->setFrame(TFrameId(1), new TRasterImage(pixels));
    raster = document.idForLevel(paper);
    TXshSimpleLevel* farLevel =
        scene.createNewLevel(OVL_XSHLEVEL, L"Far")->getSimpleLevel();
    farLevel->setFrame(TFrameId(70000), new TRasterImage(pixels));
    numbered = document.idForLevel(farLevel);
  }
  ~Fixture() { context.removeDocument(document.id); }

  QJsonObject vectorize(const QString& level) const {
    return {{"document_id", document.id},
            {"source", QJsonObject{{"kind", "level"}, {"level_id", level}}},
            {"on_drawing_failure", "continue"},
            {"settings", QJsonObject{{"mode", "centerline"},
                                     {"threshold", 8},
                                     {"accuracy", 9},
                                     {"despeckling", 5},
                                     {"max_thickness", 200},
                                     {"thickness_ratio_first", 100},
                                     {"thickness_ratio_last", 100},
                                     {"make_frame", false},
                                     {"paint_fill", false},
                                     {"align_boundary_strokes", false}}}};
  }

  QJsonObject rasterize(const QString& level, const QString& format) const {
    QJsonObject params{
        {"document_id", document.id},
        {"source", QJsonObject{{"kind", "level"}, {"level_id", level}}},
        {"on_drawing_failure", "continue"},
        {"output_format", format},
        {"camera", QJsonObject{{"width", 64}, {"height", 64}, {"dpi", 120}}},
        {"antialias", true}};
    if (format == "rgba8")
      params.insert("background",
                    QJsonObject{{"kind", "opaque"},
                                {"color", QJsonArray{255, 255, 255}}});
    return params;
  }
};

QString refusal(Context& context, const QString& method,
                const QJsonObject& params) {
  try {
    executeConversion(context, method, params);
  } catch (const Error& error) {
    return error.code;
  }
  return QString();
}

void expect(Context& context, const QString& method, const QJsonObject& params,
            const QString& code, const std::string& what) {
  const QString actual = refusal(context, method, params);
  require(actual == code,
          what + ": expected " + code.toStdString() + ", got " +
              (actual.isEmpty() ? "success" : actual.toStdString()));
}

// Every refusal before a job exists, in the contract's order: source and
// format checks first, then drawings, then the request's own bounds.
void admissionRefusals(Context& context) {
  Fixture fixture(context);
  expect(context, "conversion.vectorize", fixture.vectorize(fixture.vector),
         "unsupported_type", "vectorizing a vector level");
  expect(context, "conversion.rasterize",
         fixture.rasterize(fixture.raster, "toonzRaster"), "unsupported_type",
         "rasterizing an RGBA level");
  QJsonObject missing = fixture.vectorize(fixture.raster);
  QJsonObject source  = missing.value("source").toObject();
  source.insert("drawings",
                QJsonArray{QJsonObject{{"number", 9}, {"suffix", ""}}});
  missing.insert("source", source);
  expect(context, "conversion.vectorize", missing, "missing_drawing",
         "a drawing the level lacks");
  expect(context, "conversion.vectorize", fixture.vectorize(fixture.numbered),
         "unsupported_drawing_id", "a drawing number past 65535");
  QJsonObject coloured = fixture.rasterize(fixture.vector, "rgba8");
  coloured.insert("background", QJsonObject{{"kind", "transparent"},
                                            {"color", QJsonArray{0, 0, 0}}});
  expect(context, "conversion.rasterize", coloured, "invalid_params",
         "a colour for a transparent background");
  QJsonObject ground = fixture.rasterize(fixture.vector, "toonzRaster");
  ground.insert("background", QJsonObject{{"kind", "opaque"},
                                          {"color", QJsonArray{0, 0, 0}}});
  expect(context, "conversion.rasterize", ground, "invalid_params",
         "a background for Toonz raster output");
  QJsonObject huge = fixture.rasterize(fixture.vector, "toonzRaster");
  huge.insert("camera",
              QJsonObject{{"width", 8192}, {"height", 8192}, {"dpi", 120}});
  expect(context, "conversion.rasterize", huge, "resource_limit",
         "a camera past 16,777,216 pixels");
}

QString refusedField(Context& context, const QJsonObject& params) {
  try {
    executeConversion(context, "conversion.vectorize", params);
  } catch (const Error& error) {
    if (error.code == "invalid_params")
      return error.details.value("field").toString();
  }
  return QString();
}

// The flat settings and source objects: each mode takes all of its own
// parameters within its own bounds and none of the other's.
void settingsFollowTheirMode(Context& context) {
  Fixture fixture(context);
  const QJsonObject valid = fixture.vectorize(fixture.raster);
  QJsonObject params      = valid;
  QJsonObject settings    = valid.value("settings").toObject();
  settings.remove("threshold");
  params.insert("settings", settings);
  require(refusedField(context, params) == "settings.threshold",
          "a missing centerline parameter was not refused");
  settings = valid.value("settings").toObject();
  settings.insert("despeckling", 0);
  params.insert("settings", settings);
  require(refusedField(context, params) == "settings.despeckling",
          "centerline despeckling 0 (outline range) was not refused");
  settings = valid.value("settings").toObject();
  settings.insert("max_colors", 8);
  params.insert("settings", settings);
  require(refusedField(context, params) == "settings.max_colors",
          "an outline parameter in centerline settings was not refused");
  params             = valid;
  QJsonObject source = valid.value("source").toObject();
  source.insert("job_id", "job_x");
  params.insert("source", source);
  require(refusedField(context, params) == "source.job_id",
          "a level source naming a job was not refused");
}

void capabilitiesListEveryMode(Context& context) {
  const QJsonObject catalog =
      executeConversion(context, "conversion.capabilities", {}).toObject();
  QStringList modes;
  for (const QJsonValue& value : catalog.value("modes").toArray()) {
    const QJsonObject mode = value.toObject();
    modes.append(mode.value("mode").toString());
    require(mode.value("available").toBool() ==
                mode.value("unavailable_reason").isNull(),
            "a mode's availability and reason disagree");
  }
  require(modes == QStringList{"centerline", "outline", "rasterize_rgba8",
                               "rasterize_toonz_raster", "to_toonz_raster",
                               "svg_import", "svg_export",
                               "cleanup_line_processing",
                               "cleanup_no_line_processing"},
          "capabilities do not list every mode");
  require(catalog.value("rasterize_background")
              .toObject()
              .value("transparent_qualified")
              .toBool(),
          "capabilities do not list transparent rasterization (P-9)");
}

}  // namespace

void runAutomationConversionTests(Context& context) {
  probeTransparentReadback(context);
  probeToonzRasterExport(context);
  vectorizerIsDeterministic();
  catalogIsPlain();
  admissionRefusals(context);
  settingsFollowTheirMode(context);
  capabilitiesListEveryMode(context);
  std::cout << "automation-conversion-test: probes, catalog and admission PASS"
            << std::endl;
}

}  // namespace GroundzeroAutomation
