#include "automation.h"
#include "automation_dispatch.h"
#include "automation_notes.h"
#include "automation_timeline_retime.h"
#include "automation_timing_planner.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "toonz/navigationtags.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshnoteset.h"

#include <QJsonDocument>

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

TDoubleParamP curveOf(const std::vector<std::pair<int, double>>& keys,
                      TDoubleKeyframe::Type type = TDoubleKeyframe::Linear) {
  TDoubleParamP curve(new TDoubleParam(0));
  for (const auto& [frame, value] : keys) {
    TDoubleKeyframe key(frame, value);
    key.m_type = type;
    curve->setKeyframe(key);
  }
  return curve;
}

std::vector<double> framesOf(const AnimationCurveEdit& edit) {
  std::vector<double> frames;
  for (const auto& key : edit.keys) frames.push_back(key.m_frame);
  return frames;
}

void rowMaps() {
  const auto insert = TimingRowMap::insert(5, 3);
  qint64 image      = 0;
  require(insert.image(4, image) && image == 4, "Rows before an insert moved");
  require(insert.image(5, image) && image == 8, "An insert did not move row 5");
  require(insert.preimage(6) == 5 && insert.place(9) == 12,
          "Insert preimage or placement is wrong");
  const auto remove = TimingRowMap::remove(5, 3);
  require(remove.removes(7) && !remove.removes(8), "Removed rows are wrong");
  require(!remove.image(6, image), "A removed row has an image");
  require(remove.image(8, image) && image == 5, "Rows after a removal");
  require(remove.place(6) == 5, "A removed row's annotation does not go to 5");
  const auto stretch = TimingRowMap::stretch(0, 4, 6);
  require(stretch.image(2, image) && image == 3, "Stretch 4 to 6 of row 2");
  require(!stretch.image(1, image), "Row 1 of a 4 to 6 stretch is exact");
  require(stretch.image(4, image) && image == 6, "Stretch moves later rows");
  require(stretch.inverse().image(3, image) && image == 2,
          "The stretch inverse does not return row 3 to 2");
  require(stretch.preimage(3) == 2, "The stretch preimage of row 3");
}

// Probe P-TR-3: stretch 4 to 6 and 6 to 4 of keyframe curves. Keys landing on
// integer rows move exactly (handles scaled); others are refused without
// bake_inexact and baked with it, the report's deviation equal to an
// independent measurement over every integer row.
void moveMaps() {
  qint64 image = 0;
  const auto later = TimingRowMap::move(1, 2, 5);
  require(later.start() == 1 && later.oldLength() == 4 &&
              later.newLength() == 4 && later.delta() == 0,
          "A move spans the rows between its block and its insertion");
  const qint64 destination[] = {0, 3, 4, 1, 2, 5, 6};
  for (int row = 0; row < 7; ++row) {
    require(later.image(row, image) && image == destination[row] &&
                later.place(row) == destination[row] && !later.removes(row),
            "A move sent a row to the wrong destination");
    require(later.preimage(double(destination[row])) == row,
            "A move's preimage is not the source row");
  }
  require(later.continuousImage(1.5) == 3.5 && later.preimage(3.25) == 1.25,
          "A frame lost its fraction inside a moved row");
  const auto inverse = later.inverse();
  require(inverse.first() == 3 && inverse.last() == 4 &&
              inverse.insertion() == 1,
          "The inverse of a move is not the move back");
  const TimingRowMap moves[] = {TimingRowMap::move(0, 0, 3),
                                TimingRowMap::move(4, 4, 1),
                                TimingRowMap::move(2, 5, 9),
                                TimingRowMap::move(6, 8, 2), later};
  for (const TimingRowMap& map : moves)
    for (int row = 0; row < 12; ++row) {
      qint64 there = 0, back = 0;
      require(map.image(row, there) && map.inverse().image(there, back) &&
                  back == row && map.inverse().inverse().place(row) == there,
              "A move and its inverse do not cancel");
    }
  const auto idle = TimingRowMap::move(2, 3, 2);
  require(idle.oldLength() == 0 && idle.image(2, image) && image == 2 &&
              idle.inverse().oldLength() == 0,
          "A move that leaves every row in place is not the identity");
  const TDoubleParamP curve = curveOf({{0, 0}, {4, 8}});
  const TimingCurvePlan plan =
      planTimingCurve(*curve, later, TimingCurvePolicy{true, false});
  require(!plan.unchanged && plan.treatment == TimingTreatment::Blocked &&
              plan.reasons.contains(TimingReason::UnrepresentableCut),
          "The planner did not refuse a curve under a move map by name");
  require(planTimingCurve(*curveOf({}), later, TimingCurvePolicy{}).unchanged,
          "A curve without keys changed under a move map");
}

