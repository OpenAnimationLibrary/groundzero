#include "automation.h"
#include "automation_files.h"
#include "automation_journal.h"
#include "automation_path.h"

#include "toonz/fxdag.h"
#include "toonz/filepathproperties.h"
#include "toonz/levelset.h"
#include "toonz/tcolumnfx.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txshcolumn.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QUuid>

#include <cmath>
#include <limits>

#ifdef _WIN32
#include <qt_windows.h>

#include <string>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace GroundzeroAutomation {
namespace {

constexpr int MaxNameBytes = 255;

QString opaqueId(const QString& kind) {
  return kind + "_" + QUuid::createUuid().toString(QUuid::WithoutBraces);
}

bool beneath(const QString& path, const QString& root) {
  const QString prefix = root.endsWith('/') ? root : root + '/';
  return path == root || path.startsWith(prefix);
}

bool allowedPath(const QString& path, const QStringList& roots) {
  for (const QString& root : roots)
    if (beneath(path, root)) return true;
  return false;
}

QString canonicalDirectory(const QString& path) {
  const QFileInfo info(path);
  if (!info.isAbsolute() || !info.isDir() || info.isSymLink())
    throw Error("invalid_path", "Root must be an existing absolute directory.");
  const QString canonical = info.canonicalFilePath();
  if (canonical.isEmpty())
    throw Error("invalid_path", "Could not resolve the directory.");
  return storedSpelling(canonical);
}

QString normalizedWorkerPath(const QString& path) {
  const QString normalized = QDir::fromNativeSeparators(path);
  if (normalized.isEmpty() || normalized.contains(QChar::Null) ||
      normalized.contains('\\'))
    throw Error("invalid_path",
                "Use a nonempty path with forward-slash separators.");
  for (const QString& part : normalized.split('/')) {
    if (part == "..")
      throw Error("invalid_path", "Parent traversal is not allowed.");
    if (part.toUtf8().size() > MaxNameBytes)
      throw Error("invalid_path", "A path component is longer than 255 bytes.");
  }
  return normalized;
}

#ifdef _WIN32
// The longest path, in UTF-16 units, the application opens: it does not opt
// in to long paths, so the system's limit of MAX_PATH including the NUL holds.
constexpr int MaxWindowsPathUnits = MAX_PATH - 1;

// Why Windows cannot create or open an entry of this name, or null: the
// characters it forbids, a trailing dot or space it strips, a device name it
// reserves with or without an extension.
const char* windowsNameProblem(const QString& name) {
  static const QString forbidden = "<>:\"|?*";
  for (const QChar unit : name)
    if (unit.unicode() < 0x20 || forbidden.contains(unit)) return "character";
  if (name.endsWith('.') || name.endsWith(' ')) return "trailing";
  QString stem = name.left(name.indexOf('.'));
  while (stem.endsWith(' ')) stem.chop(1);
  static const QRegularExpression device(
      QRegularExpression::anchoredPattern(
          "CON|PRN|AUX|NUL|CONIN\\$|CONOUT\\$|(COM|LPT)[1-9]"),
      QRegularExpression::CaseInsensitiveOption);
  return device.match(stem).hasMatch() ? "reserved" : nullptr;
}

// A refusal before any write for a path Windows cannot hold, so that no tool
// fails half way with an I/O error: too long to open, or a name it cannot
// create. The drive or share the path starts with is not a name.
void requireWindowsPath(const QString& absolute) {
  requireOpenableLength(absolute);
  const QStringList parts = absolute.split('/', Qt::SkipEmptyParts);
  int first               = 0;
  if (absolute.mid(1, 1) == ":")
    first = 1;
  else if (absolute.startsWith("//"))
    first = 2;
  for (int index = first; index < parts.size(); ++index)
    if (const char* problem = windowsNameProblem(parts.at(index)))
      throw Error("path_denied",
                  "A name in the path is one Windows cannot create.",
                  {{"reason", QString::fromLatin1(problem)}});
}
#endif

QString composed(const QString& text) {
  return text.normalized(QString::NormalizationForm_C);
}

// Whether the path could lie in a root once its names are spelled as stored.
// It only spares the file system questions about paths that cannot; what
// admits a path is where the file system resolves it.
bool composedBeneathRoot(const QString& path, const QStringList& roots) {
  for (const QString& root : roots)
    if (beneath(composed(path), composed(root))) return true;
  return false;
}

#ifndef _WIN32
// The device and inode of the entry these file-system bytes name, taken from
// a descriptor: a directory is opened itself, anything else is looked up in
// its opened directory. A link in the last place is never followed.
bool entryIdentity(const QByteArray& path, struct stat& identity) {
  const int flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC;
  int descriptor  = ::open(path.constData(), flags | O_NOFOLLOW);
  if (descriptor >= 0) {
    const bool known = fstat(descriptor, &identity) == 0;
    ::close(descriptor);
    return known;
  }
  const int slash = path.lastIndexOf('/');
  if (slash < 0) return false;
  descriptor = ::open(slash ? path.left(slash).constData() : "/", flags);
  if (descriptor < 0) return false;
  const bool known = fstatat(descriptor, path.constData() + slash + 1,
                             &identity, AT_SYMLINK_NOFOLLOW) == 0 &&
                     !S_ISLNK(identity.st_mode);
  ::close(descriptor);
  return known;
}

bool linkAmongComponents(QString path) {
  for (;;) {
    const QFileInfo info(path);
    if (info.isSymLink()) return true;
    if (info.absolutePath() == path) return false;
    path = info.absolutePath();
  }
}
#endif

// Whether `given` is the stored entry `canonical` under another Unicode
// normalization of its names. Qt reports every name on macOS composed, so the
// stored spelling of a decomposed name differs from its canonical path too.
// Equal composed text only limits the answer to normalization, leaving out
// case variants; that it is one entry is the file system's word: the bytes
// the caller gave and the bytes the worker will use reach the same device and
// inode, through no link.
bool sameEntryRespelled(const QString& given, const QString& canonical) {
#ifdef _WIN32
  // Windows keeps differently normalized names apart and Qt reports names
  // unchanged there, so a path that differs is a different path.
  Q_UNUSED(given);
  Q_UNUSED(canonical);
  return false;
#else
  if (composed(given) != composed(canonical) || linkAmongComponents(given))
    return false;
  struct stat asGiven{};
  struct stat asStored{};
  return entryIdentity(given.toUtf8(), asGiven) &&
         entryIdentity(QFile::encodeName(canonical), asStored) &&
         asGiven.st_dev == asStored.st_dev && asGiven.st_ino == asStored.st_ino;
#endif
}

// The path as the file system stores it: the deepest existing ancestor under
// its stored names, then the names that do not exist yet as they will be
// reported once they do. Every spelling the file system resolves to one entry
// yields one text, so paths compare and reopen by it.
QString storedPath(const QString& path) {
  QString ancestor = path;
  while (!QFileInfo::exists(ancestor)) {
    if (QFileInfo(ancestor).isSymLink())
      throw Error("path_denied",
                  "Symbolic links are not allowed in worker paths.");
    const QString parent = QFileInfo(ancestor).absolutePath();
    if (parent == ancestor)
      throw Error("invalid_path", "Could not resolve the path.");
    ancestor = parent;
  }
  const QFileInfo existing(ancestor);
  QString canonical = existing.canonicalFilePath();
  if (existing.isSymLink())
    throw Error("path_denied",
                "Symbolic links are not allowed in worker paths.");
  canonical = storedSpelling(canonical);
  if (canonical != ancestor && !sameEntryRespelled(ancestor, canonical))
    throw Error("path_denied",
                "Name the path as it is stored: no symbolic link and no case "
                "variant of a name.");
#ifdef _WIN32
  // Windows names are UTF-16, as QString holds them; QFile's name encoding is
  // the ANSI code page there, which turns every other character into '?'.
  const QString absent = path.mid(ancestor.size());
#else
  const QString absent =
      QFile::decodeName(QFile::encodeName(path.mid(ancestor.size())));
#endif
  return QDir::cleanPath(canonical + '/' + absent);
}

bool isColumnFx(TXsheet& sheet, TFx* value) {
  for (int index = 0; index < sheet.getColumnCount(); ++index) {
    TXshColumn* column = sheet.getColumn(index);
    if (column && column->getFx() == value) return true;
  }
  return false;
}

template <typename T>
QString registerHandle(QHash<QString, T*>& handles, HandleIndex<T>& index,
                       T* value, const QString& kind) {
  if (!value)
    throw Error("invalid_handle", "Cannot register an empty native object.");
  if (!handles.isSharedWith(index.seen)) {
    // The first handle in the table's order wins, as a scan of it would find.
    index.ids.clear();
    for (auto it = handles.constBegin(); it != handles.constEnd(); ++it)
      if (!index.ids.contains(it.value()))
        index.ids.insert(it.value(), it.key());
    index.seen = handles;
  }
  const auto found = index.ids.constFind(value);
  if (found != index.ids.constEnd()) return found.value();
  const QString id = opaqueId(kind);
  // Released first, so that the insertion does not copy the shared table.
  index.seen = QHash<QString, T*>();
  handles.insert(id, value);
  index.ids.insert(value, id);
  index.seen = handles;
  return id;
}

template <typename T>
T* findHandle(const QHash<QString, T*>& handles, const QString& id) {
  auto found = handles.constFind(id);
  if (found == handles.constEnd())
    throw Error("invalid_handle",
                "The object handle is unknown or has expired.");
  return found.value();
}

void createDirectory(const QString& path) {
  if (!QDir().mkpath(path))
    throw Error("io_error", "Could not create a private worker directory.");
}

}  // namespace

