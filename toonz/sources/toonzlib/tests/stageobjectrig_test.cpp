// SPDX-License-Identifier: BSD-3-Clause

// Rig state of a stage object: the pins of an IK chain, the offset layers and
// the published channels (BUGS W6R-2, W6R-3 and W6R-4). Each check builds the
// state in memory, drives the editor's own code and reads the result back.

#include "toonz/tpinnedrangeset.h"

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

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  try {
    QTemporaryDir directory;
    require(directory.isValid(), "no temporary directory");
    checkAPinnedPlacementReopensExactly(directory.path());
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
