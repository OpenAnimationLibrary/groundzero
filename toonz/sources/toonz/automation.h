#pragma once

#include "tdoubleparam.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QStringList>
#include <QVector>

#include <functional>
#include <map>
#include <memory>
#include <stdexcept>

class QApplication;
class TFx;
class TLevelSet;
class TProject;
class TStageObject;
class TStageObjectSpline;
class ToonzScene;
class TXshColumn;
class TXshLevel;

namespace GroundzeroAutomation {

struct ReadOnlyScene;
class FxGraphJournal;
class JobRegistry;
class Journal;
struct SceneHostRegistry;
struct RuntimeState;
struct SelectionRegistry;
struct RegionHandleRegistry;
struct NoteHandleRegistry;
struct CurveDataRegistry;
struct ResourceRegistry;

// The levels of a cast, each once, in cast order. The native level set can list
// one level twice: it keys levels by name, and a scene whose levels repeat a
// name makes loading insert the level that the name table no longer holds
// again. A level is its object, never its name, so every read tool walks this.
QVector<TXshLevel*> distinctLevels(const TLevelSet* set);

// The input schema of a name: 1 to `maxCharacters` Unicode characters and no
// NUL; with `noControls`, also none of the C0 and C1 control characters. Every
// tool that takes a name states its bound this way, so the dispatcher refuses a
// longer or malformed one as invalid_params before the handler runs.
QJsonObject boundedNameSchema(int maxCharacters, bool noControls = false);

class Error final : public std::runtime_error {
public:
  Error(QString code, QString message, QJsonObject details = {});
  QString code;
  QString message;
  QJsonObject details;
};

// The areas of the worker that this platform's build does not have yet, by
// name. automation.capabilities lists them, so a client knows before it calls.
QStringList unavailableAreas();

// The refusal of a call that needs one of those areas: the code the call
// already documents, with details.unavailable_area naming the area.
Error areaUnavailable(const QString& code, const QString& area,
                      QJsonObject details = {});

// Throws areaUnavailable when this platform's build lacks the area. A write
// calls it before its first effect (lock, staging, intent), so the refusal
// leaves nothing behind and is not recorded as a failure after mutation.
void requireArea(const QString& code, const QString& area,
                 QJsonObject details = {});

// Whether Windows cannot open this absolute path for its length alone: the
// application does not opt in to long paths, so MAX_PATH less its NUL holds.
// Always false on other systems. resolvePath refuses such a path it is given;
// a tool that joins names to a folder it was given checks each joined path.
bool overWindowsPathLength(const QString& absolute);

// Throws path_denied, reason length, for a path overWindowsPathLength names.
void requireOpenableLength(const QString& absolute);

// One explicitly granted shared root; read-only unless writable is granted.
struct SharedRootGrant final {
  QString path;
  bool writable = false;
};

// One granted output root: a named directory outside the workspace, the input
// roots, the shared roots and every other output root, reached only through
// pinned descriptors. modify grants removal and replacement in it.
struct OutputRootGrant final {
  QString path;
  bool modify = false;
};

// The shared root roles in their reporting order.
const QStringList& sharedRootRoles();

// What a session may do, fixed at launch: its grant classes and the toolsets
// it may use, both sorted. inspect and core are always granted.
struct Authority final {
  QStringList grants;
  QStringList domains;
};

// The reverse of a document's handle table: the handle of each native object,
// so that finding one does not scan the table (a 65,536-row inventory spent
// most of its 16 s doing that). The table is changed directly in many places,
// so the index keeps a shallow copy of it and is rebuilt once the table no
// longer shares its data with that copy, that is, after any change to it.
template <typename T>
struct HandleIndex final {
  QHash<QString, T*> seen;
  QHash<T*, QString> ids;
};

struct Document final {
  explicit Document(std::unique_ptr<ToonzScene> ownedScene);
  // A read-only document under an id its worker chose; no profile setup.
  Document(std::unique_ptr<ToonzScene> ownedScene, QString documentId,
           std::shared_ptr<ReadOnlyScene> source);
  ~Document();
  Document(const Document&)            = delete;
  Document& operator=(const Document&) = delete;

