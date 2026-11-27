#pragma once

#ifndef T_PIXEL_ROUNDING_INCLUDED
#define T_PIXEL_ROUNDING_INCLUDED

#include "tpixel.h"

#include <algorithm>
#include <cstdint>

// Straight <-> premultiplied alpha for file formats that store straight
// colour. premult() of a 32-bit pixel rounds to nearest while depremult()
// and premult() of a 64-bit pixel truncate, so a save followed by a reopen
// moved every semi-transparent channel by up to one step, and again on every
// later save. Dividing and multiplying with rounding in both directions gives
// back every premultiplied channel up to its alpha exactly. A channel above
// its alpha has no straight form and is stored as the full value.

// Straight colour of a premultiplied pixel whose alpha is not 0.
inline void depremultRounded(TPixel32 &pix) {
  const int alpha     = pix.m;
  const auto straight = [alpha](int channel) {
    return TPixel32::Channel(
        std::min((channel * 255 + alpha / 2) / alpha, 255));
  };
  pix.r = straight(pix.r);
  pix.g = straight(pix.g);
  pix.b = straight(pix.b);
}

inline void depremultRounded(TPixel64 &pix) {
  const std::uint64_t alpha = pix.m;
  const auto straight       = [alpha](std::uint64_t channel) {
    return TPixel64::Channel(
        std::min((channel * 65535 + alpha / 2) / alpha, std::uint64_t(65535)));
  };
  pix.r = straight(pix.r);
  pix.g = straight(pix.g);
  pix.b = straight(pix.b);
}

// Premultiplied colour of a straight 64-bit pixel.
inline void premultRounded(TPixel64 &pix) {
  const std::uint64_t alpha = pix.m;
  const auto scaled         = [alpha](std::uint64_t channel) {
    return TPixel64::Channel((channel * alpha + 32767) / 65535);
  };
  pix.r = scaled(pix.r);
  pix.g = scaled(pix.g);
  pix.b = scaled(pix.b);
}

#endif
