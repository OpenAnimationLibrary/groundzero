#include "../rasterselectionplacement.h"

#include <iostream>

using namespace RasterSelectionPlacement;

namespace {
bool matches(const TAffine &edit, const TPointD &dpi) {
  const TRectD rect(-31.5, 7, 18.5, 32);
  Channels ch;
  if (!compute(rect, edit * rect.getP00(), edit * rect.getP10(),
               edit * rect.getP01(), edit * rect.getP11(), dpi, ch))
    return false;
  const TAffine toInches = TScale(1 / dpi.x, 1 / dpi.y);
  const TAffine column =
      TTranslation(ch.x, ch.y) * TRotation(ch.angle) *
      TAffine(1, ch.shearX, 0, 0, 1, 0) * TScale(ch.scaleX, ch.scaleY) *
      TTranslation(-ch.pivot);
  const TPointD center = (rect.getP00() + rect.getP11()) * 0.5;
  return areAlmostEqual(ch.pivot, toInches * center, 1e-10) &&
         areEquals(column * toInches, toInches * edit, 1e-10);
}
}  // namespace

int main() {
  Channels ch;
  const TRectD r(0, 0, 1, 1);
  if (!matches(TAffine(), TPointD(72, 72)) ||
      !matches(TTranslation(12.5, -26.25), TPointD(100, 120)) ||
      !matches(TRotation(TPointD(90, -24), 37), TPointD(120, 90)) ||
      !matches(TAffine(1, 0.25, 0, -0.5, 1, 4), TPointD(96, 72)) ||
      !matches(TTranslation(-7, 8) * TRotation(-91) * TScale(-2, 0.5),
               TPointD(144, 144)) ||
      compute(r, r.getP00(), r.getP10(), r.getP01(), TPointD(2, 1),
              TPointD(72, 72), ch) ||
      compute(r, r.getP00(), r.getP00(), r.getP01(), r.getP01(),
              TPointD(72, 72), ch)) {
    std::cerr << "Incorrect selection column placement\n";
    return 1;
  }
  return 0;
}
