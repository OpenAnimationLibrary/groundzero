#include "automation.h"
#include "automation_cast.h"

#include "toonz/castworkflow.h"
#include "toonz/levelset.h"
#include "toonz/sceneproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QCryptographicHash>
#include <QJsonDocument>

#include <algorithm>
#include <map>
#include <set>

namespace GroundzeroAutomation {
namespace {

constexpr size_t MaxCells = 2000000;

// The native usage index of the whole document: the top sheet with every
// exposed sub-xsheet instance, then each sub-xsheet definition of the cast
// the top sheet does not reach, within one cell budget. A cycle or a budget
// stop leaves the inventory incomplete.
struct Inventory final {
  std::vector<CastWorkflow::Occurrence> occurrences;
  std::set<TXshLevel*> used;
  QStringList reasons;
  bool complete = true;
  bool cycle    = false;
  size_t cells  = 0;
};

// definition: the sub-xsheet definition the index walked, or null for the
// top sheet; its occurrences' paths start with a step of row -1 naming it.
void merge(Inventory& inventory, const CastWorkflow::Index& index,
           TXshChildLevel* definition) {
  inventory.cells += index.cells;
  inventory.cycle = inventory.cycle || index.cycle;
  if (!index.complete) {
    inventory.complete = false;
    if (!inventory.reasons.contains("budget"))
      inventory.reasons.append("budget");
  }
  if (index.cycle && !inventory.reasons.contains("cycle"))
    inventory.reasons.append("cycle");
  inventory.used.insert(index.used.begin(), index.used.end());
  for (CastWorkflow::Occurrence occurrence : index.occurrences) {
    if (definition)
      occurrence.path.insert(occurrence.path.begin(),
                             {-1, -1, TXshChildLevelP(definition)});
    inventory.occurrences.push_back(std::move(occurrence));
  }
}

Inventory inventoryOf(ToonzScene& scene) {
  Inventory inventory;
  CastWorkflow::Limits limits;
  merge(inventory, CastWorkflow::index(scene.getXsheet(), {}, {}, limits),
        nullptr);
  for (TXshLevel* level : CastShared::castLevels(scene)) {
    TXshChildLevel* child = level->getChildLevel();
    if (!child || inventory.used.count(level) || !inventory.complete) continue;
    if (inventory.cells >= MaxCells) {
      CastWorkflow::Index stopped;
      stopped.complete = false;
      merge(inventory, stopped, child);
      break;
    }
    limits.cells = MaxCells - inventory.cells;
    merge(inventory, CastWorkflow::index(child->getXsheet(), {}, {}, limits),
          child);
  }
  if (inventory.cycle) inventory.complete = false;
  return inventory;
}

bool columnLocked(TXsheet* sheet, int index) {
  TXshColumn* column   = sheet->getColumn(index);
  TStageObject* object = sheet->getStageObjectTree()->getStageObject(
      TStageObjectId::ColumnId(index), false);
  return (column && column->isLocked()) || (object && object->isLocked());
}

bool referenceColumn(TXsheet* sheet, int index) {
  TXshColumn* column = sheet->getColumn(index);
  return column && !column->isPreviewVisible() && column->isCamstandVisible();
}

bool keepTagged(TXshLevel* level) {
  for (const QString& tag : level->getCastTags())
    if (tag.compare("keep", Qt::CaseInsensitive) == 0) return true;
  return false;
}

// The levels level.remove takes: drawing levels and sound levels. Sub-xsheet
// definitions belong to subxsheet.delete.
bool removableKind(TXshLevel* level) {
  if (level->getSoundLevel()) return true;
  TXshSimpleLevel* simple = level->getSimpleLevel();
  const int type          = simple ? simple->getType() : NO_XSHLEVEL;
  return type == PLI_XSHLEVEL || type == TZP_XSHLEVEL || type == OVL_XSHLEVEL ||
         type == META_XSHLEVEL;
}

struct LevelPlan final {
  QStringList blockers;
  QJsonValue firstColumn = QJsonValue();
  QJsonValue firstFrame  = QJsonValue();
  QString digest;
};

QJsonArray occurrenceRows(Document& document, const Inventory& inventory,
                          TXshLevel* level, bool& reference, bool& locked) {
  QJsonArray rows;
  reference = true;
  locked    = false;
  for (const CastWorkflow::Occurrence& use : inventory.occurrences) {
    if (use.level.getPointer() != level) continue;
    TXsheet* sheet = use.sheet.getPointer();
    reference      = reference && referenceColumn(sheet, use.column);
    locked         = locked || columnLocked(sheet, use.column);
    QJsonArray path;
    for (const CastWorkflow::Step& step : use.path)
      path.append(QJsonArray{step.row, step.column,
                             document.idForLevel(step.child.getPointer())});
    rows.append(QJsonObject{{"path", path},
                            {"column", use.column},
                            {"first", use.first},
                            {"last", use.last},
                            {"reference", referenceColumn(sheet, use.column)},
                            {"locked", columnLocked(sheet, use.column)}});
  }
  return rows;
}

QString sha256(const QJsonValue& value) {
  const QByteArray bytes =
      QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
  return QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

LevelPlan planLevel(Document& document, const Inventory& inventory,
                    TXshLevel* level, bool includeKeep) {
  LevelPlan plan;
  bool reference = false, locked = false;
  const QJsonArray uses =
      occurrenceRows(document, inventory, level, reference, locked);
  const bool exposed = inventory.used.count(level) > 0;
  if (!inventory.complete) plan.blockers.append("inventory_incomplete");
  if (!removableKind(level)) plan.blockers.append("unsupported_level");
  if (exposed)
    plan.blockers.append(reference && !uses.isEmpty() ? "reference_column"
                                                      : "exposed");
  if (locked) plan.blockers.append("locked_column");
  if (!includeKeep && keepTagged(level)) plan.blockers.append("keep_tag");
  for (const CastWorkflow::Occurrence& use : inventory.occurrences) {
    if (use.level.getPointer() != level) continue;
    if (use.path.empty())
      plan.firstColumn = document.idForColumn(use.sheet->getColumn(use.column));
    plan.firstFrame = use.first;
    break;
  }
  if (!inventory.complete) return plan;
  const QJsonValue state = QJsonObject{
      {"cast_id", level->getCastId()},
      {"level_id", document.idForLevel(level)},
      {"name", QString::fromStdWString(level->getName())},
      {"exposed", exposed},
      {"uses", uses},
      {"keep_tag", keepTagged(level)},
      {"collections", automationCastCollectionIds(*document.scene, level)}};
  plan.digest = sha256(state);
  return plan;
}

int memberships(ToonzScene& scene, TXshLevel* level) {
  int count = 0;
  for (const auto& collection : scene.getProperties()->getCastCollections())
    if (collection.members.contains(level->getCastId())) ++count;
  return count;
}

Document& readDocument(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error(
        "stale_revision", "Refresh scene.summary before planning a removal.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
  return document;
}

QList<TXshLevel*> plannedLevels(Document& document, const QJsonObject& params) {
  if (params.contains("level_ids"))
    return CastShared::requestedLevels(document,
                                       params.value("level_ids").toArray());
  const QList<TXshLevel*> all = CastShared::castLevels(*document.scene);
  if (all.size() > CastShared::MaxLevels)
    throw Error("resource_limit",
                "The cast has more than 256 levels; name up to 256 in "
                "level_ids.",
                {{"limit", "levels"}, {"maximum", CastShared::MaxLevels}});
  return all;
}

QJsonObject inventoryJson(const Inventory& inventory) {
  return {{"complete", inventory.complete},
          {"cycle", inventory.cycle},
          {"cells_scanned", double(std::min(inventory.cells, MaxCells))},
          {"reasons", QJsonArray::fromStringList(inventory.reasons)}};
}

QJsonValue removalPlan(Context& context, const QJsonObject& params) {
  Document& document     = readDocument(context, params);
  const bool includeKeep = params.value("include_keep_tagged").toBool(false);
  const QList<TXshLevel*> levels = plannedLevels(document, params);
  const Inventory inventory      = inventoryOf(*document.scene);
  QJsonArray rows, removable, blocked, digests;
  int collected = 0;
  for (TXshLevel* level : levels) {
    const LevelPlan plan = planLevel(document, inventory, level, includeKeep);
    const QString id     = document.idForLevel(level);
    collected += memberships(*document.scene, level);
    for (const QString& reason : plan.blockers)
      blocked.append(QJsonObject{{"level_id", id},
                                 {"reason", reason},
                                 {"column_id", plan.firstColumn},
                                 {"first_frame", plan.firstFrame}});
    if (plan.blockers.isEmpty()) removable.append(id);
    digests.append(plan.digest);
    rows.append(QJsonObject{
        {"level_id", id},
        {"removable", plan.blockers.isEmpty()},
        {"blockers", QJsonArray::fromStringList(plan.blockers)},
        {"collection_memberships", memberships(*document.scene, level)},
        {"removal_digest",
         plan.digest.isEmpty() ? QJsonValue() : QJsonValue(plan.digest)}});
  }
  const QJsonValue planDigest =
      inventory.complete
          ? QJsonValue(sha256(QJsonObject{{"digests", digests},
                                          {"include_keep_tagged", includeKeep},
                                          {"removable", removable}}))
          : QJsonValue();
  return QJsonObject{{"document_id", document.id},
                     {"source_revision", document.revisionText()},
                     {"inventory", inventoryJson(inventory)},
                     {"levels", rows},
                     {"removable_level_ids", removable},
                     {"blocked", blocked},
                     {"collection_memberships", collected},
                     {"plan_digest", planDigest},
                     {"consumers", CastShared::consumers(document)}};
}

}  // namespace

QString automationRemovalDigest(Document& document, TXshLevel* level) {
  const Inventory inventory = inventoryOf(*document.scene);
  return planLevel(document, inventory, level, true).digest;
}

QJsonArray castRemovalOperations() {
  QJsonObject handle{{"type", "string"},
                     {"minLength", 1},
                     {"maxLength", 128},
                     {"pattern", "^[A-Za-z0-9_-]+$"}};
  QJsonObject descriptor = operation(
      "cast.removal.plan",
      "Plan removing levels from the cast from a complete usage inventory of "
      "every sheet: each level's blockers and removal_digest for "
      "level.remove.",
      {{"document_id", handle},
       {"expected_revision", QJsonObject{{"type", "string"},
                                         {"minLength", 1},
                                         {"maxLength", 20},
                                         {"pattern", "^(0|[1-9][0-9]*)$"}}},
       {"level_ids", QJsonObject{{"type", "array"},
                                 {"minItems", 1},
                                 {"maxItems", CastShared::MaxLevels},
                                 {"items", handle}}},
       {"include_keep_tagged", QJsonObject{{"type", "boolean"}}}},
      {"document_id", "expected_revision"}, false);
  return {descriptor};
}

QJsonValue executeCastRemoval(Context& context, const QString& method,
                              const QJsonObject& params) {
  if (method != "cast.removal.plan")
    throw Error("unknown_method", "Unknown cast operation: " + method);
  return removalPlan(context, params);
}

}  // namespace GroundzeroAutomation
