// Domain tests of the nested-sheet slice X1: the iterative bounds, the
// request scope, the instance timing formulas, receipts and no-ops, and the
// clone's grammar rebind.
#include "automation.h"
#include "automation_dispatch.h"
#include "automation_subxsheet.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "toonz/levelset.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"

#include <QJsonArray>
#include <QJsonDocument>

#include <cmath>
#include <stdexcept>
#include <string>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error("subxsheet: " + message);
}

const QStringList Reads{"subxsheet.inspect", "scene.summary", "column.cells"};

QJsonObject request(Dispatcher& dispatcher, const QString& method,
                    QJsonObject params) {
  static int sequence = 0;
  if (!Reads.contains(method) && !params.contains("operation_id"))
    params.insert("operation_id", "subxsheet-" + QString::number(++sequence));
  return dispatcher.dispatch(
      {{"id", "subxsheet"}, {"method", method}, {"params", params}});
}

QJsonObject result(Dispatcher& dispatcher, const QString& method,
                   const QJsonObject& params) {
  const QJsonObject response = request(dispatcher, method, params);
  if (!response.contains("result"))
    throw std::runtime_error(
        QJsonDocument(response).toJson(QJsonDocument::Compact).toStdString());
  return response.value("result").toObject();
}

QString code(const QJsonObject& response) {
  return response.value("error").toObject().value("code").toString();
}

QJsonObject at(Document& document, QJsonObject params = {}) {
  params.insert("document_id", document.id);
  params.insert("expected_revision", document.revisionText());
  return params;
}

QJsonObject drawing(int number) { return {{"number", number}, {"suffix", ""}}; }

struct Fixture final {
  Dispatcher dispatcher;
  Document& document;
  QString level;
  QJsonObject created;
  QJsonArray path;

  explicit Fixture(Context& context)
      : dispatcher(context)
      , document(context.document(
            result(dispatcher, "scene.create",
                   {{"name", "Nest"}, {"width_px", 32}, {"height_px", 32}})
                .value("document_id")
                .toString())) {
    level = result(dispatcher, "level.create",
                   at(document, {{"name", "Ink"}, {"format", "vector"}}))
                .value("level_id")
                .toString();
    for (int number = 1; number <= 3; ++number)
      result(dispatcher, "drawing.create",
             at(document, {{"level_id", level},
                           {"drawing_id", drawing(number)},
                           {"format", "vector"}}));
    created = result(
        dispatcher, "subxsheet.create",
        at(document, {{"name", "Walk"},
                      {"column_position", 0},
                      {"start_row", 0},
                      {"source", QJsonObject{{"kind", "empty"},
                                             {"camera", "match_parent"}}}}));
    path = {QJsonObject{
        {"column_id", created.value("instance_column_id")},
        {"level_id",
         created.value("definition").toObject().value("level_id")}}};
    const QString inner =
        result(dispatcher, "column.create",
               at(document, {{"name", "Inner"}, {"sheet_path", path}}))
            .value("column_id")
            .toString();
    QJsonArray runs;
    for (int number = 1; number <= 3; ++number)
      runs.append(QJsonObject{
          {"level_id", level}, {"drawing_id", drawing(number)}, {"length", 1}});
    result(
        dispatcher, "cells.set",
        at(document, {{"sheet_path", path},
                      {"overwrite", false},
                      {"columns", QJsonArray{QJsonObject{{"column_id", inner},
                                                         {"start_frame", 0},
                                                         {"runs", runs}}}}}));
  }
  QString definition() const {
    return created.value("definition").toObject().value("level_id").toString();
  }
  TXsheet* child() {
    return document.level(definition())->getChildLevel()->getXsheet();
  }
};