bool overWindowsPathLength(const QString& absolute) {
#ifdef _WIN32
  return absolute.size() > MaxWindowsPathUnits;
#else
  Q_UNUSED(absolute);
  return false;
#endif
}

void requireOpenableLength(const QString& absolute) {
  if (overWindowsPathLength(absolute))
    throw Error("path_denied",
                "The path is longer than Windows opens (259 characters).",
                {{"reason", "length"}});
}

Document::Document(std::unique_ptr<ToonzScene> ownedScene)
    : id(opaqueId("document")), scene(std::move(ownedScene)) {
  initializeAutomationPaths(*this);
}

Document::Document(std::unique_ptr<ToonzScene> ownedScene, QString documentId,
                   std::shared_ptr<ReadOnlyScene> source)
    : id(std::move(documentId))
    , scene(std::move(ownedScene))
    , readOnly(std::move(source)) {}

Document::~Document() = default;

QString Document::revisionText() const { return QString::number(revision); }

QString Document::idForLevel(TXshLevel* value) {
  return registerHandle(levels, levelIndex, value, "level");
}

QString Document::idForColumn(TXshColumn* value) {
  return registerHandle(columns, columnIndex, value, "column");
}

QString Document::idForFx(TFx* value) {
  return registerHandle(effects, effectIndex, value, "fx");
}

