#pragma once

#include "automation.h"
#include "automation_delivery.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <optional>

class QFile;

namespace GroundzeroAutomation {

class Job;

// Structured exports (contract w7-recovery-export section 4): export.preflight
// classifies what a Lottie export keeps and loses without writing anything;
// export.submit runs the exporter in a contained helper process on a private
// snapshot of the document as a structured_export job on the render lane and
// verifies its output; delivery.publish publishes the verified files.

// Wall-clock and memory bounds of the helper (600 s, 2 GiB).
constexpr int LottieExportDeadlineMs     = 600000;
constexpr qint64 LottieExportMemoryBytes = 2048LL * 1024 * 1024;

QJsonArray exportOperations();
QJsonValue executeExport(Context& context, const QString& method,
                         const QJsonObject& params);

// The files of a completed structured_export job of this process, in the form
// delivery.publish copies; empty when `job` is not a structured export.
//
// Throws:
//   Error: artifacts_unavailable when the job has not completed.
std::optional<RenderedOutput> structuredOutput(const Job& job);

// The helper side of a structured export (`--parse-helper lottie_export`):
// reopens <workspace>/snapshot, runs the exporter with the request in
// <workspace>/request.json, writes <workspace>/output/animation.json and
// output/images/, and answers with one JSON line.
//
// Args:
//   context: The helper's context; its workspace is the job's work directory.
//   output: The reserved protocol output that receives the reply.
// Returns:
//   Process exit code; 0 when a reply was written.
int runLottieExportHelper(Context& context, QFile& output);

}  // namespace GroundzeroAutomation
