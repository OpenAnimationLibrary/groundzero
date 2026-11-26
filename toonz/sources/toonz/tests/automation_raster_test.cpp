#include "automation.h"
#include "automation_drawing.h"

#include "tpalette.h"
#include "tpixelcm.h"
#include "trasterimage.h"
#include "ttoonzimage.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"

#include <QJsonArray>

#include <iostream>
#include <memory>
#include <stdexcept>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

QJsonObject drawingId() { return {{"number", 1}, {"suffix", ""}}; }

// One drawing of the given format and size in a fresh level.
TImageP drawing(Context& context, Document& document, const QString& format,
                int width, int height) {
  const auto level =
      executeScene(
          context, "level.create",
          {{"document_id", document.id}, {"name", format}, {"format", format}})
          .toObject()
          .value("level_id")
          .toString();
  executeDrawing(context, "drawing.create",
                 {{"document_id", document.id},
                  {"level_id", level},
                  {"drawing_id", drawingId()},
                  {"format", format},
                  {"width", width},
                  {"height", height},
                  {"dpi", 120}});
  return document.level(level)->getSimpleLevel()->getFrame(TFrameId(1), false);
}

QString levelOf(Document& document, const QString& name) {
  for (auto entry = document.levels.begin(); entry != document.levels.end();
       ++entry)
    if (QString::fromStdWString(entry.value()->getName()) == name)
      return entry.key();
  throw std::runtime_error("level not found");
}

QJsonObject request(Document& document, const QString& format) {
  return {{"document_id", document.id},
          {"level_id", levelOf(document, format)},
          {"drawing_id", drawingId()},
          {"sharing", "all_exposures"},
          {"coordinate_space", "raster_pixels_lower_left"}};
}

TImageP current(Document& document, const QString& format) {
  return document.level(levelOf(document, format))
      ->getSimpleLevel()
      ->getFrame(TFrameId(1), false);
}

// A concave polygon selects by pixel centres with the even-odd rule: the
// notch between its two arms stays outside, and a self-crossing star leaves
// its centre out.
void polygonMaskUsesCentresEvenOdd(Context& context, Document& document) {
  drawing(context, document, "rgba8", 8, 8);
  auto clear        = request(document, "rgba8");
  TRaster32P raster = current(document, "rgba8")->raster();
  raster->fill(TPixel32(10, 20, 30, 255));
  const QJsonArray u{
      QJsonObject{{"x", 0}, {"y", 0}}, QJsonObject{{"x", 8}, {"y", 0}},
      QJsonObject{{"x", 8}, {"y", 8}}, QJsonObject{{"x", 6}, {"y", 8}},
      QJsonObject{{"x", 6}, {"y", 2}}, QJsonObject{{"x", 2}, {"y", 2}},
      QJsonObject{{"x", 2}, {"y", 8}}, QJsonObject{{"x", 0}, {"y", 8}}};
  clear.insert("mask", QJsonObject{{"kind", "polygon"}, {"points", u}});
  clear.insert("channels", "all");
  const auto result =
      executeDrawing(context, "raster.area.clear", clear).toObject();
  require(result.value("changed_pixels").toDouble() == 8 * 2 + 2 * 6 * 2,
          "the U selects its arms and base only");
  raster = current(document, "rgba8")->raster();
  require(raster->pixels(5)[4].m == 255, "the notch of the U stays outside");
  require(raster->pixels(5)[1].m == 0, "an arm is cleared");
  require(raster->pixels(1)[4].m == 0, "the base is cleared");
}

// A diagonal edge shows where the scan runs: on the row through each pixel's
// centre, not on its lower edge. The right triangle (0,0) (8,0) (0,8) covers
// 7 - y pixels of row y, and a pixel whose centre lies on the diagonal stays
// outside.
void polygonMaskScansTheRowThroughPixelCentres(Context& context,
                                               Document& document) {
  auto clear        = request(document, "rgba8");
  TRaster32P raster = current(document, "rgba8")->raster();
  raster->fill(TPixel32(10, 20, 30, 255));
  const QJsonArray triangle{QJsonObject{{"x", 0}, {"y", 0}},
                            QJsonObject{{"x", 8}, {"y", 0}},
                            QJsonObject{{"x", 0}, {"y", 8}}};
  clear.insert("mask", QJsonObject{{"kind", "polygon"}, {"points", triangle}});
  clear.insert("channels", "all");
  const auto result =
      executeDrawing(context, "raster.area.clear", clear).toObject();
  require(result.value("changed_pixels").toDouble() == 28,
          "the triangle selects the pixels whose centres are inside it");
  raster = current(document, "rgba8")->raster();
  require(raster->pixels(6)[0].m == 0,
          "a centre inside the diagonal is cleared");
  require(raster->pixels(6)[1].m == 255,
          "a centre on the diagonal stays outside");
  require(raster->pixels(7)[0].m == 255,
          "the top row has no centre inside the triangle");
}

