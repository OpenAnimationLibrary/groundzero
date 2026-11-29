#include "automation_gradient.h"

#include "automation_drawing.h"
#include "automation_drawing_common.h"
#include "automation_style_keys.h"
#include "automation_vector_regions.h"

#include "tools/gradienthandles.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "tregion.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/toonzscene.h"
#include "toonz/txshlevel.h"
#include "toonz/txshsimplelevel.h"

#include <QJsonArray>

#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error(message);
}

void expectNear(double actual, double expected, const std::string& what,
                double tolerance = 1e-9) {
  require(
      std::fabs(actual - expected) <= tolerance,
      what + ": " + std::to_string(actual) + " != " + std::to_string(expected));
}

QJsonObject rgba(int r, int g, int b, int a = 255) {
  return {{"r", r}, {"g", g}, {"b", b}, {"a", a}};
}

QJsonObject point(double x, double y) { return {{"x", x}, {"y", y}}; }

const QJsonObject kDrawing{{"number", 1}, {"suffix", ""}};

TStroke* square(double x, double y, double size) {
  std::vector<TThickPoint> points{{x, y, 0.5},
                                  {x + size / 2, y, 0.5},
                                  {x + size, y, 0.5},
                                  {x + size, y + size / 2, 0.5},
                                  {x + size, y + size, 0.5},
                                  {x + size / 2, y + size, 0.5},
                                  {x, y + size, 0.5},
                                  {x, y + size / 2, 0.5},
                                  {x, y, 0.5}};
  auto* stroke = new TStroke(points);
  stroke->setStyle(1);
  stroke->setSelfLoop(true);
  return stroke;
}

std::vector<QString>& fixtureDocuments() {
  static std::vector<QString> documents;
  return documents;
}

struct Fixture final {
  Context& context;
  Document* document = nullptr;
  QString levelId;
  TXshSimpleLevel* level = nullptr;
  TPalette* palette      = nullptr;
  int linear             = 0;
  int radial             = 0;

  QJsonObject call(const QString& method, QJsonObject params) {
    params.insert("document_id", document->id);
    params.insert("level_id", levelId);
    context.resetMutationStarted();
    return executeGradient(context, method, params).toObject();
  }

  void refused(const QString& method, const QJsonObject& params,
               const QString& code, const std::string& what) {
    try {
      call(method, params);
    } catch (const Error& error) {
      require(error.code == code, what + ": expected " + code.toStdString() +
                                      ", got " + error.code.toStdString() +
                                      " (" + error.message.toStdString() + ")");
      require(!context.mutationStarted(), what + ": a refusal changed state");
      return;
    }
    throw std::runtime_error(what + ": was not refused");
  }

  VectorBase::RegionSet regions() {
    return VectorBase::drawingRegions(
        *TVectorImageP(level->getFrame(TFrameId(1), false)));
  }

  // A vector.regions handle of the region holding `inside`.
  QString handle(const TPointD& inside) {
    const auto set = regions();
    for (const auto& row : set.rows)
      if (row.region->contains(inside))
        return VectorBase::issueRegionHandle(*document, levelId, kDrawing,
                                             set.topologyDigest, row.key);
    throw std::runtime_error("no region holds the test point");
  }
};

int addStyle(TPalette* palette, TColorStyle* style, const std::wstring& name) {
  style->setName(name);
  const int id = palette->addStyle(style);
  palette->getPage(0)->addStyle(id);
  return id;
}

