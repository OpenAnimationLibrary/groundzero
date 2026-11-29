#pragma once

namespace GroundzeroAutomation {
class Context;
// The native PNG level writer and reader keep every premultiplied pixel.
void runAutomationPngAlphaTests(Context& context);
}  // namespace GroundzeroAutomation
