#include "automation_brush_common.h"
#include "automation_drawing_common.h"
#include "automation_meta_model.h"

#include "tmetaimage.h"
#include "tools/replicator.h"

#include <QMap>

#include <algorithm>

namespace GroundzeroAutomation {
namespace BrushTool {
using namespace DrawingCommon;

namespace {

// The inline names of the contract and the native meta object types.
const QMap<QString, QString>& nativeTypes() {
  static const QMap<QString, QString> types{
      {"mirror", "replicatorMirror"},
      {"grid", "replicatorGrid"},
      {"affine", "replicatorAffine"},
      {"star", "replicatorStar"},
      {"jitter", "replicatorJitter"},
      {"line", "assistantLine"},
      {"ellipse", "assistantEllipse"},
      {"vanishing_point", "assistantVanishingPoint"},
      {"perspective", "assistantPerspective"},
      {"fisheye", "assistantFisheye"}};
  return types;
}

QJsonObject objectSchema(const QStringList& types) {
  const QJsonObject coordinate = numberRange(-kMaxCoordinate, kMaxCoordinate);
  const QJsonObject point      = strictObject(
      {{"name",
        QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 16}}},
       {"x", coordinate},
       {"y", coordinate}},
      {"name", "x", "y"});
  const QJsonObject field = strictObject(
      {{"name",
        QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 32}}},
       {"value",
        QJsonObject{{"oneOf", QJsonArray{typed("boolean"),
                                         numberRange(-1000000, 1000000)}}}}},
      {"name", "value"});
  return strictObject({{"type", choice(types)},
                       {"points", boundedArray(point, 1, 16)},
                       {"fields", boundedArray(field, 0, 16)}},
                      {"type", "points", "fields"});
}

// A field the request sets for every object, never one object's field.
const QString kMagnetism = "magnetism";

// One inline object through the meta model's builder (the one
// assistants.edit uses): the contract's type name becomes the native one,
// `fields` its properties, and the request's magnetism goes to every
// assistant. A refusal names the object's index.
TMetaObjectP makeObject(const QJsonObject& spec, int index, double magnetism) {
  const QString type = nativeTypes().value(spec.value("type").toString());
  QJsonArray properties;
  for (const QJsonValue& value : spec.value("fields").toArray()) {
    const QString name = value.toObject().value("name").toString();
    if (name == kMagnetism)
      throw Error(
          "invalid_params",
          "magnetism is set by the assistance, not by an object",
          {{"reason", "unknown_property"}, {"name", name}, {"object", index}});
    properties.append(value);
  }
  const Meta::TypeSpec* typeSpec = Meta::findTypeSpec(type);
  if (typeSpec &&
      std::any_of(typeSpec->properties.begin(), typeSpec->properties.end(),
                  [](const Meta::PropertySpec& property) {
                    return property.name == kMagnetism;
                  }))
    properties.append(QJsonObject{{"name", kMagnetism}, {"value", magnetism}});
  try {
    return Meta::buildObject(QJsonObject{{"type", type},
                                         {"points", spec.value("points")},
                                         {"properties", properties}});
  } catch (Error& error) {
    error.details.insert("object", index);
    throw;
  }
}

// The copies the replicators emit together, counted as assistants.inspect
// counts them; past the brush engine's multiplier nothing is drawn.
int chainMultiplier(const std::vector<TMetaObjectP>& replicators) {
  int multiplier = Meta::MultiplierLimit + 1;
  try {
    multiplier = Meta::chainMultiplier(replicators, true);
  } catch (const Error& error) {
    if (error.code != "resource_limit") throw;
  }
  if (multiplier > BrushEngine::kMaxMultiplier)
    throw Error("resource_limit",
                "The replicator chain passes the multiplier 32; nothing "
                "was drawn",
                {{"bound", "replication_multiplier"},
                 {"limit", BrushEngine::kMaxMultiplier}});
  return multiplier;
}

}  // namespace

QJsonObject assistanceSchema() {
  const QJsonObject off = strictObject({{"mode", choice({"off"})}}, {"mode"});
  QStringList types;
  for (auto it = nativeTypes().begin(); it != nativeTypes().end(); ++it)
    types.append(it.key());
  const QJsonObject inline_ =
      strictObject({{"mode", choice({"inline"})},
                    {"objects", boundedArray(objectSchema(types), 0, 24)},
                    {"magnetism", numberRange(0, 1)},
                    {"guide_screen_scale", numberRange(0.01, 100)}},
                   {"mode", "objects", "magnetism", "guide_screen_scale"});
  return {{"oneOf", QJsonArray{off, inline_}}};
}

InlineAssistance parseAssistance(const QJsonObject& spec,
                                 const TAffine& imageToTrack) {
  InlineAssistance result;
  if (spec.value("mode").toString() == "off") {
    result.reported = {
        {"mode", "off"}, {"multiplier", 1}, {"fingerprint", QJsonValue()}};
    return result;
  }
  const double magnetism = spec.value("magnetism").toDouble();
  std::vector<TMetaObjectP> replicators, objects;
  int index = 0;
  for (const QJsonValue& value : spec.value("objects").toArray()) {
    TMetaObjectP object = makeObject(value.toObject(), index++, magnetism);
    if (object->getHandler<TReplicator>())
      replicators.push_back(object);
    else
      objects.push_back(object);
  }
  if (replicators.size() > 8 || objects.size() > 16)
    throw Error("resource_limit",
                "Inline assistance takes at most 8 replicators and 16 "
                "assistants",
                {{"bound", "assistance_objects"}});
  result.engine.multiplier = chainMultiplier(replicators);
  auto* drawing            = new TMetaImage;
  {
    TMetaImage::Writer writer(*drawing);
    for (const TMetaObjectP& object : replicators) writer->push_back(object);
    for (const TMetaObjectP& object : objects) writer->push_back(object);
  }
  auto source = std::make_shared<TModifierAssistants::FixedSource>();
  source->sources.push_back({TImageP(drawing), imageToTrack});
  // Only the direction of a track on screen is read from it, to choose
  // between guidelines.
  source->trackToScreen = TScale(spec.value("guide_screen_scale").toDouble());
  TReplicator::scanReplicators(source->sources, nullptr,
                               &result.engine.replicators, true);
  result.engine.source = source;
  result.reported      = {{"mode", "inline"},
                          {"multiplier", result.engine.multiplier},
                          {"fingerprint", jsonDigest(spec)}};
  return result;
}

}  // namespace BrushTool
}  // namespace GroundzeroAutomation
