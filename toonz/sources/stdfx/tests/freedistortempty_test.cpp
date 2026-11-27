// SPDX-License-Identifier: BSD-3-Clause

// Free Distort and Cast Shadow returned from doCompute as soon as the part of
// the input a tile needs was empty, leaving the tile as it came, so a tile
// whose input does not land on the picture kept whatever its raster held
// (BUGS W8-1; Corner Pin made the same return, E34). With the source quad
// moved off the picture, no tile of the frame needs any of the picture, and
// every pixel must be transparent. Each tile starts opaque magenta, which is
// what a tile that is left as it came shows.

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

DV_IMPORT_API void initStdFx();

namespace {

using namespace tilingcheck;

void setCorner(const TFxP& fx, const std::string& name, const TPointD& point) {
  param<TPointParam>(fx, name)->setDefaultValue(point);
}

void checkAnEmptyInputGivesATransparentTile(const std::string& fxId,
                                            int distortType,
                                            const Frame& frame) {
  TFxP fx = create(fxId);
  TFxP picture(new PictureFx);
  fx->getInputPort(0)->setFx(picture.getPointer());
  param<TIntEnumParam>(fx, "distort_type")->setValue(distortType);

  // The source quad lies far from the picture, which holds the middle of the
  // frame, while the destination quad is the default one around it
  setCorner(fx, "bottom_left_b", TPointD(200, 200));
  setCorner(fx, "bottom_right_b", TPointD(260, 200));
  setCorner(fx, "top_left_b", TPointD(200, 260));
  setCorner(fx, "top_right_b", TPointD(260, 260));

  const TPixel32 magenta(255, 0, 255, 255);
  TRaster32P ras = computeTile(fx, frame, frame.pos, frame.size, magenta);
  int opaque     = 0;
  for (int y = 0; y < ras->getLy(); ++y)
    for (int x = 0; x < ras->getLx(); ++x)
      if (ras->pixels(y)[x] != TPixel32(0, 0, 0, 0)) ++opaque;
  require(opaque == 0,
          fxId + " (distort type " + std::to_string(distortType) + ") kept " +
              std::to_string(opaque) +
              " pixels of the tile it was given where no input lands");
  std::cout << "  " << fxId << ", distort type " << distortType
            << ": a tile with no input is transparent" << std::endl;
}

}  // namespace

int main(int argc, char* argv[]) {
  QGuiApplication application(argc, argv);
  TThread::init();
  initStdFx();
  try {
    Frame frame = makeFrame(TPointD(-64, -48), TDimension(128, 96));
    for (const char* fxId : {"STD_freeDistortFx", "STD_castShadowFx"})
      for (int distortType : {0, 1})
        checkAnEmptyInputGivesATransparentTile(fxId, distortType, frame);
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "freedistortempty: PASS" << std::endl;
  return 0;
}
