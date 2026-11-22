// SPDX-License-Identifier: BSD-3-Clause

// A generator column holds its effect in a TZeraryColumnFx. The column used to
// report that it cannot compute in float, so a 128-bit tile computed through
// it was converted to 16 bits per channel before the effect drew into it, and
// the effect's float result was rounded on the way back. Scene renders don't
// see this: the render tree replaces the column with a clone of its effect.
// This test checks that the column takes its effect's float capability, both
// when the effect is set and when a saved scene loads, that a 128-bit tile
// computed through it keeps the effect's float values, and that 32 and 64-bit
// tiles and scene renders are the same as before.

#include "tbasefx.h"
#include "tenv.h"
#include "texception.h"
#include "tfilepath.h"
#include "tfx.h"
#include "tpixelutils.h"
#include "trasterfx.h"
#include "trenderer.h"
#include "tthread.h"
#include "tconvert.h"
#include "toonz/fxdag.h"
#include "toonz/preferences.h"
#include "toonz/scenefx.h"
#include "toonz/tcolumnfx.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/txsheet.h"
#include "toonz/txshzeraryfxcolumn.h"

#include <QCoreApplication>
#include <QDir>
#include <QTemporaryDir>

#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

// None of these values is a multiple of 1/65535, so a 16-bit round trip
// changes each of them.
const TPixelF cProbeColor(0.1f, 0.2f, 0.3f, 1.0f);

// A float generator that fills its tile with one color
class FloatProbeFx final : public TBaseZeraryFx {
  FX_DECLARATION(FloatProbeFx)

public:
  FloatProbeFx() { enableComputeInFloat(true); }

  bool canHandle(const TRenderSettings&, double) override { return true; }

  bool doGetBBox(double, TRectD& box, const TRenderSettings&) override {
    box = TConsts::infiniteRectD;
    return true;
  }

  void doCompute(TTile& tile, double, const TRenderSettings&) override {
    if (TRasterFP rasF = tile.getRaster())
      rasF->fill(cProbeColor);
    else if (TRaster64P ras64 = tile.getRaster())
      ras64->fill(toPixel64(cProbeColor));
    else if (TRaster32P ras32 = tile.getRaster())
      ras32->fill(toPixel32(cProbeColor));
    else
      throw TException("FloatProbeFx: unsupported pixel type");
  }
};

FX_IDENTIFIER(FloatProbeFx, "floatProbeFx")

// Computes fx on a 4x4 tile of the given depth, as a render task does
TRasterP render(TRasterFx* fx, int bpp) {
  TRenderer renderer;
  unsigned long renderId = TRenderer::buildRenderId();
  renderer.install(renderId);
  renderer.declareRenderStart(renderId);
  renderer.declareFrameStart(0);

  TRenderSettings info;
  info.m_bpp = bpp;
  TRasterP ras;
  if (bpp == 128)
    ras = TRasterFP(4, 4);
  else if (bpp == 64)
    ras = TRaster64P(4, 4);
  else
    ras = TRaster32P(4, 4);
  ras->clear();
  TTile tile(ras, TPointD(-2, -2));
  fx->compute(tile, 0, info);

  renderer.declareFrameEnd(0);
  renderer.declareRenderEnd(renderId);
  renderer.uninstall();
  return tile.getRaster();
}

bool samePixels(const TRasterP& a, const TRasterP& b) {
  if (a->getSize() != b->getSize() || a->getPixelSize() != b->getPixelSize())
    return false;
  a->lock();
  b->lock();
  bool same = true;
  for (int y = 0; same && y < a->getLy(); ++y)
    same = std::memcmp(a->getRawData(0, y), b->getRawData(0, y),
                       a->getLx() * a->getPixelSize()) == 0;
  b->unlock();
  a->unlock();
  return same;
}

std::string describe(const TRasterP& ras) {
  TRasterFP rasF = ras;
  if (!rasF)
    return "a raster of " + std::to_string(ras->getPixelSize()) +
           " bytes per pixel";
  const TPixelF pix = rasF->pixels(0)[0];
  return "(" + std::to_string(pix.r) + ", " + std::to_string(pix.g) + ", " +
         std::to_string(pix.b) + ", " + std::to_string(pix.m) + ")";
}

