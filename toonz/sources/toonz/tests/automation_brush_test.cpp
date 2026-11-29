#include "automation_brush.h"
#include "automation_brush_preset.h"
#include "automation_drawing.h"
#include "automation_drawing_digest.h"
#include "automation_vector_regions.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/ttileset.h"
#include "toonz/txshsimplelevel.h"
#include "tools/assistant.h"
#include "tools/brushpresetdata.h"
#include "tools/replicator.h"
#include "tools/toolutils.h"
#include "tmetaimage.h"
#include "tools/toonzrasterbrushbuilder.h"
#include "tools/vectorbrushbuilder.h"
#include "trop.h"
#include "ttoonzimage.h"

#include <QFile>
#include <QTemporaryDir>

#include <cmath>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error("brush: " + message);
}

QJsonObject drawingId(int number) {
  return {{"number", number}, {"suffix", ""}};
}

struct Fixture final {
  Context& context;
  Document& document;
  QString levelId;
  TXshSimpleLevel* level = nullptr;
};

Fixture vectorFixture(Context& context, Document& document) {
  const auto created = executeScene(context, "level.create",
                                    {{"document_id", document.id},
                                     {"name", "Brush"},
                                     {"format", "vector"}})
                           .toObject();
  Fixture fixture{context, document, created.value("level_id").toString()};
  fixture.level = document.level(fixture.levelId)->getSimpleLevel();
  for (int number : {1, 2}) {
    context.resetMutationStarted();
    executeDrawing(context, "drawing.create",
                   {{"document_id", document.id},
                    {"level_id", fixture.levelId},
                    {"drawing_id", drawingId(number)},
                    {"format", "vector"}});
  }
  return fixture;
}

QJsonArray curve(bool pressure) {
  QJsonArray samples;
  for (int i = 0; i <= 24; ++i) {
    const double t = i / 24.0;
    QJsonObject sample{{"x", -60 + 120 * t},
                       {"y", 30 * std::sin(t * 3.14159)},
                       {"t_ms", 8.0 * i}};
    if (pressure) sample.insert("pressure", 0.2 + 0.7 * t);
    samples.append(sample);
  }
  return samples;
}

QJsonObject vectorBrush() {
  return {
      {"engine", "vector"},
      {"style_id", 1},
      {"size", QJsonObject{{"min", 2}, {"max", 8}}},
      {"accuracy", 20},
      {"smooth", 0},
      {"pressure_sensitivity", true},
      {"break_sharp_angles", false},
      {"fluid_width", 0},
      {"cap", "round"},
      {"join", "round"},
      {"miter_limit", 4},
      {"paint_mode", "normal"},
      {"draw_order", "over_all"},
      {"auto_close", false},
      {"auto_fill", false},
      {"auto_group", false},
      {"art_layer", "off"},
      {"fitting", QJsonObject{{"pixel_size", 1}}},
  };
}

QJsonObject strokeParams(const Fixture& f, int drawing) {
  return {{"document_id", f.document.id},
          {"expected_revision", f.document.revisionText()},
          {"operation_id", "brush-test"},
          {"level_id", f.levelId},
          {"drawing_id", drawingId(drawing)},
          {"sharing", "all_exposures"},
          {"brush", vectorBrush()},
          {"samples", curve(true)},
          {"pressure_input", "samples"},
          {"assistance", QJsonObject{{"mode", "off"}}}};
}

QJsonObject call(Context& context, const QString& method,
                 const QJsonObject& params) {
  context.resetMutationStarted();
  return executeBrush(context, method, params).toObject();
}

QString digestOf(const Fixture& f, int drawing) {
  return drawingContentDigest(f.level->getFrame(TFrameId(drawing), false));
}

void rejects(const Fixture& f, const QString& method, const QJsonObject& params,
             const QString& code, const std::string& what) {
  const QString before = digestOf(f, 1);
  f.context.resetMutationStarted();
  try {
    executeBrush(f.context, method, params);
  } catch (const Error& error) {
    require(error.code == code, what + ": wrong code " +
                                    error.code.toStdString() + " (" +
                                    error.message.toStdString() + ")");
    require(!f.context.mutationStarted(), what + ": refusal began a change");
    require(digestOf(f, 1) == before, what + ": refusal changed the drawing");
    return;
  }
  throw std::runtime_error("brush: " + what + " was not refused");
}

QJsonObject withBrush(QJsonObject params, const QString& key,
                      const QJsonValue& value) {
  QJsonObject brush = params.value("brush").toObject();
  brush.insert(key, value);
  params.insert("brush", brush);
  return params;
}

