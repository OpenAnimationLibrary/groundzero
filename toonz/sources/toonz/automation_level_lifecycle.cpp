#include "automation_level_lifecycle.h"

#include "automation_cast.h"

#include "automation_consequences.h"
#include "automation_drawing.h"
#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_files.h"
#include "automation_hook.h"
#include "automation_scene_shared.h"
#include "automation_vector_regions.h"

#include "tgeometry.h"
#include "tcolorstyles.h"
#include "tstream.h"
#include "timage.h"
#include "tpalette.h"
#include "trasterimage.h"
#include "trop.h"
#include "ttoonzimage.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/hook.h"
#include "toonz/sceneproperties.h"

#include "toonz/levelproperties.h"
#include "toonz/levelset.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshsoundcolumn.h"
#include "toonz/txshsoundlevel.h"

#include <QElapsedTimer>
#include <QHash>
#include <QTemporaryDir>

#include <deque>
#include <new>
#include <utility>

namespace GroundzeroAutomation {
namespace {

constexpr qint64 MaxScannedCells = 1000000;
constexpr int MaxSheets          = 128;
constexpr int MaxUsageRows       = 256;

bool columnLocked(TXsheet& sheet, int index, TXshColumn& column) {
  TStageObject* object = sheet.getStageObjectTree()->getStageObject(
      TStageObjectId::ColumnId(index), false);
  return column.isLocked() || (object && object->isLocked());
}

// Breadth-first walk of the top sheet and every sub-xsheet reachable from it
// or from the cast, bounded by MaxScannedCells and MaxSheets.
class UsageScan final {
public:
  UsageScan(TXshLevel* level, const std::set<TFrameId>* frames)
      : m_level(level), m_frames(frames) {}

  LevelUsage run(ToonzScene& scene) {
    enqueue(scene.getXsheet(), nullptr);
    TLevelSet* cast = scene.getLevelSet();
    for (int index = 0; index < cast->getLevelCount(); ++index)
      if (TXshChildLevel* child = cast->getLevel(index)->getChildLevel())
        enqueue(child->getXsheet(), child);
    while (!m_queue.empty() && m_usage.complete) {
      const auto [sheet, owner] = m_queue.front();
      m_queue.pop_front();
      scanSheet(*sheet, owner);
    }
    m_usage.sheets = int(m_visited.size());
    return m_usage;
  }

private:
  void enqueue(TXsheet* sheet, TXshChildLevel* owner) {
    if (!sheet || m_visited.count(sheet)) return;
    if (int(m_visited.size()) == MaxSheets) {
      incomplete("sheet_limit");
      return;
    }
    m_visited.insert(sheet);
    m_queue.emplace_back(sheet, owner);
  }

  void incomplete(const QString& reason) {
    m_usage.complete = false;
    if (m_usage.reason.isEmpty()) m_usage.reason = reason;
  }

  bool matches(const TXshCell& cell) const {
    return cell.m_level.getPointer() == m_level &&
           (!m_frames || m_frames->count(cell.m_frameId));
  }

  void scanSheet(TXsheet& sheet, TXshChildLevel* owner) {
    for (int index = 0; index < sheet.getColumnCount() && m_usage.complete;
         ++index)
      scanColumn(sheet, owner, index);
  }

  // A sound source's clips, read through the clip list: a sound column's
  // getCell() allocates a cell per call.
  void scanSoundColumn(TXsheet& sheet, TXshChildLevel* owner, int index,
                       TXshSoundColumn& column) {
    LevelUsageColumn found{
        &sheet, owner, index, &column, columnLocked(sheet, index, column), {}};
    for (int clip = 0; clip < column.getClipCount(); ++clip) {
      const ColumnLevel* range = column.getClip(clip);
      if (range->getSoundLevel() != m_level) continue;
      for (int row = range->getVisibleStartFrame();
           row <= range->getVisibleEndFrame(); ++row)
        found.rows.push_back(row);
    }
    if (found.rows.empty()) return;
    m_usage.cells += qint64(found.rows.size());
    m_usage.columns.push_back(std::move(found));
  }

  void scanColumn(TXsheet& sheet, TXshChildLevel* owner, int index) {
    TXshColumn* entry = sheet.getColumn(index);
    if (!entry) return;
    if (TXshSoundColumn* sound = entry->getSoundColumn()) {
      if (m_level->getSoundLevel())
        scanSoundColumn(sheet, owner, index, *sound);
      return;
    }
    TXshCellColumn* column = entry->getCellColumn();
    int first = 0, last = -1;
    if (!column || !column->getRange(first, last)) return;
    m_scanned += qint64(last) - first + 1;
    if (m_scanned > MaxScannedCells) {
      incomplete("cell_limit");
      return;
    }
    LevelUsageColumn found{
        &sheet, owner, index, column, columnLocked(sheet, index, *entry), {}};
    for (int row = first; row <= last; ++row) {
      const TXshCell& cell = column->getCell(row);
      if (matches(cell)) found.rows.push_back(row);
      if (TXshChildLevel* child = cell.getChildLevel())
        enqueue(child->getXsheet(), child);
    }
    if (found.rows.empty()) return;
    m_usage.cells += qint64(found.rows.size());
    m_usage.columns.push_back(std::move(found));
  }

