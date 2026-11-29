#include "automation_drawing_analysis.h"

#include "automation_jobs.h"
#include "automation_vector_opacity.h"

#include "tpalette.h"
#include "traster.h"
#include "tpixel.h"
#include "tregion.h"
#include "tstroke.h"
#include "ttoonzimage.h"
#include "tvectorimage.h"
#include "toonz/levelproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QMutexLocker>
#include <QThread>

#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

Error refused(const std::function<void()>& action) {
  try {
    action();
  } catch (const Error& error) {
    return error;
  }
  throw std::runtime_error("An analysis request was accepted");
}

QString createLevel(Context& context, Document& document, const char* format,
                    const char* name = "Analysis") {
  return executeScene(
             context, "level.create",
             {{"document_id", document.id}, {"name", name}, {"format", format}})
      .toObject()
      .value("level_id")
      .toString();
}

TVectorImageP square(double x, double y, int style, int strokes) {
  TVectorImageP image = new TVectorImage();
  for (int index = 0; index < strokes; ++index) {
    const double left = x + index * 25;
    std::vector<TThickPoint> points{
        {left, y, 1},           {left + 20, y, 1},      {left + 40, y, 1},
        {left + 40, y + 20, 1}, {left + 40, y + 40, 1}, {left + 20, y + 40, 1},
        {left, y + 40, 1},      {left, y + 20, 1},      {left, y, 1}};
    auto* stroke = new TStroke(points);
    stroke->setSelfLoop(true);
    stroke->setStyle(style + index % 2);
    image->addStroke(stroke);
  }
  return image;
}

QJsonObject params(Document& document, const QString& level,
                   const QString& check) {
  return {{"document_id", document.id},
          {"expected_revision", document.revisionText()},
          {"operation_id", "analysis"},
          {"level_id", level},
          {"check", check}};
}

QJsonObject drawingId(int number) {
  return {{"number", number}, {"suffix", ""}};
}

QString jobOf(const QJsonObject& record) {
  return record.value("job_id").toString();
}

QJsonObject statusOf(Context& context, const QString& job) {
  return executeJobs(context, "job.status", {{"job_id", job}}).toObject();
}

int drain(Context& context, const QString& job) {
  int steps = 0;
  while (stepDrawingAnalysis(context, job)) ++steps;
  return steps;
}

QJsonObject resultOf(Context& context, const QString& job, int offset = 0,
                     int limit = 256) {
  return executeJobs(context, "job.result",
                     {{"job_id", job}, {"offset", offset}, {"limit", limit}})
      .toObject();
}

struct Fixture final {
  Document* document;
  QString level;
  TXshSimpleLevel* simple;
};

Fixture vectorLevel(Context& context, int drawings, int strokes) {
  auto& document      = context.addDocument(std::make_unique<ToonzScene>());
  const QString level = createLevel(context, document, "vector");
  auto* simple        = document.level(level)->getSimpleLevel();
  for (int number = 1; number <= drawings; ++number) {
    const TVectorImageP image = square(0, 0, 1, strokes + number - 1);
    image->setPalette(simple->getPalette());
    simple->setFrame(TFrameId(number), TImageP(image.getPointer()));
  }
  return {&document, level, simple};
}

