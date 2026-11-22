#include "automation_fx_profile_types.h"
#include "automation_fx_parameter_kinds.h"

#include <cstring>
#include <map>
#include <memory>
#include <set>

namespace GroundzeroAutomation {

// The families, each in its own file. A family lane adds its declaration and
// its entry here (a shared append point), in catalog order.
const AutomationFxFamily& automationFxFamilyCore();
const AutomationFxFamily& automationFxFamilyDeformers();
const AutomationFxFamily& automationFxFamilyCel();
const AutomationFxFamily& automationFxFamilyTitles();
const AutomationFxFamily& automationFxFamilyColour();
const AutomationFxFamily& automationFxFamilyProcedural();
const AutomationFxFamily& automationFxFamilyCompositing();
const AutomationFxFamily& automationFxFamilyParticles();
const AutomationFxFamily& automationFxFamilyProcedures();
const AutomationFxFamily& automationFxFamilyFilters();

namespace {

const std::vector<const AutomationFxFamily*>& productFamilies() {
  static const std::vector<const AutomationFxFamily*> families = {
      &automationFxFamilyCore(), &automationFxFamilyDeformers(),
      &automationFxFamilyCel(), &automationFxFamilyTitles(),
      &automationFxFamilyColour(), &automationFxFamilyProcedural(),
      &automationFxFamilyCompositing(), &automationFxFamilyProcedures(),
      &automationFxFamilyFilters(), &automationFxFamilyParticles()};
  return families;
}

// Replay classes rows may name: w8-fx-families section 3 and w8-particles.
const std::set<std::string>& replayClasses() {
  static const std::set<std::string> classes = {"stateless", "seeded_stateless",
                                                "random_access", "sequential"};
  return classes;
}

const std::set<std::string>& admissionClasses() {
  static const std::set<std::string> classes = {"builtin_admitted",
                                                "procedure"};
  return classes;
}

const std::set<std::string>& dependencyNames() {
  static const std::set<std::string> names = {"time",
                                              "hold",
                                              "font",
                                              "palette",
                                              "toonz_level_source",
                                              "single_render_thread",
                                              "whole_source_domain",
                                              "particle_replay",
                                              "particle_cache_source"};
  return names;
}

// The lookups over one family list, rebuilt when the list changes.
struct Registry final {
  std::vector<const AutomationFxFamily*> families;
  std::vector<const AutomationFxTypeProfile*> types;
  QStringList typeNames;
  std::map<std::string, const AutomationFxTypeProfile*> byType;
  std::map<std::string, const AutomationFxConstraint*> constraints;
  std::map<std::string, const AutomationFxPrivateValidator*> validators;
  std::map<std::string, const AutomationFxParameterKind*> kindsById;
  std::vector<const AutomationFxParameterKind*> kinds;
  QStringList duplicates;

