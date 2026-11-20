// SPDX-License-Identifier: BSD-3-Clause

// A centerline vectorization cancelled during skeletonization returns no
// image. With "align boundary strokes direction" on, VectorizerCore then
// aligned and rebuilt the regions of that missing image: a null dereference
// whenever the editor's Vectorize dialog was cancelled with the option set.

#include "toonz/tcenterlinevectorizer.h"
#include "toonz/vectorizerparameters.h"
#include "tpalette.h"
#include "trastercm.h"
#include "ttoonzimage.h"
#include "tvectorimage.h"

#include <QCoreApplication>
#include <QMetaObject>

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

// A ring of ink 1 on paint 0: a drawing the centerline vectorizer turns into
// strokes when it is not cancelled.
TToonzImageP makeRing() {
  TRasterCM32P raster(64, 64);
  raster->fill(TPixelCM32());
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 64; ++x) {
      const int dx = x - 32, dy = y - 32;
      const int radius = dx * dx + dy * dy;
      if (radius >= 15 * 15 && radius <= 19 * 19)
        raster->pixels(y)[x] = TPixelCM32(1, 0, 0);
    }
  TToonzImageP image(new TToonzImage(raster, raster->getBounds()));
  image->setDpi(96, 96);
  return image;
}

TVectorImageP vectorize(bool cancelled) {
  TPaletteP palette = new TPalette;
  TToonzImageP ring = makeRing();
  ring->setPalette(palette.getPointer());
  VectorizerParameters parameters;
  parameters.m_cAlignBoundaryStrokesDirection = true;
  const CenterlineConfiguration config =
      parameters.getCenterlineConfiguration(0.0);
  require(config.m_alignBoundaryStrokesDirection,
          "the configuration does not align boundary strokes");
  VectorizerCore vectorizer;
  // The editor cancels through this slot, from its progress dialog.
  if (cancelled)
    require(QMetaObject::invokeMethod(&vectorizer, "onCancel",
                                      Qt::DirectConnection),
            "the vectorizer has no cancel slot");
  return vectorizer.vectorize(ring.getPointer(), config, palette.getPointer());
}
}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  try {
    const TVectorImageP whole = vectorize(false);
    require(bool(whole) && whole->getStrokeCount() > 0,
            "an uncancelled vectorization of the ring made no strokes");
    require(!vectorize(true), "a cancelled vectorization returned an image");
    std::cout << "vectorizer_cancel: PASS a cancelled centerline run with "
                 "aligned boundaries returns no image"
              << std::endl;
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "vectorizer_cancel: " << error.what() << std::endl;
    return 1;
  }
}
