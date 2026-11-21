#pragma once

// The camera tools' services (camera.create, update, duplicate, select and
// remove), split into a plan that checks everything and changes nothing, an
// apply that makes the native change, and a description of the result. The
// detached tools run them on a document's top sheet; the live tools of the W4
// live sheet contract (slice S6) run the same services on the editor's root
// sheet, so the two give the same scene by construction.

#include "automation.h"

#include "tgeometry.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <string>
#include <vector>

class TStageObject;
class TStageObjectTree;
class ToonzScene;

namespace GroundzeroAutomation {

/// The stage the camera tools edit and how their handles resolve: a detached
/// document's top sheet, or the live editor's root sheet.
class CameraStage {
public:
  virtual ~CameraStage()           = default;
  virtual ToonzScene& scene()      = 0;
  virtual TStageObjectTree& tree() = 0;
  /// The object a handle names; throws the owner's unknown-handle error.
  virtual TStageObject* object(const QString& id) = 0;
  /// The handle of an object; null for no object.
  virtual QJsonValue handle(TStageObject* object) = 0;
  /// The owner's removal check (automationRequireRemovable).
  virtual void requireRemovable(TStageObject& camera) = 0;
  /// camera.duplicate's layer_map: the source's offset layers and the copy's.
  virtual QJsonArray layerMap(TStageObject* source, TStageObject* copy) = 0;
  /// The rig.dependents rows of an object (automationObjectDependents), in the
  /// owner's handles.
  virtual QJsonArray dependents(TStageObject& object) = 0;
};

struct CameraValues final {
  TDimension res;
  TDimensionD size;
};

struct CameraCreatePlan final {
  QString name;
  CameraValues values;
};

struct CameraUpdatePlan final {
  TStageObject* camera = nullptr;
  CameraValues values;
  TRect interest;
  std::string name;
  bool changed = false;
};

struct CameraDuplicatePlan final {
  TStageObject* source = nullptr;
  QString name;
  bool keepParent = false;
};

struct CameraSelectPlan final {
  TStageObject* camera = nullptr;
  bool output = false, preview = false;
  bool changed = false;
};

struct CameraRemovePlan final {
  TStageObject* camera = nullptr;
  QString cameraId;
  TStageObject* output  = nullptr;
  TStageObject* preview = nullptr;
  std::vector<TStageObject*> children;
  std::vector<int> frames;
  std::vector<std::vector<TAffine>> before;
  int materialized = 0;
};

/// A camera's record: handle, name, resolution, size, DPI, interest
/// rectangle, parent, roles, animated channels, path and offset layers.
QJsonObject cameraRecord(CameraStage& stage, TStageObject* camera);
/// The output and preview camera handles.
QJsonObject cameraRoles(CameraStage& stage);
/// Every camera of the stage in camera-number order.
std::vector<TStageObject*> stageCameras(TStageObjectTree& tree);

/// camera.create: name, the 64-camera bound and the explicit size.
CameraCreatePlan planCameraCreate(CameraStage& stage,
                                  const QJsonObject& params);
TStageObject* applyCameraCreate(CameraStage& stage,
                                const CameraCreatePlan& plan);

/// camera.update: the target (the output camera by default), values,
/// interest rectangle and name; the lock is checked only when it changes.
CameraUpdatePlan planCameraUpdate(CameraStage& stage,
                                  const QJsonObject& params);
void applyCameraUpdate(const CameraUpdatePlan& plan);

/// camera.duplicate: source, name, room for the copy and its layers.
CameraDuplicatePlan planCameraDuplicate(CameraStage& stage,
                                        const QJsonObject& params);
TStageObject* applyCameraDuplicate(CameraStage& stage,
                                   const CameraDuplicatePlan& plan);
QJsonObject describeCameraDuplicate(CameraStage& stage,
                                    const CameraDuplicatePlan& plan,
                                    TStageObject* copy);

/// camera.select: the camera and each role named once.
CameraSelectPlan planCameraSelect(CameraStage& stage,
                                  const QJsonObject& params);
void applyCameraSelect(CameraStage& stage, const CameraSelectPlan& plan);

/// camera.remove: lock, last camera, role replacements, children policy,
/// the owner's removal check, and the children's placements before.
CameraRemovePlan planCameraRemove(CameraStage& stage,
                                  const QJsonObject& params);
/// Removes the camera, packs the camera numbers, sets the replacement roles
/// and moves children of a parentless camera to the table. Returns how many
/// cameras were renumbered.
int applyCameraRemove(CameraStage& stage, const CameraRemovePlan& plan);
QJsonObject describeCameraRemove(CameraStage& stage,
                                 const CameraRemovePlan& plan, int renumbered);

}  // namespace GroundzeroAutomation
