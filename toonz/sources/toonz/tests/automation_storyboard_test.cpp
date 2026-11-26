#include "automation.h"
#include "automation_dispatch.h"
#include "automation_storyboard.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tfx.h"
#include "tparamcontainer.h"
#include "toonz/navigationtags.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectid.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshnoteset.h"
#include "toonz/txsheet.h"

#include <QDir>
#include <QJsonDocument>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <vector>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

QJsonObject request(Dispatcher& dispatcher, const QString& method,
                    QJsonObject params) {
  static int sequence = 0;
  if (method != "storyboard.panels" && method != "storyboard.move_plan")
    params.insert("operation_id", "panel-test-" + QString::number(++sequence));
  return dispatcher.dispatch(
      {{"id", "panel"}, {"method", method}, {"params", params}});
}

QJsonObject result(Dispatcher& dispatcher, const QString& method,
                   const QJsonObject& params) {
  const auto response = request(dispatcher, method, params);
  if (!response.contains("result"))
    throw std::runtime_error(
        QJsonDocument(response).toJson(QJsonDocument::Compact).toStdString());
  return response.value("result").toObject();
}

QJsonObject addressed(Document& document, QJsonObject params = {}) {
  params.insert("document_id", document.id);
  params.insert("expected_revision", document.revisionText());
  return params;
}

QString rejected(Dispatcher& dispatcher, Document& document,
                 const QString& method, const QJsonObject& params) {
  const auto revision = document.revision;
  const auto tags = document.scene->getTopXsheet()->getNavigationTags()->m_tags;
  const auto response = request(dispatcher, method, params);
  const auto after =
      document.scene->getTopXsheet()->getNavigationTags()->m_tags;
  require(document.revision == revision && after.size() == tags.size(),
          "A panel rejection changed the document");
  return response.value("error").toObject().value("code").toString();
}

Document& createDocument(Context& context, Dispatcher& dispatcher) {
  const auto created = result(dispatcher, "scene.create",
                              {{"name", "Storyboard tests"},
                               {"width_px", 32},
                               {"height_px", 32},
                               {"frame_rate", 24}});
  return context.document(created.value("document_id").toString());
}

QJsonObject color(int r, int g, int b) {
  return {{"r", r}, {"g", g}, {"b", b}};
}

QJsonObject createParams(Document& document, int frame, const QString& caption,
                         const QString& notes = QString()) {
  return addressed(document, {{"panel_frame", frame},
                              {"caption", caption},
                              {"notes", notes},
                              {"color", color(frame % 256, 10, 200)}});
}

QString exposeDrawing(Dispatcher& dispatcher, Document& document,
                      const QString& name, int length) {
  const QString level =
      result(dispatcher, "level.create",
             addressed(document, {{"name", name}, {"format", "vector"}}))
          .value("level_id")
          .toString();
  const QJsonObject drawing{{"number", 1}, {"suffix", ""}};
  result(dispatcher, "drawing.create",
         addressed(document, {{"level_id", level},
                              {"drawing_id", drawing},
                              {"format", "vector"}}));
  const QString column =
      result(dispatcher, "column.create", addressed(document, {{"name", name}}))
          .value("column_id")
          .toString();
  result(dispatcher, "column.expose",
         addressed(document, {{"column_id", column},
                              {"level_id", level},
                              {"drawing_id", drawing},
                              {"start_frame", 0},
                              {"length", length}}));
  return level;
}

