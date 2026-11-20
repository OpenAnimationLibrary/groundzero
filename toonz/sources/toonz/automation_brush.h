#pragma once

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace GroundzeroAutomation {

/// The brushes toolset (drawing-tools contract, slices B1 to B4): sampled
/// brush strokes, their preview, erasing and range strokes, run through the
/// editor's own brush engines.
QJsonArray brushOperations();
QJsonValue executeBrush(Context& context, const QString& method,
                        const QJsonObject& params);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationBrushTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
