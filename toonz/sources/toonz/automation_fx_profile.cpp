#include "automation.h"
#include "automation_fx_profile.h"
#include "automation_fx_profile_types.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tfx.h"
#include "tnotanimatableparam.h"
#include "tparamcontainer.h"
#include "tparamset.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>

namespace GroundzeroAutomation {
namespace {

bool named(const char* candidate, const std::string& name) {
  return name == candidate;
}

bool listed(const std::vector<const char*>& names, const std::string& name) {
  return std::any_of(names.begin(), names.end(),
                     [&name](const char* entry) { return named(entry, name); });
}

const AutomationFxTypeProfile& requireProfile(TFx* fx) {
  const AutomationFxTypeProfile* profile =
      findAutomationFxTypeProfile(fx->getFxType());
  if (!profile)
    throw Error("UNSUPPORTED_FX",
                "Effect is outside the builtin automation profile.",
                {{"type", QString::fromStdString(fx->getFxType())}});
  return *profile;
}

const AutomationFxPrivateParameter* findPrivate(
    const AutomationFxTypeProfile& profile, const std::string& name) {
  for (const AutomationFxPrivateParameter& entry : profile.privateParameters)
    if (named(entry.name, name)) return &entry;
  return nullptr;
}

const AutomationFxConstraint& requireConstraint(const char* id) {
  const AutomationFxConstraint* constraint = findAutomationFxConstraint(id);
  if (!constraint)
    throw Error("internal_error",
                "An FX profile row names an unknown "
                "constraint.",
                {{"constraint", id}});
  return *constraint;
}

const AutomationFxPrivateValidator& requireValidator(const char* id) {
  const AutomationFxPrivateValidator* validator =
      findAutomationFxPrivateValidator(id);
  if (!validator)
    throw Error("internal_error",
                "An FX profile row names an unknown "
                "validator.",
                {{"validator", id}});
  return *validator;
}

AutomationFxKeyShape keyShape(const AutomationFxTypeProfile& profile,
                              const std::string& name) {
  if (listed(profile.seeds, name) || listed(profile.holds, name))
    return AutomationFxKeyShape::Constant;
  for (const char* id : profile.constraints)
    if (listed(requireConstraint(id).linearParameters, name))
      return AutomationFxKeyShape::Linear;
  return AutomationFxKeyShape::Any;
}

// A pinned parameter's schema admits its one value: a const, and for numbers
// a range of that value, for menus an enum of it.
QJsonObject pinned(QJsonObject schema, double value) {
  const QString type = schema.value("type").toString();
  if (type == "boolean") {
    schema["const"] = value != 0;
    return schema;
  }
  schema["const"] = type == "integer" ? QJsonValue(int(value)) : value;
  if (schema.contains("enum")) {
    schema["enum"] = QJsonArray{int(value)};
    return schema;
  }
  schema["minimum"] = value;
  schema["maximum"] = value;
  return schema;
}

// A menu of the profile's subset: the native items it lists, in native order.
QJsonObject subset(QJsonObject schema, const std::vector<int>& values) {
  QJsonArray kept, captions;
  const QJsonArray native      = schema.value("enum").toArray();
  const QJsonArray captionList = schema.value("captions").toArray();
  for (int index = 0; index < native.size(); ++index)
    if (std::find(values.begin(), values.end(), native[index].toInt()) !=
        values.end()) {
      kept.append(native[index]);
      captions.append(captionList.at(index));
    }
  schema["enum"]     = kept;
  schema["captions"] = captions;
  return schema;
}

QJsonObject profileSchema(const AutomationFxTypeProfile& profile,
                          const std::string& name, TParam* param) {
  const AutomationFxParameterKind* kind =
      automationFxParameterKind(&profile, name, param);
  if (!kind) return {};
  QJsonObject schema = kind->schema(profile, name, param);
  if (schema.isEmpty()) return schema;
  for (const AutomationFxEnumSubset& entry : profile.enumSubsets)
    if (named(entry.name, name)) schema = subset(schema, entry.values);
  for (const AutomationFxPin& entry : profile.pins)
    if (named(entry.name, name)) schema = pinned(schema, entry.value);
  return schema;
}

void validateStored(const AutomationFxTypeProfile& profile, TParam* param,
                    const QJsonObject& schema, const std::string& name) {
  const QString text = QString::fromStdString(name);
  automationFxParameterKind(&profile, name, param)
      ->validateStored(param, schema, {text, text, keyShape(profile, name)});
}

// Validates one stored parameter of an admitted type: a private one by its
// validator, any other against its schema. False when it is obsolete.
bool validateParameter(const AutomationFxTypeProfile& profile,
                       const TParamVar* entry) {
  if (entry->isObsolete()) return false;
  const std::string& name = entry->getName();
  if (const AutomationFxPrivateParameter* hidden = findPrivate(profile, name)) {
    requireValidator(hidden->validator)
        .validate(entry->getParam(), QString::fromStdString(name));
    return true;
  }
  const QJsonObject schema = profileSchema(profile, name, entry->getParam());
  if (schema.isEmpty())
    throw Error("UNSUPPORTED_PARAMETER",
                "Admitted effect has a parameter outside the profile.",
                {{"parameter", QString::fromStdString(name)}});
  validateStored(profile, entry->getParam(), schema, name);
  return true;
}

QJsonObject constraintDescription(const AutomationFxConstraint& constraint) {
  QJsonArray parameters;
  for (const char* name : constraint.parameters) parameters.append(name);
  return {{"id", constraint.id},
          {"rule", constraint.rule},
          {"parameters", parameters}};
}

// One row per validator of the type's private parameters, naming them.
QJsonArray privateDescriptions(const AutomationFxTypeProfile& profile) {
  QJsonArray rows;
  std::vector<std::string> seen;
  for (const AutomationFxPrivateParameter& entry : profile.privateParameters) {
    if (std::find(seen.begin(), seen.end(), entry.validator) != seen.end())
      continue;
    seen.push_back(entry.validator);
    QJsonArray names;
    for (const AutomationFxPrivateParameter& other : profile.privateParameters)
      if (std::strcmp(other.validator, entry.validator) == 0)
        names.append(other.name);
    rows.append(QJsonObject{{"id", entry.validator},
                            {"rule", requireValidator(entry.validator).rule},
                            {"parameters", names}});
  }
  return rows;
}

QJsonObject missingInput(const std::string& type, const char* port) {
  if (type == "STD_glowFx")
    return {{"code", "GLOW_WITHOUT_LIGHT"},
            {"message",
             "Glow has no Light input; Source passes through unchanged."}};
  return {{"code", "REQUIRED_INPUT_MISSING"},
          {"port", port},
          {"message",
           QString("Connect the %1 input; without it this effect renders "
                   "nothing or passes its source through unchanged.")
               .arg(port)}};
}

// A seed's provenance: its value when unanimated, else its constant keys as
// [frame, value] pairs (at most 64, which admission enforces).
QJsonValue seedValue(TFx* fx, const char* name) {
  auto* curve = dynamic_cast<TDoubleParam*>(fx->getParams()->getParam(name));
  if (auto* integer = dynamic_cast<TIntParam*>(fx->getParams()->getParam(name)))
    return integer->getValue();
  if (!curve)
    throw Error("internal_error", "An FX profile seed is not a number.",
                {{"parameter", name}});
  if (!curve->hasKeyframes()) return curve->getDefaultValue();
  QJsonArray keys;
  for (int index = 0; index < curve->getKeyframeCount(); ++index) {
    const TDoubleKeyframe& key = curve->getKeyframe(index);
    keys.append(QJsonArray{key.m_frame, key.m_value});
  }
  return keys;
}

QJsonArray toonzLevelSourceDiagnostics(TFx* fx) {
  if (automationFxToonzLevelSourceReached(fx)) return {};
  return {QJsonObject{
      {"code", "TOONZ_LEVEL_SOURCE_REQUIRED"},
      {"message",
       "This effect acts only on a Toonz raster or vector level: its Source "
       "chain does not reach one, so it passes the image through unchanged."}}};
}

// The diagnostics a row's dependency brings, each implemented by the family
// that declares the dependency (w7-base, W7: a name -> function table).
using DependencyDiagnostics = QJsonArray (*)(TFx* fx);

const std::map<std::string, DependencyDiagnostics>& dependencyDiagnostics() {
  static const std::map<std::string, DependencyDiagnostics> table{
      {"toonz_level_source", toonzLevelSourceDiagnostics},
      {"font", automationFxFontDiagnostics},
      {"particle_cache_source", automationFxParticleCacheDiagnostics},
      {"particle_replay", automationFxParticleDiagnostics}};
  return table;
}

}  // namespace

QString automationFxProfileName() { return "builtin-2d-v2"; }

const QStringList& automationFxProfileTypes() {
  return automationFxTypeNames();
}

QJsonObject automationFxParameterSchema(TFx* fx, TParam* param,
                                        const std::string& name) {
  return profileSchema(requireProfile(fx), name, param);
}

QJsonObject automationFxChannelSchema(TFx* fx, TParam* param,
                                      const std::string& name, int component) {
  const QJsonObject schema = automationFxParameterSchema(fx, param, name);
  if (schema.isEmpty() || component < 0) return schema;
  if (dynamic_cast<TPixelParam*>(param))
    return {{"type", "number"}, {"minimum", 0}, {"maximum", 1}};
  return schema.value("items").toObject();
}

AutomationFxKeyShape automationFxKeyShape(TFx* fx, const std::string& name) {
  return keyShape(requireProfile(fx), name);
}

AutomationFxEdit automationFxEdit(TFx* fx, const QString& name, int frame,
                                  bool key) {
  const std::string parameter            = name.toStdString();
  const AutomationFxTypeProfile& profile = requireProfile(fx);
  return {frame, key, keyShape(profile, parameter),
          automationFxParameterKind(&profile, parameter,
                                    fx->getParams()->getParam(parameter))};
}

const AutomationFxParameterKind* automationFxKindOf(TFx* fx, TParam* param,
                                                    const std::string& name) {
  return automationFxParameterKind(findAutomationFxTypeProfile(fx->getFxType()),
                                   name, param);
}

bool automationFxHiddenParameter(TFx* fx, const std::string& name) {
  const AutomationFxTypeProfile* profile =
      findAutomationFxTypeProfile(fx->getFxType());
  return profile && listed(profile->hiddenParameters, name);
}

const char* automationFxPrivateWriter(TFx* fx, const std::string& name) {
  const AutomationFxTypeProfile* profile =
      findAutomationFxTypeProfile(fx->getFxType());
  const AutomationFxPrivateParameter* entry =
      profile ? findPrivate(*profile, name) : nullptr;
  return entry ? entry->writer : nullptr;
}

namespace {

// A native side at the type's extreme is unbounded (null).
QJsonValue nativeSide(double value) {
  return std::abs(value) >= 1e300 ? QJsonValue() : QJsonValue(value);
}

QJsonValue rangeObject(const QJsonValue& minimum, const QJsonValue& maximum) {
  return QJsonObject{{"minimum", minimum}, {"maximum", maximum}};
}

TDoubleParam* firstCurve(TParam* param) {
  if (auto* number = dynamic_cast<TDoubleParam*>(param)) return number;
  if (auto* point = dynamic_cast<TPointParam*>(param))
    return automationFxSetChannel(point, 0);
  if (auto* pixel = dynamic_cast<TPixelParam*>(param))
    return automationFxSetChannel(pixel, 0);
  return nullptr;
}

QJsonValue nativeBounds(TParam* param) {
  if (auto* integer = dynamic_cast<TIntParam*>(param)) {
    int minimum = 0, maximum = 0;
    integer->getValueRange(minimum, maximum);
    return rangeObject(nativeSide(minimum <= -2147483647 ? -1e300 : minimum),
                       nativeSide(maximum >= 2147483647 ? 1e300 : maximum));
  }
  TDoubleParam* curve = firstCurve(param);
  double minimum = 0, maximum = 0, step = 0;
  if (!curve || dynamic_cast<TPixelParam*>(param) ||
      !curve->getValueRange(minimum, maximum, step))
    return QJsonValue();
  return rangeObject(nativeSide(minimum), nativeSide(maximum));
}

QJsonValue sliderBounds(TParam* param) {
  TDoubleParam* curve = firstCurve(param);
  double minimum = 0, maximum = 0;
  if (!curve || dynamic_cast<TPixelParam*>(param) ||
      !curve->getUISliderRange(minimum, maximum))
    return QJsonValue();
  return rangeObject(minimum, maximum);
}

QJsonValue admittedBounds(const QJsonObject& schema) {
  const QJsonObject numbers = schema.value("type") == "array"
                                  ? schema.value("items").toObject()
                                  : schema;
  if (!numbers.contains("minimum") || numbers.contains("enum"))
    return QJsonValue();
  return rangeObject(numbers.value("minimum"), numbers.value("maximum"));
}

QJsonArray choices(TParam* param) {
  QJsonArray result;
  if (auto* enumeration = dynamic_cast<TEnumParam*>(param))
    for (int index = 0; index < enumeration->getItemCount(); ++index) {
      int value;
      std::string caption;
      enumeration->getItem(index, value, caption);
      result.append(QJsonObject{{"id", value},
                                {"label", QString::fromStdString(caption)}});
    }
  if (auto* number = dynamic_cast<TDoubleParam*>(param)) {
    const auto& labels = number->getUIChoices();
    for (int index = 0; index < static_cast<int>(labels.size()); ++index)
      result.append(QJsonObject{
          {"id", index}, {"label", QString::fromStdString(labels[index])}});
  }
  return result;
}

QString parameterKind(const AutomationFxParameterKind* kind) {
  return kind ? kind->id : "unsupported";
}

QJsonValue defaultValue(const AutomationFxParameterKind* kind, TParam* param) {
  return kind ? kind->defaultValue(param) : QJsonValue();
}

// Whether the admitted range of a number or point comes from the profile:
// a bound of its own or of its measure.
bool profileBound(TFx* fx, TParam* param, const std::string& name) {
  TDoubleParam* curve = firstCurve(param);
  if (!curve || dynamic_cast<TPixelParam*>(param)) return false;
  const AutomationFxTypeProfile& profile = requireProfile(fx);
  for (const AutomationFxParameterBound& bound : profile.bounds)
    if (named(bound.name, name)) return true;
  for (const AutomationFxMeasureBound& bound : profile.measureBounds)
    if (named(bound.measure, curve->getMeasureName())) return true;
  return false;
}

}  // namespace

QJsonObject automationFxParameterFacts(TFx* fx, TParam* param,
                                       const std::string& name) {
  const QJsonObject schema  = automationFxParameterSchema(fx, param, name);
  const char* source        = schema.isEmpty()                ? "none"
                              : profileBound(fx, param, name) ? "profile"
                                                              : "native";
  TDoubleParam* curve       = firstCurve(param);
  const std::string measure = curve ? curve->getMeasureName() : std::string();
  const AutomationFxParameterKind* kind = automationFxKindOf(fx, param, name);
  QJsonObject result{
      {"kind", parameterKind(kind)},
      {"default", defaultValue(kind, param)},
      {"bounds", QJsonObject{{"admitted", admittedBounds(schema)},
                             {"native", nativeBounds(param)},
                             {"slider", sliderBounds(param)},
                             {"source", source}}},
      {"measure",
       curve ? QJsonValue(QString::fromStdString(measure)) : QJsonValue()},
      {"unit", !curve ? QJsonValue()
               : measure.empty()
                   ? QJsonValue("scalar")
                   : QJsonValue("native_" + QString::fromStdString(measure))}};
  const QJsonArray menu = choices(param);
  if (!menu.isEmpty()) {
    result.insert("choices", menu);
    result.insert("label_is_identity", false);
  }
  return result;
}

void validateAutomationFxProfile(TFx* fx) {
  const AutomationFxTypeProfile& profile = requireProfile(fx);
  if (fx->getFxVersion() != profile.version)
    throw Error(
        "UNSUPPORTED_FX",
        QString("This effect type requires native version %1.")
            .arg(profile.version),
        {{"type", profile.type}, {"native_fx_version", fx->getFxVersion()}});
  TParamContainer* params = fx->getParams();
  for (int index = 0; index < params->getParamCount(); ++index)
    validateParameter(profile, params->getParamVar(index));
  for (const char* id : profile.constraints) requireConstraint(id).evaluate(fx);
}

void clampAutomationFxValues(TFx* fx) {
  const AutomationFxTypeProfile* profile =
      findAutomationFxTypeProfile(fx->getFxType());
  if (!profile || fx->getFxVersion() != profile->version) return;
  TParamContainer* params = fx->getParams();
  for (int index = 0; index < params->getParamCount(); ++index) {
    const TParamVar* entry = params->getParamVar(index);
    if (entry->isObsolete()) continue;
    TParam* param            = entry->getParam();
    const QJsonObject schema = profileSchema(*profile, entry->getName(), param);
    const AutomationFxParameterKind* kind =
        automationFxParameterKind(profile, entry->getName(), param);
    if (schema.isEmpty() || !kind->clamp) continue;
    kind->clamp(param, schema);
  }
}

bool automationFxProfileViolations(TFx* fx, QStringList& violations) {
  const AutomationFxTypeProfile* profile =
      findAutomationFxTypeProfile(fx->getFxType());
  if (!profile || fx->getFxVersion() != profile->version) return false;
  TParamContainer* params = fx->getParams();
  for (int index = 0; index < params->getParamCount(); ++index) {
    const TParamVar* entry = params->getParamVar(index);
    try {
      validateParameter(*profile, entry);
    } catch (const Error&) {
      if (violations.size() < 16)
        violations.append(QString::fromStdString(entry->getName()).left(128));
    }
  }
  for (const char* id : profile->constraints) {
    try {
      requireConstraint(id).evaluate(fx);
    } catch (const Error&) {
      if (violations.size() < 16)
        violations.append("constraint:" + QString(id));
    }
  }
  return true;
}

QJsonObject automationFxProfileDescription(const QString& type) {
  const AutomationFxTypeProfile* profile =
      findAutomationFxTypeProfile(type.toStdString());
  if (!profile)
    throw Error("UNSUPPORTED_FX",
                "Effect is outside the builtin automation profile.",
                {{"type", type}});
  QJsonArray extents, constraints, inputs, seeds;
  for (const AutomationFxParameterBound& bound : profile->bounds)
    if (bound.extentCoefficient > 0)
      extents.append(QJsonObject{{"name", bound.name},
                                 {"coefficient", bound.extentCoefficient},
                                 {"max_px", bound.extentPixels}});
  for (const char* id : profile->constraints)
    constraints.append(constraintDescription(requireConstraint(id)));
  for (const QJsonValue& row : privateDescriptions(*profile))
    constraints.append(row);
  for (const char* port : profile->requiredInputs) inputs.append(port);
  for (const char* seed : profile->seeds) seeds.append(seed);
  return {{"profile_version", profile->version},
          {"seed_parameters", seeds},
          {"constraints", constraints},
          {"extent_parameters", extents},
          {"required_inputs", inputs},
          {"replay_class", profile->replayClass}};
}

QJsonArray automationFxProfileDiagnostics(TFx* fx) {
  QJsonArray result;
  const AutomationFxTypeProfile* profile =
      findAutomationFxTypeProfile(fx->getFxType());
  if (!profile) return result;
  for (const char* port : profile->requiredInputs) {
    TFxPort* input = fx->getInputPort(port);
    if (input && !input->isConnected())
      result.append(missingInput(fx->getFxType(), port));
  }
  for (const char* dependency : profile->dependencies) {
    const auto found = dependencyDiagnostics().find(dependency);
    if (found == dependencyDiagnostics().end()) continue;
    for (const QJsonValue& item : found->second(fx)) result.append(item);
  }
  return result;
}

std::vector<std::string> automationFxDiagnosedDependencies() {
  std::vector<std::string> names;
  for (const auto& entry : dependencyDiagnostics())
    names.push_back(entry.first);
  return names;
}

std::vector<AutomationFxExtent> automationFxExtents(const std::string& type) {
  std::vector<AutomationFxExtent> extents;
  if (const AutomationFxTypeProfile* profile =
          findAutomationFxTypeProfile(type))
    for (const AutomationFxParameterBound& bound : profile->bounds)
      if (bound.extentCoefficient > 0)
        extents.push_back(
            {bound.name, bound.extentCoefficient, bound.extentPixels});
  return extents;
}

int automationFxMaxGroupPorts(const std::string& type) {
  // The image combinations composite their Source group in port order
  // (common/tfx/binaryFx.cpp); 64 bounds one node's inputs.
  static const std::set<std::string> combinations{
      "overFx", "multFx", "screenFx",     "blendFx", "addFx",
      "minFx",  "maxFx",  "colorBurnFx", "colorDodgeFx", "subFx"};
  return combinations.count(type) ? 64 : 0;
}

int automationFxPortGroupMaximum(const std::string& type,
                                 const std::string& prefix) {
  if (type == "STD_particlesFx") return prefix == "Texture" ? 1 : 0;
  if (type == "STD_particleCacheFx") return prefix == "Artwork" ? 1 : 0;
  return automationFxMaxGroupPorts(type);
}

bool automationFxPortAdmitted(const std::string& type,
                              const std::string& port) {
  const AutomationFxTypeProfile* profile = findAutomationFxTypeProfile(type);
  if (!profile) return true;
  for (const char* refused : profile->refusedPorts)
    if (port == refused) return false;
  return true;
}

bool automationFxParametersOnRequest(const std::string& type) {
  const AutomationFxTypeProfile* profile = findAutomationFxTypeProfile(type);
  return profile && profile->parametersOnRequest;
}

std::vector<std::string> automationFxPreflightChecks(const std::string& type) {
  const AutomationFxTypeProfile* profile = findAutomationFxTypeProfile(type);
  if (!profile) return {};
  return {profile->preflight.begin(), profile->preflight.end()};
}

bool automationFxTypeLive(const std::string& type) {
  const AutomationFxTypeProfile* profile = findAutomationFxTypeProfile(type);
  return profile && profile->live;
}

QJsonObject automationFxProvenance(TFx* fx) {
  const AutomationFxTypeProfile* profile =
      findAutomationFxTypeProfile(fx->getFxType());
  QJsonObject seeds;
  if (profile)
    for (const char* seed : profile->seeds)
      seeds.insert(seed, seedValue(fx, seed));
  QString replayClass = profile ? profile->replayClass : "stateless";
  if (profile && listed(profile->dependencies, "particle_replay"))
    replayClass = automationFxParticleReplay(fx).randomAccess
                      ? "random_access"
                      : "sequential";
  return {{"type", QString::fromStdString(fx->getFxType())},
          {"native_fx_version", fx->getFxVersion()},
          {"replay_class", replayClass},
          {"seeds", seeds}};
}

}  // namespace GroundzeroAutomation
