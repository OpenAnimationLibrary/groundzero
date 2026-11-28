// Native behaviour of TVectorImage that the editor tools and the automation
// worker depend on: moving strokes between groups, filling regions with a
// lasso, joining strokes and splitting a stroke.

#include "tpalette.h"
#include "tregion.h"
#include "tstroke.h"
#include "tvectorimage.h"

#include <QSet>

#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

TVectorImageP strokes(int count) {
  TVectorImageP image = new TVectorImage();
  for (int index = 0; index < count; ++index) {
    const double x = index * 10;
    auto* stroke   = new TStroke(
        std::vector<TThickPoint>{{x, 0, 1}, {x + 2, 3, 1}, {x + 4, 0, 1}});
    stroke->setStyle(1);
    image->addStroke(stroke);
  }
  return image;
}

std::vector<int> ids(const TVectorImageP& image) {
  std::vector<int> result;
  for (UINT index = 0; index < image->getStrokeCount(); ++index)
    result.push_back(image->getStroke(index)->getId());
  return result;
}

std::vector<int> depths(const TVectorImageP& image) {
  std::vector<int> result;
  for (UINT index = 0; index < image->getStrokeCount(); ++index)
    result.push_back(image->getGroupDepth(index));
  return result;
}

// A group of five strokes holds a subgroup of its last two. Moving the
// subgroup between the group's own strokes would cut the group in two, which
// canMoveStrokes refuses. The move used to be applied all the same and
// regroupGhosts then never returned (BUGS.md M35); it now changes nothing.
void refusedMoveChangesNothing() {
  TVectorImageP image = strokes(5);
  image->group(3, 2);
  image->group(0, 5);
  require(!image->canMoveStrokes(3, 2, 2),
          "the move into the middle of the group must be refused");
  const auto order  = ids(image);
  const auto levels = depths(image);
  image->moveStrokes(3, 2, 2);
  require(ids(image) == order, "a refused move changed the stroke order");
  require(depths(image) == levels, "a refused move changed the groups");
}

// canMoveStrokes and moveStrokes read the strokes they are told to move: a
// first stroke, a count or a place the drawing does not have read past its
// strokes, with or without groups (W8-45). They are refused, and a move that
// names them changes nothing.
void moveRangesAreChecked() {
  for (bool grouped : {false, true}) {
    TVectorImageP image = strokes(5);
    if (grouped) image->group(3, 2);
    const auto order = ids(image);
    struct Move {
      int first, count, before;
    };
    const Move refused[] = {{-1, 1, 2}, {5, 1, 0}, {7, 1, 0},  {3, 3, 0},
                            {0, 6, 0},  {0, 0, 2}, {0, -1, 2}, {0, 1, 6},
                            {0, 1, -1}, {1, 3, 2}, {1, 3, 3}};
    for (const Move& move : refused) {
      require(!image->canMoveStrokes(move.first, move.count, move.before),
              "a move outside the drawing was allowed");
      image->moveStrokes(move.first, move.count, move.before);
      require(ids(image) == order, "a refused move changed the stroke order");
    }
    require(image->canMoveStrokes(0, 1, 3) && image->canMoveStrokes(0, 1, 5) &&
                image->canMoveStrokes(0, 5, 0) &&
                image->canMoveStrokes(2, 1, 0),
            "a move inside the drawing was refused");
    require(image->canMoveStrokes(2, 1, 2) && image->canMoveStrokes(2, 1, 3),
            "a move that leaves the order as it is was refused");
  }
}

// Moving strokes before themselves, or before the stroke that follows them,
// leaves the order as it is. canMoveStrokes allows it, and in a debug build
// Imp::moveStrokes used to assert that the strokes move (W8-56); it now
// changes nothing, with or without groups.
void identityMoveChangesNothing() {
  for (bool grouped : {false, true}) {
    TVectorImageP image = strokes(5);
    if (grouped) {
      image->group(3, 2);
      image->group(0, 5);
    }
    const auto order  = ids(image);
    const auto levels = depths(image);
    struct Move {
      int first, count, before;
    };
    const Move identities[] = {{2, 1, 2}, {2, 1, 3}, {0, 5, 0},
                               {0, 5, 5}, {3, 2, 3}, {3, 2, 5}};
    for (const Move& move : identities) {
      require(image->canMoveStrokes(move.first, move.count, move.before),
              "a move that leaves the order as it is was refused");
      image->moveStrokes(move.first, move.count, move.before);
      require(ids(image) == order, "an identity move changed the stroke order");
      require(depths(image) == levels, "an identity move changed the groups");
    }
  }
}

// The same subgroup moves to the front of its group, which keeps it whole.
void allowedMoveStillMoves() {
  TVectorImageP image = strokes(5);
  image->group(3, 2);
  image->group(0, 5);
  require(image->canMoveStrokes(3, 2, 0),
          "the move to the front of the group must be allowed");
  const auto order = ids(image);
  image->moveStrokes(3, 2, 0);
  const std::vector<int> expected{order[3], order[4], order[0], order[1],
                                  order[2]};
  require(ids(image) == expected, "an allowed move did not move the strokes");
  require((depths(image) == std::vector<int>{2, 2, 1, 1, 1}),
          "an allowed move changed the groups");
}

