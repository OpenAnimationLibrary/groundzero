// SPDX-License-Identifier: BSD-3-Clause

// The Cast Shadow effect gave other pixels when the frame was computed as
// several tiles than as one tile. Three things of the effect depended on the
// tile:
// - the resampling turned each average into a pixel by dropping its fraction.
//   Its sample positions carry noise in the last digits that depends on the
//   input tile, so the averages that should be whole numbers (the shadow sits
//   on the pixels at the default quads) fell to the number below in some tiles
//   and not in others;
// - the input of a tile was cut where its output maps, a pixel short of what
//   the filter box of the tile's edge pixels reads, and its pixel grid
//   followed the fractional edge of the source quad;
// - the blur radius of a row came from a sum started at the tile's first row.
// This test computes the effect on a picture on the frame as one tile and on
// other tilings, at the default quads, on quads that distort, with the
// bilinear distortion and with a blur, and checks that every tiling gives the
// frame tile's pixels.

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

TFxP castShadowOverPicture() {
  TFxP fx = create("STD_castShadowFx");
  TFxP picture(new PictureFx);
  fx->getInputPort(0)->setFx(picture.getPointer());
  param<TPixelParam>(fx, "color")->setDefaultValue(TPixel32(0, 0, 255, 255));
  param<TDoubleParam>(fx, "fade")->setDefaultValue(20);
  return fx;
}

void setCorner(const TFxP& fx, const std::string& name, const TPointD& point) {
  param<TPointParam>(fx, name)->setDefaultValue(point);
}

void check(const std::string& name, const TFxP& fx, const Frame& frame) {
  // The pixels of the picture's middle, where the quadrants meet
  const std::vector<TPoint> pixels = {
      {int(-frame.pos.x) - 1, int(-frame.pos.y) - 1},
      {int(-frame.pos.x), int(-frame.pos.y)},
      {int(-frame.pos.x) + 1, int(-frame.pos.y) + 1}};
  checkTilings(name, fx, frame, pixels);
  std::cout << "  " << name << ": same pixels on every tiling" << std::endl;
}

void checkDefaultQuads(const Frame& frame) {
  check("Cast Shadow at the default quads", castShadowOverPicture(), frame);
}

void checkDistortingQuads(const Frame& frame) {
  TFxP fx = castShadowOverPicture();
  setCorner(fx, "top_left_a", TPointD(-380, 400));
  setCorner(fx, "top_right_a", TPointD(360, 390));
  setCorner(fx, "bottom_right_a", TPointD(400, -380));
  check("Cast Shadow on quads that distort", fx, frame);
}

void checkBilinearDistortion(const Frame& frame) {
  TFxP fx = castShadowOverPicture();
  param<TIntEnumParam>(fx, "distort_type")->setValue(1);
  check("Cast Shadow with the bilinear distortion", fx, frame);
}

void checkBlur(const Frame& frame) {
  TFxP fx = castShadowOverPicture();
  param<TDoubleParam>(fx, "up_blur")->setDefaultValue(5);
  param<TDoubleParam>(fx, "down_blur")->setDefaultValue(2);
  check("Cast Shadow with a blur", fx, frame);
}

}  // namespace

int main(int argc, char* argv[]) {
  QGuiApplication application(argc, argv);
  TThread::init();
  initStdFx();
  try {
    // The frame is centered on the render origin as the renderer's are, so the
    // quadrants meet on the picture
    Frame frame = makeFrame(TPointD(-64, -48), TDimension(128, 96));
    checkDefaultQuads(frame);
    checkDistortingQuads(frame);
    checkBilinearDistortion(frame);
    checkBlur(frame);
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "castshadow: PASS" << std::endl;
  return 0;
}
