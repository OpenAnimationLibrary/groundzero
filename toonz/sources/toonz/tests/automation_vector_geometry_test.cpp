// Domain tests of w5-vector slice VG: vector.shape.add, vector.stroke.edit,
// set_width and outline in vector.edit, and the width samples of
// vector.inspect. They also run probes P-VW-8 (split, join, close, reverse)
// and P-VW-9 (shapes, winding and auto fill).

// drawutil.h includes tgl.h, whose inline helpers call the OpenGL API that
// macOS marks deprecated; nothing here draws.
#define GL_SILENCE_DEPRECATION

#include "automation_drawing.h"
#include "automation_drawing_digest.h"
#include "automation_vector_geometry.h"
#include "automation_vector_regions.h"

#include "drawutil.h"
#include "tpalette.h"
#include "tregion.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"

#include <QJsonArray>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

struct Fixture final {
  Document* document     = nullptr;
  TXshSimpleLevel* level = nullptr;
  QJsonObject target;
  int paint = 0;
};

Fixture vectorLevel(Context& context, const QString& name) {
  Fixture fixture;
  fixture.document   = &context.addDocument(std::make_unique<ToonzScene>());
  const auto created = executeScene(context, "level.create",
                                    {{"document_id", fixture.document->id},
                                     {"name", name},
                                     {"format", "vector"}})
                           .toObject();
  fixture.level  = fixture.document->level(created.value("level_id").toString())
                       ->getSimpleLevel();
  fixture.target = {{"document_id", fixture.document->id},
                    {"level_id", created.value("level_id")},
                    {"drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}}},
                    {"sharing", "all_exposures"}};
  executeDrawing(context, "drawing.create",
                 {{"document_id", fixture.document->id},
                  {"level_id", created.value("level_id")},
                  {"drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}}},
                  {"format", "vector"}});
  TPalette::Page* page = fixture.level->getPalette()->getPage(0);
  fixture.paint = page->getStyleId(page->addStyle(TPixel32(200, 40, 30)));
  return fixture;
}

TVectorImageP drawing(const Fixture& fixture) {
  return fixture.level->getFrame(TFrameId(1), false);
}

QString digest(const Fixture& fixture) {
  return drawingContentDigest(TImageP(drawing(fixture).getPointer()));
}

QJsonObject call(Context& context, const Fixture& fixture,
                 const QString& method, const QJsonObject& extra) {
  auto params = fixture.target;
  for (auto it = extra.begin(); it != extra.end(); ++it)
    params.insert(it.key(), it.value());
  context.resetMutationStarted();
  return executeDrawing(context, method, params).toObject();
}

// The call is refused with `code` (and `reason` when given) and the drawing
// stays as it was.
void refused(Context& context, const Fixture& fixture, const QString& method,
             const QJsonObject& extra, const QString& code,
             const QString& reason, const char* message) {
  const QString before = digest(fixture);
  try {
    call(context, fixture, method, extra);
  } catch (const Error& error) {
    require(error.code == code, message);
    require(
        reason.isEmpty() || error.details.value("reason").toString() == reason,
        message);
    require(!context.mutationStarted() && digest(fixture) == before,
            "A refused geometry write changed the drawing");
    return;
  }
  throw std::runtime_error(message);
}

QJsonObject outline(const QString& cap  = "round",
                    const QString& join = "round") {
  return {{"cap", cap}, {"join", join}, {"miter_lower", 0}, {"miter_upper", 4}};
}

QJsonObject shape(const QJsonObject& size, double degrees = 0, double x = 0,
                  double y = 0) {
  QJsonObject result = size;
  result.insert("center", QJsonObject{{"x", x}, {"y", y}});
  result.insert("rotation_degrees", degrees);
  return result;
}

QJsonObject shapeParams(const QJsonObject& form, int fill = -1,
                        const QString& winding = "counterclockwise",
                        double radius          = 1) {
  return {{"shape", form},
          {"role", radius == 0 ? "colour_art" : "line_art"},
          {"radius", radius},
          {"style_id", 1},
          {"outline", outline("butt", "miter")},
          {"winding", winding},
          {"auto_group", fill >= 0},
          {"fill_style_id", fill >= 0 ? QJsonValue(fill) : QJsonValue()}};
}

QJsonObject rectangle(double width, double height) {
  return {{"kind", "rectangle"}, {"width", width}, {"height", height}};
}

// The style of the innermost region at `point`, -1 outside every region.
int regionStyleAt(const TVectorImageP& image, const TPointD& point) {
  TVectorImageP clone(image->cloneImage());
  clone->findRegions();
  TRegion* region = clone->getRegion(point);
  return region ? region->getStyle() : -1;
}

// PLI keeps coordinates in steps of 1/128 unit; the canonical drawing is
// within one step of the native builder's stroke.
void samePoints(const TStroke& a, const TStroke& b, const char* message) {
  constexpr double kStep = 1.0 / 128;
  require(a.getControlPointCount() == b.getControlPointCount(), message);
  for (int i = 0; i < a.getControlPointCount(); ++i) {
    const TThickPoint p = a.getControlPoint(i), q = b.getControlPoint(i);
    require(std::abs(p.x - q.x) <= kStep && std::abs(p.y - q.y) <= kStep &&
                std::abs(p.thick - q.thick) <= kStep,
            message);
  }
}

// P-VW-9: the worker's shapes are the native builders' strokes, rotated
// about the center and made canonical, with the declared outline.
void shapesAreNativeStrokes(Context& context) {
  auto fixture = vectorLevel(context, "Shapes");
  const auto added =
      call(context, fixture, "vector.shape.add",
           shapeParams(shape(rectangle(20, 10), 30, 5, -3), fixture.paint));
  require(added.value("changed").toBool() &&
              added.value("control_point_count").toInt() == 17 &&
              added.value("closed").toBool(),
          "A rectangle was not added as one closed native stroke");
  require(
      added.value("plan").toObject().value("unrequested").toArray().isEmpty(),
      "Adding a filled rectangle reported an unrequested consequence");
  require(!added.value("filled_region_id").isNull(),
          "Auto fill reported no filled region");
  std::unique_ptr<TStroke> expected(
      makeRectangularStroke(1, TRectD(-10, -5, 10, 5)));
  expected->transform(TTranslation(5, -3) * TRotation(30), false);
  const TStroke& stroke = *drawing(fixture)->getStroke(0);
  samePoints(stroke, *expected,
             "The rectangle differs from the native builder's");
  require(
      stroke.outlineOptions().m_capStyle == TStroke::OutlineOptions::BUTT_CAP &&
          stroke.outlineOptions().m_joinStyle ==
              TStroke::OutlineOptions::MITER_JOIN,
      "The declared outline was not kept");
  require(drawing(fixture)->getGroupDepth(0) == 1,
          "Auto group did not make the shape its own group");
  require(regionStyleAt(drawing(fixture), TPointD(5, -3)) == fixture.paint,
          "Auto fill did not paint the shape's region");
  // Clockwise winding: native keeps the region and the auto fill (P-VW-9).
  const auto clockwise = call(
      context, fixture, "vector.shape.add",
      shapeParams(
          shape({{"kind", "polygon"}, {"radius", 6}, {"sides", 5}}, 0, 40, 40),
          fixture.paint, "clockwise"));
  require(!clockwise.value("filled_region_id").isNull() &&
              regionStyleAt(drawing(fixture), TPointD(40, 40)) == fixture.paint,
          "A clockwise filled polygon lost its region or its fill");
  require(clockwise.value("control_point_count").toInt() == 21,
          "A pentagon has 4 * 5 + 1 control points");
  const auto ellipse = call(
      context, fixture, "vector.shape.add",
      shapeParams(shape({{"kind", "ellipse"}, {"radius_x", 8}, {"radius_y", 3}},
                        0, -40, 0),
                  -1, "counterclockwise", 0));
  require(ellipse.value("group_first_index").isNull() &&
              ellipse.value("filled_region_id").isNull(),
          "An ungrouped Colour Art ellipse reported a group or a fill");
  context.removeDocument(fixture.document->id);
}

void shapeRefusals(Context& context) {
  auto fixture = vectorLevel(context, "ShapeRefusals");
  auto polygonWithWidth =
      shapeParams(shape({{"kind", "polygon"}, {"radius", 4}, {"width", 3}}));
  refused(context, fixture, "vector.shape.add", polygonWithWidth,
          "invalid_params", "shape_fields", "A polygon took a width");
  auto colour = shapeParams(shape(rectangle(4, 4)));
  colour.insert("role", "colour_art");
  refused(context, fixture, "vector.shape.add", colour, "invalid_params",
          "role_radius", "Colour Art took a radius");
  auto thin = shapeParams(shape(rectangle(4, 4)));
  thin.insert("radius", 0.01);
  refused(context, fixture, "vector.shape.add", thin, "invalid_params",
          "role_radius", "Line Art took a radius below 0.05");
  auto ungrouped = shapeParams(shape(rectangle(4, 4)), fixture.paint);
  ungrouped.insert("auto_group", false);
  refused(context, fixture, "vector.shape.add", ungrouped, "invalid_params",
          "fill_needs_group", "A fill without auto group was accepted");
  refused(context, fixture, "vector.shape.add",
          shapeParams(shape(rectangle(4, 4), 0, 32767, 0)), "resource_limit",
          "", "A shape past the coordinate range was accepted");
  auto preview = shapeParams(shape(rectangle(4, 4)));
  preview.insert("dry_run", true);
  const QString before = digest(fixture);
  const auto dry       = call(context, fixture, "vector.shape.add", preview);
  require(!dry.value("changed").toBool() && digest(fixture) == before &&
              !context.mutationStarted(),
          "A dry run of vector.shape.add changed the drawing");
  context.removeDocument(fixture.document->id);
}

// A closed square of half side 10 at the origin, filled with the paint.
void filledSquare(Context& context, const Fixture& fixture) {
  QJsonObject square = shapeParams(shape(rectangle(20, 20)), fixture.paint);
  square.insert("auto_group", false);
  square.insert("fill_style_id", QJsonValue());
  call(context, fixture, "vector.shape.add", square);
  TVectorImageP image(drawing(fixture)->cloneImage());
  image->findRegions();
  require(image->fill(TPointD(0, 0), fixture.paint) >= 0,
          "The square has no region");
  fixture.level->setFrame(
      TFrameId(1), VectorBase::canonicalVector(
                       context, image, fixture.level->getPalette(), TFrameId(1))
                       .image);
}

QJsonObject strokeEdit(const QString& operation, const QJsonObject& fields) {
  QJsonObject params = fields;
  params.insert("operation", operation);
  return params;
}

QJsonArray unrequested(const QJsonObject& result) {
  return result.value("plan").toObject().value("unrequested").toArray();
}

// P-VW-8: split, reverse, join and close keep the fill of the region the
// stroke bounds, with the plan stating nothing unrequested.
void structuralEditsKeepFill(Context& context) {
  auto fixture = vectorLevel(context, "Structure");
  filledSquare(context, fixture);
  const auto split =
      call(context, fixture, "vector.stroke.edit",
           strokeEdit("split",
                      {{"index", 0}, {"positions", QJsonArray{0.25, 0.75}}}));
  require(split.value("result_indices").toArray().size() == 2 &&
              drawing(fixture)->getStrokeCount() == 2 &&
              unrequested(split).isEmpty() &&
              regionStyleAt(drawing(fixture), TPointD(0, 0)) == fixture.paint,
          "Splitting a filled loop lost the fill or reported a loss");
  require(!drawing(fixture)->getStroke(0)->isSelfLoop() &&
              split.value("opacity").toString() == "kept" &&
              split.value("width").toString() == "sliced",
          "The split pieces are not open strokes with sliced width");
  const auto reverse = call(context, fixture, "vector.stroke.edit",
                            strokeEdit("reverse", {{"index", 1}}));
  require(unrequested(reverse).isEmpty() &&
              regionStyleAt(drawing(fixture), TPointD(0, 0)) == fixture.paint,
          "Reversing a boundary stroke lost the fill");
  const TPointD end0 = drawing(fixture)->getStroke(0)->getControlPoint(
      drawing(fixture)->getStroke(0)->getControlPointCount() - 1);
  const TPointD start1  = drawing(fixture)->getStroke(1)->getControlPoint(0);
  const bool endToStart = tdistance(end0, start1) < 1e-3;
  const auto join       = call(
      context, fixture, "vector.stroke.edit",
      strokeEdit("join", {{"first", QJsonObject{{"index", 0}, {"end", "end"}}},
                          {"second",
                           QJsonObject{{"index", 1},
                                       {"end", endToStart ? "start" : "end"}}},
                          {"smooth", false},
                          {"keep_properties_of", "second"}}));
  require(drawing(fixture)->getStrokeCount() == 1 &&
              join.value("outline_from").toString() == "second" &&
              join.value("index_map").toArray().size() == 2 &&
              regionStyleAt(drawing(fixture), TPointD(0, 0)) == fixture.paint,
          "Joining the two pieces lost the fill");
  const auto close = call(context, fixture, "vector.stroke.edit",
                          strokeEdit("close", {{"index", 0}}));
  require(drawing(fixture)->getStroke(0)->isSelfLoop() &&
              close.value("endpoint_moved_by").toDouble(-1) >= 0 &&
              regionStyleAt(drawing(fixture), TPointD(0, 0)) == fixture.paint,
          "Closing the joined stroke lost the loop or the fill");
  context.removeDocument(fixture.document->id);
}

QJsonObject addStroke(const std::vector<TThickPoint>& points, bool closed) {
  QJsonArray json;
  for (const auto& point : points)
    json.append(QJsonObject{
        {"x", point.x}, {"y", point.y}, {"thickness", point.thick}});
  return {
      {"action", "add"}, {"style_id", 1}, {"closed", closed}, {"points", json}};
}

QJsonObject edit(const QJsonArray& edits) {
  return {{"coordinate_space", "drawing_native"}, {"edits", edits}};
}

std::vector<TThickPoint> line(double y, double thick) {
  return {{-10, y, thick},
          {-5, y, thick},
          {0, y, thick},
          {5, y, thick},
          {10, y, thick}};
}

// Joining folds different opacity scalars into a profile; joins across
// groups, plain or smooth, and nested strokes are refused (P-VW-8).
void joinRulesAndRefusals(Context& context) {
  auto fixture = vectorLevel(context, "Joins");
  call(context, fixture, "vector.edit",
       edit({addStroke(line(0, 1), false),
             addStroke({{10, 0, 1}, {15, 0, 1}, {20, 0, 1}}, false),
             addStroke(line(30, 1), false), addStroke(line(40, 1), false)}));
  TVectorImageP image(drawing(fixture)->cloneImage());
  image->getStroke(1)->setOpacity(0.5);
  image->group(2, 1);
  fixture.level->setFrame(
      TFrameId(1), VectorBase::canonicalVector(
                       context, image, fixture.level->getPalette(), TFrameId(1))
                       .image);
  const QJsonObject plain{
      {"first", QJsonObject{{"index", 0}, {"end", "end"}}},
      {"second", QJsonObject{{"index", 1}, {"end", "start"}}},
      {"smooth", false},
      {"keep_properties_of", "first"}};
  for (const bool smooth : {false, true}) {
    auto cross = plain;
    cross.insert("smooth", smooth);
    cross.insert("second", QJsonObject{{"index", 2}, {"end", "start"}});
    refused(context, fixture, "vector.stroke.edit", strokeEdit("join", cross),
            "unsupported_grouping", "cross_group_join",
            "A join across groups was accepted");
  }
  refused(
      context, fixture, "vector.stroke.edit",
      strokeEdit("split", {{"index", 0}, {"positions", QJsonArray{0.5, 0.5}}}),
      "invalid_params", "positions_order",
      "Repeated split positions were accepted");
  refused(context, fixture, "vector.stroke.edit",
          strokeEdit("split", {{"index", 0}}), "invalid_params",
          "operation_fields", "A split without positions was accepted");
  const auto joined =
      call(context, fixture, "vector.stroke.edit", strokeEdit("join", plain));
  const TStroke& stroke = *drawing(fixture)->getStroke(0);
  require(joined.value("opacity").toString() == "folded_into_profile" &&
              stroke.getOpacity() == 1 && !stroke.getOpacityProfile().empty(),
          "Different opacity scalars were not folded into the profile");
  const double length = stroke.getLength();
  require(std::abs(stroke.getOpacityAtLength(length * 0.25) - 1) < 1e-3 &&
              std::abs(stroke.getOpacityAtLength(length * 0.95) - 0.5) < 1e-3,
          "The folded profile changed the opacity along a piece");
  context.removeDocument(fixture.document->id);
}

QJsonObject cornerEnds(bool smooth) {
  return {{"first", QJsonObject{{"index", 0}, {"end", "end"}}},
          {"second", QJsonObject{{"index", 1}, {"end", "start"}}},
          {"smooth", smooth},
          {"keep_properties_of", "first"}};
}

// Two straight strokes at a right angle, 5 units apart: one ends at (0, 0),
// the other starts at (4, 3).
Fixture cornerFixture(Context& context, const QString& name) {
  auto fixture = vectorLevel(context, name);
  call(context, fixture, "vector.edit",
       edit({addStroke({{-10, 0, 1}, {-5, 0, 1}, {0, 0, 1}}, false),
             addStroke({{4, 3, 1}, {4, 8, 1}, {4, 13, 1}}, false)}));
  return fixture;
}

double coordinate(const QJsonObject& point, const char* axis) {
  return point.value(axis).toDouble(1e9);
}

bool closeTo(const QJsonObject& point, double x, double y, double tolerance) {
  return std::abs(coordinate(point, "x") - x) <= tolerance &&
         std::abs(coordinate(point, "y") - y) <= tolerance;
}

bool closeTo(const TThickPoint& point, double x, double y, double tolerance) {
  return std::abs(point.x - x) <= tolerance &&
         std::abs(point.y - y) <= tolerance;
}

// M42: a smooth join moves both end points to one joint and the plan and
// the result name them; a plain join moves none and says so.
void smoothJoinMovesBothEnds(Context& context) {
  constexpr double kStep = 0.02;
  auto fixture           = cornerFixture(context, "SmoothJoin");
  auto preview           = cornerEnds(true);
  preview.insert("dry_run", true);
  const QString before = digest(fixture);
  const auto dry =
      call(context, fixture, "vector.stroke.edit", strokeEdit("join", preview));
  require(!dry.value("changed").toBool() && digest(fixture) == before &&
              !context.mutationStarted(),
          "A dry run of a smooth join changed the drawing");
  const auto joined      = call(context, fixture, "vector.stroke.edit",
                                strokeEdit("join", cornerEnds(true)));
  const QJsonArray moved = joined.value("moved_end_points").toArray();
  require(moved == dry.value("moved_end_points").toArray() && moved.size() == 2,
          "The dry run and the join name different moved end points");
  const QJsonObject first = moved[0].toObject(), second = moved[1].toObject();
  require(first.value("stroke") == "first" && first.value("end") == "end" &&
              first.value("previous_index").toInt(-1) == 0 &&
              second.value("stroke") == "second" &&
              second.value("end") == "start" &&
              second.value("previous_index").toInt(-1) == 1,
          "The moved end points name the wrong strokes or ends");
  require(closeTo(first.value("from").toObject(), 0, 0, kStep) &&
              closeTo(second.value("from").toObject(), 4, 3, kStep),
          "The moved end points do not start where the ends were");
  const QJsonObject joint = first.value("to").toObject();
  require(joint == second.value("to").toObject(),
          "A smooth join left the two ends apart");
  // The native weights (exp(-0.01 * length)) put the joint at
  // (-0.262, 3.762) for these strokes.
  require(closeTo(joint, -0.262, 3.762, kStep) &&
              first.value("moved_by").toDouble() > 3 &&
              second.value("moved_by").toDouble() > 3,
          "The joint is not where the native smooth join puts it");
  require(std::abs(joined.value("endpoint_moved_by").toDouble(-1) -
                   std::max(first.value("moved_by").toDouble(),
                            second.value("moved_by").toDouble())) < 1e-9,
          "endpoint_moved_by is not the farthest move");
  require(drawing(fixture)->getStrokeCount() == 1,
          "The smooth join did not leave one stroke");
  const TStroke& stroke = *drawing(fixture)->getStroke(0);
  require(stroke.getControlPointCount() == 5 &&
              closeTo(stroke.getControlPoint(0), -10, 0, kStep) &&
              closeTo(stroke.getControlPoint(4), 4, 13, kStep) &&
              closeTo(stroke.getControlPoint(2), coordinate(joint, "x"),
                      coordinate(joint, "y"), 1e-6),
          "The joined stroke does not hold the joint between its far ends");
  context.removeDocument(fixture.document->id);

  auto bridged          = cornerFixture(context, "PlainJoin");
  const auto plain      = call(context, bridged, "vector.stroke.edit",
                               strokeEdit("join", cornerEnds(false)));
  const TStroke& bridge = *drawing(bridged)->getStroke(0);
  require(plain.value("moved_end_points").toArray().isEmpty() &&
              plain.value("endpoint_moved_by").isNull() &&
              bridge.getControlPointCount() == 7 &&
              closeTo(bridge.getControlPoint(2), 0, 0, kStep) &&
              closeTo(bridge.getControlPoint(4), 4, 3, kStep),
          "A plain join moved an end point or reported a move");
  context.removeDocument(bridged.document->id);
}

// DRW-08 #1 and F2: width by normalized arc position, separate from
// opacity; a width write never turns a stroke into Colour Art.
void widthByArcPosition(Context& context) {
  auto fixture = vectorLevel(context, "Width");
  auto added   = addStroke(line(0, 1), false);
  added.insert("outline", outline("projecting", "bevel"));
  call(context, fixture, "vector.edit",
       edit({added, addStroke(line(20, 0), false)}));
  TVectorImageP image(drawing(fixture)->cloneImage());
  image->getStroke(0)->outlineOptions().m_opacityProfile = {{0, 0.2}, {1, 0.8}};
  fixture.level->setFrame(
      TFrameId(1), VectorBase::canonicalVector(
                       context, image, fixture.level->getPalette(), TFrameId(1))
                       .image);
  require(drawing(fixture)->getStroke(0)->outlineOptions().m_capStyle ==
              TStroke::OutlineOptions::PROJECTING_CAP,
          "vector.edit add did not take its outline");
  const QJsonArray profile{QJsonObject{{"position", 0}, {"radius", 1}},
                           QJsonObject{{"position", 1}, {"radius", 3}}};
  call(context, fixture, "vector.edit",
       edit({QJsonObject{{"action", "set_width"},
                         {"index", 0},
                         {"width", QJsonObject{{"profile", profile}}}}}));
  const TStroke& stroke = *drawing(fixture)->getStroke(0);
  require(std::abs(stroke.getControlPoint(0).thick - 1) < 1e-2 &&
              std::abs(stroke.getControlPoint(4).thick - 3) < 1e-2 &&
              std::abs(stroke.getControlPoint(2).thick - 2) < 1e-2,
          "The width profile was not mapped by arc position");
  require(stroke.getOpacityProfile().size() == 2,
          "A width write changed the opacity envelope");
  const auto inspected =
      call(context, fixture, "vector.inspect", {{"include_width", true}});
  const auto first = inspected.value("strokes").toArray()[0].toObject();
  require(
      first.value("width_samples").toArray().size() == 5 &&
          first.value("outline").toObject().value("cap") == "projecting" &&
          inspected.value("summary").toObject().contains("gap_tolerance_centi"),
      "vector.inspect did not report width samples and outline");
  refused(context, fixture, "vector.edit",
          edit({QJsonObject{{"action", "set_width"},
                            {"index", 1},
                            {"width", QJsonObject{{"uniform_radius", 2}}}}}),
          "unsupported_target", "colour_art_width",
          "set_width gave Colour Art a width");
  refused(context, fixture, "vector.edit",
          edit({QJsonObject{{"action", "set_width"},
                            {"index", 0},
                            {"width", QJsonObject{{"uniform_radius", 0}}}}}),
          "invalid_params", "", "set_width reached a zero radius");
  context.removeDocument(fixture.document->id);
}

}  // namespace

void runAutomationVectorGeometryTests(Context& context) {
  shapesAreNativeStrokes(context);
  shapeRefusals(context);
  structuralEditsKeepFill(context);
  joinRulesAndRefusals(context);
  smoothJoinMovesBothEnds(context);
  widthByArcPosition(context);
  std::cout << "automation-vector-geometry-test: shapes, stroke edits, width "
               "PASS"
            << std::endl;
}

}  // namespace GroundzeroAutomation
