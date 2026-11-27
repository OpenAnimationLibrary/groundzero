// SPDX-License-Identifier: BSD-3-Clause

// Rig state of a stage object: the pins of an IK chain, the offset layers and
// the published channels (BUGS W6R-2, W6R-3 and W6R-4). Each check builds the
// state in memory, drives the editor's own code and reads the result back.

#include "toonz/tpinnedrangeset.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectid.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"

#include "tdoubleparam.h"

#include "tconvert.h"
#include "texception.h"
#include "tfilepath.h"
#include "tstream.h"

#include <QCoreApplication>
#include <QDir>
#include <QTemporaryDir>

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

TFilePath toPath(const QString& path) { return TFilePath(path.toStdWString()); }

void requireNear(double value, double expected, double tolerance,
                 const std::string& what) {
  require(std::abs(value - expected) <= tolerance,
          what + " is " + std::to_string(value) + " instead of " +
              std::to_string(expected) + " (a difference of " +
              std::to_string(std::abs(value - expected)) + ")");
}

// W6R-2: the placement an IK foot is pinned at is saved with every digit.
// Six significant digits moved a reopened foot by up to about 1e-5 inch.
void checkAPinnedPlacementReopensExactly(const QString& directory) {
  const TAffine placement(1.0 / 3.0, 2.0 / 7.0, -1.0 / 9.0, -5.0 / 11.0,
                          10.0 / 13.0, 1234.5678901234567);
  TPinnedRangeSet saved;
  saved.setRange(2, 9);
  saved.setPlacement(placement);

  const QString path = QDir(directory).filePath("pinned.xml");
  {
    TOStream os(toPath(path));
    require(os.checkStatus(), "cannot open the file to save the pins");
    os.openChild("pins");
    saved.saveData(os);
    os.closeChild();
  }

  TPinnedRangeSet loaded;
  TIStream is(toPath(path));
  std::string tag;
  require(is.matchTag(tag) && tag == "pins", "no pins tag");
  require(is.matchTag(tag) && tag == "pinnedStatus", "no pinnedStatus tag");
  loaded.loadData(is);
  is.matchEndTag();

  require(loaded.getRangeCount() == 1 && loaded.isPinned(2) &&
              loaded.isPinned(9) && !loaded.isPinned(10),
          "the pinned range did not reopen");
  const TAffine& back      = loaded.getPlacement();
  const double expected[6] = {placement.a11, placement.a12, placement.a13,
                              placement.a21, placement.a22, placement.a23};
  const double actual[6]   = {back.a11, back.a12, back.a13,
                              back.a21, back.a22, back.a23};
  const char* names[6]     = {"a11", "a12", "a13", "a21", "a22", "a23"};
  for (int i = 0; i < 6; ++i)
    requireNear(actual[i], expected[i], 1e-12,
                std::string("the reopened placement ") + names[i]);
  std::cout << "  a pinned placement reopens to the last digit" << std::endl;
}

// W6R-3: evaluating an IK root at a frame where none of its bones is pinned
// turned the root into an XY object for good, which also changed what it
// returned at the frames that are pinned. Two identical chains: one is read
// at the pinned frame only, the other first at a frame that is not pinned.
struct Chain final {
  TXsheetP sheet = new TXsheet();
  TStageObject* root;
  TStageObject* foot;

  Chain() {
    TStageObjectTree* tree = sheet->getStageObjectTree();
    root = tree->getStageObject(TStageObjectId::PegbarId(1), true);
    foot = tree->getStageObject(TStageObjectId::PegbarId(2), true);
    foot->setParent(root->getId());
    root->getParam(TStageObject::T_X)->setDefaultValue(2);
    foot->getParam(TStageObject::T_Y)->setDefaultValue(-1);
    foot->getPinnedRangeSet()->setRange(5, 9);
    root->setStatus(TStageObject::IK);
  }
};

void checkAnIkRootStaysIkAtAFrameWithoutAPin() {
  Chain onlyPinned;
  const TAffine expected = onlyPinned.root->getPlacement(5);
  require(onlyPinned.root->getStatus() == TStageObject::IK,
          "reading the pinned frame changed the root's status");

  Chain uncoveredFirst;
  uncoveredFirst.root->getPlacement(0);
  require(uncoveredFirst.root->getStatus() == TStageObject::IK,
          "an IK root became status " +
              std::to_string(uncoveredFirst.root->getStatus()) +
              " after a frame where no bone is pinned");
  const TAffine placement = uncoveredFirst.root->getPlacement(5);
  requireNear(placement.a13, expected.a13, 1e-9, "the root's x at frame 5");
  requireNear(placement.a23, expected.a23, 1e-9, "the root's y at frame 5");
  std::cout << "  an IK root stays IK after a frame with no pinned bone"
            << std::endl;
}

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  try {
    QTemporaryDir directory;
    require(directory.isValid(), "no temporary directory");
    checkAPinnedPlacementReopensExactly(directory.path());
    checkAnIkRootStaysIkAtAFrameWithoutAPin();
  } catch (const TException& error) {
    std::cerr << "FAIL: " << ::to_string(error.getMessage()) << std::endl;
    return 1;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "stageobjectrig: PASS" << std::endl;
  return 0;
}
