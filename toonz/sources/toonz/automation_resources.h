#pragma once

// The content-addressed resource store (contract w8-resources): every file an
// effect reads enters through resource.import, is copied read-only into
// <workspace>/.groundzero-resources/, parsed in the helper process, hashed,
// carried by packages and checked again before every render. An entry lives
// while an open document or a render job holds it and is then retired
// (automation_resource_store.h).

#include "automation.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <functional>
#include <vector>

class TFx;
class ToonzScene;

namespace GroundzeroAutomation {

constexpr int MaxResourcesPerDocument       = 64;
constexpr qint64 MaxResourceStoreBytes      = 4LL * 1024 * 1024 * 1024;
constexpr qint64 MaxLutBytes                = 8LL * 1024 * 1024;
constexpr qint64 MaxImageBytes              = 64LL * 1024 * 1024;
constexpr qint64 MaxImagePixels             = 16LL * 1024 * 1024;
constexpr qint64 MaxExrFrameBytes           = 256LL * 1024 * 1024;
constexpr int MaxExrFrames                  = 240;
constexpr qint64 MaxSequenceBytes           = 2LL * 1024 * 1024 * 1024;
constexpr int MaxExrWindowSide              = 8192;
constexpr int MaxParticleCacheFrames        = 1000;
constexpr int MaxParticleCacheFiles         = 2048;
constexpr const char* ResourceStoreName     = ".groundzero-resources";
constexpr const char* ResourcePackageFolder = "resources";

// One file of a stored resource: its path inside the store entry ("" for a
// single-file entry), size and lower-case hex SHA-256.
struct ResourceFile final {
  QString path;
  qint64 bytes = 0;
  QString sha256;
};

// One resource of a document.
struct Resource final {
  QString id;
  // lut, exr_sequence, particle_cache or reference_image.
  QString kind;
  QString name;
  // The SHA-256 of a single file, or of the canonical listing of an entry's
  // files for sequences and caches.
  QString sha256;
  qint64 bytes = 0;
  int frames   = 0;
  // The store entry: <sha256>.<ext> for one file, <sha256> for a folder.
  QString entry;
  // The frame file pattern inside an EXR sequence entry (frame.####.exr),
  // empty otherwise.
  QString pattern;
  int firstFrame = 0;
  int lastFrame  = 0;
  std::vector<ResourceFile> files;
  // What the helper read at admission (resource.list detail full).
  QJsonObject summary;
  // Where it came from: source_root, source_path, imported_at_revision.
  QJsonObject provenance;
};

// A document's resources in import order.
struct ResourceRegistry final {
  // The worker's store folder, <workspace>/.groundzero-resources.
  QString store;
  std::vector<Resource> resources;

