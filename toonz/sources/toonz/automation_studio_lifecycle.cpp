#include "automation_drawing_common.h"
#include "automation_files.h"
#include "automation_journal.h"
#include "automation_palette_links.h"
#include "automation_shared.h"
#include "automation_shared_parse.h"
#include "automation_studio_write.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "tsimplecolorstyles.h"
#include "toonz/txshsimplelevel.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSet>
#include <QTemporaryDir>
#include <QUuid>

#include <algorithm>
#include <typeinfo>

namespace GroundzeroAutomation {
using namespace DrawingCommon;
namespace {

constexpr qint64 PaletteBytes = 4 * 1024 * 1024;
constexpr int TreeEntries     = 4096;
const QString RecoveryFolder  = ".groundzero-recovery";
const QStringList MetadataFiles{".DS_Store", "Thumbs.db", "desktop.ini"};

QString sha256(const QByteArray& bytes) {
  return QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QString digestOf(const QString& prefix, const QJsonObject& value) {
  return prefix + ':' +
         sha256(QJsonDocument(value).toJson(QJsonDocument::Compact));
}

QString palettePathOf(const QJsonObject& request) {
  const QStringList segments =
      sharedSegments(requiredString(request, "path"), false);
  if (!segments.last().endsWith(".tpl"))
    throw Error("invalid_path", "Studio palette paths name a .tpl file.");
  return segments.join('/');
}

// Everything a previewed shared write needs at commit, recomputed from the
// request each time so the commit can compare it with the preview.
struct Plan final {
  QJsonObject json;
  QString role, root, path, absolute, expected;
  QByteArray planned;
  QString destination;
  bool folder  = false;
  bool changes = true;
  QJsonArray changed, unchanged;
};

QJsonObject warningsFor(const QString& operation) {
  QJsonArray warnings{"editor_memory_can_overwrite"};
  if (operation == "studio_palette.move")
    warnings.append("path_consumers_unknown");
  if (operation == "studio_palette.delete")
    warnings.append("unknown_consumers_stop_updating");
  return {{"warnings", warnings}};
}

QJsonObject consumerSummary(Context& context, const QString& paletteId,
                            int& known) {
  if (paletteId.isEmpty()) {
    known = 0;
    return {{"consumers_digest", digestOf("consumers", {})},
            {"known_open_documents", 0},
            {"known_files", 0},
            {"completeness",
             QJsonObject{{"status", "partial"},
                         {"reasons",
                          QJsonArray{"unopened_scenes_outside_scanned_roots"}},
                         {"scanned", QJsonObject{{"directories", 0},
                                                 {"files_read", 0},
                                                 {"bytes_read", 0}}}}}};
  }
  const ConsumerSummary found = scanConsumers(
      context, {{"kind", "studio_palette"}, {"palette_id", paletteId}});
  known = found.openDocuments.size() + found.files.size();
  return {{"consumers_digest", found.digest},
          {"known_open_documents", found.openDocuments.size()},
          {"known_files", found.files.size()},
          {"completeness", found.completeness()}};
}

QString recoveryPlanPath(const QString& path) {
  return RecoveryFolder + "/<UTC>-<op8>/" + path + ".gzrecovery";
}

void finishPlan(Context& context, Plan& plan, const QString& operation,
                const QString& paletteId, const QJsonValue& styleChanges,
                bool decision) {
  int known                 = 0;
  const QJsonObject summary = consumerSummary(context, paletteId, known);
  QJsonObject json{
      {"operation", operation},
      {"targets", plan.json.value("targets")},
      {"recovery", plan.json.value("recovery")},
      {"palette_id", paletteId.isEmpty() ? QJsonValue() : paletteId},
      {"style_changes", styleChanges},
      {"consumers", summary},
      {"requires",
       QJsonObject{{"write_policy", "write_through"},
                   {"known_consumers_decision", decision && known > 0}}},
      {"warnings", warningsFor(operation).value("warnings")}};
  plan.json = json;
}

QJsonObject target(const Plan& plan, const QString& action,
                   const QJsonValue& planned, const QJsonValue& destination) {
  return {{"root", plan.role},
          {"path", plan.path},
          {"action", action},
          {"current_revision", plan.expected},
          {"planned_file_revision", planned},
          {"destination", destination}};
}

QJsonObject recovery(const Plan& plan) {
  return {{"root", plan.role},
          {"path", recoveryPlanPath(plan.path)},
          {"file_revision", plan.expected}};
}

void locateFile(Context& context, Plan& plan, const QJsonObject& request) {
  plan.role     = paletteRoleOf(request);
  plan.root     = writableSharedRoot(context, plan.role);
  plan.path     = palettePathOf(request);
  plan.absolute = resolveSharedPath(plan.root, plan.path.split('/'));
  if (!QFileInfo(plan.absolute).isWritable())
    throw Error("read_only", "The studio palette file is read-only.",
                {{"path", plan.path}});
}

StudioPaletteSource readPinned(Context& context, const Plan& plan,
                               const QJsonObject& request) {
  return readStudioPalette(context, plan.role, plan.path,
                           requiredString(request, "expected_file_revision"));
}

QByteArray serialized(Context& context, TPalette& palette) {
  QTemporaryDir directory(
      QDir(context.scratchDirectory()).filePath("studio-plan-XXXXXX"));
  const QString path = directory.filePath("planned.tpl");
  writeStudioPaletteFile(path, palette);
  QFile file(path);
  if (!directory.isValid() || !file.open(QIODevice::ReadOnly))
    throw Error("io_error", "Cannot read the planned palette bytes.");
  return file.readAll();
}

QJsonObject styleChanges(const QJsonArray& before, TPalette& after) {
  QJsonArray changed, added, typeChanged;
  for (int id = 0; id < after.getStyleCount(); ++id) {
    const TColorStyle* style = after.getStyle(id);
    if (id >= before.size()) {
      added.append(id);
      continue;
    }
    const QJsonObject old = before[id].toObject();
    if (!old.value("solid").toBool()) typeChanged.append(id);
    if (old.value("name").toString() !=
            QString::fromStdWString(style->getName()) ||
        old.value("color") != QJsonValue(colorJson(style->getMainColor())))
      changed.append(id);
  }
  return {{"changed", changed},
          {"added", added},
          {"type_changed", typeChanged},
          {"removed", QJsonArray()}};
}

void requireOwnPalette(const QJsonObject& summary) {
  if (summary.value("locked").toBool())
    throw Error("locked", "The studio palette is locked.",
                {{"kind", "palette_lock"}});
  if (!validPaletteId(summary.value("global_name").toString()))
    throw Error("unsupported_palette",
                "The file has no native studio palette id.",
                {{"reason", "no_palette_id"}});
}

// studio_palette.update: Replace with Current Palette, keeping the id.
Plan updatePlan(Context& context, const QJsonObject& request) {
  Plan plan;
  locateFile(context, plan, request);
  Document& document = context.document(requiredString(request, "document_id"));
  if (requiredString(request, "expected_revision") != document.revisionText())
    throw Error(
        "revision_conflict", "The document changed.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
  TPalette* level = paletteFor(simpleLevel(document, request));
  const StudioPaletteSource current = readPinned(context, plan, request);
  plan.expected                     = current.revision;
  requireOwnPalette(current.summary);
  const QJsonArray before = current.summary.value("styles").toArray();
  if (level->getStyleCount() < before.size())
    throw Error("unsupported_palette",
                "Every style id of the studio palette must remain; the level "
                "palette has fewer styles.",
                {{"reason", "would_remove_styles"}});
  if (level->isCleanupPalette() !=
      current.summary.value("cleanup_palette").toBool())
    throw Error("unsupported_palette",
                "A cleanup palette and a level palette do not replace each "
                "other.",
                {{"reason", "cleanup_mismatch"}});
  TPaletteP palette(level->clone());
  palette->setIsLocked(false);
  requirePublishablePalette(*palette);
  const QString id = current.summary.value("global_name").toString();
  rebindStudioPalette(*palette, id);
  plan.planned          = serialized(context, *palette);
  const QString planned = "sha256:" + sha256(plan.planned);
  plan.changes          = planned != plan.expected;
  plan.json             = {
      {"targets", QJsonArray{target(plan, "replace", planned, QJsonValue())}},
      {"recovery", QJsonArray{recovery(plan)}}};
  finishPlan(context, plan, "studio_palette.update", id,
             styleChanges(before, *palette), false);
  return plan;
}

QJsonObject requireOwnStyle(const QJsonObject& summary, int id,
                            const QString& paletteId) {
  const QJsonArray styles = summary.value("styles").toArray();
  if (id < 1 || id >= styles.size())
    throw Error("invalid_params", "A style id is outside the palette.",
                {{"style_id", id}});
  const QJsonObject style = styles[id].toObject();
  const QString global    = style.value("global_name").toString();
  if (!global.isEmpty() &&
      global != '-' + paletteId + '-' + QString::number(id))
    throw Error("unsupported_style",
                "Only the palette's own source styles take reference colors.",
                {{"style_id", id}, {"reason", "linked"}});
  return style;
}

bool channel(const QJsonValue& value, int maximum) {
  return value.isDouble() && value.toDouble() == value.toInt() &&
         value.toInt() >= 0 && value.toInt() <= maximum;
}

// One {style_id, color: {r, g, b}} entry, checked as the write's schema does.
QJsonObject colorEntry(const QJsonValue& value) {
  const QJsonObject entry = value.toObject();
  const QJsonObject rgb   = entry.value("color").toObject();
  const bool shaped =
      entry.size() == 2 && rgb.size() == 3 &&
      channel(entry.value("style_id"), 4095) &&
      entry.value("style_id").toInt() >= 1 && channel(rgb.value("r"), 255) &&
      channel(rgb.value("g"), 255) && channel(rgb.value("b"), 255);
  if (!shaped)
    throw Error("invalid_params",
                "Each color is {style_id 1-4095, color {r, g, b} 0-255}.");
  return entry;
}

// studio_palette.reference_colors.apply on the studio file itself.
Plan colorsPlan(Context& context, const QJsonObject& request) {
  Plan plan;
  locateFile(context, plan, request);
  const StudioPaletteSource current = readPinned(context, plan, request);
  plan.expected                     = current.revision;
  const QJsonObject& summary        = current.summary;
  requireOwnPalette(summary);
  if (summary.value("animated").toBool() ||
      summary.value("color_model").toBool() ||
      summary.value("cleanup_palette").toBool())
    throw Error("unsupported_palette",
                "Animated, cleanup and color-model palettes are not rewritten.",
                {{"reason", "out_of_profile"}});
  requireSourceStyles(summary.value("styles").toArray(), "none");
  const QString id = summary.value("global_name").toString();
  TPaletteP palette =
      rebuildStudioPalette(summary, plan.path.section('/', -1).chopped(4));
  QSet<int> seen;
  for (const QJsonValue& value : request.value("colors").toArray()) {
    const QJsonObject entry = colorEntry(value);
    const int style         = entry.value("style_id").toInt(-1);
    if (seen.contains(style))
      throw Error("invalid_params", "A style id is listed twice.",
                  {{"style_id", style}});
    seen.insert(style);
    requireOwnStyle(summary, style, id);
    const QJsonObject rgb = entry.value("color").toObject();
    TColorStyle* native   = palette->getStyle(style);
    const TPixel32 color(rgb.value("r").toInt(), rgb.value("g").toInt(),
                         rgb.value("b").toInt(), native->getMainColor().m);
    if (color == native->getMainColor()) {
      plan.unchanged.append(style);
      continue;
    }
    native->setMainColor(color);
    plan.changed.append(style);
  }
  plan.changes    = !plan.changed.isEmpty();
  QString planned = plan.expected;
  if (plan.changes) {
    plan.planned = serialized(context, *palette);
    planned      = "sha256:" + sha256(plan.planned);
  }
  plan.json = {
      {"targets", QJsonArray{target(plan, "replace", planned, QJsonValue())}},
      {"recovery", plan.changes ? QJsonArray{recovery(plan)} : QJsonArray()}};
  finishPlan(context, plan, "studio_palette.reference_colors.apply", id,
             QJsonObject{{"changed", plan.changed},
                         {"added", QJsonArray()},
                         {"type_changed", QJsonArray()},
                         {"removed", QJsonArray()}},
             false);
  return plan;
}

// The revision of a folder tree: every entry's relative name, kind, size and
// change time, at most 4096 entries.
QString treeRevision(const QString& directory) {
  QStringList lines;
  QStringList pending{QString()};
  while (!pending.isEmpty()) {
    const QString relative = pending.takeLast();
    QVector<EntryInfo> entries;
    const QString path =
        relative.isEmpty() ? directory : directory + '/' + relative;
    if (listApprovedDirectory(path, entries, TreeEntries + 1) !=
        ListResult::Listed)
      throw Error("io_error", "Cannot list the folder tree.");
    for (const EntryInfo& entry : entries) {
      const QString name = relative.isEmpty()
                               ? entry.fileName()
                               : relative + '/' + entry.fileName();
      if (lines.size() == TreeEntries)
        throw Error("resource_limit", "The folder tree has over 4096 entries.");
      lines.append(name + '\n' +
                   (entry.isSymLink() ? "l"
                    : entry.isDir()   ? "d"
                                      : "f") +
                   QString::number(entry.isFile() ? entry.size() : 0) + ' ' +
                   QString::number(entry.lastModified().toMSecsSinceEpoch()));
      if (entry.isDir() && !entry.isSymLink()) pending.append(name);
    }
  }
  lines.sort();
  return "tree:" + sha256(lines.join('\n').toUtf8());
}

// studio_palette.move: same root, never over an existing name.
Plan movePlan(Context& context, const QJsonObject& request) {
  Plan plan;
  plan.role = paletteRoleOf(request);
  plan.root = writableSharedRoot(context, plan.role);
  const QStringList source =
      sharedSegments(requiredString(request, "path"), false);
  plan.path          = source.join('/');
  plan.absolute      = resolveSharedPath(plan.root, source);
  plan.folder        = QFileInfo(plan.absolute).isDir();
  const QString name = requiredString(request, "new_name");
  if (!safeSharedName(name) || plan.folder == name.endsWith(".tpl"))
    throw Error("invalid_path",
                "new_name keeps the kind: a .tpl name for a palette, a plain "
                "name for a folder.");
  const QString folder   = request.value("destination_folder").toString();
  const QStringList into = sharedSegments(folder, true);
  if (into.size() + 1 > 16)
    throw Error("invalid_path", "Shared paths have at most 16 segments.");
  const QString destinationDir = sharedFolderPath(plan.root, folder);
  plan.destination             = folder.isEmpty() ? name : folder + '/' + name;
  if (plan.folder && (plan.destination + '/').startsWith(plan.path + '/'))
    throw Error("invalid_path", "A folder cannot move into itself.");
  if (plan.destination == plan.path)
    throw Error("invalid_params", "The destination is the source.");
  const bool caseOnly = foldedName(plan.destination) == foldedName(plan.path);
  if (!caseOnly && sharedFolderNames(destinationDir).contains(foldedName(name)))
    throw Error("already_exists", "The destination name exists.",
                {{"path", plan.destination}});
  if (!QFileInfo(plan.absolute).isWritable())
    throw Error("read_only", "The source is read-only.", {{"path", plan.path}});
  QString paletteId;
  if (plan.folder) {
    plan.expected = treeRevision(plan.absolute);
  } else {
    const StudioPaletteSource current =
        readStudioPalette(context, plan.role, plan.path, QString());
    plan.expected = current.revision;
    paletteId     = current.summary.value("global_name").toString();
    if (!validPaletteId(paletteId)) paletteId.clear();
  }
  const QString expected = requiredString(request, "expected_revision");
  if (!validRevisionText(expected, "sha256") &&
      !validRevisionText(expected, "tree"))
    throw Error("invalid_params",
                "expected_revision of a move is sha256:<64 hex> or "
                "tree:<64 hex>.");
  if (expected != plan.expected)
    throw Error("revision_conflict", "The source changed.",
                {{"scope", plan.folder ? "tree" : "shared_file"},
                 {"revision", plan.expected}});
  plan.json = {
      {"targets",
       QJsonArray{target(plan, "move",
                         plan.folder ? QJsonValue() : QJsonValue(plan.expected),
                         plan.destination)}},
      {"recovery", QJsonArray()}};
  finishPlan(context, plan, "studio_palette.move", paletteId, QJsonValue(),
             false);
  return plan;
}

// studio_palette.delete: into recovery, refused for known consumers unless
// the caller proceeds.
Plan deletePlan(Context& context, const QJsonObject& request) {
  Plan plan;
  locateFile(context, plan, request);
  const StudioPaletteSource current = readPinned(context, plan, request);
  plan.expected                     = current.revision;
  QString id = current.summary.value("global_name").toString();
  if (!validPaletteId(id)) id.clear();
  plan.json = {{"targets", QJsonArray{target(plan, "move_to_recovery",
                                             QJsonValue(), QJsonValue())}},
               {"recovery", QJsonArray{recovery(plan)}}};
  finishPlan(context, plan, "studio_palette.delete", id, QJsonValue(), true);
  const QJsonObject consumers = plan.json.value("consumers").toObject();
  const int known = consumers.value("known_open_documents").toInt() +
                    consumers.value("known_files").toInt();
  if (known > 0 && requiredString(request, "on_known_consumers") == "reject")
    throw Error("in_use",
                "Known documents or files use this studio palette; pass "
                "on_known_consumers proceed to delete it anyway.",
                {{"consumers", consumers}});
  return plan;
}

Plan planFor(Context& context, const QJsonObject& request) {
  const QString operation = requiredString(request, "operation");
  if (operation == "studio_palette.update") return updatePlan(context, request);
  if (operation == "studio_palette.reference_colors.apply")
    return colorsPlan(context, request);
  if (operation == "studio_palette.move") return movePlan(context, request);
  if (operation == "studio_palette.delete") return deletePlan(context, request);
  throw Error("invalid_params", "Unknown previewed operation.");
}

QJsonObject preview(Context& context, const QJsonObject& params) {
  const Plan plan = planFor(context, params.value("request").toObject());
  return {{"plan", plan.json}, {"plan_digest", digestOf("plan", plan.json)}};
}

// ---------------------------------------------------------------------------
// Commits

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
  const Plan plan      = planFor(context, requestOf(method, params));
  const QString digest = digestOf("plan", plan.json);
  if (digest != requiredString(params, "plan_digest"))
    throw Error("revision_conflict",
                "The shared state changed since the preview; preview again.",
                {{"scope", "plan"}, {"plan_digest", digest}});
  return plan;
}

// The recovery entry of one commit: .groundzero-recovery/<UTC>-<op8>/<path>.
QString recoveryPath(const Context& context, const Plan& plan) {
  const QString stamp =
      QDateTime::currentDateTimeUtc().toString("yyyyMMdd'T'HHmmsszzz'Z'");
  const QString operation = sha256(context.writeOperation.toUtf8()).left(8);
  return RecoveryFolder + '/' + stamp + '-' + operation + '/' + plan.path +
         ".gzrecovery";
}

QString makeRecoveryParent(const Plan& plan, const QString& relative) {
  const QString absolute = QDir(plan.root).filePath(relative);
  if (!QDir().mkpath(QFileInfo(absolute).absolutePath()))
    throw Error("io_error", "Cannot create the recovery folder.");
  return absolute;
}

void requireCurrent(const Plan& plan) {
  const QString now = hashSharedFile(plan.absolute, PaletteBytes).revision;
  if (now != plan.expected)
    throw Error("revision_conflict", "The studio palette changed.",
                {{"scope", "shared_file"}, {"file_revision", now}});
}

QJsonObject fileRow(const Plan& plan, const QString& action,
                    const QJsonValue& revision, const QJsonValue& destination) {
  return {{"root", plan.role},
          {"path", plan.path},
          {"action", action},
          {"previous_file_revision",
           plan.folder ? QJsonValue() : QJsonValue(plan.expected)},
          {"file_revision", revision},
          {"destination", destination}};
}

QJsonObject effects(const QJsonArray& files, const QJsonArray& recovered) {
  return {{"document", QJsonValue()},
          {"shared_files", files},
          {"recovery", recovered},
          {"native_undo", "none"}};
}

// The pinned replace of automation_files (N-F1): the target must still hash
// to the plan's revision; its bytes are kept at `kept` before the swap.
void replaceKeepingRecovery(Context& context, const Plan& plan,
                            const QString& staged, const QString& kept) {
  // Test-only (--test-write-fault studio:replace): the replace fails before it
  // touches the target.
  if (writeFaultFires(context, "studio:replace")) {
    QDir().rmpath(QFileInfo(kept).absolutePath());
    context.markMutationStarted();
    throw Error("io_error", "Cannot replace the studio palette.",
                {{"stage", "publish"},
                 {"recovery_path", QDir(plan.root).relativeFilePath(kept)}});
  }
  const ReplaceResult result =
      replaceApproved(staged, plan.absolute, kept, plan.expected);
  if (result != ReplaceResult::Replaced && !QFileInfo::exists(kept))
    QDir().rmpath(QFileInfo(kept).absolutePath());
  switch (result) {
  case ReplaceResult::Replaced:
    context.markMutationStarted();
    return;
  case ReplaceResult::Missing:
    throw Error("not_found", "The studio palette no longer exists.",
                {{"path", plan.path}});
  case ReplaceResult::TargetChanged:
    throw Error("revision_conflict",
                "The studio palette changed or is locked by another program.",
                {{"scope", "shared_file"}});
  case ReplaceResult::Unsupported:
    throw areaUnavailable(
        "io_error", "in_place_replace",
        {{"stage", "publish"}, {"reason", "replace_unavailable"}});
  case ReplaceResult::Failed:
    context.markMutationStarted();
    // details.system: the step of the replace and what the system said.
    throw Error("io_error", "Cannot replace the studio palette.",
                {{"stage", "publish"},
                 {"recovery_path", QDir(plan.root).relativeFilePath(kept)},
                 {"system", lastReplaceFailure()}});
  }
}

// The staged palette beside its target, removed on every exit (after the
// replace its name is gone). A plain file and not a QTemporaryFile: that
// keeps its handle open after close(), without sharing deletion, and Windows
// then refuses the replace its rename (a sharing violation).
struct StagedPalette final {
  QString path;
  ~StagedPalette() {
    if (!path.isEmpty()) QFile::remove(path);
  }
};

// Replace the file with the planned bytes, keeping the previous bytes as a
// recovery entry, then verify both (contract section 4, steps 3-8).
QJsonObject commitReplace(Context& context, const Plan& plan) {
  const QString planned = "sha256:" + sha256(plan.planned);
  if (!plan.changes)
    return {{"file_revision", plan.expected}, {"effects", effects({}, {})}};
  const QString directory = QFileInfo(plan.absolute).absolutePath();
  // replaceApproved swaps within one folder, so the staged file sits beside
  // the target under a hidden name that palette listings skip.
  QFile staged(QDir(directory).filePath(
      ".gz-stage-" + QUuid::createUuid().toString(QUuid::Id128) + ".tpl"));
  if (!staged.open(QIODevice::WriteOnly | QIODevice::NewOnly))
    throw Error("io_error", "Cannot stage the planned palette.");
  const StagedPalette cleanup{staged.fileName()};
  recordSharedStage(context, plan.role, plan.root, staged.fileName());
  const bool written =
      staged.write(plan.planned) == plan.planned.size() && staged.flush();
  staged.close();
  if (!written) throw Error("io_error", "Cannot stage the planned palette.");
  const QJsonObject reloaded = parseSharedFile(
      context, "studio_palette", plan.planned, "unsupported_palette");
  if (reloaded.value("global_name") != plan.json.value("palette_id"))
    throw Error("io_error", "The staged palette did not reload as planned.",
                {{"stage", "verify"}});
  SharedRootLock lock(context, plan.root, plan.role);
  const QString relative = recoveryPath(context, plan);
  const QString kept     = makeRecoveryParent(plan, relative);
  recordSharedIntent(context, plan.role, plan.root,
                     {sharedIntentFile(plan.path, plan.expected, planned),
                      sharedIntentFile(relative, QJsonValue(), plan.expected)},
                     relative.section('/', 0, 1));
  replaceKeepingRecovery(context, plan, staged.fileName(), kept);
  if (hashSharedFile(plan.absolute, PaletteBytes).revision != planned)
    throw Error("io_error", "The replaced palette does not hold the plan.",
                {{"stage", "verify"}, {"recovery_path", relative}});
  const QJsonArray recovered{QJsonObject{{"root", plan.role},
                                         {"path", relative},
                                         {"file_revision", plan.expected}}};
  return {
      {"file_revision", planned},
      {"effects",
       effects({fileRow(plan, "replaced", planned, QJsonValue())}, recovered)}};
}

QJsonObject commonResult(const Plan& plan, const QJsonObject& params) {
  return {{"root", plan.role},
          {"path", plan.path},
          {"palette_id", plan.json.value("palette_id")},
          {"previous_revision", plan.expected},
          {"consumers_digest",
           plan.json.value("consumers").toObject().value("consumers_digest")},
          {"plan_digest", params.value("plan_digest")}};
}

QJsonObject merged(QJsonObject result, const QJsonObject& more) {
  for (auto it = more.begin(); it != more.end(); ++it)
    result.insert(it.key(), it.value());
  return result;
}

QJsonObject updatePalette(Context& context, const QJsonObject& params) {
  const Plan plan = acceptedPlan(context, "studio_palette.update", params);
  return merged(commonResult(plan, params), commitReplace(context, plan));
}

QJsonObject applyColors(Context& context, const QJsonObject& params) {
  const Plan plan =
      acceptedPlan(context, "studio_palette.reference_colors.apply", params);
  QJsonObject result =
      merged(commonResult(plan, params), commitReplace(context, plan));
  result.insert("changed_style_ids", plan.changed);
  result.insert("unchanged_style_ids", plan.unchanged);
  return result;
}

void moveExclusive(const QString& from, const QString& to) {
  switch (publishApproved(from, to)) {
  case PublishResult::Published:
    return;
  case PublishResult::Exists:
    throw Error("already_exists", "The destination appeared.",
                {{"stage", "publish"}});
  case PublishResult::Unsupported:
  case PublishResult::Failed:
    throw Error("io_error", "Cannot move the entry.", {{"stage", "publish"}});
  }
}

QJsonObject movePalette(Context& context, const QJsonObject& params) {
  const Plan plan = acceptedPlan(context, "studio_palette.move", params);
  SharedRootLock lock(context, plan.root, plan.role);
  const QString now =
      plan.folder ? treeRevision(plan.absolute)
                  : hashSharedFile(plan.absolute, PaletteBytes).revision;
  if (now != plan.expected)
    throw Error("revision_conflict", "The source changed.",
                {{"scope", plan.folder ? "tree" : "shared_file"}});
  const QString destination = QDir(plan.root).filePath(plan.destination);
  const QString moved       = sharedPathRevision(plan.absolute);
  // A case-only rename names one entry on a case-folding file system.
  const bool caseOnly = foldedName(plan.destination) == foldedName(plan.path);
  recordSharedIntent(
      context, plan.role, plan.root,
      caseOnly
          ? QJsonArray{sharedIntentFile(plan.destination, moved, moved)}
          : QJsonArray{sharedIntentFile(plan.path, moved, QJsonValue()),
                       sharedIntentFile(plan.destination, QJsonValue(), moved)},
      {});
  context.markMutationStarted();
  if (foldedName(plan.destination) == foldedName(plan.path)) {
    const QString step = QFileInfo(destination).absolutePath() + "/.gz-move-" +
                         sha256(context.writeOperation.toUtf8()).left(8);
    moveExclusive(plan.absolute, step);
    moveExclusive(step, destination);
  } else {
    moveExclusive(plan.absolute, destination);
  }
  flushDirectory(QFileInfo(plan.absolute).absolutePath());
  flushDirectory(QFileInfo(destination).absolutePath());
  const QJsonValue revision =
      plan.folder ? QJsonValue() : QJsonValue(plan.expected);
  QJsonObject result = commonResult(plan, params);
  result.insert("file_revision", revision);
  result.insert("destination", plan.destination);
  result.insert(
      "effects",
      effects({fileRow(plan, "moved", revision, plan.destination)}, {}));
  return result;
}

QJsonObject deletePalette(Context& context, const QJsonObject& params) {
  const Plan plan = acceptedPlan(context, "studio_palette.delete", params);
  SharedRootLock lock(context, plan.root, plan.role);
  requireCurrent(plan);
  const QString relative = recoveryPath(context, plan);
  const QString kept     = makeRecoveryParent(plan, relative);
  recordSharedIntent(context, plan.role, plan.root,
                     {sharedIntentFile(plan.path, plan.expected, QJsonValue()),
                      sharedIntentFile(relative, QJsonValue(), plan.expected)},
                     relative.section('/', 0, 1));
  context.markMutationStarted();
  moveExclusive(plan.absolute, kept);
  flushDirectory(QFileInfo(plan.absolute).absolutePath());
  if (hashSharedFile(kept, PaletteBytes).revision != plan.expected)
    throw Error("io_error", "The recovery copy does not hold the palette.",
                {{"stage", "verify"}, {"recovery_path", relative}});
  QJsonObject result = commonResult(plan, params);
  result.insert("file_revision", QJsonValue());
  result.insert("recovery_path", relative);
  result.insert(
      "effects",
      effects({fileRow(plan, "moved_to_recovery", QJsonValue(), relative)},
              {QJsonObject{{"root", plan.role},
                           {"path", relative},
                           {"file_revision", plan.expected}}}));
  return result;
}

QJsonObject deleteFolder(Context& context, const QJsonObject& params) {
  const QString role = paletteRoleOf(params);
  const QString root = writableSharedRoot(context, role);
  const QStringList segments =
      sharedSegments(requiredString(params, "path"), false);
  if (segments == QStringList{"Global Palettes"})
    throw Error("invalid_path", "The Global Palettes folder stays.");
  const QString absolute = resolveSharedPath(root, segments);
  if (!QFileInfo(absolute).isDir())
    throw Error("not_found", "The folder does not exist.");
  SharedRootLock lock(context, root, role);
  QVector<EntryInfo> entries;
  if (listApprovedDirectory(absolute, entries, 64) != ListResult::Listed)
    throw Error("io_error", "Cannot list the folder.");
  for (const EntryInfo& entry : entries)
    if (!entry.isFile() || !MetadataFiles.contains(entry.fileName()))
      throw Error("already_exists",
                  "The folder is not empty; delete or move its entries first.",
                  {{"entry", entry.fileName()}});
  recordSharedIntent(
      context, role, root,
      {sharedIntentFile(segments.join('/'), sharedPathRevision(absolute),
                        QJsonValue())},
      {});
  context.markMutationStarted();
  for (const EntryInfo& entry : entries)
    QFile::remove(QDir(absolute).filePath(entry.fileName()));
  if (!QDir(QFileInfo(absolute).absolutePath())
           .rmdir(QFileInfo(absolute).fileName()))
    throw Error("io_error", "Cannot remove the folder.");
  const QString path = segments.join('/');
  return {
      {"root", role},
      {"path", path},
      {"removed", true},
      {"effects", effects({QJsonObject{{"root", role},
                                       {"path", path},
                                       {"action", "directory_removed"},
                                       {"previous_file_revision", QJsonValue()},
                                       {"file_revision", QJsonValue()},
                                       {"destination", QJsonValue()}}},
                          {})}};
}

// ---------------------------------------------------------------------------
// Descriptors

QJsonObject stringSchema(int minimum, int maximum,
                         const QString& pattern = {}) {
  QJsonObject schema{
      {"type", "string"}, {"minLength", minimum}, {"maxLength", maximum}};
  if (!pattern.isEmpty()) schema.insert("pattern", pattern);
  return schema;
}

QJsonObject pathSchema() {
  const QString segment = sharedSegmentPattern();
  return stringSchema(1, 1024, "^(?:" + segment + "/){0,15}" + segment + "$");
}

QJsonObject folderSchema() {
  const QString segment = sharedSegmentPattern();
  return stringSchema(0, 1024,
                      "^(?:" + segment + "(?:/" + segment + "){0,15})?$");
}

QJsonObject colorsSchema() {
  const QJsonObject rgb{{"type", "object"},
                        {"additionalProperties", false},
                        {"properties", QJsonObject{{"r", range(0, 255)},
                                                   {"g", range(0, 255)},
                                                   {"b", range(0, 255)}}},
                        {"required", QJsonArray{"r", "g", "b"}}};
  return boundedArray(
      QJsonObject{{"type", "object"},
                  {"additionalProperties", false},
                  {"properties",
                   QJsonObject{{"style_id", range(1, 4095)}, {"color", rgb}}},
                  {"required", QJsonArray{"style_id", "color"}}},
      1, 1024);
}

struct Shapes final {
  QJsonObject update, colors, move, remove;
};

Shapes shapes() {
  const QJsonObject role = choice({"studio_palettes", "project_palettes"});
  const QJsonObject file = sharedRevisionSchema("sha256");
  Shapes result;
  result.update = {{"document_id", stringSchema(1, 128)},
                   {"expected_revision", stringSchema(1, 128)},
                   {"level_id", stringSchema(1, 128)},
                   {"root", role},
                   {"path", pathSchema()},
                   {"expected_file_revision", file}};
  result.colors = {{"root", role},
                   {"path", pathSchema()},
                   {"expected_file_revision", file},
                   {"colors", colorsSchema()}};
  result.move   = {
      {"root", role},
      {"path", pathSchema()},
      {"destination_folder", folderSchema()},
      {"new_name", stringSchema(1, 120, "^" + sharedSegmentPattern() + "$")},
      {"expected_revision",
       stringSchema(69, 71, "^(sha256|tree):[0-9a-f]{64}$")}};
  result.remove = {{"root", role},
                   {"path", pathSchema()},
                   {"expected_file_revision", file},
                   {"on_known_consumers", choice({"reject", "proceed"})}};
  return result;
}

QJsonObject requestSchema(const Shapes& shapes) {
  QJsonObject properties{
      {"operation",
       choice({"studio_palette.update", "studio_palette.reference_colors.apply",
               "studio_palette.move", "studio_palette.delete"})}};
  for (const QJsonObject* shape :
       {&shapes.update, &shapes.colors, &shapes.move, &shapes.remove})
    for (auto it = shape->begin(); it != shape->end(); ++it)
      properties.insert(it.key(), it.value());
  // The colors of reference_colors.apply are checked by the plan builder.
  properties.insert("colors",
                    QJsonObject{{"type", "array"},
                                {"minItems", 1},
                                {"maxItems", 1024},
                                {"items", QJsonObject{{"type", "object"}}}});
  // update names the document revision, move the file or tree revision.
  properties.insert("expected_revision", stringSchema(1, 128));
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", properties},
          {"required", QJsonArray{"operation"}}};
}

QJsonObject writeShape(QJsonObject shape) {
  shape.insert("write_policy", choice({"write_through"}));
  shape.insert("plan_digest", sharedRevisionSchema("plan"));
  return shape;
}

QJsonArray keysOf(const QJsonObject& shape) {
  QJsonArray keys;
  for (const QString& key : shape.keys()) keys.append(key);
  return keys;
}

}  // namespace

QJsonArray studioLifecycleOperations() {
  const Shapes all = shapes();
  return {
      sharedDescriptor(
          "studio_palette.preview",
          "Plan an in-place studio palette write; changes nothing. "
          "The plan lists the "
          "targets with current and planned revisions, recovery paths, style "
          "changes, known consumers and warnings, and the plan_digest the "
          "write takes.",
          {{"request", requestSchema(all)}}, {"request"}),
      operation(
          "studio_palette.update",
          "Replace a studio palette with a level palette, keeping its id. "
          "Every style id must remain; takes the plan_digest of a "
          "preview. The previous bytes stay in recovery.",
          writeShape(all.update), keysOf(writeShape(all.update)), true),
      operation("studio_palette.reference_colors.apply",
                "Recolor a studio palette's own solid styles in place. "
                "Set the RGB of the studio palette's own solid styles, keeping "
                "ids and alpha; takes the plan_digest of a preview. The "
                "previous bytes stay in recovery.",
                writeShape(all.colors), keysOf(writeShape(all.colors)), true),
      operation("studio_palette.move",
                "Move or rename a studio palette or folder within its root. "
                "Move or rename a studio palette or folder within its root, "
                "never over an existing name; ids are unchanged. Takes the "
                "plan_digest of a preview.",
                writeShape(all.move), keysOf(writeShape(all.move)), true),
      operation("studio_palette.delete",
                "Move a studio palette into its root's recovery folder. "
                "Move a studio palette into the root's recovery folder; known "
                "consumers refuse it unless on_known_consumers is proceed. "
                "Takes the plan_digest of a preview.",
                writeShape(all.remove), keysOf(writeShape(all.remove)), true),
      operation("studio_palette.folder.delete",
                "Remove an empty studio palette folder. "
                "Remove an empty studio palette folder (only .DS_Store, "
                "Thumbs.db or desktop.ini in it); never the root or Global "
                "Palettes.",
                {{"root", choice({"studio_palettes", "project_palettes"})},
                 {"path", pathSchema()}},
                {"root", "path"}, true)};
}

QJsonValue executeStudioLifecycle(Context& context, const QString& method,
                                  const QJsonObject& params) {
  if (method == "studio_palette.preview") return preview(context, params);
  if (method == "studio_palette.update") return updatePalette(context, params);
  if (method == "studio_palette.reference_colors.apply")
    return applyColors(context, params);
  if (method == "studio_palette.move") return movePalette(context, params);
  if (method == "studio_palette.delete") return deletePalette(context, params);
  if (method == "studio_palette.folder.delete")
    return deleteFolder(context, params);
  throw Error("method_not_found", "The studio palette write is not available.");
}

}  // namespace GroundzeroAutomation