// The builder called directly, as the editor's Brush is proven to call it
// (brushstroke_test), then made canonical: what the write must publish.
class Direct final : public VectorBrush::GestureOwner,
                     public VectorBrush::InsertSink {
public:
  VectorBrush::PointSettings point;
  VectorBrush::FitOptions fit;
  VectorBrush::InsertOptions insert;
  VectorBrush::Gesture gesture;
  TVectorImageP image;

  explicit Direct(const TVectorImageP& drawing)
      : gesture(*this, 0), image(drawing) {}
  VectorBrush::PointSettings gestureSettings() const override { return point; }
  void gestureBusy(bool busy) override {
    if (busy) return;
    gesture.removeEmptyTracks();
    for (TStroke* stroke : gesture.makeStrokes(fit)) {
      VectorBrush::insertStroke(image, stroke, insert, nullptr, TFrameId(1),
                                *this);
      delete stroke;
    }
    gesture.tracks().clear();
  }
  void gesturePainted(const TRectD&, const TPointD&) override {}
  bool recordsUndo() const override { return false; }
  void addUndo(TUndo*) override { require(false, "direct run made an undo"); }
  void beginUndoBlock() override {}
  void endUndoBlock() override {}
  void imageChanged(const TFrameId&, TXshSimpleLevel*) override {}
  void warning(const QString&) override { require(false, "direct warning"); }
};

QString directDigest(const Fixture& f, const TVectorImageP& source) {
  Direct direct(TVectorImageP(source->cloneImage()));
  direct.point.minSize = 2;
  direct.point.maxSize = 8;
  direct.fit.capStyle  = 1;
  direct.fit.joinStyle = 1;
  VectorBrush::GestureSetup setup;
  setup.pixelSize  = 1;
  setup.cameraDpi  = f.document.scene->getCurrentCamera()->getDpi().x;
  setup.assistants = false;
  direct.gesture.setup(setup);
  const QJsonArray samples = curve(true);
  for (int i = 0; i < samples.size(); ++i) {
    const QJsonObject s = samples.at(i).toObject();
    direct.gesture.manager().trackEvent(
        1, 0, TPointD(s.value("x").toDouble(), s.value("y").toDouble()),
        s.value("pressure").toDouble(), TPointD(), true, false,
        i + 1 == samples.size(),
        1000000000 +
            TTimerTicks(std::llround(s.value("t_ms").toDouble() * 1e6)));
    direct.gesture.manager().processTracks();
  }
  const auto canonical = VectorBase::canonicalVector(
      f.context, direct.image, f.level->getPalette(), TFrameId(1));
  return drawingContentDigest(TImageP(canonical.image.getPointer()));
}

void strokeMatchesBuilder(const Fixture& f) {
  const TVectorImageP empty = f.level->getFrame(TFrameId(1), false);
  const QString expected    = directDigest(f, empty);
  const QJsonObject params  = strokeParams(f, 1);
  const QJsonObject preview = call(f.context, "brush.stroke", [&] {
    QJsonObject p = params;
    p.insert("dry_run", true);
    return p;
  }());
  require(!f.context.mutationStarted() && preview.value("dry_run") == true,
          "the dry run began a change");
  require(digestOf(f, 1) != expected, "the dry run changed the drawing");
  require(preview.value("content_digest").toString() == expected,
          "the dry run does not give the drawing the write publishes");
  const QJsonObject result = call(f.context, "brush.stroke", params);
  require(f.context.mutationStarted(), "the stroke did not publish");
  require(result.value("content_digest").toString() == expected,
          "the published stroke differs from the builder's");
  require(digestOf(f, 1) == expected, "the level holds another drawing");
  require(preview.value("output_digest") == result.value("output_digest"),
          "the preview and the write disagree");
  require(preview.value("inputs_digest") == result.value("inputs_digest"),
          "the preview and the write digest their inputs differently");
  const QJsonObject vector = result.value("vector").toObject();
  require(vector.value("strokes_added").toArray().size() == 1,
          "one gesture should add one stroke");
  require(vector.value("stroke_count_after").toInt() == 1, "stroke count");
  // PLI keeps positions on a 1/16384 grid and radii in 255 steps of the
  // stroke's largest radius (here under 2 units).
  require(vector.value("max_quantization_error").toDouble() < 0.01,
          "the PLI grid moved the stroke too far");
}

void repeatIsDeterministic(const Fixture& f) {
  // Drawing 2 is empty, as drawing 1 was: the same request gives the same
  // engine output and the same drawing.
  QJsonObject params = strokeParams(f, 2);
  const auto first   = call(f.context, "brush.stroke", params);
  require(first.value("content_digest").toString() == digestOf(f, 1),
          "the same gesture on an equal drawing gave another drawing");
  params.insert("expected_revision", f.document.revisionText());
  const auto second = call(f.context, "brush.stroke", [&] {
    QJsonObject p = params;
    p.insert("dry_run", true);
    return p;
  }());
  require(second.value("output_digest") == first.value("output_digest"),
          "the engine output is not repeatable");
}

