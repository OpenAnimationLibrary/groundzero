#include "automation_journal.h"

#include "automation.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QMap>
#include <QTemporaryDir>
#include <QUuid>

#include <chrono>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <thread>

namespace GroundzeroAutomation {
namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

// A journal of a worker whose runtime folder is `runtime` under the workspace;
// a missing folder makes the worker dead to every other journal.
std::shared_ptr<Journal> openJournal(const QString& workspace,
                                     const QString& instance,
                                     const QString& runtime) {
  Journal::Start start;
  start.workspace       = workspace;
  start.instance        = instance;
  start.runtimeName     = runtime;
  start.authorityDigest = "authority";
  return Journal::open(start);
}

QJsonObject admission(const QString& id, const QString& effectClass) {
  return {{"operation_id", id},
          {"arguments_sha256", QString(64, 'a')},
          {"authority_digest", "authority"},
          {"method", "scene.create"},
          {"document_id", QJsonValue()},
          {"expected_revision", QJsonValue()},
          {"effect_class", effectClass}};
}

QString segmentPath(const QString& workspace) {
  const QDir journal(workspace + "/.groundzero/journal");
  const QStringList segments = journal.entryList({"seg-*.jsonl"}, QDir::Files);
  require(!segments.isEmpty(), "the journal has no segment");
  return journal.filePath(segments.last());
}

Error refusal(const std::function<void()>& call) {
  try {
    call();
  } catch (const Error& error) {
    return error;
  }
  throw std::runtime_error("a journal call was not refused");
}

void twoWritersShareOneSequence(const QString& workspace) {
  const QString runtime = "runtime_" + uuid();
  require(QDir(workspace).mkdir(runtime), "cannot create a runtime folder");
  auto first  = openJournal(workspace, uuid(), runtime);
  auto second = openJournal(workspace, uuid(), runtime);
  require(first->available() && second->available(), "journals unavailable");
  require(first->admit(admission("op-a", "memory")), "first admission refused");
  require(!second->admit(admission("op-a", "memory")),
          "a second worker admitted an operation already admitted");
  require(second->admit(admission("op-b", "memory")), "op-b refused");
  first->refresh();
  const auto a = first->find("op-a");
  const auto b = first->find("op-b");
  require(a && b && b->admittedSeq > a->admittedSeq,
          "sequences do not increase across writers");
  require(first->outcome("op-a", {{"result", QJsonObject{{"done", true}}}},
                         {{"code", QJsonValue()}}),
          "outcome not recorded");
  second->refresh();
  require(second->response(*second->find("op-a")).value("result").toObject() ==
              QJsonObject{{"done", true}},
          "the other worker does not read the recorded result");
}

void largeResultsGoToBlobs(const QString& workspace) {
  auto journal = openJournal(workspace, uuid(), "runtime_" + uuid());
  require(journal->admit(admission("op-large", "memory")), "admission refused");
  const QJsonObject response{
      {"result", QJsonObject{{"text", QString(40000, 'x')}}}};
  require(journal->outcome("op-large", response, {}), "large outcome refused");
  const auto operation = journal->find("op-large");
  const QString blob   = operation->outcome.value("blob").toString();
  require(blob.size() == 64, "a 40 KB result was stored inline");
  require(journal->response(*operation) == response, "the blob differs");
  QFile file(workspace + "/.groundzero/journal/blobs/" + blob);
  require(file.open(QIODevice::ReadWrite) && file.write("y") == 1,
          "cannot alter the blob");
  file.close();
  require(refusal([&] { journal->response(*operation); }).code ==
              "journal_unavailable",
          "an altered blob was returned");
}

void tornTailIsQuarantined(const QString& workspace) {
  {
    auto journal = openJournal(workspace, uuid(), "runtime_" + uuid());
    require(journal->admit(admission("op-whole", "memory")), "refused");
  }
  QFile segment(segmentPath(workspace));
  require(segment.open(QIODevice::Append) && segment.write("abc {\"type\"") > 0,
          "cannot tear the tail");
  segment.close();
  auto journal = openJournal(workspace, uuid(), "runtime_" + uuid());
  const QJsonObject status = journal->status();
  require(status.value("state") == "ok", "a torn tail marked the journal");
  require(status.value("last_recovery")
                  .toObject()
                  .value("truncated_tail_bytes")
                  .toInt() == 11,
          "the torn tail was not cut off");
  require(journal->find("op-whole").has_value(),
          "a whole record was lost with the tail");
  require(!QDir(workspace + "/.groundzero/journal/quarantine")
               .entryList({"tail-*"}, QDir::Files)
               .isEmpty(),
          "the torn tail was not kept in quarantine");
}

void damageIsQuarantinedAndReported(const QString& workspace) {
  {
    auto journal = openJournal(workspace, uuid(), "runtime_" + uuid());
    require(journal->admit(admission("op-1", "memory")), "refused");
    require(journal->admit(admission("op-2", "memory")), "refused");
  }
  QFile segment(segmentPath(workspace));
  require(segment.open(QIODevice::ReadOnly), "cannot read the segment");
  QByteArray bytes = segment.readAll();
  segment.close();
  const int at  = bytes.indexOf("\"op-1\"");
  bytes[at + 2] = 'X';
  require(segment.open(QIODevice::WriteOnly) && segment.write(bytes) > 0,
          "cannot damage the segment");
  segment.close();
  auto journal = openJournal(workspace, uuid(), "runtime_" + uuid());
  require(journal->available() && journal->state() == "damaged",
          "damage was not reported");
  require(!journal->find("op-1") && journal->find("op-2"),
          "the damaged line was read or a good one lost");
  require(journal->status().value("damage").toArray().size() == 1,
          "no damage row");
  require(journal->admit(admission("op-3", "memory")),
          "writes stopped after damage");
}

void formatBeingWrittenIsAwaited(const QString& workspace) {
  // Another worker has created FORMAT and not written its line yet.
  const QString path = workspace + "/.groundzero/journal/FORMAT";
  require(QDir().mkpath(workspace + "/.groundzero/journal"),
          "cannot create the journal folder");
  QFile empty(path);
  require(empty.open(QIODevice::WriteOnly), "cannot create FORMAT");
  empty.close();
  std::thread writer([path] {
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    QFile format(path);
    if (format.open(QIODevice::WriteOnly))
      format.write("{\"format\":\"groundzero-journal\",\"version\":1}\n");
  });
  auto journal = openJournal(workspace, uuid(), "runtime_" + uuid());
  writer.join();
  require(journal->available(),
          "a FORMAT file another worker was still writing made the journal "
          "unavailable");
}

void newerFormatIsReadOnly(const QString& workspace) {
  openJournal(workspace, uuid(), "runtime_" + uuid());
  QFile format(workspace + "/.groundzero/journal/FORMAT");
  require(format.open(QIODevice::WriteOnly) &&
              format.write(
                  "{\"format\":\"groundzero-journal\",\"version\":9}\n") > 0,
          "cannot write FORMAT");
  format.close();
  auto journal = openJournal(workspace, uuid(), "runtime_" + uuid());
  require(!journal->available() && journal->readable() &&
              journal->unavailableReason() == "newer_format",
          "a newer format was not refused");
  require(refusal([&] { journal->admit(admission("op-x", "memory")); }).code ==
              "journal_unavailable",
          "a newer journal admitted a write");
}

// A FORMAT line whose version is missing, below 1, fractional or not a number
// names a format this build never wrote: the journal is read, never written,
// and says so.
void unknownFormatIsReadOnly(const QString& workspace) {
  openJournal(workspace, uuid(), "runtime_" + uuid());
  const QStringList unknown{
      "{\"format\":\"groundzero-journal\"}\n",
      "{\"format\":\"groundzero-journal\",\"version\":0}\n",
      "{\"format\":\"groundzero-journal\",\"version\":-3}\n",
      "{\"format\":\"groundzero-journal\",\"version\":1.5}\n",
      "{\"format\":\"groundzero-journal\",\"version\":\"1\"}\n",
      "{\"format\":\"groundzero-journal\",\"version\":null}\n"};
  for (const QString& line : unknown) {
    QFile format(workspace + "/.groundzero/journal/FORMAT");
    require(format.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
                format.write(line.toUtf8()) > 0,
            "cannot write FORMAT");
    format.close();
    auto journal = openJournal(workspace, uuid(), "runtime_" + uuid());
    require(!journal->available() && journal->readable() &&
                journal->unavailableReason() == "unknown_format",
            "an unknown format version was not refused");
    require(refusal([&] { journal->admit(admission("op-u", "memory")); })
                    .code == "journal_unavailable",
            "an unknown-format journal admitted a write");
  }
}

void verdictsFollowTheEffectClass(const QString& workspace) {
  const QString deadRuntime = "runtime_" + uuid();
  {
    auto dead = openJournal(workspace, uuid(), deadRuntime);
    for (const char* kind : {"memory", "job", "publication"})
      require(dead->admit(admission(QString("op-") + kind, kind)), "refused");
    require(dead->admit(admission("op-written", "publication")), "refused");
    require(dead->admit(admission("op-elsewhere", "publication")), "refused");
    dead->intent({{"operation_id", "op-elsewhere"},
                  {"location", QJsonObject{{"root", "input"},
                                           {"path", "package"},
                                           {"input_index", 0},
                                           {"root_sha256", QString(64, 'f')}}},
                  {"expected_sha256", QString(64, 'a')},
                  {"content_sha256", QString(64, 'a')}});
    QFile target(workspace + "/written.txt");
    require(target.open(QIODevice::WriteOnly) && target.write("data") == 4,
            "cannot write the target");
    target.close();
    const QString digest = journalContentDigest(workspace + "/written.txt");
    dead->intent({{"operation_id", "op-written"},
                  {"location", QJsonObject{{"root", "workspace"},
                                           {"path", "written.txt"},
                                           {"input_index", QJsonValue()},
                                           {"root_sha256", QJsonValue()}}},
                  {"expected_sha256", digest},
                  {"content_sha256", digest}});
  }
  auto journal    = openJournal(workspace, uuid(), "runtime_" + uuid());
  const auto kind = [&](const char* id) {
    return journal->verdict(*journal->find(id)).value("kind").toString();
  };
  require(kind("op-memory") == "lost_with_worker", "memory verdict");
  require(kind("op-job") == "job_unknown", "job verdict");
  require(kind("op-publication") == "not_published", "publication verdict");
  require(kind("op-written") == "published", "published verdict");
  const QJsonObject elsewhere =
      journal->verdict(*journal->find("op-elsewhere"));
  require(elsewhere.value("evidence").toObject().value("found") ==
                  "root_not_granted" &&
              elsewhere.value("reconciled") == false,
          "a location in a root this worker lacks was judged or reconciled");
  require(journal->verdict(*journal->find("op-written")).value("reconciled") ==
              true,
          "the start-up recovery did not reconcile a dead worker's operation");
}

void writeFile(const QString& path, const QByteArray& bytes) {
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "cannot write a shared test file");
}

