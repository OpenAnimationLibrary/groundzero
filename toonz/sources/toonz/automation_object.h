#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "tgeometry.h"

class TDoubleParam;
class TStageObject;
class ToonzScene;

namespace GroundzeroAutomation {
class AutomationNames;
class Context;
struct Document;

// Return strict descriptors for stage-object duplicate, rename, delete,
// dependency preflight and schematic grouping.
QJsonArray objectOperations();

// Execute a revision-bound object lifecycle operation after dispatcher
// validation.
//
// Args:
//   context: Worker document registry and mutation-outcome tracking.
//   method: Registered object lifecycle or grouping operation.
//   params: Strict-schema arguments including the current document revision.
// Returns:
//   Bounded object, dependency, mapping and group records.
// Throws:
//   Error: Unsupported targets, locks, dependents, budgets or stale handles.
QJsonValue executeObject(Context& context, const QString& method,
                         const QJsonObject& params);

// Refuse removing a stage object whose removal would strand something its
// children policy does not cover.
//
// Args:
//   scene: Owner of the object.
//   names: Names the objects a refusal lists.
//   object: The pegbar, column object or camera about to be removed; its
//   children move to its parent and keep their parent handles.
// Throws:
//   Error: has_dependents for pose entries that name the object, a pegbar
//   child that would land under a column, or a child on a hook its new
//   parent does not have; the lock refusal for a locked child.
void automationRequireRemovable(ToonzScene& scene, AutomationNames& names,
                                TStageObject& object);
// The same check with a detached document's names.
void automationRequireRemovable(Document& document, TStageObject& object);

// The rows rig.dependents lists for a stage object, which object.delete and
// column.delete name in their has_dependents refusals: children, the hook
// parent handles and motion paths they use, pose entries and expression keys.
QJsonArray automationObjectDependents(ToonzScene& scene, AutomationNames& names,
                                      TStageObject& object);

// object.delete's checks on a pegbar: kind, lock, children_policy and the
// dependents scan. Changes nothing.
void automationRequireDeletable(ToonzScene& scene, AutomationNames& names,
                                TStageObject& object,
                                const QJsonObject& params);

// object.rename's checks: a pegbar or column, a valid name, unlocked.
void automationRequireRenamable(ToonzScene& scene, TStageObject& object,
                                const QString& name);

// object.create's native step: the first free pegbar id, named `name`.
TStageObject* automationCreatePegbar(ToonzScene& scene, const QString& name);

// object.group's members in input order: each resolved, unique, not the table.
std::vector<TStageObject*> automationGroupedObjects(
    const QJsonArray& ids,
    const std::function<TStageObject*(const QString&)>& resolve);

// object.group's refusal of part of an existing schematic group.
void automationRequireWholeGroups(ToonzScene& scene, AutomationNames& names,
                                  const std::vector<TStageObject*>& objects);

// The record object.group and object.groups return for one group.
QJsonObject automationGroupRecord(ToonzScene& scene, AutomationNames& names,
                                  int group);

// Input schema of object.parent's optional world_policy.
QJsonObject automationWorldPolicySchema();

// The world compensation of a preserve_world reparent, planned before any
// change (automation_world.cpp).
struct AutomationParentCompensation;

// object.parent before the change: its checks, the parent handle, the
// reported frames and, for preserve_world, the compensation.
struct AutomationParentPlan final {
  ToonzScene* scene    = nullptr;
  TStageObject* object = nullptr;
  TStageObject* parent = nullptr;
  std::string handle;
  bool world   = false;
  bool changed = false;
  std::vector<int> frames;
  std::vector<TAffine> before;
  std::shared_ptr<const AutomationParentCompensation> compensation;
};

// Check object.parent and plan it; changes nothing.
//
// Args:
//   scene: Owner of both objects.
//   names: Names the levels a refusal lists.
//   object: The reparented child.
//   parent: Its new parent.
//   params: object.parent arguments: parent_handle, placement_policy,
//   world_policy and report_frames.
// Throws:
//   Error: a locked object, an invalid parent, a cycle, depth, a parent
//   handle the parent lacks, world_policy without preserve_world, or a world
//   placement that cannot be kept exactly (with a bake proposal) or baked.
AutomationParentPlan automationPlanParent(ToonzScene& scene,
                                          AutomationNames& names,
                                          TStageObject& object,
                                          TStageObject& parent,
                                          const QJsonObject& params);

// The object's own curves the compensation rewrites; empty without one.
std::vector<TDoubleParam*> automationParentCurves(
    const AutomationParentPlan& plan);

// The detached attach step: parent and parent handle.
void automationAttachParent(const AutomationParentPlan& plan);

// Rewrite the object's own curves as planned, after the attach.
void automationCompensateParent(const AutomationParentPlan& plan);

// world_preservation after the change (empty for preserve_local).
// Throws native_error when a compensated world placement moved.
QJsonObject automationVerifyParent(const AutomationParentPlan& plan);
}  // namespace GroundzeroAutomation