// A closed square of side `size` at (x, y), the shape of the editor's
// rectangle and polygon fills.
TStroke* square(double x, double y, double size) {
  const double half = size / 2;
  auto* result      = new TStroke(std::vector<TThickPoint>{{x, y, 1},
                                                      {x + half, y, 1},
                                                      {x + size, y, 1},
                                                      {x + size, y + half, 1},
                                                      {x + size, y + size, 1},
                                                      {x + half, y + size, 1},
                                                      {x, y + size, 1},
                                                      {x, y + half, 1},
                                                      {x, y, 1}});
  result->setSelfLoop(true);
  result->setStyle(1);
  return result;
}

// A closed square of side `size` at (x, y) that starts in the middle of its
// bottom side, so the middle of its only edge is the middle of its top side.
TStroke* squareFromSideMiddle(double x, double y, double size) {
  const double half = size / 2;
  auto* result      = new TStroke(std::vector<TThickPoint>{{x + half, y, 1},
                                                      {x + size * 0.75, y, 1},
                                                      {x + size, y, 1},
                                                      {x + size, y + half, 1},
                                                      {x + size, y + size, 1},
                                                      {x + half, y + size, 1},
                                                      {x, y + size, 1},
                                                      {x, y + half, 1},
                                                      {x, y, 1},
                                                      {x + size * 0.25, y, 1},
                                                      {x + half, y, 1}});
  result->setSelfLoop(true);
  result->setStyle(1);
  return result;
}

// A closed polygon through `corners`, the lasso of the polygon fill.
TStroke* polygon(const std::vector<TPointD>& corners) {
  std::vector<TThickPoint> points;
  for (size_t index = 0; index < corners.size(); ++index) {
    const TPointD& a = corners[index];
    const TPointD& b = corners[(index + 1) % corners.size()];
    points.emplace_back(a.x, a.y, 1);
    points.emplace_back((a.x + b.x) / 2, (a.y + b.y) / 2, 1);
  }
  points.emplace_back(corners[0].x, corners[0].y, 1);
  auto* result = new TStroke(points);
  result->setSelfLoop(true);
  result->setStyle(1);
  return result;
}

// A diamond around (50, 50): it holds the points whose distances to the centre
// add up to at most `reach`.
TStroke* diamond(double reach) {
  return polygon({{50, 50 - reach},
                  {50 + reach, 50},
                  {50, 50 + reach},
                  {50 - reach, 50}});
}

void collectStyles(const TRegion* region, std::vector<int>& styles) {
  styles.push_back(region->getStyle());
  for (UINT index = 0; index < region->getSubregionCount(); ++index)
    collectStyles(region->getSubregion(index), styles);
}

// The style of every region, each followed by those nested in it.
std::vector<int> regionStyles(const TVectorImageP& image) {
  std::vector<int> styles;
  for (UINT index = 0; index < image->getRegionCount(); ++index)
    collectStyles(image->getRegion(index), styles);
  return styles;
}

// A ring (outer and middle square) whose hole holds an island (inner square):
// the region tree is outer > middle > inner.
TVectorImageP ringWithIsland() {
  TVectorImageP image = new TVectorImage();
  image->addStroke(square(0, 0, 100));
  image->addStroke(square(20, 20, 60));
  image->addStroke(square(40, 40, 20));
  image->findRegions();
  require(image->getRegionCount() == 1 &&
              image->getRegion(0)->getSubregionCount() == 1 &&
              image->getRegion(0)->getSubregion(0)->getSubregionCount() == 1,
          "the ring must make three nested regions");
  return image;
}

// The freehand and polygon area fill walked the top-level regions only, so a
// lasso around a ring left the hole and the island in it unpainted, where the
// rectangle fill over the same area painted all three (BUGS.md M38).
void lassoFillsNestedRegions() {
  TVectorImageP image = ringWithIsland();
  TVectorImageP rectangle = ringWithIsland();
  std::unique_ptr<TStroke> lasso(square(-10, -10, 120));
  require(image->selectFill(TRectD(), lasso.get(), 7, false, true, false),
          "a lasso around the drawing hit nothing");
  require(regionStyles(image) == (std::vector<int>{7, 7, 7}),
          "a lasso around a ring did not paint its hole and the island");
  require(rectangle->selectFill(TRectD(-10, -10, 110, 110), nullptr, 7, false,
                                true, false),
          "the rectangle around the drawing hit nothing");
  require(regionStyles(rectangle) == regionStyles(image),
          "the lasso and the rectangle over the same area paint differently");
}

// A lasso around the island alone reaches it though it is not a top-level
// region; the regions around it stay as they were.
void lassoReachesANestedRegionAlone() {
  TVectorImageP image = ringWithIsland();
  std::unique_ptr<TStroke> lasso(square(35, 35, 30));
  require(image->selectFill(TRectD(), lasso.get(), 7, false, true, false),
          "a lasso around the island hit nothing");
  require(regionStyles(image) == (std::vector<int>{0, 0, 7}),
          "a lasso around the island painted more or less than the island");
}

