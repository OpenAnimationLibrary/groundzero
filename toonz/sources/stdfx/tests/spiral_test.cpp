// SPDX-License-Identifier: BSD-3-Clause

// The Spiral effect took the position of a pixel from a running sum that
// started at the first pixel of the tile it was computing. On the pixel at the
// center of the spiral the sum came out as an exact 0 on one tile and as a
// rounding error such as (1e-14, -3e-15) on another, and the angle of a point
// that close to the center is any angle: the pixel on the center had another
// color on a tile of one pixel than on the frame (8 code values at the
// preset). The position now comes from the pixel's position in render
// coordinates, the tile's origin plus its index, the same double on any tile.
// This test computes the effect on the frame as one tile and on other tilings,
// for both spiral types and for a render affine that scales and rotates about
// the center, and checks that every tiling gives the frame tile's pixels.

#include "tdoubleparam.h"
#include "tfx.h"
#include "tfxparam.h"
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

enum { Archimedean = 0, Logarithmic = 1 };

void checkSpiral(const std::string& name, int type, const TAffine& affine) {
  TFxP fx = create("STD_spiralFx");
  param<TIntEnumParam>(fx, "type")->setValue(type);
  param<TDoubleParam>(fx, "freq")->setDefaultValue(0.3);
  param<TDoubleParam>(fx, "phase")->setDefaultValue(20);

  // The frame is not centered on the render origin, so a spiral placed from
  // the tile could not pass by accident; the origin is inside it
  Frame frame = makeFrame(TPointD(-48, -32), TDimension(96, 64));
  frame.info.m_affine = affine;

  // The pixel on the center and the eight around it, as tiles of one pixel
  std::vector<TPoint> pixels;
  for (int dy = -1; dy <= 1; ++dy)
    for (int dx = -1; dx <= 1; ++dx)
      pixels.push_back(TPoint(48 + dx, 32 + dy));

  checkTilings(name, fx, frame, pixels);
  std::cout << "  " << name << ": same pixels on every tiling" << std::endl;
}

}  // namespace

int main(int argc, char* argv[]) {
  QGuiApplication application(argc, argv);
  TThread::init();
  initStdFx();
  try {
    checkSpiral("Archimedean spiral", Archimedean, TAffine());
    checkSpiral("Logarithmic spiral", Logarithmic, TAffine());
    checkSpiral("Archimedean spiral, scaled and rotated", Archimedean,
                TRotation(30) * TScale(1.5));
    checkSpiral("Logarithmic spiral, scaled and rotated", Logarithmic,
                TRotation(30) * TScale(1.5));
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "spiral: PASS" << std::endl;
  return 0;
}
