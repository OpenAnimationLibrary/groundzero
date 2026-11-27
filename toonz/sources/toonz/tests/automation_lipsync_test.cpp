#include "automation.h"
#include "automation_dispatch.h"
#include "automation_lipsync.h"
#include "automation_runtime.h"
#include "tests/mcp_fixture_program.h"

#include "toonz/toonzscene.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QThread>

#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

QJsonObject request(Dispatcher& dispatcher, const QString& method,
                    QJsonObject params) {
  static int sequence = 0;
  if (method != "lipsync.inspect" && method != "column.cells")
    params.insert("operation_id",
                  "lipsync-test-" + QString::number(++sequence));
  return dispatcher.dispatch(
      {{"id", "lipsync"}, {"method", method}, {"params", params}});
}

QJsonObject result(Dispatcher& dispatcher, const QString& method,
                   const QJsonObject& params) {
  const auto response = request(dispatcher, method, params);
  if (!response.contains("result"))
    throw std::runtime_error(
        QJsonDocument(response).toJson(QJsonDocument::Compact).toStdString());
  return response.value("result").toObject();
}

QString code(const QJsonObject& response) {
  return response.value("error").toObject().value("code").toString();
}

QJsonObject addressed(Document& document, QJsonObject params = {}) {
  params.insert("document_id", document.id);
  params.insert("expected_revision", document.revisionText());
  return params;
}

QString writeFile(Context& context, const QString& name,
                  const QByteArray& bytes) {
  const QString path = QDir(context.workspace()).filePath(name);
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "Cannot write a lip-sync fixture");
  return path;
}

QJsonObject importParams(const QString& path, const QString& format,
                         const QString& set, double fps = 0) {
  QJsonObject params{{"path", path}, {"format", format}, {"shape_set", set}};
  if (fps > 0) params.insert("frame_rate", fps);
  return params;
}

QString importCode(Context& context, Dispatcher& dispatcher,
                   const QByteArray& bytes, const QString& format,
                   const QString& set, double fps = 0) {
  static int file = 0;
  const QString path =
      writeFile(context, "timing-" + QString::number(++file), bytes);
  return code(request(dispatcher, "lipsync.import",
                      importParams(path, format, set, fps)));
}

void strictParsing(Context& context) {
  Dispatcher dispatcher(context);
  const struct {
    QByteArray bytes;
    QString format, set;
    double fps;
    QString expected;
  } cases[] = {
      {"1 rest\n", "papagayo_dat", "preston_blair", 24, "invalid_asset"},
      {"MohoSwitch1\n1 rest\n1 ai\n", "papagayo_dat", "preston_blair", 24,
       "invalid_asset"},
      {"MohoSwitch1\n0 rest\n", "papagayo_dat", "preston_blair", 24,
       "invalid_asset"},
      {"MohoSwitch1\n1 rest\nnoise\n", "papagayo_dat", "preston_blair", 24,
       "invalid_asset"},
      {"MohoSwitch1\n1 smile\n", "papagayo_dat", "preston_blair", 24,
       "invalid_asset"},
      {"MohoSwitch1\n1 rest\n", "papagayo_dat", "preston_blair", 0,
       "invalid_params"},
      {"0.00\tA\n", "rhubarb_tsv", "rhubarb_basic", 24, "invalid_params"},
      {"0.00\tA\n", "rhubarb_tsv", "preston_blair", 0, "invalid_params"},
      {"0.1234567\tA\n", "rhubarb_tsv", "rhubarb_basic", 0, "invalid_asset"},
      {"0.50\tA\n0.25\tB\n", "rhubarb_tsv", "rhubarb_basic", 0,
       "invalid_asset"},
      {"0.00\tX\n", "rhubarb_tsv", "rhubarb_basic", 0, "invalid_asset"},
      {"0.00 A\n", "rhubarb_tsv", "rhubarb_basic", 0, "invalid_asset"},
      {"\xff\xfe", "rhubarb_tsv", "rhubarb_basic", 0, "invalid_asset"},
      {QByteArray("0.00\tA\n\0", 8), "rhubarb_tsv", "rhubarb_basic", 0,
       "invalid_asset"},
      {"{\"metadata\":{},\"mouthCues\":[{\"start\":0,\"end\":0.1,\"value\":"
       "\"A\"},{\"start\":0.2,\"end\":0.3,\"value\":\"B\"}]}",
       "rhubarb_json", "rhubarb_basic", 0, "invalid_asset"},
      {"{\"metadata\":{},\"mouthCues\":[{\"start\":0,\"end\":0.1,\"value\":"
       "\"A\",\"extra\":1}]}",
       "rhubarb_json", "rhubarb_basic", 0, "invalid_asset"},
      {"{\"metadata\":{},\"mouthCues\":[{\"start\":0.2,\"end\":0.2,"
       "\"value\":\"A\"}]}",
       "rhubarb_json", "rhubarb_basic", 0, "invalid_asset"},
      {"[]", "rhubarb_json", "rhubarb_basic", 0, "invalid_asset"},
      {QByteArray(1024 * 1024 + 1, 'A'), "rhubarb_tsv", "rhubarb_basic", 0,
       "resource_limit"},
  };
  for (const auto& item : cases)
    require(importCode(context, dispatcher, item.bytes, item.format, item.set,
                       item.fps) == item.expected,
            "A malformed timing file was not refused as expected");
}

