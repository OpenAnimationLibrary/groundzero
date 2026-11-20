#include "automation_brush_engine.h"

#include "tools/brushpaintmode.h"
#include "tools/vectorbrushbuilder.h"
#include "tools/vectoreraserbuilder.h"

#include "tstroke.h"

#include <cmath>
#include <memory>
#include <set>

namespace GroundzeroAutomation {
namespace BrushEngine {

void Deadline::check() const {
  if (m_timer.elapsed() > kDeadlineMs)
    throw Error("deadline_exceeded",
                "The brush engine ran past its 10 s deadline; nothing "
                "changed. Send a shorter gesture.");
}

void PointBudget::observe(const TInputManager& manager) {
  int total = 0;
  for (const TTrackP& track : manager.getOutputTracks())
    if (track) total += track->size();
  m_count = std::max(m_count, total);
  if (m_count > kMaxGeneratedPoints)
    throw Error(
        "resource_limit",
        "The gesture generates more than 262144 points; nothing "
        "changed.",
        {{"bound", "generated_points"}, {"limit", kMaxGeneratedPoints}});
}

void feed(TInputManager& manager, const Gesture& gesture,
          double defaultPressure, const Deadline& deadline,
          PointBudget& budget) {
  // The ticks of the first event are after the gesture's origin (0), as a
  // tool's first event is after the moment its input manager was made.
  constexpr TTimerTicks origin = 1000000000;
  const int device             = gesture.hasPressure ? 1 : 0;
  const size_t count           = gesture.samples.size();
  for (size_t i = 0; i < count; ++i) {
    const Sample& sample = gesture.samples[i];
    manager.trackEvent(device, 0, sample.position,
                       gesture.hasPressure ? sample.pressure : defaultPressure,
                       TPointD(), gesture.hasPressure, false, i + 1 == count,
                       origin + TTimerTicks(std::llround(sample.tMs * 1e6)));
    manager.processTracks();
    budget.observe(manager);
    deadline.check();
  }
}

namespace {

// The owner of a vector Brush gesture: it keeps the fitted strokes until the
// gesture is over.
class VectorRun final : public VectorBrush::GestureOwner {
public:
  VectorBrush::PointSettings point;
  VectorBrush::FitOptions fit;
  VectorBrush::Gesture gesture;
  std::vector<std::unique_ptr<TStroke>> strokes;

  VectorRun() : gesture(*this, 0) {}

  VectorBrush::PointSettings gestureSettings() const override { return point; }
  void gestureBusy(bool busy) override {
    if (busy) return;
    gesture.removeEmptyTracks();
    for (TStroke* stroke : gesture.makeStrokes(fit))
      strokes.emplace_back(stroke);
    gesture.tracks().clear();
  }
  void gesturePainted(const TRectD&, const TPointD&) override {}
};

// The insertion sink of a caller without an editor: no undo, nothing to
// refresh, and a paint-mode warning kept to become a refusal.
class Sink final : public VectorBrush::InsertSink {
public:
  QString warningText;