QString Document::idForObject(TStageObject* value) {
  return registerHandle(objects, objectIndex, value, "object");
}

QVector<TXshLevel*> distinctLevels(const TLevelSet* set) {
  QVector<TXshLevel*> levels;
  QSet<TXshLevel*> seen;
  for (int index = 0; index < set->getLevelCount(); ++index) {
    TXshLevel* level = set->getLevel(index);
    if (seen.contains(level)) continue;
    seen.insert(level);
    levels.push_back(level);
  }
  return levels;
}

QJsonObject boundedNameSchema(int maxCharacters, bool noControls) {
  return {
      {"type", "string"},
      {"minLength", 1},
      {"maxLength", maxCharacters},
      {"pattern", noControls ? "^[^\\x00-\\x1f\\x7f-\\x9f]+$" : "^[^\\x00]+$"}};
}

TXshLevel* Document::level(const QString& handle) const {
  TXshLevel* value     = findHandle(levels, handle);
  const TLevelSet* set = scene->getLevelSet();
  for (int index = 0; index < set->getLevelCount(); ++index)
    if (set->getLevel(index) == value) return value;
  throw Error("invalid_handle", "The level is no longer in this document.");
}

TXshColumn* Document::column(const QString& handle) const {
  TXshColumn* value = findHandle(columns, handle);
  TXsheet* sheet    = scene->getXsheet();
  for (int index = 0; index < sheet->getColumnCount(); ++index)
    if (sheet->getColumn(index) == value) return value;
  throw Error("invalid_handle", "The column is no longer in this document.");
}

