#pragma once

#include "automation.h"

namespace GroundzeroAutomation {

QJsonArray textOperations();
QJsonValue executeText(Context& context, const QString& method,
                       const QJsonObject& params);

// The installed-font check vector.text.create and the FX font kind share:
// "family" or "style" when that part does not name an installed font exactly
// (QFontDatabase), empty when both do. No font file is ever loaded.
QString automationFontUnavailable(const QString& family, const QString& style);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationTextTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
