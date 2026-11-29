#include "automation.h"
#include "automation_cast.h"
#include "automation_jobs.h"
#include "automation_level_lifecycle.h"

#include "tlevel_io.h"
#include "tpalette.h"
#include "toonz/castcompatibility.h"
#include "toonz/levelproperties.h"
#include "toonz/levelset.h"
#include "toonz/sceneproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTimer>

#include <map>
#include <memory>
#ifdef BUILD_UI_PORT_TESTS
#include <chrono>
#include <thread>
#endif

namespace GroundzeroAutomation {
namespace {

constexpr int DefaultDeadlineMs = 120000;
constexpr int PageRows          = 256;
constexpr int MaxTags           = 32;

// ------------------------------------------------- level serialization --

// The drawing levels a duplicate search reads: the ones the native writer
// writes. Sound and sub-xsheet levels are never candidates.
bool serializable(TXshLevel* level) {
  TXshSimpleLevel* simple = level->getSimpleLevel();
  const int type          = simple ? simple->getType() : NO_XSHLEVEL;
  return type == PLI_XSHLEVEL || type == TZP_XSHLEVEL || type == OVL_XSHLEVEL;
}

QString extensionOf(TXshSimpleLevel& level) {
  if (level.getType() == PLI_XSHLEVEL) return "pli";
  if (level.getType() == TZP_XSHLEVEL) return "tlv";
  return "png";
}

// Write every drawing of the level with the native level writer into
// `directory`, as a package save does, and return the SHA-256 of the files it
// wrote in name order (names relative to the directory).
QString serializedDigest(TXshSimpleLevel& level, const QString& directory) {
  const QString name = "level." + extensionOf(level);
  TLevelWriterP writer(
      TFilePath(QDir(directory).filePath(name).toStdWString()));
  if (!writer)
    throw Error("native_error", "The native level writer is unavailable.");
  TPaletteP palette;
  if (level.getPalette()) {
    palette = level.getPalette()->clone();
    writer->setPalette(palette.getPointer());
  }
  writer->setFrameRate(24);
  for (const TFrameId& frame : level.getFids()) {
    const TImageP source = level.getFrame(frame, false);
    if (!source)
      throw Error("native_error", "A drawing cannot be read for comparison.");
    const TImageP image(source->cloneImage());
    if (palette) image->setPalette(palette.getPointer());
    const TImageWriterP frameWriter = writer->getFrameWriter(frame);
    if (!frameWriter)
      throw Error("native_error", "A native frame writer is unavailable.");
    frameWriter->save(image);
  }
  writer->finalize();
  writer = TLevelWriterP();
  QStringList files;
  QDirIterator entries(directory, QDir::Files);
  while (entries.hasNext())
    files.append(QDir(directory).relativeFilePath(entries.next()));
  files.sort();
  QCryptographicHash hash(QCryptographicHash::Sha256);
  for (const QString& file : files) {
    QFile input(QDir(directory).filePath(file));
    if (!input.open(QIODevice::ReadOnly))
      throw Error("io_error", "A serialized drawing cannot be read back.");
    hash.addData(file.toUtf8() + '\n');
    hash.addData(input.readAll());
  }
  return QString::fromLatin1(hash.result().toHex());
}

// What makes two levels incompatible, as the parts of the native rule.
QJsonArray differences(TXshSimpleLevel& a, TXshSimpleLevel& b) {
  QJsonArray found;
  if (a.getType() != b.getType()) found.append("type");
  if (a.getFids() != b.getFids()) found.append("drawing_ids");
  if (a.getProperties()->options() != b.getProperties()->options())
    found.append("options");
  if (a.getDpi() != b.getDpi()) found.append("dpi");
  if (a.getResolution() != b.getResolution()) found.append("resolution");
  if (a.is16BitChannelLevel() != b.is16BitChannelLevel() ||
      a.isFloatChannelLevel() != b.isFloatChannelLevel())
    found.append("depth");
  if (bool(a.getPalette()) != bool(b.getPalette()) ||
      (a.getPalette() &&
       a.getPalette()->getGlobalName() != b.getPalette()->getGlobalName()))
    found.append("palette");
  if (found.isEmpty() && CastCompatibility::nativeMetadata(&a) !=
                             CastCompatibility::nativeMetadata(&b))
    found.append("metadata");
  return found;
}

// ------------------------------------------------------------ the job --

struct Row final {
  QString levelId;
  QString first;
  QString second;
  bool stable = false;
};

enum class State { Running, Completed, Failed, Canceled, Deadline };

class DuplicatesJob final : public Job,
                            public std::enable_shared_from_this<DuplicatesJob> {
public:
  Context* context = nullptr;
  JobCommon common;
  QStringList levelIds;
  int deadlineMs = DefaultDeadlineMs;
  State state    = State::Running;
  std::vector<Row> rows;
  QJsonArray results;
  std::atomic<qint64> interruptMs{-1};

  QString id() const override { return common.id; }
  JobLane lane() const override { return JobLane::Analysis; }
  QString documentId() const override { return common.documentId; }
  bool terminal() const override { return state != State::Running; }
  qint64 reservedBytes() const override { return 0; }
  QJsonObject record() const override;
  QJsonValue result(Context& owner, const QJsonObject& params) override;
  void cancel() override {
    if (common.cancelRequested) return;
    const qint64 asked     = interruptMs.load();
    common.cancelRequested = true;
    common.cancelMs        = asked >= 0 ? asked : now();
  }
  void interrupt(qint64 requestedMs) override {
    qint64 unset = -1;
    interruptMs.compare_exchange_strong(unset, requestedMs);
  }
  qint64 now() const { return jobRegistry(*context).elapsedMs(); }
  void schedule() {
    QTimer::singleShot(0, QCoreApplication::instance(),
                       [self = shared_from_this()] {
                         const bool more = self->step();
                         jobRegistry(*self->context).publish();
                         if (more) self->schedule();
                       });
  }
  bool step();
  QString statusText() const;
  // The finished rows, which the plan and consolidation read.
  const QJsonArray& resultRows() const { return results; }
  bool completed() const { return state == State::Completed; }

private:
  void finish(State end) {
    state          = end;
    common.endedMs = now();
  }
  void fail(const QString& code, const QString& message) {
    common.failure = QJsonObject{
        {"code", code}, {"phase", "analyze"}, {"message", message.left(2048)}};
    rows.clear();
    finish(State::Failed);
  }
  void analyze(Document& document);
  void group(Document& document);
};

QString DuplicatesJob::statusText() const {
  switch (state) {
  case State::Completed:
    return "completed";
  case State::Failed:
    return "failed";
  case State::Canceled:
    return "canceled";
  case State::Deadline:
    return "deadline_exceeded";
  case State::Running:
    break;
  }
  return common.cancelRequested ? "cancellation_requested" : "running";
}

QJsonObject DuplicatesJob::record() const {
  const QJsonObject limits{{"deadline_ms", deadlineMs},
                           {"storage_reserved_bytes", 0},
                           {"cancel_grace_ms", CancelGraceMs}};
  const QJsonObject progress{{"unit", "records"},
                             {"done", int(rows.size())},
                             {"total", int(levelIds.size())}};
  const QJsonObject outputs{{"directory", QJsonValue()},
                            {"artifact_count", 0},
                            {"result_rows", results.size()}};
  QJsonObject result = commonRecord(*context, common, statusText(), terminal(),
                                    limits, progress, outputs);
  int groups         = 0;
  for (const QJsonValue& row : results)
    groups = std::max(groups, row.toObject().value("group").toInt(-1) + 1);
  result.insert(
      "duplicates",
      QJsonObject{{"levels_done", int(rows.size())},
                  {"levels_total", levelIds.size()},
                  {"groups", completed() ? QJsonValue(groups) : QJsonValue()}});
  return result;
}

// One level per step: written twice into a private scratch folder, hashed,
// and the folder removed.
void DuplicatesJob::analyze(Document& document) {
  TXshLevel* level        = document.level(levelIds[int(rows.size())]);
  TXshSimpleLevel* simple = level->getSimpleLevel();
  Row row{levelIds[int(rows.size())], {}, {}, false};
  for (QString* digest : {&row.first, &row.second}) {
    QTemporaryDir scratch(
        QDir(context->scratchDirectory()).filePath("castdupXXXXXX"));
    if (!scratch.isValid())
      throw Error("io_error", "A private comparison folder cannot be made.");
    *digest = serializedDigest(*simple, scratch.path());
  }
#ifdef BUILD_UI_PORT_TESTS
  // Test-only write fault (--test-write-fault, parsed only in test builds):
  // the level's second serialization differs.
  if (context->writeFaultArmed("cast:digest_moving")) row.second += "-moving";
#endif
  row.stable = row.first == row.second;
  rows.push_back(row);
}

// Equal stable digests form a group, numbered in level order; each member is
// compared with the group's first by the native rule.
void DuplicatesJob::group(Document& document) {
  std::map<QString, int> groups;
  std::map<QString, int> counts;
  for (const Row& row : rows)
    if (row.stable) ++counts[row.first];
  std::map<QString, QString> firsts;
  for (const Row& row : rows) {
    QJsonValue number, compatible;
    QJsonArray found;
    if (row.stable && counts[row.first] > 1) {
      if (!groups.count(row.first)) {
        const int next    = int(groups.size());
        groups[row.first] = next;
        firsts[row.first] = row.levelId;
      }
      number = groups[row.first];
      TXshSimpleLevel* first =
          document.level(firsts[row.first])->getSimpleLevel();
      TXshSimpleLevel* level = document.level(row.levelId)->getSimpleLevel();
      found                  = differences(*first, *level);
      compatible =
          found.isEmpty() && CastCompatibility::compatible(first, level);
    }
    results.append(QJsonObject{
        {"level_id", row.levelId},
        {"content_sha256", row.stable ? QJsonValue(row.first) : QJsonValue()},
        {"digest_stable", row.stable},
        {"group", number},
        {"compatible_with_group_first", compatible},
        {"differences", found}});
  }
}

bool DuplicatesJob::step() {
  if (terminal()) return false;
  try {
    if (common.startedMs < 0) common.startedMs = now();
    if (common.cancelRequested) {
      finish(State::Canceled);
      return false;
    }
#ifdef BUILD_UI_PORT_TESTS
    // Test-only (--test-write-fault cast:duplicates_hold): the search waits,
    // 5 ms a step, until it is canceled.
    if (context->writeFaultArmed("cast:duplicates_hold")) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      return true;
    }
#endif
    if (now() - common.startedMs > deadlineMs) {
      finish(State::Deadline);
      return false;
    }
    Document& document = context->document(common.documentId);
    if (document.revisionText() != common.revision)
      throw Error("revision_changed",
                  "The document changed after the duplicate search began.",
                  {{"revision", document.revisionText()}});
    if (int(rows.size()) < levelIds.size()) {
      analyze(document);
      return true;
    }
    group(document);
    finish(State::Completed);
  } catch (const Error& error) {
    fail(error.code, error.message);
  } catch (const std::exception& error) {
    fail("native_error", QString::fromUtf8(error.what()));
  }
  return false;
}

QJsonValue DuplicatesJob::result(Context&, const QJsonObject& params) {
  if (!completed())
    throw Error("result_unavailable",
                state == State::Running
                    ? "The job has not finished; poll job.status."
                    : "The job did not complete and has no rows.",
                {{"status", statusText()}});
  const int offset = integerParam(params, "offset", 0, 65536, 0);
  const int limit  = integerParam(params, "limit", 1, PageRows, 64);
  QJsonArray page;
  for (int index = offset; index < results.size() && page.size() < limit;
       ++index)
    page.append(results.at(index));
  const int end = offset + page.size();
  int groups    = 0;
  for (const QJsonValue& row : results)
    groups = std::max(groups, row.toObject().value("group").toInt(-1) + 1);
  return QJsonObject{
      {"job_id", common.id},
      {"kind", common.kind},
      {"status", statusText()},
      {"complete", true},
      {"reasons", QJsonArray()},
      {"rows", page},
      {"total_rows", results.size()},
      {"offset", offset},
      {"next_offset", end < results.size() ? QJsonValue(end) : QJsonValue()},
      {"source_revision", common.revision},
      {"duplicates", QJsonObject{{"groups", groups},
                                 {"levels", levelIds.size()},
                                 {"candidates_only", true}}}};
}

QStringList searchedLevels(Document& document, const QJsonObject& params) {
  QStringList ids;
  if (params.contains("level_ids")) {
    for (TXshLevel* level : CastShared::requestedLevels(
             document, params.value("level_ids").toArray())) {
      if (!serializable(level))
        throw Error("unsupported_level",
                    "Only vector, Toonz raster and raster levels are "
                    "compared.",
                    {{"level_id", document.idForLevel(level)}});
      ids.append(document.idForLevel(level));
    }
    return ids;
  }
  for (TXshLevel* level : CastShared::castLevels(*document.scene))
    if (serializable(level)) ids.append(document.idForLevel(level));
  if (ids.size() > CastShared::MaxLevels)
    throw Error("resource_limit",
                "The cast has more than 256 drawing levels; name up to 256 in "
                "level_ids.",
                {{"limit", "levels"}, {"maximum", CastShared::MaxLevels}});
  return ids;
}

QJsonValue submitDuplicates(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  const QStringList ids = searchedLevels(document, params);
  JobRegistry& registry = jobRegistry(context);
  registry.admitAnalysis({}, 0);
  auto job      = std::make_shared<DuplicatesJob>();
  job->context  = &context;
  job->levelIds = ids;
  job->deadlineMs =
      integerParam(params, "deadline_ms", 1000, 600000, DefaultDeadlineMs);
  job->common.id          = registry.newJobId();
  job->common.kind        = "cast_duplicates";
  job->common.lane        = JobLane::Analysis;
  job->common.documentId  = document.id;
  job->common.revision    = document.revisionText();
  job->common.request     = params;
  job->common.submittedMs = registry.elapsedMs();
  context.markMutationStarted();
  registry.add(job);
  job->schedule();
  return job->record();
}

// ---------------------------------------------------------- the plan --

std::shared_ptr<DuplicatesJob> duplicatesJob(Context& context,
                                             Document& document,
                                             const QString& id) {
  const auto job = std::dynamic_pointer_cast<DuplicatesJob>(
      retainedJobForResult(context, id));
  if (!job)
    throw Error("invalid_params", "The job is not a cast_duplicates job.",
                {{"job_id", id}, {"reason", "not_duplicates_job"}});
  if (job->common.documentId != document.id)
    throw Error("invalid_params", "The job searched another document.",
                {{"job_id", id}, {"reason", "other_document"}});
  if (!job->completed())
    throw Error("result_unavailable", "The duplicate search has not completed.",
                {{"job_id", id}, {"status", job->statusText()}});
  if (job->common.revision != document.revisionText())
    throw Error("revision_conflict",
                "The document changed after the duplicate search; submit it "
                "again.",
                {{"scope", "job"},
                 {"job_revision", job->common.revision},
                 {"revision", document.revisionText()}});
  return job;
}

QJsonObject rowOf(const DuplicatesJob& job, const QString& level) {
  for (const QJsonValue& row : job.resultRows())
    if (row.toObject().value("level_id") == level) return row.toObject();
  return {};
}

struct Plan final {
  TXshSimpleLevel* survivor = nullptr;
  QList<TXshLevel*> duplicates;
  QJsonArray blockers;
  QStringList tags;
  QList<TSceneProperties::CastCollection> collections;
  std::vector<LevelUsage> usages;
  qint64 cells = 0;
  int columns  = 0;
  int remapped = 0;
  QString digest;
};

void block(Plan& plan, Document& document, TXshLevel* level,
           const QString& reason, const QString& detail) {
  if (plan.blockers.size() == 256) return;
  plan.blockers.append(QJsonObject{{"level_id", document.idForLevel(level)},
                                   {"reason", reason},
                                   {"detail", detail}});
}

bool referenceOnly(const LevelUsage& usage) {
  if (usage.columns.empty()) return false;
  for (const LevelUsageColumn& column : usage.columns) {
    TXshColumn* native = column.sheet->getColumn(column.index);
    if (native->isPreviewVisible() || !native->isCamstandVisible())
      return false;
  }
  return true;
}

void checkDuplicate(Plan& plan, Document& document, const DuplicatesJob& job,
                    TXshLevel* level) {
  const QJsonObject survivor = rowOf(job, document.idForLevel(plan.survivor));
  const QJsonObject row      = rowOf(job, document.idForLevel(level));
  if (row.isEmpty() || survivor.isEmpty())
    return block(plan, document, level, "not_identical",
                 "The duplicate search did not read this level.");
  if (!row.value("digest_stable").toBool() ||
      !survivor.value("digest_stable").toBool())
    return block(plan, document, level, "digest_unstable",
                 "Two native serializations of the level differ.");
  if (row.value("content_sha256") != survivor.value("content_sha256"))
    return block(plan, document, level, "not_identical",
                 "The level's content differs from the survivor's.");
  if (!CastCompatibility::compatible(plan.survivor, level))
    block(plan, document, level, "incompatible",
          "The native rule finds the levels not interchangeable.");
  if (level->getCastId() == plan.survivor->getCastId())
    block(plan, document, level, "ambiguous_identity",
          "The level shares the survivor's cast identity.");
}

void checkUsage(Plan& plan, Document& document, TXshLevel* level) {
  LevelUsage usage = scanLevelUsage(document, level);
  if (!usage.complete)
    block(plan, document, level, "inventory_incomplete", usage.reason);
  if (usage.locked())
    block(plan, document, level, "locked_column",
          "A column that exposes the level is locked.");
  if (referenceOnly(usage))
    block(plan, document, level, "reference_column",
          "The level is shown only in reference columns.");
  plan.cells += usage.cells;
  plan.columns += int(usage.columns.size());
  plan.usages.push_back(std::move(usage));
}

QStringList mergedTags(const Plan& plan) {
  QStringList tags = plan.survivor->getCastTags();
  for (TXshLevel* level : plan.duplicates)
    for (const QString& tag : level->getCastTags())
      if (!tags.contains(tag, Qt::CaseInsensitive)) tags.append(tag);
  return tags;
}

QList<TSceneProperties::CastCollection> remappedCollections(Plan& plan,
                                                            ToonzScene& scene) {
  QStringList removed;
  for (TXshLevel* level : plan.duplicates) removed.append(level->getCastId());
  auto collections = scene.getProperties()->getCastCollections();
  for (auto& collection : collections) {
    QStringList members;
    bool changed = false;
    for (const QString& member : collection.members) {
      const QString kept =
          removed.contains(member) ? plan.survivor->getCastId() : member;
      changed = changed || kept != member;
      if (!members.contains(kept)) members.append(kept);
    }
    if (changed) ++plan.remapped;
    collection.members = members;
  }
  return collections;
}

QString planDigest(Document& document, const Plan& plan, const QString& job) {
  QJsonArray levels;
  for (TXshLevel* level : plan.duplicates)
    levels.append(QJsonArray{document.idForLevel(level),
                             automationRemovalDigest(document, level)});
  const QJsonArray state{job, document.idForLevel(plan.survivor),
                         automationRemovalDigest(document, plan.survivor),
                         levels};
  return QString::fromLatin1(
      QCryptographicHash::hash(
          QJsonDocument(state).toJson(QJsonDocument::Compact),
          QCryptographicHash::Sha256)
          .toHex());
}

Plan makePlan(Context& context, Document& document, const QJsonObject& params) {
  const QString jobId = requiredString(params, "job_id");
  const auto job      = duplicatesJob(context, document, jobId);
  Plan plan;
  TXshLevel* survivor =
      document.level(requiredString(params, "survivor_level_id"));
  plan.survivor = survivor->getSimpleLevel();
  if (!plan.survivor || !serializable(survivor))
    throw Error("unsupported_level", "The survivor is not a drawing level.",
                {{"level_id", params.value("survivor_level_id")}});
  plan.duplicates = CastShared::requestedLevels(
      document, params.value("duplicate_level_ids").toArray());
  if (plan.duplicates.contains(survivor))
    throw Error("invalid_params", "The survivor cannot also be a duplicate.",
                {{"reason", "survivor_listed"}});
  for (TXshLevel* level : plan.duplicates) {
    checkDuplicate(plan, document, *job, level);
    checkUsage(plan, document, level);
  }
  plan.tags = mergedTags(plan);
  if (plan.tags.size() > MaxTags)
    block(plan, document, survivor, "tag_limit",
          "The merged tags pass 32; remove some first.");
  plan.collections = remappedCollections(plan, *document.scene);
  if (plan.blockers.isEmpty()) plan.digest = planDigest(document, plan, jobId);
  return plan;
}

QJsonObject effectsJson(const Plan& plan) {
  return {{"cells_rewritten", double(plan.cells)},
          {"collections_remapped", plan.remapped},
          {"columns", plan.columns},
          {"levels_removed", plan.duplicates.size()},
          {"tags_after", QJsonArray::fromStringList(plan.tags)}};
}

Document& readDocument(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error(
        "stale_revision", "Refresh scene.summary before planning.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
  return document;
}

QJsonValue consolidationPlan(Context& context, const QJsonObject& params) {
  Document& document = readDocument(context, params);
  const Plan plan    = makePlan(context, document, params);
  return QJsonObject{
      {"document_id", document.id},
      {"source_revision", document.revisionText()},
      {"admissible", plan.blockers.isEmpty()},
      {"blockers", plan.blockers},
      {"effects", effectsJson(plan)},
      {"plan_digest",
       plan.digest.isEmpty() ? QJsonValue() : QJsonValue(plan.digest)},
      {"consumers", CastShared::consumers(document)}};
}

// ------------------------------------------------------- consolidation --

QJsonObject previousState(Document& document, const Plan& plan) {
  QJsonArray duplicates, collections;
  for (TXshLevel* level : plan.duplicates)
    duplicates.append(QJsonObject{
        {"level_id", document.idForLevel(level)},
        {"name", QString::fromStdWString(level->getName())},
        {"native_cast_id", level->getCastId()},
        {"folder_id", automationCastFolderId(document, level)},
        {"tags", QJsonArray::fromStringList(level->getCastTags())}});
  for (const auto& collection :
       document.scene->getProperties()->getCastCollections())
    collections.append(CastShared::collectionJson(
        document, collection.id, collection.name, collection.members));
  return {{"survivor_tags",
           QJsonArray::fromStringList(plan.survivor->getCastTags())},
          {"duplicates", duplicates},
          {"collections", collections}};
}

void removeDuplicate(Document& document, TXshLevel* level) {
  for (auto entry = document.levels.begin(); entry != document.levels.end();) {
    if (entry.value() == level)
      entry = document.levels.erase(entry);
    else
      ++entry;
  }
  TLevelSet* cast = document.scene->getLevelSet();
  cast->removeLevel(level);
  for (TXshLevel* other : CastShared::castLevels(*document.scene))
    if (other == level)
      throw Error("native_error", "The native cast kept a duplicate.");
}

QJsonValue consolidate(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  Plan plan          = makePlan(context, document, params);
  if (!plan.blockers.isEmpty())
    throw Error("unsupported_target",
                "The consolidation plan has blockers; read "
                "cast.consolidation.plan.",
                {{"blockers", plan.blockers}});
  if (plan.digest != params.value("plan_digest").toString())
    throw Error("revision_conflict",
                "The plan changed since cast.consolidation.plan; plan again.",
                {{"scope", "plan"}, {"plan_digest", plan.digest}});
  const QJsonObject previous = previousState(document, plan);
  QJsonArray removed;
  for (TXshLevel* level : plan.duplicates)
    removed.append(document.idForLevel(level));
  context.markMutationStarted();
  qint64 rewritten = 0;
  for (const LevelUsage& usage : plan.usages)
    rewritten += rewriteLevelUsage(usage, plan.survivor);
  plan.survivor->setCastTags(plan.tags);
  document.scene->getProperties()->setCastCollections(plan.collections);
  if (plan.survivor->getCastTags() != plan.tags ||
      document.scene->getProperties()->getCastCollections() != plan.collections)
    throw Error("native_error",
                "The native tags or collections differ from the plan.");
  for (TXshLevel* level : plan.duplicates) removeDuplicate(document, level);
  QJsonObject effects = effectsJson(plan);
  effects.insert("cells_rewritten", double(rewritten));
  return QJsonObject{{"changed", true},
                     {"removed_level_ids", removed},
                     {"effects", effects},
                     {"previous", previous},
                     {"consumers", CastShared::consumers(document)}};
}

// ------------------------------------------------------------ catalog --

QJsonObject handleSchema(int maximum = 128) {
  return {{"type", "string"},
          {"minLength", 1},
          {"maxLength", maximum},
          {"pattern", "^[A-Za-z0-9_-]+$"}};
}

QJsonObject idsSchema(int maximum) {
  return {{"type", "array"},
          {"minItems", 1},
          {"maxItems", maximum},
          {"items", handleSchema()}};
}

QJsonObject castTool(const QString& name, const QString& description,
                     QJsonObject fields, QJsonArray required, bool writes) {
  fields.insert("document_id", handleSchema());
  fields.insert("expected_revision",
                QJsonObject{{"type", "string"},
                            {"minLength", 1},
                            {"maxLength", 20},
                            {"pattern", "^(0|[1-9][0-9]*)$"}});
  required.prepend("document_id");
  required.append("expected_revision");
  if (writes) {
    fields.insert(
        "operation_id",
        QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 128}});
    required.append("operation_id");
  }
  return operation(name, description, fields, required, writes);
}

