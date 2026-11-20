#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_drawing_inspection.h"
#include "automation_vector_geometry.h"

#include "tpalette.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "tools/widthprofile.h"
#include "toonz/txshsimplelevel.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <vector>

namespace GroundzeroAutomation {
namespace DrawingCommon {

namespace {

constexpr double kMinLineArtRadius = 0.05;

// The radius at every control point with its normalized arc position.
QJsonArray widthSamples(const TStroke& stroke) {
  const double length = stroke.getLength();
  QJsonArray samples;
  for (int i = 0; i < stroke.getControlPointCount(); ++i) {
    const double at = stroke.getLengthAtControlPoint(i);
    samples.append(
        QJsonObject{{"position", length > 0 ? std::min(1.0, at / length) : 0.0},
                    {"radius", stroke.getControlPoint(i).thick}});
  }
  return samples;
}

QJsonObject strokeJson(const TStroke& stroke, int index, bool width) {
  QJsonArray points;
  for (int i = 0; i < stroke.getControlPointCount(); ++i) {
    const auto point = stroke.getControlPoint(i);
    points.append(QJsonObject{
        {"x", point.x}, {"y", point.y}, {"thickness", point.thick}});
  }
  QJsonObject result{{"index", index},
                     {"native_id", stroke.getId()},
                     {"style_id", stroke.getStyle()},
                     {"closed", stroke.isSelfLoop()},
                     {"points", points},
                     {"outline", outlineJson(stroke)},
                     {"length", stroke.getLength()}};
  if (width) result.insert("width_samples", widthSamples(stroke));
  return result;
}

void requireCurrentRevision(const Document& document,
                            const QJsonObject& params) {
  if (!params.contains("expected_revision")) return;
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error("stale_revision",
                "The document changed; inspect the drawing again.",
                {{"revision", document.revisionText()}});
}

QJsonObject inspectVector(Context&, Document& document,
                          const QJsonObject& params) {
  requireCurrentRevision(document, params);
  auto* level       = simpleLevel(document, params);
  const auto vector = vectorFor(level, frameId(params));
  const int offset  = integerParam(params, "offset", 0, kMaxStrokes, 0);
  const int limit   = integerParam(params, "limit", 1, 128, 32);
  const int total   = static_cast<int>(vector->getStrokeCount());
  const int end     = std::min(offset + limit, total);
  const auto roles  = drawingRoles(*vector);
  const bool width  = boolean(params, "include_width");
  QJsonArray strokes;
  int pointCount = 0;
  for (int index = offset; index < end; ++index) {
    const auto* stroke = vector->getStroke(index);
    pointCount += stroke->getControlPointCount();
    if (pointCount > 32768)
      throw Error("resource_limit",
                  "Reduce the vector inspection limit to return fewer points");
    auto json = strokeJson(*stroke, index, width);
    describeStroke(json, *stroke, roles.byStroke[index]);
    strokes.append(json);
  }
  auto summary = inspectionSummary(*vector, paletteFor(level), roles);
  summary.insert("gap_tolerance_centi", gapToleranceCenti(*vector));
  summary.insert("viewer_role_hiding", "editor_view_state_not_in_documents");
  return {{"strokes", strokes},
          {"total", total},
          {"revision", document.revisionText()},
          {"geometry_revision", document.revisionText()},
          {"coordinate_space", "drawing_native"},
          {"thickness", "native_radius"},
          {"summary", summary},
          {"next_offset", end < total ? QJsonValue(end) : QJsonValue()}};
}

std::vector<TThickPoint> controlPoints(const QJsonObject& definition) {
  const auto points = array(definition, "points", 3, kMaxPoints);
  if (points.size() % 2 != 1)
    invalid("Quadratic strokes require 2*n+1 control points");
  std::vector<TThickPoint> result;
  result.reserve(points.size());
  for (const auto value : points) {
    if (!value.isObject()) invalid("Each control point must be an object");
    const auto point = value.toObject();
    keys(point, {"x", "y", "thickness"});
    result.emplace_back(number(point, "x", -kMaxCoordinate, kMaxCoordinate),
                        number(point, "y", -kMaxCoordinate, kMaxCoordinate),
                        number(point, "thickness", 0.0, kMaxThickness));
  }
  if (boolean(definition, "closed") && result.front() != result.back())
    invalid(
        "Closed strokes require identical first and last control points and "
        "thickness");
  return result;
}

struct StrokeEdit final {
  QString action;
  int index = -1;
  std::unique_ptr<TStroke> stroke;
};

QJsonObject objectField(const QJsonObject& object, const QString& key) {
  const QJsonValue value = object.value(key);
  if (!value.isObject()) invalid(key + " must be an object");
  return value.toObject();
}

// Absolute radii at normalized arc positions, mapped onto the control points
// by the native WidthProfile arithmetic (D-VW-20).
std::vector<double> profileRadii(const QJsonArray& knots,
                                 const TStroke& stroke) {
  WidthProfile::Profile profile;
  double maximum = 0, previous = 0;
  for (const auto value : knots) {
    if (!value.isObject()) invalid("Each width knot must be an object");
    const auto knot = value.toObject();
    keys(knot, {"position", "radius"});
    const double position = number(knot, "position", 0.0, 1.0);
    const double radius =
        number(knot, "radius", kMinLineArtRadius, kMaxThickness);
    if (position < previous)
      throw Error("invalid_params", "Width knot positions must not decrease",
                  {{"reason", "knot_order"}});
    previous = position;
    maximum  = std::max(maximum, radius);
    profile.points.emplace_back(position, radius);
  }
  for (auto& point : profile.points) point.ratio /= maximum;
  std::vector<double> lengths;
  for (int i = 0; i < stroke.getControlPointCount(); ++i)
    lengths.push_back(stroke.getLengthAtControlPoint(i));
  return WidthProfile::mapToThickness(profile, lengths, maximum,
                                      kMinLineArtRadius);
}

std::vector<double> widthRadii(const QJsonObject& width,
                               const TStroke& stroke) {
  keys(width, {"uniform_radius", "profile"});
  if (width.contains("uniform_radius") == width.contains("profile"))
    invalid("width takes exactly one of uniform_radius and profile");
  if (width.contains("uniform_radius"))
    return std::vector<double>(
        stroke.getControlPointCount(),
        number(width, "uniform_radius", kMinLineArtRadius, kMaxThickness));
  return profileRadii(array(width, "profile", 2, 256), stroke);
}

// A width write never changes a role: Colour Art keeps radius 0 and Line Art
// never goes below 0.05 (D-VW-21, DRW-08 F2).
void prepareWidth(StrokeEdit& draft, const QJsonObject& edit,
                  const TVectorImageP& vector) {
  for (const char* key : {"style_id", "points", "closed", "outline"})
    if (edit.contains(key))
      invalid("set_width takes only action, index and width");
  const TStroke& source = *vector->getStroke(draft.index);
  bool colourArt        = true;
  for (int i = 0; i < source.getControlPointCount(); ++i)
    colourArt = colourArt && source.getControlPoint(i).thick == 0;
  if (colourArt)
    throw Error("unsupported_target",
                "Colour Art has no width; change roles with the role tools",
                {{"reason", "colour_art_width"}, {"index", draft.index}});
  const auto radii = widthRadii(objectField(edit, "width"), source);
  if (source.isSelfLoop() && radii.front() != radii.back())
    throw Error("invalid_params",
                "A closed stroke needs the same radius at positions 0 and 1",
                {{"reason", "closed_ends_differ"}});
  draft.stroke.reset(new TStroke(source));
  draft.stroke->setId(source.getId());
  for (int i = 0; i < source.getControlPointCount(); ++i) {
    TThickPoint point = source.getControlPoint(i);
    point.thick       = radii[i];
    draft.stroke->setControlPoint(i, point);
  }
}

int originalStrokeIndex(const QJsonObject& edit, const TVectorImageP& vector) {
  if (edit.value("action") != "add")
    return integer(edit, "index", 0,
                   static_cast<int>(vector->getStrokeCount()) - 1);
  if (edit.contains("index"))
    invalid("An added stroke cannot specify an existing index");
  return -1;
}

StrokeEdit prepareStroke(const QJsonObject& edit, const TVectorImageP& vector,
                         TPalette* palette) {
  keys(edit,
       {"action", "index", "style_id", "points", "closed", "outline", "width"});
  StrokeEdit result;
  result.action = requiredString(edit, "action");
  if (!QStringList{"add", "update", "delete", "set_width"}.contains(
          result.action))
    invalid("Stroke action must be add, update, delete or set_width");
  result.index = originalStrokeIndex(edit, vector);
  if (result.action == "delete") {
    if (edit.size() != 2) invalid("Delete edits accept only action and index");
    return result;
  }
  if (result.action == "set_width") {
    prepareWidth(result, edit, vector);
    return result;
  }
  if (edit.contains("width")) invalid("Only set_width takes width");
  const auto points = controlPoints(edit);
  const int style   = styleId(edit, palette);
  result.stroke.reset(result.index < 0
                          ? new TStroke(points)
                          : new TStroke(*vector->getStroke(result.index)));
  if (result.index >= 0) {
    result.stroke->reshape(points.data(), static_cast<int>(points.size()));
    result.stroke->setId(vector->getStroke(result.index)->getId());
  }
  result.stroke->setStyle(style);
  result.stroke->setSelfLoop(boolean(edit, "closed"));
  if (edit.contains("outline"))
    applyOutline(objectField(edit, "outline"), *result.stroke);
  return result;
}

void uniqueStrokeTarget(const StrokeEdit& edit, std::set<int>& touched) {
  if (edit.index < 0) return;
  if (!touched.insert(edit.index).second)
    invalid("A batch may target each original stroke index only once");
}

int pointCountChange(const StrokeEdit& edit, const TVectorImageP& vector) {
  const int previous =
      edit.index < 0 ? 0
                     : vector->getStroke(edit.index)->getControlPointCount();
  const int next = edit.stroke ? edit.stroke->getControlPointCount() : 0;
  return next - previous;
}

std::vector<StrokeEdit> prepareEdits(const QJsonObject& params,
                                     const TVectorImageP& vector,
                                     TPalette* palette) {
  const auto values = array(params, "edits", 1, 128);
  std::vector<StrokeEdit> edits;
  std::set<int> touched;
  int resultingStrokes = static_cast<int>(vector->getStrokeCount());
  int pointCount       = 0;
  for (UINT i = 0; i < vector->getStrokeCount(); ++i)
    pointCount += vector->getStroke(i)->getControlPointCount();
  for (const auto value : values) {
    if (!value.isObject()) invalid("Each vector edit must be an object");
    auto edit = prepareStroke(value.toObject(), vector, palette);
    uniqueStrokeTarget(edit, touched);
    if (edit.action == "add")
      ++resultingStrokes;
    else if (edit.action == "delete")
      --resultingStrokes;
    pointCount += pointCountChange(edit, vector);
    edits.push_back(std::move(edit));
  }
  if (resultingStrokes > kMaxStrokes || pointCount > 32768)
    throw Error("resource_limit",
                "Geometry batch exceeds the stroke or control-point limit");
  return edits;
}

bool sameOutline(const TStroke& a, const TStroke& b) {
  const auto& left  = a.outlineOptions();
  const auto& right = b.outlineOptions();
  return left.m_capStyle == right.m_capStyle &&
         left.m_joinStyle == right.m_joinStyle &&
         left.m_miterLower == right.m_miterLower &&
         left.m_miterUpper == right.m_miterUpper;
}

bool vectorChanged(const std::vector<StrokeEdit>& edits,
                   const TVectorImageP& vector) {
  for (const auto& edit : edits) {
    if (edit.action != "update" && edit.action != "set_width") return true;
    const auto* previous = vector->getStroke(edit.index);
    if (*previous != *edit.stroke ||
        previous->getStyle() != edit.stroke->getStyle() ||
        previous->isSelfLoop() != edit.stroke->isSelfLoop() ||
        !sameOutline(*previous, *edit.stroke))
      return true;
  }
  return false;
}

qint64 vectorEditGrowth(const std::vector<StrokeEdit>& edits,
                        const TVectorImageP& vector) {
  qint64 bytes = 0;
  for (const auto& edit : edits) {
    bytes += qint64(pointCountChange(edit, vector)) * 64;
    if (edit.action == "add") bytes += 1024;
    if (edit.action == "delete") bytes -= 1024;
  }
  return bytes;
}

// What a batch asks for: added, removed and changed strokes by native id.
// The roles of the strokes it adds are requested; a role an update changes
// is not (D-VW-3).
VectorBase::PlanRequest editPlanRequest(const std::vector<StrokeEdit>& edits,
                                        const TVectorImageP& vector) {
  VectorBase::PlanRequest request;
  for (const auto& edit : edits) {
    if (edit.action == "add") {
      ++request.strokesAdded;
      request.touchedIds.insert(edit.stroke->getId());
      request.roleRequestedIds.insert(edit.stroke->getId());
      continue;
    }
    if (edit.action == "delete")
      ++request.strokesRemoved;
    else
      ++request.strokesChanged;
    request.touchedIds.insert(vector->getStroke(edit.index)->getId());
  }
  return request;
}

void applyVectorEdits(const TVectorImageP& vector,
                      std::vector<StrokeEdit>& edits) {
  std::vector<int> removed;
  for (auto& edit : edits) {
    if (edit.action == "delete")
      removed.push_back(edit.index);
    else if (edit.action == "update" || edit.action == "set_width") {
      std::unique_ptr<TStroke> previous(
          new TStroke(*vector->getStroke(edit.index)));
      vector->replaceStroke(edit.index, edit.stroke.release());
      vector->notifyChangedStrokes(edit.index, previous.get());
    }
  }
  std::sort(removed.rbegin(), removed.rend());
  for (int index : removed) vector->deleteStroke(index);
  for (auto& edit : edits)
    if (edit.action == "add") vector->addStroke(edit.stroke.release(), false);
  vector->findRegions();
}

QJsonObject editResult(const TVectorImageP& image, bool changed,
                       const VectorBase::VectorPlan& plan, bool dryRun) {
  return {
      {"stroke_count", static_cast<int>(image->getStrokeCount())},
      {"geometry_indices_invalidated", changed},
      {"sharing", "all_exposures"},
      {"changed", changed},
      {"dry_run", dryRun},
      {"content_digest", drawingContentDigest(TImageP(image.getPointer()))},
      {"topology_digest", changed ? plan.topologyAfter : plan.topologyBefore},
      {"plan", plan.plan.reported},
      {"plan_digest", plan.plan.digest}};
}

// The candidate pipeline of w5-vector V0: the batch is applied to a clone,
// made canonical and compared with the document's drawing; a dry run
// returns the plan, a write with unrequested consequences needs it accepted.
QJsonObject editVector(Context& context, Document& document,
                       const QJsonObject& params) {
  sharing(params);
  if (requiredString(params, "coordinate_space") != "drawing_native")
    invalid(
        "Vector geometry uses drawing_native coordinates and native radius "
        "thickness");
  const auto request =
      consequenceRequest(params, VectorBase::vectorLossKinds());
  auto* level         = simpleLevel(document, params);
  const auto frame    = frameId(params);
  const auto original = vectorFor(level, frame);
  auto edits          = prepareEdits(params, original, paletteFor(level));
  if (!vectorChanged(edits, original)) {
    const auto plan = VectorBase::vectorPlan(*original, *original, {});
    return editResult(original, false, plan, request.dryRun);
  }
  requireAssetGrowth(*document.scene, vectorEditGrowth(edits, original));
  const auto planRequest = editPlanRequest(edits, original);
  TVectorImageP vector(original->cloneImage());
  applyVectorEdits(vector, edits);
  const auto canonical =
      VectorBase::canonicalVector(context, vector, paletteFor(level), frame);
  const auto plan =
      VectorBase::vectorPlan(*original, *canonical.image, planRequest);
  if (request.dryRun) return editResult(original, false, plan, true);
  requireAcceptedPlan(plan.plan, request);
  publish(context, level, frame, canonical);
  return editResult(canonical.image, true, plan, false);
}

QJsonObject widthSchema() {
  const QJsonObject radius{{"type", "number"},
                           {"minimum", kMinLineArtRadius},
                           {"maximum", kMaxThickness}};
  const QJsonObject knot{
      {"type", "object"},
      {"additionalProperties", false},
      {"properties", QJsonObject{{"position", QJsonObject{{"type", "number"},
                                                          {"minimum", 0},
                                                          {"maximum", 1}}},
                                 {"radius", radius}}},
      {"required", QJsonArray{"position", "radius"}}};
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", QJsonObject{{"uniform_radius", radius},
                                     {"profile", boundedArray(knot, 2, 256)}}},
          {"required", QJsonArray{}}};
}

