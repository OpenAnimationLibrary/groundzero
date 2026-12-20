

#include "tools/toonzrasterbrushbuilder.h"

#include "tools/toolutils.h"
#include "tools/fullcolorbrushbuilder.h"
#include "tlvtipink.h"
#include "tools/modifiers/modifierline.h"
#include "tools/modifiers/modifiertangents.h"
#include "tools/modifiers/modifierassistants.h"
#include "tools/modifiers/modifiersegmentation.h"
#include "tools/modifiers/modifiersmooth.h"
#ifndef NDEBUG
#include "tools/modifiers/modifiertest.h"
#endif
#include "bluredbrush.h"
#include "mypainttoonzbrush.h"

#include "toonz/rasterstrokegenerator.h"
#include "toonz/ttileset.h"
#include "toonz/ttilesaver.h"

#include <cassert>
#include <cmath>

namespace {

double computeThickness(double pressure, double thick0, double thick1) {
  double t = pressure * pressure * pressure;
  if (thick1 < 0.0001) thick0 = thick1 = 0.0;
  return (thick0 + (thick1 - thick0) * t);
}

class MyPaintStroke final : public TTrackHandler {
public:
  MyPaintToonzBrush brush;

  MyPaintStroke(const TRaster32P& ras, RasterController& controller,
                const mypaint::Brush& brush, bool interpolation = false)
      : brush(ras, controller, brush, interpolation) {}
};

class PencilStroke final : public TTrackHandler {
public:
  RasterStrokeGenerator brush;

  PencilStroke(const TRasterCM32P& raster, Tasks task, ColorType colorType,
               int styleId, const TThickPoint& p, bool selective,
               int selectedStyle, bool lockAlpha, bool keepAntialias,
               bool isPaletteOrder = false)
      : brush(raster, task, colorType, styleId, p, selective, selectedStyle,
              lockAlpha, keepAntialias, isPaletteOrder) {}
};

class BluredStroke final : public TTrackHandler {
public:
  BluredBrush brush;

  BluredStroke(const TRaster32P& ras, int size, const QRadialGradient& gradient,
               bool doDynamicOpacity)
      : brush(ras, size, gradient, doDynamicOpacity) {}
};

}  // namespace

//-----------------------------------------------------------------------------

void ToonzRasterBrush::aboveStyleIds(int styleId, const TPaletteP& palette,
                                     QSet<int>& aboveStyles) {
  if (!palette) return;
  for (int p = 0; p < palette->getPageCount(); p++) {
    TPalette::Page* page = palette->getPage(p);
    for (int s = 0; s < page->getStyleCount(); s++) {
      int tmpId = page->getStyleId(s);
      if (tmpId == styleId) return;
      if (tmpId != 0) aboveStyles.insert(tmpId);
    }
  }
}

//=============================================================================
//
// Gesture
//
//-----------------------------------------------------------------------------

struct ToonzRasterBrush::Gesture::State final : public RasterController {
  GestureOwner& owner;

  TSmartPointerT<TModifierLine> modifierLine;
  TSmartPointerT<TModifierTangents> modifierTangents;
  TSmartPointerT<TModifierAssistants> modifierAssistants;
  TSmartPointerT<TModifierSegmentation> modifierSegmentation;
  TSmartPointerT<TModifierSegmentation> modifierSmoothSegmentation;
  TSmartPointerT<TModifierSmooth> modifierSmooth[3];
#ifndef NDEBUG
  TSmartPointerT<TModifierTest> modifierTest;
#endif
  TInputModifier::List modifierReplicate;

  bool active = false;
  int styleId = 0;

  TTileSetCM32* tileSet     = nullptr;
  TTileSaverCM32* tileSaver = nullptr;
  TRect affectedRect;

  // The engine flags are set one at a time by begin() and cleared together
  // by end(), as the tool did.
  bool pencilActive                 = false;
  bool realPencil                   = false;
  bool bluredActive                 = false;
  bool myPaintActive                = false;
  bool eraser                       = false;
  MyPaintToonzEraserMode eraserMode = MyPaintToonzEraserMode::Lines;
  mypaint::Brush baseBrush;
  FullColorBrush::Tip tip;
  bool indexedTip = false;
  QSet<int> protectedInks;
  TRect strokeSegmentRect;

  TRasterCM32P backupRas;
  TRaster32P workRas;
  TRect workBackupRect;

