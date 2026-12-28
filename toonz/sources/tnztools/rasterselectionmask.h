#pragma once

#include "ttoonzimage.h"
#include "trop.h"
#include "tutil.h"

#include <algorithm>
#include <mutex>
#include <iterator>
#include <utility>

// Floating selections are flattened for preview. Their sparse ink records
// travel in selection coordinates, separately from the visible CM pixels.
namespace RasterSelectionMask {
using Mask = TToonzImage::InkMask;

// The lasso was sampled from inkRaster(). Check the sampled ink itself, so
// even a transparent unpainted line is copied, but holes in the lasso are not.
inline Mask lift(const TToonzImageP &image, const TRasterCM32P &part,
                 const TPoint &origin) {
  Mask result;
  if (!image || !image->hasInkMask() || !part) return result;
  const auto mask           = image->inkMask();
  const TRasterCM32P source = image->getRaster();
  std::lock_guard<TRaster> src(*source.getPointer());
  std::lock_guard<TRaster> dst(*part.getPointer());
  for (auto s : mask) {
    const TPoint p = TPoint(s.x, s.y) - origin;
    if (!part->getBounds().contains(p)) continue;
    auto &pixel = part->pixels(p.y)[p.x];
    if (pixel.getInk() != s.ink || pixel.getTone() != s.tone) continue;
    pixel = source->pixels(s.y)[s.x];
    s.x   = p.x;
    s.y   = p.y;
    result.push_back(s);
  }
  return result;
}

// Encode the discrete mode in a private scratch raster. This never enters
// the palette. Nearest-neighbour sampling keeps each ink, tone and mode
// together.
inline TRasterCM32P tags(const Mask &mask, const TDimension &size) {
  TRasterCM32P out(size);
  out->clear();
  std::lock_guard<TRaster> lock(*out.getPointer());
  for (const auto &s : mask)
    if (out->getBounds().contains(TPoint(s.x, s.y)))
      out->pixels(s.y)[s.x] = TPixelCM32(s.ink, s.invisible ? 2 : 1, s.tone);
  return out;
}

inline void append(Mask &result, int x, int y, const TPixelCM32 &p) {
  if (p.isPurePaint() || p.getPaint() == 0) return;
  result.push_back({x, y, static_cast<unsigned short>(p.getInk()),
                    static_cast<unsigned char>(p.getTone()),
                    p.getPaint() == 2});
}

inline Mask samples(const TRasterCM32P &tags) {
  Mask result;
  std::lock_guard<TRaster> lock(*tags.getPointer());
  for (int y = 0; y < tags->getLy(); ++y) {
    const auto *row = tags->pixels(y);
    for (int x = 0; x < tags->getLx(); ++x) append(result, x, y, row[x]);
  }
  return result;
}

inline Mask transform(const Mask &mask, const TDimension &size,
                      const TAffine &aff, const TRect &clip) {
  if (mask.empty() || aff.isTranslation()) return mask;
  if (aff.det() == 0) return {};
  // Match TRop::over(out, up, pos, aff, filter)'s placement exactly. The
  // caller adds the destination origin just once, after resampling.
  const TRectD box = aff * TRectD(0, 0, size.lx - 1, size.ly - 1);
  const TRect bounds(tfloor(box.x0), tfloor(box.y0), tceil(box.x1),
                     tceil(box.y1));
  const TRect area = (bounds - bounds.getP00()) * clip;
  if (area.isEmpty()) return {};
  // Sample even one-pixel-wide selections, which the fast resampler clips.
  const auto inv    = (TTranslation(-box.getP00()) * aff).inv();
  const auto source = tags(mask, size);
  Mask result;
  std::lock_guard<TRaster> lock(*source.getPointer());
  for (int y = area.y0; y <= area.y1; ++y) {
    for (int x = area.x0; x <= area.x1; ++x) {
      const TPointD p = inv * TPointD(x, y);
      if (p.x >= -0.5 && p.y >= -0.5 && p.x < size.lx - 0.5 &&
          p.y < size.ly - 0.5)
        append(result, x, y,
               source->pixels(tfloor(p.y + 0.5))[tfloor(p.x + 0.5)]);
    }
  }
  return result;
}

// TRop::over ignores a pure-paint sample with paint 0. Transfer the source
// ink marker explicitly in that case too. A visible destination line wins
// where CM32 cannot store both strokes.
inline void place(const TToonzImageP &image, Mask incoming,
                  const TPoint &origin) {
  if (!image || incoming.empty()) return;
  const auto ras = image->getRaster();
  auto old       = image->inkMask();
  Mask merged;
  merged.reserve(old.size() + incoming.size());
  {
    std::lock_guard<TRaster> lock(*ras.getPointer());
    auto out = incoming.begin();
    for (auto s : incoming) {
      s.x += origin.x;
      s.y += origin.y;
      if (ras->getBounds().contains(TPoint(s.x, s.y)) &&
          ras->pixels(s.y)[s.x].isPurePaint())
        *out++ = s;
    }
    incoming.erase(out, incoming.end());
  }
  if (incoming.empty()) return;
  std::set_union(incoming.begin(), incoming.end(), old.begin(), old.end(),
                 std::back_inserter(merged));
  image->setInkMask({});
  {
    std::lock_guard<TRaster> lock(*ras.getPointer());
    for (const auto &s : incoming) {
      auto &pixel = ras->pixels(s.y)[s.x];
      pixel       = TPixelCM32(s.ink, pixel.getPaint(), s.tone);
    }
  }
  image->setInkMask(std::move(merged));
}
}  // namespace RasterSelectionMask
