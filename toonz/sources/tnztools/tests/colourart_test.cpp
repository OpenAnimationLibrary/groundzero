// Create Colour Art puts a zero-radius copy of each Line Art stroke below
// everything. A copy lies exactly on its stroke, which used to leave the
// drawing without the regions of the strokes it copied (BUGS.md M34); the
// regions and the paint on them are now as they were.

#include "tools/artlayer.h"
#include "tregion.h"
#include "tstroke.h"
#include "tvectorimage.h"

#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

// A closed Line Art square of side `size` at (x, y).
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

// An open Line Art stroke away from the square.
TStroke* line(double y) {
  auto* result = new TStroke(
      std::vector<TThickPoint>{{0, y, 1}, {50, y, 1}, {100, y, 1}});
  result->setStyle(1);
  return result;
}

void copiesKeepTheRegionsAndTheirPaint() {
  TVectorImageP image = new TVectorImage();
  image->addStroke(square(0, 0, 100));
  image->addStroke(line(200));
  image->findRegions();
  require(image->getRegionCount() == 1, "the square must make one region");
  require(image->fill(TPointD(50, 50), 7) >= 0, "the square cannot be painted");

  require(ArtLayer::createColourArt(*image) == 2,
          "a copy is made of the square and of the line");
  require(image->getStrokeCount() == 4, "the copies are added to the drawing");
  for (UINT index : {0u, 1u})
    require(ArtLayer::hasZeroThickness(*image->getStroke(index)),
            "a copy must be Colour Art, below everything");
  for (UINT index : {2u, 3u})
    require(!ArtLayer::hasZeroThickness(*image->getStroke(index)),
            "the strokes copied stay Line Art, above the copies");

  image->findRegions();
  require(image->getRegionCount() == 1 &&
              image->getRegion(0)->getSubregionCount() == 0,
          "the copies changed the number of regions");
  require(image->getRegion(0)->getStyle() == 7,
          "the copies took the paint off the region");
  require(ArtLayer::createColourArt(*image) == 0,
          "a stroke with a copy gets no second copy");
  require(image->getRegionCount() == 1 && image->getRegion(0)->getStyle() == 7,
          "the second call changed the regions");
}

}  // namespace

int main() {
  try {
    copiesKeepTheRegionsAndTheirPaint();
  } catch (const std::exception& error) {
    std::cerr << "colourart-test: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "colourart-test: copies keep regions and paint PASS" << std::endl;
  return 0;
}
