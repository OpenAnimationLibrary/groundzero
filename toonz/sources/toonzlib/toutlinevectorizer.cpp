#include "toonz/tcenterlinevectorizer.h"

// TnzCore includes
#include "tpalette.h"
#include "trastercm.h"
#include "ttoonzimage.h"
#include "tregion.h"
#include "tstroke.h"
#include "trasterimage.h"
#include "tmathutil.h"
#include "tcolorstyles.h"

// tcg includes
#include "tcg/tcg_numeric_ops.h"

// STD includes
#include <cmath>
#include <functional>

//=========================================================

static bool isPointInRegion(TPointD p, TRegion *r) {
  int i;
  for (i = 0; i < 5; i++) {
    double stepX = i * 0.2;
    int j;
    for (j = 0; j < 5; j++) {
      double stepY = j * 0.2;
      if (r->contains(TPointD(p.x + stepX, p.y + stepY))) return true;
    }
  }
  return false;
}

//------------------------------------------------------

// Se findInk == true :
//    trova il punto piu' vicino a p con ink puro e restituisce true se e'
//    contenuto nella regione
// Se findInk == false :
//    Trova il punto piu' vicino a p con paint puro e restituisce true se e'
//    contenuto nella regione

//(Daniele) Aggiunti controlli per evitare uscite dai bounds

static bool isNearestInkOrPaintInRegion(bool findInk, const TRasterCM32P &ras,
                                        TRegion *r, const TAffine &aff,
                                        const TPoint &p) {
  bool isTheLastSquare = false;
  int mx, my, Mx, My;
  int i;

  for (i = 1; i <= 100; i++) {
    int j, t, s, e;
    if (p.x - i >= 0) {
      my = std::max(p.y - i, 0);
      My = std::min(p.y + i, ras->getLy() - 1);
      for (j = my; j <= My; j++) {
        TPixelCM32 col = ras->pixels(j)[p.x - i];
        int tone       = col.getTone();
        if ((findInk && tone == 0) || (!findInk && tone == 255)) {
          if (isPointInRegion(aff * TPointD(double(p.x - i), double(j)), r))
            return true;
          else
            isTheLastSquare = true;
        }
      }
    }
    if (p.y + i < ras->getLy()) {
      mx = std::max(p.x - i + 1, 0);
      Mx = std::min(p.x + i, ras->getLx() - 1);
      for (t = mx; t <= Mx; t++) {
        TPixelCM32 col = ras->pixels(p.y + i)[t];
        int tone       = col.getTone();
        if ((findInk && tone == 0) || (!findInk && tone == 255)) {
          if (isPointInRegion(aff * TPointD(double(t), double(p.y + i)), r))
            return true;
          else
            isTheLastSquare = true;
        }
      }
    }
    if (p.x + i < ras->getLx()) {
      my = std::max(p.y - i, 0);
      My = std::min(p.y + i - 1, ras->getLy() - 1);
      for (s = my; s <= My; s++) {
        TPixelCM32 col = ras->pixels(s)[p.x + i];
        int tone       = col.getTone();
        if ((findInk && tone == 0) || (!findInk && tone == 255)) {
          if (isPointInRegion(aff * TPointD(double(p.x + i), double(s)), r))
            return true;
          else
            isTheLastSquare = true;
        }
      }
    }
    if (p.y - i >= 0) {
      mx = std::max(p.x - i + 1, 0);
      Mx = std::min(p.x + i - 1, ras->getLx() - 1);
      for (e = mx; e <= Mx; e++) {
        TPixelCM32 col = ras->pixels(p.y - i)[e];
        int tone       = col.getTone();
        if ((findInk && tone == 0) || (!findInk && tone == 255)) {
          if (isPointInRegion(aff * TPointD(double(e), double(p.y - i)), r))
            return true;
          else
            isTheLastSquare = true;
        }
      }
    }

    if (isTheLastSquare) return false;
  }

  return false;
}

