#include "automation.h"
#include "automation_fx.h"
#include "automation_fx_profile.h"
#include "automation_fx_profile_types.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tfx.h"
#include "tnotanimatableparam.h"
#include "tparamcontainer.h"
#include "trasterfx.h"
#include "tzeraryfx.h"

#include <QJsonArray>
#include <QJsonObject>

#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>

// The FX profile table and its registries (F0): the product table is sound
// and counted, what it states about float behaviour matches the native
// effects, and every reader follows the table, shown with rows the product
// does not have (a seeded type, a pinned and a subset parameter, a malformed
// recipe) registered through the test seam.

namespace GroundzeroAutomation {
namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

TFxP create(const std::string& type) {
  std::unique_ptr<TPersist> object(TPersist::create(type));
  auto* fx = dynamic_cast<TFx*>(object.get());
  require(fx, "The registry type " + type + " does not create an effect.");
  object.release();
  return TFxP(fx);
}

void requireCode(const std::function<void()>& action, const QString& code,
                 const std::string& what) {
  try {
    action();
  } catch (const Error& error) {
    require(error.code == code, what + ": expected " + code.toStdString() +
                                    ", got " + error.code.toStdString() + " (" +
                                    error.message.toStdString() + ")");
    return;
  }
  throw std::runtime_error(what + ": expected " + code.toStdString() +
                           ", nothing was thrown");
}

void productTableIsSound() {
  const QStringList problems = automationFxRegistryProblems();
  require(problems.isEmpty(), "The FX profile table has problems: " +
                                  problems.join("; ").toStdString());
  require(int(automationFxTypeProfiles().size()) == kAutomationFxAdmittedTypes,
          "The table admits " +
              std::to_string(automationFxTypeProfiles().size()) +
              " types; kAutomationFxAdmittedTypes says " +
              std::to_string(kAutomationFxAdmittedTypes) +
              ". Raise the constant with census fx_builtins when admitting.");
  require(automationFxProfileTypes().size() == kAutomationFxAdmittedTypes,
          "The catalog type list differs from the table");
  for (const AutomationFxTypeProfile* row : automationFxTypeProfiles())
    for (const char* check : row->preflight)
      require(isAutomationFxPreflightCheck(check),
              std::string(row->type) + " names render preflight check " +
                  check + ", which automation_fx_preflight.cpp does not run");
}

// The stated float behaviour against the native effect: a generator converts
// at its column wrapper, any other effect keeps float only when it enables
// it. Palette types compute nothing themselves.
void floatKindsMatchNative() {
  std::string problems;
  for (const AutomationFxTypeProfile* row : automationFxTypeProfiles()) {
    const TFxP fx            = create(row->type);
    auto* raster             = dynamic_cast<TRasterFx*>(fx.getPointer());
    AutomationFxFloat native = raster && raster->canComputeInFloat()
                                   ? AutomationFxFloat::Float
                                   : AutomationFxFloat::Effect;
    if (dynamic_cast<TZeraryFx*>(fx.getPointer()))
      native = AutomationFxFloat::Wrapper;
    if (row->floatKind == AutomationFxFloat::Palette) continue;
    if (row->floatKind != native)
      problems += std::string(" ") + row->type + " states " +
                  automationFxFloatName(row->floatKind) + ", native is " +
                  automationFxFloatName(native) + ";";
  }
  require(problems.empty(), "Float kinds differ from native:" + problems);
}

AutomationFxFamily seededFamily() {
  AutomationFxTypeProfile blur("STD_blurFx", 1, AutomationFxFloat::Float,
                               AutomationFxCrossPlatform::Arith);
  blur.seed("value").replay("seeded_stateless").pin("useSSE", 1);
  AutomationFxTypeProfile bloom("STD_iwa_BloomFx", 3, AutomationFxFloat::Float,
                                AutomationFxCrossPlatform::Libm);
  bloom.enumSubset("alpha_mode", {0, 2}).hidden("gamma").liveQualified();
  return {"test", {blur, bloom}, {}, {}, {}, {}};
}

void seedKey(TDoubleParam* curve, double frame, double value,
             TDoubleKeyframe::Type type) {
  TDoubleKeyframe key(frame, value);
  key.m_type = type;
  curve->setKeyframe(key);
}

// Provenance, the catalog description, schemas, key shapes and validation
// read the table: a row the product does not have changes all of them.
void readersFollowTheTable() {
  const AutomationFxFamily family = seededFamily();
  ScopedAutomationFxFamilies scope({&family});
  require(automationFxRegistryProblems().isEmpty(), "Seeded table is sound");
  const TFxP blur = create("STD_blurFx");
  auto* value =
      dynamic_cast<TDoubleParam*>(blur->getParams()->getParam("value"));
  value->setDefaultValue(7);
  QJsonObject provenance = automationFxProvenance(blur.getPointer());
  require(provenance.value("replay_class") == "seeded_stateless",
          "Provenance replay class comes from the table");
  require(provenance.value("seeds") == QJsonObject{{"value", 7}},
          "Provenance lists a static seed's value");
  const QJsonObject description = automationFxProfileDescription("STD_blurFx");
  require(description.value("replay_class") == "seeded_stateless" &&
              description.value("seed_parameters") == QJsonArray{"value"},
          "fx.catalog's seeds and replay class come from the table");
  const QJsonObject schema =
      automationFxParameterSchema(blur.getPointer(), value, "value");
  require(schema.value("type") == "integer", "A seed is an integer");
  require(automationFxKeyShape(blur.getPointer(), "value") ==
              AutomationFxKeyShape::Constant,
          "A seed keeps constant keys");
  seedKey(value, 0, 3, TDoubleKeyframe::Linear);
  requireCode([&] { validateAutomationFxProfile(blur.getPointer()); },
              "UNSUPPORTED_PARAMETER", "A linear key on a seed");
  value->deleteKeyframe(0);
  seedKey(value, 0, 3, TDoubleKeyframe::Constant);
  seedKey(value, 10, 9, TDoubleKeyframe::Constant);
  validateAutomationFxProfile(blur.getPointer());
  provenance = automationFxProvenance(blur.getPointer());
  require(provenance.value("seeds") ==
              QJsonObject{
                  {"value", QJsonArray{QJsonArray{0, 3}, QJsonArray{10, 9}}}},
          "Provenance lists a keyed seed's constant keys");
  for (int frame = 20; frame < 20 + 63; ++frame)
    seedKey(value, frame, 1, TDoubleKeyframe::Constant);
  requireCode([&] { validateAutomationFxProfile(blur.getPointer()); },
              "RESOURCE_LIMIT", "A seed with more than 64 keys");
  value->deleteKeyframe(20);
  value->deleteKeyframe(21);
  validateAutomationFxProfile(blur.getPointer());
  auto* sse = blur->getParams()->getParam("useSSE");
  require(automationFxParameterSchema(blur.getPointer(), sse, "useSSE")
                  .value("const") == true,
          "A pinned boolean advertises its constant");
  dynamic_cast<TBoolParam*>(sse)->setValue(false);
  requireCode([&] { validateAutomationFxProfile(blur.getPointer()); },
              "OUT_OF_RANGE", "A pinned parameter at another value");
  const TFxP bloom = create("STD_iwa_BloomFx");
  auto* mode       = bloom->getParams()->getParam("alpha_mode");
  require(automationFxParameterSchema(bloom.getPointer(), mode, "alpha_mode")
                  .value("enum") == QJsonArray{0, 2},
          "An enum subset lists only its values");
  dynamic_cast<TEnumParam*>(mode)->setValue(1);
  requireCode([&] { validateAutomationFxProfile(bloom.getPointer()); },
              "OUT_OF_RANGE", "An enum value outside the subset");
  require(automationFxHiddenParameter(bloom.getPointer(), "gamma") &&
              !automationFxHiddenParameter(bloom.getPointer(), "size"),
          "Hidden parameters come from the table");
  require(!automationFxTypeLive("STD_blurFx") &&
              automationFxTypeLive("STD_iwa_BloomFx"),
          "A row is live only when it says so");
  require(automationFxProfileTypes() ==
              QStringList({"STD_blurFx", "STD_iwa_BloomFx"}),
          "The catalog lists the registered rows");
}

QJsonObject namedSchema(const AutomationFxTypeProfile&, const std::string&,
                        TParam*) {
  return {{"type", "number"}, {"minimum", 0}, {"maximum", 1}};
}

// A family kind without a type match takes only the parameters rows name:
// the row's other parameters of the same native type keep their kinds.
void namedKindsTakeOnlyNamedParameters() {
  static const AutomationFxParameterKind named{
      "test_named", nullptr, namedSchema, nullptr, nullptr,
      nullptr,      nullptr, nullptr,     nullptr, nullptr};
  AutomationFxTypeProfile bloom("STD_iwa_BloomFx", 3, AutomationFxFloat::Float,
                                AutomationFxCrossPlatform::Libm);
  bloom.kind("decay", "test_named");
  const AutomationFxFamily family{"test", {bloom}, {}, {}, {&named}, {}};
  ScopedAutomationFxFamilies scope({&family});
  require(automationFxRegistryProblems().isEmpty(), "Named kind is sound");
  const TFxP fx  = create("STD_iwa_BloomFx");
  auto* decay    = fx->getParams()->getParam("decay");
  auto* gainParm = fx->getParams()->getParam("gain_adjust");
  require(automationFxKindOf(fx.getPointer(), decay, "decay") == &named,
          "A named parameter takes the kind its row names");
  require(
      std::string(
          automationFxKindOf(fx.getPointer(), gainParm, "gain_adjust")->id) ==
          "number",
      "Other parameters of the same native type keep their kind");
  require(automationFxEdit(fx.getPointer(), "decay", 0, false).kind == &named,
          "An edit carries the named kind");
  require(automationFxParameterSchema(fx.getPointer(), decay, "decay")
                  .value("maximum") == 1,
          "The schema comes from the named kind");
  AutomationFxTypeProfile unknown("STD_blurFx", 1, AutomationFxFloat::Float,
                                  AutomationFxCrossPlatform::Arith);
  unknown.kind("value", "no_such_kind");
  const AutomationFxFamily broken{"test", {unknown}, {}, {}, {}, {}};
  ScopedAutomationFxFamilies inner({&broken});
  require(automationFxRegistryProblems().join(" ").contains("no_such_kind"),
          "A row naming an unregistered kind is reported");
}

void unsoundRowsAreReported() {
  AutomationFxTypeProfile row("STD_blurFx", 1, AutomationFxFloat::Float,
                              AutomationFxCrossPlatform::Arith);
  row.constraint("no_such_constraint").replay("no_such_class").seed("value");
  row.dependsOn("no_such_dependency");
  const AutomationFxFamily family{"test", {row, row}, {}, {}, {}, {}};
  ScopedAutomationFxFamilies scope({&family});
  const QString problems = automationFxRegistryProblems().join("\n");
  for (const char* expected : {"registered twice", "no_such_constraint",
                               "no_such_class", "no_such_dependency"})
    require(problems.contains(expected),
            std::string("The registry check reports ") + expected);
}

void recipeFactoryFailsLoudly() {
  const int shipped =
      listAutomationFxRecipes({}).toObject().value("recipes").toArray().size();
  const char* const malformed[] = {R"json({"id": "broken",)json"};
  const AutomationFxFamily broken{
      "test", {}, {}, {}, {}, {std::begin(malformed), std::end(malformed)}};
  {
    ScopedAutomationFxFamilies scope({&broken});
    requireCode([] { listAutomationFxRecipes({}); }, "internal_error",
                "A malformed recipe");
  }
  const char* const twice[] = {R"json({"id": "same"})json",
                               R"json({"id": "same"})json"};
  const AutomationFxFamily repeated{
      "test", {}, {}, {}, {}, {std::begin(twice), std::end(twice)}};
  {
    ScopedAutomationFxFamilies scope({&repeated});
    requireCode([] { listAutomationFxRecipes({}); }, "internal_error",
                "A repeated recipe id");
  }
  require(listAutomationFxRecipes({})
                  .toObject()
                  .value("recipes")
                  .toArray()
                  .size() == shipped,
          "The product recipes return when the seam ends");
}

// A recipe whose required type cannot be built in this worker (the factory
// throws UNAVAILABLE_FX), or is not in the table at all, lists as
// available:false with that type in missing_types; the others stay available
// (FXR-09 F3). The family seam stands in for a build that lacks an effect.
void recipesNameUnavailableTypes() {
  AutomationFxTypeProfile blur("STD_blurFx", 1, AutomationFxFloat::Float,
                               AutomationFxCrossPlatform::Arith);
  AutomationFxTypeProfile absent("STD_noSuchNativeFx", 1,
                                 AutomationFxFloat::Float,
                                 AutomationFxCrossPlatform::Arith);
  const char* const documents[] = {
      R"json({"id": "builds", "category": "test",
              "required_types": ["STD_blurFx"]})json",
      R"json({"id": "lacks-native", "category": "test",
              "required_types": ["STD_blurFx", "STD_noSuchNativeFx"]})json",
      R"json({"id": "not-in-table", "category": "test",
              "required_types": ["STD_glowFx"]})json"};
  const AutomationFxFamily family{
      "test", {blur, absent}, {}, {}, {}, {std::begin(documents),
                                           std::end(documents)}};
  ScopedAutomationFxFamilies scope({&family});
  const QJsonArray recipes =
      listAutomationFxRecipes({}).toObject().value("recipes").toArray();
  require(recipes.size() == 3, "The seam family lists three recipes");
  std::map<QString, QJsonObject> byId;
  for (const QJsonValue& value : recipes)
    byId[value.toObject().value("id").toString()] = value.toObject();
  require(byId["builds"].value("available").toBool() &&
              byId["builds"].value("missing_types").toArray().isEmpty(),
          "A recipe whose types build is available");
  require(!byId["lacks-native"].value("available").toBool() &&
              byId["lacks-native"].value("missing_types").toArray() ==
                  QJsonArray{"STD_noSuchNativeFx"},
          "A type the factory cannot build is named in missing_types");
  require(!byId["not-in-table"].value("available").toBool() &&
              byId["not-in-table"].value("missing_types").toArray() ==
                  QJsonArray{"STD_glowFx"},
          "A type outside the table is named in missing_types");
  const QJsonArray one =
      listAutomationFxRecipes({{"recipe_id", "lacks-native"}})
          .toObject()
          .value("recipes")
          .toArray();
  require(one.size() == 1 &&
              !one[0].toObject().value("available").toBool(),
          "An unavailable recipe is still listed when asked for by id");
}

