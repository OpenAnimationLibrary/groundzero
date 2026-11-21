#include "automation.h"
#include "automation_dispatch.h"
#include "automation_hook.h"
#include "automation_runtime.h"
#include "automation_tracker.h"

#include "ObjectTracker.h"
#include "trasterimage.h"
#include "trop.h"
#include "toonz/hook.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace GroundzeroAutomation {
namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

// P10 (D-W6D-1): a vector drawing rasterized through TOfflineGL on the
// application thread reads back with its colour, place and orientation, once
// per worker; off that thread nothing runs and nothing is cached.
void offscreenGlIsCheckedOnTheApplicationThread(Context& context) {
  if (context.runtimeState) context.runtimeState->offscreenGl.reset();
  const QJsonObject before =
      graphicsReport(context).value("offscreen_gl").toObject();
  require(before.value("status") == "not_run" &&
              before.value("reason") == "probe_not_run",
          "The offscreen GL check reported a verdict before it ran");
  InWorkerGraphicsCheck off;
  std::thread([&off, &context] {
    off = ensureOffscreenGlCheck(context);
  }).join();
  require(off.status == "unavailable" && off.reason == "not_application_thread",
          "The offscreen GL check ran off the application thread");
  require(graphicsReport(context)
                  .value("offscreen_gl")
                  .toObject()
                  .value("status") == "not_run",
          "A refused off-thread check was cached");
  const InWorkerGraphicsCheck check = ensureOffscreenGlCheck(context);
  require(
      check.qualified() && check.reason.isEmpty(),
      "TOfflineGL did not rasterize the vector check drawing in the worker");
  const QJsonObject report =
      graphicsReport(context).value("offscreen_gl").toObject();
  require(report.value("status") == "qualified" &&
              report.value("reason").isNull() &&
              report.value("elapsed_ms").toDouble() >= 0,
          "The graphics report does not carry the qualified check");
  require(ensureOffscreenGlCheck(context).elapsedMs == check.elapsedMs,
          "A cached offscreen GL verdict was not reused");
}

// The P-TK-1 fixture: a textured block moving by (2, 1) pixels per drawing in
// 1,280 by 960 frames, which the popup downsamples to 1,024 by 768.
constexpr int FrameWidth    = 1280;
constexpr int FrameHeight   = 960;
constexpr int Block         = 32;
constexpr int Frames        = 6;
constexpr double Dpi        = 64;
constexpr double RegionSide = 40;
constexpr float Threshold   = 0.2f;
constexpr float Sensitivity = 10.f / 1000;

TRaster32P fixtureFrame(int index) {
  TRaster32P raster(FrameWidth, FrameHeight);
  raster->fill(TPixel32(0, 0, 0, 0));
  const int left = 600 + 2 * index, bottom = 400 + index;
  for (int y = 0; y < Block; ++y)
    for (int x = 0; x < Block; ++x)
      raster->pixels(bottom + y)[left + x] =
          TPixel32(40 + 6 * x, 230 - 6 * y, 60 + 3 * (x + y), 255);
  return raster;
}

// The block's centre in drawing 1, as a raster hook (pixels from the centre).
TPointD hookStart() {
  return TPointD(600 + Block / 2 - FrameWidth / 2,
                 400 + Block / 2 - FrameHeight / 2);
}

TRaster32P downsampled(const TRaster32P& raster, const TAffine& affine) {
  const TRectD box = affine * convert(raster->getBounds());
  TRaster32P result(TDimension(box.getLx(), box.getLy()));
  result->clear();
  TRop::resample(result, raster, affine);
  return result;
}

// The Tracker popup's setup and trackCurrentFrame for one region,
// transcribed from trackerpopup.cpp without TApp. With one region and no
// lost frame Predict3D never changes a position, so it is left out.
std::vector<TPointD> nativeTrack() {
  const double factor   = std::min(1024.0 / FrameWidth, 768.0 / FrameHeight);
  const TAffine affine  = TScale(factor);
  TRaster32P raster     = downsampled(fixtureFrame(0), affine);
  const TDimension size = raster->getSize();
  const TPointD origin  = raster->getCenterD() - TPointD(size.lx, 0);
  const TPointD at      = affine * hookStart();
  const TRectD box      = affine * TRectD(TDimensionD(RegionSide, RegionSide));
  CObjectTracker tracker(size.lx, size.ly, true, false, false);
  tracker.ObjectTrackerInitObjectParameters(
      0, short(at.x - origin.x), short(-(at.y - origin.y)), short(box.getLx()),
      short(box.getLy()), 8, 0, Threshold, 0.6f * Threshold);
  tracker.ObjeckTrackerHandlerByUser(&raster);
  TRaster32P model = raster;
  std::vector<TPointD> positions;
  for (int index = 1; index < Frames; ++index) {
    raster = downsampled(fixtureFrame(index), affine);
    if (tracker.track) tracker.ObjeckTrackerHandlerByUser(&raster);
    const float distance = tracker.Matching(&raster, &model);
    if (distance < Sensitivity && tracker.track) {
      model = raster;
      tracker.updateTemp();
    }
    require(tracker.track, "The native tracker lost the fixture's block");
    const NEIGHBOUR position = tracker.GetPosition();
    positions.push_back(affine.inv() *
                        TPointD(origin.x + position.X, origin.y - position.Y));
  }
  return positions;
}