struct Scene final {
  Document* document;
  QString level;
  QString column;
};

Scene drawingScene(Context& context, Dispatcher& dispatcher, double fps) {
  const auto created = result(dispatcher, "scene.create",
                              {{"name", "Lipsync"},
                               {"width_px", 32},
                               {"height_px", 32},
                               {"frame_rate", fps}});
  Document& document =
      context.document(created.value("document_id").toString());
  const QString level =
      result(dispatcher, "level.create",
             addressed(document, {{"name", "Mouth"}, {"format", "vector"}}))
          .value("level_id")
          .toString();
  for (int number = 1; number <= 4; ++number)
    result(dispatcher, "drawing.create",
           addressed(document, {{"level_id", level},
                                {"drawing_id", QJsonObject{{"number", number},
                                                           {"suffix", ""}}},
                                {"format", "vector"}}));
  const QString column = result(dispatcher, "column.create",
                                addressed(document, {{"name", "Lips"}}))
                             .value("column_id")
                             .toString();
  return {&document, level, column};
}

QJsonObject drawing(int number) { return {{"number", number}, {"suffix", ""}}; }

QJsonObject applyParams(const Scene& scene, const QString& analysis, double fps,
                        int start, const QJsonArray& mapping) {
  return addressed(*scene.document,
                   {{"analysis_id", analysis},
                    {"column_id", scene.column},
                    {"level_id", scene.level},
                    {"start_frame", start},
                    {"expected_frame_rate", fps},
                    {"mapping", mapping},
                    {"unmapped_policy", QJsonObject{{"kind", "reject"}}},
                    {"end_policy", QJsonObject{{"kind", "last_cue_end"}}},
                    {"overwrite", "replace_range"}});
}

std::vector<int> cellNumbers(Scene& scene, int first, int count) {
  std::vector<int> numbers;
  TXsheet* sheet = scene.document->scene->getXsheet();
  for (int row = first; row < first + count; ++row) {
    const TXshCell& cell = sheet->getCell(row, 0);
    numbers.push_back(cell.isEmpty() ? 0 : cell.m_frameId.getNumber());
  }
  return numbers;
}

