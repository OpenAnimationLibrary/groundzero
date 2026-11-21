// tracker.analyze's job (contracts rigging R5, w6-inbetween TA-4 to TA-8).
//
// The engine is the native CObjectTracker with the Tracker popup's
// parameters and frame handling (trackerpopup.cpp setup and
// trackCurrentFrame): rows map to raw cells of one column, frames above
// 1,024 by 768 are downsampled, threshold B is 0.6 times the threshold,
// occlusion and "Include Background" are off. A target lost in a frame has
// no position: Predict3D is never called (TA-6). The application thread
// prepares one frame per tick (vector frames rasterized there through one
// TOfflineGL per job, TA-8); a single-thread pool tracks it.
#include "automation_tracker.h"
#include "automation_drawing_digest.h"
#include "automation_hook.h"
#include "automation_jobs.h"
#include "automation_runtime.h"

#include "ObjectTracker.h"
#include "tofflinegl.h"
#include "tpalette.h"
#include "trasterimage.h"
#include "trop.h"
#include "tropcm.h"
#include "ttoonzimage.h"
#include "tvectorimage.h"
#include "tvectorrenderdata.h"
#include "toonz/hook.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QThreadPool>
#include <QTimer>

#include <atomic>
#include <cmath>
#include <map>
#include <memory>