void refusals(const Fixture& f) {
  QJsonObject params = strokeParams(f, 1);
  QJsonArray samples = curve(true);
  QJsonObject late   = samples.at(3).toObject();
  late.insert("t_ms", 1.0);
  samples.replace(3, late);
  QJsonObject p = params;
  p.insert("samples", samples);
  rejects(f, "brush.stroke", p, "invalid_params", "decreasing time");
  p = params;
  p.insert("pressure_input", "none");
  rejects(f, "brush.stroke", p, "invalid_params", "unexpected pressure");
  p = params;
  p.insert("samples", curve(false));
  rejects(f, "brush.stroke", p, "invalid_params", "missing pressure");
  rejects(f, "brush.stroke", withBrush(params, "style_id", 4000),
          "unsupported_style", "absent style");
  rejects(f, "brush.stroke",
          withBrush(params, "size", QJsonObject{{"min", 9}, {"max", 2}}),
          "invalid_params", "size min above max");
  rejects(f, "brush.stroke",
          withBrush(withBrush(params, "paint_mode", "paint_fills"), "art_layer",
                    "colour_art"),
          "invalid_params", "paint mode without width");
}

void budgetRefusal(const Fixture& f) {
  QJsonObject params = withBrush(strokeParams(f, 1), "fitting",
                                 QJsonObject{{"pixel_size", 0.05}});
  QJsonArray farSamples;
  for (int i = 0; i < 4; ++i)
    farSamples.append(QJsonObject{
        {"x", i % 2 ? 30000 : -30000}, {"y", 0}, {"t_ms", i}, {"pressure", 1}});
  params.insert("samples", farSamples);
  rejects(f, "brush.stroke", params, "resource_limit", "point budget");
}

QJsonObject eraseParams(const Fixture& f, int drawing,
                        const QJsonObject& eraser) {
  return {{"document_id", f.document.id},
          {"expected_revision", f.document.revisionText()},
          {"operation_id", "erase-test"},
          {"level_id", f.levelId},
          {"drawing_id", drawingId(drawing)},
          {"sharing", "all_exposures"},
          {"eraser", eraser}};
}

QJsonArray box(double x0, double y0, double x1, double y1) {
  return {QJsonObject{{"x", x0}, {"y", y0}}, QJsonObject{{"x", x1}, {"y", y0}},
          QJsonObject{{"x", x1}, {"y", y1}}, QJsonObject{{"x", x0}, {"y", y1}}};
}

QJsonArray verticalLine(double x, double y0, double y1) {
  QJsonArray samples;
  for (int i = 0; i <= 12; ++i)
    samples.append(QJsonObject{
        {"x", x}, {"y", y0 + (y1 - y0) * i / 12.0}, {"t_ms", 4.0 * i}});
  return samples;
}

int addStyle(const Fixture& f, int red);

void vectorErasers(const Fixture& f) {
  const int other = addStyle(f, 120);
  const QJsonObject normal{
      {"engine", "vector"},
      {"mode", "normal"},
      {"size", 20},
      {"selective_style_id", other},
      {"samples", verticalLine(0, -10, 50)},
      {"fitting", QJsonObject{{"pixel_size", 1}}},
  };
  auto result = call(f.context, "brush.erase", eraseParams(f, 1, normal));
  require(!f.context.mutationStarted() &&
              result.value("vector").toObject().value("strokes_removed") == 0,
          "a selective erase of another style changed the drawing");
  QJsonObject all = normal;
  all.insert("selective_style_id", QJsonValue());
  result = call(f.context, "brush.erase", eraseParams(f, 1, all));
  const QJsonObject cut = result.value("vector").toObject();
  require(f.context.mutationStarted() &&
              cut.value("strokes_removed").toInt() == 1 &&
              cut.value("strokes_split").toInt() >= 1,
          "the eraser did not cut the stroke");
  require(digestOf(f, 1) == result.value("content_digest").toString(),
          "the erased drawing was not published");
  const QJsonObject area{
      {"engine", "vector"},
      {"mode", "area"},
      {"polygon", box(-80, -20, 80, 50)},
      {"invert", false},
      {"selective_style_id", QJsonValue()},
  };
  result = call(f.context, "brush.erase", eraseParams(f, 2, area));
  require(result.value("vector").toObject().value("stroke_count_after") == 0,
          "the area eraser left the stroke inside it");
  QJsonObject flat = area;
  flat.insert("polygon", QJsonArray{QJsonObject{{"x", 1}, {"y", 1}},
                                    QJsonObject{{"x", 1}, {"y", 1}},
                                    QJsonObject{{"x", 2}, {"y", 2}}});
  rejects(f, "brush.erase", eraseParams(f, 1, flat), "unsupported_geometry",
          "degenerate polygon");
  QJsonObject absent = area;
  absent.insert("selective_style_id", 4000);
  rejects(f, "brush.erase", eraseParams(f, 1, absent), "unsupported_style",
          "absent selective style");
}