QString fileRevision(const QString& path) { return sharedPathRevision(path); }

// R-DUR: a dead worker's shared write is judged file by file from its intent:
// every planned path at its planned revision is applied, every one at its
// expected revision not applied, anything else mixed; a worker without the
// root does not judge it and does not reconcile it.
void sharedVerdictsFollowTheFiles(const QString& workspace) {
  const QString root = workspace + "/shared";
  require(QDir().mkpath(root + "/folder"), "cannot create the shared root");
  writeFile(root + "/old.tpl", "old");
  writeFile(root + "/planned.tpl", "new");
  const QString before = fileRevision(root + "/old.tpl");
  const QString after  = fileRevision(root + "/planned.tpl");
  require(before.startsWith("sha256:") &&
              fileRevision(root + "/folder") == emptyFolderRevision() &&
              fileRevision(root + "/absent").isEmpty(),
          "shared path revisions");
  QFile::remove(root + "/planned.tpl");
  const auto start = [&](bool held) {
    Journal::Start start;
    start.workspace       = workspace;
    start.instance        = uuid();
    start.runtimeName     = "runtime_" + uuid();
    start.authorityDigest = "authority";
    if (held) start.sharedRoots.insert("library", root);
    return start;
  };
  const auto intent = [&](Journal& journal, const QString& id,
                          const QJsonArray& files) {
    require(journal.admit(admission(id, "publication")), "refused");
    QJsonObject shared{
        {"role", "library"},
        {"root_sha256",
         QString::fromLatin1(
             QCryptographicHash::hash(root.toUtf8(), QCryptographicHash::Sha256)
                 .toHex())},
        {"files", files},
        {"recovery_folder", QJsonValue()}};
    journal.intent({{"operation_id", id}, {"shared", shared}});
  };
  {
    auto dead = Journal::open(start(true));
    intent(*dead, "op-replaced",
           {sharedIntentFile("old.tpl", before, after),
            sharedIntentFile("kept.gzrecovery", QJsonValue(), before)});
    intent(*dead, "op-untouched",
           {sharedIntentFile("untouched.tpl", before, after)});
    intent(*dead, "op-half",
           {sharedIntentFile("old.tpl", before, after),
            sharedIntentFile("missing", QJsonValue(), emptyFolderRevision())});
  }
  {
    // Not held: listed as not checked, never reconciled.
    auto other               = Journal::open(start(false));
    const QJsonObject other1 = other->verdict(*other->find("op-replaced"));
    const QJsonObject row    = other1.value("evidence")
                                   .toObject()
                                   .value("shared_files")
                                   .toArray()
                                   .first()
                                   .toObject();
    require(other1.value("kind") == "lost_with_worker" &&
                other1.value("reconciled") == false &&
                row.value("found") == "not_checked",
            "a worker without the shared root judged its write");
  }
  writeFile(root + "/old.tpl", "new");
  writeFile(root + "/kept.gzrecovery", "old");
  writeFile(root + "/untouched.tpl", "old");
  // The start-up recovery of a worker holding the root reconciles each.
  auto journal       = Journal::open(start(true));
  const auto verdict = [&](const char* id) {
    return journal->verdict(*journal->find(id));
  };
  require(verdict("op-replaced").value("kind") == "applied" &&
              verdict("op-replaced").value("reconciled") == true,
          "applied shared verdict");
  require(verdict("op-untouched").value("kind") == "not_applied",
          "not applied shared verdict");
  require(verdict("op-half").value("kind") == "mixed", "mixed shared verdict");
  const QJsonArray rows = verdict("op-half")
                              .value("evidence")
                              .toObject()
                              .value("shared_files")
                              .toArray();
  require(rows[0].toObject().value("found") == "planned_revision" &&
              rows[1].toObject().value("found") == "absent",
          "per-file found of a mixed write");
}

