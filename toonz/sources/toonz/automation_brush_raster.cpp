#include "automation_brush_engine.h"

#include "tools/fullcolorbrushbuilder.h"
#include "tools/fullcoloreraserbuilder.h"
#include "tools/toolutils.h"
#include "tools/toonzrasterbrushbuilder.h"
#include "tools/toonzrastereraserbuilder.h"

#include "trasterimage.h"
#include "trop.h"
#include "tstroke.h"
#include "ttoonzimage.h"
#include "toonz/ttileset.h"

#include <cmath>

namespace GroundzeroAutomation {
namespace BrushEngine {

namespace {

// The pointer position the editor's tool would have had: raster pixels from
// the lower-left corner become coordinates around the raster's centre.
Gesture centred(const Gesture& gesture, const TRasterP& raster) {
  Gesture result       = gesture;
  const TPointD center = raster->getCenterD();
  for (Sample& sample : result.samples) sample.position -= center;
  return result;
}

// The Toonz raster tools move the cursor half a pixel on each axis where the
// level has an even size (getCenteredCursorPos).
TPointD evenOffset(const TRasterP& raster) {
  return TPointD(raster->getLx() % 2 == 0 ? -0.5 : 0.0,
                 raster->getLy() % 2 == 0 ? -0.5 : 0.0);
}

// The savebox the Toonz raster tools leave with the default preference
// (minimizeSaveboxAfterEditing): the bounding box of what is drawn.
void minimizeSavebox(const TToonzImageP& image) {
  TRect savebox;
  TRop::computeBBox(image->getRaster(), savebox);
  image->setSavebox(savebox);
}

class ToonzRun final : public ToonzRasterBrush::GestureOwner {
public:
  ToonzRasterBrush::Start start;
  ToonzRasterBrush::PointSettings point;
  ToonzRasterBrush::Gesture gesture;

  ToonzRun() : gesture(*this, 0) {}

  ToonzRasterBrush::PointSettings gestureSettings() override { return point; }
  TToonzImageP gestureSourceImage() override { return point.image; }
  void gestureBusy(bool busy) override {
    if (busy) {
      gesture.setActive(true);
      gesture.prepareRasters(point.image);
      gesture.begin(start);
      return;
    }
    TRect affected;
    delete gesture.takeTiles(affected);
    gesture.end();
  }
};

class FullColorRun final : public FullColorBrush::GestureOwner {
public:
  FullColorBrush::PointSettings point;
  FullColorBrush::BrushSettings brush;
  FullColorBrush::Gesture gesture;

  FullColorRun() : gesture(*this, 0) {}

