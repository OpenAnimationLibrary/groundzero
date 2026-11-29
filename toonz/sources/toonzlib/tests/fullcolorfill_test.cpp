// SPDX-License-Identifier: BSD-3-Clause

// The full colour fill works on premultiplied pixels. It took the style's
// straight colour and wrote it into the transparent pixels it filled, so a
// translucent colour gave pixels whose colour was above their alpha (a PNG
// save stores such a pixel limited to its alpha, and the drawing reopens
// different and renders too bright). The point fill and the rectangle fill
// now premultiply the colour first. An opaque colour is the same either way.
//
// The flood of the point fill follows the run it painted on each row into the
// next row. The last run of a row was followed only if it ended after column
// 0, so a run that is the one pixel at the left border was painted but not
// followed, and what lies beyond it stayed transparent.

#include "toonz/fill.h"
#include "tpalette.h"
#include "tpixelutils.h"
#include "traster.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

std::string describe(const TPixel32& pixel) {
  return std::to_string(pixel.r) + "," + std::to_string(pixel.g) + "," +
         std::to_string(pixel.b) + "," + std::to_string(pixel.m);
}

void requirePixel(const TRaster32P& raster, int x, int y,
                  const TPixel32& expected, const std::string& what) {
  const TPixel32 actual = raster->pixels(y)[x];
  require(actual == expected, what + ": pixel (" + std::to_string(x) + ", " +
                                  std::to_string(y) + ") is " +
                                  describe(actual) + " and not " +
                                  describe(expected));
}

// A premultiplied pixel cannot hold a colour above its alpha.
void requireValid(const TRaster32P& raster, const std::string& what) {
  for (int y = 0; y < raster->getLy(); ++y)
    for (int x = 0; x < raster->getLx(); ++x) {
      const TPixel32 pixel = raster->pixels(y)[x];
      require(pixel.r <= pixel.m && pixel.g <= pixel.m && pixel.b <= pixel.m,
              what + ": pixel (" + std::to_string(x) + ", " +
                  std::to_string(y) + ") is " + describe(pixel) +
                  ", a colour above its alpha");
    }
}

// The styles of a palette that outlives the fill.
struct Fill {
  TPaletteP palette{new TPalette};
  FillParameters params;

  Fill(const TPixel32& straight, const TPoint& point) {
    params.m_styleId      = palette->addStyle(straight);
    params.m_palette      = palette.getPointer();
    params.m_minFillDepth = 0;
    params.m_maxFillDepth = 0;
    params.m_shiftFill    = false;
    params.m_p            = point;
  }
};

// 8 by 8 transparent, with an opaque column at x = 7.
TRaster32P transparentWithAColumn() {
  TRaster32P raster(8, 8);
  raster->fill(TPixel32(0, 0, 0, 0));
  for (int y = 0; y < 8; ++y) raster->pixels(y)[7] = TPixel32(200, 40, 40, 255);
  return raster;
}

void translucentPointFillIsPremultiplied() {
  const TPixel32 straight(200, 100, 0, 128);
  const TPixel32 premultiplied(100, 50, 0, 128);
  TRaster32P raster = transparentWithAColumn();
  Fill fill(straight, TPoint(0, 0));
  fullColorFill(raster, fill.params);
  for (int y = 0; y < 8; ++y) {
    for (int x = 0; x < 7; ++x)
      requirePixel(raster, x, y, premultiplied, "a translucent point fill");
    requirePixel(raster, 7, y, TPixel32(200, 40, 40, 255),
                 "a translucent point fill left the column");
  }
  requireValid(raster, "a translucent point fill");
}

// Clicking the filled area again with the same colour finds it filled.
void secondClickChangesNothing() {
  TRaster32P raster = transparentWithAColumn();
  Fill fill(TPixel32(200, 100, 0, 128), TPoint(0, 0));
  fullColorFill(raster, fill.params);
  const TRaster32P once = raster->clone();
  Fill again(TPixel32(200, 100, 0, 128), TPoint(3, 3));
  fullColorFill(raster, again.params);
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 8; ++x)
      requirePixel(raster, x, y, once->pixels(y)[x], "a second click");
}

void opaquePointFillIsUnchanged() {
  const TPixel32 opaque(10, 200, 30, 255);
  TRaster32P raster = transparentWithAColumn();
  Fill fill(opaque, TPoint(0, 0));
  fullColorFill(raster, fill.params);
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 7; ++x)
      requirePixel(raster, x, y, opaque, "an opaque point fill");
}

// A fill with a colour of alpha 0 erases: the pixels become transparent, not
// the straight colour with no alpha.
void erasingFillLeavesTransparentPixels() {
  TRaster32P raster(4, 4);
  raster->fill(TPixel32(50, 60, 70, 255));
  Fill fill(TPixel32(10, 20, 30, 0), TPoint(1, 1));
  fullColorFill(raster, fill.params);
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 4; ++x)
      requirePixel(raster, x, y, TPixel32(0, 0, 0, 0), "an erasing fill");
}

// A closed ring of opaque black pixels, 7 by 7, transparent inside and out.
TRaster32P ringOnTransparent() {
  TRaster32P raster(7, 7);
  raster->fill(TPixel32(0, 0, 0, 0));
  for (int i = 1; i <= 5; ++i) {
    raster->pixels(1)[i] = raster->pixels(5)[i] = TPixel32(0, 0, 0, 255);
    raster->pixels(i)[1] = raster->pixels(i)[5] = TPixel32(0, 0, 0, 255);
  }
  return raster;
}