// W7L-1: the staging entries a lost shared write recorded are removed by the
// next worker holding the root, never by one without it, and only entries
// named as staging directly in their recorded folder, never through a link.
void sharedStagingIsRemovedByTheRootHolder(const QString& workspace) {
  require(QDir().mkpath(workspace + "/shared/templates/.gz-stage-abc/sub") &&
              QDir().mkpath(workspace + "/outside/.gz-stage-out"),
          "cannot create the shared root");
  const QString root = QFileInfo(workspace + "/shared").canonicalFilePath();
  writeFile(root + "/templates/.gz-stage-abc/sub/scene.tnz", "scene");
  writeFile(root + "/templates/.gz-stage-x.tpl", "palette");
  writeFile(root + "/templates/kept.tpl", "kept");
  writeFile(root + "/templates/.gz-stage-int", "intended");
  QStringList left{"templates/kept.tpl"};
#ifndef _WIN32
  require(QFile::link(workspace + "/outside", root + "/linked"),
          "cannot link a folder into the shared root");
  left.append("linked/.gz-stage-out");
#endif
  const auto start = [&](bool held, bool write) {
    Journal::Start start;
    start.workspace       = workspace;
    start.instance        = uuid();
    start.runtimeName     = "runtime_" + uuid();
    start.authorityDigest = "authority";
    if (held) start.sharedRoots.insert("library", root);
    if (write) start.sharedWrite.append("library");
    return start;
  };
  const QString digest = QString::fromLatin1(
      QCryptographicHash::hash(root.toUtf8(), QCryptographicHash::Sha256)
          .toHex());
  const auto staged = [&](Journal& journal, const QString& id,
                          const QStringList& paths) {
    for (const QString& path : paths)
      journal.sharedStage(
          {{"operation_id", id},
           {"shared_stage", QJsonObject{{"role", "library"},
                                        {"root_sha256", digest},
                                        {"paths", QJsonArray{path}}}}});
  };
  {
    auto dead = Journal::open(start(true, true));
    require(dead->admit(admission("op-staged", "publication")), "refused");
    staged(*dead, "op-staged",
           QStringList{"templates/.gz-stage-abc", "templates/.gz-stage-x.tpl",
                       "templates/.gz-stage-gone"} +
               left);
    require(dead->admit(admission("op-intended", "publication")), "refused");
    staged(*dead, "op-intended", {"templates/.gz-stage-int"});
    dead->intent(
        {{"operation_id", "op-intended"},
         {"shared",
          QJsonObject{
              {"role", "library"},
              {"root_sha256", digest},
              {"files", QJsonArray{sharedIntentFile(
                            "templates/new.tpl", QJsonValue(),
                            fileRevision(root + "/templates/kept.tpl"))}},
              {"recovery_folder", QJsonValue()}}}});
  }
  const auto exists = [&](const QString& path) {
    return QFileInfo::exists(root + '/' + path);
  };
  {
    auto other                = Journal::open(start(false, false));
    const QJsonObject verdict = other->verdict(*other->find("op-staged"));
    require(verdict.value("reconciled") == false &&
                verdict.value("evidence").toObject().value("found") ==
                    "root_not_granted",
            "a worker without the shared root judged staging it cannot remove");
    // A worker that may only read the root leaves it to one that may write.
    auto reader = Journal::open(start(true, false));
    require(
        reader->verdict(*reader->find("op-intended")).value("reconciled") ==
                false &&
            reader->verdict(*reader->find("op-staged")).value("reconciled") ==
                false,
        "a worker reading the shared root reconciled a staged write");
    require(exists("templates/.gz-stage-abc") &&
                exists("templates/.gz-stage-x.tpl") &&
                exists("templates/.gz-stage-int"),
            "a worker without the shared root removed staging");
  }
  auto journal     = Journal::open(start(true, true));
  const auto paths = [&](const char* id, const char* key) {
    QStringList listed;
    const QJsonObject verdict = journal->verdict(*journal->find(id));
    require(verdict.value("reconciled") == true, "staging was not reconciled");
    for (const QJsonValue& row :
         verdict.value("evidence").toObject().value(key).toArray()) {
      require(row.toObject().value("root") == "library", "staging row root");
      listed.append(row.toObject().value("path").toString());
    }
    return listed;
  };
  require(
      paths("op-staged", "staging_removed") ==
          QStringList({"templates/.gz-stage-abc", "templates/.gz-stage-x.tpl"}),
      "the recorded staging was not removed");
  require(paths("op-staged", "staging_left") == left,
          "an entry not named as staging, or behind a link, was not left");
  require(paths("op-intended", "staging_removed") ==
                  QStringList{"templates/.gz-stage-int"} &&
              journal->verdict(*journal->find("op-intended")).value("kind") ==
                  "not_applied",
          "the staging of an intended shared write was not removed");
  require(!exists("templates/.gz-stage-abc") &&
              !exists("templates/.gz-stage-x.tpl") &&
              !exists("templates/.gz-stage-int") &&
              exists("templates/kept.tpl") &&
              QFileInfo::exists(workspace + "/outside/.gz-stage-out"),
          "staging removal touched the wrong entries");
}

