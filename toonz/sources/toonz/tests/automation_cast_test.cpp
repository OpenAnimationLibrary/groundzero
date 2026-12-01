#include "automation.h"
#include "automation_cast.h"
#include "automation_dispatch.h"

#include "tfilepath.h"
#include "tstream.h"
#include "toonz/levelset.h"
#include "toonz/sceneproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/txshlevel.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QSet>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>
#include <vector>

// Cast organization (contract w7-library-cast §3.1, LC-1) and probes P-LC-5,
// P-LC-6 and P-LC-7.
namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

QJsonObject request(Dispatcher& dispatcher, const QString& method,
                    QJsonObject params) {
  static int sequence = 0;
  static const QStringList reads{"cast.organization",       "cast.list",
                                 "cast.removal.plan",       "job.result",
                                 "cast.consolidation.plan", "column.cells"};
  if (!params.contains("operation_id") && !reads.contains(method))
    params.insert("operation_id", "cast-test-" + QString::number(++sequence));
  return dispatcher.dispatch(
      {{"id", "cast"}, {"method", method}, {"params", params}});
}

QJsonObject result(Dispatcher& dispatcher, const QString& method,
                   const QJsonObject& params) {
  const auto response = request(dispatcher, method, params);
  if (!response.contains("result"))
    throw std::runtime_error(
        (method + ": " + QJsonDocument(response).toJson(QJsonDocument::Compact))
            .toStdString());
  return response.value("result").toObject();
}

QJsonObject failure(Dispatcher& dispatcher, const QString& method,
                    const QJsonObject& params) {
  const auto response = request(dispatcher, method, params);
  if (!response.contains("error"))
    throw std::runtime_error(
        (method + " succeeded where it must fail").toStdString());
  return response.value("error").toObject();
}

QJsonObject at(Document& document, QJsonObject params = {}) {
  params.insert("document_id", document.id);
  params.insert("expected_revision", document.revisionText());
  return params;
}

QString codeOf(const QJsonObject& error) {
  return error.value("code").toString();
}

QString reasonOf(const QJsonObject& error) {
  return error.value("details").toObject().value("reason").toString();
}

Document& createDocument(Context& context, Dispatcher& dispatcher,
                         const QString& name) {
  const auto created =
      result(dispatcher, "scene.create",
             {{"name", name}, {"width_px", 32}, {"height_px", 32}});
  return context.document(created.value("document_id").toString());
}

QString createLevel(Dispatcher& dispatcher, Document& document,
                    const QString& name, int drawings) {
  const QString level =
      result(dispatcher, "level.create",
             at(document, {{"name", name}, {"format", "vector"}}))
          .value("level_id")
          .toString();
  for (int number = 1; number <= drawings; ++number)
    result(dispatcher, "drawing.create",
           at(document,
              {{"level_id", level},
               {"drawing_id", QJsonObject{{"number", number}, {"suffix", ""}}},
               {"format", "vector"}}));
  return level;
}

QJsonObject organization(Dispatcher& dispatcher, Document& document) {
  return result(dispatcher, "cast.organization", at(document));
}

QJsonObject folderNamed(const QJsonObject& organized, const QString& name) {
  for (const QJsonValue& folder : organized.value("folders").toArray())
    if (folder.toObject().value("name") == name) return folder.toObject();
  throw std::runtime_error(("no folder " + name).toStdString());
}

QJsonObject levelRow(const QJsonObject& organized, const QString& id) {
  for (const QJsonValue& level : organized.value("levels").toArray())
    if (level.toObject().value("level_id") == id) return level.toObject();
  throw std::runtime_error(("no level " + id).toStdString());
}

QString createFolder(Dispatcher& dispatcher, Document& document,
                     const QString& parent, const QString& name) {
  return result(dispatcher, "cast.folder.create",
                at(document, {{"parent_id", parent}, {"name", name}}))
      .value("folder")
      .toObject()
      .value("folder_id")
      .toString();
}

// --------------------------------------------------------------- probes --

