// TVectorImage::removeStroke hands the removed TStroke to its caller and
// frees what is left of the stroke's slot in the drawing: the VIStroke around
// it and the edges it owns (W8-46). The slot used to leak, a leak the
// allocation tracker finds when this test links the leak sanitizer (Linux
// builds); on every platform the test checks that the stroke the caller
// received is whole and that the drawing is intact. The only stroke of a group
// removed between two runs of ungrouped strokes leaves one run, as the loader
// would give it, and the stroke put back, as an undo does, parts the runs
// again. eraseStyleIds frees the strokes it erases. A drawing whose group is
// not one run of strokes, which the public calls can make, is regrouped without
// looping. Strokes that cross each other, removed in one call with the
// strokes between them kept, leave the drawing of the strokes kept: the edges
// of the intersections and of the regions name the strokes they are on.

#include "tregion.h"
#include "tstroke.h"
#include "tvectorimage.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <tuple>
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

using KeptStroke = std::unique_ptr<VIStroke, void (*)(VIStroke*)>;

// What an undo keeps of a stroke to put it back: the stroke with its group.
KeptStroke keep(const TVectorImageP& image, int index) {
  return KeptStroke(cloneVIStroke(image->getVIStroke(index)), deleteVIStroke);
}

// The drawing as the loader builds it: every stroke is added after the one
// before it and a group of one stroke is made as soon as its stroke is there.
TVectorImageP loaded(int count, const std::vector<int>& groupedAt) {
  TVectorImageP image = new TVectorImage();
  for (int index = 0; index < count; ++index) {
    image->addStroke(line(index * 10, 0, index * 10 + 4, 0));
    for (int grouped : groupedAt)
      if (grouped == index) image->group(index, 1);
  }
  return image;
}

// Which strokes share a group: the depth of every stroke and, for every two
// strokes, whether they are of the same group, ghost groups of ungrouped runs
// included.
void requireGroupedAs(const TVectorImageP& image, const TVectorImageP& wanted,
                      const char* message) {
  const int count = image->getStrokeCount();
  require(count == (int)wanted->getStrokeCount(), message);
  for (int i = 0; i < count; ++i) {
    require(image->getGroupDepth(i) == wanted->getGroupDepth(i), message);
    for (int j = 0; j < count; ++j)
      require(image->sameGroup(i, j) == wanted->sameGroup(i, j), message);
  }
}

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
  require(image->getStrokeCount() == 4,
          "eraseStyleIds erased the wrong strokes");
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