//======================================================

inline bool isBright(const TPixelCM32 &pix, int threshold) {
  return pix.getTone() >= threshold;
}

inline bool isBright(const TPixelGR8 &pix, int threshold) {
  return pix.value >= threshold;
}

inline bool isBright(const TPixel32 &pix, int threshold) {
  // Using Value in HSV color model
  return std::max(pix.r, std::max(pix.g, pix.b)) >= threshold * (pix.m / 255.0);

  // Using Lightness in HSL color model
  // return (max(pix.r,max(pix.g,pix.b)) + min(pix.r,min(pix.g,pix.b))) / 2.0
  //  >= threshold * (pix.m / 255.0);

  // Using (relative) Luminance
  // return 0.2126 * pix.r + 0.7152 * pix.g + 0.0722 * pix.b >= threshold *
  // (pix.m / 255.0);
}

//------------------------------------------------------

inline bool isDark(const TPixelCM32 &pix, int threshold) {
  return !isBright(pix, threshold);
}

inline bool isDark(const TPixelGR8 &pix, int threshold) {
  return !isBright(pix, threshold);
}

inline bool isDark(const TPixelRGBM32 &pix, int threshold) {
  return !isBright(pix, threshold);
}

//------------------------------------------------------

template <typename Pix, typename Selector>
bool getInternalPoint(const TRasterPT<Pix> &ras, const Selector &sel,
                      const TAffine &inverse, const VectorizerConfiguration &c,
                      const TRegion *region, TPointD &p) {
  struct Locals {
    const TRasterPT<Pix> &m_ras;
    const Selector &m_sel;
    const TAffine &m_inverse;
    double m_pixelSize;
    const TRegion &m_region;

    static bool contains(const TRegion &region, const TPointD &p) {
      return region.getBBox().contains(p) &&
             (region.leftScanlineIntersections(p.x, p.y) % 2);
    }

    bool contains(const TPointD &p) {
      if (!contains(m_region, p)) return false;

      UINT sr, srCount = m_region.getSubregionCount();
      for (sr = 0; sr != srCount; ++sr) {
        if (contains(*m_region.getSubregion(sr), p)) return false;
      }

      return true;
    }

    // Subdivide the output scanline in even intervals, and sample each's
    // midpoint
    bool sampleMidpoints(TPointD &p, double x0, double x1, double y,
                         int intervalsCount) {
      const double iCountD = intervalsCount;

      for (int i = 0; i != intervalsCount; ++i) {
        double i_x0 = tcg::numeric_ops::lerp(x0, x1, i / iCountD),
               i_x1 = tcg::numeric_ops::lerp(x0, x1, (i + 1) / iCountD);

        if (sample(p = TPointD(0.5 * (i_x0 + i_x1), y))) return true;
      }

      return false;
    }

    // Sample the output scanline's midpoint
    bool sample(TPointD &point) {
      return (contains(point) &&
              adjustPoint(point)  // Ensures that point is inRaster()
              && selected(point));
    }

    TPoint toRaster(const TPointD &p) {
      const TPointD &pRasD = m_inverse * p;
      return TPoint(pRasD.x, pRasD.y);
    }

    bool inRaster(const TPointD &point) {
      const TPoint &pRas = toRaster(point);
      return (pRas.x >= 0 && pRas.x < m_ras->getLx() && pRas.y >= 0 &&
              pRas.y < m_ras->getLy());
    }

    bool selected(const TPointD &point) {
      assert(inRaster(point));

      const TPoint &pRas = toRaster(point);
      return m_sel(m_ras->pixels(pRas.y)[pRas.x]);
    }

    bool adjustPoint(TPointD &p) {
      const TRectD &bbox = m_region.getBBox();
      const double tol   = std::max(1e-1 * m_pixelSize, 1e-4);

      TPointD newP = p;
      {
        // Adjust along x axis
        int iCount = scanlineIntersectionsBefore(newP.x, newP.y, true);

        double in0 = newP.x, out0 = bbox.x0, in1 = newP.x, out1 = bbox.x1;

        isolateBorderX(in0, out0, newP.y, iCount, tol);
        isolateBorderX(in1, out1, newP.y, iCount, tol);

        newP = TPointD(0.5 * (in0 + in1), newP.y);
        assert(scanlineIntersectionsBefore(newP.x, newP.y, true) == iCount);
      }
      {
        // Adjust along y axis
        int iCount = scanlineIntersectionsBefore(newP.x, newP.y, false);

        double in0 = newP.y, out0 = bbox.y0, in1 = newP.y, out1 = bbox.y1;

        isolateBorderY(newP.x, in0, out0, iCount, tol);
        isolateBorderY(newP.x, in1, out1, iCount, tol);

        newP = TPointD(newP.x, 0.5 * (in0 + in1));
        assert(scanlineIntersectionsBefore(newP.x, newP.y, false) == iCount);
      }

      return inRaster(newP) ? (p = newP, true) : false;
    }

    void isolateBorderX(double &xIn, double &xOut, double y, int iCount,
                        const double tol) {
      assert(scanlineIntersectionsBefore(xIn, y, true) == iCount);

      while (true) {
        // Subdivide current interval
        double mid = 0.5 * (xIn + xOut);

        if (scanlineIntersectionsBefore(mid, y, true) == iCount)
          xIn = mid;
        else
          xOut = mid;

        if (std::abs(xOut - xIn) < tol) break;
      }
    }

    void isolateBorderY(double x, double &yIn, double &yOut, int iCount,
                        const double tol) {
      assert(scanlineIntersectionsBefore(x, yIn, false) == iCount);

      while (true) {
        // Subdivide current interval
        double mid = 0.5 * (yIn + yOut);

        if (scanlineIntersectionsBefore(x, mid, false) == iCount)
          yIn = mid;
        else
          yOut = mid;

        if (std::abs(yOut - yIn) < tol) break;
      }
    }

    int scanlineIntersectionsBefore(double x, double y, bool hor) {
      int result = m_region.scanlineIntersectionsBefore(x, y, hor);

      UINT sr, srCount = m_region.getSubregionCount();
      for (sr = 0; sr != srCount; ++sr)
        result +=
            m_region.getSubregion(sr)->scanlineIntersectionsBefore(x, y, hor);

      return result;
    }

  } locals = {ras, sel, inverse, c.m_thickScale, *region};

  assert(region);

  const TRectD &regionBBox = region->getBBox();
  double regionMidY        = 0.5 * (regionBBox.y0 + regionBBox.y1);

  int ic, icEnd = tceil((regionBBox.x1 - regionBBox.x0) / c.m_thickScale) +
                  1;  // Say you have 4 pixels, in [0, 4]. We want to
                      // have at least 4 intervals where midpoints are
                      // taken - so end intervals count is 5.
  for (ic = 1; ic < icEnd; ic *= 2) {
    if (locals.sampleMidpoints(p, regionBBox.x0, regionBBox.x1, regionMidY, ic))
      return true;
  }

  return false;
}

