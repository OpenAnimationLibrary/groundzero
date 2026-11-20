#include "automation_brush.h"
#include "automation_brush_engine.h"
#include "automation_drawing.h"
#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_vector_regions.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "tregion.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"
#include "tools/artlayer.h"
#include "tools/brushpaintmode.h"
#include "tools/vectorbrushbuilder.h"

#include <QCryptographicHash>
#include <QJsonDocument>

#include <algorithm>
#include <cmath>
#include <map>

namespace GroundzeroAutomation {
using namespace DrawingCommon;
namespace {

using BrushEngine::Gesture;

constexpr int kMaxControlPoints = 32768;

//-----------------------------------------------------------------------------
// Schemas

QJsonObject numberRange(double minimum, double maximum) {
  return {{"type", "number"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject strictObject(const QJsonObject& properties,
                         const QStringList& required) {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", properties},
          {"required", QJsonArray::fromStringList(required)}};
}

QJsonObject minMax(double minimum, double maximum) {
  return strictObject({{"min", numberRange(minimum, maximum)},
                       {"max", numberRange(minimum, maximum)}},
                      {"min", "max"});
}

QJsonObject fittingSchema() {
  return strictObject({{"pixel_size", numberRange(0.05, 64)}}, {"pixel_size"});
}

QJsonObject sampleSchema(bool pressure, bool tilt) {
  QJsonObject properties{{"x", numberRange(-kMaxCoordinate, kMaxCoordinate)},
                         {"y", numberRange(-kMaxCoordinate, kMaxCoordinate)},
                         {"t_ms", numberRange(0, 600000)}};
  if (pressure) properties.insert("pressure", numberRange(0, 1));
  if (tilt) {
    properties.insert("tilt_x", numberRange(-1, 1));
    properties.insert("tilt_y", numberRange(-1, 1));
  }
  return strictObject(properties, {"x", "y", "t_ms"});
}

QJsonObject samplesSchema(bool pressure, bool tilt) {
  return boundedArray(sampleSchema(pressure, tilt), 1,
                      BrushEngine::kMaxSamples);
}

// The vector engine's fields; brush.stroke.range takes the same object.
QJsonObject vectorBrushSchema() {
  QJsonObject properties{
      {"engine", choice({"vector"})},
      {"coordinate_space", choice({"drawing_native"})},
      {"style_id", range(1, kMaxStyles - 1)},
      {"size", minMax(0, 1000)},
      {"accuracy", numberRange(1, 100)},
      {"smooth", numberRange(0, 50)},
      {"pressure_sensitivity", typed("boolean")},
      {"break_sharp_angles", typed("boolean")},
      {"fluid_width", range(0, 100)},
      {"cap", choice({"butt", "round", "projecting"})},
      {"join", choice({"miter", "round", "bevel"})},
      {"miter_limit", range(0, 100)},
      {"paint_mode", choice({"normal", "paint_fills", "paint_behind"})},
      {"draw_order", choice({"over_all", "under_all", "palette_order"})},
      {"auto_close", typed("boolean")},
      {"auto_fill", typed("boolean")},
      {"auto_group", typed("boolean")},
      {"art_layer", choice({"off", "line_art", "colour_art"})},
      {"fitting", fittingSchema()},
      {"geometry_policy", choice({"native_pli_roundtrip"})}};
  QStringList required = properties.keys();
  return strictObject(properties, required);
}

QJsonObject brushSchema() {
  return {{"oneOf", QJsonArray{vectorBrushSchema()}}};
}

QJsonObject assistanceSchema() {
  return {{"oneOf",
           QJsonArray{strictObject({{"mode", choice({"off"})}}, {"mode"})}}};
}

QJsonObject strokeProperties() {
  QJsonObject properties = target();
  properties.insert("sharing", choice({"all_exposures"}));
  properties.insert("brush", brushSchema());
  properties.insert("samples", samplesSchema(true, false));
  properties.insert("pressure_input", choice({"none", "samples"}));
  properties.insert("assistance", assistanceSchema());
  properties.insert(
      "expected_revision",
      QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 80}});
  return properties;
}

//-----------------------------------------------------------------------------
// Digests and results

QString sha256(const QByteArray& bytes) {
  return "sha256:" + QString::fromLatin1(QCryptographicHash::hash(
                                             bytes, QCryptographicHash::Sha256)
                                             .toHex());
}

QString jsonDigest(const QJsonObject& object) {
  return sha256(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

// The request without its document, revision and operation: equal for the
// same gesture and settings on any document.
QString inputsDigest(QJsonObject params) {
  for (const char* key : {"document_id", "expected_revision", "operation_id"})
    params.remove(key);
  return jsonDigest(params);
}

QJsonObject offAssistance() {
  return {{"mode", "off"}, {"multiplier", 1}, {"fingerprint", QJsonValue()}};
}

//-----------------------------------------------------------------------------
// Gesture input

void requirePressureInput(const QJsonObject& sample, bool pressure, int index) {
  if (sample.contains("pressure") != pressure)
    throw Error("invalid_params",
                pressure ? "pressure_input samples needs pressure on every "
                           "sample"
                         : "pressure_input none takes no pressure",
                {{"reason", "pressure_input"}, {"sample", index}});
  if (sample.contains("tilt_x") || sample.contains("tilt_y"))
    throw Error("invalid_params",
                "Tilt is accepted only by the full-colour MyPaint engine, "
                "which this worker does not admit yet",
                {{"reason", "tilt_ignored"}, {"sample", index}});
}

// The samples of a gesture in drawing coordinates; times never decrease.
Gesture parseGesture(const QJsonArray& values, const QString& pressureInput) {
  const bool pressure = pressureInput == "samples";
  Gesture gesture;
  gesture.hasPressure = pressure;
  double last         = 0.0;
  for (int index = 0; index < values.size(); ++index) {
    const QJsonObject sample = values.at(index).toObject();
    requirePressureInput(sample, pressure, index);
    BrushEngine::Sample parsed;
    parsed.position =
        TPointD(sample.value("x").toDouble(), sample.value("y").toDouble());
    parsed.tMs      = sample.value("t_ms").toDouble();
    parsed.pressure = sample.value("pressure").toDouble(1.0);
    if (index > 0 && parsed.tMs < last)
      throw Error("invalid_params", "Sample times must not decrease",
                  {{"reason", "decreasing_time"}, {"sample", index}});
    last = parsed.tMs;
    gesture.samples.push_back(parsed);
  }
  return gesture;
}

// Points the segmentation step will make, estimated from the path length
// before any engine runs.
void preflightPoints(const Gesture& gesture, double step, int multiplier) {
  double length = 0.0;
  for (size_t i = 1; i < gesture.samples.size(); ++i)
    length +=
        tdistance(gesture.samples[i].position, gesture.samples[i - 1].position);
  const double estimate =
      (length / step + double(gesture.samples.size())) * multiplier;
  if (estimate > BrushEngine::kMaxGeneratedPoints)
    throw Error("resource_limit",
                "The gesture would generate more than 262144 points at this "
                "pixel size; nothing changed.",
                {{"bound", "generated_points"},
                 {"estimate", std::ceil(estimate)},
                 {"limit", BrushEngine::kMaxGeneratedPoints}});
}

BrushEngine::Assistance assistance(const QJsonObject& params) {
  if (params.value("assistance").toObject().value("mode").toString() != "off")
    invalid("assistance mode must be off");
  return {};
}

//-----------------------------------------------------------------------------
// Vector engine

int indexOf(const QString& value, const QStringList& names) {
  const int index = names.indexOf(value);
  if (index < 0) invalid("Unknown option value: " + value);
  return index;
}

void requireVectorStyle(TPalette* palette, int styleId, int paintMode) {
  if (styleId >= palette->getStyleCount() || !palette->getStyle(styleId))
    throw Error("unsupported_style", "The palette style does not exist",
                {{"style_id", styleId}});
  const TColorStyle* style = palette->getStyle(styleId);
  if (paintMode == BrushPaintMode::MODE_NORMAL ? !style->isStrokeStyle()
                                               : !style->isRegionStyle())
    throw Error("unsupported_style",
                paintMode == BrushPaintMode::MODE_NORMAL
                    ? "The style cannot draw a stroke"
                    : "This paint mode needs a fill-capable style",
                {{"style_id", styleId}, {"tag", style->getTagId()}});
}

BrushEngine::VectorSettings vectorSettings(const QJsonObject& brush,
                                           TPalette* palette,
                                           double cameraDpi) {
  BrushEngine::VectorSettings settings;
  const QJsonObject size = brush.value("size").toObject();
  settings.minSize       = size.value("min").toDouble();
  settings.maxSize       = size.value("max").toDouble();
  if (settings.minSize > settings.maxSize)
    invalid("size.min must not exceed size.max");
  settings.styleId      = brush.value("style_id").toInt();
  settings.accuracy     = brush.value("accuracy").toDouble();
  settings.smoothRadius = int(std::round(brush.value("smooth").toDouble()));
  settings.pressure     = brush.value("pressure_sensitivity").toBool();
  settings.breakAngles  = brush.value("break_sharp_angles").toBool();
  settings.fluidWidth   = brush.value("fluid_width").toInt();
  settings.capStyle =
      indexOf(brush.value("cap").toString(), {"butt", "round", "projecting"});
  settings.joinStyle =
      indexOf(brush.value("join").toString(), {"miter", "round", "bevel"});
  settings.miterLimit = brush.value("miter_limit").toInt();
  settings.paintMode  = indexOf(brush.value("paint_mode").toString(),
                                {"normal", "paint_fills", "paint_behind",
                                 "paint_inside", "paint_selection"});
  settings.drawOrder  = indexOf(brush.value("draw_order").toString(),
                                {"over_all", "under_all", "palette_order"});
  settings.autoClose  = brush.value("auto_close").toBool();
  settings.autoFill   = brush.value("auto_fill").toBool();
  settings.autoGroup  = brush.value("auto_group").toBool();
  settings.artTarget  = indexOf(brush.value("art_layer").toString(),
                                {"off", "line_art", "colour_art"});
  settings.pixelSize =
      brush.value("fitting").toObject().value("pixel_size").toDouble();
  settings.cameraDpi = cameraDpi;
  requireVectorStyle(palette, settings.styleId, settings.paintMode);
  if (settings.paintMode != BrushPaintMode::MODE_NORMAL &&
      (settings.maxSize <= 0 ||
       settings.artTarget == ArtLayer::TARGET_COLOUR_ART))
    throw Error("invalid_params",
                "A paint mode needs a brush with nonzero width on Line Art",
                {{"reason", "paint_mode_needs_width"}});
  return settings;
}

double cameraDpi(Document& document) {
  const double dpi = document.scene->getCurrentCamera()->getDpi().x;
  if (!(dpi > 0.0) || !std::isfinite(dpi))
    throw Error("native_error", "The scene camera has no valid DPI");
  return dpi;
}

const TStroke* strokeById(const TVectorImage& image, int id, int* index) {
  *index = image.getStrokeIndexById(id);
  return *index < 0 ? nullptr : image.getStroke(*index);
}

// The added strokes must be what PLI stores: odd control point counts, radii
// within 255, and the drawing within its stroke and point bounds.
void requireStoredBounds(const TVectorImage& image,
                         const std::vector<int>& added, TPalette* palette) {
  if (image.getStrokeCount() > UINT(kMaxStrokes))
    throw Error("resource_limit", "The drawing would pass 4096 strokes",
                {{"bound", "strokes_per_drawing"}, {"limit", kMaxStrokes}});
  int points = 0;
  for (UINT i = 0; i < image.getStrokeCount(); ++i)
    points += image.getStroke(i)->getControlPointCount();
  if (points > kMaxControlPoints)
    throw Error("resource_limit", "The drawing would pass 32768 control points",
                {{"bound", "control_points_per_drawing"},
                 {"limit", kMaxControlPoints}});
  for (int id : added) {
    int index          = -1;
    const auto* stroke = strokeById(image, id, &index);
    if (stroke) validateNativeStroke(*stroke, palette);
  }
}

double quantizationError(const TVectorImage& candidate,
                         const TVectorImage& canonical,
                         const std::vector<int>& added) {
  double error = 0.0;
  for (int id : added) {
    int a = -1, b = -1;
    const TStroke* before = strokeById(candidate, id, &a);
    const TStroke* after  = strokeById(canonical, id, &b);
    if (!before || !after ||
        before->getControlPointCount() != after->getControlPointCount())
      throw Error("native_error",
                  "The PLI round trip changed an added stroke's structure",
                  {{"reason", "canonical_round_trip"}});
    for (int i = 0; i < before->getControlPointCount(); ++i) {
      const TThickPoint p = before->getControlPoint(i);
      const TThickPoint q = after->getControlPoint(i);
      error = std::max({error, std::abs(p.x - q.x), std::abs(p.y - q.y),
                        std::abs(p.thick - q.thick)});
    }
  }
  return error;
}

int filledRegions(const TVectorImage& image) {
  int count = 0;
  for (const auto& row : VectorBase::drawingRegions(image).rows)
    if (row.style != 0) ++count;
  return count;
}

// What one vector gesture made, measured on the canonical drawing.
struct VectorStroke final {
  QString kind;
  BrushEngine::VectorOutcome outcome;
  VectorBase::CanonicalVector canonical;
  double quantization = 0.0;
};

QJsonObject boxJson(const TRectD& box) {
  return {{"x0", box.x0}, {"y0", box.y0}, {"x1", box.x1}, {"y1", box.y1}};
}

// The added strokes with their control points: what the preview returns and
// what output_digest covers, so a write and its preview agree.
QJsonArray addedStrokes(const VectorStroke& made) {
  QJsonArray strokes;
  for (int id : made.outcome.addedIds) {
    int index          = -1;
    const auto* stroke = strokeById(*made.canonical.image, id, &index);
    QJsonArray points;
    for (int i = 0; i < stroke->getControlPointCount(); ++i) {
      const TThickPoint p = stroke->getControlPoint(i);
      points.append(
          QJsonObject{{"x", p.x}, {"y", p.y}, {"thickness", p.thick}});
    }
    strokes.append(QJsonObject{{"control_points", points},
                               {"closed", stroke->isSelfLoop()},
                               {"kind", made.kind}});
  }
  return strokes;
}

QString vectorOutputDigest(const VectorStroke& made) {
  return jsonDigest({{"engine", "vector"}, {"strokes", addedStrokes(made)}});
}

VectorStroke runVectorStroke(Context& context, TXshSimpleLevel* level,
                             const TFrameId& frame, const TVectorImageP& source,
                             const Gesture& gesture,
                             const BrushEngine::VectorSettings& settings,
                             const BrushEngine::Assistance& help,
                             const BrushEngine::Deadline& deadline) {
  preflightPoints(gesture, settings.pixelSize, help.multiplier);
  TVectorImageP candidate(source->cloneImage());
  VectorStroke made;
  made.kind = settings.paintMode == BrushPaintMode::MODE_NORMAL ? "centerline"
                                                                : "fill_shape";
  made.outcome =
      BrushEngine::paintVector(candidate, gesture, settings, help, deadline);
  requireStoredBounds(*candidate, made.outcome.addedIds, paletteFor(level));
  made.canonical =
      VectorBase::canonicalVector(context, candidate, paletteFor(level), frame);
  made.quantization = quantizationError(*candidate, *made.canonical.image,
                                        made.outcome.addedIds);
  deadline.check();
  return made;
}

struct StrokeRequest final {
  TXshSimpleLevel* level = nullptr;
  TFrameId frame;
  TVectorImageP image;
  Gesture gesture;
  BrushEngine::VectorSettings settings;
  BrushEngine::Assistance help;
};

StrokeRequest strokeRequest(Document& document, const QJsonObject& params) {
  sharing(params);
  StrokeRequest request;
  request.level           = simpleLevel(document, params);
  request.frame           = frameId(params);
  const TImageP image     = imageFor(request.level, request.frame);
  const QJsonObject brush = params.value("brush").toObject();
  const QString engine    = brush.value("engine").toString();
  const QString format    = imageFormat(image);
  if (engine != "vector" || format != "vector")
    throw Error("unsupported_type",
                "The brush engine does not match the drawing format",
                {{"engine", engine}, {"format", format}});
  request.image   = vectorFor(request.level, request.frame);
  request.gesture = parseGesture(params.value("samples").toArray(),
                                 requiredString(params, "pressure_input"));
  request.help    = assistance(params);
  request.settings =
      vectorSettings(brush, paletteFor(request.level), cameraDpi(document));
  return request;
}

QJsonObject vectorResult(const VectorStroke& made,
                         const BrushEngine::VectorSettings& settings) {
  QJsonArray added;
  const TVectorImage& image = *made.canonical.image;
  for (int id : made.outcome.addedIds) {
    int index          = -1;
    const auto* stroke = strokeById(image, id, &index);
    added.append(
        QJsonObject{{"index", index},
                    {"control_point_count", stroke->getControlPointCount()},
                    {"bbox", boxJson(stroke->getBBox())},
                    {"closed", stroke->isSelfLoop()},
                    {"kind", made.kind}});
  }
  return {{"strokes_added", added},
          {"stroke_count_after", int(image.getStrokeCount())},
          {"regions_filled", filledRegions(image)},
          {"fit_error", made.outcome.fitError},
          {"pixel_size", settings.pixelSize},
          {"camera_dpi", settings.cameraDpi},
          {"max_quantization_error", made.quantization}};
}

QJsonObject brushStroke(Context& context, Document& document,
                        const QJsonObject& params) {
  const BrushEngine::Deadline deadline;
  StrokeRequest request   = strokeRequest(document, params);
  const VectorStroke made = runVectorStroke(
      context, request.level, request.frame, request.image, request.gesture,
      request.settings, request.help, deadline);
  const bool changed = !made.outcome.addedIds.empty();
  QJsonObject result{{"level_id", params.value("level_id")},
                     {"drawing_id", frameJson(request.frame)},
                     {"engine", "vector"},
                     {"sharing", "all_exposures"},
                     {"raster", QJsonValue()},
                     {"inputs_digest", inputsDigest(params)},
                     {"output_digest", vectorOutputDigest(made)},
                     {"determinism", "same_build_and_platform"},
                     {"assistance", offAssistance()},
                     {"generated_point_count", made.outcome.generatedPoints},
                     {"warnings", QJsonArray()}};
  if (!changed) {
    result.insert(
        "vector",
        vectorResult({made.kind, made.outcome, {request.image, 0}, 0.0},
                     request.settings));
    result.insert("content_digest",
                  drawingContentDigest(TImageP(request.image.getPointer())));
    return result;
  }
  qint64 growth = 0;
  for (const QJsonValue& stroke : addedStrokes(made))
    growth +=
        1024 + 64 * stroke.toObject().value("control_points").toArray().size();
  requireAssetGrowth(*document.scene, growth);
  publish(context, request.level, request.frame, made.canonical);
  result.insert("vector", vectorResult(made, request.settings));
  result.insert(
      "content_digest",
      drawingContentDigest(TImageP(made.canonical.image.getPointer())));
  return result;
}

void requireRevision(const Document& document, const QJsonObject& params) {
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error("stale_revision",
                "The document changed; read the drawing again.",
                {{"revision", document.revisionText()}});
}

QJsonObject previewStroke(Context& context, Document& document,
                          const QJsonObject& params) {
  requireRevision(document, params);
  const BrushEngine::Deadline deadline;
  StrokeRequest request   = strokeRequest(document, params);
  const VectorStroke made = runVectorStroke(
      context, request.level, request.frame, request.image, request.gesture,
      request.settings, request.help, deadline);
  return {{"document_id", document.id},
          {"revision", document.revisionText()},
          {"engine", "vector"},
          {"strokes", addedStrokes(made)},
          {"raster", QJsonValue()},
          {"inputs_digest", inputsDigest(params)},
          {"output_digest", vectorOutputDigest(made)},
          {"generated_point_count", made.outcome.generatedPoints},
          {"warnings", QJsonArray()}};
}

//-----------------------------------------------------------------------------
// Catalog

void strokeCatalog(QJsonArray& tools) {
  QJsonObject properties = strokeProperties();
  const QJsonArray required{
      "document_id",    "expected_revision", "operation_id", "level_id",
      "drawing_id",     "sharing",           "brush",        "samples",
      "pressure_input", "assistance"};
  tools.append(operation(
      "brush.stroke",
      "Replay one explicit gesture through the native vector Brush on one "
      "drawing: samples {x, y, t_ms, pressure?} in drawing_native "
      "coordinates with nondecreasing times, every option explicit "
      "(size in camera pixels, accuracy, smooth, fluid width, cap, join, "
      "paint mode, draw order, auto close/fill/group, art layer) and "
      "fitting.pixel_size standing in for the viewer's pixel size. One "
      "request is one gesture and one revision; the result is published "
      "after a native PLI round trip. Determinism is claimed for the same "
      "build and platform only.",
      properties, required, true));
  properties.remove("operation_id");
  QJsonArray previewRequired;
  for (const QJsonValue& name : required)
    if (name.toString() != "operation_id") previewRequired.append(name);
  tools.append(operation(
      "brush.stroke.preview",
      "Run brush.stroke on a detached copy and return the strokes it would "
      "add (control points, closed, kind) and the output_digest the write "
      "would give at this revision. Nothing changes; a changed revision is "
      "stale_revision.",
      properties, previewRequired));
}

using BrushHandler = QJsonObject (*)(Context&, Document&, const QJsonObject&);

}  // namespace

QJsonArray brushOperations() {
  QJsonArray tools;
  strokeCatalog(tools);
  return tools;
}

QJsonValue executeBrush(Context& context, const QString& method,
                        const QJsonObject& params) {
  auto& document = context.document(requiredString(params, "document_id"));
  static const std::map<QString, BrushHandler> handlers{
      {"brush.stroke", brushStroke}, {"brush.stroke.preview", previewStroke}};
  const auto handler = handlers.find(method);
  if (handler == handlers.end())
    throw Error("method_not_found", "Unknown brush operation: " + method);
  return handler->second(context, document, params);
}

}  // namespace GroundzeroAutomation
