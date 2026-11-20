#include "automation_brush.h"
#include "automation_brush_common.h"
#include "automation_brush_engine.h"
#include "automation_drawing.h"
#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_drawing_inspection.h"
#include "automation_schema_check.h"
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
#include "tools/vectorpaintclip.h"

#include <QCryptographicHash>
#include <QJsonDocument>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace GroundzeroAutomation {
using namespace DrawingCommon;
using namespace BrushTool;
namespace {

using BrushEngine::Gesture;

//-----------------------------------------------------------------------------
// Schemas

}  // namespace

QJsonObject BrushTool::vectorBrushSchema(bool selection) {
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
      {"paint_mode",
       choice(selection ? QStringList{"normal", "paint_fills", "paint_behind",
                                      "paint_inside", "paint_selection"}
                        : QStringList{"normal", "paint_fills", "paint_behind",
                                      "paint_inside"})},
      {"draw_order", choice({"over_all", "under_all", "palette_order"})},
      {"auto_close", typed("boolean")},
      {"auto_fill", typed("boolean")},
      {"auto_group", typed("boolean")},
      {"art_layer", choice({"off", "line_art", "colour_art"})},
      {"fitting", fittingSchema()},
      {"geometry_policy", choice({"native_pli_roundtrip"})}};
  QStringList required = properties.keys();
  // paint_selection names its mask: a vector.select handle of this drawing.
  if (selection)
    properties.insert(
        "selection_id",
        QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 128}});
  return strictObject(properties, required);
}

namespace {

QJsonObject toonzRasterBrushSchema() {
  QJsonObject properties{
      {"engine", choice({"toonz_raster"})},
      {"coordinate_space", choice({"raster_pixels_lower_left"})},
      {"style_id", range(1, kMaxStyles - 1)},
      {"size", minMax(1, 1000)},
      {"hardness", range(0, 100)},
      {"smooth", numberRange(0, 50)},
      {"pencil", typed("boolean")},
      {"pressure_sensitivity", typed("boolean")},
      {"draw_order", choice({"over_all", "under_all", "palette_order"})},
      {"lock_alpha", typed("boolean")}};
  return strictObject(properties, properties.keys());
}

QJsonObject fullColorBrushSchema() {
  QJsonObject properties{
      {"engine", choice({"fullcolor"})},
      {"coordinate_space", choice({"raster_pixels_lower_left"})},
      {"color", rgbaSchema()},
      {"size", minMax(1, 1000, true)},
      {"hardness", range(0, 100)},
      {"opacity", minMax(0, 100)},
      {"pressure_sensitivity", typed("boolean")},
      {"lock_alpha", typed("boolean")},
      {"tip", strictObject({{"kind", choice({"round"})}}, {"kind"})}};
  return strictObject(properties, properties.keys());
}

// The engine settings, checked against brushSchema() by the handler.
QJsonObject brushSchema() {
  return {
      {"oneOf", QJsonArray{vectorBrushSchema(true), toonzRasterBrushSchema(),
                           fullColorBrushSchema()}}};
}

// The gesture and its settings, checked by the handler; the listing names
// only the object (the catalog's byte budget).
QJsonObject strokeSchema() {
  return strictObject(
      {{"brush", brushSchema()},
       {"samples", samplesSchema(true)},
       {"pressure_input", choice({"none", "samples"})},
       {"assistance",
        assistanceSchema({"drawing_native", "raster_pixels_lower_left"})}},
      {"brush", "samples", "pressure_input", "assistance"});
}

QJsonObject strokeProperties() {
  QJsonObject properties = target();
  properties.insert("sharing", choice({"all_exposures"}));
  properties.insert(
      "stroke",
      describedObject(
          "{brush, samples, pressure_input, assistance}, all required. "
          "samples: 1-8192 of {x, y, t_ms, pressure?}, x and y within 32768, "
          "t_ms 0-600000 never decreasing, pressure 0-1 on every sample with "
          "pressure_input samples and on none with none. brush: one engine, "
          "every field required. vector (coordinate_space drawing_native): "
          "style_id, size {min, max} camera pixels 0-1000, accuracy 1-100, "
          "smooth 0-50, pressure_sensitivity, break_sharp_angles, fluid_width "
          "0-100, cap butt|round|projecting, join miter|round|bevel, "
          "miter_limit 0-100, paint_mode normal|paint_fills|paint_behind|"
          "paint_inside|paint_selection (with selection_id, a vector.select "
          "handle), draw_order over_all|under_all|palette_order, auto_close, "
          "auto_fill, auto_group, art_layer off|line_art|colour_art, fitting "
          "{pixel_size 0.05-64}, geometry_policy native_pli_roundtrip. "
          "toonz_raster (raster_pixels_lower_left): style_id, size {min, max} "
          "1-1000, hardness 0-100, smooth 0-50, pencil, pressure_sensitivity, "
          "draw_order, lock_alpha. fullcolor (raster_pixels_lower_left): color "
          "{r, g, b, a}, size {min, max} whole pixels 1-1000, hardness 0-100, "
          "opacity {min, max} 0-100, pressure_sensitivity, lock_alpha, tip "
          "{kind: round}. Each engine also takes engine and coordinate_space. "
          "assistance: {mode: off}, or frozen inline assistance {mode: inline, "
          "space (the samples' coordinate space), replicators (0-8 of mirror|"
          "grid|affine|star; jitter is refused), assistants (0-16 of line|"
          "ellipse|vanishing_point|perspective|fisheye), magnetism 0-1, "
          "guide_screen_scale 0.01-100}; each object is {type, points [{name, "
          "x, y}], fields [{name, value}]} with the native names, replicators "
          "also skip_first and skip_last."));
  properties.insert("dry_run", typed("boolean"));
  properties.insert(
      "expected_revision",
      QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 80}});
  return properties;
}

