

#include "tools/fullcolorbrushbuilder.h"

#include "tools/toolutils.h"
#include "tools/modifiers/modifierline.h"
#include "tools/modifiers/modifiertangents.h"
#include "tools/modifiers/modifierassistants.h"
#include "tools/modifiers/modifiersegmentation.h"
#ifndef NDEBUG
#include "tools/modifiers/modifiertest.h"
#endif
#include "mypainttoonzbrush.h"

#include "toonz/ttileset.h"
#include "toonz/ttilesaver.h"

#include "tpixelutils.h"

#include <cmath>

namespace {

class TrackHandler final : public TTrackHandler {
public:
  MyPaintToonzBrush brush;

  TrackHandler(const TRaster32P& ras, RasterController& controller,
               const mypaint::Brush& brush)
      : brush(ras, controller, brush) {}
};

void makeClassicBrush(const FullColorBrush::BrushSettings& settings,
                      mypaint::Brush& mypaintBrush) {
  const double precision       = 1e-5;
  const double hardnessOpacity = 0.1;

  double minThickness = 0.5 * settings.minSize;
  double maxThickness = 0.5 * settings.maxSize;
  double minOpacity   = 0.01 * settings.minOpacity;
  double maxOpacity   = 0.01 * settings.maxOpacity;
  double hardness     = 0.01 * settings.hardness;

  TPixelD color = PixelConverter<TPixelD>::from(settings.color);
  double colorH = 0.0;
  double colorS = 0.0;
  double colorV = 0.0;
  RGB2HSV(color.r, color.g, color.b, &colorH, &colorS, &colorV);

  // avoid log(0)
  if (minThickness < precision) minThickness = precision;
  if (maxThickness < precision) maxThickness = precision;

  // tune hardness opacity for better visual softness
  hardness *= hardness;
  double opacityAmplifier = 1.0 - hardnessOpacity + hardness * hardnessOpacity;
  minOpacity *= opacityAmplifier;
  maxOpacity *= opacityAmplifier;

  // reset
  mypaintBrush.fromDefaults();
  mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_OPAQUE_MULTIPLY, 1.0);
  mypaintBrush.setMappingN(MYPAINT_BRUSH_SETTING_OPAQUE_MULTIPLY,
                           MYPAINT_BRUSH_INPUT_PRESSURE, 0);

  mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_HARDNESS,
                            0.5 * hardness + 0.5);
  mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_COLOR_H, colorH / 360.0);
  mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_COLOR_S, colorS);
  mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_COLOR_V, colorV);
  mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_DABS_PER_ACTUAL_RADIUS,
                            5.0 + hardness * 10.0);
  mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_DABS_PER_BASIC_RADIUS, 0.0);
  mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_DABS_PER_SECOND, 0.0);
  // a tip image is stamped every 20% of its size, as Photoshop does by default
  if (settings.tip)
    mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_DABS_PER_ACTUAL_RADIUS,
                              2.5);

  // thickness may be dynamic
  if (minThickness + precision >= maxThickness) {
    mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_RADIUS_LOGARITHMIC,
                              log(maxThickness));
    mypaintBrush.setMappingN(MYPAINT_BRUSH_SETTING_RADIUS_LOGARITHMIC,
                             MYPAINT_BRUSH_INPUT_PRESSURE, 0);
  } else {
    double minThicknessLog  = log(minThickness);
    double maxThicknessLog  = log(maxThickness);
    double baseThicknessLog = 0.5 * (minThicknessLog + maxThicknessLog);
    mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_RADIUS_LOGARITHMIC,
                              baseThicknessLog);
    mypaintBrush.setMappingN(MYPAINT_BRUSH_SETTING_RADIUS_LOGARITHMIC,
                             MYPAINT_BRUSH_INPUT_PRESSURE, 2);
    mypaintBrush.setMappingPoint(MYPAINT_BRUSH_SETTING_RADIUS_LOGARITHMIC,
                                 MYPAINT_BRUSH_INPUT_PRESSURE, 0, 0.0,
                                 minThicknessLog - baseThicknessLog);
    mypaintBrush.setMappingPoint(MYPAINT_BRUSH_SETTING_RADIUS_LOGARITHMIC,
                                 MYPAINT_BRUSH_INPUT_PRESSURE, 1, 1.0,
                                 maxThicknessLog - baseThicknessLog);
  }

  // opacity may be dynamic
  if (minOpacity + precision >= maxOpacity) {
    mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_OPAQUE, maxOpacity);
    mypaintBrush.setMappingN(MYPAINT_BRUSH_SETTING_OPAQUE,
                             MYPAINT_BRUSH_INPUT_PRESSURE, 0);
  } else {
    mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_OPAQUE, minOpacity);
    mypaintBrush.setMappingN(MYPAINT_BRUSH_SETTING_OPAQUE,
                             MYPAINT_BRUSH_INPUT_PRESSURE, 2);
    mypaintBrush.setMappingPoint(MYPAINT_BRUSH_SETTING_OPAQUE,
                                 MYPAINT_BRUSH_INPUT_PRESSURE, 0, 0.0, 0.0);
    mypaintBrush.setMappingPoint(MYPAINT_BRUSH_SETTING_OPAQUE,
                                 MYPAINT_BRUSH_INPUT_PRESSURE, 1, 1.0,
                                 maxOpacity - minOpacity);
  }

  if (settings.modifierLockAlpha) {
    mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_LOCK_ALPHA, 1.0);
  }
}

}  // namespace

