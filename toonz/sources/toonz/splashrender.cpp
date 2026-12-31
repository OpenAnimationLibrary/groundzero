// SPDX-License-Identifier: BSD-3-Clause
#include "splashimage.h"

#include "toonz/scenefx.h"
#include "toonz/sceneproperties.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonzqt/gutil.h"
#include "tfxutil.h"
#include "toutputproperties.h"
#include "trenderer.h"
#include "trop.h"

#include <QEventLoop>
#include <QImage>
#include <QtCore/qscopeguard.h>

namespace SplashImage {
namespace {

// This renderer has one frame and one port. Make an owned copy before the
// worker returns its raster to the pool, preserving linear-light metadata.
class FramePort final : public TRenderPort {
public:
  QEventLoop loop;
  TRasterP raster;
  bool finished = false;

  void onRenderRasterCompleted(const RenderData &data) override {
    if (!data.m_rasA) return;
    raster = data.m_rasA->clone();
    if (raster) raster->setLinear(data.m_rasA->isLinear());
  }

  void onRenderFailure(const RenderData &, TException &) override {
    raster = TRasterP();
  }

  void onRenderFinished(bool canceled = false) override {
    if (canceled) raster = TRasterP();
    finished = true;
    QMetaObject::invokeMethod(&loop, "quit", Qt::QueuedConnection);
  }
};

}  // namespace

QImage renderFrame(ToonzScene *scene, int frame) {
  if (!scene || frame < 0 || frame >= scene->getFrameCount()) return {};
  const auto sceneLease = TSceneHandle::retainScene(scene);
  const TCamera *camera = scene->getCurrentCamera();
  if (!camera) return {};
  const TDimension size = camera->getRes();
  if (size.lx <= 0 || size.ly <= 0) return {};

  // Keep the complete camera composition. Scale about the camera center
  // before rendering, so even a large scene needs only a 2x splash raster.
  const double scale = qMin(1.0, qMin(1220.0 / size.lx, 688.0 / size.ly));
  const int width    = qMax(1, qRound(size.lx * scale));
  const int height   = qMax(1, qRound(size.ly * scale));

  // Build a single progressive camera view with its normal FX and background.
  // Never change scene properties, output paths, frame ranges or preview state.
  auto settings =
      scene->getProperties()->getOutputProperties()->getRenderSettings();
  settings.m_shrinkX = settings.m_shrinkY = 1;
  settings.m_stereoscopic                 = false;
  settings.m_fieldPrevalence              = TRenderSettings::NoField;
  settings.m_flatRender                   = false;
  settings.m_activeChecks.m_enabled       = false;
  TFxP root = buildSceneFx(scene, scene->getXsheet(), frame,
                           TOutputProperties::AllLevels, 1, false, settings);
  if (!root) return {};
  TFxPair pair;
  pair.m_frameA = scale < 1.0 ? TFxUtil::makeAffine(root, TScale(scale)) : root;
  if (!pair.m_frameA) return {};

  FramePort port;
  port.setRenderArea(
      TRectD(-0.5 * width, -0.5 * height, 0.5 * width, 0.5 * height));
  TRenderer renderer(1);
  renderer.enablePrecomputing(false);
  renderer.addPort(&port);
  auto detach = qScopeGuard([&] {
    if (!port.finished) renderer.stopRendering(true);
    renderer.removePort(&port);
  });

  // Zero is a valid render ID. The queued terminal callback also runs on
  // failure, after the worker has stopped using the port.
  if (renderer.startRendering(frame, settings, pair) ==
      static_cast<unsigned long>(-1))
    return {};
  port.loop.exec(QEventLoop::ExcludeUserInputEvents);
  if (!port.finished || !port.raster) return {};

  // Match the renderer's display conversion before reducing HDR to 8-bit.
  if (settings.m_gamma != 1.0)
    TRop::gammaCorrect(port.raster, settings.m_gamma);
  if (port.raster->isLinear())
    TRop::tosRGB(port.raster, settings.m_colorSpaceGamma);
  TRaster32P pixels = port.raster;
  if (!pixels) {
    pixels.create(width, height);
    TRop::convert(pixels, port.raster);
  }
  pixels->lock();
  auto unlock = qScopeGuard([&] { pixels->unlock(); });
  return rasterToQImage(pixels, true, true);
}

}  // namespace SplashImage