QStringList savedFolders(TLevelSet& set, const QString& file) {
  {
    TOStream out(TFilePath(file.toStdWString()));
    out.openChild("levelSet");
    set.saveData(out);
    out.closeChild();
  }
  TLevelSet loaded;
  TIStream in(TFilePath(file.toStdWString()));
  std::string tag;
  require(in.matchTag(tag) && tag == "levelSet", "P-LC-5: no levelSet tag");
  loaded.loadData(in);
  in.closeChild();
  QStringList names;
  std::vector<TFilePath> pending{TFilePath()};
  while (!pending.empty()) {
    const TFilePath parent = pending.back();
    pending.pop_back();
    std::vector<TFilePath> children;
    loaded.listFolders(children, parent);
    for (const TFilePath& child : children) {
      // TFilePath spells nesting with the platform's separator
      names.append(QDir::fromNativeSeparators(child.getQString()));
      pending.push_back(child);
    }
  }
  names.append("default=" + QDir::fromNativeSeparators(
                                loaded.getDefaultFolder().getQString()));
  names.sort();
  return names;
}

// P-LC-5: what the native save keeps of folder names and nesting.
void probeFolderNames(Context& context) {
  QTemporaryDir scratch(
      QDir(context.scratchDirectory()).filePath("castXXXXXX"));
  TLevelSet set;
  const TFilePath root = set.getDefaultFolder();
  set.createFolder(root, L"Ep.01");
  set.createFolder(root, QString::fromUtf8("\xc3\x89pisode").toStdWString());
  set.createFolder(root, L"Empty");
  TFilePath deep = root;
  for (int depth = 2; depth <= 8; ++depth)
    deep = set.createFolder(deep, L"D" + std::to_wstring(depth));
  const QStringList kept = savedFolders(set, scratch.filePath("names.xml"));
  std::cerr << "automation-cast-test: P-LC-5 folders after save and load: "
            << kept.join(" | ").toStdString() << '\n';
  // Dots cut the name (TFilePath::getName drops the type); other text is
  // written and read as UTF-8, so the worker refuses dots but admits any
  // letters (AM-W7L-16, which amends D-CP-12).
  require(!kept.contains("Cast/Ep.01") && kept.contains("Cast/Ep"),
          "P-LC-5: a dotted folder name was not cut at the dot");
  require(kept.contains(QString::fromUtf8("Cast/\xc3\x89pisode")),
          "P-LC-5: a non-ASCII folder name was not kept");
  require(
      kept.contains("Cast/Empty") && kept.contains("Cast/D2/D3/D4/D5/D6/D7/D8"),
      "P-LC-5: an empty or depth-8 folder was not kept");
  TLevelSet renamed;
  renamed.renameFolder(renamed.getDefaultFolder(), L"Characters");
  const QStringList after =
      savedFolders(renamed, scratch.filePath("default.xml"));
  std::cerr << "automation-cast-test: P-LC-5 renamed default: "
            << after.join(" | ").toStdString() << '\n';
  require(after.contains("default=Characters"),
          "P-LC-5: a renamed default folder did not stay the default");
}

// P-LC-6: boundary tags and collections keep every value through a save and
// a load; the native setter changes nothing the worker admits.
void probeBoundaryValues(Context& context) {
  QTemporaryDir scratch(
      QDir(context.scratchDirectory()).filePath("castXXXXXX"));
  ToonzScene scene;
  QList<TSceneProperties::CastCollection> collections;
  for (int index = 0; index < 128; ++index) {
    TSceneProperties::CastCollection collection;
    collection.id = QString("c%1").arg(index);
    collection.name =
        QString(80 - QString::number(index).size(), QChar(0x65e5)) +
        QString::number(index);
    for (int member = 0; member < 256; ++member)
      collection.members.append(QString("%1-%2").arg(index).arg(member));
    collections.append(collection);
  }
  scene.getProperties()->setCastCollections(collections);
  require(scene.getProperties()->getCastCollections() == collections,
          "P-LC-6: the setter changed 128 admitted collections");
  const QString file = scratch.filePath("properties.xml");
  {
    TOStream out(TFilePath(file.toStdWString()));
    out.openChild("properties");
    scene.getProperties()->saveData(out);
    out.closeChild();
  }
  TSceneProperties loaded;
  TIStream in(TFilePath(file.toStdWString()));
  std::string tag;
  require(in.matchTag(tag) && tag == "properties", "P-LC-6: no properties");
  loaded.loadData(in, false);
  require(loaded.getCastCollections() == collections,
          "P-LC-6: collections changed through a save and a load");
  collections.append(collections.front());
  collections.last().id   = "extra";
  collections.last().name = "Extra";
  scene.getProperties()->setCastCollections(collections);
  require(scene.getProperties()->getCastCollections().size() == 128,
          "P-LC-6: the setter kept a 129th collection");
  std::cerr << "automation-cast-test: P-LC-6 128 collections of 256 members "
               "and 80-character names kept; the 129th dropped silently\n";
}

