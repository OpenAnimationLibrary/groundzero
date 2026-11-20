#include "automation_brush_common.h"
#include "automation_drawing_common.h"

#include "tmetaimage.h"
#include "tproperty.h"
#include "tools/assistant.h"
#include "tools/replicator.h"

#include <QMap>

#include <cmath>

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

QJsonObject objectSchema(const QStringList& types, bool replicator) {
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
  QJsonObject properties{{"type", choice(types)},
                         {"points", boundedArray(point, 1, 16)},
                         {"fields", boundedArray(field, 0, 16)}};
  if (replicator) {
    properties.insert("skip_first", range(0, 8192));
    properties.insert("skip_last", range(0, 8192));
  }
  return strictObject(properties, {"type", "points", "fields"});
}

[[noreturn]] void refuseObject(const QString& code, const QString& message,
                               const QString& reason, int index,
                               const QString& name = QString()) {
  QJsonObject details{{"reason", reason}, {"object", index}};
  if (!name.isEmpty()) details.insert("name", name);
  throw Error(code, message, details);
}

// Each requested point in the caller's order: a point can carry others
// along, so every point must end where it was asked to be.
void placePoints(TAssistantBase& handler, const QJsonArray& points, int index) {
  std::vector<std::pair<TStringId, TPointD>> placed;
  for (const QJsonValue& value : points) {
    const QJsonObject point = value.toObject();
    const QString name      = point.value("name").toString();
    const TStringId id(name.toStdString());
    if (!handler.findPoint(id))
      refuseObject("invalid_params", "The type has no point " + name,
                   "unknown_point", index, name);
    const TPointD position(point.value("x").toDouble(),
                           point.value("y").toDouble());
    for (const auto& other : placed)
      if (other.first == id || other.second == position)
        refuseObject("unsupported_geometry",
                     "Points of one object must be named once and apart",
                     "degenerate_controls", index, name);
    handler.movePoint(id, position);
    placed.emplace_back(id, position);
  }
  for (const auto& point : placed)
    if (handler.findPoint(point.first)->position != point.second)
      refuseObject("unsupported_geometry",
                   "The type's constraints moved a requested point",
                   "constrained_point", index,
                   QString::fromStdString(point.first.str()));
}

void setNumber(TMetaObject& object, TProperty* property, const QString& name,
               double value, int index) {
  if (auto* integer = dynamic_cast<TIntProperty*>(property)) {
    const auto range = integer->getRange();
    if (value != std::floor(value) || value < range.first ||
        (integer->isMaxRangeLimited() && value > range.second))
      refuseObject("invalid_params", "The field is outside its native range",
                   "out_of_range", index, name);
  } else if (auto* real = dynamic_cast<TDoubleProperty*>(property)) {
    const auto range = real->getRange();
    if (value < range.first ||
        (real->isMaxRangeLimited() && value > range.second))
      refuseObject("invalid_params", "The field is outside its native range",
                   "out_of_range", index, name);
  } else {
    refuseObject("invalid_params", "The field is not a number", "wrong_type",
                 index, name);
  }
  object.data()[TStringId(name.toStdString())].setDouble(value);
}

void setFields(TMetaObject& object, TAssistantBase& handler,
               const QJsonArray& fields, int index) {
  // Set by the request itself, never by a field.
  static const QStringList reserved{"enabled", "magnetism", "skipFirst",
                                    "skipLast"};
  for (const QJsonValue& value : fields) {
    const QJsonObject field = value.toObject();
    const QString name      = field.value("name").toString();
    TProperty* property =
        handler.getProperties().getProperty(name.toStdString());
    if (!property || reserved.contains(name))
      refuseObject("invalid_params", "The type has no settable field " + name,
                   "unknown_property", index, name);
    const QJsonValue setting = field.value("value");
    if (setting.isBool() != bool(dynamic_cast<TBoolProperty*>(property)))
      refuseObject("invalid_params", "The field has another type", "wrong_type",
                   index, name);
    if (setting.isBool())
      object.data()[TStringId(name.toStdString())].setBool(setting.toBool());
    else
      setNumber(object, property, name, setting.toDouble(), index);
  }
}