void slicesAndRows(Context& context) {
  const auto fixture         = vectorLevel(context, 3, 6);
  Document& document         = *fixture.document;
  const TVectorImageP source = fixture.simple->getFrame(TFrameId(1), false);
  const auto digest          = vectorLevelOpacityDigest(*fixture.simple);
  const auto record          = startDrawingAnalysisUnscheduled(
      context, document, params(document, fixture.level, "style_usage"),
      AnalysisBudget());
  const QString job   = jobOf(record);
  const auto analysis = record.value("analysis").toObject();
  require(record.value("kind") == "drawing_analysis" &&
              record.value("lane") == "analysis" &&
              record.value("status") == "preparing",
          "A new analysis job has the wrong identity or state");
  const auto estimate = analysis.value("estimate").toObject();
  require(estimate.value("drawings").toInt() == 3 &&
              estimate.value("strokes").toInt() == 6 + 7 + 8 &&
              estimate.value("control_points").toInt() == (6 + 7 + 8) * 9 &&
              estimate.value("pixels").toInt() == 0,
          "The estimate does not match the drawings");
  require(analysis.value("complete").isNull(),
          "A new job reports completeness");
  require(stepDrawingAnalysis(context, job), "The first slice ended the job");
  auto running = statusOf(context, job);
  require(running.value("progress").toObject().value("done").toInt() == 1,
          "One slice did not analyse exactly one drawing");
  require(running.value("status") == "running", "The job is not running");
  require(!executeJobs(context, "job.list", {}).toObject().isEmpty(),
          "job.list failed");
  const auto early = refused([&]() { resultOf(context, job); });
  require(early.code == "result_unavailable", "A running job returned rows");
  const int more = drain(context, job);
  require(more == 2, "The job did not take one slice per drawing");
  const auto done = statusOf(context, job);
  require(
      done.value("status") == "completed" && done.value("terminal").toBool(),
      "The job did not complete");
  require(done.value("analysis").toObject().value("complete") == true &&
              done.value("analysis")
                  .toObject()
                  .value("reasons")
                  .toArray()
                  .isEmpty(),
          "A complete job reports reasons");
  const auto cost = done.value("analysis").toObject().value("cost").toObject();
  require(cost.value("drawings_done").toInt() == 3 &&
              cost.value("strokes_scanned").toInt() == 21 &&
              cost.value("regions_built").toInt() > 0,
          "The cost does not match the work");
  const auto page = resultOf(context, job, 0, 5);
  require(page.value("rows").toArray().size() == 5 &&
              page.value("next_offset").toInt() == 5,
          "The first row page is wrong");
  const auto last =
      resultOf(context, job, page.value("total_rows").toInt() - 1, 5);
  require(last.value("next_offset").isNull() &&
              last.value("rows").toArray().size() == 1,
          "The last row page has a cursor");
  const auto rows = resultOf(context, job).value("rows").toArray();
  int strokes     = 0;
  for (const auto& entry : rows) {
    const auto row = entry.toObject();
    if (row.value("row_kind") == "style_total")
      strokes += row.value("strokes").toInt();
  }
  require(strokes == 21, "The style totals miss strokes");
  require(source->getRegionCount() == 0,
          "The job built regions on the document");
  require(vectorLevelOpacityDigest(*fixture.simple) == digest,
          "The job changed the artwork");
  context.removeDocument(document.id);
}

void admissionAndRetention(Context& context) {
  const auto fixture = vectorLevel(context, 2, 3);
  Document& document = *fixture.document;
  const auto first   = startDrawingAnalysisUnscheduled(
      context, document, params(document, fixture.level, "roles"),
      AnalysisBudget());
  const auto busy = refused([&]() {
    startDrawingAnalysisUnscheduled(context, document,
                                    params(document, fixture.level, "roles"),
                                    AnalysisBudget());
  });
  require(busy.code == "analysis_busy" &&
              busy.details.value("active_job_id") == jobOf(first),
          "A second job was admitted while one runs");
  drain(context, jobOf(first));
  while (jobRegistry(context).retained(JobLane::Analysis) < JobsPerLane) {
    const auto next = startDrawingAnalysisUnscheduled(
        context, document, params(document, fixture.level, "roles"),
        AnalysisBudget());
    drain(context, jobOf(next));
  }
  const auto full = refused([&]() {
    startDrawingAnalysisUnscheduled(context, document,
                                    params(document, fixture.level, "roles"),
                                    AnalysisBudget());
  });
  require(full.code == "resource_limit" &&
              full.details.value("limit") == "retained_analysis_jobs",
          "The retained job limit was not enforced");
  context.removeDocument(document.id);
}