// At 23.976 fps a cue at t microseconds starts at floor(t * 23976 / 1e9).
void rationalTimingAndDrops(Context& context) {
  Dispatcher dispatcher(context);
  Scene scene        = drawingScene(context, dispatcher, 23.976);
  const QString path = writeFile(
      context, "rational.tsv", "0.00\tA\n0.041709\tB\n0.041750\tC\n0.10\tA\n");
  const auto imported =
      result(dispatcher, "lipsync.import",
             importParams(path, "rhubarb_tsv", "rhubarb_basic"));
  require(!imported.contains("label"),
          "A timing file the worker only parsed was labelled as generated");
  const QJsonArray mapping{
      QJsonObject{{"shape", "A"}, {"drawing_id", drawing(1)}},
      QJsonObject{{"shape", "B"}, {"drawing_id", drawing(2)}},
      QJsonObject{{"shape", "C"}, {"drawing_id", drawing(3)}}};
  const auto applied =
      result(dispatcher, "lipsync.apply",
             applyParams(scene, imported.value("analysis_id").toString(),
                         23.976, 5, mapping));
  require(applied.value("dropped_cue_count").toInt() == 1 &&
              applied.value("dropped_cues")
                      .toArray()
                      .at(0)
                      .toObject()
                      .value("shape") == "B",
          "A cue inside one frame was not dropped");
  require(cellNumbers(scene, 4, 5) == std::vector<int>{0, 1, 3, 1, 0},
          "Microsecond cues landed on the wrong frames");
  const QString other = writeFile(context, "rest.dat", "MohoSwitch1\n2 rest\n");
  const auto dat =
      result(dispatcher, "lipsync.import",
             importParams(other, "papagayo_dat", "preston_blair", 24));
  require(code(request(
              dispatcher, "lipsync.apply",
              applyParams(scene, dat.value("analysis_id").toString(), 23.976, 0,
                          {QJsonObject{{"shape", "rest"},
                                       {"drawing_id", drawing(4)}}}))) ==
              "timing_conflict",
          "A 24 fps DAT applied to a 23.976 fps scene");
  context.removeDocument(scene.document->id);
}

void applyRejections(Context& context) {
  Dispatcher dispatcher(context);
  Scene scene = drawingScene(context, dispatcher, 24);
  const QString path =
      writeFile(context, "reject.dat", "MohoSwitch1\n1 ai\n3 other\n");
  const QString analysis =
      result(dispatcher, "lipsync.import",
             importParams(path, "papagayo_dat", "preston_blair", 24))
          .value("analysis_id")
          .toString();
  const QJsonArray partial{
      QJsonObject{{"shape", "ai"}, {"drawing_id", drawing(1)}}};
  const auto revision = scene.document->revision;
  const auto unmapped = request(dispatcher, "lipsync.apply",
                                applyParams(scene, analysis, 24, 0, partial));
  require(code(unmapped) == "invalid_params" &&
              unmapped.value("error")
                      .toObject()
                      .value("details")
                      .toObject()
                      .value("unmapped_shapes")
                      .toArray() == QJsonArray{"etc"},
          "An unmapped shape was not reported");
  const QJsonArray missing{
      QJsonObject{{"shape", "ai"}, {"drawing_id", drawing(9)}},
      QJsonObject{{"shape", "etc"}, {"drawing_id", drawing(2)}}};
  require(code(request(dispatcher, "lipsync.apply",
                       applyParams(scene, analysis, 24, 0, missing))) ==
              "missing_drawing",
          "A missing drawing was applied");
  require(code(request(dispatcher, "lipsync.apply",
                       applyParams(scene, analysis, 25, 0, partial))) ==
              "timing_conflict",
          "A wrong expected_frame_rate was applied");
  require(scene.document->revision == revision,
          "Rejected applies changed the revision");
  auto params = applyParams(scene, analysis, 24, 0, partial);
  params.insert("unmapped_policy", QJsonObject{{"kind", "use_drawing"},
                                               {"drawing_id", drawing(4)}});
  params.insert("end_policy",
                QJsonObject{{"kind", "hold_until_frame"}, {"frame", 6}});
  const auto applied = result(dispatcher, "lipsync.apply", params);
  require(
      cellNumbers(scene, 0, 8) == std::vector<int>{1, 1, 4, 4, 4, 4, 4, 0} &&
          applied.value("runs_count").toInt() == 2,
      "The fallback drawing or hold policy was not applied");
  context.removeDocument(scene.document->id);
}