void spansAndThumbnails(Context& context) {
  Dispatcher dispatcher(context);
  auto& document      = createDocument(context, dispatcher);
  const QString shown = exposeDrawing(dispatcher, document, "Shown", 12);
  exposeDrawing(dispatcher, document, "Hidden", 12);
  const QString hidden =
      document.idForColumn(document.scene->getTopXsheet()->getColumn(1));
  result(dispatcher, "column.update",
         addressed(document, {{"column_id", hidden}, {"visible", false}}));
  for (int frame : {4, 0, 20})
    result(dispatcher, "storyboard.panel.create",
           createParams(document, frame, "Panel"));
  const auto panels =
      result(dispatcher, "storyboard.panels", addressed(document))
          .value("panels")
          .toArray();
  require(panels.size() == 3 &&
              panels.at(0).toObject().value("end_frame").toInt() == 3 &&
              panels.at(1).toObject().value("end_frame").toInt() == 19 &&
              panels.at(2).toObject().value("end_frame").toInt() == 20,
          "Panel spans differ from the native storyboard rule");
  const auto thumbnail = panels.at(0).toObject().value("thumbnail").toObject();
  require(thumbnail.value("exposed_drawing").toObject().value("level_id") ==
                  shown &&
              panels.at(2)
                  .toObject()
                  .value("thumbnail")
                  .toObject()
                  .value("exposed_drawing")
                  .isNull(),
          "Thumbnails do not name the topmost visible drawing");
  context.removeDocument(document.id);
}

void editsAndRejections(Context& context) {
  Dispatcher dispatcher(context);
  auto& document      = createDocument(context, dispatcher);
  const QColor before = NavigationTags().m_lastTagColorUsed;
  result(dispatcher, "storyboard.panel.create",
         createParams(document, 8, "Opening"));
  require(NavigationTags().m_lastTagColorUsed == before,
          "Panel creation wrote the process-global tag color");
  require(rejected(dispatcher, document, "storyboard.panel.create",
                   createParams(document, 8, "Again")) == "already_exists",
          "A second panel at one frame was admitted");
  require(rejected(dispatcher, document, "storyboard.panel.create",
                   createParams(document, 9, "Two\nlines")) == "invalid_params",
          "A caption line break was admitted");
  require(
      rejected(dispatcher, document, "storyboard.panel.create",
               createParams(document, 9, "Tab", "a\tb")) == "invalid_params",
      "A notes tab was admitted");
  require(
      rejected(dispatcher, document, "storyboard.panel.update",
               addressed(document, {{"panel_frame", 8}})) == "invalid_params",
      "An empty update was admitted");
  require(rejected(dispatcher, document, "storyboard.panel.update",
                   addressed(document, {{"panel_frame", 3},
                                        {"caption", "x"}})) == "not_found",
          "An update of a missing panel was admitted");
  result(dispatcher, "storyboard.panel.create",
         createParams(document, 12, "Later"));
  require(rejected(dispatcher, document, "storyboard.panel.update",
                   addressed(document,
                             {{"panel_frame", 8}, {"new_panel_frame", 12}})) ==
              "already_exists",
          "A panel move onto another panel was admitted");
  const auto revision = document.revision;
  const auto same =
      result(dispatcher, "storyboard.panel.update",
             addressed(document, {{"panel_frame", 8}, {"caption", "Opening"}}));
  require(!same.value("changed").toBool() && document.revision == revision,
          "An identical update changed the revision");
  const auto noted = result(dispatcher, "storyboard.panel.update",
                            addressed(document, {{"panel_frame", 8},
                                                 {"new_panel_frame", 2},
                                                 {"notes", "Line\nbreak"}}));
  require(!noted.value("older_reader_compatible").toBool() &&
              noted.value("panel").toObject().value("panel_frame") == 2,
          "Notes did not mark the scene as needing a newer reader");
  result(dispatcher, "storyboard.panel.delete",
         addressed(document, {{"panel_frame", 2}}));
  require(rejected(dispatcher, document, "storyboard.panel.delete",
                   addressed(document, {{"panel_frame", 2}})) == "not_found",
          "A deleted panel was deleted twice");
  context.removeDocument(document.id);
}

