#pragma once

//-----------------------------------------------------------------------------
//  drawutil.h:
//    Private header to common function in drawcurves.cpp and drawregions.cpp
//-----------------------------------------------------------------------------

#ifndef DRAWUTIL_H
#define DRAWUTIL_H

#include "tgl.h"
//#include "traster.h"
//#include "tcurves.h"
//#include "tregion.h"

class TRegion;

#undef DVAPI
#undef DVVAR
#ifdef TVECTORIMAGE_EXPORTS
#define DVAPI DV_EXPORT_API
#define DVVAR DV_EXPORT_VAR
#else
#define DVAPI DV_IMPORT_API
#define DVVAR DV_IMPORT_VAR
#endif

//=============================================================================

//! structure with information about texture to create
struct TextureInfoForGL {
  //  GLenum target,
  //  GLint level,
  GLint internalformat;
  GLsizei width;
  GLsizei height;
  // GLint border,
  GLenum format;
  GLenum type;
  const GLvoid *pixels;
};

//=============================================================================

/**
 *
 */
DVAPI TRasterP prepareTexture(const TRasterP &ras, TextureInfoForGL &texinfo);

/**
 *
 */
DVAPI double computeStep(const TStroke &s, double pixelSize);

/**
 *  Draw stroke centerline between parameters from and to.
 */
DVAPI void drawStrokeCenterline(const TStroke &stroke, double pixelSize,
                                double from = 0.0, double to = 1.0);

DVAPI void stroke2polyline(std::vector<TPointD> &pnts, const TStroke &stroke,
                           double pixelSize, double w0 = 0.0, double w1 = 1.0,
                           bool lastRepeatable = false);

DVAPI void region2polyline(std::vector<T3DPointD> &pnts, const TRegion *region,
                           double pixeSize);

DVAPI TStroke *makeEllipticStroke(double thick, TPointD center, double radiusX,
                                  double radiusY);

/**
 *  The closed stroke the Geometric tool's Rectangle draws on a vector image:
 *  17 control points from the corner (x1, y1), counterclockwise with y up,
 *  each corner flanked by points 0.01 away so it stays sharp. `rect` must be
 *  normalized (x0 <= x1, y0 <= y1).
 */
DVAPI TStroke* makeRectangularStroke(double thick, const TRectD& rect);

/**
 *  The closed stroke the Geometric tool's Polygon draws on a vector image:
 *  4 * edgeCount + 1 control points, the first corner at the angle
 *  (3 pi + 2 pi / edgeCount) / 2, counterclockwise with y up, each edge
 *  straight between points 0.01 from its corners. `edgeCount` must be at
 *  least 1.
 */
DVAPI TStroke* makePolygonalStroke(double thick, TPointD center, double radius,
                                   int edgeCount);

#endif  // DRAWUTIL_H
//-----------------------------------------------------------------------------
//  End Of File
//-----------------------------------------------------------------------------
