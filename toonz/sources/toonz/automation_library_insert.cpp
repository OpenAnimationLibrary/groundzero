#include "automation_drawing_common.h"
#include "automation_library_write.h"
#include "automation_pose.h"
#include "automation_rig.h"
#include "automation_scene_host.h"
#include "automation_subxsheet.h"
#include "automation_library_items.h"
#include "automation_shared.h"
#include "automation_shared_parse.h"

#include "toonz/libraryitems.h"
#include "toonz/poselibrary.h"
#include "toonz/toonzscene.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshlevel.h"
#include "toonz/levelset.h"
#include "toonz/tstageobjectid.h"

#include <QJsonArray>
#include <QSet>

#include <cmath>
#include <string>
#include <vector>

namespace GroundzeroAutomation {
using namespace DrawingCommon;
namespace {

constexpr qint64 PoseSetBytes = 4 * 1024 * 1024;

using Entry   = PoseLibrary::Entry;
using Entries = std::vector<Entry>;

QString poseSetName(const QJsonObject& params) {
  const QString name = requiredString(params, "name");
  if (!safeSharedName(name) || !safeSharedName(name + ".tposes"))
    throw Error("invalid_path", "Library item names follow the shared rules.",
                {{"name", name}});
  return name;
}

// The pose set file at its pinned revision, parsed in the helper (R-PARSE).
struct PoseSetSource final {
  QString path, revision;
  QJsonObject parsed;
};

PoseSetSource readPinnedPoseSet(Context& context, const QJsonObject& params) {
  const QString name = poseSetName(params);
  const QString root = sharedRootPath(context, "library");
  PoseSetSource source;
  source.path           = "poses/" + name + ".tposes";
  const SharedFile file = readSharedFile(
      resolveSharedPath(root, {"poses", name + ".tposes"}), PoseSetBytes);
  source.revision = file.revision;
  if (file.revision != requiredString(params, "expected_file_revision"))
    throw Error("revision_conflict", "The pose set file changed.",
                {{"scope", "shared_file"},
                 {"path", source.path},
                 {"file_revision", file.revision}});
  source.parsed = parseSharedFile(context, "pose_set_entries", file.bytes,
                                  "invalid_library_item");
  return source;
}

Entries entriesOf(const QJsonArray& rows) {
  Entries entries;
  for (const QJsonValue& value : rows) {
    const QJsonObject row = value.toObject();
    if (!row.value("value").isDouble())
      throw Error("invalid_library_item",
                  "A pose set entry has no finite value.",
                  {{"reason", "non_finite_value"}});
    const TStageObjectId object =
        toStageObjectId(row.value("object").toString().toStdString());
    requireAutomationPoseTarget(object);
    entries.emplace_back(object, row.value("channel").toString().toStdString(),
                         row.value("value").toDouble());
  }
  return entries;
}

struct Incoming final {
  Entries base;
  std::vector<PoseLibrary::Pose> poses;
  int thumbnails = 0;
};

// Worker poses carry no thumbnail (w6-rigs RA-13): they are dropped and
// counted.
Incoming incomingPoses(const QJsonObject& parsed) {
  Incoming incoming;
  incoming.base = entriesOf(parsed.value("base").toArray());
  for (const QJsonValue& value : parsed.value("poses").toArray()) {
    const QJsonObject row = value.toObject();
    PoseLibrary::Pose pose;
    pose.m_name    = row.value("name").toString();
    pose.m_entries = entriesOf(row.value("entries").toArray());
    if (row.value("has_thumbnail").toBool()) ++incoming.thumbnails;
    incoming.poses.push_back(pose);
  }
  if (incoming.poses.empty())
    throw Error("invalid_library_item", "The pose set has no poses.",
                {{"reason", "empty_pose_set"}});
  return incoming;
}

struct Merge final {
  std::vector<PoseLibrary::Pose> poses;
  QJsonArray added, replaced, kept;
};

// LibraryItems::pairByName and mergeByName, as the editor's Load Pose Set:
// the k-th incoming pose named N pairs with the k-th scene pose named N.
Merge mergedPoses(const PoseLibrary& library, const Incoming& incoming,
                  const QString& policy) {
  std::vector<PoseLibrary::Pose> existing;
  std::vector<std::wstring> existingNames, incomingNames;
  for (int index = 0; index < library.getPoseCount(); ++index) {
    existing.push_back(library.getPose(index));
    existingNames.push_back(library.getPose(index).m_name.toStdWString());
  }
  for (const PoseLibrary::Pose& pose : incoming.poses)
    incomingNames.push_back(pose.m_name.toStdWString());
  const std::vector<int> pairs =
      LibraryItems::pairByName(existingNames, incomingNames);
  Merge merge;
  for (std::size_t index = 0; index < pairs.size(); ++index) {
    const QString name = incoming.poses[index].m_name;
    if (pairs[index] < 0)
      merge.added.append(name);
    else if (policy == "replace_same_name")
      merge.replaced.append(name);
    else
      merge.kept.append(name);
  }
  if (policy == "refuse" && LibraryItems::countPaired(pairs) > 0)
    throw Error("name_conflict",
                "Poses of the set have the names of scene poses; pass "
                "collision_policy replace_same_name or skip_existing.",
                {{"names", merge.kept}});
  merge.poses = LibraryItems::mergeByName(existing, incoming.poses, pairs,
                                          policy == "replace_same_name");
  return merge;
}

bool samePoses(const PoseLibrary& library,
               const std::vector<PoseLibrary::Pose>& poses) {
  if (library.getPoseCount() != int(poses.size())) return false;
  for (int index = 0; index < library.getPoseCount(); ++index) {
    const PoseLibrary::Pose& left  = library.getPose(index);
    const PoseLibrary::Pose& right = poses[index];
    if (left.m_name != right.m_name ||
        left.m_entries.size() != right.m_entries.size())
      return false;
    for (std::size_t entry = 0; entry < left.m_entries.size(); ++entry)
      if (left.m_entries[entry].m_objectId !=
              right.m_entries[entry].m_objectId ||
          left.m_entries[entry].m_channel != right.m_entries[entry].m_channel ||
          left.m_entries[entry].m_value != right.m_entries[entry].m_value)
        return false;
  }
  return true;
}

// library.pose_set.load (decision 1 of the W7 file map, AM-W7L-15): merge a
// Library pose set into the document's pose library with R7's collision
// vocabulary; the result is admitted like any pose library (RA-13) or the
// document is left as it was.
QJsonObject loadPoseSet(Context& context, const QJsonObject& params) {
  Document& document         = automationRigDocument(context, params);
  const PoseSetSource source = readPinnedPoseSet(context, params);
  const Incoming incoming    = incomingPoses(source.parsed);
  PoseLibrary& library       = *document.scene->getPoseLibrary();
  const QString policy       = requiredString(params, "collision_policy");
  const Merge merge          = mergedPoses(library, incoming, policy);
  Entries base               = library.getBase();
  QString baseOutcome        = "kept_scene_base";
  if (base.empty()) {
    if (requiredString(params, "base_policy") != "adopt_when_missing")
      throw Error("invalid_params",
                  "The document has no base pose; pass base_policy "
                  "adopt_when_missing to take the set's base.",
                  {{"reason", "base_required"}});
    base        = incoming.base;
    baseOutcome = "adopted_set_base";
  }
  QJsonObject result{
      {"source", QJsonObject{{"root", "library"},
                             {"path", source.path},
                             {"file_revision", source.revision}}},
      {"added", merge.added},
      {"replaced", merge.replaced},
      {"kept", merge.kept},
      {"base", baseOutcome},
      {"base_differs",
       !incoming.base.empty() && baseOutcome == "kept_scene_base"},
      {"thumbnails_dropped", incoming.thumbnails}};
  if (baseOutcome == "kept_scene_base" && samePoses(library, merge.poses)) {
    result.insert("changed", false);
    return result;
  }
  PoseLibrary next;
  next.setBase(base);
  for (const PoseLibrary::Pose& pose : merge.poses) next.addPose(pose);
  const PoseLibrary previous = library;
  library                    = next;
  try {
    validateAutomationPoses(*document.scene);
  } catch (...) {
    library = previous;
    throw;
  }
  context.markMutationStarted();
  result.insert("changed", true);
  result.insert("pose_count", library.getPoseCount());
  return result;
}

QJsonObject poseLoadOperation() {
  return operation(
      "library.pose_set.load",
      "Merge a Library pose set into the document's pose library. Poses pair "
      "by name as the editor's Load Pose Set does; collision_policy refuse, "
      "replace_same_name or skip_existing and base_policy decide; the set is "
      "read at expected_file_revision and parsed in a helper.",
      {{"document_id",
        QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 128}}},
       {"name", QJsonObject{{"type", "string"},
                            {"minLength", 1},
                            {"maxLength", 112},
                            {"pattern", "^" + sharedSegmentPattern() + "$"}}},
       {"expected_file_revision", sharedRevisionSchema("sha256")},
       {"collision_policy",
        choice({"refuse", "replace_same_name", "skip_existing"})},
       {"base_policy", choice({"keep_scene_base", "adopt_when_missing"})}},
      {"document_id", "name", "expected_file_revision", "collision_policy",
       "base_policy"},
      true);
}

