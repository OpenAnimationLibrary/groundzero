#include "automation_meta_model.h"
#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_files.h"

#include "tproperty.h"
#include "tvariant.h"
#include "tools/assistant.h"
#include "tools/replicator.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <sstream>
#include <map>

namespace GroundzeroAutomation {
namespace Meta {
namespace {

constexpr int SettlePasses  = 4;
constexpr int MaxSkips      = 4096;
constexpr double Coincident = 1e-9;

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

const PropertySpec* findProperty(const TypeSpec& spec, const QString& name) {
  for (const PropertySpec& property : spec.properties)
    if (property.name == name) return &property;
  return nullptr;
}

bool hasPoint(const TypeSpec& spec, const QString& name) {
  return std::any_of(
      spec.points.begin(), spec.points.end(),
      [&name](const PointSpec& point) { return point.name == name; });
}

[[noreturn]] void refuseValue(const QString& reason, const QString& name,
                              const QString& message) {
  throw Error("invalid_params", message, {{"reason", reason}, {"name", name}});
}

[[noreturn]] void refuseGeometry(const QString& type, const QString& message) {
  throw Error("unsupported_geometry", message, {{"type", type}});
}

// --------------------------------------------------- stored data checks

bool finiteIn(const TVariant& value, double minimum, double maximum) {
  return value.getType() == TVariant::Double &&
         std::isfinite(value.getDouble()) && value.getDouble() >= minimum &&
         value.getDouble() <= maximum;
}

// Whether a stored value fits its property; the native property would throw
// on an out-of-range value and the loader would drop the whole frame.
bool fitsProperty(const PropertySpec& property, const TVariant& value) {
  if (property.kind == "bool") return value.getType() == TVariant::Bool;
  if (property.kind == "string") return value.getType() == TVariant::String;
  if (property.kind == "enum")
    return value.getType() == TVariant::String &&
           property.items.contains(QString::fromStdString(value.getString()));
  const double maximum = property.maximum.isNull()
                             ? std::numeric_limits<double>::max()
                             : property.maximum.toDouble();
  if (!finiteIn(value, property.minimum.toDouble(), maximum)) return false;
  return property.kind != "int" ||
         std::floor(value.getDouble()) == value.getDouble();
}

bool validPoint(const TVariant& point) {
  return point.getType() == TVariant::Map &&
         finiteIn(point["x"], -MaxCoordinate, MaxCoordinate) &&
         finiteIn(point["y"], -MaxCoordinate, MaxCoordinate);
}

// Fields of the data the type does not know; they are kept as they are.
int unknownFields(const TypeSpec* spec, const TVariant& data) {
  if (data.getType() != TVariant::Map) return data.isNone() ? 0 : 1;
  int unknown = 0;
  for (const auto& field : data.getMap()) {
    const QString name = QString::fromStdString(field.first.str());
    if (name == "points" && spec && field.second.getType() == TVariant::Map) {
      for (const auto& point : field.second.getMap())
        unknown +=
            hasPoint(*spec, QString::fromStdString(point.first.str())) ? 0 : 1;
      continue;
    }
    if (!spec ||
        (name != "enabled" && name != "points" && !findProperty(*spec, name)))
      ++unknown;
  }
  return unknown;
}

// Whether every field the type knows is typed, finite and inside its range.
bool validData(const TypeSpec& spec, const TVariant& data) {
  if (data.getType() != TVariant::Map) return false;
  for (const auto& field : data.getMap()) {
    const QString name = QString::fromStdString(field.first.str());
    if (name == "enabled") {
      if (field.second.getType() != TVariant::Bool) return false;
    } else if (name == "points") {
      if (field.second.getType() != TVariant::Map) return false;
      for (const auto& point : field.second.getMap())
        if (hasPoint(spec, QString::fromStdString(point.first.str())) &&
            !validPoint(point.second))
          return false;
    } else if (const PropertySpec* property = findProperty(spec, name)) {
      if (!fitsProperty(*property, field.second)) return false;
    }
  }
  return true;
}

// The data the tzm file gives back: numbers with 12 significant digits.
TVariant throughFile(const TVariant& data) {
  TVariant result;
  result.fromString(data.toString());
  return result;
}

// One pass of the type's own normalization: load the data into a handler,
// which fixes its points, and write the points and ranges back (fixData).
TVariant fixedOnce(const QString& type, const TVariant& data) {
  TMetaObject object(type.toStdString(), data);
  if (!object.handler())
    throw Error("unsupported_kind", "The object type is not registered.",
                {{"type", type}});
  object.handler()->fixData();
  return throughFile(object.data());
}

// The data once it is a fixed point of fixData and of the file's 12 digits,
// so the saved file reopens to an object that re-serializes to itself.
TVariant settled(const QString& type, TVariant data) {
  data = throughFile(data);
  for (int pass = 0; pass < SettlePasses; ++pass) {
    const TVariant next = fixedOnce(type, data);
    if (next.toString() == data.toString()) return data;
    data = next;
  }
  refuseGeometry(type, "The object's points do not settle to fixed positions.");
}

// ------------------------------------------------------ typed input

void setPropertyValue(TVariant& data, const PropertySpec& property,
                      const QJsonValue& value) {
  const std::string key = property.name.toStdString();
  if (property.kind == "bool") {
    if (!value.isBool())
      refuseValue("wrong_type", property.name, property.name + " is boolean.");
    data[key].setBool(value.toBool());
    return;
  }
  if (property.kind == "string" || property.kind == "enum") {
    if (!value.isString())
      refuseValue("wrong_type", property.name, property.name + " is text.");
    if (value.toString().size() > 128)
      refuseValue("out_of_range", property.name,
                  property.name + " holds at most 128 characters.");
    if (property.kind == "enum" && !property.items.contains(value.toString()))
      refuseValue("out_of_range", property.name,
                  property.name + " takes one of its listed items.");
    data[key].setString(value.toString().toStdString());
    return;
  }
  if (!value.isDouble())
    refuseValue("wrong_type", property.name, property.name + " is a number.");
  if (std::fabs(value.toDouble()) > 1000000)
    refuseValue("out_of_range", property.name,
                property.name + " is a number of at most 1000000 in size.");
  TVariant number(value.toDouble());
  if (property.kind == "int" &&
      std::floor(value.toDouble()) != value.toDouble())
    refuseValue("not_integer", property.name,
                property.name + " is a whole number.");
  if (!fitsProperty(property, number))
    refuseValue("out_of_range", property.name,
                property.name +
                    " is outside its range; the editor would drop "
                    "the whole drawing when loading it.");
  data[key].setDouble(value.toDouble());
}

void setDefault(TVariant& data, const PropertySpec& property) {
  const std::string key = property.name.toStdString();
  if (data.contains(key)) return;
  if (property.kind == "bool")
    data[key].setBool(property.defaultValue.toBool());
  else if (property.kind == "string" || property.kind == "enum")
    data[key].setString(property.defaultValue.toString().toStdString());
  else
    data[key].setDouble(property.defaultValue.toDouble());
}

void applyPoints(TVariant& data, const TypeSpec& spec,
                 const QJsonArray& points) {
  QSet<QString> seen;
  for (const QJsonValue& value : points) {
    const QJsonObject point = value.toObject();
    const QString name      = point.value("name").toString();
    if (!hasPoint(spec, name))
      refuseValue("unknown_point", name,
                  spec.type + " has no point named " + name + ".");
    if (seen.contains(name))
      refuseValue("duplicate_point", name, "A point is named twice.");
    seen.insert(name);
    TVariant& stored = data["points"][name.toStdString()];
    stored["x"].setDouble(point.value("x").toDouble());
    stored["y"].setDouble(point.value("y").toDouble());
  }
}

void applyProperties(TVariant& data, const TypeSpec& spec,
                     const QJsonArray& properties) {
  QSet<QString> seen;
  for (const QJsonValue& value : properties) {
    const QJsonObject entry      = value.toObject();
    const QString name           = entry.value("name").toString();
    const PropertySpec* property = findProperty(spec, name);
    if (!property)
      refuseValue("unknown_property", name,
                  spec.type + " has no property named " + name + ".");
    if (seen.contains(name))
      refuseValue("duplicate_property", name, "A property is named twice.");
    seen.insert(name);
    setPropertyValue(data, *property, entry.value("value"));
  }
}

void applySpec(TVariant& data, const TypeSpec& spec, const QJsonObject& input) {
  if (input.value("enabled").isBool())
    data["enabled"].setBool(input.value("enabled").toBool());
  applyPoints(data, spec, input.value("points").toArray());
  applyProperties(data, spec, input.value("properties").toArray());
}

// --------------------------------------------------- degenerate controls

TPointD pointOf(const TVariant& data, const char* name) {
  const TVariant& point = data["points"][std::string(name)];
  return TPointD(point["x"].getDouble(), point["y"].getDouble());
}

bool coincide(const TVariant& data, const char* a, const char* b) {
  return tdistance(pointOf(data, a), pointOf(data, b)) < Coincident;
}

bool flatCell(const TVariant& data, const char* center, const char* a,
              const char* b) {
  const TPointD origin = pointOf(data, center);
  return std::fabs(cross(pointOf(data, a) - origin,
                         pointOf(data, b) - origin)) < Coincident;
}

// The defining points of each type that must not coincide, and the cells
// that must not be flat.
bool degenerate(const QString& type, const TVariant& data) {
  static const std::map<QString, std::function<bool(const TVariant&)>> rules{
      {"assistantLine",
       [](const TVariant& d) { return coincide(d, "a", "b"); }},
      {"assistantVanishingPoint",
       [](const TVariant& d) {
         return coincide(d, "a0", "a1") || coincide(d, "b0", "b1");
       }},
      {"assistantEllipse",
       [](const TVariant& d) {
         return coincide(d, "center", "a") || coincide(d, "center", "b");
       }},
      {"assistantFisheye",
       [](const TVariant& d) {
         return coincide(d, "center", "a") || coincide(d, "center", "b");
       }},
      {"assistantPerspective",
       [](const TVariant& d) {
         return coincide(d, "o", "x") || coincide(d, "o", "y") ||
                coincide(d, "o", "z");
       }},
      {"replicatorMirror",
       [](const TVariant& d) { return coincide(d, "a", "b"); }},
      {"replicatorGrid",
       [](const TVariant& d) { return flatCell(d, "center", "a", "b"); }},
      {"replicatorAffine",
       [](const TVariant& d) {
         return flatCell(d, "center0", "a0", "b0") ||
                flatCell(d, "center1", "a1", "b1");
       }},
      {"replicatorStar",
       [](const TVariant& d) { return coincide(d, "center", "a"); }}};
  const auto rule = rules.find(type);
  return rule != rules.end() && rule->second(data);
}

TMetaObjectP finish(const TypeSpec& spec, TVariant data) {
  data = settled(spec.type, data);
  if (!validData(spec, data))
    refuseGeometry(spec.type,
                   "The object's fixed points leave the drawing range of "
                   "-32768..32768.");
  if (degenerate(spec.type, data))
    refuseGeometry(spec.type,
                   "The object's defining points coincide or its cell is "
                   "flat, so it defines no guide or copy.");
  return TMetaObjectP(new TMetaObject(spec.type.toStdString(), data));
}

const TypeSpec& creatableSpec(const QString& type) {
  const TypeSpec* spec = findTypeSpec(type);
  if (!spec || !spec->creatable)
    throw Error("unsupported_kind",
                "The worker does not create objects of this type; see "
                "assistants.types.",
                {{"type", type},
                 {"refusal", spec ? spec->refusal : QString("unregistered")}});
  return *spec;
}

// ------------------------------------------------------- replication

// Copies one replicator emits of a replicated track, counted from the points
// it actually returns (the affine replicator's own count is wrong,
// replicatoraffine.cpp:245-268). Tracks it skips are around the counted one.
int emittedCopies(const TMetaObject& object) {
  const auto* replicator = object.getHandler<TReplicator>();
  if (!replicator) return 1;
  const QString type = QString::fromStdString(object.getTypeName());
  const int skipped  = replicator->getSkipFirst() + replicator->getSkipLast();
  if (!profileTypes().contains(type) || type == "replicatorJitter" ||
      skipped > MaxSkips)
    return std::max(1, replicator->getMultipler());
  TReplicator::PointList points;
  for (int index = 0; index <= skipped; ++index)
    points.push_back(TPointD(index, 0));
  const int before = int(points.size());
  replicator->getPoints(TAffine(), points);
  return 1 + int(points.size()) - before;
}

QJsonValue storedValue(const PropertySpec& property, const TVariant& data) {
  const TVariant& value = data[property.name.toStdString()];
  if (property.kind == "bool") return value.getBool();
  if (property.kind == "string" || property.kind == "enum")
    return QString::fromStdString(value.getString());
  return value.getDouble();
}

QString sha256(const QByteArray& bytes) {
  return "sha256:" + QString::fromLatin1(QCryptographicHash::hash(
                                             bytes, QCryptographicHash::Sha256)
                                             .toHex());
}

void setDrawing(Context& context, TXshSimpleLevel* level, const TFrameId& frame,
                const TImageP& image) {
  const bool changed = context.mutationStarted();
  context.markMutationStarted();
  if (!writeFaultFires(context, "native:set-frame"))
    level->setFrame(frame, image);
  if (!level->isFid(frame) || !level->getFrame(frame, false)) {
    if (!changed) context.resetMutationStarted();
    throw Error("native_error",
                "The native level did not take the drawing; nothing changed.",
                {{"reason", "silent_refusal"},
                 {"drawing", QString::fromStdString(frame.expand())}});
  }
  level->touchFrame(frame);
  level->setDirtyFlag(true);
}

// ------------------------------------------------------ foreign files

[[noreturn]] void rejectFile(const QString& message) {
  throw Error("rejected", "The .tzm file is not admitted: " + message);
}

bool numberChar(char c) {
  return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '+' ||
         c == '.';
}

// Skip a string at `index` (its opening quote), refusing \u escapes.
int skipString(const QByteArray& text, int index) {
  for (++index; index < text.size(); ++index) {
    if (text[index] == '"') return index;
    if (text[index] != '\\') continue;
    if (++index < text.size() && text[index] == 'u')
      rejectFile(
          "it holds a \\u escape, which the editor's reader decodes "
          "wrongly.");
  }
  rejectFile("a string is not closed.");
}

// A lexical pass before the native reader: bounded nesting (the reader
// recurses without a bound) and numbers the reader would read as NaN,
// infinity or 0 (it replaces a number it cannot read with 0).
void checkTokens(const QByteArray& text) {
  int depth = 0;
  for (int index = 0; index < text.size(); ++index) {
    const char c = text[index];
    if (c == '"') {
      index = skipString(text, index);
    } else if (c == '[' || c == '{') {
      if (++depth > MaxFileDepth)
        throw Error("resource_limit", "The file nests deeper than 16 levels.");
    } else if (c == ']' || c == '}') {
      --depth;
    } else if (std::isdigit(static_cast<unsigned char>(c)) || c == '-' ||
               c == '+' || c == '.') {
      int end = index;
      while (end < text.size() && numberChar(text[end])) ++end;
      bool ok            = false;
      const double value = text.mid(index, end - index).toDouble(&ok);
      if (!ok || !std::isfinite(value))
        rejectFile("it holds a number that is not finite: " +
                   QString::fromLatin1(text.mid(index, end - index).left(32)));
      index = end - 1;
    }
  }
}

void checkObject(const TVariant& object, QSet<QString>& types) {
  const TVariant& type = object["type"];
  if (object.getType() != TVariant::Map || type.getType() != TVariant::String ||
      type.getString().empty())
    rejectFile("an object has no type; the editor drops it.");
  const QString name   = QString::fromStdString(type.getString());
  const TypeSpec* spec = findTypeSpec(name);
  if (spec && !validData(*spec, object["data"]))
    rejectFile("a " + name +
               " object holds a value of the wrong type or out of range; "
               "the editor would drop its whole drawing.");
  types.insert(name);
}

int checkFrames(const TVariant& frames, QSet<QString>& types) {
  if (frames.getType() != TVariant::Map) rejectFile("it has no frames map.");
  if (frames.size() > MaxFileFrames)
    throw Error("resource_limit", "The file holds more than 4096 frames.");
  int objects = 0;
  for (const auto& frame : frames.getMap()) {
    if (TFrameId(frame.first.str()).getNumber() <= 0)
      rejectFile("a frame has no drawing number.");
    const TVariant& list = frame.second["objects"];
    if (list.getType() != TVariant::List)
      rejectFile("a frame has no objects list.");
    if (list.size() > MaxObjects)
      throw Error("resource_limit", "A frame holds more than 64 objects.");
    for (const TVariant& object : list.getList()) checkObject(object, types);
    objects += list.size();
  }
  return objects;
}

}  // namespace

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

const TypeSpec* findTypeSpec(const QString& type) {
  for (const TypeSpec& spec : typeSpecs())
    if (spec.type == type) return &spec;
  return nullptr;
}

TMetaObjectP buildObject(const QJsonObject& input) {
  const TypeSpec& spec = creatableSpec(input.value("type").toString());
  TMetaObject prototype(spec.type.toStdString());
  prototype.setDefaults();
  TVariant data = prototype.data();
  for (const PropertySpec& property : spec.properties)
    setDefault(data, property);
  data["enabled"].setBool(input.value("enabled").toBool(true));
  applySpec(data, spec, input);
  return finish(spec, data);
}

TMetaObjectP updatedObject(const TMetaObject& object,
                           const QJsonObject& update) {
  const QString type   = QString::fromStdString(object.getTypeName());
  const TypeSpec* spec = findTypeSpec(type);
  if (!spec || !editable(object))
    throw Error("unsupported_content",
                "This object is kept as it is: its type or data is not one "
                "the worker edits. It can only be moved or removed.",
                {{"type", type}, {"reason", "not_editable"}});
  TVariant data = object.data();
  applySpec(data, *spec, update);
  return finish(*spec, data);
}

bool editable(const TMetaObject& object) {
  const TypeSpec* spec =
      findTypeSpec(QString::fromStdString(object.getTypeName()));
  if (!spec || !spec->creatable || !validData(*spec, object.data()))
    return false;
  try {
    return fixedOnce(spec->type, object.data()).toString() ==
           object.data().toString();
  } catch (...) {
    return false;
  }
}

QString objectDigest(const TMetaObject& object) {
  return sha256(
      QJsonDocument(metaObjectRecord(object)).toJson(QJsonDocument::Compact));
}

QJsonObject objectView(const TMetaObject& object, int index) {
  const QString type   = QString::fromStdString(object.getTypeName());
  const TypeSpec* spec = findTypeSpec(type);
  const TVariant& data = object.data();
  const bool valid     = spec && validData(*spec, data);
  QJsonArray points, properties;
  QJsonValue multiplier = QJsonValue::Null;
  if (valid) {
    for (const PointSpec& point : spec->points) {
      const TPointD position = pointOf(data, point.name.toLatin1().constData());
      points.append(QJsonObject{
          {"name", point.name}, {"x", position.x}, {"y", position.y}});
    }
    for (const PropertySpec& property : spec->properties)
      properties.append(QJsonObject{{"name", property.name},
                                    {"value", storedValue(property, data)}});
    if (object.getHandler<TReplicator>()) {
      const int copies = emittedCopies(object);
      if (copies <= MultiplierLimit) multiplier = copies;
    }
  }
  return {{"index", index},
          {"object_digest", objectDigest(object)},
          {"type", type},
          {"family", spec ? spec->family : QString("unknown")},
          {"enabled", data["enabled"].getBool()},
          {"points", points},
          {"properties", properties},
          {"multiplier", multiplier},
          {"editable", editable(object)},
          {"preserved_fields", std::min(unknownFields(spec, data), 256)}};
}

int chainMultiplier(const std::vector<TMetaObjectP>& objects,
                    bool refuseOverLimit) {
  long long product = 1;
  for (size_t index = 0; index < objects.size(); ++index) {
    const auto* replicator = objects[index]->getHandler<TReplicator>();
    if (!replicator || !replicator->getEnabled()) continue;
    const long long copies = emittedCopies(*objects[index]);
    if (product * copies <= MultiplierLimit) {
      product *= copies;
      continue;
    }
    if (refuseOverLimit)
      throw Error("resource_limit",
                  "The replicators would emit more than 256 copies; the "
                  "editor would skip a replicator without saying so.",
                  {{"limit", MultiplierLimit},
                   {"index", int(index)},
                   {"copies", double(product * copies)}});
  }
  return int(product);
}

std::vector<TMetaObjectP> objectsOf(const TImageP& image) {
  const auto* meta = dynamic_cast<const TMetaImage*>(image.getPointer());
  if (!meta)
    throw Error("unsupported_type", "The drawing is not a META drawing.");
  std::vector<TMetaObjectP> objects;
  TMetaImage::Reader reader(*meta);
  for (TMetaObjectListCW::iterator object = reader->begin();
       object != reader->end(); ++object)
    if (*object) objects.push_back(TMetaObjectP((*object)->clone()));
  return objects;
}

TImageP drawingOf(const std::vector<TMetaObjectP>& objects) {
  auto* image = new TMetaImage();
  TMetaImage::Writer writer(*image);
  for (const TMetaObjectP& object : objects) writer->push_back(object);
  return TImageP(image);
}

int serializedBytes(const std::vector<TMetaObjectP>& objects) {
  TVariant list(TVariant::List);
  for (const TMetaObjectP& object : objects) {
    TVariant entry;
    entry["type"].setString(object->getTypeName());
    entry["data"] = object->data();
    list.append(entry);
  }
  return int(list.toString(true).size());
}

bool isMetaLevel(const TXshSimpleLevel* level) {
  return level && level->getType() == META_XSHLEVEL;
}

void publishDrawing(Context& context, TXshSimpleLevel* level,
                    const TFrameId& frame, const TImageP& image) {
  const CanonicalDrawing canonical =
      canonicalDrawing(context, image, nullptr, frame);
  setDrawing(context, level, frame, canonical.image);
}

QJsonObject drawingSummary(TXshSimpleLevel* level, const TFrameId& frame) {
  const TImageP image = DrawingCommon::imageFor(level, frame);
  return {{"drawing_id", DrawingCommon::frameJson(frame)},
          {"format", "meta"},
          {"sharing", "all_exposures"},
          {"coordinate_space", "drawing_native"},
          {"object_count", int(objectsOf(image).size())}};
}

void validateLevel(TXshSimpleLevel* level) {
  if (level->getFrameCount() > 4096)
    throw Error("resource_limit",
                "Persistence admits at most 4096 drawings per level");
  const QRegularExpression suffix(
      QRegularExpression::anchoredPattern("[a-z]{0,8}"));
  for (const TFrameId& frame : level->getFids()) {
    if (frame.getNumber() < 1 || frame.getNumber() > 999999 ||
        !suffix.match(frame.getLetter()).hasMatch())
      throw Error("unsupported_drawing_id",
                  "Persistence requires drawing numbers 1..999999 and "
                  "lowercase ASCII suffixes");
    const auto objects = objectsOf(DrawingCommon::imageFor(level, frame));
    if (int(objects.size()) > MaxObjects ||
        serializedBytes(objects) > MaxDrawingBytes)
      throw Error("resource_limit",
                  "A META drawing holds more than 64 objects or 64 KiB.",
                  {{"drawing", QString::fromStdString(frame.expand())}});
  }
}

namespace {

struct ChainLink final {
  int index;
  const TReplicator* replicator;
};

// The replicators that run, in order: enabled, editable, and within the
// editor's budget.
std::vector<ChainLink> activeChain(const std::vector<TMetaObjectP>& objects) {
  std::vector<ChainLink> chain;
  long long product = 1;
  for (size_t index = 0; index < objects.size(); ++index) {
    const auto* replicator = objects[index]->getHandler<TReplicator>();
    if (!replicator || !replicator->getEnabled() || !editable(*objects[index]))
      continue;
    const long long copies = emittedCopies(*objects[index]);
    if (product * copies > MultiplierLimit) continue;
    product *= copies;
    chain.push_back({int(index), replicator});
  }
  return chain;
}

// Which replicators made each copy: every replicator appends, for each
// copy it makes, one point per replicated track in track order.
std::vector<std::vector<int>> copyPaths(const std::vector<ChainLink>& chain) {
  TReplicator::PointList tracks{TPointD()};
  std::vector<std::vector<int>> paths{{}};
  for (const ChainLink& link : chain) {
    const int before = int(tracks.size());
    link.replicator->getPoints(TAffine(), tracks);
    const int first = std::min(link.replicator->getSkipFirst(), before);
    const int last  = std::max(before - link.replicator->getSkipLast(), first);
    for (int added = before; added < int(tracks.size()); ++added) {
      std::vector<int> path =
          paths[size_t(first + (added - before) % std::max(last - first, 1))];
      path.push_back(link.index);
      paths.push_back(path);
    }
  }
  return paths;
}

bool inRange(const TPointD& point) {
  return std::isfinite(point.x) && std::isfinite(point.y) &&
         std::fabs(point.x) <= MaxCoordinate &&
         std::fabs(point.y) <= MaxCoordinate;
}

}  // namespace

std::vector<Copy> replicate(const std::vector<TMetaObjectP>& objects,
                            const std::vector<TPointD>& polyline,
                            int maxPoints) {
  const std::vector<ChainLink> chain        = activeChain(objects);
  const std::vector<std::vector<int>> paths = copyPaths(chain);
  if (qint64(paths.size()) * qint64(polyline.size()) > maxPoints)
    throw Error(
        "resource_limit",
        "The copies of the polyline would hold more than 65536 points.",
        {{"copies", int(paths.size())}, {"points", int(polyline.size())}});
  std::vector<Copy> copies;
  for (const auto& path : paths) copies.push_back({path, {}});
  for (const TPointD& point : polyline) {
    TReplicator::PointList made{point};
    for (const ChainLink& link : chain)
      link.replicator->getPoints(TAffine(), made);
    if (made.size() != copies.size())
      throw Error("native_error",
                  "A replicator made a different number of copies per point.");
    for (size_t copy = 0; copy < made.size(); ++copy) {
      if (!inRange(made[copy]))
        throw Error("unsupported_geometry",
                    "A copy of the polyline leaves the drawing range of "
                    "-32768..32768.",
                    {{"copy", int(copy)}});
      copies[copy].points.push_back(made[copy]);
    }
  }
  return copies;
}

std::vector<Guide> guides(const std::vector<TMetaObjectP>& objects,
                          const std::vector<TPointD>& samples, int maxGuides) {
  std::vector<Guide> result;
  for (size_t sample = 0; sample < samples.size(); ++sample)
    for (size_t index = 0; index < objects.size(); ++index) {
      const auto* assistant = objects[index]->getHandler<TAssistant>();
      if (!assistant || !assistant->getEnabled() || !editable(*objects[index]))
        continue;
      TGuidelineList lines;
      assistant->getGuidelines(samples[sample], TAffine(), TPixelD(), lines);
      for (const TGuidelineP& line : lines) {
        const TPointD nearest = line->nearestPoint(samples[sample]);
        if (!inRange(nearest)) continue;
        if (int(result.size()) >= maxGuides)
          throw Error("resource_limit",
                      "The samples meet more than 4096 guidelines.");
        result.push_back({int(sample), int(index), nearest,
                          std::max(0.0, std::min(1.0, line->magnetism))});
      }
    }
  return result;
}

QJsonObject tzmSummary(const QByteArray& bytes) {
  if (bytes.size() > MaxFileBytes)
    throw Error("resource_limit", "The file is larger than 4 MiB.");
  checkTokens(bytes);
  TVariant root;
  try {
    std::istringstream stream(bytes.toStdString());
    root.fromStream(stream);
  } catch (const TException& error) {
    rejectFile(QString::fromStdWString(error.getMessage()));
  }
  if (root["type"].getString() != "tzm") rejectFile("its type is not tzm.");
  if (root["version"].getType() != TVariant::Double ||
      root["version"].getDouble() != 0.0)
    rejectFile("its version is not 0, the only one this build reads.");
  QSet<QString> types;
  const int objects = checkFrames(root["frames"], types);
  QStringList names = types.values();
  names.sort();
  return {{"frames", root["frames"].size()},
          {"objects", objects},
          {"types", QJsonArray::fromStringList(names)}};
}

}  // namespace Meta
}  // namespace GroundzeroAutomation
