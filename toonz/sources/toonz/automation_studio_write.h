#pragma once

#include "automation_shared.h"

#include "tpalette.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>

namespace GroundzeroAutomation {

// Shared-write primitives of the studio palette writes (library-palettes
// slices 3 and 4): write grants, the root's lock, native serialization and
// consumer discovery.

// The palette role a request names under `key`.
//
// Throws:
//   Error: invalid_params for any other role.
QString paletteRoleOf(const QJsonObject& params, const QString& key = "root");

// The canonical root of a role this worker may write.
//
// Throws:
//   Error: root_unavailable, path_denied (details.reason write_not_granted)
//   without --shared-write, read_only when the file system refuses writes.
QString writableSharedRoot(const Context& context, const QString& role);

// An existing folder under a root, by root-relative path ("" is the root).
//
// Throws:
//   Error: invalid_path, path_denied, not_found.
QString sharedFolderPath(const QString& root, const QString& folder);

// The case-folded names of every entry of a folder.
QSet<QString> sharedFolderNames(const QString& directory);

// The cross-worker lock `<root>/.groundzero.lock`, created exclusively and
// removed on destruction (D-LP-4). A lock of this host whose process no longer
// runs is reclaimed (D-LP-11).
class SharedRootLock final {
public:
  // Throws:
  //   Error: locked with details.kind shared_lock and the holder.
  SharedRootLock(const Context& context, const QString& root,
                 const QString& role);
  ~SharedRootLock();
  SharedRootLock(const SharedRootLock&)            = delete;
  SharedRootLock& operator=(const SharedRootLock&) = delete;

private:
  bool create(const QByteArray& holder);
  QString m_path;
  bool m_held = false;
};

// Write a palette with the native studio palette writer.
//
// Throws:
//   Error: io_error with the native message.
void writeStudioPaletteFile(const QString& path, TPalette& palette);

// Refuse palettes the worker does not write to studio roots (D-LP-6):
// animated, cleanup or with a style that is not native solid.
//
// Throws:
//   Error: unsupported_palette with details.reason.
void requirePublishablePalette(TPalette& palette);

// Make every style a source style of paletteId (D-LP-3) and return the links
// it replaced as {style_id, global_name} rows.
QJsonArray rebindStudioPalette(TPalette& palette, const QString& paletteId);

// The known consumers of a studio palette id or Library item id.
struct ConsumerSummary final {
  QJsonArray openDocuments;
  QJsonArray files;
  QStringList reasons;
  int directories = 0, filesRead = 0;
  qint64 bytes = 0;
  QString digest;

  // The completeness object: always partial.
  QJsonObject completeness() const;
};

// Scan open documents, the shared roots, the workspace and the input roots.
//
// Throws:
//   Error: root_unavailable when no shared root is configured,
//   invalid_params for a malformed target.
ConsumerSummary scanConsumers(Context& context, const QJsonObject& target);

// The in-place studio palette lifecycle (slice 4): studio_palette.preview,
// .update, .reference_colors.apply, .move, .delete and .folder.delete.
QJsonArray studioLifecycleOperations();
QJsonValue executeStudioLifecycle(Context& context, const QString& method,
                                  const QJsonObject& params);

}  // namespace GroundzeroAutomation