//=========================================================

//(Daniele)

// Taking lone, unchecked points is dangerous - they could lie inside
// region r and still have a wrong color (for example, if they lie
//*on* a boundary stroke).
// Plus, over-threshold regions should always be considered black.

// In order to improve this, we search a 4way-local-brightest
// neighbour of p. Observe that, however, it may still lie outside r;
// would that happen, p was not significative in the first place.
//---------------------------------------------------------------

inline TPixel32 takeLocalBrightest(const TRaster32P rr, TRegion *r,
                                   const VectorizerConfiguration &c,
                                   TPoint &p) {
  TPoint pMax;

  while (r->contains(c.m_affine * convert(p))) {
    pMax = p;
    if (p.x > 0 && rr->pixels(p.y)[p.x - 1] > rr->pixels(pMax.y)[pMax.x])
      pMax = TPoint(p.x - 1, p.y);
    if (p.x < rr->getLx() - 1 &&
        rr->pixels(p.y)[p.x + 1] > rr->pixels(pMax.y)[pMax.x])
      pMax = TPoint(p.x + 1, p.y);
    if (p.y > 0 && rr->pixels(p.y - 1)[p.x] > rr->pixels(pMax.y)[pMax.x])
      pMax = TPoint(p.x, p.y - 1);
    if (p.y < rr->getLy() - 1 &&
        rr->pixels(p.y + 1)[p.x] > rr->pixels(pMax.y)[pMax.x])
      pMax = TPoint(p.x, p.y + 1);

    if (p == pMax) break;

    p = pMax;
  }

  if (!isBright(rr->pixels(p.y)[p.x], c.m_threshold))
    return TPixel32::Black;
  else
    return rr->pixels(p.y)[p.x];
}

