

#include "tools/fullcoloreraserbuilder.h"

#include "tools/toolutils.h"
#include "bluredbrush.h"

#include "toonz/trasterimageutils.h"
#include "toonz/ttileset.h"
#include "toonz/ttilesaver.h"

#include "tpixelutils.h"
#include "trop.h"

#include <cassert>

//-----------------------------------------------------------------------------

struct FullColorEraser::Gesture::State {
  TRaster32P workRaster;
  TRasterP backUpRas;

  std::vector<TThickPoint> points;
  BluredBrush* brush = nullptr;

  TTileSetFullColor* tileSet     = nullptr;
  TTileSaverFullColor* tileSaver = nullptr;
  Settings settings;
  bool active = false;
};

FullColorEraser::Gesture::Gesture() : m_state(new State) {}

FullColorEraser::Gesture::~Gesture() {}

//-----------------------------------------------------------------------------

void FullColorEraser::Gesture::start(const TRasterP& ras, const TPointD& pos,
                                     const Settings& settings) {
  State& s = *m_state;
  // A gesture whose release never came (the tool lost the pointer) is dropped
  // with what it saved: the caller never took its tiles.
  if (s.active) {
    finish();
    delete s.tileSet;
    s.tileSet = nullptr;
  }
  s.settings     = settings;
  TDimension dim = ras->getSize();
  double opacity = settings.opacity * 0.01;
  s.workRaster   = TRaster32P(dim);
  s.workRaster->clear();
  s.workRaster->lock();
  s.backUpRas = ras->clone();

  int maxThick      = settings.size;
  TPointD rasCenter = ras->getCenterD();
  TThickPoint point(pos + rasCenter, maxThick);

  s.points.clear();
  s.points.push_back(point);

  s.tileSet   = new TTileSetFullColor(ras->getSize());
  s.tileSaver = new TTileSaverFullColor(ras, s.tileSet);
  s.brush =
      new BluredBrush(s.workRaster, settings.size, settings.brushPad, false);
  TRect bbox = s.brush->getBoundFromPoints(s.points);
  s.tileSaver->save(bbox);
  s.brush->addPoint(point, 1);
  s.brush->eraseDrawing(ras, s.backUpRas, bbox, opacity);
  s.active = true;
}

//-----------------------------------------------------------------------------

bool FullColorEraser::Gesture::drag(const TRasterP& ras, const TPointD& pos,
                                    TRectD& invalidateRect) {
  State& s = *m_state;
  if (!s.active) return false;
  double thickness  = s.settings.size;
  TPointD rasCenter = ras->getCenterD();
  TThickPoint point(pos + rasCenter, thickness);

  TThickPoint old = s.points.back();
  if (norm2(point - old) < 4) return false;

  TThickPoint mid((old + point) * 0.5, (point.thick + old.thick) * 0.5);
  s.points.push_back(mid);
  s.points.push_back(point);

  int m          = s.points.size();
  double opacity = s.settings.opacity * 0.01;

  TRect bbox;
  if (m == 3) {
    TThickPoint pa = s.points.front();
    std::vector<TThickPoint> points;
    points.push_back(pa);
    points.push_back(mid);
    invalidateRect = ToolUtils::getBounds(points, thickness);
    bbox           = s.brush->getBoundFromPoints(points);
    s.tileSaver->save(bbox);
    s.brush->addArc(pa, (mid + pa) * 0.5, mid, 1, 1);
  } else {
    std::vector<TThickPoint> points;
    points.push_back(s.points[m - 4]);
    points.push_back(old);
    points.push_back(mid);
    invalidateRect = ToolUtils::getBounds(points, thickness);
    bbox           = s.brush->getBoundFromPoints(points);
    s.tileSaver->save(bbox);
    s.brush->addArc(s.points[m - 4], old, mid, 1, 1);
  }
  s.brush->eraseDrawing(ras, s.backUpRas, bbox, opacity);
  return true;
}

//-----------------------------------------------------------------------------

