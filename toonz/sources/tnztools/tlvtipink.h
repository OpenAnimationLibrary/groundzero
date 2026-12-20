#pragma once

namespace TlvTipInk {
// TLV stores one ink index per pixel. Keep the paint index and use the
// strongest ink at overlaps, as in the MyPaint-to-CM conversion.
template <class Pixel>
Pixel apply(const Pixel &old, int style, int coverage, bool pencil,
            bool lockAlpha, bool behind) {
  if (pencil) coverage = coverage >= 128 ? 255 : 0;
  if (!coverage || (behind && old.getTone() < 255)) return old;
  if (lockAlpha && old.getTone() == 255 && !old.getPaint()) return old;

  const int inverse = 255 - coverage;
  if (old.getInk() != style && old.getTone() < inverse) return old;
  int tone = old.getInk() == style ? old.getTone() * inverse / 255 : inverse;
  if (lockAlpha) tone = old.getTone();
  return Pixel(style, old.getPaint(), tone);
}
}  // namespace TlvTipInk