QJsonObject editSchema() {
  QJsonObject coordinate{{"type", "number"},
                         {"minimum", -kMaxCoordinate},
                         {"maximum", kMaxCoordinate}};
  QJsonObject thickness{
      {"type", "number"}, {"minimum", 0}, {"maximum", kMaxThickness}};
  QJsonObject point{{"type", "object"},
                    {"additionalProperties", false},
                    {"properties", QJsonObject{{"x", coordinate},
                                               {"y", coordinate},
                                               {"thickness", thickness}}},
                    {"required", QJsonArray{"x", "y", "thickness"}}};
  const QJsonObject properties{{"index", range(0, kMaxStrokes - 1)},
                               {"style_id", range(0, kMaxStyles - 1)},
                               {"closed", typed("boolean")},
                               {"points", boundedArray(point, 3, kMaxPoints)},
                               {"outline", outlineSchema()}};
  QJsonArray alternatives;
  for (const auto& action : QStringList{"add", "update", "delete"}) {
    auto fields = properties;
    fields.insert("action", choice({action}));
    QJsonArray required{"action"};
    if (action == "add")
      fields.remove("index");
    else
      required.append("index");
    if (action == "delete") {
      fields.remove("points");
      fields.remove("style_id");
      fields.remove("closed");
      fields.remove("outline");
    } else {
      required.append("points");
      required.append("style_id");
    }
    alternatives.append(QJsonObject{{"type", "object"},
                                    {"additionalProperties", false},
                                    {"properties", fields},
                                    {"required", required}});
  }
  alternatives.append(QJsonObject{
      {"type", "object"},
      {"additionalProperties", false},
      {"properties", QJsonObject{{"action", choice({"set_width"})},
                                 {"index", range(0, kMaxStrokes - 1)},
                                 {"width", widthSchema()}}},
      {"required", QJsonArray{"action", "index", "width"}}});
  return {{"type", "object"}, {"oneOf", alternatives}};
}

}  // namespace