  QString id;
  std::unique_ptr<ToonzScene> scene;
  quint64 revision = 0;
  QHash<QString, TXshLevel*> levels;
  QHash<QString, TXshColumn*> columns;
  QHash<QString, TFx*> effects;
  QHash<QString, TStageObject*> objects;
  HandleIndex<TXshLevel> levelIndex;
  HandleIndex<TXshColumn> columnIndex;
  HandleIndex<TFx> effectIndex;
  HandleIndex<TStageObject> objectIndex;
  QHash<QString, TStageObjectSpline*> paths;
  QHash<TStageObjectSpline*, QString> pathIds;
  // Verified file metadata of sound sources, keyed by their cast level.
  QHash<TXshLevel*, QJsonObject> soundSources;
  // How intake.import made each level it made, keyed by level handle.
  QHash<QString, QJsonObject> intake;
  QHash<QString, TDoubleParamP> offsetLayers;
  // Published control handles: each names its object's handle and its port
  // name, which is unique on the object; a rename updates the entry.
  struct Control final {
    QString object;
    std::wstring name;
  };
  QHash<QString, Control> controls;
  // Pose handles: each names a pose of the scene's pose library by its name,
  // which is unique in the library; a rename updates the entry.
  QHash<QString, QString> poses;
  // Cast folder handles: each names a folder of the level set by its native
  // path, which a folder rename updates for the folder and its descendants.
  QHash<QString, QString> castFolders;
  // Set only for read-only documents opened from user scenes.
  std::shared_ptr<ReadOnlyScene> readOnly;
  // Private copies of packages this document was loaded from; removed with
  // the document.
  QStringList privateCopies;
  // The project a draft was created in (scene.create project_id): its
  // identity only; the draft's native project stays the worker's private one.
  QJsonObject project;
  // An imported document's provenance and the private copy of its source
  // scene (inside one of privateCopies); every package saved from the
  // document carries both. Empty for a document that was not imported.
  QJsonObject provenance;
  QString sourceScene;
  // Selection handles issued for this document's drawings.
  std::shared_ptr<SelectionRegistry> selections;
  // The FX graph journal: snapshots after each write, the creation order of
  // effects and the handles of schematic and linked groups.
  std::shared_ptr<FxGraphJournal> fxJournal;
  // Region handles issued for this document's vector drawings.
  std::shared_ptr<RegionHandleRegistry> regionHandles;
  // Note handles issued for this document's sheets.
  std::shared_ptr<NoteHandleRegistry> noteHandles;
  // curve_data.import assets (automation_curve_data.h); null until the first.
  std::shared_ptr<CurveDataRegistry> curveData;
  // resource.import resources (automation_resources.h); null until the first.
  std::shared_ptr<ResourceRegistry> resources;

  QString revisionText() const;
  QString idForLevel(TXshLevel* level);
  QString idForColumn(TXshColumn* column);
  QString idForFx(TFx* fx);
  QString idForObject(TStageObject* object);
  TXshLevel* level(const QString& id) const;
  TXshColumn* column(const QString& id) const;
  TFx* fx(const QString& id) const;
  TStageObject* object(const QString& id) const;
};

// A write whose last steps wait for work on a thread of its own, such as the
// copy of a publication into an output root. The handler snapshots what the
// work needs on the application thread, hands the work to the context
// (Context::deferred) and returns; the dispatcher then keeps serving requests
// and answers this one, with the journal's outcome and the receipt of any
// write, when the work has ended. Only a write that leaves its document's
// revision as it was may defer.
class DeferredWrite {
public:
  virtual ~DeferredWrite() = default;
  // Application thread, once, after the handler returned: begin the work.
  // `ready` is called once, from any thread, when the work has ended, whatever
  // its outcome.
  virtual void start(std::function<void()> ready) = 0;
  // Application thread, after `ready`: the result the handler would have
  // returned, or the Error the write fails with. The remaining steps of the
  // write (a journal registration, the last rename) run here, with the
  // context as the write left it.
  virtual QJsonValue finish() = 0;
  // Any thread: the work stops at its next step; nothing it made stays.
  virtual void cancel() = 0;
  // Application thread: cancel, wait for the work to end and remove what it
  // made. Safe at any time, started or not, and once the write has finished.
  virtual void abandon() = 0;
};

// Deferred writes one worker holds at once, each with a thread of its own.
constexpr int MaximumDeferredWrites = 4;

class Context final {
public:
  // privateRoot, inside the workspace, holds the worker project and the copies
  // of level and sound files it writes; it defaults to the workspace itself.
  Context(QString workspace, QStringList inputRoots,
          bool helpersContained = false, QString privateRoot = QString());
  // A context for running domain functions on private documents inside the
  // open editor (contract w5-live-drawing D-LD-3): `directory` is its
  // workspace and scratch folder; it writes no project file and never makes a
  // project current, so the person's project stays as it is.
  struct Scratch final {};
  Context(Scratch, const QString& directory);
  ~Context();
  Context(const Context&)            = delete;
  Context& operator=(const Context&) = delete;