  TXshLevel* m_level;
  const std::set<TFrameId>* m_frames;
  qint64 m_scanned = 0;
  std::deque<std::pair<TXsheet*, TXshChildLevel*>> m_queue;
  std::set<TXsheet*> m_visited;
  LevelUsage m_usage;
};

QJsonObject usageRow(Document& document, const LevelUsageColumn& column) {
  const bool top = !column.sheetLevel;
  return {
      {"sheet_level_id",
       top ? QJsonValue() : QJsonValue(document.idForLevel(column.sheetLevel))},
      {"column_id", top ? QJsonValue(document.idForColumn(
                              column.sheet->getColumn(column.index)))
                        : QJsonValue()},
      {"column_index", column.index},
      {"locked", column.locked},
      {"cells", int(column.rows.size())},
      {"first_frame", column.rows.front()},
      {"last_frame", column.rows.back()}};
}

// ------------------------------------------------------------ settings

enum FormatBit { Vector = 1, ToonzRaster = 2, Rgba8 = 4, Meta = 8 };

struct SettingRule final {
  const char* name;
  int formats;
  bool needsClean;
};

const std::vector<SettingRule>& settingRules() {
  static const std::vector<SettingRule> rules{
      {"dpi", ToonzRaster | Rgba8, false},
      {"premultiply", Rgba8, false},
      {"white_transparent", Rgba8, false},
      {"antialias_softness", ToonzRaster | Rgba8, false},
      {"subsampling", ToonzRaster | Rgba8, true},
      // Linear (EXR) raster only; no admitted format is linear.
      {"color_space_gamma", 0, true}};
  return rules;
}

int formatBit(const TXshSimpleLevel& level) {
  if (level.getType() == PLI_XSHLEVEL) return Vector;
  if (level.getType() == TZP_XSHLEVEL) return ToonzRaster;
  if (level.getType() == META_XSHLEVEL) return Meta;
  return Rgba8;
}

QJsonValue settingValue(const TXshSimpleLevel& level, const QString& name) {
  const LevelProperties& properties = *level.getProperties();
  if (name == "dpi") {
    if (formatBit(level) & (Vector | Meta)) return QJsonValue();
    return properties.getDpiPolicy() == LevelProperties::DP_CustomDpi
               ? properties.getDpi().x
               : properties.getImageDpi().x;
  }
  if (name == "premultiply") return properties.doPremultiply();
  if (name == "white_transparent") return properties.whiteTransp();
  if (name == "antialias_softness") return properties.antialiasSoftness();
  if (name == "subsampling") return properties.getSubsampling();
  return properties.colorSpaceGamma();
}

// The reason a setting cannot be written now, or an empty string.
QString settingRefusal(bool readOnlyDocument, const TXshSimpleLevel& level,
                       const QString& name, bool locked) {
  for (const SettingRule& rule : settingRules()) {
    if (name != rule.name) continue;
    if (!(rule.formats & formatBit(level)))
      return rule.formats == 0 && !(formatBit(level) & (Vector | Meta))
                 ? "linear_raster_only"
                 : "not_applicable_to_format";
    if (readOnlyDocument) return "read_only_document";
    if (level.isReadOnly()) return "read_only_level";
    if (rule.needsClean && level.getProperties()->getDirtyFlag())
      return "unsaved_level";
    if (locked) return "locked_exposure";
    return QString();
  }
  throw Error("invalid_params", "Unknown level setting: " + name);
}

}  // namespace

bool LevelUsage::locked() const {
  for (const LevelUsageColumn& column : columns)
    if (column.locked) return true;
  return false;
}

LevelUsage scanLevelUsage(Document& document, TXshLevel* level,
                          const std::set<TFrameId>* frames) {
  return scanLevelUsage(*document.scene, level, frames);
}

LevelUsage scanLevelUsage(ToonzScene& scene, TXshLevel* level,
                          const std::set<TFrameId>* frames) {
  return UsageScan(level, frames).run(scene);
}

QJsonObject levelUsageJson(Document& document, const LevelUsage& usage) {
  QJsonArray rows;
  for (const LevelUsageColumn& column : usage.columns) {
    if (rows.size() == MaxUsageRows) break;
    rows.append(usageRow(document, column));
  }
  QJsonObject result{
      {"complete", usage.complete},
      {"cells", usage.cells},
      {"columns", int(usage.columns.size())},
      {"sheets", usage.sheets},
      {"rows", rows},
      {"rows_truncated", int(usage.columns.size()) > rows.size()}};
  if (!usage.complete) result.insert("incomplete_reason", usage.reason);
  return result;
}

namespace {

// Rewrite the given rows of one column run by run and compare every row of
// the column's former range with what was asked.
qint64 rewriteColumn(const LevelUsageColumn& usage, TXshLevel* replacement,
                     const TFrameId& frame) {
  TXshCellColumn& column = *usage.column;
  int first = 0, last = -1;
  column.getRange(first, last);
  std::vector<TXshCell> expected;
  for (int row = first; row <= last; ++row)
    expected.push_back(column.getCell(row));
  for (int row : usage.rows) {
    const TFrameId id =
        frame.isEmptyFrame() ? expected[row - first].m_frameId : frame;
    expected[row - first] =
        replacement ? TXshCell(replacement, id) : TXshCell();
  }
  for (size_t start = 0; start < usage.rows.size();) {
    size_t end = start + 1;
    while (end < usage.rows.size() &&
           usage.rows[end] == usage.rows[end - 1] + 1)
      ++end;
    const int row   = usage.rows[start];
    const int count = int(end - start);
    if (replacement) {
      if (!column.setCells(row, count, &expected[row - first]))
        throw Error("native_error", "A native cell write was refused.",
                    {{"column_index", usage.index}, {"frame", row}});
    } else {
      column.clearCells(row, count);
    }
    start = end;
  }
  for (int row = first; row <= last; ++row)
    if (!(column.getCell(row) == expected[row - first]))
      throw Error("native_error",
                  "The native cells differ from the planned rewrite.",
                  {{"column_index", usage.index}, {"frame", row}});
  return qint64(usage.rows.size());
}

}  // namespace

qint64 rewriteLevelUsage(const LevelUsage& usage, TXshLevel* replacement,
                         const TFrameId& frame) {
  qint64 rewritten = 0;
  for (const LevelUsageColumn& column : usage.columns)
    rewritten += rewriteColumn(column, replacement, frame);
  return rewritten;
}

void requireEditableUsage(Document& document, const LevelUsage& usage) {
  if (!usage.complete)
    throw Error("resource_limit",
                "The level's exposures exceed the scan bound of 1,000,000 "
                "cells or 128 sheets; no change relies on a partial scan.",
                {{"limit", usage.reason}});
  QJsonArray locked, ids;
  for (const LevelUsageColumn& column : usage.columns) {
    if (!column.locked || locked.size() == MaxUsageRows) continue;
    const QJsonObject row = usageRow(document, column);
    locked.append(row);
    if (row.value("column_id").isString()) ids.append(row.value("column_id"));
  }
  if (!locked.isEmpty())
    throw Error("locked",
                "Unlock every column that exposes the level; the change "
                "reaches all of its exposures.",
                {{"columns", locked}, {"column_ids", ids}});
}

QJsonObject levelSettingsReport(Document& document, TXshSimpleLevel* level,
                                const LevelUsage& usage) {
  return levelSettingsRecord(level, usage, bool(document.readOnly));
}

QJsonObject levelSettingsRecord(TXshSimpleLevel* level, const LevelUsage& usage,
                                bool readOnlyDocument) {
  const LevelProperties& properties = *level->getProperties();
  const bool raster                 = level->getType() != PLI_XSHLEVEL;
  QJsonObject result{
      {"dpi_policy", properties.getDpiPolicy() == LevelProperties::DP_CustomDpi
                         ? "custom"
                         : "image"},
      {"image_dpi_x", raster ? properties.getImageDpi().x : 0.0},
      {"image_dpi_y", raster ? properties.getImageDpi().y : 0.0},
      {"image_width_px", raster ? properties.getImageRes().lx : 0},
      {"image_height_px", raster ? properties.getImageRes().ly : 0},
      {"dirty", properties.getDirtyFlag()}};
  for (const SettingRule& rule : settingRules()) {
    const QString name = rule.name;
    const QString reason =
        settingRefusal(readOnlyDocument, *level, name, usage.locked());
    const bool applicable =
        reason != "not_applicable_to_format" && reason != "linear_raster_only";
    result.insert(
        name,
        QJsonObject{
            {"value", applicable ? settingValue(*level, name) : QJsonValue()},
            {"applicable", applicable},
            {"writable", reason.isEmpty()},
            {"reason", reason.isEmpty() ? QJsonValue() : QJsonValue(reason)}});
  }
  return result;
}

// ------------------------------------------------------ level.settings.set

namespace {

using namespace SceneShared;

[[noreturn]] void invalidParams(const QString& message, const QString& reason) {
  throw Error("invalid_params", message, {{"reason", reason}});
}

QString formatName(const TXshSimpleLevel& level) {
  if (level.getType() == PLI_XSHLEVEL) return "vector";
  if (level.getType() == TZP_XSHLEVEL) return "toonzRaster";
  if (level.getType() == META_XSHLEVEL) return "meta";
  return "rgba8";
}

// A vector, Toonz raster or RGBA level of the document: the formats the
// editable profile admits. Sound and sub-xsheet levels have their own owners.
TXshSimpleLevel* lifecycleLevel(Document& document, const QString& handle) {
  TXshLevel* level        = document.level(handle);
  TXshSimpleLevel* simple = level->getSimpleLevel();
  const int type          = simple ? simple->getType() : NO_XSHLEVEL;
  if (type != PLI_XSHLEVEL && type != TZP_XSHLEVEL && type != OVL_XSHLEVEL &&
      type != META_XSHLEVEL)
    throw Error("unsupported_level",
                "Only vector, Toonz raster and RGBA levels have a lifecycle "
                "here; sound and sub-xsheet levels belong to their own tools.",
                {{"level_id", handle}});
  return simple;
}

QJsonObject levelRecord(Document& document, TXshSimpleLevel* level) {
  return {{"level_id", document.idForLevel(level)},
          {"name", QString::fromStdWString(level->getName())},
          {"format", formatName(*level)}};
}

QString requestedName(Document& document, TXshSimpleLevel* level,
                      const QJsonObject& params) {
  if (!params.contains("name")) return QString();
  const QString name = nameParam(params);
  TXshLevel* holder =
      document.scene->getLevelSet()->getLevel(name.toStdWString());
  if (holder && holder != level)
    throw Error("name_conflict", "Another level already has that name.",
                {{"name", name}});
  return name;
}

void requireSettingsAdmitted(const TXshSimpleLevel* level,
                             const QJsonObject& settings) {
  for (auto entry = settings.begin(); entry != settings.end(); ++entry) {
    const QString reason = settingRefusal(false, *level, entry.key(), false);
    if (reason == "read_only_level")
      throw Error("locked", "The level is read-only.",
                  {{"setting", entry.key()}});
    if (!reason.isEmpty() && reason != "read_only_document")
      throw Error("unsupported_target",
                  "The setting does not apply to this level now.",
                  {{"setting", entry.key()},
                   {"format", formatName(*level)},
                   {"reason", reason}});
  }
}

// Premultiply and white transparency clear each other in the native popup;
// here turning one on while the other stays on needs an explicit coupling.
QStringList coupledClears(const TXshSimpleLevel& level,
                          const QJsonObject& settings,
                          const QString& coupling) {
  const bool premultiplyOn = settings.value("premultiply").toBool();
  const bool whiteOn       = settings.value("white_transparent").toBool();
  if (premultiplyOn && whiteOn)
    invalidParams("Premultiply and white transparency cannot both be on.",
                  "both_on");
  const LevelProperties& properties = *level.getProperties();
  const bool otherOn = (premultiplyOn && properties.whiteTransp() &&
                        !settings.contains("white_transparent")) ||
                       (whiteOn && properties.doPremultiply() &&
                        !settings.contains("premultiply"));
  if (!otherOn) return {};
  if (coupling != "clear_other")
    invalidParams(
        "The other of premultiply and white transparency is on; "
        "set coupling to clear_other to turn it off.",
        "coupling_required");
  return {premultiplyOn ? "white_transparent" : "premultiply"};
}

QJsonObject targetSettings(QJsonObject settings, const QStringList& cleared) {
  for (const QString& name : cleared) settings.insert(name, false);
  return settings;
}

QStringList changedSettings(const TXshSimpleLevel& level,
                            const QJsonObject& target) {
  QStringList changed;
  for (auto entry = target.begin(); entry != target.end(); ++entry) {
    const bool policy =
        entry.key() == "dpi" &&
        level.getProperties()->getDpiPolicy() != LevelProperties::DP_CustomDpi;
    if (policy || settingValue(level, entry.key()) != entry.value())
      changed.append(entry.key());
  }
  return changed;
}

}  // namespace

void applyLevelSetting(TXshSimpleLevel& level, const QString& name,
                       const QJsonValue& value) {
  LevelProperties& properties = *level.getProperties();
  if (name == "dpi") {
    properties.setDpiPolicy(LevelProperties::DP_CustomDpi);
    properties.setDpi(TPointD(value.toDouble(), value.toDouble()));
  } else if (name == "premultiply") {
    properties.setDoPremultiply(value.toBool());
  } else if (name == "white_transparent") {
    properties.setWhiteTransp(value.toBool());
  } else if (name == "antialias_softness") {
    properties.setDoAntialias(value.toInt());
  } else if (name == "subsampling") {
    properties.setSubsampling(value.toInt());
    level.invalidateFrames();
  } else {
    properties.setColorSpaceGamma(value.toDouble());
  }
}

namespace {

QJsonObject requestedSettings(const QJsonObject& params) {
  const QJsonObject settings = params.value("settings").toObject();
  if (settings.isEmpty())
    invalidParams("Name at least one setting.", "nothing_to_change");
  return settings;
}

QJsonArray topColumnIds(Document& document, const LevelUsage& usage) {
  QJsonArray ids;
  for (const LevelUsageColumn& column : usage.columns)
    if (!column.sheetLevel && ids.size() < MaxEntities)
      ids.append(document.idForColumn(column.sheet->getColumn(column.index)));
  return ids;
}

}  // namespace

LevelSettingsPlan planLevelSettings(const TXshSimpleLevel& level,
                                    const QJsonObject& params) {
  const QJsonObject settings = requestedSettings(params);
  requireSettingsAdmitted(&level, settings);
  LevelSettingsPlan plan;
  plan.cleared =
      coupledClears(level, settings, params.value("coupling").toString());
  plan.target  = targetSettings(settings, plan.cleared);
  plan.changed = changedSettings(level, plan.target);
  return plan;
}

int levelHookCount(const TXshSimpleLevel& level) {
  int count = 0;
  for (int index = 0; index < level.getHookSet()->getHookCount(); ++index)
    if (level.getHookSet()->getHook(index)) ++count;
  return count;
}

QJsonValue levelStageSize(const TXshSimpleLevel& level) {
  if (level.getType() == PLI_XSHLEVEL) return QJsonValue();
  const QJsonValue dpi = settingValue(level, "dpi");
  const TDimension res = level.getProperties()->getImageRes();
  if (dpi.toDouble() <= 0) return QJsonValue();
  return QJsonObject{{"width", res.lx / dpi.toDouble()},
                     {"height", res.ly / dpi.toDouble()}};
}

namespace {

QJsonValue setLevelSettings(Context& context, const QJsonObject& params) {
  Document& document           = getDocument(context, params);
  const QJsonValue handle      = params.value("level_id");
  TXshSimpleLevel* level       = lifecycleLevel(document, handle.toString());
  const LevelSettingsPlan plan = planLevelSettings(*level, params);
  const LevelUsage usage       = scanLevelUsage(document, level);
  if (!plan.changed.isEmpty()) requireEditableUsage(document, usage);
  QJsonObject result{
      {"level_id", handle},
      {"settings_before", levelSettingsReport(document, level, usage)},
      {"stage_size_in_before", levelStageSize(*level)},
      {"changed", QJsonArray::fromStringList(plan.changed)},
      {"coupled_cleared", plan.cleared.isEmpty()
                              ? QJsonValue()
                              : QJsonValue(plan.cleared.front())},
      {"exposures", usage.cells},
      {"columns", topColumnIds(document, usage)},
      {"hooks_moved_in_inches",
       plan.changed.contains("dpi") ? levelHookCount(*level) : 0}};
  if (!plan.changed.isEmpty()) context.markMutationStarted();
  for (const QString& setting : plan.changed)
    applyLevelSetting(*level, setting, plan.target.value(setting));
  result.insert("settings", levelSettingsReport(document, level, usage));
  result.insert("stage_size_in_after", levelStageSize(*level));
  result.insert("pixels_resampled", false);
  result.insert("camera_changed", false);
  return result;
}

// ------------------------------------------------------------ level.rename

QJsonValue renameLevel(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  TXshSimpleLevel* level =
      lifecycleLevel(document, params["level_id"].toString());
  const QString name   = requestedName(document, level, params);
  const QString before = QString::fromStdWString(level->getName());
  const bool renamed   = name != before;
  if (renamed) {
    context.markMutationStarted();
    if (!document.scene->getLevelSet()->renameLevel(level, name.toStdWString()))
      throw Error("native_error", "The native cast refused the new name.");
  }
  return QJsonObject{{"level", levelRecord(document, level)},
                     {"name_before", before},
                     {"renamed", renamed},
                     {"cast_id_kept", true}};
}

// --------------------------------------------------------- level.duplicate

QString levelExtension(const TXshSimpleLevel& level) {
  if (level.getType() == PLI_XSHLEVEL) return "pli";
  if (level.getType() == TZP_XSHLEVEL) return "tlv";
  if (level.getType() == META_XSHLEVEL) return "tzm";
  return "png";
}

QStringList applicableSettings(const TXshSimpleLevel& level) {
  QStringList names;
  for (const SettingRule& rule : settingRules())
    if (rule.formats & formatBit(level)) names.append(rule.name);
  return names;
}

// A full copy outside the cast: drawings, an independent palette, every
// level option, hooks, tags and cover; the cast id is the copy's own.
std::unique_ptr<TXshSimpleLevel> copyLevel(Context& context, Document& document,
                                           TXshSimpleLevel& source,
                                           const QString& name) {
  auto copy = std::make_unique<TXshSimpleLevel>(name.toStdWString());
  copy->setScene(document.scene.get());
  copy->setType(source.getType());
  copy->setPath(newLevelPath(context, levelExtension(source)), true);
  *copy->getProperties() = *source.getProperties();
  TPalette* palette =
      source.getPalette() ? source.getPalette()->clone() : nullptr;
  if (palette) copy->setPalette(palette);
  for (const TFrameId& frame : source.getFids()) {
    const TImageP image = source.getFrame(frame, false);
    if (!image)
      throw Error("asset_unavailable", "A source drawing could not be read.",
                  {{"drawing_id", drawingId(frame)}});
    TImageP clone(image->cloneImage());
    if (palette) clone->setPalette(palette);
    copy->setFrame(frame, clone);
  }
  *copy->getHookSet() = *source.getHookSet();
  copy->setCastTags(source.getCastTags());
  if (source.hasCastCover()) copy->setCastCover(source.getCastCover());
  copy->setDirtyFlag(true);
  return copy;
}

qint64 levelBytes(TXshSimpleLevel& level) {
  qint64 bytes =
      level.getPalette() ? 2 * AutomationStyleBytes + AutomationPageBytes : 0;
  for (const TFrameId& frame : level.getFids())
    bytes += automationImageBytes(level.getFrame(frame, false));
  return bytes;
}

// Register the copy, then require the scene's hook budgets; a refusal takes
// the copy out again, so nothing has changed.
void insertCopy(Context& context, Document& document, TXshSimpleLevel* copy) {
  TLevelSet* cast = document.scene->getLevelSet();
  if (!cast->insertLevel(copy))
    throw Error("native_error", "The native cast refused the copy.");
  try {
    validateAutomationHooks(*document.scene);
  } catch (...) {
    cast->removeLevel(copy, false);
    throw;
  }
  context.markMutationStarted();
}

QJsonValue duplicateLevel(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  TXshSimpleLevel* source =
      lifecycleLevel(document, params["level_id"].toString());
  const QString name = nameParam(params);
  if (document.scene->getLevelSet()->getLevel(name.toStdWString()))
    throw Error("name_conflict", "A level with that name already exists.",
                {{"name", name}});
  requireAssetGrowth(*document.scene, levelBytes(*source),
                     source->getFrameCount(), 1);
  auto copy = copyLevel(context, document, *source, name);
  insertCopy(context, document, copy.get());
  TXshSimpleLevel* result = copy.release();
  QJsonObject level       = levelRecord(document, result);
  level.insert("drawing_count", result->getFrameCount());
  return QJsonObject{
      {"level", level},
      {"source_level_id", params["level_id"]},
      {"settings_copied",
       QJsonArray::fromStringList(applicableSettings(*source))},
      {"hooks_copied", levelHookCount(*result)},
      {"palette", result->getPalette() ? "cloned" : "none"},
      {"cast_metadata",
       QJsonObject{{"cast_id", "new"},
                   {"tags", "copied"},
                   {"cover", source->hasCastCover() ? "copied" : "none"},
                   {"folder", "default"},
                   {"collections", "none"}}},
      {"exposed", false}};
}

// ------------------------------------------------------------ level.remove

void requirePolicyFields(const QJsonObject& params, const QString& policy) {
  const bool replace = policy == "replace";
  if (replace != params.contains("replacement_level_id") ||
      (!replace && params.contains("allow_type_change")))
    invalidParams(
        "replacement_level_id is required with replace and "
        "allowed only there, as is allow_type_change.",
        "policy_fields");
}

std::set<TFrameId> exposedFrames(const LevelUsage& usage) {
  std::set<TFrameId> frames;
  for (const LevelUsageColumn& column : usage.columns)
    for (int row : column.rows)
      frames.insert(column.column->getCell(row).m_frameId);
  return frames;
}

void requireReplacement(TXshSimpleLevel& level, TXshSimpleLevel& replacement,
                        const LevelUsage& usage, bool allowTypeChange) {
  if (&level == &replacement)
    invalidParams("Replace a level by a different level.", "same_level");
  if (level.getType() != replacement.getType() && !allowTypeChange)
    throw Error("unsupported_target",
                "The replacement has another format; set allow_type_change "
                "to accept that its exposures render as that format.",
                {{"reason", "type_change"},
                 {"format", formatName(level)},
                 {"replacement_format", formatName(replacement)}});
  QJsonArray missing;
  for (const TFrameId& frame : exposedFrames(usage))
    if (!replacement.isFid(frame) && missing.size() < MaxUsageRows)
      missing.append(drawingId(frame));
  if (!missing.isEmpty())
    throw Error("missing_drawing",
                "The replacement lacks drawings the level's exposures show.",
                {{"drawings", missing}});
}

int hookNumber(const std::string& handle) {
  if (handle.size() < 2 || handle[0] != 'H') return 0;
  bool ok          = false;
  const int number = QString::fromStdString(handle.substr(1)).toInt(&ok);
  return ok ? number : 0;
}

void appendHookUser(Document& document, const LevelUsageColumn& column,
                    TStageObject& object, int number, QJsonArray& users) {
  if (users.size() == MaxUsageRows) return;
  users.append(QJsonObject{
      {"sheet_level_id",
       column.sheetLevel ? QJsonValue(document.idForLevel(column.sheetLevel))
                         : QJsonValue()},
      {"column_index", column.index},
      {"object_id", column.sheetLevel
                        ? QJsonValue()
                        : QJsonValue(document.idForObject(&object))},
      {"hook_number", number}});
}

// Objects attached to a hook of the level's exposures: the column itself by
// its own handle, or a child by its parent handle. A replacement keeps them
// only when it defines the same hook.
QJsonArray hookUsers(Document& document, const LevelUsage& usage,
                     TXshSimpleLevel* replacement) {
  QJsonArray users;
  for (const LevelUsageColumn& column : usage.columns) {
    TStageObjectTree* tree = column.sheet->getStageObjectTree();
    TStageObject* owner =
        tree->getStageObject(TStageObjectId::ColumnId(column.index), false);
    if (!owner) continue;
    std::vector<std::pair<TStageObject*, int>> attached{
        {owner, hookNumber(owner->getHandle())}};
    for (TStageObject* child : owner->getChildren())
      attached.emplace_back(child, hookNumber(child->getParentHandle()));
    for (const auto& [object, number] : attached)
      if (number > 0 &&
          !(replacement && automationHookDefined(*replacement, number)))
        appendHookUser(document, column, *object, number, users);
  }
  return users;
}

int dormantMemberships(Document& document, const TXshLevel& level) {
  int count = 0;
  for (const auto& collection :
       document.scene->getProperties()->getCastCollections())
    if (collection.members.contains(level.getCastId())) ++count;
  return count;
}

void eraseLevelHandles(Document& document, TXshLevel* level) {
  for (auto entry = document.levels.begin(); entry != document.levels.end();) {
    if (entry.value() == level)
      entry = document.levels.erase(entry);
    else
      ++entry;
  }
}

void requireRemovable(Document& document, const LevelUsage& usage,
                      const QString& policy, TXshSimpleLevel* replacement) {
  if (!usage.complete) requireEditableUsage(document, usage);
  if (policy == "refuse" && usage.cells > 0)
    throw Error("in_use",
                "The level is exposed; choose clear or replace for its "
                "exposures.",
                {{"usage", levelUsageJson(document, usage)}});
  requireEditableUsage(document, usage);
  const QJsonArray users = hookUsers(document, usage, replacement);
  if (!users.isEmpty())
    throw Error("has_dependents",
                "Objects are attached to hooks of the level's exposures; "
                "the removal would move them.",
                {{"users", users}});
}

// A scene file can hold two levels of one name, and native removal drops the
// name from the cast's lookup with either. Renaming the level that is left
// to its own name through a free one enters it again, so name conflicts
// still see it.
void restoreSharedName(TLevelSet& cast, const std::wstring& name) {
  if (cast.getLevel(name)) return;
  for (TXshLevel* other : distinctLevels(&cast)) {
    if (other->getName() != name) continue;
    std::wstring free = name + L"_";
    while (cast.getLevel(free)) free += L"_";
    if (!cast.renameLevel(other, free) || !cast.renameLevel(other, name))
      throw Error("native_error", "The native cast lost a level's name.");
    return;
  }
}

// The removal record every policy reports before the level goes.
// LC-3 (contract w7-library-cast §3.2): a removal bound to the level's
// removal_digest from cast.removal.plan, and the collection policy a member
// level needs. Both are checked before anything changes; returns whether the
// level's memberships are dropped.
bool requireCastRemoval(Document& document, TXshLevel& level,
                        const QJsonObject& params) {
  const int memberships = dormantMemberships(document, level);
  if (memberships > 0 && !params.contains("collection_policy"))
    invalidParams(
        "The level is a collection member; set collection_policy drop or "
        "keep_dormant.",
        "collection_policy_required");
  if (params.contains("removal_digest")) {
    const QString current = automationRemovalDigest(document, &level);
    if (current.isEmpty())
      throw Error("resource_limit",
                  "The usage inventory is incomplete, so no removal digest "
                  "can be checked.",
                  {{"limit", "inventory"}, {"reason", "inventory_incomplete"}});
    if (current != params.value("removal_digest").toString())
      throw Error("revision_conflict",
                  "The level's usage, keep tag or collections changed since "
                  "cast.removal.plan; plan again.",
                  {{"scope", "plan"},
                   {"level_id", params.value("level_id")},
                   {"removal_digest", current}});
  }
  return memberships > 0 && params.value("collection_policy") == "drop";
}

// Remove the level's identity from every collection, comparing what the
// native setter stored; returns the memberships dropped.
int dropMemberships(Document& document, const TXshLevel& level) {
  TSceneProperties& properties = *document.scene->getProperties();
  auto collections             = properties.getCastCollections();
  int dropped                  = 0;
  for (auto& collection : collections)
    dropped += collection.members.removeAll(level.getCastId());
  properties.setCastCollections(collections);
  if (properties.getCastCollections() != collections)
    throw Error("native_error",
                "The native collections differ from the planned drop.");
  return dropped;
}

// Drop the level's collection memberships when the policy is drop, and report
// how many were dropped; keep_dormant leaves them, counted as dormant.
void applyCollectionPolicy(Document& document, const TXshLevel& level,
                           bool drop, QJsonObject& result) {
  const int dropped = drop ? dropMemberships(document, level) : 0;
  result.insert("collection_memberships_dropped", dropped);
  if (drop) result.insert("collection_memberships_dormant", 0);
}

QJsonObject removalRecord(Document& document, const QJsonObject& params,
                          TXshLevel& level, const LevelUsage& usage,
                          TXshSimpleLevel* replacement) {
  return {
      {"removed_level_id", params["level_id"]},
      {"name", QString::fromStdWString(level.getName())},
      {"exposure_policy", params.value("exposure_policy")},
      {"usage_before", levelUsageJson(document, usage)},
      {"replacement_level_id",
       replacement ? params["replacement_level_id"] : QJsonValue()},
      {"type_changed",
       replacement && replacement->getType() != level.getType()},
      {"collection_memberships_dormant", dormantMemberships(document, level)},
      {"files_deleted", 0},
      {"cast_ids_removed", 1}};
}

void dropFromCast(Document& document, TXshLevel* level) {
  eraseLevelHandles(document, level);
  document.soundSources.remove(level);
  TLevelSet* cast         = document.scene->getLevelSet();
  const std::wstring name = level->getName();
  cast->removeLevel(level);
  for (int index = 0; index < cast->getLevelCount(); ++index)
    if (cast->getLevel(index) == level)
      throw Error("native_error", "The native cast kept the removed level.");
  restoreSharedName(*cast, name);
}

// Clear each run of rows a sound source's clips cover, whole clips only.
void clearSoundClips(const LevelUsage& usage) {
  for (const LevelUsageColumn& column : usage.columns) {
    TXshSoundColumn* sound =
        column.sheet->getColumn(column.index)->getSoundColumn();
    for (size_t start = 0; start < column.rows.size();) {
      size_t end = start + 1;
      while (end < column.rows.size() &&
             column.rows[end] == column.rows[end - 1] + 1)
        ++end;
      sound->clearCells(column.rows[start], int(end - start));
      start = end;
    }
    column.sheet->updateFrameCount();
  }
}

// A sound source: refuse while a clip plays it, or clear its clips first;
// there is no replacement for a source.
QJsonValue removeSoundLevel(Context& context, Document& document,
                            TXshSoundLevel* level, const QJsonObject& params) {
  const QString policy = params.value("exposure_policy").toString();
  if (policy == "replace")
    invalidParams(
        "A sound source has no replacement; refuse while its clips play it "
        "or clear them.",
        "sound_level");
  requirePolicyFields(params, policy);
  const LevelUsage usage = scanLevelUsage(document, level);
  requireRemovable(document, usage, policy, nullptr);
  const bool drop    = requireCastRemoval(document, *level, params);
  QJsonObject result = removalRecord(document, params, *level, usage, nullptr);
  context.markMutationStarted();
  applyCollectionPolicy(document, *level, drop, result);
  clearSoundClips(usage);
  if (scanLevelUsage(document, level).cells != 0)
    throw Error("native_error",
                "The native sound columns kept a clip of the source.");
  result.insert("cells_cleared", usage.cells);
  result.insert("cells_replaced", 0);
  dropFromCast(document, level);
  return result;
}

QJsonValue removeLevel(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  if (TXshSoundLevel* sound =
          document.level(params["level_id"].toString())->getSoundLevel())
    return removeSoundLevel(context, document, sound, params);
  TXshSimpleLevel* level =
      lifecycleLevel(document, params["level_id"].toString());
  const QString policy = params.value("exposure_policy").toString();
  requirePolicyFields(params, policy);
  TXshSimpleLevel* replacement =
      policy == "replace"
          ? lifecycleLevel(document, params["replacement_level_id"].toString())
          : nullptr;
  const LevelUsage usage = scanLevelUsage(document, level);
  if (replacement)
    requireReplacement(*level, *replacement, usage,
                       params.value("allow_type_change").toBool());
  requireRemovable(document, usage, policy, replacement);
  const bool drop = requireCastRemoval(document, *level, params);
  QJsonObject result =
      removalRecord(document, params, *level, usage, replacement);
  context.markMutationStarted();
  applyCollectionPolicy(document, *level, drop, result);
  const qint64 rewritten = rewriteLevelUsage(usage, replacement);
  result.insert("cells_cleared", replacement ? 0 : rewritten);
  result.insert("cells_replaced", replacement ? rewritten : 0);
  dropFromCast(document, level);
  return result;
}

QJsonObject settingsSchema() {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties",
           QJsonObject{{"dpi", numberSchema(1, 2400)},
                       {"premultiply", QJsonObject{{"type", "boolean"}}},
                       {"white_transparent", QJsonObject{{"type", "boolean"}}},
                       {"antialias_softness", integerSchema(0, 100)},
                       {"subsampling", integerSchema(1, 100)},
                       {"color_space_gamma", numberSchema(0.1, 10)}}}};
}