// A vector level whose drawing 1 has three squares: two filled with the
// linear gradient, one with the radial gradient.
Fixture gradientFixture(Context& context) {
  Fixture fixture{context};
  fixture.document = &context.addDocument(std::make_unique<ToonzScene>());
  fixtureDocuments().push_back(fixture.document->id);
  const auto created = executeScene(context, "level.create",
                                    {{"document_id", fixture.document->id},
                                     {"name", "Gradients"},
                                     {"format", "vector"}})
                           .toObject();
  fixture.levelId    = created.value("level_id").toString();
  fixture.level   = fixture.document->level(fixture.levelId)->getSimpleLevel();
  fixture.palette = fixture.level->getPalette();
  TColorStyle* linear = TColorStyle::create(1138);
  TColorStyle* radial = TColorStyle::create(1139);
  require(linear && radial, "the gradient styles are not registered");
  fixture.linear = addStyle(fixture.palette, linear, L"Sky");
  fixture.radial = addStyle(fixture.palette, radial, L"Sun");
  TVectorImageP image(new TVectorImage());
  image->setPalette(fixture.palette);
  image->addStroke(square(0, 0, 40));
  image->addStroke(square(60, 0, 40));
  image->addStroke(square(0, 60, 20));
  image->findRegions();
  require(image->fill(TPointD(20, 20), fixture.linear) >= 0 &&
              image->fill(TPointD(80, 20), fixture.linear) >= 0 &&
              image->fill(TPointD(10, 70), fixture.radial) >= 0,
          "the fixture squares have no regions");
  fixture.level->setFrame(TFrameId(1), image.getPointer());
  return fixture;
}

QJsonObject gradientParams(int style, const QJsonObject& extra) {
  QJsonObject params{{"style_id", style},
                     {"target", QJsonObject{{"kind", "static"}}},
                     {"param_policy", "native_roundtrip"},
                     {"max_param_error", 0.001},
                     {"style_scope", "all_users_of_style"}};
  for (auto it = extra.begin(); it != extra.end(); ++it)
    params.insert(it.key(), it.value());
  return params;
}

// P-DT-6: a vector level stores each gradient parameter in 16.16 fixed
// point, truncated toward zero; a second round trip changes nothing.
double fixedPoint(double value) {
  const double whole = std::trunc(value);
  return whole +
         std::copysign(std::floor(std::fabs(value - whole) * 65536.0) / 65536.0,
                       value);
}

void serializerPrecision(Context& context) {
  std::unique_ptr<TColorStyle> style(TColorStyle::create(1138));
  const QJsonObject value{{"kind", "linear_gradient"},
                          {"main_color", rgba(10, 20, 30)},
                          {"point_color", rgba(200, 100, 50, 128)},
                          {"angle_deg", 12.3456789},
                          {"x_percent", -33.333333333},
                          {"y_percent", 0.000123456789},
                          {"size", 123.456789}};
  const auto first = Gradients::canonicalValue(context, *style, value, 1.0);
  const QJsonObject stored = Gradients::value(*first.style);
  for (const char* name : {"angle_deg", "x_percent", "y_percent", "size"})
    expectNear(stored.value(name).toDouble(),
               fixedPoint(value.value(name).toDouble()),
               std::string("stored ") + name, 0.0);
  require(first.error > 0 && first.error < 1.0 / 65536,
          "observed parameter error");
  const auto second = Gradients::canonicalStyle(context, *first.style, 0.0);
  require(second.error == 0.0 && Gradients::value(*second.style) == stored,
          "a second round trip changed the canonical value");
  try {
    Gradients::canonicalValue(context, *style, value, 1e-7);
    require(false, "an error past max_param_error was accepted");
  } catch (const Error& error) {
    require(error.code == "invalid_params" &&
                error.details.value("reason") == "param_error",
            "max_param_error refusal");
  }
  QJsonObject outside = value;
  outside.insert("size", 0.5);
  try {
    Gradients::canonicalValue(context, *style, outside, 1.0);
    require(false, "a size below 1 was accepted");
  } catch (const Error& error) {
    require(error.code == "invalid_params" &&
                error.details.value("param") == "size",
            "out-of-range refusal names the parameter");
  }
}

