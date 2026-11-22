#pragma once

#include "automation.h"

#include <QJsonArray>
#include <QJsonValue>

namespace GroundzeroAutomation {

/// The tool of the maintenance toolset that previews the editor's media-cache
/// cleanup: `media_cache.preview` (contract w7-recovery-export section 3).
QJsonArray mediaCacheOperations();

/// Run one media cache tool.
///
/// Throws:
///   Error: unknown_method for another name; see the tool's declaration for the rest.
QJsonValue executeMediaCache(Context& context, const QString& method,
                             const QJsonObject& params);

#ifdef BUILD_UI_PORT_TESTS
/// Domain test: the preview's `would_remove` equals what MediaCache::trim
/// removes from a scratch copy of the same cache, and the lease and gate
/// states match the native lock files.
void runAutomationMediaCacheTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
