#pragma once

#include "tsound.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

namespace GroundzeroAutomation {
class Context;
struct Document;

// Return strict descriptors for lip-sync timing import and application.
QJsonArray lipsyncOperations();

// Execute a lip-sync operation after dispatcher validation.
//
// Args:
//   context: Worker documents, path permissions and mutation tracking.
//   method: Registered lipsync operation name.
//   params: Strict-schema arguments; apply also carries the document revision.
// Returns:
//   An immutable analysis, a page of its cues, or the applied cell range.
// Throws:
//   Error: Malformed timing files, unmapped shapes, missing drawings, timing
//   or link changes, locks and limits.
QJsonValue executeLipsync(Context& context, const QString& method,
                          const QJsonObject& params);

// The audio of a lipsync.analyze request: a sound source or the offline mix of
// a frame range, with the source_link an analysis of it carries.
struct LipsyncAudio final {
  TSoundTrackP track;
  // {document_id, pcm_sha256, frame_rate} and level_id for a source,
  // start_frame and end_frame for a mix.
  QJsonObject link;
};

// Resolve the `audio` property of lipsync.analyze against a document.
//
// Args:
//   document: The document at its checked revision.
//   audio: {kind: "source", level_id} or {kind: "mix", start_frame,
//     end_frame}.
// Throws:
//   Error: invalid_params for a malformed or unusable selection,
//   timing_conflict at a frame rate the scene file does not store exactly,
//   resource_limit beyond 600 seconds.
LipsyncAudio lipsyncAnalysisAudio(Document& document, const QJsonObject& audio);

// Parse a Rhubarb JSON result with the strict parser and register it as an
// immutable analysis of this worker, as lipsync.import registers a file.
//
// Returns:
//   {analysis_id, cue_count, digest, shapes_used, recognizer, ...}.
// Throws:
//   Error: invalid_asset for a result the parser refuses, resource_limit at
//   the worker's 64 analyses.
QJsonObject registerRhubarbAnalysis(const QByteArray& json,
                                    const QString& shapeSet,
                                    const QString& recognizer,
                                    const QJsonObject& link);

// The fixed argument list of one Rhubarb run (contract w7-audio §5 step 2),
// relative to the job directory; `threads` is lipsyncRhubarbThreads.
QStringList lipsyncRhubarbArguments(const QString& recognizer,
                                    const QString& shapeSet, bool dialog,
                                    int threads);
// min(4, cores / 2), at least 1.
int lipsyncRhubarbThreads(int cores);

// lipsync.analyze (automation_lipsync_job.cpp): admit the job and return its
// record.
QJsonValue automationAnalyzeLipsync(Context& context,
                                    const QJsonObject& params);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationLipsyncTests(Context& context);
#endif
}  // namespace GroundzeroAutomation
