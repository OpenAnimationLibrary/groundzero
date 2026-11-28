// Regression test of TXshSimpleLevel::getFrameForWorker: the vector drawing a
// render or script thread reads is a copy of the editor's, taken under the
// drawing's lock, and no later edit of the editor's drawing reaches it.

#include "toonz/imagemanager.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "tconvert.h"
#include "tenv.h"
#include "texception.h"
#include "tpalette.h"
#include "tstroke.h"
#include "tvectorimage.h"

#include <QCoreApplication>
#include <QDir>
#include <QMutexLocker>
#include <QTemporaryDir>
#include <QThread>

#include <atomic>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int kStrokes = 12;
const TFrameId kFrame(1);

void require(bool condition, const std::string &message) {
  if (!condition) throw std::runtime_error(message);
}

struct Fixture {
  ToonzScene scene;
  TXshSimpleLevel *level = nullptr;
  TVectorImageP live;

  Fixture() {
    TProjectManager::instance()->initializeScene(&scene);
    TXshLevel *created = scene.createNewLevel(PLI_XSHLEVEL, L"Drawing");
    require(created && created->getSimpleLevel(), "setup: no vector level");
    level = created->getSimpleLevel();
    live  = new TVectorImage();
    for (int index = 0; index < kStrokes; ++index) addStroke(index);
    live->setPalette(level->getPalette());
    level->setFrame(kFrame, TImageP(live.getPointer()));
  }

  void addStroke(int index) {
    const double x = index * 25;
    std::vector<TThickPoint> points{{x, 0, 1},       {x + 20, 0, 1},
                                    {x + 40, 0, 1},  {x + 40, 20, 1},
                                    {x + 40, 40, 1}, {x + 20, 40, 1},
                                    {x, 40, 1},      {x, 20, 1},
                                    {x, 0, 1}};
    auto *stroke = new TStroke(points);
    stroke->setSelfLoop(true);
    stroke->setStyle(1 + index % 2);
    live->addStroke(stroke);
  }

  // What a render thread asks for
  TVectorImageP copyForWorker() const {
    return TVectorImageP(level->getFrameForWorker(
        kFrame, ImageManager::dontPutInCache, 1));
  }
};

// The copy is a drawing of its own with the strokes the editor's has, and a
// stroke the editor adds afterwards does not reach it.
void testCopyIsSeparate() {
  Fixture f;
  require(TVectorImageP(f.level->getFrame(kFrame, false)).getPointer() ==
              f.live.getPointer(),
          "setup: the cached frame is not the editor's drawing");

  const TVectorImageP copy = f.copyForWorker();
  require(copy, "the worker got no drawing");
  require(copy.getPointer() != f.live.getPointer(),
          "the worker was given the editor's own drawing");
  require(int(copy->getStrokeCount()) == kStrokes,
          "the copy does not have the editor's strokes");
  for (int index = 0; index < kStrokes; ++index)
    require(copy->getStroke(index)->getStyle() == 1 + index % 2,
            "a stroke of the copy lost its style");
  require(copy->getRegionCount() > 0, "the copy has no regions to draw");

  f.addStroke(kStrokes);
  delete f.live->removeStroke(0);
  require(int(copy->getStrokeCount()) == kStrokes,
          "an edit of the editor's drawing reached the copy");
}

// A worker that asks for the drawing while an editor operation holds its lock
// waits for it, and then gets the drawing the operation left: never a state
// between two of its steps.
void testCopyWaitsForTheDrawingsLock() {
  Fixture f;
  const int removed = kStrokes / 2;
  std::atomic<bool> asking{false}, answered{false};
  TVectorImageP copy;
  std::thread worker([&]() {
    asking = true;
    copy   = f.copyForWorker();
    answered = true;
  });

  {
    QMutexLocker editing(f.live->getMutex());
    while (!asking) QThread::msleep(1);
    QThread::msleep(300);
    require(!answered,
            "the worker copied the drawing while an edit held its lock");
    for (int step = 0; step < removed; ++step)
      delete f.live->removeStroke(0);
  }
  worker.join();
  require(copy, "the worker got no drawing");
  require(int(copy->getStrokeCount()) == kStrokes - removed,
          "the copy is not the drawing the edit left");
}

}  // namespace

int main(int argc, char *argv[]) {
  QCoreApplication app(argc, argv);
  try {
    QTemporaryDir dir;
    require(dir.isValid(), "no temporary directory");
    // The scenes need a stuff folder: an empty one gives the defaults
    QString stuffPath = QDir(dir.path()).filePath("stuff");
    QDir().mkpath(QDir(stuffPath).filePath("profiles/layouts/rooms/Default"));
    TEnv::setStuffDir(TFilePath(stuffPath));

    testCopyIsSeparate();
    testCopyWaitsForTheDrawingsLock();
  } catch (const TException &e) {
    std::cerr << "frameforworker_test: " << ::to_string(e.getMessage())
              << std::endl;
    return 1;
  } catch (const std::exception &e) {
    std::cerr << "frameforworker_test: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "ok: frame for worker" << std::endl;
  return 0;
}