// ------------------------------------------------------------- the tools --

void foldersAndLevels(Context& context) {
  Dispatcher dispatcher(context);
  Document& document    = createDocument(context, dispatcher, "Cast folders");
  const QString hero    = createLevel(dispatcher, document, "Hero", 2);
  QJsonObject organized = organization(dispatcher, document);
  const QString castId =
      folderNamed(organized, "Cast").value("folder_id").toString();
  const QString audioId =
      folderNamed(organized, "Audio").value("folder_id").toString();
  require(organized.value("complete").toBool() &&
              folderNamed(organized, "Cast").value("kind") == "default" &&
              folderNamed(organized, "Audio").value("kind") == "audio" &&
              levelRow(organized, hero).value("folder_id") == castId &&
              levelRow(organized, hero).value("role") == "drawing",
          "a new cast is not reported as the native default");
  const QString episodes =
      createFolder(dispatcher, document, castId, "Episode 1");
  const auto conflict =
      failure(dispatcher, "cast.folder.create",
              at(document, {{"parent_id", castId}, {"name", "episode 1"}}));
  require(codeOf(conflict) == "name_conflict", "a case variant was admitted");
  require(codeOf(failure(
              dispatcher, "cast.folder.create",
              at(document, {{"parent_id", audioId}, {"name", "Music"}}))) ==
              "unsupported_target",
          "a folder was created under Audio");
  require(codeOf(failure(
              dispatcher, "cast.folder.create",
              at(document, {{"parent_id", castId}, {"name", "Ep.01"}}))) ==
              "invalid_params",
          "a dotted folder name was admitted");
  QString deep = episodes;
  for (int depth = 3; depth <= 8; ++depth)
    deep = createFolder(dispatcher, document, deep, QString("D%1").arg(depth));
  const auto tooDeep =
      failure(dispatcher, "cast.folder.create",
              at(document, {{"parent_id", deep}, {"name", "D9"}}));
  require(codeOf(tooDeep) == "resource_limit", "a ninth level was admitted");
  require(codeOf(failure(
              dispatcher, "cast.folder.rename",
              at(document, {{"folder_id", castId}, {"name", "Characters"}}))) ==
              "unsupported_target",
          "the default folder was renamed");
  const QString revision = document.revisionText();
  const auto same =
      result(dispatcher, "cast.folder.rename",
             at(document, {{"folder_id", episodes}, {"name", "Episode 1"}}));
  require(
      !same.value("changed").toBool() && document.revisionText() == revision,
      "an unchanged rename advanced the revision");
  const auto renamed =
      result(dispatcher, "cast.folder.rename",
             at(document, {{"folder_id", episodes}, {"name", "Season 1"}}));
  require(renamed.value("previous").toObject().value("name") == "Episode 1" &&
              renamed.value("folder").toObject().value("native_path") ==
                  "Cast/Season 1",
          "a rename did not report its previous name");
  organized = organization(dispatcher, document);
  require(folderNamed(organized, "D8").value("native_path") ==
                  "Cast/Season 1/D3/D4/D5/D6/D7/D8" &&
              folderNamed(organized, "D8").value("folder_id") == deep,
          "a sub-folder handle did not follow its parent's rename");
  const auto moved = result(
      dispatcher, "cast.levels.update",
      at(document, {{"level_ids", QJsonArray{hero}},
                    {"folder_id", episodes},
                    {"tags", QJsonArray{"Main", QString(80, 'x')}},
                    {"cover", QJsonObject{{"number", 2}, {"suffix", ""}}}}));
  const auto previous = moved.value("previous").toArray()[0].toObject();
  require(moved.value("changed").toBool() &&
              previous.value("folder_id") == castId &&
              previous.value("tags").toArray().isEmpty() &&
              previous.value("cover").isNull(),
          "levels.update did not report the previous state");
  TXshLevel* native = document.level(hero);
  require(native->getCastTags() == QStringList({"Main", QString(80, 'x')}) &&
              native->hasCastCover() && native->getCastCover().getNumber() == 2,
          "levels.update did not store the tags and cover");
  require(codeOf(failure(
              dispatcher, "cast.levels.update",
              at(document,
                 {{"level_ids", QJsonArray{hero}},
                  {"cover", QJsonObject{{"number", 9}, {"suffix", ""}}}}))) ==
              "missing_drawing",
          "a missing cover drawing was admitted");
  for (const QJsonArray& tags :
       {QJsonArray{"a", "A"}, QJsonArray{" padded"}, QJsonArray{"x,y"}})
    require(codeOf(failure(dispatcher, "cast.levels.update",
                           at(document, {{"level_ids", QJsonArray{hero}},
                                         {"tags", tags}}))) == "invalid_params",
            "an invalid tag list was admitted");
  require(reasonOf(failure(dispatcher, "cast.levels.update",
                           at(document, {{"level_ids", QJsonArray{hero}}}))) ==
              "no_change",
          "an update without a change was admitted");
  require(codeOf(failure(dispatcher, "cast.levels.update",
                         at(document, {{"level_ids", QJsonArray{hero}},
                                       {"folder_id", audioId}}))) ==
              "unsupported_target",
          "a drawing level entered the Audio folder");
  const auto refused = failure(
      dispatcher, "cast.folder.remove",
      at(document, {{"folder_id", episodes}, {"levels", "refuse_if_any"}}));
  require(codeOf(refused) == "in_use", "a folder with levels was removed");
  const auto removed = result(
      dispatcher, "cast.folder.remove",
      at(document, {{"folder_id", episodes}, {"levels", "move_to_default"}}));
  require(removed.value("removed_folders").toInt() == 7 &&
              removed.value("moved_level_ids").toArray() == QJsonArray{hero} &&
              removed.value("previous")
                      .toObject()
                      .value("levels")
                      .toArray()[0]
                      .toObject()
                      .value("folder_id") == episodes,
          "folder.remove did not report its subtree");
  require(
      codeOf(failure(dispatcher, "cast.folder.rename",
                     at(document, {{"folder_id", deep}, {"name", "Gone"}}))) ==
          "invalid_handle",
      "a removed folder's handle still answers");
  organized = organization(dispatcher, document);
  require(levelRow(organized, hero).value("folder_id") == castId,
          "a level of a removed folder is not in the default folder");
  std::cout << "automation-cast-test: folders, levels and handles PASS\n";
}

