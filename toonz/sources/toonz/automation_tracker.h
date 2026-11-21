#pragma once

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <map>
#include <memory>
#include <vector>

#include "tfilepath.h"
#include "tgeometry.h"

namespace GroundzeroAutomation {

// Hook tracking (contracts rigging R5, w6-inbetween TA-1 to TA-10):
// tracker.regions.set, tracker.analyze and tracker.apply, in the rigging
// toolset. Status, cancel, result and listing are the job.* tools.
QJsonArray trackerOperations();
QJsonValue executeTracker(Context& context, const QString& method,
                          const QJsonObject& params);

// One proposal of a finished tracker job: the hook's position at a row.
struct TrackerProposal final {
  int row = 0;
  TFrameId frame;
  int hookNumber = 0;
  // tracked, warning or lost; a lost proposal has no position (TA-6).
  QString state;
  // Native hook units.
  TPointD position;
};

// What tracker.apply reads of a tracker job this worker runs.
struct TrackerJobView final {
  QString documentId;
  QString levelId;
  bool usable = false;  // terminal and not failed
  QString status;
  QString sourceDigest;
  // Content digest of each processed row's drawing, by row.
  std::map<int, QString> rowDigests;
  std::vector<TrackerProposal> proposals;
};

// The tracker job `jobId` as tracker.apply needs it. Refuses as job.result
// does an id this worker does not hold (unknown_job, job_discarded,
// result_unavailable with reason previous_worker), and invalid_params for a
// job of another kind.
TrackerJobView trackerJobView(Context& context, const QString& jobId);

// Start tracker.analyze's job after every refusal (TA-4, TA-5, TA-7, TA-8).
QJsonObject submitTrackerAnalysis(Context& context, Document& document,
                                  const QJsonObject& params);

#ifdef BUILD_UI_PORT_TESTS
// Test hooks: start without scheduling, step by hand, longest slice.
QJsonObject startTrackerAnalysisUnscheduled(Context& context,
                                            Document& document,
                                            const QJsonObject& params);
bool stepTrackerAnalysis(Context& context, const QString& jobId);
qint64 trackerAnalysisLongestSliceMs(Context& context, const QString& jobId);
#endif

}  // namespace GroundzeroAutomation