// Cel boundary blur's support: amount times the repeats the effect rounds
// to, at most 128 at every frame (fx-finishing S2, boundary_blur_support).
void boundaryBlurSupport() {
  const TFxP blur = create("STD_celBoundaryBlurFx");
  auto* amount =
      dynamic_cast<TDoubleParam*>(blur->getParams()->getParam("amount"));
  auto* repeats =
      dynamic_cast<TDoubleParam*>(blur->getParams()->getParam("repeats"));
  amount->setDefaultValue(64);
  repeats->setDefaultValue(2);
  validateAutomationFxProfile(blur.getPointer());
  repeats->setDefaultValue(2.6);
  requireCode([&] { validateAutomationFxProfile(blur.getPointer()); },
              "PARAMETER_CONSTRAINT", "Repeats rounding up past the support");
  repeats->setDefaultValue(2);
  seedKey(amount, 0, 32, TDoubleKeyframe::Linear);
  seedKey(amount, 10, 64, TDoubleKeyframe::Linear);
  seedKey(repeats, 0, 4, TDoubleKeyframe::Linear);
  seedKey(repeats, 10, 2, TDoubleKeyframe::Linear);
  requireCode([&] { validateAutomationFxProfile(blur.getPointer()); },
              "PARAMETER_CONSTRAINT", "A segment whose ends bound past 128");
  repeats->setKeyframe(0, [&] {
    TDoubleKeyframe key = repeats->getKeyframe(0);
    key.m_value         = 2;
    return key;
  }());
  validateAutomationFxProfile(blur.getPointer());
}

}  // namespace

