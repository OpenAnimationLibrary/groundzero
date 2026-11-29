#include "automation.h"
#include "automation_fx_parameter_kinds.h"
#include "automation_fx_profile.h"
#include "automation_fx_profile_types.h"
#include "automation_fx_seexpr.h"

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
#include <limits>
#include <map>
#include <set>

// The procedures family (contract w8-procedures, slice S6): STD_seexprGeneratorFx
// and STD_seexprColorFx under procedure policy 1. A program is the effect's
// seexprDocument, a private parameter only fx.seexpr.apply writes; its controls
// are the parameters named seexprControl_<id>__<part>, which three kinds take by
// that prefix (the rows cannot name them: they come and go with the document).
// Neither type is live (rule 16 of the W7 file map).

namespace GroundzeroAutomation {
namespace {

using Float    = AutomationFxFloat;
using Platform = AutomationFxCrossPlatform;
using Row      = AutomationFxTypeProfile;

const char* const kNumberKind    = "seexpr_number";
const char* const kRgbKind       = "seexpr_rgb";
const char* const kStringKind    = "seexpr_string";
const char* const kPolicy        = "seexpr_policy";
const char* const kCurveStops    = "seexpr_curve_stops";
const char* const kDocument      = "seexpr_document";
const char* const kControlPrefix = "seexprControl_";
const char* const kDocumentName  = "seexprDocument";

// A control without a declared range (a curve's values, a spectrum, an
// animation key's angles) is read within the document's default of 1,000,000.
constexpr double kDeclaredLimit = 1e6;
constexpr int kMaxStringBytes   = 4096;

bool isControl(TParam* param) {
  return param && param->getName().rfind(kControlPrefix, 0) == 0;
}

QString textOf(TParam* param) {
  return QString::fromStdWString(static_cast<TStringParam*>(param)->getValue());
}

// --- seexpr_number: a scalar, vector axis, curve stop or key field ------------

// The ordinary number kind, which these controls follow once a range is given:
// found by asking for the kind of a ranged number that is not a control.
const AutomationFxParameterKind& numberKind() {
  static const TDoubleParamP probe = [] {
    TDoubleParamP value(0.0);
    value->setValueRange(0, 1);
    return value;
  }();
  static const AutomationFxParameterKind* kind =
      automationFxParameterKind(nullptr, "", probe.getPointer());
  if (!kind)
    throw Error("internal_error", "The number parameter kind is missing.");
  return *kind;
}

bool matchesNumber(TParam* param) {
  return isControl(param) && dynamic_cast<TDoubleParam*>(param);
}

QJsonObject numberSchema(const AutomationFxTypeProfile&, const std::string&,
                         TParam* param) {
  auto* curve = static_cast<TDoubleParam*>(param);
  double minimum = 0, maximum = 0, step = 0;
  const bool ranged = curve->getValueRange(minimum, maximum, step);
  const double low  = ranged && minimum > -kDeclaredLimit ? minimum
                                                           : -kDeclaredLimit;
  const double high = ranged && maximum < kDeclaredLimit ? maximum
                                                          : kDeclaredLimit;
  return {{"type", "number"},
          {"minimum", low},
          {"maximum", high},
          {"measure", QString::fromStdString(curve->getMeasureName())}};
}

void validateStoredNumber(TParam* param, const QJsonObject& schema,
                          const AutomationFxCurveScope& scope) {
  numberKind().validateStored(param, schema, scope);
}

void clampNumber(TParam* param, const QJsonObject& schema) {
  if (numberKind().clamp) numberKind().clamp(param, schema);
}

QJsonValue numberDefault(TParam* param) {
  return numberKind().defaultValue(param);
}

QJsonValue numberValue(TParam* param, double frame) {
  return numberKind().value(param, frame);
}

void validateNumberValue(const QJsonValue& value, const QJsonObject& schema,
                         const AutomationFxEdit& edit) {
  numberKind().validateValue(value, schema, edit);
}

void applyNumber(TParam* param, const QJsonValue& value,
                 const AutomationFxEdit& edit) {
  numberKind().apply(param, value, edit);
}

bool unchangedNumber(TParam* param, const QJsonValue& value,
                     const AutomationFxEdit& edit) {
  return numberKind().unchanged(param, value, edit);
}

const AutomationFxParameterKind kNumber{
    kNumberKind,         matchesNumber,       numberSchema,
    validateStoredNumber, clampNumber,        numberDefault,
    numberValue,         validateNumberValue, applyNumber,
    unchangedNumber};

// --- seexpr_rgb: a colour control, three finite doubles ------------------------

bool matchesRgb(TParam* param) {
  return isControl(param) && dynamic_cast<TPixelParam*>(param);
}

QJsonObject rgbItem() {
  return {{"type", "number"},
          {"minimum", -kDeclaredLimit},
          {"maximum", kDeclaredLimit}};
}

QJsonObject rgbSchema(const AutomationFxTypeProfile&, const std::string&,
                      TParam*) {
  return {{"type", "array"},
          {"minItems", 3},
          {"maxItems", 3},
          {"items", rgbItem()}};
}

TDoubleParam* component(TParam* param, int index) {
  return automationFxSetChannel(param, index);
}

AutomationFxCurveScope componentScope(const AutomationFxCurveScope& scope,
                                      TParam* param, int index) {
  auto* set = static_cast<TParamSet*>(param);
  return {
      scope.parameter,
      scope.parameter + "." + QString::fromStdString(set->getParamName(index)),
      scope.keys};
}

void validateStoredRgb(TParam* param, const QJsonObject& schema,
                       const AutomationFxCurveScope& scope) {
  for (int index = 0; index < 3; ++index)
    automationFxValidateCurve(component(param, index),
                              schema.value("items").toObject(),
                              componentScope(scope, param, index));
}

QJsonValue rgbDefault(TParam* param) {
  return QJsonArray{component(param, 0)->getDefaultValue(),
                    component(param, 1)->getDefaultValue(),
                    component(param, 2)->getDefaultValue()};
}

QJsonValue rgbValue(TParam* param, double frame) {
  QJsonArray result;
  for (int index = 0; index < 3; ++index) {
    double value = 0;
    std::string error;
    if (!component(param, index)->getValueChecked(frame, value, error))
      throw Error("PARAMETER_EVALUATION_FAILED", QString::fromStdString(error));
    result.append(value);
  }
  return result;
}

void validateRgbValue(const QJsonValue& value, const QJsonObject& schema,
                      const AutomationFxEdit&) {
  if (!value.isArray() || value.toArray().size() != 3)
    throw Error("INVALID_PARAMS", "A colour control takes [r, g, b].",
                {{"size", 3}});
  for (const QJsonValue& item : value.toArray())
    validateAutomationFxNumber(item, schema.value("items").toObject());
}

TDoubleKeyframe::Type rgbKeyType(AutomationFxKeyShape keys) {
  return keys == AutomationFxKeyShape::Constant ? TDoubleKeyframe::Constant
                                                : TDoubleKeyframe::Linear;
}

// Components are written as given: a colour control's r, g and b are the
// document's numbers, never scaled to 0..255.
void applyRgb(TParam* param, const QJsonValue& value,
              const AutomationFxEdit& edit) {
  const QJsonArray values = value.toArray();
  for (int index = 0; index < values.size(); ++index) {
    TDoubleParam* curve = component(param, index);
    if (!edit.key) {
      curve->setDefaultValue(values[index].toDouble());
      continue;
    }
    TDoubleKeyframe key(edit.frame, values[index].toDouble());
    key.m_isKeyframe = true;
    key.m_type       = rgbKeyType(edit.keys);
    curve->setKeyframe(key);
  }
}

bool unchangedRgb(TParam* param, const QJsonValue& value,
                  const AutomationFxEdit& edit) {
  const QJsonArray values = value.toArray();
  for (int index = 0; index < values.size(); ++index) {
    TDoubleParam* curve = component(param, index);
    const double wanted = values[index].toDouble();
    if (!edit.key) {
      if (curve->getDefaultValue() != wanted) return false;
      continue;
    }
    if (!curve->isKeyframe(edit.frame)) return false;
    const TDoubleKeyframe& current = curve->getKeyframeAt(edit.frame);
    if (current.m_value != wanted || current.m_type != rgbKeyType(edit.keys) ||
        current.m_step != 1)
      return false;
  }
  return true;
}

const AutomationFxParameterKind kRgb{kRgbKind,       matchesRgb,   rgbSchema,
                                     validateStoredRgb, nullptr,   rgbDefault,
                                     rgbValue,       validateRgbValue,
                                     applyRgb,       unchangedRgb};

// --- seexpr_string: a string control, part of the program ----------------------

bool matchesString(TParam* param) {
  return isControl(param) && dynamic_cast<TStringParam*>(param);
}

QJsonObject stringSchema(const AutomationFxTypeProfile&, const std::string&,
                         TParam*) {
  return {{"type", "string"},
          {"maxLength", kMaxStringBytes},
          {"readOnly", true}};
}

void requireStringLength(const QString& value) {
  if (value.toUtf8().size() > kMaxStringBytes)
    throw Error("OUT_OF_RANGE", "A string control holds at most 4096 bytes.");
}

void validateStoredString(TParam* param, const QJsonObject&,
                          const AutomationFxCurveScope&) {
  requireStringLength(textOf(param));
}

QJsonValue stringDefault(TParam* param) {
  return QString::fromStdWString(
      static_cast<TStringParam*>(param)->getDefaultValue());
}

QJsonValue stringValue(TParam* param, double) { return textOf(param); }

[[noreturn]] void stringIsProgram() {
  throw Error("UNSUPPORTED_PARAMETER",
              "A string control is part of the program: change its default "
              "value with fx.seexpr.apply.");
}

void validateStringValue(const QJsonValue&, const QJsonObject&,
                         const AutomationFxEdit&) {
  stringIsProgram();
}

void applyString(TParam*, const QJsonValue&, const AutomationFxEdit&) {
  stringIsProgram();
}

bool unchangedString(TParam* param, const QJsonValue& value,
                     const AutomationFxEdit&) {
  return textOf(param) == value.toString();
}

const AutomationFxParameterKind kString{
    kStringKind,        matchesString,      stringSchema,
    validateStoredString, nullptr,          stringDefault,
    stringValue,        validateStringValue, applyString,
    unchangedString};

// --- the program: a private parameter and two constraints -----------------------

// What the writer tool makes of the document, without running it: the size,
// version, backend and control rules of policy 1. A document of a version the
// worker cannot run is kept as written, not refused (FXR-14 #5).
void validateStoredDocument(TParam* param, const QString& name) {
  if (automationSeExprIsFutureDocument(textOf(param))) return;
  const std::vector<SeExprProblem> problems =
      automationSeExprDocumentProblems(textOf(param));
  if (problems.empty()) return;
  throw Error("PARAMETER_CONSTRAINT", problems.front().message,
              {{"constraint", kDocument},
               {"parameters", QJsonArray{name}},
               {"reason", "expression_invalid"},
               {"diagnostics", automationSeExprDiagnostics(problems)}});
}

// The program compiles under the policy with the registry the policy pins.
// A scene that holds one that does not is not admitted: renders and edits
// refuse it, and fx.seexpr.inspect says why. A program of a version the worker
// cannot run is the exception: it stays, unevaluable, until fx.seexpr.apply
// replaces it, and render preflight refuses it.
void requirePolicy(TFx* fx) {
  if (!automationSeExprRegistryPinned())
    throw Error("PARAMETER_CONSTRAINT",
                "The worker's SeExpr function registry is not the one "
                "procedure policy 1 pins.",
                {{"constraint", kPolicy},
                 {"parameters", QJsonArray{kDocumentName}},
                 {"reason", "registry_changed"}});
  const QString text = automationSeExprText(fx);
  if (automationSeExprIsFutureDocument(text)) return;
  const std::vector<SeExprProblem> problems =
      automationSeExprPolicyProblems(fx, text);
  if (problems.empty()) return;
  throw Error("PARAMETER_CONSTRAINT", problems.front().message,
              {{"constraint", kPolicy},
               {"parameters", QJsonArray{kDocumentName}},
               {"reason", "expression_invalid"},
               {"diagnostics", automationSeExprDiagnostics(problems)}});
}

QJsonObject documentObjectOf(TFx* fx) {
  return QJsonDocument::fromJson(automationSeExprText(fx).toUtf8()).object();
}

[[noreturn]] void stopsRefused(const QString& control, const char* reason,
                               double frame) {
  throw Error("PARAMETER_CONSTRAINT",
              "A curve control's stops must increase strictly at every frame "
              "and keep linear keys.",
              {{"constraint", kCurveStops},
               {"control", control},
               {"reason", reason},
               {"frame", frame}});
}

std::vector<TDoubleParam*> stopPositions(TFx* fx, const QString& id,
                                         int count) {
  std::vector<TDoubleParam*> positions;
  for (int index = 0; index < count; ++index) {
    const std::string name = std::string(kControlPrefix) + id.toStdString() +
                             "__p" + std::to_string(index);
    auto* curve =
        dynamic_cast<TDoubleParam*>(fx->getParams()->getParam(name));
    if (!curve)
      throw Error("NATIVE_FAILURE", "A curve control lost a stop parameter.",
                  {{"parameter", QString::fromStdString(name)}});
    positions.push_back(curve);
  }
  return positions;
}

void requireLinearKeys(const std::vector<TDoubleParam*>& positions,
                       const QString& id) {
  for (TDoubleParam* curve : positions)
    for (int index = 0; index < curve->getKeyframeCount(); ++index) {
      const TDoubleKeyframe& key = curve->getKeyframe(index);
      const auto previous =
          index == 0 ? TDoubleKeyframe::None : TDoubleKeyframe::Linear;
      if (key.m_type != TDoubleKeyframe::Linear || key.m_prevType != previous ||
          key.m_step != 1)
        stopsRefused(id, "keys_not_linear", key.m_frame);
    }
}

// The stops of each active curve control increase strictly. The curves keep
// linear keys, so between two key frames every stop is linear and the order
// holds across the segment when it holds at both ends.
void requireCurveStops(TFx* fx) {
  const QJsonObject object = documentObjectOf(fx);
  for (const QJsonValue& value : object.value("controls").toArray()) {
    const QJsonObject control = value.toObject();
    const QString type        = control.value("type").toString();
    if (type != "curve" && type != "colorcurve") continue;
    const QString id = control.value("id").toString();
    const std::vector<TDoubleParam*> positions =
        stopPositions(fx, id, control.value("points").toArray().size());
    requireLinearKeys(positions, id);
    std::set<double> frames{0};
    for (TDoubleParam* curve : positions)
      for (int index = 0; index < curve->getKeyframeCount(); ++index)
        frames.insert(curve->keyframeIndexToFrame(index));
    for (double frame : frames) {
      double previous = -std::numeric_limits<double>::infinity();
      for (TDoubleParam* curve : positions) {
        const double position = curve->getValue(frame);
        if (!(position > previous)) stopsRefused(id, "not_increasing", frame);
        previous = position;
      }
    }
  }
}

// --- rows ----------------------------------------------------------------------

Row procedure(Row row) {
  return row.admission("procedure")
      .replay("seeded_stateless")
      .seed("seed")
      .bound("width", 1, 4096)
      .bound("height", 1, 4096)
      .bound("fps", 1, 240)
      .bound("seed", 0, 2147483647)
      .extent("samplingRadius", 0, 256, 1, 256)
      .privateParameter(kDocumentName, kDocument, "fx.seexpr.apply")
      .constraint(kPolicy)
      .constraint(kCurveStops)
      .preflightCheck("seexpr_program")
      .dependsOn("time");
}

std::vector<Row> rows() {
  return {procedure(Row("STD_seexprGeneratorFx", 1, Float::Wrapper,
                        Platform::None)),
          procedure(Row("STD_seexprColorFx", 1, Float::Float, Platform::None))
              .dependsOn("whole_source_domain")};
}

// Recipe documents (grammar in automation_fx_recipes.cpp).
const char* const kRecipes[] = {
    R"json({
 "id": "procedural-texture",
 "version": 1,
 "title": "Procedural texture",
 "outcome": "A generator column paints a texture from a SeExpr program the person can read and change.",
 "category": "procedural",
 "brief": "Adds a SeExpr generator column and gives it a program: by default a fractal noise that depends on the seed. The program is checked under the worker's procedure policy before it is stored, and fx.seexpr.inspect shows it whole. Change the look by applying another program with fx.seexpr.apply, or the seed and size with fx.parameter.set.",
 "required_types": [
  "STD_seexprGeneratorFx"
 ],
 "required_sources": [],
 "required_capabilities": {
  "tools": [
   "fx.create",
   "fx.graph",
   "fx.parameter.set",
   "fx.seexpr.apply",
   "fx.seexpr.inspect"
  ],
  "toolsets": [
   "core",
   "fx-finishing"
  ],
  "grants": [
   "draft",
   "inspect"
  ]
 },
 "preconditions": [
  "document_id names an open draft document at its current revision."
 ],
 "ownership": {
  "creates": [
   "texture"
  ],
  "edits": [
   "document_id"
  ],
  "leaves_alone": "Every existing effect and column; the texture is a new generator column."
 },
 "inputs": [
  {
   "name": "document_id",
   "schema": {
    "type": "string",
    "minLength": 1
   }
  },
  {
   "name": "frames",
   "schema": {
    "type": "integer",
    "minimum": 1,
    "maximum": 10000,
    "default": 24
   }
  },
  {
   "name": "program",
   "schema": {
    "type": "string",
    "minLength": 2,
    "maxLength": 262144,
    "default": "{\"version\":1,\"rgb\":\"n = fbm([$u*6,$v*6,$seed*0.37],5); [n,n,n]\",\"alpha\":\"1\",\"controls\":[]}"
   }
  },
  {
   "name": "seed",
   "schema": {
    "type": "integer",
    "minimum": 0,
    "maximum": 100000,
    "default": 3
   }
  },
  {
   "name": "width",
   "schema": {
    "type": "integer",
    "minimum": 1,
    "maximum": 4096,
    "default": 1920
   }
  },
  {
   "name": "height",
   "schema": {
    "type": "integer",
    "minimum": 1,
    "maximum": 4096,
    "default": 1080
   }
  }
 ],
 "steps": [
  {
   "id": "graph",
   "tool": "fx.graph",
   "arguments": {
    "document_id": "${input.document_id}"
   }
  },
  {
   "id": "texture",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "STD_seexprGeneratorFx",
    "name": "Procedural texture",
    "frame_count": "${input.frames}"
   }
  },
  {
   "id": "inspect",
   "tool": "fx.seexpr.inspect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.texture.fx_id}"
   }
  },
  {
   "id": "apply",
   "tool": "fx.seexpr.apply",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.texture.fx_id}",
    "expected_source_sha256": "${steps.inspect.document_sha256}",
    "draft": "${input.program}"
   }
  },
  {
   "id": "seeded",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.texture.fx_id}",
    "parameter": "seed",
    "value": "${input.seed}"
   }
  },
  {
   "id": "wide",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.texture.fx_id}",
    "parameter": "width",
    "value": "${input.width}"
   }
  },
  {
   "id": "tall",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.texture.fx_id}",
    "parameter": "height",
    "value": "${input.height}"
   }
  }
 ],
 "controls": [
  {
   "name": "seed",
   "step": "texture",
   "parameter": "seed"
  },
  {
   "name": "width",
   "step": "texture",
   "parameter": "width"
  },
  {
   "name": "height",
   "step": "texture",
   "parameter": "height"
  }
 ],
 "seeds": [
  {
   "name": "seed",
   "input": "seed",
   "step": "texture",
   "parameter": "seed",
   "default": 3
  }
 ],
 "checks": [
  {
   "kind": "diagnostics_clean"
  },
  {
   "kind": "render_alpha_nonempty",
   "frames": [
    0
   ]
  },
  {
   "kind": "reopen_pixels_equal",
   "frames": [
    0,
    2
   ]
  }
 ],
 "units": {
  "frame_origin": 0,
  "frames": "zero-based scene frames; the check frames are 0 and 2",
  "lengths": "pixels of the generator's own canvas (width and height)",
  "frame_rate": "the scene's, unchanged; the program's $time uses the effect's own fps parameter"
 },
 "deliverables": [
  {
   "id": "texture",
   "label": "editable",
   "from": "steps.texture.fx_id",
   "note": "The generator column, a native effect whose program fx.seexpr.inspect shows whole; its seed is recorded in the render's fx_provenance with the program's SHA-256."
  }
 ],
 "review": {
  "kind": "checks"
 },
 "limits": [
  "The same program, seed and request give equal pixels on one platform identity; nothing is claimed across platforms (the math library differs) or across sizes and tilings (w8-fx-families section 2). A frame whose program spends more than 2000 steps a pixel and program fails the render as expression_failed."
 ]
})json"};

}  // namespace

const AutomationFxFamily& automationFxFamilyProcedures() {
  static const AutomationFxFamily family{
      "procedures",
      rows(),
      {{kPolicy,
        "seexprDocument validates under procedure policy 1 with the pinned "
        "function registry; a document of a version the worker cannot run "
        "is kept as written and refused only by render preflight.",
        {kDocumentName},
        {},
        requirePolicy},
       {kCurveStops,
        "The stops of each curve control increase strictly at every frame "
        "and keep linear keys.",
        {kDocumentName},
        {},
        requireCurveStops}},
      {{kDocument,
        "seexprDocument is a document fx.seexpr.apply would accept: within "
        "its size, version, backend and control limits, or a document of a "
        "version the worker cannot run, kept as written.",
        validateStoredDocument}},
      {&kNumber, &kRgb, &kString},
      {std::begin(kRecipes), std::end(kRecipes)}};
  return family;
}

}  // namespace GroundzeroAutomation