void refusalsAtSubmit(Context& context) {
  const auto fixture = vectorLevel(context, 3, 2);
  Document& document = *fixture.document;
  auto start         = [&](QJsonObject request, AnalysisBudget budget = {}) {
    startDrawingAnalysisUnscheduled(context, document, request, budget);
  };
  const int listed =
      executeJobs(context, "job.list", {}).toObject().value("total").toInt();
  auto base    = params(document, fixture.level, "regions");
  auto limited = base;
  limited.insert("max_drawings", 2);
  const auto over = refused([&]() { start(limited); });
  require(over.code == "resource_limit" &&
              over.details.value("estimate").toObject().value("drawings") == 3,
          "An over-budget estimate was admitted");
  AnalysisBudget tight;
  tight.strokes = 5;
  require(refused([&]() { start(base, tight); }).code == "resource_limit",
          "Strokes over budget were admitted");
  auto styles = base;
  styles.insert("style_ids", QJsonArray{1});
  require(refused([&]() { start(styles); }).code == "invalid_params",
          "style_ids was accepted for regions");
  auto missing = base;
  missing.insert("drawing_ids", QJsonArray{drawingId(9)});
  require(refused([&]() { start(missing); }).code == "not_found",
          "A missing drawing was accepted");
  auto duplicate = base;
  duplicate.insert("drawing_ids", QJsonArray{drawingId(1), drawingId(1)});
  require(refused([&]() { start(duplicate); }).code == "invalid_params",
          "Duplicate drawings were accepted");
  auto unknown = base;
  unknown.insert("check", "unused_styles");
  require(refused([&]() { start(unknown); }).code == "invalid_params",
          "An unknown check was accepted");
  const QString raster =
      createLevel(context, document, "toonzRaster", "Raster");
  require(refused([&]() { start(params(document, raster, "roles")); }).code ==
              "unsupported_type",
          "Roles were admitted on a raster level");
  require(
      executeJobs(context, "job.list", {}).toObject().value("total").toInt() ==
          listed,
      "A refused request created a job");
  context.removeDocument(document.id);
}

void revisionBinding(Context& context) {
  const auto fixture = vectorLevel(context, 3, 3);
  Document& document = *fixture.document;
  const auto job     = jobOf(startDrawingAnalysisUnscheduled(
      context, document, params(document, fixture.level, "regions"),
      AnalysisBudget()));
  require(stepDrawingAnalysis(context, job), "The first slice ended the job");
  ++document.revision;
  require(!stepDrawingAnalysis(context, job), "The job outlived a write");
  const auto ended   = statusOf(context, job);
  const auto failure = ended.value("failure").toObject();
  require(ended.value("status") == "failed" &&
              failure.value("code") == "revision_changed" &&
              failure.value("phase") == "analyze",
          "A write did not fail the job");
  require(ended.value("outputs").toObject().value("result_rows").toInt() == 0,
          "A failed job kept rows");
  require(
      refused([&]() { resultOf(context, job); }).code == "result_unavailable",
      "A failed job returned rows");
  context.removeDocument(document.id);
}

void cancelAndDeadline(Context& context) {
  const auto fixture = vectorLevel(context, 4, 3);
  Document& document = *fixture.document;
  const auto job     = jobOf(startDrawingAnalysisUnscheduled(
      context, document, params(document, fixture.level, "regions"),
      AnalysisBudget()));
  stepDrawingAnalysis(context, job);
  stepDrawingAnalysis(context, job);
  const auto asked =
      executeJobs(context, "job.cancel", {{"job_id", job}}).toObject();
  require(asked.value("status") == "cancellation_requested",
          "A cancelled running job is not canceling");
  require(!stepDrawingAnalysis(context, job), "A cancelled job kept running");
  const auto ended    = statusOf(context, job);
  const auto analysis = ended.value("analysis").toObject();
  require(ended.value("status") == "canceled" &&
              analysis.value("complete") == false &&
              analysis.value("reasons") == QJsonArray{"canceled"} &&
              ended.value("cancellation").toObject().value("effective") == true,
          "Cancellation was not recorded");
  require(resultOf(context, job).value("rows").toArray().size() == 2,
          "A cancelled job lost its rows");
  AnalysisBudget late;
  late.deadlineMs = -1;
  const auto slow = jobOf(startDrawingAnalysisUnscheduled(
      context, document, params(document, fixture.level, "regions"), late));
  require(!stepDrawingAnalysis(context, slow), "The deadline was ignored");
  const auto expired = statusOf(context, slow);
  require(expired.value("status") == "deadline_exceeded" &&
              expired.value("analysis").toObject().value("reasons") ==
                  QJsonArray{"deadline"},
          "The deadline was not recorded");
  context.removeDocument(document.id);
}

