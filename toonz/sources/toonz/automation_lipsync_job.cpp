#include "automation_lipsync.h"

#include "automation_audio.h"
#include "automation_audio_job.h"
#include "automation_files.h"
#include "automation_helper_launch.h"
#include "automation_runtime.h"

#include "tsound_io.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QThread>

#include <algorithm>
#include <memory>

namespace GroundzeroAutomation {
namespace {

constexpr int MaxDialogBytes    = 65536;
constexpr qint64 MaxOutputBytes = 1024 * 1024;
constexpr int DefaultDeadlineMs = 120000;
constexpr int MinimumDeadlineMs = 10000;
constexpr int MaximumDeadlineMs = 600000;
const char InputFile[]          = "input.wav";
const char DialogFile[]         = "dialog.txt";
const char OutputFile[]         = "output.json";

QString hexOf(const QByteArray& digest) {
  return QString::fromLatin1(digest.toHex());
}

Error unavailable(const QString& reason, const QString& recognizer) {
  return Error("recognizer_unavailable",
               "Lip sync cannot be analysed now (" + reason + "). " +
                   configuredProgramHint(reason),
               {{"reason", reason}, {"recognizer", recognizer}});
}

// R-PROG-12 for an analysis: Rhubarb is usable, contained, qualified, and the
// recognizer's models are there.
void requireAnalysisTools(Context& context, const QString& recognizer) {
  QString reason = lipsyncToolsRunReason(context);
  if (reason.isEmpty() && recognizer == "pocketsphinx" &&
      !lipsyncProbeResult(context)->pocketsphinx)
    reason = "recognizer_missing";
  if (!reason.isEmpty()) throw unavailable(reason, recognizer);
}

// The input file the program reads: the audio written through the native WAV
// writer and read back through the bounded parser, which must find the
// track's own samples. Returns the PCM digest.
QString stageInput(const QString& directory, const TSoundTrackP& track) {
  const QString path = QDir(directory).filePath(InputFile);
  try {
    TSoundTrackWriter::save(TFilePath(path.toStdWString()), track);
  } catch (const TException& error) {
    throw Error("io_error", QString::fromStdWString(error.getMessage()));
  }
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    throw Error("io_error", "The staged input.wav cannot be read back.");
  const QByteArray bytes = file.readAll();
  AutomationAudioInfo info;
  try {
    info = parseAutomationAudio(bytes);
  } catch (const Error& error) {
    throw Error("io_error",
                "The staged input.wav does not parse: " + error.message);
  }
  if (info.container != "wav" || !info.canonical.isEmpty() ||
      info.pcmSha256 != automationTrackSha256(track))
    throw Error("io_error",
                "The staged input.wav does not hold the audio's samples.");
  return QString::fromLatin1(info.pcmSha256);
}

void stageDialog(const QString& directory, const QByteArray& text) {
  QFile file(QDir(directory).filePath(DialogFile));
  if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
      file.write(text) != text.size() || !file.flush())
    throw Error("io_error", "The dialog text cannot be written.");
}

class LipsyncAnalysisJob final : public AudioProgramJob {
public:
  QString recognizer;
  QString shapeSet;
  bool hasDialog = false;
  QJsonObject link;
  QString inputPcmSha256;
  QString dialogSha256;
  int threads = 1;
  QString rhubarbSha256;
  QString resourcesDigest;
  QString version;
  QJsonObject registered;