  explicit State(GestureOwner& owner) : owner(owner) {}

  bool askRead(const TRect& rect) override { return askWrite(rect); }
  bool askWrite(const TRect& rect) override {
    if (rect.isEmpty()) return true;
    strokeSegmentRect += rect;
    updateWorkAndBackupRasters(rect);
    tileSaver->save(rect);
    return true;
  }

  void updateWorkAndBackupRasters(const TRect& rect);
};

//-----------------------------------------------------------------------------

void ToonzRasterBrush::Gesture::State::updateWorkAndBackupRasters(
    const TRect& rect) {
  TToonzImageP ti = owner.gestureSourceImage();
  if (!ti) return;
  TRasterCM32P ras = ti->getRaster();

  // work and backup rect will additionaly enlarged to 1/8 of it size
  // in each affected direction to predict future possible enlargements in this
  // direction
  const int denominator = 8;
  TRect enlargedRect    = rect + workBackupRect;
  int dx                = (enlargedRect.getLx() - 1) / denominator + 1;
  int dy                = (enlargedRect.getLy() - 1) / denominator + 1;

  if (workBackupRect.isEmpty()) {
    enlargedRect.x0 -= dx;
    enlargedRect.y0 -= dy;
    enlargedRect.x1 += dx;
    enlargedRect.y1 += dy;

    enlargedRect *= ras->getBounds();
    if (enlargedRect.isEmpty()) return;

    if (myPaintActive && (eraser || indexedTip))
      workRas->extract(enlargedRect)->clear();
    else
      workRas->extract(enlargedRect)->copy(ras->extract(enlargedRect));
    backupRas->extract(enlargedRect)->copy(ras->extract(enlargedRect));
  } else {
    if (enlargedRect.x0 < workBackupRect.x0) enlargedRect.x0 -= dx;
    if (enlargedRect.y0 < workBackupRect.y0) enlargedRect.y0 -= dy;
    if (enlargedRect.x1 > workBackupRect.x1) enlargedRect.x1 += dx;
    if (enlargedRect.y1 > workBackupRect.y1) enlargedRect.y1 += dy;

    enlargedRect *= ras->getBounds();
    if (enlargedRect.isEmpty()) return;

    TRect lastRect     = workBackupRect * ras->getBounds();
    QList<TRect> rects = ToolUtils::splitRect(enlargedRect, lastRect);
    for (int i = 0; i < rects.size(); i++) {
      if (myPaintActive && (eraser || indexedTip))
        workRas->extract(rects[i])->clear();
      else
        workRas->extract(rects[i])->copy(ras->extract(rects[i]));
      backupRas->extract(rects[i])->copy(ras->extract(rects[i]));
    }
  }

  workBackupRect = enlargedRect;
}

//-----------------------------------------------------------------------------

ToonzRasterBrush::Gesture::Gesture(GestureOwner& owner, TTimerTicks firstTicks)
    : m_state(new State(owner)), m_manager(firstTicks) {
  State& s = *m_state;
  m_manager.setHandler(this);
  s.modifierLine               = new TModifierLine();
  s.modifierTangents           = new TModifierTangents();
  s.modifierAssistants         = new TModifierAssistants();
  s.modifierSegmentation       = new TModifierSegmentation();
  s.modifierSmoothSegmentation = new TModifierSegmentation(TPointD(1, 1), 3);
  for (int i = 0; i < 3; ++i) s.modifierSmooth[i] = new TModifierSmooth();
#ifndef NDEBUG
  s.modifierTest = new TModifierTest();
#endif

  m_manager.addModifier(TInputModifierP(s.modifierAssistants.getPointer()));
}

ToonzRasterBrush::Gesture::~Gesture() {}

//-----------------------------------------------------------------------------

void ToonzRasterBrush::Gesture::setup(const GestureSetup& setup) {
  State& s                        = *m_state;
  int smoothRadius                = setup.smoothRadius;
  s.modifierAssistants->magnetism = setup.assistants ? 1 : 0;
  m_manager.drawPreview           = false;

  s.modifierReplicate = setup.replicators;

  m_manager.clearModifiers();
  m_manager.addModifier(TInputModifierP(s.modifierTangents.getPointer()));
  if (smoothRadius > 0) {
    m_manager.addModifier(
        TInputModifierP(s.modifierSmoothSegmentation.getPointer()));
    for (int i = 0; i < 3; ++i) {
      s.modifierSmooth[i]->radius = smoothRadius;
      m_manager.addModifier(TInputModifierP(s.modifierSmooth[i].getPointer()));
    }
  }
  m_manager.addModifier(TInputModifierP(s.modifierAssistants.getPointer()));
#ifndef NDEBUG
  m_manager.addModifier(TInputModifierP(s.modifierTest.getPointer()));
#endif
  m_manager.addModifiers(s.modifierReplicate);
  m_manager.addModifier(TInputModifierP(s.modifierSegmentation.getPointer()));
}