bool FullColorEraser::Gesture::release(const TRasterP& ras, const TPointD& pos,
                                       TRectD& invalidateRect) {
  State& s = *m_state;
  if (!s.active || s.points.size() == 1) return false;
  TPointD rasCenter = ras->getCenterD();
  TThickPoint point(pos + rasCenter, s.settings.size);
  s.points.push_back(point);
  int m = s.points.size();
  std::vector<TThickPoint> points;
  points.push_back(s.points[m - 3]);
  points.push_back(s.points[m - 2]);
  points.push_back(s.points[m - 1]);
  TRect bbox = s.brush->getBoundFromPoints(points);
  s.tileSaver->save(bbox);
  s.brush->addArc(points[0], points[1], points[2], 1, 1);
  double opacity = s.settings.opacity * 0.01;
  s.brush->eraseDrawing(ras, s.backUpRas, bbox, opacity);
  invalidateRect = ToolUtils::getBounds(points, s.settings.size);
  return true;
}

//-----------------------------------------------------------------------------

bool FullColorEraser::Gesture::active() const { return m_state->active; }

const FullColorEraser::Settings& FullColorEraser::Gesture::settings() const {
  return m_state->settings;
}

std::vector<TThickPoint> FullColorEraser::Gesture::finish() {
  State& s = *m_state;
  if (!s.active) return {};
  s.active = false;
  if (s.brush) {
    delete s.brush;
    s.brush = 0;
  }

  s.workRaster->unlock();
  s.workRaster = TRaster32P();
  s.backUpRas  = TRaster32P();

  delete s.tileSaver;
  s.tileSaver = nullptr;
  return s.points;
}

TTileSetFullColor* FullColorEraser::Gesture::tiles() const {
  return m_state->tileSet;
}

//-----------------------------------------------------------------------------

bool FullColorEraser::makeArea(const TRasterImageP& ri, TStroke* stroke,
                               bool invert, Area& area) {
  assert(stroke);
  TRasterP ras = ri->getRaster();

  area.mask =
      ToolUtils::convertStrokeToImage(stroke, ras->getBounds(), area.position);
  if (!area.mask) return false;

  TRect rasterErasedArea = area.mask->getBounds() + area.position;
  if (!invert)
    area.saved = rasterErasedArea.enlarge(2);
  else
    area.saved = ras->getBounds();
  return true;
}

//-----------------------------------------------------------------------------

void FullColorEraser::eraseMask(const TRasterImageP& ri,
                                const TRaster32P& image, const TPoint& pos,
                                bool invert) {
  TRect rasBounds   = ri->getRaster()->getBounds();
  TRect imageBounds = image->getBounds() + pos;

  if (invert) {
    TRect rect(imageBounds.x0, rasBounds.y0, rasBounds.x1, imageBounds.y0 - 1);
    TRasterImageUtils::eraseRect(
        ri, TRasterImageUtils::convertRasterToWorld(rect, ri));

    rect =
        TRect(imageBounds.x1 + 1, imageBounds.y0, rasBounds.x1, rasBounds.y1);
    TRasterImageUtils::eraseRect(
        ri, TRasterImageUtils::convertRasterToWorld(rect, ri));

    rect =
        TRect(rasBounds.x0, imageBounds.y1 + 1, imageBounds.x1, rasBounds.y1);
    TRasterImageUtils::eraseRect(
        ri, TRasterImageUtils::convertRasterToWorld(rect, ri));

    rect =
        TRect(rasBounds.x0, rasBounds.y0, imageBounds.x0 - 1, imageBounds.y1);
    TRasterImageUtils::eraseRect(
        ri, TRasterImageUtils::convertRasterToWorld(rect, ri));
  }

  TRaster32P workRas;
  if (TRasterGR8P ras = ri->getRaster()) {
    workRas = TRaster32P(imageBounds.getSize());
    TRop::convert(workRas, ras->extract(imageBounds));
  } else
    workRas = ri->getRaster()->extract(imageBounds);

  int y;
  for (y = 0; y < workRas->getLy(); y++) {
    TPixel32* outPix    = workRas->pixels(y);
    TPixel32* outEndPix = outPix + workRas->getLx();
    TPixel32* inPix     = image->pixels(y);
    for (; outPix != outEndPix; outPix++, inPix++) {
      if (outPix->m == 0) continue;
      TPixel32 pix = depremultiply(*outPix);
      pix.m =
          invert ? pix.m * (inPix->m) / 255 : pix.m * (255 - inPix->m) / 255;
      *outPix = premultiply(pix);
    }
  }

  if (TRasterGR8P ras = ri->getRaster()) {
    TRop::addBackground(workRas, TPixel32::White);
    TRop::over(ras, workRas, pos);
  }
}
