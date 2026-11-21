#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

namespace GroundzeroAutomation {
class Context;

// offset_layer.bake and offset_layer.train (contract w6-rigs R2, RA-3 and
// RA-4).
QJsonArray rigBakeOperations();

// Execute a bake or train; any other method goes on to executeRigControls.
QJsonValue executeRigBake(Context& context, const QString& method,
                          const QJsonObject& params);

}  // namespace GroundzeroAutomation
