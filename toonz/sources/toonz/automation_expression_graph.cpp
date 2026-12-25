#include "automation_expression_graph.h"

#include "automation_curve_data.h"

#include "automation_animation.h"
#include "automation_expression.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tgrammar.h"
#include "tparser.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectid.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"

#include <QJsonArray>

#include <algorithm>
#include <cmath>

namespace GroundzeroAutomation {
namespace {

using Stage = TStageObject;

// Costs past this are refused anyway; the cap keeps the sums finite.
constexpr double CostCap = 1e15;

bool nonKeyframe(TDoubleKeyframe::Type type) {
  return type == TDoubleKeyframe::Expression ||
         type == TDoubleKeyframe::SimilarShape || type == TDoubleKeyframe::File;
}

bool holdsNonKeyframe(const TDoubleParam& curve) {
  for (int index = 0; index < curve.getKeyframeCount(); ++index)
    if (nonKeyframe(curve.getKeyframe(index).m_type)) return true;
  return false;
}

int referencedChannel(const QString& name) {
  if (name == "rotation") return Stage::T_Angle;
  if (name == "scale") return Stage::T_Scale;
  if (name == "scale_x") return Stage::T_ScaleX;
  if (name == "scale_y") return Stage::T_ScaleY;
  return Stage::T_Path;
}

void failSegment(ExpressionSegment& segment, const QString& status,
                 const QString& reason, const QString& message,
                 int position = -1) {
  segment.status   = status;
  segment.reason   = reason;
  segment.message  = message;
  segment.position = position;
}

QString scanStatus(const ExpressionScan& scan) {
  if (scan.code == "parse_error") return "parse_error";
  if (scan.code == "unsupported_reference") return "unsupported_reference";
  if (scan.code == "resource_limit") return "limit";
  if (scan.reason == "non_finite") return "non_finite";
  if (scan.reason == "character") return "parse_error";
  return "unsupported_function";
}

// A file segment (E3) reads a canonical copy this worker wrote or verified;
// it names no other curve.
void checkFileSegment(int channel, const TDoubleKeyframe& key,
                      ExpressionSegment& segment) {
  if (!expressionChannel(channel))
    return failSegment(segment, "unsupported_key", "file_curve",
                       "File keys are admitted on x, y, rotation and the "
                       "scales of stage channels only.");
  const int fields =
      verifiedCurveCopyFields(key.m_fileParams.m_path.getQString());
  if (fields == 0)
    return failSegment(segment, "unsupported_key", "file_curve",
                       "The file key names no curve data this worker "
                       "imported.");
  if (key.m_fileParams.m_fieldIndex < 0 ||
      key.m_fileParams.m_fieldIndex >= fields)
    return failSegment(segment, "unsupported_key", "file_field",
                       "The file key names a field its curve data lacks.");
  if (segment.end <= segment.start)
    return failSegment(segment, "missing_end_key", "missing_end_key",
                       "A file segment must end at a following key.");
  if (segment.end - segment.start > MaxExpressionSegment)
    return failSegment(segment, "limit", "segment_length",
                       "A file segment spans at most 10,000 frames.");
  if (!expressionUnits(channel).contains(expressionApiUnit(key.m_unitName)))
    return failSegment(segment, "invalid_unit", "unit",
                       "The file key's unit is not one this channel admits.");
}

// An effect's curve is found by the native grammar of the sheet, by the
// effect's id and a parameter name the string table and labels translate, so
// the native checker decides whether the text resolves (SA-7); the target of
// such a reference is no stage object.
void requireFxReferences(TXsheet& sheet, ExpressionSegment& segment) {
  if (nativeSyntaxCorrect(sheet.getStageObjectTree()->getGrammar(),
                          segment.text))
    return;
  for (const ExpressionReference& reference : segment.scan.references)
    if (reference.object == ExpressionReference::Object::Fx)
      return failSegment(
          segment, "unresolved_reference", "fx_reference",
          "The expression names " + reference.nativeToken() + "." +
              reference.parameter +
              (reference.leaf.isEmpty() ? "" : "." + reference.leaf) +
              ", which is no curve of an effect in this sheet.",
          reference.position);
}

// The profile checks of one segment that need no other curve.
void checkSegment(TXsheet& sheet, int channel, const TDoubleKeyframe& key,
                  ExpressionSegment& segment) {
  if (key.m_type == TDoubleKeyframe::File)
    return checkFileSegment(channel, key, segment);
  if (segment.text.rfind("seexpr1:", 0) == 0)
    return failSegment(segment, "unsupported_key", "seexpr",
                       "SeExpr keys are read only.");
  if (!expressionChannel(channel))
    return failSegment(
        segment,
        channel == Stage::T_Path ? "unsupported_key" : "unsupported_channel",
        "expression_target",
        "Expression keys are admitted on x, y, rotation and the "
        "scales of stage channels only.");
  segment.scan = scanExpression(segment.text);
  if (!segment.scan.admitted())
    return failSegment(segment, scanStatus(segment.scan), segment.scan.reason,
                       segment.scan.message, segment.scan.position);
  if (segment.end <= segment.start)
    return failSegment(segment, "missing_end_key", "missing_end_key",
                       "An expression segment must end at a following key.");
  const double length = segment.end - segment.start;
  if (length > MaxExpressionSegment)
    return failSegment(segment, "limit", "segment_length",
                       "An expression segment spans at most 10,000 frames.");
  if (!segment.similar &&
      !expressionUnits(channel).contains(expressionApiUnit(key.m_unitName)))
    return failSegment(segment, "invalid_unit", "unit",
                       "The expression unit is not one this channel admits.");
  // A similar-shape key carries the unit its text was written in (saved
  // since W6E-7); one without it takes the user's length unit when first
  // evaluated, which cycle() then converts with.
  if (segment.similar && !segment.scan.cycleDivisors.empty() &&
      (channel == Stage::T_X || channel == Stage::T_Y) &&
      key.m_unitName.empty())
    return failSegment(segment, "unsupported_function", "unit_not_recorded",
                       "cycle() inside a similar-shape key on x or y converts "
                       "with the user's length unit unless the key records "
                       "one; write the key again with animation.set_keys.");
  for (const double divisor : segment.scan.cycleDivisors)
    if (length / divisor > MaxCycleDepth)
      return failSegment(
          segment, "limit", "cycle_depth",
          "cycle(n) may fold at most 32 times inside its segment.");
  bool namesFx = false;
  for (const ExpressionReference& reference : segment.scan.references) {
    namesFx = namesFx || reference.object == ExpressionReference::Object::Fx;
    TStageObject* target = resolveReference(sheet, reference);
    if (!target && reference.object != ExpressionReference::Object::Fx)
      return failSegment(segment, "unresolved_reference", "missing_object",
                         "The expression names " + reference.nativeToken() +
                             ", which does not exist in this sheet.",
                         reference.position);
    segment.targets.push_back(target);
  }
  if (namesFx) requireFxReferences(sheet, segment);
}

double cycleMultiplier(const ExpressionSegment& segment) {
  const auto& divisors = segment.scan.cycleDivisors;
  if (divisors.empty()) return 1;
  double depth = 0;
  for (const double divisor : divisors)
    depth = std::max(depth, std::ceil((segment.end - segment.start) / divisor));
  const double calls = double(divisors.size());
  if (calls == 1) return depth + 1;
  return std::min(CostCap, (std::pow(calls, depth + 1) - 1) / (calls - 1));
}

double offsetCost(TStageObject* object, int channel) {
  if (!Stage::isOffsetChannel(Stage::Channel(channel))) return 0;
  return 2.0 * object->getOffsetLayerCount();
}

}  // namespace

bool nativeSyntaxCorrect(const TSyntax::Grammar* grammar,
                         const std::string& text) {
  if (!grammar) return false;
  TSyntax::Parser checker(grammar);
  std::vector<TSyntax::SyntaxToken> tokens;
  return checker.checkSyntax(tokens, text) == TSyntax::Parser::Correct;
}

QString nativeObjectToken(TStageObject* object) {
  const TStageObjectId id = object->getId();
  if (id.isTable()) return "table";
  if (id.isColumn()) return "col" + QString::number(id.getIndex() + 1);
  if (id.isPegbar()) return "peg" + QString::number(id.getIndex() + 1);
  if (id.isCamera()) return "cam" + QString::number(id.getIndex() + 1);
  return QString::fromStdString(id.toString());
}

QString expressionChannelName(int channel) {
  static const std::map<int, QString> names{{Stage::T_Angle, "rotation"},
                                            {Stage::T_X, "x"},
                                            {Stage::T_Y, "y"},
                                            {Stage::T_Z, "z"},
                                            {Stage::T_SO, "so"},
                                            {Stage::T_ScaleX, "scale_x"},
                                            {Stage::T_ScaleY, "scale_y"},
                                            {Stage::T_Scale, "scale"},
                                            {Stage::T_Path, "path_position"},
                                            {Stage::T_ShearX, "shear_x"},
                                            {Stage::T_ShearY, "shear_y"},
                                            {Stage::T_RotX, "rotation_x"},
                                            {Stage::T_RotY, "rotation_y"},
                                            {Stage::T_FocusZ, "focus_z"},
                                            {Stage::T_Aperture, "aperture"},
                                            {Stage::T_RotationX, "am_rotation_x"},
                                            {Stage::T_RotationY, "am_rotation_y"},
                                            {Stage::T_ScaleZ, "am_scale_z"},
                                            {Stage::T_CenterZ, "am_center_z"}};
  const auto found = names.find(channel);
  return found == names.end() ? QString("unknown") : found->second;
}

TStageObject* resolveReference(TXsheet& sheet,
                               const ExpressionReference& reference) {
  TStageObjectId id = TStageObjectId::TableId;
  switch (reference.object) {
  case ExpressionReference::Object::Table:
    break;
  case ExpressionReference::Object::Column:
    id = TStageObjectId::ColumnId(reference.index);
    break;
  case ExpressionReference::Object::Pegbar:
    id = TStageObjectId::PegbarId(reference.index);
    break;
  case ExpressionReference::Object::Camera:
    id = TStageObjectId::CameraId(reference.index);
    break;
  case ExpressionReference::Object::Fx:
    return nullptr;
  }
  return sheet.getStageObjectTree()->getStageObject(id, false);
}

ExpressionGraph::ExpressionGraph(TXsheet& sheet, const Replacements& replaced) {
  collectCurves(sheet, replaced);
  markReferenceCycles();
  measureCurves();
}

const ExpressionCurveInfo* ExpressionGraph::curveOf(
    const ExpressionCurveId& id) const {
  const auto found = m_index.find(id);
  return found == m_index.end() ? nullptr : &m_curves[found->second];
}

void ExpressionGraph::collectCurves(TXsheet& sheet,
                                    const Replacements& replaced) {
  TStageObjectTree* tree = sheet.getStageObjectTree();
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    TStageObject* object = tree->getStageObject(index);
    for (int channel = 0; channel < Stage::T_ChannelCount; ++channel) {
      const ExpressionCurveId curveId{object, channel};
      const auto found = replaced.find(curveId);
      const TDoubleParam* curve =
          found != replaced.end() ? found->second
                                  : object->getParam(Stage::Channel(channel));
      if (!curve || !holdsNonKeyframe(*curve)) continue;
      ExpressionCurveInfo info;
      info.id         = curveId;
      info.curve      = curve;
      const int count = curve->getKeyframeCount();
      for (int key = 0; key < count; ++key) {
        const TDoubleKeyframe& native = curve->getKeyframe(key);
        if (!nonKeyframe(native.m_type)) continue;
        ExpressionSegment segment;
        segment.key     = key;
        segment.start   = native.m_frame;
        segment.end     = key + 1 < count ? curve->getKeyframe(key + 1).m_frame
                                          : native.m_frame;
        segment.similar = native.m_type == TDoubleKeyframe::SimilarShape;
        segment.text    = native.m_expressionText;
        checkSegment(sheet, channel, native, segment);
        info.segments.push_back(std::move(segment));
      }
      m_index[curveId] = m_curves.size();
      m_curves.push_back(std::move(info));
    }
  }
}