// The handle mapping equals the Gradient Transform tool's for values inside
// the ranges; it refuses rather than clamps, and a flat box is refused.
void handlesMatchGradientHandles() {
  const TRectD box(-10, -5, 30, 15);
  QJsonObject linear{{"kind", "linear_gradient"},
                     {"angle_deg", 0.0},
                     {"x_percent", 0.0},
                     {"y_percent", 0.0},
                     {"size", 100.0}};
  Gradients::applyHandles(
      linear, box,
      {{"center", point(15, 7.5)}, {"head", point(15 + 30, 7.5 + 40)}});
  using namespace GradientHandles;
  LinearParams expected = linearMoveCenter(box, LinearParams(), {15, 7.5});
  expected              = linearDragEnd(box, expected, LinearHead, {45, 47.5});
  expectNear(linear.value("x_percent").toDouble(), expected.x, "linear x");
  expectNear(linear.value("y_percent").toDouble(), expected.y, "linear y");
  expectNear(linear.value("angle_deg").toDouble(), expected.angle,
             "linear angle");
  expectNear(linear.value("size").toDouble(), expected.size, "linear size");
  QJsonObject radial{{"kind", "radial_gradient"},
                     {"x_percent", 0.0},
                     {"y_percent", 0.0},
                     {"radius_percent", 50.0},
                     {"smooth_percent", 50.0}};
  Gradients::applyHandles(radial, box,
                          {{"center", point(0, 0)},
                           {"outer", point(12, 0)},
                           {"inner", point(0, 3)}});
  RadialParams want = radialMoveCenter(box, RadialParams(), {0, 0});
  want              = radialDragOuter(box, want, {12, 0});
  want              = radialDragInner(box, want, {0, 3});
  expectNear(radial.value("radius_percent").toDouble(), want.radius, "radius");
  expectNear(radial.value("smooth_percent").toDouble(), want.smooth, "smooth");
  QJsonObject farHandles = radial;
  Gradients::applyHandles(farHandles, box, {{"center", point(100, 0)}});
  require(farHandles.value("x_percent").toDouble() > 100.0,
          "a handle outside the box was clamped");
  try {
    QJsonObject flat = linear;
    Gradients::applyHandles(flat, TRectD(0, 0, 0, 10),
                            {{"center", point(0, 5)}});
    require(false, "a flat box was accepted");
  } catch (const Error& error) {
    require(error.code == "unsupported_geometry" &&
                error.details.value("cause") == "degenerate_region_bounds",
            "flat box refusal");
  }
}

// P-DT-7: the box the region service reports is TRegion::getBBox(), the box
// TRegionProp gives the outline the renderer draws (tregionprop.cpp).
void regionBoxIsRenderBox(Context& context) {
  auto fixture   = gradientFixture(context);
  const auto set = fixture.regions();
  require(!set.rows.empty(), "no regions");
  for (const auto& row : set.rows)
    require(row.box == row.region->getBBox(), "region box differs");
}