// The Toonz raster area rule: paint on pixels that are not pure ink, ink on
// inked pixels; style masks select by ink or paint.
void toonzAreaFillAndChannelClear(Context& context, Document& document) {
  const TToonzImageP image = drawing(context, document, "toonzRaster", 4, 4);
  TPalette* palette = image->getPalette()
                          ? image->getPalette()
                          : document.level(levelOf(document, "toonzRaster"))
                                ->getSimpleLevel()
                                ->getPalette();
  while (palette->getStyleCount() < 4)
    palette->getPage(0)->addStyle(TPixel32::Red);
  TRasterCM32P raster  = image->getRaster();
  raster->pixels(0)[0] = TPixelCM32(1, 0, 0);
  raster->pixels(0)[1] = TPixelCM32(1, 0, 100);
  auto fill            = request(document, "toonzRaster");
  fill.insert(
      "mode",
      QJsonObject{{"kind", "area"},
                  {"mask", QJsonObject{{"kind", "rect"},
                                       {"rect", QJsonObject{{"x", 0},
                                                            {"y", 0},
                                                            {"width", 4},
                                                            {"height", 1}}}}}});
  fill.insert("rgba8", QJsonValue());
  fill.insert("toonz_raster",
              QJsonObject{{"style_id", 2},
                          {"target", "lines_and_areas"},
                          {"empty_only", false},
                          {"fill_depth", QJsonObject{{"min", 0}, {"max", 0}}},
                          {"prevailing", true},
                          {"region_defined_by_paint", true}});
  executeDrawing(context, "raster.fill", fill);
  raster = current(document, "toonzRaster")->raster();
  require(raster->pixels(0)[0].getInk() == 2 &&
              raster->pixels(0)[0].getPaint() == 0,
          "a pure ink pixel takes the ink only");
  require(raster->pixels(0)[1].getInk() == 2 &&
              raster->pixels(0)[1].getPaint() == 2,
          "an antialiased pixel takes ink and paint");
  require(raster->pixels(0)[3].getPaint() == 2 &&
              raster->pixels(0)[3].isPurePaint(),
          "an empty pixel takes the paint");
  auto clear = request(document, "toonzRaster");
  clear.insert("mask", QJsonObject{{"kind", "styles"},
                                   {"channel", "ink"},
                                   {"style_ids", QJsonArray{2}},
                                   {"within", QJsonValue()}});
  clear.insert("channels", "ink_only");
  executeDrawing(context, "raster.area.clear", clear);
  raster = current(document, "toonzRaster")->raster();
  require(raster->pixels(0)[1] == TPixelCM32(0, 2, 255),
          "ink_only keeps the paint and removes the ink");
  require(raster->pixels(0)[3] == TPixelCM32(0, 2, 255),
          "a pixel without ink is not selected by an ink mask");
}

// Triangle resampling of Toonz raster interpolates the tone and keeps the
// ink and paint ids of the nearest pixel, so no id outside the selection
// appears.
void toonzTriangleKeepsNearestIds(Context& context, Document& document) {
  auto copy           = request(document, "toonzRaster");
  TRasterCM32P raster = current(document, "toonzRaster")->raster();
  raster->fill(TPixelCM32());
  raster->pixels(0)[0] = TPixelCM32(1, 2, 0);
  const QJsonObject end{{"level_id", copy.value("level_id")},
                        {"drawing_id", drawingId()}};
  QJsonObject source = end;
  source.insert(
      "mask",
      QJsonObject{
          {"kind", "rect"},
          {"rect",
           QJsonObject{{"x", 0}, {"y", 0}, {"width", 1}, {"height", 1}}}});
  copy.remove("level_id");
  copy.remove("drawing_id");
  copy.insert("source", source);
  copy.insert("target", end);
  copy.insert("transform", QJsonObject{{"a11", 2},
                                       {"a12", 0},
                                       {"a13", 0},
                                       {"a21", 0},
                                       {"a22", 2},
                                       {"a23", 0}});
  copy.insert("resampling", "triangle");
  copy.insert("compose", "replace");
  copy.insert("source_after", "keep");
  copy.insert("palette_mapping", QJsonObject{{"mode", "identity"}});
  copy.insert("dry_run", false);
  const auto result =
      executeDrawing(context, "raster.area.copy", copy).toObject();
  require(!result.value("exact").toBool(), "a scale is not exact");
  raster = current(document, "toonzRaster")->raster();
  for (int y = 0; y < 2; ++y)
    for (int x = 0; x < 2; ++x) {
      const TPixelCM32 pixel = raster->pixels(y)[x];
      require(pixel.getInk() == 1 && pixel.getPaint() == 2,
              "triangle keeps the nearest ink and paint");
    }
  const int tone = raster->pixels(0)[0].getTone();
  require(tone > 0 && tone < 255, "triangle interpolates the tone");
}

}  // namespace

void runAutomationRasterTests(Context& context) {
  auto& document = context.addDocument(std::make_unique<ToonzScene>());
  polygonMaskUsesCentresEvenOdd(context, document);
  polygonMaskScansTheRowThroughPixelCentres(context, document);
  toonzAreaFillAndChannelClear(context, document);
  toonzTriangleKeepsNearestIds(context, document);
  context.removeDocument(document.id);
  std::cout << "automation-raster-test: masks, fills and copies PASS"
            << std::endl;
}

}  // namespace GroundzeroAutomation
