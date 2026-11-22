#include "automation.h"
#include "automation_cast.h"

#include "toonz/sceneproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/txshlevel.h"

#include <QUuid>

#include <map>

namespace GroundzeroAutomation {
namespace {

using Collection  = TSceneProperties::CastCollection;
using Collections = QList<Collection>;

constexpr int MaxName = 80;

[[noreturn]] void invalid(const QString& message, const QString& reason) {
  throw Error("invalid_params", message, {{"reason", reason}});
}

TSceneProperties& propertiesOf(Document& document) {
  return *document.scene->getProperties();
}

// The setter trims names, cuts them at 80 characters and drops a name equal
// to another ignoring case, all silently: a name is admitted only when the
// setter would store it as given.
QString requestedName(const Collections& collections, const QString& name,
                      const QString& self) {
  if (name.isEmpty() || name.size() > MaxName || name != name.trimmed() ||
      CastShared::hasControl(name))
    invalid(
        "Collection names are 1 to 80 characters without control "
        "characters or white space at either end.",
        "collection_name");
  for (const Collection& collection : collections)
    if (collection.id != self &&
        collection.name.compare(name, Qt::CaseInsensitive) == 0)
      throw Error("name_conflict",
                  "Another collection has that name, ignoring case.",
                  {{"collection_id", collection.id}});
  return name;
}

// Members are cast identities: each listed level needs one no other level
// shares, or the membership would name two levels.
QStringList requestedMembers(Document& document, const QJsonArray& ids) {
  const auto byId = CastShared::levelsByCastId(*document.scene);
  QStringList members;
  for (TXshLevel* level : CastShared::requestedLevels(document, ids)) {
    const QString identity = level->getCastId();
    if (identity.isEmpty() || identity.size() > MaxName ||
        !byId.value(identity))
      throw Error("unsupported_level",
                  "The level's cast identity is missing or shared with "
                  "another level.",
                  {{"level_id", document.idForLevel(level)}});
    members.append(identity);
  }
  return members;
}

int findCollection(const Collections& collections, const QString& id) {
  for (int index = 0; index < collections.size(); ++index)
    if (collections[index].id == id) return index;
  throw Error("not_found", "The document has no such collection.",
              {{"collection_id", id}});
}

QJsonObject describe(Document& document, const Collection& collection) {
  return CastShared::collectionJson(document, collection.id, collection.name,
                                    collection.members);
}

// Store the list and require that the setter kept every entry as given.
void store(Context& context, Document& document, const Collections& planned) {
  context.markMutationStarted();
  propertiesOf(document).setCastCollections(planned);
  if (propertiesOf(document).getCastCollections() != planned)
    throw Error("native_error",
                "The native collection list differs from the one asked for.");
}

QJsonObject result(Document& document, bool changed, const QJsonObject& value,
                   const QJsonValue& previous) {
  return {{"changed", changed},
          {"collection", value},
          {"previous", previous},
          {"consumers", CastShared::consumers(document)}};
}

QJsonValue createCollection(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  Collections collections = propertiesOf(document).getCastCollections();
  if (collections.size() >= CastShared::MaxCollections)
    throw Error(
        "resource_limit", "A scene holds at most 128 collections.",
        {{"limit", "collections"}, {"maximum", CastShared::MaxCollections}});
  Collection created;
  created.name =
      requestedName(collections, params.value("name").toString(), QString());
  created.members =
      requestedMembers(document, params.value("level_ids").toArray());
  created.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
  collections.append(created);
  store(context, document, collections);
  return result(document, true, describe(document, created), QJsonValue());
}

QStringList updatedMembers(Document& document, const QStringList& current,
                           const QJsonObject& change) {
  const QStringList listed =
      requestedMembers(document, change.value("level_ids").toArray());
  const QString mode = change.value("mode").toString();
  if (mode == "replace") return listed;
  QStringList members = current;
  for (const QString& member : listed) {
    if (mode == "add" && !members.contains(member)) members.append(member);
    if (mode == "remove") members.removeAll(member);
  }
  return members;
}

QJsonValue updateCollection(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  Collections collections = propertiesOf(document).getCastCollections();
  const QString id        = requiredString(params, "collection_id");
  const int index         = findCollection(collections, id);
  if (!params.contains("name") && !params.contains("members"))
    invalid("Give name, members or both.", "no_change");
  const QJsonObject previous = describe(document, collections[index]);
  Collection updated         = collections[index];
  if (params.contains("name"))
    updated.name =
        requestedName(collections, params.value("name").toString(), id);
  if (params.contains("members"))
    updated.members = updatedMembers(document, updated.members,
                                     params.value("members").toObject());
  if (updated.members.size() > 100000)
    throw Error("resource_limit", "A collection holds at most 100,000 members.",
                {{"limit", "members"}});
  const bool changed = !(updated == collections[index]);
  if (changed) {
    collections[index] = updated;
    store(context, document, collections);
  }
  return result(document, changed, describe(document, updated), previous);
}

QJsonValue deleteCollection(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  Collections collections    = propertiesOf(document).getCastCollections();
  const QString id           = requiredString(params, "collection_id");
  const int index            = findCollection(collections, id);
  const QJsonObject previous = describe(document, collections[index]);
  collections.removeAt(index);
  store(context, document, collections);
  return QJsonObject{{"changed", true},
                     {"deleted_collection_id", id},
                     {"previous", previous},
                     {"consumers", CastShared::consumers(document)}};
}

QJsonObject handleSchema() {
  return {{"type", "string"},
          {"minLength", 1},
          {"maxLength", 128},
          {"pattern", "^[A-Za-z0-9_-]+$"}};
}

QJsonObject nameSchema() {
  return {{"type", "string"},
          {"minLength", 1},
          {"maxLength", MaxName},
          {"pattern", "^[^\\x00-\\x1f\\x7f-\\x9f]+$"}};
}

QJsonObject levelIdsSchema() {
  return {{"type", "array"},
          {"minItems", 0},
          {"maxItems", CastShared::MaxLevels},
          {"items", handleSchema()}};
}

QJsonObject collectionTool(const QString& name, const QString& description,
                           QJsonObject fields, QJsonArray required) {
  fields.insert("document_id", handleSchema());
  fields.insert("expected_revision",
                QJsonObject{{"type", "string"},
                            {"minLength", 1},
                            {"maxLength", 20},
                            {"pattern", "^(0|[1-9][0-9]*)$"}});
  fields.insert(
      "operation_id",
      QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 128}});
  required.prepend("document_id");
  required.append("expected_revision");
  required.append("operation_id");
  return operation(name, description, fields, required, true);
}

}  // namespace

