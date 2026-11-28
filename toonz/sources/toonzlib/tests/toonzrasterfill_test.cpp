// SPDX-License-Identifier: BSD-3-Clause

// The flood fill of a Toonz raster level paints a run of pixels on each row
// and pushes it as a seed for the rows above and below. The last run of a row
// was pushed only if it ended after column 0, so a run that is the one pixel
// at the left border was painted but never followed: the flood stopped at it
// and what lies beyond stayed unpainted.

#include "toonz/fill.h"
#include "tpixelcm.h"
#include "trastercm.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr int kFillPaint  = 1;
constexpr int kOtherPaint = 2;

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

// '.' is empty paper, '#' is paper already painted with another style, which
// the fill does not enter. The first row is row 0.
TRasterCM32P fromRows(const std::vector<std::string>& rows) {
  TRasterCM32P raster(static_cast<int>(rows[0].size()),
                      static_cast<int>(rows.size()));
  for (int y = 0; y < raster->getLy(); ++y)
    for (int x = 0; x < raster->getLx(); ++x)
      raster->pixels(y)[x] =
          TPixelCM32(0, rows[y][x] == '#' ? kOtherPaint : 0,
                     TPixelCM32::getMaxTone());
  return raster;
}

// Every empty pixel connected to the click gets the new paint and nothing
// else changes.
void requireFloodReachesEveryEmptyPixel(const std::vector<std::string>& rows,
                                        const TPoint& click,
                                        const std::string& what) {
  TRasterCM32P raster = fromRows(rows);
  FillParameters params;
  params.m_styleId = kFillPaint;
  params.m_p       = click;
  require(fill(raster, params), what + ": the fill reported no change");
  for (int y = 0; y < raster->getLy(); ++y)
    for (int x = 0; x < raster->getLx(); ++x) {
      const TPixelCM32 pixel = raster->pixels(y)[x];
      const int expected     = rows[y][x] == '#' ? kOtherPaint : kFillPaint;
      require(pixel.getPaint() == expected && pixel.getInk() == 0 &&
                  pixel.getTone() == TPixelCM32::getMaxTone(),
              what + ": pixel (" + std::to_string(x) + ", " +
                  std::to_string(y) + ") has paint " +
                  std::to_string(pixel.getPaint()) + " and not " +
                  std::to_string(expected));
    }
}

// The only way from row 0 to row 2 is the one pixel at column 0 of row 1.
void floodFollowsAOnePixelRunAtTheLeftBorderDownward() {
  requireFloodReachesEveryEmptyPixel({"....",
                                      ".###",
                                      "...."},
                                     TPoint(0, 0), "a flood downward");
}

void floodFollowsAOnePixelRunAtTheLeftBorderUpward() {
  requireFloodReachesEveryEmptyPixel({"....",
                                      ".###",
                                      "...."},
                                     TPoint(0, 2), "a flood upward");
}

// The same picture with the gap one column in was already followed.
void floodFollowsAOnePixelRunAwayFromTheBorder() {
  requireFloodReachesEveryEmptyPixel({"....",
                                      "#.##",
                                      "...."},
                                     TPoint(0, 0), "a flood through column 1");
}

}  // namespace

int main() {
  int failures = 0;
  const struct {
    const char* name;
    void (*run)();
  } cases[] = {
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
  std::cout << (failures ? "toonzrasterfill: FAILED" : "toonzrasterfill: PASS")
            << std::endl;
  return failures ? 1 : 0;
}
