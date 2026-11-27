#pragma once

// The expression curves of one sheet and their reference graph, built from
// the worker's own scan: no native parse and no evaluation happen here.

#include "automation_expression_scan.h"

#include <QString>

#include <map>
#include <string>
#include <vector>

class TDoubleParam;
class TStageObject;
class TXsheet;
namespace TSyntax {
class Grammar;
}

namespace GroundzeroAutomation {

// One stage channel curve: an object and a TStageObject::Channel.
struct ExpressionCurveId final {
  TStageObject* object = nullptr;
  int channel          = 0;
  bool operator<(const ExpressionCurveId& other) const {
    return object != other.object ? object < other.object
                                  : channel < other.channel;
  }
  bool operator==(const ExpressionCurveId& other) const {
    return object == other.object && channel == other.channel;
  }
};

// One expression, similar-shape or file segment: from its key to the next.
struct ExpressionSegment final {
  int key      = 0;
  double start = 0;
  // The next key's frame; equal to start when the segment has no end key.
  double end   = 0;
  bool similar = false;
  std::string text;
  ExpressionScan scan;
  // The stage object of each reference, parallel to scan.references; null
  // when the object does not exist.
  std::vector<TStageObject*> targets;
  // "ok", or the diagnostic status of expression.validate (parse_error,
  // unresolved_reference, unsupported_reference, unsupported_function,
  // cycle, limit, non_finite, invalid_unit, missing_end_key), or
  // unsupported_channel / unsupported_key for content the profile refuses.
  QString status = "ok";
  QString reason;
  QString message;
  int position = -1;
};

struct ExpressionCurveInfo final {
  ExpressionCurveId id;
  const TDoubleParam* curve = nullptr;
  std::vector<ExpressionSegment> segments;
  // Longest reference chain from this curve, and the tree-expanded static
  // node count of one sample.
  int depth   = 0;
  double cost = 1;
  // The curves of a reference cycle through this curve, in order, when it
  // is on one.
  std::vector<ExpressionCurveId> cyclePath;
};

class ExpressionGraph final {
public:
  // A curve `replaced` names stands for the object's own curve (a write's
  // prospective curves).
  using Replacements = std::map<ExpressionCurveId, const TDoubleParam*>;

  // Every curve of the sheet's stage objects that holds an expression,
  // similar-shape or file key.
  explicit ExpressionGraph(TXsheet& sheet, const Replacements& replaced = {});

  const std::vector<ExpressionCurveInfo>& curves() const { return m_curves; }
  const ExpressionCurveInfo* curveOf(const ExpressionCurveId& id) const;
  // Curves holding an expression or similar-shape key.
  int expressionCurveCount() const { return int(m_curves.size()); }

private:
  std::vector<ExpressionCurveInfo> m_curves;
  std::map<ExpressionCurveId, std::size_t> m_index;

  void collectCurves(TXsheet& sheet, const Replacements& replaced);
  void markReferenceCycles();
  void measureCurves();
  void measureExpressionCurve(ExpressionCurveInfo& curve) const;
  double expressionSegmentCost(ExpressionCurveInfo& curve,
                               ExpressionSegment& segment) const;
  const ExpressionCurveInfo* referenceCurve(const ExpressionSegment& segment,
                                            std::size_t reference) const;
};

// Whether the native checker of `grammar` finds `text` a complete, correct
// expression. A reference to an effect's curve resolves only then (SA-7): the
// grammar of a sheet looks the effect up by id and the parameter by name.
bool nativeSyntaxCorrect(const TSyntax::Grammar* grammar,
                         const std::string& text);

// The native token of a stage object: table, col<n>, peg<n>, cam<n>.
QString nativeObjectToken(TStageObject* object);
// The API name of a stage channel (x, rotation, shear_x, ...).
QString expressionChannelName(int channel);
// The existing stage object a reference names in the sheet, or null.
TStageObject* resolveReference(TXsheet& sheet,
                               const ExpressionReference& reference);

}  // namespace GroundzeroAutomation