#ifndef _WIN32
// ---------------------------------------------------------------------------
// lipsync.analyze jobs against the fake Rhubarb built in the build tree's
// mcp-fixtures folder (tests/mcp_fake_rhubarb.cpp). Only shell-free programs run: a contained
// program executes nothing but itself.

QJsonObject call(Dispatcher& dispatcher, const QString& method,
                 QJsonObject params) {
  static const QStringList reads{"job.status", "job.result", "lipsync.inspect"};
  static int sequence = 0;
  if (!reads.contains(method))
    params.insert("operation_id", "analysis-test-" + QString::number(++sequence));
  return dispatcher.dispatch(
      {{"id", "analysis"}, {"method", method}, {"params", params}});
}

QJsonObject answer(Dispatcher& dispatcher, const QString& method,
                   const QJsonObject& params) {
  const QJsonObject response = call(dispatcher, method, params);
  if (!response.contains("result"))
    throw std::runtime_error(
        QJsonDocument(response).toJson(QJsonDocument::Compact).toStdString());
  return response.value("result").toObject();
}

QByteArray toneWav() {
  const int samples = 12000;
  QByteArray wav("RIFF", 4);
  const auto u32 = [&wav](quint32 value) {
    for (int shift = 0; shift < 32; shift += 8)
      wav.append(char((value >> shift) & 0xFF));
  };
  const auto u16 = [&wav](quint16 value) {
    wav.append(char(value & 0xFF));
    wav.append(char((value >> 8) & 0xFF));
  };
  u32(36 + samples * 2);
  wav.append("WAVEfmt ", 8);
  u32(16);
  u16(1);
  u16(1);
  u32(8000);
  u32(16000);
  u16(2);
  u16(16);
  wav.append("data", 4);
  u32(samples * 2);
  for (int index = 0; index < samples; ++index) u16(quint16(index * 7));
  return wav;
}

void writeTree(const QString& directory, bool sphinx) {
  require(QDir().mkpath(directory + "/res"), "Cannot make the tool tree");
  const QString fake = fixtureProgram("mcp_fake_rhubarb");
  require(!fake.isEmpty(),
          "The fake Rhubarb is not built in an mcp-fixtures folder above the "
          "application");
  require(QFile::copy(fake, directory + "/rhubarb"),
          "Cannot copy the fake Rhubarb");
  QFile words(directory + "/res/words");
  require(words.open(QIODevice::WriteOnly) && words.write("words") == 5,
          "Cannot write a resource of the tool tree");
  words.close();
  if (sphinx) {
    require(QDir().mkpath(directory + "/res/sphinx"), "Cannot make res/sphinx");
    QFile model(directory + "/res/sphinx/model");
    require(model.open(QIODevice::WriteOnly) && model.write("model") == 5,
            "Cannot write a model of the tool tree");
  }
}

struct Session final {
  QTemporaryDir root;
  QString tools;
  std::unique_ptr<Context> context;
  std::unique_ptr<Dispatcher> dispatcher;
  QString document;
  QString level;

  QJsonObject analyze(const QString& dialog,
                      const QString& recognizer = "phonetic") {
    Document& current = context->document(document);
    return call(*dispatcher, "lipsync.analyze",
                {{"document_id", document},
                 {"expected_revision", current.revisionText()},
                 {"audio", QJsonObject{{"kind", "source"}, {"level_id", level}}},
                 {"dialog_text", dialog},
                 {"recognizer", recognizer},
                 {"shape_set", "rhubarb_basic"}});
  }
  QJsonObject status(const QString& job) {
    return answer(*dispatcher, "job.status", {{"job_id", job}});
  }
  // Run the event loop until the job is terminal; its record.
  QJsonObject settled(const QString& job, int budgetMs = 30000) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < budgetMs) {
      QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
      const QJsonObject record = status(job);
      if (record.value("terminal").toBool()) return record;
      QThread::msleep(5);
    }
    throw std::runtime_error("An analysis job did not finish in time");
  }
  QString jobDirectory(const QString& job) const {
    return QDir(context->workspace()).filePath("audio-jobs/" + job);
  }
};