// "Only unpainted" is decided region by region, nested ones included.
void lassoKeepsPaintedNestedRegions() {
  TVectorImageP image = ringWithIsland();
  image->getRegion(0)->getSubregion(0)->setStyle(3);
  std::unique_ptr<TStroke> lasso(square(-10, -10, 120));
  require(image->selectFill(TRectD(), lasso.get(), 7, true, true, false),
          "a lasso around the drawing hit nothing");
  require(regionStyles(image) == (std::vector<int>{7, 3, 7}),
          "an unpainted-only lasso fill painted over a painted nested region");
}

// The rectangle fill decided "only unpainted" for the top-level regions and
// then painted every region nested in them: a painted hole was repainted, and
// an unpainted island under a painted ring was skipped (W8-43). It is decided
// region by region now, as the lasso fill does.
void rectangleFillDecidesOnlyUnpaintedPerRegion() {
  const TRectD around(-10, -10, 110, 110);
  TVectorImageP paintedHole = ringWithIsland();
  paintedHole->getRegion(0)->getSubregion(0)->setStyle(3);
  require(paintedHole->selectFill(around, nullptr, 7, true, true, false),
          "an unpainted-only rectangle fill hit nothing");
  require(regionStyles(paintedHole) == (std::vector<int>{7, 3, 7}),
          "an unpainted-only rectangle fill painted over a painted hole");
  TVectorImageP paintedRing = ringWithIsland();
  paintedRing->getRegion(0)->setStyle(3);
  require(paintedRing->selectFill(around, nullptr, 7, true, true, false),
          "an unpainted-only rectangle fill skipped what is nested in a ring");
  require(regionStyles(paintedRing) == (std::vector<int>{3, 7, 7}),
          "an unpainted-only rectangle fill missed the hole and the island");
  TVectorImageP lasso = ringWithIsland();
  lasso->getRegion(0)->setStyle(3);
  std::unique_ptr<TStroke> loop(square(-10, -10, 120));
  require(lasso->selectFill(TRectD(), loop.get(), 7, true, true, false),
          "an unpainted-only lasso fill hit nothing");
  require(regionStyles(lasso) == regionStyles(paintedRing),
          "the lasso and the rectangle paint a painted ring differently");
  TVectorImageP everything = ringWithIsland();
  everything->getRegion(0)->getSubregion(0)->setStyle(3);
  require(everything->selectFill(around, nullptr, 7, false, true, false),
          "a rectangle fill hit nothing");
  require(regionStyles(everything) == (std::vector<int>{7, 7, 7}),
          "a rectangle fill that paints painted regions left one unpainted");
}

// The one region of a drawing made of `stroke`.
TVectorImageP drawingOf(TStroke* stroke) {
  TVectorImageP image = new TVectorImage();
  image->addStroke(stroke);
  image->findRegions();
  require(image->getRegionCount() == 1, "the stroke must make one region");
  return image;
}

// Regions of two drawings, as a lasso and the drawing it is dropped on, are
// not one planar arrangement: the lasso can cut through a region and still
// hold the point that decided containment (BUGS.md M39). The square's first
// edge is the whole loop, its middle the middle of the top side, which a
// diamond of reach 80 holds although it cuts off all four corners.
void lassoThatCutsARegionDoesNotHoldIt() {
  TVectorImageP cut    = drawingOf(diamond(80));
  TVectorImageP around = drawingOf(diamond(120));
  TVectorImageP target = drawingOf(squareFromSideMiddle(0, 0, 100));
  const TRegion* region = target->getRegion(0);
  require(cut->getRegion(0)->contains(*region),
          "the one-point test must still hold the square: it is the test of "
          "regions of one drawing");
  require(!cut->getRegion(0)->contains(*region, true),
          "a diamond that cuts off the corners holds the square");
  require(around->getRegion(0)->contains(*region, true),
          "a diamond around the square does not hold it");
}

// The same lasso, through the fill: the cut region stays unpainted, the one
// the lasso holds is painted.
void lassoFillSkipsACutRegion() {
  TVectorImageP image = drawingOf(squareFromSideMiddle(0, 0, 100));
  std::unique_ptr<TStroke> cut(diamond(80));
  require(!image->selectFill(TRectD(), cut.get(), 7, false, true, false),
          "a lasso that cuts off the corners painted the square");
  require(regionStyles(image) == (std::vector<int>{0}),
          "a lasso that cuts off the corners changed a style");
  std::unique_ptr<TStroke> around(diamond(120));
  require(image->selectFill(TRectD(), around.get(), 7, false, true, false),
          "a lasso around the square hit nothing");
  require(regionStyles(image) == (std::vector<int>{7}),
          "a lasso around the square did not paint it");
}

// Regions of one drawing never cross, so asking for the crossing test does
// not change what a ring holds: the hole and the island are inside it, the
// island is not around the ring.
void crossingTestKeepsNestedRegions() {
  TVectorImageP image = ringWithIsland();
  const TRegion* ring = image->getRegion(0);
  const TRegion* hole = ring->getSubregion(0);
  const TRegion* island = hole->getSubregion(0);
  for (bool mayIntersect : {false, true}) {
    require(ring->contains(*hole, mayIntersect) &&
                ring->contains(*island, mayIntersect) &&
                hole->contains(*island, mayIntersect),
            "a region does not hold what is nested in it");
    require(!island->contains(*ring, mayIntersect) &&
                !hole->contains(*ring, mayIntersect),
            "a nested region holds the region around it");
  }
}

