#include "automation.h"
#include "automation_runtime.h"

#include <QJsonObject>

#include <iostream>
#include <stdexcept>
#include <thread>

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
  std::thread([&off, &context] { off = ensureOffscreenGlCheck(context); })
      .join();
  require(off.status == "unavailable" &&
              off.reason == "not_application_thread",
          "The offscreen GL check ran off the application thread");
  require(graphicsReport(context)
                  .value("offscreen_gl")
                  .toObject()
                  .value("status") == "not_run",
          "A refused off-thread check was cached");
  const InWorkerGraphicsCheck check = ensureOffscreenGlCheck(context);
  require(check.qualified() && check.reason.isEmpty(),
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

}  // namespace

void runAutomationTrackerTests(Context& context) {
  offscreenGlIsCheckedOnTheApplicationThread(context);
  std::cout << "automation-tracker-test: offscreen GL check PASS\n";
}

}  // namespace GroundzeroAutomation
