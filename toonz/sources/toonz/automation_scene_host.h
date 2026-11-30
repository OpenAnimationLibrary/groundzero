#pragma once

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <memory>
#include <vector>

class TFx;
class ToonzScene;
class TProject;
class TXsheet;
class TXshColumn;
class TXshLevel;

namespace GroundzeroAutomation {

// Read-only scene limits (contract W1 scene access, section 3.4).
constexpr int ReadOnlyDocumentLimit     = 4;
constexpr qint64 SceneHostMemoryBytes   = 2048LL * 1024 * 1024;
constexpr int SceneHostOpenDeadlineMs   = 60000;
constexpr int SceneHostReadDeadlineMs   = 30000;
constexpr qint64 SceneFileLimitBytes    = 64LL * 1024 * 1024;
constexpr qint64 ProjectFileLimitBytes  = 1024LL * 1024;
constexpr qint64 ScenesXmlLimitBytes    = 64LL * 1024;
constexpr int SheetDepthLimit           = 16;
constexpr int SheetLimit                = 1024;
constexpr int LevelLimit                = 4096;
constexpr int DrawingLimit              = 1000000;
constexpr int FxNodesPerSheetLimit      = 4096;
constexpr int FxNodesPerSceneLimit      = 16384;
constexpr int StageObjectsPerSheetLimit = 16384;
constexpr int PinnedFileLimit           = 65536;
constexpr int FirstFrameAxisLimit       = 16384;
constexpr qint64 FirstFramePixelLimit   = 268435456;
constexpr int UnsupportedRowLimit       = 256;
constexpr int BlockerRowLimit           = 64;
constexpr int ChangedPathLimit          = 64;
// Pinned regular files up to this size are content-digested at open while
// the scene's digested total stays within the budget; the rest are checked
// by metadata only (probe P-9).
constexpr qint64 PinDigestFileBytes  = 64LL * 1024 * 1024;
constexpr qint64 PinDigestTotalBytes = 512LL * 1024 * 1024;
constexpr int MetadataOnlyPathLimit  = 64;

QString readOnlyProfileName();
QString linkedSnapshotInputs();

// "sha256:" + hex digest of the exact bytes.
QString fileRevision(const QByteArray& bytes);
// "project_" + the first 32 hex digits of SHA-256 over the canonical path.
QString projectIdForFile(const QString& canonicalProjectFile);
// The project file the native project manager selects in a folder, spelled
// with forward slashes on every platform. TFilePath spells paths with
// backslashes on Windows, so every project id is hashed from this text.
QString nativeProjectFile(const QString& folder);

// One pinned source file: its stat and, within the digest bounds, a SHA-256
// of its content.
struct SourcePin final {
  QString path;
  qint64 size    = -1;
  qint64 mtimeNs = 0;
  quint64 fileId = 0;
  bool exists    = false;
  bool regular   = false;
  // The stat failed for a reason other than a missing file.
  bool unreadable = false;
  // Empty: the file is checked by metadata only.
  QByteArray digest;

  bool operator==(const SourcePin& other) const;
  bool operator!=(const SourcePin& other) const { return !(*this == other); }
};

// Stat a file without reading it; a missing file gives exists == false.
SourcePin statSourcePin(const QString& path);
// SHA-256 of a regular file read whole at the stated size; empty when the
// file cannot be read whole at that size.
QByteArray contentDigest(const QString& path, qint64 size);
// The file as it is now, digested when the pin was and the stat still matches.
SourcePin currentSourcePin(const SourcePin& pinned);
struct ReadOnlyScene;
// Pin a file once; throws scene_limit past PinnedFileLimit pins.
void addSourcePin(ReadOnlyScene& source, const QString& path);
// "source:" + SHA-256 over the revisions and the sorted pins.
QString sourceFingerprint(const QStringList& revisions,
                          const std::vector<SourcePin>& pins);
// The pinned paths whose current stat or digest differs, in pin order.
QStringList changedSourcePins(const std::vector<SourcePin>& pins);
// A native parser's message as a result may carry it: without the first line
// that names the file read ("File: path:line"), which is the worker's private
// copy, and at most 256 characters of the cause.
QString nativeParserMessage(const QString& message);
// Throws source_changed when any pin differs from the file on disk.
void requireUnchangedSources(const std::vector<SourcePin>& pins);

// Ask the scene host of a read-only document to write a level's drawings
// into `request.folder` as a conversion snapshot (writeLevelSnapshot), after
// checking its source files; returns the snapshot's format, drawings and the
// document's source fingerprint.
//
// Throws:
//   Error: invalid_params for an editable document, scene_host_failed,
//     source_changed, invalid_handle, missing_drawing, unsupported_type.
QJsonObject snapshotHostLevel(Context& context, const QString& documentId,
                              const QJsonObject& request);
// scene.source_status of a read-only document in its host.
QJsonObject sourceStatus(Document& document);
// Throws source_changed when a file of that level changed since open.
void requireUnchangedLevel(Document& document, TXshLevel* level);

// What a read-only document reports and blocks (section 5).
struct ContentRow final {
  enum class Rule { Anywhere, Rendered, Never, Camera };
  QString kind;
  QString reason;
  QString name;
  QString detail;
  QString levelId;
  QString columnId;
  QString fxId;
  QJsonArray sheetPath;
  Rule rule          = Rule::Rendered;
  TXshLevel* level   = nullptr;
  TXshColumn* column = nullptr;
  TFx* fx            = nullptr;

