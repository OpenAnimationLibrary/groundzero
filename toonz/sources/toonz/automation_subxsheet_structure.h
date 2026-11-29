#pragma once

// What subxsheet.collapse and subxsheet.explode share (contracts
// scene-structure X2, w6-structure SA-6): the plan record, the expression
// planning of curves that cross the write, the bake of breaking curves and
// the moves of curves, notes and cell marks between sheets.

#include "automation.h"
#include "automation_bake_report.h"
#include "automation_consequences.h"
#include "automation_expression_scan.h"

#include "tdoubleparam.h"

#include <QJsonArray>
#include <QJsonObject>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

class TStageObject;
class TXsheet;
class TXshColumn;

namespace GroundzeroAutomation {

// Rows a reported plan list keeps; the digest covers every row.
constexpr int MaxStructurePlanRows = 256;

// One reason the plan cannot be committed, with the error code a commit
// raises for it.
struct StructureBlock final {
  QString reason;
  QString code;
  QString message;
  QJsonObject where;
};

// The native token a reference becomes after the write; nullopt when the
// object it names does not exist on the curve's side afterwards (a break).
using TokenMap =
    std::function<std::optional<std::string>(const ExpressionReference&)>;

// One stage curve with expression or similar-shape keys that the write
// touches: the texts of its changed keys, or its breaks; baked when the
// policy bakes it.
struct CurvePlan final {
  TStageObject* source = nullptr;
  int channel          = 0;
  QString direction;
  std::vector<std::pair<int, std::string>> texts;
  QStringList breaks;
  double firstBreakFrame = 0;
  // A key reads the frame (frame, f, r, rframe, cycle), is a file key or is
  // a similar-shape key: moving it in time changes its values.
  bool timeSensitive = false;
  TDoubleParamP baked;
  BakeReport report;
};

// The expression side of a plan: every touched curve, how many texts change
// and the blocks a policy leaves.
struct ExpressionPlan final {
  std::vector<CurvePlan> curves;
  int rewritten = 0;
  bool baking   = false;
  BakeRange range;
};

// The curves of `objects` whose keys hold expressions, planned through
// `map`; `direction` is "outbound" for curves that move, "inbound" for
// curves that stay.
void planExpressionCurves(ExpressionPlan& plan,
                          const std::vector<TStageObject*>& objects,
                          const TokenMap& map, const QString& direction);

// Bakes every breaking curve over the plan's range (bake_breaking) or adds
// a breaking_reference block per curve (refuse_breaking).
void resolveBreaks(ExpressionPlan& plan, std::vector<StructureBlock>& blocks);

// The plan's expressions record: rewritten, breaking rows with their
// treatment.
QJsonObject expressionRecord(Document& document, const ExpressionPlan& plan,
                             int rows);

// After the structural change: writes each curve's baked keys or new texts
// onto `destination(source)`; returns the number of texts written.
int applyExpressionPlan(
    const ExpressionPlan& plan,
    const std::function<TStageObject*(TStageObject*)>& destination);

// curves_baked rows of a committed write.
QJsonArray bakedRows(Document& document, const ExpressionPlan& plan,
                     const std::function<TStageObject*(TStageObject*)>& to);

// The protocol fields and the stage-object checks both writes share.
QJsonObject blockRecord(const StructureBlock& block);
QJsonArray blockRecords(const std::vector<StructureBlock>& blocks, int rows);
// Refuses a commit whose plan has a block: the first block's code, with
// every block in details.blocking.
void requireNoBlocks(const std::vector<StructureBlock>& blocks);
// Blocks for an object the write moves: locked, motion path, pins or IK,
// offset layers, a Plastic skeleton.
void objectBlocks(Document& document, TStageObject* object,
                  std::vector<StructureBlock>& blocks);
// Every curve of the sheet's stage objects and column effects takes the
// sheet's grammar.
void rebindSheetGrammar(TXsheet* sheet);
// A copy of the column's cell marks on `to`, each `shift` rows later.
int copyCellMarks(TXshColumn* from, TXshColumn* to, int shift);
// Whether the object has no keys and places its children where its parent
// does at frame 0.
bool identityPlacement(TStageObject* object);
// The first free pegbar id of the sheet at or after `from`.
int freePegbar(TXsheet* sheet, int from);

// subxsheet.explode (automation_subxsheet_explode.cpp).
QJsonObject explodeOperation();
QJsonValue explodeInstance(Context& context, const QJsonObject& params);
// subxsheet.collapse.
QJsonObject collapseOperation();
QJsonValue collapseColumns(Context& context, const QJsonObject& params);

}  // namespace GroundzeroAutomation