void collections(Context& context) {
  Dispatcher dispatcher(context);
  Document& document = createDocument(context, dispatcher, "Cast collections");
  const QString hero = createLevel(dispatcher, document, "Hero", 1);
  const QString prop = createLevel(dispatcher, document, "Prop", 1);
  const auto created = result(
      dispatcher, "cast.collection.create",
      at(document, {{"name", "Characters"}, {"level_ids", QJsonArray{hero}}}));
  const QString id =
      created.value("collection").toObject().value("collection_id").toString();
  require(created.value("collection").toObject().value("level_ids") ==
              QJsonArray{hero},
          "collection.create did not report its members");
  require(codeOf(failure(dispatcher, "cast.collection.create",
                         at(document, {{"name", "characters"},
                                       {"level_ids", QJsonArray{}}}))) ==
              "name_conflict",
          "a collection name case variant was admitted");
  require(codeOf(failure(dispatcher, "cast.collection.create",
                         at(document, {{"name", " Padded"},
                                       {"level_ids", QJsonArray{}}}))) ==
              "invalid_params",
          "an untrimmed collection name was admitted");
  const auto added = result(
      dispatcher, "cast.collection.update",
      at(document,
         {{"collection_id", id},
          {"members",
           QJsonObject{{"mode", "add"}, {"level_ids", QJsonArray{prop}}}}}));
  require(added.value("collection").toObject().value("level_ids") ==
                  QJsonArray({hero, prop}) &&
              added.value("previous").toObject().value("level_ids") ==
                  QJsonArray{hero},
          "an add did not keep the order or report the previous members");
  const auto listed = result(dispatcher, "cast.list", at(document));
  bool reported     = false;
  for (const QJsonValue& row : listed.value("items").toArray())
    if (row.toObject().value("level_id") == prop)
      reported = row.toObject().value("collection_ids") == QJsonArray{id} &&
                 row.toObject().value("folder_id").isString() &&
                 row.toObject().value("role") == "drawing";
  require(reported, "cast.list does not report folder, collections and role");
  // P-LC-7: a removed level's handle stays invalid, even when a new level
  // takes its address.
  result(dispatcher, "level.remove",
         at(document, {{"level_id", prop},
                       {"exposure_policy", "refuse"},
                       {"collection_policy", "keep_dormant"}}));
  for (int index = 0; index < 8; ++index)
    createLevel(dispatcher, document, QString("Reuse %1").arg(index), 0);
  require(codeOf(failure(dispatcher, "cast.levels.update",
                         at(document, {{"level_ids", QJsonArray{prop}},
                                       {"tags", QJsonArray{"Old"}}}))) ==
              "invalid_handle",
          "P-LC-7: a removed level's handle answered");
  auto organized = organization(dispatcher, document);
  for (const QJsonValue& collection : organized.value("collections").toArray())
    require(collection.toObject().value("dormant_members").toInt() == 1,
            "a removed member is not dormant");
  const auto replaced =
      result(dispatcher, "cast.collection.update",
             at(document,
                {{"collection_id", id},
                 {"name", "Heroes"},
                 {"members", QJsonObject{{"mode", "replace"},
                                         {"level_ids", QJsonArray{hero}}}}}));
  require(
      replaced.value("collection").toObject().value("dormant_members") == 0 &&
          replaced.value("previous").toObject().value("dormant_members") == 1,
      "a replace kept dormant members");
  const auto deleted = result(dispatcher, "cast.collection.delete",
                              at(document, {{"collection_id", id}}));
  require(deleted.value("previous").toObject().value("name") == "Heroes",
          "collection.delete did not report the collection");
  require(codeOf(failure(dispatcher, "cast.collection.delete",
                         at(document, {{"collection_id", id}}))) == "not_found",
          "a deleted collection was deleted again");
  std::cout << "automation-cast-test: collections and P-LC-7 handles PASS\n";
}

