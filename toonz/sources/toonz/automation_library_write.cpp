#include "automation_compare.h"
#include "automation_curve_data.h"
#include "automation_drawing_common.h"
#include "automation_files.h"
#include "automation_journal.h"
#include "automation_library_items.h"
#include "automation_library_write.h"
#include "automation_package.h"
#include "automation_pose.h"
#include "automation_scene_host.h"
#include "automation_shared.h"
#include "automation_shared_parse.h"
#include "automation_studio_write.h"

#include "toonz/poselibrary.h"
#include "toonz/toonzscene.h"
#include "texception.h"
#include "tstream.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSet>
#include <QUuid>

#include <algorithm>
#include <functional>
#include <memory>
#include <vector>

#ifndef _WIN32
#include <cstdio>
#endif

namespace GroundzeroAutomation {
using namespace DrawingCommon;
namespace {

const QString Role             = "library";
const QString Templates        = "templates";
const QString Icons            = "templates/sceneIcons";
const QString Poses            = "poses";
const QString RecoveryFolder   = ".groundzero-recovery";
constexpr qint64 TemplateBytes = 16 * 1024 * 1024;
constexpr qint64 SidecarBytes  = 32 * 1024;
constexpr qint64 IconBytes     = 1024 * 1024;
constexpr qint64 PoseSetBytes  = 4 * 1024 * 1024;
constexpr int SupersededLimit  = 64;
constexpr int SuffixAttempts   = 1000;
constexpr int SidecarScanFiles = 4096;

QString sha256(const QByteArray& bytes) {
  return QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QString digestOf(const QString& prefix, const QJsonObject& value) {
  return prefix + ':' +
         sha256(QJsonDocument(value).toJson(QJsonDocument::Compact));
}

QJsonValue optional(const QString& text) {
  return text.isEmpty() ? QJsonValue() : QJsonValue(text);
}

// The revision of an entry at a root-relative path, never through a link:
// empty when nothing is there.
QString revisionAt(const QString& root, const QString& relative) {
  QString absolute;
  try {
    absolute = resolveSharedPath(root, relative.split('/'));
  } catch (const Error& error) {
    if (error.code == "not_found") return {};
    throw;
  }
  const QString revision = sharedPathRevision(absolute);
  if (revision == "unreadable")
    throw Error("io_error", "A Library entry cannot be read.",
                {{"path", relative}});
  return revision;
}

QString requireItemName(const QJsonObject& params, const QString& key) {
  const QString name = requiredString(params, key);
  if (!safeSharedName(name) || !safeSharedName(name + ".libinfo") ||
      !safeSharedName(name + " .png") || name.size() > 100)
    throw Error("invalid_path",
                "Library item names are 1-100 characters without / \\ : * ? "
                "\" < > | or controls, and no leading or trailing dot or "
                "space.",
                {{"name", name}});
  return name;
}

// ---------------------------------------------------------------------------
// The Library item on disk

// One Library item: a template (templates/<name>.tnz, its sidecar and icon)
// or a pose set (poses/<name>.tposes and its sidecar; tnz names the main
// file of either kind).
struct Item final {
  QString name;
  bool poseSet = false;
  QString tnz, sidecar, icon;
  QString tnzRevision, sidecarRevision, iconRevision;
  LibrarySidecar identity;
  bool recorded = false;
};

QString tnzPath(const QString& name) { return Templates + '/' + name + ".tnz"; }
QString sidecarPath(const QString& name) {
  return Templates + '/' + name + ".libinfo";
}
QString iconPath(const QString& name) { return Icons + '/' + name + " .png"; }

Item readItem(const QString& root, const QString& name, bool poseSet = false) {
  Item item;
  item.name    = name;
  item.poseSet = poseSet;
  item.tnz     = poseSet ? Poses + '/' + name + ".tposes" : tnzPath(name);
  item.sidecar = poseSet ? Poses + '/' + name + ".libinfo" : sidecarPath(name);
  item.icon    = poseSet ? QString() : iconPath(name);
  item.tnzRevision     = revisionAt(root, item.tnz);
  item.sidecarRevision = revisionAt(root, item.sidecar);
  item.iconRevision    = poseSet ? QString() : revisionAt(root, item.icon);
  if (!item.sidecarRevision.isEmpty()) {
    const SharedFile file = readSharedFile(
        resolveSharedPath(root, item.sidecar.split('/')), SidecarBytes);
    item.recorded = parseLibrarySidecar(file.bytes, item.identity) &&
                    (item.identity.kind == "poseSet") == poseSet;
  }
  return item;
}

bool poseSetKind(const QJsonObject& params) {
  return params.value("kind").toString() == "pose_set";
}

Item requireTemplate(const QString& root, const QJsonObject& params) {
  const Item item =
      readItem(root, requireItemName(params, "name"), poseSetKind(params));
  if (item.tnzRevision.isEmpty())
    throw Error("not_found", "The Library has no item of this kind and name.",
                {{"name", item.name}});
  if (!item.tnzRevision.startsWith("sha256:"))
    throw Error("invalid_library_item", "The item is not a regular file.",
                {{"reason", "not_a_file"}});
  const QString expected = requiredString(params, "expected_file_revision");
  if (expected != item.tnzRevision)
    throw Error("revision_conflict", "The item file changed.",
                {{"scope", "shared_file"},
                 {"path", item.tnz},
                 {"file_revision", item.tnzRevision}});
  return item;
}

// Every sidecar of the templates folder: how often each id is recorded and
// which items claim each level folder (current or superseded).
struct SidecarScan final {
  QHash<QString, int> ids;
  QHash<QString, QStringList> claims;
};

SidecarScan scanSidecars(const QString& root) {
  SidecarScan scan;
  const QString directory = QDir(root).filePath(Templates);
  const QFileInfo info(directory);
  if (!info.isDir() || info.isSymLink()) return scan;
  int read = 0;
  for (const EntryInfo& entry : readSharedFolder(directory).entries) {
    if (sharedEntryKind(entry) != SharedEntryKind::File ||
        !entry.fileName().endsWith(".libinfo") || entry.size() > SidecarBytes)
      continue;
    if (++read > SidecarScanFiles)
      throw Error("resource_limit",
                  "The templates folder has over 4096 "
                  "sidecars.");
    SharedFile file;
    try {
      file = readSharedFile(entry.absoluteFilePath(), SidecarBytes);
    } catch (const Error&) {
      continue;
    }
    // A sidecar of a version this build does not read refuses the scan: the
    // folders its item claims cannot be known, so nothing may be published
    // beside it.
    LibrarySidecar sidecar;
    if (!parseLibrarySidecar(file.bytes, sidecar)) continue;
    const QString item = entry.fileName().chopped(8);
    ++scan.ids[sidecar.id];
    QStringList folders = sidecar.superseded;
    folders.append(sidecar.levelFolder);
    for (const QString& folder : folders)
      if (!folder.isEmpty()) scan.claims[foldedName(folder)].append(item);
  }
  return scan;
}

QSet<QString> takenNames(const QString& root, const QString& relative) {
  const QString directory = QDir(root).filePath(relative);
  const QFileInfo info(directory);
  if (!info.exists() && !info.isSymLink()) return {};
  if (!info.isDir() || info.isSymLink())
    throw Error("path_denied", "A Library folder is a link or not a folder.",
                {{"path", relative}});
  return sharedFolderNames(directory);
}

// ---------------------------------------------------------------------------
// Staging a template privately

struct Thumbnail final {
  QByteArray bytes;
  QString revision;
  QString artifactId;
};

Thumbnail thumbnailOf(Context& context, const QJsonObject& params) {
  Thumbnail thumbnail;
  if (!params.contains("thumbnail_artifact_id")) return thumbnail;
  thumbnail.artifactId = requiredString(params, "thumbnail_artifact_id");
  const std::optional<RenderFrameRef> frame =
      renderFrameByArtifact(context, thumbnail.artifactId);
  if (!frame)
    throw Error("artifacts_unavailable",
                "No completed render job of this worker holds this artifact; "
                "render again (a discarded job's artifacts are gone).",
                {{"artifact_id", thumbnail.artifactId}});
  if (frame->profile != "rgba8-png")
    throw Error(
        "invalid_artifact", "A thumbnail is an 8-bit PNG frame.",
        {{"artifact_id", thumbnail.artifactId}, {"profile", frame->profile}});
  QFile file;
  if (openApprovedFile(file, frame->path) != OpenResult::Opened)
    throw Error("invalid_artifact", "The artifact file cannot be read.",
                {{"artifact_id", thumbnail.artifactId}});
  thumbnail.bytes = file.read(IconBytes + 1);
  if (sha256(thumbnail.bytes) != frame->sha256.section(':', -1) ||
      !libraryIconAdmissible(thumbnail.bytes))
    throw Error("invalid_artifact",
                "The artifact changed after its render, or is not a PNG of at "
                "most 1024 pixels per side and 1 MiB.",
                {{"artifact_id", thumbnail.artifactId}});
  thumbnail.revision = "sha256:" + sha256(thumbnail.bytes);
  return thumbnail;
}

void writePrivateBytes(const QString& path, const QByteArray& bytes) {
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
      file.write(bytes) != bytes.size() || !file.flush())
    throw Error("io_error", "Cannot write a staged Library file.",
                {{"stage", "stage"}, {"published", false}});
}

// The reopen check (AM-W7L-9): the staged template, opened from its private
// copy in a scene host, must load every level and hold the document's sheets,
// levels, frames, effects, sound levels and drawings.
QJsonObject requireReopened(Context& context, Document& document,
                            const QString& scene, int drawings) {
  const QJsonObject report = reopenInSceneHost(context, scene);
  QJsonObject expected     = readOnlyCounts(document);
  expected.insert("drawings", drawings);
  const QJsonObject counts = report.value("counts").toObject();
  QJsonArray differences;
  for (const char* key :
       {"sheets", "levels", "frames", "fx_nodes", "sound_levels", "drawings"})
    if (counts.value(QLatin1String(key)) != expected.value(QLatin1String(key)))
      differences.append(QJsonObject{{"count", QString(key)},
                                     {"document", expected.value(key)},
                                     {"template", counts.value(key)}});
  const int failed =
      report.value("load").toObject().value("levels_failed").toInt();
  if (failed > 0 || !differences.isEmpty())
    throw Error("invalid_package",
                "The staged template does not reopen as the document; "
                "nothing was published.",
                {{"stage", "reopen"},
                 {"levels_failed", failed},
                 {"differences", differences}});
  return {
      {"checked_in", "scene_host"},
      {"levels_loaded", report.value("load").toObject().value("levels_loaded")},
      {"frames", counts.value("frames")},
      {"drawings", counts.value("drawings")}};
}

// A template written in private storage in the Library's own layout:
// <name>.tnz, its level folder, the sidecar and the icon.
struct StagedTemplate final {
  std::unique_ptr<PrivateDirectory> directory;
  // The staged main file (<name>.tnz or <name>.tposes) and level folder
  // (empty for a pose set), relative to the directory.
  QString main, folder;
  QString tnzRevision, folderRevision, sidecarRevision, iconRevision;
  QByteArray sidecar;
  int levels = 0, drawings = 0;
  qint64 bytes = 0;
  QJsonArray files;
  QJsonObject reopened;
};

QByteArray templateScene(const QString& package, const QString& folder) {
  QFile scene(QDir(package).filePath("scene.tnz"));
  if (!scene.open(QIODevice::ReadOnly))
    throw Error("io_error", "Cannot read the staged scene.",
                {{"stage", "stage"}, {"published", false}});
  return libraryTemplateScene(scene.readAll(), folder);
}

QJsonArray publishedFiles(const QString& directory, const QString& name,
                          const QString& folder) {
  QJsonArray files{tnzPath(name), sidecarPath(name)};
  QStringList inside;
  QDirIterator entries(QDir(directory).filePath(folder), QDir::Files,
                       QDirIterator::Subdirectories);
  while (entries.hasNext())
    inside.append(Templates + '/' + folder + '/' +
                  QDir(QDir(directory).filePath(folder))
                      .relativeFilePath(entries.next()));
  inside.sort();
  for (const QString& file : inside) files.append(file);
  return files;
}

StagedTemplate stageTemplate(Context& context, Document& document,
                             const QString& name, const QString& folder,
                             const LibrarySidecar& sidecar,
                             const Thumbnail& thumbnail) {
  if (document.readOnly)
    throw Error("unsupported_target",
                "Publish from an editable document; import a read-only one "
                "first with scene.import_editable.");
  StagedTemplate staged;
  staged.directory = std::make_unique<PrivateDirectory>(
      context.runtimeDirectory + "/library-publish-XXXXXX");
  PrivateDirectory package(context.runtimeDirectory +
                           "/library-package-XXXXXX");
  if (!staged.directory->isValid() || !package.isValid())
    throw Error("io_error", "Cannot create a private staging folder.",
                {{"stage", "stage"}, {"published", false}});
  PackageExtras extras;
  extras.curveData = automationCurveManifest(document);
  const VerifiedPackage verified =
      writeVerifiedPackage(context, *document.scene, document.revisionText(),
                           package.path(), extras);
  const QString root = staged.directory->path();
  if (!QDir(package.path()).rename("assets", QDir(root).filePath(folder)))
    throw Error("io_error", "Cannot stage the level folder.",
                {{"stage", "stage"}, {"published", false}});
  writePrivateBytes(QDir(root).filePath(name + ".tnz"),
                    templateScene(package.path(), folder));
  staged.main    = name + ".tnz";
  staged.folder  = folder;
  staged.sidecar = librarySidecarBytes(sidecar);
  writePrivateBytes(QDir(root).filePath(name + ".libinfo"), staged.sidecar);
  if (!thumbnail.bytes.isEmpty())
    writePrivateBytes(QDir(root).filePath("icon.png"), thumbnail.bytes);
  staged.tnzRevision = sharedPathRevision(QDir(root).filePath(name + ".tnz"));
  staged.folderRevision  = sharedPathRevision(QDir(root).filePath(folder));
  staged.sidecarRevision = "sha256:" + sha256(staged.sidecar);
  staged.iconRevision    = thumbnail.revision;
  staged.levels          = verified.manifest.value("levels").toArray().size();
  staged.drawings        = verified.drawings;
  staged.bytes           = verified.bytes;
  staged.files           = publishedFiles(root, name, folder);
  if (!thumbnail.bytes.isEmpty()) staged.files.append(iconPath(name));
  // Test fault: the staged level files go missing before the reopen check.
  if (writeFaultFires(context, "library:reopen"))
    removeApprovedTree(QDir(root).filePath(folder));
  staged.reopened = requireReopened(
      context, document, QDir(root).filePath(name + ".tnz"), verified.drawings);
  if (staged.folderRevision == "unreadable" || staged.bytes > PackageMaxBytes)
    throw Error("resource_limit", "The template exceeds the package limits.",
                {{"limit", "package_bytes"}});
  return staged;
}

// ---------------------------------------------------------------------------
// Plans

struct Target final {
  QString path, action;
  QJsonValue current, planned, destination;
  // The staged entry a create or replace takes, relative to the staging
  // folder.
  QString staged;
};

struct Plan final {
  QString operation, root, name;
  QString kind = "template";
  Item item;
  std::vector<Target> targets;
  QJsonObject json;
  QJsonObject consumers;
  int knownConsumers = 0;
  std::unique_ptr<StagedTemplate> staged;
  QString newName;
  QJsonArray retained;
};

QString recoveryPlanPath(const QString& path) {
  return RecoveryFolder + "/<UTC>-<op8>/" + path + ".gzrecovery";
}

QJsonObject targetJson(const Target& target) {
  return {{"root", Role},
          {"path", target.path},
          {"action", target.action},
          {"current_revision", target.current},
          {"planned_file_revision", target.planned},
          {"destination", target.destination}};
}

bool recovers(const Target& target) {
  return target.action == "replace" || target.action == "move_to_recovery";
}

QJsonObject consumerSummary(Context& context, const Item& item, int& known) {
  known = 0;
  if (!item.recorded) {
    return {{"consumers_digest", digestOf("consumers", {})},
            {"known_open_documents", 0},
            {"known_files", 0},
            {"completeness",
             QJsonObject{
                 {"status", "partial"},
                 {"reasons",
                  QJsonArray{"identity_not_recorded", "unconfigured_projects",
                             "unopened_scenes_outside_scanned_roots"}},
                 {"scanned", QJsonObject{{"directories", 0},
                                         {"files_read", 0},
                                         {"bytes_read", 0}}}}}};
  }
  const ConsumerSummary found = scanConsumers(
      context, {{"kind", "library_item"}, {"item_id", item.identity.id}});
  known                    = found.openDocuments.size() + found.files.size();
  QJsonObject completeness = found.completeness();
  QStringList reasons      = found.reasons;
  reasons.append("unconfigured_projects");
  reasons.removeDuplicates();
  reasons.sort();
  completeness.insert("reasons", QJsonArray::fromStringList(reasons));
  return {{"consumers_digest", found.digest},
          {"known_open_documents", found.openDocuments.size()},
          {"known_files", found.files.size()},
          {"completeness", completeness}};
}

QJsonObject itemJson(const Item& item, const QJsonValue& revisionAfter) {
  return {
      {"item_id", item.recorded ? QJsonValue(item.identity.id) : QJsonValue()},
      {"revision_before", item.recorded
                              ? QJsonValue(double(item.identity.revision))
                              : QJsonValue()},
      {"revision_after", revisionAfter},
      {"identity", item.recorded ? "recorded" : "not_recorded"}};
}

QJsonObject folderJson(const QJsonValue& before, const QJsonValue& after,
                       const QJsonArray& retained) {
  return {{"before", before}, {"after", after}, {"retained", retained}};
}

void finishPlan(Context& context, Plan& plan, const QJsonObject& item,
                const QJsonObject& folder, const QJsonArray& warnings,
                bool decision) {
  plan.consumers = consumerSummary(context, plan.item, plan.knownConsumers);
  QJsonArray targets, recovery;
  for (const Target& target : plan.targets) {
    targets.append(targetJson(target));
    if (recovers(target))
      recovery.append(QJsonObject{{"root", Role},
                                  {"path", recoveryPlanPath(target.path)},
                                  {"file_revision", target.current}});
  }
  plan.json = {{"operation", plan.operation},
               {"kind", plan.kind},
               {"name", plan.name},
               {"new_name", optional(plan.newName)},
               {"item", item},
               {"level_folder", folder},
               {"targets", targets},
               {"recovery", recovery},
               {"consumers", plan.consumers},
               {"requires", QJsonObject{{"write_policy", "write_through"},
                                        {"known_consumers_decision",
                                         decision && plan.knownConsumers > 0}}},
               {"warnings", warnings}};
}

// A level folder name no entry of the templates folder holds yet.
QString freshFolder(const QString& root, const QString& name, qint64 revision) {
  const QSet<QString> taken = takenNames(root, Templates);
  const QString base        = libraryLevelFolder(name, revision);
  if (!taken.contains(foldedName(base))) return base;
  for (int index = 2; index < SuffixAttempts; ++index) {
    const QString candidate = base + '_' + QString::number(index);
    if (!taken.contains(foldedName(candidate))) return candidate;
  }
  throw Error("resource_limit", "No free level folder name within 1000 tries.",
              {{"name", base}});
}

// The ordered steps of a publication: the fresh level folder, the icon, and
// then, for a new item, the sidecar before the template (the item appears
// last), or for a revision the template before the sidecar.
std::vector<Target> publicationTargets(const Item& item,
                                       const StagedTemplate& staged,
                                       bool created) {
  std::vector<Target> targets;
  if (!staged.folder.isEmpty())
    targets.push_back({Templates + '/' + staged.folder, "create", QJsonValue(),
                       staged.folderRevision, QJsonValue(), staged.folder});
  if (!staged.iconRevision.isEmpty())
    targets.push_back({item.icon,
                       item.iconRevision.isEmpty() ? "create" : "replace",
                       optional(item.iconRevision), staged.iconRevision,
                       QJsonValue(), "icon.png"});
  else if (!item.iconRevision.isEmpty())
    targets.push_back({item.icon, "move_to_recovery", item.iconRevision,
                       QJsonValue(), QJsonValue(), QString()});
  const Target tnz{item.tnz,
                   created ? "create" : "replace",
                   optional(item.tnzRevision),
                   staged.tnzRevision,
                   QJsonValue(),
                   staged.main};
  const Target sidecar{item.sidecar,
                       created ? "create" : "replace",
                       optional(item.sidecarRevision),
                       staged.sidecarRevision,
                       QJsonValue(),
                       item.name + ".libinfo"};
  targets.push_back(created ? sidecar : tnz);
  targets.push_back(created ? tnz : sidecar);
  return targets;
}

// library.publish of a new revision of an existing template.
Plan revisionPlan(Context& context, const QJsonObject& request) {
  Plan plan;
  plan.operation     = "library.publish";
  plan.root          = writableSharedRoot(context, Role);
  Document& document = context.document(requiredString(request, "document_id"));
  if (requiredString(request, "expected_revision") != document.revisionText())
    throw Error(
        "revision_conflict", "The document changed.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
  const QJsonObject target = request.value("target").toObject();
  if (target.value("mode") != "new_revision")
    throw Error("invalid_params",
                "Only target mode new_revision is previewed; a new item is "
                "published directly with on_collision.");
  QJsonObject pins = target;
  pins.insert("name", request.value("name"));
  plan.item = requireTemplate(plan.root, pins);
  plan.name = plan.item.name;
  if (!plan.item.recorded)
    throw Error("invalid_library_item",
                "A new revision needs the item's recorded identity; this "
                "template has no valid sidecar.",
                {{"reason", "identity_not_recorded"}});
  const LibrarySidecar& old = plan.item.identity;
  if (requiredString(target, "item_id") != old.id ||
      target.value("expected_item_revision").toDouble() != old.revision)
    throw Error("revision_conflict", "The item's identity or revision changed.",
                {{"scope", "item"},
                 {"item_id", old.id},
                 {"revision", double(old.revision)}});
  const SidecarScan scan = scanSidecars(plan.root);
  if (scan.ids.value(old.id) > 1)
    throw Error("duplicate_identity",
                "Several Library sidecars record this item id.",
                {{"item_id", old.id}});
  LibrarySidecar sidecar = old;
  sidecar.revision       = old.revision + 1;
  sidecar.kind =
      request.value("kind").toString() == "symbol" ? "symbol" : "rig";
  sidecar.levelFolder = freshFolder(plan.root, plan.name, sidecar.revision);
  sidecar.superseded  = old.superseded;
  if (!old.levelFolder.isEmpty()) sidecar.superseded.prepend(old.levelFolder);
  while (sidecar.superseded.size() > SupersededLimit)
    sidecar.superseded.removeLast();
  const Thumbnail thumbnail = thumbnailOf(context, request);
  plan.staged               = std::make_unique<StagedTemplate>(stageTemplate(
      context, document, plan.name, sidecar.levelFolder, sidecar, thumbnail));
  plan.targets = publicationTargets(plan.item, *plan.staged, false);
  QJsonArray retained;
  for (const QString& folder : sidecar.superseded)
    retained.append(QJsonObject{{"path", Templates + '/' + folder},
                                {"reason", "superseded_revision"},
                                {"claimed_by", QJsonArray()}});
  finishPlan(
      context, plan, itemJson(plan.item, double(sidecar.revision)),
      folderJson(optional(old.levelFolder), sidecar.levelFolder, retained),
      {"editor_memory_can_overwrite", "linked_consumers_keep_previous_folder",
       "unknown_consumers_not_updated"},
      false);
  return plan;
}

// library.rename: the sidecar, the icon and then the template move to the
// new name; identity, revision and level folder stay.
Plan renamePlan(Context& context, const QJsonObject& request) {
  Plan plan;
  plan.operation = "library.rename";
  plan.root      = writableSharedRoot(context, Role);
  plan.item      = requireTemplate(plan.root, request);
  plan.name      = plan.item.name;
  plan.newName   = requireItemName(request, "new_name");
  if (foldedName(plan.newName) == foldedName(plan.name))
    throw Error("invalid_params",
                "new_name must differ from name by more than letter case.");
  const Item renamed = readItem(plan.root, plan.newName, plan.item.poseSet);
  const QSet<QString> taken =
      takenNames(plan.root, QFileInfo(plan.item.tnz).path());
  const QSet<QString> icons = takenNames(plan.root, Icons);
  if (taken.contains(foldedName(QFileInfo(renamed.tnz).fileName())) ||
      taken.contains(foldedName(QFileInfo(renamed.sidecar).fileName())) ||
      (!plan.item.poseSet &&
       icons.contains(foldedName(plan.newName + " .png"))))
    throw Error("already_exists",
                "A Library item, sidecar or icon of the new name exists.",
                {{"name", plan.newName}});
  plan.kind = plan.item.poseSet ? "pose_set" : "template";
  if (!plan.item.sidecarRevision.isEmpty())
    plan.targets.push_back({plan.item.sidecar, "move",
                            plan.item.sidecarRevision,
                            plan.item.sidecarRevision, renamed.sidecar});
  if (!plan.item.iconRevision.isEmpty())
    plan.targets.push_back({plan.item.icon, "move", plan.item.iconRevision,
                            plan.item.iconRevision, renamed.icon});
  plan.targets.push_back({plan.item.tnz, "move", plan.item.tnzRevision,
                          plan.item.tnzRevision, renamed.tnz});
  const QJsonValue folder = plan.item.recorded
                                ? optional(plan.item.identity.levelFolder)
                                : QJsonValue();
  finishPlan(
      context, plan,
      itemJson(plan.item, plan.item.recorded
                              ? QJsonValue(double(plan.item.identity.revision))
                              : QJsonValue()),
      folderJson(folder, folder, {}),
      {"editor_memory_can_overwrite", "path_consumers_unknown"}, false);
  return plan;
}

// library.delete: the template leaves first, then its sidecar, icon and the
// level folder no other sidecar claims; everything goes to recovery.
Plan deletePlan(Context& context, const QJsonObject& request) {
  Plan plan;
  plan.operation = "library.delete";
  plan.root      = writableSharedRoot(context, Role);
  plan.item      = requireTemplate(plan.root, request);
  plan.name      = plan.item.name;
  plan.kind      = plan.item.poseSet ? "pose_set" : "template";
  plan.targets.push_back({plan.item.tnz, "move_to_recovery",
                          plan.item.tnzRevision, QJsonValue(), QJsonValue()});
  if (!plan.item.sidecarRevision.isEmpty())
    plan.targets.push_back({plan.item.sidecar, "move_to_recovery",
                            plan.item.sidecarRevision, QJsonValue(),
                            QJsonValue()});
  if (!plan.item.iconRevision.isEmpty())
    plan.targets.push_back({plan.item.icon, "move_to_recovery",
                            plan.item.iconRevision, QJsonValue(),
                            QJsonValue()});
  QJsonArray retained;
  const QString folder =
      plan.item.recorded ? plan.item.identity.levelFolder : QString();
  const QString folderPath = Templates + '/' + folder;
  const QString folderRevision =
      folder.isEmpty() ? QString() : revisionAt(plan.root, folderPath);
  if (folderRevision.startsWith("content:")) {
    SidecarScan scan   = scanSidecars(plan.root);
    QStringList claims = scan.claims.value(foldedName(folder));
    claims.removeAll(plan.name);
    if (claims.isEmpty())
      plan.targets.push_back({folderPath, "move_to_recovery", folderRevision,
                              QJsonValue(), QJsonValue()});
    else
      retained.append(
          QJsonObject{{"path", folderPath},
                      {"reason", "claimed_by_other_items"},
                      {"claimed_by", QJsonArray::fromStringList(claims)}});
  }
  if (plan.item.recorded)
    for (const QString& previous : plan.item.identity.superseded)
      retained.append(QJsonObject{{"path", Templates + '/' + previous},
                                  {"reason", "superseded_revision"},
                                  {"claimed_by", QJsonArray()}});
  plan.retained = retained;
  finishPlan(context, plan, itemJson(plan.item, QJsonValue()),
             folderJson(optional(folder), QJsonValue(), retained),
             {"editor_memory_can_overwrite", "unknown_consumers_lose_the_item"},
             true);
  if (plan.knownConsumers > 0 &&
      requiredString(request, "on_known_consumers") == "reject")
    throw Error("in_use",
                "Known documents or files use this Library item; pass "
                "on_known_consumers proceed to delete it anyway.",
                {{"consumers", plan.consumers}});
  return plan;
}

// ---------------------------------------------------------------------------
// Pose sets (library.pose_set.publish)

// The native pose-set writer (LibraryCmd writePoseSet): <poseSet version="1">
// around PoseLibrary::saveData.
void writePoseSetFile(const QString& path, const PoseLibrary& poses) {
  try {
    TOStream os(TFilePath(path.toStdWString()));
    if (!os) throw Error("io_error", "Cannot write the staged pose set.");
    os.openChild("poseSet", {{"version", "1"}});
    poses.saveData(os);
    os.closeChild();
    if (!os.checkStatus())
      throw Error("io_error", "Cannot write the staged pose set.");
  } catch (const TException& error) {
    throw Error("io_error", "The native pose set writer failed.",
                {{"native_message",
                  QString::fromStdWString(error.getMessage()).left(256)}});
  }
}

// The document's pose library staged as poses/<name>.tposes and its
// sidecar, reloaded in the parse helper and compared before any commit.
StagedTemplate stagePoseSet(Context& context, Document& document,
                            const QString& name,
                            const LibrarySidecar& sidecar) {
  if (document.readOnly)
    throw Error("unsupported_target",
                "Publish pose sets from an editable document.");
  validateAutomationPoses(*document.scene);
  const PoseLibrary& poses = *document.scene->getPoseLibrary();
  if (poses.getPoseCount() == 0)
    throw Error("invalid_params", "The document has no poses to publish.",
                {{"reason", "no_poses"}});
  StagedTemplate staged;
  staged.directory = std::make_unique<PrivateDirectory>(
      context.runtimeDirectory + "/library-poses-XXXXXX");
  if (!staged.directory->isValid())
    throw Error("io_error", "Cannot create a private staging folder.",
                {{"stage", "stage"}, {"published", false}});
  const QString root = staged.directory->path();
  staged.main        = name + ".tposes";
  writePoseSetFile(QDir(root).filePath(staged.main), poses);
  const SharedFile written =
      readSharedFile(QDir(root).filePath(staged.main), PoseSetBytes);
  const QJsonObject reloaded = parseSharedFile(
      context, "pose_set_entries", written.bytes, "invalid_library_item");
  const QJsonArray rows = reloaded.value("poses").toArray();
  bool same =
      rows.size() == poses.getPoseCount() &&
      reloaded.value("base").toArray().size() == int(poses.getBase().size());
  for (int index = 0; same && index < rows.size(); ++index)
    same =
        rows[index].toObject().value("name") == poses.getPose(index).m_name &&
        rows[index].toObject().value("entries").toArray().size() ==
            int(poses.getPose(index).m_entries.size());
  if (!same)
    throw Error("io_error",
                "The staged pose set did not reload as written; nothing was "
                "published.",
                {{"stage", "verify"}});
  staged.sidecar = librarySidecarBytes(sidecar);
  writePrivateBytes(QDir(root).filePath(name + ".libinfo"), staged.sidecar);
  staged.tnzRevision     = written.revision;
  staged.sidecarRevision = "sha256:" + sha256(staged.sidecar);
  staged.bytes           = written.bytes.size();
  staged.files =
      QJsonArray{Poses + '/' + staged.main, Poses + '/' + name + ".libinfo"};
  staged.reopened = {{"checked_in", "parse_helper"}, {"poses", rows.size()}};
  return staged;
}

// library.pose_set.publish of a new revision of an existing pose set.
Plan poseRevisionPlan(Context& context, const QJsonObject& request) {
  Plan plan;
  plan.operation     = "library.pose_set.publish";
  plan.kind          = "pose_set";
  plan.root          = writableSharedRoot(context, Role);
  Document& document = context.document(requiredString(request, "document_id"));
  if (requiredString(request, "expected_revision") != document.revisionText())
    throw Error(
        "revision_conflict", "The document changed.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
  const QJsonObject target = request.value("target").toObject();
  if (target.value("mode") != "new_revision")
    throw Error("invalid_params",
                "Only target mode new_revision is previewed; a new pose set "
                "is published directly with on_collision.");
  QJsonObject pins = target;
  pins.insert("name", request.value("name"));
  pins.insert("kind", "pose_set");
  plan.item = requireTemplate(plan.root, pins);
  plan.name = plan.item.name;
  if (!plan.item.recorded)
    throw Error("invalid_library_item",
                "A new revision needs the pose set's recorded identity.",
                {{"reason", "identity_not_recorded"}});
  const LibrarySidecar& old = plan.item.identity;
  if (requiredString(target, "item_id") != old.id ||
      target.value("expected_item_revision").toDouble() != old.revision)
    throw Error("revision_conflict", "The item's identity or revision changed.",
                {{"scope", "item"},
                 {"item_id", old.id},
                 {"revision", double(old.revision)}});
  LibrarySidecar sidecar = old;
  sidecar.revision       = old.revision + 1;
  plan.staged            = std::make_unique<StagedTemplate>(
      stagePoseSet(context, document, plan.name, sidecar));
  plan.targets = publicationTargets(plan.item, *plan.staged, false);
  finishPlan(context, plan, itemJson(plan.item, double(sidecar.revision)),
             folderJson(QJsonValue(), QJsonValue(), {}),
             {"editor_memory_can_overwrite", "unknown_consumers_not_updated"},
             false);
  return plan;
}

Plan planFor(Context& context, const QJsonObject& request) {
  const QString operation = requiredString(request, "operation");
  if (operation == "library.publish") return revisionPlan(context, request);
  if (operation == "library.pose_set.publish")
    return poseRevisionPlan(context, request);
  if (operation == "library.rename") return renamePlan(context, request);
  if (operation == "library.delete") return deletePlan(context, request);
  throw Error("invalid_params", "Unknown previewed Library operation.");
}

QJsonObject previewLibraryWrite(Context& context, const QJsonObject& params) {
  const Plan plan = planFor(context, params.value("request").toObject());
  return {{"plan", plan.json}, {"plan_digest", digestOf("plan", plan.json)}};
}

QJsonObject requestOf(const QString& method, QJsonObject params) {
  for (const char* key : {"operation_id", "write_policy", "plan_digest"})
    params.remove(QLatin1String(key));
  params.insert("operation", method);
  return params;
}

Plan acceptedPlan(Context& context, const QString& method,
                  const QJsonObject& params) {
  if (params.value("write_policy").toString() != "write_through")
    throw Error("invalid_params", "write_policy must be write_through.");
  Plan plan            = planFor(context, requestOf(method, params));
  const QString digest = digestOf("plan", plan.json);
  if (digest != requiredString(params, "plan_digest"))
    throw Error("revision_conflict",
                "The Library or the document changed since the preview; "
                "preview again.",
                {{"scope", "plan"}, {"plan_digest", digest}});
  return plan;
}

// ---------------------------------------------------------------------------
// Ordered commits

// Rename `from` over an existing `to`, replacing it: the undo of a pinned
// replace, which kept the previous bytes as a link at `from`.
bool renameOver(const QString& from, const QString& to) {
#ifdef _WIN32
  return moveFileSettled(from, to, MOVEFILE_REPLACE_EXISTING) == ERROR_SUCCESS;
#else
  return std::rename(QFile::encodeName(from).constData(),
                     QFile::encodeName(to).constData()) == 0;
#endif
}

void requirePublished(PublishResult result, const QString& path) {
  switch (result) {
  case PublishResult::Published:
    return;
  case PublishResult::Exists:
    throw Error("already_exists", "A Library entry appeared during the commit.",
                {{"stage", "publish"}, {"path", path}});
  case PublishResult::Unsupported:
    throw Error("io_error",
                "This file system cannot create a name exclusively.",
                {{"stage", "publish"},
                 {"reason", "exclusive_publication_unavailable"},
                 {"path", path}});
  case PublishResult::Failed:
    break;
  }
  throw Error("io_error", "Cannot move a Library entry.",
              {{"stage", "publish"}, {"path", path}});
}

// The ordered file effects of one Library write. Each step that took effect
// keeps its undo; a failure undoes them newest first and reports
// partially_applied with the exact files and whether the undo restored them.
class Commit final {
public:
  Commit(Context& context, const QString& root, const QString& recovery)
      : m_context(context), m_root(root), m_recovery(recovery) {}

  QString absolute(const QString& relative) const {
    return QDir(m_root).filePath(relative);
  }
  QString recoveryOf(const QString& relative) const {
    return m_recovery + '/' + relative + ".gzrecovery";
  }

  // A new file or folder from the staging folder.
  void create(const QString& staged, const QString& relative,
              const QString& revision, const QString& action) {
    requirePublished(publishApproved(staged, absolute(relative)), relative);
    m_undo.push_back([this, staged, relative] {
      return publishApproved(absolute(relative), staged) ==
             PublishResult::Published;
    });
    done(relative, action, QJsonValue(), revision, QJsonValue());
  }

  // Replace a file, keeping its previous bytes in recovery.
  void replace(const QString& staged, const QString& relative,
               const QString& expected, const QString& planned) {
    const QString target = absolute(relative);
    const QString beside = QFileInfo(target).absolutePath() + "/.gz-stage-" +
                           QUuid::createUuid().toString(QUuid::Id128);
    recordSharedStage(m_context, Role, m_root, beside);
    requirePublished(publishApproved(staged, beside), relative);
    const QString kept = recoveryParent(relative);
    const ReplaceResult result =
        replaceApproved(beside, target, kept, expected);
    if (result != ReplaceResult::Replaced) {
      QFile::remove(beside);
      if (result == ReplaceResult::Unsupported)
        throw areaUnavailable("io_error", "in_place_replace",
                              {{"stage", "publish"}, {"path", relative}});
      if (result == ReplaceResult::TargetChanged ||
          result == ReplaceResult::Missing)
        throw Error("revision_conflict",
                    "A Library file changed or is locked by another program.",
                    {{"scope", "shared_file"}, {"path", relative}});
      throw Error("io_error", "Cannot replace a Library file.",
                  {{"stage", "publish"}, {"path", relative}});
    }
    m_undo.push_back([this, kept, target] { return renameOver(kept, target); });
    m_recovered.append(QJsonObject{{"root", Role},
                                   {"path", recoveryOf(relative)},
                                   {"file_revision", expected}});
    done(relative, "replaced", expected, planned, QJsonValue());
  }

  // Move an entry into recovery.
  void retire(const QString& relative, const QString& expected) {
    const QString kept = recoveryParent(relative);
    requirePublished(publishApproved(absolute(relative), kept), relative);
    m_undo.push_back([this, kept, relative] {
      return publishApproved(kept, absolute(relative)) ==
             PublishResult::Published;
    });
    m_recovered.append(QJsonObject{{"root", Role},
                                   {"path", recoveryOf(relative)},
                                   {"file_revision", expected}});
    done(relative, "moved_to_recovery", expected, QJsonValue(),
         recoveryOf(relative));
  }

  // Move an entry to a name that does not exist.
  void move(const QString& relative, const QString& destination,
            const QString& revision) {
    requirePublished(publishApproved(absolute(relative), absolute(destination)),
                     destination);
    m_undo.push_back([this, relative, destination] {
      return publishApproved(absolute(destination), absolute(relative)) ==
             PublishResult::Published;
    });
    done(relative, "moved", revision, revision, destination);
  }

  // Undo every step newest first and throw partially_applied.
  [[noreturn]] void fail(const Error& cause) {
    bool restored = true;
    while (!m_undo.empty()) {
      restored = m_undo.back()() && restored;
      m_undo.pop_back();
    }
    for (const QString& folder : {Templates, Icons, m_recovery, RecoveryFolder})
      flushDirectory(absolute(folder));
    throw Error("partially_applied",
                restored ? "A Library commit failed; every step was undone."
                         : "A Library commit failed and could not be fully "
                           "undone; the files list what changed.",
                {{"cause_code", cause.code},
                 {"cause_message", cause.message.left(512)},
                 {"outcome", restored ? "rolled_back" : "partial"},
                 {"files", m_rows},
                 {"recovery", restored ? QJsonArray() : m_recovered}});
  }

  bool started() const { return !m_rows.isEmpty(); }
  QJsonArray rows() const { return m_rows; }
  QJsonArray recovered() const { return m_recovered; }

private:
  QString recoveryParent(const QString& relative) {
    const QString kept = absolute(recoveryOf(relative));
    if (!QDir().mkpath(QFileInfo(kept).absolutePath()))
      throw Error("io_error", "Cannot create the recovery folder.",
                  {{"stage", "recovery"}});
    return kept;
  }

  void done(const QString& path, const QString& action,
            const QJsonValue& previous, const QJsonValue& revision,
            const QJsonValue& destination) {
    m_rows.append(QJsonObject{{"root", Role},
                              {"path", path},
                              {"action", action},
                              {"previous_file_revision", previous},
                              {"file_revision", revision},
                              {"destination", destination}});
    const QByteArray point =
        "library:step-" + QByteArray::number(m_rows.size());
    if (writeFaultFires(m_context, point.constData()))
      throw Error("io_error", "Test fault after a Library commit step.",
                  {{"stage", "publish"}, {"point", QString(point)}});
  }

  Context& m_context;
  QString m_root, m_recovery;
  QJsonArray m_rows, m_recovered;
  std::vector<std::function<bool()>> m_undo;
};

// The intent rows of the planned steps: every target and every recovery
// entry with the revision expected before and planned after.
QJsonArray intentFiles(const std::vector<Target>& targets,
                       const Commit& commit) {
  QJsonArray files;
  for (const Target& target : targets) {
    const bool leaves =
        target.action == "move" || target.action == "move_to_recovery";
    files.append(sharedIntentFile(target.path, target.current,
                                  leaves ? QJsonValue() : target.planned));
    if (recovers(target))
      files.append(sharedIntentFile(commit.recoveryOf(target.path),
                                    QJsonValue(), target.current));
    if (target.action == "move")
      files.append(sharedIntentFile(target.destination.toString(), QJsonValue(),
                                    target.current));
  }
  return files;
}

QString recoveryFolderOf(const Context& context) {
  return RecoveryFolder + '/' +
         QDateTime::currentDateTimeUtc().toString("yyyyMMdd'T'HHmmsszzz'Z'") +
         '-' + sha256(context.writeOperation.toUtf8()).left(8);
}

// Re-hash every target under the lock: a change since the plan refuses the
// write before any effect.
void requireCurrent(const QString& root, const std::vector<Target>& targets) {
  for (const Target& target : targets) {
    const QString now = revisionAt(root, target.path);
    if (now != target.current.toString())
      throw Error(
          target.action == "create" ? "already_exists" : "revision_conflict",
          "A Library entry changed or appeared since the plan.",
          {{"scope", "shared_file"}, {"path", target.path}});
    if (target.action == "move" &&
        !revisionAt(root, target.destination.toString()).isEmpty())
      throw Error("already_exists", "The destination name appeared.",
                  {{"path", target.destination}});
  }
}

void ensureFolder(const QString& root, const QString& relative) {
  const QString path = QDir(root).filePath(relative);
  const QFileInfo info(path);
  if (info.isDir() && !info.isSymLink()) return;
  if (info.exists() || info.isSymLink())
    throw Error("path_denied", "A Library folder is a link or a file.",
                {{"path", relative}});
  if (!QDir(root).mkpath(relative))
    throw Error("io_error", "Cannot create a Library folder.",
                {{"path", relative}});
  flushDirectory(QFileInfo(path).absolutePath());
}

// The private template copied beside its targets, so every step is a rename
// within one volume. Removed with everything left in it.
std::unique_ptr<PrivateDirectory> sharedStage(Context& context,
                                              const QString& root,
                                              const QString& folder,
                                              const StagedTemplate& staged) {
  ensureFolder(root, folder);
  auto stage = std::make_unique<PrivateDirectory>(
      QDir(root).filePath(folder + "/.gz-stage-XXXXXX"));
  if (!stage->isValid())
    throw Error("io_error", "Cannot create a staging folder in the Library.",
                {{"stage", "stage"}, {"published", false}});
  recordSharedStage(context, Role, root, stage->path());
  const QString from = staged.directory->path();
  QDirIterator entries(from, QDir::Files | QDir::Hidden,
                       QDirIterator::Subdirectories);
  while (entries.hasNext()) {
    const QString source   = entries.next();
    const QString relative = QDir(from).relativeFilePath(source);
    const QString target   = stage->filePath(relative);
    if (!QDir().mkpath(QFileInfo(target).absolutePath()) ||
        !QFile::copy(source, target))
      throw Error("io_error", "Cannot copy the template into the Library.",
                  {{"stage", "stage"}, {"published", false}});
  }
  if (!flushTree(stage->path()))
    throw Error("io_error", "Cannot flush the staged template.",
                {{"stage", "flush"}, {"published", false}});
  return stage;
}

void runStep(Commit& commit, const Target& target, const QString& stage) {
  const QString staged = QDir(stage).filePath(target.staged);
  if (target.action == "create")
    commit.create(staged, target.path, target.planned.toString(),
                  QFileInfo(staged).isDir() ? "directory_created" : "created");
  else if (target.action == "replace")
    commit.replace(staged, target.path, target.current.toString(),
                   target.planned.toString());
  else if (target.action == "move_to_recovery")
    commit.retire(target.path, target.current.toString());
  else
    commit.move(target.path, target.destination.toString(),
                target.current.toString());
}

// Every created or replaced entry must now hold its planned revision and
// every recovery entry the previous one.
void verifyCommitted(const QString& root, const Commit& commit,
                     const std::vector<Target>& targets) {
  for (const Target& target : targets) {
    if (target.action == "create" || target.action == "replace")
      if (revisionAt(root, target.path) != target.planned.toString())
        throw Error("io_error", "A committed Library entry differs.",
                    {{"stage", "verify"}, {"path", target.path}});
    if (recovers(target) && revisionAt(root, commit.recoveryOf(target.path)) !=
                                target.current.toString())
      throw Error("io_error", "A recovery entry differs from the previous one.",
                  {{"stage", "verify"}, {"path", target.path}});
  }
}

struct Committed final {
  QJsonArray files, recovery;
  QString recoveryFolder;
};

// Steps 4-9 of the commit protocol: lock, re-hash, record the intent, run
// the ordered steps, verify, and undo everything on a failure.
Committed commitPlan(Context& context, const Plan& plan) {
  // A plan that replaces a file needs the in-place replace, which some
  // platforms' builds lack: refuse it before the staging, the lock and the
  // intent, not as a rollback after its first steps ran.
  for (const Target& target : plan.targets)
    if (target.action == "replace")
      requireArea("io_error", "in_place_replace",
                  {{"stage", "publish"}, {"path", target.path}});
  std::unique_ptr<PrivateDirectory> stage;
  if (plan.staged)
    stage = sharedStage(context, plan.root,
                        plan.item.poseSet ? Poses : Templates, *plan.staged);
  SharedRootLock lock(context, plan.root, Role);
  requireCurrent(plan.root, plan.targets);
  const QString recovery = recoveryFolderOf(context);
  Commit commit(context, plan.root, recovery);
  recordSharedIntent(context, Role, plan.root,
                     intentFiles(plan.targets, commit), recovery);
  context.markMutationStarted();
  for (const Target& target : plan.targets)
    if (target.path.startsWith(Icons + '/')) ensureFolder(plan.root, Icons);
  try {
    for (const Target& target : plan.targets)
      runStep(commit, target, stage ? stage->path() : QString());
    verifyCommitted(plan.root, commit, plan.targets);
  } catch (const Error& error) {
    if (!commit.started()) throw;
    commit.fail(error);
  }
  for (const QString& folder : {Templates, Icons, Poses, recovery})
    flushDirectory(QDir(plan.root).filePath(folder));
  // Under the same lock, inside a call that declares its shared writes: the
  // recovery folders of earlier writes the journal has since compacted.
  if (Journal* journal = workspaceJournal(context))
    retireSettledRecovery(context, journal->takeCompacted());
  return {commit.rows(), commit.recovered(),
          commit.recovered().isEmpty() ? QString() : recovery};
}

QJsonObject effectsOf(const Committed& committed) {
  return {{"document", QJsonValue()},
          {"shared_files", committed.files},
          {"recovery", committed.recovery},
          {"native_undo", "none"}};
}

// ---------------------------------------------------------------------------
// The writes

// The name a new item takes: the requested one, or with on_collision suffix
// the native makeUniqueName rule (trailing digits count up from 2).
QString freeItemName(const QString& root, const QString& name,
                     const QString& onCollision, bool poseSet = false) {
  const QSet<QString> items = takenNames(root, poseSet ? Poses : Templates);
  const QSet<QString> icons =
      poseSet ? QSet<QString>() : takenNames(root, Icons);
  const auto free = [&](const QString& stem) {
    return !items.contains(foldedName(stem + (poseSet ? ".tposes" : ".tnz"))) &&
           !items.contains(foldedName(stem + ".libinfo")) &&
           !icons.contains(foldedName(stem + " .png"));
  };
  if (free(name)) return name;
  if (onCollision != "suffix")
    throw Error("already_exists", "A Library item of this name exists.",
                {{"name", name}});
  int digits = 0;
  while (digits < name.size() && name[name.size() - 1 - digits].isDigit())
    ++digits;
  QString base = name;
  qint64 index = 2;
  if (digits > 0 && digits < name.size() && digits < 18) {
    base  = name.left(name.size() - digits);
    index = name.right(digits).toLongLong() + 1;
  }
  for (int attempt = 0; attempt < SuffixAttempts; ++attempt, ++index) {
    const QString candidate = base + QString::number(index);
    if (candidate.size() <= 100 && free(candidate)) return candidate;
  }
  throw Error("resource_limit", "No free suffixed name within 1000 attempts.",
              {{"name", name}});
}

QJsonArray retainedFolders(const LibrarySidecar& sidecar) {
  QJsonArray folders;
  for (const QString& folder : sidecar.superseded)
    folders.append(Templates + '/' + folder);
  return folders;
}

QJsonObject publicationResult(const Plan& plan, const LibrarySidecar& sidecar,
                              const Committed& committed,
                              const QJsonValue& previous,
                              const QJsonValue& digest,
                              const QString& artifactId) {
  const StagedTemplate& staged = *plan.staged;
  return {{"kind", "template"},
          {"name", plan.name},
          {"item_id", sidecar.id},
          {"item_revision", double(sidecar.revision)},
          {"previous_item_revision", previous},
          {"item_kind", sidecar.kind},
          {"file_revision", staged.tnzRevision},
          {"sidecar_file_revision", staged.sidecarRevision},
          {"level_folder", Templates + '/' + sidecar.levelFolder},
          {"level_folder_revision", staged.folderRevision},
          {"retained_level_folders", retainedFolders(sidecar)},
          {"thumbnail", staged.iconRevision.isEmpty()
                            ? QJsonValue()
                            : QJsonValue(QJsonObject{
                                  {"artifact_id", artifactId},
                                  {"path", iconPath(plan.name)},
                                  {"file_revision", staged.iconRevision}})},
          {"published_files", staged.files},
          {"reopened", staged.reopened},
          {"levels", staged.levels},
          {"drawings", staged.drawings},
          {"bytes", double(staged.bytes)},
          {"consumers", plan.consumers},
          {"plan_digest", digest},
          {"warnings", plan.json.value("warnings")},
          {"effects", effectsOf(committed)}};
}

QJsonObject publishNew(Context& context, const QJsonObject& params) {
  const QJsonObject target = params.value("target").toObject();
  Plan plan;
  plan.operation     = "library.publish";
  plan.root          = writableSharedRoot(context, Role);
  Document& document = context.document(requiredString(params, "document_id"));
  plan.name          = freeItemName(plan.root, requireItemName(params, "name"),
                                    requiredString(target, "on_collision"));
  plan.item          = readItem(plan.root, plan.name);
  LibrarySidecar sidecar;
  sidecar.id       = QUuid::createUuid().toString(QUuid::WithoutBraces);
  sidecar.revision = 1;
  sidecar.kind = params.value("kind").toString() == "symbol" ? "symbol" : "rig";
  sidecar.levelFolder       = freshFolder(plan.root, plan.name, 1);
  const Thumbnail thumbnail = thumbnailOf(context, params);
  plan.staged               = std::make_unique<StagedTemplate>(stageTemplate(
      context, document, plan.name, sidecar.levelFolder, sidecar, thumbnail));
  plan.targets              = publicationTargets(plan.item, *plan.staged, true);
  plan.item.identity        = sidecar;
  plan.item.recorded        = true;
  finishPlan(context, plan,
             {{"item_id", sidecar.id},
              {"revision_before", QJsonValue()},
              {"revision_after", 1},
              {"identity", "recorded"}},
             folderJson(QJsonValue(), sidecar.levelFolder, {}),
             {"editor_memory_can_overwrite"}, false);
  const Committed committed = commitPlan(context, plan);
  return publicationResult(plan, sidecar, committed, QJsonValue(), QJsonValue(),
                           thumbnail.artifactId);
}

// A target mode new takes only on_collision.
void requireNewTarget(const QJsonObject& target) {
  for (const char* key :
       {"item_id", "expected_item_revision", "expected_file_revision",
        "write_policy", "plan_digest"})
    if (target.contains(QLatin1String(key)))
      throw Error("invalid_params", "target mode new takes only on_collision.",
                  {{"field", QString(key)}});
}

// A new revision: the plan recomputed from the request must have the
// preview's digest.
Plan acceptedRevision(Context& context, const QJsonObject& params,
                      const QString& operation, QString& digest) {
  const QJsonObject target = params.value("target").toObject();
  if (target.contains("on_collision"))
    throw Error("invalid_params",
                "target mode new_revision takes no on_collision.");
  if (target.value("write_policy").toString() != "write_through")
    throw Error("invalid_params", "write_policy must be write_through.");
  QJsonObject request = params;
  QJsonObject pins    = target;
  pins.remove("write_policy");
  pins.remove("plan_digest");
  request.insert("target", pins);
  request.remove("operation_id");
  request.insert("operation", operation);
  Plan plan = planFor(context, request);
  digest    = digestOf("plan", plan.json);
  if (digest != requiredString(target, "plan_digest"))
    throw Error("revision_conflict",
                "The Library or the document changed since the preview; "
                "preview again.",
                {{"scope", "plan"}, {"plan_digest", digest}});
  return plan;
}

LibrarySidecar stagedSidecar(const Plan& plan) {
  LibrarySidecar sidecar;
  if (!parseLibrarySidecar(plan.staged->sidecar, sidecar))
    throw Error("internal_error", "The staged sidecar does not parse.");
  return sidecar;
}

QJsonObject publishTemplate(Context& context, const QJsonObject& params) {
  const QJsonObject target = params.value("target").toObject();
  if (requiredString(target, "mode") == "new") {
    requireNewTarget(target);
    return publishNew(context, params);
  }
  QString digest;
  const Plan plan =
      acceptedRevision(context, params, "library.publish", digest);
  const LibrarySidecar sidecar = stagedSidecar(plan);
  const Committed committed    = commitPlan(context, plan);
  return publicationResult(plan, sidecar, committed,
                           double(plan.item.identity.revision), digest,
                           params.value("thumbnail_artifact_id").toString());
}

QJsonObject poseSetResult(const Plan& plan, const LibrarySidecar& sidecar,
                          const Committed& committed,
                          const QJsonValue& previous,
                          const QJsonValue& digest) {
  return {{"kind", "pose_set"},
          {"name", plan.name},
          {"item_id", sidecar.id},
          {"item_revision", double(sidecar.revision)},
          {"previous_item_revision", previous},
          {"file_revision", plan.staged->tnzRevision},
          {"sidecar_file_revision", plan.staged->sidecarRevision},
          {"poses", plan.staged->reopened.value("poses")},
          {"published_files", plan.staged->files},
          {"consumers", plan.consumers},
          {"plan_digest", digest},
          {"warnings", plan.json.value("warnings")},
          {"effects", effectsOf(committed)}};
}

// library.pose_set.publish: the document's pose library as a new Library
// pose set, or a new revision of one after library.preview.
QJsonObject publishPoseSet(Context& context, const QJsonObject& params) {
  const QJsonObject target = params.value("target").toObject();
  if (requiredString(target, "mode") != "new") {
    QString digest;
    const Plan plan =
        acceptedRevision(context, params, "library.pose_set.publish", digest);
    const LibrarySidecar sidecar = stagedSidecar(plan);
    const Committed committed    = commitPlan(context, plan);
    return poseSetResult(plan, sidecar, committed,
                         double(plan.item.identity.revision), digest);
  }
  requireNewTarget(target);
  Plan plan;
  plan.operation     = "library.pose_set.publish";
  plan.kind          = "pose_set";
  plan.root          = writableSharedRoot(context, Role);
  Document& document = context.document(requiredString(params, "document_id"));
  plan.name = freeItemName(plan.root, requireItemName(params, "name"),
                           requiredString(target, "on_collision"), true);
  plan.item = readItem(plan.root, plan.name, true);
  LibrarySidecar sidecar;
  sidecar.id       = QUuid::createUuid().toString(QUuid::WithoutBraces);
  sidecar.revision = 1;
  sidecar.kind     = "poseSet";
  plan.staged      = std::make_unique<StagedTemplate>(
      stagePoseSet(context, document, plan.name, sidecar));
  plan.targets       = publicationTargets(plan.item, *plan.staged, true);
  plan.item.identity = sidecar;
  plan.item.recorded = true;
  finishPlan(context, plan,
             {{"item_id", sidecar.id},
              {"revision_before", QJsonValue()},
              {"revision_after", 1},
              {"identity", "recorded"}},
             folderJson(QJsonValue(), QJsonValue(), {}),
             {"editor_memory_can_overwrite"}, false);
  const Committed committed = commitPlan(context, plan);
  return poseSetResult(plan, sidecar, committed, QJsonValue(), QJsonValue());
}

QJsonObject renameTemplate(Context& context, const QJsonObject& params) {
  const Plan plan           = acceptedPlan(context, "library.rename", params);
  const Committed committed = commitPlan(context, plan);
  return {{"kind", plan.kind},
          {"name", plan.name},
          {"new_name", plan.newName},
          {"item_id", plan.json.value("item").toObject().value("item_id")},
          {"item_revision",
           plan.json.value("item").toObject().value("revision_after")},
          {"file_revision", plan.item.tnzRevision},
          {"level_folder",
           plan.json.value("level_folder").toObject().value("after")},
          {"consumers", plan.consumers},
          {"plan_digest", params.value("plan_digest")},
          {"warnings", plan.json.value("warnings")},
          {"effects", effectsOf(committed)}};
}

QJsonObject deleteTemplate(Context& context, const QJsonObject& params) {
  const Plan plan           = acceptedPlan(context, "library.delete", params);
  const Committed committed = commitPlan(context, plan);
  return {{"kind", plan.kind},
          {"name", plan.name},
          {"item_id", plan.json.value("item").toObject().value("item_id")},
          {"item_revision",
           plan.json.value("item").toObject().value("revision_before")},
          {"recovery_folder", committed.recoveryFolder},
          {"retained", plan.retained},
          {"consumers", plan.consumers},
          {"plan_digest", params.value("plan_digest")},
          {"warnings", plan.json.value("warnings")},
          {"effects", effectsOf(committed)}};
}

// ---------------------------------------------------------------------------
// Descriptors

QJsonObject text(int minimum, int maximum) {
  return {{"type", "string"}, {"minLength", minimum}, {"maxLength", maximum}};
}

QJsonObject nameSchema() {
  QJsonObject schema = text(1, 100);
  schema.insert("pattern", "^" + sharedSegmentPattern() + "$");
  return schema;
}

QJsonObject itemIdSchema() {
  QJsonObject schema = text(1, 256);
  schema.insert("pattern", "^[^\\x00-\\x1f\\x7f]{1,256}$");
  return schema;
}

QJsonObject targetSchema(const QStringList& modes, bool commit) {
  QJsonObject properties{
      {"mode", choice(modes)},
      {"item_id", itemIdSchema()},
      {"expected_item_revision", range(1, 2000000000)},
      {"expected_file_revision", sharedRevisionSchema("sha256")}};
  if (commit) {
    properties.insert("on_collision", choice({"reject", "suffix"}));
    properties.insert("write_policy", choice({"write_through"}));
    properties.insert("plan_digest", sharedRevisionSchema("plan"));
  }
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", properties},
          {"required", QJsonArray{"mode"}}};
}

QJsonObject publishShape(bool commit) {
  return {{"document_id", text(1, 128)},
          {"name", nameSchema()},
          {"kind", choice({"rig", "symbol"})},
          {"thumbnail_artifact_id", text(1, 128)},
          {"target", targetSchema(commit ? QStringList{"new", "new_revision"}
                                         : QStringList{"new_revision"},
                                  commit)}};
}

QJsonObject renameShape() {
  return {{"kind", choice({"template", "pose_set"})},
          {"name", nameSchema()},
          {"new_name", nameSchema()},
          {"expected_file_revision", sharedRevisionSchema("sha256")}};
}

QJsonObject poseSetShape() {
  return {{"document_id", text(1, 128)},
          {"name", nameSchema()},
          {"target", targetSchema({"new", "new_revision"}, true)}};
}

QJsonObject deleteShape() {
  return {{"kind", choice({"template", "pose_set"})},
          {"name", nameSchema()},
          {"expected_file_revision", sharedRevisionSchema("sha256")},
          {"on_known_consumers", choice({"reject", "proceed"})}};
}

QJsonObject previewRequest() {
  QJsonObject properties{
      {"operation", choice({"library.publish", "library.pose_set.publish",
                            "library.rename", "library.delete"})},
      {"expected_revision", text(1, 128)}};
  for (const QJsonObject& shape :
       {publishShape(false), renameShape(), deleteShape()})
    for (auto it = shape.begin(); it != shape.end(); ++it)
      properties.insert(it.key(), it.value());
  // A template's kind (rig, symbol) for a publication, the item's kind for a
  // rename or delete.
  properties.insert("kind", choice({"rig", "symbol", "template", "pose_set"}));
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", properties},
          {"required", QJsonArray{"operation"}}};
}

QJsonObject committed(QJsonObject shape) {
  shape.insert("write_policy", choice({"write_through"}));
  shape.insert("plan_digest", sharedRevisionSchema("plan"));
  return shape;
}

QJsonArray keysOf(const QJsonObject& shape) {
  QJsonArray keys;
  for (const QString& key : shape.keys())
    if (key != "kind") keys.append(key);
  return keys;
}

}  // namespace

QString libraryLevelFolder(const QString& name, qint64 revision) {
  QString folder;
  for (const QChar character : name)
    folder += (character.unicode() < 128 &&
               (character.isLetterOrNumber() || character == ' ' ||
                character == '-' || character == '_'))
                  ? character
                  : QChar('_');
  folder = folder.trimmed();
  if (folder.isEmpty()) folder = "item";
  return folder + "_r" + QString::number(revision);
}

QByteArray libraryTemplateScene(QByteArray scene, const QString& folder) {
  // A scene saved on Windows spells its separators '\', which the scene file
  // escapes as "\\"; TFilePath reads either spelling on every platform.
  const QByteArray slash     = "\"$scenefolder/assets/";
  const QByteArray backslash = "\"$scenefolder\\\\assets\\\\";
  const QByteArray to = "\"$scenefolder/" + folder.toUtf8() + '/';
  const int coded =
      scene.count("$scenefolder/") + scene.count("$scenefolder\\\\");
  if (coded != scene.count(slash) + scene.count(backslash))
    throw Error("unsupported_level",
                "The scene names files outside its package assets; it cannot "
                "be published as a template.",
                {{"reason", "unpackaged_reference"}});
  scene.replace(slash, to);
  scene.replace(backslash, to);
  return scene;
}

QJsonArray libraryWriteOperations() {
  return {
      sharedDescriptor(
          "library.preview",
          "Plan a Library template or pose set revision, rename or "
          "delete; changes nothing. The plan lists every file with its current "
          "and planned "
          "revision, the level folders kept, recovery paths, known "
          "consumers and warnings, and the plan_digest the write takes.",
          {{"request", previewRequest()}}, {"request"}),
      operation("library.publish",
                "Publish a document's root sheet as a Library template. "
                "A new item (target mode new) or, after library.preview, a "
                "new revision with a fresh level folder; earlier folders stay "
                "for scenes that still read them. The document is read, not "
                "changed.",
                publishShape(true), {"document_id", "name", "kind", "target"},
                true),
      operation("library.pose_set.publish",
                "Publish the document's pose library as a Library pose set. "
                "A new item (target mode new) or, after library.preview, a "
                "new revision; the previous file stays in recovery. Worker "
                "poses carry no thumbnails. The document is read, not changed.",
                poseSetShape(), {"document_id", "name", "target"}, true),
      operation("library.rename",
                "Rename a Library template (default kind) or pose set, with "
                "its sidecar and icon. Identity, "
                "revision and level folder stay; takes the plan_digest of "
                "library.preview.",
                committed(renameShape()), keysOf(committed(renameShape())),
                true),
      operation("library.delete",
                "Move a Library template or pose set into recovery. "
                "Its sidecar, icon and unclaimed level folder go too; known "
                "consumers refuse it unless on_known_consumers is proceed. "
                "Takes the plan_digest of library.preview.",
                committed(deleteShape()), keysOf(committed(deleteShape())),
                true)};
}

void retireSettledRecovery(const Context& context,
                           const QStringList& operationIds) {
  const auto grant = context.sharedRoots.constFind(Role);
  if (operationIds.isEmpty() || grant == context.sharedRoots.constEnd() ||
      !grant->writable)
    return;
  QSet<QString> suffixes;
  for (const QString& id : operationIds)
    suffixes.insert('-' + sha256(id.toUtf8()).left(8));
  const QDir recovery(QDir(grant->path).filePath(RecoveryFolder));
  for (const QString& name :
       recovery.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
    if (suffixes.contains(name.right(9)))
      QDir(recovery.filePath(name)).removeRecursively();
}

QJsonValue executeLibraryWrite(Context& context, const QString& method,
                               const QJsonObject& params) {
  if (method == "library.preview") return previewLibraryWrite(context, params);
  if (method == "library.publish") return publishTemplate(context, params);
  if (method == "library.pose_set.publish")
    return publishPoseSet(context, params);
  if (method == "library.rename") return renameTemplate(context, params);
  if (method == "library.delete") return deleteTemplate(context, params);
  throw Error("method_not_found", "The Library write is not available.");
}

}  // namespace GroundzeroAutomation
