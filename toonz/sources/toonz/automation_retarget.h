#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

namespace GroundzeroAutomation {
class Context;

// retarget.propose and retarget.apply (contract w6-rigs R7, RA-14): the
// editor's Rig Mapping command (toonz/rigmappingcommand.cpp) without its
// dialog, in the poses toolset. Parts are matched by RigMapping::match.
QJsonArray retargetOperations();
QJsonValue executeRetarget(Context& context, const QString& method,
                           const QJsonObject& params);

}  // namespace GroundzeroAutomation
