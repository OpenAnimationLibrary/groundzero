// subxsheet.collapse and what it shares with subxsheet.explode (contracts
// scene-structure X2, w6-structure SA-6): a plan reviewed by dry_run and
// quoted by plan_digest, built TApp-free from the native Collapse
// (subscenecommand.cpp collapseColumns), with every expression, note, cell
// mark and pose kept consistent or the write refused.

#include "automation_subxsheet_structure.h"
#include "automation_animation.h"
#include "automation_expression.h"
#include "automation_expression_graph.h"
#include "automation_object.h"
#include "automation_scene_host.h"
#include "automation_scene_shared.h"
#include "automation_subxsheet.h"

#include "tdoublekeyframe.h"
#include "tfx.h"
#include "tfxattributes.h"
#include "tgrammar.h"
#include "tparamcontainer.h"
#include "toonz/fxdag.h"
#include "toonz/levelset.h"
#include "toonz/plasticdeformerfx.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/toonzscene.h"
#include "toonz/tpinnedrangeset.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshnoteset.h"
#include "toonzqt/stageobjectsdata.h"

#include <QMap>

#include <cmath>
#include <set>

namespace GroundzeroAutomation {
using SceneShared::enumSchema;
using SceneShared::getDocument;
using SceneShared::integerSchema;

// ------------------------------------------------------------ expressions

namespace {

bool nonKeyframe(TDoubleKeyframe::Type type) {
  return type == TDoubleKeyframe::Expression ||
         type == TDoubleKeyframe::SimilarShape || type == TDoubleKeyframe::File;
}

// One curve's keys through the token map.
void planCurve(CurvePlan& curve, const TDoubleParam& param,
               const TokenMap& map) {
  for (int index = 0; index < param.getKeyframeCount(); ++index) {
    const TDoubleKeyframe& key = param.getKeyframe(index);
    if (!nonKeyframe(key.m_type)) continue;
    if (key.m_type != TDoubleKeyframe::Expression) curve.timeSensitive = true;
    if (key.m_type == TDoubleKeyframe::File) continue;
    const ExpressionScan scan = scanExpression(key.m_expressionText);
    curve.timeSensitive       = curve.timeSensitive || scan.usesFrame;
    std::string text          = key.m_expressionText;
    bool changed              = false;
    for (auto it = scan.references.rbegin(); it != scan.references.rend();
         ++it) {
      const std::optional<std::string> token = map(*it);
      if (!token) {
        if (curve.breaks.isEmpty()) curve.firstBreakFrame = key.m_frame;
        curve.breaks.append(it->nativeToken());
        continue;
      }
      if (*token == it->nativeToken().toStdString()) continue;
      text.replace(it->position, it->length, *token);
      changed = true;
    }
    if (changed) curve.texts.push_back({index, text});
  }
}

double checkedSample(const TDoubleParam& curve, int frame) {
  double value = 0;
  std::string error;
  if (!curve.getValueChecked(frame, value, error) || !std::isfinite(value) ||
      std::abs(value) > 1000000)
    throw Error("invalid_params",
                "A breaking curve has no value inside the profile at a baked "
                "frame.",
                {{"frame", frame}, {"reason", "non_finite"}});
  return value;
}

TDoubleKeyframe sampledKey(const TDoubleKeyframe& first, int frame,
                           double value) {
  TDoubleKeyframe key      = frame == first.m_frame ? first : TDoubleKeyframe();
  key.m_frame              = frame;
  key.m_value              = value;
  key.m_type               = TDoubleKeyframe::Linear;
  key.m_isKeyframe         = true;
  key.m_step               = 1;
  key.m_expressionText     = "";
  key.m_unitName           = "";
  key.m_similarShapeOffset = 0;
  key.m_fileParams         = TDoubleKeyframe::FileParams();
  key.m_speedOut           = TPointD();
  key.m_speedIn            = TPointD();
  key.m_linkedHandles      = true;
  return key;
}

// The curve with each expression, similar-shape and file segment replaced by
// linear keys at every integer frame (the expression.bake rule); nullptr
// when a segment, or a trailing non-keyframe key, lies outside the range.
TDoubleParamP bakedCurve(const TDoubleParam& original, const BakeRange& range) {
  TDoubleParamP baked = new TDoubleParam(original);
  const int count     = original.getKeyframeCount();
  for (int index = 0; index < count; ++index) {
    const TDoubleKeyframe first = original.getKeyframe(index);
    if (!nonKeyframe(first.m_type)) continue;
    const int start = int(first.m_frame);
    const int end   = index + 1 < count
                          ? int(original.getKeyframe(index + 1).m_frame)
                          : start;
    if (start < range.startRow || end > range.endRow) return nullptr;
    for (int frame = start; frame < end; ++frame) {
      const TDoubleKeyframe key =
          sampledKey(first, frame, checkedSample(original, frame));
      if (frame == start)
        baked->setKeyframe(baked->getClosestKeyframe(frame), key);
      else
        baked->setKeyframe(key);
    }
    TDoubleKeyframe last = baked->getKeyframe(baked->getClosestKeyframe(end));
    if (index + 1 < count && nonKeyframe(last.m_type)) continue;
    last = sampledKey(last, end, checkedSample(original, end));
    baked->setKeyframe(baked->getClosestKeyframe(end), last);
  }
  return baked;
}

void replaceKeys(TDoubleParam& destination, const TDoubleParam& source) {
  AnimationCurveEdit edit;
  edit.defaultValue = source.getDefaultValue();
  edit.cycle        = source.isCycleEnabled();
  for (int index = 0; index < source.getKeyframeCount(); ++index)
    edit.keys.push_back(source.getKeyframe(index));
  applyAnimationCurveEdit(destination, edit);
}

}  // namespace

void planExpressionCurves(ExpressionPlan& plan,
                          const std::vector<TStageObject*>& objects,
                          const TokenMap& map, const QString& direction) {
  for (TStageObject* object : objects)
    for (int channel = 0; channel < TStageObject::T_ChannelCount; ++channel) {
      TDoubleParam* param = object->getParam(TStageObject::Channel(channel));
      if (!param || param->getKeyframeCount() == 0) continue;
      CurvePlan curve;
      curve.source    = object;
      curve.channel   = channel;
      curve.direction = direction;
      planCurve(curve, *param, map);
      if (curve.texts.empty() && curve.breaks.isEmpty() && !curve.timeSensitive)
        continue;
      plan.curves.push_back(std::move(curve));
    }
}

void resolveBreaks(ExpressionPlan& plan, std::vector<StructureBlock>& blocks) {
  for (CurvePlan& curve : plan.curves) {
    if (curve.breaks.isEmpty()) {
      plan.rewritten += int(curve.texts.size());
      continue;
    }
    const QJsonObject where{{"channel", expressionChannelName(curve.channel)},
                            {"frame", int(curve.firstBreakFrame)},
                            {"token", curve.breaks.first()},
                            {"direction", curve.direction}};
    if (!plan.baking) {
      blocks.push_back({"breaking_reference", "has_dependents",
                        "An expression names an object that is on the other "
                        "side of the write; bake it (expression_policy "
                        "bake_breaking) or rebind it first.",
                        where});
      continue;
    }
    curve.baked = bakedCurve(
        *curve.source->getParam(TStageObject::Channel(curve.channel)),
        plan.range);
    if (!curve.baked) {
      blocks.push_back({"bake_range_short", "invalid_params",
                        "A breaking curve has a segment outside bake_range.",
                        where});
      continue;
    }
    curve.report = measureBake(
        *curve.source->getParam(TStageObject::Channel(curve.channel)),
        *curve.baked, plan.range);
  }
}

QJsonObject expressionRecord(Document& document, const ExpressionPlan& plan,
                             int rows) {
  QJsonArray breaking;
  for (const CurvePlan& curve : plan.curves) {
    if (curve.breaks.isEmpty() || breaking.size() >= rows) continue;
    breaking.append(QJsonObject{
        {"object_id", document.idForObject(curve.source)},
        {"channel", expressionChannelName(curve.channel)},
        {"frame", int(curve.firstBreakFrame)},
        {"token", curve.breaks.first()},
        {"direction", curve.direction},
        {"treatment", curve.baked ? "bake" : "blocked"},
        {"max_abs_deviation", curve.baked
                                  ? QJsonValue(curve.report.maxAbsDeviation)
                                  : QJsonValue()}});
  }
  return {{"rewritten", plan.rewritten}, {"breaking", breaking}};
}

int applyExpressionPlan(
    const ExpressionPlan& plan,
    const std::function<TStageObject*(TStageObject*)>& destination) {
  int written = 0;
  for (const CurvePlan& curve : plan.curves) {
    TStageObject* owner = destination(curve.source);
    TDoubleParam* param = owner->getParam(TStageObject::Channel(curve.channel));
    if (curve.baked) {
      replaceKeys(*param, *curve.baked);
      continue;
    }
    for (const auto& text : curve.texts) {
      TDoubleKeyframe key  = param->getKeyframe(text.first);
      key.m_expressionText = text.second;
      param->setKeyframe(text.first, key);
      ++written;
    }
  }
  return written;
}

QJsonArray bakedRows(Document& document, const ExpressionPlan& plan,
                     const std::function<TStageObject*(TStageObject*)>& to) {
  QJsonArray rows;
  for (const CurvePlan& curve : plan.curves)
    if (curve.baked && rows.size() < MaxStructurePlanRows)
      rows.append(
          QJsonObject{{"object_id", document.idForObject(to(curve.source))},
                      {"channel", expressionChannelName(curve.channel)},
                      {"bake_report", curve.report.toJsonObject()}});
  return rows;
}

// ------------------------------------------------------------ shared checks

QJsonObject blockRecord(const StructureBlock& block) {
  QJsonObject record = block.where;
  record.insert("reason", block.reason);
  record.insert("message", block.message);
  return record;
}

QJsonArray blockRecords(const std::vector<StructureBlock>& blocks, int rows) {
  QJsonArray records;
  for (const StructureBlock& block : blocks)
    if (records.size() < rows) records.append(blockRecord(block));
  return records;
}

void requireNoBlocks(const std::vector<StructureBlock>& blocks) {
  if (blocks.empty()) return;
  const StructureBlock& first = blocks.front();
  QJsonObject details         = first.where;
  details.insert("reason", first.reason);
  details.insert("blocking", blockRecords(blocks, MaxStructurePlanRows));
  throw Error(first.code, first.message, details);
}

void objectBlocks(Document& document, TStageObject* object,
                  std::vector<StructureBlock>& blocks) {
  const QJsonObject where{{"object_id", document.idForObject(object)}};
  if (object->isLocked())
    blocks.push_back({"locked", "locked", "The object is locked.", where});
  if (object->getSpline() || object->isPathEnabled())
    blocks.push_back({"follows_motion_path", "unsupported_target",
                      "The object follows a motion path.", where});
  const TPinnedRangeSet* pins = object->getPinnedRangeSet();
  if ((pins && pins->getRangeCount() > 0) ||
      (object->getStatus() & TStageObject::STATUS_MASK) == TStageObject::IK)
    blocks.push_back({"ik_or_pins", "unsupported_target",
                      "The object has pinned ranges or inverse kinematics.",
                      where});
  if (object->getOffsetLayerCount() > 0 ||
      object->getPlasticSkeletonDeformation())
    blocks.push_back({"rig_state", "unsupported_target",
                      "The object has offset layers or a Plastic skeleton.",
                      where});
}

void rebindSheetGrammar(TXsheet* sheet) {
  TSyntax::Grammar* grammar = sheet->getStageObjectTree()->getGrammar();
  TStageObjectTree* tree    = sheet->getStageObjectTree();
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    TStageObject* object = tree->getStageObject(index);
    for (int channel = 0; channel < TStageObject::T_ChannelCount; ++channel)
      if (TDoubleParam* curve =
              object->getParam(TStageObject::Channel(channel)))
        curve->setGrammar(grammar);
  }
  std::set<TFx*> effects;
  sheet->getFxDag()->getInternalFxs()->getFxs(effects);
  for (int index = 0; index < sheet->getColumnCount(); ++index)
    if (TXshColumn* column = sheet->getColumn(index))
      if (column->getFx()) effects.insert(column->getFx());
  for (TFx* fx : effects) {
    TParamContainer* params = fx->getParams();
    for (int at = 0; at < params->getParamCount(); ++at)
      if (auto* curve = dynamic_cast<TDoubleParam*>(params->getParam(at)))
        curve->setGrammar(grammar);
  }
}

