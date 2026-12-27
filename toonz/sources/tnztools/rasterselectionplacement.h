#pragma once

#include "tgeometry.h"
#include <cmath>

namespace RasterSelectionPlacement {

struct Channels {
  double x, y, angle, scaleX, scaleY, shearX;
  TPointD pivot;
};

// The selection stays at its original position on a full-size drawing.
// Stage objects subtract the pivot before scale, shear and rotation, then
// translate to the edited center. Both centers are in inches.
inline bool compute(const TRectD &source, TPointD p00, TPointD p10, TPointD p01,
                    TPointD p11, const TPointD &dpi, Channels &out) {
  if (source.isEmpty() || source.getLx() <= 0 || source.getLy() <= 0 ||
      !(dpi.x > 0 && dpi.y > 0) || norm2(p10 + p01 - p00 - p11) > 1e-12)
    return false;  // A four-corner warp cannot be stored as an affine.

  const TPointD pivot  = (source.getP00() + source.getP11()) * 0.5;
  const TPointD center = (p00 + p11) * 0.5;
  const TPointD u      = (p10 - p00) / source.getLx();
  const TPointD v      = (p01 - p00) / source.getLy();
  const double a = u.x, b = v.x * dpi.y / dpi.x;
  const double c = u.y * dpi.x / dpi.y, d = v.y;
  const double sx = std::hypot(a, c);
  if (!(sx > 1e-10)) return false;
  const double sy = (a * d - b * c) / sx;
  if (!(std::abs(sy) > 1e-10)) return false;
  out = {center.x / dpi.x,
         center.y / dpi.y,
         std::atan2(c, a) * (180.0 / std::acos(-1.0)),
         sx,
         sy,
         (a * b + c * d) / (sx * sy),
         TPointD(pivot.x / dpi.x, pivot.y / dpi.y)};
  return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(sx) &&
         std::isfinite(sy) && std::isfinite(out.shearX) &&
         std::isfinite(out.pivot.x) && std::isfinite(out.pivot.y);
}

}  // namespace RasterSelectionPlacement
