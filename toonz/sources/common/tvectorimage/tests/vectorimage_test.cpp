// Native behaviour of TVectorImage that the editor tools and the automation
// worker depend on: moving strokes between groups.

#include "tstroke.h"
#include "tvectorimage.h"

#include <iostream>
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
  } catch (const std::exception& error) {
    std::cerr << "vectorimage-test: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "vectorimage-test: group moves PASS" << std::endl;
  return 0;
}
