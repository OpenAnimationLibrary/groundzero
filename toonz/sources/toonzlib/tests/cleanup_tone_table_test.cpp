// SPDX-License-Identifier: BSD-3-Clause

// The cleanup tone table holds 256 entries per cleanup colour. A negative
// brightness (the style allows -100) moved the table's upper breakpoint past
// 255, and the ramp then wrote past the colour's 256 entries: for the black
// line colour into its own first entries, so the darkest tones came out
// lighter than at brightness 0, and for other colours into the next colour's
// table (past the table's end for the last one). Lower brightness must never
// lighten a line.

#include "toonz/cleanupcolorstyles.h"
#include "toonz/cleanupparameters.h"
#include "toonz/tcleanupper.h"
#include "tpalette.h"
#include "traster.h"
#include "trasterimage.h"
#include "ttoonzimage.h"

#include <QCoreApplication>

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

// Grey lines of every darkness, darkest at the left, on white.
TRasterImageP greyRamp() {
  TRaster32P raster(256, 4);
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 256; ++x) raster->pixels(y)[x] = TPixel32(x, x, x, 255);
  TRasterImageP image(raster);
  image->setDpi(100, 100);
  return image;
}

// The tone of each column after greyscale cleanup at the source DPI: 0 is
// full ink, 255 paper.
std::vector<int> cleanedTones(int brightness) {
  CleanupParameters parameters;
  parameters.m_lineProcessingMode = lpGrey;
  parameters.m_despeckling        = 0;
  parameters.m_sharpness          = 100;
  parameters.m_camera.setRes(TDimension(256, 4));
  parameters.m_camera.setSize(TDimensionD(2.56, 0.04));
  TPalette* palette = parameters.m_cleanupPalette.getPointer();
  auto* black       = dynamic_cast<TBlackCleanupStyle*>(palette->getStyle(1));
  require(black != nullptr, "the standard cleanup palette has no black style");
  black->setBrightness(brightness);
  black->enableContrast(true);
  black->setContrast(0);
  TCleanupper* cleanupper = TCleanupper::instance();
  cleanupper->setParameters(&parameters);
  cleanupper->setSourceDpi(TPointD(100, 100));
  TRasterImageP image = greyRamp();
  TRasterImageP resampled;
  CleanupPreprocessedImage* processed =
      cleanupper->process(image, true, resampled);

  require(processed != nullptr, "cleanup produced no image");
  const TToonzImageP result = cleanupper->finalize(processed, true);
  delete processed;
  const TRasterCM32P raster = result->getRaster();
  require(raster->getLx() == 256, "cleanup changed the drawing's width");
  std::vector<int> tones;
  for (int x = 0; x < 256; ++x) tones.push_back(raster->pixels(1)[x].getTone());
  return tones;
}
}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  try {
    const std::vector<int> neutral = cleanedTones(0);
    const std::vector<int> darker  = cleanedTones(-100);
    int lighter                    = 0;
    for (int x = 0; x < 256; ++x)
      if (darker[x] > neutral[x]) ++lighter;
    require(lighter == 0, "brightness -100 lightened " +
                              std::to_string(lighter) +
                              " of 256 line tones compared with brightness 0");
    std::cout << "cleanup_tone_table: PASS a negative brightness never "
                 "lightens a line"
              << std::endl;
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "cleanup_tone_table: " << error.what() << std::endl;
    return 1;
  }
}