//------------------------------------------------------

inline TPixel32 takeLocalBrightest(const TRasterGR8P rgr, TRegion *r,
                                   const VectorizerConfiguration &c,
                                   TPoint &p) {
  TPoint pMax;

  while (r->contains(c.m_affine * convert(p))) {
    pMax = p;
    if (p.x > 0 && rgr->pixels(pMax.y)[pMax.x] < rgr->pixels(p.y)[p.x - 1])
      pMax = TPoint(p.x - 1, p.y);
    if (p.x < rgr->getLx() - 1 &&
        rgr->pixels(pMax.y)[pMax.x] < rgr->pixels(p.y)[p.x + 1])
      pMax = TPoint(p.x + 1, p.y);
    if (p.y > 0 && rgr->pixels(pMax.y)[pMax.x] < rgr->pixels(p.y - 1)[p.x])
      pMax = TPoint(p.x, p.y - 1);
    if (p.y < rgr->getLy() - 1 &&
        rgr->pixels(pMax.y)[pMax.x] < rgr->pixels(p.y + 1)[p.x])
      pMax = TPoint(p.x, p.y + 1);

    if (p == pMax) break;

    p = pMax;
  }

  if (!isBright(rgr->pixels(p.y)[p.x], c.m_threshold))
    return TPixel32::Black;
  else {
    int val = rgr->pixels(p.y)[p.x].value;
    return TPixel32(val, val, val, 255);
  }
}

//---------------------------------------------------------------

inline TPixel32 takeLocalDarkest(const TRaster32P rr, TRegion *r,
                                 const VectorizerConfiguration &c, TPoint &p) {
  TPoint pMax;

  while (r->contains(c.m_affine * convert(p)))  // 1
  {
    pMax = p;
    if (p.x > 0 && rr->pixels(p.y)[p.x - 1] < rr->pixels(pMax.y)[pMax.x])
      pMax = TPoint(p.x - 1, p.y);
    if (p.x < rr->getLx() - 1 &&
        rr->pixels(p.y)[p.x + 1] < rr->pixels(pMax.y)[pMax.x])
      pMax = TPoint(p.x + 1, p.y);
    if (p.y > 0 && rr->pixels(p.y - 1)[p.x] < rr->pixels(pMax.y)[pMax.x])
      pMax = TPoint(p.x, p.y - 1);
    if (p.y < rr->getLy() - 1 &&
        rr->pixels(p.y + 1)[p.x] < rr->pixels(pMax.y)[pMax.x])
      pMax = TPoint(p.x, p.y + 1);

    if (p == pMax) break;

    p = pMax;
  }

  return rr->pixels(p.y)[p.x];
}

//------------------------------------------------------