void toonzRasterErasers(const Fixture& f, int style, int another) {
  QJsonObject hard{{"engine", "toonz_raster"},
                   {"mode", "normal"},
                   {"size", 9},
                   {"hardness", 100},
                   {"pencil", false},
                   {"target", "lines"},
                   {"selective_style_id", another},
                   {"samples", verticalLine(30, 10, 50)}};
  auto result = call(f.context, "brush.erase.raster", eraseParams(f, 2, hard));
  require(result.value("raster").toObject().value("changed_pixels").toInt() > 0,
          "the hard eraser erased nothing of its style");
  QJsonObject soft = hard;
  soft.insert("hardness", 40);
  soft.insert("selective_style_id", style);
  soft.insert("target", "lines_and_areas");
  soft.insert("samples", verticalLine(20, 5, 40));
  result = call(f.context, "brush.erase.raster", eraseParams(f, 2, soft));
  require(result.value("raster").toObject().value("changed_pixels").toInt() > 0,
          "the soft eraser erased nothing");
  const QJsonObject area{{"engine", "toonz_raster"},
                         {"mode", "area"},
                         {"polygon", box(1, 1, 3, 3)},
                         {"invert", true},
                         {"pencil", true},
                         {"target", "lines_and_areas"},
                         {"selective_style_id", QJsonValue()}};
  result = call(f.context, "brush.erase.raster", eraseParams(f, 2, area));
  require(f.context.mutationStarted(), "the inverted area erased nothing");
  result = call(f.context, "brush.erase.raster", eraseParams(f, 2, area));
  require(!f.context.mutationStarted() &&
              result.value("raster").toObject().value("changed_pixels") == 0,
          "erasing an empty drawing again changed it");
}

void fullColorErasers(const Fixture& f) {
  const QJsonObject normal{{"engine", "fullcolor"},
                           {"mode", "normal"},
                           {"size", 8},
                           {"hardness", 100},
                           {"opacity", 100},
                           {"samples", verticalLine(30, 10, 50)}};
  auto result =
      call(f.context, "brush.erase.raster", eraseParams(f, 1, normal));
  require(result.value("raster").toObject().value("changed_pixels").toInt() > 0,
          "the raster eraser erased nothing");
  const QJsonObject area{{"engine", "fullcolor"},
                         {"mode", "area"},
                         {"polygon", box(0, 0, 20, 64)},
                         {"invert", false}};
  result = call(f.context, "brush.erase.raster", eraseParams(f, 2, area));
  require(result.value("raster").toObject().value("changed_pixels").toInt() > 0,
          "the raster area eraser erased nothing");
}

Fixture rasterFixture(Context& context, Document& document,
                      const QString& format) {
  const auto created    = executeScene(context, "level.create",
                                       {{"document_id", document.id},
                                        {"name", "Paper " + format},
                                        {"format", format}})
                              .toObject();
  const QString levelId = created.value("level_id").toString();
  for (int number : {1, 2}) {
    context.resetMutationStarted();
    executeDrawing(context, "drawing.create",
                   {{"document_id", document.id},
                    {"level_id", levelId},
                    {"drawing_id", drawingId(number)},
                    {"format", format},
                    {"width", 64},
                    {"height", 64},
                    {"dpi", 72}});
  }
  return {context, document, levelId,
          document.level(levelId)->getSimpleLevel()};
}

int addStyle(const Fixture& f, int red) {
  f.context.resetMutationStarted();
  return executeDrawing(
             f.context, "palette.create_style",
             {{"document_id", f.document.id},
              {"level_id", f.levelId},
              {"name", QString("Ink %1").arg(red)},
              {"color",
               QJsonObject{{"r", red}, {"g", 0}, {"b", 0}, {"a", 255}}}})
      .toObject()
      .value("style_id")
      .toInt();
}

QJsonArray rasterLine(double y, double x0, double x1) {
  QJsonArray samples;
  for (int i = 0; i <= 10; ++i)
    samples.append(QJsonObject{
        {"x", x0 + (x1 - x0) * i / 10.0}, {"y", y}, {"t_ms", 5.0 * i}});
  return samples;
}