// ---------------------------------------------------------------------------
// library.insert (AM-W7L-10, AM-W7L-12)

// The Library origin an editable document carries from its import of
// scene.open_read_only library_item.
QJsonObject libraryOriginOf(Document& source) {
  const QJsonObject origin = source.provenance.value("source")
                                 .toObject()
                                 .value("library_origin")
                                 .toObject();
  if (origin.isEmpty())
    throw Error("invalid_params",
                "source_document_id names a document that was not imported "
                "from a Library item (scene.open_read_only library_item, then "
                "scene.import_editable).",
                {{"reason", "no_library_origin"}});
  return origin;
}

TXshLevel::LibraryProvenance provenanceOf(
    const QJsonObject& origin,
    TXshLevel::LibraryProvenance::Relationship relationship) {
  TXshLevel::LibraryProvenance provenance;
  provenance.itemId   = origin.value("item_id").toString();
  provenance.itemPath = "templates/" + origin.value("name").toString() + ".tnz";
  provenance.kind     = origin.value("kind").toString();
  provenance.revision = origin.value("revision").toInt();
  provenance.relationship = relationship;
  return provenance;
}

// Snapshot origin on the inserted definition, LocalCopy on its levels.
void recordOrigin(Document& document, const QJsonObject& result,
                  const QJsonObject& origin) {
  TLevelSet* cast = document.scene->getLevelSet();
  const QString definition =
      result.value("definition").toObject().value("name").toString();
  if (TXshLevel* level = cast->getLevel(definition.toStdWString()))
    level->setLibraryProvenance(
        provenanceOf(origin, TXshLevel::LibraryProvenance::Snapshot));
  for (const QJsonValue& value : result.value("level_map").toArray())
    if (TXshLevel* level =
            document.level(value.toObject().value("level_id").toString()))
      level->setLibraryProvenance(
          provenanceOf(origin, TXshLevel::LibraryProvenance::LocalCopy));
}