void setEditsEveryUser(Context& context) {
  auto fixture       = gradientFixture(context);
  const QString left = fixture.handle({20, 20});
  const auto result  = fixture.call(
      "palette.gradient.set",
      gradientParams(
          fixture.linear,
          {{"geometry", QJsonObject{{"space", "region_handles_linear"},
                                    {"drawing_id", kDrawing},
                                    {"region_id", left},
                                    {"center", point(20, 20)},
                                    {"head", point(20, 50)}}},
           {"colors", QJsonObject{{"main_color", rgba(0, 0, 255)}}}}));
  require(fixture.context.mutationStarted(), "the edit changed nothing");
  const auto value = result.value("value").toObject();
  expectNear(value.value("angle_deg").toDouble(), 90.0, "angle from the head");
  expectNear(value.value("size").toDouble(), 30.0, "size from the head", 1e-9);
  require(value.value("main_color") == rgba(0, 0, 255), "main color");
  require(result.value("same_drawing_regions").toInt() == 2,
          "both squares use the shared style");
  require(
      result.value("level_usage").toObject().value("source") == "not_computed",
      "no usage job named");
  const auto handles =
      result.value("region").toObject().value("handles").toObject();
  expectNear(handles.value("head").toObject().value("y").toDouble(), 50.0,
             "reported head");
  fixture.call("palette.gradient.set",
               gradientParams(
                   fixture.linear,
                   {{"colors", QJsonObject{{"main_color", rgba(0, 0, 255)}}}}));
  require(!fixture.context.mutationStarted(), "an identical edit changed");
  const QString sun = fixture.handle({10, 70});
  fixture.refused(
      "palette.gradient.set",
      gradientParams(
          fixture.linear,
          {{"geometry", QJsonObject{{"space", "region_handles_linear"},
                                    {"drawing_id", kDrawing},
                                    {"region_id", sun},
                                    {"center", point(10, 70)}}}}),
      "invalid_params", "a region of another style");
  fixture.refused(
      "palette.gradient.set",
      gradientParams(fixture.radial,
                     {{"geometry", QJsonObject{{"space", "native_linear"},
                                               {"size", 10.0}}}}),
      "invalid_params", "a space of the other kind");
  fixture.refused(
      "palette.gradient.set",
      gradientParams(
          fixture.linear,
          {{"geometry", QJsonObject{{"space", "region_handles_linear"},
                                    {"drawing_id", kDrawing},
                                    {"region_id", left},
                                    {"center", point(500, 20)}}}}),
      "invalid_params", "a center far outside the box");
  fixture.refused(
      "palette.gradient.set",
      gradientParams(1,
                     {{"colors", QJsonObject{{"main_color", rgba(1, 1, 1)}}}}),
      "unsupported_style", "a solid style");
  fixture.refused(
      "palette.gradient.set",
      gradientParams(fixture.linear,
                     {{"target", QJsonObject{{"kind", "key"}, {"frame", 3}}},
                      {"colors", QJsonObject{{"main_color", rgba(1, 1, 1)}}}}),
      "missing_key", "a key that does not exist");
}

void isolateGivesOneRegionItsOwnStyle(Context& context) {
  auto fixture = gradientFixture(context);
  TPalette::StyleAnimation keys;
  for (int frame : {0, 10}) {
    TColorStyleP key(fixture.palette->getStyle(fixture.linear)->clone());
    key->setColorParamValue(1, frame ? TPixel32::Blue : TPixel32::Red);
    keys.emplace(frame, TPalette::StyleKey{key, {}});
  }
  fixture.palette->replaceStyleAnimation(
      fixture.linear, keys, *fixture.palette->getStyle(fixture.linear));
  const int styles = fixture.palette->getStyleCount();
  QJsonObject params{{"drawing_id", kDrawing},
                     {"sharing", "all_exposures"},
                     {"region_id", fixture.handle({80, 20})},
                     {"name", "Sky right"},
                     {"page_index", 0},
                     {"animation", "copy"}};
  QJsonObject dry = params;
  dry.insert("dry_run", true);
  const auto preview = fixture.call("vector.region.isolate_style", dry);
  require(!fixture.context.mutationStarted() &&
              fixture.palette->getStyleCount() == styles &&
              !preview.value("changed").toBool(),
          "a dry run changed the document");
  const auto result = fixture.call("vector.region.isolate_style", params);
  const int copy    = result.value("new_style_id").toInt();
  require(copy == styles && result.value("keys_copied").toInt() == 2,
          "the copy and its keys");
  require(result.value("same_drawing_regions_before").toInt() == 2 &&
              result.value("same_drawing_regions_after").toInt() == 1,
          "region counts before and after");
  TPalette* palette = fixture.level->getPalette();
  require(palette->getStyle(copy)->getName() == L"Sky right" &&
              palette->getKeyframeCount(copy) == 2 &&
              palette->getKeyframeCount(fixture.linear) == 2,
          "the source keeps its keys and the copy has its own");
  const auto set = fixture.regions();
  int left = -1, right = -1;
  for (const auto& row : set.rows) {
    if (row.region->contains({20, 20})) left = row.style;
    if (row.region->contains({80, 20})) right = row.style;
  }
  require(left == fixture.linear && right == copy,
          "only the named region changed style");
}

