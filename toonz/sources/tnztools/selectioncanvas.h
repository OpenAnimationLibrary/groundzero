#pragma once

#include "traster.h"

#include <new>

namespace SelectionCanvas {

// Keep the masked pixels in drawing coordinates. The column carries the edit.
inline TRasterP create(const TRasterP &source, const TRasterP &masked,
                       const TPoint &origin) {
  if (!source || !masked ||
      !source->getBounds().contains(masked->getBounds() + origin))
    return TRasterP();

  try {
    // A grayscale drawing produces an RGBA selection with transparency.
    TRasterP canvas = masked->create(source->getLx(), source->getLy());
    if (masked->getSize() != canvas->getSize()) canvas->clear();
    canvas->copy(masked, origin);
    canvas->setLinear(source->isLinear());
    return canvas;
  } catch (const std::bad_alloc &) {
    // Leave the floating selection available to apply or cancel.
    return TRasterP();
  }
}

}  // namespace SelectionCanvas
