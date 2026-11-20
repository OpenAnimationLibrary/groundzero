// The live intake domain (contract w4-live-fx, slices LI1 and LI2). Every
// refusal is decided before the core opens its block (R-U4): the rules are
// the detached tools' own functions, called on the live scene.

#include "automation_live_intake.h"

#include "automation_level_lifecycle.h"
#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_history.h"
#include "levelsettingsundo.h"

#include "tapp.h"
#include "tundo.h"
#include "toonz/levelproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QJsonArray>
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
  // SEAM (core 853ccae19, not on this base): the popup also fires the
  // current level's xshLevelChanged; at merge this becomes
  //   notifyLevelChanged(sceneOf(state));
  // Undo and Redo of these entries fire it through LevelSettingsUndo.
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
          {"settings_before", levelSettingsReport(level, usage, false)},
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

// R-C3: the edit changed nothing outside its declared document sections.
void requireScope(SceneState& state, const QJsonObject& before,
                  const QStringList& scope) {
  QJsonArray outside;
  for (const QString& part : documentDifferences(state, before))
    if (!scope.contains(part)) outside.append(part);
  if (!outside.isEmpty())
    throw Error("native_error",
                "The live edit changed the document outside its scope.",
                {{"sections", outside}});
}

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
  const QJsonObject parts  = documentParts(state);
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
  requireScope(state, parts, {"levels", "history_generation"});
  result.insert("settings", levelSettingsReport(level, usage, false));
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

}  // namespace Live
}  // namespace GroundzeroAutomation
