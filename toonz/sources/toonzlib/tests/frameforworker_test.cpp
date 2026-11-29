// Regression test of the images a worker thread reads. The vector drawing or
// mesh image a render or script thread asks for with
// TXshSimpleLevel::getFrameForWorker is a copy of the editor's, and no later
// edit of the editor's image reaches it. A drawing's copy is taken under the
// drawing's lock; a mesh image has no lock, so its copy is not covered against
// an edit that overlaps the copying itself. The raster image the GUI thread
// copies with TXshSimpleLevel::getFullsampledFrameCopy before it hands it to a
// worker is a copy that later painting on the editor's raster does not reach.
// The frame table the icon worker reads while the editor renumbers, inserts and
// erases frames is never seen half built.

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
#include "traster.h"
#include "trasterimage.h"
#include "tstroke.h"
#include "ttoonzimage.h"
#include "tvectorimage.h"

#include <QCoreApplication>
#include <QDir>
#include <QMutexLocker>
#include <QTemporaryDir>
#include <QThread>

#include <atomic>
#include <cstdint>
#include <cstring>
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
              copy->meshes()[0].getPointer() !=
                  f.live->meshes()[0].getPointer(),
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

constexpr int kSide = 64;
constexpr UCHAR kDrawn = 0x11;

TRasterP rasterOf(const TImageP &image) {
  if (TRasterImageP full = image) return full->getRaster();
  if (TToonzImageP toonz = image) return toonz->getRaster();
  throw std::runtime_error("setup: the image is not a raster image");
}

// The bytes of the raster, for what a reader sees of it
uint64_t checksum(const TImageP &image) {
  const TRasterP raster = rasterOf(image);
  raster->lock();
  const UCHAR *bytes = raster->getRawData();
  const size_t size =
      size_t(raster->getWrap()) * raster->getLy() * raster->getPixelSize();
  uint64_t hash = 1469598103934665603ULL;
  for (size_t at = 0; at < size; ++at)
    hash = (hash ^ bytes[at]) * 1099511628211ULL;
  raster->unlock();
  return hash;
}

// What the editor does to its raster: paints all of it with a value
void paint(const TImageP &image, UCHAR value) {
  const TRasterP raster = rasterOf(image);
  raster->lock();
  std::memset(raster->getRawData(), value,
              size_t(raster->getWrap()) * raster->getLy() *
                  raster->getPixelSize());
  raster->unlock();
}

// The editor's raster level, as a full-color or a Toonz raster level
struct RasterFixture {
  ToonzScene scene;
  TXshSimpleLevel *level = nullptr;
  TImageP live;

  explicit RasterFixture(int levelType) {
    TProjectManager::instance()->initializeScene(&scene);
    TXshLevel *created = scene.createNewLevel(
        levelType, L"Raster", TDimension(kSide, kSide), 120);
    require(created && created->getSimpleLevel(), "setup: no raster level");
    level = created->getSimpleLevel();
    if (levelType == TZP_XSHLEVEL)
      live = TToonzImageP(TRasterCM32P(kSide, kSide),
                          TRect(0, 0, kSide - 1, kSide - 1));
    else
      live = TRasterImageP(TRaster32P(kSide, kSide));
    paint(live, kDrawn);
    level->setFrame(kFrame, live);
  }

  // What the GUI thread takes for a worker
  TImageP copyForWorker() const {
    return level->getFullsampledFrameCopy(kFrame,
                                          ImageManager::dontPutInCache);
  }
};

// The copy of a raster image has a raster of its own with what the editor's
// had, and painting on the editor's raster afterwards does not reach it.
void testRasterCopyIsSeparate(int levelType) {
  RasterFixture f(levelType);
  require(f.level->getFullsampledFrame(kFrame, ImageManager::dontPutInCache)
                  .getPointer() == f.live.getPointer(),
          "setup: the cached frame is not the editor's image");
  const uint64_t before = checksum(f.live);

  const TImageP copy = f.copyForWorker();
  require(copy, "the worker got no image");
  require(copy.getPointer() != f.live.getPointer() &&
              rasterOf(copy).getPointer() != rasterOf(f.live).getPointer(),
          "the worker was given the editor's own image");
  require(rasterOf(copy)->getSize() == rasterOf(f.live)->getSize() &&
              checksum(copy) == before,
          "the copy is not the image the editor had");

  paint(f.live, 0x77);
  require(checksum(f.live) != before, "setup: painting changed nothing");
  require(checksum(copy) == before,
          "painting on the editor's image reached the copy");
}