//-----------------------------------------------------------------------------

void ToonzRasterBrush::Gesture::useStraightLine() {
  State& s                        = *m_state;
  s.modifierAssistants->magnetism = 0;
  m_manager.clearModifiers();
  m_manager.addModifier(TInputModifierP(s.modifierLine.getPointer()));
  m_manager.addModifier(TInputModifierP(s.modifierAssistants.getPointer()));
  m_manager.addModifiers(s.modifierReplicate);
  m_manager.addModifier(TInputModifierP(s.modifierSegmentation.getPointer()));
  m_manager.drawPreview = true;
}

//-----------------------------------------------------------------------------

bool ToonzRasterBrush::Gesture::active() const { return m_state->active; }

void ToonzRasterBrush::Gesture::setActive(bool active) {
  m_state->active = active;
}

//-----------------------------------------------------------------------------

void ToonzRasterBrush::Gesture::prepareRasters(const TToonzImageP& ti) {
  State& s = *m_state;
  if (!ti) return;
  TRasterP ras = ti->getRaster();
  if (!ras) return;
  TDimension dim = ras->getSize();

  if (!s.workRas || s.workRas->getLx() < dim.lx || s.workRas->getLy() < dim.ly)
    s.workRas = TRaster32P(dim);
  if (!s.backupRas || s.backupRas->getLx() < dim.lx ||
      s.backupRas->getLy() < dim.ly)
    s.backupRas = TRasterCM32P(dim);

  s.workBackupRect.empty();
}

void ToonzRasterBrush::Gesture::releaseRasters() {
  m_state->workRas   = TRaster32P();
  m_state->backupRas = TRasterCM32P();
}

//-----------------------------------------------------------------------------

void ToonzRasterBrush::Gesture::begin(const Start& start) {
  State& s         = *m_state;
  TRasterCM32P ras = start.image->getRaster();

  s.tip = start.tip;
  s.indexedTip = s.tip && !start.styleBrush && start.engine == MyPaintEngine;
  s.protectedInks.clear();
  s.styleId   = start.styleId;
  s.tileSet   = new TTileSetCM32(ras->getSize());
  s.tileSaver = new TTileSaverCM32(ras, s.tileSet);
  s.affectedRect.empty();

  if (start.engine == MyPaintEngine) {
    s.myPaintActive = true;
    s.strokeSegmentRect.empty();

    s.workRas->lock();

    // prepare base brush
    if (s.indexedTip) {
      // Generate coverage only. Never bake the palette's current RGBA into TLV.
      FullColorBrush::BrushSettings mask;
      mask.tip = s.tip;
      mask.minSize = start.tipMinSize;
      mask.maxSize = start.tipMaxSize;
      mask.hardness = start.tipHardness;
      FullColorBrush::makeBrush(mask, s.baseBrush);
      s.realPencil = start.realPencil;
      if (s.owner.gestureSettings().drawOrder == PaletteOrder)
        aboveStyleIds(s.styleId, start.image->getPalette(), s.protectedInks);
    } else if (start.styleBrush)
      s.baseBrush.fromBrush(*start.styleBrush);
    else
      s.baseBrush.fromDefaults();
    double modifierSize = start.modifierSize * log(2.0);
    float baseSize =
        s.baseBrush.getBaseValue(MYPAINT_BRUSH_SETTING_RADIUS_LOGARITHMIC);
    s.baseBrush.setBaseValue(MYPAINT_BRUSH_SETTING_RADIUS_LOGARITHMIC,
                             baseSize + modifierSize);

    const bool presetEraser =
        s.baseBrush.getBaseValue(MYPAINT_BRUSH_SETTING_ERASER) > 0.5f;
    s.eraser     = start.modifierEraser || presetEraser;
    s.eraserMode = static_cast<MyPaintToonzEraserMode>(start.eraserMode);

    if (s.eraser) {
      // Render the brush shape into the work raster. Eraser mappings are
      // flattened because libmypaint cannot erase an empty coverage mask.
      s.baseBrush.setBaseValue(MYPAINT_BRUSH_SETTING_ERASER, 0.0f);
      s.baseBrush.setBaseValue(MYPAINT_BRUSH_SETTING_LOCK_ALPHA, 0.0f);
      for (int i = 0; i < MYPAINT_BRUSH_INPUTS_COUNT; ++i) {
        s.baseBrush.setMappingN(MYPAINT_BRUSH_SETTING_ERASER,
                                (MyPaintBrushInput)i, 0);
        s.baseBrush.setMappingN(MYPAINT_BRUSH_SETTING_LOCK_ALPHA,
                                (MyPaintBrushInput)i, 0);
      }
    }
  } else if (start.engine == PencilEngine) {
    s.pencilActive = true;
    s.realPencil   = start.realPencil;
  } else {
    s.bluredActive = true;
  }
}