TFx* Document::fx(const QString& handle) const {
  TFx* value     = findHandle(effects, handle);
  TXsheet* sheet = scene->getXsheet();
  FxDag* dag     = sheet->getFxDag();
  if (dag->getXsheetFx() == value) return value;
  for (int index = 0; index < dag->getOutputFxCount(); ++index)
    if (dag->getOutputFx(index) == value) return value;
  if (isColumnFx(*sheet, value)) return value;
  std::vector<TFx*> current;
  dag->getFxs(current);
  for (TFx* fx : current)
    if (fx == value) return value;
  throw Error("invalid_handle", "The effect is no longer in this document.");
}

TStageObject* Document::object(const QString& handle) const {
  TStageObject* value    = findHandle(objects, handle);
  TStageObjectTree* tree = scene->getXsheet()->getStageObjectTree();
  for (int index = 0; index < tree->getStageObjectCount(); ++index)
    if (tree->getStageObject(index) == value) return value;
  throw Error("invalid_handle",
              "The stage object is no longer in this document.");
}

Context::Context(QString workspacePath, QStringList inputRoots,
                 bool helpersContained, QString privateRoot)
    : m_workspace(canonicalDirectory(workspacePath))
    , m_privateRoot(privateRoot.isEmpty() ? m_workspace
                                          : canonicalDirectory(privateRoot))
    , m_project(std::make_shared<TProject>())
    , m_helpersContained(helpersContained) {
  for (const QString& root : inputRoots)
    m_inputRoots.append(canonicalDirectory(root));
  // A private root is this process's own runtime, which holds one project:
  // a fixed name keeps the paths below it short (a helper's project lies
  // three private folders below the workspace). A context without one keeps
  // its project in the workspace, beside other processes', under its own id.
  const QString projectDirectory = resolvePath(
      privateDirectory(privateRoot.isEmpty() ? opaqueId("project")
                                             : QString("project")),
      true);
  createDirectory(projectDirectory);
  const std::vector<std::string> folders = {
      TProject::Inputs,  TProject::Drawings, TProject::Scenes,
      TProject::Extras,  TProject::Outputs,  TProject::Scripts,
      TProject::Palettes};
  for (const std::string& folder : folders) {
    const QString path =
        QDir(projectDirectory).filePath(QString::fromStdString(folder));
    createDirectory(path);
    m_project->setFolder(folder, TFilePath(path.toStdWString()));
  }
  const TFilePath projectPath(
      QDir(projectDirectory).filePath("automation_otprj.xml").toStdWString());
  FilePathProperties* pathProperties = m_project->getFilePathProperties();
  pathProperties->setUseStandard(false);
  pathProperties->setAcceptNonAlphabetSuffix(false);
  pathProperties->setLetterCountForSuffix(8);
  pathProperties->setNoSeparatorFormatAllowed(false);
  TFilePath::setFilePathProperties(false, false, 8, false);
  if (!m_project->save(projectPath)) {
    // Say why: a helper reports only this message on its standard error.
    const QString path = QString::fromStdWString(projectPath.getWideString());
    QFile probe(path);
    const QString reason = probe.open(QIODevice::WriteOnly)
                               ? QString("the file opens for Qt")
                               : probe.errorString().left(200);
    throw Error("io_error",
                QString("Could not write the private worker project (%1; "
                        "the path is %2 characters).")
                    .arg(reason)
                    .arg(path.size()),
                {{"path_units", path.size()}});
  }
  TProjectManager::instance()->setCurrentProjectPath(projectPath);
  TProjectManager::instance()->getCurrentProject();
}

Context::Context(Scratch, const QString& directory)
    : m_workspace(canonicalDirectory(directory))
    , m_privateRoot(m_workspace)
    , m_project(std::make_shared<TProject>())
    , m_helpersContained(false) {}

Context::~Context() = default;

