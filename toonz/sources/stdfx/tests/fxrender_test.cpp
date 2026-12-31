// FX render regression test.
//
// Renders small FX graphs built from the standard FX with their default
// parameters, the way the FX Settings swatch does, and compares every result
// with a reference PNG in the reference folder (first argument). Results that
// are missing or differ are written to the output folder (second argument),
// so a CI run can upload them for review.
//
// Missing or unreadable references fail. To generate candidate references,
// run "fxrender_test --generate <output folder>", review the PNGs and copy
// approved images into the reference folder. Generation never compares or
// automatically promotes its output to the regression baseline.
// The PNG files store the raw premultiplied pixel values as if they were
// straight RGBA, so they compare exactly.

#include "../hdrgainmapmath.h"
#include "tfx.h"
#include "trasterfx.h"
#include "trenderer.h"
#include "traster.h"
#include "tthread.h"
#include "toutputproperties.h"

#include <QGuiApplication>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QString>
#include <QSurfaceFormat>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

DV_IMPORT_API void initStdFx();

namespace {

const TDimension cSize(160, 120);
// Allowed difference per channel, and share of pixels allowed beyond it, to
// absorb floating point differences between compilers and platforms.
const int cChannelTolerance  = 3;
const double cPixelTolerance = 0.002;

bool checkOpenGL() {
  const auto fail = [](const char *reason) {
    std::cerr << "OpenGL initialization failed for Qt platform '"
              << QGuiApplication::platformName().toStdString() << "': "
              << reason << std::endl;
    return false;
  };
  // Match QtOfflineGL's compatibility context, on the GUI thread. Probe before
  // any FX creates its framebuffer so an unavailable backend is a test failure
  // with an actionable diagnostic, rather than a null-context crash.
  QSurfaceFormat format;
  format.setProfile(QSurfaceFormat::CompatibilityProfile);
  QOpenGLContext context;
  context.setFormat(format);
  if (!context.create() || !context.isValid())
    return fail("cannot create a compatibility OpenGL context");
  QOffscreenSurface surface;
  surface.setFormat(context.format());
  surface.create();
  if (!surface.isValid()) return fail("cannot create an offscreen surface");
  if (!context.makeCurrent(&surface))
    return fail("cannot make the offscreen context current");
  context.doneCurrent();
  return true;
}

TFxP create(const std::string &id) {
  TFxP fx = TFx::create(id);
  if (!fx) {
    std::cerr << "Unknown FX identifier: " << id << std::endl;
    std::exit(1);
  }
  return fx;
}

void connect(const TFxP &fx, int port, const TFxP &input) {
  TFxPort *fxPort = fx->getInputPort(port);
  if (!fxPort) {
    std::cerr << "FX " << fx->getFxType() << " has no input port " << port
              << std::endl;
    std::exit(1);
  }
  fxPort->setFx(input.getPointer());
}

TFxP unary(const std::string &id, const TFxP &input) {
  TFxP fx = create(id);
  connect(fx, 0, input);
  return fx;
}

TFxP binary(const std::string &id, const TFxP &input0, const TFxP &input1) {
  TFxP fx = create(id);
  connect(fx, 0, input0);
  connect(fx, 1, input1);
  return fx;
}

// A PNG reference would clamp the reconstructed highlights. Check the
// linear, premultiplied float values directly, including partial coverage.
bool checkGainMap() {
  const TPixelF base(0.125f, 0.25f, 0.375f, 0.5f);
  const TPixelF hdr(1.25f, 0.125f, 0.75f, 0.5f);
  const TPixelF transparent(0.f, 0.f, 0.f, 0.f);
  const auto close = [](const TPixelF &a, const TPixelF &b) {
    return std::abs(a.r - b.r) < 1e-5f && std::abs(a.g - b.g) < 1e-5f &&
           std::abs(a.b - b.b) < 1e-5f && a.m == b.m;
  };

  HDRGainMap::Encoding settings;
  settings.gamma = 1.5;
  const auto map = HDRGainMap::generate(base, hdr, settings, HDRGainMap::RGB);
  if (!close(HDRGainMap::apply(base, map, settings, 1.0), hdr) ||
      !close(HDRGainMap::apply(base, map, settings, 0.0), base))
    return false;

  // Zero stops lies outside this range. Missing HDR must still preserve SDR.
  settings.minStops = 1.0;
  const auto empty =
      HDRGainMap::generate(base, transparent, settings, HDRGainMap::RGB);
  return close(HDRGainMap::apply(base, empty, settings, 1.0), base);
}

struct Case {
  const char *name;
  std::function<TFxP()> build;
  // Applied to the render before the comparison, if any
  std::function<TRasterP(const TRasterP &)> fit = nullptr;
};

// The export to an aspect ratio of Output Settings, as written by a render
std::function<TRasterP(const TRasterP &)> aspectFit(int mode, double ratio,
                                                    const TPixel32 &color) {
  return [mode, ratio, color](const TRasterP &ras) {
    TOutputProperties out;
    out.setAspectMode(mode);
    out.setAspectRatio(ratio);
    out.setAspectColor(color);
    return out.fitToAspectRatio(ras, 2.2);
  };
}

const std::vector<Case> &cases() {
  static const std::vector<Case> list = {
      {"linear_gradient", [] { return create("STD_linearGradientFx"); }},
      {"radial_gradient", [] { return create("STD_radialGradientFx"); }},
      {"spiral", [] { return create("STD_spiralFx"); }},
      {"checkerboard", [] { return create("checkBoardFx"); }},
      {"blur_checkerboard",
       [] { return unary("STD_blurFx", create("checkBoardFx")); }},
      {"posterize_gradient",
       [] { return unary("STD_posterizeFx", create("STD_linearGradientFx")); }},
      {"over_gradients",
       [] {
         return binary("overFx", create("STD_radialGradientFx"),
                       create("checkBoardFx"));
       }},
      {"glow_gradient",
       [] {
         return binary("STD_glowFx", create("STD_radialGradientFx"),
                       create("checkBoardFx"));
       }},
      // Letterbox at 2.39:1 with half transparent red bars: the frame size
      // kept, the bars premultiplied
      {"aspect_letterbox_239", [] { return create("checkBoardFx"); },
       aspectFit(TOutputProperties::AspectLetterbox, 2.39,
                 TPixel32(255, 0, 0, 128))},
      // Crop at 1.85:1: the centred 160x86 rows of a 160x120 render
      {"aspect_crop_185", [] { return create("STD_radialGradientFx"); },
       aspectFit(TOutputProperties::AspectCrop, 1.85, TPixel32::Black)}};
  return list;
}

TRaster32P render(const TFxP &fx, TRenderer &renderer) {
  TRasterFxP rasterFx = fx;
  if (!rasterFx) return TRaster32P();

  // As in SwatchViewer::ContentRender::run().
  unsigned long renderId = TRenderer::buildRenderId();
  renderer.install(renderId);
  renderer.declareRenderStart(renderId);
  renderer.declareFrameStart(0);

  TRenderSettings info;
  info.m_bpp = 32;
  TTile tile;
  rasterFx->allocateAndCompute(tile, -0.5 * TPointD(cSize.lx, cSize.ly), cSize,
                               TRaster32P(1, 1), 0, info);

  renderer.declareFrameEnd(0);
  renderer.declareRenderEnd(renderId);
  renderer.uninstall();
  return tile.getRaster();
}

// Rasters are stored bottom row first; images top row first.
QImage toImage(const TRaster32P &ras) {
  QImage image(ras->getLx(), ras->getLy(), QImage::Format_ARGB32);
  ras->lock();
  for (int y = 0; y < ras->getLy(); ++y) {
    const TPixel32 *pix = ras->pixels(ras->getLy() - 1 - y);
    QRgb *line          = reinterpret_cast<QRgb *>(image.scanLine(y));
    for (int x = 0; x < ras->getLx(); ++x, ++pix)
      line[x] = qRgba(pix->r, pix->g, pix->b, pix->m);
  }
  ras->unlock();
  return image;
}

// Returns an empty string if the images match within the tolerances.
std::string compare(const QImage &actual, const QImage &reference) {
  if (actual.size() != reference.size())
    return "size differs from the reference";
  const QImage ref = reference.convertToFormat(QImage::Format_ARGB32);
  int maxDiff = 0, badPixels = 0;
  for (int y = 0; y < actual.height(); ++y) {
    const QRgb *a = reinterpret_cast<const QRgb *>(actual.constScanLine(y));
    const QRgb *r = reinterpret_cast<const QRgb *>(ref.constScanLine(y));
    for (int x = 0; x < actual.width(); ++x) {
      int diff = std::max(std::max(std::abs(qRed(a[x]) - qRed(r[x])),
                                   std::abs(qGreen(a[x]) - qGreen(r[x]))),
                          std::max(std::abs(qBlue(a[x]) - qBlue(r[x])),
                                   std::abs(qAlpha(a[x]) - qAlpha(r[x]))));
      maxDiff  = std::max(maxDiff, diff);
      if (diff > cChannelTolerance) ++badPixels;
    }
  }
  if (badPixels > cPixelTolerance * actual.width() * actual.height())
    return std::to_string(badPixels) +
           " pixels differ by more than the tolerance (max difference " +
           std::to_string(maxDiff) + ")";
  return std::string();
}

}  // namespace