QJsonArray castCollectionOperations() {
  const QJsonObject members{
      {"type", "object"},
      {"additionalProperties", false},
      {"required", QJsonArray{"mode", "level_ids"}},
      {"properties",
       QJsonObject{{"mode", QJsonObject{{"type", "string"},
                                        {"enum", QJsonArray{"replace", "add",
                                                            "remove"}}}},
                   {"level_ids", levelIdsSchema()}}}};
  return {
      collectionTool("cast.collection.create",
                     "Create a named collection of cast levels.",
                     {{"name", nameSchema()}, {"level_ids", levelIdsSchema()}},
                     {"name", "level_ids"}),
      collectionTool(
          "cast.collection.update",
          "Rename a collection, or replace, add or remove its members.",
          {{"collection_id", handleSchema()},
           {"name", nameSchema()},
           {"members", members}},
          {"collection_id"}),
      collectionTool("cast.collection.delete",
                     "Delete a collection; its levels stay in the cast.",
                     {{"collection_id", handleSchema()}}, {"collection_id"})};
}

QJsonValue executeCastCollection(Context& context, const QString& method,
                                 const QJsonObject& params) {
  static const std::map<QString, QJsonValue (*)(Context&, const QJsonObject&)>
      handlers{{"cast.collection.create", createCollection},
               {"cast.collection.update", updateCollection},
               {"cast.collection.delete", deleteCollection}};
  const auto found = handlers.find(method);
  if (found == handlers.end())
    throw Error("unknown_method", "Unknown cast operation: " + method);
  return found->second(context, params);
}

}  // namespace GroundzeroAutomation