inline TPixel32 takeLocalDarkest(const TRasterGR8P rgr, TRegion *r,
                                 const VectorizerConfiguration &c, TPoint &p) {
  TPoint pMax;

  while (r->contains(c.m_affine * convert(p))) {
    pMax = p;
    if (p.x > 0 && rgr->pixels(p.y)[p.x - 1] < rgr->pixels(pMax.y)[pMax.x])
      pMax = TPoint(p.x - 1, p.y);
    if (p.x < rgr->getLx() - 1 &&
        rgr->pixels(p.y)[p.x + 1] < rgr->pixels(pMax.y)[pMax.x])
      pMax = TPoint(p.x + 1, p.y);
    if (p.y > 0 && rgr->pixels(p.y - 1)[p.x] < rgr->pixels(pMax.y)[pMax.x])
      pMax = TPoint(p.x, p.y - 1);
    if (p.y < rgr->getLy() - 1 &&
        rgr->pixels(p.y + 1)[p.x] < rgr->pixels(pMax.y)[pMax.x])
      pMax = TPoint(p.x, p.y + 1);

    if (p == pMax) break;

    p = pMax;
  }

  int val = rgr->pixels(p.y)[p.x].value;
  return TPixel32(val, val, val, 255);
}

//=================================================================
//  Vectorizer Core
//-----------------------------------------------------------------

void VectorizerCore::applyFillColors(TRegion *r, const TRasterP &ras,
                                     TPalette *palette,
                                     const CenterlineConfiguration &c,
                                     int regionCount) {
  auto const alwaysTrue = [](const TPixelCM32 &) { return true; };

  TRasterCM32P rt = ras;
  TRaster32P rr   = ras;
  TRasterGR8P rgr = ras;

  assert(rt || rr || rgr);

  bool isBrightRegion = true;
  {
    unsigned int e, edgesCount = r->getEdgeCount();
    for (e = 0; e < edgesCount; ++e) {
      if (isInkRegionEdge(r->getEdge(e)->m_s)) {
        if (r->getEdge(e)->m_w0 > r->getEdge(e)->m_w1) isBrightRegion = false;
        break;
      }
      if (isInkRegionEdgeReversed(r->getEdge(e)->m_s)) {
        if (r->getEdge(e)->m_w0 < r->getEdge(e)->m_w1) isBrightRegion = false;
        break;
      }
    }
  }

  TAffine inverse = c.m_affine.inv();
  TPointD pd;

  typedef bool (*cm_func)(const TPixelCM32 &, int);
  typedef bool (*rgbm_func)(const TPixelRGBM32 &, int);
  typedef bool (*gr_func)(const TPixelGR8 &, int);

  bool tookPoint =
      isBrightRegion
          ? rt ? getInternalPoint(
                     rt,
                     std::bind(cm_func(isBright), std::placeholders::_1,
                               c.m_threshold),
                     inverse, c, r, pd) ||
                     // If no bright pixel could be found,
                     getInternalPoint(rt, alwaysTrue, inverse, c, r,
                                      pd)
               :  // then any pixel inside the region
                rr ? getInternalPoint(
                         rr,
                         std::bind(rgbm_func(isBright), std::placeholders::_1,
                                   c.m_threshold),
                         inverse, c, r, pd)
                   :  // must suffice.
                    getInternalPoint(
                        rgr,
                        std::bind(gr_func(isBright), std::placeholders::_1,
                                  c.m_threshold),
                        inverse, c, r, pd)
          : rt ? getInternalPoint(
                     rt,
                     std::bind(cm_func(isDark), std::placeholders::_1,
                               c.m_threshold),
                     inverse, c, r, pd)
               : rr ? getInternalPoint(
                          rr,
                          std::bind(rgbm_func(isDark), std::placeholders::_1,
                                    c.m_threshold),
                          inverse, c, r, pd)
                    : getInternalPoint(
                          rgr,
                          std::bind(gr_func(isDark), std::placeholders::_1,
                                    c.m_threshold),
                          inverse, c, r, pd);

  if (tookPoint) {
    pd = inverse * pd;
    TPoint p(pd.x, pd.y);  // The same thing that happened inside
                           // getInternalPoint()
    if (ras->getBounds().contains(p)) {
      int styleId = 0;

      if (rt) {
        TPixelCM32 col = rt->pixels(p.y)[p.x];
        styleId        = isBrightRegion
                      ? col.getPaint()
                      : col.getInk();  // Only paint colors with centerline
      }                                // vectorization
      else {
        TPixel32 color;

        // Update color found to local brightness-extremals
        if (rr) {
          color = isBrightRegion ? takeLocalBrightest(rr, r, c, p)
                                 : takeLocalDarkest(rr, r, c, p);
        } else {
          color = isBrightRegion ? takeLocalBrightest(rgr, r, c, p)
                                 : takeLocalDarkest(rgr, r, c, p);
        }

        if (color.m != 0) {
          styleId           = palette->getClosestStyle(color);
          TPixel32 oldColor = palette->getStyle(styleId)->getMainColor();
          if (!(isAlmostZero(double(oldColor.r - color.r), 15.0) &&
                isAlmostZero(double(oldColor.g - color.g), 15.0) &&
                isAlmostZero(double(oldColor.b - color.b), 15.0))) {
            styleId = palette->getStyleCount();
            palette->getStylePage(1)->insertStyle(1, color);
            palette->setStyle(styleId, color);
          }
        }
      }

      ++regionCount;
      r->setStyle(styleId);
    }
  }

  for (int i = 0; i < (int)r->getSubregionCount(); ++i)
    applyFillColors(r->getSubregion(i), ras, palette, c, regionCount);
}