// An open stroke through three control points, a straight chunk.
TStroke* line(double x0, double y0, double x1, double y1) {
  auto* result = new TStroke(std::vector<TThickPoint>{
      {x0, y0, 1}, {(x0 + x1) / 2, (y0 + y1) / 2, 1}, {x1, y1, 1}});
  result->setStyle(1);
  return result;
}

// The lines form of the lasso fill held a stroke by its middle point alone:
// a lasso that cut a stroke at both ends but held its middle recoloured it
// (W8-42). It holds a stroke only if it does not cross it.
void lassoThatCutsAStrokeDoesNotRecolourIt() {
  TVectorImageP image = new TVectorImage();
  image->addStroke(line(-25, -25, 125, 125));
  std::unique_ptr<TStroke> cut(diamond(80));
  require(!image->selectFill(TRectD(), cut.get(), 7, false, false, true),
          "a lasso that cuts through a stroke recoloured it");
  require(image->getStroke(0)->getStyle() == 1,
          "a lasso that cuts through a stroke changed its style");
  std::unique_ptr<TStroke> around(diamond(200));
  require(image->selectFill(TRectD(), around.get(), 7, false, false, true),
          "a lasso around a stroke hit nothing");
  require(image->getStroke(0)->getStyle() == 7,
          "a lasso around a stroke did not recolour it");
}

// Two strokes that meet at a right angle in (10, 0): one from (0, 0), one to
// (10, 10).
TVectorImageP corner() {
  TVectorImageP image = new TVectorImage();
  image->setPalette(new TPalette());
  image->addStroke(line(0, 0, 10, 0));
  image->addStroke(line(10, 0, 10, 10));
  return image;
}

double distanceToStroke(const TStroke& stroke, const TPointD& point) {
  double w = 0, distance2 = 0;
  require(stroke.getNearestW(point, w, distance2, false),
          "no point of the stroke is nearest");
  return std::sqrt(distance2);
}

// The smooth join was reported as one that does nothing (BUGS.md M42). It
// joins the two strokes into one that keeps their far ends and takes the
// corner off, where the plain join keeps the corner.
void smoothJoinJoinsAndRoundsTheCorner() {
  TVectorImageP plain  = corner();
  TVectorImageP smooth = corner();
  plain->joinStroke(0, 1, 2, 0, false);
  smooth->joinStroke(0, 1, 2, 0, true);
  require(plain->getStrokeCount() == 1 && smooth->getStrokeCount() == 1,
          "a join left more than one stroke");
  const TStroke& rounded = *smooth->getStroke(0);
  const TPointD joint(10, 0);
  require(distanceToStroke(*plain->getStroke(0), joint) < 0.01,
          "the plain join moved the corner");
  require(distanceToStroke(rounded, joint) > 2,
          "the smooth join kept the corner");
  require(std::abs(rounded.getControlPoint(0).x) < 1e-6 &&
              std::abs(rounded.getControlPoint(0).y) < 1e-6,
          "the smooth join moved the far start");
  const TThickPoint last =
      rounded.getControlPoint(rounded.getControlPointCount() - 1);
  require(std::abs(last.x - 10) < 1e-6 && std::abs(last.y - 10) < 1e-6,
          "the smooth join moved the far end");
}

// A copy of `stroke` with every control point at `thickness`, as the Colour Art
// copy of a Line Art stroke is.
TStroke* copyWithThickness(const TStroke& stroke, double thickness) {
  auto* copy = new TStroke(stroke);
  for (int index = 0; index < copy->getControlPointCount(); ++index) {
    const TThickPoint point = copy->getControlPoint(index);
    copy->setControlPoint(index, TThickPoint(point.x, point.y, thickness));
  }
  return copy;
}

// A painted closed square, found as one region.
TVectorImageP paintedSquare() {
  TVectorImageP image = drawingOf(square(0, 0, 100));
  require(image->fill(TPointD(50, 50), 7) >= 0, "the square has no region");
  return image;
}

// A stroke that lies exactly on a closed stroke of its group, below it or on
// top of it, with or without thickness, used to leave the pair without a
// region: the two loops shared every intersection and no face was valid
// (BUGS.md M34). The region stays, with its paint, and is one region.
void coincidentCopyKeepsThePaintedRegion() {
  for (bool below : {true, false})
    for (double thickness : {0.0, 1.0}) {
      TVectorImageP image = paintedSquare();
      image->addStroke(copyWithThickness(*image->getStroke(0), thickness),
                       false, below);
      image->findRegions();
      require(image->getRegionCount() == 1 &&
                  image->getRegion(0)->getSubregionCount() == 0,
              "a copy on a closed stroke changed the number of regions");
      require(image->getRegion(0)->getStyle() == 7,
              "a copy on a closed stroke took the paint off the region");
      require(image->fill(TPointD(50, 50), 8) == 7,
              "the region under a copy cannot be painted");
    }
}

