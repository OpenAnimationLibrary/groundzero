// SPDX-License-Identifier: BSD-3-Clause

// Lock Alpha of the Toonz raster brush follows one rule along the whole
// stroke: a pixel the brush covers that is not empty takes the brush's ink id
// and keeps its tone and paint, and every other pixel is left as it is, ink id
// included. The stroke is drawn in pieces, each piece placed over the drawing
// with its own buffer, which holds ink 0 at tone 255 where the brush is not. A
// pixel holding paint but no ink took that ink id, so each piece undid the ink
// id the pieces before it had set, and only the last dab kept it.

#include "toonz/rasterstrokegenerator.h"
#include "trastercm.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {

const int kWidth      = 64;
const int kHeight     = 24;
const int kStrokeRow  = 12;
const int kBrushStyle = 7;

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

std::string describe(const TPixelCM32& pixel) {
  return "ink " + std::to_string(pixel.getInk()) + ", paint " +
         std::to_string(pixel.getPaint()) + ", tone " +
         std::to_string(pixel.getTone());
}

void requirePixel(const TRasterCM32P& raster, int x, int y,
                  const TPixelCM32& expected, const std::string& what) {
  const TPixelCM32 actual = raster->pixels(y)[x];
  require(actual == expected, what + ": pixel (" + std::to_string(x) + ", " +
                                  std::to_string(y) + ") is " +
                                  describe(actual) + " and not " +
                                  describe(expected));
}

// Paint of style 2 with ink id 5 under it (tone 255: the ink is not there), a
// line of ink style 3 at tone 100 along the stroke's row, and an empty row
// that the brush's buffer lies over.
TRasterCM32P paintWithALine() {
  TRasterCM32P raster(kWidth, kHeight);
  raster->fill(TPixelCM32(5, 2, 255));
  for (int x = 0; x < kWidth; ++x) {
    raster->pixels(kStrokeRow)[x] = TPixelCM32(3, 2, 100);
    raster->pixels(7)[x]          = TPixelCM32();
  }
  return raster;
}

// The gesture the tool replays: the first point, then a piece for every
// point added.
void strokeAlongTheRow(const TRasterCM32P& raster, bool lockAlpha) {
  const double thickness = 6;
  RasterStrokeGenerator stroke(raster, BRUSH, NONE, kBrushStyle,
                               TThickPoint(8, kStrokeRow, thickness), false, 0,
                               lockAlpha, true);
  stroke.generateLastPieceOfStroke(false);
  for (int x = 12; x <= 56; x += 4) {
    stroke.add(TThickPoint(x, kStrokeRow, thickness));
    stroke.generateLastPieceOfStroke(false);
  }
}

// The brush covers the rows around the stroke's, so the same stroke without
// Lock Alpha paints them.
void strokeWithoutLockAlphaPaints() {
  TRasterCM32P raster = paintWithALine();
  strokeAlongTheRow(raster, false);
  for (int y : {kStrokeRow - 1, kStrokeRow, kStrokeRow + 1})
    requirePixel(raster, 30, y, TPixelCM32(kBrushStyle, 2, 0),
                 "a stroke without Lock Alpha");
}

// The line is recoloured along the whole stroke, at its tone and paint, and
// not beyond it.
void inkIsRecolouredAlongTheStroke() {
  TRasterCM32P raster = paintWithALine();
  strokeAlongTheRow(raster, true);
  for (int x = 9; x <= 50; ++x)
    requirePixel(raster, x, kStrokeRow, TPixelCM32(kBrushStyle, 2, 100),
                 "Lock Alpha over the line");
  for (int x : {0, 1, 2, 61, 62, 63})
    requirePixel(raster, x, kStrokeRow, TPixelCM32(3, 2, 100),
                 "Lock Alpha beyond the stroke");
}

// Paint without ink under the brush takes the brush's ink id from every dab
// of the stroke, not only from the last one, and keeps its tone and paint.
void paintUnderTheBrushTakesTheInkIdAlongTheStroke() {
  TRasterCM32P raster = paintWithALine();
  strokeAlongTheRow(raster, true);
  for (int y : {kStrokeRow - 1, kStrokeRow + 1})
    for (int x = 9; x <= 50; ++x)
      requirePixel(raster, x, y, TPixelCM32(kBrushStyle, 2, 255),
                   "Lock Alpha over paint without ink");
}

// Pixels the brush does not cover keep their ink id, though the buffer of
// every piece lies over them: paint with an ink id, and empty pixels.
void pixelsBesideTheBrushAreLeftWhole() {
  const TRasterCM32P before = paintWithALine();
  TRasterCM32P raster       = paintWithALine();
  strokeAlongTheRow(raster, true);
  for (int y : {7, 17}) {
    for (int x = 0; x < kWidth; ++x)
      requirePixel(raster, x, y, before->pixels(y)[x],
                   "Lock Alpha beside the brush");
  }
  for (int y : {0, 1, 2, 21, 22, 23})
    for (int x = 0; x < kWidth; ++x)
      requirePixel(raster, x, y, before->pixels(y)[x],
                   "Lock Alpha away from the stroke");
}

}  // namespace

int main() {
  int failures = 0;
  const struct {
    const char* name;
    void (*run)();
  } cases[] = {
      {"stroke without lock alpha", strokeWithoutLockAlphaPaints},
      {"ink along the stroke", inkIsRecolouredAlongTheStroke},
      {"paint along the stroke", paintUnderTheBrushTakesTheInkIdAlongTheStroke},
      {"pixels beside the brush", pixelsBesideTheBrushAreLeftWhole},
  };
  for (const auto& test : cases) {
    try {
      test.run();
      std::cout << "  " << test.name << ": PASS" << std::endl;
    } catch (const std::exception& error) {
      std::cerr << "FAIL " << test.name << ": " << error.what() << std::endl;
      ++failures;
    }
  }
  std::cout << (failures ? "rasterstrokelockalpha: FAILED"
                         : "rasterstrokelockalpha: PASS")
            << std::endl;
  return failures ? 1 : 0;
}