// The session runs with the grants and toolsets of the worker running the tests.
std::unique_ptr<Session> session(const Context& shared) {
  auto made = std::make_unique<Session>();
  require(made->root.isValid(), "Cannot create the analysis fixture");
  const QString base = QDir(made->root.path()).canonicalPath();
  const QString workspace = base + "/workspace";
  const QString inputs    = base + "/inputs";
  made->tools             = base + "/tools";
  require(QDir().mkpath(workspace) && QDir().mkpath(inputs),
          "Cannot make the analysis folders");
  writeTree(made->tools, true);
  made->context = std::make_unique<Context>(workspace, QStringList{inputs}, true);
  made->context->authority             = shared.authority;
  made->context->lipsyncToolsDirectory = made->tools;
  made->dispatcher = std::make_unique<Dispatcher>(*made->context);
  QFile tone(inputs + "/voice.wav");
  require(tone.open(QIODevice::WriteOnly) && tone.write(toneWav()) > 0,
          "Cannot write the analysis tone");
  tone.close();
  const QJsonObject scene = answer(*made->dispatcher, "scene.create",
                                   {{"name", "Voice"},
                                    {"width_px", 32},
                                    {"height_px", 32},
                                    {"frame_rate", 24}});
  made->document = scene.value("document_id").toString();
  const QJsonObject imported = answer(
      *made->dispatcher, "audio.import",
      {{"document_id", made->document},
       {"expected_revision", scene.value("revision")},
       {"path", inputs + "/voice.wav"},
       {"name", "Voice"}});
  made->level = imported.value("source").toObject().value("level_id").toString();
  return made;
}

void analysisCompletes(Session& run) {
  const QJsonObject started = answer(*run.dispatcher, "lipsync.analyze",
                                     {{"document_id", run.document},
                                      {"expected_revision",
                                       run.context->document(run.document)
                                           .revisionText()},
                                      {"audio", QJsonObject{{"kind", "source"},
                                                            {"level_id", run.level}}},
                                      {"dialog_text", "hello there"},
                                      {"recognizer", "phonetic"},
                                      {"shape_set", "rhubarb_basic"}});
  const QString job = started.value("job_id").toString();
  require(started.value("kind") == "lipsync_analysis" &&
              started.value("lane") == "audio" &&
              started.value("executor") == "configured_program" &&
              started.value("document_id") == run.document,
          "The start record does not describe an audio lane analysis");
  const QJsonObject done = run.settled(job);
  require(done.value("status") == "completed" &&
              done.value("failure").isNull(),
          "The analysis did not complete");
  const QJsonObject outcome =
      answer(*run.dispatcher, "job.result", {{"job_id", job}});
  require(outcome.value("recognizer") == "phonetic" &&
              outcome.value("label") == "externally_generated" &&
              outcome.value("cue_count").toInt() > 10 &&
              outcome.value("input_pcm_sha256").toString().size() == 64 &&
              outcome.value("link").toObject().value("level_id") == run.level &&
              outcome.value("rhubarb").toObject().value("version") == "1.13.0",
          "The analysis result is wrong");
  const QJsonObject inspected = answer(
      *run.dispatcher, "lipsync.inspect",
      {{"analysis_id", outcome.value("analysis_id")}, {"offset", 0}, {"limit", 3}});
  require(inspected.value("recognizer") == "phonetic" &&
              inspected.value("label") == "externally_generated" &&
              inspected.value("cues").toArray().at(0).toObject().value("shape") ==
                  "A",
          "The registered analysis does not hold the recognizer's cues");
  const QString directory = run.jobDirectory(job);
  require(QFileInfo::exists(directory + "/input.wav") &&
              QFileInfo::exists(directory + "/output.json"),
          "A completed job kept no input or output");
  answer(*run.dispatcher, "job.discard", {{"job_id", job}});
  require(!QFileInfo::exists(directory), "job.discard left the job directory");
}

