#include "automation.h"
#include "automation_dispatch.h"
#include "automation_ik.h"

#include "tdoubleparam.h"
#include "toonz/ikengine.h"
#include "toonz/stageunits.h"
#include "toonz/toonzscene.h"
#include "toonz/tpinnedrangeset.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"

#include <QDir>
#include <QHash>
#include <QJsonDocument>

#include <cmath>
#include <functional>
#include <iostream>
#include <stdexcept>

// Pins and IK (contract w6-rigs R3) and its probes P6 and P6c.
namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

void expectNear(double actual, double expected, const char* message,
                double tolerance = 1e-6) {
  require(std::isfinite(actual) && std::abs(actual - expected) <= tolerance,
          message);
}

const QStringList Reads{"rig.inspect", "rig.skeleton.inspect"};

QJsonObject request(Dispatcher& dispatcher, const QString& method,
                    QJsonObject params) {
  static int sequence = 0;
  if (!Reads.contains(method) && !params.contains("operation_id"))
    params.insert("operation_id", "ik-test-" + QString::number(++sequence));
  return dispatcher.dispatch(
      {{"id", "ik"}, {"method", method}, {"params", params}});
}

QJsonObject result(Dispatcher& dispatcher, const QString& method,
                   const QJsonObject& params) {
  const auto response = request(dispatcher, method, params);
  if (!response.contains("result"))
    throw std::runtime_error(
        QJsonDocument(response).toJson(QJsonDocument::Compact).toStdString());
  return response.value("result").toObject();
}

QJsonObject errorOf(const QJsonObject& response) {
  return response.value("error").toObject();
}

QJsonObject at(Document& document, QJsonObject params = {}) {
  params.insert("document_id", document.id);
  params.insert("expected_revision", document.revisionText());
  return params;
}