// Each formula of SA-3 against the native rule, in zero-based child frames.
void timingFollowsTheNativeFormulas(Context& context) {
  Fixture fixture(context);
  const auto frames = [&](const QJsonObject& timing, int length) {
    const QJsonObject written = result(
        fixture.dispatcher, "subxsheet.instance.set",
        at(fixture.document,
           {{"level_id", fixture.definition()},
            {"target", QJsonObject{{"kind", "existing_column"},
                                   {"column_id", fixture.created.value(
                                                     "instance_column_id")}}},
            {"start_row", 0},
            {"length", length},
            {"timing", timing},
            {"overwrite", true}}));
    std::vector<int> shown;
    TXsheet* top = fixture.document.scene->getTopXsheet();
    for (int row = 0; row < length; ++row) {
      const TXshCell cell = top->getCell(row, 0);
      shown.push_back(cell.isEmpty() ? -1 : cell.m_frameId.getNumber() - 1);
    }
    require(
        written.value("rows").toObject().value("end_row").toInt() == length - 1,
        "the written interval is misreported");
    return shown;
  };
  require(frames({{"mode", "play_once"}, {"start_frame", 1}}, 4) ==
              std::vector<int>({1, 2, 2, 2}),
          "play_once does not hold the last frame");
  require(frames({{"mode", "loop"}, {"start_frame", 1}}, 5) ==
              std::vector<int>({1, 2, 1, 2, 1}),
          "loop does not repeat start..last");
  require(frames({{"mode", "loop"}, {"start_frame", 0}, {"end_frame", 1}}, 5) ==
              std::vector<int>({0, 1, 0, 1, 0}),
          "loop ignores end_frame");
  require(
      frames({{"mode", "explicit"}, {"frames", QJsonArray{2, QJsonValue(), 0}}},
             3) == std::vector<int>({2, -1, 0}),
      "explicit frames are not written as given");
  const QJsonObject past =
      request(fixture.dispatcher, "subxsheet.instance.set",
              at(fixture.document,
                 {{"level_id", fixture.definition()},
                  {"target", QJsonObject{{"kind", "new_column"},
                                         {"column_position", 1},
                                         {"name", "Past"}}},
                  {"start_row", 0},
                  {"length", 1},
                  {"timing", QJsonObject{{"mode", "hold"}, {"frame", 3}}}}));
  require(code(past) == "invalid_params",
          "a child frame past the definition was admitted");
  context.removeDocument(fixture.document.id);
}

// Receipts: an exact retry replays; an identical timing keeps the revision.
void retriesReplayAndNoOpsKeepTheRevision(Context& context) {
  Fixture fixture(context);
  QJsonObject params = at(
      fixture.document,
      {{"operation_id", "hold-once"},
       {"level_id", fixture.definition()},
       {"target", QJsonObject{{"kind", "existing_column"},
                              {"column_id",
                               fixture.created.value("instance_column_id")}}},
       {"start_row", 0},
       {"length", 2},
       {"timing", QJsonObject{{"mode", "hold"}, {"frame", 0}}}});
  const QJsonObject first =
      result(fixture.dispatcher, "subxsheet.instance.set", params);
  const QJsonObject replay =
      result(fixture.dispatcher, "subxsheet.instance.set", params);
  require(first == replay, "an exact retry did not replay its receipt");
  params = at(fixture.document, params);
  params.insert("operation_id", "hold-again");
  const quint64 revision = fixture.document.revision;
  const QJsonObject again =
      result(fixture.dispatcher, "subxsheet.instance.set", params);
  require(again.value("cells_changed").toInt() == 0 &&
              fixture.document.revision == revision,
          "an identical timing advanced the revision");
  params.insert("operation_id", "hold-once");
  require(code(request(fixture.dispatcher, "subxsheet.instance.set", params)) ==
              "operation_conflict",
          "a reused operation_id with other arguments was accepted");
  context.removeDocument(fixture.document.id);
}

// D-SS-1: the scope closes on every exit, including a refusal inside it.
void scopeClosesOnEveryExit(Context& context) {
  Fixture fixture(context);
  ToonzScene& scene = *fixture.document.scene;
  const QJsonObject refused =
      request(fixture.dispatcher, "column.update",
              at(fixture.document, {{"column_id", "column_missing"},
                                    {"name", "X"},
                                    {"sheet_path", fixture.path}}));
  require(code(refused) == "invalid_handle", "a missing column was admitted");
  require(scene.getXsheet() == scene.getTopXsheet(),
          "a refused scoped call left the sheet open");
  const QJsonObject written = result(
      fixture.dispatcher, "column.create",
      at(fixture.document, {{"name", "Second"}, {"sheet_path", fixture.path}}));
  require(scene.getXsheet() == scene.getTopXsheet() &&
              fixture.child()->getColumnCount() == 2,
          "a scoped write did not land in the child or left it open");
  require(written.value("scope").toObject().value("definition_level_id") ==
              fixture.definition(),
          "a scoped write does not name its definition");
  context.removeDocument(fixture.document.id);
}

