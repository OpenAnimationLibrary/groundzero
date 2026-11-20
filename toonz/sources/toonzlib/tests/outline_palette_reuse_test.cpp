// SPDX-License-Identifier: BSD-3-Clause

// Outline vectorization of full-colour drawings adds each quantized colour
// to page 0 of the palette it is given. The editor gives every drawing of a
// level the same palette, so a level of drawings in the same colours gained
// the same styles again for every drawing. A colour the palette already has
// now reuses its style.

#include "toonz/tcenterlinevectorizer.h"
#include "toonz/vectorizerparameters.h"
#include "tcolorstyles.h"
#include "tpalette.h"
#include "traster.h"
#include "trasterimage.h"
#include "tstroke.h"
#include "tvectorimage.h"

#include <QCoreApplication>

#include <iostream>
#include <set>
#include <stdexcept>
#include <string>

namespace {
void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

const TPixel32 Red(220, 30, 30, 255);
const TPixel32 Blue(30, 40, 210, 255);

// Two filled squares, red and blue, on white.
TRasterImageP makeDrawing() {
  TRaster32P raster(64, 64);
  raster->fill(TPixel32::White);
  for (int y = 8; y < 28; ++y)
    for (int x = 8; x < 28; ++x) raster->pixels(y)[x] = Red;
  for (int y = 36; y < 56; ++y)
    for (int x = 36; x < 56; ++x) raster->pixels(y)[x] = Blue;
  TRasterImageP image(new TRasterImage(raster));
  image->setDpi(96, 96);
  return image;
}

int stylesOfColor(TPalette& palette, const TPixel32& color) {
  int count = 0;
  for (int id = 1; id < palette.getStyleCount(); ++id)
    if (palette.getStylePage(id) &&
        palette.getStyle(id)->getMainColor() == color)
      ++count;
  return count;
}

void vectorizeInto(TPalette& palette) {
  VectorizerParameters parameters;
  parameters.m_isOutline         = true;
  parameters.m_oMaxColors        = 8;
  parameters.m_oTransparentColor = TPixel32::White;
  const NewOutlineConfiguration config =
      parameters.getOutlineConfiguration(0.0);
  VectorizerCore vectorizer;
  const TVectorImageP result =
      vectorizer.vectorize(makeDrawing().getPointer(), config, &palette);
  require(bool(result) && result->getStrokeCount() > 0,
          "outline vectorization made no strokes");
  for (UINT i = 0; i < result->getStrokeCount(); ++i) {
    const int style = result->getStroke(i)->getStyle();
    require(style >= 0 && style < palette.getStyleCount(),
            "a stroke uses a style outside the palette");
  }
}
}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  try {
    TPaletteP palette = new TPalette;
    vectorizeInto(*palette);
    const int styles = palette->getStyleCount();
    require(
        stylesOfColor(*palette, Red) == 1 && stylesOfColor(*palette, Blue) == 1,
        "the first drawing did not add one style per colour");
    vectorizeInto(*palette);
    vectorizeInto(*palette);
    require(palette->getStyleCount() == styles,
            "later drawings in the same colours added " +
                std::to_string(palette->getStyleCount() - styles) +
                " duplicate styles");
    require(
        stylesOfColor(*palette, Red) == 1 && stylesOfColor(*palette, Blue) == 1,
        "a colour has more than one style");
    std::cout << "outline_palette_reuse: PASS drawings in the same colours "
                 "share one palette's styles"
              << std::endl;
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "outline_palette_reuse: " << error.what() << std::endl;
    return 1;
  }
}
