#include "automation_cast.h"
#include "automation.h"

#include "tfilepath.h"
#include "toonz/levelset.h"
#include "toonz/sceneproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshlevel.h"
#include "toonz/txshsimplelevel.h"

#include <QDir>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUuid>
#include <QSet>

#include <algorithm>
#include <deque>
#include <map>
#include <set>
#include <vector>

namespace GroundzeroAutomation {
namespace {

constexpr int MaxFolders     = 256;
constexpr int MaxDepth       = 8;
constexpr int MaxTags        = 32;
constexpr int MaxTagLength   = 80;
constexpr int MaxSheets      = 128;
constexpr qint64 MaxCells    = 1000000;
constexpr qint64 MaxResponse = 1048576;
const QString AudioFolder    = "Audio";
// Any characters but controls, dots and path separators, without white space
// at either end: the native save keeps only the text before a dot and a slash
// splits the folder path; other text is saved and read back as UTF-8 (P-LC-5).
const QString FolderNameRule =
    "^[^\\x00-\\x1f\\x7f-\\x9f./\\\\\\s]"
    "([^\\x00-\\x1f\\x7f-\\x9f./\\\\]*"
    "[^\\x00-\\x1f\\x7f-\\x9f./\\\\\\s])?$";
const QString HandlePattern   = "^[A-Za-z0-9_-]+$";
const QString RevisionPattern = "^(0|[1-9][0-9]*)$";

[[noreturn]] void invalid(const QString& message, const QString& reason,
                          QJsonObject details = {}) {
  details.insert("reason", reason);
  throw Error("invalid_params", message, details);
}

// ------------------------------------------------------------ roles walk --

class RoleScan final {
public:
  explicit RoleScan(ToonzScene& scene) : m_scene(scene) {}

  CastRoles run() {
    enqueue(m_scene.getXsheet());
    for (TXshLevel* level : CastShared::castLevels(m_scene))
      if (TXshChildLevel* child = level->getChildLevel())
        enqueue(child->getXsheet());
    while (!m_queue.empty() && m_result.complete) {
      TXsheet* sheet = m_queue.front();
      m_queue.pop_front();
      for (int index = 0; index < sheet->getColumnCount() && m_result.complete;
           ++index)
        scanColumn(sheet->getColumn(index));
    }
    for (TXshLevel* level : CastShared::castLevels(m_scene))
      m_result.roles.insert(level, roleOf(level));
    return m_result;
  }

private:
  enum Exposure { Ordinary = 1, Reference = 2 };

  void enqueue(TXsheet* sheet) {
    if (!sheet || m_visited.count(sheet)) return;
    if (int(m_visited.size()) == MaxSheets) return incomplete("sheet_limit");
    m_visited.insert(sheet);
    m_queue.push_back(sheet);
  }

  void incomplete(const QString& reason) {
    m_result.complete = false;
    if (m_result.reason.isEmpty()) m_result.reason = reason;
  }

  void scanColumn(TXshColumn* entry) {
    // Sound clips expose no drawings, and their getCell() allocates per call.
    if (!entry || entry->getSoundColumn()) return;
    TXshCellColumn* column = entry->getCellColumn();
    int first = 0, last = -1;
    if (!column || !column->getRange(first, last)) return;
    m_scanned += qint64(last) - first + 1;
    if (m_scanned > MaxCells) return incomplete("cell_limit");
    const int kind = !entry->isPreviewVisible() && entry->isCamstandVisible()
                         ? Reference
                         : Ordinary;
    for (int row = first; row <= last; ++row) {
      const TXshCell& cell = column->getCell(row);
      if (cell.isEmpty()) continue;
      m_exposure[cell.m_level.getPointer()] |= kind;
      if (TXshChildLevel* child = cell.getChildLevel())
        enqueue(child->getXsheet());
    }
  }

  QString roleOf(TXshLevel* level) const {
    if (level->getSoundLevel()) return "sound";
    if (!level->getSimpleLevel()) return "other";
    return m_exposure.value(level) == Reference ? "reference" : "drawing";
  }

