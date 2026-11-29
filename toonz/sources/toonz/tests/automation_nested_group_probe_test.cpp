#include "automation.h"
#include "automation_vector_groups.h"
#include "automation_vector_regions.h"

#include "tpalette.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"

#include <QElapsedTimer>

#include <iostream>
#include <stdexcept>
#include <vector>

// Probes of w5-nested-groups (slice NG-0): what the native group calls and
// the PLI round trip do with nested groups. Each probe states its finding as
// a requirement, so a native change that contradicts the contract fails.
namespace GroundzeroAutomation {
namespace {

using DrawingCommon::groupStructure;
using DrawingCommon::groupTreeIssues;

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

void report(const char* probe, const QString& text) {
  if (qEnvironmentVariableIsSet("GROUNDZERO_VECTOR_PROBES"))
    std::cerr << "probe " << probe << ": " << text.toStdString() << '\n';
}

TVectorImageP strokes(int count) {
  TVectorImageP image = new TVectorImage();
  auto* palette       = new TPalette();
  image->setPalette(palette);
  for (int index = 0; index < count; ++index) {
    const double x = index * 10;
    auto* stroke   = new TStroke(
        std::vector<TThickPoint>{{x, 0, 1}, {x + 2, 3, 1}, {x + 4, 0, 1}});
    stroke->setStyle(1);
    image->addStroke(stroke);
  }
  return image;
}

std::vector<int> depths(const TVectorImageP& image) {
  std::vector<int> result;
  for (UINT index = 0; index < image->getStrokeCount(); ++index)
    result.push_back(image->getGroupDepth(index));
  return result;
}

std::vector<int> ids(const TVectorImageP& image) {
  std::vector<int> result;
  for (UINT index = 0; index < image->getStrokeCount(); ++index)
    result.push_back(image->getStroke(index)->getId());
  return result;
}

// Where each stroke starts, rounded: the stroke order as the geometry shows
// it (the canonical step gives decoded strokes their places' native ids).
std::vector<int> places(const TVectorImageP& image) {
  std::vector<int> result;
  for (UINT index = 0; index < image->getStrokeCount(); ++index)
    result.push_back(qRound(image->getStroke(index)->getControlPoint(0).x));
  return result;
}

TVectorImageP reopened(Context& context, const TVectorImageP& image) {
  return VectorBase::canonicalVector(context, image, image->getPalette(),
                                     TFrameId(1))
      .image;
}

int indexOf(const TVectorImageP& image, int id) {
  for (UINT index = 0; index < image->getStrokeCount(); ++index)
    if (image->getStroke(index)->getId() == id) return int(index);
  throw std::runtime_error("probe: a stroke disappeared");
}

// P-NG-1: the editor's Group inside an entered group makes a new root
// group, and its Ungroup on a subgroup removes the root group from it.
void probeEnteredGroupCalls() {
  auto image = strokes(4);
  image->group(0, 4);
  const auto before = ids(image);
  require(image->enterGroup(0) && image->isInsideGroup() == 1,
          "P-NG-1: could not enter the fixture group");
  image->group(1, 2);
  const int first = indexOf(image, before[0]);
  const int moved = indexOf(image, before[1]);
  require(image->getGroupDepth(moved) == 2 &&
              image->getCommonGroupDepth(first, moved) == 0,
          "P-NG-1: native group inside an entered group must make a new "
          "root group (its strokes leave the entered group)");
  require(image->isInsideGroup() == 1 && !image->isEnteredGroupStroke(moved),
          "P-NG-1: the entered context keeps pointing at the old group");
  auto other = strokes(4);
  other->group(1, 2);
  other->group(0, 4);
  int sub = 0;
  while (other->getGroupDepth(sub) != 2) ++sub;
  other->enterGroup(sub);
  other->enterGroup(sub);
  require(other->isInsideGroup() == 2, "P-NG-1: could not enter the subgroup");
  const int removed = other->ungroup(sub);
  require(removed == int(other->getStrokeCount()) - sub &&
              other->getGroupDepth(sub) == 1 && other->getGroupDepth(0) == 1 &&
              other->getCommonGroupDepth(0, sub) == 0 &&
              other->isInsideGroup() == 0,
          "P-NG-1: native ungroup on a subgroup must remove the root group "
          "from it onwards and reset the context");
  report("P-NG-1", QString("group makes a new root; ungroup of the subgroup "
                           "removes the root from %1 strokes")
                       .arg(removed));
}

// P-NG-2: canMoveStrokes refuses the editor's move of a subgroup out of its
// entered parent, which used to split the parent. A parent an older editor
// split that way (the stroke outside it between its halves) is reported,
// and reopens as two groups.
void probeSplitParent(Context& context) {
  auto image = strokes(5);
  image->group(1, 2);
  image->group(0, 3);
  require(!image->canMoveStrokes(1, 2, 4),
          "P-NG-2: canMoveStrokes admits the move that splits the parent");
  VIStroke* outside = cloneVIStroke(image->getVIStroke(3));
  delete image->removeStroke(3, false);
  image->insertStrokeAt(outside, 1, false);
  const auto structure = groupStructure(image);
  require(groupTreeIssues(image, structure).splitGroup,
          "P-NG-2: the split parent is not reported");
  const auto back  = reopened(context, image);
  const auto again = groupStructure(back);
  require(back->getCommonGroupDepth(0, 2) == 0 && again.groups.size() == 3,
          "P-NG-2: a split parent must reopen as two root groups");
  require(!groupTreeIssues(back, again).splitGroup,
          "P-NG-2: the reopened drawing is not split any more");
  report("P-NG-2", "split parent reopens as two root groups");
}

// P-NG-6: a single-child chain 16 deep reopens as it is. A group whose own
// strokes are interleaved with a subgroup cannot be made here: native
// group() rearranges it away, canMoveStrokes refuses the move that would
// make it, and moveStrokes without that check changes nothing (it used to
// never return, BUGS.md M35). A split group is P-NG-2.
void probeCanonicalForm(Context& context) {
  auto chain = strokes(1);
  for (int depth = 0; depth < 16; ++depth) chain->group(0, 1);
  require(depths(reopened(context, chain)) == std::vector<int>{16},
          "P-NG-6: a single-child chain must reopen 16 deep");
  auto image = strokes(5);
  image->group(3, 2);
  image->group(0, 5);
  require(!image->canMoveStrokes(3, 2, 2),
          "P-NG-6: canMoveStrokes must refuse a move that interleaves a "
          "group's own strokes with its subgroup");
  report("P-NG-6", "16-deep chain kept; interleaving move refused natively");
}

QJsonObject probeDrawing(Context& context, Document& document, int strokes) {
  const auto level = executeScene(context, "level.create",
                                  {{"document_id", document.id},
                                   {"name", QString("Worst %1").arg(strokes)},
                                   {"format", "vector"}})
                         .toObject();
  const QJsonObject target{
      {"document_id", document.id},
      {"level_id", level.value("level_id")},
      {"drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}}}};
  auto create = target;
  create.insert("format", "vector");
  executeDrawing(context, "drawing.create", create);
  TVectorImageP image = document.level(level.value("level_id").toString())
                            ->getSimpleLevel()
                            ->getFrame(TFrameId(1), false);
  for (int index = 0; index < strokes; ++index) {
    const double x = (index % 64) * 10, y = (index / 64) * 10;
    auto* stroke = new TStroke(std::vector<TThickPoint>{
        {x, y, 1}, {x + 2, y + 3, 1}, {x + 4, y, 1}});
    stroke->setStyle(1);
    image->addStroke(stroke);
  }
  for (int depth = 0; depth < 7; ++depth)
    image->group(depth, strokes - depth);
  return target;
}

// P-NG-10: the worst write, a create at parent_depth 7 in a drawing 8 deep
// (15 native calls and every check), at growing stroke counts; the
// contract's budget is 2 s at 4096 strokes. A count stops the ladder once a
// write passes 20 s.
void probeWorstWrite(Context& context) {
  auto& document = context.addDocument(std::make_unique<ToonzScene>());
  for (int strokes : {256, 1024, 2048, 4096}) {
    QElapsedTimer timer;
    timer.start();
    auto params = probeDrawing(context, document, strokes);
    const qint64 built = timer.restart();
    params.insert("sharing", "all_exposures");
    params.insert("first_index", 6);
    params.insert("count", 2);
    params.insert("parent_depth", 7);
    executeDrawing(context, "vector.group.create", params);
    const qint64 elapsed = timer.elapsed();
    report("P-NG-10", QString("%1 strokes: fixture %2 ms, write %3 ms")
                          .arg(strokes)
                          .arg(built)
                          .arg(elapsed));
    if (elapsed > 20000) break;
  }
  context.removeDocument(document.id);
}

}  // namespace

void runAutomationNestedGroupProbeTests(Context& context) {
  probeEnteredGroupCalls();
  probeSplitParent(context);
  probeCanonicalForm(context);
  probeWorstWrite(context);
}

}  // namespace GroundzeroAutomation