QJsonObject handleSchema() {
  return {{"type", "string"},
          {"minLength", 1},
          {"maxLength", 128},
          {"pattern", "^[A-Za-z0-9_-]+$"}};
}

QJsonObject nameSchema() { return boundedNameSchema(128); }

// ------------------------------------------------------------ drawing.merge

constexpr int MaxMergeSources = 16;

struct MergeSource final {
  TXshSimpleLevel* level;
  TFrameId frame;
  TImageP image;
};

struct MergeRequest final {
  TXshSimpleLevel* level;
  TFrameId frame;
  TImageP image;
  QString format;
  QString mode;
  std::vector<MergeSource> sources;
  std::map<int, int> styleMap;
};

[[noreturn]] void refuseMergeFormat(const QString& format) {
  if (format == "toonzRaster")
    throw Error("unsupported_type",
                "Toonz raster drawings are not merged: the native Merge Tlv "
                "Levels renumbers frames and loses suffixes.",
                {{"reason", "toonz_raster_merge"}});
  throw Error("unsupported_type",
              "Every source must have the destination's format: vector with "
              "vector, rgba8 with rgba8.",
              {{"reason", "format_differs"}, {"format", format}});
}

MergeSource mergeSource(Document& document, const QJsonObject& entry) {
  TXshSimpleLevel* level = DrawingCommon::simpleLevel(document, entry);
  const TFrameId frame   = DrawingCommon::frameId(entry);
  return {level, frame, DrawingCommon::imageFor(level, frame)};
}