// Folders, tags, covers and collections through a package save and reopen.
void organizationRoundTrip(Context& context) {
  Dispatcher dispatcher(context);
  Document& document   = createDocument(context, dispatcher, "Cast package");
  const QString hero   = createLevel(dispatcher, document, "Hero", 2);
  const QString castId = folderNamed(organization(dispatcher, document), "Cast")
                             .value("folder_id")
                             .toString();
  const QString folder =
      createFolder(dispatcher, document, castId, "Characters");
  createFolder(dispatcher, document, folder, "Empty");
  result(dispatcher, "cast.levels.update",
         at(document,
            {{"level_ids", QJsonArray{hero}},
             {"folder_id", folder},
             {"tags", QJsonArray{"Lead", QString::fromUtf8("\xe4\xb8\xbb")}},
             {"cover", QJsonObject{{"number", 2}, {"suffix", ""}}}}));
  result(dispatcher, "cast.collection.create",
         at(document, {{"name", "Act 1"}, {"level_ids", QJsonArray{hero}}}));
  const QJsonObject record = automationCastOrganizationRecord(*document.scene);
  require(!record.isEmpty(), "a changed organization has an empty record");
  const QString package =
      result(dispatcher, "scene.save_copy",
             at(document,
                {{"directory",
                  QDir(context.workspace()).filePath("w7-cast-package")}}))
          .value("package_directory")
          .toString();
  QFile manifest(QDir(package).filePath("manifest.json"));
  require(manifest.open(QIODevice::ReadOnly), "no manifest");
  const QJsonObject written =
      QJsonDocument::fromJson(manifest.readAll()).object();
  require(written.value("cast_organization").toObject() == record,
          "the manifest does not carry cast_organization");
  for (const QJsonValue& entry : written.value("not_contained").toArray())
    require(entry.toObject().value("class") != "cast_collections",
            "the package still lists cast collections as not contained");
  Document& reopened =
      context.document(result(dispatcher, "scene.open", {{"path", package}})
                           .value("document_id")
                           .toString());
  require(automationCastOrganizationRecord(*reopened.scene) == record,
          "the reopened organization differs");
  const QJsonObject again = organization(dispatcher, reopened);
  require(folderNamed(again, "Empty").value("level_ids").toArray().isEmpty() &&
              again.value("collections").toArray().size() == 1,
          "the reopened document lost a folder or collection");
  bool hasTag = false;
  for (const QJsonValue& level : again.value("levels").toArray())
    hasTag = hasTag || level.toObject().value("tags").toArray().contains(
                           QString::fromUtf8("\xe4\xb8\xbb"));
  require(hasTag, "a non-ASCII tag did not survive the package");
  // A changed reopened scene is refused against the record.
  reopened.scene->getLevelSet()->createFolder(
      reopened.scene->getLevelSet()->getDefaultFolder(), L"Extra");
  bool refused = false;
  try {
    requireAutomationCastOrganization(written, *reopened.scene);
  } catch (const Error& error) {
    refused = error.code == "invalid_package";
  }
  require(refused, "a differing organization was admitted");
  std::cout << "automation-cast-test: package round trip PASS\n";
}

