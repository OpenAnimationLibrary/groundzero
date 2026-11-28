// Stroke order and group tree of vector drawings through a PLI save and load.
// The loader builds every group with TVectorImage::group(), which moves a
// subgroup when it splits its parent's own strokes: inside a group, the
// group's own strokes must form one run. A drawing that keeps this rule loads
// as it was saved. Merging drawings into an entered group, as the Type tool
// does, broke the rule: an ungrouped stroke after a subgroup split the entered
// group's own strokes, and below depth 1 it got only the innermost id of the
// entered group, so it left that group.

#include "tlevel_io.h"
#include "tnzimage.h"
#include "tenv.h"
#include "tpalette.h"
#include "tregion.h"
#include "tstroke.h"
#include "tthread.h"
#include "tvectorimage.h"

#include <QCoreApplication>
#include <QDir>
#include <QSet>
#include <QTemporaryDir>

#include <algorithm>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

// A drawing as the PLI loader builds one: the children of a group first, then
// the group. A stroke is named by the x of its first point.
struct Node {
  int name = -1;
  std::vector<Node> children;
};

Node s(int name) {
  Node node;
  node.name = name;
  return node;
}

Node g(std::vector<Node> children) {
  Node node;
  node.children = std::move(children);
  return node;
}

TStroke* makeStroke(int name) {
  const double x = name;
  auto* stroke   = new TStroke(std::vector<TThickPoint>{
      {x, 0, 1}, {x + 0.25, 0.5, 1}, {x + 0.5, 0, 1}});
  stroke->setStyle(1);
  return stroke;
}

void add(TVectorImage& image, const Node& node) {
  if (node.children.empty()) {
    image.addStroke(makeStroke(node.name));
    return;
  }
  const int first = image.getStrokeCount();
  for (const Node& child : node.children) add(image, child);
  image.group(first, image.getStrokeCount() - first);
}

TVectorImageP build(const TPaletteP& palette, const std::vector<Node>& root) {
  TVectorImageP image = new TVectorImage;
  image->setPalette(palette.getPointer());
  for (const Node& node : root) add(*image, node);
  return image;
}

// Stroke order and the group tree: the depth of every stroke and the depth of
// the deepest group shared by every two strokes.
std::string structure(const TVectorImageP& image) {
  std::ostringstream out;
  const int count = image->getStrokeCount();
  for (int i = 0; i < count; i++) {
    out << image->getStroke(i)->getControlPoint(0).x << ':'
        << image->getGroupDepth(i) << '[';
    for (int j = 0; j < count; j++)
      out << std::min({image->getCommonGroupDepth(i, j),
                       image->getGroupDepth(i), image->getGroupDepth(j)});
    out << "] ";
  }
  return out.str();
}

void requireSameText(const std::string& actual, const std::string& wanted,
                     const std::string& what) {
  require(actual == wanted,
          what + ":\n  got    " + actual + "\n  wanted " + wanted);
}

void requireStructure(const TVectorImageP& actual, const TVectorImageP& wanted,
                      const std::string& what) {
  require(structure(actual) == structure(wanted),
          what + ":\n  got    " + structure(actual) + "\n  wanted " +
              structure(wanted));
}

int indexOf(const TVectorImageP& image, int name) {
  for (int i = 0; i < (int)image->getStrokeCount(); i++)
    if (image->getStroke(i)->getControlPoint(0).x == name) return i;
  throw std::runtime_error("no stroke " + std::to_string(name));
}

struct Files {
  QString directory;
  TPaletteP palette = new TPalette;
  int saved         = 0;
};

TVectorImageP saveAndLoad(Files& files, const TVectorImageP& image) {
  const QString path =
      files.directory + "/drawing" + QString::number(++files.saved) + ".pli";
  {
    TLevelWriterP writer{TFilePath(path.toStdWString())};
    writer->getFrameWriter(TFrameId(1))->save(TImageP(image.getPointer()));
  }
  TLevelReaderP reader{TFilePath(path.toStdWString())};
  reader->loadInfo();
  TVectorImageP loaded = reader->getFrameReader(TFrameId(1))->load();
  require(loaded, "the saved drawing does not load");
  return loaded;
}

// Above depth 1, each ancestor of the inner group holds one stroke before it,
// and strokes 0 and 30 are outside every group.
std::vector<Node> nest(int depth, const Node& inner) {
  Node node = inner;
  for (int k = depth - 1; k >= 1; k--) node = g({s(k), node});
  return {s(0), node, s(30)};
}

void requireRoundTrip(Files& files, const std::vector<Node>& drawing,
                      const std::string& what) {
  const TVectorImageP image = build(files.palette, drawing);
  requireStructure(saveAndLoad(files, image), image, what);
  std::cout << "groupstrokeorder-test: " << what << " PASS" << std::endl;
}