QJsonObject dispatched(Dispatcher& dispatcher, const QString& method,
                       const QJsonObject& params) {
  const QJsonObject response = dispatcher.dispatch(
      {{"id", "tracker-test"}, {"method", method}, {"params", params}});
  if (!response.contains("result"))
    throw std::runtime_error(
        (method + ": " + QJsonDocument(response).toJson(QJsonDocument::Compact))
            .toStdString());
  return response.value("result").toObject();
}

struct Fixture final {
  Document* document     = nullptr;
  TXshSimpleLevel* level = nullptr;
  QString levelId, columnId;
};

Fixture buildFixture(Context& context, Dispatcher& dispatcher,
                     const QString& operation) {
  const QJsonObject created = dispatched(dispatcher, "scene.create",
                                         {{"operation_id", operation},
                                          {"name", "Tracker"},
                                          {"width_px", 64},
                                          {"height_px", 64},
                                          {"width_in", 1},
                                          {"height_in", 1},
                                          {"frame_rate", 24}});
  Fixture fixture;
  fixture.document = &context.document(created.value("document_id").toString());
  ToonzScene& scene = *fixture.document->scene;
  fixture.level = scene
                      .createNewLevel(OVL_XSHLEVEL, L"Tracked",
                                      TDimension(FrameWidth, FrameHeight), Dpi)
                      ->getSimpleLevel();
  for (int index = 0; index < Frames; ++index) {
    TRasterImageP image(fixtureFrame(index));
    image->setDpi(Dpi, Dpi);
    fixture.level->setFrame(TFrameId(index + 1), image);
    scene.getXsheet()->setCell(index, 0,
                               TXshCell(fixture.level, TFrameId(index + 1)));
  }
  Hook* hook = fixture.level->getHookSet()->touchHook(0);
  hook->setAPos(TFrameId(1), hookStart());
  hook->setTrackerObjectId(0);
  hook->setTrackerRegionWidth(RegionSide);
  hook->setTrackerRegionHeight(RegionSide);
  fixture.levelId = fixture.document->idForLevel(fixture.level);
  fixture.columnId =
      fixture.document->idForColumn(scene.getXsheet()->getColumn(0));
  return fixture;
}

// P-TK-1: the worker's job equals the popup's frame-by-frame arithmetic,
// downsampling included.
void workerTrackingEqualsNative(Context& context) {
  Dispatcher dispatcher(context);
  const Fixture fixture = buildFixture(context, dispatcher, "tracker-p-tk-1");
  Document& document    = *fixture.document;
  const QJsonObject record = startTrackerAnalysisUnscheduled(
      context, document,
      {{"document_id", document.id},
       {"expected_revision", document.revisionText()},
       {"operation_id", "tracker-analyze"},
       {"level_id", fixture.levelId},
       {"column_id", fixture.columnId},
       {"start_row", 0},
       {"end_row", Frames - 1},
       {"threshold", double(Threshold)},
       {"sensitivity", 10}});
  const QString job = record.value("job_id").toString();
  for (int guard = 0; guard < 100 && stepTrackerAnalysis(context, job);
       ++guard) {
  }
  const TrackerJobView view = trackerJobView(context, job);
  require(view.usable && view.status == "completed",
          "The tracker job did not complete");
  const std::vector<TPointD> native = nativeTrack();
  require(view.proposals.size() == native.size(),
          "The worker proposed a different number of frames");
  for (std::size_t index = 0; index < native.size(); ++index)
    require(view.proposals[index].state == "tracked" &&
                view.proposals[index].row == int(index) + 1 &&
                view.proposals[index].position == native[index],
            "A worker proposal differs from the native tracker's position");
  const TPointD moved = hookStart() + TPointD(2 * (Frames - 1), Frames - 1);
  require(std::abs(native.back().x - moved.x) <= 2 &&
              std::abs(native.back().y - moved.y) <= 2,
          "The native tracker did not follow the fixture's motion");
  const QJsonObject status =
      dispatched(dispatcher, "job.status", {{"job_id", job}});
  require(status.value("tracking").toObject().value("downsample_scale") == 0.8,
          "The job does not report the popup's downsampling");
  context.removeDocument(document.id);
}

// P-TK-2: admission refuses non-dense tracker ids, which the native tracker
// set dereferences as a null (records/w6-probes/tracker.md).
void nonDenseIdsAreRefused(Context& context) {
  Dispatcher dispatcher(context);
  const Fixture fixture = buildFixture(context, dispatcher, "tracker-p-tk-2");
  fixture.level->getHookSet()->getHook(0)->setTrackerObjectId(1);
  try {
    validateAutomationHooks(*fixture.document->scene);
    throw std::runtime_error("Admission took non-dense tracker ids");
  } catch (const Error& error) {
    require(error.code == "invalid_params" &&
                error.details.value("reason") == "non_dense_tracker_ids",
            "Non-dense tracker ids were refused for another reason");
  }
  context.removeDocument(fixture.document->id);
}

}  // namespace

void runAutomationTrackerTests(Context& context) {
  offscreenGlIsCheckedOnTheApplicationThread(context);
  workerTrackingEqualsNative(context);
  nonDenseIdsAreRefused(context);
  std::cout << "automation-tracker-test: offscreen GL check, native tracking "
               "parity and dense tracker ids PASS\n";
}

}  // namespace GroundzeroAutomation
