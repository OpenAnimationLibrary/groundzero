#pragma once

// Expression and similar-shape keys on stage channels (contract
// w6-structure E1, §4.1): the admission of every expression curve of a sheet
// (worker scan, references resolved before any native parse, units, segment
// rules, the reference graph's cycles, depth and static cost, the document
// count), checked evaluation of written segments, the expressions toolset,
// and the static rows read-only scenes get. Nothing here hands a text that
// failed the scan to the native parser.

#include "automation_expression_scan.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <functional>
#include <map>
#include <string>
#include <vector>

class TDoubleParam;
class TFx;
class TStageObject;
class TXsheet;
class ToonzScene;

namespace GroundzeroAutomation {

class Context;
struct Document;

// Expression curves a document may hold.
constexpr int MaxExpressionCurves = 1024;
// Reference chain depth.
constexpr int MaxExpressionDepth = 8;
// Tree-expanded static nodes per sample of one curve.
constexpr double MaxExpressionCost = 100000;
// Node evaluations a write's checked evaluation and a sample may spend.
constexpr double MaxExpressionEvaluations = 20000000;
// Node evaluations and seconds the render preflight may spend.
constexpr double MaxRenderEvaluations = 50000000;
constexpr int RenderExpressionSeconds = 10;
// Frames one expression segment may span.
constexpr int MaxExpressionSegment = 10000;
// Folds of cycle(n) inside one segment (segment length / n).
constexpr int MaxCycleDepth = 32;

// Whether a stage channel (TStageObject::Channel) may hold expression and
// similar-shape keys: x, y, rotation, scale_x, scale_y and scale.
bool expressionChannel(int channel);

// The units an expression key on the channel may name; empty when the
// channel takes no expression keys.
QStringList expressionUnits(int channel);

// Replaces every $name of the keys' expression texts by the native token of
// the object `bindings` binds to that name (table, col<n>, peg<n>, cam<n>).
//
// Throws:
//   Error: invalid_params for a repeated or unbound name, invalid_handle for
//   an unknown object.
QJsonArray bindExpressionKeys(Document& document, const QJsonObject& params);

// The admission of a write to one stage channel: `prospective` is the curve
// as the write leaves it. Checks every expression curve of the sheet with
// the prospective in place, then evaluates each expression segment of the
// prospective at every integer frame (checked evaluation, on the copy).
//
// Throws:
//   Error: parse_error, unsupported_reference, unsupported_channel,
//   invalid_unit, cycle (details.path), resource_limit, invalid_params
//   (details.reason non_finite with the frame, missing_end_key, ...).
void requireExpressionWrite(Document& document, TStageObject* object,
                            int channel, const TDoubleParam& prospective);

// One curve of a write that changes several at once: the object's channel
// and the curve as the write leaves it.
struct ExpressionWrite final {
  TStageObject* object            = nullptr;
  int channel                     = 0;
  const TDoubleParam* prospective = nullptr;
};

// requireExpressionWrite for writes that change several curves together:
// the graph is checked with every prospective curve in place.
void requireExpressionWrites(Document& document,
                             const std::vector<ExpressionWrite>& writes);

// Adds, for each expression or similar-shape key of result.keys, the
// references of its text with their handles (expression.references).
void addExpressionReferences(Document& document, TStageObject* object,
                             QJsonObject& result);

// The admission of animation.sample on one stage channel: a curve with
// expression keys must be admitted and the frames must fit the evaluation
// budget. Returns the static cost of one sample (1 without expressions).
double requireExpressionSample(Document& document, TStageObject* object,
                               int channel, int frames);

// What animation.channels reports per stage channel: expression_admitted,
// expression_units and reference_unit.
QJsonObject expressionChannelFields(int channel, bool layered);

// Reopen admission of every expression curve of the scene (static: scan,
// references, units, segments, cycles, depth, cost and count).
//
// Throws:
//   Error: invalid_package with details.cause naming the refusal.
void validateAutomationExpressions(ToonzScene& scene);

// The expression_evaluation check of the render preflight: every expression
// curve of the scene evaluated with checked evaluation at every rendered
// frame, within 50,000,000 node evaluations and 10 seconds.
//
// Throws:
//   Error: the first refusal, with the curve and frame.
void preflightAutomationExpressions(Document& document, int start, int end,
                                    int step);

// The static read-only rows (SA-10) of one sheet: expression keys outside the
// profile (expression_outside_profile), file keys (external_file_reference)
// and SeExpr keys (external_code). Never parses natively.
struct ExpressionContentRow final {
  QString reason;
  QString detail;
  TStageObject* object = nullptr;
};
std::vector<ExpressionContentRow> readOnlyExpressionRows(TXsheet& sheet);

// One expression key's text before and after a structural write.
struct ExpressionTextRewrite final {
  TStageObject* object = nullptr;
  int channel          = 0;
  int key              = 0;
  std::string before;
  std::string after;
};

// Maps a column's index before a structural write to its index after it, or
// -1 when the column goes away.
using ColumnRenumbering = std::function<int(int)>;
// Inserting a column at `index`: that column and later ones move up one.
ColumnRenumbering columnInsertRenumbering(int index);
// Removing the column at `index`: later columns move down one.
ColumnRenumbering columnRemovalRenumbering(int index);
// Reordering columns: `moved` maps each moved column's index to its new one.
ColumnRenumbering columnOrderRenumbering(const std::map<int, int>& moved);

// Plans the reference renumbering of a structural column write in `sheet`
// (scene-structure §5.5, SA-9) before the native change. Only object tokens
// change. Curves of `removed` (a removed column's object) are skipped: they
// go with it. Objects are named by `document`'s handles, or by their native
// tokens without one.
//
// Throws:
//   Error: has_dependents (reason expression_references, `dependents` rows
//   {object_id, channel, frame}) when an expression names a column that goes
//   away.
std::vector<ExpressionTextRewrite> planColumnRenumbering(
    Document* document, TXsheet& sheet, const ColumnRenumbering& renumber,
    TStageObject* removed = nullptr);

// Writes planned texts after the native structural change; returns how many
// keys changed. `copies` maps a copied object to its copy, whose curves took
// the source's texts before the plan was applied (column.duplicate).
int applyExpressionTextRewrites(
    const std::vector<ExpressionTextRewrite>& rewrites,
    const std::map<TStageObject*, TStageObject*>& copies = {});

// A key whose expression names an object.
struct ExpressionDependent final {
  TStageObject* object = nullptr;
  int channel          = 0;
  double frame         = 0;
};
// The keys of `sheet`, outside `object`'s own curves, whose expressions name
// `object`; one per curve.
std::vector<ExpressionDependent> expressionDependents(TXsheet& sheet,
                                                      TStageObject* object);

// The keys of `sheet`'s stage curves whose expressions name the effect by its
// id, one row per curve ({object_id, channel, frame}); empty when none.
QJsonArray expressionFxReferenceRows(Document& document, TXsheet& sheet,
                                     TFx* fx);

// Refuses with has_dependents (reason expression_references) when the
// expression of a stage curve of `document` names the effect by its id: the
// reference would no longer resolve.
void requireNoExpressionFxReferences(Document& document, TFx* fx);

QJsonArray expressionOperations();
// expression.bake and expression.rebind (automation_expression_edits.cpp).
void addExpressionEditOperations(QJsonArray& catalog);
QJsonValue executeExpressionEdit(Context& context, const QString& method,
                                 const QJsonObject& params);
QJsonValue executeExpression(Context& context, const QString& method,
                             const QJsonObject& params);

}  // namespace GroundzeroAutomation