// Each maintenance step rewrites at most one sealed segment and brings the
// journal within its limits: settled operations become stubs, old jobs and
// package registrations go, and past the size limit old operations go.
void maintenanceKeepsTheLimits(const QString& workspace) {
  Journal::Start start;
  start.workspace           = workspace;
  start.instance            = uuid();
  start.runtimeName         = "runtime_" + uuid();
  start.authorityDigest     = "authority";
  start.limits.segmentBytes = 4096;
  start.limits.fullReceipts = 4;
  start.limits.receiptStubs = 8;
  start.limits.jobs         = 2;
  start.limits.packages     = 1;
  auto journal              = Journal::open(start);
  for (int index = 0; index < 30; ++index) {
    const QString id = "op-" + QString::number(index);
    require(journal->admit(admission(id, "memory")), "refused");
    require(journal->outcome(id, {{"result", QJsonObject{{"n", index}}}}, {}),
            "outcome refused");
    journal->recordJob({{"job_id", "job-" + QString::number(index)},
                        {"record", QJsonObject{{"terminal", true}}}});
    journal->registerPackage(
        {{"package_id", "package:" + QString::number(index)},
         {"manifest_bytes", 10}});
  }
  for (int step = 0; step < 64; ++step) {
    journal->recordJob({{"job_id", "job-tick"}, {"record", QJsonObject{}}});
    journal->maintain();
  }
  const QJsonObject retained = journal->status().value("retained").toObject();
  require(retained.value("receipt_stubs").toInt() > 0, "nothing became a stub");
  // The stub limit is 8 and its margin 1: the 18 oldest stubs were forgotten.
  require(retained.value("receipt_stubs").toInt() <= 9,
          "stubs beyond the stub limit were kept");
  require(!journal->find("op-0") || !journal->find("op-0")->stubState.isEmpty(),
          "the oldest operation kept its full receipt");
  require(journal->find("op-29") && journal->find("op-29")->stubState.isEmpty(),
          "the newest operation lost its receipt");
  require(!journal->job("job-0"), "an old job record was kept");
  require(journal->package("package:0") &&
              journal->package("package:0")->value("expired").toBool(),
          "an old package registration was not marked expired");
  auto reader = openJournal(workspace, uuid(), "runtime_" + uuid());
  require(reader->status().value("retained").toObject() ==
              journal->status().value("retained").toObject(),
          "a second reader sees a different journal");
  // Full receipts are answered from their lines, also after compaction moved
  // them; the index keeps no inline response.
  for (const auto& source : {journal, reader})
    for (int index = 26; index < 30; ++index) {
      const auto kept = source->find("op-" + QString::number(index));
      require(kept && !kept->outcome.contains("response") &&
                  source->response(*kept) ==
                      QJsonObject{{"result", QJsonObject{{"n", index}}}},
              "a full receipt is not answered from its line after compaction");
    }
}