// A stroke added under all took the group of the drawing's last stroke, so
// in a drawing that ends in a group it got a group of its own: a copy lying on
// an ungrouped stroke was no stroke of that stroke's group and made a region
// of its own, which the loader's regrouping then merged with the stroke's, to
// the copy's unpainted region (BUGS.md M34). The copy joins the group of the
// stroke it goes under, and the painted region stays the one region.
void coincidentCopyInADrawingWithAGroupKeepsThePaintedRegion() {
  TVectorImageP image = new TVectorImage();
  image->addStroke(square(0, 0, 100));
  image->addStroke(line(10, 200, 90, 200));
  image->addStroke(line(10, 300, 90, 300));
  image->group(1, 2);
  image->findRegions();
  require(image->fill(TPointD(50, 50), 7) >= 0, "the square has no region");
  image->addStroke(copyWithThickness(*image->getStroke(0), 0), false, true);
  image->findRegions();
  require(image->getRegionCount() == 1,
          "a copy under all made a region of its own beside the stroke's");
  require(image->getRegion(0)->getStyle() == 7,
          "a copy under all took the paint off the region");
}

// A stroke added below the strokes of the styles it goes under lands at the
// foot of the run of ungrouped strokes at the top of the drawing, above a
// group when there is one, and takes the group of that run, which the last
// stroke carries: the loader gives a run one group, so a stroke of a group of
// its own would be one in memory and another after a reload (BUGS.md M34). A
// copy of a painted square added this way leaves one region, still painted,
// whether a group lies below the square or the square is the whole drawing.
void strokeAddedBelowJoinsTheRunItLandsIn() {
  for (bool withGroup : {false, true}) {
    TVectorImageP image = new TVectorImage();
    if (withGroup) {
      image->addStroke(line(10, 200, 90, 200));
      image->addStroke(line(10, 300, 90, 300));
      image->group(0, 2);
    }
    const int squareIndex = int(image->getStrokeCount());
    image->addStroke(square(0, 0, 100));
    image->findRegions();
    require(image->fill(TPointD(50, 50), 7) >= 0, "the square has no region");
    const int copyIndex = image->addStrokeBelow(
        copyWithThickness(*image->getStroke(squareIndex), 0), QSet<int>{1},
        false);
    require(copyIndex == squareIndex,
            "a copy added below did not land under the square");
    image->findRegions();
    require(image->getRegionCount() == 1,
            "a copy added below made a region of its own beside the square's");
    require(image->getRegion(0)->getStyle() == 7,
            "a copy added below took the paint off the region");
  }
}

// The copy is in a group of its own, both loops still new: strokes of two
// groups never make a region together, so each group keeps one, and the two
// loops do not take each other's nodes where they start at the same point.
void coincidentCopyInAnotherGroupKeepsBothRegions() {
  TVectorImageP image = new TVectorImage();
  image->addStroke(square(0, 0, 100));
  image->addStroke(copyWithThickness(*image->getStroke(0), 0), false, true);
  image->group(0, 1);
  image->findRegions();
  require(image->getRegionCount() == 2,
          "a copy in another group did not keep a region of its own");
  require(image->fill(TPointD(50, 50), 8) >= 0,
          "the region under a copy in another group cannot be painted");
}

// The stroke a copy lies on goes: the copy was left out of the regions, and
// now it makes the region.
void copyMakesTheRegionWhenItsTwinGoes() {
  TVectorImageP image = paintedSquare();
  image->addStroke(copyWithThickness(*image->getStroke(0), 0), false, false);
  std::unique_ptr<TStroke> removed(image->removeStroke(0));
  image->findRegions();
  require(image->getRegionCount() == 1,
          "the copy did not make the region when the stroke below went");
  require(image->fill(TPointD(50, 50), 8) >= 0,
          "the region of the remaining copy cannot be painted");
}

// A copy that is moved off the stroke it lay on is a stroke of its own again.
void movedCopyMakesItsOwnRegion() {
  TVectorImageP image = paintedSquare();
  image->addStroke(copyWithThickness(*image->getStroke(0), 0), false, false);
  TStroke before(*image->getStroke(1));
  TStroke* copy = image->getStroke(1);
  for (int index = 0; index < copy->getControlPointCount(); ++index) {
    const TThickPoint point = copy->getControlPoint(index);
    copy->setControlPoint(index,
                          TThickPoint(point.x + 200, point.y, point.thick));
  }
  image->notifyChangedStrokes(1, &before);
  image->findRegions();
  require(image->getRegionCount() == 2,
          "a copy moved off its stroke did not make a region of its own");
  require(image->getRegion(0)->getStyle() == 7 ||
              image->getRegion(1)->getStyle() == 7,
          "moving a copy took the paint off the first region");
}

// splitStroke is what the vector eraser calls to cut the parts it passes over
// out of a stroke: it takes the ranges of the stroke to keep. removeStroke
// frees the slot of the stroke it hands back (W8-46), and the split went on
// reading and freeing that slot, so the eraser and the worker's stroke split
// died on the first stroke they cut. The stroke is cut here on every path:
// open, closed with its ends apart, closed with the cut across its start (the
// first and last pieces join), and with a painted region the cut leaves whole.
double lengthOf(const TVectorImageP& image, int index) {
  return image->getStroke(index)->getLength();
}