int copyCellMarks(TXshColumn* from, TXshColumn* to, int shift) {
  TXshCellColumn* source = from ? from->getCellColumn() : nullptr;
  TXshCellColumn* target = to ? to->getCellColumn() : nullptr;
  if (!source || !target) return 0;
  const QMap<int, int> marks = source->getCellMarks();
  for (auto it = marks.constBegin(); it != marks.constEnd(); ++it)
    target->setCellMark(it.key() + shift, it.value());
  return marks.size();
}

bool identityPlacement(TStageObject* object) {
  int first = 0, last = -1;
  if (object->getKeyframeRange(first, last)) return false;
  return object->getLocalPlacement(0) == TAffine() &&
         object->getCenter(0) == TPointD() && object->getOffset() == TPointD();
}

int freePegbar(TXsheet* sheet, int from) {
  while (sheet->getStageObjectTree()->getStageObject(
      TStageObjectId::PegbarId(from), false))
    ++from;
  return from;
}

// --------------------------------------------------------------- collapse

namespace {

const QStringList CollapseLosses{"baked_expressions"};

struct Collapse final {
  TXsheet* parent = nullptr;
  int parentDepth = 0;
  std::vector<int> indices;  // selected columns, ascending
  bool bringPegbars = false;
  std::vector<TStageObjectId> pegbars;  // copied into the child
  std::vector<TFx*> effects;            // internal effects that move
  ExpressionPlan expressions;
  std::vector<StructureBlock> blocks;
  QStringList reasons;  // render_equivalence
  int notes = 0, marks = 0;
  Plan plan;
};

bool selected(const Collapse& collapse, int column) {
  return std::binary_search(collapse.indices.begin(), collapse.indices.end(),
                            column);
}

std::vector<int> readSelection(Document& document, TXsheet* parent,
                               const QJsonArray& ids) {
  std::vector<int> indices;
  for (const QJsonValue& value : ids) {
    TXshColumn* column = document.column(value.toString());
    int found          = -1;
    for (int index = 0; index < parent->getColumnCount(); ++index)
      if (parent->getColumn(index) == column) found = index;
    if (found < 0)
      throw Error("invalid_handle", "The column is not in the parent sheet.",
                  {{"column_id", value}});
    if (std::count(indices.begin(), indices.end(), found))
      throw Error("invalid_params", "A column is named twice.",
                  {{"column_id", value}, {"reason", "duplicate_column"}});
    if (!column->getLevelColumn())
      throw Error("incompatible_column",
                  "Only level columns collapse into a sub-xsheet.",
                  {{"column_id", value}});
    indices.push_back(found);
  }
  std::sort(indices.begin(), indices.end());
  return indices;
}

// Internal effects fed only by the selected columns (the native
// canGenerate rule storeColumnFxs follows), memoized.
bool generated(TFx* fx, const std::set<TFx*>& columns,
               std::map<TFx*, int>& memo) {
  if (columns.count(fx)) return true;
  const auto known = memo.find(fx);
  if (known != memo.end()) return known->second == 1;
  memo[fx]   = 0;
  bool found = false, other = false;
  for (int port = 0; port < fx->getInputPortCount(); ++port) {
    TFx* input = fx->getInputPort(port)->getFx();
    if (!input) continue;
    if (generated(input, columns, memo))
      found = true;
    else
      other = true;
  }
  memo[fx] = found && !other && fx->getInputPortCount() > 0 ? 1 : 0;
  return memo[fx] == 1;
}

void planEffects(Document& document, Collapse& collapse) {
  FxDag* dag = collapse.parent->getFxDag();
  std::set<TFx*> columns;
  for (int index : collapse.indices)
    if (TFx* fx = collapse.parent->getColumn(index)->getFx())
      columns.insert(fx);
  std::map<TFx*, int> memo;
  for (TFx* fx : dag->getInternalFxs()->orderedFxs())
    if (generated(fx, columns, memo)) collapse.effects.push_back(fx);
  // The blocks, the first of which is the error thrown, follow this order.
  std::vector<TFx*> moving = collapse.effects;
  moving.insert(moving.end(), columns.begin(), columns.end());
  sortFxsInSceneOrder(moving);
  const std::set<TFx*> movingSet(moving.begin(), moving.end());
  for (TFx* fx : collapse.effects) {
    const QJsonArray rows =
        expressionFxReferenceRows(document, *collapse.parent, fx);
    if (rows.isEmpty()) continue;
    collapse.blocks.push_back(
        {"expression_references",
         "has_dependents",
         "A stage expression names an effect that moves into the sub-xsheet; "
         "rebind it (expression.rebind) or bake it (expression.bake) first.",
         {{"fx_id", document.idForFx(fx)}, {"dependents", rows}}});
  }
  for (TFx* fx : moving) {
    if (fx->getLinkedFx() != fx)
      collapse.blocks.push_back({"linked_effect",
                                 "unsupported_target",
                                 "An effect that moves shares its parameters "
                                 "with another effect.",
                                 {{"fx_id", document.idForFx(fx)}}});
    for (int at = 0; at < fx->getOutputConnectionCount(); ++at) {
      TFx* owner = fx->getOutputConnection(at)->getOwnerFx();
      if (owner && movingSet.count(owner)) continue;
      collapse.blocks.push_back(
          {"external_fx_consumer",
           "has_dependents",
           "An effect or output outside the selection reads a column or "
           "effect that moves.",
           {{"fx_id", document.idForFx(fx)}}});
    }
  }
}

// The parent chain of each selected column: pegbars copied under
// bring_parent_pegbars; a camera, a column outside the selection or a
// pegbar left behind change the render.
void planParents(Document& document, Collapse& collapse) {
  TXsheet* parent = collapse.parent;
  std::set<TStageObjectId> pegbars;
  for (int index : collapse.indices) {
    TStageObject* object =
        parent->getStageObject(TStageObjectId::ColumnId(index));
    objectBlocks(document, object, collapse.blocks);
    for (TStageObject* child : object->getChildren()) {
      const TStageObjectId id = child->getId();
      if (!id.isColumn() || !selected(collapse, id.getIndex()))
        collapse.blocks.push_back(
            {"external_children",
             "has_dependents",
             "An object outside the selection is parented to a selected "
             "column.",
             {{"object_id", document.idForObject(child)}}});
    }
    TStageObjectId up = object->getParent();
    if (up.isColumn() && !selected(collapse, up.getIndex()))
      collapse.blocks.push_back(
          {"external_parent",
           "unsupported_transform",
           "A selected column is parented to a column outside the selection.",
           {{"object_id", document.idForObject(object)}}});
    while (up.isPegbar() || up.isCamera()) {
      TStageObject* step = parent->getStageObject(up);
      if (up.isCamera()) {
        collapse.blocks.push_back(
            {"camera_parented",
             "unsupported_transform",
             "A selected column's parent chain reaches a camera.",
             {{"object_id", document.idForObject(object)}}});
        break;
      }
      if (!collapse.bringPegbars && !identityPlacement(step) &&
          !collapse.reasons.contains("parent_pegbars_dropped"))
        collapse.reasons.append("parent_pegbars_dropped");
      if (collapse.bringPegbars && !pegbars.count(up)) {
        objectBlocks(document, step, collapse.blocks);
        pegbars.insert(up);
      }
      up = step->getParent();
    }
  }
  collapse.pegbars.assign(pegbars.begin(), pegbars.end());
}

void planCollapseExpressions(Collapse& collapse) {
  TXsheet* parent = collapse.parent;
  std::vector<TStageObject*> moving, staying;
  for (int index : collapse.indices)
    moving.push_back(parent->getStageObject(TStageObjectId::ColumnId(index)));
  for (const TStageObjectId& id : collapse.pegbars)
    moving.push_back(parent->getStageObject(id));
  const std::vector<int> indices = collapse.indices;
  const std::set<TStageObjectId> pegbars(collapse.pegbars.begin(),
                                         collapse.pegbars.end());
  planExpressionCurves(
      collapse.expressions, moving,
      [&](const ExpressionReference& ref) -> std::optional<std::string> {
        using Object = ExpressionReference::Object;
        if (ref.object == Object::Column) {
          const auto at = std::find(indices.begin(), indices.end(), ref.index);
          if (at == indices.end()) return std::nullopt;
          return "col" + std::to_string(at - indices.begin() + 1);
        }
        if (ref.object == Object::Pegbar &&
            pegbars.count(TStageObjectId::PegbarId(ref.index)))
          return ref.nativeToken().toStdString();
        return std::nullopt;
      },
      "outbound");
  TStageObjectTree* tree = parent->getStageObjectTree();
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    TStageObject* object    = tree->getStageObject(index);
    const TStageObjectId id = object->getId();
    if (!(id.isColumn() && selected(collapse, id.getIndex())))
      staying.push_back(object);
  }
  const int first = indices.front();
  planExpressionCurves(
      collapse.expressions, staying,
      [&](const ExpressionReference& ref) -> std::optional<std::string> {
        if (ref.object != ExpressionReference::Object::Column)
          return ref.nativeToken().toStdString();
        if (std::count(indices.begin(), indices.end(), ref.index))
          return std::nullopt;
        int after = ref.index -
                    int(std::count_if(indices.begin(), indices.end(),
                                      [&](int at) { return at < ref.index; }));
        if (ref.index > first) ++after;
        return "col" + std::to_string(after + 1);
      },
      "inbound");
  resolveBreaks(collapse.expressions, collapse.blocks);
}