  const Resource* byId(const QString& id) const {
    for (const Resource& resource : resources)
      if (resource.id == id) return &resource;
    return nullptr;
  }
};

// A resource's id: "res_" and the first 32 hex digits of the SHA-256 of
// "<kind>:<sha256>". The same bytes of one kind have the same id in every
// document, so an effect's stored store path reads back to it.
QString automationResourceId(const QString& kind, const QString& sha256);

// The resource of `document` with that id, or null.
const Resource* automationDocumentResource(const Document& document,
                                           const QString& id);
// The path an effect's file parameter holds for a resource of `document`.
QString automationResourcePath(const Document& document,
                               const Resource& resource);
// What an effect's file parameter value names, read back without a
// document: {resource_id} for a store entry this worker verified (the value
// fx.parameter.set takes, so a set reads back what it wrote),
// null for an empty value, and {path_not_admitted: true} for anything else.
QJsonValue automationResourceReadBack(const QString& path);
// Whether `path` names a store entry of `kind` that this worker wrote or
// verified (an effect parameter value fx.* may keep).
bool automationResourcePathAdmitted(const QString& path, const QString& kind);
// The helper's summary of the verified store entry `path` names (the EXR
// parts and channels of an AOV's file), empty when there is none.
QJsonObject automationResourceSummaryAt(const QString& path);
// The frame numbers of the EXR sequence `path` names; empty for one file.
std::vector<int> automationResourceFramesAt(const QString& path);

// Whether the document lists any resource, so discarding it can free store
// entries.
bool automationDocumentHoldsResources(const Document& document);

// Retires every store entry nothing holds: no open document of this or another
// live worker of the workspace, no render job folder whose snapshot manifest
// lists it, no admission in flight. The entries are renamed away under the
// store lock and then removed (BUGS W7CL-66). Called at the safe points where
// something stopped holding an entry: after a document that listed resources
// is discarded, after a resource is removed, when a job folder is released and
// at worker start. Best effort and cheap, never throws: a sweep that cannot
// run reports it on stderr and leaves the entries for the next one. A scene
// host, which shares its worker's instance, never sweeps.
void retireUnheldResources(Context& context);

// While alive, an entry this worker admits to the store (resource.import, the
// resources of a package scene.open reads, an import job's) is held even
// though no document lists it yet. When the last admission ends the pins are
// dropped and, if one was new to the store, the store is swept, so an entry
// no document adopted is retired.
class ResourceAdmission final {
public:
  explicit ResourceAdmission(Context& context);
  ~ResourceAdmission();
  ResourceAdmission(const ResourceAdmission&)            = delete;
  ResourceAdmission& operator=(const ResourceAdmission&) = delete;

private:
  Context& m_context;
};

// The helper side of the four resource parse kinds (lut, exr, image,
// particle_cache): the copy is the single entry under <workspace>/input.
QJsonObject resourceHelperSummary(Context& context, const QString& kind);

// The summary of one parse copy (a file or a folder) of a resource kind.
QJsonObject resourceSummaryOf(const QFileInfo& input, const QString& kind);

// The manifest entries of a document's resources; empty when it has none.
// `inStore` marks them as left in the worker's store (render snapshots), not
// copied into the package.
QJsonArray automationResourceManifest(const Document& document,
                                      bool inStore = false);

// Copies the store entry of every manifest entry copied into the package to
// `directory/resources/<entry>` and checks that every effect file parameter
// of `scene` names a listed resource.
//
// Throws:
//   Error: package_write_failed when an entry cannot be copied or changed,
//   or an effect names a file the document does not hold.
void writeAutomationResources(const Context& context, ToonzScene& scene,
                              const QJsonArray& entries,
                              const QString& directory);

// While alive, every effect file parameter of the scene names
// `$scenefolder/resources/<entry>...`, the package copy.
class AutomationResourcePaths final {
public:
  AutomationResourcePaths(const Context& context, ToonzScene& scene);
  ~AutomationResourcePaths();
  AutomationResourcePaths(const AutomationResourcePaths&)            = delete;
  AutomationResourcePaths& operator=(const AutomationResourcePaths&) = delete;

private:
  struct Saved;
  std::vector<Saved> m_saved;
};

// The details of a refused package file: the file, a cause (missing or
// changed) and, for a file of a resource, its resource_id.
QJsonObject automationResourceFileDetails(const QJsonObject& manifest,
                                          const QString& relative,
                                          const QString& cause);

// Verifies every resource of a reopened package (full SHA-256 of a package
// copy, or the store entry this worker verified), admits each into the
// store, and points every effect file parameter at its store entry.
//
// Throws:
//   Error: invalid_package with details resource_id, file and cause.
void reopenAutomationResources(Context& context, ToonzScene& scene,
                               const QJsonObject& manifest,
                               const QString& directory);

// Gives a reopened document the resources its manifest lists.
void adoptAutomationResources(Context& context, Document& document,
                              const QJsonObject& manifest);

// Slice R2, at plan time: why the file a file-reading effect of an imported
// scene names cannot become a resource (alias, link, not_found,
// not_regular, outside the roots: path_denied), or empty when it can.
QString automationImportResourceProblem(ToonzScene& scene, TFx* effect,
                                        const QStringList& roots,
                                        const QString& sceneFolder);

// Slice R2, in the import job: admits the file every file-reading effect of
// the converted scene names, as resource.import does, points the effect at
// its store copy and returns the manifest entries the package carries. The
// entries stay held for as long as a ResourceAdmission of the caller lives.
//
// `checkpoint` is called before each file is admitted, between files; it may
// throw to stop the admission, which leaves the entries admitted so far in the
// store as a refusal does.
//
// Throws:
//   Error: forbidden_dependency with details parameter and cause.
QJsonArray admitImportResources(Context& context, ToonzScene& scene,
                                const QString& sceneFolder,
                                const std::function<void()>& checkpoint);

// Before a render: the stat identity of every file a referenced resource
// holds, and the SHA-256 of the files the render reads.
//
// Throws:
//   Error: fx_preflight_failed with details.reason dependency_changed and
//   the resource, file and fx_id.
void verifyAutomationResources(Document& document);

QJsonArray resourceOperations();
QJsonValue executeResources(Context& context, const QString& method,
                            const QJsonObject& params);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationResourceTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