  ToonzScene& m_scene;
  CastRoles m_result;
  QHash<TXshLevel*, int> m_exposure;
  std::deque<TXsheet*> m_queue;
  std::set<TXsheet*> m_visited;
  qint64 m_scanned = 0;
};

// ------------------------------------------------------------- folders --

TLevelSet& castOf(Document& document) { return *document.scene->getLevelSet(); }

// Cast folders are named with forward slashes on every platform; TFilePath
// spells them with backslashes on Windows.
QString folderText(const TFilePath& folder) {
  return QDir::fromNativeSeparators(folder.getQString());
}

TFilePath folderPath(const QString& text) {
  return TFilePath(text.toStdWString());
}

// Every folder in pre-order: each root, then its sub-folders.
void appendFolders(const TLevelSet& set, const TFilePath& parent,
                   std::vector<TFilePath>& folders, int depth) {
  std::vector<TFilePath> children;
  set.listFolders(children, parent);
  for (const TFilePath& child : children) {
    folders.push_back(child);
    if (depth < 64) appendFolders(set, child, folders, depth + 1);
  }
}

std::vector<TFilePath> allFolders(const TLevelSet& set) {
  std::vector<TFilePath> folders;
  appendFolders(set, TFilePath(), folders, 0);
  return folders;
}

int folderDepth(TFilePath folder) {
  int depth = 0;
  while (!folder.isEmpty() && depth < 1024) {
    ++depth;
    folder = folder.getParentDir();
  }
  return depth;
}

bool within(const TFilePath& folder, const TFilePath& ancestor) {
  return folder == ancestor || ancestor.isAncestorOf(folder);
}

QString folderKind(const TLevelSet& set, const TFilePath& folder) {
  if (folder == set.getDefaultFolder()) return "default";
  if (folderText(folder) == AudioFolder) return "audio";
  return "user";
}

QString folderName(const TFilePath& folder) {
  return QString::fromStdWString(folder.withoutParentDir().getWideString());
}

bool hasFolder(const TLevelSet& set, const TFilePath& folder) {
  for (const TFilePath& existing : allFolders(set))
    if (existing == folder) return true;
  return false;
}

QString folderHandle(Document& document, const TFilePath& folder) {
  const QString text = folderText(folder);
  for (auto it = document.castFolders.constBegin();
       it != document.castFolders.constEnd(); ++it)
    if (it.value() == text) return it.key();
  const QString id =
      "folder_" + QUuid::createUuid().toString(QUuid::WithoutBraces);
  document.castFolders.insert(id, text);
  return id;
}

TFilePath folderOf(Document& document, const QString& handle) {
  const auto found = document.castFolders.constFind(handle);
  if (found == document.castFolders.constEnd())
    throw Error("invalid_handle", "The folder handle is unknown or expired.",
                {{"folder_id", handle}});
  const TFilePath folder = folderPath(found.value());
  if (!hasFolder(castOf(document), folder))
    throw Error("invalid_handle", "The folder is no longer in this document.",
                {{"folder_id", handle}});
  return folder;
}

QJsonValue parentHandle(Document& document, const TFilePath& folder) {
  const TFilePath parent = folder.getParentDir();
  if (parent.isEmpty()) return QJsonValue();
  return folderHandle(document, parent);
}

QStringList levelIdsIn(Document& document, const TFilePath& folder) {
  std::vector<TXshLevel*> levels;
  castOf(document).listLevels(levels, folder);
  QStringList ids;
  for (TXshLevel* level : CastShared::castLevels(*document.scene))
    if (std::find(levels.begin(), levels.end(), level) != levels.end())
      ids.append(document.idForLevel(level));
  return ids;
}

QJsonObject folderJson(Document& document, const TFilePath& folder) {
  const QStringList ids = levelIdsIn(document, folder);
  return {{"folder_id", folderHandle(document, folder)},
          {"name", folderName(folder)},
          {"kind", folderKind(castOf(document), folder)},
          {"parent_id", parentHandle(document, folder)},
          {"native_path", folderText(folder)},
          {"level_ids", QJsonArray::fromStringList(ids.mid(0, 256))}};
}

int userFolders(const TLevelSet& set) {
  int count = 0;
  for (const TFilePath& folder : allFolders(set))
    if (folderKind(set, folder) == "user") ++count;
  return count;
}

void requireFolderName(const QString& name) {
  static const QRegularExpression rule(FolderNameRule);
  if (name.size() > 64 || !rule.match(name).hasMatch())
    invalid(
        "Folder names are 1 to 64 characters without controls, dots, / or "
        "\\ and without white space at either end: the native save keeps "
        "only the text before a dot and a slash splits the folder path.",
        "folder_name");
}

void requireUniqueSibling(const TLevelSet& set, const TFilePath& parent,
                          const QString& name, const TFilePath& self) {
  std::vector<TFilePath> siblings;
  set.listFolders(siblings, parent);
  for (const TFilePath& sibling : siblings)
    if (sibling != self &&
        folderName(sibling).compare(name, Qt::CaseInsensitive) == 0)
      throw Error("name_conflict",
                  "A sibling folder has that name, ignoring case; the native "
                  "call would merge the two.",
                  {{"name", folderName(sibling)}});
}

// The default and Audio folders, and a folder holding the default one, keep
// their names and stay: the native calls guard only the default itself.
void requireUserFolder(const TLevelSet& set, const TFilePath& folder) {
  const QString kind = folderKind(set, folder);
  if (kind != "user" || within(set.getDefaultFolder(), folder))
    throw Error("unsupported_target",
                "The default and Audio folders, and a folder that holds the "
                "default folder, cannot be renamed or removed.",
                {{"kind", within(set.getDefaultFolder(), folder)
                              ? QString("holds_default")
                              : kind}});
}

// ------------------------------------------------------------- levels --

QJsonValue coverJson(TXshLevel* level) {
  if (!level->hasCastCover()) return QJsonValue();
  const TFrameId frame = level->getCastCover();
  return QJsonObject{{"number", frame.getNumber()},
                     {"suffix", frame.getLetter()}};
}

bool validCover(TXshLevel* level) {
  if (!level->hasCastCover()) return true;
  const TFrameId frame = level->getCastCover();
  static const QRegularExpression suffix("^[a-z]{0,8}$");
  return frame.getNumber() >= 1 && frame.getNumber() <= 999999 &&
         suffix.match(frame.getLetter()).hasMatch();
}

QJsonObject levelJson(Document& document, TXshLevel* level,
                      const CastRoles& roles) {
  return {
      {"level_id", document.idForLevel(level)},
      {"name", QString::fromStdWString(level->getName())},
      {"native_cast_id", level->getCastId()},
      {"folder_id", automationCastFolderId(document, level)},
      {"tags", QJsonArray::fromStringList(level->getCastTags())},
      {"cover", validCover(level) ? coverJson(level) : QJsonValue()},
      {"collection_ids", automationCastCollectionIds(*document.scene, level)},
      {"role", roles.roles.value(level, "other")}};
}

QJsonObject previousLevel(Document& document, TXshLevel* level) {
  return {{"level_id", document.idForLevel(level)},
          {"folder_id", automationCastFolderId(document, level)},
          {"tags", QJsonArray::fromStringList(level->getCastTags())},
          {"cover", validCover(level) ? coverJson(level) : QJsonValue()}};
}

// ------------------------------------------------------ organization --

Document& readDocument(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error(
        "stale_revision", "Refresh scene.summary before reading the cast.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
  return document;
}

void limitReason(QJsonArray& reasons, bool exceeded, const QString& reason) {
  if (exceeded && !reasons.contains(reason)) reasons.append(reason);
}

QJsonArray collectionsJson(Document& document, QJsonArray& reasons) {
  QJsonArray collections;
  for (const auto& collection :
       document.scene->getProperties()->getCastCollections()) {
    if (!CastShared::validCollectionId(collection.id) ||
        CastShared::hasControl(collection.name)) {
      limitReason(reasons, true, "unsupported_collection");
      continue;
    }
    collections.append(CastShared::collectionJson(
        document, collection.id, collection.name, collection.members));
  }
  return collections;
}

QJsonValue organization(Context& context, const QJsonObject& params) {
  Document& document    = readDocument(context, params);
  TLevelSet& set        = castOf(document);
  const CastRoles roles = automationCastRoles(*document.scene);
  QJsonArray reasons;
  limitReason(reasons, !roles.complete, roles.reason);
  const auto levels  = CastShared::castLevels(*document.scene);
  const auto folders = allFolders(set);
  limitReason(reasons, levels.size() > CastShared::MaxLevels, "level_limit");
  limitReason(reasons, int(folders.size()) > MaxFolders + 2, "folder_limit");
  QJsonArray folderRows, levelRows;
  for (int index = 0; index < std::min(int(folders.size()), MaxFolders + 2);
       ++index)
    folderRows.append(folderJson(document, folders[index]));
  for (int index = 0;
       index < std::min(int(levels.size()), CastShared::MaxLevels); ++index) {
    limitReason(reasons, !validCover(levels[index]), "unsupported_cover");
    levelRows.append(levelJson(document, levels[index], roles));
  }
  const QJsonArray collections = collectionsJson(document, reasons);
  const QJsonObject result{
      {"document_id", document.id},    {"revision", document.revisionText()},
      {"complete", reasons.isEmpty()}, {"reasons", reasons},
      {"folders", folderRows},         {"levels", levelRows},
      {"collections", collections}};
  if (QJsonDocument(result).toJson(QJsonDocument::Compact).size() > MaxResponse)
    throw Error("response_too_large",
                "The cast organization exceeds one MiB; read cast.list pages "
                "instead.");
  return result;
}

// ---------------------------------------------------------- folder writes --

QJsonValue createFolder(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  TLevelSet& set     = castOf(document);
  const TFilePath parent =
      folderOf(document, requiredString(params, "parent_id"));
  const QString name = requiredString(params, "name");
  requireFolderName(name);
  if (within(parent, folderPath(AudioFolder)))
    throw Error("unsupported_target",
                "The Audio folder holds sound levels only; it has no "
                "sub-folders.",
                {{"kind", "audio"}});
  if (folderDepth(parent) + 1 > MaxDepth)
    throw Error("resource_limit", "Cast folders nest at most 8 deep.",
                {{"limit", "depth"}, {"maximum", MaxDepth}});
  if (userFolders(set) >= MaxFolders)
    throw Error("resource_limit", "A cast holds at most 256 user folders.",
                {{"limit", "folders"}, {"maximum", MaxFolders}});
  requireUniqueSibling(set, parent, name, TFilePath());
  context.markMutationStarted();
  const TFilePath created = set.createFolder(parent, name.toStdWString());
  if (created.getParentDir() != parent || folderName(created) != name ||
      !hasFolder(set, created))
    throw Error("native_error", "The native cast did not create the folder.");
  return QJsonObject{{"changed", true},
                     {"folder", folderJson(document, created)},
                     {"previous", QJsonValue()},
                     {"consumers", CastShared::consumers(document)}};
}

void renameHandles(Document& document, const TFilePath& before,
                   const TFilePath& after) {
  for (auto it = document.castFolders.begin(); it != document.castFolders.end();
       ++it) {
    const TFilePath folder = folderPath(it.value());
    if (folder == before)
      it.value() = folderText(after);
    else if (before.isAncestorOf(folder))
      it.value() = folderText(after + (folder - before));
  }
}

QJsonValue renameFolder(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  TLevelSet& set     = castOf(document);
  const QString id   = requiredString(params, "folder_id");
  const TFilePath folder = folderOf(document, id);
  const QString name     = requiredString(params, "name");
  requireFolderName(name);
  requireUserFolder(set, folder);
  const QJsonObject previous{{"name", folderName(folder)}};
  if (folderName(folder) == name)
    return QJsonObject{{"changed", false},
                       {"folder", folderJson(document, folder)},
                       {"previous", previous},
                       {"consumers", CastShared::consumers(document)}};
  requireUniqueSibling(set, folder.getParentDir(), name, folder);
  std::vector<TFilePath> before = allFolders(set);
  context.markMutationStarted();
  const TFilePath renamed = set.renameFolder(folder, name.toStdWString());
  if (folderName(renamed) != name || !hasFolder(set, renamed) ||
      hasFolder(set, folder) || allFolders(set).size() != before.size())
    throw Error("native_error", "The native cast did not rename the folder.");
  renameHandles(document, folder, renamed);
  return QJsonObject{{"changed", true},
                     {"folder", folderJson(document, renamed)},
                     {"previous", previous},
                     {"consumers", CastShared::consumers(document)}};
}

struct Subtree final {
  std::vector<TFilePath> folders;
  QList<TXshLevel*> levels;
};

Subtree subtreeOf(Document& document, const TFilePath& folder) {
  Subtree subtree;
  for (const TFilePath& candidate : allFolders(castOf(document)))
    if (within(candidate, folder)) subtree.folders.push_back(candidate);
  for (TXshLevel* level : CastShared::castLevels(*document.scene))
    if (within(castOf(document).getFolder(level), folder))
      subtree.levels.append(level);
  return subtree;
}

QJsonObject removalPrevious(Document& document, const Subtree& subtree) {
  QJsonArray folders, levels;
  for (const TFilePath& folder : subtree.folders)
    folders.append(QJsonObject{{"folder_id", folderHandle(document, folder)},
                               {"name", folderName(folder)},
                               {"parent_id", parentHandle(document, folder)},
                               {"native_path", folderText(folder)}});
  for (TXshLevel* level : subtree.levels)
    levels.append(
        QJsonObject{{"level_id", document.idForLevel(level)},
                    {"folder_id", automationCastFolderId(document, level)}});
  return {{"folders", folders}, {"levels", levels}};
}

void requireRemoved(Document& document, const Subtree& subtree) {
  TLevelSet& set = castOf(document);
  for (const TFilePath& folder : subtree.folders)
    if (hasFolder(set, folder))
      throw Error("native_error", "The native cast kept a removed folder.");
  for (TXshLevel* level : subtree.levels) {
    const TFilePath expected = level->getSoundLevel() ? folderPath(AudioFolder)
                                                      : set.getDefaultFolder();
    if (set.getFolder(level) != expected)
      throw Error("native_error",
                  "A level of a removed folder is not where it was moved.");
  }
}

QJsonValue removeFolder(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  TLevelSet& set     = castOf(document);
  const TFilePath folder =
      folderOf(document, requiredString(params, "folder_id"));
  requireUserFolder(set, folder);
  const Subtree subtree = subtreeOf(document, folder);
  QStringList ids;
  for (TXshLevel* level : subtree.levels)
    ids.append(document.idForLevel(level));
  if (!ids.isEmpty() && params.value("levels") == "refuse_if_any")
    throw Error("in_use",
                "Levels are in the folder or its sub-folders; move them or "
                "remove with levels move_to_default.",
                {{"level_ids", QJsonArray::fromStringList(ids.mid(0, 256))}});
  const QJsonObject previous = removalPrevious(document, subtree);
  context.markMutationStarted();
  set.removeFolder(folder);
  // The native call moves every level to the default folder; a sound level
  // goes back to Audio, the only folder sound levels are in.
  for (TXshLevel* level : subtree.levels)
    if (level->getSoundLevel())
      set.moveLevelToFolder(folderPath(AudioFolder), level);
  requireRemoved(document, subtree);
  for (const TFilePath& removed : subtree.folders)
    document.castFolders.remove(folderHandle(document, removed));
  return QJsonObject{{"changed", true},
                     {"removed_folders", int(subtree.folders.size())},
                     {"moved_level_ids", QJsonArray::fromStringList(ids)},
                     {"previous", previous},
                     {"consumers", CastShared::consumers(document)}};
}

// ------------------------------------------------------- levels.update --

QStringList requestedTags(const QJsonArray& values) {
  QStringList tags;
  for (const QJsonValue& value : values) {
    const QString tag = value.toString();
    if (tag.isEmpty() || tag.size() > MaxTagLength ||
        CastShared::hasControl(tag) || tag.contains(','))
      invalid(
          "Tags are 1 to 80 characters without commas or control "
          "characters.",
          "tag_text", {{"tag", tag.left(MaxTagLength)}});
    if (tag != tag.trimmed())
      invalid(
          "A tag cannot start or end with white space: the native load "
          "trims it.",
          "tag_text", {{"tag", tag}});
    if (tags.contains(tag, Qt::CaseInsensitive))
      invalid("Tags are unique ignoring case.", "duplicate_tag",
              {{"tag", tag}});
    tags.append(tag);
  }
  if (tags.size() > MaxTags)
    invalid("A level has at most 32 tags.", "tag_count");
  return tags;
}

struct LevelsUpdate final {
  QList<TXshLevel*> levels;
  bool move = false;
  TFilePath folder;
  bool retag = false;
  QStringList tags;
  bool recover  = false;
  bool coverSet = false;
  TFrameId cover;
};

void requireMovable(const LevelsUpdate& update, Document& document) {
  const bool toAudio = within(update.folder, folderPath(AudioFolder));
  for (TXshLevel* level : update.levels) {
    if (level->getChildLevel())
      throw Error("unsupported_level",
                  "A sub-xsheet level stays in the default folder: the "
                  "native load does not place it in another.",
                  {{"level_id", document.idForLevel(level)}});
    if (bool(level->getSoundLevel()) != toAudio)
      throw Error("unsupported_target",
                  "Sound levels stay in the Audio folder, and only sound "
                  "levels go there.",
                  {{"level_id", document.idForLevel(level)}});
  }
}

TFrameId requestedCover(Document& document, const LevelsUpdate& update,
                        const QJsonObject& value) {
  TXshLevel* level        = update.levels.front();
  TXshSimpleLevel* simple = level->getSimpleLevel();
  if (!simple)
    throw Error("unsupported_level",
                "Only drawing levels have a cover drawing.",
                {{"level_id", document.idForLevel(level)}});
  const TFrameId frame(value.value("number").toInt(),
                       value.value("suffix").toString());
  if (!simple->isFid(frame))
    throw Error(
        "missing_drawing", "The level has no such drawing.",
        {{"level_id", document.idForLevel(level)}, {"drawing_id", value}});
  return frame;
}

LevelsUpdate levelsUpdate(Document& document, const QJsonObject& params) {
  LevelsUpdate update;
  update.levels = CastShared::requestedLevels(
      document, params.value("level_ids").toArray());
  update.move    = params.contains("folder_id");
  update.retag   = params.contains("tags");
  update.recover = params.contains("cover");
  if (!update.move && !update.retag && !update.recover)
    invalid("Give at least one of folder_id, tags or cover.", "no_change");
  if (update.move) {
    update.folder = folderOf(document, params.value("folder_id").toString());
    requireMovable(update, document);
  }
  if (update.retag) update.tags = requestedTags(params.value("tags").toArray());
  if (update.recover) {
    if (update.levels.size() != 1)
      invalid("A cover is set for one level at a time.", "cover_one_level");
    update.coverSet = params.value("cover").isObject();
    if (update.coverSet)
      update.cover =
          requestedCover(document, update, params.value("cover").toObject());
  }
  return update;
}

bool levelMatches(const TLevelSet& set, TXshLevel* level,
                  const LevelsUpdate& update) {
  if (update.move && set.getFolder(level) != update.folder) return false;
  if (update.retag && level->getCastTags() != update.tags) return false;
  if (update.recover &&
      (level->hasCastCover() != update.coverSet ||
       (update.coverSet && !(level->getCastCover() == update.cover))))
    return false;
  return true;
}

void applyLevel(TLevelSet& set, TXshLevel* level, const LevelsUpdate& update) {
  if (update.move) set.moveLevelToFolder(update.folder, level);
  if (update.retag) level->setCastTags(update.tags);
  if (update.recover) {
    if (update.coverSet)
      level->setCastCover(update.cover);
    else
      level->clearCastCover();
  }
}

QJsonValue updateLevels(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  TLevelSet& set     = castOf(document);
  const LevelsUpdate update = levelsUpdate(document, params);
  QJsonArray previous;
  bool changed = false;
  for (TXshLevel* level : update.levels) {
    previous.append(previousLevel(document, level));
    changed = changed || !levelMatches(set, level, update);
  }
  if (changed) {
    context.markMutationStarted();
    for (TXshLevel* level : update.levels) applyLevel(set, level, update);
    for (TXshLevel* level : update.levels)
      if (!levelMatches(set, level, update))
        throw Error("native_error",
                    "The native cast stored other values than were asked.",
                    {{"level_id", document.idForLevel(level)}});
  }
  const CastRoles roles = automationCastRoles(*document.scene);
  QJsonArray levels;
  for (TXshLevel* level : update.levels)
    levels.append(levelJson(document, level, roles));
  return QJsonObject{{"changed", changed},
                     {"levels", levels},
                     {"previous", previous},
                     {"consumers", CastShared::consumers(document)}};
}

// ------------------------------------------------------------ catalog --

QJsonObject handleSchema() {
  return {{"type", "string"},
          {"minLength", 1},
          {"maxLength", 128},
          {"pattern", HandlePattern}};
}

QJsonObject folderNameSchema() {
  return {{"type", "string"},
          {"minLength", 1},
          {"maxLength", 64},
          {"pattern", FolderNameRule}};
}

QJsonObject levelIdsSchema(int minimum) {
  return {{"type", "array"},
          {"minItems", minimum},
          {"maxItems", CastShared::MaxLevels},
          {"items", handleSchema()}};
}

QJsonObject tagsSchema() {
  return {{"type", "array"},
          {"minItems", 0},
          {"maxItems", MaxTags},
          {"items", QJsonObject{{"type", "string"},
                                {"minLength", 1},
                                {"maxLength", MaxTagLength},
                                {"pattern", "^[^\\x00-\\x1f\\x7f,]+$"}}}};
}

QJsonObject coverSchema() {
  return {{"oneOf",
           QJsonArray{
               QJsonObject{
                   {"type", "object"},
                   {"additionalProperties", false},
                   {"required", QJsonArray{"number", "suffix"}},
                   {"properties",
                    QJsonObject{
                        {"number", QJsonObject{{"type", "integer"},
                                               {"minimum", 1},
                                               {"maximum", 999999}}},
                        {"suffix", QJsonObject{{"type", "string"},
                                               {"minLength", 0},
                                               {"maxLength", 8},
                                               {"pattern", "^[a-z]{0,8}$"}}}}}},
               QJsonObject{{"type", "null"}}}}};
}

QJsonObject castTool(const QString& name, const QString& description,
                     QJsonObject fields, QJsonArray required, bool writes) {
  fields.insert("document_id", handleSchema());
  required.prepend("document_id");
  QJsonObject descriptor =
      operation(name, description, fields, required, writes);
  QJsonObject input      = descriptor.value("inputSchema").toObject();
  QJsonObject properties = input.value("properties").toObject();
  QJsonObject revision{{"type", "string"},
                       {"minLength", 1},
                       {"maxLength", 20},
                       {"pattern", RevisionPattern}};
  properties.insert("expected_revision", revision);
  if (writes)
    properties.insert(
        "operation_id",
        QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 128}});
  QJsonArray needed = input.value("required").toArray();
  if (!needed.contains("expected_revision")) needed.append("expected_revision");
  input.insert("properties", properties);
  input.insert("required", needed);
  descriptor.insert("inputSchema", input);
  return descriptor;
}

}  // namespace

