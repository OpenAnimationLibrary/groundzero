#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_hook.h"
#include "automation_vector_roles.h"

#include "tgeometry.h"
#include "tpalette.h"
#include "tregion.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshsimplelevel.h"

#include <QJsonDocument>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

namespace GroundzeroAutomation {
namespace DrawingCommon {

namespace {

TAffine vectorAffine(const QJsonObject& params) {
  if (!params.value("matrix").isObject()) invalid("matrix must be an object");
  const QJsonObject matrix = params.value("matrix").toObject();
  keys(matrix, {"a11", "a12", "a13", "a21", "a22", "a23"});
  const TAffine affine(number(matrix, "a11", -kMaxCoordinate, kMaxCoordinate),
                       number(matrix, "a12", -kMaxCoordinate, kMaxCoordinate),
                       number(matrix, "a13", -kMaxCoordinate, kMaxCoordinate),
                       number(matrix, "a21", -kMaxCoordinate, kMaxCoordinate),
                       number(matrix, "a22", -kMaxCoordinate, kMaxCoordinate),
                       number(matrix, "a23", -kMaxCoordinate, kMaxCoordinate));
  if (std::abs(affine.det()) < 0.001)
    throw Error("unsupported_transform",
                "Vector transforms require abs(determinant) >= 0.001");
  return affine;
}

TThickPoint transformedPoint(const TThickPoint& point, const TAffine& affine,
                             double thicknessScale) {
  validateNativePoint(point);
  const TThickPoint result(affine * TPointD(point.x, point.y),
                           point.thick * thicknessScale);
  validateNativePoint(result);
  return result;
}

void preflightStrokeTransform(const TStroke& stroke, const TAffine& affine,
                              double thicknessScale) {
  for (int index = 0; index < stroke.getControlPointCount(); ++index)
    transformedPoint(stroke.getControlPoint(index), affine, thicknessScale);
}

QString transformedEdge(const TEdge& edge, const TAffine& affine,
                        bool nativeIds) {
  const bool reflected = affine.det() < 0.0;
  const double first   = reflected ? edge.m_w1 : edge.m_w0;
  const double last    = reflected ? edge.m_w0 : edge.m_w1;
  QJsonArray signature{edge.getStyle()};
  if (edge.m_index >= 0) {
    signature.append(nativeIds ? edge.m_s->getId() : edge.m_index);
    signature.append(first);
    signature.append(last);
  } else {
    preflightStrokeTransform(*edge.m_s, affine, 1.0);
    signature.append("autoclose");
    signature.append(edge.m_s->getChunkCount());
    for (double parameter : {first, (first + last) * 0.5, last}) {
      const TPointD point = affine * edge.m_s->getPoint(parameter);
      signature.append(QJsonArray{point.x, point.y});
    }
  }
  return QString::fromUtf8(
      QJsonDocument(signature).toJson(QJsonDocument::Compact));
}

QJsonArray regionEdges(const TRegion& region, const TAffine& affine,
                       bool nativeIds) {
  QStringList edges;
  for (UINT index = 0; index < region.getEdgeCount(); ++index) {
    const TEdge* edge = region.getEdge(index);
    if (!edge || !edge->m_s)
      throw Error("unsupported_geometry", "A vector region has no native edge");
    edges.append(transformedEdge(*edge, affine, nativeIds));
  }
  if (edges.isEmpty())
    throw Error("unsupported_geometry",
                "A vector region has no native boundary");
  std::sort(edges.begin(), edges.end());
  return QJsonArray::fromStringList(edges);
}

}  // namespace

QJsonArray vectorTopology(const TVectorImageP& vector, const TAffine& affine,
                          bool nativeIds) {
  if (vector->getRegionCount() > kMaxTransformEdges)
    throw Error("resource_limit", "Vector transform has too many regions");
  std::vector<std::pair<TRegion*, QString>> pending;
  for (UINT index = 0; index < vector->getRegionCount(); ++index)
    pending.emplace_back(vector->getRegion(index), QString());
  QStringList result;
  qint64 edgeCount = 0;
  for (size_t index = 0; index < pending.size(); ++index) {
    const auto* region = pending[index].first;
    edgeCount += region->getEdgeCount();
    if (edgeCount > kMaxTransformEdges ||
        pending.size() + region->getSubregionCount() >
            size_t(kMaxTransformEdges))
      throw Error("resource_limit",
                  "Vector transform is limited to 65536 region edges");
    const int style  = region->getStyle();
    const auto edges = regionEdges(*region, affine, nativeIds);
    const QJsonObject record{
        {"parent", pending[index].second},
        {"style", style},
        {"children", static_cast<int>(region->getSubregionCount())},
        {"edges", edges}};
    result.append(QString::fromUtf8(
        QJsonDocument(record).toJson(QJsonDocument::Compact)));
    for (UINT child = 0; child < region->getSubregionCount(); ++child)
      pending.emplace_back(region->getSubregion(child),
                           edges.first().toString());
  }
  std::sort(result.begin(), result.end());
  return QJsonArray::fromStringList(result);
}

namespace {

void rebuildReflectedRegions(const TVectorImageP& before,
                             const TVectorImageP& after,
                             const TAffine& affine) {
  if (affine.det() >= 0.0) return;
  std::vector<int> indices;
  std::vector<std::unique_ptr<TStroke>> retained;
  std::vector<TStroke*> previous;
  for (UINT index = 0; index < before->getStrokeCount(); ++index) {
    indices.push_back(static_cast<int>(index));
    retained.emplace_back(std::make_unique<TStroke>(*before->getStroke(index)));
    previous.push_back(retained.back().get());
  }
  // Native color transfer needs original strokes and the reversed winding.
  // An empty previous-stroke list permits a whole-group shortcut that skips it.
  if (!indices.empty()) after->notifyChangedStrokes(indices, previous, true);
}

}  // namespace

bool verifyStrokeTransform(const TStroke& before, const TStroke& after,
                           const TAffine& affine, double thicknessScale) {
  if (before.getId() != after.getId() ||
      before.getStyle() != after.getStyle() ||
      before.isSelfLoop() != after.isSelfLoop() ||
      before.getControlPointCount() != after.getControlPointCount())
    throw Error("native_error", "Native transform changed stroke identity");
  bool changed = false;
  for (int index = 0; index < before.getControlPointCount(); ++index) {
    const auto original = before.getControlPoint(index);
    const auto actual   = after.getControlPoint(index);
    const auto expected = transformedPoint(original, affine, thicknessScale);
    validateNativePoint(actual);
    if (actual != expected)
      throw Error("native_error", "Native transform did not apply the matrix");
    changed |= actual != original;
  }
  return changed;
}

namespace {

// ---- Transform options (w5-vector slice VR) ------------------------------

struct CellRange final {
  int index;
  int first;
  int length;
};

struct TransformRequest final {
  TAffine image;
  TPointD pivot;
  QString space = "image";
  QString mode;
  double thicknessScale = 1.0;
  std::vector<int> subset{};
  bool duplicate = false;
  TFrameId destination;
  std::vector<CellRange> cells{};
  // Stage space: exposures of the transformed drawing placed elsewhere.
  int placementsDiffer = 0;
};

QJsonObject affineJson(const TAffine& affine) {
  return {{"a11", affine.a11}, {"a12", affine.a12}, {"a13", affine.a13},
          {"a21", affine.a21}, {"a22", affine.a22}, {"a23", affine.a23}};
}

// The placement of a column's drawing on the stage at a frame, read without
// creating stage objects: a missing column object sits on the table. Vector
// drawings take no DPI affine (dpiscale.cpp), so this maps drawing units to
// stage units.
TAffine stagePlacement(TXsheet& xsheet, int column, int frame) {
  TStageObjectTree* tree = xsheet.getStageObjectTree();
  if (TStageObject* object =
          tree->getStageObject(TStageObjectId::ColumnId(column), false))
    return object->getPlacement(frame);
  TStageObject* table = tree->getStageObject(TStageObjectId::TableId, false);
  return table ? table->getPlacement(frame) : TAffine();
}

bool showsDrawing(TXsheet& xsheet, int row, int column, TXshSimpleLevel* level,
                  const TFrameId& frame) {
  const TXshCell cell = xsheet.getCell(row, column);
  return cell.getSimpleLevel() == level && cell.getFrameId() == frame;
}

int differingPlacements(TXsheet& xsheet, TXshSimpleLevel* level,
                        const TFrameId& frame, const TAffine& placement) {
  int result = 0;
  for (int column = 0; column < xsheet.getColumnCount(); ++column) {
    TXshColumn* native = xsheet.getColumn(column);
    if (!native || !native->getLevelColumn()) continue;
    int first = 0, last = -1;
    native->getRange(first, last);
    for (int row = first; row <= last; ++row)
      if (showsDrawing(xsheet, row, column, level, frame) &&
          stagePlacement(xsheet, column, row) != placement)
        ++result;
  }
  return result;
}

// space stage: M acts on stage coordinates around the reference exposure's
// placement P, so the drawing takes P^-1 M P.
void stageSpace(TransformRequest& request, Document& document,
                const QJsonObject& params, TXshSimpleLevel* level,
                const TFrameId& frame) {
  request.space = params.value("space").toString("image");
  if (request.space != "image" && request.space != "stage")
    invalid("space must be image or stage");
  if ((request.space == "stage") != params.contains("stage_reference"))
    throw Error("invalid_params", "stage_reference goes with space stage",
                {{"reason", "stage_reference"}});
  if (request.space == "image") return;
  const QJsonObject reference = params.value("stage_reference").toObject();
  keys(reference, {"column_id", "frame"});
  TXshColumn* column = document.column(requiredString(reference, "column_id"));
  const int row      = integer(reference, "frame", 0, 999999);
  TXsheet& xsheet    = *document.scene->getXsheet();
  if (!showsDrawing(xsheet, row, column->getIndex(), level, frame))
    throw Error("invalid_params",
                "The stage reference cell does not show this drawing",
                {{"reason", "reference_not_showing_drawing"}});
  const TAffine placement = stagePlacement(xsheet, column->getIndex(), row);
  if (std::abs(placement.det()) < 1e-12)
    throw Error("unsupported_transform",
                "The reference placement is degenerate",
                {{"reason", "degenerate_placement"}});
  request.image = placement.inv() * request.image * placement;
  request.placementsDiffer =
      differingPlacements(xsheet, level, frame, placement);
}

bool lockedColumn(TXsheet& xsheet, TXshColumn* column) {
  TStageObject* object = xsheet.getStageObjectTree()->getStageObject(
      TStageObjectId::ColumnId(column->getIndex()), false);
  return column->isLocked() || (object && object->isLocked());
}

void readCellRanges(TransformRequest& request, Document& document,
                    TXshSimpleLevel* level, const TFrameId& source,
                    const QJsonObject& params) {
  TXsheet& xsheet = *document.scene->getXsheet();
  QJsonArray locked;
  for (const auto& value : array(params, "cells", 1, 64)) {
    const QJsonObject range = value.toObject();
    keys(range, {"column_id", "start_frame", "length"});
    const QString id   = requiredString(range, "column_id");
    TXshColumn* column = document.column(id);
    const CellRange cells{column->getIndex(),
                          integer(range, "start_frame", 0, 999999),
                          integer(range, "length", 1, 100000)};
    if (lockedColumn(xsheet, column)) locked.append(id);
    for (int row = cells.first; row < cells.first + cells.length; ++row)
      if (!showsDrawing(xsheet, row, cells.index, level, source))
        throw Error("invalid_params",
                    "Every cell of the ranges must show the source drawing",
                    {{"reason", "cells_not_source"},
                     {"column_id", id},
                     {"frame", row}});
    request.cells.push_back(cells);
  }
  if (!locked.isEmpty())
    throw Error("locked", "Unlock every target column before editing cells.",
                {{"column_ids", locked}});
}

// sharing duplicate_for_cells: the transform goes to a new drawing that the
// named cells show instead of the source.
void duplicateTarget(TransformRequest& request, Document& document,
                     TXshSimpleLevel* level, const TFrameId& source,
                     const QJsonObject& params) {
  const QString mode = requiredString(params, "sharing");
  request.duplicate  = mode == "duplicate_for_cells";
  if (!request.duplicate && mode != "all_exposures")
    invalid("sharing must be all_exposures or duplicate_for_cells");
  const bool extra =
      params.contains("cells") || params.contains("destination_drawing_id");
  if (request.duplicate != extra ||
      (request.duplicate && !(params.contains("cells") &&
                              params.contains("destination_drawing_id"))))
    throw Error("invalid_params",
                "duplicate_for_cells takes cells and destination_drawing_id; "
                "all_exposures takes neither",
                {{"reason", "sharing"}});
  if (!request.duplicate) return;
  request.destination = frameId(params, "destination_drawing_id");
  validateFrameNumber(level, request.destination);
  if (level->isFid(request.destination))
    throw Error("already_exists", "Destination drawing exists");
  if (level->getFrameCount() >= 4096)
    throw Error("resource_limit", "Level already has 4096 drawings");
  readCellRanges(request, document, level, source, params);
}

TPointD pivotPoint(const QJsonObject& params) {
  if (!params.contains("pivot")) return TPointD();
  const QJsonObject pivot = params.value("pivot").toObject();
  keys(pivot, {"x", "y"});
  return TPointD(number(pivot, "x", -kMaxCoordinate, kMaxCoordinate),
                 number(pivot, "y", -kMaxCoordinate, kMaxCoordinate));
}

TransformRequest transformRequest(Document& document, const QJsonObject& params,
                                  TXshSimpleLevel* level, const TFrameId& frame,
                                  int strokes) {
  if (requiredString(params, "coordinate_space") != "drawing_native")
    invalid("Vector transforms use drawing_native coordinates");
  TransformRequest request;
  request.mode = requiredString(params, "thickness_mode");
  if (request.mode != "preserve" && request.mode != "scale_geometric_mean")
    invalid("Unsupported vector thickness_mode");
  request.pivot = pivotPoint(params);
  request.image = TTranslation(request.pivot) * vectorAffine(params) *
                  TTranslation(-request.pivot);
  stageSpace(request, document, params, level, frame);
  request.thicknessScale = request.mode == "preserve"
                               ? 1.0
                               : std::sqrt(std::abs(request.image.det()));
  if (params.contains("stroke_indices") || params.contains("selection_id"))
    request.subset = strokeTargets(document, params, strokes);
  duplicateTarget(request, document, level, frame, params);
  return request;
}

bool transformsStroke(const TransformRequest& request, int index) {
  return request.subset.empty() ||
         std::binary_search(request.subset.begin(), request.subset.end(),
                            index);
}

// A subset moves its own strokes; native region upkeep follows the change
// (with the reversed winding of a reflection).
void transformSubset(const TVectorImageP& vector,
                     const TransformRequest& request) {
  std::vector<std::unique_ptr<TStroke>> retained;
  std::vector<TStroke*> previous;
  for (int index : request.subset) {
    TStroke* stroke = vector->getStroke(index);
    retained.emplace_back(std::make_unique<TStroke>(*stroke));
    previous.push_back(retained.back().get());
    stroke->transform(request.image, request.mode == "scale_geometric_mean");
  }
  vector->notifyChangedStrokes(request.subset, previous,
                               request.image.det() < 0.0);
}

bool verifyTransformed(const TVectorImageP& before, const TVectorImageP& after,
                       const TransformRequest& request) {
  if (before->getStrokeCount() != after->getStrokeCount())
    throw Error("native_error", "Native transform changed the stroke count");
  bool changed = false;
  for (UINT index = 0; index < before->getStrokeCount(); ++index) {
    if (before->getGroupDepth(index) != after->getGroupDepth(index))
      throw Error("native_error", "Native transform changed a stroke group");
    const bool moved = transformsStroke(request, int(index));
    changed |= verifyStrokeTransform(
        *before->getStroke(index), *after->getStroke(index),
        moved ? request.image : TAffine(), moved ? request.thicknessScale : 1);
  }
  return changed;
}

TVectorImageP transformedCandidate(const TVectorImageP& original,
                                   const TransformRequest& request) {
  for (UINT index = 0; index < original->getStrokeCount(); ++index)
    if (transformsStroke(request, int(index)))
      preflightStrokeTransform(*original->getStroke(index), request.image,
                               request.thicknessScale);
  TVectorImageP vector(original->cloneImage());
  vector->findRegions();
  if (!request.subset.empty()) {
    transformSubset(vector, request);
    vector->findRegions();
    return vector;
  }
  // The whole drawing keeps its painted topology, as before options existed.
  const QJsonArray topology = vectorTopology(vector, request.image);
  vector->transform(request.image, request.mode == "scale_geometric_mean");
  rebuildReflectedRegions(original, vector, request.image);
  if (vectorTopology(vector, TAffine()) != topology)
    throw Error("native_error", "Native transform changed painted topology");
  return vector;
}

VectorBase::PlanRequest transformPlanRequest(const TVectorImage& image,
                                             const TransformRequest& request) {
  VectorBase::PlanRequest plan;
  for (UINT index = 0; index < image.getStrokeCount(); ++index)
    if (transformsStroke(request, static_cast<int>(index))) {
      ++plan.strokesChanged;
      plan.touchedIds.insert(image.getStroke(index)->getId());
    }
  return plan;
}

QJsonObject transformResult(const TransformRequest& request,
                            const TVectorImageP& image,
                            const VectorBase::VectorPlan& plan, bool changed,
                            bool dryRun) {
  QJsonObject result{
      {"stroke_count", static_cast<int>(image->getStrokeCount())},
      {"geometry_indices_invalidated", changed},
      {"sharing", request.duplicate ? "duplicate_for_cells" : "all_exposures"},
      {"thickness_mode", request.mode},
      {"changed", changed},
      {"dry_run", dryRun},
      {"pivot", QJsonObject{{"x", request.pivot.x}, {"y", request.pivot.y}}},
      {"space", request.space},
      {"image_matrix", affineJson(request.image)},
      {"content_digest", drawingContentDigest(TImageP(image.getPointer()))},
      {"topology_digest", changed ? plan.topologyAfter : plan.topologyBefore},
      {"plan", plan.plan.reported},
      {"plan_digest", plan.plan.digest}};
  if (request.space == "stage")
    result.insert("other_exposure_placements_differ", request.placementsDiffer);
  return result;
}

int repointCells(Document& document, TXshSimpleLevel* level,
                 const TransformRequest& request) {
  TXsheet& xsheet = *document.scene->getXsheet();
  int replaced    = 0;
  for (const CellRange& range : request.cells)
    for (int row = range.first; row < range.first + range.length; ++row) {
      xsheet.setCell(row, range.index, TXshCell(level, request.destination));
      ++replaced;
    }
  return replaced;
}

QJsonObject publishTransform(Context& context, Document& document,
                             TXshSimpleLevel* level, const TFrameId& source,
                             const TransformRequest& request,
                             const VectorBase::CanonicalVector& canonical) {
  const TFrameId target = request.duplicate ? request.destination : source;
  publish(context, level, target, canonical);
  if (!request.duplicate) return {};
  return {{"duplicated_drawing_id", frameJson(request.destination)},
          {"source_hook_keys_not_copied", automationHookKeys(*level, source)},
          {"cells_replaced", repointCells(document, level, request)}};
}

QJsonObject transformVector(Context& context, Document& document,
                            const QJsonObject& params) {
  const auto consequences =
      consequenceRequest(params, VectorBase::vectorLossKinds());
  auto* level         = simpleLevel(document, params);
  const auto frame    = frameId(params);
  const auto original = vectorFor(level, frame);
  const auto request  = transformRequest(document, params, level, frame,
                                         int(original->getStrokeCount()));
  for (UINT index = 0; index < original->getStrokeCount(); ++index)
    validateNativeStroke(*original->getStroke(index), paletteFor(level));
  if (!request.subset.empty())
    requireFlatTargets(groupStructure(original), request.subset);
  if (!request.duplicate)
    requireWritableDrawing(level, frame, requiredString(params, "level_id"));
  requireAssetGrowth(*document.scene,
                     request.duplicate
                         ? automationImageBytes(TImageP(original.getPointer()))
                         : 0,
                     request.duplicate ? 1 : 0);
  const TVectorImageP vector = transformedCandidate(original, request);
  const bool changed         = verifyTransformed(original, vector, request);
  if (!changed && !request.duplicate) {
    const auto plan = VectorBase::vectorPlan(*original, *original, {});
    return transformResult(request, original, plan, false, consequences.dryRun);
  }
  const auto canonical = VectorBase::canonicalVector(
      context, vector, paletteFor(level),
      request.duplicate ? request.destination : frame);
  const auto plan = VectorBase::vectorPlan(
      *original, *canonical.image, transformPlanRequest(*original, request));
  if (consequences.dryRun)
    return transformResult(request, original, plan, false, true);
  if (!request.subset.empty()) requireAcceptedPlan(plan.plan, consequences);
  const QJsonObject duplicated =
      publishTransform(context, document, level, frame, request, canonical);
  auto result = transformResult(request, canonical.image, plan, true, false);
  for (auto it = duplicated.begin(); it != duplicated.end(); ++it)
    result.insert(it.key(), it.value());
  return result;
}

}  // namespace

void vectorTransformCatalog(QJsonArray& tools) {
  auto properties = target();
  properties.insert("coordinate_space", choice({"drawing_native"}));
  properties.insert("sharing",
                    choice({"all_exposures", "duplicate_for_cells"}));
  properties.insert("thickness_mode",
                    choice({"preserve", "scale_geometric_mean"}));
  const QJsonObject coefficient{{"type", "number"},
                                {"minimum", -kMaxCoordinate},
                                {"maximum", kMaxCoordinate}};
  QJsonObject fields;
  const QJsonArray names{"a11", "a12", "a13", "a21", "a22", "a23"};
  for (const auto& name : names) fields.insert(name.toString(), coefficient);
  properties.insert("matrix", QJsonObject{{"type", "object"},
                                          {"additionalProperties", false},
                                          {"properties", fields},
                                          {"required", names}});
  const QJsonObject handle{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  properties.insert("pivot",
                    QJsonObject{{"type", "object"},
                                {"additionalProperties", false},
                                {"properties", QJsonObject{{"x", coefficient},
                                                           {"y", coefficient}}},
                                {"required", QJsonArray{"x", "y"}}});
  properties.insert("space", choice({"image", "stage"}));
  properties.insert(
      "stage_reference",
      QJsonObject{{"type", "object"},
                  {"additionalProperties", false},
                  {"properties", QJsonObject{{"column_id", handle},
                                             {"frame", range(0, 999999)}}},
                  {"required", QJsonArray{"column_id", "frame"}}});
  properties.insert("stroke_indices",
                    boundedArray(range(0, kMaxStrokes - 1), 1, 128));
  properties.insert("selection_id", handle);
  const QJsonObject cellRange{
      {"type", "object"},
      {"additionalProperties", false},
      {"properties", QJsonObject{{"column_id", handle},
                                 {"start_frame", range(0, 999999)},
                                 {"length", range(1, 100000)}}},
      {"required", QJsonArray{"column_id", "start_frame", "length"}}};
  properties.insert("cells", boundedArray(cellRange, 1, 64));
  properties.insert("destination_drawing_id", drawingIdentity(kMaxVectorFrame));
  const auto consequences =
      consequenceInputProperties(VectorBase::vectorLossKinds());
  for (auto it = consequences.begin(); it != consequences.end(); ++it)
    properties.insert(it.key(), it.value());
  tools.append(operation(
      "vector.transform",
      "Transform a vector drawing: x'=a11*x+a12*y+a13, y'=a21*x+a22*y+a23, "
      "about pivot (x'=A(x-p)+p+t, default origin), in image space or in "
      "stage space around the placement P of stage_reference {column_id, "
      "frame} (the drawing takes P^-1 M P; other_exposure_placements_differ "
      "counts its exposures placed elsewhere). Require abs(det)>=0.001; "
      "preserve native radii or scale them by sqrt(abs(det)). The whole "
      "drawing keeps stroke IDs and painted topology; stroke_indices or "
      "selection_id transform a subset of root or flat-group strokes, whose "
      "region changes come back as a plan (dry_run, plan_digest, "
      "accept_losses). sharing duplicate_for_cells transforms a new drawing "
      "destination_drawing_id instead and points the listed cells, which "
      "must show the source, at it in the same revision.",
      properties,
      {"document_id", "level_id", "drawing_id", "coordinate_space", "sharing",
       "matrix", "thickness_mode"},
      true));
}

void addVectorTransformHandlers(DrawingHandlers& handlers) {
  handlers.insert({{"vector.transform", transformVector}});
}

}  // namespace DrawingCommon
}  // namespace GroundzeroAutomation