QJsonObject rasterParams(const Fixture& f, int drawing,
                         const QJsonObject& brush, const QJsonArray& samples) {
  QJsonObject params = strokeParams(f, drawing);
  params.insert("brush", brush);
  params.insert("samples", samples);
  params.insert("pressure_input", "none");
  return params;
}

QJsonObject toonzBrush(int style, int hardness, bool pencil) {
  return {{"engine", "toonz_raster"},
          {"style_id", style},
          {"size", QJsonObject{{"min", 3}, {"max", 5}}},
          {"hardness", hardness},
          {"smooth", 0},
          {"pencil", pencil},
          {"pressure_sensitivity", false},
          {"draw_order", "over_all"},
          {"lock_alpha", false}};
}

QJsonObject fullColorBrush() {
  return {{"engine", "fullcolor"},
          {"color", QJsonObject{{"r", 20}, {"g", 90}, {"b", 200}, {"a", 255}}},
          {"size", QJsonObject{{"min", 3}, {"max", 7}}},
          {"hardness", 80},
          {"opacity", QJsonObject{{"min", 100}, {"max", 100}}},
          {"pressure_sensitivity", false},
          {"lock_alpha", false}};
}

// The Toonz raster builder called directly with the tool's cursor centring
// (half a pixel on an even raster) and Pencil rounding.
class ToonzDirect final : public ToonzRasterBrush::GestureOwner {
public:
  ToonzRasterBrush::Start start;
  ToonzRasterBrush::PointSettings point;
  ToonzRasterBrush::Gesture gesture;
  ToonzDirect() : gesture(*this, 0) {}
  ToonzRasterBrush::PointSettings gestureSettings() override { return point; }
  TToonzImageP gestureSourceImage() override { return point.image; }
  void gestureBusy(bool busy) override {
    if (busy) {
      gesture.setActive(true);
      gesture.prepareRasters(point.image);
      gesture.begin(start);
      return;
    }
    TRect affected;
    delete gesture.takeTiles(affected);
    gesture.end();
  }
};

QString toonzDirectDigest(const Fixture& f, int style,
                          const QJsonArray& samples) {
  TToonzImageP image(f.level->getFrame(TFrameId(2), false)->cloneImage());
  ToonzDirect direct;
  direct.point.image      = image;
  direct.point.offset     = TPointD(-0.5, -0.5);
  direct.point.minSize    = 3;
  direct.point.maxSize    = 5;
  direct.point.pressure   = false;
  direct.point.brushPad   = ToolUtils::getBrushPad(5, 1.0);
  direct.start.image      = image;
  direct.start.styleId    = style;
  direct.start.engine     = ToonzRasterBrush::PencilEngine;
  direct.start.realPencil = true;
  ToonzRasterBrush::GestureSetup setup;
  setup.assistants = false;
  direct.gesture.setup(setup);
  const TPointD center = image->getRaster()->getCenterD();
  for (int i = 0; i < samples.size(); ++i) {
    const QJsonObject s = samples.at(i).toObject();
    const TPointD p =
        TPointD(s.value("x").toDouble(), s.value("y").toDouble()) - center;
    direct.gesture.manager().trackEvent(
        0, 0, TPointD(std::round(p.x - 0.5), std::round(p.y - 0.5)), 1.0,
        TPointD(), false, false, i + 1 == samples.size(),
        1000000000 +
            TTimerTicks(std::llround(s.value("t_ms").toDouble() * 1e6)));
    direct.gesture.manager().processTracks();
  }
  TRect savebox;
  TRop::computeBBox(image->getRaster(), savebox);
  image->setSavebox(savebox);
  return drawingContentDigest(TImageP(image.getPointer()));
}

void toonzRasterStrokes(Context& context, Document& document) {
  const Fixture f   = rasterFixture(context, document, "toonzRaster");
  const int style   = addStyle(f, 200);
  const int another = addStyle(f, 40);
  rejects(f, "brush.stroke", strokeParams(f, 1), "unsupported_type",
          "vector engine on a raster drawing");
  const QJsonArray line = rasterLine(20.5, 8, 56);
  const QString direct  = toonzDirectDigest(f, style, line);
  const auto pencil =
      call(context, "brush.stroke.raster",
           rasterParams(f, 2, toonzBrush(style, 100, true), line));
  require(pencil.value("content_digest").toString() == direct,
          "the Toonz raster stroke differs from the builder's");
  const QJsonObject raster = pencil.value("raster").toObject();
  require(raster.value("changed_pixels").toInt() > 0, "pencil painted nothing");
  require(raster.value("changed_rect").toObject().value("y").toInt() >= 17,
          "the stroke is not where the samples are");
  // Hardness below 100, Smooth and Palette Order: paths no tool test runs
  // without an application.
  QJsonObject soft = toonzBrush(another, 40, false);
  soft.insert("smooth", 6);
  soft.insert("draw_order", "palette_order");
  const auto blurred = call(context, "brush.stroke.raster",
                            rasterParams(f, 2, soft, rasterLine(30, 8, 56)));
  require(
      blurred.value("raster").toObject().value("changed_pixels").toInt() > 0,
      "the soft brush painted nothing");
  require(digestOf(f, 2) == blurred.value("content_digest").toString(),
          "the soft stroke was not published");
  QJsonObject mypaintless = toonzBrush(4000, 100, true);
  rejects(f, "brush.stroke.raster", rasterParams(f, 1, mypaintless, line),
          "unsupported_style", "absent raster style");
  toonzRasterErasers(f, style, another);
}

