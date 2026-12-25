#pragma once

#ifndef T_RENDER_SCALE_INCLUDED
#define T_RENDER_SCALE_INCLUDED

#include "tgeometry.h"

#include <cmath>
#include <string>
#include <limits>
#include <stdexcept>

// The scene stores a signed Shrink: n > 0 divides by n, n < 0 multiplies
// by abs(n). Zero is treated as 1, including when reading old scene files.
// Convert at render boundaries; image readers and individual FX still receive
// their existing positive shrink values (TRenderer resets FX shrink to 1).
namespace TRenderScale {

// UI Scale is the opposite sign of the renderer's Shrink parameter.
// Positive fractions are direct multipliers. Negative values are divisors.
inline double normalize(double scale) {
  if (!std::isfinite(scale)) return 1;
  if (std::abs(scale) > 1000000) return 1;
  scale = std::round(scale * 1000.0) / 1000.0;
  if (scale <= 0 && scale >= -1) return 1;
  return scale;
}

inline double convertScaleSign(double value) {
  return value == 0 || std::abs(value) == 1 ? 1 : -value;
}

inline int readerShrink(double shrink) {
  return shrink >= 1 && shrink <= (std::numeric_limits<int>::max)() &&
                 std::floor(shrink) == shrink
             ? static_cast<int>(shrink)
             : 1;
}

inline double factor(double shrink) {
  return shrink < 0 ? -double(shrink) : shrink > 0 ? 1.0 / shrink : 1.0;
}

inline double divisor(double shrink) {
  return shrink < 0 ? -1.0 / shrink : shrink > 0 ? double(shrink) : 1.0;
}

inline double roundedEdge(int pixels, double shrink, bool even = false) {
  const double result =
      shrink < 0 ? pixels * factor(shrink) : pixels / divisor(shrink);
  const double unit = even ? 2.0 : 1.0;
  double rounded = unit * std::round(result / unit);
  if (!std::isfinite(rounded) || rounded > (std::numeric_limits<int>::max)() ||
      rounded < (std::numeric_limits<int>::min)())
    throw std::length_error(
        "Enlarged render dimension exceeds the supported size");
  return rounded;
}

inline double length(int pixels, double shrink, bool even = false) {
  const double result = roundedEdge(pixels, shrink, even);
  return pixels > 0 && result == 0 ? (even ? 2.0 : 1.0) : result;
}

inline int pixels(int size, double shrink) {
  return static_cast<int>(length(size, shrink));
}

inline bool evenDimensions(const std::string &ext) {
  return ext == "mp4" || ext == "webm";
}

// Keep the unscaled camera's lower-left corner fixed. Render ports use that
// origin and change the extent; scaling about the center would crop the frame.
inline TAffine cameraAffine(const TDimension &resolution, double shrink) {
  const double scale  = factor(shrink);
  const double offset = 0.5 * (scale - 1.0);
  return TTranslation(offset * resolution.lx, offset * resolution.ly) *
         TScale(scale);
}

}  // namespace TRenderScale

#endif