void capacityAndPackages(Context& context) {
  Dispatcher dispatcher(context);
  auto& document      = createDocument(context, dispatcher);
  const QString notes = QString::fromUtf8(
      "\"Quoted\" \\ caf\xc3\xa9 \xf0\x9f\x8e\xac\n</tag> & #x;");
  result(dispatcher, "storyboard.panel.create",
         createParams(document, 0, QString::fromUtf8("\xe6\x97\xa5 1"), notes));
  const QString directory =
      QDir(context.workspace()).filePath("panels-package");
  result(dispatcher, "scene.save_copy",
         addressed(document, {{"directory", directory}}));
  const auto opened = result(dispatcher, "scene.open", {{"path", directory}});
  auto& reopened    = context.document(opened.value("document_id").toString());
  const auto original =
      document.scene->getTopXsheet()->getNavigationTags()->m_tags;
  const auto restored =
      reopened.scene->getTopXsheet()->getNavigationTags()->m_tags;
  require(restored.size() == 1 && restored[0].m_notes == notes &&
              restored[0].m_label == original[0].m_label &&
              restored[0].m_color == original[0].m_color,
          "Panel text or color changed through a package");
  require(automationTagsDigest(*reopened.scene) ==
              automationTagsDigest(*document.scene),
          "Reopened panels have a different digest");
  auto* tags = document.scene->getTopXsheet()->getNavigationTags();
  for (int frame = 1; frame < 4096; ++frame)
    tags->m_tags.push_back(NavigationTags::Tag(frame, "", QColor(0, 0, 0)));
  require(rejected(dispatcher, document, "storyboard.panel.create",
                   createParams(document, 5000, "Over")) == "resource_limit",
          "More than 4096 panels were admitted");
  context.removeDocument(reopened.id);
  context.removeDocument(document.id);
}


// ------------------------------------------------------------ the move oracle

// One drawing per row: rows 0..rows-1 show drawings 1..rows.
void distinctColumn(Dispatcher& dispatcher, Document& document,
                    const QString& name, int rows) {
  const QString level =
      result(dispatcher, "level.create",
             addressed(document, {{"name", name}, {"format", "vector"}}))
          .value("level_id")
          .toString();
  const QString column =
      result(dispatcher, "column.create", addressed(document, {{"name", name}}))
          .value("column_id")
          .toString();
  for (int row = 0; row < rows; ++row) {
    const QJsonObject drawing{{"number", row + 1}, {"suffix", ""}};
    result(dispatcher, "drawing.create",
           addressed(document, {{"level_id", level},
                                {"drawing_id", drawing},
                                {"format", "vector"}}));
    result(dispatcher, "column.expose",
           addressed(document, {{"column_id", column},
                                {"level_id", level},
                                {"drawing_id", drawing},
                                {"start_frame", row},
                                {"length", 1}}));
  }
}

// The source row shown at each row after moving [first, last] before
// insertion: the block is cut out of the list and put back.
std::vector<int> modelOrder(int frames, int first, int last, int insertion) {
  std::vector<int> rows(frames);
  std::iota(rows.begin(), rows.end(), 0);
  const std::vector<int> block(rows.begin() + first, rows.begin() + last + 1);
  rows.erase(rows.begin() + first, rows.begin() + last + 1);
  const int at = insertion > last ? insertion - int(block.size()) : insertion;
  rows.insert(rows.begin() + at, block.begin(), block.end());
  return rows;
}

QJsonObject moveParams(int first, int last, int insertion, const QString& timing) {
  return {{"first_frame", first},
          {"last_frame", last},
          {"insertion_frame", insertion},
          {"timing_policy", timing},
          {"sound_clip_policy", "reject"}};
}

QJsonObject planOf(Dispatcher& dispatcher, Document& document,
                   const QJsonObject& move) {
  return result(dispatcher, "storyboard.move_plan", addressed(document, move));
}

QJsonObject applyPlan(Dispatcher& dispatcher, Document& document,
                      QJsonObject move, const QJsonObject& plan) {
  move.insert("plan_digest", plan.value("plan_digest"));
  return result(dispatcher, "storyboard.move_range", addressed(document, move));
}

QJsonObject inverseMove(const QJsonObject& applied, const QString& timing) {
  const QJsonObject inverse = applied.value("inverse").toObject();
  return moveParams(inverse.value("first_frame").toInt(),
                    inverse.value("last_frame").toInt(),
                    inverse.value("insertion_frame").toInt(), timing);
}