QJsonObject numbered(int index) {
  return {{"result", QJsonObject{{"n", index}}}};
}

void settle(Journal& journal, int from, int to) {
  for (int index = from; index < to; ++index) {
    const QString id = "op-" + QString::number(index);
    require(journal.admit(admission(id, "memory")), "admission refused");
    require(journal.outcome(id, numbered(index), {}), "outcome refused");
  }
}

QStringList segmentNames(const QString& workspace) {
  return QDir(workspace + "/.groundzero/journal")
      .entryList({"seg-*.jsonl"}, QDir::Files, QDir::Name);
}

// A start after a checkpoint reads only what was appended after it, and
// answers every receipt as a full read would; a checkpoint that a later
// rewrite of a segment made stale is not used.
void checkpointBoundsTheStartRead(const QString& workspace) {
  Journal::Start start;
  start.workspace           = workspace;
  start.instance            = uuid();
  start.runtimeName         = "runtime_" + uuid();
  start.authorityDigest     = "authority";
  start.limits.segmentBytes = 4096;
  settle(*Journal::open(start), 0, 40);
  require(segmentNames(workspace).size() > 3, "no segment was sealed");
  require(QFileInfo(workspace + "/.groundzero/journal/checkpoint").isFile(),
          "sealing a segment wrote no checkpoint");
  const auto receiptsMatch = [](const Journal& journal) {
    for (int index = 0; index < 40; ++index) {
      const auto kept = journal.find("op-" + QString::number(index));
      if (!kept || journal.response(*kept) != numbered(index)) return false;
    }
    return true;
  };
  auto reader          = openJournal(workspace, uuid(), "runtime_" + uuid());
  QJsonObject recovery = reader->status().value("last_recovery").toObject();
  require(recovery.value("checkpoint_seq").toDouble() > 0,
          "the start did not use the checkpoint");
  require(recovery.value("read_bytes").toDouble() <= 2 * 4096,
          "the start read the sealed segments");
  require(receiptsMatch(*reader), "a receipt read from the checkpoint differs");
  // A checkpoint of another version is a cache this build cannot read: the
  // start reads every segment and answers the same receipts.
  {
    QFile file(workspace + "/.groundzero/journal/checkpoint");
    require(file.open(QIODevice::ReadWrite), "cannot open the checkpoint");
    QByteArray payload   = file.readAll().mid(65);
    const QByteArray key = QByteArray("\x67version\x02", 9);
    const int at         = payload.indexOf(key);
    require(at >= 0, "the checkpoint names no version");
    payload[at + 8] = '\x03';
    const QByteArray digest =
        QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex();
    require(file.resize(0) && file.seek(0) &&
                file.write(digest + '\n' + payload) > 0,
            "cannot rewrite the checkpoint");
  }
  auto other = openJournal(workspace, uuid(), "runtime_" + uuid());
  require(other->status()
              .value("last_recovery")
              .toObject()
              .value("checkpoint_seq")
              .isNull(),
          "a checkpoint of another version was used");
  require(receiptsMatch(*other), "a receipt read in full differs");
  // The last line of the first segment written again, longer: the
  // checkpoint no longer matches that segment and the start reads it all.
  const QString first =
      workspace + "/.groundzero/journal/" + segmentNames(workspace).first();
  QFile segment(first);
  require(segment.open(QIODevice::ReadOnly), "cannot read a segment");
  QList<QByteArray> lines = segment.readAll().split('\n');
  segment.close();
  lines.removeLast();
  QJsonObject last = QJsonDocument::fromJson(lines.last().mid(65)).object();
  last.insert("padding", "rewritten");
  const QByteArray json = QJsonDocument(last).toJson(QJsonDocument::Compact);
  lines.last() =
      QCryptographicHash::hash(json, QCryptographicHash::Sha256).toHex() + ' ' +
      json;
  require(segment.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
              segment.write(lines.join('\n') + '\n') > 0,
          "cannot rewrite a segment");
  segment.close();
  auto again = openJournal(workspace, uuid(), "runtime_" + uuid());
  recovery   = again->status().value("last_recovery").toObject();
  require(recovery.value("checkpoint_seq").isNull(),
          "a stale checkpoint was used");
  require(receiptsMatch(*again), "a receipt read in full differs");
}

// Within its limits, and their margin, the journal plans nothing: no
// segment is read or rewritten between requests, stubs already compacted
// included; past the margin one compaction brings it back to the limit.
void retentionWithinLimitsRewritesNothing(const QString& workspace) {
  Journal::Start start;
  start.workspace           = workspace;
  start.instance            = uuid();
  start.runtimeName         = "runtime_" + uuid();
  start.authorityDigest     = "authority";
  start.limits.segmentBytes = 4096;
  start.limits.fullReceipts = 8;
  start.limits.receiptStubs = 64;
  auto journal              = Journal::open(start);
  settle(*journal, 0, 40);
  // Job records after them seal the segments that hold the 40 operations.
  for (int index = 0; index < 6; ++index)
    journal->recordJob({{"job_id", "job-" + QString::number(index)},
                        {"record", QJsonObject{{"pad", QString(900, 'j')}}}});
  const auto drain = [&journal] {
    for (int step = 0; step < 64; ++step) journal->maintain();
  };
  drain();
  const auto retained = [&journal](const char* key) {
    return journal->status().value("retained").toObject().value(key).toInt();
  };
  require(retained("full_receipts") == 8 && retained("receipt_stubs") == 32,
          "compaction did not bring the journal to its limits");
  // The segments sealed now, by name; one sealed later is not compared.
  const auto sealed = [&workspace](const QStringList& only) {
    QMap<QString, QByteArray> bytes;
    const QStringList names = segmentNames(workspace);
    for (int index = 0; index + 1 < names.size(); ++index) {
      if (!only.isEmpty() && !only.contains(names.at(index))) continue;
      QFile file(workspace + "/.groundzero/journal/" + names.at(index));
      if (file.open(QIODevice::ReadOnly))
        bytes.insert(names.at(index), file.readAll());
    }
    return bytes;
  };
  const QMap<QString, QByteArray> before = sealed({});
  settle(*journal, 40, 41);
  drain();
  require(sealed(before.keys()) == before && retained("full_receipts") == 9,
          "a journal within the margin of its limits was compacted");
  settle(*journal, 41, 42);
  drain();
  require(retained("full_receipts") == 8 && retained("receipt_stubs") == 34,
          "a journal past the margin of its limits was not compacted");
}