  explicit Registry(std::vector<const AutomationFxFamily*> list)
      : families(std::move(list)) {
    for (const AutomationFxFamily* family : families) {
      for (const AutomationFxTypeProfile& profile : family->types) {
        types.push_back(&profile);
        typeNames.append(profile.type);
        if (!byType.emplace(profile.type, &profile).second)
          duplicates.append(QString("type %1 is registered twice")
                                .arg(QString(profile.type)));
      }
      for (const AutomationFxConstraint& constraint : family->constraints)
        if (!constraints.emplace(constraint.id, &constraint).second)
          duplicates.append(QString("constraint %1 is registered twice")
                                .arg(QString(constraint.id)));
      for (const AutomationFxPrivateValidator& validator :
           family->privateValidators)
        if (!validators.emplace(validator.id, &validator).second)
          duplicates.append(QString("validator %1 is registered twice")
                                .arg(QString(validator.id)));
      for (const AutomationFxParameterKind* kind : family->parameterKinds) {
        kinds.push_back(kind);
        if (!kindsById.emplace(kind->id, kind).second)
          duplicates.append(
              QString("kind %1 is registered twice").arg(QString(kind->id)));
      }
    }
  }
};

#ifdef BUILD_UI_PORT_TESTS
std::unique_ptr<Registry>& overridden() {
  static std::unique_ptr<Registry> registry;
  return registry;
}
#endif

const Registry& registry() {
#ifdef BUILD_UI_PORT_TESTS
  if (overridden()) return *overridden();
#endif
  static const Registry product(productFamilies());
  return product;
}

void rowProblems(const AutomationFxTypeProfile& row, const Registry& table,
                 QStringList& problems) {
  const QString type = row.type;
  for (const char* id : row.constraints)
    if (!table.constraints.count(id))
      problems.append(type + " names constraint " + id +
                      ", which no family "
                      "registers");
  for (const AutomationFxPrivateParameter& entry : row.privateParameters)
    if (!table.validators.count(entry.validator))
      problems.append(type + " names validator " + entry.validator +
                      ", which no family registers");
  for (const AutomationFxNamedKind& entry : row.namedKinds)
    if (!table.kindsById.count(entry.kind))
      problems.append(type + " gives " + entry.parameter + " kind " +
                      entry.kind + ", which no family registers");
  if (!replayClasses().count(row.replayClass))
    problems.append(type + " has replay class " + row.replayClass +
                    ", which is not a declared class");
  if (!admissionClasses().count(row.admissionClass))
    problems.append(type + " has admission class " + row.admissionClass +
                    ", which is not a declared class");
  for (const char* dependency : row.dependencies)
    if (!dependencyNames().count(dependency))
      problems.append(type + " depends on " + dependency +
                      ", which is not a declared dependency");
  if (!row.seeds.empty() && std::strcmp(row.replayClass, "stateless") == 0)
    problems.append(type + " has seeds but replay class stateless");
}

}  // namespace

AutomationFxTypeProfile::AutomationFxTypeProfile(
    const char* nativeType, int nativeVersion, AutomationFxFloat floatBehaviour,
    AutomationFxCrossPlatform platformClass)
    : type(nativeType)
    , version(nativeVersion)
    , floatKind(floatBehaviour)
    , crossPlatform(platformClass) {}

AutomationFxTypeProfile& AutomationFxTypeProfile::bound(const char* name,
                                                        double minimum,
                                                        double maximum) {
  bounds.push_back({name, minimum, maximum});
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::extent(const char* name,
                                                         double minimum,
                                                         double maximum,
                                                         double coefficient,
                                                         double maximumPixels) {
  bounds.push_back({name, minimum, maximum, coefficient, maximumPixels});
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::requiredInput(
    const char* port) {
  requiredInputs.push_back(port);
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::refusedPort(
    const char* port) {
  refusedPorts.push_back(port);
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::constraint(const char* id) {
  constraints.push_back(id);
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::preflightCheck(
    const char* id) {
  preflight.push_back(id);
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::measures(
    const std::vector<AutomationFxMeasureBound>& measureList) {
  measureBounds = measureList;
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::privateParameter(
    const char* name, const char* validator, const char* writer) {
  privateParameters.push_back({name, validator, writer});
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::hidden(const char* name) {
  hiddenParameters.push_back(name);
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::pin(const char* name,
                                                      double value) {
  pins.push_back({name, value});
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::enumSubset(
    const char* name, const std::vector<int>& values) {
  enumSubsets.push_back({name, values});
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::kind(const char* parameter,
                                                       const char* kindId) {
  namedKinds.push_back({parameter, kindId});
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::seed(const char* name) {
  seeds.push_back(name);
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::hold(const char* name) {
  holds.push_back(name);
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::replay(
    const char* replayClassName) {
  replayClass = replayClassName;
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::dependsOn(
    const char* dependency) {
  dependencies.push_back(dependency);
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::admission(
    const char* className) {
  admissionClass = className;
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::listParametersOnRequest() {
  parametersOnRequest = true;
  return *this;
}

AutomationFxTypeProfile& AutomationFxTypeProfile::liveQualified() {
  live = true;
  return *this;
}

const std::vector<const AutomationFxFamily*>& automationFxFamilies() {
  return registry().families;
}

const std::vector<const AutomationFxTypeProfile*>& automationFxTypeProfiles() {
  return registry().types;
}

const QStringList& automationFxTypeNames() { return registry().typeNames; }

const AutomationFxTypeProfile* findAutomationFxTypeProfile(
    const std::string& type) {
  const auto& byType = registry().byType;
  const auto found   = byType.find(type);
  return found == byType.end() ? nullptr : found->second;
}

const AutomationFxConstraint* findAutomationFxConstraint(const char* id) {
  const auto& constraints = registry().constraints;
  const auto found        = constraints.find(id);
  return found == constraints.end() ? nullptr : found->second;
}

const AutomationFxPrivateValidator* findAutomationFxPrivateValidator(
    const char* id) {
  const auto& validators = registry().validators;
  const auto found       = validators.find(id);
  return found == validators.end() ? nullptr : found->second;
}

const AutomationFxParameterKind* findAutomationFxParameterKind(const char* id) {
  const auto& kinds = registry().kindsById;
  const auto found  = kinds.find(id);
  return found == kinds.end() ? nullptr : found->second;
}

const std::vector<const AutomationFxParameterKind*>&
automationFxFamilyParameterKinds() {
  return registry().kinds;
}

std::vector<const char*> automationFxRecipeTexts() {
  std::vector<const char*> texts;
  for (const AutomationFxFamily* family : registry().families)
    texts.insert(texts.end(), family->recipes.begin(), family->recipes.end());
  return texts;
}

const char* automationFxFloatName(AutomationFxFloat kind) {
  switch (kind) {
  case AutomationFxFloat::Float:
    return "float";
  case AutomationFxFloat::Wrapper:
    return "wrapper";
  case AutomationFxFloat::Effect:
    return "effect";
  case AutomationFxFloat::Palette:
    return "palette";
  }
  return "float";
}

const char* automationFxCrossPlatformName(AutomationFxCrossPlatform kind) {
  switch (kind) {
  case AutomationFxCrossPlatform::Arith:
    return "arith";
  case AutomationFxCrossPlatform::Libm:
    return "libm";
  case AutomationFxCrossPlatform::FontRaster:
    return "font_raster";
  case AutomationFxCrossPlatform::None:
    return "none";
  }
  return "none";
}

QStringList automationFxRegistryProblems() {
  const Registry& table = registry();
  QStringList problems  = table.duplicates;
  for (const AutomationFxTypeProfile* row : table.types)
    rowProblems(*row, table, problems);
  return problems;
}

#ifdef BUILD_UI_PORT_TESTS
ScopedAutomationFxFamilies::ScopedAutomationFxFamilies(
    std::vector<const AutomationFxFamily*> families) {
  overridden() = std::make_unique<Registry>(std::move(families));
}

ScopedAutomationFxFamilies::~ScopedAutomationFxFamilies() {
  overridden().reset();
}
#endif

}  // namespace GroundzeroAutomation
