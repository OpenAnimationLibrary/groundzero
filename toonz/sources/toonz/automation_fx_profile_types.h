#pragma once

// The FX profile table (fx-finishing S2 table extension, w8-fx-families
// D-FF-7): one row per admitted native effect type. Rows, the parameter kinds a
// family adds, its named constraint evaluators and its recipes are registered
// per family in automation_fx_family_<name>.cpp; the family list is in
// automation_fx_profile_types.cpp. FX lanes add families and rows, never
// fields: a new field is a change to this header, asked of its owner.

#include <QStringList>
#include <QString>

#include <string>
#include <vector>

class TFx;
class TParam;

namespace GroundzeroAutomation {

struct AutomationFxParameterKind;

// The number of admitted types. An admitting slice raises it with census
// claim fx_builtins; the registry test fails when the table differs.
constexpr int kAutomationFxAdmittedTypes = 151;

// Admitted bounds that differ from the native range of a number, point (per
// axis) or integer parameter. A nonzero coefficient makes the parameter an
// extent: coefficient * |value| * render scale pixels pad the effect's input
// and must stay within extentPixels.
struct AutomationFxParameterBound final {
  const char* name;
  double minimum;
  double maximum;
  double extentCoefficient = 0;
  double extentPixels      = 0;
};

// The bound of every number or point parameter of one native measure that has
// no bound of its own, kept inside the native range where there is one.
struct AutomationFxMeasureBound final {
  const char* measure;
  double minimum;
  double maximum;
};

// A string parameter that fx.parameter.* does not show: only its writer tool
// sets it, and admission takes only what the named validator accepts.
struct AutomationFxPrivateParameter final {
  const char* name;
  const char* validator;
  const char* writer;
};

// A parameter held at one value: its schema is a const and any other value is
// OUT_OF_RANGE. Booleans pin 0 or 1, enumerations an item value.
struct AutomationFxPin final {
  const char* name;
  double value;
};

// The enumeration values of a menu the profile admits, a subset of the native
// items.
struct AutomationFxEnumSubset final {
  const char* name;
  std::vector<int> values;
};

// What a node does in a float (128-bpp) pipeline (w8-fx-families section 4).
enum class AutomationFxFloat {
  Float,    // keeps float values
  Wrapper,  // a generator converted to 16-bit at its column wrapper
  Effect,   // an effect that does not enable float
  Palette   // hands palette render data to its Toonz level column
};

// The cross-platform tolerance class (w8-fx-families section 2).
enum class AutomationFxCrossPlatform {
  Arith,       // + - * / and sqrt only
  Libm,        // platform maths library functions
  FontRaster,  // platform glyph rasterizer: layout only
  None         // particles and procedures: no claim
};

// A parameter a row gives a family kind by name: a kind that only some
// parameters of their native type take (a resource reference or a selection
// held in a string parameter), which matching by type cannot tell apart.
struct AutomationFxNamedKind final {
  const char* parameter;
  const char* kind;
};

// One admitted type. Rows are written with the chained setters below, so a
// row names only what differs from the defaults.
struct AutomationFxTypeProfile final {
  AutomationFxTypeProfile(const char* nativeType, int nativeVersion,
                          AutomationFxFloat floatBehaviour,
                          AutomationFxCrossPlatform platformClass);

  const char* type;
  int version;
  AutomationFxFloat floatKind;
  AutomationFxCrossPlatform crossPlatform;
  std::vector<AutomationFxParameterBound> bounds;
  // Ports without which the effect renders nothing or passes its source.
  std::vector<const char*> requiredInputs;
  // Ports a link may not use: fx.connect, fx.port_group.set and the live
  // twins refuse them (PORT_NOT_ADMITTED, reason port_not_admitted); a
  // preflight check refuses a render of a scene that already links one.
  std::vector<const char*> refusedPorts;
  // Named parameter constraint evaluators (PARAMETER_CONSTRAINT).
  std::vector<const char*> constraints;
  // Named render preflight checks (fx_preflight_failed reasons), run by
  // automation_fx_preflight.cpp.
  std::vector<const char*> preflight;
  std::vector<AutomationFxMeasureBound> measureBounds;
  std::vector<AutomationFxPrivateParameter> privateParameters;
  // Parameters fx.parameter.* neither lists nor sets; admission still
  // validates them against their schema.
  std::vector<const char*> hiddenParameters;
  std::vector<AutomationFxPin> pins;
  std::vector<AutomationFxEnumSubset> enumSubsets;
  // Parameters taken by a family kind named by its id.
  std::vector<AutomationFxNamedKind> namedKinds;
  // Integer parameters with constant keys only (D-FF-1), at their native
  // range unless a bound says otherwise: seeds, and holds (frames per step;
  // a native 0 renders every frame).
  std::vector<const char*> seeds;
  std::vector<const char*> holds;
  // stateless, seeded_stateless, or a w8-particles class.
  const char* replayClass = "stateless";
  // time, hold, font, palette, toonz_level_source, single_render_thread,
  // whole_source_domain, particle_replay (a replay class derived per node),
  // particle_cache_source (a cache is stale when its source node changed).
  std::vector<const char*> dependencies;
  // builtin_admitted, or procedure for SeExpr types (w8-procedures).
  const char* admissionClass = "builtin_admitted";
  // fx.catalog lists the parameters only when a call names the type.
  bool parametersOnRequest = false;
  // The live FX tools create and edit the type; false until a live variant
  // is qualified (w8-fx-families section 2, rule 16 of the W7 file map).
  bool live = false;