std::vector<int> drawingNumbers(TXsheet* sheet, int frames) {
  std::vector<int> numbers;
  for (int row = 0; row < frames; ++row)
    numbers.push_back(sheet->getCell(row, 0).getFrameId().getNumber());
  return numbers;
}

std::vector<double> samples(TDoubleParam* curve, int frames) {
  std::vector<double> values;
  for (int row = 0; row < frames; ++row) values.push_back(curve->getValue(row));
  return values;
}

QString tagLabelAt(TXsheet* sheet, int frame) {
  for (const auto& tag : sheet->getNavigationTags()->m_tags)
    if (tag.m_frame == frame) return tag.m_label;
  return QString();
}

void keyCurve(TDoubleParam* curve,
              const std::vector<std::pair<int, double>>& keys,
              TDoubleKeyframe::Type type) {
  for (const auto& [frame, value] : keys) {
    TDoubleKeyframe key(frame, value);
    key.m_type = type;
    key.m_speedIn  = TPointD(-3, -30);
    key.m_speedOut = TPointD(3, 30);
    curve->setKeyframe(key);
  }
}

// PRD-11 #2 and #4: the permutation, the tags and every curve value at every
// integer frame, before, after, and after the inverse move.
void exactMoveAndInverse(Context& context) {
  Dispatcher dispatcher(context);
  auto& document = createDocument(context, dispatcher);
  constexpr int frames = 12;
  distinctColumn(dispatcher, document, "Drawings", frames);
  TXsheet* sheet = document.scene->getTopXsheet();
  TDoubleParam* camera =
      sheet->getStageObject(TStageObjectId::CameraId(0))->getParam(TStageObject::T_Y);
  keyCurve(camera, {{0, 0}, {6, 60}, {11, 110}}, TDoubleKeyframe::Linear);
  result(dispatcher, "storyboard.panel.create", createParams(document, 3, "Moved"));
  result(dispatcher, "storyboard.panel.create", createParams(document, 10, "Kept"));
  const std::vector<int> drawings = drawingNumbers(sheet, frames);
  const std::vector<double> values = samples(camera, frames);

  const QJsonObject move = moveParams(2, 4, 9, "exact");
  const auto plan        = planOf(dispatcher, document, move);
  const auto runs = plan.value("permutation").toObject().value("runs").toArray();
  require(plan.value("admissible").toBool() && !plan.value("in_place").toBool() &&
              runs.size() == 2 &&
              runs.at(0).toObject().value("source_first_frame").toInt() == 5 &&
              runs.at(0).toObject().value("destination_first_frame").toInt() == 2 &&
              runs.at(1).toObject().value("source_first_frame").toInt() == 2 &&
              runs.at(1).toObject().value("destination_first_frame").toInt() == 6,
          "The plan's permutation differs from the model");
  require(plan.value("panels").toArray().size() == 1 &&
              plan.value("panels").toArray().at(0).toObject().value("to_frame").toInt() == 7,
          "The plan did not move the panel with its row");
  const auto curves = plan.value("curves").toArray();
  require(curves.size() == 1 &&
              curves.at(0).toObject().value("owner").toString() == "stage_object" &&
              curves.at(0).toObject().value("treatment").toString() == "exact",
          "The plan did not list the camera curve as exact");

  const auto applied = applyPlan(dispatcher, document, move, plan);
  const std::vector<int> order = modelOrder(frames, 2, 4, 9);
  const std::vector<int> moved = drawingNumbers(sheet, frames);
  for (int row = 0; row < frames; ++row) {
    require(moved[row] == drawings[order[row]], "A moved row shows the wrong drawing");
    require(std::abs(camera->getValue(row) - values[order[row]]) < 1e-9,
            "A moved curve differs from the model at an integer frame");
  }
  require(tagLabelAt(sheet, 7) == "Moved" && tagLabelAt(sheet, 3).isEmpty() &&
              tagLabelAt(sheet, 10) == "Kept",
          "A panel did not follow its row");
  require(applied.value("changed").toBool() &&
              applied.value("curves_baked").toInt() == 0,
          "The move reported the wrong counts");
  require(rejected(dispatcher, document, "storyboard.move_range",
                   addressed(document, [&] {
                     QJsonObject again = move;
                     again.insert("plan_digest", plan.value("plan_digest"));
                     return again;
                   }())) == "revision_conflict",
          "A plan digest of an earlier sheet was accepted");

  const QJsonObject back = inverseMove(applied, "exact");
  applyPlan(dispatcher, document, back, planOf(dispatcher, document, back));
  require(drawingNumbers(sheet, frames) == drawings,
          "The inverse move did not restore the drawings");
  for (int row = 0; row < frames; ++row)
    require(std::abs(camera->getValue(row) - values[row]) < 1e-9,
            "The inverse move did not restore a curve value");
  require(tagLabelAt(sheet, 3) == "Moved" && tagLabelAt(sheet, 10) == "Kept",
          "The inverse move did not restore the panels");
  context.removeDocument(document.id);
}

