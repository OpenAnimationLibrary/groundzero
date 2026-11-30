#pragma once

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QStringList>

#include <functional>
#include <memory>

class ToonzScene;

namespace GroundzeroAutomation {

// The limits of one scene package.
constexpr int PackageMaxFiles        = 8192;
constexpr qint64 PackageMaxBytes     = 256 * 1024 * 1024;
constexpr int PackageMaxDependencies = 4096;

// Where the drawing level at cast index `index` of native type `type` is
// written, relative to the package directory. A raster level's path names a
// frame sequence ("..png").
//
// Throws:
//   Error: unsupported_level for a type a package cannot hold.
QString packageLevelPath(int index, int type);

// A package directory named by a request: in the workspace (or, for a read,
// an input root) when `root` is absent, else relative to the named output
// root.
struct PackageTarget final {
  QString root;      // workspace, or the output root's name
  QString rootPath;  // the output root's canonical directory
  QString relative;  // the package directory, relative to its root
  QString absolute;  // the resolved path, in the workspace or an input root
  QString parent;    // in an output root: the parent, relative to the root
  QString name;      // the package directory's own name
};

// The package directory in params[field]; `write` for a directory to create.
//
// Throws:
//   Error: path_denied or invalid_path from Context::resolvePath;
//   root_unavailable for an output root not granted; invalid_path (reason
//   grammar or reserved) for a root-relative path outside the grammar.
PackageTarget packageTarget(Context& context, const QJsonObject& params,
                            const QString& field, bool write);

// What the file system says about a destination at this moment.
struct DestinationFacts final {
  QString rootCode;
  QString rootDetail;
  // The platform area the root's refusal names (details.unavailable_area).
  QString rootArea;
  QString pathCode;
  QString pathDetail;
  bool parentFound = false;
  bool writable    = false;
  int exists       = -1;  // 1, 0, or -1 when it cannot be told
  qint64 freeBytes = -1;
  int sameVolume   = -1;  // 1, 0, or -1 when it cannot be told
  // expected, unknown or failed_last_attempt: whether the parent's volume
  // renames without replacing.
  QString rename = "unknown";
};

// The destination `target` in an output root, reached through the pinned
// walk: the root's and the path's refusals, and the parent's facts.
DestinationFacts observeOutputDestination(const Context& context,
                                          const PackageTarget& target);

// The checks of a preflight in their reporting order, each {name, state
// (pass, fail or unknown), code, detail}; one not set reports unknown.
class PreflightChecks final {
public:
  explicit PreflightChecks(QStringList names);
  void pass(const QString& name) { set(name, "pass", {}, {}); }
  // `area` is the platform area a refusal names, kept for the answer.
  void fail(const QString& name, const QString& code, const QString& detail,
            const QString& area = QString()) {
    set(name, "fail", code, detail);
    if (!area.isEmpty()) m_checks[name].insert("unavailable_area", area);
  }
  void unknown(const QString& name, const QString& detail) {
    set(name, "unknown", {}, detail);
  }
  QJsonArray report() const;
  // The name of the first failed check, or null.
  QJsonValue firstFailure() const;
  // The failed check of this name, or empty.
  QJsonObject failed(const QString& name) const;

private:
  void set(const QString& name, const QString& state, const QString& code,
           const QString& detail);

