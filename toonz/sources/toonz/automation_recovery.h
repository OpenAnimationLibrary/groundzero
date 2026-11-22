#pragma once

#include "automation.h"

#include <QJsonArray>
#include <QJsonValue>

namespace GroundzeroAutomation {

/// The tools of the maintenance toolset that read the editor's recovery folder:
/// `recovery.list` (contract w7-recovery-export section 2).
QJsonArray recoveryOperations();

/// Run one recovery tool.
///
/// Throws:
///   Error: unknown_method for another name; see the tool's declaration for the rest.
QJsonValue executeRecovery(Context& context, const QString& method,
                           const QJsonObject& params);

#ifdef BUILD_UI_PORT_TESTS
/// Domain test: recovery folders written by the editor's own manifest writer
/// are listed as complete, partial and unreadable, and nothing in them changes.
void runAutomationRecoveryTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
