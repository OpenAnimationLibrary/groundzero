#include "automation.h"
#include "automation_fx_parameter_kinds.h"
#include "automation_fx_profile_types.h"
#include "automation_resources.h"

#include "tdoubleparam.h"
#include "tfx.h"
#include "tnotanimatableparam.h"
#include "tparamcontainer.h"
#include "toonz/colormatch.h"

#include <QJsonArray>
#include <QRegularExpression>

#include <set>
#include <string>

// The colour family (contract w8-colour, slice S8): the 3D LUT bake, the
// OpenEXR AOV generator and the reference colour match. Their files are
// resources (w8-resources): a file parameter takes {resource_id} and the
// worker writes the store path; the AOV's part, layer and channel names are
// choices its resource holds; the colour match profile is text the native
// parser accepts.

namespace GroundzeroAutomation {
namespace {

using Float    = AutomationFxFloat;
using Platform = AutomationFxCrossPlatform;
using Row      = AutomationFxTypeProfile;

const char* const kResourceRef       = "resource_ref";
const char* const kExrSelection      = "exr_selection";
const char* const kColorMatchProfile = "color_match_profile";
const char* const kFalseColorEnds    = "false_color_ends_differ";
const char* const kExrChoices        = "exr_selection_in_resource";
constexpr int kMaxSelection          = 256;
constexpr int kMaxProfile            = 4096;
constexpr double kFalseColorRange    = 1e4;

TStringParam* text(TParam* param) { return static_cast<TStringParam*>(param); }

QString textOf(TParam* param) {
  return QString::fromStdWString(text(param)->getValue());
}

QJsonValue textValue(TParam* param, double) { return textOf(param); }

QJsonValue noDefault(TParam*) { return QJsonValue::Null; }

// --- resource_ref ------------------------------------------------------------

QString resourceKindOf(const std::string& type, const std::string& name) {
  if (type == "STD_lut3DBakeFx" && name == "lutFile") return "lut";
  if (type == "STD_openExrAovFx" && name == "exrFile") return "exr_sequence";
  if (type == "STD_particleCacheFx" && name == "cacheFile")
    return "particle_cache";
  return {};
}

QJsonObject resourceSchema(const AutomationFxTypeProfile& profile,
                           const std::string& name, TParam*) {
  const QJsonObject id{{"type", "string"}, {"pattern", "^res_[0-9a-f]{32}$"}};
  return {{"type", QJsonArray{"object", "null"}},
          {"additionalProperties", false},
          {"properties", QJsonObject{{"resource_id", id}}},
          {"required", QJsonArray{"resource_id"}},
          {"resource_kind", resourceKindOf(profile.type, name)}};
}

void validateStoredResource(TParam* param, const QJsonObject& schema,
                            const AutomationFxCurveScope& scope) {
  const QString path = textOf(param);
  if (path.isEmpty() || automationResourcePathAdmitted(
                            path, schema.value("resource_kind").toString()))
    return;
  throw Error("UNSUPPORTED_PARAMETER",
              "A file parameter names a file that is not a resource of this "
              "worker; import it with resource.import and set the parameter "
              "to its resource_id.",
              {{"parameter", scope.parameter}});
}

QJsonValue resourceValue(TParam* param, double) {
  return automationResourceReadBack(textOf(param));
}

// The document's resource a requested value names.
const Resource& requestedResource(const QJsonValue& value,
                                  const AutomationFxEdit& edit) {
  static const QRegularExpression id("^res_[0-9a-f]{32}$");
  const QJsonObject object = value.toObject();
  if (!value.isObject() || object.size() != 1 ||
      !id.match(object.value("resource_id").toString()).hasMatch())
    throw Error("UNSUPPORTED_PARAMETER",
                "A file parameter takes {resource_id} of a resource of the "
                "document, never a path.");
  const Resource* resource =
      edit.document
          ? automationDocumentResource(*edit.document,
                                       object.value("resource_id").toString())
          : nullptr;
  if (!resource)
    throw Error("INVALID_PARAMS", "No resource of this document has that id.",
                {{"resource_id", object.value("resource_id")}});
  return *resource;
}

// null clears the parameter: the effect then names no file.
void validateResourceValue(const QJsonValue& value, const QJsonObject& schema,
                           const AutomationFxEdit& edit) {
  if (value.isNull()) return;
  const Resource& resource = requestedResource(value, edit);
  const QString kind       = schema.value("resource_kind").toString();
  if (resource.kind != kind)
    throw Error("INVALID_PARAMS",
                "The resource is not of the kind the parameter takes.",
                {{"resource_id", resource.id},
                 {"kind", resource.kind},
                 {"resource_kind", kind}});
}

void applyResource(TParam* param, const QJsonValue& value,
                   const AutomationFxEdit& edit) {
  if (value.isNull()) return text(param)->setValue(L"");
  const Resource& resource = requestedResource(value, edit);
  text(param)->setValue(
      automationResourcePath(*edit.document, resource).toStdWString());
}

bool unchangedResource(TParam* param, const QJsonValue& value,
                       const AutomationFxEdit& edit) {
  if (value.isNull()) return textOf(param).isEmpty();
  const Resource& resource = requestedResource(value, edit);
  return textOf(param) == automationResourcePath(*edit.document, resource);
}

const AutomationFxParameterKind kResourceRefKind{
    kResourceRef,  nullptr,          resourceSchema, validateStoredResource,
    nullptr,       noDefault,        resourceValue,  validateResourceValue,
    applyResource, unchangedResource};

// --- exr_selection -----------------------------------------------------------

QJsonObject selectionSchema(const AutomationFxTypeProfile&, const std::string&,
                            TParam*) {
  return {{"type", "string"}, {"maxLength", kMaxSelection}};
}

void requireSelectionText(const QString& value) {
  if (value.size() > kMaxSelection || value.contains(QChar::Null))
    throw Error("OUT_OF_RANGE",
                "An EXR part, layer or channel name has at most 256 "
                "characters.");
}

void validateStoredSelection(TParam* param, const QJsonObject&,
                             const AutomationFxCurveScope&) {
  requireSelectionText(textOf(param));
}

void validateSelectionValue(const QJsonValue& value, const QJsonObject&,
                            const AutomationFxEdit&) {
  if (!value.isString())
    throw Error("INVALID_PARAMS", "An EXR selection is a string.");
  requireSelectionText(value.toString());
}

void applyText(TParam* param, const QJsonValue& value,
               const AutomationFxEdit&) {
  text(param)->setValue(value.toString().toStdWString());
}

bool unchangedText(TParam* param, const QJsonValue& value,
                   const AutomationFxEdit&) {
  return textOf(param) == value.toString();
}

const AutomationFxParameterKind kExrSelectionKind{
    kExrSelection, nullptr,      selectionSchema, validateStoredSelection,
    nullptr,       noDefault,    textValue,       validateSelectionValue,
    applyText,     unchangedText};

// --- color_match_profile -----------------------------------------------------

QJsonObject profileSchema(const AutomationFxTypeProfile&, const std::string&,
                          TParam*) {
  return {{"type", "string"}, {"maxLength", kMaxProfile}};
}

void requireProfileText(const QString& value) {
  if (value.size() > kMaxProfile)
    throw Error("OUT_OF_RANGE",
                "A colour match profile has at most 4096 characters.");
  ColorMatch::Profile profile;
  QString error;
  if (!value.isEmpty() && !ColorMatch::parse(value, profile, error))
    throw Error("INVALID_PARAMS",
                "The colour match profile is not one the native effect "
                "reads; make it with color.match.analyze.",
                {{"native_message", error.left(256)}});
}

void validateStoredProfile(TParam* param, const QJsonObject&,
                           const AutomationFxCurveScope&) {
  requireProfileText(textOf(param));
}

void validateProfileValue(const QJsonValue& value, const QJsonObject&,
                          const AutomationFxEdit&) {
  if (!value.isString())
    throw Error("INVALID_PARAMS", "A colour match profile is a string.");
  requireProfileText(value.toString());
}

const AutomationFxParameterKind kColorMatchProfileKind{kColorMatchProfile,
                                                       nullptr,
                                                       profileSchema,
                                                       validateStoredProfile,
                                                       nullptr,
                                                       noDefault,
                                                       textValue,
                                                       validateProfileValue,
                                                       applyText,
                                                       unchangedText};

// --- constraints -------------------------------------------------------------

TDoubleParam* curve(TFx* fx, const char* name) {
  return dynamic_cast<TDoubleParam*>(fx->getParams()->getParam(name));
}

// The false-colour ends differ at every frame. Both keep linear keys, so
// their difference is linear between the union of their key frames: it is
// enough that it never changes sign or reaches 0 there.
void requireFalseColorEnds(TFx* fx) {
  TDoubleParam* low  = curve(fx, "falseColorLow");
  TDoubleParam* high = curve(fx, "falseColorHigh");
  if (!low || !high)
    throw Error("NATIVE_FAILURE", "The AOV false-colour range is missing.");
  std::set<double> frames{0};
  for (TDoubleParam* param : {low, high})
    for (int index = 0; index < param->getKeyframeCount(); ++index)
      frames.insert(param->keyframeIndexToFrame(index));
  int sign = 0;
  for (double frame : frames) {
    const double difference = high->getValue(frame) - low->getValue(frame);
    const int current       = difference > 0 ? 1 : difference < 0 ? -1 : 0;
    if (current == 0 || (sign != 0 && current != sign))
      throw Error(
          "PARAMETER_CONSTRAINT",
          "The false-colour range ends must differ at every frame.",
          {{"constraint", kFalseColorEnds},
           {"parameters", QJsonArray{"falseColorLow", "falseColorHigh"}},
           {"frame", frame}});
    sign = current;
  }
}

const char* const kSelectionParameters[] = {
    "part",         "layer",       "channel",      "redChannel",
    "greenChannel", "blueChannel", "alphaChannel", "slot1Layer",
    "slot2Layer",   "slot3Layer",  "slot4Layer"};

// The part a selection names: its stable id or its name; the first part when
// the selection is empty.
QJsonObject selectedPart(const QJsonArray& parts, const QString& part) {
  for (const QJsonValue& value : parts) {
    const QJsonObject candidate = value.toObject();
    if (part.isEmpty() || candidate.value("part").toString() == part ||
        candidate.value("name").toString() == part)
      return candidate;
  }
  return {};
}

// Whether `name` is a layer of the part (empty: its base layer).
bool partHasLayer(const QJsonObject& part, const QString& name) {
  return name.isEmpty() ? part.value("base_layer").toBool()
                        : part.value("layers").toArray().contains(name);
}

// The channel a channel parameter names, inside the selected layer.
QJsonObject partChannel(const QJsonObject& part, const QString& layer,
                        const QString& name) {
  const QString full = layer.isEmpty() ? name : layer + '.' + name;
  for (const QJsonValue& value : part.value("channels").toArray()) {
    const QJsonObject channel = value.toObject();
    const QString channelName = channel.value("name").toString();
    if (channelName == full || channelName == name) return channel;
  }
  return {};
}

[[noreturn]] void selectionRefused(const QString& parameter,
                                   const QString& value,
                                   const QString& reason) {
  throw Error("PARAMETER_CONSTRAINT",
              "An EXR selection must be a flat part, layer or channel the "
              "resource holds (resource.list detail full lists them).",
              {{"constraint", kExrChoices},
               {"parameters", QJsonArray{parameter, "exrFile"}},
               {"value", value},
               {"reason", reason}});
}

void requireChannel(const QJsonObject& part, const QString& layer,
                    const QString& parameter, TFx* fx) {
  const QString value =
      textOf(fx->getParams()->getParam(parameter.toStdString()));
  if (value.isEmpty()) return;
  const QJsonObject channel = partChannel(part, layer, value);
  if (channel.isEmpty()) selectionRefused(parameter, value, "not_in_resource");
  if (channel.value("x_sampling").toInt() != 1 ||
      channel.value("y_sampling").toInt() != 1)
    selectionRefused(parameter, value, "subsampled");
}

// Every selection names a choice of the resource the AOV reads; a deep or
// subsampled part or channel is refused. Without a resource, every selection
// keeps its default.
void requireExrSelections(TFx* fx) {
  TParamContainer* params = fx->getParams();
  const QString path      = textOf(params->getParam("exrFile"));
  const QJsonArray parts =
      automationResourceSummaryAt(path).value("parts").toArray();
  if (path.isEmpty()) return;
  const QString partName = textOf(params->getParam("part"));
  const QJsonObject part = selectedPart(parts, partName);
  if (part.isEmpty()) selectionRefused("part", partName, "not_in_resource");
  if (part.value("deep").toBool() || !part.value("supported").toBool())
    selectionRefused("part", partName, "deep");
  const QString layer = textOf(params->getParam("layer"));
  if (!partHasLayer(part, layer))
    selectionRefused("layer", layer, "not_in_resource");
  for (const char* channel :
       {"channel", "redChannel", "greenChannel", "blueChannel", "alphaChannel"})
    requireChannel(part, layer, channel, fx);
  for (int slot = 1; slot <= 4; ++slot) {
    const QString name  = QString("slot%1Layer").arg(slot);
    const QString value = textOf(params->getParam(name.toStdString()));
    if (!value.isEmpty() && !partHasLayer(part, value))
      selectionRefused(name, value, "not_in_resource");
  }
}

// --- rows --------------------------------------------------------------------

// The EXR AOV's resource, selections, bounds, constraints and frame check.
Row aov(Row row) {
  row.kind("exrFile", kResourceRef)
      .bound("frameOffset", -1e5, 1e5)
      .bound("falseColorLow", -kFalseColorRange, kFalseColorRange)
      .bound("falseColorHigh", -kFalseColorRange, kFalseColorRange)
      .constraint(kFalseColorEnds)
      .constraint(kExrChoices)
      .preflightCheck("resource_frame_missing")
      .dependsOn("time");
  for (const char* name : kSelectionParameters) row.kind(name, kExrSelection);
  for (int slot = 1; slot <= 4; ++slot)
    row.bound(("slot" + std::to_string(slot) + "Gain").c_str(), 0, 16);
  return row;
}

std::vector<Row> rows() {
  return {Row("STD_lut3DBakeFx", 1, Float::Float, Platform::Arith)
              .kind("lutFile", kResourceRef)
              .requiredInput("Source"),
          aov(Row("STD_openExrAovFx", 1, Float::Wrapper, Platform::Arith)),
          Row("STD_referenceColorMatchFx", 1, Float::Float, Platform::Libm)
              .kind("profile", kColorMatchProfile)
              .requiredInput("Source")};
}

}  // namespace

const AutomationFxFamily& automationFxFamilyColour() {
  static const AutomationFxFamily family{
      "colour",
      rows(),
      {{kFalseColorEnds,
        "falseColorLow and falseColorHigh differ at every frame.",
        {"falseColorLow", "falseColorHigh"},
        {"falseColorLow", "falseColorHigh"},
        requireFalseColorEnds},
       {kExrChoices,
        "part, layer and the channel and slot layer names are choices of "
        "the exrFile resource (resource.list detail full); deep and "
        "subsampled ones are refused.",
        {"exrFile", "part", "layer", "channel"},
        {},
        requireExrSelections}},
      {},
      {&kResourceRefKind, &kExrSelectionKind, &kColorMatchProfileKind},
      {}};
  return family;
}

}  // namespace GroundzeroAutomation
