// TVectorImage::removeStroke hands the removed TStroke to its caller and
// frees what is left of the stroke's slot in the drawing: the VIStroke around
// it and the edges it owns (W8-46). The slot used to leak, a leak the
// allocation tracker finds when this test links the leak sanitizer (Linux
// builds); on every platform the test checks that the stroke the caller
// received is whole and that the drawing is intact.

#include "tregion.h"
#include "tstroke.h"
#include "tvectorimage.h"

#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

// A closed square of side `size` at (x, y).
TStroke* square(double x, double y, double size) {
  const double half = size / 2;
  auto* result = new TStroke(std::vector<TThickPoint>{{x, y, 1},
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

// Two overlapping squares make regions, so the clone's strokes own edges.
TVectorImageP overlappingSquares() {
  TVectorImageP image = new TVectorImage();
  image->addStroke(square(0, 0, 100));
  image->addStroke(square(50, 50, 100));
  image->findRegions();
  require(image->getRegionCount() > 0, "the squares must make regions");
  return image;
}

void removedStrokeIsTheCallers() {
  TVectorImageP image = overlappingSquares();
  const int points    = image->getStroke(0)->getControlPointCount();
  std::unique_ptr<TStroke> removed(image->removeStroke(0));
  require(removed && removed->getControlPointCount() == points,
          "the removed stroke is not whole");
  require(image->getStrokeCount() == 1, "the drawing kept the removed stroke");
  image->findRegions();
  require(image->getRegionCount() == 1,
          "the drawing's regions still count the removed stroke");
  image->addStroke(removed.release());
  image->findRegions();
  require(image->getStrokeCount() == 2 && image->getRegionCount() > 1,
          "the removed stroke cannot go back into the drawing");
}

// A clone owns the edges of its strokes; removing its strokes one by one,
// with and without recomputing the regions, must free them all.
void clonedStrokesFreeTheirEdges() {
  for (bool recompute : {true, false}) {
    TVectorImageP clone = overlappingSquares()->clone();
    for (int count = clone->getStrokeCount(); count > 0; --count) {
      std::unique_ptr<TStroke> removed(clone->removeStroke(0, recompute));
      require(removed != nullptr, "a stroke was not handed back");
    }
    require(clone->getStrokeCount() == 0, "strokes are left in the clone");
  }
}

// removeStrokes with deleteThem false leaves the TStrokes to the caller and,
// like removeStroke, frees what is left of their slots (W8-55). The strokes
// the caller kept are whole, and they go back into the drawing.
void keptStrokesAreTheCallers() {
  for (bool recompute : {true, false}) {
    TVectorImageP image = overlappingSquares()->clone();
    TStroke* first      = image->getStroke(0);
    TStroke* second     = image->getStroke(1);
    const int points    = first->getControlPointCount();
    image->removeStrokes(std::vector<int>{0, 1}, false, recompute);
    std::unique_ptr<TStroke> keptFirst(first);
    std::unique_ptr<TStroke> keptSecond(second);
    require(image->getStrokeCount() == 0, "the drawing kept the removed strokes");
    require(keptFirst->getControlPointCount() == points,
            "a stroke the caller kept is not whole");
    image->addStroke(keptFirst.release());
    image->addStroke(keptSecond.release());
    image->findRegions();
    require(image->getStrokeCount() == 2 && image->getRegionCount() > 1,
            "the kept strokes cannot go back into the drawing");
  }
}

}  // namespace

int main() {
  try {
    removedStrokeIsTheCallers();
    clonedStrokesFreeTheirEdges();
    keptStrokesAreTheCallers();
  } catch (const std::exception& error) {
    std::cerr << "vectorimage-removestroke-test: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "vectorimage-removestroke-test: removed strokes belong to the "
               "caller, their slots are freed PASS"
            << std::endl;
  return 0;
}