// PRD-11 #3: a curve that cannot move exactly blocks the exact plan, and the
// baked plan samples it so every integer frame matches the model.
void bakeNeedsTheSecondPolicy(Context& context) {
  Dispatcher dispatcher(context);
  auto& document = createDocument(context, dispatcher);
  constexpr int frames = 12;
  distinctColumn(dispatcher, document, "Drawings", frames);
  TXsheet* sheet = document.scene->getTopXsheet();
  TDoubleParam* camera =
      sheet->getStageObject(TStageObjectId::CameraId(0))->getParam(TStageObject::T_X);
  keyCurve(camera, {{0, 0}, {11, 110}}, TDoubleKeyframe::SpeedInOut);
  const std::vector<double> values = samples(camera, frames);

  const QJsonObject exact = moveParams(2, 4, 9, "exact");
  const auto blocked      = planOf(dispatcher, document, exact);
  const auto listed = blocked.value("curves").toArray().at(0).toObject();
  require(!blocked.value("admissible").toBool() &&
              listed.value("treatment").toString() == "blocked" &&
              listed.value("reasons").toArray().contains("unrepresentable_cut"),
          "An inexact curve did not block the exact plan");
  require(rejected(dispatcher, document, "storyboard.move_range",
                   addressed(document, [&] {
                     QJsonObject call = exact;
                     call.insert("plan_digest", blocked.value("plan_digest"));
                     return call;
                   }())) == "timing_conflict",
          "An exact move with a curve to bake was not refused");

  const QJsonObject bake = moveParams(2, 4, 9, "bake");
  const auto baked       = planOf(dispatcher, document, bake);
  require(baked.value("admissible").toBool() &&
              baked.value("plan_digest") != blocked.value("plan_digest") &&
              baked.value("curves").toArray().at(0).toObject().value("treatment").toString() == "bake",
          "The bake plan did not list the curve as baked");
  const auto applied = applyPlan(dispatcher, document, bake, baked);
  const std::vector<int> order = modelOrder(frames, 2, 4, 9);
  for (int row = 0; row < frames; ++row)
    require(std::abs(camera->getValue(row) - values[order[row]]) < 1e-9,
            "A baked curve differs from the model at an integer frame");
  require(applied.value("curves_baked").toInt() == 1, "The bake count is wrong");
  const QJsonObject back = inverseMove(applied, "bake");
  applyPlan(dispatcher, document, back, planOf(dispatcher, document, back));
  for (int row = 0; row < frames; ++row)
    require(std::abs(camera->getValue(row) - values[row]) < 1e-9,
            "The inverse of a baked move did not restore a value");
  context.removeDocument(document.id);
}