void planBounds(ToonzScene& scene, Collapse& collapse) {
  const NestGraph graph = nestGraph(scene);
  const NestStats stats = nestStats(graph);
  int below             = 0;
  for (const NestEdge& edge : graph.edges.at(collapse.parent))
    if (selected(collapse, edge.column))
      below = std::max(below, 1 + stats.height.value(edge.sheet));
  if (graph.definitions + 1 > MaxDefinitions ||
      collapse.parentDepth + 1 + below > SheetDepthLimit ||
      stats.totalExpanded + stats.occurrences.value(collapse.parent) >
          MaxExpandedInstances)
    collapse.blocks.push_back({"budget",
                               "resource_limit",
                               "The new sub-xsheet would pass the nesting "
                               "bounds (64 definitions, depth 16, 4,096 "
                               "expanded instances).",
                               {}});
}

void planAnnotations(Document& document, Collapse& collapse) {
  for (const TXshNoteSet::Note& note : collapse.parent->getNotes()->m_notes)
    if (selected(collapse, note.m_col)) ++collapse.notes;
  for (int index : collapse.indices) {
    TXshColumn* column = collapse.parent->getColumn(index);
    collapse.marks += column->getCellColumn()->getCellMarks().size();
    if (collapse.parent != document.scene->getTopXsheet()) continue;
    try {
      automationRequireRemovable(
          document,
          *collapse.parent->getStageObject(TStageObjectId::ColumnId(index)));
    } catch (const Error& error) {
      // Expression dependents are the expression plan's to resolve.
      const QString reason = error.details.value("reason").toString();
      if (reason == "expression_references") continue;
      collapse.blocks.push_back(
          {reason.isEmpty() ? QString("has_dependents") : reason,
           error.code,
           error.message,
           {{"column_id", document.idForColumn(column)}}});
    }
  }
}