// The rectangle fill puts the colour behind the pixels enclosed by lines.
void translucentRectangleFillIsPremultiplied() {
  const TPixel32 premultiplied(100, 50, 0, 128);
  TRaster32P raster = ringOnTransparent();
  Fill fill(TPixel32(200, 100, 0, 128), TPoint(0, 0));
  fill.params.m_maxFillDepth = 15;
  FullColorAreaFiller filler(raster);
  filler.rectFill(raster->getBounds(), fill.params, false);
  for (int y = 0; y < 7; ++y)
    for (int x = 0; x < 7; ++x) {
      const bool ring = x >= 1 && x <= 5 && y >= 1 && y <= 5 &&
                        (x == 1 || x == 5 || y == 1 || y == 5);
      const bool inside = x >= 2 && x <= 4 && y >= 2 && y <= 4;
      requirePixel(raster, x, y,
                   ring     ? TPixel32(0, 0, 0, 255)
                   : inside ? premultiplied
                            : TPixel32(0, 0, 0, 0),
                   "a translucent rectangle fill");
    }
  requireValid(raster, "a translucent rectangle fill");
}

// The flood from a border reads the copy it is given and puts the copy's pixels
// into the picture wherever it reaches: the colour painted behind the lines from
// outside is undone, what the lines enclose keeps it. The function has no other
// form: it always takes the copy.
void floodFromTheBorderGivesBackTheCopy() {
  const TPixel32 premultiplied(100, 50, 0, 128);
  TRaster32P copy   = ringOnTransparent();
  TRaster32P raster = copy->clone();
  for (int y = 0; y < 7; ++y)
    for (int x = 0; x < 7; ++x)
      if (raster->pixels(y)[x].m == 0) raster->pixels(y)[x] = premultiplied;
  Fill request(TPixel32(200, 100, 0, 128), TPoint(0, 0));
  request.params.m_maxFillDepth = 15;
  fill(raster, copy, request.params);
  for (int y = 0; y < 7; ++y)
    for (int x = 0; x < 7; ++x) {
      const bool ring = x >= 1 && x <= 5 && y >= 1 && y <= 5 &&
                        (x == 1 || x == 5 || y == 1 || y == 5);
      const bool inside = x >= 2 && x <= 4 && y >= 2 && y <= 4;
      requirePixel(raster, x, y,
                   ring     ? TPixel32(0, 0, 0, 255)
                   : inside ? premultiplied
                            : TPixel32(0, 0, 0, 0),
                   "a flood from the border");
    }
}

// '.' is transparent, '#' is an opaque pixel the flood does not enter. The
// first row is row 0.
TRaster32P fromRows(const std::vector<std::string>& rows) {
  TRaster32P raster(static_cast<int>(rows[0].size()),
                    static_cast<int>(rows.size()));
  for (int y = 0; y < raster->getLy(); ++y)
    for (int x = 0; x < raster->getLx(); ++x)
      raster->pixels(y)[x] = rows[y][x] == '#' ? TPixel32(200, 40, 40, 255)
                                               : TPixel32(0, 0, 0, 0);
  return raster;
}

// Every transparent pixel connected to the click gets the colour and the
// opaque pixels stay as they are.
void requireFloodReachesEveryTransparentPixel(
    const std::vector<std::string>& rows, const TPoint& click,
    const std::string& what) {
  const TPixel32 opaque(10, 200, 30, 255);
  TRaster32P raster = fromRows(rows);
  Fill fill(opaque, click);
  fullColorFill(raster, fill.params);
  for (int y = 0; y < raster->getLy(); ++y)
    for (int x = 0; x < raster->getLx(); ++x)
      requirePixel(raster, x, y,
                   rows[y][x] == '#' ? TPixel32(200, 40, 40, 255) : opaque,
                   what);
}

// The only way from row 0 to row 2 is the one pixel at column 0 of row 1.
void floodFollowsAOnePixelRunAtTheLeftBorderDownward() {
  requireFloodReachesEveryTransparentPixel({"....",
                                            ".###",
                                            "...."},
                                           TPoint(0, 0), "a flood downward");
}

void floodFollowsAOnePixelRunAtTheLeftBorderUpward() {
  requireFloodReachesEveryTransparentPixel({"....",
                                            ".###",
                                            "...."},
                                           TPoint(0, 2), "a flood upward");
}

// The same picture with the gap one column in was already followed.
void floodFollowsAOnePixelRunAwayFromTheBorder() {
  requireFloodReachesEveryTransparentPixel({"....",
                                            "#.##",
                                            "...."},
                                           TPoint(0, 0),
                                           "a flood through column 1");
}

}  // namespace

int main() {
  int failures = 0;
  const struct {
    const char* name;
    void (*run)();
  } cases[] = {
      {"translucent point fill", translucentPointFillIsPremultiplied},
      {"second click", secondClickChangesNothing},
      {"opaque point fill", opaquePointFillIsUnchanged},
      {"erasing fill", erasingFillLeavesTransparentPixels},
      {"translucent rectangle fill", translucentRectangleFillIsPremultiplied},
      {"flood from the border", floodFromTheBorderGivesBackTheCopy},
      {"run at the left border, downward",
       floodFollowsAOnePixelRunAtTheLeftBorderDownward},
      {"run at the left border, upward",
       floodFollowsAOnePixelRunAtTheLeftBorderUpward},
      {"run away from the border", floodFollowsAOnePixelRunAwayFromTheBorder},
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
  std::cout << (failures ? "fullcolorfill: FAILED" : "fullcolorfill: PASS")
            << std::endl;
  return failures ? 1 : 0;
}
