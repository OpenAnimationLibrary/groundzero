// subxsheet.explode (contracts scene-structure X2, w6-structure SA-6): one
// instance column replaced by a copy of its definition's columns, built
// TApp-free from the native Explode (subscenecommand.cpp explode). Each
// silent native loss (instance timing, the instance column's own placement,
// the child camera, child notes and tags) blocks unless a policy handles it
// exactly; the definition itself never changes.

#include "automation_subxsheet_structure.h"
#include "automation_animation.h"
#include "automation_expression.h"
#include "automation_object.h"
#include "automation_scene_host.h"
#include "automation_scene_shared.h"
#include "automation_subxsheet.h"

#include "tdoublekeyframe.h"
#include "tfx.h"
#include "toonz/fxdag.h"
#include "toonz/navigationtags.h"
#include "toonz/tcamera.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshnoteset.h"

#include <set>

namespace GroundzeroAutomation {
using SceneShared::enumSchema;
using SceneShared::getDocument;
using SceneShared::integerSchema;

namespace {

const QStringList ExplodeLosses{"baked_expressions", "dropped_notes",
                                "dropped_tags", "dropped_cell_marks"};

struct Explode final {
  TXsheet* parent            = nullptr;
  int index                  = 0;
  TXshColumn* column         = nullptr;
  TStageObject* instance     = nullptr;
  TXshChildLevel* definition = nullptr;
  TXsheet* child             = nullptr;
  int columns                = 0;
  bool bringPegbars = false, carry = false;
  QString timing = "identity", transform = "identity", camera = "identity";
  int shift = 0;
  // Child pegbars (the table first) and the parent pegbar each becomes; the
  // carried instance placement's pegbar.
  std::map<TStageObjectId, TStageObjectId> pegbars;
  TStageObjectId carried;
  ExpressionPlan expressions;
  std::vector<StructureBlock> blocks;
  QStringList reasons;
  int notes = 0, tags = 0, marks = 0;
  bool orphaned         = false;
  bool deleteDefinition = false;
  Plan plan;
};

void block(Explode& explode, const QString& reason, const QString& code,
           const QString& message, const QJsonObject& where = {}) {
  explode.blocks.push_back({reason, code, message, where});
}

void readInstance(Document& document, Explode& explode,
                  const QJsonObject& params) {
  explode.parent =
      resolveSheetPath(document, params.value("parent_sheet_path").toArray());
  explode.column = document.column(requiredString(params, "column_id"));
  explode.index  = -1;
  for (int index = 0; index < explode.parent->getColumnCount(); ++index)
    if (explode.parent->getColumn(index) == explode.column)
      explode.index = index;
  if (explode.index < 0)
    throw Error("invalid_handle", "The column is not in the parent sheet.",
                {{"column_id", params.value("column_id")}});
  const std::vector<TXshLevel*> levels = columnLevels(explode.column);
  TXshChildLevel* definition =
      levels.size() == 1 ? levels.front()->getChildLevel() : nullptr;
  if (!explode.column->getLevelColumn() || !definition)
    throw Error("incompatible_column",
                "The column must show exactly one sub-xsheet and nothing else.",
                {{"column_id", params.value("column_id")}});
  explode.definition = definition;
  explode.child      = definition->getXsheet();
  explode.columns    = explode.child->getColumnCount();
  explode.instance =
      explode.parent->getStageObject(TStageObjectId::ColumnId(explode.index));
  explode.bringPegbars = params.value("peg_policy") == "bring_pegbars";
  explode.carry =
      params.value("placement_policy") == "carry_instance_transform";
}

// One play run of the whole definition: row start + i shows frame i + 1.
void planTiming(Explode& explode, const QJsonObject& params) {
  TXshLevelColumn* cells = explode.column->getLevelColumn();
  int first = 0, last = -1;
  cells->getRange(first, last);
  const int frames = explode.child->getFrameCount();
  bool run         = frames > 0 && last - first + 1 == frames;
  for (int row = first; run && row <= last; ++row)
    run = cells->getCell(row).getFrameId().getNumber() == row - first + 1;
  if (!run || cells->isTimeRemapActive()) {
    explode.timing = "unsupported";
    block(explode, "timing_conflict", "timing_conflict",
          "The instance does not play its whole definition once from one "
          "row (holds, loops, partial runs and a time remap block).");
    return;
  }
  explode.shift  = first;
  explode.timing = first == 0 ? "identity" : "shift";
  if (first > 0 && params.value("timing_policy") != "shift")
    block(explode, "timing_conflict", "timing_conflict",
          "The instance starts at a later row; use timing_policy shift.",
          {{"shift_frames", first}});
}

void planInstance(Document& document, Explode& explode) {
  TStageObject* instance = explode.instance;
  objectBlocks(document, instance, explode.blocks);
  if (explode.column->isLocked())
    block(explode, "locked", "locked", "The instance column is locked.");
  if (explode.column->getOpacity() != 255 ||
      explode.column->getColorFilterId() != 0 ||
      !explode.column->isPreviewVisible())
    block(explode, "instance_column_state", "unsupported_target",
          "The instance column has an opacity, a color filter or a hidden "
          "preview that its columns would not keep.");
  TFx* fx = explode.column->getFx();
  if (fx && (fx->getOutputConnectionCount() > 0 ||
             !explode.parent->getFxDag()->getTerminalFxs()->containsFx(fx)))
    block(explode, "instance_has_effects", "unsupported_target",
          "The instance column feeds effects or is not connected to the "
          "sheet's output.");
  const TStageObjectId up = instance->getParent();
  const bool identity =
      identityPlacement(instance) && instance->getParentHandle() == "B";
  if (identity && !(explode.bringPegbars && up.isColumn())) return;
  explode.transform = "unsupported";
  if (!explode.carry || up.isColumn()) {
    block(explode, "instance_transform", "unsupported_transform",
          up.isColumn() ? "The instance column's parent is a column, which a "
                          "pegbar cannot have."
                        : "The instance column has its own placement; use "
                          "placement_policy carry_instance_transform.");
    return;
  }
  explode.transform = "carried_by_new_pegbar";
}

void planChild(Document& document, Explode& explode) {
  TXsheet* child = explode.child;
  if (child->getFxDag()->getInternalFxs()->getFxCount() > 0 ||
      child->getFxDag()->getOutputFxCount() != 1 ||
      child->getFxDag()->getOutputFx(0)->getInputPort(0)->getFx() !=
          child->getFxDag()->getXsheetFx())
    block(explode, "definition_has_effects", "unsupported_target",
          "The definition holds effects or a rewired output.");
  TStageObjectTree* tree = child->getStageObjectTree();
  TStageObject* camera   = child->getStageObject(tree->getCurrentCameraId());
  TStageObjectTree* top  = explode.parent->getStageObjectTree();
  const TCamera* outer =
      explode.parent->getStageObject(top->getCurrentCameraId())->getCamera();
  const bool placed = identityPlacement(camera);
  const bool sized  = camera->getCamera()->getSize() == outer->getSize() &&
                      camera->getCamera()->getRes() == outer->getRes();
  if (!placed || !sized) {
    explode.camera = "not_identity";
    block(
        explode, "child_camera", "unsupported_transform",
        "The definition's camera is placed, animated or sized unlike the "
        "parent's.",
        {{"placement_identity", placed}, {"size_and_resolution_equal", sized}});
  }
  for (int index = 0; index < explode.columns; ++index) {
    TXshColumn* column = child->getColumn(index);
    if (column && !column->getLevelColumn())
      block(explode, "unsupported_child_column", "incompatible_column",
            "The definition holds a column that is not a level column.",
            {{"column_id", document.idForColumn(column)}});
  }
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    TStageObject* object    = tree->getStageObject(index);
    const TStageObjectId id = object->getId();
    if (id.isCamera()) continue;
    objectBlocks(document, object, explode.blocks);
    if (!id.isTable() && object->getParent().isCamera())
      block(explode, "camera_parented", "unsupported_transform",
            "An object of the definition is parented to a camera.",
            {{"object_id", document.idForObject(object)}});
    const bool dropped = id.isTable()
                             ? !identityPlacement(object)
                             : id.isColumn() && object->getParent().isPegbar();
    if (!explode.bringPegbars && dropped &&
        !explode.reasons.contains("child_pegbars_dropped"))
      explode.reasons.append("child_pegbars_dropped");
  }
}

// The parent pegbar ids the write creates: the carried placement first,
// then the child table and its pegbars in index order (bring_pegbars).
void planPegbars(Explode& explode) {
  int next = 0;
  if (explode.carry && explode.transform == "carried_by_new_pegbar") {
    next            = freePegbar(explode.parent, next);
    explode.carried = TStageObjectId::PegbarId(next++);
  }
  if (!explode.bringPegbars) return;
  TStageObjectTree* tree = explode.child->getStageObjectTree();
  std::vector<TStageObjectId> ids{TStageObjectId::TableId};
  for (int index = 0; index < tree->getStageObjectCount(); ++index)
    if (tree->getStageObject(index)->getId().isPegbar())
      ids.push_back(tree->getStageObject(index)->getId());
  std::sort(ids.begin() + 1, ids.end(),
            [](const TStageObjectId& a, const TStageObjectId& b) {
              return a.getIndex() < b.getIndex();
            });
  for (const TStageObjectId& id : ids) {
    next                = freePegbar(explode.parent, next);
    explode.pegbars[id] = TStageObjectId::PegbarId(next++);
  }
}

std::string pegbarToken(const TStageObjectId& id) {
  return "peg" + std::to_string(id.getIndex() + 1);
}

void planExplodeExpressions(Explode& explode) {
  const int index = explode.index, columns = explode.columns;
  TStageObjectTree* tree = explode.child->getStageObjectTree();
  std::vector<TStageObject*> outbound, inbound;
  for (int at = 0; at < tree->getStageObjectCount(); ++at) {
    TStageObject* object = tree->getStageObject(at);
    if (object->getId().isColumn() || explode.pegbars.count(object->getId()))
      outbound.push_back(object);
  }
  const auto pegbars = explode.pegbars;
  planExpressionCurves(
      explode.expressions, outbound,
      [&](const ExpressionReference& ref) -> std::optional<std::string> {
        using Object = ExpressionReference::Object;
        if (ref.object == Object::Column)
          return "col" + std::to_string(index + ref.index + 1);
        const TStageObjectId id = ref.object == Object::Table
                                      ? TStageObjectId::TableId
                                      : TStageObjectId::PegbarId(ref.index);
        if (ref.object == Object::Camera || !pegbars.count(id))
          return std::nullopt;
        return pegbarToken(pegbars.at(id));
      },
      "outbound");
  TStageObjectTree* top = explode.parent->getStageObjectTree();
  for (int at = 0; at < top->getStageObjectCount(); ++at)
    inbound.push_back(top->getStageObject(at));
  planExpressionCurves(
      explode.expressions, inbound,
      [&](const ExpressionReference& ref) -> std::optional<std::string> {
        if (ref.object != ExpressionReference::Object::Column ||
            ref.index < index)
          return ref.nativeToken().toStdString();
        if (ref.index == index) return std::nullopt;
        return "col" + std::to_string(ref.index + columns);
      },
      "inbound");
  for (const CurvePlan& curve : explode.expressions.curves)
    if (explode.shift > 0 && curve.direction == "outbound" &&
        curve.timeSensitive)
      block(explode, "timing_sensitive_expression", "timing_conflict",
            "A curve that moves in time reads the frame, a file or a "
            "similar shape.");
  resolveBreaks(explode.expressions, explode.blocks);
}

void planAnnotations(Document& document, Explode& explode,
                     const QJsonObject& params) {
  explode.notes   = explode.child->getNotes()->getCount();
  explode.tags    = explode.child->getNavigationTags()->getCount();
  explode.marks   = explode.column->getCellColumn()->getCellMarks().size();
  const bool drop = params.value("annotation_policy") == "drop";
  if (!drop && explode.notes + explode.tags + explode.marks > 0)
    block(explode, "annotations_present", "unsupported_target",
          "The definition has notes or tags, or the instance column has cell "
          "marks, that the columns would not keep; use annotation_policy "
          "drop.",
          {{"notes", explode.notes},
           {"tags", explode.tags},
           {"cell_marks", explode.marks}});
  if (drop && explode.notes) explode.plan.unrequested.append("dropped_notes");
  if (drop && explode.tags) explode.plan.unrequested.append("dropped_tags");
  if (drop && explode.marks)
    explode.plan.unrequested.append("dropped_cell_marks");
  if (explode.parent != document.scene->getTopXsheet()) return;
  try {
    automationRequireRemovable(document, *explode.instance);
  } catch (const Error& error) {
    // Expression dependents are the expression plan's to resolve.
    const QString reason = error.details.value("reason").toString();
    if (reason != "expression_references")
      block(explode, reason.isEmpty() ? QString("has_dependents") : reason,
            error.code, error.message);
  }
}

bool lastInstance(ToonzScene& scene, const Explode& explode) {
  const NestGraph graph = nestGraph(scene);
  int uses              = 0;
  for (TXsheet* sheet : graph.sheets)
    for (const NestEdge& edge : graph.edges.at(sheet))
      uses += edge.level == explode.definition ? 1 : 0;
  return uses <= 1;
}

QJsonObject explodeRecord(Document& document, const Explode& explode,
                          int rows) {
  return {
      {"admissible", explode.blocks.empty()},
      {"blocking", blockRecords(explode.blocks, rows)},
      {"expressions", expressionRecord(document, explode.expressions, rows)},
      {"render_equivalence",
       QJsonObject{{"expected", explode.reasons.isEmpty()},
                   {"reasons", QJsonArray::fromStringList(explode.reasons)}}},
      {"timing",
       QJsonObject{{"kind", explode.timing}, {"shift_frames", explode.shift}}},
      {"instance_transform", explode.transform},
      {"child_camera", explode.camera},
      {"moves", QJsonObject{{"columns", explode.columns},
                            {"pegbars_created",
                             int(explode.pegbars.size()) +
                                 (explode.carried.isPegbar() ? 1 : 0)}}},
      {"annotations_dropped", QJsonObject{{"notes", explode.notes},
                                          {"tags", explode.tags},
                                          {"cell_marks", explode.marks}}},
      {"definition_after", explode.deleteDefinition ? "deleted"
                           : explode.orphaned       ? "orphaned"
                                                    : "still_instanced"},
      {"losses", QJsonArray::fromStringList(explode.plan.unrequested)}};
}

Explode planExplode(Document& document, const QJsonObject& params) {
  Explode explode;
  explode.carried = TStageObjectId::NoneId;
  readInstance(document, explode, params);
  ExpressionPlan& expressions = explode.expressions;
  expressions.baking = params.value("expression_policy") == "bake_breaking";
  if (expressions.baking != params.contains("bake_range"))
    throw Error("invalid_params",
                "bake_range goes with expression_policy bake_breaking only.",
                {{"field", "bake_range"}});
  const QJsonObject range    = params.value("bake_range").toObject();
  expressions.range.startRow = range.value("start_frame").toInt();
  expressions.range.endRow   = range.value("end_frame").toInt();
  if (expressions.baking &&
      (expressions.range.endRow < expressions.range.startRow ||
       expressions.range.endRow - expressions.range.startRow >= MaxBakeRows))
    throw Error("invalid_params",
                "bake_range runs forward over at most 10,000 frames.",
                {{"field", "bake_range"}});
  planTiming(explode, params);
  planInstance(document, explode);
  planChild(document, explode);
  planAnnotations(document, explode, params);
  planPegbars(explode);
  planExplodeExpressions(explode);
  for (const CurvePlan& curve : expressions.curves)
    if (curve.baked && !explode.plan.unrequested.contains("baked_expressions"))
      explode.plan.unrequested.prepend("baked_expressions");
  explode.orphaned         = lastInstance(*document.scene, explode);
  explode.deleteDefinition = params.value("delete_definition").toBool(false);
  if (explode.deleteDefinition && !explode.orphaned)
    throw Error("invalid_params",
                "delete_definition removes a definition only with its last "
                "instance; another instance still shows it.",
                {{"field", "delete_definition"}});
  QJsonObject full = explodeRecord(document, explode, 1 << 30);
  full.insert("revision", document.revisionText());
  explode.plan.digest = planDigest(full);
  explode.plan.reported =
      explodeRecord(document, explode, MaxStructurePlanRows);
  return explode;
}

// ---- commit

int removeInstance(Document& document, const Explode& explode) {
  int expired = 0;
  for (auto it = document.columns.begin(); it != document.columns.end();) {
    if (it.value() == explode.column) {
      it = document.columns.erase(it);
      ++expired;
    } else
      ++it;
  }
  for (auto it = document.objects.begin(); it != document.objects.end();) {
    if (it.value() == explode.instance) {
      it = document.objects.erase(it);
      ++expired;
    } else
      ++it;
  }
  if (TFx* fx = explode.column->getFx()) {
    for (auto it = document.effects.begin(); it != document.effects.end();) {
      if (it.value() == fx) {
        it = document.effects.erase(it);
        ++expired;
      } else
        ++it;
    }
    explode.parent->getFxDag()->removeFxId(fx);
  }
  explode.parent->removeColumn(explode.index);
  return expired;
}

// The parent object a child object becomes.
struct Mapping final {
  std::map<TStageObject*, TStageObject*> objects;
  TStageObject* carried = nullptr;
};

TStageObject* copyParams(TStageObject* from, TStageObject* to) {
  TStageObjectParams* params = from->getParams();
  to->assignParams(params);
  delete params;
  return to;
}

// Where an exploded object with no mapped parent hangs: the carried
// pegbar, or the instance column's parent (renumbered past the columns).
TStageObjectId outerParent(const Explode& explode, const TStageObjectId& up) {
  if (explode.carried.isPegbar()) return explode.carried;
  if (up.isColumn() && up.getIndex() > explode.index)
    return TStageObjectId::ColumnId(up.getIndex() - 1 + explode.columns);
  return up;
}

void insertColumns(Explode& explode, Mapping& mapping, QJsonArray& columns,
                   Document& document) {
  TFxSet* inner = explode.child->getFxDag()->getTerminalFxs();
  for (int at = 0; at < explode.columns; ++at) {
    TXshColumn* source = explode.child->getColumn(at);
    const int target   = explode.index + at;
    if (!source) {
      explode.parent->insertColumn(target);
      continue;
    }
    TXshColumn* copy = source->clone();
    if (explode.shift > 0)
      copy->getCellColumn()->insertEmptyCells(0, explode.shift);
    explode.parent->insertColumn(target, copy);
    if (copy->getFx() && !inner->containsFx(source->getFx()))
      explode.parent->getFxDag()->getTerminalFxs()->removeFx(copy->getFx());
    copyCellMarks(source, copy, explode.shift);
    TStageObject* object =
        explode.child->getStageObject(TStageObjectId::ColumnId(at));
    mapping.objects[object] = copyParams(
        object,
        explode.parent->getStageObject(TStageObjectId::ColumnId(target)));
    columns.append(QJsonObject{{"from", document.idForColumn(source)},
                               {"to", document.idForColumn(copy)}});
  }
}

// The pegbars brought out, then every exploded object's parent: a mapped
// child parent where one exists (a column always, a pegbar or the table
// under bring_pegbars), otherwise the carried pegbar or the instance's
// parent.
void placeObjects(const Explode& explode, Mapping& mapping,
                  const TStageObjectId& up, const std::string& handle) {
  TStageObjectTree* tree = explode.parent->getStageObjectTree();
  for (const auto& pair : explode.pegbars) {
    TStageObject* inner = explode.child->getStageObject(pair.first);
    mapping.objects[inner] =
        copyParams(inner, tree->getStageObject(pair.second, true));
  }
  if (mapping.carried) {
    mapping.carried->setName("");
    mapping.carried->setParent(up);
    mapping.carried->setParentHandle(handle);
  }
  for (const auto& pair : mapping.objects) {
    const TStageObjectId inner = pair.first->getParent();
    TStageObject* mapped       = nullptr;
    if (inner.isColumn())
      mapped = explode.parent->getStageObject(
          TStageObjectId::ColumnId(explode.index + inner.getIndex()));
    else if (explode.bringPegbars && !pair.first->getId().isTable()) {
      const auto found =
          mapping.objects.find(explode.child->getStageObject(inner));
      if (found != mapping.objects.end()) mapped = found->second;
    }
    if (mapped) {
      pair.second->setParent(mapped->getId());
      pair.second->setParentHandle(pair.first->getParentHandle());
      continue;
    }
    pair.second->setParent(outerParent(explode, up));
    pair.second->setParentHandle(mapping.carried ? "B" : handle);
  }
}

int shiftCurves(const Explode& explode, const Mapping& mapping) {
  if (explode.shift == 0) return 0;
  int shifted = 0;
  for (const auto& pair : mapping.objects)
    for (int channel = 0; channel < TStageObject::T_ChannelCount; ++channel) {
      TDoubleParam* curve =
          pair.second->getParam(TStageObject::Channel(channel));
      if (!curve || curve->getKeyframeCount() == 0) continue;
      AnimationCurveEdit edit;
      edit.defaultValue = curve->getDefaultValue();
      edit.cycle        = curve->isCycleEnabled();
      for (int key = 0; key < curve->getKeyframeCount(); ++key) {
        TDoubleKeyframe moved = curve->getKeyframe(key);
        moved.m_frame += explode.shift;
        edit.keys.push_back(moved);
      }
      applyAnimationCurveEdit(*curve, edit);
      ++shifted;
    }
  return shifted;
}

QJsonObject commitExplode(Context& context, Document& document,
                          Explode& explode) {
  const QString removed    = document.idForColumn(explode.column);
  const TStageObjectId up  = explode.instance->getParent();
  const std::string handle = explode.instance->getParentHandle();
  TStageObject* instance   = explode.instance;
  context.markMutationStarted();
  Mapping mapping;
  if (explode.carried.isPegbar())
    mapping.carried = copyParams(
        instance, explode.parent->getStageObjectTree()->getStageObject(
                      explode.carried, true));
  const int expired = removeInstance(document, explode);
  QJsonArray columns;
  insertColumns(explode, mapping, columns, document);
  placeObjects(explode, mapping, up, handle);
  rebindSheetGrammar(explode.parent);
  const auto destination = [&](TStageObject* source) {
    if (source == instance) return mapping.carried;
    const auto found = mapping.objects.find(source);
    return found != mapping.objects.end() ? found->second : source;
  };
  const int rewritten = applyExpressionPlan(explode.expressions, destination);
  const int shifted   = shiftCurves(explode, mapping);
  explode.parent->updateFrameCount();
  QJsonArray objects, pegbars;
  for (const auto& pair : mapping.objects) {
    objects.append(QJsonObject{{"from", document.idForObject(pair.first)},
                               {"to", document.idForObject(pair.second)}});
    if (pair.second->getId().isPegbar())
      pegbars.append(document.idForObject(pair.second));
  }
  if (mapping.carried) pegbars.prepend(document.idForObject(mapping.carried));
  QJsonObject result{
      {"removed_instance_column_id", removed},
      {"column_map", columns},
      {"object_map", objects},
      {"inserted_pegbars", pegbars},
      {"expressions_rewritten", rewritten},
      {"curves_shifted", shifted},
      {"curves_baked", bakedRows(document, explode.expressions, destination)},
      {"definition_orphaned", explode.orphaned && !explode.deleteDefinition},
      {"definition_deleted", explode.deleteDefinition},
      {"notes_dropped", explode.notes},
      {"tags_dropped", explode.tags},
      {"cell_marks_dropped", explode.marks}};
  // The handles above are read before the definition's sheet goes.
  const int dropped = explode.deleteDefinition
                          ? removeDefinition(document, explode.definition)
                          : 0;
  result.insert("invalidated_handles", expired + dropped);
  return result;
}

}  // namespace

