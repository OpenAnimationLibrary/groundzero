// SPDX-License-Identifier: BSD-3-Clause

// The flood fill of a Toonz raster level paints a run of pixels on each row
// and pushes it as a seed for the rows above and below. The last run of a row
// was pushed only if it ended after column 0, so a run that is the one pixel
// at the left border was painted but never followed: the flood stopped at it
// and what lies beyond stayed unpainted.

#include "toonz/fill.h"
#include "toonz/inksegmentedit.h"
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

bool selected(const std::vector<InkSegmentRun>& runs, int x, int y) {
  for (auto run : runs)
    if (run.y == y && x >= run.x0 && x <= run.x1) return true;
  return false;
}

void segmentCrossingsAndReversedSweep() {
  TRasterCM32P raster(11, 11);
  raster->fill(TPixelCM32(0, 2, 255));
  for (int i = 1; i < 10; ++i) {
    raster->pixels(5)[i] = TPixelCM32(3, 2, 0);
    raster->pixels(i)[5] = TPixelCM32(3, 2, 0);
  }
  require(selectInkSegments(raster, {{5, 5}}).empty(), "ambiguous crossing");
  const auto left = selectInkSegments(raster, {{2, 5}, {3, 5}, {2, 5}});
  require(
      left.size() == 1 && left[0].x0 == 1 && left[0].x1 == 4 && left[0].y == 5,
      "one arm should stop before the junction");
  const auto forward = selectInkSegments(raster, {{2, 5}, {5, 8}});
  const auto reverse = selectInkSegments(raster, {{5, 8}, {2, 5}});
  for (int y = 0; y < 11; ++y)
    for (int x = 0; x < 11; ++x) {
      const bool target =
          (y == 5 && x >= 1 && x < 5) || (x == 5 && y > 5 && y <= 9);
      require(selected(forward, x, y) == target &&
                  selected(reverse, x, y) == target,
              "reversed selection or neighboring arm changed");
      const bool ink =
          (x == 5 && y >= 1 && y <= 9) || (y == 5 && x >= 1 && x <= 9);
      require(raster->pixels(y)[x] ==
                  (ink ? TPixelCM32(3, 2, 0) : TPixelCM32(0, 2, 255)),
              "a preview must not write ink, paint, tone or temporary dams");
    }
}

void segmentSelectiveEdgesAndCroppedRows() {
  TRasterCM32P raster(14, 8);
  raster->fill(TPixelCM32(0, 2, 255));
  for (int x = 1; x <= 12; ++x)
    raster->pixels(4)[x] = TPixelCM32(x < 8 ? 3 : 4, 2, 0);
  raster->pixels(5)[5] = TPixelCM32(3, 2, 206);
  TRect box(3, 2, 10, 6);
  const auto crop = raster->extractT(box);
  require(selectInkSegments(crop, {{2, 2}}, 4).empty(),
          "Selective accepted another ink");
  const auto runs = selectInkSegments(crop, {{2, 3}}, 3);
  require(runs.size() == 2 && runs[0].y == 2 && runs[0].x0 == 0 &&
              runs[0].x1 == 4 && selected(runs, 2, 3),
          "subraster wrap, style boundary or antialiased edge");
  require(!selected(runs, 5, 2), "selection leaked across ink styles");
  require(selectInkSegments(crop, {{-1, 2}}, 3, 2).empty(),
          "tap outside savebox snapped to an inside edge");
}

void segmentTapAndDiagonal() {
  TRasterCM32P raster(13, 13);
  raster->fill(TPixelCM32());
  for (int i = 1; i <= 5; ++i) raster->pixels(i)[i] = TPixelCM32(4, 0, 0);
  raster->pixels(5)[9] = TPixelCM32(4, 0, 0);
  require(selectInkSegments(raster, {{7, 5}}, -1, 2).empty(),
          "a tie between disjoint targets must wait for a drag");
  const auto runs = selectInkSegments(raster, {{6, 5}}, 4, 2);
  require(runs.size() == 5 && selected(runs, 1, 1) && selected(runs, 5, 5) &&
              !selected(runs, 9, 5),
          "tap missed a one-pixel diagonal");
  for (int i = 1; i < 12; ++i)
    for (int j = 5; j <= 7; ++j) {
      raster->pixels(i)[j] = TPixelCM32(4, 0, 0);
      raster->pixels(j)[i] = TPixelCM32(4, 0, 0);
    }
  require(selectInkSegments(raster, {{6, 6}}).empty(),
          "an ambiguous thick crossing must not flood all its arms");
}