  QStringList m_names;
  QMap<QString, QJsonObject> m_checks;
};

// What a package never contains, as the fixed rows {class, reason}.
QJsonArray packageNotContained();

// Where an imported document's source scene lies in its packages.
inline QString packageSourceScenePath() {
  return QStringLiteral("provenance/source-scene.tnz");
}

// What a package carries beside the scene and its assets.
struct PackageExtras final {
  // Import provenance written into the manifest as "provenance"; empty for a
  // document that was not imported.
  QJsonObject provenance;
  // A private copy of the imported source scene, attached byte for byte at
  // packageSourceScenePath() after its revision is checked against
  // provenance.source.scene_file_revision; empty for none.
  QString sourceScene;
  // Called with the drawings written or verified so far, between drawings;
  // it may throw to stop the write.
  std::function<void(int)> progress;
  // The document's intake records, written into the manifest as "intake";
  // empty for a document that imported no level through intake.
  QJsonObject intake;
  // The project a draft is bound to, written into the manifest as "project":
  // its id and the digest of its folder, never a path; empty for none.
  QJsonObject project;
  // The manifest entries of the document's curve data (automation_curve_data.h
  // automationCurveManifest), written as "curves"; empty for none.
  QJsonArray curveData;
  // automationSoundOrigins of the document, written into the manifest's
  // sounds rows; empty when unknown.
  QJsonObject soundOrigins;
  // The manifest entries of the document's resources
  // (automationResourceManifest), written as "resources"; empty for none.
  QJsonArray resources;
  // Whether the resources stay in the worker's store instead of being copied
  // into the package (a render snapshot, reopened by the same worker).
  bool resourcesInStore = false;
};

// A package written and verified in private storage.
struct VerifiedPackage final {
  QJsonObject manifest;
  QByteArray manifestBytes;
  // Hex SHA-256 of manifestBytes.
  QString manifestSha256;
  qint64 bytes = 0;
  int drawings = 0;
};

// A verified package of an editable document, written into the existing empty
// private `directory` for a helper process: it holds every file the scene
// reads, resources included, and registers nothing. The helper reopens it with
// reopenAutomationSnapshot. Returns the manifest's SHA-256.
//
// Throws:
//   Error: the document's profile refusal, or the failing step's error with
//   details.stage, details.file and details.published false.
QString writeAutomationSnapshot(Context& context, Document& document,
                                const QString& directory);

// Reopens a package that writeAutomationSnapshot wrote, from a context that
// is not the writing worker's, and checks it against its manifest.
//
// Throws:
//   Error: invalid_package, or the failing check's error.
std::unique_ptr<ToonzScene> reopenAutomationSnapshot(Context& context,
                                                     const QString& directory);

// Validates `scene` against the editable profile, writes it with the native
// writers into the existing empty private `directory`, and reopens it there
// with the package verifier. scene.save_copy, render snapshots and the import
// job all write through it.
//
// Throws:
//   Error: the profile refusal, or the failing step's error with
//   details.stage, details.file and details.published false.
VerifiedPackage writeVerifiedPackage(Context& context, ToonzScene& scene,
                                     const QString& revision,
                                     const QString& directory,
                                     const PackageExtras& extras = {});

// scene.save_preflight: every check scene.save_copy runs for one editable
// document and one destination, its dependencies mapped into the package and
// an upper bound of the package's size; nothing is written.
QJsonObject savePreflightOperation();
QJsonObject savePreflight(Context& context, const QJsonObject& params);

// A private copy of an editable document's scene: the document is written
// and verified as a package in the existing empty private `directory` and
// reopened from there, registering nothing. The caller removes `directory`
// once the copy is no longer used (library.insert, AM-W7L-12).
std::unique_ptr<ToonzScene> automationSceneCopy(Context& context,
                                                Document& document,
                                                const QString& directory);

// The sheet of one sub-xsheet definition as the root sheet of its own scene
// (subxsheet.export_package): the document is written and verified as a
// private package, the native sub-xsheet save runs on a reopened copy of it,
// and the scene it writes is loaded with the package's verified drawings.
struct DefinitionScene final {
  std::unique_ptr<ToonzScene> scene;
  int drawings = 0;
};

// Throws:
//   Error: the document's profile refusal; package_write_failed or the
//   failing step's error; invalid_package when the written sheet's cast
//   differs. Nothing is published and the private files are removed.
DefinitionScene automationDefinitionScene(Context& context, Document& document,
                                          const QString& name);

// Publishes `scene` as a new verified package at `target`, as
// scene.save_copy does, registers it and returns the package record
// (package_directory, scene_path, manifest_path, verified_drawings,
// package_id, registered, location, staging, manifest_sha256, files, bytes,
// save_mode). `curveData` lists the curve data its file keys name
// (automationCurveManifest entries), carried as assets/curves/<sha256>.csv.
QJsonObject publishAutomationScene(Context& context, ToonzScene& scene,
                                   const QString& revision,
                                   const PackageTarget& target,
                                   const QJsonArray& curveData = {});

// A registered package admitted as scene.open admits one (params: path and
// optional root), copied in, reopened and verified, but adopted by no
// document. The caller removes `copy` (removeApprovedTree) when done.
struct OpenedPackage final {
  std::unique_ptr<ToonzScene> scene;
  QString copy;
};
OpenedPackage openAutomationPackage(Context& context,
                                    const QJsonObject& params);

}  // namespace GroundzeroAutomation