// Why an id names no document here: issued by another worker of the
// workspace (alive or not), or never issued.
QJsonObject Context::missingDocument(const QString& id) const {
  static const QRegularExpression issued(
      "^document_([0-9a-f]{8})_[0-9a-f-]{36}$");
  const QRegularExpressionMatch match = issued.match(id);
  const QString prefix = match.hasMatch() ? match.captured(1) : QString();
  if (prefix.isEmpty() || workerInstance.startsWith(prefix))
    return {{"document_id", id}, {"reason", "not_issued"}};
  QJsonObject details{{"document_id", id},
                      {"reason", "other_worker"},
                      {"worker_instance_id", prefix},
                      {"worker_alive", QJsonValue()}};
  const QString writer =
      journal ? journal->writerWithPrefix(prefix) : QString();
  if (!writer.isEmpty()) {
    details.insert("worker_instance_id", writer);
    details.insert("worker_alive", journal->writerAlive(writer));
  }
  return details;
}

Document& Context::document(const QString& id) {
  auto found = m_documents.find(id);
  if (found == m_documents.end())
    throw Error("document_not_found",
                "The document handle is unknown or has expired.",
                missingDocument(id));
  return *found->second;
}

void Context::requireDocumentCapacity() const {
  if (m_documents.size() >= 32)
    throw Error("resource_limit",
                "Close a document before creating another (limit: 32).");
}

Document& Context::addDocument(std::unique_ptr<ToonzScene> scene) {
  if (!scene)
    throw Error("invalid_document", "Cannot register an empty scene.");
  requireDocumentCapacity();
  scene->setProject(m_project);
  auto document = std::make_unique<Document>(std::move(scene));
  // Ids name the worker that issued them, so an earlier worker's id is told
  // apart from one that was never issued.
  if (!workerInstance.isEmpty())
    document->id = "document_" + workerInstance.left(8) + "_" +
                   QUuid::createUuid().toString(QUuid::WithoutBraces);
  const QString id = document->id;
  auto inserted    = m_documents.emplace(id, std::move(document));
  return *inserted.first->second;
}

Document& Context::addReadOnlyDocument(std::unique_ptr<ToonzScene> scene,
                                       const QString& id,
                                       std::shared_ptr<ReadOnlyScene> source) {
  if (!scene || !source)
    throw Error("invalid_document", "Cannot register an empty scene.");
  if (m_documents.size() >= 32)
    throw Error("resource_limit",
                "Close a document before creating another (limit: 32).",
                {{"limit", "documents"}});
  if (m_documents.count(id))
    throw Error("internal_error", "The read-only document id is in use.");
  auto document =
      std::make_unique<Document>(std::move(scene), id, std::move(source));
  auto inserted = m_documents.emplace(id, std::move(document));
  return *inserted.first->second;
}

// Level and sound files the worker wrote for a document are named by a
// UUID inside its private directories; they end with the document.
void Context::removePrivateFiles(Document& document) const {
  TLevelSet* cast = document.scene->getLevelSet();
  for (int index = 0; index < cast->getLevelCount(); ++index) {
    const QFileInfo file(QString::fromStdWString(
        cast->getLevel(index)->getPath().getWideString()));
    const QString name = file.fileName();
    for (const QString& kind : {QString("levels"), QString("sounds")}) {
      if (name.size() < 36 || file.absolutePath() != privateDirectory(kind))
        continue;
      const QDir directory(file.absolutePath());
      for (const QString& entry :
           directory.entryList({name.left(36) + "*"}, QDir::Files))
        QFile::remove(directory.filePath(entry));
    }
  }
}

void Context::removeDocument(const QString& id) {
  const auto found = m_documents.find(id);
  if (found == m_documents.end())
    throw Error("document_not_found",
                "The document handle is unknown or has expired.");
  if (!found->second->readOnly) removePrivateFiles(*found->second);
  const QStringList copies = found->second->privateCopies;
  m_documents.erase(found);
  for (const QString& copy : copies) removeApprovedTree(copy);
}

QJsonArray Context::documents() const {
  QJsonArray result;
  for (const auto& entry : m_documents)
    result.append(QJsonObject{
        {"document_id", entry.first},
        {"revision", entry.second->revisionText()},
        {"access", entry.second->readOnly ? "read_only" : "editable"}});
  return result;
}