// Drawings that keep the rule load as they were saved, with and without
// nesting.
void unchangedRoundTrips(Files& files) {
  requireRoundTrip(files, {s(0), s(1), s(2)}, "ungrouped strokes");
  requireRoundTrip(
      files, {s(0), g({s(1), s(2)}), s(3), g({s(4)}), g({s(5), s(6)}), s(7)},
      "groups without nesting");
  for (int depth = 1; depth <= 3; depth++) {
    const std::string at = " at depth " + std::to_string(depth);
    requireRoundTrip(
        files, nest(depth, g({s(10), s(11), g({s(12), s(13)}), g({s(14)})})),
        "own strokes before subgroups" + at);
    requireRoundTrip(
        files, nest(depth, g({g({s(12), s(13)}), g({s(14)}), s(10), s(11)})),
        "own strokes after subgroups" + at);
    requireRoundTrip(
        files, nest(depth, g({g({s(12), g({s(13)})}), s(10), g({s(14)})})),
        "own strokes between subgroups" + at);
  }
}

// Merges an ungrouped stroke 15 and a grouped pair {16, 17}, as the Type tool
// adds an ungrouped glyph and a glyph of two strokes, into a group entered at
// `depth` that holds stroke 10 and a subgroup {11, 12}.
void mergeIntoEnteredGroup(Files& files, int depth) {
  const std::string what =
      "merge into a group entered at depth " + std::to_string(depth);
  TVectorImageP image =
      build(files.palette, nest(depth, g({s(10), g({s(11), s(12)})})));
  for (int i = 0; i < depth; i++)
    require(image->enterGroup(indexOf(image, 10)), "enter the group");
  const TVectorImageP glyph  = build(files.palette, {s(15)});
  const TVectorImageP glyphs = build(files.palette, {g({s(16), s(17)})});
  image->mergeImage(std::vector<const TVectorImage*>{glyph.getPointer(),
                                                     glyphs.getPointer()});

  const TVectorImageP wanted = build(
      files.palette,
      nest(depth, g({s(10), s(15), g({s(11), s(12)}), g({s(16), s(17)})})));
  requireStructure(image, wanted, what);
  require(image->isInsideGroup() == depth, what + " left the entered group");
  for (int name : {10, 11, 12, 15, 16, 17})
    require(image->isEnteredGroupStroke(indexOf(image, name)),
            what + " left stroke " + std::to_string(name) +
                " outside the entered group");
  requireStructure(saveAndLoad(files, image), image,
                   what + ", saved and loaded");
  std::cout << "groupstrokeorder-test: " << what << " PASS" << std::endl;
}

// How a stroke is drawn into the entered group
enum class Draw { OverAll, UnderAll, Below };

// A group with the stroke tree `inner`, entered toward stroke `toward`, and
// the tree it must have after stroke 15 is drawn into it. Below puts the new
// stroke under the strokes of style 1, and `unlike` are the strokes it does
// not put it under.
struct DrawCase {
  std::string what;
  Node inner;
  int toward;
  Draw how;
  std::vector<int> unlike;
  Node wanted;
};

// Checks that stroke 15 joins the group entered at `depth` itself, not one of
// its subgroups, and that the drawing keeps its order through a save and a
// load
void drawIntoEnteredGroup(Files& files, int depth, const DrawCase& draw) {
  const std::string at = draw.what + " at depth " + std::to_string(depth);
  TVectorImageP image  = build(files.palette, nest(depth, draw.inner));
  for (int name : draw.unlike)
    image->getStroke(indexOf(image, name))->setStyle(0);
  for (int i = 0; i < depth; i++)
    require(image->enterGroup(indexOf(image, draw.toward)), "enter the group");
  require(image->isInsideGroup() == depth, at + ": the group is not entered");

  TStroke* stroke = makeStroke(15);
  int index       = -1;
  if (draw.how == Draw::Below)
    index = image->addStrokeBelow(stroke, QSet<int>{1});
  else
    index = image->addStroke(stroke, true, draw.how == Draw::UnderAll);
  require(index >= 0 && index < (int)image->getStrokeCount() &&
              indexOf(image, 15) == index,
          at + ": addStroke returned another place than the stroke's");

  requireStructure(image, build(files.palette, nest(depth, draw.wanted)), at);
  require(image->isInsideGroup() == depth, at + " left the entered group");
  require(image->isEnteredGroupStroke(index),
          at + ": the stroke is outside the entered group");
  requireStructure(saveAndLoad(files, image), image, at + ", saved and loaded");
  std::cout << "groupstrokeorder-test: " << at << " PASS" << std::endl;
}