void keysTakeGradientValues(Context& context) {
  auto fixture = gradientFixture(context);
  QJsonObject value{{"kind", "radial_gradient"},
                    {"main_color", rgba(255, 255, 0)},
                    {"point_color", rgba(255, 0, 0)},
                    {"x_percent", 10.0},
                    {"y_percent", -10.0},
                    {"radius_percent", 40.0},
                    {"smooth_percent", 20.0}};
  QJsonObject params{
      {"document_id", fixture.document->id},
      {"level_id", fixture.levelId},
      {"style_id", fixture.radial},
      {"keys", QJsonArray{QJsonObject{{"frame", 0},
                                      {"value", value},
                                      {"timing", "linear"},
                                      {"color_space", "palette_rgb"}}}}};
  try {
    executeStyleKeys(context, "palette.keys.set", params);
    require(false, "a gradient value without param_policy was accepted");
  } catch (const Error& error) {
    require(error.code == "invalid_params", "param_policy refusal");
  }
  params.insert("param_policy", "native_roundtrip");
  params.insert("max_param_error", 0.0);
  const auto set =
      executeStyleKeys(context, "palette.keys.set", params).toObject();
  const auto key =
      set.value("style").toObject().value("keys").toArray()[0].toObject();
  require(key.value("value") == value, "a gradient key reads back");
  require(set.value("max_param_error").toDouble() == 0.0, "no change made");
}

// AM-DT-2-13: palette.create_style makes gradients in vector palettes only,
// and the persistence profile admits them with their keys.
void createdGradientsAreAdmitted(Context& context) {
  auto fixture      = gradientFixture(context);
  const auto create = [&](const QString& levelId, const QString& kind) {
    return executeDrawing(context, "palette.create_style",
                          {{"document_id", fixture.document->id},
                           {"level_id", levelId},
                           {"name", "Made"},
                           {"color", rgba(1, 2, 3)},
                           {"kind", kind}})
        .toObject();
  };
  for (const QString kind : {"linear_gradient", "radial_gradient"}) {
    const int id = create(fixture.levelId, kind).value("style_id").toInt();
    require(
        Gradients::kindName(*fixture.level->getPalette()->getStyle(id)) == kind,
        "palette.create_style did not make a " + kind.toStdString());
  }
  DrawingCommon::validatePaletteProfile(fixture.level->getPalette(), 65535);
  const auto raster = executeScene(context, "level.create",
                                   {{"document_id", fixture.document->id},
                                    {"name", "Paint"},
                                    {"format", "toonzRaster"}})
                          .toObject();
  try {
    create(raster.value("level_id").toString(), "linear_gradient");
    require(false, "a gradient was made in a Toonz raster palette");
  } catch (const Error& error) {
    require(error.code == "unsupported_style" &&
                error.details.value("reason") == "palette_kind",
            "gradients refuse Toonz raster palettes");
  }
}

}  // namespace

void runAutomationGradientTests(Context& context) {
  serializerPrecision(context);
  handlesMatchGradientHandles();
  for (const auto& test :
       {regionBoxIsRenderBox, setEditsEveryUser,
        isolateGivesOneRegionItsOwnStyle, keysTakeGradientValues,
        createdGradientsAreAdmitted}) {
    test(context);
    for (const QString& id : fixtureDocuments()) context.removeDocument(id);
    fixtureDocuments().clear();
  }
  std::cout << "automation-gradient-test: probes P-DT-6 and P-DT-7, handles, "
               "set, isolate, gradient keys PASS"
            << std::endl;
}

}  // namespace GroundzeroAutomation
