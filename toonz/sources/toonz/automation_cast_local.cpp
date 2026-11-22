#include "automation.h"
#include "automation_cast.h"
#include "automation_drawing_common.h"
#include "automation_files.h"
#include "automation_intake.h"
#include "automation_level_lifecycle.h"
#include "automation_scene_shared.h"

#include "toonz/toonzscene.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QUuid>

#include <memory>
#include <vector>

namespace GroundzeroAutomation {

using namespace SceneShared;

namespace {

constexpr qint64 ChunkBytes      = 8LL * 1024 * 1024;
constexpr qint64 MaxCopiedBytes  = 1024LL * 1024 * 1024;
constexpr int MaxListedProblems  = 256;

// A recorded source of a linked level and the private copy made from it.
struct Member final {
  QString name;
  TFrameId frame;
  qint64 bytes = 0;
  QString sha256;
  QString staged;
};

QJsonObject problem(const QString& name, const QString& reason) {
  return {{"name", name.left(255)}, {"reason", reason}};
}

// Copy one recorded source into the staging folder through a pinned
// descriptor and hash it as it goes. Returns why it no longer matches its
// record (missing, unreadable, size_or_modified, sha256, changed_during_copy),
// or nothing when it does.
QString copyMember(const QString& directory, const QJsonObject& row,
                   Member& member) {
  const QString path = directory + '/' + member.name;
  const QFileInfo before(path);
  if (!before.exists()) return "missing";
  QFile in;
  if (openApprovedFile(in, path) != OpenResult::Opened) return "unreadable";
  if (before.size() != member.bytes ||
      double(before.lastModified().toMSecsSinceEpoch()) !=
          row.value("modified_ms").toDouble())
    return "size_or_modified";
  QFile out(member.staged);
  if (!out.open(QIODevice::WriteOnly))
    throw Error("io_error", "Cannot write the private copy of a source.",
                {{"name", member.name.left(255)}});
  QCryptographicHash hash(QCryptographicHash::Sha256);
  qint64 copied = 0;
  while (!in.atEnd()) {
    const QByteArray bytes = in.read(ChunkBytes);
    if (in.error() != QFileDevice::NoError) return "unreadable";
    if (bytes.isEmpty()) break;
    if (out.write(bytes) != bytes.size())
      throw Error("io_error", "Cannot write the private copy of a source.",
                  {{"name", member.name.left(255)}});
    hash.addData(bytes);
    copied += bytes.size();
  }
  if (!out.flush())
    throw Error("io_error", "Cannot write the private copy of a source.",
                {{"name", member.name.left(255)}});
  out.close();
  const QFileInfo after(path);
  if (copied != member.bytes || after.size() != member.bytes ||
      after.lastModified() != before.lastModified())
    return "changed_during_copy";
  if (QString::fromLatin1(hash.result().toHex()) != member.sha256)
    return "sha256";
  return {};
}

// The recorded sources of a linked sequence, each with the frame the level
// holds it as (the native frame keeps its name's padding).
std::vector<Member> recordedMembers(const QJsonObject& record,
                                    const QString& staging) {
  std::vector<Member> members;
  const QString prefix    = record.value("sequence_prefix").toString();
  const QString extension = record.value("sequence_extension").toString();
  qint64 total            = 0;
  for (const QJsonValue& value : record.value("sources").toArray()) {
    const QJsonObject row = value.toObject();
    Member member;
    member.name   = row.value("name").toString();
    member.bytes  = qint64(row.value("bytes").toDouble());
    member.sha256 = row.value("sha256").toString();
    const SequenceName parsed =
        parseSequenceName(member.name, prefix, extension);
    if (!parsed.matches)
      throw Error("source_changed",
                  "A recorded source name no longer reads as a sequence "
                  "member.",
                  {{"sources", QJsonArray{problem(member.name, "name")}}});
    member.frame  = TFrameId(parsed.number, QString(), parsed.digits);
    member.staged = QDir(staging).filePath(QString::number(members.size()) +
                                           '.' + extension);
    total += member.bytes;
    members.push_back(member);
  }
  if (total > MaxCopiedBytes)
    throw Error("resource_limit",
                "The linked sources hold more than 1 GiB; they are not "
                "copied.",
                {{"limit", "job_storage"}, {"maximum", double(MaxCopiedBytes)}});
  return members;
}

// Every recorded source checked and copied; one refusal lists each that
// differs from its record.
void copyMembers(const QString& directory, const QJsonObject& record,
                 std::vector<Member>& members) {
  QJsonArray problems;
  const QJsonArray rows = record.value("sources").toArray();
  for (size_t index = 0; index < members.size(); ++index) {
    const QString reason =
        copyMember(directory, rows[int(index)].toObject(), members[index]);
    if (!reason.isEmpty() && problems.size() < MaxListedProblems)
      problems.append(problem(members[index].name, reason));
  }
  if (!problems.isEmpty())
    throw Error("source_changed",
                "A linked source differs from what the level was imported "
                "from; nothing was copied.",
                {{"sources", problems}});
}

TFilePath privateLevelPath(Context& context, const QString& extension) {
  const QString directory =
      context.resolvePath(context.privateDirectory("levels"), true);
  if (!QDir().mkpath(directory))
    throw Error("io_error", "Cannot create the workspace level directory.");
  return TFilePath(QDir(directory)
                       .filePath(QUuid::createUuid().toString(
                                     QUuid::WithoutBraces) +
                                 ".." + extension)
                       .toStdWString());
}

QJsonObject unchanged(Document& document, const QString& levelId,
                      const QJsonObject& record) {
  const QString storage = record.value("storage").toString();
  return {{"changed", false},
          {"level_id", levelId},
          {"copied", QJsonArray()},
          {"previous_storage", storage == "link" || storage == "copy"
                                   ? QJsonValue(storage)
                                   : QJsonValue("none")},
          {"consumers", CastShared::consumers(document)}};
}

QJsonValue makeLocal(Context& context, const QJsonObject& params) {
  Document& document      = context.document(requiredString(params, "document_id"));
  const QString levelId   = requiredString(params, "level_id");
  TXshLevel* level        = document.level(levelId);
  TXshSimpleLevel* simple = level->getSimpleLevel();
  if (!simple || simple->getType() != OVL_XSHLEVEL)
    throw Error("unsupported_level",
                "Only a raster level made by intake.import can be linked.",
                {{"level_id", levelId}});
  const QJsonObject record = document.intake.value(levelId);
  if (record.isEmpty() ||
      intakeLevelPathKind(context, document, simple, record) !=
          "linked_source")
    return unchanged(document, levelId, record);
  requireEditableUsage(document, scanLevelUsage(document, level));
  const QString directory =
      context.resolvePath(record.value("source_directory").toString(), false);
  PrivateDirectory staging(context.scratchDirectory() + "/make-local-XXXXXX");
  if (!staging.isValid())
    throw Error("io_error", "Cannot create a private staging directory.");
  std::vector<Member> members = recordedMembers(record, staging.path());
  copyMembers(directory, record, members);
  std::vector<std::pair<TFrameId, TImageP>> images;
  for (const TFrameId& frame : simple->getFids())
    images.emplace_back(frame, DrawingCommon::imageFor(simple, frame));
  const TFilePath path =
      privateLevelPath(context, record.value("sequence_extension").toString());
  QStringList placed;
  QJsonArray copies, copied;
  for (const Member& member : members) {
    const QString target = path.withFrame(member.frame).getQString();
    if (publishApproved(member.staged, target) != PublishResult::Published) {
      for (const QString& name : placed) QFile::remove(name);
      throw Error("io_error", "Cannot place a private copy in the level store.",
                  {{"name", member.name.left(255)}});
    }
    placed.append(target);
    copies.append(QJsonObject{{"drawing_id", drawingId(member.frame)},
                              {"source_name", member.name},
                              {"copy_name", QFileInfo(target).fileName()},
                              {"bytes", double(member.bytes)},
                              {"sha256", member.sha256}});
    copied.append(QJsonObject{{"name", member.name},
                              {"bytes", double(member.bytes)},
                              {"sha256", member.sha256}});
  }
  context.markMutationStarted();
  try {
    simple->setPath(path, true);
    for (const auto& entry : images) simple->setFrame(entry.first, entry.second);
    simple->setDirtyFlag(true);
    QJsonObject next = record;
    next.insert("storage", "copy");
    next.insert("copies", copies);
    next.insert("made_local", QJsonObject{{"from", "link"},
                                          {"at_revision",
                                           document.revisionText()}});
    document.intake.insert(levelId, next);
  } catch (const std::exception& error) {
    for (const QString& name : placed) QFile::remove(name);
    throw Error("partially_applied",
                "Making the level local stopped part way: " +
                    QString::fromUtf8(error.what()),
                {{"level_id", levelId}});
  }
  return QJsonObject{{"changed", true},
                     {"level_id", levelId},
                     {"copied", copied},
                     {"previous_storage", "link"},
                     {"consumers", CastShared::consumers(document)}};
}

}  // namespace

QJsonArray castLocalOperations() {
  const QJsonObject handle{{"type", "string"},
                           {"minLength", 1},
                           {"maxLength", 128},
                           {"pattern", "^[A-Za-z0-9_-]+$"}};
  return {castWriteTool(
      "cast.level.make_local",
      "Copy the files of a level imported with storage link into the private "
      "level store and read the level from the copies. Every source must "
      "still match its record by size, modified time and SHA-256. The input "
      "root is only read; a level already local is unchanged.",
      {{"level_id", handle}}, {"level_id"})};
}

QJsonValue executeCastLocal(Context& context, const QString& method,
                            const QJsonObject& params) {
  if (method != "cast.level.make_local")
    throw Error("unknown_method", "Unknown cast operation: " + method);
  return makeLocal(context, params);
}

}  // namespace GroundzeroAutomation
