

#include "tools/toonzrastereraserbuilder.h"

#include "tools/toolutils.h"
#include "bluredbrush.h"

#include "toonz/toonzimageutils.h"
#include "toonz/ttileset.h"
#include "toonz/ttilesaver.h"

#include <cassert>
#include <string>

namespace {

bool pencilLike(const ToonzRasterEraser::Settings& settings) {
  return settings.pencil || settings.target == ToonzRasterEraser::Areas;
}

bool isHard(const ToonzRasterEraser::Settings& settings) {
  return settings.hardness == 100 || pencilLike(settings);
}

}  // namespace

const std::wstring& ToonzRasterEraser::modeName(Target target) {
  static const std::wstring lines = L"Lines", areas = L"Areas",
                            all = L"Lines & Areas";
  switch (target) {
  case Lines:
    return lines;
  case Areas:
    return areas;
  case LinesAndAreas:
    return all;
  }
  return all;
}

//-----------------------------------------------------------------------------

struct ToonzRasterEraser::Gesture::State {
  Settings settings;

  TTileSaverCM32* tileSaver = nullptr;
  TTileSetCM32* tileSet     = nullptr;

  RasterStrokeGenerator* normalEraser = nullptr;
  ColorType colorTypeEraser           = INK;

  TRasterCM32P backupRas;
  TRaster32P workRas;
  std::vector<TThickPoint> points;
  BluredBrush* bluredBrush = nullptr;
};

ToonzRasterEraser::Gesture::Gesture() : m_state(new State) {}

ToonzRasterEraser::Gesture::~Gesture() {}

//-----------------------------------------------------------------------------

void ToonzRasterEraser::Gesture::start(const TRasterCM32P& raster,
                                       const TPointD& fixedPos,
                                       const Settings& settings) {
  State& s = *m_state;
  // A gesture whose release never came (the tool lost the pointer) is dropped
  // with what it saved: the caller never took its tiles.
  delete s.normalEraser;
  s.normalEraser = nullptr;
  delete s.bluredBrush;
  s.bluredBrush = nullptr;
  if (s.tileSaver) {
    delete s.tileSaver;
    delete s.tileSet;
    s.tileSaver = nullptr;
  }
  s.settings = settings;
  TThickPoint intPos;
  /*-- When Areas type is selected, always use the same erasing method as
   * Pencil --*/
  if (pencilLike(settings))
    intPos =
        TThickPoint(fixedPos + convert(raster->getCenter()), settings.size);
  else
    intPos =
        TThickPoint(fixedPos + convert(raster->getCenter()), settings.size - 1);
  int currentStyle = 0;
  if (settings.selective) currentStyle = settings.styleId;
  s.tileSet   = new TTileSetCM32(raster->getSize());
  s.tileSaver = new TTileSaverCM32(raster, s.tileSet);
  if (isHard(settings)) {
    if (settings.target == Lines) s.colorTypeEraser = INK;
    if (settings.target == Areas) s.colorTypeEraser = PAINT;
    if (settings.target == LinesAndAreas) s.colorTypeEraser = INKNPAINT;
    s.normalEraser = new RasterStrokeGenerator(
        raster, ERASE, s.colorTypeEraser, 0, intPos, settings.selective,
        currentStyle, false, !pencilLike(settings));
    s.tileSaver->save(s.normalEraser->getLastRect());
    s.normalEraser->generateLastPieceOfStroke(pencilLike(settings));
  } else {
    s.points.clear();
    s.backupRas = raster->clone();
    s.workRas   = TRaster32P(raster->getSize());
    s.workRas->clear();
    TPointD center = raster->getCenterD();
    TThickPoint point(fixedPos + center, settings.size);
    s.points.push_back(point);
    s.bluredBrush =
        new BluredBrush(s.workRas, settings.size, settings.brushPad, false);

    TRect bbox = s.bluredBrush->getBoundFromPoints(s.points);
    s.tileSaver->save(bbox);
    s.bluredBrush->addPoint(point, 1);
    s.bluredBrush->eraseDrawing(raster, s.backupRas, bbox, settings.selective,
                                currentStyle, modeName(settings.target));
  }
}

//-----------------------------------------------------------------------------

const ToonzRasterEraser::Settings& ToonzRasterEraser::Gesture::settings()
    const {
  return m_state->settings;
}

bool ToonzRasterEraser::Gesture::hardActive() const {
  return m_state->normalEraser != nullptr;
}

bool ToonzRasterEraser::Gesture::softActive() const {
  return m_state->bluredBrush != nullptr;
}

//-----------------------------------------------------------------------------