std::map<int, int> mergeStyleMap(const QJsonObject& params) {
  std::map<int, int> map;
  for (const QJsonValue& value : params.value("style_map").toArray()) {
    const QJsonObject entry = value.toObject();
    const int from          = entry.value("from").toInt();
    if (!map.emplace(from, entry.value("to").toInt()).second)
      invalidParams("A style appears more than once in style_map.",
                    "duplicate_style");
  }
  return map;
}

void requireMergeSources(const MergeRequest& request) {
  std::set<std::pair<TXshSimpleLevel*, TFrameId>> seen;
  bool otherLevel = false;
  for (const MergeSource& source : request.sources) {
    if (source.level == request.level && source.frame == request.frame)
      invalidParams("A source is the destination drawing itself.",
                    "same_drawing");
    if (!seen.emplace(source.level, source.frame).second)
      invalidParams("A source drawing is listed more than once.",
                    "duplicate_source");
    const QString format = DrawingCommon::imageFormat(source.image);
    if (format != request.format) refuseMergeFormat(format);
    otherLevel = otherLevel || source.level != request.level;
  }
  if (request.mode == "replace" && request.sources.size() != 1)
    invalidParams("replace takes exactly one source.", "replace_one_source");
  if (!request.styleMap.empty() && (!otherLevel || request.format != "vector"))
    invalidParams("style_map applies only to vector sources of another level.",
                  "style_map_unused");
}

