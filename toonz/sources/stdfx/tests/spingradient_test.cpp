// SPDX-License-Identifier: BSD-3-Clause

// The Spin Gradient effect took the angle of a pixel from a running sum that
// started at the first pixel of the tile it was computing. The sum reached the
// center's column as +0 on a tile that began left of the center, and as -0 on
// a tile whose first pixel was the center's column, and atan2 turns (+0, -0)
// into pi where it turns (+0, +0) into 0: the pixel on the center had another
// color on a tile of one pixel than on the frame. The angle now comes from the
// pixel's position in render coordinates. This test computes the effect on the
// frame as one tile and on other tilings, with the center on a pixel and off
// the pixels, and checks that every tiling gives the frame tile's pixels.

#include "tdoubleparam.h"
#include "tfx.h"
#include "tfxparam.h"
#include "tparamset.h"
#include "tthread.h"

#include "tilingcheck.h"

#include <QGuiApplication>

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

DV_IMPORT_API void initStdFx();

namespace {

using namespace tilingcheck;

void checkSweep(const std::string& name, const TPointD& center,
                const Frame& frame) {
  TFxP fx = create("STD_iwa_SpinGradientFx");
  param<TPointParam>(fx, "center")->setDefaultValue(center);
  param<TDoubleParam>(fx, "endAngle")->setDefaultValue(200);
  param<TPixelParam>(fx, "startColor")
      ->setDefaultValue(TPixel32(24, 72, 192, 255));
  param<TPixelParam>(fx, "endColor")
      ->setDefaultValue(TPixel32(200, 40, 16, 255));

  // The pixel that holds the center and the eight around it, as tiles of one
  // pixel
  const int cx = int(std::floor(center.x - frame.pos.x));
  const int cy = int(std::floor(center.y - frame.pos.y));
  std::vector<TPoint> pixels;
  for (int dy = -1; dy <= 1; ++dy)
    for (int dx = -1; dx <= 1; ++dx) pixels.push_back(TPoint(cx + dx, cy + dy));

  checkTilings(name, fx, frame, pixels);
  std::cout << "  " << name << ": same pixels on every tiling" << std::endl;
}

}  // namespace

int main(int argc, char* argv[]) {
  QGuiApplication application(argc, argv);
  TThread::init();
  initStdFx();
  try {
    // The frame is not centered on the render origin, so a sweep placed
    // from the tile could not pass by accident
    Frame frame = makeFrame(TPointD(-48, -32), TDimension(96, 64));
    checkSweep("Spin Gradient centered on a pixel", TPointD(0, 0), frame);
    checkSweep("Spin Gradient centered off the pixels", TPointD(12.4, -6.3),
               frame);
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "spingradient: PASS" << std::endl;
  return 0;
}