void fullColorStrokes(Context& context, Document& document) {
  const Fixture f       = rasterFixture(context, document, "rgba8");
  const QJsonArray line = rasterLine(32, 6, 58);
  const auto first      = call(context, "brush.stroke.raster",
                               rasterParams(f, 1, fullColorBrush(), line));
  const auto second     = call(context, "brush.stroke.raster",
                               rasterParams(f, 2, fullColorBrush(), line));
  require(first.value("raster").toObject().value("changed_pixels").toInt() > 0,
          "the raster brush painted nothing");
  require(first.value("output_digest") == second.value("output_digest") &&
              first.value("content_digest") == second.value("content_digest"),
          "the raster brush is not repeatable");
  fullColorErasers(f);
}

void assistanceRefusals(const Fixture& f);

QJsonObject inlinePoint(const char* name, double x, double y) {
  return {{"name", name}, {"x", x}, {"y", y}};
}

QJsonObject inlineAssistance(const QJsonArray& replicators,
                             const QJsonArray& assistants) {
  QJsonArray objects = replicators;
  for (const QJsonValue& assistant : assistants) objects.append(assistant);
  return {{"mode", "inline"},
          {"objects", objects},
          {"magnetism", 1},
          {"guide_screen_scale", 1}};
}

QJsonObject lineSpec() {
  return {{"type", "line"},
          {"points",
           QJsonArray{inlinePoint("a", -40, -10), inlinePoint("b", 40, 10)}},
          {"fields", QJsonArray()}};
}

QJsonObject mirrorSpec(double x) {
  return {
      {"type", "mirror"},
      {"points", QJsonArray{inlinePoint("a", x, 0), inlinePoint("b", x, -50)}},
      {"fields", QJsonArray()}};
}

TMetaObjectP nativeObject(const char* type, const TPointD& a,
                          const TPointD& b) {
  TMetaObjectP object(new TMetaObject(std::string(type)));
  TAssistantBase* handler = object->getHandler<TAssistantBase>();
  require(handler, "meta object type not registered");
  handler->setDefaults();
  handler->movePoint(TStringId("a"), a);
  handler->movePoint(TStringId("b"), b);
  return object;
}

// The builder with the assistance given as a drawing, as the editor-free
// check of brushstroke_test gives it.
QString assistedDirectDigest(const Fixture& f, int drawing,
                             const TMetaObjectP& object) {
  Direct direct(
      TVectorImageP(f.level->getFrame(TFrameId(drawing), false)->cloneImage()));
  direct.point.minSize = 2;
  direct.point.maxSize = 8;
  VectorBrush::GestureSetup setup;
  setup.pixelSize  = 1;
  setup.cameraDpi  = f.document.scene->getCurrentCamera()->getDpi().x;
  setup.assistants = true;
  auto* meta       = new TMetaImage;
  {
    TMetaImage::Writer writer(*meta);
    writer->push_back(object);
  }
  auto source = std::make_shared<TModifierAssistants::FixedSource>();
  source->sources.push_back({TImageP(meta), TAffine()});
  TReplicator::scanReplicators(source->sources, nullptr, &setup.replicators,
                               true);
  direct.gesture.setAssistantSource(source);
  direct.gesture.setup(setup);
  const QJsonArray samples = curve(true);
  for (int i = 0; i < samples.size(); ++i) {
    const QJsonObject s = samples.at(i).toObject();
    direct.gesture.manager().trackEvent(
        1, 0, TPointD(s.value("x").toDouble(), s.value("y").toDouble()),
        s.value("pressure").toDouble(), TPointD(), true, false,
        i + 1 == samples.size(),
        1000000000 +
            TTimerTicks(std::llround(s.value("t_ms").toDouble() * 1e6)));
    direct.gesture.manager().processTracks();
  }
  const auto canonical = VectorBase::canonicalVector(
      f.context, direct.image, f.level->getPalette(), TFrameId(drawing));
  return drawingContentDigest(TImageP(canonical.image.getPointer()));
}