void ExpressionGraph::markReferenceCycles() {
  const std::size_t count = m_curves.size();
  std::vector<std::vector<std::size_t>> edges(count);
  for (std::size_t from = 0; from < count; ++from)
    for (const ExpressionSegment& segment : m_curves[from].segments)
      for (std::size_t r = 0; r < segment.targets.size(); ++r) {
        if (!segment.scan.references[r].readsStageCurve()) continue;
        const auto found = m_index.find(
            {segment.targets[r],
             referencedChannel(segment.scan.references[r].channel)});
        if (found != m_index.end()) edges[from].push_back(found->second);
      }
  std::vector<int> color(count, 0);
  for (std::size_t start = 0; start < count; ++start) {
    if (color[start]) continue;
    std::vector<std::pair<std::size_t, std::size_t>> stack{{start, 0}};
    color[start] = 1;
    while (!stack.empty()) {
      auto& [node, next] = stack.back();
      if (next == edges[node].size()) {
        color[node] = 2;
        stack.pop_back();
        continue;
      }
      const std::size_t target = edges[node][next++];
      if (color[target] == 0) {
        color[target] = 1;
        stack.push_back({target, 0});
      } else if (color[target] == 1) {
        std::vector<ExpressionCurveId> path;
        bool on = false;
        for (const auto& frame : stack) {
          on = on || frame.first == target;
          if (on) path.push_back(m_curves[frame.first].id);
        }
        path.push_back(m_curves[target].id);
        for (std::size_t i = 0; i + 1 < path.size(); ++i) {
          ExpressionCurveInfo& curve = m_curves[m_index[path[i]]];
          if (curve.cyclePath.empty()) curve.cyclePath = path;
          for (ExpressionSegment& segment : curve.segments)
            if (segment.status == "ok")
              failSegment(segment, "cycle", "cycle",
                          "The expression references form a cycle.");
        }
      }
    }
  }
}