QJsonObject collapseRecord(Document& document, const Collapse& collapse,
                           int rows) {
  QJsonArray columns, pegbars, effects;
  for (int index : collapse.indices)
    columns.append(document.idForColumn(collapse.parent->getColumn(index)));
  for (const TStageObjectId& id : collapse.pegbars)
    if (pegbars.size() < rows)
      pegbars.append(document.idForObject(collapse.parent->getStageObject(id)));
  for (TFx* fx : collapse.effects)
    if (effects.size() < rows) effects.append(document.idForFx(fx));
  const int first     = collapse.indices.front();
  const int last      = std::max(collapse.indices.back() - first, 0);
  QStringList reasons = collapse.reasons;
  if (last + 1 != int(collapse.indices.size()))
    reasons.append("stacking_order_changed");
  for (const CurvePlan& curve : collapse.expressions.curves)
    if (curve.baked && curve.report.maxAbsDeviation > 0 &&
        !reasons.contains("baked_curves"))
      reasons.append("baked_curves");
  return {
      {"admissible", collapse.blocks.empty()},
      {"blocking", blockRecords(collapse.blocks, rows)},
      {"expressions", expressionRecord(document, collapse.expressions, rows)},
      {"render_equivalence",
       QJsonObject{{"expected", reasons.isEmpty()},
                   {"reasons", QJsonArray::fromStringList(reasons)}}},
      {"instance", QJsonObject{{"column_position", first}, {"start_row", 0}}},
      {"moves", QJsonObject{{"columns", columns},
                            {"pegbars_copied", pegbars},
                            {"fx_moved", effects}}},
      {"annotations", QJsonObject{{"notes_moved", collapse.notes},
                                  {"cell_marks_moved", collapse.marks},
                                  {"tags", "stay_in_parent"}}},
      {"losses", QJsonArray::fromStringList(collapse.plan.unrequested)}};
}