MergeRequest mergeRequest(Document& document, const QJsonObject& params) {
  DrawingCommon::sharing(params);
  MergeRequest request;
  request.level  = DrawingCommon::simpleLevel(document, params);
  request.frame  = DrawingCommon::frameId(params);
  request.image  = DrawingCommon::imageFor(request.level, request.frame);
  request.format = DrawingCommon::imageFormat(request.image);
  if (request.format == "toonzRaster") refuseMergeFormat(request.format);
  request.mode = params.value("mode").toString();
  if (request.mode != "over" && request.mode != "under" &&
      request.mode != "replace")
    invalidParams("mode must be over, under or replace.", "mode");
  const QJsonArray sources = params.value("sources").toArray();
  if (sources.isEmpty() || sources.size() > MaxMergeSources)
    invalidParams("Name 1 to 16 sources.", "source_count");
  for (const QJsonValue& value : sources)
    request.sources.push_back(mergeSource(document, value.toObject()));
  request.styleMap = mergeStyleMap(params);
  requireMergeSources(request);
  if (request.level->isReadOnly())
    throw Error("locked", "The destination level is read-only.");
  const std::set<TFrameId> one{request.frame};
  requireEditableUsage(document, scanLevelUsage(document, request.level, &one));
  return request;
}

// Every style a source of another level uses (strokes and region paint)
// maps through style_map, or keeps its id, to an existing destination style
// of the right kind.
std::map<int, int> sourceStyleTable(const MergeRequest& request,
                                    const MergeSource& source) {
  const TVectorImageP image = source.image;
  std::set<int> used;
  image->getUsedStyles(used);
  std::set<int> strokeStyles;
  for (UINT index = 0; index < image->getStrokeCount(); ++index)
    strokeStyles.insert(image->getStroke(index)->getStyle());
  const bool foreign = source.level != request.level;
  TPalette* palette  = DrawingCommon::paletteFor(request.level);
  std::map<int, int> table{{0, 0}};
  QJsonArray missing;
  for (int style : used) {
    const auto mapped = request.styleMap.find(style);
    const int target =
        foreign && mapped != request.styleMap.end() ? mapped->second : style;
    TColorStyle* found =
        target < palette->getStyleCount() ? palette->getStyle(target) : nullptr;
    const bool fits =
        found && (!strokeStyles.count(style) || found->isStrokeStyle());
    if (!fits && missing.size() < MaxUsageRows)
      missing.append(QJsonObject{{"style_id", style}, {"to", target}});
    table[style] = target;
  }
  if (!missing.isEmpty())
    throw Error("unsupported_style",
                "Map every style of the source to an existing destination "
                "style of the same kind with style_map.",
                {{"reason", "missing_in_destination"}, {"styles", missing}});
  return table;
}

std::map<int, int> identityStyleTable(const TVectorImage& image) {
  std::set<int> used;
  image.getUsedStyles(used);
  std::map<int, int> table{{0, 0}};
  for (int style : used) table[style] = style;
  return table;
}

// A copy of the source whose styles are already the destination's.
TVectorImageP mappedSource(const MergeRequest& request,
                           const MergeSource& source) {
  TVectorImageP copy(TVectorImageP(source.image)->cloneImage());
  TVectorImageP mapped(new TVectorImage);
  mapped->setPalette(DrawingCommon::paletteFor(request.level));
  mapped->mergeImage(copy, TAffine(), sourceStyleTable(request, source));
  return mapped;
}

// Over: each source in list order goes above the result so far; under: each
// goes below it; replace: the copy of the one source.
TVectorImageP mergedVector(const MergeRequest& request,
                           VectorBase::PlanRequest& plan) {
  const TVectorImageP original = request.image;
  TVectorImageP result(original->cloneImage());
  if (request.mode == "replace") {
    plan.strokesRemoved = int(original->getStrokeCount());
    for (UINT index = 0; index < original->getStrokeCount(); ++index)
      plan.touchedIds.insert(original->getStroke(index)->getId());
    result = new TVectorImage;
    result->setPalette(DrawingCommon::paletteFor(request.level));
  }
  for (const MergeSource& source : request.sources) {
    TVectorImageP mapped = mappedSource(request, source);
    for (UINT index = 0; index < mapped->getStrokeCount(); ++index) {
      plan.touchedIds.insert(mapped->getStroke(index)->getId());
      plan.roleRequestedIds.insert(mapped->getStroke(index)->getId());
    }
    plan.strokesAdded += int(mapped->getStrokeCount());
    if (request.mode == "under") {
      mapped->mergeImage(result, TAffine(), identityStyleTable(*result));
      result = mapped;
    } else {
      result->mergeImage(mapped, TAffine(), identityStyleTable(*mapped));
    }
  }
  result->findRegions();
  return result;
}

void requireMergedBounds(const TVectorImage& image) {
  if (image.getStrokeCount() > DrawingCommon::kMaxStrokes)
    throw Error("resource_limit", "The merged drawing exceeds 4096 strokes.",
                {{"bound", "strokes_per_drawing"}});
  int points = 0;
  for (UINT index = 0; index < image.getStrokeCount(); ++index)
    points += image.getStroke(index)->getControlPointCount();
  if (points > 32768)
    throw Error("resource_limit",
                "The merged drawing exceeds 32768 control points.",
                {{"bound", "control_points_per_drawing"}});
}

