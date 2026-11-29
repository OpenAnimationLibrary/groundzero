#pragma once

#include "automation.h"
#include "automation_files.h"

#include <QHash>
#include <QList>
#include <QString>

namespace GroundzeroAutomation {

/// The largest manifest.json a snapshot folder may hold (the native reader's
/// bound, toonz/purerefboard.cpp).
constexpr qint64 MaxSnapshotManifestBytes = 16 * 1024 * 1024;
/// The most members one snapshot lists.
constexpr int MaxSnapshotMembers = 4096;

/// One member a snapshot manifest lists.
struct SnapshotMember final {
  /// The export file name relative to the generation folder: `overview.png` or
  /// `images/<name>.png`.
  QString file;
  QString label;
};

/// What a snapshot folder's manifest.json says, after the strict checks.
struct SnapshotManifest final {
  /// The folder beside the manifest that holds the members, `import-<letters>`.
  QString generation;
  bool includeImages = false;
  /// In manifest order; the board overview is first.
  QList<SnapshotMember> members;
  /// SHA-256 of the manifest's bytes, lower-case hex.
  QString sha256;
};

/// A snapshot folder as it is now: its manifest and the entries of its
/// generation folder.
struct SnapshotListing final {
  SnapshotManifest manifest;
  /// The resolved generation folder the members are read from.
  QString generationDirectory;
  /// The directory entries of the generation folder and of its `images`
  /// folder, keyed by the export file name a manifest member uses.
  QHash<QString, EntryInfo> entries;
};

/// Whether `file` is a member path the editor's own reader accepts: the board
/// overview or a PNG directly under `images/`, with no separator, dot-only
/// name, control character or name beyond 255 characters.
bool safeSnapshotMemberPath(const QString& file);

/// Read and check `manifest.json` of an exported PureRef snapshot folder, the
/// native rules of toonz/purerefboard.cpp made strict: version 1, a generation
/// named import-<letters or digits>, an items array of 1 to 4096 objects whose
/// `file` is a safe member path (the board overview first, no repeats) and
/// whose `label` is a string of at most 255 characters without controls.
///
/// Args:
///   directory: The snapshot folder, already resolved inside an authorised
///     root.
/// Throws:
///   Error: not_found (no manifest), resource_limit (over 16 MiB or 4096
///     members), unsupported_format (another version), invalid_asset (every
///     other defect, with details.reason).
SnapshotManifest readSnapshotManifest(const QString& directory);

/// Read the manifest twice (a difference is read again once), then list the
/// generation folder and its `images` folder.
///
/// Throws:
///   Error: as readSnapshotManifest; not_found when the generation folder is
///     absent; revision_conflict (details.reason manifest_moving) when two
///     readings still differ.
SnapshotListing listSnapshot(Context& context, const QString& directory);

}  // namespace GroundzeroAutomation
