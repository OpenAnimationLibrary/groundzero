// TVectorImage::removeStroke hands the removed TStroke to its caller and
// frees what is left of the stroke's slot in the drawing: the VIStroke around
// it and the edges it owns (W8-46). The slot used to leak, a leak the
// allocation tracker finds when this test links the leak sanitizer (Linux
// builds); on every platform the test checks that the stroke the caller
// received is whole and that the drawing is intact. The only stroke of a group
// removed between two runs of ungrouped strokes leaves one run, as the loader
// would give it. eraseStyleIds frees the strokes it erases.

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

TStroke* line(double x0, double y0, double x1, double y1) {
  auto* result = new TStroke(std::vector<TThickPoint>{
      {x0, y0, 1}, {(x0 + x1) / 2, (y0 + y1) / 2, 1}, {x1, y1, 1}});
  result->setStyle(1);
  return result;
}

// A stroke frees its prop with itself, so a prop that counts its own deletion
// shows a stroke was freed in every build, with or without instance counting.
class FreedWith final : public TStrokeProp {
  int& m_freed;

public:
  FreedWith(const TStroke* stroke, int& freed)
      : TStrokeProp(stroke), m_freed(freed) {}
  ~FreedWith() override { ++m_freed; }
  TStrokeProp* clone(const TStroke*) const override { return nullptr; }
  void draw(const TVectorRenderData&) override {}
  const TColorStyle* getColorStyle() const override { return nullptr; }
};

// Open strokes side by side, ten apart: they make no region.
TVectorImageP strokes(int count) {
  TVectorImageP image = new TVectorImage();
  for (int index = 0; index < count; ++index)
    image->addStroke(line(index * 10, 0, index * 10 + 4, 0));
  return image;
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

// The loader gives ungrouped strokes that lie side by side one group. The only
// stroke of a group removed between two runs of ungrouped strokes left the runs
// side by side with a group each until the drawing was saved and loaded;
// removeStroke gives them one at once, as the load does.
void removingTheOnlyStrokeOfAGroupJoinsTheRunsAroundIt() {
  for (bool recompute : {true, false}) {
    TVectorImageP image = strokes(6);
    image->group(2, 1);
    require(!image->sameGroup(1, 3),
            "the runs on both sides of a group share a group");
    std::unique_ptr<TStroke> removed(image->removeStroke(2, recompute));
    require(removed != nullptr, "the stroke was not handed back");
    require(image->getStrokeCount() == 5, "the stroke was not removed");
    for (int index = 1; index < 5; ++index)
      require(image->sameGroup(0, index) && !image->isStrokeGrouped(index),
              "the runs a removed group lay between are not one run");
  }
}

// The strokes eraseStyleIds erases are the drawing's to free: it takes them
// out and nothing else holds them. They used to be taken out and dropped.
// The group of one stroke it erases between two runs leaves one run.
void eraseStyleIdsFreesTheStrokesItErases() {
  int freed           = 0;
  TVectorImageP image = strokes(6);
  image->group(2, 1);
  for (int index = 0; index < 6; ++index) {
    TStroke* stroke = image->getStroke(index);
    if (index == 2 || index == 4) stroke->setStyle(2);
    stroke->setProp(new FreedWith(stroke, freed));
  }

  image->eraseStyleIds(std::vector<int>{2});

  require(freed == 2, "the strokes eraseStyleIds took out were not freed");
  require(image->getStrokeCount() == 4, "eraseStyleIds erased the wrong strokes");
  const double kept[] = {0, 10, 30, 50};
  for (int index = 0; index < 4; ++index) {
    require(image->getStroke(index)->getControlPoint(0).x == kept[index],
            "eraseStyleIds kept strokes in another order");
    require(image->getStroke(index)->getStyle() == 1 &&
                !image->isStrokeGrouped(index) && image->sameGroup(0, index),
            "the strokes left by eraseStyleIds are not one run");
  }
  image = TVectorImageP();
  require(freed == 6, "the strokes eraseStyleIds kept were not freed with the "
                      "drawing");
}

// A group that keeps a stroke still lies between its runs, and a stroke taken
// from a run leaves the run as it was: nothing is joined that a group parts.
void removingAStrokeKeepsTheGroupsThatPartTheRuns() {
  TVectorImageP kept = strokes(6);
  kept->group(2, 2);
  std::unique_ptr<TStroke> fromGroup(kept->removeStroke(2));
  require(kept->getStrokeCount() == 5 && kept->getGroupDepth(2) == 1,
          "the group lost more than the stroke removed");
  require(!kept->sameGroup(1, 2) && !kept->sameGroup(2, 3) &&
              !kept->sameGroup(1, 3),
          "a group with a stroke left no longer parts the runs");

  TVectorImageP thinned = strokes(6);
  thinned->group(2, 1);
  std::unique_ptr<TStroke> fromRun(thinned->removeStroke(0));
  require(thinned->getStrokeCount() == 5 && thinned->getGroupDepth(1) == 1,
          "removing a stroke of a run changed the group between the runs");
  require(!thinned->sameGroup(0, 1) && !thinned->sameGroup(1, 2) &&
              !thinned->sameGroup(0, 2) && thinned->sameGroup(2, 4),
          "removing a stroke of a run joined the runs to the group");
}

// Strokes of two groups make no region together, so a line in the run after a
// group cut no square in the run before it while the group lay between them.
// Once the group is removed they are one run, as after a save and a load, and
// the line cuts the square as it does in a drawing that never had the group.
void removingTheOnlyStrokeOfAGroupLetsTheRunsAroundItMakeRegions() {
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
    image->addStroke(line(-20, 50, 120, 50));
    image->group(1, 1);
    image->findRegions();
    require(image->getRegionCount() == 1,
            "a line in another group cut the square");
    std::unique_ptr<TStroke> removed(image->removeStroke(1, recompute));
    image->findRegions();
    require(image->getStrokeCount() == 2 && image->sameGroup(0, 1),
            "the strokes left by the removed group are not one run");
    require(image->getRegionCount() == cut,
            "the run after a removed group does not cut the run before it");
  }
}

struct Case {
  const char* name;
  void (*run)();
};

}  // namespace

int main() {
  const Case cases[] = {
      {"removed stroke is the caller's", removedStrokeIsTheCallers},
      {"cloned strokes free their edges", clonedStrokesFreeTheirEdges},
      {"kept strokes are the caller's", keptStrokesAreTheCallers},
      {"the only stroke of a group joins the runs around it",
       removingTheOnlyStrokeOfAGroupJoinsTheRunsAroundIt},
      {"a stroke removed keeps the groups that part the runs",
       removingAStrokeKeepsTheGroupsThatPartTheRuns},
      {"the runs a group lay between make regions together",
       removingTheOnlyStrokeOfAGroupLetsTheRunsAroundItMakeRegions},
      {"eraseStyleIds frees the strokes it erases",
       eraseStyleIdsFreesTheStrokesItErases},
  };
  int failed = 0;
  for (const Case& test : cases) {
    try {
      test.run();
    } catch (const std::exception& error) {
      std::cerr << "vectorimage-removestroke-test: " << test.name << ": "
                << error.what() << std::endl;
      ++failed;
    }
  }
  if (failed != 0) return 1;
  std::cout << "vectorimage-removestroke-test: removed strokes belong to the "
               "caller, their slots are freed, a removed group joins its "
               "runs PASS"
            << std::endl;
  return 0;
}
