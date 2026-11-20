#include "automation_brush_common.h"
#include "automation_drawing.h"
#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_schema_check.h"
#include "automation_vector_regions.h"

#include "tpalette.h"
#include "tvectorimage.h"
#include "toonz/txshsimplelevel.h"

namespace GroundzeroAutomation {
namespace BrushTool {
using namespace DrawingCommon;

namespace {

//-----------------------------------------------------------------------------
// Schemas: six shapes, engine x mode

QJsonObject eraserShape(const QString& engine, const QString& mode,
                        QJsonObject properties) {
  properties.insert("engine", choice({engine}));
  properties.insert("mode", choice({mode}));
  properties.insert("coordinate_space",
                    choice({engine == "vector" ? "drawing_native"
                                               : "raster_pixels_lower_left"}));
  return strictObject(properties, properties.keys());
}

QJsonArray eraserShapes() {
  const QJsonObject size     = range(1, 1000);
  const QJsonObject hardness = range(0, 100);
  const QJsonObject flag     = typed("boolean");
  const QJsonObject target   = choice({"lines", "areas", "lines_and_areas"});
  const QJsonObject policy   = choice({"native_pli_roundtrip"});
  return {eraserShape("vector", "normal",
                      {{"size", size},
                       {"selective_style_id", selectiveStyleSchema()},
                       {"samples", samplesSchema(false)},
                       {"fitting", fittingSchema()},
                       {"geometry_policy", policy}}),
          eraserShape("vector", "area",
                      {{"polygon", polygonSchema()},
                       {"invert", flag},
                       {"selective_style_id", selectiveStyleSchema()},
                       {"geometry_policy", policy}}),
          eraserShape("toonz_raster", "normal",
                      {{"size", size},
                       {"hardness", hardness},
                       {"pencil", flag},
                       {"target", target},
                       {"selective_style_id", selectiveStyleSchema()},
                       {"samples", samplesSchema(false)}}),
          eraserShape("toonz_raster", "area",
                      {{"polygon", polygonSchema()},
                       {"invert", flag},
                       {"pencil", flag},
                       {"target", target},
                       {"selective_style_id", selectiveStyleSchema()}}),
          eraserShape("fullcolor", "normal",
                      {{"size", size},
                       {"hardness", hardness},
                       {"opacity", numberRange(0, 100)},
                       {"samples", samplesSchema(false)}}),
          eraserShape("fullcolor", "area",
                      {{"polygon", polygonSchema()}, {"invert", flag}})};
}

//-----------------------------------------------------------------------------
// Runs

int targetIndex(const QJsonObject& eraser) {
  return QStringList{"lines", "areas", "lines_and_areas"}.indexOf(
      eraser.value("target").toString());
}

BrushEngine::Gesture eraserGesture(const QJsonObject& eraser) {
  return parseGesture(eraser.value("samples").toArray(), "none");
}

struct EraseRun final {
  TXshSimpleLevel* level = nullptr;
  TFrameId frame;
  QString engine, mode;
  TImageP source, candidate;
  // vector
  BrushEngine::VectorEraseCounts counts;
  VectorBase::CanonicalVector canonical;
  // raster
  RasterChange change;