// PRD-11 F1 and F2: a range outside the sheet, a locked column and a locked
// camera refuse the call and change nothing; an in-place move changes nothing.
void refusalsChangeNothing(Context& context) {
  Dispatcher dispatcher(context);
  auto& document = createDocument(context, dispatcher);
  constexpr int frames = 12;
  distinctColumn(dispatcher, document, "Drawings", frames);
  TXsheet* sheet = document.scene->getTopXsheet();
  TStageObject* camera = sheet->getStageObject(TStageObjectId::CameraId(0));
  keyCurve(camera->getParam(TStageObject::T_Y), {{0, 0}, {11, 110}},
           TDoubleKeyframe::Linear);
  const QJsonObject move = moveParams(2, 4, 9, "exact");
  const auto plan        = planOf(dispatcher, document, move);

  for (const QJsonObject& bad :
       {moveParams(5, 2, 9, "exact"), moveParams(0, 12, 3, "exact"),
        moveParams(2, 4, 13, "exact")})
    require(rejected(dispatcher, document, "storyboard.move_plan",
                     addressed(document, bad)) == "invalid_params",
            "A range outside the sheet was planned");

  sheet->getColumn(0)->lock(true);
  const auto lockedPlan = planOf(dispatcher, document, move);
  require(!lockedPlan.value("admissible").toBool(), "A locked column did not block the plan");
  require(rejected(dispatcher, document, "storyboard.move_range",
                   addressed(document, [&] {
                     QJsonObject call = move;
                     call.insert("plan_digest", lockedPlan.value("plan_digest"));
                     return call;
                   }())) == "locked",
          "A locked column did not refuse the move");
  sheet->getColumn(0)->lock(false);

  camera->lock(true);
  const auto cameraPlan = planOf(dispatcher, document, move);
  require(rejected(dispatcher, document, "storyboard.move_range",
                   addressed(document, [&] {
                     QJsonObject call = move;
                     call.insert("plan_digest", cameraPlan.value("plan_digest"));
                     return call;
                   }())) == "locked",
          "A locked camera did not refuse the move");
  camera->lock(false);

  const QJsonObject idle = moveParams(2, 4, 3, "exact");
  const auto idlePlan    = planOf(dispatcher, document, idle);
  const auto revision    = document.revision;
  const auto idleResult  = applyPlan(dispatcher, document, idle, idlePlan);
  require(idlePlan.value("in_place").toBool() && !idleResult.value("changed").toBool() &&
              document.revision == revision,
          "An in-place move changed the document");
  require(plan.value("admissible").toBool(), "The unlocked plan is admissible again");
  context.removeDocument(document.id);
}


// The kinds of the plan's blocking items, in the order the plan lists them.
QStringList blockingKinds(const QJsonObject& plan) {
  QStringList kinds;
  for (const QJsonValue& item : plan.value("blocking").toArray())
    kinds.append(item.toObject().value("kind").toString());
  return kinds;
}

QJsonObject curveOf(const QJsonObject& plan, const QString& channel) {
  for (const QJsonValue& item : plan.value("curves").toArray())
    if (item.toObject().value("channel").toString() == channel)
      return item.toObject();
  throw std::runtime_error("The plan does not list the curve");
}