  AutomationFxTypeProfile& bound(const char* name, double minimum,
                                 double maximum);
  AutomationFxTypeProfile& extent(const char* name, double minimum,
                                  double maximum, double coefficient,
                                  double maximumPixels);
  AutomationFxTypeProfile& requiredInput(const char* port);
  AutomationFxTypeProfile& refusedPort(const char* port);
  AutomationFxTypeProfile& constraint(const char* id);
  AutomationFxTypeProfile& preflightCheck(const char* id);
  AutomationFxTypeProfile& measures(
      const std::vector<AutomationFxMeasureBound>& bounds);
  AutomationFxTypeProfile& privateParameter(const char* name,
                                            const char* validator,
                                            const char* writer);
  AutomationFxTypeProfile& hidden(const char* name);
  AutomationFxTypeProfile& pin(const char* name, double value);
  AutomationFxTypeProfile& enumSubset(const char* name,
                                      const std::vector<int>& values);
  AutomationFxTypeProfile& kind(const char* parameter, const char* kindId);
  AutomationFxTypeProfile& seed(const char* name);
  AutomationFxTypeProfile& hold(const char* name);
  AutomationFxTypeProfile& replay(const char* replayClassName);
  AutomationFxTypeProfile& dependsOn(const char* dependency);
  AutomationFxTypeProfile& admission(const char* className);
  AutomationFxTypeProfile& listParametersOnRequest();
  AutomationFxTypeProfile& liveQualified();
};

// A named cross-parameter rule of one or more types. evaluate throws
// PARAMETER_CONSTRAINT naming the constraint and its parameters.
struct AutomationFxConstraint final {
  const char* id;
  const char* rule;
  // The parameters fx.catalog names beside the rule.
  std::vector<const char*> parameters;
  // Parameters the rule is exact for only on linear segments: they keep
  // linear keys with step 1.
  std::vector<const char*> linearParameters;
  void (*evaluate)(TFx* fx);
};

// A validator of private parameters: validate throws PARAMETER_CONSTRAINT
// when the stored text is not one the writer tool makes.
struct AutomationFxPrivateValidator final {
  const char* id;
  const char* rule;
  void (*validate)(TParam* param, const QString& name);
};

// One family file's registrations.
struct AutomationFxFamily final {
  const char* name;
  std::vector<AutomationFxTypeProfile> types;
  std::vector<AutomationFxConstraint> constraints;
  std::vector<AutomationFxPrivateValidator> privateValidators;
  // Parameter kinds the family adds. A kind with a matches function takes
  // every parameter it matches, before the existing kinds; a kind without one
  // takes only the parameters rows name (AutomationFxTypeProfile::kind).
  std::vector<const AutomationFxParameterKind*> parameterKinds;
  // Recipe documents (JSON text), listed in family order.
  std::vector<const char*> recipes;
};

// The families in catalog order.
const std::vector<const AutomationFxFamily*>& automationFxFamilies();
// Every row in catalog order.
const std::vector<const AutomationFxTypeProfile*>& automationFxTypeProfiles();
// Every admitted type name in catalog order.
const QStringList& automationFxTypeNames();
// The row of a type, or null when the type is not admitted.
const AutomationFxTypeProfile* findAutomationFxTypeProfile(
    const std::string& type);
// The constraint or validator of that id, or null.
const AutomationFxConstraint* findAutomationFxConstraint(const char* id);
const AutomationFxPrivateValidator* findAutomationFxPrivateValidator(
    const char* id);
// The family kind of that id, or null.
const AutomationFxParameterKind* findAutomationFxParameterKind(const char* id);
// The family-added parameter kinds, in family order.
const std::vector<const AutomationFxParameterKind*>&
automationFxFamilyParameterKinds();
// Every family's recipe documents in family order.
std::vector<const char*> automationFxRecipeTexts();

const char* automationFxFloatName(AutomationFxFloat kind);
const char* automationFxCrossPlatformName(AutomationFxCrossPlatform kind);

// Problems of the table itself: duplicate types, constraints, validators or
// kinds, and rows naming a constraint, validator, kind, replay class,
// admission class or dependency nobody declares (recipe ids are checked by
// the recipe engine). Empty when the table is sound.
QStringList automationFxRegistryProblems();

#ifdef BUILD_UI_PORT_TESTS
// Test seam: replaces the family list until the scope ends, so a domain test
// can register a row the product does not have (a seeded row, a malformed
// recipe) and see every reader follow the table.
class ScopedAutomationFxFamilies final {
public:
  explicit ScopedAutomationFxFamilies(
      std::vector<const AutomationFxFamily*> families);
  ~ScopedAutomationFxFamilies();
  ScopedAutomationFxFamilies(const ScopedAutomationFxFamilies&) = delete;
  ScopedAutomationFxFamilies& operator=(const ScopedAutomationFxFamilies&) =
      delete;
};
#endif

}  // namespace GroundzeroAutomation
