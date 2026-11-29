// SPDX-License-Identifier: BSD-3-Clause

// Shared by the tests that compute an effect on a frame as one tile and on
// other tilings of it: quadrants, strips, columns, rows, single pixels, a tile
// enlarged as a blur asks for it and a tile shifted by an odd offset. Where a
// tiling overlaps the frame tile it must give the frame tile's pixels.

#ifndef STDFX_TESTS_TILINGCHECK_H
#define STDFX_TESTS_TILINGCHECK_H

#include "texception.h"
#include "tfx.h"
#include "tfxparam.h"
#include "tparamset.h"
#include "traster.h"
#include "trasterfx.h"
#include "trenderer.h"

#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace tilingcheck {

inline void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

inline TFxP create(const std::string& id) {
  TFxP fx = TFx::create(id);
  require(fx.getPointer(), "unknown FX identifier " + id);
  return fx;
}

template <typename P>
P* param(const TFxP& fx, const std::string& name) {
  P* p = dynamic_cast<P*>(fx->getParams()->getParam(name));
  require(p, fx->getFxType() + " has no parameter " + name);
  return p;
}

const int cPictureHalfWidth  = 40;
const int cPictureHalfHeight = 30;

// A picture whose pixels differ from their neighbours' everywhere, so a pixel
// that is taken from a neighbour or from outside the picture shows
inline TPixel32 pictureAt(int x, int y) {
  if (x < -cPictureHalfWidth || x >= cPictureHalfWidth ||
      y < -cPictureHalfHeight || y >= cPictureHalfHeight)
    return TPixel32(0, 0, 0, 0);
  int seed = ((x * 7 + y * 13) % 100 + 100) % 100;
  int m    = 120 + seed;
  return TPixel32(m * (1 + (x & 3)) / 4, m * (1 + (y & 3)) / 4, m / 2, m);
}

// The picture, in render coordinates, in a box of whole pixels
class PictureFx final : public TRasterFx {
public:
  std::string getPluginId() const override { return "picture-test"; }
  const TPersistDeclaration* getDeclaration() const override { return nullptr; }
  bool canHandle(const TRenderSettings&, double) override { return true; }
  bool doGetBBox(double, TRectD& box, const TRenderSettings&) override {
    box = TRectD(-cPictureHalfWidth, -cPictureHalfHeight, cPictureHalfWidth,
                 cPictureHalfHeight);
    return true;
  }
  std::string getAlias(double, const TRenderSettings&) const override {
    return "picture-test";
  }
  void doCompute(TTile& tile, double, const TRenderSettings&) override {
    TRaster32P ras = tile.getRaster();
    if (!ras) throw TException("The picture needs 32-bit pixels");
    const int x0 = int(std::floor(tile.m_pos.x));
    const int y0 = int(std::floor(tile.m_pos.y));
    for (int y = 0; y < ras->getLy(); ++y)
      for (int x = 0; x < ras->getLx(); ++x)
        ras->pixels(y)[x] = pictureAt(x0 + x, y0 + y);
  }
};

// The render area of a frame and the settings every tile of it is rendered
// with. The camera box is the frame, as the renderer sets it at shrink 1.
struct Frame {
  TPointD pos;
  TDimension size;
  TRenderSettings info;
};

inline Frame makeFrame(const TPointD& pos, const TDimension& size) {
  Frame frame{pos, size, TRenderSettings()};
  frame.info.m_bpp = 32;
  frame.info.m_cameraBox = TRectD(pos, TDimensionD(size.lx, size.ly));
  return frame;
}

struct Tile {
  TPointD pos;
  TRaster32P ras;
};

// Computes fx on one tile, with a renderer of its own so no tile is served
// from another's cached result. The tile starts out transparent, or filled
// with `background`: an effect that leaves the tile as it came shows it.
inline TRaster32P computeTile(
    const TFxP& fx, const Frame& frame, const TPointD& pos,
    const TDimension& size,
    const TPixel32& background = TPixel32::Transparent) {
  TRenderer renderer(1);
  unsigned long renderId = TRenderer::buildRenderId();
  renderer.install(renderId);
  renderer.declareRenderStart(renderId);
  renderer.declareFrameStart(0);

  TRaster32P ras(size);
  ras->fill(background);
  TTile tile(ras, pos);
  TRasterFxP(fx)->compute(tile, 0, frame.info);

  renderer.declareFrameEnd(0);
  renderer.declareRenderEnd(renderId);
  renderer.uninstall();
  return tile.getRaster();
}

