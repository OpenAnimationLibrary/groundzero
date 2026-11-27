#include "automation_intake.h"

#include "automation_cast.h"
#include "automation_drawing.h"
#include "automation_drawing_common.h"
#include "automation_files.h"
#include "automation_scene_shared.h"

#include "tfilepath.h"
#include "toonz/levelproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshsimplelevel.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QUuid>

#include <algorithm>
#include <deque>
#include <map>
#include <set>
#include <vector>

namespace GroundzeroAutomation {

using namespace SceneShared;

namespace {

// Members staged in one call, and how many of them the contained helper
// decodes (the rest are 8-bit PNG decoded in the worker).
constexpr int MaxStaged          = 64;
constexpr int MaxStagedHelper    = 8;
constexpr qint64 MaxStagedPixels = 67108864;
constexpr qint64 MaxScanCells    = 2000000;
constexpr int LastFrameNumber    = 999999;

// How a member of the source compares with the level's record.
enum class Fate { Unchanged, Changed, Added, Absent };

struct Member final {
  Fate fate = Fate::Unchanged;
  // As listed now; unused for an absent member.
  IntakeMember current;
  // The record's row; empty for an added member.
  QJsonObject recorded;
  // The frame number of the drawing.
  int number = 0;
  // Staged for a changed or added member (and for a touched one until it is
  // hashed equal).
  IntakeCopy copy;
  // An absent member: why its drawing stays, or empty when it is dropped.
  QString kept;
};

int recordedNumber(const QJsonObject& row) {
  return row.value("drawing_id").toObject().value("number").toInt();
}

QString keyOf(bool sequence, const QString& name, int number) {
  return sequence ? QString::number(number) : name;
}

[[noreturn]] void refuseMember(const IntakeMember& member) {
  QJsonObject details{{"name", member.name},
                      {"format", member.header.format},
                      {"reason", member.reason.isEmpty()
                                     ? QJsonValue()
                                     : QJsonValue(member.reason)}};
  throw Error(member.status,
              "A source member cannot be refreshed (" + member.status + ").",
              details);
}

// ------------------------------------------------------------ comparison --

bool differsFromRecord(const QJsonObject& row, const IntakeMember& current) {
  return row.value("bytes").toDouble() != double(current.bytes) ||
         row.value("modified_ms").toDouble() != double(current.modifiedMs);
}

// Each listed member against the record: unchanged by size and modified time
// (never read), a candidate for hashing, or new; then the recorded members
// the source no longer lists, in record order.
std::vector<Member> classify(const IntakeSource& source,
                             const QJsonObject& record) {
  const bool sequence   = source.selection == "sequence";
  const QJsonArray rows = record.value("sources").toArray();
  std::map<QString, QJsonObject> byKey;
  int highest = 0;
  for (const QJsonValue& value : rows) {
    const QJsonObject row = value.toObject();
    const int number      = recordedNumber(row);
    byKey[keyOf(sequence, row.value("name").toString(), number)] = row;
    highest = std::max(highest, number);
  }
  std::vector<Member> members;
  for (const IntakeMember& current : source.members) {
    if (current.status == "not_found" && source.selection == "files") continue;
    if (current.status != "supported") refuseMember(current);
    Member member;
    member.current = current;
    const auto found = byKey.find(keyOf(sequence, current.name, current.number));
    if (found == byKey.end()) {
      member.fate   = Fate::Added;
      member.number = sequence ? current.number : ++highest;
      if (member.number > LastFrameNumber)
        throw Error("resource_limit",
                    "The level has no frame number left for a new member.",
                    {{"limit", "frame_number"}, {"maximum", LastFrameNumber}});
    } else {
      member.recorded = found->second;
      member.number   = recordedNumber(member.recorded);
      member.fate     = differsFromRecord(member.recorded, current)
                            ? Fate::Changed
                            : Fate::Unchanged;
      byKey.erase(found);
    }
    member.current.number = member.number;
    members.push_back(member);
  }
  for (const QJsonValue& value : rows) {
    const QJsonObject row = value.toObject();
    const QString key =
        keyOf(sequence, row.value("name").toString(), recordedNumber(row));
    if (!byKey.count(key)) continue;
    Member member;
    member.fate     = Fate::Absent;
    member.recorded = row;
    member.number   = recordedNumber(row);
    members.push_back(member);
  }
  return members;
}

bool needsStaging(const Member& member) {
  return member.fate == Fate::Changed || member.fate == Fate::Added;
}

// ---------------------------------------------------------------- staging --

double stagedDpi(const QJsonObject& record, const ImageHeader& header) {
  if (record.value("dpi_policy").toString() != "source")
    return record.value("dpi_x").toDouble();
  if (!header.dpiKnown)
    throw Error("invalid_asset", "A refreshed file has no pHYs density.",
                {{"reason", "dpi_missing"}});
  if (header.dpiX != record.value("dpi_x").toDouble())
    throw Error("invalid_params",
                "A refreshed file's density differs from the level's.",
                {{"reason", "dpi_changed"}});
  return header.dpiX;
}

void requireStagingLimits(const std::vector<Member>& members) {
  int count = 0, helper = 0;
  qint64 pixels = 0;
  for (const Member& member : members) {
    if (!needsStaging(member)) continue;
    const ImageHeader& header = member.current.header;
    ++count;
    pixels += qint64(header.width) * header.height;
    if (header.format != "png" || header.bitDepth > 8) ++helper;
  }
  const auto refuse = [](const char* limit, qint64 maximum, qint64 value) {
    throw Error("resource_limit",
                "A refresh stages a bounded set of members; import the source "
                "again for more.",
                {{"limit", limit},
                 {"maximum", double(maximum)},
                 {"count", double(value)}});
  };
  if (count > MaxStaged) refuse("refresh_members", MaxStaged, count);
  if (helper > MaxStagedHelper)
    refuse("refresh_helper_members", MaxStagedHelper, helper);
  if (pixels > MaxStagedPixels)
    refuse("refresh_pixels", MaxStagedPixels, pixels);
}

// Stage every changed or new member, hashed and copied; a member whose bytes
// hash as recorded was only touched and stays as it is.
void stageMembers(Context& context, const IntakeSource& source,
                  const QJsonObject& record, std::vector<Member>& members,
                  const QString& staging) {
  requireStagingLimits(members);
  for (Member& member : members) {
    if (!needsStaging(member)) continue;
    const double dpi = stagedDpi(record, member.current.header);
    member.copy =
        stageIntakeMember(context, source, member.current, dpi, staging);
    if (member.fate == Fate::Changed &&
        member.copy.sha256 == member.recorded.value("sha256").toString())
      member.fate = Fate::Unchanged;
  }
}

// Every drawing of the level keeps one size and one format, a snapshot's
// members keep the sizes they were exported at.
void requireLevelShape(const IntakeSource& source, const QString& extension,
                       const std::vector<Member>& members) {
  const ImageHeader* first = nullptr;
  for (const Member& member : members) {
    if (member.fate == Fate::Absent) continue;
    const ImageHeader& header = member.current.header;
    if (storedExtension(header.format) != extension)
      throw Error("invalid_params",
                  "A refreshed file has another format than the level's.",
                  {{"reason", "mixed_formats"}, {"name", member.current.name}});
    if (!first) first = &header;
    if (source.selection != "snapshot" &&
        (header.width != first->width || header.height != first->height))
      throw Error("invalid_params", "Every drawing of a level has one size.",
                  {{"reason", "mixed_size"}, {"name", member.current.name}});
  }
}

// ----------------------------------------------------------- exposed frames --

// The frames of `level` any sheet exposes: the top sheet and every sub-xsheet
// definition of the cast, within one cell budget.
std::set<TFrameId> exposedFrames(ToonzScene& scene, TXshSimpleLevel* level,
                                 bool& complete) {
  std::set<TFrameId> frames;
  std::deque<TXsheet*> queue{scene.getXsheet()};
  for (TXshLevel* entry : CastShared::castLevels(scene))
    if (TXshChildLevel* child = entry->getChildLevel())
      queue.push_back(child->getXsheet());
  qint64 scanned = 0;
  complete       = true;
  for (TXsheet* sheet : queue) {
    for (int index = 0; sheet && index < sheet->getColumnCount(); ++index) {
      TXshColumn* column = sheet->getColumn(index);
      if (!column || column->getSoundColumn()) continue;
      TXshCellColumn* cells = column->getCellColumn();
      int first = 0, last = -1;
      if (!cells || !cells->getRange(first, last)) continue;
      scanned += qint64(last) - first + 1;
      if (scanned > MaxScanCells) {
        complete = false;
        return frames;
      }
      for (int row = first; row <= last; ++row) {
        const TXshCell& cell = cells->getCell(row);
        if (cell.m_level.getPointer() == level) frames.insert(cell.m_frameId);
      }
    }
  }
  return frames;
}

// Decide each absent member: dropped, or kept with the reason.
void decideAbsent(Document& document, TXshSimpleLevel* level,
                  const QString& policy, std::vector<Member>& members) {
  const bool any = std::any_of(members.begin(), members.end(),
                               [](const Member& member) {
                                 return member.fate == Fate::Absent;
                               });
  if (!any) return;
  bool complete = true;
  std::set<TFrameId> exposed;
  if (policy == "drop") exposed = exposedFrames(*document.scene, level, complete);
  for (Member& member : members) {
    if (member.fate != Fate::Absent) continue;
    if (policy == "keep")
      member.kept = "policy_keep";
    else if (!complete)
      member.kept = "inventory_incomplete";
    else if (exposed.count(TFrameId(member.number)))
      member.kept = "in_use";
  }
}

bool changesTheLevel(const std::vector<Member>& members) {
  return std::any_of(members.begin(), members.end(), [](const Member& member) {
    return needsStaging(member) ||
           (member.fate == Fate::Absent && member.kept.isEmpty());
  });
}

// ------------------------------------------------------------------ apply --

bool retained(const Member& member) {
  return member.fate != Fate::Absent || !member.kept.isEmpty();
}

TFilePath freshLevelPath(Context& context, const QString& extension) {
  const QString directory =
      context.resolvePath(context.privateDirectory("levels"), true);
  if (!QDir().mkpath(directory))
    throw Error("io_error", "Cannot create the workspace level directory.");
  const QString base = QUuid::createUuid().toString(QUuid::WithoutBraces);
  return TFilePath(
      QDir(directory).filePath(base + ".." + extension).toStdWString());
}

// The file a retained member's drawing is written from in the new store: its
// staged copy when changed or new, else a copy of the level's present file.
QString stagedSource(const Member& member, const TFilePath& oldPath,
                     const QString& staging, const QString& extension) {
  if (needsStaging(member)) return member.copy.stagedCopy;
  const QString old =
      oldPath.withFrame(TFrameId(member.number)).getQString();
  const QString keep =
      QDir(staging).filePath("keep-" + QString::number(member.number) + '.' +
                             extension);
  if (!QFile::copy(old, keep))
    throw Error("io_error", "Cannot copy a drawing's file to the new store.",
                {{"drawing_id", drawingId(TFrameId(member.number))}});
  return keep;
}

// Place every retained member's file under the new level path, never
// replacing; on a failure the files already placed are removed.
QJsonArray publishFiles(const std::vector<Member>& members,
                        const TFilePath& oldPath, const TFilePath& path,
                        const QString& staging, const QString& extension) {
  QJsonArray copies;
  QStringList placed;
  try {
    for (const Member& member : members) {
      if (!retained(member)) continue;
      const QString target =
          path.withFrame(TFrameId(member.number)).getQString();
      const QString from = stagedSource(member, oldPath, staging, extension);
      if (publishApproved(from, target) != PublishResult::Published)
        throw Error("io_error",
                    "Cannot place a private copy in the level store.",
                    {{"drawing_id", drawingId(TFrameId(member.number))}});
      placed.append(target);
      // A PSD's recorded row keeps its source digests and, apart, its copy's.
      QJsonObject row = member.recorded;
      if (row.contains("copy_sha256")) {
        row.insert("bytes", row.value("copy_bytes"));
        row.insert("sha256", row.value("copy_sha256"));
      }
      if (needsStaging(member))
        row = QJsonObject{{"bytes", double(member.copy.copyBytes)},
                          {"sha256", member.copy.copySha256}};
      copies.append(QJsonObject{
          {"drawing_id", drawingId(TFrameId(member.number))},
          {"source_name", needsStaging(member)
                              ? member.current.name
                              : member.recorded.value("name").toString()},
          {"copy_name", QFileInfo(target).fileName()},
          {"bytes", row.value("bytes")},
          {"sha256", row.value("sha256")}});
    }
  } catch (const Error&) {
    for (const QString& name : placed) QFile::remove(name);
    throw;
  }
  return copies;
}

void applyMembers(Context& context, TXshSimpleLevel* level,
                  const TFilePath& path, std::vector<Member>& members) {
  context.markMutationStarted();
  level->setPath(path, true);
  const Member* first = nullptr;
  for (Member& member : members) {
    const TFrameId frame(member.number);
    if (needsStaging(member)) {
      const TImageP image = member.copy.raster;
      DrawingCommon::publish(context, level, frame, image);
    } else if (!retained(member)) {
      level->eraseFrame(frame);
    }
    if (retained(member) && (!first || member.number < first->number))
      first = &member;
  }
  if (first) {
    const ImageHeader& header = first->fate == Fate::Absent
                                    ? ImageHeader()
                                    : first->current.header;
    if (header.width > 0)
      level->getProperties()->setImageRes(
          TDimension(header.width, header.height));
  }
  level->setDirtyFlag(true);
}

// The record after the refresh: present members in source order, then the
// absent members that stay.
QJsonObject refreshedRecord(const IntakeSource& source,
                            const QJsonObject& record,
                            const std::vector<Member>& members,
                            const QJsonArray& copies) {
  QJsonArray rows;
  for (const Member& member : members)
    if (member.fate != Fate::Absent)
      rows.append(needsStaging(member)
                      ? intakeSourceRecord(source, member.current, member.copy)
                      : member.recorded);
  for (const Member& member : members)
    if (member.fate == Fate::Absent && !member.kept.isEmpty())
      rows.append(member.recorded);
  QJsonObject next = record;
  next.insert("sources", rows);
  next.insert("copies", copies);
  if (source.selection == "snapshot") next.insert("snapshot", source.snapshot);
  return next;
}

void removeOldFiles(Context& context, const TFilePath& oldPath,
                    const std::vector<TFrameId>& frames) {
  for (const TFrameId& frame : frames) {
    const QString file = oldPath.withFrame(frame).getQString();
    if (QFileInfo(file).absolutePath() == context.privateDirectory("levels"))
      QFile::remove(file);
  }
}

// ----------------------------------------------------------------- result --

QJsonObject memberRow(const Member& member) {
  return {{"name", member.fate == Fate::Absent
                       ? member.recorded.value("name").toString()
                       : member.current.name},
          {"drawing_id", drawingId(TFrameId(member.number))}};
}

QJsonObject changedRow(const Member& member) {
  QJsonObject row = memberRow(member);
  row.insert("previous_sha256", member.recorded.value("sha256"));
  row.insert("sha256", member.copy.sha256);
  row.insert("bytes", double(member.copy.bytes));
  return row;
}

QJsonObject addedRow(const Member& member) {
  QJsonObject row = memberRow(member);
  row.insert("sha256", member.copy.sha256);
  row.insert("bytes", double(member.copy.bytes));
  return row;
}

QJsonObject keptRow(const Member& member) {
  QJsonObject row = memberRow(member);
  row.insert("reason", member.kept);
  return row;
}

QJsonObject resultOf(Document& document, TXshLevel* level,
                     const IntakeSource& source,
                     const std::vector<Member>& members, bool changed) {
  QJsonArray changedRows, addedRows, removedRows, keptRows;
  for (const Member& member : members) {
    if (member.fate == Fate::Changed) changedRows.append(changedRow(member));
    if (member.fate == Fate::Added) addedRows.append(addedRow(member));
    if (member.fate != Fate::Absent) continue;
    if (member.kept.isEmpty())
      removedRows.append(memberRow(member));
    else
      keptRows.append(keptRow(member));
  }
  return {{"outcome", changed ? "refreshed" : "unchanged"},
          {"level", describeLevel(document, level, true)},
          {"source_kind", source.selection == "snapshot" ? "pureref_snapshot"
                                                          : "files"},
          {"source_directory", source.directory},
          {"members_changed", changedRows},
          {"added", addedRows},
          {"removed", removedRows},
          {"kept", keptRows},
          {"source_digest", source.digest}};
}

// ---------------------------------------------------------------- handler --

struct Target final {
  Document* document = nullptr;
  QString levelId;
  TXshSimpleLevel* level = nullptr;
  QJsonObject record;
};

Target targetOf(Context& context, const QJsonObject& params) {
  Target target;
  target.document = &getDocument(context, params);
  target.levelId  = requiredString(params, "level_id");
  TXshLevel* level = target.document->level(target.levelId);
  target.level     = level->getSimpleLevel();
  target.record    = target.document->intake.value(target.levelId);
  if (!target.level || target.record.isEmpty())
    throw Error("not_found", "The level has no intake record to refresh.",
                {{"reason", "no_intake_record"}});
  if (target.record.value("storage").toString() != "copy")
    throw Error("invalid_params",
                "Only a level that holds private copies is refreshed; a "
                "linked level reads its source directly.",
                {{"reason", "storage_link"}});
  return target;
}

QString removedPolicy(const QJsonObject& params) {
  const QString policy = requiredString(params, "removed_policy");
  if (policy != "keep" && policy != "drop")
    throw Error("invalid_params", "removed_policy is keep or drop.");
  return policy;
}

QJsonValue refresh(Context& context, const QJsonObject& params) {
  const Target target = targetOf(context, params);
  Document& document  = *target.document;
  const QString policy = removedPolicy(params);
  const QString name =
      QString::fromStdWString(document.level(target.levelId)->getName());
  const IntakeSource source = readIntakeSource(context, target.record, name);
  if (params.contains("expected_source_digest") &&
      params.value("expected_source_digest").toString() != source.digest)
    throw Error("source_changed",
                "The source changed since the preflight.",
                {{"source_digest", source.digest}});
  std::vector<Member> members = classify(source, target.record);
  PrivateDirectory staging(context.scratchDirectory() + "/intake-refresh-XXXXXX");
  if (!staging.isValid())
    throw Error("io_error", "Cannot create a private staging directory.");
  stageMembers(context, source, target.record, members, staging.path());
  const TFilePath oldPath =
      document.scene->decodeFilePath(target.level->getPath());
  const QString extension = QString::fromStdString(oldPath.getType());
  requireLevelShape(source, extension, members);
  decideAbsent(document, target.level, policy, members);
  if (!changesTheLevel(members))
    return resultOf(document, document.level(target.levelId), source, members,
                    false);
  qint64 added = 0;
  int addedCount = 0;
  for (const Member& member : members)
    if (member.fate == Fate::Added) {
      added += automationRasterBytes(member.current.header.width,
                                     member.current.header.height);
      ++addedCount;
    }
  requireAssetGrowth(*document.scene, added, addedCount, 0);
  const TFilePath path    = freshLevelPath(context, extension);
  const QJsonArray copies =
      publishFiles(members, oldPath, path, staging.path(), extension);
  const std::vector<TFrameId> oldFrames = target.level->getFids();
  applyMembers(context, target.level, path, members);
  document.intake.insert(
      target.levelId, refreshedRecord(source, target.record, members, copies));
  removeOldFiles(context, oldPath, oldFrames);
  return resultOf(document, document.level(target.levelId), source, members,
                  true);
}

}  // namespace

QJsonArray intakeRefreshOperations() {
  const QJsonObject digest{{"type", "string"},
                           {"pattern", "^[0-9a-f]{64}$"}};
  const QJsonObject policy{{"type", "string"},
                           {"enum", QJsonArray{"keep", "drop"}}};
  return {operation(
      "intake.refresh",
      "Refresh a level imported with copy storage from its source: members "
      "whose SHA-256 changed are replaced, new ones added, and members the "
      "source dropped are kept or dropped by removed_policy (a member still "
      "exposed is always kept). Every copy is staged first, then one change; "
      "an absent source is not_found and changes nothing.",
      {{"document_id", textSchema()},
       {"level_id", textSchema()},
       {"removed_policy", policy},
       {"expected_source_digest", digest}},
      {"document_id", "level_id", "removed_policy"}, true)};
}

QJsonValue executeIntakeRefresh(Context& context, const QJsonObject& params) {
  return refresh(context, params);
}

}  // namespace GroundzeroAutomation