// The column's float tile is the effect's own float result
void requireExactFloat(TZeraryColumnFx* column, const std::string& when) {
  require(column->canComputeInFloat(),
          when + ": the column does not report its effect's float capability");
  TRasterFP rasF    = render(column, 128);
  const TPixelF pix = rasF->pixels(0)[0];
  require(pix.r == cProbeColor.r && pix.g == cProbeColor.g &&
              pix.b == cProbeColor.b && pix.m == cProbeColor.m,
          when + ": a 128-bit tile computed through the column gives " +
              describe(rasF) + " instead of the effect's " +
              describe(render(column->getZeraryFx(), 128)));
}

// 32 and 64-bit tiles computed through the column are the effect's own
void requireIntegerDepthsUnchanged(TZeraryColumnFx* column) {
  for (int bpp : {32, 64})
    require(samePixels(render(column, bpp), render(column->getZeraryFx(), bpp)),
            std::to_string(bpp) +
                "-bit tiles computed through the column differ from the "
                "effect's");
}

TXshZeraryFxColumn* addProbeColumn(ToonzScene& scene) {
  auto* column = new TXshZeraryFxColumn(1);
  column->getZeraryColumnFx()->setZeraryFx(new FloatProbeFx);
  TXsheet* xsh = scene.getXsheet();
  xsh->insertColumn(0, column);
  xsh->getFxDag()->addToXsheet(column->getZeraryColumnFx());
  xsh->updateFrameCount();
  return column;
}

// A scene render replaces the column with a clone of the effect, so its
// 128-bit output is the effect's float color, before and after the change
void requireSceneRenderFloat(ToonzScene& scene, const std::string& when) {
  TFxP sceneFx = buildSceneFx(&scene, 0, 1, false);
  require(sceneFx.getPointer(), when + ": the scene builds no FX tree");
  TRasterFP rasF = render(dynamic_cast<TRasterFx*>(sceneFx.getPointer()), 128);
  const TPixelF pix = rasF->pixels(0)[0];
  require(pix.r == cProbeColor.r && pix.g == cProbeColor.g &&
              pix.b == cProbeColor.b && pix.m == cProbeColor.m,
          when + ": the scene render gives " + describe(rasF));
}

void run(const QString& dir) {
  ToonzScene scene;
  TProjectManager::instance()->initializeScene(&scene);
  TXshZeraryFxColumn* column = addProbeColumn(scene);

  requireExactFloat(column->getZeraryColumnFx(), "set effect");
  requireIntegerDepthsUnchanged(column->getZeraryColumnFx());
  requireSceneRenderFloat(scene, "set effect");
  std::cout << "  effect set on the column: float tile kept" << std::endl;

  const TFilePath path(QDir(dir).filePath("probe.tnz").toStdWString());
  scene.saveCopy(path);
  ToonzScene loaded;
  loaded.loadTnzFile(path);
  auto* loadedColumn =
      dynamic_cast<TXshZeraryFxColumn*>(loaded.getXsheet()->getColumn(0));
  require(loadedColumn && dynamic_cast<FloatProbeFx*>(
                              loadedColumn->getZeraryColumnFx()->getZeraryFx()),
          "the saved scene lost its generator column");
  requireExactFloat(loadedColumn->getZeraryColumnFx(), "loaded scene");
  requireIntegerDepthsUnchanged(loadedColumn->getZeraryColumnFx());
  requireSceneRenderFloat(loaded, "loaded scene");
  std::cout << "  column loaded from a scene: float tile kept" << std::endl;
}

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  try {
    TThread::init();
    QTemporaryDir storage;
    require(storage.isValid(), "cannot create a temporary directory");
    const QString stuff = QDir(storage.path()).filePath("stuff");
    require(
        QDir().mkpath(QDir(stuff).filePath("profiles/layouts/rooms/Default")),
        "cannot create the stuff directory");
    TEnv::setStuffDir(TFilePath(stuff.toStdWString()));
    Preferences::instance()->setValue(compressSceneFiles, false);
    run(storage.path());
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  } catch (const TException& error) {
    std::cerr << "FAIL: " << ::to_string(error.getMessage()) << std::endl;
    return 1;
  }
  std::cout << "zerarycolumnfloat: PASS" << std::endl;
  return 0;
}