//-----------------------------------------------------------------------------

FullColorBrush::Tip FullColorBrush::loadTip(const QString& path) {
  return MyPaintTip::load(path);
}

//-----------------------------------------------------------------------------

void FullColorBrush::makeBrush(const BrushSettings& settings,
                               mypaint::Brush& mypaintBrush) {
  if (settings.styleBrush) {
    double modifierSize    = settings.modifierSize * log(2.0);
    double modifierOpacity = 0.01 * settings.modifierOpacity;
    bool modifierEraser    = settings.modifierEraser;
    bool modifierLockAlpha = settings.modifierLockAlpha;

    TPixelD color = PixelConverter<TPixelD>::from(settings.color);
    double colorH = 0.0;
    double colorS = 0.0;
    double colorV = 0.0;
    RGB2HSV(color.r, color.g, color.b, &colorH, &colorS, &colorV);

    mypaintBrush.fromBrush(*settings.styleBrush);

    float baseSize =
        mypaintBrush.getBaseValue(MYPAINT_BRUSH_SETTING_RADIUS_LOGARITHMIC);
    float baseOpacity = mypaintBrush.getBaseValue(MYPAINT_BRUSH_SETTING_OPAQUE);

    mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_RADIUS_LOGARITHMIC,
                              baseSize + modifierSize);
    mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_OPAQUE,
                              baseOpacity * modifierOpacity);
    mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_COLOR_H, colorH / 360.0);
    mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_COLOR_S, colorS);
    mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_COLOR_V, colorV);

    if (modifierEraser) {
      mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_ERASER, 1.0);
      mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_LOCK_ALPHA, 0.0);
    } else if (modifierLockAlpha) {
      // lock-alpha already disables eraser
      mypaintBrush.setBaseValue(MYPAINT_BRUSH_SETTING_LOCK_ALPHA, 1.0);
    }
  } else {
    makeClassicBrush(settings, mypaintBrush);
  }
}

//=============================================================================
//
// Gesture
//
//-----------------------------------------------------------------------------

struct FullColorBrush::Gesture::State final : public RasterController {
  GestureOwner& owner;

#ifndef NDEBUG
  TSmartPointerT<TModifierTest> modifierTest;
#endif
  TSmartPointerT<TModifierLine> modifierLine;
  TSmartPointerT<TModifierTangents> modifierTangents;
  TSmartPointerT<TModifierAssistants> modifierAssistants;
  TSmartPointerT<TModifierSegmentation> modifierSegmentation;
  TInputModifier::List modifierReplicate;

  bool started = false;

  TRasterP backUpRas;
  TRaster32P workRaster;

  TRect strokeRect, strokeSegmentRect, lastRect;

  TTileSetFullColor* tileSet     = nullptr;
  TTileSaverFullColor* tileSaver = nullptr;

  explicit State(GestureOwner& owner) : owner(owner) {}

  bool askRead(const TRect& rect) override { return askWrite(rect); }
  bool askWrite(const TRect& rect) override {
    if (rect.isEmpty()) return true;
    if (!tileSaver || !workRaster) return false;
    strokeRect += rect;
    strokeSegmentRect += rect;
    updateWorkAndBackupRasters(rect);
    tileSaver->save(rect);
    return true;
  }