// ---------------------------------------------------------- CastShared --

namespace CastShared {

QList<TXshLevel*> castLevels(ToonzScene& scene) {
  QList<TXshLevel*> levels;
  for (TXshLevel* level : distinctLevels(scene.getLevelSet()))
    levels.append(level);
  return levels;
}

QHash<QString, TXshLevel*> levelsByCastId(ToonzScene& scene) {
  QHash<QString, TXshLevel*> found;
  for (TXshLevel* level : castLevels(scene)) {
    const QString id = level->getCastId();
    found.insert(id, found.contains(id) ? nullptr : level);
  }
  return found;
}

bool hasControl(const QString& text) {
  for (const QChar character : text)
    if (character.unicode() < 0x20 ||
        (character.unicode() >= 0x7f && character.unicode() <= 0x9f))
      return true;
  return false;
}

bool validCollectionId(const QString& id) {
  static const QRegularExpression rule(HandlePattern);
  return !id.isEmpty() && id.size() <= 128 && rule.match(id).hasMatch();
}

QJsonObject collectionJson(Document& document, const QString& id,
                           const QString& name, const QStringList& members) {
  const auto byId = levelsByCastId(*document.scene);
  QJsonArray ids;
  int dormant = 0;
  for (const QString& member : members) {
    TXshLevel* level = byId.value(member);
    if (!level) {
      ++dormant;
      continue;
    }
    if (ids.size() < MaxLevels) ids.append(document.idForLevel(level));
  }
  return {{"collection_id", id},
          {"name", name},
          {"level_ids", ids},
          {"dormant_members", dormant}};
}

QList<TXshLevel*> requestedLevels(Document& document, const QJsonArray& ids) {
  QList<TXshLevel*> levels;
  for (const QJsonValue& value : ids) {
    TXshLevel* level = document.level(value.toString());
    if (levels.contains(level))
      invalid("Each level is listed once.", "duplicate_level",
              {{"level_id", value.toString()}});
    levels.append(level);
  }
  return levels;
}

QJsonObject consumers(Document& document) {
  bool linked = false;
  for (auto it = document.intake.constBegin(); it != document.intake.constEnd();
       ++it)
    linked = linked || (it.value().value("storage") == "link" &&
                        document.levels.contains(it.key()));
  return {{"scope", "this_document"},
          {"inventory_complete", automationCastRoles(*document.scene).complete},
          {"other_open_documents", "not_shared_private_copies"},
          {"unopened_or_external", linked ? "unknown_for_linked_sources"
                                          : "none_possible_private_copies"},
          {"shared_files_written", QJsonArray()}};
}

}  // namespace CastShared