bool ToonzRasterEraser::Gesture::drag(const TRasterCM32P& raster,
                                      const TPointD& fixedPos,
                                      TRectD& invalidateRect) {
  State& s                 = *m_state;
  const Settings& settings = s.settings;
  TPointD rasCenter        = raster->getCenterD();
  if (s.normalEraser) {
    TPointD pp(fixedPos.x, fixedPos.y);
    TThickPoint intPos;
    if (pencilLike(settings))
      intPos = TThickPoint(pp + convert(raster->getCenter()), settings.size);
    else
      intPos =
          TThickPoint(pp + convert(raster->getCenter()), settings.size - 1);

    s.normalEraser->add(intPos);
    s.tileSaver->save(s.normalEraser->getLastRect());
    s.normalEraser->generateLastPieceOfStroke(pencilLike(settings));
    std::vector<TThickPoint> brushPoints = s.normalEraser->getPointsSequence();
    int m                                = (int)brushPoints.size();
    std::vector<TThickPoint> points;
    if (m == 3) {
      points.push_back(brushPoints[0]);
      points.push_back(brushPoints[1]);
    } else {
      points.push_back(brushPoints[m - 4]);
      points.push_back(brushPoints[m - 3]);
      points.push_back(brushPoints[m - 2]);
    }
    invalidateRect = ToolUtils::getBounds(points, settings.size);
  } else {
    if (!s.bluredBrush) return false;
    assert(s.workRas.getPointer() && s.backupRas.getPointer());

    TThickPoint old = s.points.back();
    if (norm2(fixedPos - old) < 4) return false;

    int thickness = settings.size;
    TThickPoint point(fixedPos + rasCenter, thickness);
    TThickPoint mid((old + point) * 0.5, (point.thick + old.thick) * 0.5);
    s.points.push_back(mid);
    s.points.push_back(point);

    int currentStyle = 0;
    if (settings.selective) currentStyle = settings.styleId;

    TRect bbox;
    int m = (int)s.points.size();
    if (m == 3) {
      // Just started. Need to draw a segment
      TThickPoint pa = s.points.front();
      std::vector<TThickPoint> points;
      points.push_back(pa);
      points.push_back(mid);
      invalidateRect = ToolUtils::getBounds(points, thickness);
      bbox           = s.bluredBrush->getBoundFromPoints(points);
      s.bluredBrush->addArc(pa, (mid + pa) * 0.5, mid, 1, 1);
    } else {
      std::vector<TThickPoint> points;
      points.push_back(s.points[m - 4]);
      points.push_back(old);
      points.push_back(mid);
      invalidateRect = ToolUtils::getBounds(points, thickness);
      bbox           = s.bluredBrush->getBoundFromPoints(points);
      s.bluredBrush->addArc(s.points[m - 4], old, mid, 1, 1);
    }
    s.tileSaver->save(bbox);
    s.bluredBrush->eraseDrawing(raster, s.backupRas, bbox, settings.selective,
                                currentStyle, modeName(settings.target));
  }
  return true;
}

//-----------------------------------------------------------------------------

std::vector<TThickPoint> ToonzRasterEraser::Gesture::finishHard(
    ColorType& colorType, bool& selective) {
  State& s = *m_state;
  if (!s.normalEraser) return {};
  std::vector<TThickPoint> points = s.normalEraser->getPointsSequence();
  colorType                       = s.colorTypeEraser;
  selective                       = s.normalEraser->isSelective();
  delete s.normalEraser;
  s.normalEraser = nullptr;
  return points;
}

//-----------------------------------------------------------------------------

bool ToonzRasterEraser::Gesture::releaseSoft(const TRasterCM32P& raster,
                                             const TPointD& fixedPos,
                                             TRectD& invalidateRect) {
  State& s                 = *m_state;
  const Settings& settings = s.settings;
  if (!s.bluredBrush || s.points.size() == 1) return false;
  TPointD rasCenter = raster->getCenterD();
  TThickPoint point(fixedPos + rasCenter, settings.size);
  s.points.push_back(point);
  int m = s.points.size();
  std::vector<TThickPoint> points;
  points.push_back(s.points[m - 3]);
  points.push_back(s.points[m - 2]);
  points.push_back(s.points[m - 1]);
  TRect bbox = s.bluredBrush->getBoundFromPoints(points);
  s.tileSaver->save(bbox);
  s.bluredBrush->addArc(points[0], points[1], points[2], 1, 1);
  s.bluredBrush->eraseDrawing(raster, s.backupRas, bbox, settings.selective,
                              settings.styleId, modeName(settings.target));
  invalidateRect = ToolUtils::getBounds(points, settings.size);
  return true;
}

std::vector<TThickPoint> ToonzRasterEraser::Gesture::finishSoft() {
  State& s = *m_state;
  if (!s.bluredBrush) return {};
  s.backupRas = TRasterCM32P();
  s.workRas   = TRaster32P();
  delete s.bluredBrush;
  s.bluredBrush = nullptr;
  return s.points;
}

//-----------------------------------------------------------------------------

TTileSetCM32* ToonzRasterEraser::Gesture::tiles() const {
  return m_state->tileSet;
}

bool ToonzRasterEraser::Gesture::savingTiles() const {
  return m_state->tileSaver != nullptr;
}

void ToonzRasterEraser::Gesture::closeTiles() {
  delete m_state->tileSaver;
  m_state->tileSaver = nullptr;
}

//-----------------------------------------------------------------------------

bool ToonzRasterEraser::makeArea(const TToonzImageP& ti, TStroke* stroke,
                                 bool invert, bool pencil, Area& area) {
  assert(stroke);
  TRasterCM32P ras = ti->getRaster();
  area.mask        = ToolUtils::convertStrokeToImage(stroke, ras->getBounds(),
                                                     area.position, pencil);
  if (!area.mask) return false;

  TRect rasterErasedArea = area.mask->getBounds() + area.position;
  if (!invert)
    area.saved = rasterErasedArea.enlarge(2);
  else
    area.saved = ras->getBounds();
  return true;
}

void ToonzRasterEraser::eraseArea(const TToonzImageP& ti, const Area& area,
                                  bool invert, Target target, bool selective,
                                  int styleId) {
  bool eraseInk   = target == Lines || target == LinesAndAreas;
  bool erasePaint = target == Areas || target == LinesAndAreas;
  ToonzImageUtils::eraseImage(ti, area.mask, area.position, invert, eraseInk,
                              erasePaint, selective, styleId);
}