void splitOpenStrokeKeepsTheRangesItIsGiven() {
  TVectorImageP image = new TVectorImage();
  auto* stroke        = new TStroke(
      std::vector<TThickPoint>{{0, 0, 1}, {50, 0, 1}, {100, 0, 1}});
  stroke->setStyle(3);
  image->addStroke(stroke);
  image->splitStroke(0, std::vector<DoublePair>{{0.1, 0.4}, {0.6, 0.9}});
  require(image->getStrokeCount() == 2,
          "splitting an open stroke in two ranges did not leave two strokes");
  for (int index = 0; index < 2; ++index) {
    require(image->getStroke(index)->getStyle() == 3,
            "a piece of a split stroke lost its style");
    require(std::abs(lengthOf(image, index) - 30) < 0.5,
            "a piece of a split open stroke has the wrong length");
  }
  const double firstStart = image->getStroke(0)->getPoint(0.0).x;
  const double lastEnd    = image->getStroke(1)->getPoint(1.0).x;
  require(std::abs(firstStart - 10) < 0.5 && std::abs(lastEnd - 90) < 0.5,
          "the pieces of a split open stroke are not where the ranges were");
}

void splitClosedStrokeKeepsItsPiecesApart() {
  TVectorImageP image = new TVectorImage();
  image->addStroke(square(0, 0, 100));
  image->splitStroke(0, std::vector<DoublePair>{{0.2, 0.4}, {0.6, 0.8}});
  require(image->getStrokeCount() == 2,
          "a closed stroke cut away from its start did not leave two pieces");
  for (int index = 0; index < 2; ++index)
    require(std::abs(lengthOf(image, index) - 80) < 1,
            "a piece of a split closed stroke has the wrong length");
}

// The ranges that begin at 0 and end at 1 meet at the stroke's start, so the
// first piece and the last are one stroke: the eraser passing over the middle
// of a closed shape leaves one open stroke, not two.
void splitClosedStrokeAcrossItsStartJoinsTheEnds() {
  TVectorImageP image = new TVectorImage();
  image->addStroke(square(0, 0, 100));
  image->splitStroke(0, std::vector<DoublePair>{{0.0, 0.3}, {0.6, 1.0}});
  require(image->getStrokeCount() == 1,
          "the ends of a closed stroke cut across its start were not joined");
  require(std::abs(lengthOf(image, 0) - 280) < 2,
          "the joined stroke is not the two kept pieces end to end");
  require(image->getStroke(0)->getStyle() == 1,
          "the joined stroke lost its style");

  TVectorImageP three = new TVectorImage();
  three->addStroke(square(0, 0, 100));
  three->splitStroke(
      0, std::vector<DoublePair>{{0.0, 0.2}, {0.4, 0.6}, {0.8, 1.0}});
  require(three->getStrokeCount() == 2,
          "three ranges across a closed stroke's start did not leave two");
}

// Two overlapping squares make a painted region where they cross. Cutting a
// piece out of the left side of the first, far from the crossing, leaves the
// region whole, and it keeps its paint.
void splitKeepsThePaintOfARegionTheCutDoesNotReach() {
  TVectorImageP image = new TVectorImage();
  image->addStroke(square(0, 0, 100));
  image->addStroke(square(50, 50, 100));
  image->findRegions();
  require(image->fill(TPointD(75, 75), 7) >= 0,
          "the crossing of the squares has no region");
  image->splitStroke(0, std::vector<DoublePair>{{0.0, 0.9}, {0.95, 1.0}});
  require(image->getStrokeCount() == 2,
          "the cut stroke and the other square must be two strokes");
  TRegion* crossing = image->getRegion(TPointD(75, 75));
  require(crossing != nullptr,
          "cutting the far side of a square removed the region at the crossing");
  require(crossing->getStyle() == 7,
          "cutting the far side of a square took the paint off the crossing");
}

// The loader gives ungrouped strokes that lie side by side one group. A group
// deleted between two runs of ungrouped strokes left the runs side by side
// with a group each until the drawing was saved and loaded; removeStrokes
// gives them one at once, as the load does.
void removingAGroupJoinsTheRunsAroundIt() {
  for (bool recompute : {true, false}) {
    TVectorImageP image = strokes(6);
    image->group(2, 2);
    require(!image->sameGroup(1, 4),
            "the runs on both sides of a group share a group");
    image->removeStrokes({2, 3}, true, recompute);
    require(image->getStrokeCount() == 4,
            "the group's strokes were not removed");
    for (int index = 1; index < 4; ++index)
      require(image->sameGroup(0, index) && !image->isStrokeGrouped(index),
              "the runs a deleted group lay between are not one run");
  }
}

// A group that keeps a stroke still lies between its runs, and strokes taken
// from a run leave the run as it was: nothing is joined that a group parts.
void removingStrokesKeepsTheGroupsThatPartTheRuns() {
  TVectorImageP kept = strokes(6);
  kept->group(2, 2);
  kept->removeStrokes({2}, true, true);
  require(kept->getStrokeCount() == 5 && kept->getGroupDepth(2) == 1,
          "the group lost more than the stroke removed");
  require(!kept->sameGroup(1, 3) && !kept->sameGroup(1, 2),
          "a group with a stroke left no longer parts the runs");

  TVectorImageP thinned = strokes(6);
  thinned->group(2, 2);
  thinned->removeStrokes({1, 4}, true, true);
  require(thinned->getStrokeCount() == 4 && thinned->sameGroup(1, 2) &&
              thinned->getGroupDepth(1) == 1,
          "removing strokes of the runs changed the group between them");
  require(!thinned->sameGroup(0, 3) && !thinned->sameGroup(0, 1),
          "removing strokes of the runs joined the runs to the group");
}