void drawIntoGroupWithSubgroups(Files& files, int depth) {
  const Node sub  = g({s(11), s(12)});
  const Node tail = g({s(13)});
  const Node cut  = g({s(13), s(14), s(16)});
  const std::vector<DrawCase> cases = {
      {"over all, own stroke then subgroup", g({s(10), sub}), 10, Draw::OverAll,
       {}, g({s(10), s(15), sub})},
      {"over all, only subgroups", g({sub, tail}), 11, Draw::OverAll, {},
       g({sub, tail, s(15)})},
      {"over all, subgroup then own stroke", g({sub, s(10)}), 10,
       Draw::OverAll, {}, g({sub, s(10), s(15)})},
      {"under all, own stroke then subgroup", g({s(10), sub}), 10,
       Draw::UnderAll, {}, g({s(15), s(10), sub})},
      {"under all, only subgroups", g({sub, tail}), 11, Draw::UnderAll, {},
       g({s(15), sub, tail})},
      {"below, a subgroup cut in two", g({sub, cut}), 11, Draw::Below, {14},
       g({sub, s(15), cut})},
      {"below, own strokes between subgroups",
       g({g({s(11)}), s(10), s(17), g({s(12)})}), 11, Draw::Below, {},
       g({g({s(11)}), s(15), s(10), s(17), g({s(12)})})},
  };
  for (const DrawCase& draw : cases) drawIntoEnteredGroup(files, depth, draw);
}

// A closed square, painted, with a copy of it on it below everything, as
// Create Colour Art makes one. The copy used to leave the drawing without the
// region, in memory and after a save and a load (BUGS.md M34); the region and
// its paint now come back from the file.
void coincidentCopyRoundTrip(Files& files) {
  const std::string what = "a copy on a painted square";
  TVectorImageP image    = new TVectorImage;
  image->setPalette(files.palette.getPointer());
  auto* square = new TStroke(std::vector<TThickPoint>{
      {0, 0, 1}, {50, 0, 1}, {100, 0, 1}, {100, 50, 1}, {100, 100, 1},
      {50, 100, 1}, {0, 100, 1}, {0, 50, 1}, {0, 0, 1}});
  square->setSelfLoop(true);
  square->setStyle(1);
  image->addStroke(square);
  image->findRegions();
  require(image->fill(TPointD(50, 50), 1) >= 0, what + ": no region to paint");

  auto* copy = new TStroke(*square);
  for (int i = 0; i < copy->getControlPointCount(); i++)
    copy->setControlPoint(
        i, TThickPoint(copy->getControlPoint(i).x, copy->getControlPoint(i).y,
                       0));
  image->addStroke(copy, false, true);
  image->findRegions();
  require(image->getRegionCount() == 1 &&
              image->getRegion(0)->getStyle() == 1,
          what + ": the copy changed the region in memory");

  const TVectorImageP loaded = saveAndLoad(files, image);
  loaded->findRegions();
  require(loaded->getStrokeCount() == 2, what + ": the strokes did not load");
  require(loaded->getRegionCount() == 1 &&
              loaded->getRegion(0)->getStyle() == 1,
          what + ": the region or its paint is gone after a save and a load");
  std::cout << "groupstrokeorder-test: " << what << " PASS" << std::endl;
}

// The same in a drawing that has a group: a stroke added under all took the
// group of the last stroke, so the copy was not in the square's group in memory
// and made a region of its own, while the loader gives every ungrouped stroke
// before the group one group, which made the copy's unpainted region the
// square's. The copy joins the square's group, and the paint comes back from
// the file.
void coincidentCopyWithAGroupRoundTrip(Files& files) {
  const std::string what =
      "a copy on a painted square in a drawing with a group";
  TVectorImageP image = new TVectorImage;
  image->setPalette(files.palette.getPointer());
  auto* square = new TStroke(std::vector<TThickPoint>{
      {0, 0, 1}, {50, 0, 1}, {100, 0, 1}, {100, 50, 1}, {100, 100, 1},
      {50, 100, 1}, {0, 100, 1}, {0, 50, 1}, {0, 0, 1}});
  square->setSelfLoop(true);
  square->setStyle(1);
  image->addStroke(square);
  for (double y : {200.0, 300.0}) {
    auto* line = new TStroke(
        std::vector<TThickPoint>{{0, y, 1}, {50, y, 1}, {100, y, 1}});
    line->setStyle(1);
    image->addStroke(line);
  }
  image->group(1, 2);
  image->findRegions();
  require(image->fill(TPointD(50, 50), 1) >= 0, what + ": no region to paint");

  auto* copy = new TStroke(*square);
  for (int i = 0; i < copy->getControlPointCount(); i++)
    copy->setControlPoint(
        i, TThickPoint(copy->getControlPoint(i).x, copy->getControlPoint(i).y,
                       0));
  image->addStroke(copy, false, true);
  image->findRegions();
  require(image->getRegionCount() == 1 &&
              image->getRegion(0)->getStyle() == 1,
          what + ": the copy changed the region in memory");

  const TVectorImageP loaded = saveAndLoad(files, image);
  loaded->findRegions();
  require(loaded->getStrokeCount() == 4, what + ": the strokes did not load");
  require(loaded->getRegionCount() == 1 &&
              loaded->getRegion(0)->getStyle() == 1,
          what + ": the region or its paint is gone after a save and a load");
  std::cout << "groupstrokeorder-test: " << what << " PASS" << std::endl;
}

