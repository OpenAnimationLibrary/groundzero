// Regression test of TXshSimpleLevel::getFrameForWorker: the vector drawing or
// mesh image a render or script thread reads is a copy of the editor's, and
// no later edit of the editor's image reaches it. A drawing's copy is taken
// under the drawing's lock; a mesh image has no lock, so its copy is not
// covered against an edit that overlaps the copying itself.

#include "toonz/imagemanager.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "tconvert.h"
#include "tenv.h"
#include "texception.h"
#include "tmeshimage.h"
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

constexpr int kLadderRungs = 40;

// The editor's mesh image: a ladder of triangles in one mesh
struct MeshFixture {
  ToonzScene scene;
  TXshSimpleLevel *level = nullptr;
  TMeshImageP live;

  MeshFixture() {
    TProjectManager::instance()->initializeScene(&scene);
    TXshLevel *created = scene.createNewLevel(MESH_XSHLEVEL, L"Mesh");
    require(created && created->getSimpleLevel(), "setup: no mesh level");
    level = created->getSimpleLevel();

    TTextureMeshP mesh(new TTextureMesh);
    for (int rung = 0; rung < kLadderRungs; ++rung) {
      mesh->addVertex(TTextureVertex(RigidPoint(rung * 10, 0)));
      mesh->addVertex(TTextureVertex(RigidPoint(rung * 10, 10)));
    }
    for (int rung = 0; rung + 1 < kLadderRungs; ++rung) {
      const int a = 2 * rung;
      mesh->addFace(a, a + 1, a + 2);
      mesh->addFace(a + 1, a + 3, a + 2);
    }
    live = new TMeshImage;
    live->meshes().push_back(mesh);
    live->setDpi(120, 120);
    level->setFrame(kFrame, TImageP(live.getPointer()));
  }

  // What a render thread asks for
  TMeshImageP copyForWorker() const {
    return TMeshImageP(level->getFrameForWorker(kFrame, ImageManager::none, 0));
  }

  // One step of an editor change the copy must not see: a vertex far outside
  // the mesh's bounds
  void editStep(int step) {
    live->meshes()[0]->addVertex(
        TTextureVertex(RigidPoint(5000 + step, 5000 + step)));
  }
};

// What a reader of a mesh image sees: its sizes, its bounds and the sum of its
// vertices' positions
struct MeshReading {
  size_t meshes = 0;
  int vertices = 0, faces = 0;
  TRectD bounds;
  double dpi = 0, positions = 0;

  explicit MeshReading(const TMeshImageP &image) {
    double dpiY = 0;
    image->getDpi(dpi, dpiY);
    bounds = image->getBBox();
    meshes = image->meshes().size();
    for (const TTextureMeshP &mesh : image->meshes()) {
      vertices += mesh->verticesCount();
      faces += mesh->facesCount();
      for (int v = 0; v < mesh->verticesCount(); ++v)
        positions += mesh->vertex(v).P().x + mesh->vertex(v).P().y;
    }
  }

  bool operator==(const MeshReading &other) const {
    return meshes == other.meshes && vertices == other.vertices &&
           faces == other.faces && bounds == other.bounds &&
           dpi == other.dpi && positions == other.positions;
  }
};

// The copy of a mesh image is an image of its own with meshes of its own and
// what the editor's has, and an edit of the editor's afterwards does not
// reach it.
void testMeshCopyIsSeparate() {
  MeshFixture f;
  require(TMeshImageP(f.level->getFrame(kFrame, false)).getPointer() ==
              f.live.getPointer(),
          "setup: the cached frame is not the editor's mesh image");
  const MeshReading before(f.live);
  require(before.vertices == 2 * kLadderRungs &&
              before.faces == 2 * (kLadderRungs - 1),
          "setup: the fixture's mesh is not the ladder");

  const TMeshImageP copy = f.copyForWorker();
  require(copy, "the worker got no mesh image");
  require(copy.getPointer() != f.live.getPointer(),
          "the worker was given the editor's own mesh image");
  require(copy->meshes().size() == 1 &&
              copy->meshes()[0].getPointer() != f.live->meshes()[0].getPointer(),
          "the copy shares a mesh with the editor's image");
  require(MeshReading(copy) == before,
          "the copy is not the mesh image the editor had");

  f.editStep(0);
  f.live->meshes().push_back(TTextureMeshP(new TTextureMesh));
  f.live->setDpi(300, 300);
  require(!(MeshReading(f.live) == before), "setup: the edit changed nothing");
  require(MeshReading(copy) == before,
          "an edit of the editor's mesh image reached the copy");
}

// A worker that has its copy reads the same mesh image however long the
// editor goes on changing its own, on another thread, in the meantime: the
// worker never reads what the editor writes.
void testCopyHoldsWhileTheEditorEdits() {
  MeshFixture f;
  const MeshReading expected(f.live);
  constexpr int kEditsToOverlap = 3000;

  std::atomic<bool> fetched{false}, finished{false};
  std::atomic<int> edits{0}, readings{0};
  std::string failure;
  std::thread worker([&]() {
    const TMeshImageP copy = f.copyForWorker();
    fetched                = true;
    while (edits < kEditsToOverlap && failure.empty()) {
      if (!(MeshReading(copy) == expected))
        failure = "the worker's mesh image changed while the editor edited";
      ++readings;
    }
    finished = true;
  });

  while (!fetched) QThread::msleep(1);
  for (int step = 0; !finished; ++step) {
    f.editStep(step);
    edits = step + 1;
  }
  worker.join();
  require(failure.empty(), failure);
  require(readings > 0 && edits >= kEditsToOverlap,
          "the editor's edits and the worker's reads did not overlap");
  require(f.live->meshes()[0]->verticesCount() > expected.vertices,
          "setup: the editor did not edit its mesh image");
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
    testMeshCopyIsSeparate();
    testCopyHoldsWhileTheEditorEdits();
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