  QJsonObject unsupportedRow() const;
  QJsonObject blockerRow() const;
};

// Per-level outcome of the host's own loader.
struct LevelState final {
  QString kind;
  QString loadStatus;
  int bitDepth = 0;
  // The level's own files: pins[firstPin, endPin).
  int firstPin = 0;
  int endPin   = 0;
};

// The host's record of a read-only document: its source, project and loader
// results. The worker's placeholder document carries an empty one.
struct ReadOnlyScene final {
  QString projectId;
  QString scenePath;
  QString sceneCopy;
  QString sceneRevision;
  QString fingerprint;
  QStringList revisions;
  QStringList readRoots;
  QString workerWorkspace;
  std::shared_ptr<TProject> project;
  std::vector<SourcePin> pins;
  QSet<QString> pinnedPaths;
  qint64 digestedBytes = 0;
  std::vector<ContentRow> rows;
  QHash<TXshLevel*, LevelState> levels;
  // The Library item this scene is a private copy of (scene.open_read_only
  // library_item): {item_id, kind, name, revision, file_revision,
  // dependency_digest}; empty otherwise. The import provenance carries it.
  QJsonObject libraryOrigin;
  // The PNG levels of a scene saved before version 71.1 whose Premultiply
  // option the load turned off, as the editor and the batch renderer do.
  QStringList legacyPremultiplyReset;