Collapse planCollapse(Document& document, const QJsonObject& params) {
  Collapse collapse;
  const QJsonArray path = params.value("parent_sheet_path").toArray();
  collapse.parent       = resolveSheetPath(document, path);
  collapse.parentDepth  = path.size();
  collapse.indices      = readSelection(document, collapse.parent,
                                        params.value("column_ids").toArray());
  collapse.bringPegbars = params.value("peg_policy") == "bring_parent_pegbars";
  const QString name    = requiredString(params, "name");
  if (document.scene->getLevelSet()->getLevel(name.toStdWString()))
    throw Error("name_conflict", "A level of this document has that name.",
                {{"name", name}});
  ExpressionPlan& expressions = collapse.expressions;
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
  planParents(document, collapse);
  planEffects(document, collapse);
  planBounds(*document.scene, collapse);
  planAnnotations(document, collapse);
  planCollapseExpressions(collapse);
  for (int index : collapse.indices)
    if (collapse.parent->getColumn(index)->isLocked())
      collapse.blocks.push_back(
          {"locked",
           "locked",
           "The column is locked.",
           {{"column_id",
             document.idForColumn(collapse.parent->getColumn(index))}}});
  for (const CurvePlan& curve : expressions.curves)
    if (curve.baked && !collapse.plan.unrequested.contains("baked_expressions"))
      collapse.plan.unrequested.append("baked_expressions");
  QJsonObject full = collapseRecord(document, collapse, 1 << 30);
  full.insert("revision", document.revisionText());
  full.insert("name", name);
  collapse.plan.digest = planDigest(full);
  collapse.plan.reported =
      collapseRecord(document, collapse, MaxStructurePlanRows);
  return collapse;
}