namespace GroundzeroAutomation {
namespace {

constexpr int MaxRows             = 1000;
constexpr double MaxFrameCost     = 2e9;
constexpr double MaxJobCost       = 1e12;
constexpr int DeadlineMs          = 600000;
constexpr int MaxVectorStrokes    = 2048;
constexpr int MaxDownsampledWidth = 1024;
constexpr int MaxDownsampledHight = 768;
// CObjectTracker's search: 33 by 33 half-pixel offsets, three channels.
constexpr double SearchPositions = 1089 * 3;
// The popup's template search size (dimtemp).
constexpr short TemplateSize = 8;
constexpr int PageRows       = 256;

enum class Source { Raster, ToonzRaster, Vector };
enum class State { Preparing, Running, Completed, Failed, Canceled, Deadline };

QString sourceText(Source source) {
  if (source == Source::Vector) return "vector";
  return source == Source::ToonzRaster ? "toonz_raster" : "raster";
}

QJsonObject drawingId(const TFrameId& frame) {
  return {{"number", frame.getNumber()}, {"suffix", frame.getLetter()}};
}

[[noreturn]] void refuse(const QString& reason, const QString& message,
                         QJsonObject details = {}) {
  details.insert("reason", reason);
  throw Error("unsupported_target", message, details);
}

struct Region final {
  int hookNumber = 0;
  int objectId   = 0;
  short x = 0, y = 0, width = 0, height = 0;
};

struct Plan final {
  QJsonObject request;
  QString levelId;
  QString columnId;
  std::vector<std::pair<int, TFrameId>> rows;
  Source source = Source::Raster;
  TDimension frameSize;
  TDimension trackedSize;
  TAffine affine;
  double scale = 1;
  TPointD perInch;
  float threshold   = 0;
  float sensitivity = 0;
  short variable    = 0;
  std::vector<Region> regions;
  double frameCost = 0;
};

TXshSimpleLevel& planLevel(Document& document, const QJsonObject& params) {
  TXshSimpleLevel* level =
      document.level(requiredString(params, "level_id"))->getSimpleLevel();
  if (!level)
    throw Error("unsupported_level", "Tracking needs a simple drawing level.");
  return *level;
}

// TA-5: raw cells of one column, one row per drawing, drawing numbers
// rising by one; held, sparse, suffixed or foreign cells are refused rather
// than collapsed as the popup does.
void readRows(Document& document, TXshSimpleLevel& level,
              const QJsonObject& params, Plan& plan) {
  plan.columnId           = requiredString(params, "column_id");
  TXshColumn* owner       = document.column(plan.columnId);
  TXshLevelColumn* column = owner ? owner->getLevelColumn() : nullptr;
  if (!column)
    refuse("not_level_column", "Tracking reads the cells of a level column.");
  if (column->isTimeRemapActive())
    refuse("time_remap_active",
           "The column's time remap is active; tracking reads raw cells.");
  const int start = params.value("start_row").toInt();
  const int end   = params.value("end_row").toInt();
  if (end <= start)
    throw Error("invalid_params", "end_row must be after start_row.",
                {{"reason", "empty_range"}});
  if (end - start + 1 > MaxRows)
    throw Error("resource_limit", "A tracker job reads at most 1,000 rows.",
                {{"limit", "rows"}, {"maximum", MaxRows}});
  for (int row = start; row <= end; ++row) {
    const TXshCell cell = column->getCell(row);
    if (cell.isEmpty() || cell.getSimpleLevel() != &level)
      refuse("row_not_this_level",
             "Every row of the range must expose a drawing of the level.",
             {{"row", row}});
    const TFrameId frame = cell.getFrameId();
    if (!frame.getLetter().isEmpty())
      throw Error("unsupported_drawing_id",
                  "Tracking refuses suffixed drawing IDs.",
                  {{"reason", "suffixed"}, {"row", row}});
    if (!plan.rows.empty()) {
      const int previous = plan.rows.back().second.getNumber();
      if (frame.getNumber() != previous + 1)
        throw Error(
            "unsupported_drawing_id",
            "Each row must expose the next drawing number; the native "
            "tracker would collapse held or sparse drawings.",
            {{"reason", frame.getNumber() == previous ? "held" : "sparse"},
             {"row", row}});
    }
    if (!level.isFid(frame))
      throw Error("missing_drawing", "A row exposes a missing drawing.",
                  {{"row", row}, {"drawing_id", drawingId(frame)}});
    plan.rows.emplace_back(row, frame);
  }
}

TDimension rasterSize(TXshSimpleLevel& level, const TFrameId& frame,
                      Source source) {
  const TImageP image = level.getFrame(frame, false);
  if (source == Source::ToonzRaster) {
    TToonzImageP toonz = image;
    if (!toonz) throw Error("unsupported_level", "A drawing has no raster.");
    return toonz->getSize();
  }
  TRasterImageP raster = image;
  if (!raster || !TRaster32P(raster->getRaster()))
    throw Error("unsupported_level",
                "Tracking reads 8-bit RGBA or Toonz raster drawings.");
  return raster->getRaster()->getSize();
}

// The frame size every drawing shares; vector frames take the camera's.
void readSource(Context& context, Document& document, TXshSimpleLevel& level,
                Plan& plan) {
  const int type = level.getType();
  if (type == PLI_XSHLEVEL) {
    plan.source                    = Source::Vector;
    const InWorkerGraphicsCheck gl = ensureOffscreenGlCheck(context);
    if (!gl.qualified())
      throw Error(
          "render_unavailable",
          "Vector frames are rasterized with offscreen OpenGL, which "
          "this worker does not have.",
          {{"cause", "offscreen_gl_unavailable"}, {"reason", gl.reason}});
    TCamera* camera = document.scene->getCurrentCamera();
    plan.frameSize  = camera->getRes();
    for (const auto& [row, frame] : plan.rows) {
      TVectorImageP image = level.getFrame(frame, false);
      if (image && int(image->getStrokeCount()) > MaxVectorStrokes)
        throw Error("resource_limit",
                    "A tracked vector drawing has at most 2,048 strokes.",
                    {{"limit", "strokes"}, {"row", row}});
    }
    return;
  }
  plan.source    = type == TZP_XSHLEVEL ? Source::ToonzRaster : Source::Raster;
  plan.frameSize = rasterSize(level, plan.rows.front().second, plan.source);
  for (const auto& [row, frame] : plan.rows)
    if (rasterSize(level, frame, plan.source) != plan.frameSize)
      refuse("drawing_sizes_differ",
             "Every tracked drawing must have the same size.", {{"row", row}});
}

// The popup's downsampling above 1,024 by 768.
void readScale(Plan& plan) {
  const TDimension size = plan.frameSize;
  plan.trackedSize      = size;
  if (size.lx <= MaxDownsampledWidth && size.ly <= MaxDownsampledHight) return;
  plan.scale  = std::min(double(MaxDownsampledWidth) / size.lx,
                         double(MaxDownsampledHight) / size.ly);
  plan.affine = TScale(plan.scale);
  const TRectD scaled =
      plan.affine * convert(TRect(TPoint(), TDimension(size.lx, size.ly)));
  plan.trackedSize = TDimension(scaled.getLx(), scaled.getLy());
}

TPointD rasterOrigin(const Plan& plan) {
  const TDimension size = plan.trackedSize;
  return TPointD(0.5 * size.lx, 0.5 * size.ly) - TPointD(size.lx, 0);
}

// One region as Tracker::setup places it: position at start_row's drawing,
// size through the downsampling, inside the image (TA-5).
Region placeRegion(const Plan& plan, Hook& hook, int number) {
  Region region;
  region.hookNumber     = number;
  region.objectId       = hook.getTrackerObjectId();
  const TDimension size = plan.trackedSize;
  const TPointD origin  = rasterOrigin(plan);
  const TPointD at      = plan.affine * hook.getPos(plan.rows.front().second);
  region.x              = short(at.x - origin.x);
  region.y              = short(-(at.y - origin.y));
  const TRectD box =
      plan.affine * TRectD(TDimensionD(hook.getTrackerRegionWidth(),
                                       hook.getTrackerRegionHeight()));
  region.width      = short(box.getLx());
  region.height     = short(box.getLy());
  const bool inside = region.x >= 0 && region.x <= size.lx - 1 &&
                      region.y >= 0 && region.y <= size.ly - 1 &&
                      region.width > 0 && region.height > 0 &&
                      region.x - 0.5 * region.width >= 0 &&
                      region.x + 0.5 * region.width <= size.lx &&
                      region.y - 0.5 * region.height >= 0 &&
                      region.y + 0.5 * region.height <= size.ly;
  if (!inside)
    refuse("region_outside_image",
           "A tracker region lies outside the tracked image at start_row.",
           {{"hook_number", number}});
  return region;
}

// Regions in the popup's order: objects by id, hooks of an object in hook
// order. Static cost per frame (TA-7).
void readRegions(TXshSimpleLevel& level, Plan& plan) {
  std::map<int, std::vector<int>> objects;
  HookSet* hooks = level.getHookSet();
  for (int index = 0; index < hooks->getHookCount(); ++index)
    if (Hook* hook = hooks->getHook(index))
      if (!hook->isEmpty() && hook->getTrackerObjectId() >= 0)
        objects[hook->getTrackerObjectId()].push_back(index + 1);
  if (objects.empty())
    refuse("no_regions",
           "The level has no tracker regions; set them with "
           "tracker.regions.set.");
  for (const auto& [id, numbers] : objects)
    for (int number : numbers) {
      const Region region =
          placeRegion(plan, *hooks->getHook(number - 1), number);
      plan.frameCost += SearchPositions * (2.0 * region.width - 1) *
                        (2.0 * region.height - 1);
      plan.regions.push_back(region);
    }
  if (plan.frameCost > MaxFrameCost)
    throw Error("resource_limit",
                "The regions cost more than 2e9 comparisons per frame.",
                {{"limit", "frame_cost"}, {"cost", plan.frameCost}});
  if (plan.frameCost * double(plan.rows.size() - 1) > MaxJobCost)
    throw Error("resource_limit", "The job costs more than 1e12 comparisons.",
                {{"limit", "job_cost"},
                 {"cost", plan.frameCost * double(plan.rows.size() - 1)}});
}

Plan readPlan(Context& context, Document& document, const QJsonObject& params) {
  Plan plan;
  plan.request         = params;
  TXshSimpleLevel& lvl = planLevel(document, params);
  plan.levelId         = document.idForLevel(&lvl);
  plan.perInch         = automationHookUnitsPerInch(lvl);
  validateAutomationHooks(*document.scene);
  readRows(document, lvl, params, plan);
  readSource(context, document, lvl, plan);
  readScale(plan);
  readRegions(lvl, plan);
  plan.threshold   = float(params.value("threshold").toDouble());
  plan.sensitivity = float(params.value("sensitivity").toDouble() / 1000);
  plan.variable    = params.value("variable_region_size").toBool(false) ? 1 : 0;
  return plan;
}

TRaster32P resampled(const TRaster32P& raster, const TAffine& affine) {
  if (affine.isIdentity()) return raster;
  const TRectD box = affine * convert(raster->getBounds());
  TRaster32P result(TDimension(box.getLx(), box.getLy()));
  result->clear();
  TRop::resample(result, raster, affine);
  return result;
}

// The trackers and their templates; touched by one thread at a time.
struct Engine final {
  std::vector<std::unique_ptr<CObjectTracker>> trackers;
  std::vector<TRaster32P> templates;
};

struct Outcome final {
  QString state;
  short x = 0, y = 0;
};

// Tracker::setup's first frame: histograms and templates.
void startEngine(Engine& engine, const Plan& plan, TRaster32P frame) {
  const TDimension size = frame->getSize();
  for (const Region& region : plan.regions) {
    auto tracker =
        std::make_unique<CObjectTracker>(size.lx, size.ly, true, false, false);
    tracker->ObjectTrackerInitObjectParameters(
        short(region.objectId), region.x, region.y, region.width, region.height,
        TemplateSize, plan.variable, plan.threshold, 0.6f * plan.threshold);
    tracker->ObjeckTrackerHandlerByUser(&frame);
    engine.trackers.push_back(std::move(tracker));
    engine.templates.push_back(frame);
  }
}

// Tracker::trackCurrentFrame without Predict3D: a lost target keeps the
// engine's own last position and reports none.
std::vector<Outcome> trackFrame(Engine& engine, const Plan& plan,
                                TRaster32P frame) {
  std::vector<Outcome> outcomes;
  for (std::size_t index = 0; index < engine.trackers.size(); ++index) {
    CObjectTracker& tracker = *engine.trackers[index];
    if (tracker.track) tracker.ObjeckTrackerHandlerByUser(&frame);
    const float distance = tracker.Matching(&frame, &engine.templates[index]);
    if (distance < plan.sensitivity && tracker.track) {
      engine.templates[index] = frame;
      tracker.updateTemp();
    }
    const NEIGHBOUR at  = tracker.GetPosition();
    const QString state = !tracker.track                         ? "lost"
                          : tracker.GetVisibility() == "WARNING" ? "warning"
                                                                 : "tracked";
    outcomes.push_back({state, at.X, at.Y});
  }
  return outcomes;
}

QThreadPool& trackerPool() {
  static QThreadPool* pool = [] {
    auto* created = new QThreadPool();
    created->setMaxThreadCount(1);
    return created;
  }();
  return *pool;
}

// A frame handed to the pool; `done` is read on the application thread.
struct Pending final {
  std::shared_ptr<Engine> engine;
  // The frame's drawing digest, recorded once its proposals are.
  QString digest;
  std::vector<Outcome> outcomes;
  QString failure;
  std::atomic<bool> done{false};
  std::atomic<bool> abandoned{false};
};

class TrackerJob final : public Job,
                         public std::enable_shared_from_this<TrackerJob> {
public:
  Context* context = nullptr;
  JobCommon common;
  Plan plan;
  State state      = State::Preparing;
  std::size_t next = 0;
  std::vector<TrackerProposal> proposals;
  std::map<int, QString> digests;
  std::atomic<qint64> interruptMs{-1};
  bool inlineFrames     = false;
  qint64 longestSliceMs = 0;

  QString id() const override { return common.id; }
  JobLane lane() const override { return JobLane::Analysis; }
  QString documentId() const override { return common.documentId; }
  bool terminal() const override {
    return state != State::Preparing && state != State::Running;
  }
  qint64 reservedBytes() const override { return 0; }
  QJsonObject record() const override;
  QJsonValue result(Context& owner, const QJsonObject& params) override;

  void cancel() override {
    if (common.cancelRequested) return;
    const qint64 asked     = interruptMs.load();
    common.cancelRequested = true;
    common.cancelMs        = asked >= 0 ? asked : now();
    // A frame in the pool cannot be stopped; its result is no longer wanted.
    if (m_pending && !terminal()) {
      m_pending->abandoned = true;
      m_pending.reset();
      finish(State::Canceled);
    }
  }
  void interrupt(qint64 requestedMs) override {
    qint64 unset = -1;
    interruptMs.compare_exchange_strong(unset, requestedMs);
  }

  qint64 now() const { return jobRegistry(*context).elapsedMs(); }
  void schedule() {
    QTimer::singleShot(0, QCoreApplication::instance(),
                       [self = shared_from_this()] { self->tick(); });
  }
  bool step();
  QString statusText() const;
  QString sourceDigest() const;

private:
  std::shared_ptr<Engine> m_engine = std::make_shared<Engine>();
  std::shared_ptr<Pending> m_pending;
  std::unique_ptr<TOfflineGL> m_gl;

  void tick() {
    const bool more = step();
    jobRegistry(*context).publish();
    if (more && !m_pending) schedule();
  }
  bool guardedStep();
  TRaster32P loadFrame(TXshSimpleLevel& level, const TFrameId& frame);
  void dispatch(TRaster32P frame);
  bool collect();
  void finish(State end);
  void fail(const QString& code, const QString& message);
  QJsonObject trackingRecord() const;
  QJsonObject proposalJson(const TrackerProposal& proposal) const;
};

QString TrackerJob::statusText() const {
  switch (state) {
  case State::Completed:
    return "completed";
  case State::Failed:
    return "failed";
  case State::Canceled:
    return "canceled";
  case State::Deadline:
    return "deadline_exceeded";
  case State::Preparing:
  case State::Running:
    break;
  }
  if (common.cancelRequested) return "cancellation_requested";
  return state == State::Preparing ? "preparing" : "running";
}

// SHA-256 of the processed rows' drawing digests, in row order.
QString TrackerJob::sourceDigest() const {
  QCryptographicHash hash(QCryptographicHash::Sha256);
  for (const auto& [row, digest] : digests)
    hash.addData(QString("%1:%2\n").arg(row).arg(digest).toUtf8());
  return QString::fromLatin1(hash.result().toHex());
}

QJsonObject TrackerJob::trackingRecord() const {
  const QJsonValue last =
      digests.empty() ? QJsonValue() : QJsonValue(digests.rbegin()->first);
  QJsonObject counts{{"tracked", 0}, {"warning", 0}, {"lost", 0}};
  for (const auto& proposal : proposals)
    counts.insert(proposal.state, counts.value(proposal.state).toInt() + 1);
  return {{"level_id", plan.levelId},
          {"column_id", plan.columnId},
          {"source", sourceText(plan.source)},
          {"start_row", plan.rows.front().first},
          {"end_row", plan.rows.back().first},
          {"last_row", last},
          {"frames_done", int(digests.size())},
          {"frames_total", int(plan.rows.size())},
          {"regions", int(plan.regions.size())},
          {"frame_size", QJsonObject{{"width", plan.frameSize.lx},
                                     {"height", plan.frameSize.ly}}},
          {"downsample_scale", plan.scale},
          {"tracked_size", QJsonObject{{"width", plan.trackedSize.lx},
                                       {"height", plan.trackedSize.ly}}},
          {"frame_cost", plan.frameCost},
          {"proposals", counts},
          {"source_digest", terminal() && state != State::Failed
                                ? QJsonValue(sourceDigest())
                                : QJsonValue()}};
}

QJsonObject TrackerJob::record() const {
  const QJsonObject limits{{"deadline_ms", DeadlineMs},
                           {"storage_reserved_bytes", 0},
                           {"cancel_grace_ms", CancelGraceMs}};
  const QJsonObject progress{{"unit", "frames"},
                             {"done", int(digests.size())},
                             {"total", int(plan.rows.size())}};
  const QJsonObject outputs{{"directory", QJsonValue()},
                            {"artifact_count", 0},
                            {"result_rows", int(proposals.size())}};
  QJsonObject result = commonRecord(*context, common, statusText(), terminal(),
                                    limits, progress, outputs);
  result.insert("tracking", trackingRecord());
  return result;
}

QJsonObject TrackerJob::proposalJson(const TrackerProposal& proposal) const {
  const QJsonValue position =
      proposal.state == "lost"
          ? QJsonValue()
          : QJsonValue(
                QJsonObject{{"x", proposal.position.x / plan.perInch.x},
                            {"y", proposal.position.y / plan.perInch.y}});
  return {{"row", proposal.row},
          {"drawing_id", drawingId(proposal.frame)},
          {"hook_number", proposal.hookNumber},
          {"state", proposal.state},
          {"position", position}};
}

QJsonValue TrackerJob::result(Context&, const QJsonObject& params) {
  if (!terminal())
    throw Error("result_unavailable",
                "The job has not finished; poll job.status.",
                {{"status", statusText()}});
  if (state == State::Failed)
    throw Error("result_unavailable", "The job failed and has no proposals.",
                {{"status", "failed"}, {"failure", common.failure}});
  const int offset = integerParam(params, "offset", 0, 65536, 0);
  const int limit  = integerParam(params, "limit", 1, PageRows, 64);
  QJsonArray page;
  for (int index = offset; index < int(proposals.size()) && page.size() < limit;
       ++index)
    page.append(proposalJson(proposals[std::size_t(index)]));
  const int end = offset + page.size();
  QJsonArray reasons;
  if (state == State::Canceled) reasons.append("canceled");
  if (state == State::Deadline) reasons.append("deadline");
  return QJsonObject{
      {"job_id", common.id},
      {"kind", common.kind},
      {"status", statusText()},
      {"complete", state == State::Completed},
      {"reasons", reasons},
      {"unit", "inch"},
      {"tracking", trackingRecord()},
      {"rows", page},
      {"total_rows", int(proposals.size())},
      {"offset", offset},
      {"next_offset",
       end < int(proposals.size()) ? QJsonValue(end) : QJsonValue()},
      {"source_revision", common.revision}};
}

void TrackerJob::fail(const QString& code, const QString& message) {
  common.failure = QJsonObject{
      {"code", code}, {"phase", "analyze"}, {"message", message.left(2048)}};
  proposals.clear();
  digests.clear();
  m_gl.reset();
  state          = State::Failed;
  common.endedMs = now();
}

void TrackerJob::finish(State end) {
  m_gl.reset();
  state          = end;
  common.endedMs = now();
}

TRaster32P TrackerJob::loadFrame(TXshSimpleLevel& level,
                                 const TFrameId& frame) {
  const TImageP image = level.getFrame(frame, false);
  if (plan.source == Source::Raster) {
    TRasterImageP raster = image;
    return TRaster32P(raster->getRaster())->clone();
  }
  TPaletteP palette = level.getPalette();
  if (!palette) throw Error("unsupported_level", "The level has no palette.");
  if (plan.source == Source::ToonzRaster) {
    TToonzImageP toonz  = image;
    TRasterCM32P mapped = toonz->getCMapped();
    TRaster32P raster(mapped->getSize());
    TRop::convert(raster, mapped, palette);
    return raster;
  }
  // TA-8: on the application thread, one TOfflineGL for the whole job.
  TVectorImageP vector  = image;
  const TDimension size = plan.frameSize;
  TVectorImageP copy    = vector->clone();
  copy->transform(TTranslation((size.lx - 1) * 0.5, (size.ly - 1) * 0.5), true);
  const TVectorRenderData data(TVectorRenderData::ProductionSettings(),
                               TAffine(), size, palette.getPointer());
  if (!m_gl) m_gl = std::make_unique<TOfflineGL>(size);
  m_gl->makeCurrent();
  m_gl->clear(TPixel32(0, 0, 0, 0));
  m_gl->draw(copy, data);
  TRaster32P raster = m_gl->getRaster();
  m_gl->doneCurrent();
  return raster;
}

void TrackerJob::dispatch(TRaster32P frame) {
  auto pending     = std::make_shared<Pending>();
  pending->engine  = m_engine;
  m_pending        = pending;
  const bool first = next == 0;
  const Plan* work = &plan;
  auto run         = [pending, frame, first, work, self = shared_from_this()] {
    try {
      const TRaster32P tracked = resampled(frame, work->affine);
      if (first)
        startEngine(*pending->engine, *work, tracked);
      else
        pending->outcomes = trackFrame(*pending->engine, *work, tracked);
    } catch (const std::exception& error) {
      pending->failure = QString::fromUtf8(error.what());
    } catch (...) {
      pending->failure = "The native tracker raised an unrecognized error.";
    }
    pending->done = true;
  };
  if (inlineFrames) return run();
  trackerPool().start([run, pending, self = shared_from_this()] {
    run();
    QMetaObject::invokeMethod(
        QCoreApplication::instance(),
        [pending, self] {
          if (!pending->abandoned && !self->terminal()) self->schedule();
        },
        Qt::QueuedConnection);
  });
}

// The finished frame's proposals, published before the next frame.
bool TrackerJob::collect() {
  const auto pending = m_pending;
  m_pending.reset();
  if (!pending->failure.isEmpty()) {
    fail("native_error", pending->failure);
    return false;
  }
  const auto& [row, frame] = plan.rows[next];
  digests[row]             = pending->digest;
  const TPointD origin     = rasterOrigin(plan);
  for (std::size_t index = 0; index < pending->outcomes.size(); ++index) {
    const Outcome& outcome = pending->outcomes[index];
    const TPointD global(origin.x + outcome.x, origin.y - outcome.y);
    proposals.push_back({row, frame, plan.regions[index].hookNumber,
                         outcome.state, plan.affine.inv() * global});
  }
  ++next;
  return true;
}

bool TrackerJob::guardedStep() {
  try {
    if (common.startedMs < 0) {
      common.startedMs = now();
      state            = State::Running;
    }
    if (common.cancelRequested) {
      finish(State::Canceled);
      return false;
    }
    if (now() - common.startedMs > DeadlineMs) {
      finish(State::Deadline);
      return false;
    }
    Document& document = context->document(common.documentId);
    if (document.revisionText() != common.revision)
      throw Error("revision_changed",
                  "The document changed after the tracking began.",
                  {{"revision", document.revisionText()}});
    if (m_pending) {
      if (!m_pending->done) return true;
      const bool more = collect();
      if (!more) return false;
    }
    if (next >= plan.rows.size()) {
      finish(State::Completed);
      return false;
    }
    TXshSimpleLevel* level   = document.level(plan.levelId)->getSimpleLevel();
    const auto& [row, frame] = plan.rows[next];
    const QString digest = drawingContentDigest(level->getFrame(frame, false));
    dispatch(loadFrame(*level, frame));
    m_pending->digest = digest;
    return true;
  } catch (const Error& error) {
    fail(error.code, error.message);
  } catch (const TException& error) {
    fail("native_error", QString::fromStdWString(error.getMessage()));
  } catch (const std::exception& error) {
    fail("native_error", QString::fromUtf8(error.what()));
  }
  return false;
}

bool TrackerJob::step() {
  if (terminal()) return false;
  QElapsedTimer timer;
  timer.start();
  const bool more = guardedStep();
  longestSliceMs  = std::max<qint64>(longestSliceMs, timer.elapsed());
  return more;
}

std::shared_ptr<TrackerJob> startTracker(Context& context, Document& document,
                                         const QJsonObject& params) {
  if (document.revisionText() != requiredString(params, "expected_revision"))
    throw Error(
        "revision_conflict",
        "The document changed; inspect its current revision first.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
  const Plan plan       = readPlan(context, document, params);
  JobRegistry& registry = jobRegistry(context);
  registry.admitAnalysis({}, 0);
  auto job                = std::make_shared<TrackerJob>();
  job->context            = &context;
  job->plan               = plan;
  job->common.id          = registry.newJobId();
  job->common.kind        = "tracker_analysis";
  job->common.lane        = JobLane::Analysis;
  job->common.documentId  = document.id;
  job->common.revision    = document.revisionText();
  job->common.request     = params;
  job->common.submittedMs = registry.elapsedMs();
  context.markMutationStarted();
  registry.add(job);
  return job;
}

std::shared_ptr<TrackerJob> trackerJob(Context& context, const QString& id) {
  const auto job =
      std::dynamic_pointer_cast<TrackerJob>(retainedJobForResult(context, id));
  if (!job)
    throw Error("invalid_params", "The job is not a tracker_analysis job.",
                {{"job_id", id}, {"reason", "not_tracker_job"}});
  return job;
}

}  // namespace

QJsonObject submitTrackerAnalysis(Context& context, Document& document,
                                  const QJsonObject& params) {
  const auto job = startTracker(context, document, params);
  job->schedule();
  return job->record();
}

TrackerJobView trackerJobView(Context& context, const QString& jobId) {
  const auto job = trackerJob(context, jobId);
  TrackerJobView view;
  view.documentId = job->common.documentId;
  view.levelId    = job->plan.levelId;
  view.status     = job->statusText();
  view.usable     = job->terminal() && job->statusText() != "failed";
  if (view.usable) view.sourceDigest = job->sourceDigest();
  view.rowDigests = job->digests;
  view.proposals  = job->proposals;
  return view;
}

#ifdef BUILD_UI_PORT_TESTS
QJsonObject startTrackerAnalysisUnscheduled(Context& context,
                                            Document& document,
                                            const QJsonObject& params) {
  const auto job    = startTracker(context, document, params);
  job->inlineFrames = true;
  return job->record();
}

bool stepTrackerAnalysis(Context& context, const QString& jobId) {
  return trackerJob(context, jobId)->step();
}

qint64 trackerAnalysisLongestSliceMs(Context& context, const QString& jobId) {
  return trackerJob(context, jobId)->longestSliceMs;
}
#endif

}  // namespace GroundzeroAutomation