int indexOf(const QString& value, const QStringList& names) {
  const int index = names.indexOf(value);
  if (index < 0) invalid("Unknown option value: " + value);
  return index;
}

//-----------------------------------------------------------------------------
// Vector engine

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

}  // namespace

BrushEngine::VectorSettings BrushTool::vectorSettings(const QJsonObject& brush,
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

namespace {

// Paint Selection's mask: the area of the strokes a vector.select handle
// names, as the Selection tool hands it to the Brush.
QPainterPath selectionArea(Document& document, const QJsonObject& params,
                           const TVectorImageP& image) {
  const QJsonObject brush =
      params.value("stroke").toObject().value("brush").toObject();
  const bool selection =
      brush.value("paint_mode").toString() == "paint_selection";
  if (brush.contains("selection_id") != selection)
    throw Error("invalid_params",
                "selection_id goes with paint_mode paint_selection, and only "
                "with it",
                {{"reason", "selection_id"}});
  if (!selection) return {};
  const std::vector<int> indices =
      resolveSelection(document, brush.value("selection_id").toString(),
                       requiredString(params, "level_id"),
                       params.value("drawing_id").toObject());
  ArtLayer::Filter filter(*image);
  std::set<int> editable;
  for (int index : indices)
    if (filter.isEditable(index)) editable.insert(index);
  const QPainterPath area = VectorPaintClip::selectedArea(image, editable);
  if (area.isEmpty())
    throw Error("unsupported_geometry", "The selection has no area to paint in",
                {{"reason", "empty_selection_area"}});
  return area;
}

const TStroke* strokeById(const TVectorImage& image, int id, int* index) {
  *index = image.getStrokeIndexById(id);
  return *index < 0 ? nullptr : image.getStroke(*index);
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
  requireVectorBounds(*candidate, made.outcome.addedIds, paletteFor(level));
  made.canonical =
      VectorBase::canonicalVector(context, candidate, paletteFor(level), frame);
  made.quantization = quantizationError(*candidate, *made.canonical.image,
                                        made.outcome.addedIds);
  deadline.check();
  return made;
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

//-----------------------------------------------------------------------------
// Raster engines

void requireToonzRasterStyle(TPalette* palette, int styleId) {
  const TColorStyle* style =
      styleId < palette->getStyleCount() ? palette->getStyle(styleId) : nullptr;
  if (!style)
    throw Error("unsupported_style", "The palette style does not exist",
                {{"style_id", styleId}});
  // MyPaint styles on Toonz raster levels are excluded (D-DT-15).
  if (style->getTagId() == 4001)
    throw Error("unsupported_style",
                "MyPaint styles are not admitted on Toonz raster drawings",
                {{"style_id", styleId}, {"tag", style->getTagId()}});
}

BrushEngine::ToonzRasterSettings toonzRasterSettings(const QJsonObject& brush,
                                                     TPalette* palette) {
  BrushEngine::ToonzRasterSettings settings;
  const QJsonObject size = brush.value("size").toObject();
  settings.minSize       = size.value("min").toDouble();
  settings.maxSize       = size.value("max").toDouble();
  if (settings.minSize > settings.maxSize)
    invalid("size.min must not exceed size.max");
  settings.styleId      = brush.value("style_id").toInt();
  settings.hardness     = brush.value("hardness").toInt();
  settings.smoothRadius = int(std::round(brush.value("smooth").toDouble()));
  settings.pencil       = brush.value("pencil").toBool();
  settings.pressure     = brush.value("pressure_sensitivity").toBool();
  settings.drawOrder    = indexOf(brush.value("draw_order").toString(),
                                  {"over_all", "under_all", "palette_order"});
  settings.lockAlpha    = brush.value("lock_alpha").toBool();
  requireToonzRasterStyle(palette, settings.styleId);
  return settings;
}

BrushEngine::FullColorSettings fullColorSettings(const QJsonObject& brush) {
  BrushEngine::FullColorSettings settings;
  const QJsonObject size    = brush.value("size").toObject();
  const QJsonObject opacity = brush.value("opacity").toObject();
  settings.minSize          = size.value("min").toInt();
  settings.maxSize          = size.value("max").toInt();
  settings.minOpacity       = opacity.value("min").toDouble();
  settings.maxOpacity       = opacity.value("max").toDouble();
  if (settings.minSize > settings.maxSize ||
      settings.minOpacity > settings.maxOpacity)
    invalid("size.min and opacity.min must not exceed their max");
  settings.color     = color(brush.value("color").toObject(), false);
  settings.hardness  = brush.value("hardness").toInt();
  settings.pressure  = brush.value("pressure_sensitivity").toBool();
  settings.lockAlpha = brush.value("lock_alpha").toBool();
  return settings;
}

//-----------------------------------------------------------------------------
// One stroke request on a copy of its drawing

struct StrokeRun final {
  TXshSimpleLevel* level = nullptr;
  TFrameId frame;
  QString engine;
  TImageP source;
  BrushEngine::Assistance help;
  QJsonObject helpReported;
  QString inputs;
  // vector
  BrushEngine::VectorSettings vectorSettings;
  VectorStroke vector;
  // raster
  TImageP candidate;
  RasterChange change;
  int generatedPoints = 0;
  QString output;

  bool changed() const {
    return engine == "vector" ? !vector.outcome.addedIds.empty()
                              : change.changed();
  }
};

void runRasterStroke(StrokeRun& run, const QJsonObject& brush,
                     const Gesture& gesture,
                     const BrushEngine::Deadline& deadline) {
  preflightPoints(gesture, 1.0, run.help.multiplier);
  run.candidate = TImageP(run.source->cloneImage());
  if (run.engine == "toonz_raster")
    run.generatedPoints = BrushEngine::paintToonzRaster(
        run.candidate, gesture,
        toonzRasterSettings(brush, paletteFor(run.level)), run.help, deadline);
  else
    run.generatedPoints = BrushEngine::paintFullColor(
        run.candidate, gesture, fullColorSettings(brush), run.help, deadline);
  run.change = rasterChange(run.source, run.candidate);
  run.output = rasterOutputDigest(run.engine, run.change);
  deadline.check();
}

StrokeRun runStroke(Context& context, Document& document,
                    const QJsonObject& params) {
  const BrushEngine::Deadline deadline;
  sharing(params);
  validate(params.value("stroke"), strokeSchema(), "params.stroke", 0);
  const QJsonObject stroke = params.value("stroke").toObject();
  StrokeRun run;
  run.level               = simpleLevel(document, params);
  run.frame               = frameId(params);
  run.source              = imageFor(run.level, run.frame);
  const QJsonObject brush = stroke.value("brush").toObject();
  run.engine              = brush.value("engine").toString();
  requireEngineFormat(run.engine, imageFormat(run.source));
  const Gesture gesture =
      parseGesture(stroke.value("samples").toArray(),
                   stroke.value("pressure_input").toString());
  const bool vector = run.engine == "vector";
  const TAffine toTrack =
      vector ? TAffine() : TTranslation(-run.source->raster()->getCenterD());
  InlineAssistance help = parseAssistance(
      stroke.value("assistance").toObject(),
      vector ? "drawing_native" : "raster_pixels_lower_left", toTrack);
  run.help         = help.engine;
  run.helpReported = help.reported;
  run.inputs       = inputsDigest(params);
  if (!vector) {
    runRasterStroke(run, brush, gesture, deadline);
    return run;
  }
  run.source = vectorFor(run.level, run.frame);
  run.vectorSettings =
      vectorSettings(brush, paletteFor(run.level), cameraDpi(document));
  run.vectorSettings.selectionArea =
      selectionArea(document, params, TVectorImageP(run.source));
  run.vector =
      runVectorStroke(context, run.level, run.frame, TVectorImageP(run.source),
                      gesture, run.vectorSettings, run.help, deadline);
  run.generatedPoints = run.vector.outcome.generatedPoints;
  run.output          = vectorOutputDigest(run.vector);
  return run;
}

QJsonObject strokeResult(const StrokeRun& run, const TImageP& drawing) {
  QJsonObject result{{"level_id", ""},
                     {"drawing_id", frameJson(run.frame)},
                     {"engine", run.engine},
                     {"sharing", "all_exposures"},
                     {"inputs_digest", run.inputs},
                     {"output_digest", run.output},
                     {"determinism", "same_build_and_platform"},
                     {"assistance", run.helpReported},
                     {"generated_point_count", run.generatedPoints},
                     {"warnings", QJsonArray()},
                     {"content_digest", drawingContentDigest(drawing)}};
  if (run.engine != "vector") {
    result.insert("vector", QJsonValue());
    result.insert("raster", rasterJson(run.change, run.engine));
    return result;
  }
  result.insert("raster", QJsonValue());
  const VectorStroke published =
      run.changed() ? run.vector
                    : VectorStroke{run.vector.kind,
                                   run.vector.outcome,
                                   {TVectorImageP(run.source), 0},
                                   0.0};
  result.insert("vector", vectorResult(published, run.vectorSettings));
  return result;
}

qint64 vectorGrowth(const VectorStroke& made) {
  qint64 growth = 0;
  for (const QJsonValue& stroke : addedStrokes(made))
    growth +=
        1024 + 64 * stroke.toObject().value("control_points").toArray().size();
  return growth;
}

QJsonObject brushStroke(Context& context, Document& document,
                        const QJsonObject& params) {
  const StrokeRun run = runStroke(context, document, params);
  const bool dryRun   = params.value("dry_run").toBool(false);
  if (!run.changed() || dryRun) {
    const TImageP drawing =
        !run.changed() ? run.source
        : run.engine == "vector"
            ? TImageP(run.vector.canonical.image.getPointer())
            : run.candidate;
    QJsonObject result = strokeResult(run, drawing);
    result.insert("level_id", params.value("level_id"));
    result.insert("dry_run", dryRun);
    return result;
  }
  if (run.engine == "vector") {
    requireAssetGrowth(*document.scene, vectorGrowth(run.vector));
    publish(context, run.level, run.frame, run.vector.canonical);
  } else {
    publish(context, run.level, run.frame, run.candidate);
  }
  QJsonObject result =
      strokeResult(run, run.engine == "vector"
                            ? TImageP(run.vector.canonical.image.getPointer())
                            : run.candidate);
  result.insert("level_id", params.value("level_id"));
  result.insert("dry_run", false);
  return result;
}

//-----------------------------------------------------------------------------
// Catalog

void strokeCatalog(QJsonArray& tools) {
  tools.append(operation(
      "brush.stroke",
      "Paint a gesture with a brush engine. "
      "Nothing is read from a viewer, a preference or the current tool: "
      "samples {x, y, t_ms, pressure?} have nondecreasing times, and every "
      "engine option is explicit. vector paints a vector drawing in "
      "drawing_native units, published after a native PLI round trip; "
      "toonz_raster and fullcolor paint Toonz raster and RGBA8 drawings in "
      "raster pixels from the lower-left corner. One request is one gesture "
      "and one revision. dry_run returns what the write would give, "
      "output_digest included, and changes nothing. Determinism is claimed "
      "for the same build and platform only.",
      strokeProperties(),
      {"document_id", "expected_revision", "operation_id", "level_id",
       "drawing_id", "sharing", "stroke"},
      true));
}

}  // namespace

QJsonArray brushOperations() {
  QJsonArray tools;
  strokeCatalog(tools);
  eraseCatalog(tools);
  rangeCatalog(tools);
  return tools;
}

QJsonValue executeBrush(Context& context, const QString& method,
                        const QJsonObject& params) {
  auto& document = context.document(requiredString(params, "document_id"));
  static const std::map<QString, Handler> handlers{
      {"brush.stroke", brushStroke},
      {"brush.erase", brushErase},
      {"brush.stroke.range", brushStrokeRange}};
  const auto handler = handlers.find(method);
  if (handler == handlers.end())
    throw Error("method_not_found", "Unknown brush operation: " + method);
  return handler->second(context, document, params);
}

}  // namespace GroundzeroAutomation
