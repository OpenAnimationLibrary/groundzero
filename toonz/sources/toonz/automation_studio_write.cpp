#include "automation_drawing_common.h"
#include "automation_journal.h"
#include "automation_palette_links.h"
#include "automation_process.h"
#include "automation_shared.h"
#include "automation_shared_parse.h"
#include "automation_studio_write.h"

#include "tcolorstyles.h"
#include "texception.h"
#include "tpalette.h"
#include "tsimplecolorstyles.h"
#include "toonz/studiopalette.h"
#include "toonz/txshlevel.h"
#include "toonz/txshsimplelevel.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QSet>
#include <QSysInfo>
#include <QTemporaryDir>

#include <algorithm>
#include <typeinfo>

namespace GroundzeroAutomation {
using namespace DrawingCommon;
namespace {

constexpr qint64 PaletteBytes     = 4 * 1024 * 1024;
constexpr qint64 PliBytes         = 64LL * 1024 * 1024;
constexpr int SuffixAttempts      = 1000;
constexpr int ConsumerRows        = 512;
constexpr int ConsumerStyles      = 128;
constexpr int ScanEntries         = 20000;
constexpr int ScanDepth           = 16;
constexpr int ScanFiles           = 8192;
constexpr qint64 ScanFileBytes    = 4 * 1024 * 1024;
constexpr qint64 ScanBytes        = 256LL * 1024 * 1024;
constexpr qint64 ScanMilliseconds = 30000;
const QString LockName            = ".groundzero.lock";

}  // namespace

QString paletteRoleOf(const QJsonObject& params, const QString& key) {
  const QString role = params.value(key).toString();
  if (role != "studio_palettes" && role != "project_palettes")
    throw Error("invalid_params",
                "root must be studio_palettes or project_palettes.");
  return role;
}

namespace {

// The canonical root of a role this worker may write.
}  // namespace

QString writableSharedRoot(const Context& context, const QString& role) {
  const QString root = sharedRootPath(context, role);
  if (!context.sharedRoots.value(role).writable)
    throw Error("path_denied",
                "This shared root is read-only for this worker; start it with "
                "--shared-write " +
                    role + " to write there.",
                {{"root", role}, {"reason", "write_not_granted"}});
  if (!QFileInfo(root).isWritable())
    throw Error("read_only", "The file system refuses writes to this root.",
                {{"root", role}});
  return root;
}

QString sharedFolderPath(const QString& root, const QString& folder) {
  const QString path = resolveSharedPath(root, sharedSegments(folder, true));
  if (!QFileInfo(path).isDir())
    throw Error("not_found", "The studio palette folder does not exist.");
  return path;
}

namespace {

QString joined(const QString& folder, const QString& name) {
  return folder.isEmpty() ? name : folder + '/' + name;
}

// ---------------------------------------------------------------------------
// The cross-worker lock of a writable root (D-LP-4, D-LP-11)

QByteArray lockHolder(const Context& context) {
  const QString operation = QString::fromLatin1(
      QCryptographicHash::hash(context.writeOperation.toUtf8(),
                               QCryptographicHash::Sha256)
          .toHex()
          .left(16));
  return QJsonDocument(
             QJsonObject{{"host", QSysInfo::machineHostName()},
                         {"pid", double(QCoreApplication::applicationPid())},
                         {"worker", context.workerInstance},
                         {"operation", operation},
                         {"since", QDateTime::currentDateTimeUtc().toString(
                                       Qt::ISODate)}})
      .toJson(QJsonDocument::Compact);
}

QJsonObject readLockHolder(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return {};
  return QJsonDocument::fromJson(file.read(4096)).object();
}

// D-LP-11: only a lock of this host whose process is gone is reclaimed.
bool staleLock(const QJsonObject& holder) {
  return holder.value("host").toString() == QSysInfo::machineHostName() &&
         holder.value("pid").isDouble() &&
         !automationProcessAlive(qint64(holder.value("pid").toDouble()));
}

}  // namespace

SharedRootLock::SharedRootLock(const Context& context, const QString& root,
                               const QString& role)
    : m_path(QDir(root).filePath(LockName)) {
  const QByteArray holder = lockHolder(context);
  if (create(holder)) return;
  const QJsonObject current = readLockHolder(m_path);
  if (staleLock(current) && QFile::remove(m_path) && create(holder)) return;
  throw Error("locked",
              "Another GroundZero worker holds this shared root's lock.",
              {{"kind", "shared_lock"},
               {"root", role},
               {"lock", LockName},
               {"holder", current}});
}

SharedRootLock::~SharedRootLock() {
  if (m_held) QFile::remove(m_path);
}

bool SharedRootLock::create(const QByteArray& holder) {
  QFile file(m_path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return false;
  m_held = true;
  if (file.write(holder) != holder.size() || !file.flush())
    throw Error("io_error", "Cannot write the shared root's lock.");
  return true;
}

namespace {

// ---------------------------------------------------------------------------
// Names in a folder

}  // namespace

QSet<QString> sharedFolderNames(const QString& directory) {
  QSet<QString> names;
  for (const EntryInfo& entry : readSharedFolder(directory).entries)
    names.insert(foldedName(entry.fileName()));
  return names;
}

namespace {

// The native makeUniqueName rule: trailing digits count up, from 2 when the
// name has none (studiopalette.cpp makeUniqueName), bounded.
QString freeStem(const QSet<QString>& taken, const QString& stem,
                 const QString& extension, const QString& onCollision) {
  if (!taken.contains(foldedName(stem + extension))) return stem;
  if (onCollision != "suffix")
    throw Error("already_exists", "A file or folder of this name exists.",
                {{"name", stem + extension}});
  int digits = 0;
  while (digits < stem.size() && stem[stem.size() - 1 - digits].isDigit())
    ++digits;
  QString base = stem;
  qint64 index = 2;
  if (digits > 0 && digits < stem.size() && digits < 18) {
    base  = stem.left(stem.size() - digits);
    index = stem.right(digits).toLongLong() + 1;
  }
  for (int attempt = 0; attempt < SuffixAttempts; ++attempt, ++index) {
    const QString candidate = base + QString::number(index);
    if (!safeSharedName(candidate + extension)) break;
    if (!taken.contains(foldedName(candidate + extension))) return candidate;
  }
  throw Error("resource_limit", "No free suffixed name within 1000 attempts.",
              {{"name", stem + extension}});
}

QString requiredName(const QJsonObject& params) {
  const QString name = requiredString(params, "name");
  if (!safeSharedName(name) || !safeSharedName(name + ".tpl"))
    throw Error("invalid_path",
                "name needs 1-116 NFC characters without / \\ : * ? \" < > | "
                "or controls and no leading or trailing dot or space.");
  return name;
}

// ---------------------------------------------------------------------------
// Writing a new studio palette

// D-LP-7: the native id shape from a strong random source.
QString mintPaletteId() {
  QString digits;
  for (int index = 0; index < 19; ++index)
    digits += QChar('0' + int(QRandomGenerator::system()->bounded(10)));
  return QString::number(QDateTime::currentSecsSinceEpoch()) + '_' + digits;
}

// D-LP-3: every style becomes a source style of the new id; any other link
// is dropped and reported.
}  // namespace

QJsonArray rebindStudioPalette(TPalette& palette, const QString& paletteId) {
  QJsonArray dropped;
  for (int id = 0; id < palette.getStyleCount(); ++id) {
    TColorStyle* style   = palette.getStyle(id);
    const QString global = QString::fromStdWString(style->getGlobalName());
    const QString own    = '-' + paletteId + '-' + QString::number(id);
    if (!global.isEmpty())
      dropped.append(QJsonObject{{"style_id", id}, {"global_name", global}});
    style->setGlobalName(own.toStdWString());
    style->setOriginalName(L"");
    style->setIsEditedFlag(false);
  }
  palette.setGlobalName(paletteId.toStdWString());
  return dropped;
}

namespace {

QJsonObject expectedSummary(TPalette& palette) {
  QJsonArray styles;
  for (int id = 0; id < palette.getStyleCount(); ++id) {
    const TColorStyle* style = palette.getStyle(id);
    styles.append(QJsonObject{
        {"name", QString::fromStdWString(style->getName())},
        {"global_name", QString::fromStdWString(style->getGlobalName())},
        {"color", colorJson(style->getMainColor())},
        {"page_index", palette.getStylePage(id)
                           ? QJsonValue(palette.getStylePage(id)->getIndex())
                           : QJsonValue()}});
  }
  return {{"global_name", QString::fromStdWString(palette.getGlobalName())},
          {"styles", styles}};
}

QJsonObject reloadedSummary(const QJsonObject& summary) {
  QJsonArray styles;
  for (const QJsonValue& value : summary.value("styles").toArray()) {
    const QJsonObject style = value.toObject();
    styles.append(QJsonObject{{"name", style.value("name")},
                              {"global_name", style.value("global_name")},
                              {"color", style.value("color")},
                              {"page_index", style.value("page_index")}});
  }
  return {{"global_name", summary.value("global_name")}, {"styles", styles}};
}

// Move a staged file to a name that does not exist, never replacing one: the
// shared roots are outside the workspace journal, so the caller reconciles a
// crash by the name (on_collision reject) and the file revision.
void publishNewFile(Context& context, const QString& staged,
                    const QString& target) {
  if (!flushTree(staged))
    throw Error("io_error",
                "Cannot flush the staged file; nothing was written.",
                {{"stage", "flush"}});
  context.markMutationStarted();
  // Test-only (--test-write-fault studio:publish): the publish fails before
  // the staged file moves.
  if (writeFaultFires(context, "studio:publish"))
    throw Error("io_error", "Cannot publish the staged file.",
                {{"stage", "publish"}, {"published", false}});
  bool flushed = true;
  switch (publishApproved(staged, target, &flushed)) {
  case PublishResult::Published:
    break;
  case PublishResult::Exists:
    throw Error("already_exists", "The name appeared during the commit.",
                {{"stage", "publish"}, {"published", false}});
  case PublishResult::Unsupported:
    throw Error("io_error",
                "This file system cannot create a name exclusively; nothing "
                "was written.",
                {{"stage", "publish"},
                 {"reason", "exclusive_publication_unavailable"},
                 {"published", false}});
  case PublishResult::Failed:
    throw Error("io_error", "Cannot publish the staged file.",
                {{"stage", "publish"}, {"published", false}});
  }
  if (!flushed)
    throw Error("io_error",
                "The file was published but its folder could not be flushed.",
                {{"stage", "flush"}, {"published", true}});
}

struct Written final {
  QString path;
  QString revision;
};

// Serialize the palette natively into a staging folder beside the target,
// reload the staged bytes in the parse helper and compare, then publish the
// file under a name that did not exist, holding the root's lock.
Written writeNewPalette(Context& context, const QString& role,
                        const QString& folder, const QString& stem,
                        const QString& onCollision, TPalette& palette) {
  const QString root      = writableSharedRoot(context, role);
  const QString directory = sharedFolderPath(root, folder);
  if (sharedSegments(folder, true).size() + 1 > 16)
    throw Error("invalid_path", "Shared paths have at most 16 segments.");
  QTemporaryDir stage(QDir(directory).filePath(".gz-stage-XXXXXX"));
  if (!stage.isValid())
    throw Error("io_error",
                "Cannot create a staging folder beside the target.");
  recordSharedStage(context, role, root, stage.path());
  const QString staged = stage.filePath("palette.tpl");
  writeStudioPaletteFile(staged, palette);
  const SharedFile bytes     = readSharedFile(staged, PaletteBytes);
  const QJsonObject reloaded = parseSharedFile(
      context, "studio_palette", bytes.bytes, "unsupported_palette");
  if (reloadedSummary(reloaded) != expectedSummary(palette))
    throw Error("io_error",
                "The staged palette did not reload as written; nothing was "
                "published.",
                {{"stage", "verify"}});
  SharedRootLock lock(context, root, role);
  const QString name =
      freeStem(sharedFolderNames(directory), stem, ".tpl", onCollision) +
      ".tpl";
  const QString target = QDir(directory).filePath(name);
  recordSharedIntent(
      context, role, root,
      {sharedIntentFile(joined(folder, name), QJsonValue(), bytes.revision)},
      {});
  publishNewFile(context, staged, target);
  if (hashSharedFile(target, PaletteBytes).revision != bytes.revision)
    throw Error("io_error", "The published palette changed during the commit.",
                {{"stage", "verify"}, {"path", joined(folder, name)}});
  return {joined(folder, name), bytes.revision};
}

QJsonObject createdEffects(const QString& role, const Written& written) {
  return {{"document", QJsonValue()},
          {"shared_files",
           QJsonArray{QJsonObject{{"root", role},
                                  {"path", written.path},
                                  {"action", "created"},
                                  {"previous_file_revision", QJsonValue()},
                                  {"file_revision", written.revision},
                                  {"destination", QJsonValue()}}}},
          {"recovery", QJsonArray()},
          {"native_undo", "none"}};
}

}  // namespace

void requirePublishablePalette(TPalette& palette) {
  if (palette.isAnimated())
    throw Error("unsupported_palette",
                "Animated palettes are not published as studio palettes.",
                {{"reason", "animated"}});
  if (palette.isCleanupPalette())
    throw Error("unsupported_palette", "Cleanup palettes are not published.",
                {{"reason", "cleanup_palette"}});
  for (int id = 0; id < palette.getStyleCount(); ++id) {
    const TColorStyle* style = palette.getStyle(id);
    if (typeid(*style) != typeid(TSolidColorStyle))
      throw Error("unsupported_palette",
                  "Only palettes of native solid styles are published.",
                  {{"reason", "not_solid"}, {"style_id", id}});
  }
}

namespace {

QJsonObject publishPalette(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  TPalette* source   = paletteFor(simpleLevel(document, params));
  const QString role = paletteRoleOf(params);
  const QString stem = requiredName(params);
  TPaletteP palette(source->clone());
  palette->setIsLocked(false);
  requirePublishablePalette(*palette);
  const QString paletteId  = mintPaletteId();
  const QJsonArray dropped = rebindStudioPalette(*palette, paletteId);
  const Written written =
      writeNewPalette(context, role, params.value("folder").toString(), stem,
                      requiredString(params, "on_collision"), *palette);
  return {{"root", role},
          {"path", written.path},
          {"palette_id", paletteId},
          {"file_revision", written.revision},
          {"style_count", palette->getStyleCount()},
          {"dropped_links", dropped},
          {"effects", createdEffects(role, written)}};
}

QJsonObject importPalette(Context& context, const QJsonObject& params) {
  const QString sourcePath =
      context.resolvePath(requiredString(params, "source_path"), false);
  if (!QFileInfo::exists(sourcePath))
    throw Error("not_found", "The source palette file does not exist.");
  const QString format = QFileInfo(sourcePath).suffix().toLower();
  if (format != "tpl" && format != "pli")
    throw Error("unsupported_palette",
                "Import reads a .tpl palette or a vector .pli level.",
                {{"reason", "format"}});
  const QString role = paletteRoleOf(params);
  const QString stem = requiredName(params);
  const SharedFile file =
      readSharedFile(sourcePath, format == "tpl" ? PaletteBytes : PliBytes);
  const QJsonObject summary = parseSharedFile(
      context, format == "tpl" ? "studio_palette" : "pli_palette", file.bytes,
      "unsupported_palette");
  if (summary.value("cleanup_palette").toBool() ||
      summary.value("animated").toBool())
    throw Error(
        "unsupported_palette",
        "Cleanup and animated palettes are not imported.",
        {{"reason", summary.value("animated").toBool() ? "animated"
                                                       : "cleanup_palette"}});
  requireSourceStyles(summary.value("styles").toArray(), "none");
  TPaletteP palette        = rebuildStudioPalette(summary, stem);
  const QString paletteId  = mintPaletteId();
  const QJsonArray dropped = rebindStudioPalette(*palette, paletteId);
  const Written written =
      writeNewPalette(context, role, params.value("folder").toString(), stem,
                      requiredString(params, "on_collision"), *palette);
  return {{"source", QJsonObject{{"path", sourcePath},
                                 {"format", format},
                                 {"file_revision", file.revision}}},
          {"root", role},
          {"path", written.path},
          {"palette_id", paletteId},
          {"file_revision", written.revision},
          {"style_count", palette->getStyleCount()},
          {"dropped_links", dropped},
          {"effects", createdEffects(role, written)}};
}

QJsonObject createFolder(Context& context, const QJsonObject& params) {
  const QString role   = paletteRoleOf(params);
  const QString parent = params.value("parent").toString();
  const QString name   = requiredString(params, "name");
  if (!safeSharedName(name))
    throw Error("invalid_path",
                "The folder name breaks the shared naming rules.");
  if (sharedSegments(parent, true).size() + 1 > 16)
    throw Error("invalid_path", "Shared paths have at most 16 segments.");
  const QString root      = writableSharedRoot(context, role);
  const QString directory = sharedFolderPath(root, parent);
  const QString path      = joined(parent, name);
  const QString target    = QDir(directory).filePath(name);
  QJsonObject result{{"root", role}, {"path", path}, {"created", false}};
  const QFileInfo existing(target);
  // On a case-folding file system a twin spelt in another case answers to the
  // name as well, and Windows' canonical path keeps the case it was asked in:
  // only an entry spelt exactly so makes the repeat a no-op.
  const auto spelt = [&]() {
    for (const EntryInfo& entry : readSharedFolder(directory).entries)
      if (entry.fileName() == name) return true;
    return false;
  };
  if (existing.exists() && existing.isDir() && !existing.isSymLink() &&
      existing.canonicalFilePath() == target && spelt()) {
    result.insert("effects", QJsonObject{{"document", QJsonValue()},
                                         {"shared_files", QJsonArray()},
                                         {"recovery", QJsonArray()},
                                         {"native_undo", "none"}});
    return result;
  }
  SharedRootLock lock(context, root, role);
  if (sharedFolderNames(directory).contains(foldedName(name)))
    throw Error("already_exists",
                "A file, link or case-folded twin of this name exists.",
                {{"path", path}});
  recordSharedIntent(
      context, role, root,
      {sharedIntentFile(path, QJsonValue(), emptyFolderRevision())}, {});
  context.markMutationStarted();
  if (!QDir(directory).mkdir(name))
    throw Error("io_error", "Cannot create the folder.", {{"path", path}});
  flushDirectory(directory);
  result.insert("created", true);
  result.insert(
      "effects",
      QJsonObject{{"document", QJsonValue()},
                  {"shared_files", QJsonArray{QJsonObject{
                                       {"root", role},
                                       {"path", path},
                                       {"action", "directory_created"},
                                       {"previous_file_revision", QJsonValue()},
                                       {"file_revision", QJsonValue()},
                                       {"destination", QJsonValue()}}}},
                  {"recovery", QJsonArray()},
                  {"native_undo", "none"}});
  return result;
}

// ---------------------------------------------------------------------------
// shared.consumers

struct ConsumerScan final {
  QList<QByteArray> tokens;  // on, off (palette) or the item id (library)
  QString paletteId;
  QJsonArray files;
  QSet<QString> reasons;
  int directories = 0, read = 0, entries = 0;
  qint64 bytes = 0;
  QElapsedTimer timer;
  bool stopped = false;

  void stop(const QString& reason) {
    reasons.insert(reason);
    stopped = true;
  }
};

bool scannedFile(const QString& name, bool palette) {
  return palette ? name.endsWith(".tpl") : name.endsWith(".tnz");
}

void addFileRow(ConsumerScan& scan, const QString& scope, const QString& path,
                const QString& kind, const QString& relationship, int count) {
  if (count == 0) return;
  if (scan.files.size() == ConsumerRows) return scan.stop("row_limit");
  scan.files.append(QJsonObject{{"scope", scope},
                                {"path", path},
                                {"file_kind", kind},
                                {"relationship", relationship},
                                {"occurrences", std::min(count, 4096)}});
}

void scanFile(ConsumerScan& scan, const QString& scope, const EntryInfo& info,
              const QString& path) {
  if (info.size() > ScanFileBytes) {
    scan.reasons.insert("oversized_files");
    return;
  }
  if (scan.read == ScanFiles) return scan.stop("file_limit");
  if (scan.bytes + info.size() > ScanBytes) return scan.stop("byte_limit");
  ++scan.read;
  scan.bytes += info.size();
  QByteArray bytes;
  try {
    bytes = readSharedFile(info.absoluteFilePath(), ScanFileBytes).bytes;
  } catch (const Error&) {
    scan.reasons.insert("unreadable_entries");
    return;
  }
  if (scan.paletteId.isEmpty()) {
    if (bytes.contains("libraryOrigin"))
      addFileRow(scan, scope, path, "scene", "library_origin_recorded",
                 int(bytes.count(scan.tokens[0])));
    return;
  }
  const bool studio = bytes.left(4096).contains("<palette name=\"" +
                                                scan.paletteId.toUtf8() + '"');
  if (studio) return;  // the source palette itself
  const QString kind = bytes.left(4096).contains("<palette name=")
                           ? "studio_palette"
                           : "level_palette";
  addFileRow(scan, scope, path, kind, "link_on",
             int(bytes.count(scan.tokens[0])));
  addFileRow(scan, scope, path, kind, "link_off",
             int(bytes.count(scan.tokens[1])));
}

void scanTree(ConsumerScan& scan, const QString& scope, const QString& root) {
  QVector<QPair<QString, int>> pending{{QString(), 0}};
  while (!pending.isEmpty() && !scan.stopped) {
    const auto [relative, depth] = pending.takeLast();
    if (scan.timer.elapsed() > ScanMilliseconds) return scan.stop("time_limit");
    QVector<EntryInfo> listed;
    const QString directory = relative.isEmpty() ? root : root + '/' + relative;
    if (listApprovedDirectory(directory, listed, ScanEntries + 1) ==
        ListResult::Failed) {
      scan.reasons.insert("unreadable_entries");
      continue;
    }
    ++scan.directories;
    for (const EntryInfo& entry : listed) {
      if (scan.stopped) return;
      if (++scan.entries > ScanEntries) return scan.stop("entry_limit");
      const QString path = joined(relative, entry.fileName());
      if (entry.isSymLink()) {
        scan.reasons.insert("symlinks_skipped");
      } else if (entry.fileName().startsWith('.')) {
        continue;
      } else if (entry.isDir()) {
        if (depth + 1 >= ScanDepth)
          scan.reasons.insert("depth_limit");
        else
          pending.append({path, depth + 1});
      } else if (entry.isFile() &&
                 scannedFile(entry.fileName(), !scan.paletteId.isEmpty())) {
        scanFile(scan, scope, entry, path);
      }
    }
  }
}

QJsonArray documentRows(Context& context, const QString& paletteId) {
  QJsonArray rows;
  for (const QJsonValue& value : context.documents()) {
    Document& document =
        context.document(value.toObject().value("document_id").toString());
    for (auto it = document.levels.constBegin();
         it != document.levels.constEnd(); ++it) {
      TXshSimpleLevel* level = it.value()->getSimpleLevel();
      TPalette* palette      = level ? level->getPalette() : nullptr;
      if (!palette || paletteId.isEmpty()) continue;
      QJsonArray on, off;
      for (int id = 0; id < palette->getStyleCount(); ++id) {
        const QString global =
            QString::fromStdWString(palette->getStyle(id)->getGlobalName());
        if (global.size() > 1 && global.mid(1).startsWith(paletteId + '-'))
          (global[0] == '+' ? on : off).append(id);
      }
      for (const auto& [ids, relationship] :
           {std::pair<QJsonArray, QString>{on, "link_on"},
            std::pair<QJsonArray, QString>{off, "link_off"}}) {
        if (ids.isEmpty() || rows.size() == ConsumerRows) continue;
        QJsonArray first;
        for (int index = 0; index < std::min<int>(ids.size(), ConsumerStyles);
             ++index)
          first.append(ids[index]);
        rows.append(QJsonObject{{"document_id", document.id},
                                {"revision", document.revisionText()},
                                {"level_id", it.key()},
                                {"style_ids", first},
                                {"relationship", relationship}});
      }
    }
  }
  return rows;
}

}  // namespace

QJsonObject ConsumerSummary::completeness() const {
  return {{"status", "partial"},
          {"reasons", QJsonArray::fromStringList(reasons)},
          {"scanned", QJsonObject{{"directories", directories},
                                  {"files_read", filesRead},
                                  {"bytes_read", double(bytes)}}}};
}

ConsumerSummary scanConsumers(Context& context, const QJsonObject& target) {
  const QString kind = requiredString(target, "kind");
  const QString key  = kind == "studio_palette" ? "palette_id" : "item_id";
  if (target.size() != 2 || !target.contains(key))
    throw Error("invalid_params",
                "target takes kind and exactly the id its kind names: "
                "palette_id for studio_palette, item_id for library_item.");
  ConsumerScan scan;
  if (kind == "studio_palette") {
    scan.paletteId = requiredString(target, "palette_id");
    if (!validPaletteId(scan.paletteId))
      throw Error("invalid_params", "palette_id is not a native palette id.");
    scan.tokens = {"|+" + scan.paletteId.toUtf8() + '-',
                   "|-" + scan.paletteId.toUtf8() + '-'};
    scan.reasons.insert("pli_palettes_not_scanned");
  } else {
    scan.tokens = {requiredString(target, "item_id").toUtf8()};
  }
  scan.reasons.insert("unopened_scenes_outside_scanned_roots");
  scan.timer.start();
  bool anyRoot = false;
  for (auto it = context.sharedRoots.constBegin();
       it != context.sharedRoots.constEnd() && !scan.stopped; ++it) {
    if (!sharedRootAvailable(it.value().path)) {
      scan.reasons.insert("unreadable_entries");
      continue;
    }
    anyRoot = true;
    scanTree(scan, it.key(), it.value().path);
  }
  if (!anyRoot)
    throw Error("root_unavailable", "No shared root is configured.",
                {{"reason", "not_configured"}});
  scanTree(scan, "workspace", context.workspace());
  for (const QString& input : context.inputRoots())
    if (!scan.stopped) scanTree(scan, "input_root", input);
  ConsumerSummary summary;
  summary.openDocuments = documentRows(context, scan.paletteId);
  summary.files         = scan.files;
  summary.reasons       = scan.reasons.values();
  std::sort(summary.reasons.begin(), summary.reasons.end());
  summary.directories     = scan.directories;
  summary.filesRead       = scan.read;
  summary.bytes           = scan.bytes;
  const QByteArray digest = QCryptographicHash::hash(
      QJsonDocument(QJsonObject{{"target", target},
                                {"open_documents", summary.openDocuments},
                                {"files", summary.files}})
          .toJson(QJsonDocument::Compact),
      QCryptographicHash::Sha256);
  summary.digest = "consumers:" + QString::fromLatin1(digest.toHex());
  return summary;
}

namespace {

QJsonObject consumers(Context& context, const QJsonObject& params) {
  const QJsonObject target      = params.value("target").toObject();
  const ConsumerSummary summary = scanConsumers(context, target);
  return {{"target", target},
          {"consumers_digest", summary.digest},
          {"open_documents", summary.openDocuments},
          {"files", summary.files},
          {"completeness", summary.completeness()}};
}

// ---------------------------------------------------------------------------
// Descriptors

QJsonObject text(int minimum, int maximum) {
  return {{"type", "string"}, {"minLength", minimum}, {"maxLength", maximum}};
}

QJsonObject folderSchema() {
  const QString segment = sharedSegmentPattern();
  QJsonObject schema    = text(0, 1024);
  schema.insert("pattern", "^(?:" + segment + "(?:/" + segment + "){0,15})?$");
  return schema;
}

QJsonObject nameSchema(int maximum) {
  QJsonObject schema = text(1, maximum);
  schema.insert("pattern", "^" + sharedSegmentPattern() + "$");
  return schema;
}

QJsonObject consumerTarget() {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties",
           QJsonObject{
               {"kind", choice({"studio_palette", "library_item"})},
               {"palette_id", QJsonObject{{"type", "string"},
                                          {"minLength", 1},
                                          {"maxLength", 64},
                                          {"pattern", "^[0-9A-Za-z_]{1,64}$"}}},
               {"item_id",
                QJsonObject{{"type", "string"},
                            {"minLength", 1},
                            {"maxLength", 256},
                            {"pattern", "^[^\\x00-\\x1f\\x7f]{1,256}$"}}}}},
          {"required", QJsonArray{"kind"}}};
}

}  // namespace