// Columns need a cell: a save drops trailing empty columns.
void exposeDrawing(Dispatcher& dispatcher, Document& document,
                   const QString& column) {
  static QHash<QString, QString> levels;
  QString level = levels.value(document.id);
  if (level.isEmpty()) {
    level = result(dispatcher, "level.create",
                   at(document, {{"name", "Art"}, {"format", "vector"}}))
                .value("level_id")
                .toString();
    result(dispatcher, "drawing.create",
           at(document,
              {{"level_id", level},
               {"drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}}},
               {"format", "vector"}}));
    levels.insert(document.id, level);
  }
  result(
      dispatcher, "column.expose",
      at(document, {{"column_id", column},
                    {"level_id", level},
                    {"drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}}},
                    {"start_frame", 0},
                    {"length", 1},
                    {"overwrite", true}}));
}

// A leg of three column bones: hip (root) at the origin, knee one inch
// below, ankle one inch below the knee.
struct Leg final {
  Document* document = nullptr;
  QString columns[3];
  QString objects[3];
  TStageObject* bones[3] = {};
};

void keyChannel(Dispatcher& dispatcher, Document& document,
                const QString& object, const QString& channel, double value) {
  result(dispatcher, "animation.set_keys",
         at(document,
            {{"object_id", object},
             {"channel", channel},
             {"unit", channel == "rotation" ? "degree" : "inch"},
             {"keys", QJsonArray{QJsonObject{{"frame", 0},
                                             {"value", value},
                                             {"interpolation", "linear"}}}}}));
}

Leg createLeg(Context& context, Dispatcher& dispatcher) {
  Leg leg;
  const auto created =
      result(dispatcher, "scene.create",
             {{"name", "IK tests"}, {"width_px", 32}, {"height_px", 32}});
  leg.document = &context.document(created.value("document_id").toString());
  Document& document  = *leg.document;
  const char* names[] = {"Hip", "Knee", "Ankle"};
  for (int index = 0; index < 3; ++index) {
    const auto column  = result(dispatcher, "column.create",
                                at(document, {{"name", names[index]}}));
    leg.columns[index] = column.value("column_id").toString();
    leg.objects[index] = column.value("object_id").toString();
    leg.bones[index]   = document.object(leg.objects[index]);
    exposeDrawing(dispatcher, document, leg.columns[index]);
  }
  for (int index = 1; index < 3; ++index) {
    result(dispatcher, "object.parent",
           at(document, {{"object_id", leg.objects[index]},
                         {"parent_id", leg.objects[index - 1]},
                         {"placement_policy", "preserve_local"}}));
    keyChannel(dispatcher, document, leg.objects[index], "y", -1);
  }
  return leg;
}

QJsonObject pinParams(Document& document, const QString& column, int frame) {
  return at(document, {{"column_id", column},
                       {"frame", frame},
                       {"new_key_interpolation", "linear"}});
}

TPointD origin(TStageObject* object, int frame) {
  const TAffine placement = object->getPlacement(frame);
  return TPointD(placement.a13, placement.a23) * (1.0 / Stage::inch);
}

void samePlacement(const TAffine& left, const TAffine& right,
                   const char* message, double tolerance = 1e-9) {
  for (const double difference :
       {left.a11 - right.a11, left.a12 - right.a12, left.a21 - right.a21,
        left.a22 - right.a22, (left.a13 - right.a13) / Stage::inch,
        (left.a23 - right.a23) / Stage::inch})
    if (!(std::abs(difference) <= tolerance))
      throw std::runtime_error(std::string(message) + " (by " +
                               std::to_string(difference) + ")");
}

bool isIk(const TStageObject* object) {
  return (object->getStatus() & TStageObject::STATUS_MASK) == TStageObject::IK;
}

// Probe P6: a frame-0 pin captures the ankle's placement relative to the
// hip's own (the tool's formula) and turns IK on; under IK-COVER every
// evaluation leaves the hip in IK and the ankle where it was pinned.
void pinCoverAndCapture(Context& context) {
  Dispatcher dispatcher(context);
  Leg leg                  = createLeg(context, dispatcher);
  Document& document       = *leg.document;
  TStageObject* hip        = leg.bones[0];
  const TAffine hipBase    = hip->getPlacement(0);
  const TAffine anklePlace = leg.bones[2]->getPlacement(0);
  const auto pinned =
      result(dispatcher, "rig.pin.set", pinParams(document, leg.columns[2], 0));
  require(pinned.value("placement_captured").toBool() &&
              pinned.value("ik_enabled").toBool() &&
              pinned.value("range").toObject() ==
                  QJsonObject{{"first", 0}, {"last", 1000000}} &&
              isIk(hip),
          "A frame-0 pin did not capture the placement and turn IK on");
  // The native <pinnedStatus> writer keeps about six digits: the worker
  // stores what it reads back.
  samePlacement(leg.bones[2]->getPinnedRangeSet()->getPlacement(),
                automationCanonicalPlacement(context.scratchDirectory(),
                                             hipBase.inv() * anklePlace),
                "The captured placement is not the tool's formula", 0);
  samePlacement(leg.bones[2]->getPinnedRangeSet()->getPlacement(),
                hipBase.inv() * anklePlace,
                "The canonical placement strays from the formula", 1e-4);
  keyChannel(dispatcher, document, leg.objects[1], "rotation", 0);
  result(dispatcher, "animation.set_keys",
         at(document,
            {{"object_id", leg.objects[1]},
             {"channel", "rotation"},
             {"unit", "degree"},
             {"keys", QJsonArray{QJsonObject{{"frame", 10},
                                             {"value", 30},
                                             {"interpolation", "linear"}}}}}));
  const TPointD ankle = origin(leg.bones[2], 0);
  for (const int frame : {0, 5, 10, 100, 1000000}) {
    hip->invalidate();
    const TPointD moved = origin(leg.bones[2], frame);
    expectNear(moved.x, ankle.x, "The pinned ankle moved", 1e-6);
    expectNear(moved.y, ankle.y, "The pinned ankle moved", 1e-6);
    require(isIk(hip), "Evaluation under IK-COVER switched the hip to XY");
  }
  const auto skeleton =
      result(dispatcher, "rig.skeleton.inspect",
             at(document, {{"column_id", leg.columns[1]}, {"frame", 5}}));
  require(skeleton.value("ik_enabled").toBool() &&
              skeleton.value("ik_cover").toBool() &&
              skeleton.value("bones").toArray().size() == 3 &&
              skeleton.value("root_object_id") == leg.objects[0],
          "The skeleton does not report its IK root and cover");
  const auto page = result(dispatcher, "rig.inspect",
                           at(document, {{"root_object_id", leg.objects[0]}}));
  require(page.value("objects").toArray()[0].toObject().value("status") == "ik",
          "rig.inspect does not report the IK status");
  const QString package = result(dispatcher, "scene.save_copy",
                                 at(document, {{"directory", "ik-cover"}}))
                              .value("package_directory")
                              .toString();
  auto& reopened =
      context.document(result(dispatcher, "scene.open", {{"path", package}})
                           .value("document_id")
                           .toString());
  TStageObject* copy =
      reopened.scene->getXsheet()->getStageObject(TStageObjectId::ColumnId(2));
  require(isIk(reopened.scene->getXsheet()->getStageObject(
              TStageObjectId::ColumnId(0))),
          "The reopened hip is not in IK");
  for (const int frame : {0, 10, 100})
    samePlacement(copy->getPlacement(frame), leg.bones[2]->getPlacement(frame),
                  "The reopened pin places the ankle elsewhere");
  context.removeDocument(reopened.id);
  context.removeDocument(document.id);
}

// Probe P6, second half: a frame no bone is pinned at used to switch the root
// to XY for good when it was evaluated (computeIkRootOffset); since W6R-3 the
// root keeps its IK status there. Admission refuses such a scene by its pin
// ranges, and rig.pin.clear still clears it.
void uncoveredFrameKeepsIk(Context& context) {
  Dispatcher dispatcher(context);
  Leg leg            = createLeg(context, dispatcher);
  Document& document = *leg.document;
  result(dispatcher, "rig.pin.set", pinParams(document, leg.columns[2], 0));
  leg.bones[2]->getPinnedRangeSet()->removeRange(50, 1000000);
  leg.bones[0]->invalidate();
  leg.bones[0]->getPlacement(60);
  require(isIk(leg.bones[0]),
          "An uncovered frame switched the root to XY (P6, W6R-3)");
  const auto refused = request(dispatcher, "scene.save_copy",
                               at(document, {{"directory", "ik-gap"}}));
  require(errorOf(refused).value("details").toObject().value("reason") ==
              "ik_cover",
          "A scene without IK-COVER was admitted");
  const auto cleared = result(
      dispatcher, "rig.pin.clear",
      at(document, {{"scope", QJsonObject{{"kind", "skeleton"},
                                          {"column_id", leg.columns[1]}}}}));
  require(!isIk(leg.bones[0]) &&
              cleared.value("removed").toArray().size() == 1 &&
              leg.bones[2]->getPinnedRangeSet()->getRangeCount() == 0,
          "Clearing the skeleton did not reset its pins");
  context.removeDocument(document.id);
}

// RA-6 and RA-7: a pin cuts the pin it overlaps; removing it hands its
// frames back; the first pin is cleared only with the skeleton.
void pinCutAndClear(Context& context) {
  Dispatcher dispatcher(context);
  Leg leg            = createLeg(context, dispatcher);
  Document& document = *leg.document;
  result(dispatcher, "rig.pin.set", pinParams(document, leg.columns[2], 0));
  const auto revision = document.revision;
  const auto again =
      result(dispatcher, "rig.pin.set", pinParams(document, leg.columns[2], 5));
  require(document.revision == revision &&
              again.value("keys_created").toArray().isEmpty(),
          "Pinning a pinned bone changed the scene");
  const auto cut       = result(dispatcher, "rig.pin.set",
                                pinParams(document, leg.columns[1], 20));
  const auto shortened = cut.value("shortened").toArray();
  require(cut.value("range").toObject() ==
                  QJsonObject{{"first", 20}, {"last", 1000000}} &&
              shortened.size() == 1 &&
              shortened[0].toObject().value("range").toObject() ==
                  QJsonObject{{"first", 0}, {"last", 19}} &&
              !cut.value("placement_captured").toBool() &&
              cut.value("keys_created").toArray().size() == 21,
          "A pin did not cut the pin at its frame or key every bone");
  const auto removed =
      result(dispatcher, "rig.pin.clear",
             at(document, {{"scope", QJsonObject{{"kind", "range"},
                                                 {"column_id", leg.columns[1]},
                                                 {"frame", 25}}}}));
  require(removed.value("extended").toObject().value("range").toObject() ==
                  QJsonObject{{"first", 0}, {"last", 1000000}} &&
              leg.bones[1]->getPinnedRangeSet()->getRangeCount() == 0,
          "Removing a pin did not hand its frames back");
  const auto first =
      request(dispatcher, "rig.pin.clear",
              at(document, {{"scope", QJsonObject{{"kind", "range"},
                                                  {"column_id", leg.columns[2]},
                                                  {"frame", 0}}}}));
  require(
      errorOf(first).value("details").toObject().value("reason") == "first_pin",
      "The first pin was removed by range");
  context.removeDocument(document.id);
}

double unwrapDegrees(double radians) {
  double degrees = radians * 180 / M_PI;
  while (degrees > 180) degrees -= 360;
  while (degrees < -180) degrees += 360;
  return degrees;
}

QJsonObject ikParams(Document& document, const QString& column,
                     const QJsonObject& target, int drags) {
  return at(document, {{"effector_column_id", column},
                       {"frame", 0},
                       {"target", target},
                       {"grab_point", QJsonObject{{"kind", "handle"}}},
                       {"max_drags", drags},
                       {"max_residual_inch", 0.01},
                       {"new_key_interpolation", "linear"}});
}

// Probe P6c: with no pin the hip is the implicit pin, the knee joint turns
// and the ankle follows; k drags of the worker equal k IKEngine::drag calls
// on the same chain, and the written rotation puts the ankle where the
// engine put it.
void ikMatchesNativeDrags(Context& context) {
  Dispatcher dispatcher(context);
  Leg leg            = createLeg(context, dispatcher);
  Document& document = *leg.document;
  const QJsonObject farTarget{{"x", 3}, {"y", -1}};
  auto params = ikParams(document, leg.columns[2], farTarget, 3);
  params.insert("dry_run", true);
  const auto revision = document.revision;
  const auto plan     = result(dispatcher, "rig.ik.apply", params);
  require(document.revision == revision && !plan.value("converged").toBool() &&
              plan.value("drags_used").toInt() == 3,
          "An unreachable target did not use every drag unconverged");
  IKEngine engine;
  const TPointD knee  = TPointD(0, -1) * Stage::inch;
  const TPointD ankle = TPointD(0, -2) * Stage::inch;
  engine.setRoot(knee);
  engine.addJoint(ankle, 0);
  engine.addJoint(ankle, 1);
  const double before = engine.getJointAngle(0);
  for (int drag = 0; drag < 3; ++drag) {
    TPointD target = TPointD(3, -1) * Stage::inch;
    engine.drag(target);
  }
  const auto joints    = plan.value("joints").toArray();
  const auto kneeJoint = joints[0].toObject();
  expectNear(kneeJoint.value("rotation_after").toDouble() -
                 kneeJoint.value("rotation_before").toDouble(),
             unwrapDegrees(engine.getJointAngle(0) - before),
             "The worker's drags differ from the native engine's", 1e-9);
  const QJsonObject reach{{"x", 1}, {"y", -1}};
  const auto applied = result(dispatcher, "rig.ik.apply",
                              ikParams(document, leg.columns[2], reach, 8));
  require(applied.value("converged").toBool(), "A reachable target missed");
  leg.bones[0]->invalidate();
  const TPointD placed = origin(leg.bones[2], 0);
  expectNear(placed.x, 1, "The written rotation does not reach the target",
             1e-3);
  expectNear(placed.y, -1, "The written rotation does not reach the target",
             1e-3);
  auto stale = ikParams(document, leg.columns[2], reach, 8);
  stale.insert("plan_digest", plan.value("plan_digest"));
  require(errorOf(request(dispatcher, "rig.ik.apply", stale)).value("code") ==
              "plan_changed",
          "A stale plan digest was accepted");
  auto missed = ikParams(document, leg.columns[2], farTarget, 1);
  require(errorOf(request(dispatcher, "rig.ik.apply", missed))
                  .value("details")
                  .toObject()
                  .value("reason") == "residual",
          "A residual above the limit was written");
  context.removeDocument(document.id);
}

// Probe P6c, second half: IK at the first frame of a pin corrects the
// captured placement so the new foot stays where it was (IKTool::apply).
void footCorrection(Context& context) {
  Dispatcher dispatcher(context);
  Leg leg            = createLeg(context, dispatcher);
  Document& document = *leg.document;
  result(dispatcher, "rig.pin.set", pinParams(document, leg.columns[2], 0));
  result(dispatcher, "rig.pin.set", pinParams(document, leg.columns[1], 10));
  const TAffine knee = leg.bones[1]->getPlacement(10);
  auto params =
      at(document, {{"effector_column_id", leg.columns[2]},
                    {"frame", 10},
                    {"target", QJsonObject{{"x", 1}, {"y", -1}}},
                    {"grab_point",
                     QJsonObject{{"kind", "local"},
                                 {"point", QJsonObject{{"x", 0.5}, {"y", 0}}}}},
                    {"max_drags", 8},
                    {"max_residual_inch", 1},
                    {"new_key_interpolation", "linear"}});
  const auto applied = result(dispatcher, "rig.ik.apply", params);
  require(applied.value("foot_correction").toBool() &&
              applied.value("ik_enabled").toBool(),
          "IK at a pin's first frame did not correct the foot");
  leg.bones[0]->invalidate();
  samePlacement(leg.bones[1]->getPlacement(10), knee,
                "The new foot moved after the correction", 1e-6);
  require(isIk(leg.bones[0]), "IK at a new pin switched the root to XY");
  context.removeDocument(document.id);
}

// A write that would break IK-COVER is refused before it starts: the
// revision stays and the stage tree is unchanged (W6R-5).
void requireCoverKept(Dispatcher& dispatcher, Document& document,
                      const QString& method, const QJsonObject& params,
                      const char* message) {
  const QString revision = document.revisionText();
  const QJsonObject error =
      errorOf(request(dispatcher, method, at(document, params)));
  const QString reason =
      error.value("details").toObject().value("reason").toString();
  if (error.value("code") != "unsupported_target" ||
      (reason != "ik_cover" && reason != "ik_root") ||
      document.revisionText() != revision)
    throw std::runtime_error(
        std::string(message) + ": " +
        QJsonDocument(error).toJson(QJsonDocument::Compact).toStdString());
  validateAutomationIkCover(*document.scene);
}

QString newColumn(Dispatcher& dispatcher, Document& document,
                  const QString& name, QString* object) {
  const auto column =
      result(dispatcher, "column.create", at(document, {{"name", name}}));
  exposeDrawing(dispatcher, document, column.value("column_id").toString());
  *object = column.value("object_id").toString();
  return column.value("column_id").toString();
}

void parentTo(Dispatcher& dispatcher, Document& document, const QString& object,
              const QString& parent) {
  result(dispatcher, "object.parent",
         at(document, {{"object_id", object},
                       {"parent_id", parent},
                       {"placement_policy", "preserve_local"}}));
}

// W6R-5: column.delete, column.duplicate, object.parent and camera.remove
// refuse an edit that would break IK-COVER; column.move cannot break it
// (bones keep their parents) and a duplicate off the skeleton has inert
// pins.
void ikCoverEditsRefused(Context& context) {
  Dispatcher dispatcher(context);
  Leg leg            = createLeg(context, dispatcher);
  Document& document = *leg.document;
  result(dispatcher, "rig.pin.set", pinParams(document, leg.columns[2], 0));
  require(isIk(leg.bones[0]), "The frame-0 pin did not turn IK on");
  const QString ankle = leg.columns[2];
  requireCoverKept(dispatcher, document, "column.delete",
                   {{"column_id", ankle}}, "Deleting the pinned bone");
  const QString peg =
      result(dispatcher, "object.create",
             at(document, {{"name", "Peg"}, {"kind", "pegbar"}}))
          .value("object_id")
          .toString();
  requireCoverKept(dispatcher, document, "object.parent",
                   {{"object_id", leg.objects[2]},
                    {"parent_id", peg},
                    {"placement_policy", "preserve_local"}},
                   "Moving the pinned bone off the skeleton");
  const QJsonObject copy{{"column_id", ankle},
                         {"name", "Ankle copy"},
                         {"fx_policy", "column_only"}};
  QJsonObject joined = copy;
  joined.insert("parent_policy", "same_parent");
  requireCoverKept(dispatcher, document, "column.duplicate", joined,
                   "A copy pinned in the same skeleton");
  QJsonObject apart = copy;
  apart.insert("parent_policy", "table");
  result(dispatcher, "column.duplicate", at(document, apart));
  result(dispatcher, "column.move",
         at(document,
            {{"column_ids", QJsonArray{ankle}}, {"before_position", 0}}));
  validateAutomationIkCover(*document.scene);
  // A second IK skeleton (toe and tip) hangs below the knee through a
  // camera: removing the camera, or parenting the toe to the knee, makes its
  // root a bone of the leg.
  // (A pegbar cannot sit below a column, so object.delete cannot do it.)
  QString toe;
  newColumn(dispatcher, document, "Toe", &toe);
  const QString camera = result(dispatcher, "camera.create",
                                at(document, {{"name", "Close"},
                                              {"width_px", 32},
                                              {"height_px", 32},
                                              {"width_in", 1},
                                              {"height_in", 1}}))
                             .value("camera")
                             .toObject()
                             .value("camera_id")
                             .toString();
  parentTo(dispatcher, document, camera, leg.objects[1]);
  parentTo(dispatcher, document, toe, camera);
  QString tip;
  const QString tipColumn = newColumn(dispatcher, document, "Tip", &tip);
  parentTo(dispatcher, document, tip, toe);
  result(dispatcher, "rig.pin.set", pinParams(document, tipColumn, 0));
  require(isIk(document.object(toe)), "The toe is not an IK root");
  requireCoverKept(
      dispatcher, document, "camera.remove",
      {{"camera_id", camera}, {"children_policy", "reattach_to_parent"}},
      "Removing the camera above an IK root");
  requireCoverKept(dispatcher, document, "object.parent",
                   {{"object_id", toe},
                    {"parent_id", leg.objects[1]},
                    {"placement_policy", "preserve_local"}},
                   "Parenting an IK root to a bone");
  result(dispatcher, "object.delete",
         at(document, {{"object_id", peg},
                       {"children_policy", "reattach_to_parent"},
                       {"report_frames", QJsonArray{0}}}));
  context.removeDocument(document.id);
}

using Breaker = std::function<void(Leg&)>;

void requireRefused(Context& context, const char* name,
                    const Breaker& breaker) {
  Dispatcher dispatcher(context);
  Leg leg = createLeg(context, dispatcher);
  breaker(leg);
  const auto response = request(dispatcher, "scene.save_copy",
                                at(*leg.document, {{"directory", name}}));
  if (!response.contains("error"))
    throw std::runtime_error(std::string("IK admission accepted ") + name);
  require(!QDir(context.workspace() + "/" + name).exists(),
          "A refused package was published");
  context.removeDocument(leg.document->id);
}

// RA-8: the shapes of pins and IK status admission refuses.
void ikCoverAdmission(Context& context) {
  requireRefused(context, "ik-not-root",
                 [](Leg& leg) { leg.bones[1]->setStatus(TStageObject::IK); });
  requireRefused(context, "ik-uncovered", [](Leg& leg) {
    leg.bones[2]->getPinnedRangeSet()->setRange(5, 1000000);
    leg.bones[0]->setStatus(TStageObject::IK);
  });
  requireRefused(context, "ik-twice", [](Leg& leg) {
    leg.bones[2]->getPinnedRangeSet()->setRange(0, 1000000);
    leg.bones[1]->getPinnedRangeSet()->setRange(7, 9);
    leg.bones[0]->setStatus(TStageObject::IK);
  });
  requireRefused(context, "pin-pegbar", [](Leg& leg) {
    TStageObject* peg =
        leg.document->scene->getXsheet()->getStageObjectTree()->getStageObject(
            TStageObjectId::PegbarId(0));
    peg->getPinnedRangeSet()->setRange(0, 3);
  });
  requireRefused(context, "pin-ranges", [](Leg& leg) {
    for (int range = 0; range < 257; ++range)
      leg.bones[2]->getPinnedRangeSet()->setRange(range * 2, range * 2);
  });
}

}  // namespace

void runAutomationIkTests(Context& context) {
  pinCoverAndCapture(context);
  uncoveredFrameKeepsIk(context);
  pinCutAndClear(context);
  ikMatchesNativeDrags(context);
  footCorrection(context);
  ikCoverAdmission(context);
  ikCoverEditsRefused(context);
  std::cout << "automation-ik-test: pins, IK-COVER, skeleton, IK drags, "
               "foot correction and cover-breaking edits PASS\n";
}

}  // namespace GroundzeroAutomation
