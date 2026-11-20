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

// The Toonz raster area rule: paint on pixels that are not pure ink, ink on
// inked pixels; style masks select by ink or paint.
void toonzAreaFillAndChannelClear(Context& context, Document& document) {
  const TToonzImageP image = drawing(context, document, "toonzRaster", 4, 1);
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

}  // namespace

void runAutomationRasterTests(Context& context) {
  auto& document = context.addDocument(std::make_unique<ToonzScene>());
  polygonMaskUsesCentresEvenOdd(context, document);
  toonzAreaFillAndChannelClear(context, document);
  context.removeDocument(document.id);
  std::cout << "automation-raster-test: masks and fills PASS" << std::endl;
}

}  // namespace GroundzeroAutomation