// The graph index of a reference's curve, when it holds expression keys.
const ExpressionCurveInfo* ExpressionGraph::referenceCurve(
    const ExpressionSegment& segment, std::size_t reference) const {
  if (!segment.scan.references[reference].readsStageCurve()) return nullptr;
  return curveOf(
      {segment.targets[reference],
       referencedChannel(segment.scan.references[reference].channel)});
}

// Cost and depth of one segment from its targets' measures; a target on a
// reference cycle makes the segment a cycle too.
double ExpressionGraph::expressionSegmentCost(
    ExpressionCurveInfo& curve, ExpressionSegment& segment) const {
  double cost = segment.scan.nodes;
  for (std::size_t r = 0; r < segment.targets.size(); ++r) {
    const ExpressionCurveInfo* other = referenceCurve(segment, r);
    const bool readsCurve = segment.scan.references[r].readsStageCurve();
    const int channel =
        readsCurve ? referencedChannel(segment.scan.references[r].channel) : -1;
    if (other && !other->cyclePath.empty()) {
      if (curve.cyclePath.empty()) curve.cyclePath = other->cyclePath;
      failSegment(segment, "cycle", "reaches_cycle",
                  "The expression reaches a reference cycle.");
      return 1;
    }
    cost += (other ? other->cost : 1) +
            (readsCurve ? offsetCost(segment.targets[r], channel) : 0);
    curve.depth = std::max(curve.depth, 1 + (other ? other->depth : 0));
  }
  cost *= cycleMultiplier(segment) * (segment.similar ? 3 : 1);
  return std::min(cost, CostCap);
}

