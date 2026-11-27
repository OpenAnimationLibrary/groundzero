// SPDX-License-Identifier: BSD-3-Clause

// The PLI writer stores the control points of a stroke on a grid. It used to
// cut the first point toward zero and to round the steps between the others
// from the unrounded points, so a point a hair inside a grid line (for example
// -1.9999999 steps, which is what a deformer's Newton inversion gives) was
// stored one step away, and the error added up along the chain (W6D-1). Every
// point is now stored on its nearest grid point. The test writes a stroke whose
// points lie 1e-9 inside whole units, in all four quadrants, and reads it back:
// each point must come back on its whole unit.

#include "tenv.h"
#include "texception.h"
#include "tlevel_io.h"
#include "tnzimage.h"
#include "tpalette.h"
#include "tstroke.h"
#include "tthread.h"
#include "tvectorimage.h"

#include <QCoreApplication>
#include <QDir>
#include <QTemporaryDir>

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

TVectorImageP imageWith(const std::vector<TThickPoint>& points) {
  TVectorImageP image = new TVectorImage;
  image->setPalette(new TPalette);
  TStroke* stroke = new TStroke(points);
  stroke->setStyle(1);
  image->addStroke(stroke);
  return image;
}

TVectorImageP roundTrip(TVectorImageP image, const QString& path) {
  {
    TLevelWriterP writer{TFilePath(path)};
    writer->getFrameWriter(TFrameId(1))->save(image);
  }
  TLevelReaderP reader{TFilePath(path)};
  reader->loadInfo();
  return reader->getFrameReader(TFrameId(1))->load();
}

std::vector<TThickPoint> controlPointsOf(const TVectorImageP& image) {
  std::vector<TThickPoint> points;
  image->getStroke(0)->getControlPoints(points);
  return points;
}

void requireSamePoints(const std::vector<TThickPoint>& actual,
                       const std::vector<TThickPoint>& expected,
                       const std::string& what) {
  require(actual.size() == expected.size(),
          what + ": " + std::to_string(actual.size()) +
              " control points, not " + std::to_string(expected.size()));
  for (size_t i = 0; i < expected.size(); ++i) {
    require(std::abs(actual[i].x - expected[i].x) <= 1e-12 &&
                std::abs(actual[i].y - expected[i].y) <= 1e-12,
            what + ": point " + std::to_string(i) + " is (" +
                std::to_string(actual[i].x) + ", " +
                std::to_string(actual[i].y) + ") instead of (" +
                std::to_string(expected[i].x) + ", " +
                std::to_string(expected[i].y) + ")");
  }
}

void checkPointsJustInsideAGridLineAreStoredOnIt(const QString& directory) {
  const double inside                  = 1e-9;
  const std::vector<TThickPoint> drawn = {
      {-4 + inside, 4 - inside, 2}, {-1 + inside, 6, 2},
      {2 - inside, -3 + inside, 2}, {5, 1 - inside, 2},
      {8 - inside, -inside, 2},
  };
  const std::vector<TThickPoint> whole = {
      {-4, 4, 2}, {-1, 6, 2}, {2, -3, 2}, {5, 1, 2}, {8, 0, 2},
  };
  const TVectorImageP first =
      roundTrip(imageWith(drawn), QDir(directory).filePath("first.pli"));
  requireSamePoints(controlPointsOf(first), whole, "the saved stroke");
  std::cout << "  points just inside a grid line are stored on it" << std::endl;
}

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  try {
    QTemporaryDir directory;
    require(directory.isValid(), "no temporary directory");
    const QString stuff = QDir(directory.path()).filePath("stuff");
    require(QDir().mkpath(stuff + "/profiles/layouts/rooms/Default"),
            "no stuff folder");
    TEnv::setStuffDir(TFilePath(stuff.toStdWString()));
    TEnv::setApplicationFullName("pli_stroke_grid_test");
    TThread::init();
    initImageIo();
    checkPointsJustInsideAGridLineAreStoredOnIt(directory.path());
  } catch (const TException& error) {
    std::cerr << QString::fromStdWString(error.getMessage()).toStdString()
              << std::endl;
    return 1;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "pli_stroke_grid: PASS" << std::endl;
  return 0;
}