// The item's revision in the Library now: informative, since the inserted
// content is the pinned snapshot.
QJsonValue currentItemRevision(Context& context, const QJsonObject& origin) {
  try {
    const QJsonObject inspected = inspectLibraryItem(
        context, {{"kind", "template"}, {"name", origin.value("name")}});
    const QJsonObject identity = inspected.value("identity").toObject();
    return identity.value("item_id") == origin.value("item_id")
               ? identity.value("revision")
               : QJsonValue();
  } catch (const Error&) {
    return QJsonValue();
  }
}

QJsonObject insertItem(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  Document& source =
      context.document(requiredString(params, "source_document_id"));
  if (document.readOnly || source.readOnly)
    throw Error("unsupported_target",
                "Both documents must be editable; import a read-only Library "
                "item with scene.import_editable first.",
                {{"reason", "read_only_document"}});
  if (&document == &source)
    throw Error("invalid_params", "A document cannot insert itself.");
  if (requiredString(params, "source_revision") != source.revisionText())
    throw Error("revision_conflict", "The source document changed.",
                {{"scope", "source"}, {"revision", source.revisionText()}});
  const QJsonObject origin = libraryOriginOf(source);
  const QString name       = requiredString(params, "name");
  if (document.scene->getLevelSet()->getLevel(name.toStdWString()))
    throw Error("name_conflict", "A level of this document has that name.",
                {{"name", name}});
  const QJsonArray path = params.value("sheet_path").toArray();
  TXsheet* parent       = resolveSheetPath(document, path);
  const QJsonObject insert{
      {"name", name},
      {"parent_sheet_path", path},
      {"column_position", params.value("column_index")},
      {"start_row", params.value("start_frame")},
      {"source",
       QJsonObject{{"camera", params.value("camera")},
                   {"level_collision", params.value("level_collision")}}}};
  QJsonObject result =
      createFromDocument(context, document, insert, parent, source);
  recordOrigin(document, result, origin);
  // The definition's record names the origin just recorded.
  if (TXshLevel* level = document.level(
          result.value("definition").toObject().value("level_id").toString()))
    if (TXshChildLevel* definition = level->getChildLevel())
      result.insert("definition", definitionRecord(document, definition));
  result.insert("library_origin", origin);
  result.insert("copied_file_residues", QJsonArray());
  result.insert("item_current_revision", currentItemRevision(context, origin));
  return result;
}

QJsonObject insertOperation() {
  const QJsonObject id{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  return operation(
      "library.insert",
      "Insert an imported Library template as a new sub-xsheet. The source "
      "is the editable document scene.import_editable made from "
      "scene.open_read_only library_item; its levels are copied under new "
      "ids and the instance placed at column_index and start_frame.",
      {{"document_id", id},
       {"source_document_id", id},
       {"source_revision",
        QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 20}}},
       {"name", boundedNameSchema(256, true)},
       {"sheet_path", sheetPathSchema()},
       {"column_index",
        QJsonObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 4095}}},
       {"start_frame",
        QJsonObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 999999}}},
       {"camera", choice({"keep_source", "match_parent"})},
       {"level_collision", choice({"rename", "reject"})}},
      {"document_id", "source_document_id", "source_revision", "name",
       "column_index", "start_frame", "camera", "level_collision"},
      true);
}

}  // namespace

QJsonArray libraryInsertOperations() {
  return {insertOperation(), poseLoadOperation()};
}

QJsonValue executeLibraryInsert(Context& context, const QString& method,
                                const QJsonObject& params) {
  if (method == "library.insert") return insertItem(context, params);
  if (method == "library.pose_set.load") return loadPoseSet(context, params);
  throw Error("method_not_found", "The Library operation is not available.");
}

}  // namespace GroundzeroAutomation
