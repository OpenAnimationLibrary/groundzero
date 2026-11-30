#include "automation_subxsheet.h"
#include "automation_scene_host.h"
#include "automation_scene_shared.h"

#include "tdoubleparam.h"
#include "tfx.h"
#include "tfxattributes.h"
#include "tparamcontainer.h"
#include "tstroke.h"
#include "texpression.h"
#include "toonz/fxdag.h"
#include "toonz/levelset.h"
#include "toonz/plasticdeformerfx.h"
#include "toonz/tcamera.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectspline.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonzqt/stageobjectsdata.h"
#include "tgrammar.h"

#include <QMap>

#include <set>
#include <vector>

namespace GroundzeroAutomation {
using SceneShared::enumSchema;
using SceneShared::getDocument;
using SceneShared::integerSchema;

namespace {

QJsonObject cloneIdSchema() {
  return {{"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
}

// Native cloneXsheetTStageObjectTree (columncommand.cpp), which the worker
// cannot call: every stage object takes the source's parameters, parent and
// camera, and a non-column spline is copied.
void cloneStageTree(TXsheet* source, TXsheet* target) {
  TStageObjectTree* tree    = source->getStageObjectTree();
  TStageObjectTree* newTree = target->getStageObjectTree();
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    TStageObject* object    = tree->getStageObject(index);
    const TStageObjectId id = object->getId();
    TStageObject* copy      = target->getStageObject(id);
    if (id.isCamera()) *copy->getCamera() = *object->getCamera();
    TStageObjectSpline* spline = copy->getSpline();
    TStageObjectParams* params = object->getParams();
    copy->assignParams(params);
    delete params;
    copy->setParent(source->getStageObjectParent(id));
    if (id.isColumn() && spline) copy->setSpline(spline);
    TStageObjectSpline* oldSpline = object->getSpline();
    if (oldSpline && !id.isColumn()) {
      TStageObjectSpline* newSpline = newTree->createSpline();
      newSpline->addRef();
      newSpline->setStroke(new TStroke(*oldSpline->getStroke()));
      copy->setSpline(newSpline);
    }
  }
}

// Every curve a sheet's stage objects and column effects own.
std::vector<TDoubleParam*> sheetCurves(TXsheet* sheet) {
  std::vector<TDoubleParam*> curves;
  TStageObjectTree* tree = sheet->getStageObjectTree();
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    TStageObject* object = tree->getStageObject(index);
    for (int channel = 0; channel < TStageObject::T_ChannelCount; ++channel)
      if (TDoubleParam* curve =
              object->getParam(TStageObject::Channel(channel)))
        curves.push_back(curve);
    for (const TStageObject::OffsetLayer& layer :
         object->getOffsetLayers()->m_layers) {
      if (layer.m_weight) curves.push_back(layer.m_weight.getPointer());
      for (const TDoubleParamP& curve : layer.m_channels)
        if (curve) curves.push_back(curve.getPointer());
    }
  }
  for (int index = 0; index < sheet->getColumnCount(); ++index) {
    TXshColumn* column = sheet->getColumn(index);
    TFx* fx            = column ? column->getFx() : nullptr;
    if (!fx) continue;
    TParamContainer* params = fx->getParams();
    for (int at = 0; at < params->getParamCount(); ++at)
      if (auto* curve = dynamic_cast<TDoubleParam*>(params->getParam(at)))
        curves.push_back(curve);
  }
  return curves;
}

// SA-5: every curve of the copy evaluates in the copy's sheet; returns the
// number of curves rebound after auditing them.
int rebindGrammar(TXsheet* sheet) {
  TSyntax::Grammar* grammar = sheet->getStageObjectTree()->getGrammar();
  TStageObjectTree* tree    = sheet->getStageObjectTree();
  for (int index = 0; index < tree->getStageObjectCount(); ++index)
    if (const PlasticSkeletonDeformationP& deformation =
            tree->getStageObject(index)->getPlasticSkeletonDeformation())
      deformation->setGrammar(grammar);
  const std::vector<TDoubleParam*> curves = sheetCurves(sheet);
  for (TDoubleParam* curve : curves) curve->setGrammar(grammar);
  for (TDoubleParam* curve : curves)
    if (curve->getGrammar() != grammar)
      throw Error("internal_error",
                  "A cloned curve still evaluates in another sheet.");
  return int(curves.size());
}

struct SheetCopy final {
  TXshChildLevel* level = nullptr;
  QMap<TStageObjectId, TStageObjectId> ids;
  QMap<TFx*, TFx*> effects;
  int curves = 0;
};

SheetCopy copySheet(ToonzScene& scene, TXsheet* source, const QString& name) {
  SheetCopy copy;
  TXshLevel* level = scene.createNewLevel(CHILD_XSHLEVEL, name.toStdWString());
  if (!level || !level->getChildLevel() ||
      QString::fromStdWString(level->getName()) != name)
    throw Error("native_error", "The native sub-xsheet was not created.");
  copy.level      = level->getChildLevel();
  TXsheet* target = copy.level->getXsheet();
  std::set<int> indices;
  for (int index = 0; index < source->getColumnCount(); ++index)
    indices.insert(index);
  if (!indices.empty()) {
    StageObjectsData data;
    data.storeColumns(indices, source, 0);
    data.storeColumnFxs(indices, source, 0);
    std::list<int> splines;
    data.restoreObjects(indices, splines, target, StageObjectsData::eDoClone,
                        copy.ids, copy.effects);
  }
  cloneStageTree(source, target);
  target->getFxDag()->getXsheetFx()->getAttributes()->setDagNodePos(
      source->getFxDag()->getXsheetFx()->getAttributes()->getDagNodePos());
  target->updateFrameCount();
  return copy;
}

// The definitions below the source, children before parents (post-order).
std::vector<TXshChildLevel*> nestedBelow(const NestGraph& graph,
                                         TXsheet* source) {
  struct Frame final {
    TXsheet* sheet;
    TXshChildLevel* level;
    size_t next;
  };
  std::vector<TXshChildLevel*> order;
  std::vector<Frame> stack{{source, nullptr, 0}};
  std::vector<TXsheet*> seen{source};
  while (!stack.empty()) {
    Frame& frame                       = stack.back();
    const std::vector<NestEdge>& edges = graph.edges.at(frame.sheet);
    if (frame.next == edges.size()) {
      if (frame.level) order.push_back(frame.level);
      stack.pop_back();
      continue;
    }
    const NestEdge edge = edges[frame.next++];
    if (std::count(seen.begin(), seen.end(), edge.sheet)) continue;
    seen.push_back(edge.sheet);
    stack.push_back({edge.sheet, edge.level, 0});
  }
  return order;
}

void remapCells(TXsheet* sheet, const QMap<TXshLevel*, TXshLevel*>& map) {
  for (int column = 0; column < sheet->getColumnCount(); ++column) {
    TXshLevelColumn* cells = sheet->getColumn(column)
                                ? sheet->getColumn(column)->getLevelColumn()
                                : nullptr;
    int first = 0, last = -1;
    if (!cells || !cells->getRange(first, last)) continue;
    for (int row = first; row <= last; ++row) {
      TXshCell cell = sheet->getCell(row, column);
      if (!map.contains(cell.m_level.getPointer())) continue;
      cell.m_level = map.value(cell.m_level.getPointer());
      sheet->setCell(row, column, cell);
    }
  }
}

QJsonArray handlePairs(Document& document, TXsheet* source, TXsheet* target,
                       const SheetCopy& copy) {
  QJsonArray objects;
  TStageObjectTree* tree = source->getStageObjectTree();
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    TStageObject* object    = tree->getStageObject(index);
    const TStageObjectId id = copy.ids.value(object->getId(), object->getId());
    objects.append(
        QJsonObject{{"from", document.idForObject(object)},
                    {"to", document.idForObject(target->getStageObject(id))}});
  }
  return objects;
}

struct Retarget final {
  TXsheet* sheet = nullptr;
  int column     = -1;
  int first      = 0;
  int last       = 999999;
};

Retarget retargetOf(Document& document, const QJsonObject& params) {
  if (!params.contains("retarget")) return {};
  const QJsonObject retarget = params.value("retarget").toObject();
  Retarget result;
  result.sheet =
      resolveSheetPath(document, retarget.value("parent_sheet_path").toArray());
  TXshColumn* column =
      document.columns.value(retarget.value("column_id").toString());
  for (int index = 0; index < result.sheet->getColumnCount() && column; ++index)
    if (result.sheet->getColumn(index) == column) result.column = index;
  if (result.column < 0)
    throw Error("invalid_handle", "The retarget column is not in that sheet.",
                {{"column_id", retarget.value("column_id")}});
  if (column->isLocked())
    throw Error("locked", "The retarget column is locked.",
                {{"column_id", retarget.value("column_id")}});
  const QJsonObject rows = retarget.value("rows").toObject();
  result.first           = rows.value("start_row").toInt(0);
  result.last            = rows.value("end_row").toInt(999999);
  if (result.last < result.first)
    throw Error("invalid_params", "end_row precedes start_row.");
  return result;
}

int applyRetarget(const Retarget& retarget, TXshLevel* source,
                  TXshLevel* copy) {
  if (!retarget.sheet) return 0;
  TXshLevelColumn* cells =
      retarget.sheet->getColumn(retarget.column)->getLevelColumn();
  int first = 0, last = -1;
  if (!cells || !cells->getRange(first, last)) return 0;
  int changed = 0;
  for (int row = std::max(first, retarget.first);
       row <= std::min(last, retarget.last); ++row) {
    TXshCell cell = retarget.sheet->getCell(row, retarget.column);
    if (cell.m_level.getPointer() != source) continue;
    cell.m_level = copy;
    retarget.sheet->setCell(row, retarget.column, cell);
    ++changed;
  }
  retarget.sheet->updateFrameCount();
  return changed;
}

QJsonArray cloneSharedLevels(Document& document, TXsheet* sheet) {
  QJsonArray levels;
  for (int index = 0; index < sheet->getColumnCount(); ++index)
    if (TXshColumn* column = sheet->getColumn(index))
      for (TXshLevel* level : columnLevels(column))
        if (!level->getChildLevel() &&
            !levels.contains(document.idForLevel(level)))
          levels.append(document.idForLevel(level));
  return levels;
}

void requireClonable(ToonzScene& scene, const NestGraph& graph,
                     const std::vector<TXshChildLevel*>& copies,
                     const QString& name) {
  if (graph.definitions + int(copies.size()) > MaxDefinitions)
    throw Error("resource_limit",
                "A document holds at most 64 sub-xsheet definitions.",
                {{"limit", MaxDefinitions}});
  for (TXshChildLevel* level : copies) {
    const QString copyName =
        level == copies.back()
            ? name
            : name + "_" + QString::fromStdWString(level->getName());
    if (scene.getLevelSet()->getLevel(copyName.toStdWString()))
      throw Error("name_conflict", "A level of this document has that name.",
                  {{"name", copyName}});
    if (level->getXsheet()->getFxDag()->getInternalFxs()->getFxCount() > 0)
      throw Error("unsupported_target",
                  "Definitions holding effects are not cloned yet.",
                  {{"reason", "definition_has_effects"},
                   {"name", QString::fromStdWString(level->getName())}});
  }
}

}  // namespace