  bool changed() const {
    return engine == "vector" ? counts.removed > 0 : change.changed();
  }
};

void eraseVectorDrawing(Context& context, EraseRun& run,
                        const QJsonObject& eraser,
                        const BrushEngine::Deadline& deadline) {
  TVectorImageP candidate(TVectorImageP(run.source)->cloneImage());
  TPalette* palette = paletteFor(run.level);
  const int style = selectiveStyle(eraser.value("selective_style_id"), palette);
  if (run.mode == "area") {
    run.counts = BrushEngine::eraseVectorArea(
        candidate, parsePolygon(eraser.value("polygon").toArray()),
        eraser.value("invert").toBool(), style);
  } else {
    const double size = eraser.value("size").toInt();
    // The radius the vector Eraser makes of its Size option.
    const double radius = ((size - 1) / 99 * 98 + 2) / 2;
    run.counts          = BrushEngine::eraseVector(
        candidate, eraserGesture(eraser), radius,
        eraser.value("fitting").toObject().value("pixel_size").toDouble(),
        style, deadline);
  }
  if (!run.changed()) return;
  std::vector<int> ids;
  for (UINT i = 0; i < candidate->getStrokeCount(); ++i)
    ids.push_back(candidate->getStroke(i)->getId());
  requireVectorBounds(*candidate, ids, palette);
  run.canonical =
      VectorBase::canonicalVector(context, candidate, palette, run.frame);
  run.candidate = TImageP(run.canonical.image.getPointer());
}

void eraseToonzDrawing(EraseRun& run, const QJsonObject& eraser,
                       const BrushEngine::Deadline& deadline) {
  const int style =
      selectiveStyle(eraser.value("selective_style_id"), paletteFor(run.level));
  if (run.mode == "area") {
    BrushEngine::ToonzAreaSettings settings;
    settings.invert         = eraser.value("invert").toBool();
    settings.pencil         = eraser.value("pencil").toBool();
    settings.target         = targetIndex(eraser);
    settings.selectiveStyle = style;
    BrushEngine::eraseToonzRasterArea(
        run.candidate, parsePolygon(eraser.value("polygon").toArray()),
        settings);
    return;
  }
  BrushEngine::ToonzEraserSettings settings;
  settings.size           = eraser.value("size").toInt();
  settings.hardness       = eraser.value("hardness").toInt();
  settings.pencil         = eraser.value("pencil").toBool();
  settings.target         = targetIndex(eraser);
  settings.selectiveStyle = style;
  BrushEngine::eraseToonzRaster(run.candidate, eraserGesture(eraser), settings,
                                deadline);
}

void eraseFullColorDrawing(EraseRun& run, const QJsonObject& eraser,
                           const BrushEngine::Deadline& deadline) {
  if (run.mode == "area") {
    BrushEngine::eraseFullColorArea(
        run.candidate, parsePolygon(eraser.value("polygon").toArray()),
        eraser.value("invert").toBool());
    return;
  }
  BrushEngine::FullColorEraserSettings settings;
  settings.size     = eraser.value("size").toInt();
  settings.hardness = eraser.value("hardness").toInt();
  settings.opacity  = eraser.value("opacity").toDouble();
  BrushEngine::eraseFullColor(run.candidate, eraserGesture(eraser), settings,
                              deadline);
}

EraseRun runErase(Context& context, Document& document,
                  const QJsonObject& params) {
  const BrushEngine::Deadline deadline;
  sharing(params);
  validate(params.value("eraser"), QJsonObject{{"oneOf", eraserShapes()}},
           "params.eraser", 0);
  const QJsonObject eraser = params.value("eraser").toObject();
  EraseRun run;
  run.level  = simpleLevel(document, params);
  run.frame  = frameId(params);
  run.source = imageFor(run.level, run.frame);
  run.engine = eraser.value("engine").toString();
  run.mode   = eraser.value("mode").toString();
  requireEngineFormat(run.engine, imageFormat(run.source));
  if (run.engine == "vector") {
    run.source = vectorFor(run.level, run.frame);
    eraseVectorDrawing(context, run, eraser, deadline);
    return run;
  }
  run.candidate = TImageP(run.source->cloneImage());
  if (run.engine == "toonz_raster")
    eraseToonzDrawing(run, eraser, deadline);
  else
    eraseFullColorDrawing(run, eraser, deadline);
  run.change = rasterChange(run.source, run.candidate);
  deadline.check();
  return run;
}

QJsonObject eraseResult(const EraseRun& run, const QJsonObject& params) {
  const TImageP drawing = run.changed() ? run.candidate : run.source;
  const QString content = drawingContentDigest(drawing);
  QJsonObject result{{"level_id", params.value("level_id")},
                     {"drawing_id", frameJson(run.frame)},
                     {"engine", run.engine},
                     {"mode", run.mode},
                     {"sharing", "all_exposures"},
                     {"content_digest", content},
                     {"inputs_digest", inputsDigest(params)},
                     {"warnings", QJsonArray()}};
  if (run.engine != "vector") {
    result.insert("vector", QJsonValue());
    result.insert("raster", rasterJson(run.change, run.engine));
    result.insert("output_digest", rasterOutputDigest(run.engine, run.change));
    return result;
  }
  const TVectorImageP vector = drawing;
  result.insert("raster", QJsonValue());
  result.insert("vector", QJsonObject{{"strokes_removed", run.counts.removed},
                                      {"strokes_split", run.counts.pieces},
                                      {"stroke_count_after",
                                       int(vector->getStrokeCount())}});
  result.insert("output_digest",
                jsonDigest({{"engine", "vector"}, {"drawing", content}}));
  return result;
}

}  // namespace

QJsonObject brushErase(Context& context, Document& document,
                       const QJsonObject& params) {
  const EraseRun run = runErase(context, document, params);
  if (run.changed()) {
    if (run.engine == "vector")
      publish(context, run.level, run.frame, run.canonical);
    else
      publish(context, run.level, run.frame, run.candidate);
  }
  return eraseResult(run, params);
}

void eraseCatalog(QJsonArray& tools) {
  QJsonObject properties = target();
  properties.insert("sharing", choice({"all_exposures"}));
  properties.insert(
      "eraser",
      describedObject(
          "One engine and mode, every field required. vector normal "
          "(drawing_native): size 1-1000, selective_style_id (null or a "
          "style), samples [{x, y, t_ms}], fitting {pixel_size 0.05-64}, "
          "geometry_policy native_pli_roundtrip. vector area: polygon "
          "[{x, y}] 3-1024 points, invert, selective_style_id, "
          "geometry_policy. toonz_raster normal (raster_pixels_lower_left): "
          "size, hardness 0-100, pencil, target lines|areas|lines_and_areas, "
          "selective_style_id, samples. toonz_raster area: polygon, invert, "
          "pencil, target, selective_style_id. fullcolor normal: size, "
          "hardness, opacity 0-100, samples. fullcolor area: polygon, invert. "
          "Each also takes engine, mode and coordinate_space."));
  properties.insert(
      "expected_revision",
      QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 80}});
  tools.append(operation(
      "brush.erase",
      "Run a native eraser. The eraser's engine, "
      "vector, toonz_raster or fullcolor, must match the drawing; mode normal "
      "drags "
      "a round eraser of size (the tool's Size option) along samples {x, y, "
      "t_ms}, erasing at every sample but the release as the tools do "
      "(vector: throttled by fitting.pixel_size; Toonz raster: hardness, "
      "pencil, target lines/areas/lines_and_areas; full colour: hardness, "
      "opacity); mode area erases inside a closed polygon of 3 to 1024 "
      "points, or outside it with invert. selective_style_id limits vector "
      "and Toonz raster erasing to one style. A call that erases nothing "
      "keeps the revision.",
      properties,
      {"document_id", "expected_revision", "operation_id", "level_id",
       "drawing_id", "sharing", "eraser"},
      true));
}

}  // namespace BrushTool
}  // namespace GroundzeroAutomation