// A stub as the journal's own 262,144 would be: a 36-character id, a document
// shared by eight neighbours (every eighth has none), a few writers.
JournalStub numberedStub(int index, qint64 seq) {
  JournalStub stub;
  stub.operationId     = QString("%1-0000-4000-8000-%2")
                             .arg(index, 8, 16, QChar('0'))
                             .arg(index, 12, 16, QChar('0'));
  stub.method          = index % 7 == 0 ? "library.write" : "scene.create";
  stub.argumentsSha256 = QCryptographicHash::hash(QByteArray::number(index),
                                                  QCryptographicHash::Sha256);
  stub.authorityDigest = QString(64, 'u');
  stub.documentId =
      index % 8 == 7 ? QString() : "document-" + QString::number(index / 8);
  stub.effectClass  = "memory";
  stub.writer       = "writer-" + QString::number(index / 50000);
  stub.state        = index % 5 == 0 ? "failed" : "completed";
  stub.admittedSeq  = seq;
  stub.admittedAtMs = 1700000000000 + index;
  stub.lastSeq      = seq + index % 3;
  return stub;
}

bool sameStub(const JournalStub& a, const JournalStub& b) {
  return a.operationId == b.operationId && a.method == b.method &&
         a.argumentsSha256 == b.argumentsSha256 &&
         a.authorityDigest == b.authorityDigest &&
         a.documentId == b.documentId && a.effectClass == b.effectClass &&
         a.writer == b.writer && a.state == b.state &&
         a.admittedSeq == b.admittedSeq && a.admittedAtMs == b.admittedAtMs &&
         a.lastSeq == b.lastSeq;
}

// The table keeps its stubs in the order of their admission, finds each by
// id (also non-ASCII and the longest ids), rewrites a stub read again,
// replaces one admitted again, and removes a set in one pass without losing
// the others.
void stubTableKeepsOrderAndLookup() {
  JournalStubTable table;
  for (const int index : {1, 2, 4, 5})
    table.insert(numberedStub(index, index * 10));
  table.insert(numberedStub(3, 30));
  require(table.size() == 5, "the stubs were not all held");
  for (int index = 0; index < 5; ++index)
    require(table.admittedSeqAt(index) == (index + 1) * 10 &&
                table.at(index).operationId ==
                    numberedStub(index + 1, 0).operationId,
            "a stub admitted out of order was not placed by its admission");
  const JournalStub third = numberedStub(3, 30);
  require(table.find(third.operationId) &&
              sameStub(*table.find(third.operationId), third) &&
              table.lastSeqAt(2) == third.lastSeq,
          "a stub does not come back as it went in");
  require(!table.find("absent") && !table.contains("absent") &&
              table.admittedSeqOf("absent") == -1,
          "a stub that was never held was found");

  JournalStub again = third;
  again.state       = "failed";
  again.documentId  = "another-document";
  table.insert(again);
  require(table.size() == 5 &&
              table.find(again.operationId)->state == "failed" &&
              table.find(again.operationId)->documentId == "another-document",
          "a stub read again was not rewritten in place");
  JournalStub later = third;
  later.admittedSeq = 45;
  later.lastSeq     = 45;
  table.insert(later);
  require(table.size() == 5 && table.admittedSeqAt(3) == 45 &&
              table.admittedSeqOf(later.operationId) == 45 &&
              table.admittedSeqAt(2) == 40,
          "a stub admitted again did not replace the earlier one");

  JournalStub unusual = numberedStub(9, 90);
  unusual.operationId =
      QString::fromUtf8("op-\xC3\xA9-\xE5\x8B\x95\xE7\x94\xBB");
  table.insert(unusual);
  JournalStub longest     = numberedStub(10, 100);
  longest.operationId     = QString(128, QChar(0x52D5));
  longest.state           = QString();
  longest.argumentsSha256 = QByteArray(7, 'x');
  table.insert(longest);
  const std::optional<JournalStub> kept = table.find(longest.operationId);
  require(table.find(unusual.operationId) && kept &&
              kept->state == "interrupted" &&
              kept->argumentsSha256 == QByteArray(32, '\0'),
          "an unusual id, an empty state or a damaged digest was not held "
          "as documented");

  QSet<QString> doomed{numberedStub(1, 0).operationId, unusual.operationId,
                       "absent"};
  require(table.remove(doomed) == 2 && table.size() == 5,
          "a set of stubs was not removed");
  require(!table.contains(unusual.operationId) &&
              table.find(numberedStub(2, 0).operationId) &&
              table.find(numberedStub(4, 0).operationId)->documentId ==
                  numberedStub(4, 0).documentId &&
              table.find(longest.operationId),
          "removing stubs lost others or their text");
}

