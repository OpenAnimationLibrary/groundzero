// The live intake domain (contract w4-live-fx, slices LI1 and LI2). Every
// refusal is decided before the core opens its block (R-U4): the rules are
// the detached tools' own functions, called on the live scene.

#include "automation_live_intake.h"

#include "automation_live_snapshot.h"

#include "automation_level_lifecycle.h"
#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_history.h"
#include "automation_intake.h"
#include "columncommand.h"
#include "iocommand.h"
#include "levelsettingsundo.h"

#include "tapp.h"
#include "tundo.h"
#include "toonz/levelproperties.h"
#include "toonz/levelset.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QTemporaryDir>

#include <memory>
#include <vector>
#include <QPointF>

namespace GroundzeroAutomation {
namespace Live {
namespace {

constexpr int MaxListedColumns = 16;

QString dpiPolicy(const LevelProperties& properties) {
  return properties.getDpiPolicy() == LevelProperties::DP_CustomDpi ? "custom"
                                                                    : "image";
}

// The vector, Toonz raster or RGBA level a live handle names (the formats
// level.settings.set admits).
TXshSimpleLevel* settingsLevel(SceneState& state, const QString& id) {
  TXshSimpleLevel* level = resolveLevel(state, id)->getSimpleLevel();
  const int type         = level ? level->getType() : NO_XSHLEVEL;
  if (type != PLI_XSHLEVEL && type != TZP_XSHLEVEL && type != OVL_XSHLEVEL)
    throw Error("unsupported_level",
                "Only vector, Toonz raster and RGBA levels have settings here; "
                "sound and sub-xsheet levels belong to their own tools.",
                {{"level_id", id}});
  return level;
}

QJsonArray rootColumnIds(SceneState& state, const LevelUsage& usage) {
  QJsonArray ids;
  for (const LevelUsageColumn& column : usage.columns)
    if (!column.sheetLevel && ids.size() < MaxListedColumns)
      ids.append(columnHandle(state, column.sheet->getColumn(column.index)));
  return ids;
}

// level.settings.set's usage rule (requireEditableUsage), with live handles.
void requireEditable(SceneState& state, const LevelUsage& usage) {
  if (!usage.complete)
    throw Error("resource_limit",
                "The level's exposures exceed the scan bound; no change relies "
                "on a partial scan.",
                {{"limit", usage.reason}});
  if (!usage.locked()) return;
  QJsonArray ids;
  for (const LevelUsageColumn& column : usage.columns)
    if (column.locked && !column.sheetLevel && ids.size() < MaxListedColumns)
      ids.append(columnHandle(state, column.sheet->getColumn(column.index)));
  throw Error("locked",
              "Unlock every column that exposes the level; the change reaches "
              "all of its exposures.",
              {{"column_ids", ids}});
}

// One Level Settings popup entry: the editor's own undo class, added after
// the field was written as the popup writes it.
void addUndo(TXshSimpleLevel* level, LevelSettingsUndo::Type type,
             const QVariant& before, const QVariant& after) {
  TUndoManager::manager()->add(
      new LevelSettingsUndo(level, type, before, after));
}

// Writes one planned field with level.settings.set's own function and adds
// the entries the popup adds for it (levelsettingspopup.cpp).
void writeField(TXshSimpleLevel* level, const QString& name,
                const QJsonValue& value) {
  LevelProperties& properties = *level->getProperties();
  if (name == "dpi") {
    const auto policy   = properties.getDpiPolicy();
    const TPointD prior = properties.getDpi();
    applyLevelSetting(*level, name, value);
    const TPointD now = properties.getDpi();
    addUndo(level, LevelSettingsUndo::DpiType, int(policy),
            int(LevelProperties::DP_CustomDpi));
    addUndo(level, LevelSettingsUndo::Dpi, QPointF(prior.x, prior.y),
            QPointF(now.x, now.y));
    return;
  }
  if (name == "premultiply") {
    const bool prior = properties.doPremultiply();
    applyLevelSetting(*level, name, value);
    addUndo(level, LevelSettingsUndo::DoPremulti, prior,
            properties.doPremultiply());
  } else if (name == "white_transparent") {
    const bool prior = properties.whiteTransp();
    applyLevelSetting(*level, name, value);
    addUndo(level, LevelSettingsUndo::WhiteTransp, prior,
            properties.whiteTransp());
  } else if (name == "antialias_softness") {
    const int prior = properties.antialiasSoftness();
    applyLevelSetting(*level, name, value);
    addUndo(level, LevelSettingsUndo::Softness, prior,
            properties.antialiasSoftness());
  } else if (name == "subsampling") {
    const int prior = properties.getSubsampling();
    applyLevelSetting(*level, name, value);
    addUndo(level, LevelSettingsUndo::Subsampling, prior,
            properties.getSubsampling());
  } else {
    const double prior = properties.colorSpaceGamma();
    applyLevelSetting(*level, name, value);
    level->invalidateFrames();
    addUndo(level, LevelSettingsUndo::ColorSpaceGamma, prior,
            properties.colorSpaceGamma());
  }
}

// The popup's notifications after its fields: the scene is dirtied and the
// stage caches dropped only by the fields that change geometry or pixels.
void notifySettings(SceneState& state, const QStringList& fields) {
  const bool dirties = fields.contains("dpi") ||
                       fields.contains("subsampling") ||
                       fields.contains("color_space_gamma");
  if (dirties) TApp::instance()->getCurrentScene()->setDirtyFlag(true);
  if (fields.contains("subsampling") || fields.contains("color_space_gamma"))
    rootSheet(state)->getStageObjectTree()->invalidateAll();
  // The popup also fires the current level's xshLevelChanged; Undo and Redo
  // of these entries fire it through LevelSettingsUndo.
  notifyLevelChanged(sceneOf(state));
}

// The coupled clear first, as the popup adds it before the field it serves.
QStringList orderedFields(const LevelSettingsPlan& plan) {
  QStringList fields;
  for (const QString& name : plan.changed)
    if (plan.cleared.contains(name)) fields.append(name);
  for (const QString& name : plan.changed)
    if (!plan.cleared.contains(name)) fields.append(name);
  return fields;
}

QJsonObject settingsResult(SceneState& state, const QString& id,
                           TXshSimpleLevel* level, const LevelUsage& usage,
                           const LevelSettingsPlan& plan) {
  return {{"level_id", id},
          {"settings_before", levelSettingsRecord(level, usage, false)},
          {"stage_size_in_before", levelStageSize(*level)},
          {"changed_settings", QJsonArray::fromStringList(plan.changed)},
          {"coupled_cleared", plan.cleared.isEmpty()
                                  ? QJsonValue()
                                  : QJsonValue(plan.cleared.front())},
          {"exposures", double(usage.cells)},
          {"columns", rootColumnIds(state, usage)},
          {"hooks_moved_in_inches",
           plan.changed.contains("dpi") ? levelHookCount(*level) : 0}};
}

// ------------------------------------------------------------ import (LI2)

constexpr int MaxLiveFrames  = 32;
constexpr int MaxRootColumns = 64;
constexpr int LastRow        = 999999;

struct Located final {
  QString root;
  QString path;  // canonical
  QString relative;
};

// R-F1: `relative` under the root labelled `label`, canonical, no escape.
Located insideRoot(const QList<LiveRoot>& roots, const QString& label,
                   const QString& relative) {
  for (const LiveRoot& root : roots) {
    if (root.label != label) continue;
    const QString path =
        QFileInfo(root.path + "/" + relative).canonicalFilePath();
    if (path == root.path || path.startsWith(root.path + "/"))
      return {root.label, path, path.mid(root.path.size() + 1)};
    throw Error("path_denied",
                "source_directory is not an existing folder inside the "
                "granted root.",
                {{"root", label}});
  }
  throw Error("path_denied", "No granted folder has that label.",
              {{"root", label}});
}

// The granted root holding an absolute path that may not exist yet: its
// nearest existing ancestor decides.
Located locateAbsolute(const QList<LiveRoot>& roots, const QString& path) {
  QString existing = QFileInfo(path).absoluteFilePath();
  QString tail;
  while (!QFileInfo::exists(existing)) {
    tail     = "/" + QFileInfo(existing).fileName() + tail;
    existing = QFileInfo(existing).absolutePath();
  }
  const QString full = QFileInfo(existing).canonicalFilePath() + tail;
  for (const LiveRoot& root : roots)
    if (full.startsWith(root.path + "/"))
      return {root.label, full, full.mid(root.path.size() + 1)};
  return {};
}

struct ImportRequest final {
  QString name;
  QString storage;
  QString exposure;
  int startFrame = 0;
  Located source;
};

// The detached intake.import's reference columns and PureRef snapshots are
// refused by name: the editor's own Load makes neither, and one undo step
// cannot set the column's flags and opacity (W7 LC-2 and LC-6).
void refuseDetachedOnly(const QJsonObject& params) {
  if (params.value("exposure").toString() == "reference_column")
    throw Error("invalid_params",
                "A reference column is made by the detached intake.import; "
                "the editor's Load makes ordinary columns only.",
                {{"reason", "reference_column_not_live"}});
  if (params.value("source_kind").toString() == "pureref_snapshot")
    throw Error("invalid_params",
                "A PureRef snapshot is imported by the detached "
                "intake.import, not through the editor's Load.",
                {{"reason", "pureref_snapshot_not_live"}});
}

ImportRequest importRequest(SceneState& state, const QJsonObject& params) {
  refuseDetachedOnly(params);
  const QList<LiveRoot> roots = liveRoots(state);
  if (roots.isEmpty())
    throw Error("permission_denied",
                "No folder is granted for live file tools.");
  if (params.contains("file_names") == params.contains("sequence_prefix") ||
      params.contains("sequence_prefix") !=
          params.contains("sequence_extension"))
    throw Error("invalid_params",
                "Give either file_names or sequence_prefix with "
                "sequence_extension.",
                {{"reason", "selection"}});
  ImportRequest request;
  request.name     = requiredString(params, "name");
  request.storage  = requiredString(params, "storage");
  request.exposure = requiredString(params, "exposure");
  if ((request.exposure == "new_column") != params.contains("start_frame"))
    throw Error("invalid_params",
                "start_frame is required with exposure new_column and refused "
                "otherwise (the editor's frame is never read).",
                {{"reason", "start_frame"}});
  request.startFrame = params.value("start_frame").toInt();
  if (request.storage == "link" && params.contains("file_names"))
    throw Error("invalid_params",
                "storage link needs a sequence the native level path reads "
                "back exactly.",
                {{"reason", "link_unavailable"}});
  request.source = insideRoot(roots, requiredString(params, "root"),
                              requiredString(params, "source_directory"));
  if (!QFileInfo(request.source.path).isDir())
    throw Error("invalid_path", "source_directory must name a folder.");
  return request;
}

// PRD-06 F5: a level of that name, dirty or clean, or of that file, refuses
// before any change, so the editor neither renames nor removes a level.
void requireNewLevel(SceneState& state, const QString& name,
                     const TFilePath& actual) {
  ToonzScene* scene = sceneOf(state);
  TLevelSet* levels = scene->getLevelSet();
  if (TXshLevel* level = levels->getLevel(name.toStdWString())) {
    TXshSimpleLevel* simple = level->getSimpleLevel();
    throw Error("name_conflict", "A level with that name already exists.",
                {{"reason", "exists"},
                 {"level_id", levelHandle(state, level)},
                 {"dirty", simple && simple->getDirtyFlag()}});
  }
  for (int index = 0; index < levels->getLevelCount(); ++index)
    if (scene->decodeFilePath(levels->getLevel(index)->getPath()) == actual)
      throw Error("name_conflict", "A level already loads that file.",
                  {{"reason", "same_path"},
                   {"level_id", levelHandle(state, levels->getLevel(index))}});
}

// Where a copy goes: the scene's import folder for the level, as the editor's
// Import puts it, inside a granted root.
TFilePath copyDestination(SceneState& state, const QString& prefix) {
  ToonzScene* scene = sceneOf(state);
  const TFilePath coded =
      scene->getImportedLevelPath(TFilePath((prefix + "..png").toStdWString()));
  const TFilePath actual = scene->decodeFilePath(coded);
  if (locateAbsolute(liveRoots(state), actual.getQString()).root.isEmpty())
    throw Error("path_denied",
                "The scene's import folder is outside the granted folders.",
                {{"reason", "destination"}});
  return actual;
}

void requireRoom(SceneState& state, const ImportRequest& request,
                 const StagedIntake& staged) {
  if (request.exposure != "new_column") return;
  if (rootSheet(state)->getColumnCount() >= MaxRootColumns)
    throw Error("resource_limit", "The root sheet already has 64 columns.",
                {{"limit", "root_columns"}});
  if (request.startFrame + int(staged.files.size()) - 1 > LastRow)
    throw Error("invalid_params",
                "The exposure ends past frame 999999, the last native row.",
                {{"reason", "frame_range"}});
}

TFrameId frameOf(const StagedSource& file, bool link) {
  return link ? TFrameId(file.number, QString(), file.digits)
              : TFrameId(file.number);
}

// The editor's Load with every question answered: one resource, LOAD,
// never rename, never convert, explicit row and column, the level's options
// and name given (D-LI-3).
IoCmd::LoadResourceArguments loadArguments(SceneState& state,
                                           const ImportRequest& request,
                                           const StagedIntake& staged,
                                           const TFilePath& path) {
  IoCmd::LoadResourceArguments args;
  IoCmd::LoadResourceArguments::ResourceData data(path);
  LevelOptions options;
  options.m_dpiPolicy = LevelOptions::DP_CustomDpi;
  options.m_dpi       = staged.dpi;
  data.m_options      = options;
  for (const StagedSource& file : staged.files)
    data.m_frameIdSet.push_back(frameOf(file, request.storage == "link"));
  args.resourceDatas = {data};
  args.importPolicy  = IoCmd::LoadResourceArguments::LOAD;
  args.renamePolicy  = IoCmd::LoadResourceArguments::RenamePolicy::NEVER;
  args.convertPolicy = IoCmd::LoadResourceArguments::ConvertPolicy::NEVER;
  args.row0          = request.startFrame;
  args.col0          = rootSheet(state)->getColumnCount();
  args.expose        = request.exposure == "new_column";
  args.levelName     = request.name.toStdWString();
  return args;
}

// The level the load added, checked against what intake.import would make:
// the name, the DPI, the frames and, when exposed, the cells (R-C3).
TXshSimpleLevel* loadedLevel(SceneState& state, const ImportRequest& request,
                             const StagedIntake& staged, int loaded) {
  TXshLevel* level =
      sceneOf(state)->getLevelSet()->getLevel(request.name.toStdWString());
  TXshSimpleLevel* simple = level ? level->getSimpleLevel() : nullptr;
  if (loaded != 1 || !simple || simple->getType() != OVL_XSHLEVEL ||
      simple->getFrameCount() != int(staged.files.size()) ||
      simple->getProperties()->getDpiPolicy() !=
          LevelProperties::DP_CustomDpi ||
      simple->getProperties()->getDpi().x != staged.dpi)
    throw Error("native_error",
                "The editor's load differs from intake.import's level.");
  return simple;
}

QJsonObject exposureJson(SceneState& state, const ImportRequest& request,
                         TXshSimpleLevel* level, int column) {
  if (request.exposure != "new_column") return {};
  TXsheet* sheet               = rootSheet(state);
  const int length             = level->getFrameCount();
  std::vector<TFrameId> frames = level->getFids();
  for (int row = 0; row < length; ++row) {
    const TXshCell cell = sheet->getCell(request.startFrame + row, column);
    if (cell.m_level.getPointer() != level || cell.m_frameId != frames[row])
      throw Error("native_error",
                  "The editor exposed the level differently from "
                  "intake.import.");
  }
  return {{"column_id", columnHandle(state, sheet->getColumn(column))},
          {"start_frame", request.startFrame},
          {"length", length}};
}

QJsonObject copiedJson(SceneState& state, const StagedIntake& staged,
                       const TFilePath& destination) {
  const Located place =
      locateAbsolute(liveRoots(state), destination.getParentDir().getQString());
  QJsonArray entries;
  for (const StagedSource& file : staged.files)
    entries.append(
        QJsonObject{{"number", file.number}, {"sha256", file.sha256}});
  return {{"root", place.root},
          {"directory", place.relative},
          {"entries", entries}};
}

QJsonArray conversionOf(const StagedIntake& staged) {
  QStringList steps;
  for (const StagedSource& file : staged.files)
    for (const QString& step : file.conversion)
      if (!steps.contains(step)) steps.append(step);
  return QJsonArray::fromStringList(steps);
}

// Removes published copies when the import stops before its commit.
class PlacedCopies final {
public:
  void keep() { m_files.clear(); }
  void set(QStringList files) { m_files = std::move(files); }
  ~PlacedCopies() {
    for (const QString& file : m_files) QFile::remove(file);
  }

private:
  QStringList m_files;
};

}  // namespace

QJsonObject liveLevelProperties(const TXshSimpleLevel& level) {
  const LevelProperties& properties = *level.getProperties();
  return {{"dpi_policy", dpiPolicy(properties)},
          {"dpi", QJsonArray{properties.getDpi().x, properties.getDpi().y}},
          {"image_dpi",
           QJsonArray{properties.getImageDpi().x, properties.getImageDpi().y}},
          {"premultiply", properties.doPremultiply()},
          {"white_transparent", properties.whiteTransp()},
          {"antialias_softness", properties.antialiasSoftness()},
          {"subsampling", properties.getSubsampling()},
          {"color_space_gamma", properties.colorSpaceGamma()}};
}

void writeLiveLevelProperties(SnapshotWriter& writer,
                              const TXshSimpleLevel& level) {
  const LevelProperties& properties = *level.getProperties();
  const auto pair = [&writer](const char* key, const TPointD& value) {
    writer.array(key, [&]() {
      writer.number(nullptr, value.x);
      writer.number(nullptr, value.y);
    });
  };
  writer.object("properties", [&]() {
    writer.string("dpi_policy", dpiPolicy(properties));
    pair("dpi", properties.getDpi());
    pair("image_dpi", properties.getImageDpi());
    writer.boolean("premultiply", properties.doPremultiply());
    writer.boolean("white_transparent", properties.whiteTransp());
    writer.integer("antialias_softness", properties.antialiasSoftness());
    writer.integer("subsampling", properties.getSubsampling());
    writer.number("color_space_gamma", properties.colorSpaceGamma());
  });
}

/// Change a level's settings in the open editor as one undo step.
/// Args:
///   state: The service's GUI-thread registry.
///   params: Level handle, settings, coupling, instance, epoch, operation and
///     expected document fingerprint.
/// Returns:
///   level.settings.set's domain fields (its `changed` list as
///   `changed_settings`), the live receipt fields and `history`.
QJsonObject levelSettingsSet(SceneState& state, const QJsonObject& params) {
  requireWritable(state, params);
  const QString id             = requiredString(params, "level_id");
  TXshSimpleLevel* level       = settingsLevel(state, id);
  const LevelSettingsPlan plan = planLevelSettings(*level, params);
  const LevelUsage usage       = scanLevelUsage(*sceneOf(state), level);
  if (!plan.changed.isEmpty()) requireEditable(state, usage);
  requireDocumentFresh(state, params);
  QJsonObject result       = settingsResult(state, id, level, usage, plan);
  const QStringList fields = orderedFields(plan);
  const CommitLabel label{"intake", params.value("operation_id").toString(),
                          "Level Settings"};
  result.insert(
      "history",
      fields.isEmpty()
          ? unchangedHistory(state)
          : commitBlock(state, label, [&]() {
              for (const QString& name : fields)
                writeField(level, name, plan.target.value(name));
              notifySettings(state, fields);
              if (!planLevelSettings(*level, params).changed.isEmpty())
                throw Error("native_error",
                            "The level settings differ "
                            "from level.settings.set's.");
            }));
  // R-C3: a settings edit changes the level records and nothing else.
  if (!fields.isEmpty()) {
    EditScope scope;
    scope.sections = {"levels"};
    ScopeCheck::verifyAfter(state, scope);
  }
  result.insert("settings", levelSettingsRecord(level, usage, false));
  result.insert("stage_size_in_after", levelStageSize(*level));
  result.insert("pixels_resampled", false);
  result.insert("camera_changed", false);
  result.insert("changed", !fields.isEmpty());
  result.insert("undo_entry_added", !fields.isEmpty());
  result.insert("before_fingerprint", params.value("expected_fingerprint"));
  result.insert("after_fingerprint", documentFingerprint(state));
  result.insert("observation_serial",
                refreshScene(state).value("observation_serial"));
  return result;
}

/// Import an 8-bit PNG sequence or file from a granted folder into the open
/// scene through the editor's own Load, as one undo step.
/// Args:
///   state: The service's GUI-thread registry.
///   params: intake.import's input narrowed by the live contract, with the
///     granted root's label, and the common live write fields.
/// Returns:
///   The level handle, exposure, copy manifest, receipt fields and history.
QJsonObject intakeImport(SceneState& state, const QJsonObject& params) {
  requireWritable(state, params);
  const ImportRequest request = importRequest(state, params);
  const bool link             = request.storage == "link";
  std::unique_ptr<QTemporaryDir> staging;
  TFilePath destination;
  QString prefix = params.value("sequence_prefix").toString();
  if (prefix.isEmpty())
    prefix = QFileInfo(params.value("file_names").toArray().at(0).toString())
                 .completeBaseName();
  if (!link) {
    destination          = copyDestination(state, prefix);
    const QString folder = destination.getParentDir().getQString();
    if (!QDir().mkpath(folder))
      throw Error("io_error", "Cannot create the scene's import folder.");
    staging = std::make_unique<QTemporaryDir>(folder + "/.gz-live-XXXXXX");
    if (!staging->isValid())
      throw Error("io_error", "Cannot create the import's staging folder.");
  }
  const StagedIntake staged = stageIntakeSources(
      request.source.path, params, staging ? staging->path() : QString(),
      {MaxLiveFrames, true, "live_format"});
  requireRoom(state, request, staged);
  const TFilePath path = link ? linkedIntakeLevelPath(staged) : destination;
  if (path.isEmpty())
    throw Error("invalid_params",
                "storage link needs a sequence the native level path reads "
                "back exactly.",
                {{"reason", "link_unavailable"}});
  requireNewLevel(state, request.name, path);
  if (!link)
    for (const StagedSource& file : staged.files)
      if (QFileInfo::exists(path.withFrame(TFrameId(file.number)).getQString()))
        throw Error("already_exists",
                    "A file of the copy already exists in the import folder.",
                    {{"name", file.name}});
  requireDocumentFresh(state, params);
  PlacedCopies placed;
  if (!link) placed.set(publishStagedCopies(staged, path));
  IoCmd::LoadResourceArguments args =
      loadArguments(state, request, staged, path);
  const int column = args.col0;
  int loaded       = 0;
  const CommitLabel label{"intake", params.value("operation_id").toString(),
                          "Import " + request.name.left(64)};
  QJsonObject result{{"name", request.name},
                     {"outcome", "created"},
                     {"storage", request.storage},
                     {"dpi_policy", params.value("dpi_policy")},
                     {"dpi", staged.dpi},
                     {"drawings", int(staged.files.size())},
                     {"conversion", conversionOf(staged)},
                     {"files_kept_on_undo", !link}};
  try {
    result.insert("history", commitBlock(state, label, [&]() {
                    // loadResources moves the person's frame to
                    // start_frame (R-X2): the core's editor context puts it
                    // back (no rows or columns move: the column is appended).
                    // The editor's Insert Column first: the Load's own undo
                    // only clears the cells of a column it did not insert
                    // (P-LI-4), so Undo of this step removes the column.
                    const QJsonObject reset = withEditorContext(
                        state, [&](const EditorContext&) {
                          if (args.expose) ColumnCmd::insertEmptyColumn(column);
                          loaded = IoCmd::loadResources(args, false);
                          return ContextRemap{};
                        });
                    if (!reset.isEmpty()) result.insert("context_reset", reset);
                  }));
  } catch (const Error& error) {
    // After a native change the level may load the copies: keep them.
    if (error.details.value("history").toObject().value("entries_added") != 0)
      placed.keep();
    throw;
  }
  placed.keep();
  // R-C3: an import adds a level and a column with its stage object and
  // column effect, and the native column insert keeps pose entries on their
  // columns (scene_content, AM-LC-2-2); the scene record and the settings
  // stay as they were.
  EditScope scope;
  scope.sections = {"levels", "columns", "stage_objects", "fx",
                    "scene_content"};
  ScopeCheck::verifyAfter(state, scope);
  // The import changed the membership: the refresh retires the old handles
  // first, so the result's handles and fingerprint are valid after it.
  refreshScene(state);
  TXshSimpleLevel* level = loadedLevel(state, request, staged, loaded);
  result.insert("level_id", levelHandle(state, level));
  const QJsonObject exposure = exposureJson(state, request, level, column);
  result.insert("exposure", exposure.isEmpty() ? QJsonValue() : exposure);
  result.insert("copied_files",
                link ? QJsonValue() : copiedJson(state, staged, path));
  result.insert("changed", true);
  result.insert("undo_entry_added", true);
  result.insert("before_fingerprint", params.value("expected_fingerprint"));
  result.insert("after_fingerprint", documentFingerprint(state));
  result.insert("observation_serial",
                refreshScene(state).value("observation_serial"));
  return result;
}

}  // namespace Live
}  // namespace GroundzeroAutomation
