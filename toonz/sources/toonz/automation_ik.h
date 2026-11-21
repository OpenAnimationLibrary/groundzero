#pragma once

#include "tgeometry.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <vector>

class TStageObject;
class ToonzScene;

namespace GroundzeroAutomation {
class Context;
struct Document;

// rig.skeleton.inspect, rig.pin.set and rig.pin.clear (contract w6-rigs R3,
// RA-6 to RA-8; automation_pins.cpp) and rig.ik.apply (RA-9;
// automation_ik.cpp).
QJsonArray rigPinOperations();
QJsonArray rigIkOperations();

// Execute a pin or skeleton tool; any other method goes on to executeRigIk.
QJsonValue executeRigPins(Context& context, const QString& method,
                          const QJsonObject& params);
// Execute rig.ik.apply; any other method goes on to executeRigBake.
QJsonValue executeRigIk(Context& context, const QString& method,
                        const QJsonObject& params);

// Admit an object's pins and IK status: ranges only on columns, sorted and
// disjoint within 0..1000000, at most 256; IK status only on a column
// skeleton root without offset layers.
void validateAutomationPins(const TStageObject& object);

// IK-COVER (RA-8): every IK root's skeleton has exactly one pinned bone at
// each frame from 0 to 1000000, so evaluation never switches it to XY.
void validateAutomationIkCover(ToonzScene& scene);

// The column bones of the skeleton an object belongs to (columns sharing its
// top column ancestor, as Skeleton::build gathers them), root first; empty
// for an object that is not a column.
std::vector<TStageObject*> automationSkeletonBones(ToonzScene& scene,
                                                   const TStageObject& object);

// Whether the object's pinned ranges do nothing because its skeleton root is
// not in IK status.
bool automationPinsInert(ToonzScene& scene, const TStageObject& object);

// The object's pinned ranges as {start_frame, end_frame} records.
QJsonArray automationPinnedRanges(const TStageObject& object);

// A captured pin placement as the native <pinnedStatus> writer and reader
// give it back, so a reopened scene places the foot the same.
TAffine automationCanonicalPlacement(const QString& scratch,
                                     const TAffine& placement);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationIkTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
