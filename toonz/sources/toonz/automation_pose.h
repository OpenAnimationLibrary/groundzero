#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <memory>

class PoseLibrary;
class ToonzScene;
class TStageObjectId;

namespace GroundzeroAutomation {
class Context;

// pose.base.set, .capture, .inspect, .update, .delete and .apply (contract
// w6-rigs R7, RA-11 to RA-13): the scene's pose library, as the editor's
// Poses pane edits it, in the poses toolset.
QJsonArray poseOperations();
QJsonValue executePose(Context& context, const QString& method,
                       const QJsonObject& params);

// Refuses the table as the object of a pose entry (unsupported_target), as
// pose.base.set and pose.update refuse it by handle: poses name the top
// sheet's pegbars, columns and cameras. library.pose_set.load applies it to
// each entry of the set it reads.
void requireAutomationPoseTarget(const TStageObjectId& id);

// Admit the scene's <poses> (RA-13): a base before any pose, unique valid
// pose names, entries naming existing top-sheet objects and native stage
// channel names with finite values within +-1000000, at most 65,536 entries.
void validateAutomationPoses(ToonzScene& scene);

// While alive, the scene's pose library lacks the entries on the empty
// columns after the last used one, which the native saver drops with their
// stage objects: the saved library keeps what TXsheet::removeColumn would.
// The library is restored on destruction. A base that would lose every
// entry is refused, since a library with poses needs a base.
class AutomationSavedPoses final {
public:
  explicit AutomationSavedPoses(ToonzScene& scene);
  ~AutomationSavedPoses();
  AutomationSavedPoses(const AutomationSavedPoses&)            = delete;
  AutomationSavedPoses& operator=(const AutomationSavedPoses&) = delete;

private:
  PoseLibrary* m_library = nullptr;
  std::unique_ptr<PoseLibrary> m_kept;
};

#ifdef BUILD_UI_PORT_TESTS
void runAutomationPoseTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