void stretchExactnessAndBake() {
  const TimingCurvePolicy exactOnly{};
  const TimingCurvePolicy bake{true, false};
  auto even = curveOf({{0, 0}, {2, 10}, {4, 4}, {8, 8}});
  auto plan = planTimingCurve(*even, TimingRowMap::stretch(0, 4, 6), exactOnly);
  require(plan.treatment == TimingTreatment::Exact,
          "Keys at 0, 2, 4 and 8 do not stretch 4 to 6 exactly");
  require(framesOf(plan.edit) == std::vector<double>({0, 3, 6, 10}),
          "Stretched key frames are wrong");
  require(
      timingCurveRoundTrips(*even, TimingRowMap::stretch(0, 4, 6), plan.edit),
      "An exact stretch does not round trip");
  auto odd = curveOf({{0, 0}, {1, 7}, {4, 4}});
  plan     = planTimingCurve(*odd, TimingRowMap::stretch(0, 4, 6), exactOnly);
  require(plan.treatment == TimingTreatment::Blocked &&
              plan.reasons.contains(TimingReason::UnrepresentableCut),
          "A key at 1.5 was not refused");
  for (const auto& map :
       {TimingRowMap::stretch(0, 4, 6), TimingRowMap::stretch(0, 6, 4)}) {
    auto source = curveOf({{0, 0}, {1, 7}, {3, -2}, {6, 4}});
    plan        = planTimingCurve(*source, map, bake);
    require(plan.treatment == TimingTreatment::Bake && plan.baked,
            "An inexact stretch was not baked");
    TDoubleParamP baked(new TDoubleParam(*source));
    applyAnimationCurveEdit(*baked, plan.edit);
    double deviation = 0;
    for (int row = plan.report.sampledRange.startRow;
         row <= plan.report.sampledRange.endRow; ++row)
      deviation = std::max(
          deviation,
          std::abs(baked->getValue(row) - source->getValue(map.preimage(row))));
    require(deviation == plan.report.maxAbsDeviation,
            "The bake report's deviation differs from the measurement");
    require(baked->getValue(-5) == source->getValue(-5) &&
                baked->getValue(50) == source->getValue(50),
            "The bake changed values outside its range");
  }
}