Fixture gridLevel(Context& context, int strokes, bool computed = false) {
  auto& document      = context.addDocument(std::make_unique<ToonzScene>());
  const QString level = createLevel(context, document, "vector");
  auto* simple        = document.level(level)->getSimpleLevel();
  TVectorImageP image = new TVectorImage();
  for (int index = 0; index < strokes; ++index) {
    const double x = (index % 40) * 30, y = (index / 40) * 30;
    std::vector<TThickPoint> points{
        {x, y, 1},           {x + 20, y, 1},      {x + 40, y, 1},
        {x + 40, y + 20, 1}, {x + 40, y + 40, 1}, {x + 20, y + 40, 1},
        {x, y + 40, 1},      {x, y + 20, 1},      {x, y, 1}};
    auto* stroke = new TStroke(points);
    stroke->setSelfLoop(true);
    stroke->setStyle(1 + index % 2);
    image->addStroke(stroke);
  }
  image->setPalette(simple->getPalette());
  if (computed) {
    image->findRegions();
    image->getRegion(0)->setStyle(3);
  }
  simple->setFrame(TFrameId(1), TImageP(image.getPointer()));
  return {&document, level, simple};
}

// Runs the event loop in short turns until `done`, returning the longest time
// one turn kept the application thread away from it.
qint64 pump(const std::function<bool()>& done, int timeoutMs = 60000) {
  QElapsedTimer total, turn;
  total.start();
  qint64 longest = 0;
  while (!done() && total.elapsed() < timeoutMs) {
    turn.start();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    longest = std::max<qint64>(longest, turn.elapsed());
    QThread::msleep(1);
  }
  return longest;
}

void rebuildLeavesTheApplicationThread(Context& context) {
  const auto fixture    = gridLevel(context, 1200, true);
  Document& document    = *fixture.document;
  JobRegistry& registry = jobRegistry(context);
  const QString job     = jobOf(startDrawingAnalysisScheduled(
      context, document, params(document, fixture.level, "regions"),
      AnalysisBudget()));
  pump([&]() { return statusOf(context, job).value("status") == "running"; });
  registry.publish();
  const auto polled = registry.answerPoll(job, false).toObject();
  require(polled.value("status") == "running" &&
              polled.value("progress").toObject().value("done").toInt() == 0,
          "A poll during the rebuild did not show the running job");
  const qint64 gap =
      pump([&]() { return statusOf(context, job).value("terminal").toBool(); });
  const auto ended = statusOf(context, job);
  require(ended.value("status") == "completed",
          "The threaded rebuild did not complete");
  require(gap < 100, "The application thread was held by the rebuild");
  const TVectorImageP source    = fixture.simple->getFrame(TFrameId(1), false);
  const TVectorImageP reference = source->clone();
  int painted                   = 0;
  for (UINT index = 0; index < reference->getRegionCount(); ++index)
    painted += reference->getRegion(index)->getStyle() != 0;
  const auto row = resultOf(context, job).value("rows").toArray()[0].toObject();
  require(row.value("regions").toInt() == int(reference->getRegionCount()) &&
              row.value("painted").toInt() == painted && painted > 0,
          "The rebuild differs from the document's own regions");
  require(drawingAnalysisLongestSliceMs(context, job) < 50,
          "A slice exceeded its bound");
  require(ended.value("analysis")
                  .toObject()
                  .value("cost")
                  .toObject()
                  .value("regions_built")
                  .toInt() > 0,
          "The rebuild built no regions");
  context.removeDocument(document.id);
}