// A table written out and read back is the same stub for stub; one that was
// cut, extended, mislabeled, out of order or holding an id twice is refused
// and left empty.
void stubTableRoundTripsAndRefusesDamage() {
  JournalStubTable table;
  for (int index = 0; index < 500; ++index)
    table.insert(numberedStub(index, 1000 + (index * 37) % 500 * 3));
  const QByteArray bytes = table.serialize();
  JournalStubTable read;
  require(
      read.load(bytes.constData(), bytes.size()) && read.size() == table.size(),
      "a table did not load");
  for (int index = 0; index < table.size(); ++index)
    require(sameStub(table.at(index), read.at(index)),
            "a stub changed on its way through a checkpoint");
  require(read.find(numberedStub(499, 0).operationId).has_value(),
          "a loaded table cannot look an id up");

  const auto refused = [](const QByteArray& damaged) {
    JournalStubTable victim;
    const bool loaded = victim.load(damaged.constData(), damaged.size());
    return !loaded && victim.size() == 0;
  };
  require(refused(bytes.left(bytes.size() - 1)), "a cut table was read");
  require(refused(bytes + "x"), "an extended table was read");
  QByteArray wrong = bytes;
  wrong[0]         = 'X';
  require(refused(wrong), "a table of another format was read");

  // Two stubs whose strings are one character each: the fields' tables take
  // 9 bytes apiece after the 16-byte header, the records 80 each.
  JournalStubTable two;
  for (const int index : {1, 2}) {
    JournalStub stub = numberedStub(index, index * 10);
    stub.method = stub.authorityDigest = stub.effectClass = "m";
    stub.writer = stub.state = "m";
    two.insert(stub);
  }
  const QByteArray pair     = two.serialize();
  constexpr int FirstRecord = 16 + 5 * 9;
  require(!refused(pair), "a well-formed pair was refused");
  QByteArray repeated = pair;
  std::memcpy(repeated.data() + FirstRecord + 80 + 52,
              pair.constData() + FirstRecord + 52, 4);
  require(refused(repeated), "a table holding an id twice was read");
  QByteArray unordered = pair;
  const qint64 late    = 99;
  std::memcpy(unordered.data() + FirstRecord + 32, &late, 8);
  require(refused(unordered), "a table out of order was read");
  QByteArray stray     = pair;
  const quint32 beyond = 0x7fffffff;
  std::memcpy(stray.data() + FirstRecord + 52, &beyond, 4);
  require(refused(stray), "an offset beyond the text was followed");
}

// At the journal's full limit (262,144 stubs) the table holds about 130 bytes
// a stub, against some 340 bytes of heap objects and their fragmentation
// when each was a JournalOperation: fixed 80-byte records, a 36-character id
// as 40 bytes of text, a document id shared by its neighbours and 8 bytes of
// lookup. Stubs inserted one by one hold at most 160 with their growth slack,
// the same read back 144, and removing the oldest sixteenth leaves the rest
// as it was.
void stubTableAtTheFullLimitIsSmall() {
  constexpr int Limit = 262144;
  JournalStubTable table;
  for (int index = 0; index < Limit; ++index)
    table.insert(numberedStub(index, 100 + index));
  require(table.size() == Limit, "the full limit of stubs was not held");
  require(table.bytesHeld() <= qint64(Limit) * 160,
          "262,144 stubs hold more than 160 bytes each");
  const QByteArray bytes = table.serialize();
  JournalStubTable read;
  require(read.load(bytes.constData(), bytes.size()),
          "the table at its limit did not load");
  require(read.bytesHeld() <= qint64(Limit) * 144,
          "a loaded table of 262,144 stubs holds more than 144 bytes each");
  for (const int index : {0, 1, Limit / 2, Limit - 1})
    require(sameStub(*read.find(numberedStub(index, 0).operationId),
                     numberedStub(index, 100 + index)),
            "an old stub was not answered as it was written");
  QSet<QString> oldest;
  for (int index = 0; index < Limit / 16; ++index)
    oldest.insert(read.operationIdAt(index));
  require(
      read.remove(oldest) == Limit / 16 && read.size() == Limit - Limit / 16,
      "the oldest sixteenth was not removed");
  require(!read.contains(numberedStub(0, 0).operationId) &&
              sameStub(*read.find(numberedStub(Limit - 1, 0).operationId),
                       numberedStub(Limit - 1, 100 + Limit - 1)) &&
              read.bytesHeld() <= qint64(Limit) * 144,
          "removing the oldest stubs changed the others or grew the table");
}