void shiftsAndRefusals() {
  const TimingCurvePolicy exactOnly{};
  auto curve = curveOf({{0, 0}, {6, 6}, {10, 1}});
  auto plan  = planTimingCurve(*curve, TimingRowMap::insert(3, 2), exactOnly);
  require(plan.treatment == TimingTreatment::Exact &&
              framesOf(plan.edit) == std::vector<double>({0, 8, 12}),
          "An insert did not move the later keys");
  plan = planTimingCurve(*curve, TimingRowMap::insert(11, 2), exactOnly);
  require(plan.unchanged, "An insert after every key changed the curve");
  plan = planTimingCurve(*curve, TimingRowMap::remove(5, 2), exactOnly);
  require(plan.treatment == TimingTreatment::Blocked &&
              plan.reasons.contains(TimingReason::UnrepresentableCut),
          "A removal over a key was not refused");
  plan = planTimingCurve(*curve, TimingRowMap::remove(5, 2),
                         TimingCurvePolicy{true, true});
  require(
      plan.baked && plan.edit.keys.front().m_type == TDoubleKeyframe::Constant,
      "A removal over a key was not baked with constant keys");
  curve->enableCycle(true);
  plan = planTimingCurve(*curve, TimingRowMap::remove(5, 2),
                         TimingCurvePolicy{true, false});
  require(plan.treatment == TimingTreatment::Blocked &&
              plan.reasons.contains(TimingReason::Cycle),
          "A cyclic curve was baked");
  auto expression      = curveOf({{0, 0}, {10, 10}});
  TDoubleKeyframe key  = expression->getKeyframe(0);
  key.m_type           = TDoubleKeyframe::Expression;
  key.m_expressionText = "frame*2";
  expression->setKeyframe(0, key);
  plan = planTimingCurve(*expression, TimingRowMap::insert(20, 1), exactOnly);
  require(plan.unchanged, "A time expression ending before the edit moved");
  plan = planTimingCurve(*expression, TimingRowMap::insert(3, 1), exactOnly);
  require(plan.treatment == TimingTreatment::Blocked &&
              plan.reasons.contains(TimingReason::Expression),
          "A time-reading expression was not blocked");
}

// ------------------------------------------------------------- the tool