// The rebuild works on a copy taken on the application thread when it starts.
// An editor operation that holds the drawing's lock while the job's first
// slices run, and then removes strokes before it lets go, does not reach the
// rebuild. A copy taken by the pool thread would wait for the lock and copy
// the drawing the operation left.
void rebuildCopiesTheDrawingAtTheHandOff(Context& context) {
  const auto fixture            = gridLevel(context, 1200, true);
  Document& document            = *fixture.document;
  const TVectorImageP live      = fixture.simple->getFrame(TFrameId(1), false);
  const TVectorImageP reference = live->clone();
  const QString job             = jobOf(startDrawingAnalysisScheduled(
      context, document, params(document, fixture.level, "regions"),
      AnalysisBudget()));
  {
    QMutexLocker editing(live->getMutex());
    pump([]() { return false; }, 1000);
    for (int index = 1199; index >= 600; --index)
      delete live->removeStroke(index, false);
  }
  pump([&]() { return statusOf(context, job).value("terminal").toBool(); });
  require(statusOf(context, job).value("status") == "completed",
          "The rebuild did not complete");
  const auto row = resultOf(context, job).value("rows").toArray()[0].toObject();
  require(row.value("regions").toInt() == int(reference->getRegionCount()),
          "The rebuild saw an edit made after it started");
  context.removeDocument(document.id);
}

void cancelDuringRebuild(Context& context) {
  const auto fixture    = gridLevel(context, 1200, true);
  Document& document    = *fixture.document;
  JobRegistry& registry = jobRegistry(context);
  const QString job     = jobOf(startDrawingAnalysisScheduled(
      context, document, params(document, fixture.level, "regions"),
      AnalysisBudget()));
  pump([&]() { return statusOf(context, job).value("status") == "running"; });
  registry.publish();
  const auto asked = registry.answerPoll(job, true).toObject();
  require(
      asked.value("status") == "cancellation_requested" &&
          asked.value("cancellation").toObject().value("requested").toBool(),
      "A cancellation poll did not show the request at once");
  QElapsedTimer timer;
  timer.start();
  pump([&]() { return statusOf(context, job).value("terminal").toBool(); });
  require(timer.elapsed() < 200, "The cancellation waited for the rebuild");
  const auto ended = statusOf(context, job);
  require(ended.value("status") == "canceled" &&
              ended.value("cancellation").toObject().value("requested_ms") ==
                  asked.value("cancellation").toObject().value("requested_ms"),
          "The cancellation was not recorded as asked");
  QThread::msleep(50);
  pump([]() { return false; }, 1500);
  context.removeDocument(document.id);
}

void strokeBudgetAndUnreadable(Context& context) {
  const auto fixture = vectorLevel(context, 2, 3);
  Document& document = *fixture.document;
  AnalysisBudget budget;
  budget.strokes             = 8;
  const QString job          = jobOf(startDrawingAnalysisUnscheduled(
      context, document, params(document, fixture.level, "roles"), budget));
  const TVectorImageP second = fixture.simple->getFrame(TFrameId(2), false);
  TVectorImageP grown        = square(0, 0, 1, 20);
  grown->setPalette(fixture.simple->getPalette());
  fixture.simple->setFrame(TFrameId(2), TImageP(grown.getPointer()));
  drain(context, job);
  const auto ended = statusOf(context, job);
  require(ended.value("status") == "completed" &&
              ended.value("analysis").toObject().value("reasons") ==
                  QJsonArray{"stroke_budget"} &&
              ended.value("analysis").toObject().value("complete") == false,
          "The stroke budget did not end the job");
  TVectorImageP huge = square(0, 0, 1, 4097);
  huge->setPalette(fixture.simple->getPalette());
  fixture.simple->setFrame(TFrameId(1), TImageP(huge.getPointer()));
  const QString other = jobOf(startDrawingAnalysisUnscheduled(
      context, document,
      [&]() {
        auto request = params(document, fixture.level, "roles");
        request.insert("drawing_ids", QJsonArray{drawingId(1)});
        return request;
      }(),
      AnalysisBudget()));
  drain(context, other);
  const auto unreadable = statusOf(context, other);
  require(unreadable.value("analysis").toObject().value("reasons") ==
              QJsonArray{"unreadable"},
          "An oversized drawing was not reported unreadable");
  context.removeDocument(document.id);
}