// Section 4.4: iterative measures, the cycle refusal, and the bounds.
void boundsAreMeasuredIteratively(Context& context) {
  auto scene     = std::make_unique<ToonzScene>();
  TXsheet* sheet = scene->getTopXsheet();
  std::vector<TXshChildLevel*> levels;
  for (int depth = 1; depth <= 11; ++depth) {
    TXshChildLevel* child =
        scene->createNewLevel(CHILD_XSHLEVEL)->getChildLevel();
    for (int column = 0; column < 2; ++column)
      sheet->setCell(0, column, TXshCell(child, TFrameId(1)));
    levels.push_back(child);
    sheet = child->getXsheet();
  }
  NestGraph graph = nestGraph(*scene);
  NestStats stats = nestStats(graph);
  require(stats.totalExpanded == 4094 && stats.depth == 11,
          "a binary nest of depth 11 is not 4094 instances 11 deep");
  require(stats.occurrences.value(levels.back()->getXsheet()) == 2048,
          "the deepest sheet does not occur 2048 times");
  requireNestBounds(graph, stats, "scene_limit");
  TXshChildLevel* extra =
      scene->createNewLevel(CHILD_XSHLEVEL)->getChildLevel();
  sheet->setCell(0, 0, TXshCell(extra, TFrameId(1)));
  sheet->setCell(0, 1, TXshCell(extra, TFrameId(1)));
  graph        = nestGraph(*scene);
  stats        = nestStats(graph);
  bool refused = false;
  try {
    requireNestBounds(graph, stats, "scene_limit");
  } catch (const Error& error) {
    refused = error.code == "scene_limit";
  }
  require(refused, "8190 expanded instances were admitted");
  levels.back()->getXsheet()->setCell(0, 0,
                                      TXshCell(levels.front(), TFrameId(1)));
  refused = false;
  try {
    nestStats(nestGraph(*scene));
  } catch (const Error& error) {
    refused = error.code == "cycle";
  }
  require(refused, "a containment cycle was not found");
  Q_UNUSED(context);
}

// SA-5 / P-4 through the tool: the clone's curves evaluate in the clone, also
// after the source definition is deleted.
void cloneRebindsEveryCurve(Context& context) {
  Fixture fixture(context);
  TXsheet* source = fixture.child();
  source->setCell(0, 1, source->getCell(0, 0));
  source->getStageObject(TStageObjectId::ColumnId(1))
      ->getParam(TStageObject::T_Angle)
      ->setDefaultValue(30);
  TDoubleParam* follower = source->getStageObject(TStageObjectId::ColumnId(0))
                               ->getParam(TStageObject::T_Angle);
  TDoubleKeyframe first(0, 0), last(10, 0);
  first.m_type = last.m_type = TDoubleKeyframe::Expression;
  first.m_expressionText = last.m_expressionText = "col2.rot*2";
  follower->setKeyframe(first);
  follower->setKeyframe(last);
  const QJsonObject clone = result(
      fixture.dispatcher, "subxsheet.clone",
      at(fixture.document,
         {{"level_id", fixture.definition()},
          {"name", "Copy"},
          {"nested_policy", "share"},
          {"retarget",
           QJsonObject{
               {"column_id", fixture.created.value("instance_column_id")}}}}));
  require(clone.value("grammar_rebound_curves").toInt() > 0,
          "the clone reports no rebound curves");
  TXsheet* copy =
      fixture.document
          .level(
              clone.value("definition").toObject().value("level_id").toString())
          ->getChildLevel()
          ->getXsheet();
  TDoubleParam* copied = copy->getStageObject(TStageObjectId::ColumnId(0))
                             ->getParam(TStageObject::T_Angle);
  require(copied->getGrammar() == copy->getStageObjectTree()->getGrammar(),
          "a cloned curve keeps the source sheet's grammar");
  copy->getStageObject(TStageObjectId::ColumnId(1))
      ->getParam(TStageObject::T_Angle)
      ->setDefaultValue(10);
  result(fixture.dispatcher, "subxsheet.delete",
         at(fixture.document, {{"level_id", fixture.definition()}}));
  require(std::abs(copied->getValue(5) - 20) < 1e-9,
          "the clone does not evaluate its own sheet");
  context.removeDocument(fixture.document.id);
}

}  // namespace

void runAutomationSubxsheetTests(Context& context) {
  timingFollowsTheNativeFormulas(context);
  retriesReplayAndNoOpsKeepTheRevision(context);
  scopeClosesOnEveryExit(context);
  boundsAreMeasuredIteratively(context);
  cloneRebindsEveryCurve(context);
}

}  // namespace GroundzeroAutomation