//-----------------------------------------------------------------------------

TTileSetCM32* ToonzRasterBrush::Gesture::takeTiles(TRect& affected) {
  State& s = *m_state;
  if (s.myPaintActive && s.workRas) s.workRas->unlock();

  delete s.tileSaver;
  s.tileSaver = nullptr;

  TTileSetCM32* tileSet = s.tileSet;
  s.tileSet             = nullptr;
  affected              = s.affectedRect;
  return tileSet;
}

void ToonzRasterBrush::Gesture::end() {
  State& s        = *m_state;
  s.tip.reset();
  s.indexedTip = false;
  s.myPaintActive = false;
  s.pencilActive  = false;
  s.bluredActive  = false;
  s.active        = false;
}

//-----------------------------------------------------------------------------

void ToonzRasterBrush::Gesture::inputMouseMove(const TPointD& position,
                                               const TInputState& state) {
  m_state->owner.gestureHover(position, state);
}

void ToonzRasterBrush::Gesture::inputSetBusy(bool busy) {
  m_state->owner.gestureBusy(busy);
}

void ToonzRasterBrush::Gesture::inputInvalidateRect(const TRectD& bounds) {
  m_state->owner.gestureInvalidate(bounds);
}

void ToonzRasterBrush::Gesture::setAssistantSource(
    const std::shared_ptr<const TModifierAssistants::Source>& source) {
  m_state->modifierAssistants->source = source;
}

//-----------------------------------------------------------------------------