// PRD-11 F2: a locked Function Editor channel, a camera's or an effect's,
// blocks the plan as locked_channel and refuses the move as locked, and
// unlocking it admits the plan again. The lock is editor session state, so
// the test sets it on the curve itself.
void lockedChannelsRefuseTheMove(Context& context) {
  Dispatcher dispatcher(context);
  auto& document = createDocument(context, dispatcher);
  constexpr int frames = 12;
  distinctColumn(dispatcher, document, "Drawings", frames);
  TXsheet* sheet = document.scene->getTopXsheet();
  TDoubleParam* camera =
      sheet->getStageObject(TStageObjectId::CameraId(0))->getParam(TStageObject::T_Y);
  keyCurve(camera, {{0, 0}, {11, 110}}, TDoubleKeyframe::Linear);
  const QString effect =
      result(dispatcher, "fx.create",
             addressed(document, {{"type", "STD_blurFx"}, {"name", "Blur"}}))
          .value("fx_id")
          .toString();
  QJsonArray keys;
  for (const auto& [frame, value] :
       std::vector<std::pair<int, double>>{{0, 2}, {11, 13}})
    keys.append(QJsonObject{
        {"frame", frame}, {"value", value}, {"interpolation", "linear"}});
  result(dispatcher, "animation.set_keys",
         addressed(document, {{"fx_id", effect},
                              {"channel", "value"},
                              {"unit", "native_fxLength"},
                              {"keys", keys}}));
  auto* blur = dynamic_cast<TDoubleParam*>(
      document.fx(effect)->getParams()->getParam("value"));
  require(blur != nullptr, "The blur effect has no value curve");

  const QJsonObject move = moveParams(2, 4, 9, "exact");
  require(planOf(dispatcher, document, move).value("admissible").toBool(),
          "An unlocked sheet was not admissible");
  for (TDoubleParam* locked : {camera, blur}) {
    locked->setEditorLocked(true);
    const auto plan = planOf(dispatcher, document, move);
    require(!plan.value("admissible").toBool() &&
                blockingKinds(plan) == QStringList{"locked_channel"},
            "A locked channel did not block the plan");
    require(rejected(dispatcher, document, "storyboard.move_range",
                     addressed(document, [&] {
                       QJsonObject call = move;
                       call.insert("plan_digest", plan.value("plan_digest"));
                       return call;
                     }())) == "locked",
            "A locked channel did not refuse the move");
    locked->setEditorLocked(false);
  }
  require(planOf(dispatcher, document, move).value("admissible").toBool(),
          "Unlocking the channels did not admit the plan again");
  context.removeDocument(document.id);
}

// PRD-11 #3: the loss record of a baked curve names a key between two integer
// frames, and does not for a curve whose keys are on integer frames.
void subframeKeysAreNamedInTheLoss(Context& context) {
  Dispatcher dispatcher(context);
  auto& document = createDocument(context, dispatcher);
  constexpr int frames = 12;
  distinctColumn(dispatcher, document, "Drawings", frames);
  TXsheet* sheet = document.scene->getTopXsheet();
  TStageObject* camera = sheet->getStageObject(TStageObjectId::CameraId(0));
  TDoubleParam* between = camera->getParam(TStageObject::T_X);
  keyCurve(between, {{0, 0}, {11, 110}}, TDoubleKeyframe::SpeedInOut);
  TDoubleKeyframe half(5.5, 55);
  half.m_type     = TDoubleKeyframe::SpeedInOut;
  half.m_speedIn  = TPointD(-3, -30);
  half.m_speedOut = TPointD(3, 30);
  between->setKeyframe(half);
  keyCurve(camera->getParam(TStageObject::T_Y), {{0, 0}, {11, 110}},
           TDoubleKeyframe::SpeedInOut);

  const auto plan = planOf(dispatcher, document, moveParams(2, 4, 9, "bake"));
  const auto x    = curveOf(plan, "x");
  const auto y    = curveOf(plan, "y");
  require(plan.value("admissible").toBool() &&
              x.value("treatment").toString() == "bake" &&
              y.value("treatment").toString() == "bake",
          "The bake plan did not list both curves as baked");
  require(x.value("loss").toObject().value("subframe_keys").toBool() &&
              !y.value("loss").toObject().value("subframe_keys").toBool(),
          "The loss record did not name the key between two frames");
  context.removeDocument(document.id);
}