  QJsonObject summarySource() const;
};

// One scene-wide check of the editable profile that scene.import_plan runs.
// A check with a content reason also classifies a read-only scene: its
// refusal is a content row that blocks every render.
struct SceneProfileCheck final {
  QString name;
  QString contentReason;
  void (*check)(ToonzScene& scene);
};
const std::vector<SceneProfileCheck>& sceneProfileChecks();
// The message `check` refuses the scene with; empty when it admits it.
QString sceneProfileRefusal(const SceneProfileCheck& check, ToonzScene& scene);
// The text a refusal is reported with.
QString sceneProfileDetail(const SceneProfileCheck& check,
                           const QString& message);

// Section 5.3 render admission: the blockers of the document's current output.
std::vector<ContentRow> renderBlockers(Document& document);
QJsonObject renderReport(Document& document);
// Per-effect admission object of fx.graph for either kind of document.
QJsonObject fxAdmission(Document& document, TFx* fx);
// The admission class of a graph node: "xsheet", "output", "column", "macro",
// "unknown" or, for an effect, "external_code", "file_resource",
// "builtin_admitted", "builtin_other" or "internal".
QString fxNodeClass(TFx* fx);
// True when a read-only document may describe the node in full.
bool fxAdmitted(TFx* fx);
// The section 6.4 scene.validate issue rows of a read-only document.
QJsonArray readOnlyIssues(Document& document);
// The distinct levels a column exposes, in row order; none for sound and
// generator columns.
std::vector<TXshLevel*> columnLevels(TXshColumn* column);
// The child sheet an instance path names from the top sheet: each step's
// column exposes that step's child level. Throws invalid_handle otherwise.
TXsheet* resolveSheetPath(Document& document, const QJsonArray& path);
// The input schema of an instance path.
QJsonObject sheetPathSchema();
// Each exposed level's first sheet instance path, top sheet first; `reasons`
// receives depth_limit, cycle or row_limit when the walk stopped early.
QHash<TXshLevel*, QJsonArray> levelSheetPaths(Document& document,
                                              QStringList& reasons);
// Each sheet's first instance path, top sheet first; reasons as above.
QHash<TXsheet*, QJsonArray> sheetPaths(Document& document,
                                       QStringList& reasons);
// Refuse a new analysis job while one runs in this worker or any of its scene
// hosts, or when they retain 32 (analysis_busy, resource_limit).
void requireAnalysisCapacity(Context& context);
// Send one read to the scene host of a read-only document and return its
// result; host loss and refusals arrive as the host's errors.
QJsonValue readFromSceneHost(Context& context, const QString& documentId,
                             const QString& method, const QJsonObject& params);
// Classify every level, column and effect of a loaded user scene.
void classifyReadOnlyContent(Document& document);
// Section 3.4 structure bounds: sheets, depth, effects and stage objects.
// Throws scene_limit, or invalid_scene for a cyclic sub-xsheet.
void requireReadOnlyStructure(ToonzScene& scene);
// The open report's counts except drawings.
QJsonObject readOnlyCounts(Document& document);

// Host side: load a scene copy with the host's own loader (section 3.2).
struct HostLoadRequest final {
  QString scenePath;
  QString sceneCopy;
  QString sceneRevision;
  QString projectId;
  QString projectFile;
  QString projectRevision;
  QString scenesXml;
  QString scenesXmlRevision;
  QString binding;
  QString workerWorkspace;
  QStringList readRoots;
  QJsonObject libraryOrigin;
};
QJsonObject loadReadOnlyDocument(Context& context, const QString& documentId,
                                 const HostLoadRequest& request);
// A fresh render snapshot of a read-only document, loaded the same way.
std::unique_ptr<ToonzScene> loadReadOnlySnapshot(Context& context,
                                                 Document& document);
// A fresh snapshot of a read-only document as a document of its own, loaded
// and classified the same way but registered nowhere; the import job converts
// it.
std::unique_ptr<Document> loadImportSnapshot(Context& context,
                                             Document& document);
// The package a completed scene_import job of one of this worker's scene
// hosts placed in its host directory, and the package id the job reported.
// Throws unknown_job, import_not_ready (details.status), invalid_params for a
// job of another kind, or scene_host_failed.
struct ImportedPackage final {
  QString directory;
  QString packageId;
};
ImportedPackage importedPackage(Context& context, const QString& jobId);
// Count one more document adopted from an import job; job records forwarded
// from its host report the count.
void noteAdoption(Context& context, const QString& jobId);
// Internal host methods; never in the public catalog.
QJsonValue executeSceneHost(Context& context, const QString& method,
                            const QJsonObject& params);
// Ends the host process when its memory passes the host bound.
void startSceneHostWatchdog();

// scene.inventory on either kind of document.
QJsonArray sceneInventoryOperations();
QJsonValue executeSceneInventory(Context& context, const QString& method,
                                 const QJsonObject& params);

// Refuse a scene file saved by a newer build, or stamped with no version this
// build reads, before any native parser sees it.
//
// Throws:
//   Error: invalid_scene with details.cause newer_version or unknown_version,
//   the file's version and the newest this build reads. A file that is no
//   scene is left to the native parser.
void requireReadableSceneVersion(const QString& file);

// Parse-helper side of a project file: name, version, path rules, folders
// as coded and decoded against the project folder, and scene defaults. A
// project saved by a newer build is refused as invalid_project with
// details.cause newer_version.
QJsonObject nativeProjectSummary(const QString& projectFile);
// project.inspect with a project_id this worker issued.
QJsonValue inspectGrantedProject(Context& context, const QString& projectId);
// The folder of a project this worker listed or created; not_found for an
// id it has not issued.
QString grantedProjectFolder(Context& context, const QString& projectId);
// Register a project definition the worker wrote, as project.list would, and
// return its project_id.
QString registerWrittenProject(Context& context, const QString& projectFile);
// Whether a listed or written project already has this name (any case).
bool projectNameRegistered(Context& context, const QString& name);

// Worker side.
QJsonArray sceneAccessOperations();
QJsonValue executeSceneAccess(Context& context, const QString& method,
                              const QJsonObject& params);
// Route a request that addresses a read-only document, or one of its jobs or
// artifacts, to its host. Returns false when the request is the worker's own.
// Refuse an unqualified tool on a read-only document before its arguments
// are validated or a receipt is taken.
void refuseReadOnlyEarly(Context& context, const QString& method,
                         const QJsonObject& params,
                         const QJsonObject& descriptor);
bool routeToSceneHost(Context& context, const QString& method,
                      const QJsonObject& params, const QJsonObject& descriptor,
                      QJsonValue& result);
QJsonObject readOnlyCapabilities(Context& context);
// The reopen check of a staged Library template (AM-W7L-9): the private copy
// at `scenePath` (inside the workspace) opens in a scene host of its own,
// which loads every level natively, and the host's open report (counts,
// load, content) is returned. No document is registered and the host ends
// with the call. Throws the open's errors: invalid_scene when the host
// fails, scene_limit, io_error.
QJsonObject reopenInSceneHost(Context& context, const QString& scenePath);
int readOnlyDocumentCount(Context& context);
// Context::documents() with each row's host_state (null when editable).
QJsonArray documentRows(Context& context);
void closeSceneHosts(Context& context);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationSceneHostTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