// ---- commit

struct Child final {
  TXshChildLevel* level = nullptr;
  TXsheet* sheet        = nullptr;
  QMap<TStageObjectId, TStageObjectId> ids;
  QMap<TFx*, TFx*> effects;
};

// The native store/restore of the selection into a new child sheet, then
// the pegbar copies (bringPegbarsInsideChildXsheet) and the parent camera's
// size and resolution.
Child buildChild(Document& document, const Collapse& collapse,
                 const QString& name) {
  Child child;
  TXshLevel* level =
      document.scene->createNewLevel(CHILD_XSHLEVEL, name.toStdWString());
  if (!level || !level->getChildLevel() ||
      QString::fromStdWString(level->getName()) != name)
    throw Error("native_error", "The native sub-xsheet was not created.");
  child.level = level->getChildLevel();
  child.sheet = child.level->getXsheet();
  const std::set<int> indices(collapse.indices.begin(), collapse.indices.end());
  std::set<int> targets;
  for (int index = 0; index < int(indices.size()); ++index)
    targets.insert(index);
  StageObjectsData data;
  data.storeColumns(indices, collapse.parent, 0);
  data.storeColumnFxs(indices, collapse.parent, 0);
  std::list<int> splines;
  data.restoreObjects(targets, splines, child.sheet, StageObjectsData::eDoClone,
                      child.ids, child.effects);
  for (const TStageObjectId& id : collapse.pegbars) {
    TStageObject* source       = collapse.parent->getStageObject(id);
    TStageObjectParams* params = source->getParams();
    TStageObject* copy         = child.sheet->getStageObject(id);
    copy->assignParams(params);
    delete params;
    copy->setParent(source->getParent());
    copy->setParentHandle(source->getParentHandle());
  }
  for (int at = 0; collapse.bringPegbars && at < int(collapse.indices.size());
       ++at) {
    TStageObject* source = collapse.parent->getStageObject(
        TStageObjectId::ColumnId(collapse.indices[at]));
    if (!source->getParent().isPegbar()) continue;
    TStageObject* copy =
        child.sheet->getStageObject(TStageObjectId::ColumnId(at));
    copy->setParent(source->getParent());
    copy->setParentHandle(source->getParentHandle());
  }
  matchParentCamera(collapse.parent, child.sheet);
  return child;
}

