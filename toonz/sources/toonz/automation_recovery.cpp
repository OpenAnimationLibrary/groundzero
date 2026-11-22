#include "automation_recovery.h"

#include "automation_files.h"
#include "autosaverecovery.h"

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStringList>
#include <QVariant>
#include <QVector>

#include <algorithm>

namespace GroundzeroAutomation {
namespace {

constexpr int MaxFolders          = 256;
constexpr int MaxListedEntries    = 4096;
constexpr qint64 MaxManifestBytes = 64 * 1024;
constexpr int MaxLevels           = 4096;
constexpr int MaxUncopiedShown    = 64;
constexpr int MaxTextCharacters   = 4096;
constexpr int MaxShownCharacters  = 512;
constexpr int MaxLevelRows        = 256;
constexpr qint64 MaxResultBytes   = 1024 * 1024;

struct CopiedLevel final {
  QString original;
  QString copy;
};

// What recovery.ini says, decoded.
struct Manifest final {
  QString sceneFile;  // a file name inside the recovery folder
  QString sceneName;
  QString originalScene;
  QDateTime savedAt;
  QList<CopiedLevel> copied;
  QStringList uncopied;
};

// One recovery folder as it is now: its entries, its manifest, and why the
// copy is not usable, if it is not.
struct Reading final {
  QVector<EntryInfo> entries;
  Manifest manifest;
  bool parsed = false;
  QString problem;
};

bool hasControl(const QString& text) {
  for (const QChar character : text)
    if (character.unicode() < 0x20 || character.unicode() == 0x7f) return true;
  return false;
}

// The last component of a path of either separator.
QString nameOf(const QString& text) {
  const int slash = std::max(text.lastIndexOf('/'), text.lastIndexOf('\\'));
  return text.mid(slash + 1);
}

// QSettings reads an unquoted value with commas as a list; join it back.
QString textOf(const QVariant& value) {
  const QStringList parts = value.toStringList();
  return parts.size() == 1 ? parts.first() : parts.join(",");
}

const EntryInfo* entryNamed(const QVector<EntryInfo>& entries,
                            const QString& name) {
  for (const EntryInfo& entry : entries)
    if (entry.fileName() == name) return &entry;
  return nullptr;
}

QString manifestName() {
  return QString::fromLatin1(AutosaveRecovery::manifestFileName());
}

// The bytes of recovery.ini through the pinned folder, or the reason they
// cannot be read.
QString manifestBytes(const QString& folder, QByteArray& bytes) {
  QFile file;
  const OpenResult opened =
      openApprovedFile(file, folder + '/' + manifestName());
  if (opened == OpenResult::NotRegular) return "manifest_not_regular";
  if (opened != OpenResult::Opened) return "manifest_missing";
  if (file.size() > MaxManifestBytes) return "manifest_too_large";
  bytes = file.read(MaxManifestBytes + 1);
  if (file.error() != QFileDevice::NoError) return "manifest_unreadable";
  return bytes.size() > MaxManifestBytes ? "manifest_too_large" : QString();
}

// The editor writes UTF-8 text with the sections of its three groups and no
// other: anything else was not written by the editor's writer.
QString checkedStructure(const QByteArray& bytes) {
  if (bytes.contains('\0')) return "manifest_binary";
  if (QString::fromUtf8(bytes).toUtf8() != bytes) return "manifest_encoding";
  static const QSet<QString> sections{"Recovery", "copiedLevels",
                                      "uncopiedLevels"};
  for (const QByteArray& raw : bytes.split('\n')) {
    const QByteArray line = raw.trimmed();
    if (!line.startsWith('[')) continue;
    const QString name = QString::fromUtf8(line.mid(1, line.size() - 2));
    if (!line.endsWith(']') || !sections.contains(name))
      return "manifest_section";
  }
  return QString();
}

bool tooLong(const Manifest& manifest) {
  if (manifest.sceneName.size() > MaxTextCharacters ||
      manifest.originalScene.size() > MaxTextCharacters)
    return true;
  for (const CopiedLevel& level : manifest.copied)
    if (level.original.size() > MaxTextCharacters ||
        level.copy.size() > MaxTextCharacters)
      return true;
  for (const QString& text : manifest.uncopied)
    if (text.size() > MaxTextCharacters) return true;
  return false;
}

// Reads the arrays of the editor's writer: copiedLevels (original, copy) and
// uncopiedLevels (original). Returns the reason, or empty.
QString readLevels(QSettings& ini, Manifest& manifest) {
  const int copied = ini.beginReadArray("copiedLevels");
  if (copied > MaxLevels) {
    ini.endArray();
    return "manifest_levels";
  }
  for (int index = 0; index < copied; ++index) {
    ini.setArrayIndex(index);
    manifest.copied.append(CopiedLevel{textOf(ini.value("original")),
                                       textOf(ini.value("copy"))});
  }
  ini.endArray();
  const int uncopied = ini.beginReadArray("uncopiedLevels");
  if (uncopied > MaxLevels) {
    ini.endArray();
    return "manifest_levels";
  }
  for (int index = 0; index < uncopied; ++index) {
    ini.setArrayIndex(index);
    manifest.uncopied.append(textOf(ini.value("original")));
  }
  ini.endArray();
  return QString();
}

// Decodes a private copy of recovery.ini the way the editor reads it: version
// 1, a scene file name and a valid save time, which its own reader requires.
QString readManifest(const QString& path, Manifest& manifest) {
  QSettings ini(path, QSettings::IniFormat);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
  ini.setIniCodec("UTF-8");  // Qt 6 reads and writes UTF-8
#endif
  if (ini.status() != QSettings::NoError) return "manifest_format";
  ini.beginGroup("Recovery");
  if (ini.value("version").toInt() != 1) return "manifest_version";
  manifest.sceneFile = nameOf(textOf(ini.value("sceneFile")));
  manifest.sceneName = textOf(ini.value("sceneName"));
  manifest.originalScene = textOf(ini.value("originalScene"));
  manifest.savedAt = QDateTime::fromString(textOf(ini.value("savedAt")),
                                           Qt::ISODateWithMs);
  ini.endGroup();
  const QString levels = readLevels(ini, manifest);
  if (!levels.isEmpty()) return levels;
  if (ini.status() != QSettings::NoError) return "manifest_format";
  if (manifest.sceneFile.isEmpty() || hasControl(manifest.sceneFile))
    return "manifest_scene_file";
  if (!manifest.savedAt.isValid()) return "manifest_saved_at";
  return tooLong(manifest) ? QString("manifest_field_length") : QString();
}

// The manifest is decoded from a private copy of the validated bytes, so
// nothing the settings reader does can reach the granted folder.
QString decodedManifest(Context& context, const QByteArray& bytes,
                        Manifest& manifest) {
  PrivateDirectory scratch(context.scratchDirectory() + "/recovery-XXXXXX");
  if (!scratch.isValid())
    throw Error("io_error",
                "Cannot make a private folder to read a recovery manifest in.");
  QFile copy(scratch.filePath(manifestName()));
  if (!copy.open(QIODevice::WriteOnly) || copy.write(bytes) != bytes.size())
    throw Error("io_error", "Cannot stage a recovery manifest for reading.");
  copy.close();
  return readManifest(scratch.filePath(manifestName()), manifest);
}

QString manifestProblem(Context& context, const QString& folder,
                        Manifest& manifest) {
  QByteArray bytes;
  QString problem = manifestBytes(folder, bytes);
  if (problem.isEmpty()) problem = checkedStructure(bytes);
  if (problem.isEmpty()) problem = decodedManifest(context, bytes, manifest);
  return problem;
}

Reading readCopy(Context& context, const QString& directory,
                 const QString& name) {
  Reading reading;
  const QString folder = directory + '/' + name;
  const ListResult listed =
      listApprovedDirectory(folder, reading.entries, MaxListedEntries);
  if (listed != ListResult::Listed) {
    reading.problem =
        listed == ListResult::TooMany ? "folder_too_large" : "folder_unreadable";
    return reading;
  }
  const EntryInfo* manifestEntry = entryNamed(reading.entries, manifestName());
  if (!manifestEntry) {
    reading.problem = "manifest_missing";
    return reading;
  }
  reading.problem = manifestProblem(context, folder, reading.manifest);
  reading.parsed  = reading.problem.isEmpty();
  if (!reading.parsed) return reading;
  const EntryInfo* scene =
      entryNamed(reading.entries, reading.manifest.sceneFile);
  if (!scene || !scene->isFile()) reading.problem = "scene_file_missing";
  return reading;
}

// Where a path the editor recorded lies: its root and the path below it when
// a granted root holds it, and never a probe of anything outside the roots.
QJsonObject placement(const Context& context, const QString& text) {
  QJsonValue root, below;
  const QString clean = QDir::cleanPath(text);
  QStringList roots{context.workspace()};
  roots += context.inputRoots();
  for (const QString& candidate : roots) {
    if (!clean.startsWith(candidate + '/')) continue;
    root  = candidate;
    below = clean.mid(candidate.size() + 1);
    break;
  }
  return {{"name", nameOf(text).left(MaxShownCharacters)},
          {"root", root},
          {"path", below}};
}

// Whether a recorded path inside a granted root exists; unknown outside them.
QJsonValue existence(const Context& context, const QJsonObject& placed) {
  if (placed.value("path").isNull()) return QJsonValue();
  try {
    const QString path = placed.value("root").toString() + '/' +
                         placed.value("path").toString();
    return QJsonValue(QFileInfo(context.resolvePath(path, false)).exists());
  } catch (const Error&) {
    return QJsonValue();
  }
}

QJsonObject uncopiedRow(const QString& text) {
  static const QRegularExpression drive("^[A-Za-z]:[\\\\/]");
  static const QRegularExpression noted("^(.*) \\((.*)\\)$");
  if (QDir::isAbsolutePath(text) || drive.match(text).hasMatch() ||
      text.startsWith("\\\\"))
    return {{"name", nameOf(text).left(MaxShownCharacters)},
            {"note", "changes_not_copied"}};
  const QRegularExpressionMatch match = noted.match(text);
  if (match.hasMatch())
    return {{"name", match.captured(1).left(MaxShownCharacters)},
            {"note", match.captured(2).left(MaxShownCharacters)}};
  return {{"name", text.left(MaxShownCharacters)}, {"note", "not_copied"}};
}

QString stateOf(const Reading& reading) {
  if (!reading.problem.isEmpty()) return "unreadable";
  return reading.manifest.uncopied.isEmpty() ? "complete" : "partial";
}

QJsonValue originalScene(const Context& context, const Manifest& manifest) {
  if (manifest.originalScene.isEmpty()) return QJsonValue();
  QJsonObject placed = placement(context, manifest.originalScene);
  placed.insert("exists", existence(context, placed));
  return placed;
}

QString isoTime(const QDateTime& time) {
  return time.toUTC().toString(Qt::ISODateWithMs);
}

QJsonObject copyRow(const Context& context, const QString& directory,
                    const QString& name, const Reading& reading) {
  const Manifest& manifest = reading.manifest;
  QJsonArray uncopied;
  for (const QString& text : manifest.uncopied) {
    if (uncopied.size() >= MaxUncopiedShown) break;
    uncopied.append(uncopiedRow(text));
  }
  const bool parsed = reading.parsed;
  const bool linked = entryNamed(reading.entries, "scenes.xml") != nullptr;
  const bool usable = reading.problem.isEmpty();
  const QJsonValue details =
      usable ? QJsonValue()
             : QJsonValue(QJsonObject{{"reason", reading.problem}});
  return {
      {"folder", name},
      {"state", stateOf(reading)},
      {"details", details},
      {"scene_name", parsed ? QJsonValue(manifest.sceneName.left(MaxShownCharacters))
                            : QJsonValue()},
      {"scene_file", usable ? QJsonValue(directory + '/' + name + '/' +
                                         manifest.sceneFile)
                            : QJsonValue()},
      {"saved_at", parsed ? QJsonValue(isoTime(manifest.savedAt)) : QJsonValue()},
      {"expires_at",
       parsed ? QJsonValue(isoTime(
                    manifest.savedAt.addDays(AutosaveRecovery::maxAgeDays())))
              : QJsonValue()},
      {"copied_count", int(manifest.copied.size())},
      {"uncopied_count", int(manifest.uncopied.size())},
      {"uncopied", uncopied},
      {"original_scene", parsed ? originalScene(context, manifest) : QJsonValue()},
      {"project_link", linked ? "present" : "missing"},
      {"rollback_point", false},
      {"open_with", QJsonArray{"scene.open_read_only", "scene.import_plan",
                               "scene.import_editable"}}};
}

QJsonObject levelRow(const Context& context, const Manifest& manifest,
                     int index) {
  if (index < manifest.copied.size()) {
    const CopiedLevel& level = manifest.copied.at(index);
    return {{"kind", "copied"},
            {"name", nameOf(level.original).left(MaxShownCharacters)},
            {"original", placement(context, level.original)},
            {"copy_name", nameOf(level.copy).left(MaxShownCharacters)},
            {"note", QJsonValue()}};
  }
  const QJsonObject row =
      uncopiedRow(manifest.uncopied.at(index - manifest.copied.size()));
  return {{"kind", "uncopied"},
          {"name", row.value("name")},
          {"original", QJsonValue()},
          {"copy_name", QJsonValue()},
          {"note", row.value("note")}};
}

// The levels of one copy, copied ones first, in pages.
QJsonObject levelPage(const Context& context, const QString& name,
                      const Manifest& manifest, int offset, int limit) {
  const int total = int(manifest.copied.size() + manifest.uncopied.size());
  QJsonArray rows;
  for (int index = offset; index < total && rows.size() < limit; ++index)
    rows.append(levelRow(context, manifest, index));
  const int end = offset + rows.size();
  return {{"copy", name},
          {"total", total},
          {"offset", offset},
          {"next_offset", end < total ? QJsonValue(end) : QJsonValue()},
          {"rows", rows}};
}

// The recovery folders, newest first, at most MaxFolders; `more` says the
// listing held more.
QStringList recoveryFolders(const QVector<EntryInfo>& entries, bool& more) {
  QStringList names;
  for (const EntryInfo& entry : entries)
    if (entry.isDir() && AutosaveRecovery::isRecoveryFolderName(entry.fileName()))
      names.append(entry.fileName());
  std::sort(names.begin(), names.end(),
            [](const QString& left, const QString& right) { return left > right; });
  more = names.size() > MaxFolders;
  while (names.size() > MaxFolders) names.removeLast();
  return names;
}

QVector<EntryInfo> rootEntries(const QString& directory) {
  const QFileInfo info(directory);
  if (!info.exists())
    throw Error("not_found", "The recovery folder does not exist.",
                {{"path", directory}});
  if (!info.isDir())
    throw Error("invalid_path", "The recovery folder is not a directory.",
                {{"path", directory}});
  QVector<EntryInfo> entries;
  const ListResult listed =
      listApprovedDirectory(directory, entries, MaxListedEntries);
  if (listed == ListResult::TooMany)
    throw Error("resource_limit", "The recovery folder holds too many entries.",
                {{"limit", "directory_entries"}, {"maximum", MaxListedEntries}});
  if (listed == ListResult::Failed)
    throw Error("io_error", "Cannot list the recovery folder.",
                {{"path", directory}});
  return entries;
}

// The copies a call describes: one named copy, or a page of the list.
QStringList window(const QJsonObject& params, const QStringList& names) {
  const int offset = integerParam(params, "offset", 0, 4096, 0);
  const int limit  = integerParam(params, "limit", 1, 64, 16);
  if (params.contains("copy")) {
    const QString copy = params.value("copy").toString();
    if (!AutosaveRecovery::isRecoveryFolderName(copy))
      throw Error("invalid_params",
                  "copy is not the name of a recovery folder.");
    if (!names.contains(copy))
      throw Error("not_found", "The recovery folder holds no such copy.",
                  {{"copy", copy}});
    return {copy};
  }
  if (offset > names.size())
    throw Error("invalid_params", "offset exceeds the recovery copies.");
  return names.mid(offset, limit);
}

struct Described final {
  QJsonArray rows;
  Reading last;
  bool cut = false;
};

// Describes each copy of the window, stopping before the result grows past
// its byte bound (the first copy is always described).
Described describe(Context& context, const QString& directory,
                   const QStringList& names) {
  Described described;
  qint64 bytes = 0;
  for (const QString& name : names) {
    const Reading reading = readCopy(context, directory, name);
    const QJsonObject row = copyRow(context, directory, name, reading);
    bytes += QJsonDocument(row).toJson(QJsonDocument::Compact).size();
    if (bytes > MaxResultBytes && !described.rows.isEmpty()) {
      described.cut = true;
      break;
    }
    described.rows.append(row);
    described.last = reading;
  }
  return described;
}

QJsonArray incompleteReasons(bool moreFolders, bool cut) {
  QJsonArray reasons;
  if (moreFolders) reasons.append("folders_over_limit");
  if (cut) reasons.append("result_bytes");
  return reasons;
}

QJsonValue listRecovery(Context& context, const QJsonObject& params) {
  const QString directory =
      context.resolvePath(requiredString(params, "recovery_directory"), false);
  const int levelOffset = integerParam(params, "level_offset", 0, 8192, 0);
  const int levelLimit =
      integerParam(params, "level_limit", 1, MaxLevelRows, 64);
  const QVector<EntryInfo> entries = rootEntries(directory);
  bool moreFolders                 = false;
  const QStringList names          = recoveryFolders(entries, moreFolders);
  const QStringList shown          = window(params, names);
  const Described described        = describe(context, directory, shown);
  const int first = shown.isEmpty() ? 0 : int(names.indexOf(shown.first()));
  const int end   = first + described.rows.size();
  const bool single = params.contains("copy");
  const QJsonValue next =
      !single && end < names.size() ? QJsonValue(end) : QJsonValue();
  const QJsonValue levels =
      single ? QJsonValue(levelPage(context, shown.first(),
                                    described.last.manifest, levelOffset,
                                    levelLimit))
             : QJsonValue();
  const EntryInfo* marker =
      entryNamed(entries, AutosaveRecovery::sessionMarkerFileName());
  return QJsonObject{
      {"recovery_directory", directory},
      {"copies", described.rows},
      {"total", int(names.size())},
      {"offset", first},
      {"next_offset", next},
      {"levels", levels},
      {"session_marker", marker && marker->isFile() ? "present" : "absent"},
      {"complete", !moreFolders && !described.cut},
      {"reasons", incompleteReasons(moreFolders, described.cut)}};
}

}  // namespace

QJsonArray recoveryOperations() {
  const auto text = [](int maximum) {
    return QJsonObject{
        {"type", "string"}, {"minLength", 1}, {"maxLength", maximum}};
  };
  const auto integer = [](int minimum, int maximum) {
    return QJsonObject{
        {"type", "integer"}, {"minimum", minimum}, {"maximum", maximum}};
  };
  return {operation(
      "recovery.list",
      "List the editor's recovery copies in a granted recovery folder: state, "
      "save time, expiry, unsaved levels and the original scene. Opens "
      "nothing and writes nothing; a copy is a recovery source, never a "
      "rollback point.",
      {{"recovery_directory", text(4096)},
       {"offset", integer(0, 4096)},
       {"limit", integer(1, 64)},
       {"copy", text(128)},
       {"level_offset", integer(0, 8192)},
       {"level_limit", integer(1, MaxLevelRows)}},
      {"recovery_directory"}, false)};
}

QJsonValue executeRecovery(Context& context, const QString& method,
                           const QJsonObject& params) {
  if (method == "recovery.list") return listRecovery(context, params);
  throw Error("unknown_method", "Unknown recovery operation: " + method);
}

}  // namespace GroundzeroAutomation
