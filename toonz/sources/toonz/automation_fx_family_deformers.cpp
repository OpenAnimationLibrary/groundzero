#include "automation.h"
#include "automation_fx_profile_types.h"

#include "tdoubleparam.h"
#include "tfx.h"
#include "tnotanimatableparam.h"
#include "tparamcontainer.h"
#include "tparamset.h"
#include "toonz/stage.h"
#include "toonz/tdeformerstack.h"

#include <QJsonArray>

#include <algorithm>
#include <memory>

// The deformer family (W6 rigging R4): seven raster deformers, the Deformer
// Stack's inactive-layer rule and its weight paintings, which only
// deformer.weights.set writes.

namespace GroundzeroAutomation {
namespace {

using Float    = AutomationFxFloat;
using Platform = AutomationFxCrossPlatform;
using Row      = AutomationFxTypeProfile;

const char* const kInactiveLayers = "inactive_layer_parameters_default";
const char* const kWeightGrid     = "deformer_weight_grid_v1";
// Deformer points and lengths: 1,000 inches either side of the origin.
constexpr double kDeformerInches = 1000;

// The Deformer Stack's layers and the names that follow a layer's letter in
// the parameters of each type it can take (deformerstackfx.cpp); type 0, the
// envelope, has none.
const char* const kStackLayers[]    = {"a", "b", "c"};
const char* const kStackTypeNames[] = {"", "curve", "freeForm", "bone",
                                       "shapeAware"};
constexpr int kStackTypeCount       = 5;

bool sameCurve(TDoubleParam* curve, TDoubleParam* fresh) {
  return !curve->hasKeyframes() &&
         curve->getDefaultValue() == fresh->getDefaultValue();
}

// Whether a parameter holds what a newly made effect holds.
bool atDefault(TParam* param, TParam* fresh) {
  if (auto* curve = dynamic_cast<TDoubleParam*>(param))
    return sameCurve(curve, static_cast<TDoubleParam*>(fresh));
  if (auto* point = dynamic_cast<TPointParam*>(param)) {
    auto* other = static_cast<TPointParam*>(fresh);
    return sameCurve(point->getX().getPointer(), other->getX().getPointer()) &&
           sameCurve(point->getY().getPointer(), other->getY().getPointer());
  }
  if (auto* integer = dynamic_cast<TIntParam*>(param))
    return integer->getValue() == static_cast<TIntParam*>(fresh)->getValue();
  if (auto* boolean = dynamic_cast<TBoolParam*>(param))
    return boolean->getValue() == static_cast<TBoolParam*>(fresh)->getValue();
  if (auto* enumeration = dynamic_cast<TEnumParam*>(param))
    return enumeration->getValue() ==
           static_cast<TEnumParam*>(fresh)->getValue();
  return true;
}

bool startsWith(const std::string& text, const std::string& prefix) {
  return text.compare(0, prefix.size(), prefix) == 0;
}

void requireLayerDefaults(TFx* fx, TFx* fresh, const char* layer) {
  TParamContainer* params = fx->getParams();
  auto* type =
      dynamic_cast<TEnumParam*>(params->getParam(std::string(layer) + "_type"));
  if (!type) throw Error("NATIVE_FAILURE", "Stack layer type is missing.");
  for (int kind = 1; kind < kStackTypeCount; ++kind) {
    if (kind == type->getValue()) continue;
    const std::string prefix =
        std::string(layer) + "_" + kStackTypeNames[kind] + "_";
    for (int index = 0; index < params->getParamCount(); ++index) {
      const std::string name = params->getParamName(index);
      if (!startsWith(name, prefix)) continue;
      if (atDefault(params->getParam(index),
                    fresh->getParams()->getParam(name)))
        continue;
      throw Error("PARAMETER_CONSTRAINT",
                  "A Deformer Stack layer keeps the parameters of the "
                  "types it does not use at their defaults; the native "
                  "file saves only the active type's.",
                  {{"constraint", kInactiveLayers},
                   {"parameters", QJsonArray{QString::fromStdString(name),
                                             QString(layer) + "_type"}}});
    }
  }
}

// The native file saves a stack layer's type parameters only for its active
// type (DeformerStackFx::isParamSaved), so any other type's parameters must
// hold their defaults or a save and reopen would change the effect.
void requireInactiveLayerDefaults(TFx* fx) {
  std::unique_ptr<TPersist> object(TPersist::create(fx->getFxType()));
  auto* fresh = dynamic_cast<TFx*>(object.get());
  if (!fresh)
    throw Error("NATIVE_FAILURE", "Native deformer stack factory failed.");
  for (const char* layer : kStackLayers) requireLayerDefaults(fx, fresh, layer);
}

// A weight painting is empty or the exact text the native writer makes of
// the grid its parser reads (TDeformerWeightPainting::toString).
void requireWeightGrid(TParam* param, const QString& name) {
  auto* text = dynamic_cast<TStringParam*>(param);
  if (!text)
    throw Error("NATIVE_FAILURE", "Weight painting is not a text parameter.");
  const std::wstring value = text->getValue();
  if (value.empty()) return;
  const bool ascii = std::all_of(value.begin(), value.end(),
                                 [](wchar_t c) { return c > 0 && c < 128; });
  const std::string bytes(value.begin(), value.end());
  if (ascii && TDeformerWeightPainting::fromString(bytes).toString() == bytes)
    return;
  throw Error("PARAMETER_CONSTRAINT",
              "A deformer weight painting must be empty or a grid written by "
              "deformer.weights.set.",
              {{"constraint", kWeightGrid}, {"parameters", QJsonArray{name}}});
}

const std::vector<AutomationFxMeasureBound>& deformerMeasures() {
  static const std::vector<AutomationFxMeasureBound> measures = {
      {"fxLength", -kDeformerInches * Stage::inch,
       kDeformerInches * Stage::inch},
      {"angle", -360, 360}};
  return measures;
}

// A deformer: its points and lengths bounded by measure, its long parameter
// lists in fx.catalog only when a call names it.
Row deformer(Row row) {
  return row.measures(deformerMeasures())
      .listParametersOnRequest()
      .liveQualified();
}

// The Deformer Stack: its inactive layers keep their defaults, and its weight
// paintings are written only by deformer.weights.set.
Row stack(Row row) {
  row.constraint(kInactiveLayers);
  for (const char* name : {"a_paint", "b_paint", "c_paint"})
    row.privateParameter(name, kWeightGrid, "deformer.weights.set");
  return row;
}

std::vector<Row> rows() {
  return {
      deformer(Row("STD_envelopeDeformerFx", 1, Float::Float, Platform::Arith)),
      deformer(
          Row("STD_envelopeDeformerPlusFx", 1, Float::Float, Platform::Libm)),
      deformer(Row("STD_curveDeformerFx", 1, Float::Float, Platform::Arith)),
      deformer(Row("STD_freeFormDeformerFx", 1, Float::Float, Platform::Arith)),
      deformer(Row("STD_boneDeformerFx", 1, Float::Float, Platform::Arith)),
      deformer(
          Row("STD_shapeAwareDeformerFx", 1, Float::Float, Platform::Arith)),
      stack(deformer(
          Row("STD_deformerStackFx", 1, Float::Float, Platform::Arith)))};
}

}  // namespace

const AutomationFxFamily& automationFxFamilyDeformers() {
  static const AutomationFxFamily family{
      "deformers",
      rows(),
      {{kInactiveLayers,
        "A layer's parameters of the types other than its type keep their "
        "defaults: the native file saves only the active type's.",
        {"a_type", "b_type", "c_type"},
        {},
        requireInactiveLayerDefaults}},
      {{kWeightGrid,
        "Weight paintings are not fx.parameter.* parameters: "
        "deformer.weights.get reads and deformer.weights.set writes them.",
        requireWeightGrid}},
      {},
      {}};
  return family;
}

}  // namespace GroundzeroAutomation