//-----------------------------------------------------------------

void VectorizerCore::applyFillColors(TVectorImageP vi, const TImageP &img,
                                     TPalette *palette,
                                     const VectorizerConfiguration &c) {
  const CenterlineConfiguration &centConf =
      static_cast<const CenterlineConfiguration &>(c);

  // If configuration is not set for color fill at all, quit.
  if (c.m_leaveUnpainted && !c.m_outline && !c.m_alignBoundaryStrokesDirection)
    return;

  TToonzImageP ti  = img;
  TRasterImageP ri = img;

  assert(ti || ri);
  TRasterP ras = ti ? TRasterP(ti->getRaster()) : TRasterP(ri->getRaster());

  vi->findRegions();

  int r, regionsCount = vi->getRegionCount();
  // filling colors in outline mode is done in tnewoutlinevectorize.cpp
  for (r = 0; r < regionsCount; ++r)
    applyFillColors(vi->getRegion(r), ras, palette, centConf,
                    1);  // 1 - c.m_makeFrame;

  clearInkRegionFlags(vi);
}

namespace {
struct StrokeData {
  UCHAR m_hasColor, m_hasRegion;
};

// found the shape boundaries and recognize their stroke direction.
// based on the function getBoundaries() in levelselection.cpp
void alignBoundariesDirection(TVectorImageP vi) {
  enum { FORWARD = 0x1, BACKWARD = 0x2, INTERNAL = FORWARD | BACKWARD };

  struct locals {
    static void markEdges(const TRegion &region, std::vector<StrokeData> &sData,
                          bool parentRegionHasColor) {
      bool regionHasColor = (region.getStyle() != 0);

      // Traverse region edges, marking associated strokes accordingly
      UINT e, eCount = region.getEdgeCount();
      for (e = 0; e != eCount; ++e) {
        const TEdge &ed = *region.getEdge(e);
        assert(ed.m_s);

        int strokeIdx = ed.m_index;
        if (strokeIdx >= 0)  // Could be <0 in case the corresponding
        {                    // stroke is a region 'closure' (autoclose)
          assert(0 <= strokeIdx && strokeIdx < sData.size());

          StrokeData &sd = sData[strokeIdx];

          UCHAR side = (ed.m_w1 > ed.m_w0) ? FORWARD : BACKWARD;

          sd.m_hasRegion |= side;
          if (regionHasColor) sd.m_hasColor |= side;
        }
      }

      if (parentRegionHasColor) {
        // Mark non-region edge sides with color
        for (e = 0; e != eCount; ++e) {
          const TEdge &ed = *region.getEdge(e);
          assert(ed.m_s);

          int strokeIdx = ed.m_index;
          if (strokeIdx >= 0) {
            StrokeData &sd = sData[strokeIdx];
            sd.m_hasColor |= (INTERNAL & ~sd.m_hasRegion);
          }
        }
      }

      // Mark recursively on sub-regions
      UINT sr, srCount = region.getSubregionCount();
      for (sr = 0; sr != srCount; ++sr)
        markEdges(*region.getSubregion(sr), sData, regionHasColor);
    }
  };  // locals

  std::vector<StrokeData> sData(vi->getStrokeCount());

  // Traverse regions, mark each stroke edge with the side a COLORED region is
  // on
  UINT r, rCount = vi->getRegionCount();
  for (r = 0; r != rCount; ++r)
    locals::markEdges(*vi->getRegion(r), sData, false);

  UINT s, sCount = vi->getStrokeCount();
  for (s = 0; s != sCount; ++s) {
    // Strokes not appearing as region edges must be checked for region
    // inclusion separately
    if (!sData[s].m_hasRegion) {
      TRegion *parentRegion = vi->getRegion(vi->getStroke(s)->getPoint(0.5));

      if (parentRegion && parentRegion->getStyle())
        sData[s].m_hasColor = INTERNAL;
    }

    // flip the stroke here
    if (sData[s].m_hasColor == FORWARD) vi->getStroke(s)->changeDirection();
  }
}
void removeFillColors(TRegion *r) {
  UINT i, edgeCount = r->getEdgeCount();
  for (i = 0; i < edgeCount; ++i) {
    r->getEdge(i)->setStyle(0);
  }
  // Build the color for its sub-regions
  int j, rCount = r->getSubregionCount();
  for (j = 0; j < rCount; ++j) removeFillColors(r->getSubregion(j));
}

void removeFillColors(TVectorImageP vi) {
  int i, rCount = vi->getRegionCount();
  for (i = 0; i < rCount; ++i) {
    removeFillColors(vi->getRegion(i));
  }
}
}  // namespace