void ToonzRasterBrush::Gesture::inputPaintTrackPoint(const TTrackPoint& point,
                                                     const TTrack& track,
                                                     bool firstTrack,
                                                     bool preview) {
  State& s = *m_state;
  if (!s.active || preview) return;

  const PointSettings settings = s.owner.gestureSettings();
  TToonzImageP ri              = settings.image;
  TRasterCM32P ras             = ri ? ri->getRaster() : TRasterCM32P();
  if (!ras) return;
  TPointD rasCenter     = convert(ras->getCenter());
  TPointD fixedPosition = point.position + settings.offset;

  TRectD invalidateRect;
  bool firstPoint = track.size() == track.pointsAdded;
  bool lastPoint  = track.pointsAdded == 1 && track.finished();

  // first point must be without handler, following points must be with handler
  // other behaviour is possible bug and must be ignored
  assert(firstPoint == !track.handler);
  if (firstPoint != !track.handler) return;

  double defPressure = s.myPaintActive && !s.indexedTip ? 0.5 : 1.0;
  double pressure    = settings.pressure ? point.pressure : defPressure;

  if (s.myPaintActive) {
    // mypaint case

    // init brush
    MyPaintStroke* handler;
    if (firstPoint) {
      handler = new MyPaintStroke(s.workRas, s, s.baseBrush, false);
      handler->brush.setTip(s.tip);
      handler->brush.beginStroke();
      track.handler = handler;
    }
    handler = dynamic_cast<MyPaintStroke*>(track.handler.getPointer());
    if (!handler) return;

    // paint stroke
    s.strokeSegmentRect.empty();
    handler->brush.strokeTo(fixedPosition + rasCenter, pressure, point.tilt,
                            point.time - track.previous().time);
    if (lastPoint) handler->brush.endStroke(true);

    // update affected area
    TRect updateRect = s.strokeSegmentRect * ras->getBounds();
    s.affectedRect += updateRect;
    if (s.indexedTip && !updateRect.isEmpty()) {
      // Reapply the accumulated mask to the pre-stroke pixels exactly once.
      for (int y = updateRect.y0; y <= updateRect.y1; ++y) {
        const auto *mask = s.workRas->pixels(y);
        const auto *before = s.backupRas->pixels(y);
        auto *out = ras->pixels(y);
        for (int x = updateRect.x0; x <= updateRect.x1; ++x) {
          const bool behind = settings.drawOrder == UnderAll ||
              (settings.drawOrder == PaletteOrder &&
               s.protectedInks.contains(before[x].getInk()));
          out[x] = TlvTipInk::apply(before[x], s.styleId, mask[x].m,
                                    s.realPencil, settings.lockAlpha, behind);
        }
      }
    } else if (!updateRect.isEmpty())
      handler->brush.updateDrawing(ras, s.backupRas, s.strokeSegmentRect,
                                   s.styleId, settings.lockAlpha, s.eraser,
                                   s.eraserMode);

    // determine invalidate rect
    invalidateRect += convert(s.strokeSegmentRect) - rasCenter;
  } else if (s.pencilActive) {
    // pencil case

    double thickness =
        computeThickness(pressure, settings.minSize, settings.maxSize);
    TThickPoint thickPoint(fixedPosition + rasCenter, thickness);

    // init brush
    PencilStroke* handler;
    if (firstPoint) {
      DrawOrder drawOrder = settings.drawOrder;
      handler = new PencilStroke(ras, BRUSH, NONE, s.styleId, thickPoint,
                                 drawOrder != OverAll, 0, settings.lockAlpha,
                                 !s.realPencil, drawOrder == PaletteOrder);

      // if the drawOrder mode = "Palette Order",
      // get styleId list which is above the current style in the palette
      if (drawOrder == PaletteOrder) {
        QSet<int> aboveStyles;
        aboveStyleIds(s.styleId, ri->getPalette(), aboveStyles);
        handler->brush.setAboveStyleIds(aboveStyles);
      }
      track.handler = handler;
    }
    handler = dynamic_cast<PencilStroke*>(track.handler.getPointer());
    if (!handler) return;

    // paint stroke
    if (!firstPoint) handler->brush.add(thickPoint);

    // update affected area
    TRect strokeRect = handler->brush.getLastRect() * ras->getBounds();
    s.tileSaver->save(strokeRect);
    s.affectedRect += strokeRect;
    handler->brush.generateLastPieceOfStroke(s.realPencil);

    // determine invalidate rect
    invalidateRect += convert(strokeRect) - rasCenter;
  } else if (s.bluredActive) {
    // blured brush case (aka regular brush)

    double maxThick     = settings.maxSize;
    DrawOrder drawOrder = settings.drawOrder;

    // init brush
    BluredStroke* handler;
    if (firstPoint) {
      handler = new BluredStroke(s.workRas, maxThick, settings.brushPad, false);
      // if the drawOrder mode = "Palette Order",
      // get styleId list which is above the current style in the palette
      if (drawOrder == PaletteOrder) {
        QSet<int> aboveStyles;
        aboveStyleIds(s.styleId, ri->getPalette(), aboveStyles);
        handler->brush.setAboveStyleIds(aboveStyles);
      }
      track.handler = handler;
    }
    handler = dynamic_cast<BluredStroke*>(track.handler.getPointer());
    if (!handler) return;

    // paint stroke
    double thickness =
        computeThickness(pressure, settings.minSize, settings.maxSize);
    TThickPoint thickPoint(fixedPosition + rasCenter, thickness);
    TRect strokeRect(tfloor(thickPoint.x - maxThick - 0.999),
                     tfloor(thickPoint.y - maxThick - 0.999),
                     tceil(thickPoint.x + maxThick + 0.999),
                     tceil(thickPoint.y + maxThick + 0.999));
    strokeRect *= ras->getBounds();
    s.affectedRect += strokeRect;
    s.updateWorkAndBackupRasters(s.affectedRect);
    s.tileSaver->save(strokeRect);
    handler->brush.addPoint(thickPoint, 1, !lastPoint);
    handler->brush.updateDrawing(ras, s.backupRas, strokeRect, s.styleId,
                                 drawOrder, settings.lockAlpha);

    invalidateRect += convert(strokeRect) - rasCenter;
  }

  s.owner.gesturePainted(invalidateRect, fixedPosition, point.position,
                         firstTrack);
}
