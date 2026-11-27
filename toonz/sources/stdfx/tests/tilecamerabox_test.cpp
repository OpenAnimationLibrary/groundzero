// SPDX-License-Identifier: BSD-3-Clause

// The Tile effect in Camera Box mode placed the box of its tiles at the
// camera box plus the center of the tile it was computing. That is the camera
// box only for a tile as large as the frame: a frame computed as quadrants or
// strips, or enlarged by an effect downstream, tiled from a different place
// in each tile. The box is now the camera box itself, the frame in render
// coordinates. This test computes the effect on the frame as one tile and on
// other tilings, with and without mirroring, and checks that every tiling
// gives the frame tile's pixels and that the frame tile tiles from the camera
// box.

#include "tdoubleparam.h"
#include "tfx.h"
#include "tfxparam.h"
#include "tnotanimatableparam.h"
#include "tparamset.h"
#include "tthread.h"

#include "tilingcheck.h"

#include <QGuiApplication>

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

DV_IMPORT_API void initStdFx();

namespace {

using namespace tilingcheck;

enum { CameraBox = 2, MultipleTiles = 3 };

// The camera box shrunk by the margins is the tile that repeats: 24 x 24
// pixels from (-12, -12) in a frame of 64 x 48 pixels, so the frame shows
// parts of several repetitions
const int cHorizontalMargin = -20;
const int cVerticalMargin   = -12;
const int cTileOriginX      = -12;
const int cTileOriginY      = -12;
const int cTileSize         = 24;

TFxP tileOverPicture(bool mirror) {
  TFxP fx = create("STD_iwa_TileFx");
  TFxP picture(new PictureFx);
  fx->getInputPort(0)->setFx(picture.getPointer());
  param<TIntEnumParam>(fx, "inputSize")->setValue(CameraBox);
  for (const char* side :
       {"leftQuantity", "rightQuantity", "topQuantity", "bottomQuantity"})
    param<TIntEnumParam>(fx, side)->setValue(MultipleTiles);
  param<TDoubleParam>(fx, "hMargin")->setDefaultValue(cHorizontalMargin);
  param<TDoubleParam>(fx, "vMargin")->setDefaultValue(cVerticalMargin);
  param<TBoolParam>(fx, "xMirror")->setValue(mirror);
  param<TBoolParam>(fx, "yMirror")->setValue(mirror);
  return fx;
}

// The pixel of the frame tile at a point of the render coordinates
TPixel32 pixelAt(const Tile& frame, int x, int y) {
  return frame.ras->pixels(y - int(frame.pos.y))[x - int(frame.pos.x)];
}

void requirePixel(const Tile& frame, int x, int y, const TPixel32& expected,
                  const std::string& label) {
  TPixel32 actual = pixelAt(frame, x, y);
  require(actual == expected, label + " at (" + std::to_string(x) + ", " +
                                  std::to_string(y) + ") is " + str(actual) +
                                  " instead of " + str(expected));
}

}  // namespace

int main(int argc, char* argv[]) {
  QGuiApplication application(argc, argv);
  TThread::init();
  initStdFx();
  try {
    Frame frame = makeFrame(TPointD(-32, -24), TDimension(64, 48));

    // Without mirroring the frame tile repeats the picture's 24 x 24 pixels
    // from the camera box's corner, shrunk by the margins
    Tile whole = checkTilings("Tile in Camera Box mode", tileOverPicture(false),
                              frame, {{32, 24}, {44, 24}, {32, 36}});
    for (int y : {-20, -5, 0, 7}) {
      for (int x : {-30, -12, 0, 11, 12, 25}) {
        int px = cTileOriginX + ((x - cTileOriginX) % cTileSize + cTileSize) %
                                    cTileSize;
        int py = cTileOriginY + ((y - cTileOriginY) % cTileSize + cTileSize) %
                                    cTileSize;
        requirePixel(whole, x, y, pictureAt(px, py),
                     "Tile in Camera Box mode, the pixel");
      }
    }
    std::cout << "  Tile: same pixels on every tiling, tiled from the camera "
                 "box"
              << std::endl;

    checkTilings("Tile in Camera Box mode with mirroring",
                 tileOverPicture(true), frame, {{32, 24}, {44, 24}, {32, 36}});
    std::cout << "  Tile with mirroring: same pixels on every tiling"
              << std::endl;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "tilecamerabox: PASS" << std::endl;
  return 0;
}
