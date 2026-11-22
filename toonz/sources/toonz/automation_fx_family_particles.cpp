#include "automation.h"
#include "automation_fx_particles.h"
#include "automation_fx_profile.h"
#include "automation_fx_profile_types.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tfx.h"
#include "tnotanimatableparam.h"
#include "tparamcontainer.h"
#include "tparamset.h"

#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>
#include <cmath>
#include <utility>

// The particles family (w8-particles S5, fx-finishing S5): STD_particlesFx
// with its per-parameter admission, the two replay classes the profile derives
// per node, the budgets and the recipes rain, snow and dust-motes. The Texture
// port takes one level column, the Control ports are never connected, so every
// *_ctrl parameter is pinned to 0. STD_particleCacheFx (S7) is the effect a
// bake produces: seeded_stateless, since its seed picks each particle's
// artwork source and jitters its trail (W7 close, AM-W7PT-1).

namespace GroundzeroAutomation {
namespace {

using Float    = AutomationFxFloat;
using Platform = AutomationFxCrossPlatform;
using Row      = AutomationFxTypeProfile;

const char* const kLiveBudget = "particle_live_budget";
const char* const kDrawBudget = "particle_draw_budget";
constexpr double kLiveLimit   = 5000;
constexpr double kDrawLimit   = 20000;

TDoubleParam* number(TFx* fx, const char* name) {
  auto* param = dynamic_cast<TDoubleParam*>(fx->getParams()->getParam(name));
  if (!param)
    throw Error("internal_error", "A particle effect lacks a parameter.",
                {{"parameter", name}});
  return param;
}

TRangeParam* range(TFx* fx, const char* name) {
  auto* param = dynamic_cast<TRangeParam*>(fx->getParams()->getParam(name));
  if (!param)
    throw Error("internal_error", "A particle effect lacks a parameter.",
                {{"parameter", name}});
  return param;
}

int integer(TFx* fx, const char* name) {
  auto* param = dynamic_cast<TIntParam*>(fx->getParams()->getParam(name));
  if (!param)
    throw Error("internal_error", "A particle effect lacks a parameter.",
                {{"parameter", name}});
  return param->getValue();
}

int menu(TFx* fx, const char* name) {
  auto* param = dynamic_cast<TEnumParam*>(fx->getParams()->getParam(name));
  if (!param)
    throw Error("internal_error", "A particle effect lacks a parameter.",
                {{"parameter", name}});
  return param->getValue();
}

// --- budgets -----------------------------------------------------------------

[[noreturn]] void overBudget(const char* id, const char* message,
                             const QJsonArray& parameters, double value,
                             double limit) {
  throw Error("PARAMETER_CONSTRAINT", message,
              {{"constraint", id},
               {"parameters", parameters},
               {"value", value},
               {"limit", limit}});
}

// The most particles alive at once: the largest birth rate times the longest
// lifetime, each over every frame.
double liveParticles(TFx* fx) {
  return automationParticleCurveExtreme(number(fx, "birth_rate"), true) *
         automationParticleCurveExtreme(range(fx, "lifetime")->getMax().getPointer(),
                                        true);
}

void requireLiveBudget(TFx* fx) {
  const double live = liveParticles(fx);
  if (live <= kLiveLimit) return;
  overBudget(kLiveBudget,
             "The birth rate times the longest lifetime must stay at or "
             "below 5000 live particles.",
             QJsonArray{"birth_rate", "lifetime"}, live, kLiveLimit);
}

// Each live particle draws once, and once more for every trail step.
void requireDrawBudget(TFx* fx) {
  const double longest = automationParticleCurveExtreme(
      range(fx, "trail")->getMax().getPointer(), true);
  const double step =
      std::max(automationParticleCurveExtreme(number(fx, "trail_step"), false),
               1.0);
  const double draws = liveParticles(fx) * (longest / step + 1);
  if (draws <= kDrawLimit) return;
  overBudget(kDrawBudget,
             "Live particles times their trail draws must stay at or below "
             "20000 per frame.",
             QJsonArray{"birth_rate", "lifetime", "trail", "trail_step"}, draws,
             kDrawLimit);
}

// --- replay classes ----------------------------------------------------------

bool exactSegment(TDoubleKeyframe::Type type) {
  return type == TDoubleKeyframe::None || type == TDoubleKeyframe::Constant ||
         type == TDoubleKeyframe::Linear;
}

// Whether a curve holds `value` at every frame. Only constant and linear
// segments between keys at `value` are certain to; a speed or ease segment is
// not counted on.
bool alwaysEqual(TDoubleParam* curve, double value) {
  if (!curve->hasKeyframes()) return curve->getDefaultValue() == value;
  for (int index = 0; index < curve->getKeyframeCount(); ++index) {
    const TDoubleKeyframe& key = curve->getKeyframe(index);
    if (key.m_value != value || !exactSegment(key.m_type) ||
        !exactSegment(key.m_prevType))
      return false;
  }
  return true;
}

bool bothEndsAlways(TRangeParam* param, double value) {
  return alwaysEqual(param->getMin().getPointer(), value) &&
         alwaysEqual(param->getMax().getPointer(), value);
}

// A scale that is one value for every particle at every frame: neither end is
// keyed and the ends agree.
bool staticScale(TRangeParam* param) {
  TDoubleParam* low  = param->getMin().getPointer();
  TDoubleParam* high = param->getMax().getPointer();
  return !low->hasKeyframes() && !high->hasKeyframes() &&
         low->getDefaultValue() == high->getDefaultValue();
}

bool whole(double value) { return value == std::floor(value); }

// A birth rate with no fractional part at any frame: unkeyed and whole, or
// held by constant keys at whole values.
bool wholeBirthRate(TDoubleParam* curve) {
  if (!curve->hasKeyframes()) return whole(curve->getDefaultValue());
  const int count = curve->getKeyframeCount();
  for (int index = 0; index < count; ++index) {
    const TDoubleKeyframe& key = curve->getKeyframe(index);
    if (!whole(key.m_value)) return false;
    if (index + 1 < count && key.m_type != TDoubleKeyframe::Constant)
      return false;
  }
  return true;
}

bool controlPortConnected(TFx* fx) {
  for (int index = 0; index < fx->getInputPortCount(); ++index)
    if (fx->getInputPortName(index).compare(0, 7, "Control") == 0 &&
        fx->getInputPort(index)->isConnected())
      return true;
  return false;
}

// --- rows --------------------------------------------------------------------

// Parameters held at 0 or off: the control images, the gradient reads and the
// native options that sample a control or pick colors per frame.
const char* const kPinnedOff[] = {
    "source_ctrl",        "multi_source",     "source_gradation",
    "lifetime_ctrl",      "speed_ctrl",       "speeda_ctrl",
    "speeda_use_gradient", "perspective_distribution", "scale_ctrl",
    "scale_ctrl_all",     "rot_ctrl",         "gravity_ctrl",
    "friction_ctrl",      "scattering_x_ctrl", "scattering_y_ctrl",
    "opacity_ctrl",       "scale_step_ctrl",  "motion_blur",
    "birth_color_ctrl",   "fadein_color_ctrl", "fadeout_color_ctrl",
    "pick_color_for_every_frame", "collision_ctrl"};

struct Bound final {
  const char* name;
  double minimum;
  double maximum;
};

// The admitted ranges of fx-finishing S5, in the native units of each
// parameter (lengths in fx units, angles in degrees, percentages as typed).
const Bound kBounds[] = {
    {"center", -5000, 5000},
    {"length", 1, 5000},
    {"height", 1, 5000},
    {"birth_rate", 0, 200},
    {"lifetime", 1, 600},
    {"starting_frame", -1000, 1000000},
    {"random_seed", 0, 2147483647},
    {"step", 1, 12},
    {"speed", -200, 200},
    {"speed_angle", -360, 360},
    {"scale", 1, 400},
    {"mass", 0, 10},
    {"rot", -360, 360},
    {"gravity", 0, 100},
    {"gravity_angle", -360, 360},
    {"friction", 0, 100},
    {"wind", -200, 200},
    {"wind_angle", -360, 360},
    {"scattering_x", -100, 100},
    {"scattering_y", -100, 100},
    {"swing", 0, 600},
    {"spin_speed", -360, 360},
    {"spin_random", -360, 360},
    {"spin_swing", 0, 600},
    {"opacity", 0, 100},
    {"trail_opacity", 0, 100},
    {"trail", 0, 8},
    {"trail_step", 0, 8},
    {"scale_step", -5, 5},
    {"fade_in", 0, 600},
    {"fade_out", 0, 600},
    {"birth_color_spread", 0, 255},
    {"fadein_color_spread", 0, 255},
    {"fadeout_color_spread", 0, 255},
    {"fadein_color_range", 0, 600},
    {"fadeout_color_range", 0, 600},
    {"turbulence", 0, 100}};

Row particles(Row row) {
  for (const char* name : kPinnedOff) row.pin(name, 0);
  for (const Bound& bound : kBounds)
    row.bound(bound.name, bound.minimum, bound.maximum);
  return row.requiredInput("Texture1")
      .refusedPort("Control1")
      .seed("random_seed")
      .constraint(kLiveBudget)
      .constraint(kDrawBudget)
      .preflightCheck("particles")
      .replay("sequential")
      .dependsOn("particle_replay")
      .dependsOn("single_render_thread")
      .dependsOn("time");
}

// --- recipes -----------------------------------------------------------------

using Parameters = std::vector<std::pair<const char*, QJsonValue>>;

QJsonObject withDocument(QJsonObject arguments) {
  arguments.insert("document_id", "${input.document_id}");
  return arguments;
}

QJsonObject toolStep(const QString& id, const char* tool,
                     const QJsonObject& arguments) {
  return {{"id", id}, {"tool", tool}, {"arguments", withDocument(arguments)}};
}

QJsonObject setStep(const QString& id, const char* parameter,
                    const QJsonValue& value) {
  return toolStep(id, "fx.parameter.set",
                  {{"fx_id", "${steps.particles.fx_id}"},
                   {"parameter", parameter},
                   {"value", value}});
}

QJsonObject stringInput(const char* name) {
  return {{"name", name},
          {"schema", QJsonObject{{"type", "string"}, {"minLength", 1}}}};
}

QJsonObject integerInput(const char* name, int minimum, int maximum,
                         int fallback) {
  return {{"name", name},
          {"schema", QJsonObject{{"type", "integer"},
                                 {"minimum", minimum},
                                 {"maximum", maximum},
                                 {"default", fallback}}}};
}

QJsonObject pointInput(const char* name, double x, double y) {
  const QJsonObject number{{"type", "number"}, {"minimum", -5000}, {"maximum", 5000}};
  return {{"name", name},
          {"schema", QJsonObject{{"type", "array"},
                                 {"minItems", 2},
                                 {"maxItems", 2},
                                 {"items", number},
                                 {"default", QJsonArray{x, y}}}}};
}

struct Recipe final {
  const char* id;
  const char* title;
  const char* outcome;
  const char* brief;
  int seed;
  // The emission area, which the recipe's inputs override: its centre and its
  // width and height in fx units.
  double centerX;
  double centerY;
  int width;
  int height;
  // The parameters the recipe sets, in order, and the one its first control
  // exposes.
  Parameters parameters;
  const char* control;
  // Whether the node is random_access, so fx.graph reports nothing on it.
  bool random;
};

QJsonArray names(std::initializer_list<const char*> list) {
  QJsonArray array;
  for (const char* name : list) array.append(name);
  return array;
}

QJsonArray steps(const Recipe& recipe) {
  QJsonArray result;
  result.append(toolStep("graph", "fx.graph", {}));
  result.append(toolStep("particles", "fx.create",
                         {{"type", "STD_particlesFx"},
                          {"name", recipe.title},
                          {"frame_count", "${input.frame_count}"}}));
  result.append(toolStep("texture", "fx.connect",
                         {{"fx_id", "${steps.particles.fx_id}"},
                          {"port", "Texture1"},
                          {"source_fx_id", "${input.texture_fx_id}"}}));
  result.append(toolStep("texture_hidden", "fx.terminal.set",
                         {{"fx_id", "${input.texture_fx_id}"},
                          {"enabled", false}}));
  result.append(setStep("set_center", "center", "${input.emission_center}"));
  result.append(setStep("set_length", "length", "${input.emission_width}"));
  result.append(setStep("set_height", "height", "${input.emission_height}"));
  for (const auto& parameter : recipe.parameters)
    result.append(setStep("set_" + QString::fromLatin1(parameter.first),
                          parameter.first, parameter.second));
  result.append(setStep("seeded", "random_seed", "${input.seed}"));
  result.append(toolStep("over", "fx.create",
                         {{"type", "overFx"},
                          {"name", QString(recipe.title) + " over subject"}}));
  result.append(toolStep("falling", "fx.connect",
                         {{"fx_id", "${steps.over.fx_id}"},
                          {"port", "Source1"},
                          {"source_fx_id", "${steps.particles.fx_id}"}}));
  result.append(toolStep("subject", "fx.connect",
                         {{"fx_id", "${steps.over.fx_id}"},
                          {"port", "Source2"},
                          {"source_fx_id", "${input.source_fx_id}"}}));
  result.append(toolStep("output", "fx.connect",
                         {{"fx_id", "${steps.graph.current_output_fx_id}"},
                          {"port", "source"},
                          {"source_fx_id", "${steps.over.fx_id}"}}));
  return result;
}

QJsonArray checks(const Recipe& recipe) {
  const QJsonArray frames{0, 6};
  QJsonArray result;
  if (recipe.random) result.append(QJsonObject{{"kind", "diagnostics_clean"}});
  result.append(QJsonObject{{"kind", "render_alpha_nonempty"},
                            {"frames", QJsonArray{0}}});
  result.append(QJsonObject{{"kind", "frames_differ"}, {"frames", frames}});
  result.append(
      QJsonObject{{"kind", "reopen_pixels_equal"}, {"frames", frames}});
  return result;
}

QString recipeText(const Recipe& recipe) {
  const QString replay =
      recipe.random ? "The node is random_access: a frame renders the same "
                      "in a preview, in any job and after a reopen"
                    : "The node is sequential: a preview of a frame is a "
                      "cold replay, and fx.graph says so";
  const QJsonObject document{
      {"id", recipe.id},
      {"version", 1},
      {"title", recipe.title},
      {"outcome", recipe.outcome},
      {"category", "particles"},
      {"brief", recipe.brief},
      {"required_types", names({"STD_particlesFx", "overFx"})},
      {"required_sources", QJsonArray()},
      {"required_capabilities",
       QJsonObject{{"tools", names({"fx.connect", "fx.create", "fx.graph",
                                    "fx.parameter.set", "fx.terminal.set"})},
                   {"toolsets", names({"core"})},
                   {"grants", names({"draft", "inspect"})}}},
      {"preconditions",
       names({"document_id names an open draft document at its current "
              "revision.",
              "source_fx_id names an effect in that document.",
              "texture_fx_id names a visible level column of that document "
              "that exposes at most 10000 rows: its drawings are the "
              "particles.",
              "emission_center, emission_width and emission_height place "
              "the area the particles are born in, in native fxLength "
              "units; the defaults suit a standard camera."})},
      {"ownership",
       QJsonObject{
           {"creates", names({"particles", "over"})},
           {"edits", names({"document_id"})},
           {"leaves_alone",
            "The subject effect and the texture column keep their own "
            "parameters; the texture column leaves the Xsheet node so its "
            "drawing shows only as particles, and the current output is "
            "reconnected to the over."}}},
      {"inputs",
       QJsonArray{stringInput("document_id"), stringInput("source_fx_id"),
                  stringInput("texture_fx_id"),
                  pointInput("emission_center", recipe.centerX, recipe.centerY),
                  integerInput("emission_width", 1, 5000, recipe.width),
                  integerInput("emission_height", 1, 5000, recipe.height),
                  integerInput("frame_count", 1, 10000, 13),
                  integerInput("seed", 0, 100000, recipe.seed)}},
      {"steps", steps(recipe)},
      {"controls",
       QJsonArray{QJsonObject{{"name", recipe.control},
                              {"step", "particles"},
                              {"parameter", recipe.control}}}},
      {"seeds", QJsonArray{QJsonObject{{"name", "seed"},
                                       {"input", "seed"},
                                       {"step", "particles"},
                                       {"parameter", "random_seed"},
                                       {"default", recipe.seed}}}},
      {"checks", checks(recipe)},
      {"units",
       QJsonObject{
           {"frame_origin", 0},
           {"frames",
            "zero-based scene frames; frame_count is the length of the "
            "particle column in frames; the check frames are 0 and 6"},
           {"lengths", "native fxLength units where a parameter has that "
                       "measure"},
           {"frame_rate", "the scene's, unchanged"}}},
      {"deliverables",
       QJsonArray{QJsonObject{
           {"id", "effect"},
           {"label", "editable"},
           {"from", "steps.particles.fx_id"},
           {"note", "The particles effect, a native effect the client can "
                    "keep editing; its seed is recorded in the render's "
                    "fx_provenance."}}}},
      {"review", QJsonObject{{"kind", "checks"}}},
      {"limits",
       QJsonArray{
           replay + ".",
           "Pixels are exact within one platform identity; nothing is "
           "claimed across platforms, sizes or tilings (w8-fx-families "
           "section 2)."}}};
  return QString::fromUtf8(
      QJsonDocument(document).toJson(QJsonDocument::Compact));
}

const std::vector<Recipe>& recipeDefinitions() {
  static const std::vector<Recipe> recipes{
      {"rain",
       "Rain",
       "Rain falls across the shot over the subject.",
       "Adds a particle generator that emits drops along a line above the "
       "frame and lets gravity pull them down. The drop is the texture "
       "column's drawing. The simulation is seeded; the node is random_access, "
       "so a frame renders the same in a preview, in a job and after a "
       "reopen. The subject effect already exists; the recipe adds a "
       "generator and an over effect and rewires the current output to the "
       "over.",
       11,
       0,
       150,
       600,
       4,
       {{"birth_rate", 8},
        {"lifetime", QJsonArray{60, 60}},
        {"speed", QJsonArray{0, 0}},
        {"top_layer", 1},
        {"gravity", 6},
        {"scale", QJsonArray{60, 60}},
        {"opacity", QJsonArray{50, 100}}},
       "gravity",
       true},
      {"snow",
       "Snow",
       "Snow drifts down across the shot over the subject.",
       "Adds a particle generator that emits flakes along a line above the "
       "frame, pulls them down gently and pushes them sideways with a light "
       "wind. The flake is the texture column's drawing. The simulation is "
       "seeded; the node is random_access. The subject effect already exists; "
       "the recipe adds a generator and an over effect and rewires the "
       "current output to the over.",
       23,
       0,
       150,
       700,
       4,
       {{"birth_rate", 4},
        {"lifetime", QJsonArray{150, 150}},
        {"speed", QJsonArray{0, 0}},
        {"top_layer", 1},
        {"gravity", 1},
        {"wind", 2},
        {"wind_angle", 90},
        {"scale", QJsonArray{80, 80}},
        {"fade_in", 6},
        {"fade_out", 10}},
       "gravity",
       true},
      {"dust-motes",
       "Dust motes",
       "Dust motes hang and wander in the light over the subject.",
       "Adds a particle generator that emits specks inside the frame, lets "
       "them wander with turbulence and fade in and out. Their sizes vary, "
       "and the birth rate is fractional, so the node is sequential: a "
       "preview of a frame is a cold replay, and bake the node (particle "
       "cache) to get random access. The subject effect already exists; the "
       "recipe adds a generator and an over effect and rewires the current "
       "output to the over.",
       5,
       0,
       0,
       500,
       300,
       {{"birth_rate", 2.5},
        {"lifetime", QJsonArray{100, 200}},
        {"speed", QJsonArray{0, 2}},
        {"scale", QJsonArray{40, 100}},
        {"opacity", QJsonArray{20, 60}},
        {"turbulence", 20},
        {"fade_in", 20},
        {"fade_out", 20}},
       "turbulence",
       false}};
  return recipes;
}

// The recipe documents live as long as the registry: the family keeps their
// text as C strings.
const std::vector<const char*>& recipeTexts() {
  static const std::vector<QByteArray> texts = [] {
    std::vector<QByteArray> result;
    for (const Recipe& recipe : recipeDefinitions())
      result.push_back(recipeText(recipe).toUtf8());
    return result;
  }();
  static const std::vector<const char*> pointers = [] {
    std::vector<const char*> result;
    for (const QByteArray& text : texts) result.push_back(text.constData());
    return result;
  }();
  return pointers;
}

// The names of the attributes a cache effect reads, each text of 1 to 64 units.
const char* const kAttributeNames[] = {
    "positionAttribute", "velocityAttribute", "idAttribute",
    "sizeAttribute",     "colorAttribute",    "opacityAttribute",
    "rotationAttribute", "ageAttribute",      "lifetimeAttribute",
    "sourceAttribute",   "drawingAttribute"};

// A particle cache effect (w8-particles S7): its file is a resource of the
// document, its mapping text is written by particles.cache.replace, and its
// stale-source check runs before a render. Numbers the native range leaves
// open are bounded.
Row cacheEffect(Row row) {
  row.kind("cacheFile", "resource_ref")
      .kind("mappingJson", "text")
      .hidden("mappingJson")
      .bound("mappingJson", 0, 8192);
  for (const char* name : kAttributeNames)
    row.kind(name, "text").bound(name, 1, 64);
  return row.bound("startFrame", -1e6, 1e6)
      .bound("timeOffset", -1e6, 1e6)
      .bound("speed", -100, 100)
      .bound("positionX", -1e5, 1e5)
      .bound("positionY", -1e5, 1e5)
      .bound("rotation", -3600, 3600)
      .bound("artworkStart", -1e6, 1e6)
      .bound("artworkSpeed", -100, 100)
      .requiredInput("Artwork1")
      .refusedPort("Placement1")
      .seed("seed")
      .replay("seeded_stateless")
      .preflightCheck("particle_cache")
      .dependsOn("particle_cache_source")
      .dependsOn("time");
}

std::vector<Row> rows() {
  return {particles(Row("STD_particlesFx", 1, Float::Wrapper, Platform::None)),
          cacheEffect(Row("STD_particleCacheFx", 1, Float::Wrapper,
                          Platform::Libm))};
}

}  // namespace

AutomationFxParticleReplay automationFxParticleReplay(TFx* fx) {
  AutomationFxParticleReplay replay;
  const auto fail = [&replay](const char* condition) {
    replay.failed.append(condition);
  };
  if (menu(fx, "top_layer") != 1) fail("top_layer");
  if (!bothEndsAlways(range(fx, "trail"), 0)) fail("trail");
  if (!staticScale(range(fx, "scale"))) fail("scale");
  if (!bothEndsAlways(range(fx, "scale_step"), 0)) fail("scale_step");
  if (integer(fx, "depth_layers") != 1) fail("depth_layers");
  if (!wholeBirthRate(number(fx, "birth_rate"))) fail("birth_rate");
  if (controlPortConnected(fx)) fail("control_port");
  replay.randomAccess = replay.failed.isEmpty();
  return replay;
}

QJsonArray automationFxParticleDiagnostics(TFx* fx) {
  const AutomationFxParticleReplay replay = automationFxParticleReplay(fx);
  if (replay.randomAccess) return {};
  return {QJsonObject{
      {"code", "PARTICLE_SEQUENTIAL_REPLAY"},
      {"conditions", QJsonArray::fromStringList(replay.failed)},
      {"message",
       "This node replays sequentially: a render job's later frames continue "
       "the simulation, so they can differ from a preview of the same "
       "frame, which replays cold. Bake the node (particles.bake.submit) for "
       "random access, or meet the conditions listed."}}};
}

const AutomationFxFamily& automationFxFamilyParticles() {
  static const AutomationFxFamily family{
      "particles",
      rows(),
      {{kLiveBudget,
        "The largest birth rate times the longest lifetime is at most 5000 "
        "live particles.",
        {"birth_rate", "lifetime"},
        {},
        requireLiveBudget},
       {kDrawBudget,
        "Live particles times their trail draws are at most 20000 per frame.",
        {"birth_rate", "lifetime", "trail", "trail_step"},
        {},
        requireDrawBudget}},
      {},
      {},
      recipeTexts()};
  return family;
}

}  // namespace GroundzeroAutomation