QJsonValue explodeInstance(Context& context, const QJsonObject& params) {
  Document& document               = getDocument(context, params);
  const ConsequenceRequest request = consequenceRequest(params, ExplodeLosses);
  Explode explode                  = planExplode(document, params);
  QJsonObject applied;
  if (!request.dryRun) {
    requireNoBlocks(explode.blocks);
    requireAcceptedPlan(explode.plan, request);
    applied = commitExplode(context, document, explode);
    validateAutomationExpressions(*document.scene);
  }
  return QJsonObject{
      {"dry_run", request.dryRun},
      {"plan_digest", explode.plan.digest},
      {"plan", explode.plan.reported},
      {"applied", request.dryRun ? QJsonValue() : QJsonValue(applied)}};
}

QJsonObject explodeOperation() {
  const QJsonObject id{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  const QJsonObject frame = integerSchema(0, 999999);
  QJsonObject properties{
      {"document_id", id},
      {"column_id", id},
      {"peg_policy", enumSchema({"bring_pegbars", "columns_only"})},
      {"placement_policy",
       enumSchema({"require_identity", "carry_instance_transform"})},
      {"timing_policy", enumSchema({"require_identity", "shift"})},
      {"expression_policy", enumSchema({"refuse_breaking", "bake_breaking"})},
      {"annotation_policy", enumSchema({"refuse_if_present", "drop"})},
      {"delete_definition", QJsonObject{{"type", "boolean"}}},
      {"bake_range",
       QJsonObject{{"type", "object"},
                   {"properties",
                    QJsonObject{{"start_frame", frame}, {"end_frame", frame}}},
                   {"required", QJsonArray{"start_frame", "end_frame"}},
                   {"additionalProperties", false}}},
      {"parent_sheet_path", sheetPathSchema()}};
  const QJsonObject protocol = consequenceInputProperties(ExplodeLosses);
  for (auto it = protocol.begin(); it != protocol.end(); ++it)
    properties.insert(it.key(), it.value());
  return operation(
      "subxsheet.explode",
      "Replace one instance column with a copy of its sub-xsheet's columns. "
      "dry_run returns the plan; the write quotes its plan_digest.",
      properties,
      {"document_id", "column_id", "peg_policy", "placement_policy",
       "timing_policy", "expression_policy", "annotation_policy"},
      true);
}

}  // namespace GroundzeroAutomation