TRasterImageP rasterOf(const TImageP& image) { return TRasterImageP(image); }

void requireSameGrid(const TRasterImageP& destination,
                     const TRasterImageP& source) {
  double dx = 0, dy = 0, sx = 0, sy = 0;
  destination->getDpi(dx, dy);
  source->getDpi(sx, sy);
  if (destination->getRaster()->getSize() != source->getRaster()->getSize() ||
      dx != sx || dy != sy || destination->getOffset() != source->getOffset())
    throw Error("unsupported_target",
                "rgba8 sources must have the destination's width, height, "
                "DPI and offset.",
                {{"reason", "raster_geometry_differs"}});
}

TImageP mergedRaster(const MergeRequest& request) {
  const TRasterImageP destination = rasterOf(request.image);
  TRasterImageP result            = TImageP(destination->cloneImage());
  for (const MergeSource& source : request.sources) {
    const TRasterImageP layer = rasterOf(source.image);
    requireSameGrid(destination, layer);
    if (request.mode == "replace") {
      result->getRaster()->copy(layer->getRaster());
    } else if (request.mode == "over") {
      TRop::over(result->getRaster(), layer->getRaster());
    } else {
      TRasterP below = layer->getRaster()->clone();
      TRop::over(below, result->getRaster());
      result->getRaster()->copy(below);
    }
  }
  result->setSavebox(result->getRaster()->getBounds());
  return TImageP(result.getPointer());
}

QJsonObject mergeResult(const MergeRequest& request, bool changed, bool dryRun,
                        const TImageP& image) {
  return {{"level_id", QJsonValue()},
          {"drawing_id", drawingId(request.frame)},
          {"format", request.format},
          {"changed", changed},
          {"dry_run", dryRun},
          {"content_digest", drawingContentDigest(image)},
          {"sources_merged", int(request.sources.size())},
          {"exposures_unchanged", true},
          {"scope", "detached"},
          {"sharing", "all_exposures"},
          {"undo_available", false}};
}

QJsonObject mergeVector(Context& context, const MergeRequest& request,
                        const ConsequenceRequest& consequences) {
  VectorBase::PlanRequest planRequest;
  const TVectorImageP original = request.image;
  const TVectorImageP merged   = mergedVector(request, planRequest);
  requireMergedBounds(*merged);
  TPalette* palette = DrawingCommon::paletteFor(request.level);
  const auto canonical =
      VectorBase::canonicalVector(context, merged, palette, request.frame);
  const auto plan =
      VectorBase::vectorPlan(*original, *canonical.image, planRequest);
  const bool changed =
      drawingContentDigest(TImageP(canonical.image.getPointer())) !=
      drawingContentDigest(request.image);
  const bool publish = changed && !consequences.dryRun;
  if (publish) requireAcceptedPlan(plan.plan, consequences);
  if (publish)
    DrawingCommon::publish(context, request.level, request.frame, canonical);
  const TImageP shown =
      publish ? TImageP(canonical.image.getPointer()) : request.image;
  QJsonObject result =
      mergeResult(request, publish, consequences.dryRun, shown);
  result.insert("topology_digest",
                publish ? plan.topologyAfter : plan.topologyBefore);
  result.insert("plan", plan.plan.reported);
  result.insert("plan_digest", plan.plan.digest);
  result.insert("stroke_count", int(TVectorImageP(shown)->getStrokeCount()));
  result.insert("geometry_indices_invalidated", publish);
  return result;
}

QJsonObject mergeRgba(Context& context, const MergeRequest& request,
                      const ConsequenceRequest& consequences) {
  const TImageP merged = mergedRaster(request);
  const bool changed =
      drawingContentDigest(merged) != drawingContentDigest(request.image);
  const bool publish = changed && !consequences.dryRun;
  if (!consequences.planDigest.isEmpty() ||
      !consequences.acceptLosses.isEmpty())
    invalidParams("rgba8 merges have no plan to quote or accept.", "no_plan");
  if (publish)
    DrawingCommon::publish(context, request.level, request.frame, merged);
  QJsonObject result = mergeResult(request, publish, consequences.dryRun,
                                   publish ? merged : request.image);
  result.insert("topology_digest", QJsonValue());
  result.insert("plan", QJsonValue());
  result.insert("plan_digest", QJsonValue());
  result.insert("stroke_count", 0);
  result.insert("geometry_indices_invalidated", false);
  return result;
}

QJsonValue mergeDrawings(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  const auto consequences =
      consequenceRequest(params, VectorBase::vectorLossKinds());
  const MergeRequest request = mergeRequest(document, params);
  QJsonObject result         = request.format == "vector"
                                   ? mergeVector(context, request, consequences)
                                   : mergeRgba(context, request, consequences);
  result.insert("level_id", params.value("level_id"));
  return result;
}

QJsonObject mergeSourceSchema() {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties",
           QJsonObject{{"level_id", handleSchema()},
                       {"drawing_id", DrawingCommon::drawingIdentity()}}},
          {"required", QJsonArray{"level_id", "drawing_id"}}};
}

QJsonObject styleMapSchema() {
  const QJsonObject entry{
      {"type", "object"},
      {"additionalProperties", false},
      {"properties", QJsonObject{{"from", integerSchema(0, 4095)},
                                 {"to", integerSchema(0, 4095)}}},
      {"required", QJsonArray{"from", "to"}}};
  return DrawingCommon::boundedArray(entry, 0, 256);
}

QJsonObject mergeProperties() {
  QJsonObject properties{
      {"document_id", textSchema()},
      {"level_id", handleSchema()},
      {"drawing_id", DrawingCommon::drawingIdentity()},
      {"sharing", enumSchema({"all_exposures"})},
      {"sources",
       DrawingCommon::boundedArray(mergeSourceSchema(), 1, MaxMergeSources)},
      {"mode", enumSchema({"over", "under", "replace"})},
      {"style_map", styleMapSchema()}};
  const QJsonObject consequences =
      consequenceInputProperties(VectorBase::vectorLossKinds());
  for (auto it = consequences.begin(); it != consequences.end(); ++it)
    properties.insert(it.key(), it.value());
  return properties;
}

// ------------------------------------------------------ level.canvas.resize

constexpr qint64 CanvasDeadlineMs = 10000;
constexpr int MaxCanvasRows       = 256;

const QStringList& canvasLossKinds() {
  static const QStringList kinds{"cropped_pixels", "clipped_pixels",
                                 "discarded_keys", "removed_style",
                                 "hooks_left_behind"};
  return kinds;
}

struct CanvasRequest final {
  TXshSimpleLevel* level = nullptr;
  QString format;
  TDimension before, after;
  TPointD dpi;
  // Where the old raster's lower left pixel lands in the new one.
  TPoint placement;
  // How far the artwork moves on the stage, in pixels of the level.
  TPointD shift;
  bool followHooks = false;
};

TDimension canvasSize(const QJsonObject& params) {
  const int width  = params.value("width").toInt();
  const int height = params.value("height").toInt();
  if (width < 1 || height < 1 || width > 8192 || height > 8192 ||
      qint64(width) * height > DrawingCommon::kMaxPixels)
    invalidParams(
        "The canvas must be at most 8192 pixels per axis and 16777216 pixels.",
        "canvas_size");
  return TDimension(width, height);
}

// The anchor's position of the old raster inside the new one, per axis:
// 0 at the low edge, the halved difference at the centre, the difference at
// the high edge, as the editor's Canvas Size places it.
int anchorAxis(const QString& anchor, const QString& low, const QString& high,
               int difference) {
  if (anchor.contains(low)) return 0;
  if (anchor.contains(high)) return difference;
  return difference / 2;
}

TPoint canvasPlacement(const QJsonObject& params, const TDimension& before,
                       const TDimension& after) {
  static const QStringList anchors{"bottom_left", "bottom", "bottom_right",
                                   "left",        "center", "right",
                                   "top_left",    "top",    "top_right"};
  const QString anchor = params.value("anchor").toString();
  if (!anchors.contains(anchor)) invalidParams("Unknown anchor.", "anchor");
  const QJsonObject offset = params.value("offset").toObject();
  const int dx = offset.value("x").toInt(), dy = offset.value("y").toInt();
  if (std::abs(dx) > 8192 || std::abs(dy) > 8192)
    invalidParams("offset is at most 8192 pixels per axis.", "offset");
  return TPoint(anchorAxis(anchor, "left", "right", after.lx - before.lx) + dx,
                anchorAxis(anchor, "bottom", "top", after.ly - before.ly) + dy);
}

// Every drawing has the level's size and DPI, so one placement fits all.
void requireUniformLevel(TXshSimpleLevel* level, const TDimension& size) {
  for (const TFrameId& frame : level->getFids()) {
    const TImageP image   = DrawingCommon::imageFor(level, frame);
    const TRasterP raster = image->raster();
    if (TRaster64P(raster) || TRasterFP(raster))
      throw Error("unsupported_precision",
                  "16-bit and float levels are not resized.",
                  {{"format", TRaster64P(raster) ? "rgba16" : "rgba_float"},
                   {"bit_depth", TRaster64P(raster) ? 16 : 32}});
    if (!raster || raster->getSize() != size)
      throw Error("unsupported_level",
                  "Every drawing must have the level's image size.",
                  {{"reason", "mixed_size"}, {"drawing_id", drawingId(frame)}});
  }
}