void estimateInSlices(Context& context) {
  auto& document      = context.addDocument(std::make_unique<ToonzScene>());
  const QString level = createLevel(context, document, "vector", "Many");
  auto* simple        = document.level(level)->getSimpleLevel();
  for (int number = 1; number <= 4096; ++number) {
    TVectorImageP image = square(0, 0, 1, 2);
    image->setPalette(simple->getPalette());
    simple->setFrame(TFrameId(number), TImageP(image.getPointer()));
  }
  QElapsedTimer timer;
  timer.start();
  const auto record = startDrawingAnalysisUnscheduled(
      context, document, params(document, level, "roles"), AnalysisBudget());
  require(timer.elapsed() < 500, "Submit waited for the whole estimate");
  const auto estimate =
      record.value("analysis").toObject().value("estimate").toObject();
  require(estimate.value("drawings").toInt() == 4096 &&
              estimate.value("strokes").toInt() == 64,
          "Submit estimated more than its stated drawings");
  const QString job = jobOf(record);
  while (statusOf(context, job)
             .value("analysis")
             .toObject()
             .value("estimate")
             .toObject()
             .value("strokes")
             .toInt() < 4096 * 2)
    require(stepDrawingAnalysis(context, job), "The estimate ended the job");
  require(
      statusOf(context, job).value("progress").toObject().value("done") == 0,
      "A drawing was analysed while the estimate ran");
  executeJobs(context, "job.cancel", {{"job_id", job}});
  drain(context, job);
  context.removeDocument(document.id);
}

void estimateOverBudgetEndsTheJob(Context& context) {
  const auto fixture = vectorLevel(context, 100, 1);
  Document& document = *fixture.document;
  AnalysisBudget budget;
  budget.strokes    = 3000;
  const QString job = jobOf(startDrawingAnalysisUnscheduled(
      context, document, params(document, fixture.level, "roles"), budget));
  drain(context, job);
  const auto ended   = statusOf(context, job);
  const auto failure = ended.value("failure").toObject();
  require(ended.value("status") == "failed" &&
              failure.value("code") == "resource_limit" &&
              failure.value("phase") == "prepare",
          "An estimate over budget did not end the job with its refusal");
  require(ended.value("progress").toObject().value("done") == 0,
          "A refused job analysed drawings");
  context.removeDocument(document.id);
}

void newJobAfterACancelledRebuild(Context& context) {
  const auto big  = gridLevel(context, 1200, true);
  Document& first = *big.document;
  const QString a = jobOf(startDrawingAnalysisScheduled(
      context, first, params(first, big.level, "regions"), AnalysisBudget()));
  pump([&]() { return statusOf(context, a).value("status") == "running"; });
  executeJobs(context, "job.cancel", {{"job_id", a}});
  require(statusOf(context, a).value("status") == "canceled",
          "The cancelled job is not canceled");
  const auto smallLevel = vectorLevel(context, 1, 12);
  Document& second      = *smallLevel.document;
  const QString b       = jobOf(startDrawingAnalysisScheduled(
      context, second, params(second, smallLevel.level, "regions"),
      AnalysisBudget()));
  pump([&]() { return statusOf(context, b).value("terminal").toBool(); });
  const auto ended = statusOf(context, b);
  require(ended.value("status") == "completed",
          "The next job did not complete");
  TVectorImageP expected    = smallLevel.simple->getFrame(TFrameId(1), false);
  const TVectorImageP clone = expected->clone();
  clone->findRegions();
  const auto rows = resultOf(context, b).value("rows").toArray();
  require(rows.size() == 1 && rows[0].toObject().value("regions").toInt() ==
                                  int(clone->getRegionCount()),
          "The next job received another job's regions");
  const auto old = statusOf(context, a);
  require(old.value("status") == "canceled" &&
              old.value("outputs").toObject().value("result_rows") == 0,
          "A cancelled job received a result");
  context.removeDocument(first.id);
  context.removeDocument(second.id);
}