  QJsonValue result(Context& owner, const QJsonObject& params) override;

protected:
  int advance() override;

private:
  void requireTools();
  void readOutput();
};

// R-PROG-4: the pinned files are checked again before every run.
void LipsyncAnalysisJob::requireTools() {
  requireAnalysisTools(*context, recognizer);
  const LipsyncProbe& probe = *lipsyncProbeResult(*context);
  rhubarbSha256             = probe.tree.executables.first().sha256;
  resourcesDigest           = probe.tree.resourcesDigest;
  version                   = probe.version;
}

int LipsyncAnalysisJob::advance() {
  if (!hasProgram()) {
    requireTools();
    ProgramRun run;
    run.kind        = HelperKinds::ProgramRhubarb;
    run.refusalCode = "recognizer_unavailable";
    run.program = lipsyncProbeResult(*context)->tree.executablePath("rhubarb");
    run.arguments   = lipsyncRhubarbArguments(recognizer, shapeSet, hasDialog,
                                              threads);
    run.directory   = directory;
    run.deadlineMs  = remainingMs();
    run.outputFiles = {{OutputFile, MaxOutputBytes}};
    startProgram(run);
    return AudioJobPollMs;
  }
  if (programRunning()) return AudioJobPollMs;
  if (!programCause().isEmpty()) {
    endForProgram("recognizer_failed", "analyze", true, "rhubarb");
    return -1;
  }
  releaseProgram();
  readOutput();
  return -1;
}

// The result is read only from the job directory, size-checked first, and
// only through the strict Rhubarb JSON parser (R-PROG-11).
void LipsyncAnalysisJob::readOutput() {
  QFile file(QDir(directory).filePath(OutputFile));
  if (!file.open(QIODevice::ReadOnly) || file.size() > MaxOutputBytes) {
    fail("recognizer_failed", "malformed_output", "analyze",
         "Rhubarb left no result of an admitted size.");
    return;
  }
  const QByteArray bytes = file.read(MaxOutputBytes + 1);
  file.close();
  try {
    registered = registerRhubarbAnalysis(bytes, shapeSet, recognizer, link);
  } catch (const Error& error) {
    fail("recognizer_failed",
         error.code == "resource_limit" ? "output_limit" : "malformed_output",
         "analyze", error.message);
    return;
  }
  end(AudioJobState::Completed);
}

QJsonValue LipsyncAnalysisJob::result(Context&, const QJsonObject&) {
  if (!completed())
    throw Error("result_unavailable",
                state == AudioJobState::Running
                    ? "The job has not finished; poll job.status."
                    : "The job did not complete and has no result.",
                {{"status", statusText()}});
  return QJsonObject{{"job_id", common.id},
                     {"kind", common.kind},
                     {"status", "completed"},
                     {"label", "externally_generated"},
                     {"analysis_id", registered.value("analysis_id")},
                     {"digest", registered.value("digest")},
                     {"cue_count", registered.value("cue_count")},
                     {"shapes_used", registered.value("shapes_used")},
                     {"recognizer", recognizer},
                     {"rhubarb", QJsonObject{{"sha256", rhubarbSha256},
                                             {"res_digest", resourcesDigest},
                                             {"version", version}}},
                     {"input_pcm_sha256", inputPcmSha256},
                     {"dialog_sha256", dialogSha256},
                     {"link", link}};
}

}  // namespace

QStringList lipsyncRhubarbArguments(const QString& recognizer,
                                    const QString& shapeSet, bool dialog,
                                    int threads) {
  QStringList arguments{"--machineReadable",
                        "--exportFormat",
                        "json",
                        "--recognizer",
                        recognizer,
                        "--extendedShapes",
                        shapeSet == "rhubarb_extended" ? "GHX" : ""};
  if (dialog) arguments << "--dialogFile" << DialogFile;
  arguments << "--threads" << QString::number(threads) << "--output"
            << OutputFile << InputFile;
  return arguments;
}

int lipsyncRhubarbThreads(int cores) {
  return std::max(1, std::min(4, cores / 2));
}

QJsonValue automationAnalyzeLipsync(Context& context,
                                    const QJsonObject& params) {
  Document& document       = automationAudioDocument(context, params);
  const QString recognizer = requiredString(params, "recognizer");
  const QString shapeSet   = requiredString(params, "shape_set");
  const QString dialog     = params.value("dialog_text").toString();
  const QByteArray dialogBytes = dialog.toUtf8();
  if (dialogBytes.size() > MaxDialogBytes || dialog.contains(QChar::Null))
    throw Error("invalid_params",
                "dialog_text is limited to 65,536 bytes and holds no NUL.");
  if (!params.value("audio").isObject())
    throw Error("invalid_params", "audio must be an object.");
  const int deadline = integerParam(params, "deadline_ms", MinimumDeadlineMs,
                                    MaximumDeadlineMs, DefaultDeadlineMs);
  const LipsyncAudio audio =
      lipsyncAnalysisAudio(document, params.value("audio").toObject());
  requireAnalysisTools(context, recognizer);
  JobRegistry& registry = jobRegistry(context);
  registry.admitAudio();
  auto job                = std::make_shared<LipsyncAnalysisJob>();
  job->context            = &context;
  job->common.id          = registry.newJobId();
  job->common.kind        = "lipsync_analysis";
  job->common.lane        = JobLane::Audio;
  job->common.executor    = "configured_program";
  job->common.documentId  = document.id;
  job->common.revision    = document.revisionText();
  job->common.submittedMs = registry.elapsedMs();
  job->common.request     = QJsonObject{{"audio", params.value("audio")},
                                        {"recognizer", recognizer},
                                        {"shape_set", shapeSet},
                                        {"dialog_bytes", dialogBytes.size()},
                                        {"deadline_ms", deadline}};
  job->deadlineMs         = deadline;
  job->toolClass          = "lipsync_tools";
  job->recognizer         = recognizer;
  job->shapeSet           = shapeSet;
  job->hasDialog          = !dialogBytes.isEmpty();
  job->link               = audio.link;
  job->threads            = lipsyncRhubarbThreads(QThread::idealThreadCount());
  job->dialogSha256 = hexOf(
      QCryptographicHash::hash(dialogBytes, QCryptographicHash::Sha256));
  context.markMutationStarted();
  job->prepareDirectory();
  try {
    job->inputPcmSha256 = stageInput(job->directory, audio.track);
    if (job->hasDialog) stageDialog(job->directory, dialogBytes);
  } catch (...) {
    job->abandon();
    throw;
  }
  registry.add(job);
  job->start();
  return job->record();
}

}  // namespace GroundzeroAutomation
