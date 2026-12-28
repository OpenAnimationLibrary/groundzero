#include "../rasterselectionrestore.h"
#include "../rasterselectionmask.h"
#include "../selectioncanvas.h"
#include "trastercm.h"

#include <iostream>

namespace {
bool reversibleSelection() {
  using RasterSelectionMask::lift;
  using RasterSelectionMask::place;
  using RasterSelectionMask::samples;
  using RasterSelectionMask::tags;
  using RasterSelectionMask::transform;
  TRasterCM32P source(12, 8);
  source->clear();
  {
    std::lock_guard<TRaster> lock(*source.getPointer());
    source->pixels(2)[3] = TPixelCM32(5, 0, 0);
    source->pixels(2)[4] = TPixelCM32(6, 0, 128);
    source->pixels(2)[5] = TPixelCM32(7, 4, 48);
  }
  TToonzImageP image(source, source->getBounds());
  const TToonzImage::InkMask original{
      {3, 2, 5, 0, false}, {4, 2, 6, 128, false}, {5, 2, 7, 48, true}};
  image->setInkMask(original);
  TRect bounds(3, 2, 5, 3);
  TRasterCM32P part = image->inkRaster()->extract(bounds)->clone();
  part->lock();
  part->pixels(0)[1] = TPixelCM32();  // Hole in a lasso.
  part->unlock();
  const auto mask = lift(image, part, bounds.getP00());
  const TToonzImage::InkMask expected{{0, 0, 5, 0, false}, {2, 0, 7, 48, true}};
  if (mask != expected || samples(tags(mask, part->getSize())) != expected ||
      transform(mask, part->getSize(), TTranslation(2, 1), part->getBounds()) !=
          expected ||
      transform(mask, part->getSize(), TScale(-1, 1), part->getBounds()) !=
          TToonzImage::InkMask{{0, 0, 7, 48, true}, {2, 0, 5, 0, false}})
    return false;

  TRasterCM32P kept = SelectionCanvas::create(source, part, bounds.getP00());
  TToonzImageP result(kept, TRect());
  place(result, mask, bounds.getP00());
  if (result->inkMask() !=
      TToonzImage::InkMask{original.front(), original.back()})
    return false;

  TRasterCM32P target(6, 6);
  target->fill(TPixelCM32(0, 11, 255));
  TToonzImageP pasted(target, target->getBounds());
  target->lock();
  target->pixels(1)[1] = TPixelCM32(8, 11, 90);
  target->pixels(2)[1] = TPixelCM32(10, 11, 40);
  target->pixels(2)[3] = TPixelCM32(9, 11, 80);
  target->unlock();
  pasted->setInkMask({{1, 1, 8, 90, true}, {3, 2, 9, 80, false}});
  TRop::over(target, part, TPoint(1, 1));
  place(pasted, mask, TPoint(1, 1));
  place(pasted, {mask.front()}, TPoint(1, 2));  // Existing visible ink wins.
  if (pasted->inkMask() != TToonzImage::InkMask{{1, 1, 5, 0, false},
                                                {3, 1, 7, 48, true},
                                                {3, 2, 9, 80, false}})
    return false;
  pasted->setInkMask({});
  std::lock_guard<TRaster> lock(*target.getPointer());
  return target->pixels(1)[1] == TPixelCM32(5, 11, 0) &&
         target->pixels(1)[2] == TPixelCM32(0, 11, 255) &&
         target->pixels(1)[3] == TPixelCM32(7, 4, 48) &&
         target->pixels(2)[1] == TPixelCM32(10, 11, 40) &&
         target->pixels(2)[3] == TPixelCM32(9, 11, 80);
}

template <class Pixel>
bool keepOnCanvas(Pixel edge, Pixel clear) {
  TRasterPT<Pixel> source(11, 7), masked(3, 2);
  source->fill(edge);
  source->setLinear(true);
  masked->fill(edge);
  masked->lock();
  masked->pixels(1)[0] = clear;  // Outside a lasso, inside its bounds.
  masked->unlock();

  const TPoint origin(8, 5);
  TRasterPT<Pixel> kept = SelectionCanvas::create(source, masked, origin);
  if (!kept || kept->getSize() != source->getSize() || !kept->isLinear())
    return false;

  bool exact = true;
  kept->lock();
  for (int y = 0; y < kept->getLy(); ++y)
    for (int x = 0; x < kept->getLx(); ++x) {
      const bool marked = (y == 5 && x >= 8) || (y == 6 && x >= 9);
      exact = exact && kept->pixels(y)[x] == (marked ? edge : clear);
    }
  kept->unlock();

  // A later stroke at the opposite corner must fit on the same canvas.
  TRasterPT<Pixel> dab(1, 1);
  dab->fill(edge);
  kept->copy(dab, TPoint());
  kept->lock();
  exact = exact && kept->pixels(0)[0] == edge && kept->pixels(6)[10] == edge;
  kept->unlock();
  return exact;
}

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
  if (!reversibleSelection()) {
    std::cerr << "Reversible ink lost while lifting, keeping or pasting\n";
    return 1;
  }
  if (!keepOnCanvas(TPixelCM32(13, 47, 128), TPixelCM32()) ||
      !keepOnCanvas(TPixel32(39, 28, 5, 79), TPixel32(0, 0, 0, 0))) {
    std::cerr << "Kept selection lost canvas space or masked pixels\n";
    return 1;
  }
  if (!roundTrip(TPixelCM32(13, 47, 128), TPixelCM32()) ||
      !roundTrip(TPixelCM32(31, 7, 0), TPixelCM32()) ||
      !roundTrip(TPixel32(39, 28, 5, 79), TPixel32(0, 0, 0, 0)) ||
      !roundTrip(TPixel32(9, 17, 63, 0), TPixel32(0, 0, 0, 0))) {
    std::cerr << "Selection rotation round trip failed\n";
    return 1;
  }
  return 0;
}
