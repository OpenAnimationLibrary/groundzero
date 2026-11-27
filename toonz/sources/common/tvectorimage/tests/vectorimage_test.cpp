// Native behaviour of TVectorImage that the editor tools and the automation
// worker depend on: moving strokes between groups and filling regions with a
// lasso.

#include "tregion.h"
#include "tstroke.h"
#include "tvectorimage.h"

#include <iostream>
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
    run("lassoFillsNestedRegions", lassoFillsNestedRegions);
    run("lassoReachesANestedRegionAlone", lassoReachesANestedRegionAlone);
    run("lassoKeepsPaintedNestedRegions", lassoKeepsPaintedNestedRegions);
  } catch (const std::exception& error) {
    std::cerr << "vectorimage-test: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "vectorimage-test: group moves, lasso fills PASS" << std::endl;
  return 0;
}