TMetaObjectP makeObject(const QJsonObject& spec, int index, double magnetism) {
  const QString type = spec.value("type").toString();
  if (type == "jitter")
    refuseObject("unsupported_kind",
                 "The jitter replicator depends on a process-wide counter "
                 "and is refused (D-DT-12)",
                 "jitter", index);
  TMetaObjectP object(new TMetaObject(nativeTypes().value(type).toStdString()));
  TAssistantBase* handler = object->getHandler<TAssistantBase>();
  if (!handler)
    refuseObject("unsupported_kind", "The type is not available natively",
                 "absent_type", index, type);
  handler->setDefaults();
  placePoints(*handler, spec.value("points").toArray(), index);
  setFields(*object, *handler, spec.value("fields").toArray(), index);
  const TStringId magnetismId("magnetism");
  if (handler->getProperties().getProperty(magnetismId.str()))
    object->data()[magnetismId].setDouble(magnetism);
  for (const char* key : {"skip_first", "skip_last"})
    if (spec.contains(key))
      object
          ->data()[TStringId(QString(key) == "skip_first" ? "skipFirst"
                                                          : "skipLast")]
          .setDouble(spec.value(key).toInt());
  handler->fixData();
  return object;
}

int chainMultiplier(const std::vector<TMetaObjectP>& replicators) {
  long long multiplier = 1;
  for (const TMetaObjectP& object : replicators) {
    const int factor =
        std::max(1, object->getHandler<TReplicator>()->getMultipler());
    multiplier *= factor;
    if (multiplier > BrushEngine::kMaxMultiplier)
      throw Error("resource_limit",
                  "The replicator chain passes the multiplier 32; nothing "
                  "was drawn",
                  {{"bound", "replication_multiplier"},
                   {"limit", BrushEngine::kMaxMultiplier}});
  }
  return int(multiplier);
}

}  // namespace

QJsonObject assistanceSchema(const QStringList& spaces) {
  const QJsonObject off = strictObject({{"mode", choice({"off"})}}, {"mode"});
  const QJsonObject inline_ = strictObject(
      {{"mode", choice({"inline"})},
       {"space", choice(spaces)},
       {"replicators",
        boundedArray(
            objectSchema({"mirror", "grid", "affine", "star", "jitter"}, true),
            0, 8)},
       {"assistants",
        boundedArray(objectSchema({"line", "ellipse", "vanishing_point",
                                   "perspective", "fisheye"},
                                  false),
                     0, 16)},
       {"magnetism", numberRange(0, 1)},
       {"guide_screen_scale", numberRange(0.01, 100)}},
      {"mode", "space", "replicators", "assistants", "magnetism",
       "guide_screen_scale"});
  return {{"oneOf", QJsonArray{off, inline_}}};
}

InlineAssistance parseAssistance(const QJsonObject& spec, const QString& space,
                                 const TAffine& imageToTrack) {
  InlineAssistance result;
  if (spec.value("mode").toString() == "off") {
    result.reported = {
        {"mode", "off"}, {"multiplier", 1}, {"fingerprint", QJsonValue()}};
    return result;
  }
  if (spec.value("space").toString() != space)
    throw Error("invalid_params",
                "The assistance space must be the samples' coordinate space",
                {{"reason", "space"}, {"space", space}});
  const double magnetism = spec.value("magnetism").toDouble();
  std::vector<TMetaObjectP> replicators, objects;
  int index = 0;
  for (const QJsonValue& value : spec.value("replicators").toArray())
    replicators.push_back(makeObject(value.toObject(), index++, magnetism));
  for (const QJsonValue& value : spec.value("assistants").toArray())
    objects.push_back(makeObject(value.toObject(), index++, magnetism));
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
