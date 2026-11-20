#pragma once

#include "automation.h"

#include <QJsonArray>

namespace GroundzeroAutomation {
namespace DrawingCommon {

/// The tools of slice VF that belong to the `vector` toolset (w5-vector):
/// vector.regions and vector.gap_tolerance.set. vector.fill stays in `core`
/// with the drawing tools (vectorFillCatalog).
QJsonArray vectorFillToolsetOperations();

}  // namespace DrawingCommon

#ifdef BUILD_UI_PORT_TESTS
void runAutomationVectorFillTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