void failuresAreTyped(Session& run) {
  struct Mode final {
    const char* dialog;
    const char* cause;
  };
  const Mode modes[] = {{"fake:exit", "exit_status"},
                        {"fake:crash", "crashed"},
                        {"fake:malformed", "malformed_output"},
                        {"fake:big_output", "output_limit"}};
  for (const Mode& mode : modes) {
    const QString job = answer(*run.dispatcher, "lipsync.analyze",
                               {{"document_id", run.document},
                                {"expected_revision",
                                 run.context->document(run.document)
                                     .revisionText()},
                                {"audio", QJsonObject{{"kind", "source"},
                                                      {"level_id", run.level}}},
                                {"dialog_text", mode.dialog},
                                {"recognizer", "phonetic"},
                                {"shape_set", "rhubarb_basic"}})
                            .value("job_id")
                            .toString();
    const QJsonObject done = run.settled(job);
    const QJsonObject failure = done.value("failure").toObject();
    require(done.value("status") == "failed" &&
                failure.value("code") == "recognizer_failed" &&
                failure.value("cause") == mode.cause &&
                done.value("outputs").toObject().value("directory").isNull() &&
                !QFileInfo::exists(run.jobDirectory(job)),
            mode.dialog);
  }
}

void cancelReportsAfterExit(Session& run) {
  const QString job =
      answer(*run.dispatcher, "lipsync.analyze",
             {{"document_id", run.document},
              {"expected_revision",
               run.context->document(run.document).revisionText()},
              {"audio", QJsonObject{{"kind", "source"}, {"level_id", run.level}}},
              {"dialog_text", "fake:hang"},
              {"recognizer", "phonetic"},
              {"shape_set", "rhubarb_basic"}})
          .value("job_id")
          .toString();
  // The first step starts the program.
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < 300)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
  const QJsonObject busy = run.analyze("fake:ok");
  require(busy.value("error").toObject().value("code") == "audio_busy",
          "A second analysis was admitted while one ran");
  const QJsonObject canceled =
      answer(*run.dispatcher, "job.cancel", {{"job_id", job}});
  require(canceled.value("status") == "canceled" &&
              canceled.value("cancellation").toObject().value("effective") ==
                  true &&
              canceled.value("termination").toObject().value("mode") == "forced" &&
              !QFileInfo::exists(run.jobDirectory(job)),
          "A canceled analysis was not reported after its program's exit");
}

void unavailableReasons(Session& run) {
  const auto reason = [&run](const QString& recognizer) {
    const QJsonObject response = run.analyze("", recognizer);
    return response.value("error").toObject().value("details").toObject().value(
        "reason").toString();
  };
  const QString configured = run.context->lipsyncToolsDirectory;
  run.context->lipsyncToolsDirectory.clear();
  require(reason("phonetic") == "not_configured",
          "Unconfigured tools were not reported");
  run.context->lipsyncToolsDirectory = run.tools + "-sphinxless";
  writeTree(run.context->lipsyncToolsDirectory, false);
  run.context->runtimeState.reset();
  require(reason("pocketsphinx") == "recognizer_missing",
          "A tree without models offered pocketsphinx");
  run.context->lipsyncToolsDirectory = configured;
  run.context->runtimeState.reset();
  ensureLipsyncProbe(*run.context);
  require(QFile::remove(configured + "/res/words"),
          "Cannot change the pinned tool tree");
  require(reason("phonetic") == "changed",
          "A changed resource did not make the tools unavailable");
}
#endif

void jobStateMachine(const Context& shared) {
#ifndef _WIN32
  const auto run = session(shared);
  analysisCompletes(*run);
  failuresAreTyped(*run);
  cancelReportsAfterExit(*run);
  unavailableReasons(*run);
#else
  Q_UNUSED(shared);
#endif
}

}  // namespace

void runAutomationLipsyncTests(Context& context) {
  strictParsing(context);
  rationalTimingAndDrops(context);
  applyRejections(context);
  jobStateMachine(context);
  std::cout << "automation-lipsync-test: parsing, rational timing, apply and "
               "analysis jobs PASS\n";
}

}  // namespace GroundzeroAutomation