int moveAnnotations(const Collapse& collapse, const Child& child) {
  int marks = 0;
  for (int at = 0; at < int(collapse.indices.size()); ++at)
    marks += copyCellMarks(collapse.parent->getColumn(collapse.indices[at]),
                           child.sheet->getColumn(at), 0);
  QList<TXshNoteSet::Note>& notes = collapse.parent->getNotes()->m_notes;
  for (int index = notes.size() - 1; index >= 0; --index) {
    const auto at = std::find(collapse.indices.begin(), collapse.indices.end(),
                              notes[index].m_col);
    if (at == collapse.indices.end()) continue;
    TXshNoteSet::Note note = notes[index];
    note.m_col             = int(at - collapse.indices.begin());
    child.sheet->getNotes()->addNote(note);
    notes.removeAt(index);
  }
  return marks;
}

template <typename Value>
void forgetMatching(QHash<QString, Value*>& handles, Value* value) {
  for (auto it = handles.begin(); it != handles.end();) {
    if (it.value() == value)
      it = handles.erase(it);
    else
      ++it;
  }
}

// Removes the selected columns and the effects that moved with them from
// the parent; returns how many handles expired.
int removeSelection(Document& document, const Collapse& collapse) {
  FxDag* dag  = collapse.parent->getFxDag();
  int expired = 0;
  for (TFx* fx : collapse.effects) {
    expired += document.effects.values().count(fx);
    forgetMatching(document.effects, fx);
    while (fx->getOutputConnectionCount() > 0)
      fx->getOutputConnection(0)->setFx(nullptr);
    fx->disconnectAll();
    dag->removeFxId(fx);
    dag->removeFromXsheet(fx);
    dag->getInternalFxs()->removeFx(fx);
  }
  for (auto it = collapse.indices.rbegin(); it != collapse.indices.rend();
       ++it) {
    TXshColumn* column = collapse.parent->getColumn(*it);
    TStageObject* object =
        collapse.parent->getStageObject(TStageObjectId::ColumnId(*it));
    expired += document.columns.values().count(column) +
               document.objects.values().count(object);
    forgetMatching(document.columns, column);
    forgetMatching(document.objects, object);
    if (TFx* fx = column->getFx()) {
      expired += document.effects.values().count(fx);
      forgetMatching(document.effects, fx);
      dag->removeFxId(fx);
    }
    collapse.parent->removeColumn(*it);
  }
  return expired;
}

