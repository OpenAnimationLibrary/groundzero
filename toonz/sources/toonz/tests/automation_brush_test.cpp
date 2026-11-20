#include "automation_brush.h"
#include "automation_drawing.h"
#include "automation_drawing_digest.h"
#include "automation_vector_regions.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"
#include "tools/vectorbrushbuilder.h"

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
  return {{"engine", "vector"},
          {"coordinate_space", "drawing_native"},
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
          {"geometry_policy", "native_pli_roundtrip"}};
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
  const QJsonObject preview = call(f.context, "brush.stroke.preview", [&] {
    QJsonObject p = params;
    p.remove("operation_id");
    return p;
  }());
  require(!f.context.mutationStarted(), "the preview began a change");
  require(digestOf(f, 1) != expected, "the preview changed the drawing");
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
  require(preview.value("strokes").toArray().size() == 1,
          "the preview lists no stroke");
}

void repeatIsDeterministic(const Fixture& f) {
  // Drawing 2 is empty, as drawing 1 was: the same request gives the same
  // engine output and the same drawing.
  QJsonObject params = strokeParams(f, 2);
  const auto first   = call(f.context, "brush.stroke", params);
  require(first.value("content_digest").toString() == digestOf(f, 1),
          "the same gesture on an equal drawing gave another drawing");
  params.insert("expected_revision", f.document.revisionText());
  const auto second = call(f.context, "brush.stroke.preview", [&] {
    QJsonObject p = params;
    p.remove("operation_id");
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
  QJsonArray far;
  for (int i = 0; i < 4; ++i)
    far.append(QJsonObject{
        {"x", i % 2 ? 30000 : -30000}, {"y", 0}, {"t_ms", i}, {"pressure", 1}});
  params.insert("samples", far);
  rejects(f, "brush.stroke", params, "resource_limit", "point budget");
  QJsonObject preview = params;
  preview.remove("operation_id");
  preview.insert("expected_revision", "999999");
  rejects(f, "brush.stroke.preview", preview, "stale_revision",
          "stale preview");
}

void engineMismatch(Context& context, Document& document) {
  const auto created    = executeScene(context, "level.create",
                                       {{"document_id", document.id},
                                        {"name", "Paper"},
                                        {"format", "toonzRaster"}})
                              .toObject();
  const QString levelId = created.value("level_id").toString();
  context.resetMutationStarted();
  executeDrawing(context, "drawing.create",
                 {{"document_id", document.id},
                  {"level_id", levelId},
                  {"drawing_id", drawingId(1)},
                  {"format", "toonzRaster"},
                  {"width", 64},
                  {"height", 64},
                  {"dpi", 72}});
  Fixture f{context, document, levelId,
            document.level(levelId)->getSimpleLevel()};
  QJsonObject params = strokeParams(f, 1);
  rejects(f, "brush.stroke", params, "unsupported_type",
          "vector engine on a raster drawing");
}

}  // namespace

void runAutomationBrushTests(Context& context) {
  auto& document  = context.addDocument(std::make_unique<ToonzScene>());
  const Fixture f = vectorFixture(context, document);
  refusals(f);
  budgetRefusal(f);
  strokeMatchesBuilder(f);
  repeatIsDeterministic(f);
  engineMismatch(context, document);
  context.removeDocument(document.id);
}

}  // namespace GroundzeroAutomation
