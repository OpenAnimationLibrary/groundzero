#include "automation_drawing_common.h"

#include "tgeometry.h"
#include "tpalette.h"
#include "tregion.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/toonzscene.h"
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

bool verifyVectorTransform(const TVectorImageP& before,
                           const TVectorImageP& after, const TAffine& affine,
                           double thicknessScale) {
  if (before->getStrokeCount() != after->getStrokeCount())
    throw Error("native_error", "Native transform changed the stroke count");
  bool changed = false;
  for (UINT index = 0; index < before->getStrokeCount(); ++index) {
    if (before->getGroupDepth(index) != after->getGroupDepth(index))
      throw Error("native_error", "Native transform changed a stroke group");
    changed |=
        verifyStrokeTransform(*before->getStroke(index),
                              *after->getStroke(index), affine, thicknessScale);
  }
  return changed;
}

QJsonObject transformVector(Context& context, Document& document,
                            const QJsonObject& params) {
  sharing(params);
  if (requiredString(params, "coordinate_space") != "drawing_native")
    invalid("Vector transforms use drawing_native coordinates");
  const QString mode = requiredString(params, "thickness_mode");
  if (mode != "preserve" && mode != "scale_geometric_mean")
    invalid("Unsupported vector thickness_mode");
  const TAffine affine = vectorAffine(params);
  const double thicknessScale =
      mode == "preserve" ? 1.0 : std::sqrt(std::abs(affine.det()));
  auto* level         = simpleLevel(document, params);
  const auto frame    = frameId(params);
  const auto original = vectorFor(level, frame);
  for (UINT index = 0; index < original->getStrokeCount(); ++index) {
    validateNativeStroke(*original->getStroke(index), paletteFor(level));
    preflightStrokeTransform(*original->getStroke(index), affine,
                             thicknessScale);
  }
  requireAssetGrowth(*document.scene, 0);
  TVectorImageP vector(original->cloneImage());
  vector->findRegions();
  const QJsonArray topology = vectorTopology(vector, affine);
  vector->transform(affine, mode == "scale_geometric_mean");
  rebuildReflectedRegions(original, vector, affine);
  if (vectorTopology(vector, TAffine()) != topology)
    throw Error("native_error", "Native transform changed painted topology");
  const bool changed =
      verifyVectorTransform(original, vector, affine, thicknessScale);
  if (changed) publish(context, level, frame, vector);
  return {{"stroke_count", static_cast<int>(vector->getStrokeCount())},
          {"geometry_indices_invalidated", changed},
          {"sharing", "all_exposures"},
          {"thickness_mode", mode},
          {"changed", changed}};
}

}  // namespace

void vectorTransformCatalog(QJsonArray& tools) {
  auto properties = target();
  properties.insert("coordinate_space", choice({"drawing_native"}));
  properties.insert("sharing", choice({"all_exposures"}));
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
  tools.append(operation(
      "vector.transform",
      "Transform the whole drawing: x'=a11*x+a12*y+a13, "
      "y'=a21*x+a22*y+a23. Require abs(det)>=0.001; preserve native radii "
      "or scale them by sqrt(abs(det)). Retain stroke IDs and painted "
      "topology; "
      "admit at most 65536 region edges and native coordinate/radius bounds.",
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