void writeStudioPaletteFile(const QString& path, TPalette& palette) {
  try {
    StudioPalette::save(TFilePath(path.toStdWString()), &palette);
  } catch (const TException& error) {
    throw Error("io_error", "The native palette writer failed.",
                {{"native_message",
                  QString::fromStdWString(error.getMessage()).left(256)}});
  }
}

QJsonArray studioWriteOperations() {
  const QJsonObject role      = choice({"studio_palettes", "project_palettes"});
  const QJsonObject collision = choice({"reject", "suffix"});
  QJsonObject publish{{"document_id", text(1, 128)},
                      {"level_id", text(1, 128)},
                      {"root", role},
                      {"folder", folderSchema()},
                      {"name", nameSchema(116)},
                      {"on_collision", collision}};
  QJsonObject import{{"source_path", text(1, 4096)},
                     {"root", role},
                     {"folder", folderSchema()},
                     {"name", nameSchema(116)},
                     {"on_collision", collision}};
  QJsonObject folder{
      {"root", role}, {"parent", folderSchema()}, {"name", nameSchema(120)}};
  return {
      sharedDescriptor(
          "shared.consumers",
          "List known consumers of a studio palette or Library item id. "
          "List known consumers of a studio palette id or Library item id: "
          "open worker documents plus a bounded byte scan of the shared "
          "roots, workspace and input roots. Always partial: unopened scenes "
          "elsewhere stay unknown.",
          {{"target", consumerTarget()}}, {"target"}),
      operation(
          "studio_palette.publish",
          "Publish a level palette as a new studio palette file. "
          "Publish a level palette as a new studio palette file with a "
          "new palette id; every style becomes a source style of that "
          "id. Never overwrites; the document is read, not changed.",
          publish,
          {"document_id", "level_id", "root", "folder", "name", "on_collision"},
          true),
      operation("studio_palette.import",
                "Import a .tpl or .pli palette as a new studio palette file. "
                "Import a .tpl palette or a vector .pli level's palette from "
                "the workspace or an input root as a new studio palette with "
                "a new id and every style rebound to it. Solid styles only; "
                "never overwrites.",
                import,
                {"source_path", "root", "folder", "name", "on_collision"},
                true),
      operation("studio_palette.folder.create",
                "Create one studio palette folder. "
                "Create one studio-palette folder. An existing folder of the "
                "same name is a no-op; a file or case-folded twin is refused.",
                folder, {"root", "parent", "name"}, true)};
}

QJsonValue executeStudioWrite(Context& context, const QString& method,
                              const QJsonObject& params) {
  if (method == "shared.consumers") return consumers(context, params);
  if (method == "studio_palette.publish")
    return publishPalette(context, params);
  if (method == "studio_palette.import") return importPalette(context, params);
  if (method == "studio_palette.folder.create")
    return createFolder(context, params);
  throw Error("method_not_found",
              "The shared write operation is not available.");
}

}  // namespace GroundzeroAutomation