  FullColorBrush::PointSettings gestureSettings() override { return point; }
  FullColorBrush::BrushSettings gestureBrush() override { return brush; }
  TRasterImageP gestureSourceImage() override { return point.image; }
  void gestureBusy(bool busy) override {
    if (busy) {
      gesture.prepareRasters(point.image);
      gesture.begin(point.image);
      gesture.setActive(true);
      return;
    }
    TRect affected;
    delete gesture.takeTiles(affected);
    gesture.end();
  }
};

// The closed outline the Polyline mode of the erasers makes of its points.
TStroke polylineOutline(std::vector<TPointD> points) {
  if (points.back() != points.front()) points.push_back(points.front());
  std::vector<TThickPoint> controls;
  for (size_t i = 0; i + 1 < points.size(); ++i) {
    controls.push_back(TThickPoint(points[i], 1));
    controls.push_back(TThickPoint(0.5 * (points[i] + points[i + 1]), 1));
  }
  controls.push_back(TThickPoint(points.back(), 1));
  return TStroke(controls);
}

std::vector<TPointD> centredPolygon(const std::vector<TPointD>& polygon,
                                    const TRasterP& raster) {
  std::vector<TPointD> result;
  const TPointD center = raster->getCenterD();
  for (const TPointD& point : polygon) result.push_back(point - center);
  return result;
}

}  // namespace

int paintToonzRaster(const TToonzImageP& image, const Gesture& gesture,
                     const ToonzRasterSettings& settings,
                     const Assistance& assistance, const Deadline& deadline) {
  const TRasterP raster = image->getRaster();
  Gesture moved         = centred(gesture, raster);
  ToonzRun run;
  run.point.image     = image;
  run.point.offset    = evenOffset(raster);
  run.point.minSize   = settings.minSize;
  run.point.maxSize   = settings.maxSize;
  run.point.pressure  = settings.pressure;
  run.point.drawOrder = ToonzRasterBrush::DrawOrder(settings.drawOrder);
  run.point.lockAlpha = settings.lockAlpha;
  run.point.brushPad =
      ToolUtils::getBrushPad(int(settings.maxSize), settings.hardness * 0.01);
  run.start.image      = image;
  run.start.styleId    = settings.styleId;
  run.start.engine     = settings.pencil || settings.hardness == 100
                             ? ToonzRasterBrush::PencilEngine
                             : ToonzRasterBrush::BlurredEngine;
  run.start.realPencil = settings.pencil;
  if (settings.pencil)
    for (Sample& sample : moved.samples)
      sample.position =
          TPointD(std::round(sample.position.x + run.point.offset.x),
                  std::round(sample.position.y + run.point.offset.y));
  ToonzRasterBrush::GestureSetup setup;
  setup.smoothRadius = settings.smoothRadius;
  setup.assistants   = assistance.source != nullptr;
  setup.replicators  = assistance.replicators;
  run.gesture.setAssistantSource(assistance.source);
  run.gesture.setup(setup);
  PointBudget budget;
  feed(run.gesture.manager(), moved, 1.0, deadline, budget);
  minimizeSavebox(image);
  return budget.count();
}

int paintFullColor(const TRasterImageP& image, const Gesture& gesture,
                   const FullColorSettings& settings,
                   const Assistance& assistance, const Deadline& deadline) {
  FullColorRun run;
  run.point.image             = image;
  run.point.pressure          = settings.pressure;
  run.brush.color             = settings.color;
  run.brush.modifierLockAlpha = settings.lockAlpha;
  run.brush.minSize           = settings.minSize;
  run.brush.maxSize           = settings.maxSize;
  run.brush.minOpacity        = settings.minOpacity;
  run.brush.maxOpacity        = settings.maxOpacity;
  run.brush.hardness          = settings.hardness;
  FullColorBrush::GestureSetup setup;
  setup.assistants  = assistance.source != nullptr;
  setup.replicators = assistance.replicators;
  run.gesture.setAssistantSource(assistance.source);
  run.gesture.setup(setup);
  PointBudget budget;
  feed(run.gesture.manager(), centred(gesture, image->getRaster()), 1.0,
       deadline, budget);
  return budget.count();
}

void eraseToonzRaster(const TToonzImageP& image, const Gesture& gesture,
                      const ToonzEraserSettings& settings,
                      const Deadline& deadline) {
  const TRasterCM32P raster = image->getRaster();
  const Gesture moved       = centred(gesture, raster);
  const TPointD offset      = evenOffset(raster);
  ToonzRasterEraser::Settings native;
  native.size      = settings.size;
  native.hardness  = settings.hardness;
  native.pencil    = settings.pencil;
  native.target    = ToonzRasterEraser::Target(settings.target);
  native.selective = settings.selectiveStyle > 0;
  native.styleId   = settings.selectiveStyle;
  native.brushPad =
      ToolUtils::getBrushPad(settings.size, settings.hardness * 0.01);
  const auto& samples = moved.samples;
  ToonzRasterEraser::Gesture eraser;
  TRectD changed;
  eraser.start(raster, samples.front().position + offset, native);
  for (size_t i = 1; i + 1 < samples.size(); ++i) {
    eraser.drag(raster, samples[i].position + offset, native, changed);
    deadline.check();
  }
  if (eraser.takesHard(native)) {
    ColorType colorType;
    bool selective;
    eraser.finishHard(colorType, selective);
  } else {
    eraser.releaseSoft(raster, samples.back().position + offset, native,
                       changed);
    eraser.finishSoft();
  }
  eraser.closeTiles();
  delete eraser.tiles();
  minimizeSavebox(image);
}

void eraseFullColor(const TRasterImageP& image, const Gesture& gesture,
                    const FullColorEraserSettings& settings,
                    const Deadline& deadline) {
  const TRasterP raster = image->getRaster();
  const Gesture moved   = centred(gesture, raster);
  FullColorEraser::Settings native;
  native.size    = settings.size;
  native.opacity = settings.opacity;
  native.brushPad =
      ToolUtils::getBrushPad(settings.size, settings.hardness * 0.01);
  const auto& samples = moved.samples;
  FullColorEraser::Gesture eraser;
  TRectD changed;
  eraser.start(raster, samples.front().position, native);
  for (size_t i = 1; i + 1 < samples.size(); ++i) {
    eraser.drag(raster, samples[i].position, native, changed);
    deadline.check();
  }
  eraser.release(raster, samples.back().position, native, changed);
  eraser.finish();
  delete eraser.tiles();
}

void eraseToonzRasterArea(const TToonzImageP& image,
                          const std::vector<TPointD>& polygon,
                          const ToonzAreaSettings& settings) {
  TStroke outline =
      polylineOutline(centredPolygon(polygon, image->getRaster()));
  ToonzRasterEraser::Area area;
  if (!ToonzRasterEraser::makeArea(image, &outline, settings.invert,
                                   settings.pencil, area))
    return;
  ToonzRasterEraser::eraseArea(
      image, area, settings.invert, ToonzRasterEraser::Target(settings.target),
      settings.selectiveStyle > 0, settings.selectiveStyle);
  minimizeSavebox(image);
}

void eraseFullColorArea(const TRasterImageP& image,
                        const std::vector<TPointD>& polygon, bool invert) {
  TStroke outline =
      polylineOutline(centredPolygon(polygon, image->getRaster()));
  FullColorEraser::Area area;
  if (!FullColorEraser::makeArea(image, &outline, invert, area)) return;
  FullColorEraser::eraseMask(image, area.mask, area.position, invert);
}

TStroke areaOutline(const std::vector<TPointD>& polygon) {
  return polylineOutline(polygon);
}

}  // namespace BrushEngine
}  // namespace GroundzeroAutomation