inline std::string str(const TPixel32& p) {
  return "(" + std::to_string(p.r) + ", " + std::to_string(p.g) + ", " +
         std::to_string(p.b) + ", " + std::to_string(p.m) + ")";
}

// Compares a tile with the frame tile where they overlap
inline void requireSameAsFrame(const Tile& frame, const Tile& tile,
                               const std::string& label) {
  int dx = int(tile.pos.x - frame.pos.x), dy = int(tile.pos.y - frame.pos.y);
  int differing = 0, firstX = 0, firstY = 0;
  TPixel32 expected, actual;
  for (int y = 0; y < tile.ras->getLy(); ++y) {
    int fy = y + dy;
    if (fy < 0 || fy >= frame.ras->getLy()) continue;
    for (int x = 0; x < tile.ras->getLx(); ++x) {
      int fx = x + dx;
      if (fx < 0 || fx >= frame.ras->getLx()) continue;
      const TPixel32& got  = tile.ras->pixels(y)[x];
      const TPixel32& want = frame.ras->pixels(fy)[fx];
      if (got != want && differing++ == 0) {
        firstX   = fx;
        firstY   = fy;
        expected = want;
        actual   = got;
      }
    }
  }
  require(differing == 0,
          label + ": " + std::to_string(differing) +
              " pixels differ from the frame tile, the first at frame pixel (" +
              std::to_string(firstX) + ", " + std::to_string(firstY) +
              "): " + str(actual) + " instead of " + str(expected));
}

// Whether a tile has more than a few different pixels: a frame that is one
// color proves nothing about the tilings
inline bool hasVariety(const Tile& tile) {
  std::vector<TPixel32> seen;
  for (int y = 0; y < tile.ras->getLy(); ++y)
    for (int x = 0; x < tile.ras->getLx(); ++x) {
      const TPixel32& p = tile.ras->pixels(y)[x];
      bool known        = false;
      for (const TPixel32& q : seen) known = known || q == p;
      if (!known) seen.push_back(p);
      if (seen.size() > 8) return true;
    }
  return false;
}

// Computes fx on the frame as one tile, checks that the frame is not one
// color, and computes it on the tilings, returning the frame tile. The pixels
// of the frame in pixels are computed as tiles of one pixel, besides a sample
// over the frame.
inline Tile checkTilings(const std::string& name, const TFxP& fx,
                         const Frame& frame,
                         const std::vector<TPoint>& pixels) {
  const int lx = frame.size.lx, ly = frame.size.ly;
  Tile whole{frame.pos, computeTile(fx, frame, frame.pos, frame.size)};
  require(hasVariety(whole), name + " draws almost nothing on the frame tile");

  auto check = [&](const TPoint& offset, const TDimension& size) {
    TPointD pos = frame.pos + TPointD(offset.x, offset.y);
    requireSameAsFrame(whole, {pos, computeTile(fx, frame, pos, size)},
                       name + " on a " + std::to_string(size.lx) + "x" +
                           std::to_string(size.ly) + " tile at frame pixel (" +
                           std::to_string(offset.x) + ", " +
                           std::to_string(offset.y) + ")");
  };

  // Four quadrants, then three uneven strips as the renderer cuts them
  check({0, 0}, {lx / 2, ly / 2});
  check({lx / 2, 0}, {lx - lx / 2, ly / 2});
  check({0, ly / 2}, {lx / 2, ly - ly / 2});
  check({lx / 2, ly / 2}, {lx - lx / 2, ly - ly / 2});
  for (int s = 0; s < 3; ++s)
    check({0, ly * s / 3}, {lx, ly * (s + 1) / 3 - ly * s / 3});

  // One-pixel columns and rows across the middle and the edges
  for (int x : {0, lx / 2 - 1, lx / 2, lx - 1}) check({x, 0}, {1, ly});
  for (int y : {0, ly / 2 - 1, ly / 2, ly - 1}) check({0, y}, {lx, 1});

  // Tiles of one pixel: the given pixels, and a sample over the frame
  for (const TPoint& pixel : pixels) check(pixel, {1, 1});
  for (int y = 3; y < ly; y += 17)
    for (int x = 5; x < lx; x += 19) check({x, y}, {1, 1});

  // The frame enlarged by 20 pixels on each side, as a blur of radius 20 asks
  // for it, and the frame shifted by an odd offset
  check({-20, -20}, {lx + 40, ly + 40});
  check({15, -9}, frame.size);
  return whole;
}

}  // namespace tilingcheck

#endif