  void updateWorkAndBackupRasters(const TRect& rect);
};

//-----------------------------------------------------------------------------

void FullColorBrush::Gesture::State::updateWorkAndBackupRasters(
    const TRect& rect) {
  if (rect.isEmpty()) return;

  TRasterImageP ri = owner.gestureSourceImage();
  if (!ri) return;

  TRasterP ras = ri->getRaster();
  if (!ras || !workRaster || !backUpRas) return;

  const int denominator = 8;
  TRect enlargedRect    = rect + lastRect;
  int dx                = (enlargedRect.getLx() - 1) / denominator + 1;
  int dy                = (enlargedRect.getLy() - 1) / denominator + 1;

  if (lastRect.isEmpty()) {
    enlargedRect.x0 -= dx;
    enlargedRect.y0 -= dy;
    enlargedRect.x1 += dx;
    enlargedRect.y1 += dy;

    TRect _rect = enlargedRect * ras->getBounds();
    if (_rect.isEmpty()) return;

    workRaster->extract(_rect)->copy(ras->extract(_rect));
    backUpRas->extract(_rect)->copy(ras->extract(_rect));
  } else {
    if (enlargedRect.x0 < lastRect.x0) enlargedRect.x0 -= dx;
    if (enlargedRect.y0 < lastRect.y0) enlargedRect.y0 -= dy;
    if (enlargedRect.x1 > lastRect.x1) enlargedRect.x1 += dx;
    if (enlargedRect.y1 > lastRect.y1) enlargedRect.y1 += dy;

    TRect _rect = enlargedRect * ras->getBounds();
    if (_rect.isEmpty()) return;

    TRect _lastRect    = lastRect * ras->getBounds();
    QList<TRect> rects = ToolUtils::splitRect(_rect, _lastRect);
    for (int i = 0; i < rects.size(); i++) {
      workRaster->extract(rects[i])->copy(ras->extract(rects[i]));
      backUpRas->extract(rects[i])->copy(ras->extract(rects[i]));
    }
  }

  lastRect = enlargedRect;
}

//-----------------------------------------------------------------------------

FullColorBrush::Gesture::Gesture(GestureOwner& owner, TTimerTicks firstTicks)
    : m_state(new State(owner)), m_manager(firstTicks) {
  State& s = *m_state;
  m_manager.setHandler(this);
#ifndef NDEBUG
  s.modifierTest = new TModifierTest();
#endif
  s.modifierLine         = new TModifierLine();
  s.modifierTangents     = new TModifierTangents();
  s.modifierAssistants   = new TModifierAssistants();
  s.modifierSegmentation = new TModifierSegmentation();

  m_manager.addModifier(TInputModifierP(s.modifierAssistants.getPointer()));
}

FullColorBrush::Gesture::~Gesture() {}

//-----------------------------------------------------------------------------

void FullColorBrush::Gesture::setup(const GestureSetup& setup) {
  State& s                        = *m_state;
  s.modifierAssistants->magnetism = setup.assistants ? 1 : 0;
  m_manager.drawPreview           = false;

  s.modifierReplicate = setup.replicators;

  m_manager.clearModifiers();
  m_manager.addModifier(TInputModifierP(s.modifierTangents.getPointer()));
  m_manager.addModifier(TInputModifierP(s.modifierAssistants.getPointer()));
#ifndef NDEBUG
  m_manager.addModifier(TInputModifierP(s.modifierTest.getPointer()));
#endif
  m_manager.addModifiers(s.modifierReplicate);
  m_manager.addModifier(TInputModifierP(s.modifierSegmentation.getPointer()));
}

//-----------------------------------------------------------------------------