int main(int argc, char **argv) {
  if (argc != 3) {
    std::cerr << "Usage: fxrender_test <reference folder> <output folder>\n"
                 "       fxrender_test --generate <output folder>"
              << std::endl;
    return 2;
  }
  // Offscreen GL surfaces need a QGuiApplication and a platform backend with
  // context support; CTest selects the native backend on macOS and Windows.
  QGuiApplication app(argc, argv);
  if (!checkOpenGL()) return 1;
  TThread::init();
  initStdFx();
  if (!checkGainMap()) {
    std::cerr << "HDR gain map reconstruction failed" << std::endl;
    return 1;
  }

  const bool generate = QString::fromLocal8Bit(argv[1]) == "--generate";
  const QDir referenceDir(QString::fromLocal8Bit(argv[1]));
  QDir outputDir(QString::fromLocal8Bit(argv[2]));
  if (!outputDir.mkpath(".")) {
    std::cerr << "Cannot create output directory: "
              << outputDir.path().toStdString() << std::endl;
    return 1;
  }
  if (!generate &&
      outputDir.canonicalPath() == referenceDir.canonicalPath()) {
    std::cerr << "Regression output must be separate from reference images"
              << std::endl;
    return 2;
  }

  TRenderer renderer(1);
  int failures = 0, missing = 0;
  for (const Case &c : cases()) {
    const QString fileName = QString::fromLatin1(c.name) + ".png";
    TRaster32P ras         = render(c.build(), renderer);
    if (ras && c.fit) ras = TRaster32P(c.fit(ras));
    if (!ras) {
      std::cerr << c.name << ": the FX produced no 32-bit raster" << std::endl;
      ++failures;
      continue;
    }
    const QImage actual = toImage(ras);
    const QString outputPath = outputDir.filePath(fileName);
    if (generate) {
      if (!actual.save(outputPath, "PNG")) {
        ++failures;
        std::cerr << c.name << ": cannot write candidate image "
                  << outputPath.toStdString() << std::endl;
      } else {
        std::cout << c.name << ": wrote candidate image "
                  << outputPath.toStdString() << std::endl;
      }
      continue;
    }

    std::string problem;
    const QString referencePath = referenceDir.filePath(fileName);
    if (!QFileInfo::exists(referencePath)) {
      ++missing;
      problem = "the reference image is missing";
    } else {
      QImage reference(referencePath);
      problem = reference.isNull() ? "the reference image cannot be read"
                                   : compare(actual, reference);
    }

    if (problem.empty()) {
      std::cout << c.name << ": ok" << std::endl;
      continue;
    }
    ++failures;
    std::cerr << c.name << ": " << problem;
    if (actual.save(outputPath, "PNG"))
      std::cerr << "; wrote " << outputPath.toStdString();
    else
      std::cerr << "; cannot write " << outputPath.toStdString();
    std::cerr << std::endl;
  }

  if (generate) {
    std::cout << "Generated " << cases().size() - failures << " of "
              << cases().size() << " candidate images; review before use"
              << std::endl;
    return failures ? 1 : 0;
  }
  if (missing)
    std::cout << missing << " of " << cases().size()
              << " FX renders have no reference image yet" << std::endl;
  if (failures)
    std::cerr << failures << " of " << cases().size()
              << " FX render checks failed" << std::endl;
  else
    std::cout << "All " << cases().size() - missing
              << " FX renders with a reference match" << std::endl;
  return failures ? 1 : 0;
}