void assistedStrokes(Context& context, Document& document) {
  const Fixture f    = vectorFixture(context, document);
  QJsonObject params = strokeParams(f, 1);
  params.insert("assistance", inlineAssistance({}, {lineSpec()}));
  const QString line = assistedDirectDigest(
      f, 1, nativeObject("assistantLine", TPointD(-40, -10), TPointD(40, 10)));
  auto result = call(context, "brush.stroke", params);
  require(result.value("content_digest").toString() == line,
          "the inline line assistant differs from the builder's");
  const QJsonObject reported = result.value("assistance").toObject();
  require(reported.value("mode") == "inline" &&
              reported.value("multiplier").toInt() == 1 &&
              reported.value("fingerprint").toString().startsWith("sha256:"),
          "the assistance is not reported");
  params = strokeParams(f, 2);
  params.insert("assistance", inlineAssistance({mirrorSpec(3)}, {}));
  const QString mirror = assistedDirectDigest(
      f, 2, nativeObject("replicatorMirror", TPointD(3, 0), TPointD(3, -50)));
  result = call(context, "brush.stroke", params);
  require(result.value("content_digest").toString() == mirror &&
              result.value("assistance").toObject().value("multiplier") == 2,
          "the inline mirror replicator differs from the builder's");
  require(result.value("vector")
                  .toObject()
                  .value("strokes_added")
                  .toArray()
                  .size() == 2,
          "the mirror did not make two strokes");
  assistanceRefusals(f);
}

QJsonObject rangeParams(const Fixture& f, int first, int last) {
  QJsonArray moved;
  for (const QJsonValue& value : curve(true)) {
    QJsonObject sample = value.toObject();
    sample.insert("y", sample.value("y").toDouble() + 12);
    moved.append(sample);
  }
  return {{"document_id", f.document.id},
          {"expected_revision", f.document.revisionText()},
          {"operation_id", "range-test"},
          {"level_id", f.levelId},
          {"sharing", "all_exposures"},
          {"range",
           QJsonObject{{"brush", vectorBrush()},
                       {"first", QJsonObject{{"drawing_id", drawingId(first)},
                                             {"samples", curve(true)}}},
                       {"last", QJsonObject{{"drawing_id", drawingId(last)},
                                            {"samples", moved}}},
                       {"curve", "linear"},
                       {"include_first", true},
                       {"include_last", true},
                       {"pressure_input", "samples"}}}};
}

void rangeStrokes(Context& context, Document& document) {
  const Fixture f = vectorFixture(context, document);
  for (int number : {3, 4}) {
    context.resetMutationStarted();
    executeDrawing(context, "drawing.create",
                   {{"document_id", document.id},
                    {"level_id", f.levelId},
                    {"drawing_id", drawingId(number)},
                    {"format", "vector"}});
  }
  // Drawing 4 gets the first gesture alone: what the range's first drawing
  // must hold.
  const auto single = call(context, "brush.stroke", strokeParams(f, 4));
  const auto range  = call(context, "brush.stroke.range", rangeParams(f, 1, 3));
  require(context.mutationStarted(), "the range published nothing");
  const QJsonArray drawings = range.value("drawings").toArray();
  require(drawings.size() == 3, "the range did not draw on three drawings");
  for (int i = 0; i < 3; ++i) {
    const QJsonObject drawing = drawings.at(i).toObject();
    require(
        drawing.value("strokes_added").toInt() == 1 &&
            drawing.value("t").toDouble() == i * 0.5 &&
            drawing.value("content_digest").toString() == digestOf(f, i + 1),
        "a range drawing is not as reported");
  }
  require(digestOf(f, 1) == single.value("content_digest").toString(),
          "the range's first drawing differs from the same gesture alone");
  require(digestOf(f, 2) != digestOf(f, 1) && digestOf(f, 2) != digestOf(f, 3),
          "the middle drawing is not interpolated");
  rejects(f, "brush.stroke.range", rangeParams(f, 2, 2), "invalid_params",
          "a range of one drawing");
  QJsonObject inside = rangeParams(f, 1, 3);
  QJsonObject spec   = inside.value("range").toObject();
  QJsonObject brush  = spec.value("brush").toObject();
  brush.insert("paint_mode", "paint_inside");
  spec.insert("brush", brush);
  inside.insert("range", spec);
  // No filled region under the strokes: Paint Inside refuses the range.
  rejects(f, "brush.stroke.range", inside, "unsupported_geometry",
          "paint inside outside any region");
}