  Document& document(const QString& id);
  // document_not_found details for an id that names no document here.
  QJsonObject missingDocument(const QString& id) const;
  /// Refuse with resource_limit while the worker holds its maximum documents.
  void requireDocumentCapacity() const;
  Document& addDocument(std::unique_ptr<ToonzScene> scene);
  // Register a read-only document that keeps its own project binding.
  Document& addReadOnlyDocument(std::unique_ptr<ToonzScene> scene,
                                const QString& id,
                                std::shared_ptr<ReadOnlyScene> source);
  void removeDocument(const QString& id);
  QJsonArray documents() const;
  std::shared_ptr<TProject> project() const;
  QString workspace() const;
  // Where short-lived scratch folders go: the worker's private runtime
  // directory, which a later worker sweeps if this one dies. A context without
  // a worker (a unit test) uses its workspace.
  QString scratchDirectory() const {
    return runtimeDirectory.isEmpty() ? workspace() : runtimeDirectory;
  }
  // A named directory of worker-private files, such as levels or sounds.
  QString privateDirectory(const QString& name) const;
  QString resolvePath(const QString& path, bool write) const;
  QStringList inputRoots() const;
  void markMutationStarted();
  void resetMutationStarted();
  // Removes the private level and sound files of one document.
  void removePrivateFiles(Document& document) const;
  bool mutationStarted() const;
  // A failure after this mark is kept in the operation receipt as it is.
  void markFailureRecorded();
  bool failureRecorded() const;
  bool helpersContained() const;
  // Probe results cached for the worker's life; created on first use.
  std::shared_ptr<RuntimeState> runtimeState;
  // Set once by the dispatcher: the toolset names of its catalog.
  QStringList toolsets;
  // Set once from the required --grants and --domains launch options; empty
  // lists grant only inspect in the core toolset.
  Authority authority;
  // Every job this process runs, created on first use.
  std::shared_ptr<JobRegistry> jobs;
  // The worker instance that owns this process's jobs and its monotonic start
  // time; a scene host receives both from its worker.
  QString workerInstance;
  qint64 workerEpochMs = 0;
  // Set once from validated startup configuration; empty disables media tools.
  QString mediaToolsDirectory;
  // Expected SHA-256 of the media tools by name (--media-tools-sha256).
  QHash<QString, QString> mediaToolsSha256;
  // Set once from validated startup configuration; empty disables lip-sync
  // analysis (--lipsync-tools), with its expected digests.
  QString lipsyncToolsDirectory;
  QHash<QString, QString> lipsyncToolsSha256;
  // Wall-clock budget of one render job; past it the job ends as
  // deadline_exceeded with no artifacts.
  int renderDeadlineMs = 600000;
  // Whether a render is refused when the workspace volume lacks free space
  // for it; a test flag turns the check off to reach a disk that fills
  // mid-render.
  bool renderFreeSpaceChecked = true;
  // Bytes the render lane may reserve in this worker; a test flag lowers it.
  qint64 renderStorageBudget = 4LL * 1024 * 1024 * 1024;
  // Set once from validated startup configuration, keyed by shared root role.
  QMap<QString, SharedRootGrant> sharedRoots;
  // Set once from validated startup configuration, keyed by output root name.
  QMap<QString, OutputRootGrant> outputRoots;
  // The private per-process runtime directory inside the workspace.
  QString runtimeDirectory;
  // Set by a handler that defers its write (DeferredWrite); the dispatcher
  // takes it right after the handler returns and counts it in deferredWrites
  // until the write is answered.
  std::unique_ptr<DeferredWrite> deferred;
  int deferredWrites = 0;
  // Refuse with resource_limit while the worker holds its maximum of deferred
  // writes; a handler that defers calls it before it does any work.
  void requireDeferredCapacity() const;
  // Set by the dispatcher while a write runs: the effect class of its tool
  // (memory, publication or job) and its operation_id; empty outside a write.
  QString writeClass;
  QString writeOperation;
  // The workspace journal of a worker; null in scene hosts, parse helpers and
  // domain tests.
  std::shared_ptr<Journal> journal;
  // The read-only document a scene host process owns; empty in a worker.
  QString sceneHostDocument;
  // The worker's scene host processes, keyed by read-only document.
  std::shared_ptr<SceneHostRegistry> sceneHosts;
  // Whether a test-only file-writing fault is armed at the named point; always
  // false outside test builds.
  bool writeFaultArmed(const char* point) const {
#ifdef BUILD_UI_PORT_TESTS
    // With faultOperation set, a point inside a write fires only in the write
    // with that operation_id.
    return writeFault == point &&
           (faultOperation.isEmpty() || writeOperation.isEmpty() ||
            writeOperation == faultOperation);
#else
    Q_UNUSED(point);
    return false;
#endif
  }
#ifdef BUILD_UI_PORT_TESTS
  // Test-only fault injected into child processes: crash, hang, memory,
  // read-hang, busy-host (a scene host's render keeps its application
  // thread busy for eight seconds after it starts), or slow-scan (a scene
  // check sleeps 25 ms after each drawing or cast level).
  QString childFault;
  // Test-only: the --test-path-swap arguments, handed on to scene hosts.
  QStringList pathSwap;
  // Test-only render fault: hold-launch, hold-dispatch, hold-publication,
  // hold-writers, fail-after-final-frame, encoder-failure, stray-callbacks,
  // gl-context-failure or teardown-hang (worker teardown never finishes).
  QString renderFault;
  // Test-only file-writing fault point (publish, package:level, ...) and its
  // mode: fail makes the step throw its typed error, crash ends the process,
  // hold blocks the application thread for ten seconds there.
  QString writeFault;
  QString writeFaultMode = "fail";
  // Test-only: the operation_id of the one write in which fault points fire.
  QString faultOperation;
#endif

private:
  QString m_workspace;
  QString m_privateRoot;
  QStringList m_inputRoots;
  std::shared_ptr<TProject> m_project;
  std::map<QString, std::unique_ptr<Document>> m_documents;
  bool m_mutationStarted = false;
  bool m_failureRecorded = false;
  const bool m_helpersContained;
};

// Catalog entries use MCP tool descriptors with strict inputSchema objects.
QJsonObject operation(const QString& name, const QString& description,
                      QJsonObject properties, QJsonArray required,
                      bool writes = false);
QString requiredString(const QJsonObject& params, const QString& name);
int integerParam(const QJsonObject& params, const QString& name, int minimum,
                 int maximum, int fallback);

QJsonArray sceneOperations();
/// Return the typed catalog for the cell range tools of the sheet toolset.
QJsonArray sheetOperations();
QJsonValue executeSheet(Context& context, const QString& method,
                        const QJsonObject& params);
QJsonArray fxOperations();
// The fx-finishing toolset: read-only FX recipes.
QJsonArray fxRecipeOperations();
QJsonArray drawingOperations();
// The tools of the vector toolset (w5-vector D-VW-1); executeDrawing runs
// them.
QJsonArray vectorToolsetOperations();
// The vector drawing writes of the drawing, text and gradient catalogs, which
// the dispatcher lists in the vector toolset, not core or styles: core holds
// no drawing writes, and a client that draws vectors loads the vector toolset.
const QSet<QString>& vectorWriteTools();
// The tools of the raster toolset (w5-styles-raster D-SR-1); executeDrawing
// runs them.
QJsonArray rasterToolsetOperations();
QJsonArray renderOperations();
QJsonArray persistenceOperations();
QJsonValue executeScene(Context& context, const QString& method,
                        const QJsonObject& params);
QJsonValue executeFx(Context& context, const QString& method,
                     const QJsonObject& params);
QJsonValue executeDrawing(Context& context, const QString& method,
                          const QJsonObject& params);
QJsonValue executeRender(Context& context, const QString& method,
                         const QJsonObject& params);
QJsonValue executePersistence(Context& context, const QString& method,
                              const QJsonObject& params);
// The id of a render job that has not reached a terminal state, or empty.
QString activeRenderJob(Context& context);
// The render jobs this process retains.
int renderJobCount(Context& context);
// Removes the unfinished job output of workers that exited without finishing
// it. Completed output and output of a live worker stay.
void sweepAbandonedRenders(Context& context);
// Publish and reopen a private snapshot package; `manifestSha256`, when given,
// receives the package manifest's SHA-256.
std::unique_ptr<ToonzScene> createRenderSnapshot(
    Context& context, Document& document, const QString& directory,
    QString* manifestSha256 = nullptr);
void validateAutomationScene(ToonzScene& scene);

#ifdef BUILD_UI_PORT_TESTS
// Test-only: crash, hang, flood the output or grow memory in a child process
// (empty: nothing).
void injectChildFault(const QString& fault);
void runAutomationFxTests(Context& context);
void runAutomationFxAuthoringTests(Context& context);
void runAutomationColorCompositeTests(Context& context);
void runAutomationFxFinishingTests(Context& context);
void runAutomationFxPreflightTests(Context& context);
void runAutomationFxAdmissionTests();
void runAutomationFxRegistryTests();
void runAutomationFxTitleKindsTests();
void runAutomationDeformerTests(Context& context);
void runAutomationTrackerTests(Context& context);
void runAutomationPlasticTests(Context& context);
void runAutomationGroupTests(Context& context);
void runAutomationMediaProcessTests(Context& context);
void runAutomationRasterTests(Context& context);
#endif

// Worker dispatch and protocol I/O run on the QApplication thread.
int runWorker(int argc, char* argv[]);

}  // namespace GroundzeroAutomation
