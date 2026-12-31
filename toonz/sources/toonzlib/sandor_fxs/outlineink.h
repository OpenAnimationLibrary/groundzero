#pragma once

#include "CIL.h"

#include <algorithm>
#include <cstdint>

namespace OutlineInk {

// A small stroke can rasterize entirely into mixed tone pixels. Preserve
// its ink in the Outline mask, but leave a solid stroke's fringe alone.
inline int addThinLines(const std::uint32_t *pixels, int width, int height,
                        int wrap, unsigned char *mask, const CCIL &ink) {
  if (!pixels || !mask || ink.m_nb == 0) return 0;
  auto hasFullInk = [&](int x, int y, int inkId) {
    const int x0 = x > 0 ? x - 1 : 0;
    const int y0 = y > 0 ? y - 1 : 0;
    for (int yy = y0; yy < height && yy <= y + 1; ++yy)
      for (int xx = x0; xx < width && xx <= x + 1; ++xx) {
        const auto pixel = pixels[yy * wrap + xx];
        if ((pixel & 0xff) == 0 && int(pixel >> 20) == inkId) return true;
      }
    return false;
  };

  int added = 0;
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x, ++mask) {
      const auto pixel = pixels[y * wrap + x];
      const int tone   = pixel & 0xff;
      if (tone == 0 || tone == 255 || *mask) continue;

      const int inkId = pixel >> 20;
      // Style zero is transparent. CCIL::set sorts the selected styles.
      if (!inkId ||
          !std::binary_search(ink.m_ci, ink.m_ci + ink.m_nb, inkId) ||
          hasFullInk(x, y, inkId))
        continue;
      *mask = 255;
      ++added;
    }
  return added;
}

}  // namespace OutlineInk