CastRoles automationCastRoles(ToonzScene& scene) {
  return RoleScan(scene).run();
}

QString automationCastFolderId(Document& document, TXshLevel* level) {
  // Only a level of the set has a folder entry; getFolder dereferences a
  // missing one.
  if (!CastShared::castLevels(*document.scene).contains(level))
    throw Error("invalid_handle", "The level is no longer in this document.");
  return folderHandle(document, castOf(document).getFolder(level));
}

QJsonArray automationCastCollectionIds(ToonzScene& scene, TXshLevel* level) {
  QJsonArray ids;
  for (const auto& collection : scene.getProperties()->getCastCollections())
    if (collection.members.contains(level->getCastId()) &&
        CastShared::validCollectionId(collection.id))
      ids.append(collection.id);
  return ids;
}

QJsonObject automationCastOrganizationRecord(ToonzScene& scene) {
  TLevelSet& set = *scene.getLevelSet();
  QStringList folders;
  for (const TFilePath& folder : allFolders(set))
    folders.append(folderText(folder));
  folders.sort();
  std::vector<std::pair<QString, QJsonObject>> placed;
  for (TXshLevel* level : CastShared::castLevels(scene)) {
    const QString folder   = folderText(set.getFolder(level));
    const QString standard = level->getSoundLevel()
                                 ? AudioFolder
                                 : folderText(set.getDefaultFolder());
    if (folder == standard && level->getCastTags().isEmpty() &&
        !level->hasCastCover())
      continue;
    const QJsonValue cover =
        level->hasCastCover()
            ? QJsonValue(QJsonArray{level->getCastCover().getNumber(),
                                    level->getCastCover().getLetter()})
            : QJsonValue();
    placed.emplace_back(
        level->getCastId() + "\n" + folder,
        QJsonObject{{"cast_id", level->getCastId()},
                    {"folder", folder},
                    {"tags", QJsonArray::fromStringList(level->getCastTags())},
                    {"cover", cover}});
  }
  std::sort(placed.begin(), placed.end(),
            [](const auto& left, const auto& right) {
              return left.first < right.first;
            });
  QJsonArray levels, collections;
  for (const auto& entry : placed) levels.append(entry.second);
  for (const auto& collection : scene.getProperties()->getCastCollections())
    collections.append(QJsonObject{
        {"id", collection.id},
        {"name", collection.name},
        {"members", QJsonArray::fromStringList(collection.members)}});
  const QString defaultFolder = folderText(set.getDefaultFolder());
  if (folders == QStringList{AudioFolder, "Cast"} && defaultFolder == "Cast" &&
      levels.isEmpty() && collections.isEmpty())
    return {};
  return {{"default_folder", defaultFolder},
          {"folders", QJsonArray::fromStringList(folders)},
          {"levels", levels},
          {"collections", collections}};
}

