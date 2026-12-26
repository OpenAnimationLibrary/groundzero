#pragma once

#include "traster.h"

namespace RasterSelectionRestore {

// Use coefficient tolerances, not TAffine::isIdentity's squared error.
// A full turn around an off-origin pivot leaves tiny translation residuals
// that can otherwise change the floor/ceil of the destination bounds.
inline bool restoreIfUnchanged(const TRasterP &target, const TRasterP &before,
                               const TPoint &origin, const TAffine &placement,
                               bool pasted) {
  if (pasted || !before || !target || !areEquals(placement, TAffine(), 1e-9))
    return false;

  // TRaster::copy also transfers the source's linear color flag.
  const bool linear = target->isLinear();
  target->copy(before, origin);
  target->setLinear(linear);
  return true;
}

}  // namespace RasterSelectionRestore