QJsonObject planRow(const QJsonObject& plan, const QString& level) {
  for (const QJsonValue& row : plan.value("levels").toArray())
    if (row.toObject().value("level_id") == level) return row.toObject();
  throw std::runtime_error(("no plan row " + level).toStdString());
}

QJsonArray blockersOf(const QJsonObject& plan, const QString& level) {
  return planRow(plan, level).value("blockers").toArray();
}

// cast.removal.plan walks exposed sub-xsheet instances and unexposed
// definitions (correction 6: D-LC7-16 has expired).
void removalPlan(Context& context) {
  Dispatcher dispatcher(context);
  Document& document   = createDocument(context, dispatcher, "Cast removal");
  const QString inner  = createLevel(dispatcher, document, "Inner", 1);
  const QString kept   = createLevel(dispatcher, document, "Kept", 1);
  const QString unused = createLevel(dispatcher, document, "Unused", 1);
  result(dispatcher, "cast.levels.update",
         at(document,
            {{"level_ids", QJsonArray{kept}}, {"tags", QJsonArray{"Keep"}}}));
  const auto nest = result(
      dispatcher, "subxsheet.create",
      at(document, {{"name", "Nest"},
                    {"column_position", 0},
                    {"start_row", 0},
                    {"source", QJsonObject{{"kind", "empty"},
                                           {"camera", "match_parent"}}}}));
  const QString definition =
      nest.value("definition").toObject().value("level_id").toString();
  const QString instance = nest.value("instance_column_id").toString();
  const QJsonArray path{
      QJsonObject{{"column_id", instance}, {"level_id", definition}}};
  const QString column =
      result(dispatcher, "column.create",
             at(document, {{"name", "Inner"}, {"sheet_path", path}}))
          .value("column_id")
          .toString();
  result(
      dispatcher, "column.expose",
      at(document, {{"column_id", column},
                    {"level_id", inner},
                    {"drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}}},
                    {"start_frame", 0},
                    {"length", 2},
                    {"sheet_path", path}}));
  auto plan = result(dispatcher, "cast.removal.plan", at(document));
  require(plan.value("inventory").toObject().value("complete").toBool() &&
              plan.value("plan_digest").isString(),
          "the inventory of a nested scene is not complete");
  require(blockersOf(plan, inner) == QJsonArray{"exposed"} &&
              blockersOf(plan, kept) == QJsonArray{"keep_tag"} &&
              blockersOf(plan, unused).isEmpty() &&
              blockersOf(plan, definition).contains("unsupported_level"),
          "the plan's blockers are wrong");
  require(plan.value("removable_level_ids").toArray() == QJsonArray{unused},
          "the removable set is wrong");
  const QString before =
      planRow(plan, unused).value("removal_digest").toString();
  require(
      before.size() == 64 &&
          before == automationRemovalDigest(document, document.level(unused)),
      "the per-level digest is not the one level.remove recomputes");
  const auto keep = result(dispatcher, "cast.removal.plan",
                           at(document, {{"level_ids", QJsonArray{kept}},
                                         {"include_keep_tagged", true}}));
  require(keep.value("removable_level_ids").toArray() == QJsonArray{kept},
          "include_keep_tagged did not admit the keep-tagged level");
  // The definition stays in the cast when its only instance column goes:
  // its cells still expose the inner level.
  result(dispatcher, "column.delete", at(document, {{"column_id", instance}}));
  plan = result(dispatcher, "cast.removal.plan", at(document));
  require(blockersOf(plan, inner) == QJsonArray{"exposed"},
          "a level shown only in an unexposed definition was removable");
  result(dispatcher, "cast.collection.create",
         at(document, {{"name", "Set"}, {"level_ids", QJsonArray{unused}}}));
  require(automationRemovalDigest(document, document.level(unused)) != before,
          "a new collection membership did not change the digest");
  std::cout << "automation-cast-test: removal plan over nested sheets PASS\n";
}

void stroke(Dispatcher& dispatcher, Document& document, const QString& level,
            int number, double x) {
  const QJsonArray points{
      QJsonObject{{"x", x}, {"y", 0}, {"thickness", 1}},
      QJsonObject{{"x", x + 1}, {"y", 1}, {"thickness", 1}},
      QJsonObject{{"x", x + 2}, {"y", 0}, {"thickness", 1}}};
  result(dispatcher, "vector.edit",
         at(document,
            {{"level_id", level},
             {"drawing_id", QJsonObject{{"number", number}, {"suffix", ""}}},
             {"coordinate_space", "drawing_native"},
             {"sharing", "all_exposures"},
             {"edits", QJsonArray{QJsonObject{{"action", "add"},
                                              {"style_id", 1},
                                              {"closed", false},
                                              {"points", points}}}}}));
}

QJsonObject duplicateRow(const QJsonArray& rows, const QString& level) {
  for (const QJsonValue& row : rows)
    if (row.toObject().value("level_id") == level) return row.toObject();
  throw std::runtime_error(("no duplicate row " + level).toStdString());
}

// cast.duplicates.submit, cast.consolidation.plan and cast.consolidate (C3).
void consolidation(Context& context) {
  Dispatcher dispatcher(context);
  Document& document = createDocument(context, dispatcher, "Cast twins");
  const QString hero = createLevel(dispatcher, document, "Hero", 2);
  stroke(dispatcher, document, hero, 1, 0);
  stroke(dispatcher, document, hero, 2, 3);
  const QString twin =
      result(dispatcher, "level.duplicate",
             at(document, {{"level_id", hero}, {"name", "Twin"}}))
          .value("level")
          .toObject()
          .value("level_id")
          .toString();
  const QString other = createLevel(dispatcher, document, "Other", 2);
  stroke(dispatcher, document, other, 1, 5);
  const QString column =
      result(dispatcher, "column.create", at(document, {{"name", "Show"}}))
          .value("column_id")
          .toString();
  result(
      dispatcher, "column.expose",
      at(document, {{"column_id", column},
                    {"level_id", twin},
                    {"drawing_id", QJsonObject{{"number", 2}, {"suffix", ""}}},
                    {"start_frame", 0},
                    {"length", 3}}));
  result(dispatcher, "cast.levels.update",
         at(document,
            {{"level_ids", QJsonArray{twin}}, {"tags", QJsonArray{"Side"}}}));
  result(dispatcher, "cast.collection.create",
         at(document, {{"name", "Set"}, {"level_ids", QJsonArray{twin}}}));
  const QString revision = document.revisionText();
  const QString job = result(dispatcher, "cast.duplicates.submit", at(document))
                          .value("job_id")
                          .toString();
  require(document.revisionText() == revision,
          "a duplicate search advanced the revision");
  while (stepCastDuplicates(context, job)) {
  }
  const auto found      = result(dispatcher, "job.result", {{"job_id", job}});
  const QJsonArray rows = found.value("rows").toArray();
  const auto first      = duplicateRow(rows, hero),
             second     = duplicateRow(rows, twin);
  require(first.value("digest_stable").toBool() && first.value("group") == 0 &&
              second.value("group") == 0 &&
              second.value("compatible_with_group_first") == true &&
              duplicateRow(rows, other).value("group").isNull(),
          "the duplicate search did not group the twins only");
  const QJsonObject planned{{"job_id", job},
                            {"survivor_level_id", hero},
                            {"duplicate_level_ids", QJsonArray{twin}}};
  const auto plan =
      result(dispatcher, "cast.consolidation.plan", at(document, planned));
  require(plan.value("admissible").toBool() &&
              plan.value("effects").toObject().value("cells_rewritten") == 3,
          "the twins' plan is not admissible");
  QJsonObject blocked = planned;
  blocked.insert("duplicate_level_ids", QJsonArray{other});
  const auto refused =
      result(dispatcher, "cast.consolidation.plan", at(document, blocked));
  require(
      !refused.value("admissible").toBool() &&
          refused.value("blockers").toArray()[0].toObject().value("reason") ==
              "not_identical" &&
          refused.value("plan_digest").isNull(),
      "a different level was admissible");
  QJsonObject stale = planned;
  stale.insert("plan_digest", QString(64, '0'));
  require(codeOf(failure(dispatcher, "cast.consolidate",
                         at(document, stale))) == "revision_conflict",
          "a stale plan digest was admitted");
  QJsonObject apply = planned;
  apply.insert("plan_digest", plan.value("plan_digest"));
  const auto merged =
      result(dispatcher, "cast.consolidate", at(document, apply));
  require(merged.value("removed_level_ids").toArray() == QJsonArray{twin} &&
              merged.value("previous")
                      .toObject()
                      .value("duplicates")
                      .toArray()
                      .size() == 1,
          "cast.consolidate did not report the duplicate");
  const auto cells = result(dispatcher, "column.cells",
                            QJsonObject{{"document_id", document.id},
                                        {"column_id", column},
                                        {"start_frame", 0},
                                        {"length", 3}});
  for (const QJsonValue& cell : cells.value("cells").toArray())
    require(
        cell.toObject().value("level_id") == hero &&
            cell.toObject().value("drawing_id").toObject().value("number") == 2,
        "an exposure did not move to the survivor with its drawing id");
  require(document.level(hero)->getCastTags() == QStringList{"Side"},
          "the tags were not merged");
  const auto organized = organization(dispatcher, document);
  require(organized.value("collections")
                  .toArray()[0]
                  .toObject()
                  .value("level_ids") == QJsonArray{hero},
          "the collection was not remapped to the survivor");
  require(codeOf(failure(dispatcher, "cast.consolidation.plan",
                         at(document, planned))) == "revision_conflict",
          "a plan read a search of an older revision");
  std::cout << "automation-cast-test: duplicates and consolidation PASS\n";
}

// level.remove with removal_digest and collection_policy (LC-3).
void removalDigestAndPolicy(Context& context) {
  Dispatcher dispatcher(context);
  Document& document =
      createDocument(context, dispatcher, "Cast removal digest");
  const QString member = createLevel(dispatcher, document, "Member", 1);
  const QString loose  = createLevel(dispatcher, document, "Loose", 1);
  const QString set =
      result(dispatcher, "cast.collection.create",
             at(document, {{"name", "Set"}, {"level_ids", QJsonArray{member}}}))
          .value("collection")
          .toObject()
          .value("collection_id")
          .toString();
  auto plan = result(dispatcher, "cast.removal.plan", at(document));
  const QString looseDigest =
      planRow(plan, loose).value("removal_digest").toString();
  const QString memberDigest =
      planRow(plan, member).value("removal_digest").toString();
  const auto unset = failure(
      dispatcher, "level.remove",
      at(document, {{"level_id", member}, {"exposure_policy", "refuse"}}));
  require(reasonOf(unset) == "collection_policy_required",
          "a collection member was removed without a policy");
  result(dispatcher, "cast.levels.update",
         at(document, {{"level_ids", QJsonArray{loose}},
                       {"tags", QJsonArray{"Keep"}}}));
  const auto stale = failure(dispatcher, "level.remove",
                             at(document, {{"level_id", loose},
                                           {"exposure_policy", "refuse"},
                                           {"removal_digest", looseDigest}}));
  require(codeOf(stale) == "revision_conflict" &&
              stale.value("details").toObject().value("scope") == "plan",
          "a stale removal digest was admitted");
  plan = result(dispatcher, "cast.removal.plan", at(document));
  result(dispatcher, "level.remove",
         at(document, {{"level_id", loose},
                       {"exposure_policy", "refuse"},
                       {"removal_digest",
                        planRow(plan, loose).value("removal_digest")}}));
  const auto removed = result(dispatcher, "level.remove",
                              at(document, {{"level_id", member},
                                            {"exposure_policy", "refuse"},
                                            {"removal_digest", memberDigest},
                                            {"collection_policy", "drop"}}));
  require(removed.value("collection_memberships_dropped") == 1 &&
              removed.value("collection_memberships_dormant") == 0,
          "drop did not remove the membership");
  for (const auto& collection :
       document.scene->getProperties()->getCastCollections())
    require(collection.id != set || collection.members.isEmpty(),
            "the dropped member is still in its collection");
  std::cout << "automation-cast-test: level.remove digest and policy PASS\n";
}

void releaseDocuments(Context& context, const QSet<QString>& kept) {
  for (const QJsonValue& row : context.documents()) {
    const QString id = row.toObject().value("document_id").toString();
    if (!kept.contains(id)) context.removeDocument(id);
  }
}

}  // namespace

void runAutomationCastTests(Context& context) {
  probeFolderNames(context);
  probeBoundaryValues(context);
  // Each test's documents are released, whatever it did: the worker holds at
  // most 32 and later domain tests create their own.
  for (void (*test)(Context&) :
       {foldersAndLevels, collections, organizationRoundTrip, removalPlan,
        removalDigestAndPolicy, consolidation}) {
    QSet<QString> before;
    for (const QJsonValue& row : context.documents())
      before.insert(row.toObject().value("document_id").toString());
    try {
      test(context);
    } catch (...) {
      releaseDocuments(context, before);
      throw;
    }
    releaseDocuments(context, before);
  }
  std::cout << "automation-cast-test: probes P-LC-5 to P-LC-7, folders, "
               "levels, collections and packages PASS\n";
}

}  // namespace GroundzeroAutomation
