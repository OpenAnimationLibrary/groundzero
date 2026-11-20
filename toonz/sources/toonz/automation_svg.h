#pragma once

#include "automation.h"

#include <QString>
#include <QStringList>

namespace GroundzeroAutomation {

// What the bounded pre-scan found in one SVG file.
struct SvgScan final {
  int elements = 0;
  // What the native reader drops, by name: gradients, text, images, masks,
  // clip_paths, patterns, style_sheets, hidden_elements, percentages,
  // group_hierarchy, references, filters, paint_servers, foreign_objects.
  QStringList losses;
};

// Read an SVG file with an XML reader, without the native SVG reader: at
// most 8 MiB, 100,000 elements and 64 levels of nesting, an svg root, and
// ids, units and rgb() colours within the native reader's buffers.
//
// Throws:
//   Error: invalid_asset (details.reason) for a file the native reader must
//     not see, resource_limit past a bound, io_error when it cannot be read.
SvgScan scanSvg(const QString& path);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationSvgTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