void requireAutomationCastOrganization(const QJsonObject& manifest,
                                       ToonzScene& scene) {
  if (automationCastOrganizationRecord(scene) !=
      manifest.value("cast_organization").toObject())
    throw Error("invalid_package",
                "The reopened cast folders, tags, covers or collections "
                "differ from the published scene.");
}

QJsonArray castOperations() {
  QJsonArray catalog;
  catalog.append(castTool(
      "cast.organization",
      "Read the cast's folder tree, every level's folder, tags, cover, "
      "collections and role, and the collections with their members.",
      {}, {}, false));
  catalog.append(castTool(
      "cast.folder.create", "Create an empty cast folder under a folder.",
      {{"parent_id", handleSchema()}, {"name", folderNameSchema()}},
      {"parent_id", "name"}, true));
  catalog.append(
      castTool("cast.folder.rename",
               "Rename a user cast folder; its sub-folders and levels follow.",
               {{"folder_id", handleSchema()}, {"name", folderNameSchema()}},
               {"folder_id", "name"}, true));
  catalog.append(castTool(
      "cast.folder.remove",
      "Remove a user cast folder and its sub-folders; levels are refused or "
      "moved to the default folder, never removed.",
      {{"folder_id", handleSchema()},
       {"levels",
        QJsonObject{{"type", "string"},
                    {"enum", QJsonArray{"refuse_if_any", "move_to_default"}}}}},
      {"folder_id", "levels"}, true));
  catalog.append(castTool(
      "cast.levels.update",
      "Move levels to a folder, replace their tags, or set or clear one "
      "level's cover drawing.",
      {{"level_ids", levelIdsSchema(1)},
       {"folder_id", handleSchema()},
       {"tags", tagsSchema()},
       {"cover", coverSchema()}},
      {"level_ids"}, true));
  for (const QJsonValue& tool : castCollectionOperations())
    catalog.append(tool);
  for (const QJsonValue& tool : castRemovalOperations()) catalog.append(tool);
  for (const QJsonValue& tool : castConsolidateOperations())
    catalog.append(tool);
  for (const QJsonValue& tool : castReferenceOperations()) catalog.append(tool);
  for (const QJsonValue& tool : castRelinkOperations()) catalog.append(tool);
  for (const QJsonValue& tool : castLocalOperations()) catalog.append(tool);
  return catalog;
}

QJsonValue executeCast(Context& context, const QString& method,
                       const QJsonObject& params) {
  static const std::map<QString, QJsonValue (*)(Context&, const QJsonObject&)>
      handlers{{"cast.organization", organization},
               {"cast.folder.create", createFolder},
               {"cast.folder.rename", renameFolder},
               {"cast.folder.remove", removeFolder},
               {"cast.levels.update", updateLevels}};
  const auto found = handlers.find(method);
  if (found != handlers.end()) return found->second(context, params);
  if (method.startsWith("cast.collection."))
    return executeCastCollection(context, method, params);
  if (method == "cast.removal.plan")
    return executeCastRemoval(context, method, params);
  if (method == "reference.list")
    return executeCastReference(context, method, params);
  if (method == "cast.relink.probe")
    return executeCastRelink(context, method, params);
  if (method == "cast.level.relink")
    return executeCastRelink(context, method, params);
  if (method == "cast.level.make_local")
    return executeCastLocal(context, method, params);
  return executeCastConsolidate(context, method, params);
}

}  // namespace GroundzeroAutomation
