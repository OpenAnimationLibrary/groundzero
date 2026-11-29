// Template packages of sub-xsheets (contracts scene-structure X3 and section
// 4.3, w6-structure SA-12 and SA-19): subxsheet.export_package publishes one
// definition as a verified package; subxsheet.create with a package source
// nests such a package (or any package this workspace registered) as a new
// definition.
#include "automation_subxsheet.h"
#include "automation_curve_data.h"
#include "automation_drawing.h"
#include "automation_files.h"
#include "automation_package.h"
#include "automation_palette_types.h"
#include "automation_scene_host.h"
#include "automation_scene_shared.h"

#include "tcolorstyles.h"
#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tpalette.h"
#include "toonz/levelset.h"
#include "toonz/poselibrary.h"
#include "toonz/sceneproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QFileInfo>
#include <QSet>

#include <algorithm>
#include <set>

namespace GroundzeroAutomation {
using SceneShared::getDocument;
using SceneShared::newLevelPath;

namespace {

constexpr int MaxRow = 999999;

// Every level the definition's sheet shows, in it and in every sheet below.
std::set<TXshLevel*> usedLevels(TXshChildLevel* definition) {
  std::set<TXshLevel*> levels;
  definition->getXsheet()->getUsedLevels(levels);
  return levels;
}

QString levelKind(TXshLevel* level) {
  if (level->getChildLevel()) return "subxsheet";
  if (level->getSoundTextLevel()) return "annotation";
  switch (level->getType()) {
  case PLI_XSHLEVEL:
    return "vector";
  case TZP_XSHLEVEL:
    return "toonzRaster";
  case META_XSHLEVEL:
    return "meta";
  default:
    return "rgba8";
  }
}

// The level ids of the used levels of one kind, ordered by name.
QJsonArray levelIds(Document& document, const std::set<TXshLevel*>& levels,
                    bool definitions) {
  std::vector<std::pair<std::wstring, QString>> named;
  for (TXshLevel* level : levels)
    if (bool(level->getChildLevel()) == definitions)
      named.push_back({level->getName(), document.idForLevel(level)});
  std::sort(named.begin(), named.end());
  QJsonArray ids;
  for (const auto& entry : named) ids.append(entry.second);
  return ids;
}

// The exported scene's sheets equal the document's: its root sheet the
// definition's and every nested definition its namesake's, by the manifest's
// canonical sheet digests.
void requireSameSheets(ToonzScene& exported, ToonzScene& source,
                       const QString& name) {
  QHash<QString, QString> expected;
  for (const QJsonValue& entry : automationDefinitionsRecord(source))
    expected.insert(entry.toObject().value("name").toString(),
                    entry.toObject().value("sheet_sha256").toString());
  bool same = automationSheetDigest(exported) == expected.value(name);
  for (const QJsonValue& entry : automationDefinitionsRecord(exported))
    same = same && expected.value(entry.toObject().value("name").toString()) ==
                       entry.toObject().value("sheet_sha256").toString();
  if (!same)
    throw Error("invalid_package",
                "The exported sheet differs from the sub-xsheet; nothing was "
                "published.",
                {{"section", "definitions"}, {"published", false}});
}

// Calls `visit(curve, key)` for every file key of every sheet of `scene`.
template <class Visit>
void forEachFileKey(ToonzScene& scene, Visit visit) {
  for (TXsheet* sheet : nestGraph(scene).sheets) {
    TStageObjectTree* tree = sheet->getStageObjectTree();
    for (int index = 0; index < tree->getStageObjectCount(); ++index)
      for (int channel = 0; channel < TStageObject::T_ChannelCount; ++channel) {
        TDoubleParam* curve = tree->getStageObject(index)->getParam(
            TStageObject::Channel(channel));
        for (int key = 0; curve && key < curve->getKeyframeCount(); ++key)
          if (curve->getKeyframe(key).m_type == TDoubleKeyframe::File)
            visit(*curve, key);
      }
  }
}

// The SHA-256 a canonical curve copy is named by (<sha256>.csv).
QString copyDigest(const TDoubleKeyframe& key) {
  return QFileInfo(key.m_fileParams.m_path.getQString()).completeBaseName();
}

// Points each file key of the exported scene at the document's own verified
// copy of the same data: the copies the export read from are private and go
// with its work directory.
void rebaseFileKeys(Document& document, ToonzScene& exported) {
  QHash<QString, TFilePath> copies;
  forEachFileKey(*document.scene, [&](TDoubleParam& curve, int key) {
    copies.insert(copyDigest(curve.getKeyframe(key)),
                  curve.getKeyframe(key).m_fileParams.m_path);
  });
  forEachFileKey(exported, [&](TDoubleParam& curve, int index) {
    TDoubleKeyframe key = curve.getKeyframe(index);
    if (!copies.contains(copyDigest(key)))
      throw Error("internal_error",
                  "An exported file key names curve data the document lacks.");
    key.m_fileParams.m_path = copies.value(copyDigest(key));
    curve.setKeyframe(index, key);
  });
}

// The document's curve data entries whose copies the file keys of
// `exported` name, so the package carries assets/curves/<sha256>.csv for
// each and nothing more.
QJsonArray usedCurveData(Document& document, ToonzScene& exported) {
  QSet<QString> used;
  forEachFileKey(exported, [&](TDoubleParam& curve, int key) {
    used.insert(copyDigest(curve.getKeyframe(key)));
  });
  QJsonArray entries;
  for (const QJsonValue& entry : automationCurveManifest(document))
    if (used.contains(entry.toObject().value("sha256").toString()))
      entries.append(entry);
  return entries;
}

}  // namespace

QJsonValue exportSubxsheetPackage(Context& context, const QJsonObject& params) {
  Document& document         = getDocument(context, params);
  const QString id           = requiredString(params, "level_id");
  TXshChildLevel* definition = definitionOf(document, id);
  const PackageTarget target =
      packageTarget(context, params, "directory", true);
  const std::set<TXshLevel*> levels = usedLevels(definition);
  for (TXshLevel* level : levels)
    if (level->getSoundLevel())
      throw Error("unsupported_target",
                  "A sub-xsheet that plays sound cannot be exported yet.",
                  {{"reason", "definition_has_sound"},
                   {"level_id", document.idForLevel(level)}});
  const QString name = QString::fromStdWString(definition->getName());
  const DefinitionScene exported =
      automationDefinitionScene(context, document, name);
  rebaseFileKeys(document, *exported.scene);
  requireSameSheets(*exported.scene, *document.scene, name);
  QJsonObject result =
      publishAutomationScene(context, *exported.scene, document.revisionText(),
                             target, usedCurveData(document, *exported.scene));
  definition->getXsheet()->updateFrameCount();
  result.insert("level_id", id);
  result.insert("included_levels", levelIds(document, levels, false));
  result.insert("included_definitions", levelIds(document, levels, true));
  result.insert("frame_count", definition->getXsheet()->getFrameCount());
  result.insert("document_id", document.id);
  result.insert("revision", document.revisionText());
  return result;
}

namespace {

// ---------------------------------------------------- the insertion service

// Removes the private copy of an opened package on every exit.
struct CopyRemoval final {
  QString path;
  ~CopyRemoval() {
    if (!path.isEmpty()) removeApprovedTree(path);
  }
};

struct Renamed final {
  TXshLevel* level;
  QString sourceName;
  QString name;
};

// The name each package level takes in the document: its own, or with
// rename the first free "<name>_<n>"; reject refuses every taken one.
std::vector<Renamed> plannedNames(ToonzScene& package, ToonzScene& target,
                                  const QString& definition, bool rename) {
  QSet<QString> taken{definition};
  TLevelSet* cast = target.getLevelSet();
  for (int index = 0; index < cast->getLevelCount(); ++index)
    taken.insert(QString::fromStdWString(cast->getLevel(index)->getName()));
  std::vector<Renamed> names;
  QJsonArray conflicts;
  TLevelSet* source = package.getLevelSet();
  for (int index = 0; index < source->getLevelCount(); ++index) {
    TXshLevel* level   = source->getLevel(index);
    const QString name = QString::fromStdWString(level->getName());
    QString chosen     = name;
    for (int suffix = 2; rename && taken.contains(chosen); ++suffix)
      chosen = name + "_" + QString::number(suffix);
    if (taken.contains(chosen)) conflicts.append(name);
    taken.insert(chosen);
    names.push_back({level, name, chosen});
  }
  if (!conflicts.isEmpty())
    throw Error("name_conflict",
                "Package levels have names this document uses; pass "
                "level_collision rename.",
                {{"names", conflicts}});
  return names;
}

// A package level's palette may name only texture files the document holds.
void requireLevelSources(Document& document, TXshLevel* level) {
  if (level->getSoundLevel())
    throw Error("unsupported_target",
                "A package that plays sound cannot be nested yet.",
                {{"reason", "package_has_sound"}});
  TXshSimpleLevel* simple = level->getSimpleLevel();
  TPalette* palette       = simple ? simple->getPalette() : nullptr;
  for (int style = 0; palette && style < palette->getStyleCount(); ++style)
    if (palette->getStyle(style)->getTagId() == 4 &&
        PaletteTypes::textureInfo(document.scene.get(),
                                  *palette->getStyle(style))
            .isNull())
      throw Error("unsupported_target",
                  "A package level's texture style names a texture file "
                  "this document does not hold.",
                  {{"reason", "package_texture"},
                   {"level", QString::fromStdWString(level->getName())}});
}

struct Placement final {
  TXsheet* parent;
  int depth;
  int position;
  int startRow;
};

// Section 4.4 bounds and the editable totals, before anything changes.
void requireRoom(Document& document, ToonzScene& package,
                 const Placement& place) {
  const NestGraph graph   = nestGraph(*document.scene);
  const NestStats stats   = nestStats(graph);
  const NestGraph inner   = nestGraph(package);
  const NestStats measure = nestStats(inner);
  if (graph.definitions + inner.definitions + 1 > MaxDefinitions)
    throw Error("resource_limit",
                "A document holds at most 64 sub-xsheet definitions.",
                {{"limit", MaxDefinitions}});
  if (place.depth + 1 + measure.height.value(inner.top) > SheetDepthLimit)
    throw Error("resource_limit", "Sub-xsheets nest at most 16 deep.",
                {{"limit", SheetDepthLimit}});
  if (stats.totalExpanded + stats.occurrences.value(place.parent) *
                                (1 + measure.expanded.value(inner.top)) >
      MaxExpandedInstances)
    throw Error("resource_limit",
                "The scene would expand to more than 4096 sheet instances.",
                {{"limit", MaxExpandedInstances}});
  qint64 bytes    = 0;
  int drawings    = 0;
  TLevelSet* cast = package.getLevelSet();
  for (int index = 0; index < cast->getLevelCount(); ++index) {
    requireLevelSources(document, cast->getLevel(index));
    if (TXshSimpleLevel* level = cast->getLevel(index)->getSimpleLevel()) {
      bytes += automationLevelBytes(*level);
      drawings += level->getFrameCount();
    }
  }
  requireAssetGrowth(*document.scene, bytes, drawings,
                     cast->getLevelCount() + 1);
  const int frames = std::max(1, package.getTopXsheet()->getFrameCount());
  if (place.startRow + frames - 1 > MaxRow)
    throw Error("invalid_params", "The instance would end past row 999999.",
                {{"frame_count", frames}});
}

// What the package's scene carries that a child sheet cannot.
QJsonArray droppedData(ToonzScene& package, ToonzScene& target) {
  QJsonArray dropped{"scene_properties", "output_settings"};
  if (!package.getPoseLibrary()->isEmpty()) dropped.prepend("poses");
  TSceneProperties* from = package.getProperties();
  TSceneProperties* to   = target.getProperties();
  if (from->getCellMarks() != to->getCellMarks())
    dropped.append("cell_mark_definitions");
  if (from->getNoteColors() != to->getNoteColors())
    dropped.append("note_colors");
  return dropped;
}

// Moves one package level into the document under its planned name, with a
// new cast id; a drawing level gets a new private path, so it is written like
// a new one.
void adoptLevel(Context& context, Document& document, ToonzScene& package,
                const Renamed& entry) {
  const TXshLevelP keep(entry.level);
  package.getLevelSet()->removeLevel(entry.level, false);
  entry.level->setName(entry.name.toStdWString());
  // A package nested twice must not give two levels one cast id.
  entry.level->renewCastId();
  if (!document.scene->getLevelSet()->insertLevel(entry.level))
    throw Error("native_error", "The native cast refused a package level.",
                {{"name", entry.name}});
  entry.level->setScene(document.scene.get());
  if (TXshSimpleLevel* simple = entry.level->getSimpleLevel()) {
    const QString extension = simple->getType() == PLI_XSHLEVEL    ? "pli"
                              : simple->getType() == TZP_XSHLEVEL  ? "tlv"
                              : simple->getType() == META_XSHLEVEL ? "tzm"
                                                                   : "png";
    simple->setPath(newLevelPath(context, extension), true);
    simple->setDirtyFlag(true);
  }
}

}  // namespace

namespace {

// The insertion service (scene-structure X1 section 4.3): `package` (a
// private scene the call owns) becomes a new sub-xsheet definition `name` of
// the document, its levels moved into the document under new cast ids and
// private paths, and one instance placed at the requested column and row.
QJsonObject insertScene(Context& context, Document& document,
                        const QJsonObject& params, TXsheet* parent,
                        ToonzScene& package) {
  const QJsonObject source = params.value("source").toObject();
  const QJsonArray path    = params.value("parent_sheet_path").toArray();
  const QString name       = requiredString(params, "name");
  const Placement place{parent, int(path.size()),
                        params.value("column_position").toInt(),
                        params.value("start_row").toInt()};
  const std::vector<Renamed> names =
      plannedNames(package, *document.scene, name,
                   source.value("level_collision") == "rename");
  requireRoom(document, package, place);
  if (place.position > parent->getColumnCount())
    throw Error("invalid_params",
                "column_position is past the sheet's last column.",
                {{"column_position", place.position}});
  const QJsonArray dropped = droppedData(package, *document.scene);
  context.markMutationStarted();
  const int shifted = insertColumnAt(parent, place.position);
  QJsonArray levelMap;
  for (const Renamed& entry : names) {
    adoptLevel(context, document, package, entry);
    levelMap.append(QJsonObject{{"source_name", entry.sourceName},
                                {"level_id", document.idForLevel(entry.level)},
                                {"name", entry.name},
                                {"renamed", entry.name != entry.sourceName},
                                {"kind", levelKind(entry.level)}});
  }
  TXsheet* sheet = package.getTopXsheet();
  TXshChildLevel* definition =
      document.scene->createNewLevel(CHILD_XSHLEVEL, name.toStdWString())
          ->getChildLevel();
  if (!definition || QString::fromStdWString(definition->getName()) != name)
    throw Error("native_error", "The native sub-xsheet was not created.");
  definition->setXsheet(sheet);
  definition->setScene(document.scene.get());
  sheet->getStageObjectTree()->invalidateAll();
  if (source.value("camera") == "match_parent")
    matchParentCamera(parent, sheet);
  sheet->updateFrameCount();
  const int frames = std::max(1, sheet->getFrameCount());
  for (int row = 0; row < frames; ++row)
    parent->setCell(place.startRow + row, place.position,
                    TXshCell(definition, TFrameId(row + 1)));
  parent->updateFrameCount();
  return {
      {"definition", definitionRecord(document, definition)},
      {"instance_column_id",
       document.idForColumn(parent->getColumn(place.position))},
      {"instance_rows", QJsonObject{{"start_row", place.startRow},
                                    {"end_row", place.startRow + frames - 1}}},
      {"shifted_columns", shifted},
      {"expressions_rewritten", 0},
      {"level_map", levelMap},
      {"dropped_source_data", dropped}};
}

}  // namespace

QJsonObject createFromPackage(Context& context, Document& document,
                              const QJsonObject& params, TXsheet* parent) {
  const QJsonObject source = params.value("source").toObject();
  if (!source.contains("path") || !source.contains("level_collision"))
    throw Error("invalid_params",
                "A package source names path and level_collision.");
  QJsonObject location{{"path", source.value("path")}};
  if (source.contains("root")) location.insert("root", source.value("root"));
  OpenedPackage opened = openAutomationPackage(context, location);
  const CopyRemoval removal{opened.copy};
  return insertScene(context, document, params, parent, *opened.scene);
}

QJsonObject createFromDocument(Context& context, Document& document,
                               const QJsonObject& params, TXsheet* parent,
                               Document& source) {
  PrivateDirectory work(context.runtimeDirectory + "/insert-copy-XXXXXX");
  if (!work.isValid())
    throw Error("io_error", "Cannot create a private copy directory.");
  std::unique_ptr<ToonzScene> copy =
      automationSceneCopy(context, source, work.path());
  return insertScene(context, document, params, parent, *copy);
}

QJsonObject exportPackageOperation(const QJsonObject& idSchema) {
  return operation(
      "subxsheet.export_package",
      "Publish one definition as a new verified scene package whose root "
      "sheet is the definition's; the document is unchanged. Without root "
      "the directory is a workspace path; with root it is relative to that "
      "output root.",
      {{"document_id", idSchema},
       {"level_id", idSchema},
       {"directory",
        QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 4096}}},
       {"root", QJsonObject{{"type", "string"},
                            {"minLength", 1},
                            {"maxLength", 32},
                            {"pattern", "^[a-z][a-z0-9_-]{0,31}$"}}}},
      {"document_id", "level_id", "directory"}, true);
}

}  // namespace GroundzeroAutomation