// A worker that has its copy reads the same pixels however long the editor
// goes on painting on its own raster, on another thread, in the meantime.
void testRasterCopyHoldsWhileTheEditorPaints(int levelType) {
  RasterFixture f(levelType);
  const uint64_t expected = checksum(f.live);
  const TImageP copy      = f.copyForWorker();
  constexpr int kStrokesToOverlap = 3000;

  std::atomic<bool> finished{false};
  std::atomic<int> strokes{0}, readings{0};
  std::string failure;
  std::thread worker([&]() {
    while (strokes < kStrokesToOverlap && failure.empty()) {
      if (checksum(copy) != expected)
        failure = "the worker's image changed while the editor painted";
      ++readings;
    }
    finished = true;
  });

  for (int stroke = 0; !finished; ++stroke) {
    paint(f.live, UCHAR(0x20 + stroke % 200));
    strokes = stroke + 1;
  }
  worker.join();
  require(failure.empty(), failure);
  require(readings > 0 && strokes >= kStrokesToOverlap,
          "the editor's painting and the worker's reads did not overlap");
  require(checksum(f.live) != expected, "setup: the editor did not paint");
}

constexpr int kTableDrawings = 100;
constexpr int kTableSteps    = 600;
constexpr int kLowBase       = 11;
constexpr int kHighBase      = 201;
constexpr int kExtraNumber   = 1000;

std::vector<TFrameId> numbering(int base) {
  std::vector<TFrameId> fids;
  for (int index = 0; index < kTableDrawings; ++index)
    fids.push_back(TFrameId(base + index));
  return fids;
}

// What a reader of the frame table finds wrong with it, or nothing. The editor
// holds the drawings numbered from kLowBase or from kHighBase and, for part of
// each step, one more at kExtraNumber, so a table of any other size, or of two
// numberings, is one that a reader saw while it was being changed.
std::string inspectFrameTable(const TXshSimpleLevel* level) {
  const std::vector<TFrameId> fids = level->getFids();
  const int count                  = int(fids.size());
  if (count != kTableDrawings && count != kTableDrawings + 1)
    return "the worker read a table of " + std::to_string(count) + " frames";
  const int first = fids[0].getNumber();
  if (first != kLowBase && first != kHighBase)
    return "the worker read a table that starts at " + std::to_string(first);
  for (int index = 0; index < kTableDrawings; ++index)
    if (fids[index].getNumber() != first + index)
      return "the worker read a table that is not one numbering";
  if (count > kTableDrawings &&
      fids[kTableDrawings].getNumber() != kExtraNumber)
    return "the worker read a table with a stray frame";

  const int counted = level->getFrameCount();
  if (counted != kTableDrawings && counted != kTableDrawings + 1)
    return "the worker counted " + std::to_string(counted) + " frames";
  const int last = level->index2fid(kTableDrawings - 1).getNumber();
  if (last != kLowBase + kTableDrawings - 1 &&
      last != kHighBase + kTableDrawings - 1)
    return "the worker read a last drawing of " + std::to_string(last);
  const TFrameId extra(kExtraNumber);
  if (level->guessIndex(extra) < kTableDrawings)
    return "the worker guessed an index inside the table";
  const int status = level->getFrameStatus(extra);
  if (status != TXshSimpleLevel::Normal && status != TXshSimpleLevel::Scanned)
    return "the worker read a frame status that was never set";
  return level->getImageId(extra).empty() ? "the worker got no image id" : "";
}

// The editor renumbers the level between two numberings, adds a drawing, marks
// it and erases it again, on this thread, while a worker thread reads the
// table.
void testFrameTableUnderEdit() {
  ToonzScene scene;
  TProjectManager::instance()->initializeScene(&scene);
  TXshLevel* created = scene.createNewLevel(PLI_XSHLEVEL, L"Table");
  require(created && created->getSimpleLevel(), "setup: no vector level");
  TXshSimpleLevel* level = created->getSimpleLevel();

  const std::vector<TFrameId> low  = numbering(kLowBase);
  const std::vector<TFrameId> high = numbering(kHighBase);
  for (const TFrameId& fid : low) level->setFrame(fid, new TVectorImage);

  std::atomic<bool> editing{true}, failed{false};
  std::atomic<int> readings{0};
  std::string failure;
  std::thread worker([&]() {
    while (editing) {
      failure = inspectFrameTable(level);
      if (!failure.empty()) {
        failed = true;
        return;
      }
      ++readings;
    }
  });

  const TFrameId extra(kExtraNumber);
  while (readings == 0 && !failed) QThread::msleep(1);
  for (int step = 0; step < kTableSteps && !failed; ++step) {
    level->renumber(step % 2 == 0 ? high : low);
    level->setFrame(extra, new TVectorImage);
    level->setFrameStatus(extra, TXshSimpleLevel::Scanned);
    level->setFrameStatus(extra, TXshSimpleLevel::Normal);
    level->eraseFrame(extra);
  }
  editing = false;
  worker.join();
  require(failure.empty(), failure);
  require(readings > 0, "the worker did not read the table");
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
    for (const int levelType : {OVL_XSHLEVEL, TZP_XSHLEVEL}) {
      testRasterCopyIsSeparate(levelType);
      testRasterCopyHoldsWhileTheEditorPaints(levelType);
    }
    testFrameTableUnderEdit();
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