void segmentFollowsSaveboxEdges() {
  TRasterCM32P raster(24, 24);
  raster->fill(TPixelCM32(3, 2, 0));
  for (TRect box : {TRect(2, 4, 21, 6), TRect(4, 2, 6, 21)}) {
    const auto crop = raster->extractT(box);
    const TPoint seed((crop->getLx() - 1) / 2, (crop->getLy() - 1) / 2);
    const auto runs = selectInkSegments(crop, {seed});
    require(static_cast<int>(runs.size()) == crop->getLy(),
            "the contour walk stopped on the savebox border");
    for (int y = 0; y < crop->getLy(); ++y)
      require(
          runs[y].y == y && runs[y].x0 == 0 && runs[y].x1 == crop->getLx() - 1,
          "a tight savebox lost part of a thick arm");
  }
}

void segmentThinTipIntoThickArm() {
  TRasterCM32P raster(14, 14);
  raster->fill(TPixelCM32());
  const TPixelCM32 ink(3, 2, 0);
  for (int x = 1; x <= 4; ++x) raster->pixels(6)[x] = ink;
  for (int x = 5; x <= 12; ++x)
    for (int y = 5; y <= 7; ++y) raster->pixels(y)[x] = ink;
  const auto taper = selectInkSegments(raster, {{2, 6}});
  for (int y = 5; y <= 7; ++y)
    for (int x = y == 6 ? 1 : 5; x <= 12; ++x)
      require(selected(taper, x, y), "straight taper cut short");

  for (int x = 8; x <= 10; ++x)
    for (int y = 1; y <= 12; ++y) raster->pixels(y)[x] = ink;
  const auto arm = selectInkSegments(raster, {{2, 6}});
  require(selected(arm, 2, 6) && selected(arm, 6, 6),
          "a thin seed failed to enter the widening arm");
  for (int y = 1; y <= 12; ++y)
    for (int x = 8; x <= 12; ++x)
      require(!selected(arm, x, y), "thin seed flooded a thick junction");
}

void reversibleSegments() {
  using namespace InkSegmentEdit;
  TRasterCM32P raster(10, 4);
  raster->fill(TPixelCM32());
  for (int x = 1; x <= 8; ++x) raster->pixels(2)[x] = TPixelCM32(7, 3, x * 11);
  TToonzImageP image(raster, raster->getBounds());

  // Repeated non-adjacent exposures can select intersecting parts of one line.
  Runs runs{{2, 5, 6}, {2, 2, 4}, {2, 3, 5}, {2, 2, 2}};
  unite(runs);
  require(runs.size() == 1 && runs[0].x0 == 2 && runs[0].x1 == 6,
          "repeated drawing edited twice");
  auto hidden = replace(raster, {}, runs, Action::Hidden);
  image->setInkMask(hidden);
  require(image->inkMask().size() == 5 && raster->pixels(2)[4].isPurePaint() &&
              raster->pixels(2)[4].getPaint() == 3 &&
              affected(runs, hidden, Action::Hidden).empty(),
          "Hidden must keep paint and skip repeated hits");
  auto visible = affected({{2, 1, 8}}, hidden, Action::Delete);
  require(visible.size() == 2 && visible[0].x1 == 1 && visible[1].x0 == 7,
          "Delete targeted masked ink");
  auto mixed = replace(raster, hidden, {{2, 4, 7}}, Action::Invisible);
  image->setInkMask(mixed);
  require(
      mixed.size() == 6 && !mixed[1].invisible && mixed[2].invisible &&
          image->inkRaster(true)->pixels(2)[3].isPurePaint() &&
          image->inkRaster(true)->pixels(2)[4].getTone() == 44,
      "replacing a portion of a mask lost coverage or changed its neighbor");
  raster->pixels(2)[4].setPaint(12);
  auto unhide = affected({{2, 1, 8}}, mixed, Action::Unhide);
  require(unhide.size() == 1 && unhide[0].x0 == 2 && unhide[0].x1 == 7,
          "Unhide preview must include both modes and exclude visible ink");
  image->setInkMask(replace(raster, mixed, unhide, Action::Unhide));
  require(!image->hasInkMask() && raster->pixels(2)[4].getPaint() == 12 &&
              raster->pixels(2)[4].getTone() == 44 &&
              raster->pixels(2)[4].getInk() == 7,
          "Unhide lost the later paint or original ink");
  image->setInkMask(mixed);
  require(image->inkMask() == mixed, "restoring mixed mask failed");
  raster->pixels(2)[3] = TPixelCM32(8, 3, 0);
  image->setInkMask({});
  require(
      raster->pixels(2)[3].getInk() == 8 && raster->pixels(2)[3].getTone() == 0,
      "Unhide revived overwritten ink");
}

}  // namespace

int main() {
  int failures = 0;
  const struct {
    const char* name;
    void (*run)();
  } cases[] = {
      {"reversible segment edits", reversibleSegments},
      {"segment crossing and reversed sweep", segmentCrossingsAndReversedSweep},
      {"segment styles, antialiasing and savebox",
       segmentSelectiveEdgesAndCroppedRows},
      {"segment taps and diagonals", segmentTapAndDiagonal},
      {"segment savebox borders", segmentFollowsSaveboxEdges},
      {"segment taper into a thick crossing", segmentThinTipIntoThickArm},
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
