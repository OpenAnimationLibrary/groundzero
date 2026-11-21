#include "automation.h"
#include "automation_fx.h"
#include "automation_fx_profile.h"

#include "tdoubleparam.h"
#include "tfx.h"
#include "tnotanimatableparam.h"
#include "tparamcontainer.h"
#include "tparamset.h"
#include "toonz/stage.h"
#include "toonz/tdeformerstack.h"
#include "toonz/toonzscene.h"

#include <cmath>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>

namespace GroundzeroAutomation {
namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

const char* const kDeformerTypes[] = {
    "STD_envelopeDeformerFx", "STD_envelopeDeformerPlusFx",
    "STD_curveDeformerFx",    "STD_freeFormDeformerFx",
    "STD_boneDeformerFx",     "STD_shapeAwareDeformerFx",
    "STD_deformerStackFx"};

TFxP makeNative(const std::string& type) {
  std::unique_ptr<TPersist> object(TPersist::create(type));
  auto* fx = dynamic_cast<TFx*>(object.get());
  require(fx, type + " is not a registered effect");
  object.release();
  return TFxP(fx);
}

void expectCode(const QString& code, const std::function<void()>& action,
                const std::string& what) {
  try {
    action();
  } catch (const Error& error) {
    require(error.code == code, what + ": got " + error.code.toStdString());
    return;
  }
  require(false, what + ": no refusal");
}

QJsonObject call(Context& context, Document& document, const QString& method,
                 QJsonObject params = {}) {
  params["document_id"] = document.id;
  return executeFx(context, method, params).toObject();
}

// Probe P-D1, pinned: the native descriptors the profile admits. Every public
// parameter has a schema; points and fxLength lengths are bounded at 1,000
// inches in native units, angles at one turn; counts and the layer type keep
// their native ranges.
void descriptorsAreAdmitted() {
  const double limit                                      = 1000 * Stage::inch;
  const std::map<std::string, std::pair<int, int>> counts = {
      {"pointCount", {3, 16}},
      {"anchorCount", {2, 8}},
      {"jointCount", {2, 9}},
      {"resolution", {16, 128}}};
  int checkedCounts = 0;
  for (const char* type : kDeformerTypes) {
    require(automationFxProfileTypes().contains(type),
            std::string(type) + " is not in the profile");
    TFxP fx = makeNative(type);
    validateAutomationFxProfile(fx.getPointer());
    TParamContainer* params = fx->getParams();
    for (int index = 0; index < params->getParamCount(); ++index) {
      TParam* param          = params->getParam(index);
      const std::string name = params->getParamName(index);
      if (automationFxPrivateWriter(fx.getPointer(), name)) {
        require(dynamic_cast<TStringParam*>(param),
                name + " is private but not text");
        continue;
      }
      const QJsonObject schema =
          automationFxParameterSchema(fx.getPointer(), param, name);
      require(!schema.isEmpty(),
              std::string(type) + "/" + name + " has no admitted schema");
      if (auto* point = dynamic_cast<TPointParam*>(param)) {
        const QJsonObject item = schema.value("items").toObject();
        require(std::abs(item.value("maximum").toDouble() - limit) < 1e-6 &&
                    std::abs(item.value("minimum").toDouble() + limit) < 1e-6,
                name + " is not bounded at 1,000 inches");
        require(point->getX()->getMeasureName() == "fxLength",
                name + " is not an fxLength point");
      }
      const auto found = counts.find(name);
      if (found != counts.end() && dynamic_cast<TIntParam*>(param)) {
        require(schema.value("minimum").toInt() == found->second.first &&
                    schema.value("maximum").toInt() == found->second.second,
                name + " lost its native range");
        ++checkedCounts;
      }
    }
  }
  require(checkedCounts == 4, "A native count parameter is missing");
  TFxP stack = makeNative("STD_deformerStackFx");
  for (const char* layer : {"a", "b", "c"}) {
    auto* type = dynamic_cast<TEnumParam*>(
        stack->getParams()->getParam(std::string(layer) + "_type"));
    require(type && type->getItemCount() == 5,
            "A stack layer type does not have five choices");
  }
}

void setPoint(TFx* fx, const std::string& name, const TPointD& value) {
  auto* point = dynamic_cast<TPointParam*>(fx->getParams()->getParam(name));
  require(point, name + " is not a point");
  point->setDefaultValue(value);
}

void setLayerType(TFx* fx, const char* layer, int type) {
  dynamic_cast<TEnumParam*>(
      fx->getParams()->getParam(std::string(layer) + "_type"))
      ->setValue(type);
}

// The native file saves only the active type's parameters of a stack layer,
// so the parameters of its other types must keep their defaults.
void inactiveLayerTypesKeepDefaults() {
  TFxP stack = makeNative("STD_deformerStackFx");
  setPoint(stack.getPointer(), "a_curve_point1", TPointD(5, 5));
  expectCode(
      "PARAMETER_CONSTRAINT",
      [&] { validateAutomationFxProfile(stack.getPointer()); },
      "an edited curve point on an envelope layer");
  setLayerType(stack.getPointer(), "a", 1);
  validateAutomationFxProfile(stack.getPointer());
  setLayerType(stack.getPointer(), "b", 3);
  setPoint(stack.getPointer(), "b_bone_point1", TPointD(-2, 1));
  validateAutomationFxProfile(stack.getPointer());
  setLayerType(stack.getPointer(), "a", 0);
  expectCode(
      "PARAMETER_CONSTRAINT",
      [&] { validateAutomationFxProfile(stack.getPointer()); },
      "a type change that would drop edited parameters at save");
  QStringList violations;
  require(
      automationFxProfileViolations(stack.getPointer(), violations) &&
          violations.contains("constraint:inactive_layer_parameters_default"),
      "The constraint is not listed among the stored violations");
}

std::wstring text(const std::string& value) {
  return std::wstring(value.begin(), value.end());
}

// The weight paintings are private: admitted when empty or the exact text the
// native writer makes, refused otherwise (the native parser reads a damaged
// text as no painting without saying so).
void weightPaintingsArePrivate() {
  TFxP stack = makeNative("STD_deformerStackFx");
  auto* paint =
      dynamic_cast<TStringParam*>(stack->getParams()->getParam("a_paint"));
  TDeformerWeightPainting grid =
      TDeformerWeightPainting::make(TRectD(-10, -5, 10, 5), 2, 3);
  grid.m_values = {0, 64, 128, 192, 255, 1};
  paint->setValue(text(grid.toString()));
  validateAutomationFxProfile(stack.getPointer());
  const std::string canonical = grid.toString();
  for (const std::string& damaged :
       {std::string("garbage"), std::string("1 2 3 -10 -5 10 5 AAAA"),
        " " + canonical, "2" + canonical.substr(1)}) {
    paint->setValue(text(damaged));
    expectCode(
        "PARAMETER_CONSTRAINT",
        [&] { validateAutomationFxProfile(stack.getPointer()); },
        "a damaged weight painting");
  }
  paint->setValue(L"");
  validateAutomationFxProfile(stack.getPointer());
  require(std::string(automationFxPrivateWriter(
              stack.getPointer(), "c_paint")) == "deformer.weights.set",
          "The weight paintings name their writer");
  require(!automationFxPrivateWriter(stack.getPointer(), "a_weight"),
          "A public parameter is private");
}

void privateParametersAreNotPublic(Context& context, Document& document) {
  const QString id =
      call(context, document, "fx.create", {{"type", "STD_deformerStackFx"}})
          .value("fx_id")
          .toString();
  const QJsonArray parameters =
      call(context, document, "fx.parameter.get", {{"fx_id", id}})
          .value("parameters")
          .toArray();
  for (const QJsonValue& parameter : parameters)
    require(!parameter.toObject().value("name").toString().endsWith("_paint"),
            "fx.parameter.get lists a weight painting");
  try {
    call(context, document, "fx.parameter.set",
         {{"fx_id", id}, {"parameter", "b_paint"}, {"value", 0}});
    require(false, "fx.parameter.set wrote a weight painting");
  } catch (const Error& error) {
    require(error.code == "UNKNOWN_PARAMETER" &&
                error.details.value("tool") == "deformer.weights.set",
            "A private parameter refusal does not name its tool");
  }
  expectCode(
      "PARAMETER_CONSTRAINT",
      [&] {
        call(context, document, "fx.parameter.set",
             {{"fx_id", id},
              {"parameter", "c_freeForm_center"},
              {"value", QJsonArray{1, 1}}});
      },
      "fx.parameter.set on an inactive layer type");
  call(context, document, "fx.parameter.set",
       {{"fx_id", id}, {"parameter", "c_type"}, {"value", 2}});
  call(context, document, "fx.parameter.set",
       {{"fx_id", id},
        {"parameter", "c_freeForm_center"},
        {"value", QJsonArray{1, 1}}});
}

}  // namespace

void runAutomationDeformerTests(Context& context) {
  descriptorsAreAdmitted();
  inactiveLayerTypesKeepDefaults();
  weightPaintingsArePrivate();
  Document& document = context.addDocument(std::make_unique<ToonzScene>());
  privateParametersAreNotPublic(context, document);
  context.removeDocument(document.id);
  std::cout << "automation-deformer-test: profile descriptors, inactive layer "
               "types and private weight paintings PASS\n";
}

}  // namespace GroundzeroAutomation
