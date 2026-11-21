#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <string>

class TStageObject;

namespace GroundzeroAutomation {
class Context;
struct Document;

// control.publish, control.update and control.unpublish (contract w6-rigs
// R2, RA-1 and RA-2).
QJsonArray rigControlOperations();

// Execute a control tool; any other method goes on to executeObject.
QJsonValue executeRigControls(Context& context, const QString& method,
                              const QJsonObject& params);

// Admit an object's published channels (RA-1): at most 32 on it and 1024 in
// the scene (`total` counts them across objects), unique valid names, the
// seven exposed base channels or the weight of one of its offset layers;
// focus_z and aperture refused by name, as are non-default base curves on
// them (D-AC-3).
void validateAutomationControls(const TStageObject& object, int& total);

// The rig.inspect records of an object's controls, in port order.
QJsonArray automationControlRecords(Document& document,
                                    const TStageObject& object);

// Give every port of the object a control handle; existing ones are kept.
void registerAutomationControls(Document& document, const TStageObject& object);

// {source_control_id, control_id} for ports a copy took from its source in
// the same order.
QJsonArray automationControlMap(Document& document, const TStageObject& source,
                                const TStageObject& copy);

// The control records of the object's weight ports on the named layer.
QJsonArray automationWeightControls(Document& document,
                                    const TStageObject& object,
                                    const std::wstring& layer);

// Remove the object's weight ports on the named layer and forget their
// handles; returns their records as they were.
QJsonArray automationUnpublishWeightControls(Document& document,
                                             TStageObject& object,
                                             const std::wstring& layer);

// Resolve a control_id to its object (invalid_handle when unknown, deleted
// or stale).
TStageObject* automationControlObject(Document& document, const QString& id);

}  // namespace GroundzeroAutomation