// Strokes of two groups make no region together, so a line in the run after a
// group cut no square in the run before it while the group lay between them.
// Once the group is deleted they are one run, as after a save and a load, and
// the line cuts the square as it does in a drawing that never had the group.
void removingAGroupLetsTheRunsAroundItMakeRegions() {
  TVectorImageP never = new TVectorImage();
  never->addStroke(square(0, 0, 100));
  never->addStroke(line(-20, 50, 120, 50));
  never->findRegions();
  const int cut = never->getRegionCount();
  require(cut == 2, "the line must cut the square in two");

  for (bool recompute : {true, false}) {
    TVectorImageP image = new TVectorImage();
    image->addStroke(square(0, 0, 100));
    image->addStroke(line(10, 200, 90, 200));
    image->addStroke(line(10, 300, 90, 300));
    image->addStroke(line(-20, 50, 120, 50));
    image->group(1, 2);
    image->findRegions();
    require(image->getRegionCount() == 1,
            "a line in another group cut the square");
    image->removeStrokes({1, 2}, true, recompute);
    image->findRegions();
    require(image->getStrokeCount() == 2 && image->sameGroup(0, 1),
            "the strokes left by the deleted group are not one run");
    require(image->getRegionCount() == cut,
            "the run after a deleted group does not cut the run before it");
  }
}

// A grid of crossing strokes: every horizontal stroke meets every vertical
// one, and the wiggle of their control points makes each pair meet more than
// once. Some regions are painted so that the styles of the branches differ.
TVectorImageP crossingGrid(int lines) {
  TVectorImageP image = new TVectorImage();
  for (int index = 0; index < lines; ++index) {
    const double at = 10.0 + index * 7.0 + (index % 3);
    for (bool vertical : {false, true}) {
      std::vector<TThickPoint> points;
      for (int k = 0; k < 9; ++k) {
        const double along = k * 7.0 * lines / 8.0 + (k % 2) * 2;
        points.push_back(vertical ? TThickPoint(at, along, 1.5)
                                  : TThickPoint(along, at, 1.5));
      }
      auto* stroke = new TStroke(points);
      stroke->setStyle(1 + index % 3);
      image->addStroke(stroke);
    }
  }
  image->findRegions();
  for (UINT index = 0; index < image->getRegionCount(); index += 3)
    image->getRegion(index)->setStyle(2 + int(index % 5));
  return image;
}

using FillData = std::unique_ptr<TVectorImage::IntersectionBranch[]>;

// FNV-1a over every field of every branch; the position along the stroke is
// rounded, as two compilers may differ in its last digits.
unsigned long long fillDataDigest(const FillData& data, UINT count) {
  unsigned long long digest = 1469598103934665603ull;
  const auto mix            = [&digest](long long value) {
    for (int byte = 0; byte < 8; ++byte) {
      digest ^= (unsigned long long)((value >> (8 * byte)) & 0xff);
      digest *= 1099511628211ull;
    }
  };
  for (UINT index = 0; index < count; ++index) {
    const auto& branch = data[index];
    mix(branch.m_strokeIndex);
    mix(branch.m_style);
    mix(std::llround(branch.m_w * 1e4));
    mix(branch.m_currInter);
    mix(branch.m_nextBranch);
    mix(branch.m_gettingOut);
  }
  return digest;
}

void sameFillData(const FillData& a, UINT countA, const FillData& b, UINT countB,
                  const char* message) {
  bool same = countA == countB;
  for (UINT index = 0; same && index < countA; ++index)
    same = a[index].m_strokeIndex == b[index].m_strokeIndex &&
           a[index].m_style == b[index].m_style && a[index].m_w == b[index].m_w &&
           a[index].m_currInter == b[index].m_currInter &&
           a[index].m_nextBranch == b[index].m_nextBranch &&
           a[index].m_gettingOut == b[index].m_gettingOut;
  require(same, message);
}

// A branch is paired with the branch its stroke continues in, which is paired
// with it, or with itself when its stroke ends there, or with none.
void pairsAreMutual(const FillData& data, UINT count) {
  for (UINT index = 0; index < count; ++index) {
    const UINT next = data[index].m_nextBranch;
    if (next == index || next == (std::numeric_limits<UINT>::max)()) continue;
    require(next < count && data[next].m_nextBranch == index,
            "a branch is paired with one that is not paired back");
  }
}

// The fill data of a drawing, which a clone, an undo and a save of the drawing
// copy branch by branch, is what it was before its lookups were made linear
// (the digests are of the output of the quadratic ones), and a drawing built
// from it gives it back unchanged.
void fillDataKeepsItsOutput() {
  struct Expected {
    int lines;
    UINT branches;
    unsigned long long digest;
  };
  const Expected expected[] = {{10, 420, 13047493770447923236ull},
                               {30, 3364, 2868750840786723319ull}};
  for (const Expected& fixture : expected) {
    const TVectorImageP image = crossingGrid(fixture.lines);
    FillData data;
    const UINT count = image->getFillData(data);
    std::cout << "vectorimage-test: " << fixture.lines * 2 << " strokes, "
              << image->getRegionCount() << " regions, " << count
              << " branches, digest " << fillDataDigest(data, count) << std::endl;
    require(count == fixture.branches &&
                fillDataDigest(data, count) == fixture.digest,
            "the fill data of a drawing differs from what it was");
    pairsAreMutual(data, count);

    const TVectorImageP copy = image->clone();
    FillData copied;
    const UINT copiedCount = copy->getFillData(copied);
    sameFillData(data, count, copied, copiedCount,
                 "a clone of a drawing has other fill data");
    require(copy->getRegionCount() == image->getRegionCount(),
            "a clone of a drawing has other regions");

    const TVectorImageP bare = image->cloneWithoutRegions();
    bare->findRegions();
    FillData found;
    const UINT foundCount = bare->getFillData(found);
    sameFillData(data, count, found, foundCount,
                 "a clone without regions has other fill data");
    require(bare->getRegionCount() == image->getRegionCount(),
            "a clone without regions finds other regions");
  }
}