// The helper's preset summary: a file the editor wrote is lossless; a file
// with two records of one name keeps both, and the editor would rewrite it.
void presetSummaries(Context& context) {
  QTemporaryDir folder(context.workspace() + "/presets-XXXXXX");
  require(folder.isValid(), "no folder for the preset files");
  Context helper(folder.path(), {});
  const QString input = folder.filePath("input.txt");
  {
    VectorBrushPresetManager manager;
    manager.load(TFilePath(input.toStdWString()));
    VectorBrushData soft(L"Soft");
    soft.m_min = 2, soft.m_max = 9;
    manager.addPreset(soft);
    manager.addPreset(VectorBrushData(L"Hard"));
  }
  QJsonObject summary = brushPresetSummary(helper, "vector");
  require(summary.value("lossless").toBool() &&
              !summary.value("damaged").toBool() &&
              summary.value("records").toArray().size() == 2,
          "the editor's own preset file is not read losslessly");
  const QJsonObject soft = summary.value("records").toArray().at(1).toObject();
  require(soft.value("name") == "Soft" &&
              soft.value("parameters")
                      .toObject()
                      .value("size")
                      .toObject()
                      .value("max")
                      .toDouble() == 9 &&
              soft.value("record_digest").toString().startsWith("sha256:"),
          "a preset record lost its parameters");
  QFile file(input);
  require(file.open(QIODevice::ReadOnly), "cannot read the preset file");
  QByteArray bytes = file.readAll();
  file.close();
  const int first = bytes.indexOf("<brush>"), end = bytes.indexOf("</brush>");
  const QByteArray record = bytes.mid(first, end + 8 - first);
  bytes.insert(end + 8, "\n" + record);
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "cannot write the duplicated preset");
  file.close();
  summary = brushPresetSummary(helper, "vector");
  require(summary.value("records").toArray().size() == 3 &&
              !summary.value("lossless").toBool(),
          "a duplicated name was dropped or the file called lossless");
}

}  // namespace

void runAutomationBrushTests(Context& context) {
  auto& document  = context.addDocument(std::make_unique<ToonzScene>());
  const Fixture f = vectorFixture(context, document);
  refusals(f);
  budgetRefusal(f);
  strokeMatchesBuilder(f);
  repeatIsDeterministic(f);
  vectorErasers(f);
  toonzRasterStrokes(context, document);
  fullColorStrokes(context, document);
  context.removeDocument(document.id);
  auto& assisted = context.addDocument(std::make_unique<ToonzScene>());
  assistedStrokes(context, assisted);
  context.removeDocument(assisted.id);
  auto& ranged = context.addDocument(std::make_unique<ToonzScene>());
  rangeStrokes(context, ranged);
  context.removeDocument(ranged.id);
  presetSummaries(context);
}

}  // namespace GroundzeroAutomation

namespace GroundzeroAutomation {
namespace {

void assistanceRefusals(const Fixture& f) {
  const QJsonObject base = strokeParams(f, 1);
  auto with              = [&](const QJsonObject& assistance) {
    QJsonObject params = base;
    params.insert("assistance", assistance);
    return params;
  };
  QJsonObject jitter = mirrorSpec(3);
  jitter.insert("type", "jitter");
  jitter.insert("points", QJsonArray{inlinePoint("center", 0, 0)});
  rejects(f, "brush.stroke", with(inlineAssistance({jitter}, {})),
          "unsupported_kind", "jitter replicator");
  QJsonObject unknown = lineSpec();
  unknown.insert("points", QJsonArray{inlinePoint("zz", 0, 0)});
  rejects(f, "brush.stroke", with(inlineAssistance({}, {unknown})),
          "invalid_params", "unknown point");
  QJsonObject coincident = lineSpec();
  coincident.insert("points",
                    QJsonArray{inlinePoint("a", 5, 5), inlinePoint("b", 5, 5)});
  rejects(f, "brush.stroke", with(inlineAssistance({}, {coincident})),
          "unsupported_geometry", "coincident points");
  QJsonObject field = lineSpec();
  field.insert("fields",
               QJsonArray{QJsonObject{{"name", "magnetism"}, {"value", 0.5}}});
  rejects(f, "brush.stroke", with(inlineAssistance({}, {field})),
          "invalid_params", "reserved field");
  // Six mirrors: 64 copies, past the multiplier 32.
  QJsonArray mirrors;
  for (int i = 0; i < 6; ++i) mirrors.append(mirrorSpec(3 + i));
  rejects(f, "brush.stroke", with(inlineAssistance(mirrors, {})),
          "resource_limit", "replication multiplier");
}

}  // namespace
}  // namespace GroundzeroAutomation
