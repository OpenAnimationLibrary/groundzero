#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QString>
#include <QStringList>

class TFilePath;
class TLevelSet;
class TXshLevel;
class ToonzScene;

namespace GroundzeroAutomation {
class Context;
struct Document;

// The cast toolset (contract w7-library-cast §3, on conversion-production
// C1): cast.organization, cast.folder.create, .rename, .remove,
// cast.levels.update and cast.collection.create, .update, .delete.
QJsonArray castOperations();
QJsonValue executeCast(Context& context, const QString& method,
                       const QJsonObject& params);

// cast.collection.* (automation_cast_collection.cpp).
QJsonArray castCollectionOperations();
QJsonValue executeCastCollection(Context& context, const QString& method,
                                 const QJsonObject& params);

// cast.removal.plan (automation_cast_removal.cpp).
QJsonArray castRemovalOperations();
QJsonValue executeCastRemoval(Context& context, const QString& method,
                              const QJsonObject& params);

// reference.list (automation_reference.cpp).
QJsonArray castReferenceOperations();
QJsonValue executeCastReference(Context& context, const QString& method,
                                const QJsonObject& params);

// cast.duplicates.submit, cast.consolidation.plan and cast.consolidate
// (automation_cast_consolidate.cpp).
QJsonArray castConsolidateOperations();
QJsonValue executeCastConsolidate(Context& context, const QString& method,
                                  const QJsonObject& params);

// cast.relink.probe and cast.level.relink (automation_cast_relink.cpp).
QJsonArray castRelinkOperations();
QJsonValue executeCastRelink(Context& context, const QString& method,
                             const QJsonObject& params);

// cast.level.make_local (automation_cast_local.cpp).
QJsonArray castLocalOperations();
QJsonValue executeCastLocal(Context& context, const QString& method,
                            const QJsonObject& params);

// The descriptor of a write tool of the cast toolset: `fields` and
// `required` plus document_id, expected_revision and operation_id.
QJsonObject castWriteTool(const QString& name, const QString& description,
                          QJsonObject fields, QJsonArray required);

// The removal_digest of a level: SHA-256 of its identity, every exposure the
// native usage index finds in every sheet (with each exposing column's
// reference and lock state), its keep tag and its collections. Empty when the
// inventory is incomplete or has a cycle.
QString automationRemovalDigest(Document& document, TXshLevel* level);

// What each cast level is for: sound for sound levels; reference for a
// drawing level every exposing column of which is a reference column
// (preview off, camera stand on); drawing for any other drawing level; other
// for sub-xsheet, palette and annotation text levels. The walk covers the top
// sheet and every sub-xsheet, bounded like level.remove's usage scan; when it
// stops early, complete is false and unexposed drawing levels stay drawing.
struct CastRoles final {
  QHash<TXshLevel*, QString> roles;
  bool complete = true;
  QString reason;
};
CastRoles automationCastRoles(ToonzScene& scene);

// The handle of the cast folder that holds the level, allocated on first use.
QString automationCastFolderId(Document& document, TXshLevel* level);

// The ids of the collections the level is a member of, in collection order.
QJsonArray automationCastCollectionIds(ToonzScene& scene, TXshLevel* level);

// The cast organization a package manifest records under cast_organization:
// folders by native path, the folder, tags and cover of every level that has
// any beside the default, and the collections. Empty for a scene whose
// organization is the native default, which the manifest then omits.
QJsonObject automationCastOrganizationRecord(ToonzScene& scene);

// Refuse with invalid_package when a reopened scene's cast organization
// differs from the record its manifest carries.
void requireAutomationCastOrganization(const QJsonObject& manifest,
                                       ToonzScene& scene);

// Shared by the cast tool files.
namespace CastShared {

constexpr int MaxLevels      = 256;
constexpr int MaxCollections = 128;

// The consumers report every cast write returns (R-CONS): the scope is this
// document; linked intake levels name files other scenes may also use.
QJsonObject consumers(Document& document);

// The document's cast without repeats, in level-set order.
QList<TXshLevel*> castLevels(ToonzScene& scene);

// Each cast identity and the level holding it; a duplicated identity maps to
// nullptr.
QHash<QString, TXshLevel*> levelsByCastId(ToonzScene& scene);

// A collection as the tools report it: its members in the cast by handle and
// the count of members whose level is no longer in the cast.
QJsonObject collectionJson(Document& document, const QString& id,
                           const QString& name, const QStringList& members);

// Whether a native collection id can be a handle.
bool validCollectionId(const QString& id);

// Read the levels named by handles, each once; invalid_params on a repeat.
QList<TXshLevel*> requestedLevels(Document& document, const QJsonArray& ids);

// Text without control characters, as names and tags must be.
bool hasControl(const QString& text);

}  // namespace CastShared

#ifdef BUILD_UI_PORT_TESTS
void runAutomationCastTests(Context& context);
// Run one step of a cast_duplicates job on the calling thread; false once it
// is terminal.
bool stepCastDuplicates(Context& context, const QString& jobId);
#endif

}  // namespace GroundzeroAutomation