void validateNativePoint(const TThickPoint& point) {
  if (!std::isfinite(point.x) || !std::isfinite(point.y) ||
      std::abs(point.x) > kMaxCoordinate || std::abs(point.y) > kMaxCoordinate)
    throw Error("unsupported_geometry",
                "Vector coordinates exceed the admitted native PLI range");
  if (!std::isfinite(point.thick) || point.thick < 0.0 ||
      point.thick > kMaxThickness)
    throw Error("unsupported_geometry",
                "Vector radius must be finite and between zero and 255");
}

void validateNativeStroke(const TStroke& stroke, TPalette* palette) {
  const int count = stroke.getControlPointCount();
  if (count < 3 || count % 2 != 1)
    throw Error("unsupported_geometry",
                "Native quadratic strokes require 2*n+1 control points");
  if (stroke.getStyle() < 0 || stroke.getStyle() >= palette->getStyleCount())
    throw Error("unsupported_style",
                "A vector stroke refers to an absent palette style");
  for (int index = 0; index < count; ++index)
    validateNativePoint(stroke.getControlPoint(index));
}

void vectorEditCatalog(QJsonArray& tools) {
  auto properties = target();
  properties.insert("offset", range(0, kMaxStrokes));
  properties.insert("limit", range(1, 128));
  properties.insert(
      "expected_revision",
      QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 80}});
  properties.insert("include_width", typed("boolean"));
  tools.append(operation(
      "vector.inspect",
      "Read editable quadratic control points and styles, each stroke's art "
      "role, zero-thickness flag, opacity scalars, outline options and "
      "length (include_width adds the radius at every control point with its "
      "normalized arc position), and a whole-drawing summary of style usage, "
      "role counts and the gap tolerance in hundredths; regions are not "
      "computed, and viewer role hiding is editor view state, never part of "
      "a document",
      properties, {"document_id", "level_id", "drawing_id"}));
  properties = target();
  properties.insert("coordinate_space", choice({"drawing_native"}));
  properties.insert("sharing", choice({"all_exposures"}));
  properties.insert("edits", boundedArray(editSchema(), 1, 128));
  const auto consequences =
      consequenceInputProperties(VectorBase::vectorLossKinds());
  for (auto it = consequences.begin(); it != consequences.end(); ++it)
    properties.insert(it.key(), it.value());
  tools.append(operation(
      "vector.edit",
      "Atomically add, reshape or delete original stroke indices, or "
      "set_width: absolute radii, uniform or at normalized arc positions "
      "mapped onto the control points (Line Art at least 0.05; Colour Art "
      "refuses). add and update take an optional outline {cap, join, "
      "miter_lower, miter_upper}; add defaults to round, round, 0, 4 and "
      "update keeps the stroke's. Native thickness is radius, and geometry "
      "indices expire after mutation. "
      "Every call returns its plan: regions restyled, lost and created, "
      "derived role changes and strokes hidden, revealed or newly covered. "
      "dry_run returns the plan and changes nothing. Deleting a boundary of a "
      "painted region, changing an existing stroke's derived role and the "
      "other kinds in plan.unrequested are refused (losses_not_accepted) "
      "unless the call quotes plan_digest and lists each kind in "
      "accept_losses",
      properties,
      {"document_id", "level_id", "drawing_id", "coordinate_space", "sharing",
       "edits"},
      true));
}

void addVectorEditHandlers(DrawingHandlers& handlers) {
  handlers.insert(
      {{"vector.inspect", inspectVector}, {"vector.edit", editVector}});
}

}  // namespace DrawingCommon
}  // namespace GroundzeroAutomation