// Compacted operations are answered from the stub table as they were from the
// index of full receipts, listed newest first among the full ones, and carried
// through the checkpoint: a worker that starts from it holds the same stubs.
void stubsSurviveCompactionAndTheCheckpoint(const QString& workspace) {
  Journal::Start start;
  start.workspace           = workspace;
  start.instance            = uuid();
  start.runtimeName         = "runtime_" + uuid();
  start.authorityDigest     = "authority";
  start.limits.segmentBytes = 4096;
  start.limits.fullReceipts = 4;
  start.limits.receiptStubs = 200;
  auto journal              = Journal::open(start);
  settle(*journal, 0, 60);
  for (int index = 0; index < 8; ++index)
    journal->recordJob({{"job_id", "job-" + QString::number(index)},
                        {"record", QJsonObject{{"pad", QString(900, 'j')}}}});
  for (int step = 0; step < 64; ++step) journal->maintain();
  const QJsonObject retained = journal->status().value("retained").toObject();
  require(retained.value("full_receipts").toInt() == 4 &&
              retained.value("receipt_stubs").toInt() == 56,
          "compaction did not leave 4 full receipts and 56 stubs");
  const auto old = journal->find("op-0");
  require(old && old->stubState == "completed" &&
              old->method == "scene.create" &&
              old->authorityDigest == "authority" &&
              old->argumentsSha256 == QByteArray(32, '\xaa') &&
              old->outcome.isEmpty() && old->admittedSeq > 0,
          "an old operation did not come back as the stub it became");
  qint64 previous = std::numeric_limits<qint64>::max();
  int listed      = 0;
  journal->forEachNewestFirst([&](const JournalOperation& operation) {
    require(operation.admittedSeq < previous,
            "operations were not listed newest first");
    previous = operation.admittedSeq;
    ++listed;
    return true;
  });
  require(listed == 60 && journal->horizonSeq() == old->admittedSeq,
          "the stubs and full receipts were not listed together");
  auto reader = openJournal(workspace, uuid(), "runtime_" + uuid());
  const QJsonObject recovery =
      reader->status().value("last_recovery").toObject();
  require(recovery.value("checkpoint_seq").toDouble() > 0 &&
              reader->status().value("retained").toObject() == retained,
          "a worker started from the checkpoint holds other receipts");
  const auto same = reader->find("op-0");
  require(same && same->stubState == old->stubState &&
              same->admittedSeq == old->admittedSeq &&
              same->admittedAtMs == old->admittedAtMs &&
              same->argumentsSha256 == old->argumentsSha256 &&
              same->writer == old->writer,
          "a stub read from the checkpoint differs from the one written");
  require(!journal->admit(admission("op-0", "memory")),
          "an operation that is a stub was admitted again");
}

// A stub that falls beyond the stub limit is forgotten: its line goes from
// its segment and its entry from the stub table, so the table, and the memory
// it holds, stays at its limit as new operations are compacted into it. A
// reader that rebuilds the table from the segments holds the same stubs.
void forgottenStubsLeaveTheTable(const QString& workspace) {
  Journal::Start start;
  start.workspace           = workspace;
  start.instance            = uuid();
  start.runtimeName         = "runtime_" + uuid();
  start.authorityDigest     = "authority";
  start.limits.segmentBytes = 4096;
  start.limits.fullReceipts = 4;
  start.limits.receiptStubs = 8;
  auto journal              = Journal::open(start);
  const auto compact        = [&journal](int from, int to) {
    settle(*journal, from, to);
    // Job records after them seal the segments that hold the operations.
    for (int index = from; index < to; ++index)
      journal->recordJob({{"job_id", "job-" + QString::number(index)},
                          {"record", QJsonObject{{"pad", QString(300, 'j')}}}});
    for (int step = 0; step < 64; ++step) journal->maintain();
  };
  const auto retained = [&journal](const char* key) {
    return journal->status().value("retained").toObject().value(key).toInt();
  };
  const auto isStub = [&journal](int index) {
    const auto found = journal->find("op-" + QString::number(index));
    return found && !found->stubState.isEmpty();
  };
  compact(0, 16);
  require(retained("full_receipts") == 4 && retained("receipt_stubs") == 8,
          "the first compaction did not leave 4 full receipts and 8 stubs");
  require(isStub(4) && isStub(11) && !journal->find("op-3"),
          "the first compaction kept other stubs than the newest 8");
  compact(16, 40);
  require(retained("full_receipts") == 4,
          "the second compaction kept more than the full receipts' limit");
  require(retained("receipt_stubs") == 8,
          "the stubs beyond the stub limit stayed in the stub table");
  for (int index = 4; index < 12; ++index)
    require(!journal->find("op-" + QString::number(index)),
            "a stub beyond the stub limit was still answered");
  require(isStub(28) && isStub(35),
          "the newest stubs were forgotten with the old ones");
  auto reader = openJournal(workspace, uuid(), "runtime_" + uuid());
  require(reader->status().value("retained").toObject() ==
              journal->status().value("retained").toObject(),
          "a reader of the segments holds other stubs than the writer");
}

void reservedPathsAreRefused(Context& context) {
  for (const QString& path : {QString(".groundzero"), QString(".groundzero/x"),
                              QString(".GROUNDZERO/journal/FORMAT")}) {
    const Error error = refusal([&] { context.resolvePath(path, false); });
    require(error.code == "path_denied" &&
                error.details.value("reason") == "reserved",
            "a reserved path was resolved");
  }
  context.resolvePath(".groundzeroish/x", true);
}

}  // namespace

void runAutomationJournalTests(Context& context) {
  const auto fresh = [&context]() {
    auto directory = std::make_unique<QTemporaryDir>(
        context.scratchDirectory() + "/journal-test-XXXXXX");
    require(directory->isValid(), "cannot create a journal test workspace");
    return directory;
  };
  twoWritersShareOneSequence(fresh()->path());
  largeResultsGoToBlobs(fresh()->path());
  tornTailIsQuarantined(fresh()->path());
  damageIsQuarantinedAndReported(fresh()->path());
  formatBeingWrittenIsAwaited(fresh()->path());
  newerFormatIsReadOnly(fresh()->path());
  unknownFormatIsReadOnly(fresh()->path());
  verdictsFollowTheEffectClass(fresh()->path());
  maintenanceKeepsTheLimits(fresh()->path());
  checkpointBoundsTheStartRead(fresh()->path());
  retentionWithinLimitsRewritesNothing(fresh()->path());
  stubTableKeepsOrderAndLookup();
  stubTableRoundTripsAndRefusesDamage();
  stubTableAtTheFullLimitIsSmall();
  stubsSurviveCompactionAndTheCheckpoint(fresh()->path());
  forgottenStubsLeaveTheTable(fresh()->path());
  sharedVerdictsFollowTheFiles(fresh()->path());
  sharedStagingIsRemovedByTheRootHolder(fresh()->path());
  reservedPathsAreRefused(context);
}

}  // namespace GroundzeroAutomation
