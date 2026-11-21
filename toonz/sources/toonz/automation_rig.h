#pragma once

#include "tgeometry.h"
#include "toonz/tstageobjectid.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <string>
#include <utility>
#include <vector>

class TStageObject;
class TXshLevel;
class ToonzScene;

namespace GroundzeroAutomation {
class Context;
struct Document;

// How the rig checks name stage objects and levels in results and refusals:
// a detached document's handles, or the live service's.
class AutomationNames {
public:
  virtual ~AutomationNames()                   = default;
  virtual QString object(TStageObject* object) = 0;
  virtual QString level(TXshLevel* level)      = 0;
};

// The handles of one detached document.
class DocumentNames final : public AutomationNames {
public:
  explicit DocumentNames(Document& document) : m_document(document) {}
  QString object(TStageObject* object) override;
  QString level(TXshLevel* level) override;

private:
  Document& m_document;
};

// Return strict descriptors for rig inspection, handles, pivots and layers.
QJsonArray rigOperations();
// Execute a revision-bound rig operation after dispatcher validation.
//
// Args:
//   context: Worker document registry and mutation-outcome tracking.
//   method: Registered rig, object handle/pivot or offset_layer operation.
//   params: Strict-schema arguments including the current document revision.
// Returns:
//   Bounded native placement, handle and layer records.
// Throws:
//   Error: Unsupported targets, locks, name conflicts, budgets or precision.
QJsonValue executeRig(Context& context, const QString& method,
                      const QJsonObject& params);

// Require the bounded rig profile before native placement is evaluated: at
// most 4096 objects, 64 parent edges without cycles, letter or column hook
// handles, the offset-layer and published-control profiles, and no IK, pins
// or Plastic deformation. Hooks are checked by validateAutomationHooks.
// `ikCover` false skips IK-COVER only, for rig.pin.clear, which restores it.
void validateAutomationRig(ToonzScene& scene, bool ikCover = true);

// A stage tree edit of the current sheet, as a write is about to make it:
// `removed` objects go and their children move to their parents (native
// removal); each `reparented` object takes the paired parent; each `copied`
// column gains a copy, with its pins and IK status, under the paired parent.
struct AutomationStageEdit final {
  using Pair = std::pair<TStageObjectId, TStageObjectId>;
  std::vector<TStageObjectId> removed;
  std::vector<Pair> reparented;
  std::vector<Pair> copied;
};

// Refuse an edit before it is written when it would break IK-COVER (RA-8;
// automation_pins.cpp) for an IK root that holds it now: a frame from 0 to
// 1000000 left without exactly one pinned bone (unsupported_target, reason
// ik_cover) or an IK root placed under a column (reason ik_root).
void automationRequireIkCoverAfter(ToonzScene& scene,
                                   const AutomationStageEdit& edit);

// Publish opaque handles for the offset layers of a newly admitted document.
void initializeAutomationRig(Document& document);

// Refuse a prospective parent that would exceed 64 parent edges.
void validateAutomationStageParent(ToonzScene& scene, TStageObject& object,
                                   TStageObject& parent);

// Resolve the parent handle object.parent keeps or sets for a new parent.
//
// Args:
//   scene: Owner of both objects.
//   names: Names the levels a refusal lists.
//   object: The reparented child.
//   parent: Its prospective parent.
//   requested: Optional parent_handle record; undefined keeps the current
//   string.
// Returns:
//   A native handle string valid on the prospective parent.
// Throws:
//   Error: A hook on a non-column parent or a hook missing from its levels.
std::string automationParentHandle(ToonzScene& scene, AutomationNames& names,
                                   TStageObject& object, TStageObject& parent,
                                   const QJsonValue& requested);

// object.handles.set before the change: its checks and decision.
struct AutomationHandlesPlan final {
  std::string own;
  std::string parent;
  bool ownChanged    = false;
  bool parentChanged = false;
  TPointD center;
  TPointD offset;
  std::vector<int> frames;
  std::vector<TAffine> before;
};

// Check object.handles.set on an object and decide what changes; changes
// nothing. Throws as the detached tool does.
AutomationHandlesPlan automationPlanHandles(ToonzScene& scene,
                                            AutomationNames& names,
                                            TStageObject& object,
                                            const QJsonObject& params);

// object.handles.set's result fields after the planned change, without
// object_id.
QJsonObject automationHandlesResult(ToonzScene& scene, TStageObject& object,
                                    const AutomationHandlesPlan& plan);

// object.pivot.set before the change: the requested center after the native
// file round trip, the current pivot and the policy.
struct AutomationPivotPlan final {
  TPointD center;
  TPointD currentCenter;
  TPointD currentOffset;
  double error       = 0;
  bool preserveWorld = false;
  int frame          = 0;
  bool changed       = false;
  std::vector<int> frames;
  std::vector<TAffine> before;
};

// Check object.pivot.set on an object and decide what changes; changes
// nothing. `scratch` is a private directory for the round trip files.
AutomationPivotPlan automationPlanPivot(ToonzScene& scene, TStageObject& object,
                                        const QJsonObject& params,
                                        const QString& scratch);

// Move the pivot as planned and store the native round trip of the result.
void automationApplyPivot(ToonzScene& scene, TStageObject& object,
                          const AutomationPivotPlan& plan,
                          const QString& scratch);

// object.pivot.set's result fields after the change, without object_id.
QJsonObject automationPivotResult(ToonzScene& scene, TStageObject& object,
                                  const AutomationPivotPlan& plan);

// Input schema of a peg_hole or hook handle record.
QJsonObject automationHandleInputSchema();

// Input schema of unique report_frames (1..64 integer rows).
QJsonObject automationReportFramesSchema();

// Describe a native handle string as a peg hole or hook record.
QJsonObject automationHandleRecord(const std::string& handle);

// Read unique report_frames; empty when the field is absent.
std::vector<int> automationReportFrames(const QJsonObject& params);

// Evaluate fresh stage placements of one object at integer frames.
std::vector<TAffine> automationPlacements(ToonzScene& scene,
                                          TStageObject& object,
                                          const std::vector<int>& frames);

// Add world_changes and world_placement_preserved for reported frames.
void insertAutomationWorldChanges(QJsonObject& result,
                                  const std::vector<int>& frames,
                                  const std::vector<TAffine>& before,
                                  const std::vector<TAffine>& after);

// A live offset layer resolved from its opaque handle.
struct AutomationLayer final {
  TStageObject* object;
  int index;
};

// Resolve a layer_id of this document; stale handles are invalid_handle.
AutomationLayer automationLayer(Document& document, const QString& layerId);

// The handle of a layer of the document; invalid_handle when it has none.
QString automationLayerId(Document& document, const TStageObject& object,
                          int index);

// The full record offset_layer.create, .update and .duplicate return.
QJsonObject automationLayerRecord(Document& document, TStageObject& object,
                                  int index);

// One of the seven channels the rig exposes: its tool name, native
// TStageObject::Channel and unit.
struct AutomationRigChannel final {
  const char* name;
  int native;
  const char* unit;
};

// The seven exposed channels: x, y, z, rotation, scale_x, scale_y, scale.
const std::vector<AutomationRigChannel>& automationRigChannels();

// Refuse an object that cannot take another offset layer: the table, a path
// follower, an IK root, a locked object, 16 layers on it or 1024 in the
// scene.
void requireAutomationLayerRoom(ToonzScene& scene, const TStageObject& object);

// Summaries of an object's layers in native order with their handles.
QJsonArray automationLayerSummaries(Document& document,
                                    const TStageObject& object);

// Publish handles for every offset layer of an object; existing ones are kept.
void registerAutomationLayers(Document& document, const TStageObject& object);

struct AutomationExposures;

// Resolve a document at its expected revision and require the rig profile.
Document& automationRigDocument(Context& context, const QJsonObject& params,
                                bool ikCover = true);

// Require 1-256 Unicode characters without control characters.
void requireAutomationName(const QString& name);

// Whether the object, its column or the camera column is locked.
bool automationObjectLocked(ToonzScene& scene, const TStageObject& object);

// Refuse with locked while automationObjectLocked holds.
void requireAutomationUnlocked(ToonzScene& scene, const TStageObject& object);

// Whether the object follows a motion path.
bool automationFollowsPath(const TStageObject& object);

// The hook number of an H1-H99 handle string, or 0 for any other string.
int automationHookNumber(const std::string& handle);

// Position in inches of a letter or hook handle on its owner at a row.
TPointD automationHandlePosition(ToonzScene& scene, const TStageObject& owner,
                                 const std::string& handle, int row);

// The rig.inspect record of one object.
QJsonObject automationObjectRecord(Document& document,
                                   const AutomationExposures& exposures,
                                   TStageObject& object);

// Children of an object in native stage-id order.
std::vector<TStageObject*> automationChildren(const TStageObject& object);

// Drop cached placements so the next evaluation reads current state.
void automationRefreshPlacements(ToonzScene& scene);

// Schema of an opaque handle string (1-128 characters).
QJsonObject automationIdSchema();

// Strict object schema with the given properties and required names.
QJsonObject automationStrictSchema(const QJsonObject& properties,
                                   const QJsonArray& required);

// Append a rig tool taking document_id, expected_revision and, for writes,
// operation_id before its own fields.
void addAutomationRigTool(QJsonArray& catalog, const QString& name,
                          const QString& description, QJsonObject fields,
                          QJsonArray required, bool writes);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationRigTests(Context& context);
#endif
}  // namespace GroundzeroAutomation