//=================================================================

TVectorImageP VectorizerCore::vectorize(const TImageP &img,
                                        const VectorizerConfiguration &c,
                                        TPalette *plt) {
  TVectorImageP vi;

  if (c.m_outline)
    vi = newOutlineVectorize(
        img, static_cast<const NewOutlineConfiguration &>(c), plt);
  else {
    TImageP img2(img);
    vi = centerlineVectorize(
        img2, static_cast<const CenterlineConfiguration &>(c), plt);

    if (vi) {
      for (int i = 0; i < (int)vi->getStrokeCount(); ++i) {
        TStroke *stroke = vi->getStroke(i);

        for (int j = 0; j < stroke->getControlPointCount(); ++j) {
          TThickPoint p = stroke->getControlPoint(j);
          p             = TThickPoint(c.m_affine * p, c.m_thickScale * p.thick);

          stroke->setControlPoint(j, p);
        }
      }

      applyFillColors(vi, img2, plt, c);
    }
  }
  // align boundary strokes direction; a cancelled run has no image to align
  if (c.m_alignBoundaryStrokesDirection && vi) {
    alignBoundariesDirection(vi);
    vi->validateRegions(false);
    vi->findRegions();
    if (c.m_leaveUnpainted) removeFillColors(vi);
  }

  return vi;
}

//-----------------------------------------------------------------

void VectorizerCore::emitPartialDone(void) {
  emit partialDone(m_currPartial++, m_totalPartials);
}

//-----------------------------------------------------------------
/*
void VectorizerCore::emitPartialDone(int current)
{
  m_currPartial= current;
  emit partialDone(current, m_totalPartials);
}
*/