void FullColorBrush::Gesture::useStraightLine() {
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

bool FullColorBrush::Gesture::active() const { return m_state->started; }

void FullColorBrush::Gesture::setActive(bool active) {
  m_state->started = active;
}

//-----------------------------------------------------------------------------

void FullColorBrush::Gesture::prepareRasters(const TRasterImageP& ri) {
  State& s = *m_state;
  if (!ri) return;

  TRasterP ras = ri->getRaster();
  if (!ras) return;
  TDimension dim = ras->getSize();

  if (!s.workRaster || s.workRaster->getLx() != dim.lx ||
      s.workRaster->getLy() != dim.ly)
    s.workRaster = TRaster32P(dim);

  if (!s.backUpRas || s.backUpRas->getLx() != dim.lx ||
      s.backUpRas->getLy() != dim.ly ||
      s.backUpRas->getPixelSize() != ras->getPixelSize())
    s.backUpRas = ras->create(dim.lx, dim.ly);

  s.strokeRect.empty();
  s.lastRect.empty();
}

void FullColorBrush::Gesture::releaseRasters() {
  m_state->workRaster = TRaster32P();
  m_state->backUpRas  = TRasterP();
}

bool FullColorBrush::Gesture::hasWorkRaster() const {
  return !!m_state->workRaster;
}

bool FullColorBrush::Gesture::hasRasters() const {
  return m_state->workRaster && m_state->backUpRas;
}

//-----------------------------------------------------------------------------

void FullColorBrush::Gesture::begin(const TRasterImageP& image) {
  State& s     = *m_state;
  TRasterP ras = image->getRaster();
  s.workRaster->lock();
  s.tileSet   = new TTileSetFullColor(ras->getSize());
  s.tileSaver = new TTileSaverFullColor(ras, s.tileSet);
}

//-----------------------------------------------------------------------------

TTileSetFullColor* FullColorBrush::Gesture::takeTiles(TRect& affected) {
  State& s = *m_state;
  s.lastRect.empty();
  if (s.workRaster) s.workRaster->unlock();

  delete s.tileSaver;
  s.tileSaver = nullptr;

  TTileSetFullColor* tileSet = s.tileSet;
  s.tileSet                  = nullptr;
  affected                   = s.strokeRect;
  return tileSet;
}

void FullColorBrush::Gesture::end() {
  m_state->started = false;
  m_state->strokeRect.empty();
}

//-----------------------------------------------------------------------------

void FullColorBrush::Gesture::inputMouseMove(const TPointD& position,
                                             const TInputState& state) {
  m_state->owner.gestureHover(position, state);
}

void FullColorBrush::Gesture::inputSetBusy(bool busy) {
  m_state->owner.gestureBusy(busy);
}

void FullColorBrush::Gesture::inputInvalidateRect(const TRectD& bounds) {
  m_state->owner.gestureInvalidate(bounds);
}

void FullColorBrush::Gesture::setAssistantSource(
    const std::shared_ptr<const TModifierAssistants::Source>& source) {
  m_state->modifierAssistants->source = source;
}

//-----------------------------------------------------------------------------

void FullColorBrush::Gesture::inputPaintTrackPoint(const TTrackPoint& point,
                                                   const TTrack& track,
                                                   bool firstTrack,
                                                   bool preview) {
  State& s = *m_state;
  if (!s.started || preview) return;

  // get raster
  const PointSettings settings = s.owner.gestureSettings();
  TRasterImageP ri             = settings.image;
  if (!ri) return;
  TRasterP ras = ri->getRaster();
  if (!ras) return;
  TPointD rasCenter = ras->getCenterD();

  // init brush
  TrackHandler* handler;
  if (track.size() == track.pointsAdded && !track.handler && s.workRaster) {
    const BrushSettings brushSettings = s.owner.gestureBrush();
    mypaint::Brush mypaintBrush;
    makeBrush(brushSettings, mypaintBrush);
    handler = new TrackHandler(s.workRaster, s, mypaintBrush);
    handler->brush.setTip(brushSettings.tip);
    handler->brush.beginStroke();
    track.handler = handler;
  }
  handler = dynamic_cast<TrackHandler*>(track.handler.getPointer());
  if (!handler) return;

  double defPressure = settings.myPaintStyle ? 0.5 : 1.0;
  double pressure    = settings.pressure ? point.pressure : defPressure;

  // paint stroke
  s.strokeSegmentRect.empty();
  handler->brush.strokeTo(point.position + rasCenter, pressure, point.tilt,
                          point.time - track.previous().time);
  if (track.pointsAdded == 1 && track.finished())
    handler->brush.endStroke(true);

  // update affected area
  TRect updateRect = s.strokeSegmentRect * ras->getBounds();
  if (!updateRect.isEmpty())
    ras->extract(updateRect)->copy(s.workRaster->extract(updateRect));
  TRectD invalidateRect = convert(s.strokeSegmentRect) - rasCenter;
  s.owner.gesturePainted(invalidateRect, point.position, firstTrack);
}