CanvasRequest canvasRequest(Document& document, const QJsonObject& params) {
  CanvasRequest request;
  request.level = lifecycleLevel(document, params.value("level_id").toString());
  if (request.level->getType() == PLI_XSHLEVEL)
    throw Error("unsupported_level",
                "Canvas Size changes rgba8 and Toonz raster levels only.",
                {{"reason", "vector_level"}});
  if (request.level->isEmpty())
    invalidParams("The level has no drawing to resize.", "empty_level");
  request.format                    = formatName(*request.level);
  const LevelProperties& properties = *request.level->getProperties();
  request.before                    = properties.getImageRes();
  request.dpi = properties.getDpiPolicy() == LevelProperties::DP_CustomDpi
                    ? properties.getDpi()
                    : properties.getImageDpi();
  requireUniformLevel(request.level, request.before);
  request.after     = canvasSize(params);
  request.placement = canvasPlacement(params, request.before, request.after);
  request.shift     = TPointD(
      request.placement.x - (request.after.lx - request.before.lx) / 2.0,
      request.placement.y - (request.after.ly - request.before.ly) / 2.0);
  const QString policy = params.value("hook_policy").toString();
  if (policy != "follow_artwork" && policy != "keep_coordinates")
    invalidParams("hook_policy is follow_artwork or keep_coordinates.",
                  "hook_policy");
  request.followHooks = policy == "follow_artwork";
  if (request.level->isReadOnly())
    throw Error("locked", "The level is read-only.");
  requireEditableUsage(document, scanLevelUsage(document, request.level));
  return request;
}

template <class Pixel>
qint64 croppedPixels(const TRasterPT<Pixel>& raster, const TRect& kept,
                     const Pixel& empty) {
  qint64 cropped = 0;
  for (int y = 0; y < raster->getLy(); ++y)
    for (int x = 0; x < raster->getLx(); ++x)
      if (!kept.contains(TPoint(x, y)) && !(raster->pixels(y)[x] == empty))
        ++cropped;
  return cropped;
}

struct ResizedDrawing final {
  TFrameId frame;
  TImageP image;
  qint64 cropped = 0;
  TRect savebox;
  QString digest;
};

// Keeps a raster locked in the image cache while it is read.
class ScopedRasterLock final {
public:
  explicit ScopedRasterLock(const TRasterP& raster) : m_raster(raster) {
    m_raster->lock();
  }
  ~ScopedRasterLock() { m_raster->unlock(); }
  ScopedRasterLock(const ScopedRasterLock&)            = delete;
  ScopedRasterLock& operator=(const ScopedRasterLock&) = delete;

private:
  TRasterP m_raster;
};

// The drawing on the new canvas: a new raster of the empty pixel with the
// old one copied in at the placement, never resampled; DPI kept.
ResizedDrawing resizedDrawing(const CanvasRequest& request,
                              const TFrameId& frame) {
  const TImageP image = DrawingCommon::imageFor(request.level, frame);
  const TRasterP old  = image->raster();
  const TRect kept    = TRect(request.after) - request.placement;
  ResizedDrawing result{frame, {}, 0, TRect(), {}};
  double dx = 0, dy = 0;
  ScopedRasterLock lock(old);
  if (const TToonzImageP toonz = image) {
    toonz->getDpi(dx, dy);
    TRasterCM32P raster(request.after);
    raster->fill(TPixelCM32());
    raster->copy(old, request.placement);
    result.cropped = croppedPixels<TPixelCM32>(old, kept, TPixelCM32());
    TRop::computeBBox(raster, result.savebox);
    if (result.savebox.isEmpty()) result.savebox = TRect(0, 0, 0, 0);
    TToonzImageP resized(raster, result.savebox);
    resized->setDpi(dx, dy);
    resized->setSubsampling(toonz->getSubsampling());
    resized->setPalette(toonz->getPalette());
    result.image = resized;
    return result;
  }
  const TRasterImageP rgba = image;
  rgba->getDpi(dx, dy);
  TRaster32P raster(request.after);
  raster->clear();
  raster->copy(old, request.placement);
  result.cropped = croppedPixels<TPixel32>(old, kept, TPixel32::Transparent);
  TRasterImageP resized(raster);
  resized->setDpi(dx, dy);
  resized->setSavebox(raster->getBounds());
  result.savebox = raster->getBounds();
  result.image   = resized;
  return result;
}

struct HookMove final {
  int index;
  Hook* hook;
  TFrameId frame;
  TPointD a, b;
};

// The moved keys as the native hooks sidecar writes and reads them (twice,
// to a fixed point), so a saved package reopens to the keys the level holds.
void canonicalHookMoves(Context& context, const HookSet& level,
                        std::vector<HookMove>& moves) {
  QTemporaryDir directory(context.scratchDirectory() + "/canvas-hooks-XXXXXX");
  if (!directory.isValid())
    throw Error("io_error", "Cannot create private hook preparation storage.");
  for (int pass = 0; pass < 2; ++pass) {
    HookSet moved(level);
    for (const HookMove& move : moves) {
      moved.getHook(move.index)->setAPos(move.frame, move.a);
      moved.getHook(move.index)->setBPos(move.frame, move.b);
    }
    const TFilePath path(
        directory.filePath(QString("pass%1.xml").arg(pass)).toStdWString());
    {
      TOStream output(path);
      output.openChild("hooks");
      moved.saveData(output);
      output.closeChild();
    }
    HookSet loaded;
    TIStream input(path);
    std::string tag;
    if (!input || !input.matchTag(tag) || tag != "hooks")
      throw Error("native_error", "The native hooks writer failed.");
    loaded.loadData(input);
    for (HookMove& move : moves) {
      move.a = loaded.getHook(move.index)->getAPos(move.frame);
      move.b = loaded.getHook(move.index)->getBPos(move.frame);
    }
  }
}

std::vector<HookMove> hookMoves(Context& context,
                                const CanvasRequest& request) {
  std::vector<HookMove> moves;
  HookSet& hooks = *request.level->getHookSet();
  for (int index = 0; index < hooks.getHookCount(); ++index) {
    Hook* hook = hooks.getHook(index);
    if (!hook) continue;
    for (const TFrameId& frame : request.level->getFids())
      if (hook->isKeyframe(frame))
        moves.push_back({index, hook, frame,
                         hook->getAPos(frame) + request.shift,
                         hook->getBPos(frame) + request.shift});
  }
  if (request.followHooks && request.shift != TPointD() && !moves.empty())
    canonicalHookMoves(context, hooks, moves);
  return moves;
}

struct CanvasPlan final {
  std::vector<ResizedDrawing> drawings;
  std::vector<HookMove> hooks;
  Plan plan;
};

QJsonObject canvasReport(const CanvasRequest& request,
                         const std::vector<ResizedDrawing>& drawings,
                         const std::vector<HookMove>& hooks, int rows) {
  QJsonArray drawingRows, hookRows;
  qint64 cropped = 0;
  for (const ResizedDrawing& drawing : drawings) {
    cropped += drawing.cropped;
    if (drawingRows.size() == rows) continue;
    drawingRows.append(QJsonObject{
        {"drawing_id", drawingId(drawing.frame)},
        {"cropped_pixels", double(drawing.cropped)},
        {"savebox", QJsonObject{{"x", drawing.savebox.x0},
                                {"y", drawing.savebox.y0},
                                {"width", drawing.savebox.getLx()},
                                {"height", drawing.savebox.getLy()}}},
        {"content_digest", drawing.digest}});
  }
  const bool moved = request.shift != TPointD();
  for (const HookMove& move : hooks)
    if (hookRows.size() < rows)
      hookRows.append(QJsonObject{{"drawing_id", drawingId(move.frame)},
                                  {"hook_id", move.hook->getId()},
                                  {"moved", moved && request.followHooks}});
  QJsonArray losses;
  if (cropped > 0) losses.append("cropped_pixels");
  if (moved && !request.followHooks && !hooks.empty())
    losses.append("hooks_left_behind");
  return {{"losses", losses},
          {"drawings", drawingRows},
          {"drawings_total", int(drawings.size())},
          {"cropped_pixels_total", double(cropped)},
          {"hooks", hookRows},
          {"placement", QJsonObject{{"x", request.placement.x},
                                    {"y", request.placement.y}}}};
}

// Every replacement and hook position is built before the first change; an
// allocation failure or the deadline changes nothing (DRW-12 #7, #8, F4).
CanvasPlan prepareCanvas(Context& context, const CanvasRequest& request,
                         const QElapsedTimer& timer) {
  CanvasPlan prepared;
  try {
    if (writeFaultFires(context, "native:canvas-prepare"))
      throw std::bad_alloc();
    for (const TFrameId& frame : request.level->getFids()) {
      prepared.drawings.push_back(resizedDrawing(request, frame));
      prepared.drawings.back().digest =
          drawingContentDigest(prepared.drawings.back().image);
    }
  } catch (const std::bad_alloc&) {
    throw Error("resource_limit",
                "The resized drawings could not be allocated; nothing changed.",
                {{"bound", "prepared_bytes"}});
  }
  prepared.hooks = hookMoves(context, request);
  if (timer.elapsed() > CanvasDeadlineMs)
    throw Error("deadline_exceeded",
                "Preparing the resize took longer than 10 s; nothing changed.",
                {{"deadline_ms", CanvasDeadlineMs}});
  const QJsonObject full =
      canvasReport(request, prepared.drawings, prepared.hooks, 1 << 30);
  QStringList unrequested;
  for (const QJsonValue& loss : full.value("losses").toArray())
    unrequested.append(loss.toString());
  prepared.plan = {
      canvasReport(request, prepared.drawings, prepared.hooks, MaxCanvasRows),
      planDigest(full), unrequested};
  return prepared;
}