void rowLimit(Context& context) {
  const auto fixture = vectorLevel(context, 3, 4);
  Document& document = *fixture.document;
  AnalysisBudget smallBudget;
  smallBudget.rowsForTotals = 2;
  smallBudget.rows          = 2 + 4;
  const auto job            = jobOf(startDrawingAnalysisUnscheduled(
      context, document, params(document, fixture.level, "style_usage"),
      smallBudget));
  drain(context, job);
  const auto ended    = statusOf(context, job);
  const auto analysis = ended.value("analysis").toObject();
  require(ended.value("status") == "completed" &&
              analysis.value("complete") == false &&
              analysis.value("reasons") == QJsonArray{"row_limit"},
          "The row limit did not end the job");
  require(resultOf(context, job).value("rows").toArray().size() > 0,
          "The row limit dropped every row");
  context.removeDocument(document.id);
}

void rasterBatchesAndPixelBudget(Context& context) {
  auto& document      = context.addDocument(std::make_unique<ToonzScene>());
  const QString level = createLevel(context, document, "toonzRaster");
  auto* simple        = document.level(level)->getSimpleLevel();
  simple->getProperties()->setImageRes(TDimension(10, 10));
  TRasterCM32P raster(40, 25);
  raster->lock();
  for (int y = 0; y < 25; ++y)
    for (int x = 0; x < 40; ++x)
      raster->pixels(y)[x] = TPixelCM32(1 + x % 2, 2 + y % 3, 255);
  raster->unlock();
  TToonzImageP image(raster, TRect(0, 0, 39, 24));
  image->setPalette(simple->getPalette());
  simple->setFrame(TFrameId(1), image);
  AnalysisBudget batches;
  batches.pixelsPerSlice = 400;
  const auto job         = jobOf(startDrawingAnalysisUnscheduled(
      context, document, params(document, level, "style_usage"), batches));
  require(drain(context, job) == 3, "Raster rows were not scanned in batches");
  const auto rows = resultOf(context, job).value("rows").toArray();
  qint64 ink = 0, paint = 0;
  for (const auto& entry : rows) {
    const auto row = entry.toObject();
    if (row.value("row_kind") != "style_total") continue;
    ink += row.value("ink_pixels").toInt();
    paint += row.value("paint_pixels").toInt();
  }
  require(ink == 1000 && paint == 1000, "Raster style totals miss pixels");
  AnalysisBudget tight;
  tight.pixels       = 500;
  const auto limited = jobOf(startDrawingAnalysisUnscheduled(
      context, document, params(document, level, "style_usage"), tight));
  drain(context, limited);
  const auto ended = statusOf(context, limited);
  require(ended.value("analysis").toObject().value("reasons") ==
                  QJsonArray{"pixel_budget"} &&
              ended.value("status") == "completed",
          "The pixel budget was not enforced");
  context.removeDocument(document.id);
}

}  // namespace

void runAutomationDrawingAnalysisTests(Context& context) {
  const std::pair<const char*, std::function<void()>> cases[]{
      {"slices and rows", [&context]() { slicesAndRows(context); }},
      {"refusals at submit", [&context]() { refusalsAtSubmit(context); }},
      {"revision binding", [&context]() { revisionBinding(context); }},
      {"cancel and deadline", [&context]() { cancelAndDeadline(context); }},
      {"row limit", [&context]() { rowLimit(context); }},
      {"rebuild leaves the application thread",
       [&context]() { rebuildLeavesTheApplicationThread(context); }},
      {"rebuild copies the drawing at the hand-off",
       [&context]() { rebuildCopiesTheDrawingAtTheHandOff(context); }},
      {"cancel during a rebuild",
       [&context]() { cancelDuringRebuild(context); }},
      {"estimate in slices", [&context]() { estimateInSlices(context); }},
      {"estimate over budget",
       [&context]() { estimateOverBudgetEndsTheJob(context); }},
      {"new job after a cancelled rebuild",
       [&context]() { newJobAfterACancelledRebuild(context); }},
      {"stroke budget and unreadable",
       [&context]() { strokeBudgetAndUnreadable(context); }},
      {"raster batches and pixel budget",
       [&context]() { rasterBatchesAndPixelBudget(context); }},
      {"admission and retention",
       [&context]() { admissionAndRetention(context); }}};
  for (const auto& test : cases) {
    test.second();
    std::cout << "automation-drawing-analysis-test: " << test.first
              << " PASS\n";
  }
}

}  // namespace GroundzeroAutomation
