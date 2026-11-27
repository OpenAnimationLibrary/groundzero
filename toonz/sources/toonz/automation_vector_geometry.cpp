// drawutil.h includes tgl.h, whose inline helpers call the OpenGL API that
// macOS marks deprecated; nothing here draws.
#define GL_SILENCE_DEPRECATION

#include "automation_vector_geometry.h"
#include "automation_consequences.h"
#include "automation_drawing_digest.h"
#include "automation_drawing_inspection.h"
#include "automation_vector_groups.h"
#include "automation_vector_regions.h"

#include "drawutil.h"
#include "tcolorstyles.h"
#include "tpalette.h"
#include "tstroke.h"
#include "tutil.h"
#include "tvectorimage.h"
#include "toonz/toonzscene.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QHash>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <vector>

namespace GroundzeroAutomation {
namespace DrawingCommon {

namespace {

constexpr int kMaxDrawingPoints     = 32768;
constexpr int kMaxSplitPositions    = 64;
constexpr double kMinLineArtRadius  = 0.05;
constexpr double kMaxShapeExtent    = 65536.0;
constexpr double kMaxMiter          = 1000.0;
constexpr double kMinShapeDimension = 0.01;

const QStringList& capNames() {
  static const QStringList names{"butt", "round", "projecting"};
  return names;
}

const QStringList& joinNames() {
  static const QStringList names{"miter", "round", "bevel"};
  return names;
}

[[noreturn]] void refuse(const QString& code, const QString& message,
                         const QString& reason) {
  throw Error(code, message, {{"reason", reason}});
}

[[noreturn]] void refuseBound(const QString& bound, const QString& message) {
  throw Error("resource_limit", message, {{"bound", bound}});
}

QJsonObject objectParam(const QJsonObject& params, const QString& key) {
  const QJsonValue value = params.value(key);
  if (!value.isObject()) invalid(key + " must be an object");
  return value.toObject();
}

QString choiceParam(const QJsonObject& params, const QString& key,
                    const QStringList& values) {
  const QString value = requiredString(params, key);
  if (!values.contains(value))
    invalid(key + " must be one of " + values.join(", "));
  return value;
}

// The drawing bounds of w5-vector, on a pre-state or a candidate.
void requireDrawingBounds(const TVectorImage& image) {
  if (image.getStrokeCount() > UINT(kMaxStrokes))
    refuseBound("strokes_per_drawing",
                "A vector drawing admits at most 4096 strokes");
  int points = 0;
  for (UINT index = 0; index < image.getStrokeCount(); ++index) {
    const int count = image.getStroke(index)->getControlPointCount();
    if (count > kMaxPoints)
      refuseBound("control_points_per_stroke",
                  "A vector stroke admits at most 1025 control points");
    points += count;
  }
  if (points > kMaxDrawingPoints)
    refuseBound("control_points_per_drawing",
                "A vector drawing admits at most 32768 control points");
}

int drawingPoints(const TVectorImage& image) {
  int points = 0;
  for (UINT index = 0; index < image.getStrokeCount(); ++index)
    points += image.getStroke(index)->getControlPointCount();
  return points;
}

// The drawing a geometry write changes, with the protocol inputs of the call.
struct GeometryTarget final {
  TXshSimpleLevel* level = nullptr;
  TFrameId frame;
  QString levelId;
  TVectorImageP original;
  TPalette* palette = nullptr;
  ConsequenceRequest request;
};

GeometryTarget geometryTarget(Document& document, const QJsonObject& params) {
  sharing(params);
  GeometryTarget target;
  target.request = consequenceRequest(params, VectorBase::vectorLossKinds());
  target.levelId = requiredString(params, "level_id");
  target.level   = simpleLevel(document, params);
  if (target.level->getType() != PLI_XSHLEVEL)
    throw Error("unsupported_type", "Vector geometry needs a vector level");
  target.frame              = frameId(params);
  const TVectorImageP image = imageFor(target.level, target.frame);
  if (!image)
    throw Error("unsupported_type", "Vector geometry needs a vector drawing");
  if (target.level->isReadOnly() || target.level->isFrameReadOnly(target.frame))
    throw Error("locked", "The drawing is read-only; nothing changed.",
                {{"level_id", target.levelId},
                 {"drawing_id", frameJson(target.frame)},
                 {"reason", target.level->isReadOnly() ? "level_read_only"
                                                       : "drawing_read_only"}});
  requireDrawingBounds(*image);
  target.original = image;
  target.palette  = paletteFor(target.level);
  return target;
}

QString styleKind(const TColorStyle& style) {
  if (style.isStrokeStyle() && style.isRegionStyle())
    return "stroke_and_region";
  if (style.isStrokeStyle()) return "stroke";
  return style.isRegionStyle() ? "region" : "neither";
}

// A style id that exists in the palette and applies to strokes (or to
// regions).
int styleOfKind(const QJsonObject& params, const QString& key,
                TPalette* palette, bool stroke) {
  const int id             = pagedStyleId(params, palette, key);
  const TColorStyle* style = palette->getStyle(id);
  const bool applies = stroke ? style->isStrokeStyle() : style->isRegionStyle();
  if (applies) return id;
  throw Error("unsupported_style",
              stroke ? "The style does not apply to strokes"
                     : "The style does not apply to regions",
              {{"style_id", id},
               {"native_tag", style->getTagId()},
               {"kind", styleKind(*style)},
               {"reason", stroke ? "not_stroke_style" : "not_region_style"}});
}

// Writes stay in the root context or one flat group (W5 item 23 owns nested
// groups and entered contexts).
void requireFlatStroke(const TVectorImage& image, int index) {
  if (image.isInsideGroup() > 0 || image.getGroupDepth(index) > 1)
    throw Error("unsupported_grouping",
                "Strokes of nested or entered groups cannot be edited yet",
                {{"reason", "nested_content"}, {"index", index}});
}

int strokeIndex(const QJsonObject& params, const QString& key,
                const TVectorImage& image) {
  if (image.getStrokeCount() == 0)
    throw Error("not_found", "The drawing has no stroke");
  const int index =
      integer(params, key, 0, static_cast<int>(image.getStrokeCount()) - 1);
  requireFlatStroke(image, index);
  return index;
}

// ---- Candidate pipeline ---------------------------------------------------

struct Committed final {
  VectorBase::CanonicalVector canonical;
  VectorBase::VectorPlan plan;
  bool applied = false;
};

// Make the candidate canonical, compute its plan, then return it for a dry
// run, refuse it, or publish it (w5-vector section 4).
Committed commit(Context& context, Document& document,
                 const GeometryTarget& target, const TVectorImageP& candidate,
                 const VectorBase::PlanRequest& request) {
  requireDrawingBounds(*candidate);
  requireAssetGrowth(
      *document.scene,
      qint64(drawingPoints(*candidate) - drawingPoints(*target.original)) * 64 +
          1024);
  Committed result;
  result.canonical = VectorBase::canonicalVector(context, candidate,
                                                 target.palette, target.frame);
  requireDrawingBounds(*result.canonical.image);
  for (UINT index = 0; index < result.canonical.image->getStrokeCount();
       ++index)
    validateNativeStroke(*result.canonical.image->getStroke(index),
                         target.palette);
  result.plan = VectorBase::vectorPlan(*target.original,
                                       *result.canonical.image, request);
  if (target.request.dryRun) return result;
  requireAcceptedPlan(result.plan.plan, target.request);
  publish(context, target.level, target.frame, result.canonical);
  result.applied = true;
  return result;
}

// The fields every geometry write returns. A dry run describes the drawing
// as it stays; the tool's own fields describe the candidate.
QJsonObject writeResult(const GeometryTarget& target,
                        const Committed& committed) {
  const TVectorImageP shown =
      committed.applied ? committed.canonical.image : target.original;
  return {
      {"changed", committed.applied},
      {"dry_run", target.request.dryRun},
      {"level_id", target.levelId},
      {"drawing_id", frameJson(target.frame)},
      {"content_digest", drawingContentDigest(TImageP(shown.getPointer()))},
      {"topology_digest", committed.applied ? committed.plan.topologyAfter
                                            : committed.plan.topologyBefore},
      {"plan", committed.plan.plan.reported},
      {"plan_digest", committed.plan.plan.digest},
      {"stroke_count", static_cast<int>(shown->getStrokeCount())},
      {"geometry_indices_invalidated", committed.applied},
      {"scope", "detached"},
      {"sharing", "all_exposures"},
      {"undo_available", false}};
}

QJsonValue groupFirstIndex(const TVectorImageP& image, int index) {
  const GroupStructure structure = groupStructure(image);
  const int group                = structure.membership[index];
  return group < 0 ? QJsonValue() : QJsonValue(structure.groups[group].first);
}

QJsonObject pointJson(const TPointD& point) {
  return {{"x", point.x}, {"y", point.y}};
}

// ---- vector.shape.add -----------------------------------------------------

double shapeRadius(const QJsonObject& params) {
  const bool colour =
      choiceParam(params, "role", {"line_art", "colour_art"}) == "colour_art";
  const double radius = number(params, "radius", 0.0, kMaxThickness);
  if (colour ? radius != 0.0 : radius < kMinLineArtRadius)
    refuse("invalid_params",
           "Colour Art takes radius 0 and Line Art a radius of at least 0.05",
           "role_radius");
  return radius;
}

// The native builder of the shape at the origin.
std::unique_ptr<TStroke> shapeStroke(const QJsonObject& shape, double radius) {
  keys(shape, {"kind", "center", "width", "height", "radius_x", "radius_y",
               "radius", "sides", "rotation_degrees"});
  const QString kind =
      choiceParam(shape, "kind", {"rectangle", "ellipse", "polygon"});
  const QHash<QString, QStringList> fields{
      {"rectangle", {"width", "height"}},
      {"ellipse", {"radius_x", "radius_y"}},
      {"polygon", {"radius", "sides"}}};
  for (const char* key :
       {"width", "height", "radius_x", "radius_y", "radius", "sides"})
    if (shape.contains(key) != fields[kind].contains(key))
      refuse("invalid_params",
             "A " + kind + " takes exactly " + fields[kind].join(" and "),
             "shape_fields");
  if (kind == "rectangle") {
    const double width =
        number(shape, "width", kMinShapeDimension, kMaxShapeExtent) / 2;
    const double height =
        number(shape, "height", kMinShapeDimension, kMaxShapeExtent) / 2;
    return std::unique_ptr<TStroke>(
        makeRectangularStroke(radius, TRectD(-width, -height, width, height)));
  }
  if (kind == "ellipse")
    return std::unique_ptr<TStroke>(makeEllipticStroke(
        radius, TPointD(),
        number(shape, "radius_x", kMinShapeDimension, kMaxCoordinate),
        number(shape, "radius_y", kMinShapeDimension, kMaxCoordinate)));
  return std::unique_ptr<TStroke>(makePolygonalStroke(
      radius, TPointD(),
      number(shape, "radius", kMinShapeDimension, kMaxCoordinate),
      integer(shape, "sides", 3, 64)));
}

// Rotate the stroke about the origin, its pivot, then move the pivot to the
// center; radius stays the native radius.
TPointD placeShape(TStroke& stroke, const QJsonObject& shape) {
  const QJsonObject center = objectParam(shape, "center");
  keys(center, {"x", "y"});
  const TPointD pivot(number(center, "x", -kMaxCoordinate, kMaxCoordinate),
                      number(center, "y", -kMaxCoordinate, kMaxCoordinate));
  const double degrees = number(shape, "rotation_degrees", -360.0, 360.0);
  stroke.transform(TTranslation(pivot) * TRotation(degrees), false);
  for (int index = 0; index < stroke.getControlPointCount(); ++index) {
    const TThickPoint point = stroke.getControlPoint(index);
    if (!(std::abs(point.x) <= kMaxCoordinate) ||
        !(std::abs(point.y) <= kMaxCoordinate))
      refuseBound("coordinate_abs",
                  "The shape reaches past the admitted coordinate range");
  }
  return pivot;
}

// The fill style of the shape's own region, or -1.
int shapeFillStyle(const QJsonObject& params, TPalette* palette,
                   bool autoGroup) {
  if (params.value("fill_style_id").isNull()) return -1;
  if (!autoGroup)
    refuse("invalid_params",
           "fill_style_id needs auto_group true, as native Auto Fill does",
           "fill_needs_group");
  return styleOfKind(params, "fill_style_id", palette, false);
}

// Append the stroke on top, then group and fill it as the Geometric tool's
// Auto Group and Auto Fill do (GeometricTool::addStroke).
int appendShape(const TVectorImageP& image, TStroke* stroke, bool autoGroup,
                int fill) {
  image->findRegions();
  image->addStroke(stroke, false);
  const int index = static_cast<int>(image->getStrokeCount()) - 1;
  if (autoGroup) {
    image->group(index, 1);
    if (fill >= 0) {
      // A drawing that never had regions (a new or just loaded one) gets
      // them here; the editor's drawing has them from display.
      image->findRegions();
      image->enterGroup(index);
      image->selectFill(stroke->getBBox().enlarge(1, 1), 0, fill, false, true,
                        false);
      image->exitGroup();
    }
  }
  image->findRegions();
  return index;
}

QJsonValue filledRegionHandle(Document& document, const GeometryTarget& target,
                              const Committed& committed, int strokeId,
                              int fill) {
  if (!committed.applied || fill < 0) return QJsonValue();
  const auto regions = VectorBase::drawingRegions(*committed.canonical.image);
  for (const auto& row : regions.rows)
    if (row.style == fill &&
        std::count(row.strokeIds.begin(), row.strokeIds.end(), strokeId))
      return VectorBase::issueRegionHandle(document, target.levelId,
                                           frameJson(target.frame),
                                           regions.topologyDigest, row.key);
  return QJsonValue();
}

QJsonObject addShape(Context& context, Document& document,
                     const QJsonObject& params) {
  const GeometryTarget target = geometryTarget(document, params);
  const QJsonObject shape     = objectParam(params, "shape");
  auto stroke                 = shapeStroke(shape, shapeRadius(params));
  const TPointD pivot         = placeShape(*stroke, shape);
  const QString winding =
      choiceParam(params, "winding", {"counterclockwise", "clockwise"});
  if (winding == "clockwise") stroke->changeDirection();
  applyOutline(objectParam(params, "outline"), *stroke);
  stroke->setStyle(styleOfKind(params, "style_id", target.palette, true));
  const bool autoGroup = boolean(params, "auto_group");
  const int fill       = shapeFillStyle(params, target.palette, autoGroup);
  const int strokeId   = stroke->getId();
  TVectorImageP candidate(target.original->cloneImage());
  const int index = appendShape(candidate, stroke.release(), autoGroup, fill);
  VectorBase::PlanRequest request;
  request.strokesAdded = 1;
  request.touchedIds.insert(strokeId);
  request.roleRequestedIds.insert(strokeId);
  const Committed committed =
      commit(context, document, target, candidate, request);
  const TStroke& added = *committed.canonical.image->getStroke(index);
  auto result          = writeResult(target, committed);
  result.insert("stroke_index", index);
  result.insert("native_id", strokeId);
  result.insert("control_point_count", added.getControlPointCount());
  result.insert("pivot", pointJson(pivot));
  result.insert("start_point", pointJson(TPointD(added.getControlPoint(0))));
  result.insert("closed", added.isSelfLoop());
  result.insert("winding", winding);
  result.insert("group_first_index",
                autoGroup ? QJsonValue(index) : QJsonValue());
  result.insert(
      "filled_region_id",
      filledRegionHandle(document, target, committed, strokeId, fill));
  return result;
}

// ---- vector.stroke.edit ---------------------------------------------------

// What one structural edit did to the strokes it read: the native ids it
// consumed and the ids standing for them now, and how stroke data travelled.
// An end point of a smooth join: it and the other end move to one joint.
struct EndMove final {
  QString stroke;
  int previousIndex = 0;
  QString end;
  TPointD from;
};

struct StrokeChange final {
  std::vector<int> sourceIds;
  std::vector<int> resultIds;
  int added   = 0;
  int removed = 0;
  QString opacity;
  QString width;
  QString outlineFrom = "source";
  QJsonValue endpointMovedBy;
  std::vector<EndMove> endMoves;
  /// The control point of the joined stroke where the two ends now meet.
  int jointPoint = -1;
};

void requireOperationFields(const QJsonObject& params,
                            const QString& operation) {
  const QHash<QString, QStringList> fields{
      {"split", {"index", "positions"}},
      {"join", {"first", "second", "smooth", "keep_properties_of"}},
      {"close", {"index"}},
      {"reverse", {"index"}}};
  for (const char* key : {"index", "positions", "first", "second", "smooth",
                          "keep_properties_of"})
    if (params.contains(key) != fields[operation].contains(key))
      refuse("invalid_params",
             operation + " takes exactly " + fields[operation].join(", "),
             "operation_fields");
}

// The native parameter ranges of the pieces a split at normalized arc
// positions keeps.
std::vector<DoublePair> splitRanges(const TStroke& stroke,
                                    const QJsonArray& positions) {
  const double length = stroke.getLength();
  std::vector<double> parameters{0.0};
  double previous = 0.0;
  for (const QJsonValue& value : positions) {
    const double position = value.toDouble(-1.0);
    if (!value.isDouble() || !(position > previous) || !(position < 1.0))
      refuse("invalid_params",
             "Split positions must increase strictly inside (0, 1)",
             "positions_order");
    previous = position;
    parameters.push_back(stroke.getParameterAtLength(position * length));
  }
  parameters.push_back(1.0);
  std::vector<DoublePair> ranges;
  for (size_t index = 1; index < parameters.size(); ++index) {
    const double from = parameters[index - 1], to = parameters[index];
    if (!(to > from) || !(stroke.getLength(from, to) > 0.0))
      refuse("invalid_params", "A split position gives a piece without length",
             "zero_length_piece");
    ranges.emplace_back(from, to);
  }
  return ranges;
}

StrokeChange splitStroke(TVectorImage& image, const QJsonObject& params) {
  const int index       = strokeIndex(params, "index", image);
  const TStroke& source = *image.getStroke(index);
  const auto ranges =
      splitRanges(source, array(params, "positions", 1, kMaxSplitPositions));
  StrokeChange change;
  change.sourceIds  = {source.getId()};
  change.opacity    = source.getOpacityProfile().empty() ? "kept" : "sliced";
  change.width      = "sliced";
  const UINT before = image.getStrokeCount();
  try {
    image.validateStrokeSplit(index, ranges);
  } catch (const std::exception& error) {
    refuse("unsupported_geometry",
           QString("The native split refused: ") + error.what(),
           "native_split_refused");
  }
  image.splitStroke(index, ranges);
  const int pieces = static_cast<int>(image.getStrokeCount() - before) + 1;
  // The first piece keeps the source's id, so the plan finds the regions it
  // still bounds; ids are per process and never saved.
  image.getStroke(index)->setId(change.sourceIds.front());
  for (int piece = 0; piece < pieces; ++piece)
    change.resultIds.push_back(image.getStroke(index + piece)->getId());
  change.added = pieces - 1;
  return change;
}

struct StrokeEnd final {
  int index = 0;
  int point = 0;
};

StrokeEnd strokeEnd(const QJsonObject& params, const QString& key,
                    const TVectorImage& image) {
  const QJsonObject end = objectParam(params, key);
  keys(end, {"index", "end"});
  StrokeEnd result;
  result.index    = strokeIndex(end, "index", image);
  const bool last = choiceParam(end, "end", {"start", "end"}) == "end";
  result.point =
      last ? image.getStroke(result.index)->getControlPointCount() - 1 : 0;
  return result;
}

void requireJoinable(const TVectorImage& image, const StrokeEnd& first,
                     const StrokeEnd& second) {
  if (first.index == second.index)
    refuse("invalid_params",
           "Join two different strokes; close one stroke with operation close",
           "same_stroke");
  const TStroke& a = *image.getStroke(first.index);
  const TStroke& b = *image.getStroke(second.index);
  if (a.isSelfLoop() || b.isSelfLoop())
    refuse("unsupported_geometry", "A closed stroke has no free end to join",
           "closed_stroke");
  const bool grouped = image.getGroupDepth(first.index) > 0 ||
                       image.getGroupDepth(second.index) > 0;
  if (grouped && !image.sameGroup(first.index, second.index))
    throw Error("unsupported_grouping",
                "Only strokes of the same group can be joined",
                {{"reason", "cross_group_join"}});
  if (a.getControlPointCount() + b.getControlPointCount() + 1 > kMaxPoints)
    refuseBound("control_points_per_stroke",
                "The joined stroke would pass 1025 control points");
}

QString joinedOpacity(const TStroke& a, const TStroke& b) {
  if (!a.getOpacityProfile().empty() || !b.getOpacityProfile().empty())
    return "concatenated";
  return a.getOpacity() == b.getOpacity() ? "kept" : "folded_into_profile";
}

EndMove endMove(const char* stroke, const TVectorImage& image,
                const StrokeEnd& end) {
  EndMove move;
  move.stroke        = stroke;
  move.previousIndex = end.index;
  move.end           = end.point == 0 ? "start" : "end";
  move.from = TPointD(image.getStroke(end.index)->getControlPoint(end.point));
  return move;
}

// A smooth join moves both end points to one joint. Before it runs, note
// where each end stands and which control point of the joined stroke is the
// joint: native lists the lower stroke's other points, then the joint.
void noteEndMoves(StrokeChange& change, const TVectorImage& image,
                  const StrokeEnd& first, const StrokeEnd& second) {
  change.endMoves        = {endMove("first", image, first),
                            endMove("second", image, second)};
  const StrokeEnd& lower = first.index < second.index ? first : second;
  change.jointPoint = image.getStroke(lower.index)->getControlPointCount() - 1;
}

StrokeChange joinStrokes(TVectorImage& image, const QJsonObject& params) {
  const StrokeEnd first  = strokeEnd(params, "first", image);
  const StrokeEnd second = strokeEnd(params, "second", image);
  const QString keep =
      choiceParam(params, "keep_properties_of", {"first", "second"});
  requireJoinable(image, first, second);
  const bool smooth                     = boolean(params, "smooth");
  const StrokeEnd& kept                 = keep == "first" ? first : second;
  const StrokeEnd& other                = keep == "first" ? second : first;
  const TStroke& keptStroke             = *image.getStroke(kept.index);
  const TStroke::OutlineOptions outline = keptStroke.outlineOptions();
  StrokeChange change;
  change.sourceIds   = {keptStroke.getId(),
                        image.getStroke(other.index)->getId()};
  change.opacity     = joinedOpacity(*image.getStroke(first.index),
                                     *image.getStroke(second.index));
  change.width       = "concatenated";
  change.outlineFrom = keep;
  if (smooth) noteEndMoves(change, image, first, second);
  try {
    image.joinStroke(kept.index, other.index, kept.point, other.point, smooth);
  } catch (const std::exception& error) {
    refuse("unsupported_geometry",
           QString("The native join refused: ") + error.what(),
           "opacity_scalar");
  }
  // Native takes the style of its first argument and the outline of the
  // lower index; the kept stroke gives both (keep_properties_of).
  TStroke& joined = *image.getStroke(std::min(first.index, second.index));
  joined.outlineOptions().m_capStyle           = outline.m_capStyle;
  joined.outlineOptions().m_joinStyle          = outline.m_joinStyle;
  joined.outlineOptions().m_miterLower         = outline.m_miterLower;
  joined.outlineOptions().m_miterUpper         = outline.m_miterUpper;
  joined.outlineOptions().m_patternFrameOffset = outline.m_patternFrameOffset;
  joined.outlineOptions().m_patternFrameStep   = outline.m_patternFrameStep;
  joined.setId(change.sourceIds.front());
  change.resultIds = {change.sourceIds.front()};
  change.removed   = 1;
  return change;
}

StrokeChange closeStroke(TVectorImage& image, const QJsonObject& params) {
  const int index = strokeIndex(params, "index", image);
  TStroke& stroke = *image.getStroke(index);
  const int count = stroke.getControlPointCount();
  if (stroke.isSelfLoop())
    refuse("unsupported_geometry", "The stroke is already closed",
           "already_closed");
  if (count < 5)
    refuse("unsupported_geometry",
           "Closing needs a stroke of at least five control points",
           "too_few_points");
  if (count + 2 > kMaxPoints)
    refuseBound("control_points_per_stroke",
                "The closed stroke would pass 1025 control points");
  const std::unique_ptr<TStroke> previous(new TStroke(stroke));
  StrokeChange change;
  change.sourceIds = {stroke.getId()};
  change.resultIds = change.sourceIds;
  change.width     = "kept";
  try {
    image.joinStroke(index, index, count - 1, 0, false);
  } catch (const std::exception& error) {
    refuse("unsupported_geometry",
           QString("The native close refused: ") + error.what(),
           "opacity_scalar");
  }
  TStroke& closed = *image.getStroke(index);
  // Ends already together: native only marks the same stroke a loop, in
  // place, without a bridging chunk or a region update.
  if (closed.getControlPointCount() == count)
    image.notifyChangedStrokes(index, previous.get());
  closed.setId(change.sourceIds.front());
  const TThickPoint start = previous->getControlPoint(0);
  const TThickPoint end   = previous->getControlPoint(count - 1);
  change.endpointMovedBy  = std::max(
      tdistance(TPointD(start), TPointD(closed.getControlPoint(0))),
      tdistance(TPointD(end), TPointD(closed.getControlPoint(
                                  closed.getControlPointCount() - 1))));
  const bool same = closed.getOpacityProfile().empty() &&
                    previous->getOpacityProfile().empty() &&
                    closed.getOpacity() == previous->getOpacity();
  change.opacity  = same ? "kept" : "concatenated";
  return change;
}

StrokeChange reverseStroke(TVectorImage& image, const QJsonObject& params) {
  const int index = strokeIndex(params, "index", image);
  TStroke& stroke = *image.getStroke(index);
  const std::unique_ptr<TStroke> previous(new TStroke(stroke));
  StrokeChange change;
  change.sourceIds = {stroke.getId()};
  change.resultIds = change.sourceIds;
  change.width     = "reversed";
  change.opacity   = stroke.getOpacityProfile().empty() ? "kept" : "reversed";
  stroke.changeDirection();
  // Native colour transfer needs the original stroke and the reversed
  // direction, as for a reflected transform.
  image.notifyChangedStrokes(std::vector<int>{index},
                             std::vector<TStroke*>{previous.get()}, true);
  return change;
}

StrokeChange applyStrokeEdit(TVectorImage& image, const QString& operation,
                             const QJsonObject& params) {
  if (operation == "split") return splitStroke(image, params);
  if (operation == "join") return joinStrokes(image, params);
  if (operation == "close") return closeStroke(image, params);
  return reverseStroke(image, params);
}

std::map<int, int> indicesById(const TVectorImage& image) {
  std::map<int, int> result;
  for (UINT index = 0; index < image.getStrokeCount(); ++index)
    result[image.getStroke(index)->getId()] = static_cast<int>(index);
  return result;
}

// The strokes the edit asked for, and among its results those that keep a
// role of a source: a piece that becomes Colour Art is a role shift.
VectorBase::PlanRequest strokeEditRequest(const TVectorImage& before,
                                          const TVectorImage& after,
                                          const StrokeChange& change) {
  VectorBase::PlanRequest request;
  request.strokesAdded   = change.added;
  request.strokesRemoved = change.removed;
  request.strokesChanged = 1;
  request.touchedIds.insert(change.sourceIds.begin(), change.sourceIds.end());
  request.touchedIds.insert(change.resultIds.begin(), change.resultIds.end());
  const DrawingRoles rolesBefore = drawingRoles(before);
  const DrawingRoles rolesAfter  = drawingRoles(after);
  const auto beforeIndex = indicesById(before), afterIndex = indicesById(after);
  std::set<int> sourceRoles;
  for (int id : change.sourceIds)
    sourceRoles.insert(rolesBefore.byStroke[beforeIndex.at(id)]);
  for (int id : change.resultIds)
    if (sourceRoles.count(rolesAfter.byStroke[afterIndex.at(id)]))
      request.roleRequestedIds.insert(id);
  return request;
}

QJsonArray indexMap(const TVectorImage& before, const TVectorImage& after,
                    const StrokeChange& change) {
  const auto afterIndex = indicesById(after);
  const int merged      = afterIndex.at(change.resultIds.front());
  QJsonArray result;
  for (UINT index = 0; index < before.getStrokeCount(); ++index) {
    const int id     = before.getStroke(index)->getId();
    const auto found = afterIndex.find(id);
    const bool consumed =
        std::count(change.sourceIds.begin(), change.sourceIds.end(), id) > 0;
    QJsonValue now;
    if (found != afterIndex.end())
      now = found->second;
    else if (consumed)
      now = merged;
    result.append(QJsonObject{{"previous_index", static_cast<int>(index)},
                              {"index", now}});
  }
  return result;
}

// Where the ends of a smooth join meet in the committed stroke.
TPointD jointOf(const StrokeChange& change, const TStroke& joined) {
  return TPointD(joined.getControlPoint(change.jointPoint));
}

QJsonObject movedEndRow(const EndMove& move, const TPointD& joint) {
  return {{"stroke", move.stroke},  {"previous_index", move.previousIndex},
          {"end", move.end},        {"from", pointJson(move.from)},
          {"to", pointJson(joint)}, {"moved_by", tdistance(move.from, joint)}};
}

// One row for each end point a smooth join moved to the joint.
QJsonArray movedEndPoints(const StrokeChange& change, const TPointD& joint) {
  QJsonArray rows;
  for (const EndMove& move : change.endMoves)
    rows.append(movedEndRow(move, joint));
  return rows;
}

// How far close moved its end points, or the farthest a smooth join did.
QJsonValue endpointMovedBy(const StrokeChange& change, const TPointD& joint) {
  if (change.endMoves.empty()) return change.endpointMovedBy;
  double farthest = 0.0;
  for (const EndMove& move : change.endMoves)
    farthest = std::max(farthest, tdistance(move.from, joint));
  return farthest;
}

QJsonObject editStroke(Context& context, Document& document,
                       const QJsonObject& params) {
  const GeometryTarget target = geometryTarget(document, params);
  const QString operation =
      choiceParam(params, "operation", {"split", "join", "close", "reverse"});
  requireOperationFields(params, operation);
  TVectorImageP candidate(target.original->cloneImage());
  candidate->findRegions();
  const StrokeChange change = applyStrokeEdit(*candidate, operation, params);
  candidate->findRegions();
  const auto request = strokeEditRequest(*target.original, *candidate, change);
  const Committed committed =
      commit(context, document, target, candidate, request);
  const TVectorImageP image = committed.canonical.image;
  const auto afterIndex     = indicesById(*image);
  QJsonArray resultIndices;
  for (int id : change.resultIds) resultIndices.append(afterIndex.at(id));
  const TPointD joint =
      change.endMoves.empty()
          ? TPointD()
          : jointOf(change,
                    *image->getStroke(afterIndex.at(change.resultIds.front())));
  auto result = writeResult(target, committed);
  result.insert("result_indices", resultIndices);
  result.insert("index_map", indexMap(*target.original, *image, change));
  result.insert("group_first_index",
                groupFirstIndex(image, afterIndex.at(change.resultIds[0])));
  result.insert("opacity", change.opacity);
  result.insert("width", change.width);
  result.insert("outline_from", change.outlineFrom);
  result.insert("endpoint_moved_by", endpointMovedBy(change, joint));
  result.insert("moved_end_points", movedEndPoints(change, joint));
  return result;
}

// ---- Catalog ----------------------------------------------------------------

QJsonObject numberSchema(double minimum, double maximum) {
  return {{"type", "number"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject objectSchema(const QJsonObject& properties,
                         const QJsonArray& required) {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", properties},
          {"required", required}};
}

QJsonObject geometryTargetProperties() {
  auto properties = target();
  properties.insert("sharing", choice({"all_exposures"}));
  const auto consequences =
      consequenceInputProperties(VectorBase::vectorLossKinds());
  for (auto it = consequences.begin(); it != consequences.end(); ++it)
    properties.insert(it.key(), it.value());
  return properties;
}

QJsonObject shapeSchema() {
  const auto coordinate = numberSchema(-kMaxCoordinate, kMaxCoordinate);
  const auto size       = numberSchema(kMinShapeDimension, kMaxCoordinate);
  return objectSchema(
      {{"kind", choice({"rectangle", "ellipse", "polygon"})},
       {"center",
        objectSchema({{"x", coordinate}, {"y", coordinate}}, {"x", "y"})},
       {"width", numberSchema(kMinShapeDimension, kMaxShapeExtent)},
       {"height", numberSchema(kMinShapeDimension, kMaxShapeExtent)},
       {"radius_x", size},
       {"radius_y", size},
       {"radius", size},
       {"sides", range(3, 64)},
       {"rotation_degrees", numberSchema(-360, 360)}},
      {"kind", "center", "rotation_degrees"});
}

void shapeCatalog(QJsonArray& tools) {
  auto properties = geometryTargetProperties();
  properties.insert("shape", shapeSchema());
  properties.insert("role", choice({"line_art", "colour_art"}));
  properties.insert("radius", numberSchema(0, kMaxThickness));
  properties.insert("style_id", range(0, kMaxStyles - 1));
  properties.insert("outline", outlineSchema());
  properties.insert("winding", choice({"counterclockwise", "clockwise"}));
  properties.insert("auto_group", typed("boolean"));
  properties.insert(
      "fill_style_id",
      QJsonObject{{"oneOf", QJsonArray{range(0, kMaxStyles - 1),
                                       QJsonObject{{"type", "null"}}}}});
  tools.append(operation(
      "vector.shape.add",
      "Add a rectangle, ellipse or regular polygon as a native stroke. It is "
      "one closed quadratic stroke built like the Geometric tool's: pivot at "
      "the center, explicit rotation, winding, cap, join, style and art role "
      "(Colour Art radius 0, Line Art at least 0.05), with optional native "
      "auto group and auto fill (fill_style_id needs auto_group). The stroke "
      "is appended on top; consequences for existing regions come back as a "
      "plan, previewed with dry_run and accepted with plan_digest and "
      "accept_losses",
      properties,
      {"document_id", "level_id", "drawing_id", "sharing", "shape", "role",
       "radius", "style_id", "outline", "winding", "auto_group",
       "fill_style_id"},
      true));
}

void strokeEditCatalog(QJsonArray& tools) {
  auto properties = geometryTargetProperties();
  const auto end  = objectSchema(
      {{"index", range(0, kMaxStrokes - 1)}, {"end", choice({"start", "end"})}},
      {"index", "end"});
  properties.insert("operation", choice({"split", "join", "close", "reverse"}));
  properties.insert("index", range(0, kMaxStrokes - 1));
  properties.insert("positions",
                    boundedArray(numberSchema(0, 1), 1, kMaxSplitPositions));
  properties.insert("first", end);
  properties.insert("second", end);
  properties.insert("smooth", typed("boolean"));
  properties.insert("keep_properties_of", choice({"first", "second"}));
  tools.append(operation(
      "vector.stroke.edit",
      "Split, join, close or reverse vector strokes. One operation per call: "
      "split a stroke at up to 64 normalized arc positions (index, "
      "positions), join two stroke ends (first, second, smooth, "
      "keep_properties_of), close an open stroke on itself or reverse it "
      "(index). Group, style, outline, width and opacity follow the native "
      "rules, which the result states with a full index_map; fills are "
      "carried by native colour transfer and any region change comes back "
      "as a plan. A plain join (smooth false) keeps both end points and "
      "bridges them. A smooth join (smooth true, the editor's Tape tool "
      "with Smooth on) moves both end points to one joint and rounds the "
      "corner there; moved_end_points names each moved end with its "
      "previous and new drawing-native position, a dry run too, and "
      "endpoint_moved_by gives the farthest move. Amendment note to AM-VG-1: "
      "smooth true was refused while the native smooth join changed nothing; "
      "that join works now, so smooth true is accepted",
      properties,
      {"document_id", "level_id", "drawing_id", "sharing", "operation"}, true));
}

}  // namespace

QJsonObject outlineSchema() {
  const auto miter = numberSchema(0, kMaxMiter);
  return objectSchema({{"cap", choice(capNames())},
                       {"join", choice(joinNames())},
                       {"miter_lower", miter},
                       {"miter_upper", miter}},
                      {"cap", "join", "miter_lower", "miter_upper"});
}

void applyOutline(const QJsonObject& outline, TStroke& stroke) {
  keys(outline, {"cap", "join", "miter_lower", "miter_upper"});
  const int cap = capNames().indexOf(choiceParam(outline, "cap", capNames()));
  const int join =
      joinNames().indexOf(choiceParam(outline, "join", joinNames()));
  TStroke::OutlineOptions& options = stroke.outlineOptions();
  options.m_capStyle               = static_cast<UCHAR>(cap);
  options.m_joinStyle              = static_cast<UCHAR>(join);
  options.m_miterLower = number(outline, "miter_lower", 0.0, kMaxMiter);
  options.m_miterUpper = number(outline, "miter_upper", 0.0, kMaxMiter);
}

QJsonObject outlineJson(const TStroke& stroke) {
  const TStroke::OutlineOptions& options = stroke.outlineOptions();
  return {{"cap", capNames().value(options.m_capStyle, "unknown")},
          {"join", joinNames().value(options.m_joinStyle, "unknown")},
          {"miter_lower", options.m_miterLower},
          {"miter_upper", options.m_miterUpper}};
}

void vectorGeometryCatalog(QJsonArray& tools) {
  shapeCatalog(tools);
  strokeEditCatalog(tools);
}

void addVectorGeometryHandlers(DrawingHandlers& handlers) {
  handlers.insert(
      {{"vector.shape.add", addShape}, {"vector.stroke.edit", editStroke}});
}

}  // namespace DrawingCommon
}  // namespace GroundzeroAutomation