void ExpressionGraph::measureExpressionCurve(ExpressionCurveInfo& curve) const {
  double widest = 0;
  for (ExpressionSegment& segment : curve.segments)
    if (segment.status == "ok")
      widest = std::max(widest, expressionSegmentCost(curve, segment));
  curve.cost = std::min(CostCap, 1 + 2 * widest);
  for (ExpressionSegment& segment : curve.segments) {
    if (segment.status != "ok") continue;
    if (curve.depth > MaxExpressionDepth)
      failSegment(segment, "limit", "depth",
                  "Expression references chain more than 8 curves deep.");
    else if (curve.cost > MaxExpressionCost)
      failSegment(segment, "limit", "cost",
                  "One sample of this curve costs more than 100,000 nodes.");
    return;
  }
}

// Measures every curve after the curves it references (an iterative
// post-order: a hostile read-only sheet may chain thousands of curves).
void ExpressionGraph::measureCurves() {
  std::vector<int> state(m_curves.size(), 0);
  for (std::size_t start = 0; start < m_curves.size(); ++start) {
    std::vector<std::pair<std::size_t, bool>> stack{{start, false}};
    while (!stack.empty()) {
      const auto [node, expanded] = stack.back();
      stack.pop_back();
      if (state[node] == 2 || (state[node] == 1 && !expanded)) continue;
      if (expanded) {
        measureExpressionCurve(m_curves[node]);
        state[node] = 2;
        continue;
      }
      state[node] = 1;
      stack.push_back({node, true});
      for (const ExpressionSegment& segment : m_curves[node].segments)
        for (std::size_t r = 0; r < segment.targets.size(); ++r)
          if (const ExpressionCurveInfo* other = referenceCurve(segment, r))
            stack.push_back({m_index.at(other->id), false});
    }
  }
}

}  // namespace GroundzeroAutomation