// Replace each drawing in level order, then the hooks and the level's image
// resolution. A failure after the first replacement names what changed.
int commitCanvas(Context& context, const CanvasRequest& request,
                 const CanvasPlan& prepared) {
  int committed = 0;
  try {
    for (const ResizedDrawing& drawing : prepared.drawings) {
      if (committed > 0 && writeFaultFires(context, "native:canvas-commit"))
        throw Error("native_error", "A drawing replacement failed.");
      DrawingCommon::publish(context, request.level, drawing.frame,
                             drawing.image);
      ++committed;
    }
    if (writeFaultFires(context, "native:canvas-res"))
      throw Error("native_error", "The level resolution was not set.");
    if (request.followHooks)
      for (const HookMove& move : prepared.hooks) {
        move.hook->setAPos(move.frame, move.a);
        move.hook->setBPos(move.frame, move.b);
      }
    request.level->getProperties()->setImageRes(request.after);
    request.level->setDirtyFlag(true);
  } catch (const Error& error) {
    QJsonObject details = error.details;
    details.insert("committed_drawings", committed);
    throw Error(error.code, error.message, details);
  }
  return committed;
}

QJsonValue resizeCanvas(Context& context, const QJsonObject& params) {
  QElapsedTimer timer;
  timer.start();
  Document& document          = getDocument(context, params);
  const auto consequences     = consequenceRequest(params, canvasLossKinds());
  const CanvasRequest request = canvasRequest(document, params);
  const qint64 growth = qint64(request.level->getFrameCount()) *
                        (qint64(request.after.lx) * request.after.ly -
                         qint64(request.before.lx) * request.before.ly) *
                        4;
  requireAssetGrowth(*document.scene, growth);
  const bool noChange =
      request.after == request.before && request.placement == TPoint();
  const CanvasPlan prepared = prepareCanvas(context, request, timer);
  QJsonObject result        = prepared.plan.reported;
  const bool commit         = !noChange && !consequences.dryRun;
  if (commit) requireAcceptedPlan(prepared.plan, consequences);
  const int committed = commit ? commitCanvas(context, request, prepared) : 0;
  const auto size     = [](const TDimension& dimension) {
    return QJsonObject{{"width", dimension.lx}, {"height", dimension.ly}};
  };
  result.insert("dry_run", consequences.dryRun);
  result.insert("plan_digest", prepared.plan.digest);
  result.insert("changed", commit);
  result.insert("format", request.format);
  result.insert("size_before", size(request.before));
  result.insert("size_after", size(request.after));
  result.insert("dpi", QJsonObject{{"x", request.dpi.x}, {"y", request.dpi.y}});
  result.insert("artwork_offset_in",
                QJsonObject{{"x", request.shift.x / request.dpi.x},
                            {"y", request.shift.y / request.dpi.y}});
  result.insert("pixels_resampled", false);
  result.insert("dpi_changed", false);
  result.insert("camera_changed", false);
  result.insert("exposures_changed", false);
  result.insert("camera_fit",
                QJsonObject{{"width_in", request.after.lx / request.dpi.x},
                            {"height_in", request.after.ly / request.dpi.y},
                            {"xres", request.after.lx},
                            {"yres", request.after.ly}});
  result.insert("committed_drawings", committed);
  return result;
}

QJsonObject canvasProperties() {
  QJsonObject properties{
      {"document_id", textSchema()},
      {"level_id", handleSchema()},
      {"width", integerSchema(1, 8192)},
      {"height", integerSchema(1, 8192)},
      {"anchor",
       enumSchema({"bottom_left", "bottom", "bottom_right", "left", "center",
                   "right", "top_left", "top", "top_right"})},
      {"offset", QJsonObject{{"type", "object"},
                             {"additionalProperties", false},
                             {"properties",
                              QJsonObject{{"x", integerSchema(-8192, 8192)},
                                          {"y", integerSchema(-8192, 8192)}}},
                             {"required", QJsonArray{"x", "y"}}}},
      {"hook_policy", enumSchema({"follow_artwork", "keep_coordinates"})}};
  const QJsonObject consequences =
      consequenceInputProperties(canvasLossKinds());
  for (auto it = consequences.begin(); it != consequences.end(); ++it)
    properties.insert(it.key(), it.value());
  return properties;
}

}  // namespace

QJsonArray levelLifecycleOperations() {
  QJsonArray catalog;
  catalog.append(operation(
      "level.settings.set",
      "Change a level's interpretation settings: custom DPI, premultiply, "
      "white as transparent, antialias softness, subsampling and colour-space "
      "gamma, each only where the native level type and state admit it "
      "(level.inspect reports which). Turning premultiply or white "
      "transparency on while the other is on needs coupling clear_other. "
      "Never resamples pixels and never changes the camera.",
      {{"document_id", textSchema()},
       {"level_id", handleSchema()},
       {"settings", settingsSchema()},
       {"coupling", enumSchema({"none", "clear_other"})}},
      {"document_id", "level_id", "settings"}, true));
  catalog.append(operation(
      "level.rename",
      "Rename a level. Its handle, cast id and exposures stay; the name must "
      "not be another level's. Admitted under a locked exposure, since no "
      "picture changes.",
      {{"document_id", textSchema()},
       {"level_id", handleSchema()},
       {"name", nameSchema()}},
      {"document_id", "level_id", "name"}, true));
  catalog.append(operation(
      "level.duplicate",
      "Duplicate a level into a new, independent level: every drawing, a "
      "cloned palette, every setting, the hooks, tags and cover; a new cast "
      "id; exposed nowhere. Retarget exposures with cells.replace.",
      {{"document_id", textSchema()},
       {"level_id", handleSchema()},
       {"name", nameSchema()}},
      {"document_id", "level_id", "name"}, true));
  catalog.append(operation(
      "level.remove",
      "Remove a level from the cast with an explicit plan for its exposures "
      "in every sheet: refuse while it is exposed (the refusal lists them), "
      "clear them without shifting later cells, or replace them by the same "
      "drawings of another level (a sound source: refuse or clear its clips). "
      "Never deletes a file.",
      {{"document_id", textSchema()},
       {"level_id", handleSchema()},
       {"exposure_policy", enumSchema({"refuse", "clear", "replace"})},
       {"replacement_level_id", handleSchema()},
       {"allow_type_change", QJsonObject{{"type", "boolean"}}},
       {"removal_digest", QJsonObject{{"type", "string"},
                                      {"minLength", 64},
                                      {"maxLength", 64},
                                      {"pattern", "^[0-9a-f]{64}$"}}},
       {"collection_policy", enumSchema({"drop", "keep_dormant"})}},
      {"document_id", "level_id", "exposure_policy"}, true));
  catalog.append(operation(
      "drawing.merge",
      "Merge drawings into one drawing of the same format, keeping its id, "
      "suffix, hooks and exposures. mode over puts each source in list order "
      "above the result so far, under puts each below it, replace takes one "
      "source's content. Vector strokes keep groups and paint, through the "
      "plan protocol (dry_run, plan_digest, accept_losses); styles of another "
      "level's sources map through style_map or keep their ids. rgba8 "
      "sources must share the destination's size, DPI and offset and are "
      "composited premultiplied; they have no plan. Toonz raster is refused. "
      "Sources and palettes never change.",
      mergeProperties(),
      {"document_id", "level_id", "drawing_id", "sharing", "sources", "mode"},
      true));
  catalog.append(operation(
      "level.canvas.resize",
      "Change the canvas size of every drawing of an rgba8 or Toonz raster "
      "level, copying pixels into a new raster at a 9-point anchor plus a "
      "pixel offset: never resampling, never changing DPI, exposures or the "
      "camera (camera_fit gives what the editor's Set Camera would write). "
      "hook_policy follow_artwork moves the hooks with the artwork; "
      "keep_coordinates leaves them, the loss hooks_left_behind when the "
      "artwork moves. Pixels outside the new canvas are the loss "
      "cropped_pixels. Every replacement is prepared before the first "
      "change; dry_run returns the plan, and a plan with losses runs only "
      "with its plan_digest and accept_losses. artwork_offset_in is how far "
      "the artwork moves on the stage.",
      canvasProperties(),
      {"document_id", "level_id", "width", "height", "anchor", "offset",
       "hook_policy", "dry_run"},
      true));
  return catalog;
}

QJsonValue executeLevelLifecycle(Context& context, const QString& method,
                                 const QJsonObject& params) {
  static const std::map<QString, SceneShared::SceneHandler> handlers{
      {"level.settings.set", setLevelSettings},
      {"level.rename", renameLevel},
      {"level.duplicate", duplicateLevel},
      {"level.remove", removeLevel},
      {"drawing.merge", mergeDrawings},
      {"level.canvas.resize", resizeCanvas}};
  const auto handler = handlers.find(method);
  if (handler == handlers.end())
    throw Error("unknown_method", "Unknown level operation: " + method);
  return handler->second(context, params);
}

}  // namespace GroundzeroAutomation