QJsonObject planFields() {
  return {{"job_id", handleSchema(JobIdMaximumSize)},
          {"survivor_level_id", handleSchema()},
          {"duplicate_level_ids", idsSchema(255)}};
}

}  // namespace

QJsonArray castConsolidateOperations() {
  QJsonObject consolidateFields = planFields();
  consolidateFields.insert("plan_digest",
                           QJsonObject{{"type", "string"},
                                       {"minLength", 64},
                                       {"maxLength", 64},
                                       {"pattern", "^[0-9a-f]{64}$"}});
  return {
      castTool("cast.duplicates.submit",
               "Start a job that groups drawing levels with identical native "
               "serializations and compares each with its group's first; "
               "candidates only.",
               {{"level_ids", idsSchema(CastShared::MaxLevels)},
                {"deadline_ms", QJsonObject{{"type", "integer"},
                                            {"minimum", 1000},
                                            {"maximum", 600000}}}},
               {}, true),
      castTool("cast.consolidation.plan",
               "Plan merging duplicate levels into a survivor from a completed "
               "duplicate search: blockers, effects and plan_digest.",
               planFields(),
               {"job_id", "survivor_level_id", "duplicate_level_ids"}, false),
      castTool(
          "cast.consolidate",
          "Merge duplicate levels into the survivor: exposures keep their "
          "drawing ids, tags merge, collections remap, the duplicates "
          "leave the cast.",
          consolidateFields,
          {"job_id", "survivor_level_id", "duplicate_level_ids", "plan_digest"},
          true)};
}

#ifdef BUILD_UI_PORT_TESTS
bool stepCastDuplicates(Context& context, const QString& jobId) {
  const auto job = std::dynamic_pointer_cast<DuplicatesJob>(
      retainedJobForResult(context, jobId));
  if (!job) throw Error("invalid_params", "Not a cast_duplicates job.");
  const bool more = job->step();
  jobRegistry(context).publish();
  return more;
}
#endif

QJsonValue executeCastConsolidate(Context& context, const QString& method,
                                  const QJsonObject& params) {
  static const std::map<QString, QJsonValue (*)(Context&, const QJsonObject&)>
      handlers{{"cast.duplicates.submit", submitDuplicates},
               {"cast.consolidation.plan", consolidationPlan},
               {"cast.consolidate", consolidate}};
  const auto found = handlers.find(method);
  if (found == handlers.end())
    throw Error("unknown_method", "Unknown cast operation: " + method);
  return found->second(context, params);
}

}  // namespace GroundzeroAutomation