QJsonObject request(Dispatcher& dispatcher, const QString& method,
                    QJsonObject params, const QString& operation = {}) {
  static int sequence = 0;
  params.insert("operation_id",
                operation.isEmpty()
                    ? "timeline-test-" + QString::number(++sequence)
                    : operation);
  return dispatcher.dispatch(
      {{"id", "fixture"}, {"method", method}, {"params", params}});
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

struct Fixture final {
  Document* document = nullptr;
  QString column;
  QString peg;
  TXsheet* sheet = nullptr;
};

// One level column with drawings 1 to 8 on rows 0 to 7, a pegbar keyed at
// rows 0, 4 and 8, a note at row 5, a tag at row 6 and a cell mark at row 4.
Fixture fixture(Context& context, Dispatcher& dispatcher) {
  const auto created = result(dispatcher, "scene.create",
                              {{"name", "Timeline tests"},
                               {"width_px", 32},
                               {"height_px", 32},
                               {"frame_rate", 24}});
  Fixture f;
  f.document = &context.document(created.value("document_id").toString());
  Document& document = *f.document;
  const auto level =
      result(dispatcher, "level.create",
             addressed(document, {{"name", "Walk"}, {"format", "vector"}}));
  TXshLevel* native  = document.level(level.value("level_id").toString());
  f.column           = result(dispatcher, "column.create",
                              addressed(document, {{"name", "Walk"}}))
                           .value("column_id")
                           .toString();
  TXshColumn* column = document.column(f.column);
  for (int row = 0; row < 8; ++row)
    column->getLevelColumn()->setCell(row, TXshCell(native, TFrameId(row + 1)));
  column->getCellColumn()->setCellMark(4, 1);
  f.sheet           = document.scene->getXsheet();
  TStageObject* peg = f.sheet->getStageObjectTree()->getStageObject(
      TStageObjectId::PegbarId(0), true);
  f.peg               = document.idForObject(peg);
  TDoubleParam* angle = peg->getParam(TStageObject::T_Angle);
  for (const auto& [frame, value] :
       std::vector<std::pair<int, double>>{{0, 0}, {4, 40}, {8, 80}}) {
    TDoubleKeyframe key(frame, value);
    key.m_type = TDoubleKeyframe::Linear;
    angle->setKeyframe(key);
  }
  TXshNoteSet::Note note;
  note.m_text = noteHtmlFromPlain("Breath");
  note.m_row  = 5;
  note.m_col  = 0;
  f.sheet->getNotes()->addNote(note);
  f.sheet->getNavigationTags()->addTag(6, "Pose");
  return f;
}

QJsonObject retime(Fixture& f, const QJsonObject& operation,
                   const QJsonObject& interval, QJsonObject extra = {}) {
  QJsonObject params = addressed(*f.document, extra);
  params.insert("interval", interval);
  params.insert("operation", operation);
  if (!params.contains("tracks"))
    params.insert("tracks", QJsonObject{{"kind", "all"}});
  if (!params.contains("curve_policy"))
    params.insert("curve_policy", QJsonObject{{"kind", "exact_only"}});
  params.insert("sound_policy", "shift_only");
  params.insert("annotation_policy",
                QJsonObject{{"notes", "move_with_rows"},
                            {"cell_marks", "move_with_rows"},
                            {"tags", "move_with_rows"}});
  return params;
}

QJsonObject insertAt(Fixture& f, int row, int rows, QJsonObject extra = {}) {
  return retime(f, {{"kind", "shift"}, {"rows", rows}},
                {{"start_row", row}, {"length", 1}}, extra);
}

// What the fixture's tracks hold: cells, keys, note, tag and mark rows.
QString state(Fixture& f) {
  QStringList parts;
  TXshColumn* column = f.document->column(f.column);
  for (int row = 0; row < 16; ++row) {
    const TXshCell cell = f.sheet->getCell(row, 0);
    parts << (cell.isEmpty() ? "-"
                             : QString::number(cell.m_frameId.getNumber()));
  }
  const TDoubleParam* angle =
      f.document->object(f.peg)->getParam(TStageObject::T_Angle);
  for (int index = 0; index < angle->getKeyframeCount(); ++index)
    parts << QString("k%1").arg(angle->keyframeIndexToFrame(index));
  parts << QString("n%1").arg(f.sheet->getNotes()->getNoteRow(0));
  for (const auto& tag : f.sheet->getNavigationTags()->getTags())
    parts << QString("t%1").arg(tag.m_frame);
  for (int mark : column->getCellColumn()->getCellMarks().keys())
    parts << QString("m%1").arg(mark);
  return parts.join(" ");
}

QString errorCode(const QJsonObject& response) {
  return response.value("error").toObject().value("code").toString();
}

void dryRunThenInverse(Context& context, Dispatcher& dispatcher) {
  Fixture f            = fixture(context, dispatcher);
  const QString before = state(f);
  const auto revision  = f.document->revision;
  QJsonObject params   = insertAt(f, 3, 2, {{"dry_run", true}});
  const auto plan      = result(dispatcher, "timeline.retime", params);
  require(f.document->revision == revision && state(f) == before,
          "A dry run changed the document");
  require(plan.value("plan").toObject().value("inverse").isObject(),
          "An all-exact insert has no inverse");
  const auto applied = result(dispatcher, "timeline.retime", insertAt(f, 3, 2));
  require(applied.value("applied").toBool() &&
              applied.value("curves_moved").toBool(),
          "The insert was not applied");
  require(state(f) == "1 2 3 - - 4 5 6 7 8 - - - - - - k0 k6 k10 n7 t8 m6",
          "The insert moved the tracks wrongly");
  const QJsonObject inverse =
      applied.value("plan").toObject().value("inverse").toObject();
  result(dispatcher, "timeline.retime",
         retime(f, inverse.value("operation").toObject(),
                inverse.value("interval").toObject()));
  require(state(f) == before, "The inverse did not restore the tracks");
  context.removeDocument(f.document->id);
}

void refusalsChangeNothing(Context& context, Dispatcher& dispatcher) {
  Fixture f            = fixture(context, dispatcher);
  const QString before = state(f);
  const auto revision  = f.document->revision;
  const auto refused   = [&](const QJsonObject& params, const QString& code) {
    const auto response = request(dispatcher, "timeline.retime", params);
    require(errorCode(response) == code, "timeline.retime refused otherwise");
    require(f.document->revision == revision && state(f) == before,
            "A refused retime changed the document");
    return response.value("error").toObject().value("details").toObject();
  };
  const QJsonObject removal = retime(f, {{"kind", "shift"}, {"rows", -2}},
                                     {{"start_row", 3}, {"length", 2}});
  const auto conflict       = refused(removal, "timing_conflict");
  require(conflict.value("plan").toObject().contains("tracks"),
          "timing_conflict does not carry the plan");
  require(refused(retime(f, {{"kind", "shift"}, {"rows", -2}},
                         {{"start_row", 3}, {"length", 3}}),
                  "invalid_params")
                  .value("reason") == "interval_mismatch",
          "A removal with another length was not refused by name");
  refused(retime(f, {{"kind", "shift"}, {"rows", 0}},
                 {{"start_row", 3}, {"length", 1}}),
          "invalid_params");
  QJsonObject baking = removal;
  baking.insert("curve_policy",
                QJsonObject{{"kind", "bake_inexact"},
                            {"new_key_interpolation", "linear"}});
  const auto losses = refused(baking, "losses_not_accepted");
  baking.insert("plan_digest", QString("sha256:") + QString(64, '0'));
  baking.insert("accept_losses",
                QJsonArray{"baked_curves", "dropped_cell_marks"});
  refused(baking, "plan_changed");
  f.sheet->getNavigationTags()->addTag(9, "Second");
  const QString tagged = state(f);
  QJsonObject collide  = retime(f, {{"kind", "shift"}, {"rows", -3}},
                                {{"start_row", 6}, {"length", 3}});
  const auto response  = request(dispatcher, "timeline.retime", collide);
  require(errorCode(response) == "already_exists" && state(f) == tagged,
          "A tag collision was not refused");
  f.sheet->getNavigationTags()->removeTag(9);
  f.document->column(f.column)->lock(true);
  const auto locked = refused(insertAt(f, 3, 1), "locked");
  require(!locked.value("targets").toArray().isEmpty(),
          "locked does not list its targets");
  QJsonObject listed = insertAt(f, 3, 1);
  listed.insert("tracks", QJsonObject{{"kind", "listed"},
                                      {"column_ids", QJsonArray{f.column}},
                                      {"include_objects", QJsonArray{f.peg}}});
  refused(listed, "locked");
  f.document->column(f.column)->lock(false);
  baking.insert("plan_digest", losses.value("plan_digest"));
  const auto baked = result(dispatcher, "timeline.retime", baking);
  require(baked.value("applied").toBool() &&
              baked.value("plan").toObject().value("inverse").isNull(),
          "A baked removal was not applied or claims an inverse");
  context.removeDocument(f.document->id);
}

void exactRetryReplays(Context& context, Dispatcher& dispatcher) {
  Fixture f           = fixture(context, dispatcher);
  QJsonObject params  = insertAt(f, 3, 1);
  const auto first    = request(dispatcher, "timeline.retime", params, "once");
  const QString after = state(f);
  const auto again    = request(dispatcher, "timeline.retime", params, "once");
  require(first == again && state(f) == after,
          "An exact retry did not replay the recorded result");
  params.insert("operation", QJsonObject{{"kind", "shift"}, {"rows", 2}});
  require(errorCode(request(dispatcher, "timeline.retime", params, "once")) ==
              "operation_conflict",
          "A reused operation_id was not refused");
  context.removeDocument(f.document->id);
}

}  // namespace

void runAutomationTimingPlanTests() {
  rowMaps();
  moveMaps();
  stretchExactnessAndBake();
  shiftsAndRefusals();
  std::cout << "automation-timing-plan-test: row maps, move maps, P-TR-3 stretch "
               "and bake, shifts PASS\n";
}

void runAutomationTimelineRetimeTests(Context& context) {
  Dispatcher dispatcher(context);
  dryRunThenInverse(context, dispatcher);
  refusalsChangeNothing(context, dispatcher);
  exactRetryReplays(context, dispatcher);
  std::cout << "automation-timeline-retime-test: dry run, inverse, refusals "
               "and retry PASS\n";
}

}  // namespace GroundzeroAutomation