QJsonObject cloneSchemaProperties() {
  const QJsonObject rows{
      {"type", "object"},
      {"properties", QJsonObject{{"start_row", integerSchema(0, 999999)},
                                 {"end_row", integerSchema(0, 999999)}}},
      {"required", QJsonArray{"start_row", "end_row"}},
      {"additionalProperties", false}};
  return {{"level_id", cloneIdSchema()},
          {"name", boundedNameSchema(128, true)},
          {"nested_policy", enumSchema({"share", "clone"})},
          {"retarget",
           QJsonObject{{"type", "object"},
                       {"properties",
                        QJsonObject{{"column_id", cloneIdSchema()},
                                    {"parent_sheet_path", sheetPathSchema()},
                                    {"rows", rows}}},
                       {"required", QJsonArray{"column_id"}},
                       {"additionalProperties", false}}}};
}

QJsonValue cloneDefinition(Context& context, const QJsonObject& params) {
  Document& document     = getDocument(context, params);
  ToonzScene& scene      = *document.scene;
  TXshLevel* level       = document.level(requiredString(params, "level_id"));
  TXshChildLevel* source = level->getChildLevel();
  if (!source || !source->getXsheet())
    throw Error("unsupported_level", "The level is not a sub-xsheet.",
                {{"level_id", params.value("level_id")}});
  const QString name    = requiredString(params, "name");
  const NestGraph graph = nestGraph(scene);
  nestStats(graph);
  std::vector<TXshChildLevel*> copies;
  if (params.value("nested_policy") == "clone")
    copies = nestedBelow(graph, source->getXsheet());
  copies.push_back(source);
  requireClonable(scene, graph, copies, name);
  const Retarget retarget = retargetOf(document, params);
  context.markMutationStarted();
  QMap<TXshLevel*, TXshLevel*> map;
  QJsonArray nested, columns, objects, effects;
  SheetCopy last;
  int curves = 0;
  for (TXshChildLevel* original : copies) {
    const QString copyName =
        original == source
            ? name
            : name + "_" + QString::fromStdWString(original->getName());
    SheetCopy copy  = copySheet(scene, original->getXsheet(), copyName);
    TXsheet* target = copy.level->getXsheet();
    remapCells(target, map);
    curves += rebindGrammar(target);
    map.insert(original, copy.level);
    if (original != source) {
      nested.append(QJsonObject{{"from", document.idForLevel(original)},
                                {"to", document.idForLevel(copy.level)}});
      continue;
    }
    for (int index = 0; index < target->getColumnCount(); ++index)
      if (original->getXsheet()->getColumn(index) && target->getColumn(index))
        columns.append(QJsonObject{
            {"from",
             document.idForColumn(original->getXsheet()->getColumn(index))},
            {"to", document.idForColumn(target->getColumn(index))}});
    objects = handlePairs(document, original->getXsheet(), target, copy);
    std::vector<TFx*> originals(copy.effects.keyBegin(), copy.effects.keyEnd());
    sortFxsInSceneOrder(originals);
    for (TFx* fx : originals)
      effects.append(
          QJsonObject{{"from", document.idForFx(fx)},
                      {"to", document.idForFx(copy.effects.value(fx))}});
    last = copy;
  }
  const int retargeted = applyRetarget(retarget, source, last.level);
  QJsonObject result{
      {"definition", definitionRecord(document, last.level)},
      {"column_map", columns},
      {"object_map", objects},
      {"fx_map", effects},
      {"nested_map", nested},
      {"shared_levels", cloneSharedLevels(document, last.level->getXsheet())},
      {"grammar_rebound_curves", curves},
      {"independent", true}};
  if (retarget.sheet) result.insert("retargeted_rows", retargeted);
  return result;
}

}  // namespace GroundzeroAutomation
