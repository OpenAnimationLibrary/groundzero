#include "automation.h"
#include "automation_dispatch.h"
#include "automation_path.h"
#include "automation_rig.h"

#include "tdoubleparam.h"
#include "tstroke.h"
#include "toonz/stageunits.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectspline.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"

#include <QJsonDocument>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace GroundzeroAutomation {
namespace {
void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}
void expectNear(double actual, double expected, double tolerance = 1e-5) {
  require(std::isfinite(actual) && std::abs(actual - expected) <= tolerance,
          "Motion path native placement differs from the expected value");
}
QJsonObject request(Dispatcher& dispatcher, const QString& method,
                    QJsonObject params) {
  static int sequence = 0;
  if (!params.contains("operation_id"))
    params.insert("operation_id", "path-test-" + QString::number(++sequence));
  if (!method.startsWith("motion_path.") && method != "object.path.attach" &&
      method != "object.path.detach")
    return dispatcher.dispatch(
        {{"id", "fixture"}, {"method", method}, {"params", params}});
  if (method == "motion_path.list" || method == "motion_path.inspect")
    params.remove("operation_id");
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
Document& createDocument(Context& context, Dispatcher& dispatcher) {
  const auto created = result(dispatcher, "scene.create",
                              {{"name", "Path tests"},
                               {"width_px", 32},
                               {"height_px", 32},
                               {"frame_rate", 24}});
  return context.document(created.value("document_id").toString());
}
QJsonArray points(double endX = 2, double endY = 0) {
  return {QJsonObject{{"x", 0}, {"y", 0}},
          QJsonObject{{"x", endX / 2}, {"y", endY / 2}},
          QJsonObject{{"x", endX}, {"y", endY}}};
}
QJsonObject geometry(const QJsonArray& controls) {
  return {{"unit", "inch"},
          {"control_points", controls},
          {"coordinate_policy", "native_roundtrip"},
          {"max_coordinate_error_inch", 1}};
}
QJsonObject createPath(Dispatcher& dispatcher, Document& document,
                       const QJsonArray& controls) {
  auto params = geometry(controls);
  params.insert("name", "Native path");
  return result(dispatcher, "motion_path.create", addressed(document, params));
}
QJsonObject updatePathParams(Document& document, const QString& path,
                             const QJsonArray& controls) {
  auto params = geometry(controls);
  params.insert("path_id", path);
  params.insert("sharing", "all_attached");
  return addressed(document, params);
}
QString peg(Dispatcher& dispatcher, Document& document) {
  return result(dispatcher, "object.create",
                addressed(document, {{"name", "Consumer"}, {"kind", "pegbar"}}))
      .value("object_id")
      .toString();
}
void attach(Dispatcher& dispatcher, Document& document, const QString& object,
            const QString& path, bool aim) {
  result(dispatcher, "object.path.attach",
         addressed(document, {{"object_id", object},
                              {"path_id", path},
                              {"aim", aim},
                              {"position_policy", "use_path_percentage"},
                              {"update_position_keys", false}}));
}
void rejected(Dispatcher& dispatcher, Document& document, const QString& method,
              const QJsonObject& params, const QString& code) {
  const auto revision = document.revision;
  const auto response = request(dispatcher, method, params);
  require(response.value("error").toObject().value("code") == code,
          "Motion path rejection has an unexpected error code");
  require(document.revision == revision,
          "Motion path rejection changed the document revision");
}

void sharedConsumersAndIndependentCopy(Context& context) {
  Dispatcher dispatcher(context);
  auto& document = createDocument(context, dispatcher);
  const QString path =
      createPath(dispatcher, document, points()).value("path_id").toString();
  const QString first  = peg(dispatcher, document),
                second = peg(dispatcher, document);
  auto* a              = document.object(first);
  auto* b              = document.object(second);
  a->getParam(TStageObject::T_Path)->setDefaultValue(25);
  b->getParam(TStageObject::T_Path)->setDefaultValue(75);
  attach(dispatcher, document, first, path, false);
  attach(dispatcher, document, second, path, false);
  expectNear(a->getPlacement(0).a13 / Stage::inch, 0.5);
  expectNear(b->getPlacement(0).a13 / Stage::inch, 1.5);
  const auto before =
      document.paths.value(path)->getStroke()->getControlPoint(2);
  b->lock(true);
  rejected(dispatcher, document, "motion_path.update",
           updatePathParams(document, path, points(0, 4)), "locked");
  require(document.paths.value(path)->getStroke()->getControlPoint(2) == before,
          "Locked shared geometry update changed the path");
  b->lock(false);
  result(dispatcher, "motion_path.update",
         updatePathParams(document, path, points(0, 4)));
  expectNear(a->getPlacement(0).a23 / Stage::inch, 1);
  expectNear(b->getPlacement(0).a23 / Stage::inch, 3);
  attach(dispatcher, document, first, path, true);
  expectNear(a->getPlacement(0).a11, 0);
  expectNear(a->getPlacement(0).a21, 1);
  const auto copied =
      result(dispatcher, "motion_path.duplicate",
             addressed(document, {{"path_id", path}, {"name", "Independent"}}));
  const QString copy = copied.value("path_id").toString();
  require(copied.value("consumers").toArray().isEmpty(),
          "Duplicate unexpectedly retained consumers");
  result(dispatcher, "motion_path.update",
         updatePathParams(document, copy, points(6, 0)));
  attach(dispatcher, document, second, copy, false);
  expectNear(b->getPlacement(0).a13 / Stage::inch, 4.5);
  expectNear(b->getPlacement(0).a23, 0);
  result(dispatcher, "motion_path.update",
         updatePathParams(document, path, points(6, 0)));
  expectNear(b->getPlacement(0).a13 / Stage::inch, 4.5);
  rejected(dispatcher, document, "motion_path.delete",
           addressed(document, {{"path_id", path}}), "invalid_params");
  result(dispatcher, "object.path.detach",
         addressed(document, {{"object_id", first},
                              {"position_policy", "restore_existing_xy"}}));
  expectNear(a->getPlacement(0).a13, 0);
  expectNear(a->getParam(TStageObject::T_Path)->getDefaultValue(), 25);
  result(dispatcher, "motion_path.delete",
         addressed(document, {{"path_id", path}}));
  rejected(dispatcher, document, "motion_path.inspect",
           addressed(document, {{"path_id", path}}), "invalid_handle");
  context.removeDocument(document.id);
}

void nestedConsumerInvalidation(Context& context) {
  Dispatcher dispatcher(context);
  auto& document = createDocument(context, dispatcher);
  const QString path =
      createPath(dispatcher, document, points()).value("path_id").toString();
  const QString parent = peg(dispatcher, document);
  const QString child  = peg(dispatcher, document);
  const QString leaf   = peg(dispatcher, document);
  result(dispatcher, "object.parent",
         addressed(document, {{"object_id", child},
                              {"parent_id", parent},
                              {"placement_policy", "preserve_local"}}));
  result(dispatcher, "object.parent",
         addressed(document, {{"object_id", leaf},
                              {"parent_id", child},
                              {"placement_policy", "preserve_local"}}));
  auto* a = document.object(parent);
  auto* b = document.object(child);
  auto* c = document.object(leaf);
  a->getParam(TStageObject::T_Path)->setDefaultValue(25);
  b->getParam(TStageObject::T_Path)->setDefaultValue(75);
  attach(dispatcher, document, parent, path, false);
  attach(dispatcher, document, child, path, false);
  const auto childLocal = [&] {
    return a->getPlacement(0).inv() * b->getPlacement(0);
  };
  expectNear(a->getPlacement(0).a13 / Stage::inch, 0.5);
  expectNear(childLocal().a13 / Stage::inch, 1.5);
  expectNear(c->getPlacement(0).a13 / Stage::inch, 2);
  b->lock(true);
  rejected(dispatcher, document, "motion_path.update",
           updatePathParams(document, path, points(0, 4)), "locked");
  b->lock(false);
  result(dispatcher, "motion_path.update",
         updatePathParams(document, path, points(0, 4)));
  expectNear(a->getPlacement(0).a23 / Stage::inch, 1);
  expectNear(childLocal().a23 / Stage::inch, 3);
  const auto after = c->getPlacement(0);
  expectNear(after.a13, 0);
  expectNear(after.a23 / Stage::inch, 4);
  context.removeDocument(document.id);
}

void canonicalGeometryAndDegeneracy(Context& context) {
  Dispatcher dispatcher(context);
  auto& document = createDocument(context, dispatcher);
  auto precise   = geometry(points(1.234567891, 0.123456789));
  precise.insert("name", "Precision");
  precise.insert("max_coordinate_error_inch", 0);
  rejected(dispatcher, document, "motion_path.create",
           addressed(document, precise), "invalid_params");
  require(document.paths.isEmpty(), "Rejected precision created a path handle");
  const QJsonArray bad[] = {
      points(0, 0),
      {QJsonObject{{"x", 0}, {"y", 0}}, QJsonObject{{"x", 0}, {"y", 0}},
       QJsonObject{{"x", 2}, {"y", 0}}},
      {QJsonObject{{"x", 0}, {"y", 0}}, QJsonObject{{"x", 2}, {"y", 0}},
       QJsonObject{{"x", 1}, {"y", 0}}},
      {QJsonObject{{"x", 999999.9}, {"y", 0}},
       QJsonObject{{"x", 999999.95}, {"y", 0}},
       QJsonObject{{"x", 1000000}, {"y", 0}}}};
  for (const auto& controls : bad) {
    auto params = geometry(controls);
    params.insert("name", "Rejected");
    rejected(dispatcher, document, "motion_path.create",
             addressed(document, params), "invalid_params");
    require(document.paths.isEmpty(), "Degenerate geometry published a path");
  }
  const auto created =
      createPath(dispatcher, document, points(1.234567891, 0.123456789));
  const auto revision = document.revision;
  const auto repeated =
      result(dispatcher, "motion_path.update",
             updatePathParams(document, created.value("path_id").toString(),
                              created.value("control_points").toArray()));
  require(document.revision == revision && repeated.value("control_points") ==
                                               created.value("control_points"),
          "Canonical inspected geometry was not a stable no-op");
  context.removeDocument(document.id);
}

void nativeLockAndPercentageBoundaries(Context& context) {
  Dispatcher dispatcher(context);
  auto& document = createDocument(context, dispatcher);
  const QString path =
      createPath(dispatcher, document, points()).value("path_id").toString();
  const auto column    = result(dispatcher, "column.create",
                                addressed(document, {{"name", "Locked"}}));
  const QString object = column.value("object_id").toString();
  attach(dispatcher, document, object, path, false);
  auto* sheet  = document.scene->getXsheet();
  auto* native = document.object(object);
  sheet->getColumn(0)->lock(true);
  rejected(dispatcher, document, "motion_path.update",
           updatePathParams(document, path, points(0, 4)), "locked");
  sheet->getColumn(0)->lock(false);
  native->getParam(TStageObject::T_Path)->setEditorLocked(true);
  rejected(dispatcher, document, "motion_path.update",
           updatePathParams(document, path, points(0, 4)), "locked");
  native->getParam(TStageObject::T_Path)->setEditorLocked(false);
  auto* camera = sheet->getStageObjectTree()->getStageObject(
      sheet->getStageObjectTree()->getCurrentCameraId());
  const QString cameraId = document.idForObject(camera);
  attach(dispatcher, document, cameraId, path, false);
  sheet->setCameraColumnLocked(true);
  rejected(dispatcher, document, "motion_path.update",
           updatePathParams(document, path, points(0, 4)), "locked");
  sheet->setCameraColumnLocked(false);
  native->getParam(TStageObject::T_Path)->setDefaultValue(101);
  rejected(dispatcher, document, "motion_path.inspect",
           addressed(document, {{"path_id", path}}), "invalid_params");
  native->getParam(TStageObject::T_Path)->setDefaultValue(0);
  native->enableUppk(true);
  rejected(dispatcher, document, "motion_path.inspect",
           addressed(document, {{"path_id", path}}), "invalid_params");
  native->enableUppk(false);
  context.removeDocument(document.id);
}

void hierarchyAndPathCapacity(Context& context) {
  Dispatcher dispatcher(context);
  auto& document = createDocument(context, dispatcher);
  auto* stage    = document.scene->getXsheet()->getStageObjectTree();
  auto parent    = TStageObjectId::TableId;
  for (int index = 0; index < 64; ++index) {
    auto* object = stage->getStageObject(TStageObjectId::PegbarId(index));
    object->setParent(parent);
    parent = object->getId();
  }
  const auto path = createPath(dispatcher, document, points());
  auto* extra     = stage->getStageObject(TStageObjectId::PegbarId(64));
  bool refused    = false;
  try {
    validateAutomationStageParent(*document.scene, *extra,
                                  *stage->getStageObject(parent));
  } catch (const Error&) {
    refused = true;
  }
  require(refused && extra->getParent() == TStageObjectId::TableId,
          "Depth65 prospective parent was accepted or mutated");
  for (int index = 1; index < 128; ++index)
    createPath(dispatcher, document, points());
  auto params = geometry(points());
  params.insert("name", "Too many");
  rejected(dispatcher, document, "motion_path.create",
           addressed(document, params), "resource_limit");
  require(document.paths.size() == 128,
          "Path capacity rejection changed owned handles");
  context.removeDocument(document.id);
}
void unattachedPercentageBeforePathAdmission(Context& context) {
  Dispatcher dispatcher(context);
  auto& document = createDocument(context, dispatcher);
  auto* stage    = document.scene->getXsheet()->getStageObjectTree();
  auto parent    = TStageObjectId::TableId;
  for (int index = 0; index < 65; ++index) {
    auto* object = stage->getStageObject(TStageObjectId::PegbarId(index));
    object->setParent(parent);
    parent = object->getId();
  }
  auto* target      = stage->getStageObject(parent);
  const auto object = document.idForObject(target);
  result(dispatcher, "animation.set_keys",
         addressed(
             document,
             {{"object_id", object},
              {"channel", "path_position"},
              {"unit", "percent"},
              {"keys", QJsonArray{QJsonObject{{"frame", 0},
                                              {"value", 50},
                                              {"interpolation", "linear"}}}}}));
  expectNear(target->getParam(TStageObject::T_Path)->getValue(0), 50);
  auto params = geometry(points());
  params.insert("name", "First path beyond hierarchy admission");
  rejected(dispatcher, document, "motion_path.create",
           addressed(document, params), "invalid_params");
  require(document.paths.isEmpty() && stage->getSplineCount() == 0,
          "Rejected first path changed the path-free scene");
  context.removeDocument(document.id);
}

QJsonArray manyPoints(int count) {
  QJsonArray result;
  for (int index = 0; index < count; ++index)
    result.append(QJsonObject{{"x", index / 120.0}, {"y", 0}});
  return result;
}

void aggregateGeometryCapacity(Context& context) {
  Dispatcher dispatcher(context);
  auto& document = createDocument(context, dispatcher);
  for (int index = 0; index < 15; ++index)
    createPath(dispatcher, document, manyPoints(4097));
  createPath(dispatcher, document, manyPoints(4081));
  require(document.paths.size() == 16,
          "Exact 65536-point aggregate was refused");
  auto params = geometry(points());
  params.insert("name", "Excess points");
  rejected(dispatcher, document, "motion_path.create",
           addressed(document, params), "resource_limit");
  require(document.paths.size() == 16,
          "Aggregate point rejection published a path handle");
  params = geometry(manyPoints(4099));
  params.insert("name", "Excess points per path");
  rejected(dispatcher, document, "motion_path.create",
           addressed(document, params), "invalid_params");
  context.removeDocument(document.id);
}

// Where a placement sits along a stroke, read from the placement itself: the
// index of the quadratic span holding its nearest point plus the fraction of
// that span's arc length before it. Continuous across span ends.
double spanPosition(const TStroke& stroke, const TPointD& point) {
  const double length = stroke.getLength(stroke.getW(point));
  const int spans     = stroke.getControlPointCount() / 2;
  int span            = 0;
  while (span + 1 < spans &&
         stroke.getLengthAtControlPoint(2 * span + 2) <= length)
    ++span;
  const double start = stroke.getLengthAtControlPoint(2 * span);
  const double end   = stroke.getLengthAtControlPoint(2 * span + 2);
  return span + (length - start) / (end - start);
}

std::vector<double> spanPositions(TStageObject& object, const TStroke& stroke,
                                  int frames) {
  std::vector<double> positions;
  for (int frame = 0; frame < frames; ++frame) {
    const TAffine placement = object.getPlacement(frame);
    positions.push_back(
        spanPosition(stroke, TPointD(placement.a13, placement.a23)));
  }
  return positions;
}

// A zig-zag of `count` control points with each off-curve point near the
// middle of its span, so small moves keep every span regular. The same seed
// gives the same shape, so scale and offset alone move it uniformly.
QJsonArray zigzag(int count, unsigned seed, double scale = 1, double dx = 0,
                  double dy = 0) {
  auto jitter = [&seed](double size) {
    seed = seed * 1103515245u + 12345u;
    return size * ((seed >> 8) % 2001 / 1000.0 - 1);
  };
  QJsonArray controls;
  for (int index = 0; index < count; ++index) {
    const double x = index * 0.5 + jitter(0.05);
    const double y = (index % 4 == 2 ? 0.6 : 0) + jitter(0.05);
    controls.append(QJsonObject{{"x", x * scale + dx}, {"y", y * scale + dy}});
  }
  return controls;
}

QJsonArray percentageKeys() {
  QJsonArray keys;
  const double values[] = {0, 13, 37.5, 50, 61, 88.25, 100};
  for (int frame = 0; frame < 7; ++frame)
    keys.append(QJsonObject{{"frame", frame},
                            {"value", values[frame]},
                            {"interpolation", "linear"}});
  return keys;
}

QJsonObject followParams(Document& document, const QString& path,
                         const QJsonArray& controls, const char* policy) {
  auto params = updatePathParams(document, path, controls);
  params.insert("percentage_keys", policy);
  return params;
}

double largestFollowDeviation = 0;

// Updates the path with follow_control_points and requires every consumer's
// placement at each key frame to keep its place relative to the control
// points.
void requireFollowed(Dispatcher& dispatcher, Document& document,
                     const QString& path, const QJsonArray& controls,
                     const std::vector<TStageObject*>& consumers) {
  auto* stroke = document.paths.value(path)->getStroke();
  std::vector<std::vector<double>> before;
  for (auto* object : consumers)
    before.push_back(spanPositions(*object, *stroke, 7));
  const auto followed =
      result(dispatcher, "motion_path.update",
             followParams(document, path, controls, "follow_control_points"));
  require(
      followed.value("percentage_keys").toString() == "follow_control_points",
      "follow_control_points was not reported");
  stroke = document.paths.value(path)->getStroke();
  for (std::size_t index = 0; index < consumers.size(); ++index) {
    const auto after = spanPositions(*consumers[index], *stroke, 7);
    for (std::size_t frame = 0; frame < after.size(); ++frame) {
      expectNear(after[frame], before[index][frame], 1e-4);
      largestFollowDeviation =
          std::max(largestFollowDeviation,
                   std::abs(after[frame] - before[index][frame]));
    }
    require(consumers[index]->getStatus() == TStageObject::PATH &&
                !consumers[index]->isUppkEnabled(),
            "follow_control_points changed the consumer's path mode");
  }
}

// P-UPPK: follow_control_points on uniform scale, translation and per-point
// moves of 3- to 65-point paths keeps the placement at each key frame at the
// same place relative to the control points (a keyed consumer and one that
// holds its default); keep leaves keys alone; a control-point count change is
// refused before any change.
void percentageKeysFollowControlPoints(Context& context) {
  Dispatcher dispatcher(context);
  for (const int count : {3, 5, 9, 17, 33, 63, 65}) {
    auto& document      = createDocument(context, dispatcher);
    const unsigned seed = 7 + count;
    const QString path  = createPath(dispatcher, document, zigzag(count, seed))
                              .value("path_id")
                              .toString();
    const QString keyed = peg(dispatcher, document);
    const QString held  = peg(dispatcher, document);
    result(dispatcher, "animation.set_keys",
           addressed(document, {{"object_id", keyed},
                                {"channel", "path_position"},
                                {"unit", "percent"},
                                {"keys", percentageKeys()}}));
    document.object(held)->getParam(TStageObject::T_Path)->setDefaultValue(42);
    attach(dispatcher, document, keyed, path, false);
    attach(dispatcher, document, held, path, false);
    auto* curve = document.object(keyed)->getParam(TStageObject::T_Path);
    TDoubleParamP original(new TDoubleParam(*curve));
    const auto kept =
        result(dispatcher, "motion_path.update",
               followParams(document, path, zigzag(count, seed + 1), "keep"));
    require(kept.value("percentage_keys_rewritten").toArray().isEmpty(),
            "keep reported rewritten percentage keys");
    for (int index = 0; index < curve->getKeyframeCount(); ++index)
      require(curve->getKeyframe(index).m_value ==
                  original->getKeyframe(index).m_value,
              "keep changed a percentage key");
    rejected(dispatcher, document, "motion_path.update",
             followParams(document, path, zigzag(count + 2, seed),
                          "follow_control_points"),
             "unsupported_target");
    const std::vector<TStageObject*> consumers{document.object(keyed),
                                               document.object(held)};
    requireFollowed(dispatcher, document, path, zigzag(count, seed + 1, 1.7),
                    consumers);
    requireFollowed(dispatcher, document, path,
                    zigzag(count, seed + 1, 1.7, 0.37, -0.21), consumers);
    requireFollowed(dispatcher, document, path, zigzag(count, seed + 2),
                    consumers);
    context.removeDocument(document.id);
  }
}

QJsonObject column(Dispatcher& dispatcher, Document& document,
                   const char* name) {
  return result(dispatcher, "column.create",
                addressed(document, {{"name", name}}));
}

// The motion-path and rig checks scene admission runs together.
bool pathProfileRefuses(ToonzScene& scene) {
  try {
    validateAutomationPaths(scene);
    validateAutomationRig(scene);
  } catch (const Error&) {
    return true;
  }
  return false;
}

// W6J-1: a pinned skeleton (its root in IK status) beside a path consumer is
// admitted by the motion-path profile, in either order; IK status that fails
// IK-COVER and any other non-XY mode stay refused.
void pinnedSkeletonBesidePath(Context& context) {
  Dispatcher dispatcher(context);
  auto& document          = createDocument(context, dispatcher);
  const QJsonObject hip   = column(dispatcher, document, "Hip"),
                    knee  = column(dispatcher, document, "Knee"),
                    ankle = column(dispatcher, document, "Ankle");
  for (const auto& [child, parent] :
       {std::pair{knee, hip}, std::pair{ankle, knee}})
    result(dispatcher, "object.parent",
           addressed(document, {{"object_id", child.value("object_id")},
                                {"parent_id", parent.value("object_id")},
                                {"placement_policy", "preserve_local"}}));
  result(dispatcher, "rig.pin.set",
         addressed(document, {{"column_id", ankle.value("column_id")},
                              {"frame", 0},
                              {"new_key_interpolation", "linear"}}));
  auto* root = document.object(hip.value("object_id").toString());
  require((root->getStatus() & TStageObject::STATUS_MASK) == TStageObject::IK,
          "rig.pin.set did not put the skeleton root in IK status");
  const QString path =
      createPath(dispatcher, document, points()).value("path_id").toString();
  attach(dispatcher, document, peg(dispatcher, document), path, false);
  require(!pathProfileRefuses(*document.scene),
          "A pinned skeleton beside a path consumer is refused");
  auto* stage = document.scene->getXsheet()->getStageObjectTree();
  auto* loose = stage->getStageObject(TStageObjectId::PegbarId(9));
  loose->setStatus(TStageObject::IK);
  require(pathProfileRefuses(*document.scene),
          "A pegbar in IK status is admitted beside a path");
  loose->setStatus(TStageObject::XY);
  root->setStatus(TStageObject::XY);
  document.object(knee.value("object_id").toString())
      ->setStatus(TStageObject::IK);
  require(pathProfileRefuses(*document.scene),
          "IK status on a bone that is not the skeleton root is admitted");
  context.removeDocument(document.id);
}

}  // namespace

void runAutomationPathTests(Context& context) {
  percentageKeysFollowControlPoints(context);
  canonicalGeometryAndDegeneracy(context);
  sharedConsumersAndIndependentCopy(context);
  nestedConsumerInvalidation(context);
  nativeLockAndPercentageBoundaries(context);
  hierarchyAndPathCapacity(context);
  aggregateGeometryCapacity(context);
  unattachedPercentageBeforePathAdmission(context);
  pinnedSkeletonBesidePath(context);
  std::cout << "automation-motion-path-test: geometry, ownership, locks and "
               "bounds PASS; P-UPPK largest span-position change "
            << largestFollowDeviation << "\n";
}
}  // namespace GroundzeroAutomation