  bool recordsUndo() const override { return false; }
  void addUndo(TUndo*) override {
    throw Error("internal_error",
                "The vector Brush builder made an undo object for the "
                "worker, which records none.");
  }
  void beginUndoBlock() override {}
  void endUndoBlock() override {}
  void imageChanged(const TFrameId&, TXshSimpleLevel*) override {}
  void warning(const QString& message) override {
    if (warningText.isEmpty()) warningText = message;
  }
};

std::set<int> strokeIds(const TVectorImage& image) {
  std::set<int> ids;
  for (UINT i = 0; i < image.getStrokeCount(); ++i)
    ids.insert(image.getStroke(i)->getId());
  return ids;
}

VectorBrush::GestureSetup gestureSetup(const VectorSettings& settings,
                                       const Assistance& assistance) {
  VectorBrush::GestureSetup setup;
  setup.pixelSize    = settings.pixelSize;
  setup.cameraDpi    = settings.cameraDpi;
  setup.smoothRadius = settings.smoothRadius;
  setup.fluidWidth   = settings.fluidWidth;
  setup.assistants   = assistance.source != nullptr;
  setup.replicators  = assistance.replicators;
  return setup;
}

}  // namespace

FittedStrokes fitVector(const Gesture& gesture, const VectorSettings& settings,
                        const Assistance& assistance, bool loopWhenSnapped,
                        const Deadline& deadline) {
  VectorRun run;
  run.point.minSize       = settings.minSize;
  run.point.maxSize       = settings.maxSize;
  run.point.pressure      = settings.pressure;
  run.point.artTarget     = ArtLayer::Target(settings.artTarget);
  run.fit.accuracy        = settings.accuracy;
  run.fit.styleId         = settings.styleId;
  run.fit.artTarget       = ArtLayer::Target(settings.artTarget);
  run.fit.capStyle        = settings.capStyle;
  run.fit.joinStyle       = settings.joinStyle;
  run.fit.miterLimit      = settings.miterLimit;
  run.fit.autoClose       = settings.autoClose;
  run.fit.loopWhenSnapped = loopWhenSnapped;
  run.gesture.setAssistantSource(assistance.source);
  run.gesture.setup(gestureSetup(settings, assistance));

  PointBudget budget;
  feed(run.gesture.manager(), gesture, 1.0, deadline, budget);
  if (run.strokes.size() > size_t(kMaxStrokesAdded))
    throw Error("resource_limit", "The gesture makes more than 256 strokes.",
                {{"bound", "strokes_added"}, {"limit", kMaxStrokesAdded}});
  FittedStrokes fitted;
  fitted.strokes  = std::move(run.strokes);
  fitted.fitError = 30.0 / (1 + 0.5 * settings.accuracy) * settings.pixelSize;
  fitted.generatedPoints = budget.count();
  return fitted;
}

std::vector<int> insertVector(const TVectorImageP& image, TStroke& stroke,
                              const VectorSettings& settings,
                              const QPainterPath* constraint) {
  VectorBrush::InsertOptions insert;
  insert.drawOrder           = VectorBrush::DrawOrder(settings.drawOrder);
  insert.paintMode           = BrushPaintMode::Mode(settings.paintMode);
  insert.breakAngles         = settings.breakAngles;
  insert.autoGroup           = settings.autoGroup;
  insert.autoFill            = settings.autoFill;
  insert.selectionArea       = constraint;
  const std::set<int> before = strokeIds(*image);
  Sink sink;
  VectorBrush::insertStroke(image, &stroke, insert, nullptr, TFrameId(1), sink);
  if (!sink.warningText.isEmpty())
    throw Error("unsupported_geometry",
                "The native paint mode refused the stroke: " + sink.warningText,
                {{"reason", "paint_mode_refused"}});
  std::vector<int> added;
  for (UINT i = 0; i < image->getStrokeCount(); ++i) {
    const int id = image->getStroke(i)->getId();
    if (!before.count(id)) added.push_back(id);
  }
  return added;
}

VectorOutcome paintVector(const TVectorImageP& image, const Gesture& gesture,
                          const VectorSettings& settings,
                          const Assistance& assistance,
                          const Deadline& deadline) {
  const FittedStrokes fitted =
      fitVector(gesture, settings, assistance, true, deadline);
  const QPainterPath* constraint =
      settings.paintMode == BrushPaintMode::MODE_PAINT_SELECTION
          ? &settings.selectionArea
          : nullptr;
  const std::set<int> before = strokeIds(*image);
  for (const auto& stroke : fitted.strokes) {
    insertVector(image, *stroke, settings, constraint);
    deadline.check();
  }
  VectorOutcome outcome;
  outcome.fitError        = fitted.fitError;
  outcome.generatedPoints = fitted.generatedPoints;
  for (UINT i = 0; i < image->getStrokeCount(); ++i) {
    const int id = image->getStroke(i)->getId();
    if (!before.count(id)) outcome.addedIds.push_back(id);
  }
  return outcome;
}

namespace {

// Counts what an erase replaces; the strokes stay the image's.
class CountRecord final : public VectorEraser::Record {
public:
  VectorEraseCounts counts;
  void oldStroke(int, VIStroke*) override { ++counts.removed; }
  void newStroke(int, VIStroke*) override { ++counts.pieces; }
};

VectorEraser::Options eraserOptions(int selectiveStyle) {
  VectorEraser::Options options;
  options.selective = selectiveStyle > 0;
  options.styleId   = selectiveStyle;
  return options;
}

}  // namespace

VectorEraseCounts eraseVector(const TVectorImageP& image,
                              const Gesture& gesture, double radius,
                              double pixelSize, int selectiveStyle,
                              const Deadline& deadline) {
  const VectorEraser::Options options = eraserOptions(selectiveStyle);
  CountRecord record;
  QString problem;
  VectorEraser::Gesture eraser;
  const auto& samples = gesture.samples;
  eraser.start(image, samples.front().position, pixelSize);
  // The tool erases at every sample but the release.
  for (size_t i = 0; i + 1 < samples.size(); ++i) {
    if (eraser.erase(image, samples[i].position, radius, pixelSize, options,
                     record, problem) == VectorEraser::Gesture::Refused)
      throw Error("unsupported_geometry",
                  "The native eraser refused a stroke: " + problem,
                  {{"reason", "eraser_refused"}, {"sample", int(i)}});
    deadline.check();
  }
  eraser.finish(image, record);
  return record.counts;
}

VectorEraseCounts eraseVectorArea(const TVectorImageP& image,
                                  const std::vector<TPointD>& polygon,
                                  bool invert, int selectiveStyle) {
  const TStroke outline = areaOutline(polygon);
  CountRecord record;
  VectorEraser::eraseArea(image, outline, invert, eraserOptions(selectiveStyle),
                          record);
  return record.counts;
}

}  // namespace BrushEngine
}  // namespace GroundzeroAutomation
