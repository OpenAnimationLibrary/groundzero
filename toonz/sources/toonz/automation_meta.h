#pragma once

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

namespace GroundzeroAutomation {

/// The assistants toolset (w5-styles-raster item 20): the assistant and
/// replicator objects a META drawing holds, as data of the drawing.
///
/// Only the per-object functions of the native types are used (prototypes,
/// properties, points, getPoints and getGuidelines); the scene scans that
/// need a TTool (scanReplicators, scanAssistants) are never called here.
QJsonArray assistantsOperations();

/// Run one tool of the assistants toolset.
///
/// Args:
///   context: Worker documents and mutation tracking.
///   method: A tool of assistantsOperations().
///   params: Arguments already checked against the tool's input schema.
/// Returns:
///   The tool's result.
/// Throws:
///   Error: the refusals each tool declares.
QJsonValue executeAssistants(Context& context, const QString& method,
                             const QJsonObject& params);

/// The most copies a drawing's replication chain may emit (D-SR-25); the
/// editor skips a replicator past it without saying so.
constexpr int MetaMultiplierLimit = 256;

#ifdef BUILD_UI_PORT_TESTS
void runAutomationMetaTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