// removeStroke gives the stroke to its caller and frees nothing of it, so a
// caller that drops it leaks it; deleteStroke is the call that frees it. The
// undo of a paste into several drawings takes strokes out with deleteStroke.
void aRemovedStrokeIsFreedByItsCaller() {
  int freed           = 0;
  TVectorImageP image = strokes(3);
  for (int index = 0; index < 3; ++index) {
    TStroke* stroke = image->getStroke(index);
    stroke->setProp(new FreedWith(stroke, freed));
  }

  std::unique_ptr<TStroke> removed(image->removeStroke(0));
  require(freed == 0, "removeStroke freed the stroke it gave to its caller");
  removed.reset();
  require(freed == 1, "the stroke the caller freed was not freed");

  image->deleteStroke(0);
  require(freed == 2 && image->getStrokeCount() == 1,
          "deleteStroke did not free the stroke it took out");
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

// An undo puts a removed stroke back where it was, with the group it had. The
// only stroke of a group, put back between the runs that its removal joined,
// parts them again: the loader gives the runs on both sides of a group a ghost
// group each, so the drawing is grouped as the loader groups it, not as one run
// around the group.
void puttingBackTheOnlyStrokeOfAGroupPartsTheRunsAgain() {
  for (bool recompute : {true, false}) {
    TVectorImageP image = strokes(6);
    image->group(2, 1);
    const KeptStroke kept = keep(image, 2);
    std::unique_ptr<TStroke> removed(image->removeStroke(2, recompute));
    require(image->sameGroup(0, 4), "the runs were not joined by the removal");

    image->insertStrokeAt(cloneVIStroke(kept.get()), 2, recompute);

    requireGroupedAs(image, loaded(6, {2}),
                     "the runs around a stroke put back share a group");
    require(image->isStrokeGrouped(2) && !image->sameGroup(1, 3) &&
                image->sameGroup(0, 1) && image->sameGroup(3, 5),
            "a stroke put back does not part the runs it lies between");
  }
}

// The same through removeStrokes, with two groups of one stroke put back one
// after the other in ascending order, as the lasso and the eraser undo.
void puttingBackTwoGroupsPartsThreeRuns() {
  for (bool recompute : {true, false}) {
    TVectorImageP image = strokes(8);
    image->group(2, 1);
    image->group(5, 1);
    const KeptStroke first  = keep(image, 2);
    const KeptStroke second = keep(image, 5);
    image->removeStrokes(std::vector<int>{2, 5}, true, recompute);
    require(image->getStrokeCount() == 6 && image->sameGroup(0, 5),
            "the runs were not joined by the removal");

    image->insertStrokeAt(cloneVIStroke(first.get()), 2, recompute);
    image->insertStrokeAt(cloneVIStroke(second.get()), 5, recompute);

    requireGroupedAs(image, loaded(8, {2, 5}),
                     "the runs around the groups put back are not those of "
                     "the loader");
    require(!image->sameGroup(1, 3) && !image->sameGroup(4, 6) &&
                !image->sameGroup(1, 6),
            "three runs share a group after two groups are put back");
  }
}

// The stroke selection deletes strokes with splitImage and undoes the deletion
// with insertImage, which puts them back in one call: the groups of one stroke
// it puts back part the runs they lie between as the loader groups them.
void insertingAnImagePartsTheRunsAgain() {
  for (const std::vector<int>& groupedAt :
       {std::vector<int>{2}, std::vector<int>{2, 5}}) {
    const int count     = groupedAt.size() == 1 ? 6 : 8;
    const int remaining = count - static_cast<int>(groupedAt.size());
    TVectorImageP image = strokes(count);
    for (auto grouped = groupedAt.rbegin(); grouped != groupedAt.rend();
         ++grouped)
      image->group(*grouped, 1);

    TVectorImageP taken = image->splitImage(groupedAt, true);
    require(image->getStrokeCount() == static_cast<UINT>(remaining) &&
                image->sameGroup(0, remaining - 1),
            "the runs were not joined by the removal");

    image->insertImage(taken, groupedAt);

    requireGroupedAs(image, loaded(count, groupedAt),
                     "the runs around the groups inserted are not those of "
                     "the loader");
  }
}

// A stroke of a run, put back into its run, in the middle or at the end of the
// drawing, changes no run.
void puttingBackAStrokeOfARunKeepsTheRun() {
  TVectorImageP image = strokes(6);
  image->group(2, 1);
  const KeptStroke fromRun = keep(image, 4);
  std::unique_ptr<TStroke> removed(image->removeStroke(4));
  image->insertStrokeAt(cloneVIStroke(fromRun.get()), 4);
  requireGroupedAs(image, loaded(6, {2}),
                   "a stroke put back into its run changed the runs");

  const KeptStroke last = keep(image, 5);
  std::unique_ptr<TStroke> takenOff(image->removeStroke(5));
  image->insertStrokeAt(cloneVIStroke(last.get()), 5);
  requireGroupedAs(image, loaded(6, {2}),
                   "a stroke put back at the end changed the runs");
}

// Strokes of two groups make no region together: a line in the run after a
// group cuts no square in the run before it while the group lies between them,
// and a drawing whose group was removed and put back, as an undo does, is cut
// no more than the one that never lost it.
void aGroupPutBackKeepsTheRunsFromMakingRegionsTogether() {
  for (bool recompute : {true, false}) {
    TVectorImageP image = new TVectorImage();
    image->addStroke(square(0, 0, 100));
    image->addStroke(line(10, 200, 90, 200));
    image->addStroke(line(-20, 50, 120, 50));
    image->group(1, 1);
    image->findRegions();
    require(image->getRegionCount() == 1,
            "a line in another group cut the square");
    const KeptStroke kept = keep(image, 1);
    std::unique_ptr<TStroke> removed(image->removeStroke(1, recompute));
    image->findRegions();
    require(image->getRegionCount() == 2,
            "the run after a removed group does not cut the run before it");

    image->insertStrokeAt(cloneVIStroke(kept.get()), 1, recompute);

    image->findRegions();
    require(image->getRegionCount() == 1,
            "the runs around a group put back still make regions together");
  }
}

// A stroke put back into its own run changes no ghost group, so it makes the
// regions only when the caller says so. The redo of the pieces of a broken
// stroke puts them back one after the other and computes the regions once,
// with the last, because a region computed after each piece has another box
// at the ends the pieces touch.
void aStrokePutBackIntoItsRunLeavesTheRegionsToTheCaller() {
  TVectorImageP image = new TVectorImage();
  image->addStroke(square(0, 0, 100));
  image->addStroke(line(-20, 50, 120, 50));
  image->addStroke(line(50, -20, 50, 120));
  image->findRegions();
  require(image->getRegionCount() == 4,
          "the lines must cut the square in four");
  const KeptStroke across = keep(image, 1);
  const KeptStroke down   = keep(image, 2);
  std::unique_ptr<TStroke> removedDown(image->removeStroke(2));
  std::unique_ptr<TStroke> removedAcross(image->removeStroke(1));
  require(image->getRegionCount() == 1, "the square must be one region again");

  image->insertStrokeAt(cloneVIStroke(across.get()), 1, false);
  require(image->getRegionCount() == 1,
          "a piece put back computed the regions the caller left for the last");

  image->insertStrokeAt(cloneVIStroke(down.get()), 2, true);
  require(image->getRegionCount() == 4,
          "the last piece put back did not compute the regions");
}

// The public calls can leave the strokes of a group in two runs: a stroke put
// back far from its group, or a subgroup made inside a group between its own
// strokes. Regrouping the ghost runs of such a drawing never got past the
// second run of the group, which it had seen already. The group stays as it is
// and the ghost runs around it are the loader's.
void aGroupInTwoRunsDoesNotStopTheRegrouping() {
  TVectorImageP image = strokes(6);
  image->group(1, 2);
  const KeptStroke kept = keep(image, 1);

  image->insertStrokeAt(cloneVIStroke(kept.get()), 5);

  require(image->getStrokeCount() == 7 && image->getGroupDepth(5) == 1 &&
              image->sameGroup(1, 2) && image->sameGroup(1, 5),
          "the group stroke put back far from its group changed groups");
  require(image->sameGroup(3, 4) && !image->sameGroup(3, 6) &&
              !image->sameGroup(0, 3) && !image->sameGroup(0, 6),
          "the runs on both sides of the stray group stroke share a group");
}

void aGroupSplitByASubgroupDoesNotStopTheRegrouping() {
  TVectorImageP image = strokes(7);
  image->group(1, 5);
  image->group(2, 2, 1);
  require(image->getGroupDepth(1) == 1 && image->getGroupDepth(2) == 2 &&
              image->getGroupDepth(4) == 1,
          "the subgroup was not made inside the group");

  std::unique_ptr<TStroke> removed(image->removeStroke(3));

  require(image->getStrokeCount() == 6 && image->getGroupDepth(1) == 1 &&
              image->getGroupDepth(2) == 2 && image->getGroupDepth(3) == 1 &&
              image->sameGroup(1, 4),
          "the group split by a subgroup changed groups");
  require(!image->sameGroup(0, 5),
          "the runs before and after a group share a group");
}

// Three horizontal and three vertical strokes make a grid of four cells. Three
// more strokes cross the grid without touching one of its crossings, two of
// them among the strokes of the grid, so the strokes after them change index
// when they are removed.
struct Segment {
  double x0, y0, x1, y1;
  bool crossesGrid;
};

const Segment kCrossing[] = {
    {-20, 0, 220, 0, false},     {-20, 20, 220, 60, true},
    {0, -20, 0, 220, false},     {-20, 100, 220, 100, false},
    {30, -20, 70, 220, true},    {100, -20, 100, 220, false},
    {-20, 200, 220, 200, false}, {200, -20, 200, 220, false},
    {150, -20, 150, 220, true},
};

TVectorImageP crossingDrawing(bool withCrossingStrokes) {
  TVectorImageP image = new TVectorImage();
  for (const Segment& segment : kCrossing)
    if (withCrossingStrokes || !segment.crossesGrid)
      image->addStroke(line(segment.x0, segment.y0, segment.x1, segment.y1));
  image->findRegions();
  return image;
}

using EdgeKey   = std::tuple<int, long long, long long>;
using RegionKey = std::vector<EdgeKey>;
using BranchKey = std::tuple<int, long long, bool>;

// Every edge of every region, as the stroke it is on and the part of it: the
// stroke the edge points at is the stroke at its index.
std::vector<RegionKey> regionKeys(const TVectorImageP& image) {
  std::vector<RegionKey> keys;
  for (UINT region = 0; region < image->getRegionCount(); ++region) {
    const TRegion* found = image->getRegion(region);
    RegionKey key;
    for (UINT edge = 0; edge < found->getEdgeCount(); ++edge) {
      const TEdge* part = found->getEdge(edge);
      require(part->m_index >= 0 &&
                  part->m_index < static_cast<int>(image->getStrokeCount()),
              "a region has an edge on a stroke the drawing does not have");
      require(image->getStroke(part->m_index) == part->m_s,
              "a region has an edge that is not on the stroke at its index");
      key.emplace_back(part->m_index,
                       std::llround(std::min(part->m_w0, part->m_w1) * 1e4),
                       std::llround(std::max(part->m_w0, part->m_w1) * 1e4));
    }
    std::sort(key.begin(), key.end());
    keys.push_back(key);
  }
  std::sort(keys.begin(), keys.end());
  return keys;
}

// Every branch of every intersection, as the stroke it is on and where.
std::vector<BranchKey> branchKeys(const TVectorImageP& image) {
  std::unique_ptr<TVectorImage::IntersectionBranch[]> data;
  const UINT count = image->getFillData(data);
  std::vector<BranchKey> keys;
  for (UINT index = 0; index < count; ++index) {
    const TVectorImage::IntersectionBranch& branch = data[index];
    require(
        branch.m_strokeIndex >= 0 &&
            branch.m_strokeIndex < static_cast<int>(image->getStrokeCount()),
        "an intersection has a branch on a stroke the drawing does not have");
    keys.emplace_back(branch.m_strokeIndex, std::llround(branch.m_w * 1e4),
                      branch.m_gettingOut);
  }
  std::sort(keys.begin(), keys.end());
  return keys;
}

void requireSameDrawing(const TVectorImageP& image, const TVectorImageP& wanted,
                        const char* message) {
  require(image->getStrokeCount() == wanted->getStrokeCount(), message);
  for (UINT index = 0; index < wanted->getStrokeCount(); ++index) {
    const TThickPoint start   = image->getStroke(index)->getControlPoint(0);
    const TThickPoint wanted0 = wanted->getStroke(index)->getControlPoint(0);
    require(start.x == wanted0.x && start.y == wanted0.y, message);
  }
  require(image->getRegionCount() == wanted->getRegionCount(), message);
  require(regionKeys(image) == regionKeys(wanted), message);
  require(branchKeys(image) == branchKeys(wanted), message);
}

// removeStrokes frees a stroke's slot before it renumbers the edges of the
// intersections, which name strokes by index. The slot is gone from the
// drawing by then and nothing the renumbering reads is in it, so what is left
// must be the drawing of the strokes kept: each edge on the stroke at its
// index, the regions and the intersections those of a drawing made of the
// strokes kept alone, and the same once the regions are computed again or the
// drawing is cloned.
void strokesRemovedFromACrossingDrawingLeaveTheStrokesKept() {
  const TVectorImageP kept = crossingDrawing(false);
  require(kept->getRegionCount() == 4, "the grid must make four cells");

  std::vector<int> removed;
  for (int index = 0; index < static_cast<int>(std::size(kCrossing)); ++index)
    if (kCrossing[index].crossesGrid) removed.push_back(index);
  require(removed.size() == 3 && removed[1] - removed[0] > 1 &&
              removed[2] - removed[1] > 1,
          "the strokes removed must not lie next to each other");

  for (bool recompute : {true, false}) {
    const TVectorImageP image = crossingDrawing(true);
    require(image->getRegionCount() > kept->getRegionCount(),
            "the strokes across must cut the cells of the grid");

    image->removeStrokes(removed, true, recompute);
    image->findRegions();
    requireSameDrawing(image, kept,
                       "the drawing left by the strokes removed is not the "
                       "drawing of the strokes kept");

    image->validateRegions(false);
    image->findRegions();
    requireSameDrawing(image, kept,
                       "the regions computed again are not those of the "
                       "strokes kept");

    requireSameDrawing(image->clone(), kept,
                       "a clone of the drawing is not the drawing of the "
                       "strokes kept");
  }
}

struct Case {
  const char* name;
  void (*run)();
};

// A case that loops forever ends the run with its name after the limit, where
// it would hang the run until the test runner gave up.
void runWithinLimit(const Case& test) {
  std::mutex mutex;
  std::condition_variable changed;
  bool finished = false;
  std::thread watchdog([&] {
    std::unique_lock<std::mutex> lock(mutex);
    if (!changed.wait_for(lock, std::chrono::seconds(20),
                          [&] { return finished; })) {
      std::cerr << "vectorimage-removestroke-test: " << test.name
                << ": did not finish in 20 seconds" << std::endl;
      std::_Exit(1);
    }
  });
  const auto finish = [&] {
    {
      std::lock_guard<std::mutex> lock(mutex);
      finished = true;
    }
    changed.notify_one();
    watchdog.join();
  };
  try {
    test.run();
  } catch (...) {
    finish();
    throw;
  }
  finish();
}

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
      {"a removed stroke is freed by its caller",
       aRemovedStrokeIsFreedByItsCaller},
      {"a group put back parts the runs again",
       puttingBackTheOnlyStrokeOfAGroupPartsTheRunsAgain},
      {"two groups put back part three runs",
       puttingBackTwoGroupsPartsThreeRuns},
      {"an image inserted parts the runs again",
       insertingAnImagePartsTheRunsAgain},
      {"a stroke of a run put back keeps the run",
       puttingBackAStrokeOfARunKeepsTheRun},
      {"a group put back keeps the runs from making regions together",
       aGroupPutBackKeepsTheRunsFromMakingRegionsTogether},
      {"a stroke put back into its run leaves the regions to the caller",
       aStrokePutBackIntoItsRunLeavesTheRegionsToTheCaller},
      {"a group in two runs does not stop the regrouping",
       aGroupInTwoRunsDoesNotStopTheRegrouping},
      {"a group split by a subgroup does not stop the regrouping",
       aGroupSplitByASubgroupDoesNotStopTheRegrouping},
      {"strokes removed from a crossing drawing leave the strokes kept",
       strokesRemovedFromACrossingDrawingLeaveTheStrokesKept},
  };
  int failed = 0;
  for (const Case& test : cases) {
    try {
      runWithinLimit(test);
    } catch (const std::exception& error) {
      std::cerr << "vectorimage-removestroke-test: " << test.name << ": "
                << error.what() << std::endl;
      ++failed;
    }
  }
  if (failed != 0) return 1;
  std::cout << "vectorimage-removestroke-test: removed strokes belong to the "
               "caller, their slots are freed, a removed group joins its "
               "runs and a group put back parts them PASS"
            << std::endl;
  return 0;
}