// AU-7b (SCN-17 #3): sticky notes and cell marks in the moved rows follow their
// rows or stay by policy, the policy is required when the rows hold any, and
// the plan names how many of each it moves.
void annotationsFollowOrStay(Context& context) {
  Dispatcher dispatcher(context);
  auto& document = createDocument(context, dispatcher);
  constexpr int frames = 12;
  distinctColumn(dispatcher, document, "Drawings", frames);
  TXsheet* sheet = document.scene->getTopXsheet();
  for (const int row : {3, 10})
    result(dispatcher, "note.create",
           addressed(document,
                     {{"anchor", QJsonObject{{"row", row},
                                             {"column", QJsonObject{{"kind", "position"},
                                                                    {"index", 0}}}}},
                      {"color_index", 0},
                      {"content", QJsonObject{{"kind", "plain"}, {"text", "Accent"}}}}));
  const QString column = document.idForColumn(sheet->getColumn(0));
  result(dispatcher, "cell_mark.set",
         addressed(document,
                   {{"column_id", column},
                    {"marks", QJsonArray{QJsonObject{{"row", 4}, {"mark_id", 1}},
                                         QJsonObject{{"row", 11}, {"mark_id", 2}}}}}));
  auto noteRows = [&] {
    std::vector<int> rows;
    for (int index = 0; index < sheet->getNotes()->getCount(); ++index)
      rows.push_back(sheet->getNotes()->getNoteRow(index));
    return rows;
  };
  auto marks = [&] { return sheet->getColumn(0)->getCellColumn()->getCellMarks(); };
  auto withPolicy = [](QJsonObject move, const QString& notes, const QString& cells) {
    move.insert("annotation_policy", QJsonObject{{"notes", notes}, {"cell_marks", cells}});
    return move;
  };
  const std::vector<int> order = modelOrder(frames, 2, 4, 9);
  auto landing = [&](int row) {
    return int(std::find(order.begin(), order.end(), row) - order.begin());
  };

  const QJsonObject bare = moveParams(2, 4, 9, "exact");
  require(rejected(dispatcher, document, "storyboard.move_plan",
                   addressed(document, bare)) == "invalid_params",
          "A move over notes and marks was planned without a policy");

  const QJsonObject notesMove = withPolicy(bare, "move_with_rows", "keep_rows");
  const auto plan             = planOf(dispatcher, document, notesMove);
  const auto counts           = plan.value("annotations").toObject();
  require(counts.value("notes_in_range").toInt() == 1 &&
              counts.value("cell_marks_in_range").toInt() == 1 &&
              counts.value("notes_moved").toInt() == 1 &&
              counts.value("cell_marks_moved").toInt() == 0 &&
              plan.value("annotation_policy").toObject().value("notes").toString() ==
                  "move_with_rows",
          "The plan did not count the notes and marks it moves");
  const auto applied = applyPlan(dispatcher, document, notesMove, plan);
  require(noteRows() == std::vector<int>{landing(3), 10},
          "A note did not follow its row");
  require(marks().value(4) == 1 && marks().value(11) == 2 && marks().size() == 2,
          "A mark moved under keep_rows");
  require(applied.value("counts").toObject().value("notes_moved").toInt() == 1,
          "The result did not count the moved note");

  const QJsonObject back = withPolicy(inverseMove(applied, "exact"), "move_with_rows", "keep_rows");
  applyPlan(dispatcher, document, back, planOf(dispatcher, document, back));
  require(noteRows() == std::vector<int>{3, 10}, "The inverse did not restore the note");

  const QJsonObject both = withPolicy(bare, "keep_rows", "move_with_rows");
  applyPlan(dispatcher, document, both, planOf(dispatcher, document, both));
  require(noteRows() == std::vector<int>{3, 10},
          "A note moved under keep_rows");
  require(marks().value(landing(4)) == 1 && marks().value(11) == 2 && marks().size() == 2,
          "A mark did not follow its row");
  context.removeDocument(document.id);
}

}  // namespace

void runAutomationStoryboardTests(Context& context) {
  spansAndThumbnails(context);
  editsAndRejections(context);
  capacityAndPackages(context);
  exactMoveAndInverse(context);
  bakeNeedsTheSecondPolicy(context);
  refusalsChangeNothing(context);
  annotationsFollowOrStay(context);
  lockedChannelsRefuseTheMove(context);
  subframeKeysAreNamedInTheLoss(context);
  std::cout << "automation-storyboard-test: spans, edits, limits, packages "
               "moves and annotations PASS\n";
}

}  // namespace GroundzeroAutomation
