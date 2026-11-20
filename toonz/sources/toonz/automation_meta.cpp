#include "automation_meta.h"

#include "tmetaimage.h"
#include "tproperty.h"
#include "tools/assistant.h"
#include "tools/replicator.h"

#include <QSet>

#include <algorithm>
#include <map>
#include <vector>

namespace GroundzeroAutomation {
namespace {

constexpr int MaxTypes      = 32;
constexpr int MaxTypePoints = 16;
constexpr int MaxProperties = 32;

// The types the worker creates (profile assistants-v1). A registered type
// outside it is listed and refused; the jitter replicator seeds from a
// process-global counter (D-SR-24), so it is listed and never created.
const QSet<QString>& profileTypes() {
  static const QSet<QString> types{
      "assistantLine",    "assistantVanishingPoint", "assistantEllipse",
      "assistantFisheye", "assistantPerspective",    "replicatorMirror",
      "replicatorGrid",   "replicatorAffine",        "replicatorStar",
      "replicatorJitter"};
  return types;
}

struct PointSpec final {
  QString name;
  TPointD position;
};

struct PropertySpec final {
  QString name;
  QString kind;
  QJsonValue minimum = QJsonValue::Null;
  QJsonValue maximum = QJsonValue::Null;
  QStringList items;
  QJsonValue defaultValue;
};

struct TypeSpec final {
  QString type;
  QString family;
  std::vector<PointSpec> points;
  std::vector<PropertySpec> properties;
  bool creatable = false;
  QString refusal;
};

template <typename T>
void rangeOf(const TRangeProperty<T>& property, PropertySpec& spec) {
  spec.minimum = double(property.getRange().first);
  if (property.isMaxRangeLimited())
    spec.maximum = double(property.getRange().second);
  spec.defaultValue = double(property.getValue());
}

PropertySpec propertySpec(TProperty* property) {
  PropertySpec spec;
  spec.name = QString::fromStdString(property->getName());
  if (auto* flag = dynamic_cast<TBoolProperty*>(property)) {
    spec.kind         = "bool";
    spec.defaultValue = flag->getValue();
  } else if (auto* real = dynamic_cast<TDoubleProperty*>(property)) {
    spec.kind = "double";
    rangeOf(*real, spec);
  } else if (auto* whole = dynamic_cast<TIntProperty*>(property)) {
    spec.kind = "int";
    rangeOf(*whole, spec);
  } else if (auto* choice = dynamic_cast<TEnumProperty*>(property)) {
    spec.kind = "enum";
    for (const std::wstring& item : choice->getRange())
      spec.items.append(QString::fromStdWString(item));
    spec.defaultValue = QString::fromStdWString(choice->getValue());
  } else if (auto* text = dynamic_cast<TStringProperty*>(property)) {
    spec.kind         = "string";
    spec.defaultValue = QString::fromStdWString(text->getValue());
  }
  return spec;
}

// A prototype of the type, made as the Edit Assistants tool makes a new
// object (editassistantstool.cpp: new TMetaObject, setDefaults), without a
// TTool; its points and properties are the type's controls.
bool typeSpec(const QString& name, TypeSpec& spec) {
  TMetaObject prototype(name.toStdString());
  prototype.setDefaults();
  const auto* handler = prototype.getHandler<TAssistantBase>();
  if (!handler) return false;
  spec.type = name;
  spec.family =
      dynamic_cast<const TReplicator*>(handler) ? "replicator" : "assistant";
  for (const TAssistantPoint* point : handler->pointsOrder())
    spec.points.push_back(
        {QString::fromStdString(point->name.str()), point->position});
  TPropertyGroup& group = handler->getProperties();
  for (int index = 0; index < group.getPropertyCount(); ++index) {
    PropertySpec property = propertySpec(group.getProperty(index));
    if (property.name != "enabled" && !property.kind.isEmpty())
      spec.properties.push_back(property);
  }
  if (name == "replicatorJitter")
    spec.refusal = "nondeterministic";
  else if (!profileTypes().contains(name))
    spec.refusal = "not_in_profile";
  spec.creatable = spec.refusal.isEmpty();
  return true;
}

// Every assistant and replicator type the build registers, by name. The
// registry also holds aliases; each type is listed once, under its name.
const std::vector<TypeSpec>& typeSpecs() {
  static const std::vector<TypeSpec> specs = [] {
    std::vector<TypeSpec> result;
    for (const auto& entry : TMetaObject::getRegistry()) {
      const auto* type = dynamic_cast<const TAssistantType*>(entry.second);
      if (!type || type->name != entry.first) continue;
      TypeSpec spec;
      if (typeSpec(QString::fromStdString(entry.first.str()), spec))
        result.push_back(spec);
    }
    std::sort(result.begin(), result.end(),
              [](const TypeSpec& left, const TypeSpec& right) {
                return left.type < right.type;
              });
    return result;
  }();
  return specs;
}

QJsonObject propertyJson(const PropertySpec& property) {
  return {{"name", property.name},
          {"type", property.kind},
          {"minimum", property.minimum},
          {"maximum", property.maximum},
          {"items", QJsonArray::fromStringList(property.items)},
          {"default", property.defaultValue}};
}

QJsonObject typeJson(const TypeSpec& spec) {
  QJsonArray points;
  for (const PointSpec& point : spec.points)
    points.append(QJsonObject{{"name", point.name},
                              {"default_x", point.position.x},
                              {"default_y", point.position.y}});
  QJsonArray properties;
  for (const PropertySpec& property : spec.properties)
    properties.append(propertyJson(property));
  return {{"type", spec.type},
          {"family", spec.family},
          {"points", points},
          {"properties", properties},
          {"creatable", spec.creatable},
          {"refusal",
           spec.refusal.isEmpty() ? QJsonValue() : QJsonValue(spec.refusal)}};
}

QJsonValue listTypes(Context&, const QJsonObject&) {
  const std::vector<TypeSpec>& specs = typeSpecs();
  if (int(specs.size()) > MaxTypes)
    throw Error("native_error",
                "The build registers more assistant types than the catalog "
                "lists.",
                {{"types", int(specs.size())}, {"limit", MaxTypes}});
  QJsonArray types;
  for (const TypeSpec& spec : specs) {
    if (int(spec.points.size()) > MaxTypePoints ||
        int(spec.properties.size()) > MaxProperties)
      throw Error("native_error",
                  "An assistant type has more controls than the catalog lists.",
                  {{"type", spec.type}});
    types.append(typeJson(spec));
  }
  return QJsonObject{{"types", types},
                     {"multiplier_limit", MetaMultiplierLimit},
                     {"profile", "assistants-v1"}};
}

}  // namespace

QJsonArray assistantsOperations() {
  return {operation(
      "assistants.types",
      "List the assistant and replicator types this build registers, each "
      "with its named points and default positions, its typed properties "
      "with ranges and defaults, and whether the worker can create it "
      "(profile assistants-v1). Reads no document.",
      {}, {})};
}

QJsonValue executeAssistants(Context& context, const QString& method,
                             const QJsonObject& params) {
  using Handler = QJsonValue (*)(Context&, const QJsonObject&);
  static const std::map<QString, Handler> handlers{
      {"assistants.types", listTypes}};
  const auto found = handlers.find(method);
  if (found == handlers.end())
    throw Error("method_not_found", "Unknown assistants operation: " + method);
  return found->second(context, params);
}

}  // namespace GroundzeroAutomation
