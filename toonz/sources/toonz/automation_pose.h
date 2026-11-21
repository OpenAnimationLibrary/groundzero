#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

class ToonzScene;

namespace GroundzeroAutomation {
class Context;

// pose.base.set, .capture, .inspect, .update, .delete and .apply (contract
// w6-rigs R7, RA-11 to RA-13): the scene's pose library, as the editor's
// Poses pane edits it, in the poses toolset.
QJsonArray poseOperations();
QJsonValue executePose(Context& context, const QString& method,
                       const QJsonObject& params);

// Admit the scene's <poses> (RA-13): a base before any pose, unique valid
// pose names, entries naming existing top-sheet objects and native stage
// channel names with finite values within +-1000000, at most 65,536 entries.
void validateAutomationPoses(ToonzScene& scene);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationPoseTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