// Timing only, for the commit that made the lookups linear: the cost of the
// fill data of a dense drawing grows with its branches, not their square.
void fillDataTiming() {
  const TVectorImageP image = crossingGrid(50);
  using Clock               = std::chrono::steady_clock;
  FillData data;
  const auto start = Clock::now();
  const UINT count = image->getFillData(data);
  const auto mid   = Clock::now();
  const TVectorImageP bare = image->cloneWithoutRegions();
  const auto end           = Clock::now();
  const auto ms = [](Clock::duration d) {
    return std::chrono::duration_cast<std::chrono::microseconds>(d).count() / 1000.0;
  };
  std::cout << "vectorimage-test: " << count << " branches: getFillData "
            << ms(mid - start) << " ms, cloneWithoutRegions " << ms(end - mid) << " ms"
            << std::endl;
}

void run(const char* name, void (*test)()) {
  try {
    test();
  } catch (const std::exception& error) {
    throw std::runtime_error(std::string(name) + ": " + error.what());
  }
}

}  // namespace

int main() {
  try {
    run("refusedMoveChangesNothing", refusedMoveChangesNothing);
    run("allowedMoveStillMoves", allowedMoveStillMoves);
    run("moveRangesAreChecked", moveRangesAreChecked);
    run("identityMoveChangesNothing", identityMoveChangesNothing);
    run("lassoFillsNestedRegions", lassoFillsNestedRegions);
    run("lassoReachesANestedRegionAlone", lassoReachesANestedRegionAlone);
    run("lassoKeepsPaintedNestedRegions", lassoKeepsPaintedNestedRegions);
    run("rectangleFillDecidesOnlyUnpaintedPerRegion",
        rectangleFillDecidesOnlyUnpaintedPerRegion);
    run("lassoThatCutsARegionDoesNotHoldIt", lassoThatCutsARegionDoesNotHoldIt);
    run("lassoFillSkipsACutRegion", lassoFillSkipsACutRegion);
    run("crossingTestKeepsNestedRegions", crossingTestKeepsNestedRegions);
    run("lassoThatCutsAStrokeDoesNotRecolourIt",
        lassoThatCutsAStrokeDoesNotRecolourIt);
    run("smoothJoinJoinsAndRoundsTheCorner", smoothJoinJoinsAndRoundsTheCorner);
    run("coincidentCopyKeepsThePaintedRegion",
        coincidentCopyKeepsThePaintedRegion);
    run("coincidentCopyInADrawingWithAGroupKeepsThePaintedRegion",
        coincidentCopyInADrawingWithAGroupKeepsThePaintedRegion);
    run("strokeAddedBelowJoinsTheRunItLandsIn",
        strokeAddedBelowJoinsTheRunItLandsIn);
    run("coincidentCopyInAnotherGroupKeepsBothRegions",
        coincidentCopyInAnotherGroupKeepsBothRegions);
    run("copyMakesTheRegionWhenItsTwinGoes", copyMakesTheRegionWhenItsTwinGoes);
    run("movedCopyMakesItsOwnRegion", movedCopyMakesItsOwnRegion);
    run("splitOpenStrokeKeepsTheRangesItIsGiven",
        splitOpenStrokeKeepsTheRangesItIsGiven);
    run("splitClosedStrokeKeepsItsPiecesApart",
        splitClosedStrokeKeepsItsPiecesApart);
    run("splitClosedStrokeAcrossItsStartJoinsTheEnds",
        splitClosedStrokeAcrossItsStartJoinsTheEnds);
    run("splitKeepsThePaintOfARegionTheCutDoesNotReach",
        splitKeepsThePaintOfARegionTheCutDoesNotReach);
    run("removingAGroupJoinsTheRunsAroundIt",
        removingAGroupJoinsTheRunsAroundIt);
    run("removingStrokesKeepsTheGroupsThatPartTheRuns",
        removingStrokesKeepsTheGroupsThatPartTheRuns);
    run("removingAGroupLetsTheRunsAroundItMakeRegions",
        removingAGroupLetsTheRunsAroundItMakeRegions);
    run("fillDataKeepsItsOutput", fillDataKeepsItsOutput);
    run("fillDataTiming", fillDataTiming);
  } catch (const std::exception& error) {
    std::cerr << "vectorimage-test: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "vectorimage-test: group moves, lasso fills, region containment, smooth join, coincident strokes, stroke split, groups removed PASS" << std::endl;
  return 0;
}