// A refused port is refused by name for its type only (w7-base: the ino blur's
// Reference, w8-fx-families S9b).
void refusedPortsAreRefusedByName() {
  require(!automationFxPortAdmitted("STD_inoBlurFx", "Reference"),
          "The ino blur's Reference port is admitted");
  require(automationFxPortAdmitted("STD_inoBlurFx", "Source"),
          "The ino blur's Source port is refused");
  require(automationFxPortAdmitted("STD_blurFx", "Reference") &&
              automationFxPortAdmitted("no_such_type", "Reference"),
          "A port of another type is refused");
}

// A stored effect at another native version than its row states is refused,
// never admitted under the row's bounds.
void profileVersionIsPinned() {
  const TFxP blur   = create("STD_blurFx");
  const int version = blur->getFxVersion();
  validateAutomationFxProfile(blur.getPointer());
  for (const int other : {version - 1, version + 1}) {
    blur->setFxVersion(other);
    requireCode([&] { validateAutomationFxProfile(blur.getPointer()); },
                "UNSUPPORTED_FX",
                "An effect at native version " + std::to_string(other));
  }
  blur->setFxVersion(version);
  validateAutomationFxProfile(blur.getPointer());
}

void runAutomationFxRegistryTests() {
  productTableIsSound();
  floatKindsMatchNative();
  readersFollowTheTable();
  unsoundRowsAreReported();
  namedKindsTakeOnlyNamedParameters();
  recipeFactoryFailsLoudly();
  recipesNameUnavailableTypes();
  boundaryBlurSupport();
  refusedPortsAreRefusedByName();
  profileVersionIsPinned();
  productTableIsSound();
  std::cout << "automation-fx-registry-test: table, float kinds, readers, "
               "registry problems, recipe factory and recipe availability PASS\n";
}

}  // namespace GroundzeroAutomation
