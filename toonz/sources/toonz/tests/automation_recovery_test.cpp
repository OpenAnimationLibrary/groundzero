#include "automation_recovery.h"

#include "automation.h"
#include "automation_dispatch.h"
#include "autosaverecovery.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <iostream>
#include <stdexcept>

namespace GroundzeroAutomation {
namespace {

const char* const Complete = "20260101_101500_Shot";
const char* const Partial  = "20260101_101000_Shot";
const char* const Garbage  = "20260101_100500_Cut";
const char* const Foreign  = "20260101_100400_Sections";
const char* const NoScene  = "20260101_100300_Gone";
const char* const Huge     = "20260101_100200_Huge";
const char* const Tricky   = "Shot, \"two\" \\ \xc3\xa9";

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

QJsonObject request(Dispatcher& dispatcher, const QJsonObject& params) {
  return dispatcher.dispatch(
      {{"id", "recovery"}, {"method", "recovery.list"}, {"params", params}});
}

QJsonObject result(Dispatcher& dispatcher, const QJsonObject& params) {
  const QJsonObject response = request(dispatcher, params);
  if (!response.contains("result"))
    throw std::runtime_error(
        QJsonDocument(response).toJson(QJsonDocument::Compact).toStdString());
  return response.value("result").toObject();
}

QString code(const QJsonObject& response) {
  return response.value("error").toObject().value("code").toString();
}

void writeFile(const QString& path, const QByteArray& bytes) {
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "Cannot write a recovery fixture file");
}

QDateTime savedAt() {
  return QDateTime::fromString("2026-01-01T10:15:00.000Z", Qt::ISODateWithMs);
}

// A recovery folder as the editor makes one: the scene, scenes.xml and the
// manifest written by the editor's own writer.
QString makeCopy(const QString& root, const char* name, const QString& sceneName,
                 const QString& original,
                 const QList<QPair<QString, QString>>& copied,
                 const QStringList& uncopied) {
  const QString folder = QDir(root).filePath(name);
  require(QDir().mkpath(folder), "Cannot make a recovery fixture folder");
  writeFile(folder + "/Shot.tnz", "<tnz/>");
  writeFile(folder + "/scenes.xml", "<parentProject/>");
  require(AutosaveRecovery::writeRecoveryManifest(
              folder, "Shot.tnz", sceneName, original,
              "/outside/project/project.xml", savedAt(), copied, uncopied),
          "The native manifest writer failed");
  return folder;
}

QByteArray treeDigest(const QString& root) {
  QStringList names;
  QDirIterator walk(root, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
  while (walk.hasNext()) names.append(walk.next());
  names.sort();
  QCryptographicHash hash(QCryptographicHash::Sha256);
  for (const QString& name : names) {
    hash.addData(name.toUtf8());
    QFile file(name);
    if (QFileInfo(name).isFile() && file.open(QIODevice::ReadOnly))
      hash.addData(file.readAll());
  }
  return hash.result();
}

QString fixtureRoot(Context& context) {
  const QString root = QDir(context.workspace()).filePath("recovery-fixture");
  QDir(root).removeRecursively();
  require(QDir().mkpath(root), "Cannot make the recovery fixture root");
  return root;
}

// The six folders: two the editor wrote and four that cannot be read.
void writeFixtures(Context& context, const QString& root) {
  const QString inside = QDir(context.workspace()).filePath("scenes/Shot.tnz");
  makeCopy(root, Complete, QString::fromUtf8(Tricky), "/outside/scenes/Shot.tnz",
           {qMakePair(QString("/outside/a.pli"), QString("levels/a.pli"))}, {});
  makeCopy(root, Partial, "Shot", inside, {},
           {"/outside/b.pli", "Level (no source path)"});
  QDir().mkpath(QDir(root).filePath(Garbage));
  writeFile(QDir(root).filePath(QString(Garbage) + "/recovery.ini"),
            "this is not an ini file\n");
  QDir().mkpath(QDir(root).filePath(Foreign));
  writeFile(QDir(root).filePath(QString(Foreign) + "/recovery.ini"),
            "[Other]\nversion=1\n");
  const QString gone = makeCopy(root, NoScene, "Shot", "", {}, {});
  require(QFile::remove(gone + "/Shot.tnz"), "Cannot remove a fixture scene");
  QDir().mkpath(QDir(root).filePath(Huge));
  writeFile(QDir(root).filePath(QString(Huge) + "/recovery.ini"),
            QByteArray(70 * 1024, 'x'));
  QDir().mkpath(QDir(root).filePath("notes"));
  writeFile(QDir(root).filePath("notes/recovery.ini"), "ignored");
}

QJsonObject copyNamed(const QJsonObject& listing, const QString& name) {
  for (const QJsonValue& value : listing.value("copies").toArray())
    if (value.toObject().value("folder").toString() == name)
      return value.toObject();
  throw std::runtime_error(("No copy listed: " + name).toStdString());
}

void requireReason(const QJsonObject& copy, const QString& reason,
                   const char* message) {
  require(copy.value("state") == "unreadable" &&
              copy.value("details").toObject().value("reason") == reason,
          message);
}

void states(Context& context) {
  Dispatcher dispatcher(context);
  const QString root = fixtureRoot(context);
  writeFixtures(context, root);
  const QByteArray before = treeDigest(root);
  const QJsonObject listing =
      result(dispatcher, {{"recovery_directory", root}, {"limit", 64}});
  require(listing.value("total").toInt() == 6 &&
              listing.value("copies").toArray().size() == 6 &&
              listing.value("complete").toBool(),
          "The listing did not hold the six recovery folders");
  require(listing.value("copies").toArray().first().toObject().value("folder") ==
              Complete,
          "The newest copy was not listed first");
  const QJsonObject complete = copyNamed(listing, Complete);
  require(complete.value("state") == "complete" &&
              complete.value("scene_name").toString() == QString::fromUtf8(Tricky),
          "Commas, quotes, a backslash and non-ASCII text did not round trip");
  require(complete.value("saved_at") == "2026-01-01T10:15:00.000Z" &&
              complete.value("expires_at") == "2026-01-15T10:15:00.000Z",
          "The save time or the expiry was wrong");
  require(complete.value("rollback_point").isBool() &&
              !complete.value("rollback_point").toBool() &&
              complete.value("project_link") == "present" &&
              complete.value("copied_count").toInt() == 1 &&
              complete.value("scene_file").toString() ==
                  root + '/' + Complete + "/Shot.tnz",
          "A complete copy was described wrongly");
  const QJsonObject outside = complete.value("original_scene").toObject();
  require(outside.value("name") == "Shot.tnz" && outside.value("root").isNull() &&
              outside.value("exists").isNull(),
          "An original scene outside the roots was probed or placed");
  const QJsonObject partial = copyNamed(listing, Partial);
  const QJsonArray uncopied = partial.value("uncopied").toArray();
  require(partial.value("state") == "partial" &&
              partial.value("uncopied_count").toInt() == 2 &&
              uncopied.at(0).toObject().value("name") == "b.pli" &&
              uncopied.at(1).toObject().value("note") == "no source path",
          "A partial copy did not name its uncopied levels");
  const QJsonObject moved = partial.value("original_scene").toObject();
  require(moved.value("root").toString() == context.workspace() &&
              moved.value("path") == "scenes/Shot.tnz" &&
              moved.value("exists").isBool() && !moved.value("exists").toBool(),
          "A moved original scene was not reported as missing");
  require(copyNamed(listing, Garbage).value("state") == "unreadable",
          "A manifest that is not an INI file was listed");
  requireReason(copyNamed(listing, Foreign), "manifest_section",
                "A manifest with a foreign section was listed");
  requireReason(copyNamed(listing, NoScene), "scene_file_missing",
                "A copy without its scene file was listed as usable");
  requireReason(copyNamed(listing, Huge), "manifest_too_large",
                "A manifest over 64 KiB was read");
  require(treeDigest(root) == before, "Listing changed a recovery folder");
}

void paging(Context& context) {
  Dispatcher dispatcher(context);
  const QString root = fixtureRoot(context);
  writeFixtures(context, root);
  const QJsonObject first =
      result(dispatcher, {{"recovery_directory", root}, {"limit", 4}});
  require(first.value("copies").toArray().size() == 4 &&
              first.value("next_offset").toInt() == 4,
          "The first page was not four copies with a next offset");
  const QJsonObject last = result(
      dispatcher, {{"recovery_directory", root}, {"limit", 4}, {"offset", 4}});
  require(last.value("copies").toArray().size() == 2 &&
              last.value("next_offset").isNull(),
          "The last page was not the two remaining copies");
  const QJsonObject levels = result(dispatcher, {{"recovery_directory", root},
                                                 {"copy", Partial},
                                                 {"level_limit", 1}})
                                 .value("levels")
                                 .toObject();
  require(levels.value("total").toInt() == 2 &&
              levels.value("rows").toArray().size() == 1 &&
              levels.value("next_offset").toInt() == 1,
          "The levels of one copy were not paged");
  require(code(request(dispatcher, {{"recovery_directory", root},
                                    {"copy", "20250101_000000_Absent"}})) ==
              "not_found",
          "An absent copy was listed");
  require(code(request(dispatcher, {{"recovery_directory", root},
                                    {"copy", "notes"}})) == "invalid_params",
          "A name that is no recovery folder was accepted");
  require(code(request(dispatcher, {{"recovery_directory", "/etc"}})) ==
              "path_denied",
          "A folder outside the granted roots was listed");
}

}  // namespace

void runAutomationRecoveryTests(Context& context) {
  states(context);
  paging(context);
  std::cout << "automation-recovery-test: states and paging PASS\n";
}

}  // namespace GroundzeroAutomation
