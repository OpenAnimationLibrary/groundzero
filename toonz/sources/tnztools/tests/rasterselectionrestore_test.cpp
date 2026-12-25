#include "../rasterselectionrestore.h"
#include "trastercm.h"

#include <iostream>

namespace {
template <class Pixel>
bool roundTrip(Pixel edge, Pixel clear) {
  TRasterPT<Pixel> image(7, 5);
  image->fill(clear);
  image->lock();
  image->pixels(2)[3] = edge;
  image->pixels(0)[0] = edge;
  image->unlock();

  TRect bounds(2, 1, 4, 3);
  const TPoint origin = bounds.getP00();
  TRasterP before     = image->extract(bounds)->clone();
  image->lock();
  image->pixels(2)[3] = clear;
  image->unlock();
  image->setLinear(true);

  const TPointD pivot(1234.5, -567.25);
  TAffine placement;
  for (int i = 0; i < 360; ++i) placement = TRotation(pivot, 1.0) * placement;

  using RasterSelectionRestore::restoreIfUnchanged;
  TRasterP target = image;
  if (restoreIfUnchanged(target, before, origin, placement, true) ||
      restoreIfUnchanged(target, TRasterP(), origin, placement, false) ||
      restoreIfUnchanged(target, before, origin, TTranslation(0.001, 0),
                         false) ||
      restoreIfUnchanged(target, before, origin, TRotation(0.01), false))
    return false;

  image->lock();
  const bool stillCut = image->pixels(2)[3] == clear;
  image->unlock();
  if (!stillCut ||
      !restoreIfUnchanged(target, before, origin, placement, false))
    return false;

  bool exact = image->isLinear();
  image->lock();
  for (int y = 0; y < 5; ++y)
    for (int x = 0; x < 7; ++x) {
      const bool marked = (x == 3 && y == 2) || (x == 0 && y == 0);
      exact = exact && image->pixels(y)[x] == (marked ? edge : clear);
    }
  image->unlock();
  return exact;
}
}  // namespace

int main() {
  if (!roundTrip(TPixelCM32(13, 47, 128), TPixelCM32()) ||
      !roundTrip(TPixelCM32(31, 7, 0), TPixelCM32()) ||
      !roundTrip(TPixel32(39, 28, 5, 79), TPixel32(0, 0, 0, 0)) ||
      !roundTrip(TPixel32(9, 17, 63, 0), TPixel32(0, 0, 0, 0))) {
    std::cerr << "Selection rotation round trip failed\n";
    return 1;
  }
  return 0;
}