// Which strokes share a group, the ghost groups of ungrouped runs included:
// each stroke's depth and, for every two strokes, whether they share a group.
std::string sharedGroups(const TVectorImageP& image) {
  std::ostringstream out;
  const int count = image->getStrokeCount();
  for (int i = 0; i < count; i++) {
    out << image->getStroke(i)->getControlPoint(0).x << ':'
        << image->getGroupDepth(i) << '[';
    for (int j = 0; j < count; j++) out << image->sameGroup(i, j);
    out << "] ";
  }
  return out.str();
}

// The only stroke of a group, taken out between two runs of ungrouped strokes
// and put back, as the undo of a tool does. The runs are one while the stroke
// is out, and the loader gives each its own ghost group, so the stroke put
// back has to part them again: with the runs sharing a group, a line of the
// run after the group cut a square of the run before it, which the saved copy,
// loaded, does not.
void groupPutBackRoundTrip(Files& files) {
  const std::string what = "a group of one stroke put back between two runs";
  TVectorImageP image    = new TVectorImage;
  image->setPalette(files.palette.getPointer());
  auto* square = new TStroke(std::vector<TThickPoint>{
      {0, 0, 1}, {50, 0, 1}, {100, 0, 1}, {100, 50, 1}, {100, 100, 1},
      {50, 100, 1}, {0, 100, 1}, {0, 50, 1}, {0, 0, 1}});
  square->setSelfLoop(true);
  square->setStyle(1);
  image->addStroke(square);
  auto* apart = new TStroke(
      std::vector<TThickPoint>{{10, 200, 1}, {50, 200, 1}, {90, 200, 1}});
  apart->setStyle(1);
  image->addStroke(apart);
  auto* across = new TStroke(
      std::vector<TThickPoint>{{-20, 50, 1}, {50, 50, 1}, {120, 50, 1}});
  across->setStyle(1);
  image->addStroke(across);
  image->group(1, 1);
  image->findRegions();
  require(image->getRegionCount() == 1,
          what + ": a line in another group cut the square");

  VIStroke* kept = cloneVIStroke(image->getVIStroke(1));
  std::unique_ptr<TStroke> removed(image->removeStroke(1));
  image->findRegions();
  require(image->getRegionCount() == 2,
          what + ": the runs of a removed group do not make regions together");
  image->insertStrokeAt(kept, 1);
  image->findRegions();
  require(image->getStrokeCount() == 3 && image->getGroupDepth(1) == 1,
          what + ": the stroke did not go back into its group");
  require(image->getRegionCount() == 1,
          what + ": the runs around the group still make regions together");

  const TVectorImageP loaded = saveAndLoad(files, image);
  loaded->findRegions();
  requireSameText(sharedGroups(image), sharedGroups(loaded),
                  what + ": the drawing is grouped otherwise than its saved "
                         "copy");
  require(loaded->getRegionCount() == image->getRegionCount(),
          what + ": the saved copy makes other regions");
  std::cout << "groupstrokeorder-test: " << what << " PASS" << std::endl;
}

}  // namespace

int main(int argc, char** argv) {
  QCoreApplication application(argc, argv);
  try {
    QTemporaryDir directory;
    require(directory.isValid(), "create a temporary directory");
    const QString stuff = directory.filePath("stuff");
    require(QDir().mkpath(stuff + "/profiles/layouts/rooms/Default"),
            "create isolated settings");
    TEnv::setStuffDir(TFilePath(stuff.toStdWString()));
    TEnv::setApplicationFullName("groupstrokeorder_test");
    TThread::init();
    initImageIo();
    Files files{directory.path()};
    unchangedRoundTrips(files);
    coincidentCopyRoundTrip(files);
    coincidentCopyWithAGroupRoundTrip(files);
    groupPutBackRoundTrip(files);
    for (int depth = 1; depth <= 3; depth++) {
      mergeIntoEnteredGroup(files, depth);
      drawIntoGroupWithSubgroups(files, depth);
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "groupstrokeorder-test: " << error.what() << '\n';
    return 1;
  }
}