QJsonObject commitCollapse(Context& context, Document& document,
                           const Collapse& collapse, const QString& name) {
  QJsonArray columns, objects, effects;
  std::vector<TStageObject*> sources;
  for (int index : collapse.indices) {
    columns.append(document.idForColumn(collapse.parent->getColumn(index)));
    sources.push_back(
        collapse.parent->getStageObject(TStageObjectId::ColumnId(index)));
  }
  for (const TStageObjectId& id : collapse.pegbars)
    sources.push_back(collapse.parent->getStageObject(id));
  context.markMutationStarted();
  Child child     = buildChild(document, collapse, name);
  const int marks = moveAnnotations(collapse, child);
  std::map<TStageObject*, TStageObject*> moved;
  for (size_t at = 0; at < sources.size(); ++at) {
    const TStageObjectId to = at < collapse.indices.size()
                                  ? TStageObjectId::ColumnId(int(at))
                                  : sources[at]->getId();
    moved[sources[at]]      = child.sheet->getStageObject(to);
    objects.append(
        QJsonObject{{"from", document.idForObject(sources[at])},
                    {"to", document.idForObject(moved[sources[at]])}});
  }
  std::vector<TFx*> originals(child.effects.keyBegin(), child.effects.keyEnd());
  sortFxsInSceneOrder(originals);
  for (TFx* original : originals)
    effects.append(
        QJsonObject{{"from", document.idForFx(original)},
                    {"to", document.idForFx(child.effects.value(original))}});
  const int expired = removeSelection(document, collapse);
  const int first   = collapse.indices.front();
  insertColumnAt(collapse.parent, first);
  const int rows = child.sheet->getFrameCount();
  for (int row = 0; row < rows; ++row)
    collapse.parent->setCell(row, first,
                             TXshCell(child.level, TFrameId(row + 1)));
  collapse.parent->getStageObject(TStageObjectId::ColumnId(first))
      ->setParent(TStageObjectId::TableId);
  rebindSheetGrammar(child.sheet);
  const auto destination = [&](TStageObject* source) {
    const auto found = moved.find(source);
    return found == moved.end() ? source : found->second;
  };
  const int rewritten = applyExpressionPlan(collapse.expressions, destination);
  child.sheet->updateFrameCount();
  collapse.parent->updateFrameCount();
  QJsonArray columnMap;
  for (int at = 0; at < columns.size(); ++at)
    columnMap.append(
        QJsonObject{{"from", columns[at]},
                    {"to", document.idForColumn(child.sheet->getColumn(at))}});
  return {
      {"definition", definitionRecord(document, child.level)},
      {"instance_column_id",
       document.idForColumn(collapse.parent->getColumn(first))},
      {"column_map", columnMap},
      {"object_map", objects},
      {"fx_map", effects},
      {"expressions_rewritten", rewritten},
      {"curves_baked", bakedRows(document, collapse.expressions, destination)},
      {"notes_moved", collapse.notes},
      {"cell_marks_moved", marks},
      {"invalidated_handles", expired}};
}

}  // namespace

QJsonValue collapseColumns(Context& context, const QJsonObject& params) {
  Document& document               = getDocument(context, params);
  const ConsequenceRequest request = consequenceRequest(params, CollapseLosses);
  const Collapse collapse          = planCollapse(document, params);
  QJsonObject applied;
  if (!request.dryRun) {
    requireNoBlocks(collapse.blocks);
    requireAcceptedPlan(collapse.plan, request);
    applied = commitCollapse(context, document, collapse,
                             requiredString(params, "name"));
    validateAutomationExpressions(*document.scene);
  }
  return QJsonObject{
      {"dry_run", request.dryRun},
      {"plan_digest", collapse.plan.digest},
      {"plan", collapse.plan.reported},
      {"applied", request.dryRun ? QJsonValue() : QJsonValue(applied)}};
}

QJsonObject collapseOperation() {
  const QJsonObject id{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  const QJsonObject frame = integerSchema(0, 999999);
  QJsonObject properties{
      {"document_id", id},
      {"column_ids", QJsonObject{{"type", "array"},
                                 {"items", id},
                                 {"minItems", 1},
                                 {"maxItems", 256}}},
      {"name", boundedNameSchema(128, true)},
      {"peg_policy", enumSchema({"bring_parent_pegbars", "columns_only"})},
      {"expression_policy", enumSchema({"refuse_breaking", "bake_breaking"})},
      {"bake_range",
       QJsonObject{{"type", "object"},
                   {"properties",
                    QJsonObject{{"start_frame", frame}, {"end_frame", frame}}},
                   {"required", QJsonArray{"start_frame", "end_frame"}},
                   {"additionalProperties", false}}},
      {"parent_sheet_path", sheetPathSchema()}};
  const QJsonObject protocol = consequenceInputProperties(CollapseLosses);
  for (auto it = protocol.begin(); it != protocol.end(); ++it)
    properties.insert(it.key(), it.value());
  return operation(
      "subxsheet.collapse",
      "Collapse columns into a new sub-xsheet shown by one instance column. "
      "dry_run returns the plan; the write quotes its plan_digest.",
      properties,
      {"document_id", "column_ids", "name", "peg_policy", "expression_policy"},
      true);
}

}  // namespace GroundzeroAutomation
