#pragma once

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>

namespace GroundzeroAutomation {

// Library publication, rename and delete (contract w7-library-cast LC-7, on
// library-palettes slice 6): library.preview, .publish, .rename, .delete in
// the shared-library toolset. Every write follows the shared-write commit
// protocol (lock, re-hash, recovery folder) and records its R-DUR intent.
QJsonArray libraryWriteOperations();
QJsonValue executeLibraryWrite(Context& context, const QString& method,
                               const QJsonObject& params);

// Removes the recovery folders that the given operations' Library writes kept
// in the writable Library root: the journal compacted those operations, so
// they are settled and no receipt names the folder any more. A folder is
// named by the time and the first 8 hex digits of its operation's SHA-256.
// Each Library write runs it after its own commit, under the root lock.
void retireSettledRecovery(const Context& context,
                           const QStringList& operationIds);

// The document writes of Library slice 7 (LC-8): library.insert and
// library.pose_set.load, in the shared-library toolset.
QJsonArray libraryInsertOperations();
QJsonValue executeLibraryInsert(Context& context, const QString& method,
                                const QJsonObject& params);

// The level folder of one revision of a template: the item name in ASCII
// letters, digits, space, dash and underscore (anything else becomes _), then
// _r<revision>, so the scene file names it without any escaping.
QString libraryLevelFolder(const QString& name, qint64 revision);

// A verified package's scene names its files "$scenefolder/assets/...; the
// template names them "$scenefolder/<level folder>/....
//
// Throws:
//   Error: unsupported_level (reason unpackaged_reference) when the scene
//   names any other $scenefolder file.
QByteArray libraryTemplateScene(QByteArray scene, const QString& folder);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationLibraryWriteTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