std::shared_ptr<TProject> Context::project() const { return m_project; }
QString Context::workspace() const { return m_workspace; }
QString Context::privateDirectory(const QString& name) const {
  return QDir(m_privateRoot).filePath(name);
}
QStringList Context::inputRoots() const { return m_inputRoots; }
void Context::requireDeferredCapacity() const {
  if (deferredWrites < MaximumDeferredWrites) return;
  throw Error("resource_limit",
              "The worker already runs its maximum of publications in the "
              "background; wait for one to be answered.",
              {{"limit", "deferred_writes"},
               {"maximum", MaximumDeferredWrites}});
}

void Context::markMutationStarted() { m_mutationStarted = true; }
void Context::resetMutationStarted() {
  m_mutationStarted = false;
  m_failureRecorded = false;
}
bool Context::mutationStarted() const { return m_mutationStarted; }
void Context::markFailureRecorded() { m_failureRecorded = true; }
bool Context::failureRecorded() const { return m_failureRecorded; }
bool Context::helpersContained() const { return m_helpersContained; }

QString Context::resolvePath(const QString& path, bool write) const {
  const QString normalized = normalizedWorkerPath(path);
  const QString absolute =
      QDir::cleanPath(QDir(m_workspace).absoluteFilePath(normalized));
  // The workspace journal (.groundzero) and the worker's other stores
  // (.groundzero-resources, ...) are written only by the worker itself.
  const QString reserved = QDir(m_workspace).filePath(".groundzero");
  const auto refuseReserved = [&reserved](const QString& candidate) {
    if (candidate.compare(reserved, Qt::CaseInsensitive) == 0 ||
        candidate.startsWith(reserved + '/', Qt::CaseInsensitive) ||
        candidate.startsWith(reserved + '-', Qt::CaseInsensitive))
      throw Error("path_denied",
                  "Paths under .groundzero and .groundzero- names in the "
                  "workspace are reserved for the worker's own stores.",
                  {{"reason", "reserved"}});
  };
  refuseReserved(absolute);
  QStringList roots{m_workspace};
  if (!write) roots.append(m_inputRoots);
  if (!composedBeneathRoot(absolute, roots))
    throw Error("path_denied", "The path is outside the allowed roots.");
#ifdef _WIN32
  requireWindowsPath(absolute);
#endif
  const QString stored = storedPath(absolute);
  refuseReserved(stored);
  if (!allowedPath(stored, roots))
    throw Error("path_denied", "The path is outside the allowed roots.");
#ifdef BUILD_UI_PORT_TESTS
  firePathSwap("validated", stored);
#endif
  return stored;
}

QJsonObject operation(const QString& name, const QString& description,
                      QJsonObject properties, QJsonArray required,
                      bool writes) {
  if (writes) {
    properties.insert("operation_id",
                      QJsonObject{{"type", "string"}, {"maxLength", 128}});
    if (!required.contains("operation_id")) required.append("operation_id");
    if (properties.contains("document_id")) {
      properties.insert("expected_revision", QJsonObject{{"type", "string"}});
      if (!required.contains("expected_revision"))
        required.append("expected_revision");
    }
  }
  return {{"name", name},
          {"description", description},
          {"inputSchema", QJsonObject{{"type", "object"},
                                      {"properties", properties},
                                      {"required", required},
                                      {"additionalProperties", false}}},
          {"annotations", QJsonObject{{"readOnlyHint", !writes},
                                      {"destructiveHint", writes},
                                      {"idempotentHint", true}}}};
}

QString requiredString(const QJsonObject& params, const QString& name) {
  const QJsonValue value = params.value(name);
  if (!value.isString() || value.toString().isEmpty())
    throw Error("invalid_params", "Expected a nonempty string: " + name);
  return value.toString();
}

int integerParam(const QJsonObject& params, const QString& name, int minimum,
                 int maximum, int fallback) {
  const QJsonValue value = params.value(name);
  if (value.isUndefined()) return fallback;
  const double number =
      value.toDouble(std::numeric_limits<double>::quiet_NaN());
  if (!std::isfinite(number) || std::floor(number) != number ||
      number < minimum || number > maximum)
    throw Error("invalid_params",
                "Expected an integer in the supported range: " + name);
  return static_cast<int>(number);
}

}  // namespace GroundzeroAutomation
