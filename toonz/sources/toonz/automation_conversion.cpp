// The conversion toolset (contract conversion-production, slice V1): level
// conversions run as jobs on their own lane, each in a helper process the
// worker can kill, verified by a second fresh helper, and published as a new
// level only by a separate revision-bound write.

#include "automation_conversion.h"

#include "automation_drawing.h"
#include "automation_drawing_digest.h"
#include "automation_files.h"
#include "automation_hook.h"
#include "automation_jobs.h"
#include "automation_level_lifecycle.h"
#include "automation_ownership.h"
#include "automation_runtime.h"
#include "automation_scene_shared.h"
#include "automation_shared_parse.h"

#include "tlevel_io.h"
#include "tpalette.h"
#include "trasterimage.h"
#include "ttoonzimage.h"
#include "toonz/levelproperties.h"
#include "toonz/levelset.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <set>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace GroundzeroAutomation {
namespace {

using SceneShared::drawingId;
using SceneShared::newLevelPath;

constexpr int HelperPollMs           = 20;
constexpr int MaxHelperLines         = 4 * ConversionDrawingsPerJob;
constexpr const char* ConversionsDir = "conversions";

QString sha256Hex(const QByteArray& bytes) {
  return QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QString canonicalDigest(const QJsonValue& value) {
  return sha256Hex(QJsonDocument(value.isObject()
                                     ? QJsonDocument(value.toObject())
                                     : QJsonDocument(value.toArray()))
                       .toJson(QJsonDocument::Compact));
}

// The SHA-256 and size of a private file, read through a pinned descriptor.
QString fileDigest(const QString& path, qint64* size = nullptr) {
  QFile file;
  if (openApprovedFile(file, path) != OpenResult::Opened)
    throw Error("io_error", "A private conversion file cannot be read.",
                {{"file", QFileInfo(path).fileName()}});
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!hash.addData(&file))
    throw Error("io_error", "A private conversion file cannot be read.",
                {{"file", QFileInfo(path).fileName()}});
  if (size) *size = file.size();
  return QString::fromLatin1(hash.result().toHex());
}

// Every regular file of a folder, by name, with its digest and size.
QJsonArray folderFiles(const QString& folder) {
  QVector<EntryInfo> entries;
  if (listApprovedDirectory(folder, entries) != ListResult::Listed)
    throw Error("io_error", "A private conversion folder cannot be listed.");
  std::sort(entries.begin(), entries.end(),
            [](const EntryInfo& a, const EntryInfo& b) {
              return a.fileName() < b.fileName();
            });
  QJsonArray files;
  for (const EntryInfo& entry : entries) {
    if (!entry.isFile()) continue;
    qint64 size          = 0;
    const QString digest = fileDigest(entry.absoluteFilePath(), &size);
    files.append(QJsonObject{{"name", entry.fileName()},
                             {"sha256", digest},
                             {"size_bytes", double(size)}});
  }
  return files;
}

QString formatOf(int type) {
  if (type == PLI_XSHLEVEL) return "vector";
  if (type == TZP_XSHLEVEL) return "toonzRaster";
  if (type == OVL_XSHLEVEL) return "rgba8";
  return "unsupported";
}

int typeOf(const QString& format) {
  if (format == "vector") return PLI_XSHLEVEL;
  if (format == "toonzRaster") return TZP_XSHLEVEL;
  return OVL_XSHLEVEL;
}

QString extensionOf(const QString& format) {
  if (format == "vector") return "pli";
  if (format == "toonzRaster") return "tlv";
  return "png";
}

// The level file of a job folder; the helper names them the same way.
TFilePath levelFile(const QString& folder, const QString& format) {
  const QString separator = format == "rgba8" ? ".." : ".";
  return TFilePath(QDir(folder)
                       .filePath("level" + separator + extensionOf(format))
                       .toStdWString());
}

TFrameId frameOf(const QJsonObject& drawing) {
  return TFrameId(drawing.value("number").toInt(),
                  drawing.value("suffix").toString());
}

QJsonArray frameIds(const std::vector<TFrameId>& frames) {
  QJsonArray result;
  for (const TFrameId& frame : frames) result.append(drawingId(frame));
  return result;
}

// ------------------------------------------------------------ the request

// A conversion request after admission: what the job converts and how.
struct Request final {
  QString kind;
  QString documentId;
  QString sourceLevelId;
  QString sourceJobId;
  QString sourceFormat;
  QString outputFormat;
  std::vector<TFrameId> frames;
  QJsonObject settings;
  QJsonObject camera;
  QJsonObject background;
  bool antialias = false;
  QString onFailure;
  int deadlineMs = ConversionDefaultDeadlineMs;
};

// The source drawings of a level, as the snapshot records them.
struct SourceDrawing final {
  TFrameId frame;
  TPointD dpi;
  QString digest;
};

class ConversionJob;
std::shared_ptr<ConversionJob> conversionJob(Context& context,
                                             const QString& id);
// Every parameter of the settings' mode, within its mode's bounds, and none
// of the other mode's (the parameter tables conversion.capabilities lists).
void requireModeSettings(const QJsonObject& settings);

[[noreturn]] void invalidField(const QString& field, const QString& message) {
  throw Error("invalid_params", message, {{"field", field}});
}

// The fields of a source's kind: level_id (and drawings) for a level, job_id
// for an earlier job's input.
void requireSourceFields(const QJsonObject& source) {
  const bool level = source.value("kind") == "level";
  if (level != source.contains("level_id"))
    invalidField("source.level_id",
                 "A level source names level_id; a job_input source does not.");
  if (level == source.contains("job_id"))
    invalidField("source.job_id",
                 "A job_input source names job_id; a level source does not.");
  if (!level && source.contains("drawings"))
    invalidField("source.drawings",
                 "A job_input source converts the earlier job's drawings.");
}

void requireBackgroundFields(const QJsonObject& background) {
  if (background.isEmpty()) return;
  if ((background.value("kind") == "opaque") != background.contains("color"))
    invalidField("background.color",
                 "An opaque background names its color; a transparent one does "
                 "not.");
}

// ---------------------------------------------------------- helper process

// One helper process of a job, polled from the application thread: its
// output lines, its bounds (deadline, memory, output) and how it ended.
class HelperProcess final {
public:
  HelperProcess(Context& context, const QString& directory, const QString& role,
                int deadlineMs)
      : m_deadlineMs(deadlineMs) {
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.remove("GROUNDZERO_AUTOMATION_CONTROL_FD");
    m_process.setProcessEnvironment(environment);
    m_process.setWorkingDirectory(directory);
    m_process.setProcessChannelMode(QProcess::SeparateChannels);
    m_process.setStandardInputFile(QProcess::nullDevice());
    m_process.setStandardErrorFile(QProcess::nullDevice());
    m_process.setProgram(QCoreApplication::applicationFilePath());
    QStringList arguments{"--automation-worker", "--workspace", directory,
                          "--conversion-helper", role};
#ifdef BUILD_UI_PORT_TESTS
    if (!context.childFault.isEmpty())
      arguments << "--test-child-fault" << context.childFault;
#else
    Q_UNUSED(context);
#endif
    m_process.setArguments(arguments);
    m_timer.start();
    m_process.start();
  }
  ~HelperProcess() { kill(); }

  // Read output and check the bounds; true while the helper runs.
  bool poll() {
    if (m_ended) return false;
    m_output += m_process.readAllStandardOutput();
    const qint64 memory = processMemoryBytes(m_process.processId());
    m_peakMemory        = std::max(m_peakMemory, memory);
    if (m_process.state() == QProcess::NotRunning) {
      m_process.waitForFinished(0);
      m_output += m_process.readAllStandardOutput();
      m_cause = exitCause();
      m_ended = true;
      return false;
    }
    if (m_output.size() > ConversionHelperOutputBytes) return breach("crashed");
    if (m_timer.elapsed() > m_deadlineMs) return breach("timeout");
    if (memory > ConversionHelperMemoryBytes) return breach("memory");
    return true;
  }

  void kill() {
    if (m_ended) return;
    m_ended = true;
    m_process.kill();
    m_process.waitForFinished(3000);
  }

  // Empty after a clean exit; crashed, timeout or memory otherwise.
  QString cause() const { return m_cause; }
  qint64 elapsedMs() const { return m_timer.elapsed(); }
  qint64 peakMemory() const { return std::max<qint64>(0, m_peakMemory); }

  // Every complete JSON object line; a line that is not one ends the list.
  QList<QJsonObject> lines() const {
    QList<QJsonObject> result;
    for (const QByteArray& line : m_output.split('\n')) {
      if (line.isEmpty()) continue;
      const QJsonDocument document = QJsonDocument::fromJson(line);
      if (!document.isObject() || result.size() == MaxHelperLines) break;
      result.append(document.object());
    }
    return result;
  }

private:
  bool breach(const QString& cause) {
    m_cause = cause;
    kill();
    return false;
  }

  QString exitCause() const {
    if (m_process.error() == QProcess::FailedToStart) return "crashed";
    if (m_process.exitStatus() == QProcess::CrashExit) return "crashed";
    if (m_process.exitCode() == 124) return "timeout";
    if (m_process.exitCode() == 125) return "memory";
    return m_process.exitCode() == 0 ? QString() : QString("crashed");
  }

  QProcess m_process;
  QElapsedTimer m_timer;
  QByteArray m_output;
  QString m_cause;
  qint64 m_peakMemory = 0;
  int m_deadlineMs    = 0;
  bool m_ended        = false;
};

// ------------------------------------------------------------------ the job

enum class State {
  Converting,
  Verifying,
  Completed,
  Failed,
  Canceled,
  DeadlineExceeded
};

QString stateText(State state) {
  switch (state) {
  case State::Converting:
    return "running";
  case State::Verifying:
    return "finalizing";
  case State::Completed:
    return "completed";
  case State::Failed:
    return "failed";
  case State::Canceled:
    return "canceled";
  case State::DeadlineExceeded:
    return "deadline_exceeded";
  }
  return "failed";
}

// A conversion job: the convert helper, then a fresh verify helper; the
// staged output is completed only once the second pass recorded its digests.
class ConversionJob final : public Job,
                            public std::enable_shared_from_this<ConversionJob> {
public:
  ConversionJob(Context& context, Request request, QString directory)
      : m_context(context)
      , m_request(std::move(request))
      , m_directory(std::move(directory))
      , m_claim(true) {}

  JobCommon common;
  std::vector<SourceDrawing> sources;
  QJsonArray inputFiles;
  QString settingsDigest;

  QString id() const override { return common.id; }
  JobLane lane() const override { return JobLane::Conversion; }
  QString documentId() const override { return common.documentId; }
  bool terminal() const override {
    return m_state != State::Converting && m_state != State::Verifying;
  }
  qint64 reservedBytes() const override {
    return terminal() ? m_storedBytes : ConversionJobStorageBytes;
  }
  const Request& request() const { return m_request; }
  const QString& directory() const { return m_directory; }
  bool completed() const { return m_state == State::Completed; }
  const QJsonArray& stagedFiles() const { return m_stagedFiles; }
  const QJsonArray& verifiedDrawings() const { return m_verified; }
  const QJsonArray& failedDrawings() const { return m_failed; }
  const QJsonValue& palette() const { return m_palette; }

  bool claim() { return m_claim.acquire(m_directory); }

  void start() {
    common.startedMs = now();
    m_clock.start();
    m_helper = std::make_unique<HelperProcess>(m_context, m_directory,
                                               "convert", remainingMs());
    schedule();
  }

  void cancel() override {
    if (!common.cancelRequested) {
      const qint64 asked     = m_interruptMs.load();
      common.cancelRequested = true;
      common.cancelMs        = asked >= 0 ? asked : now();
    }
    if (!terminal()) end(State::Canceled, QJsonValue());
  }

  void interrupt(qint64 requestedMs) override {
    qint64 unset = -1;
    m_interruptMs.compare_exchange_strong(unset, requestedMs);
  }

  QJsonObject record() const override;
  QJsonValue result(Context& context, const QJsonObject& params) override;

  qint64 removeOutputs() override {
    m_claim.release();
    return removeJobDirectory(m_directory);
  }

private:
  qint64 now() const { return jobRegistry(m_context).elapsedMs(); }
  int remainingMs() const {
    return int(
        std::max<qint64>(1000, m_request.deadlineMs - m_clock.elapsed()));
  }

  void schedule() {
    QTimer::singleShot(HelperPollMs, QCoreApplication::instance(),
                       [self = shared_from_this()]() { self->tick(); });
  }

  void tick() {
    if (terminal()) return;
    if (m_clock.elapsed() > m_request.deadlineMs) {
      end(State::DeadlineExceeded, QJsonValue());
    } else if (m_helper && m_helper->poll()) {
      schedule();
      return;
    } else {
      helperEnded();
    }
    jobRegistry(m_context).publish();
    if (!terminal()) schedule();
  }

  void helperEnded();
  void convertEnded(const QList<QJsonObject>& lines);
  void verifyEnded(const QList<QJsonObject>& lines);
  bool storageExceeded();
  void startVerify();
  void fail(const QString& cause, const QString& message, const QString& phase);
  void end(State state, const QJsonValue& failure);
  QJsonObject summary() const;
  QJsonObject row(const QJsonObject& line) const;

  Context& m_context;
  Request m_request;
  QString m_directory;
  OwnershipClaim m_claim;
  State m_state = State::Converting;
  std::unique_ptr<HelperProcess> m_helper;
  QElapsedTimer m_clock;
  std::atomic<qint64> m_interruptMs{-1};
  QList<QJsonObject> m_lines;
  QJsonArray m_failed;
  QJsonArray m_verified;
  QJsonArray m_stagedFiles;
  QJsonValue m_palette;
  bool m_glUsed          = false;
  qint64 m_helperElapsed = 0;
  qint64 m_helperPeak    = 0;
  qint64 m_storedBytes   = 0;
};

std::shared_ptr<ConversionJob> conversionJob(Context& context,
                                             const QString& id) {
  return std::dynamic_pointer_cast<ConversionJob>(
      retainedJobForResult(context, id));
}

void ConversionJob::fail(const QString& cause, const QString& message,
                         const QString& phase) {
  end(State::Failed, QJsonObject{{"code", "conversion_failed"},
                                 {"cause", cause},
                                 {"message", message.left(2048)},
                                 {"phase", phase}});
}

void ConversionJob::end(State state, const QJsonValue& failure) {
  const bool forced = m_helper && m_helper->poll();
  if (m_helper) {
    m_helperElapsed += m_helper->elapsedMs();
    m_helperPeak = std::max(m_helperPeak, m_helper->peakMemory());
    m_helper->kill();
    m_helper.reset();
  }
  if (forced && state != State::Completed)
    common.forced = QStringList{"conversion_helper"};
  m_state        = state;
  common.failure = failure;
  common.endedMs = now();
  if (state != State::Completed) {
    m_stagedFiles = QJsonArray();
    m_verified    = QJsonArray();
    removeApprovedTree(QDir(m_directory).filePath(ConversionFiles::Output));
  }
  m_storedBytes = 0;
  for (const QJsonValue& file : inputFiles)
    m_storedBytes += qint64(file.toObject().value("size_bytes").toDouble());
  for (const QJsonValue& file : m_stagedFiles)
    m_storedBytes += qint64(file.toObject().value("size_bytes").toDouble());
  jobRegistry(m_context).unsettle(common.id);
}

void ConversionJob::helperEnded() {
  const QString cause            = m_helper->cause();
  const QList<QJsonObject> lines = m_helper->lines();
  m_helperElapsed += m_helper->elapsedMs();
  m_helperPeak = std::max(m_helperPeak, m_helper->peakMemory());
  m_helper.reset();
  const QString phase = m_state == State::Converting ? "convert" : "verify";
  if (cause == "timeout") return end(State::DeadlineExceeded, QJsonValue());
  if (!cause.isEmpty())
    return fail(cause,
                "The " + phase + " helper " +
                    (cause == "memory" ? "exceeded its 2 GiB memory bound"
                                       : "ended abnormally") +
                    "; nothing was staged.",
                phase);
  const QJsonObject last = lines.isEmpty() ? QJsonObject() : lines.last();
  if (last.value("status") == "refused")
    return fail(phase == "verify" ? "unverified" : "rejected",
                "The " + phase + " helper refused the job: " +
                    last.value("message").toString(),
                phase);
  if (m_state == State::Converting) return convertEnded(lines);
  verifyEnded(lines);
}

void ConversionJob::convertEnded(const QList<QJsonObject>& lines) {
  QJsonArray converted;
  m_lines.clear();
  for (const QJsonObject& line : lines) {
    if (!line.contains("drawing")) continue;
    m_lines.append(line);
    if (line.value("outcome") == "converted")
      converted.append(line.value("drawing"));
    else
      m_failed.append(line.value("drawing"));
  }
  const QJsonObject last = lines.isEmpty() ? QJsonObject() : lines.last();
  if (last.value("status") != "converted")
    return fail("crashed", "The convert helper wrote no outcome.", "convert");
  m_palette = last.value("palette");
  m_glUsed  = last.value("gl_used").toBool();
  if (!m_failed.isEmpty() && m_request.onFailure == "fail_job")
    return fail("rejected",
                "A drawing could not be converted and on_drawing_failure is "
                "fail_job; job.result is not available, see the drawing's "
                "failure by converting it alone.",
                "convert");
  if (converted.isEmpty())
    return fail("rejected", "No drawing could be converted.", "convert");
  if (storageExceeded()) return;
  QFile verify(QDir(m_directory).filePath(ConversionFiles::Verify));
  const QByteArray bytes =
      QJsonDocument(QJsonObject{{"drawings", converted}}).toJson();
  if (!verify.open(QIODevice::WriteOnly) || verify.write(bytes) != bytes.size())
    return fail("rejected", "The verification request cannot be written.",
                "verify");
  verify.close();
  startVerify();
}

bool ConversionJob::storageExceeded() {
  qint64 bytes = 0;
  QVector<EntryInfo> entries;
  if (listApprovedDirectory(QDir(m_directory).filePath(ConversionFiles::Output),
                            entries) == ListResult::Listed)
    for (const EntryInfo& entry : entries) bytes += entry.size();
  if (bytes <= ConversionJobStorageBytes) return false;
  end(State::Failed, QJsonObject{{"code", "resource_limit"},
                                 {"message",
                                  "The staged output exceeds the 512 MiB job "
                                  "storage bound."},
                                 {"phase", "convert"}});
  return true;
}

void ConversionJob::startVerify() {
  m_state  = State::Verifying;
  m_helper = std::make_unique<HelperProcess>(m_context, m_directory, "verify",
                                             remainingMs());
}

void ConversionJob::verifyEnded(const QList<QJsonObject>& lines) {
  const QJsonObject last = lines.isEmpty() ? QJsonObject() : lines.last();
  if (last.value("status") != "verified")
    return fail("unverified", "The verify helper wrote no verdict.", "verify");
  // The worker records only what it hashes itself; the verify helper's file
  // digests must agree with it.
  QJsonArray files;
  try {
    files = folderFiles(QDir(m_directory).filePath(ConversionFiles::Output));
  } catch (const Error& error) {
    return fail("unverified", error.message, "verify");
  }
  if (files != last.value("files").toArray())
    return fail("unverified",
                "The staged files changed between verification and "
                "admission.",
                "verify");
  m_stagedFiles = files;
  m_verified    = last.value("drawings").toArray();
  end(State::Completed, QJsonValue());
}

QJsonObject ConversionJob::summary() const {
  QJsonArray staged;
  for (const QJsonValue& file : m_stagedFiles)
    staged.append(QJsonObject{{"name", file.toObject().value("name")},
                              {"sha256", file.toObject().value("sha256")}});
  const bool raster = m_request.kind == "rasterize";
  QJsonValue background;
  // Probe P-9: the OpenGL readback is premultiplied and the native PNG
  // writer stores it straight, so a transparent ground stays transparent.
  if (raster && m_request.outputFormat == "rgba8")
    background =
        m_request.background.value("kind") == "transparent"
            ? QJsonObject{{"alpha", "straight"}, {"color", QJsonValue()}}
            : QJsonObject{{"alpha", "opaque"},
                          {"color", m_request.background.value("color")}};
  return {{"kind", common.kind},
          {"settings_sha256", settingsDigest},
          {"input_sha256", common.snapshotManifest},
          {"output_format", m_request.outputFormat},
          {"palette", m_palette.isObject() ? m_palette : QJsonValue()},
          {"background", background},
          {"antialias_applied",
           raster ? QJsonValue(m_request.antialias) : QJsonValue()},
          {"gl_used", m_glUsed},
          {"helper", QJsonObject{{"elapsed_ms", double(m_helperElapsed)},
                                 {"peak_memory_bytes", double(m_helperPeak)}}},
          {"staged", m_state == State::Completed},
          {"staged_files", staged},
          {"discarded", false}};
}

QJsonObject ConversionJob::record() const {
  const QJsonObject limits{{"deadline_ms", m_request.deadlineMs},
                           {"storage_reserved_bytes", double(reservedBytes())},
                           {"cancel_grace_ms", CancelGraceMs}};
  int done = 0;
  for (const QJsonObject& line : m_lines)
    if (line.contains("drawing")) ++done;
  const QJsonObject progress{{"unit", "drawings"},
                             {"done", done},
                             {"total", int(m_request.frames.size())}};
  const QJsonObject outputs{{"directory", QJsonValue()},
                            {"artifact_count", 0},
                            {"result_rows", int(m_lines.size())}};
  QJsonObject result = commonRecord(m_context, common, stateText(m_state),
                                    terminal(), limits, progress, outputs);
  result.insert("executor", "conversion_helper");
  result.insert("conversion",
                QJsonObject{{"source_level_id",
                             m_request.sourceLevelId.isEmpty()
                                 ? QJsonValue()
                                 : QJsonValue(m_request.sourceLevelId)},
                            {"output_format", m_request.outputFormat},
                            {"settings_sha256", settingsDigest},
                            {"converted", int(m_verified.size())},
                            {"failed", int(m_failed.size())},
                            {"staged", m_state == State::Completed}});
  return result;
}

QJsonObject ConversionJob::row(const QJsonObject& line) const {
  QJsonObject output;
  if (line.value("outcome") == "converted") {
    output = line.value("output").toObject();
    for (const QJsonValue& value : m_verified)
      if (value.toObject().value("drawing") == line.value("drawing")) {
        const QJsonObject verified = value.toObject();
        for (const char* key : {"content_digest", "strokes", "control_points",
                                "width", "height", "dpi"})
          output.insert(key, verified.value(key));
      }
    output.insert("ink_pixels", QJsonValue());
  }
  QString palette = "not_applicable";
  if (m_request.kind == "vectorize")
    palette = m_request.sourceFormat == "toonzRaster" ? "source_style_ids_kept"
                                                      : "new_palette";
  else if (m_request.outputFormat == "toonzRaster")
    palette = "source_style_ids_kept";
  return {
      {"drawing", line.value("drawing")},
      {"outcome", line.value("outcome")},
      {"failure",
       line.value("failure").isObject() ? line.value("failure") : QJsonValue()},
      {"losses", line.value("losses").toArray()},
      {"output", output.isEmpty() ? QJsonValue() : QJsonValue(output)},
      {"preserved", QJsonObject{{"drawing_id", true}, {"palette", palette}}},
      {"preview_artifact_id", QJsonValue()},
      {"source", line.value("source")}};
}

QJsonValue ConversionJob::result(Context&, const QJsonObject& params) {
  if (m_state != State::Completed)
    throw Error("result_unavailable",
                "Conversion results are readable once the job completed.",
                {{"status", stateText(m_state)}, {"failure", common.failure}});
  const int total  = m_lines.size();
  const int offset = integerParam(params, "offset", 0, 65536, 0);
  const int limit =
      integerParam(params, "limit", 1, ConversionResultRowsPerPage,
                   ConversionResultRowsPerPage);
  const int end = std::min(offset + limit, total);
  QJsonArray rows;
  for (int index = offset; index < end; ++index)
    rows.append(row(m_lines.at(index)));
  return QJsonObject{
      {"job_id", common.id},
      {"kind", common.kind},
      {"status", stateText(m_state)},
      {"complete", m_failed.isEmpty()},
      {"reasons",
       m_failed.isEmpty() ? QJsonArray() : QJsonArray{"drawings_failed"}},
      {"summary", summary()},
      {"rows", rows},
      {"total_rows", total},
      {"offset", offset},
      {"next_offset", end < total ? QJsonValue(end) : QJsonValue()},
      {"source_revision", common.revision}};
}

// ---------------------------------------------------------------- admission

// A drawing level of the document: vector, Toonz raster or RGBA.
TXshSimpleLevel* sourceLevel(Document& document, const QString& handle) {
  TXshSimpleLevel* level = document.level(handle)->getSimpleLevel();
  if (!level || formatOf(level->getType()) == "unsupported")
    throw Error("unsupported_type",
                "Only vector, Toonz raster and RGBA levels convert.",
                {{"level_id", handle}});
  return level;
}

[[noreturn]] void refuseDrawings(const QString& code, const QString& message,
                                 const std::vector<TFrameId>& frames) {
  throw Error(code, message, {{"drawings", frameIds(frames)}});
}

std::vector<TFrameId> requestedFrames(TXshSimpleLevel& level,
                                      const QJsonObject& source) {
  const std::vector<TFrameId> all = level.getFids();
  if (!source.contains("drawings")) {
    if (all.empty())
      throw Error("missing_drawing", "The level has no drawings.");
    if (int(all.size()) > ConversionDrawingsPerJob)
      throw Error(
          "resource_limit",
          "A job converts at most 256 drawings; list the drawings "
          "of each job in source.drawings.",
          {{"limit", "drawings_per_job"}, {"drawings", int(all.size())}});
    return all;
  }
  std::vector<TFrameId> frames, missing;
  std::set<TFrameId> seen;
  for (const QJsonValue& value : source.value("drawings").toArray()) {
    const TFrameId frame = frameOf(value.toObject());
    if (!seen.insert(frame).second)
      throw Error("invalid_params", "A drawing is listed twice.",
                  {{"drawing", drawingId(frame)}});
    if (std::find(all.begin(), all.end(), frame) == all.end())
      missing.push_back(frame);
    frames.push_back(frame);
  }
  if (!missing.empty())
    refuseDrawings("missing_drawing", "The level lacks these drawings.",
                   missing);
  std::sort(frames.begin(), frames.end());
  return frames;
}

void requireSourceFormat(const QString& kind, const QString& format) {
  const bool vectorize = kind == "vectorize";
  if (vectorize ? format != "vector" : format == "vector") return;
  throw Error("unsupported_type",
              vectorize ? "Vectorize converts RGBA or Toonz raster levels."
                        : "Rasterize converts vector levels.",
              {{"format", format}});
}

// The lane, retention and storage checks every job start passes before
// anything is created.
void admitLane(Context& context) {
  JobRegistry& registry = jobRegistry(context);
  const QString active  = registry.active(JobLane::Conversion);
  if (!active.isEmpty())
    throw Error("conversion_busy",
                "Wait for the active conversion job to finish or cancel it.",
                {{"active_job_id", active}, {"lane", "conversion"}});
  if (registry.retained(JobLane::Conversion) >= JobsPerLane)
    throw Error("resource_limit", retentionMessage(JobLane::Conversion),
                retentionDetails(context, JobLane::Conversion));
  if (registry.reservedBytes(JobLane::Conversion) + ConversionJobStorageBytes >
      ConversionLaneStorageBytes)
    throw Error("resource_limit",
                "The conversion lane's 2 GiB of staged storage is in use; "
                "release finished jobs with job.discard.",
                {{"limit", "lane_storage_bytes"},
                 {"reserved_bytes",
                  double(registry.reservedBytes(JobLane::Conversion))}});
#ifdef _WIN32
  // A helper polls its parent and ends with it; Windows has no such poll,
  // so there only the worker's owned job object ends helpers with it.
  if (!context.helpersContained())
    throw Error("unsupported_containment",
                "On Windows conversion helpers need the supported MCP "
                "adapter's contained worker launch, which ends them with the "
                "worker.");
#endif
}

QJsonObject settingsOf(const QJsonObject& params, const QString& kind) {
  if (kind == "vectorize") return params.value("settings").toObject();
  QJsonObject settings{{"output_format", params.value("output_format")},
                       {"camera", params.value("camera")},
                       {"antialias", params.value("antialias")}};
  if (params.contains("background"))
    settings.insert("background", params.value("background"));
  return settings;
}

void requireRasterOutput(Context& context, const QJsonObject& params) {
  requireBackgroundFields(params.value("background").toObject());
  const QJsonObject camera = params.value("camera").toObject();
  if (qint64(camera.value("width").toInt()) * camera.value("height").toInt() >
      16777216)
    throw Error("resource_limit", "The camera exceeds 16,777,216 pixels.",
                {{"limit", "output_raster_pixels"}});
  const QString format         = params.value("output_format").toString();
  const QJsonObject background = params.value("background").toObject();
  if (format == "toonzRaster" && !background.isEmpty())
    throw Error("invalid_params",
                "Toonz raster output has no background: paint 0 is "
                "transparent. Leave background out.",
                {{"field", "background"}});
  if (format != "rgba8") return;
  if (background.isEmpty())
    throw Error("invalid_params", "RGBA output needs an explicit background.",
                {{"field", "background"}});
  ensureGraphicsProbe(context);
  if (!graphicsState(context).usable())
    throw Error("render_unavailable",
                "This worker has no usable OpenGL context; RGBA "
                "rasterization needs it.",
                {{"cause", "gl_unavailable"}});
}

Request readRequest(Context& context, const QString& kind,
                    const QJsonObject& params) {
  Request request;
  request.kind       = kind;
  request.documentId = requiredString(params, "document_id");
  request.onFailure  = params.value("on_drawing_failure").toString();
  request.deadlineMs =
      integerParam(params, "deadline_ms", 10000, ConversionMaxDeadlineMs,
                   ConversionDefaultDeadlineMs);
  request.settings = settingsOf(params, kind);
  requireSourceFields(params.value("source").toObject());
  if (kind == "vectorize") requireModeSettings(request.settings);
  if (kind == "rasterize") {
    requireRasterOutput(context, params);
    request.outputFormat = params.value("output_format").toString();
    request.camera       = params.value("camera").toObject();
    request.background   = params.value("background").toObject();
    request.antialias    = params.value("antialias").toBool();
  } else {
    request.outputFormat = "vector";
  }
  return request;
}

QString createJobDirectory(Context& context, const QString& id) {
  const QString parent = QDir(context.workspace()).filePath(ConversionsDir);
  QString directory;
  try {
    directory = context.resolvePath(QDir(parent).filePath(id), true);
  } catch (const Error&) {
    throw Error("io_error", "The worker's conversion folder is unavailable.");
  }
  for (const char* folder : {ConversionFiles::Input, ConversionFiles::Output})
    if (!QDir().mkpath(QDir(directory).filePath(folder)))
      throw Error("io_error", "Cannot create the conversion job folder.");
  return directory;
}

// Write the source drawings with the worker's own level writer; a clone of
// each drawing keeps the document's images untouched.
void writeSnapshot(TXshSimpleLevel& level, const std::vector<TFrameId>& frames,
                   const QString& folder) {
  const QString format = formatOf(level.getType());
  TLevelWriterP writer(levelFile(folder, format));
  if (!writer)
    throw Error("io_error", "The native level writer is unavailable.");
  TPaletteP palette;
  if (level.getPalette() && format != "rgba8") {
    palette = level.getPalette()->clone();
    writer->setPalette(palette.getPointer());
  }
  for (const TFrameId& frame : frames) {
    const TImageP source = level.getFrame(frame, false);
    if (!source)
      throw Error("missing_drawing", "A source drawing cannot be read.",
                  {{"drawing", drawingId(frame)}});
    const TImageP image(source->cloneImage());
    if (palette) image->setPalette(palette.getPointer());
    writer->getFrameWriter(frame)->save(image);
  }
}

std::vector<SourceDrawing> sourceDrawings(TXshSimpleLevel& level,
                                          const std::vector<TFrameId>& frames) {
  std::vector<SourceDrawing> drawings;
  for (const TFrameId& frame : frames)
    drawings.push_back({frame, level.getDpi(frame),
                        drawingContentDigest(level.getFrame(frame, false))});
  return drawings;
}

QJsonArray sourceEntries(const std::vector<SourceDrawing>& drawings) {
  QJsonArray entries;
  for (const SourceDrawing& drawing : drawings)
    entries.append(QJsonObject{{"number", drawing.frame.getNumber()},
                               {"suffix", drawing.frame.getLetter()},
                               {"dpi_x", drawing.dpi.x},
                               {"dpi_y", drawing.dpi.y},
                               {"content_digest", drawing.digest}});
  return entries;
}

void writeRequestFile(const ConversionJob& job) {
  const Request& request = job.request();
  QJsonObject file{{"kind", request.kind},
                   {"source_format", request.sourceFormat},
                   {"output_format", request.outputFormat},
                   {"settings", request.settings},
                   {"drawings", sourceEntries(job.sources)},
                   {"on_drawing_failure", request.onFailure},
                   {"deadline_ms", request.deadlineMs},
                   {"antialias", request.antialias}};
  if (request.kind == "rasterize") {
    file.insert("camera", request.camera);
    file.insert("background", request.background);
  }
  QFile output(QDir(job.directory()).filePath(ConversionFiles::Request));
  const QByteArray bytes = QJsonDocument(file).toJson();
  if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size())
    throw Error("io_error", "Cannot write the conversion request.");
}

// The source of a job: a level of the document, written as the snapshot, or
// the frozen input of an earlier job of this worker, linked and re-hashed.
void snapshotLevel(Document& document, ConversionJob& job,
                   const QJsonObject& source) {
  const QString handle   = requiredString(source, "level_id");
  TXshSimpleLevel* level = sourceLevel(document, handle);
  Request& request       = const_cast<Request&>(job.request());
  request.sourceLevelId  = handle;
  request.sourceFormat   = formatOf(level->getType());
  writeSnapshot(*level, request.frames,
                QDir(job.directory()).filePath(ConversionFiles::Input));
  job.sources = sourceDrawings(*level, request.frames);
}

// A second name for a private file on the same volume; false where the
// platform or the volume has none, and the caller copies instead.
bool hardLink(const QString& from, const QString& to) {
#ifdef _WIN32
  Q_UNUSED(from);
  Q_UNUSED(to);
  return false;
#else
  return ::link(QFile::encodeName(from).constData(),
                QFile::encodeName(to).constData()) == 0;
#endif
}

void linkJobInput(Context& context, ConversionJob& job,
                  const ConversionJob& earlier) {
  const QString from =
      QDir(earlier.directory()).filePath(ConversionFiles::Input);
  const QString to = QDir(job.directory()).filePath(ConversionFiles::Input);
  const QJsonArray files = folderFiles(from);
  if (files != earlier.inputFiles)
    throw Error("source_changed",
                "The earlier job's input snapshot no longer matches its "
                "recorded digests.",
                {{"job_id", earlier.id()}});
  for (const QJsonValue& value : files) {
    const QString name = value.toObject().value("name").toString();
    if (!hardLink(QDir(from).filePath(name), QDir(to).filePath(name)) &&
        !QFile::copy(QDir(from).filePath(name), QDir(to).filePath(name)))
      throw Error("io_error", "Cannot reuse the earlier job's input.");
  }
  Q_UNUSED(context);
  Request& request      = const_cast<Request&>(job.request());
  request.sourceLevelId = earlier.request().sourceLevelId;
  request.sourceFormat  = earlier.request().sourceFormat;
  request.frames        = earlier.request().frames;
  job.sources           = earlier.sources;
}

std::shared_ptr<ConversionJob> earlierJob(Context& context,
                                          const QJsonObject& source,
                                          const QString& kind) {
  const QString id = requiredString(source, "job_id");
  const auto job   = conversionJob(context, id);
  if (!job)
    throw Error("unknown_job",
                "The job is not a conversion job of this "
                "worker.",
                {{"job_id", id}, {"reason", "not_conversion"}});
  requireSourceFormat(kind, job->request().sourceFormat);
  return job;
}

std::vector<TFrameId> planFrames(Document& document, const QJsonObject& source,
                                 const QString& kind) {
  if (source.value("kind") == "job_input") return {};
  TXshSimpleLevel* level =
      sourceLevel(document, requiredString(source, "level_id"));
  requireSourceFormat(kind, formatOf(level->getType()));
  std::vector<TFrameId> frames = requestedFrames(*level, source);
  if (kind == "vectorize") {
    std::vector<TFrameId> beyond;
    for (const TFrameId& frame : frames)
      if (frame.getNumber() > ConversionMaxVectorFrameNumber)
        beyond.push_back(frame);
    if (!beyond.empty())
      refuseDrawings("unsupported_drawing_id",
                     "Vector levels number drawings up to 65535.", beyond);
  }
  return frames;
}

QJsonValue submit(Context& context, const QString& kind,
                  const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  const QJsonObject source = params.value("source").toObject();
  Request request          = readRequest(context, kind, params);
  request.frames           = planFrames(document, source, kind);
  std::shared_ptr<ConversionJob> earlier;
  if (source.value("kind") == "job_input")
    earlier = earlierJob(context, source, kind);
  admitLane(context);
  JobRegistry& registry = jobRegistry(context);
  const QString id      = registry.newJobId();
  const QString folder  = createJobDirectory(context, id);
  auto job = std::make_shared<ConversionJob>(context, request, folder);
  if (!job->claim()) {
    removeApprovedTree(folder);
    throw Error("io_error", "Cannot claim the conversion job folder.");
  }
  try {
    if (earlier)
      linkJobInput(context, *job, *earlier);
    else
      snapshotLevel(document, *job, source);
    writeRequestFile(*job);
    job->inputFiles =
        folderFiles(QDir(folder).filePath(ConversionFiles::Input));
  } catch (...) {
    job->removeOutputs();
    throw;
  }
  job->settingsDigest    = canonicalDigest(job->request().settings);
  job->common.id         = id;
  job->common.kind       = kind;
  job->common.lane       = JobLane::Conversion;
  job->common.documentId = document.id;
  job->common.revision   = document.revisionText();
  job->common.request    = params;
  job->common.request.remove("operation_id");
  job->common.snapshotManifest = canonicalDigest(job->inputFiles);
  job->common.submittedMs      = registry.elapsedMs();
  context.markMutationStarted();
  registry.add(job);
  job->start();
  return job->record();
}

// ------------------------------------------------------------------ publish

// The verified staged level, loaded as a new level of the document.
std::unique_ptr<TXshSimpleLevel> loadStaged(Context& context,
                                            Document& document,
                                            const ConversionJob& job,
                                            const QString& name,
                                            const QJsonArray& drawings) {
  const QString format = job.request().outputFormat;
  const QString folder =
      QDir(job.directory()).filePath(ConversionFiles::Output);
  if (folderFiles(folder) != job.stagedFiles())
    throw Error("invalid_artifact",
                "A staged file no longer matches the digest its verification "
                "recorded; nothing was published.",
                {{"job_id", job.id()}});
  TLevelReaderP reader(levelFile(folder, format));
  const TLevelP info = reader ? reader->loadInfo() : TLevelP();
  if (!info)
    throw Error("invalid_artifact", "The staged level cannot be read.");
  auto level = std::make_unique<TXshSimpleLevel>(name.toStdWString());
  level->setScene(document.scene.get());
  level->setType(typeOf(format));
  level->setPath(newLevelPath(context, extensionOf(format)), true);
  TPaletteP palette = info->getPalette() && format != "rgba8"
                          ? TPaletteP(info->getPalette()->clone())
                          : TPaletteP();
  if (palette) level->setPalette(palette.getPointer());
  for (const QJsonValue& value : drawings) {
    const QJsonObject verified = value.toObject();
    const TFrameId frame       = frameOf(verified.value("drawing").toObject());
    const TImageReaderP frameReader = reader->getFrameReader(frame);
    const TImageP image = frameReader ? frameReader->load() : TImageP();
    if (!image)
      throw Error("invalid_artifact", "A staged drawing cannot be decoded.");
    if (palette) image->setPalette(palette.getPointer());
    if (drawingContentDigest(image) !=
        verified.value("content_digest").toString())
      throw Error("invalid_artifact",
                  "A staged drawing differs from its verified digest.",
                  {{"drawing", drawingId(frame)}});
    level->setFrame(frame, image);
  }
  if (format != "vector" && !drawings.isEmpty()) {
    const QJsonObject first     = drawings.first().toObject();
    const double dpi            = first.value("dpi").toDouble();
    LevelProperties* properties = level->getProperties();
    properties->setDpiPolicy(LevelProperties::DP_CustomDpi);
    properties->setDpi(dpi);
    properties->setImageDpi(TPointD(dpi, dpi));
    properties->setImageRes(TDimension(first.value("width").toInt(),
                                       first.value("height").toInt()));
  }
  level->setDirtyFlag(true);
  validateDrawingProfile(level.get());
  return level;
}

// The drawings to publish under failed_drawings: all verified ones; refuse
// a job with failed drawings unless they are to be omitted.
QJsonArray publishedDrawings(const ConversionJob& job,
                             const QString& failedPolicy) {
  if (!job.failedDrawings().isEmpty() && failedPolicy == "refuse")
    throw Error("missing_drawing",
                "Some drawings of the job failed; publish with "
                "failed_drawings omit to leave them out.",
                {{"drawings", job.failedDrawings()}});
  return job.verifiedDrawings();
}

// The source level a retarget rewrites: still in this document with the
// content the job's snapshot recorded.
TXshSimpleLevel* retargetSource(Document& document, const ConversionJob& job) {
  const QString handle = job.request().sourceLevelId;
  if (handle.isEmpty() || job.documentId() != document.id)
    throw Error("unsupported_target",
                "Only a job whose source is a level of this document can "
                "retarget exposures.",
                {{"reason", "no_source_level"}});
  TXshSimpleLevel* level = sourceLevel(document, handle);
  for (const SourceDrawing& drawing : job.sources) {
    const TImageP image = level->getFrame(drawing.frame, false);
    if (!image || drawingContentDigest(image) != drawing.digest)
      throw Error("source_changed",
                  "The source level changed since the job's snapshot; "
                  "publish without retargeting or convert again.",
                  {{"drawing", drawingId(drawing.frame)}});
  }
  return level;
}

void requireExposedPublished(const LevelUsage& usage,
                             const std::set<TFrameId>& published) {
  std::vector<TFrameId> missing;
  for (const LevelUsageColumn& column : usage.columns)
    for (int row : column.rows) {
      const TFrameId frame = column.column->getCell(row).m_frameId;
      if (!published.count(frame) &&
          std::find(missing.begin(), missing.end(), frame) == missing.end())
        missing.push_back(frame);
    }
  if (!missing.empty())
    refuseDrawings("missing_drawing",
                   "These exposed drawings are not in the published output; "
                   "they would be left without a drawing.",
                   missing);
}

QJsonArray omittedDrawings(const ConversionJob& job,
                           const QString& failedPolicy) {
  return failedPolicy == "omit" ? job.failedDrawings() : QJsonArray();
}

QJsonValue publish(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  const auto job     = conversionJob(context, requiredString(params, "job_id"));
  if (!job)
    throw Error("unknown_job", "The job is not a conversion job.",
                {{"reason", "not_conversion"}});
  if (!job->completed())
    throw Error("result_unavailable",
                "Only a completed conversion job has staged output.",
                {{"status", job->record().value("status")}});
  const QString name = params.value("name").toString();
  if (document.scene->getLevelSet()->getLevel(name.toStdWString()))
    throw Error("name_conflict", "A level with that name already exists.",
                {{"name", name}});
  const QString failedPolicy = params.value("failed_drawings").toString();
  const QJsonArray drawings  = publishedDrawings(*job, failedPolicy);
  const bool retarget =
      params.value("exposures") == "retarget_source_exposures";
  LevelUsage usage;
  if (retarget) {
    usage = scanLevelUsage(document, retargetSource(document, *job));
    requireEditableUsage(document, usage);
  }
  auto level = loadStaged(context, document, *job, name, drawings);
  std::set<TFrameId> published;
  for (const TFrameId& frame : level->getFids()) published.insert(frame);
  if (retarget) requireExposedPublished(usage, published);
  requireAssetGrowth(*document.scene, automationLevelBytes(*level),
                     level->getFrameCount(), 1);
  TLevelSet* cast = document.scene->getLevelSet();
  if (!cast->insertLevel(level.get()))
    throw Error("native_error", "The native cast refused the new level.");
  try {
    validateAutomationHooks(*document.scene);
  } catch (...) {
    cast->removeLevel(level.get(), false);
    throw;
  }
  context.markMutationStarted();
  TXshSimpleLevel* added = level.release();
  QJsonObject retargeted{{"cells", 0}, {"columns", 0}};
  if (retarget)
    retargeted = {{"cells", double(rewriteLevelUsage(usage, added))},
                  {"columns", int(usage.columns.size())}};
  QJsonArray files;
  for (const QJsonValue& file : job->stagedFiles()) files.append(file);
  return QJsonObject{
      {"changed", true},
      {"job_id", job->id()},
      {"level", QJsonObject{{"level_id", document.idForLevel(added)},
                            {"name", name},
                            {"format", job->request().outputFormat},
                            {"drawings", frameIds(added->getFids())}}},
      {"exposures_retargeted", retargeted},
      {"omitted_drawings", omittedDrawings(*job, failedPolicy)},
      {"publication_manifest", QJsonObject{{"atomic", "single_cast_insert"},
                                           {"verified", true},
                                           {"files", files}}},
      {"source_level_changed_since_snapshot",
       retarget ? QJsonValue(false) : QJsonValue()}};
}

// ------------------------------------------------------------- capabilities

QJsonObject parameter(const QString& name, const QString& kind, double minimum,
                      double maximum, const QJsonValue& fallback,
                      const QString& unit, const QString& mapping) {
  return {{"name", name},
          {"kind", kind},
          {"minimum", kind == "boolean" ? QJsonValue() : QJsonValue(minimum)},
          {"maximum", kind == "boolean" ? QJsonValue() : QJsonValue(maximum)},
          {"default", fallback},
          {"unit", unit},
          {"native_mapping", mapping},
          {"editor_range",
           kind == "boolean" ? QString("on or off")
                             : QString("%1 to %2").arg(minimum).arg(maximum)}};
}

QJsonArray centerlineParameters() {
  return {parameter("threshold", "integer", 1, 10, 8, "editor step", "x 25"),
          parameter("accuracy", "integer", 1, 10, 9, "editor step",
                    "penalty 10 - value"),
          parameter("despeckling", "integer", 1, 10, 5, "editor step", "x 2"),
          parameter("max_thickness", "integer", 0, 1000, 200, "editor step",
                    "/ 2 pixels; 0 makes every stroke a closed loop"),
          parameter("thickness_ratio_first", "number", 0, 100, 100, "percent",
                    "interpolated from the first to the last drawing"),
          parameter("thickness_ratio_last", "number", 0, 100, 100, "percent",
                    "interpolated from the first to the last drawing"),
          parameter("make_frame", "boolean", 0, 0, false, "flag",
                    "addFrameStrokes"),
          parameter("paint_fill", "boolean", 0, 0, false, "flag",
                    "not leaveUnpainted"),
          parameter("align_boundary_strokes", "boolean", 0, 0, false, "flag",
                    "alignBoundariesDirection")};
}

QJsonArray outlineParameters() {
  return {
      parameter("despeckling", "integer", 0, 10, 4, "editor step",
                "0 disables"),
      parameter("accuracy", "integer", 0, 10, 8, "editor step",
                "merge tolerance 5 - value x 0.5"),
      parameter("adherence", "integer", 0, 100, 50, "percent", "x 0.01"),
      parameter("relative", "integer", 0, 100, 25, "percent", "x 0.01"),
      parameter("angle", "integer", 0, 180, 45, "degrees", "/ 180"),
      parameter("max_colors", "integer", 1, 256, 50, "colours", "as given"),
      parameter("tone_threshold", "integer", 0, 255, 128, "tone", "as given"),
      parameter("transparent_color", "color", 0, 255,
                QJsonArray{255, 255, 255, 255}, "RGBA", "as given"),
      parameter("paint_fill", "boolean", 0, 0, false, "flag",
                "not leaveUnpainted"),
      parameter("align_boundary_strokes", "boolean", 0, 0, false, "flag",
                "alignBoundariesDirection")};
}

QJsonArray rasterParameters() {
  return {parameter("camera.width", "integer", 1, 8192, QJsonValue(), "pixel",
                    "TCamera resolution"),
          parameter("camera.height", "integer", 1, 8192, QJsonValue(), "pixel",
                    "TCamera resolution"),
          parameter("camera.dpi", "number", 10, 2400, QJsonValue(), "dpi",
                    "TCamera size = resolution / dpi"),
          parameter("antialias", "boolean", 0, 0, QJsonValue(), "flag",
                    "rgba8: TVectorRenderData antialiasing; toonzRaster: the "
                    "rasterizeAntialias preference, set in the helper")};
}

bool admitted(const QJsonObject& parameter, const QJsonValue& value) {
  const QString kind = parameter.value("kind").toString();
  if (kind == "boolean") return value.isBool();
  if (kind == "color") {
    const QJsonArray channels = value.toArray();
    bool valid                = value.isArray() && channels.size() == 4;
    for (const QJsonValue& channel : channels)
      valid = valid && channel.isDouble() && channel.toDouble() >= 0 &&
              channel.toDouble() <= 255 &&
              channel.toDouble() == std::floor(channel.toDouble());
    return valid;
  }
  const double number = value.toDouble();
  return value.isDouble() && number >= parameter.value("minimum").toDouble() &&
         number <= parameter.value("maximum").toDouble() &&
         (kind != "integer" || number == std::floor(number));
}

void requireModeSettings(const QJsonObject& settings) {
  const bool outline = settings.value("mode") == "outline";
  const QJsonArray parameters =
      outline ? outlineParameters() : centerlineParameters();
  QStringList names{"mode"};
  for (const QJsonValue& value : parameters) {
    const QJsonObject parameter = value.toObject();
    const QString name          = parameter.value("name").toString();
    names.append(name);
    if (!settings.contains(name))
      invalidField("settings." + name,
                   "Every " + settings.value("mode").toString() +
                       " parameter is required; none has a silent default.");
    if (!admitted(parameter, settings.value(name)))
      invalidField("settings." + name,
                   "settings." + name + " is outside its " +
                       settings.value("mode").toString() + " range " +
                       parameter.value("editor_range").toString() + ".");
  }
  for (const QString& key : settings.keys())
    if (!names.contains(key))
      invalidField("settings." + key, "settings." + key + " is not a " +
                                          settings.value("mode").toString() +
                                          " parameter.");
}

QJsonObject mode(const QString& name, const QString& tool,
                 const QJsonArray& sources, const QString& output, bool gl,
                 const QJsonArray& parameters, const QString& palette,
                 const QJsonArray& losses, bool available,
                 const QString& reason) {
  return {{"mode", name},
          {"tool", tool},
          {"slice", "V1"},
          {"source_formats", sources},
          {"output_format", output},
          {"gl_required", gl},
          {"available", available},
          {"unavailable_reason", reason.isEmpty() ? QJsonValue() : reason},
          {"parameters", parameters},
          {"palette_behavior", palette},
          {"known_losses", losses}};
}

QJsonObject capabilities(Context& context) {
  ensureGraphicsProbe(context);
  const bool gl          = graphicsState(context).usable();
  const QString glReason = gl ? QString() : QString("gl_unavailable");
  const QJsonArray modes{
      mode("centerline", "conversion.vectorize", {"rgba8", "toonzRaster"},
           "vector", false, centerlineParameters(),
           "Toonz raster: a clone of the source palette, every style id kept; "
           "RGBA: a new palette",
           {"ink colours of full-colour drawings map to the style closest to "
            "black"},
           true, QString()),
      mode("outline", "conversion.vectorize", {"rgba8", "toonzRaster"},
           "vector", false, outlineParameters(),
           "Toonz raster: a clone of the source palette; RGBA: a new palette "
           "with one style per quantized colour, reused across drawings",
           {"colours are quantized to at most max_colors"}, true, QString()),
      mode("rasterize_rgba8", "conversion.rasterize", {"vector"}, "rgba8", true,
           rasterParameters(), "none: RGBA drawings carry colour, not styles",
           {"strokes become pixels"}, gl, glReason),
      mode("rasterize_toonz_raster", "conversion.rasterize", {"vector"},
           "toonzRaster", false, rasterParameters(),
           "a clone of the vector palette, every style id kept",
           {"strokes become pixels"}, true, QString())};
  return {
      {"modes", modes},
      {"graphics", QJsonObject{{"see", "runtime.inspect"}, {"usable", gl}}},
      {"helper",
       QJsonObject{{"contained", context.helpersContained()},
                   {"deadline_ms_max", ConversionMaxDeadlineMs},
                   {"memory_bytes", double(ConversionHelperMemoryBytes)}}},
      {"limits",
       QJsonObject{
           {"drawings_per_job", ConversionDrawingsPerJob},
           {"deadline_ms_default", ConversionDefaultDeadlineMs},
           {"deadline_ms_max", ConversionMaxDeadlineMs},
           {"helper_memory_bytes", double(ConversionHelperMemoryBytes)},
           {"job_storage_bytes", double(ConversionJobStorageBytes)},
           {"lane_storage_bytes", double(ConversionLaneStorageBytes)},
           {"retained_jobs", JobsPerLane},
           {"output_raster_axis", 8192},
           {"output_raster_pixels", 16777216},
           {"vector_drawing_number_max", ConversionMaxVectorFrameNumber},
           {"result_rows_per_page", ConversionResultRowsPerPage}}},
      {"precision",
       QJsonObject{
           {"rgba8", "8 bits per channel, straight alpha"},
           {"toonz_raster", "12-bit ink, 12-bit paint, 8-bit tone"},
           {"vector", "PLI native, canonicalized by the native round trip"}}},
      {"rasterize_background", QJsonObject{{"native_default", "opaque_white"},
                                           {"transparent_qualified", true}}},
      {"omitted_native_features",
       QJsonArray{"ToonzRasterConverter script class: one image, ink 1 only, "
                  "no alpha, no DPI",
                  "flatSource option of the script converter: declared, never "
                  "read",
                  "non-antialiased Toonz raster converter: 16-bit region "
                  "indices, 1000 colours",
                  "naa_source centerline option",
                  "cleanup, SVG and file sources: later slices"}}};
}

// ---------------------------------------------------------------- schemas

QJsonObject integerSchema(int minimum, int maximum) {
  return {{"type", "integer"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject numberSchema(double minimum, double maximum) {
  return {{"type", "number"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject booleanSchema() { return {{"type", "boolean"}}; }

QJsonObject handleSchema(int maximum) {
  return {{"type", "string"},
          {"minLength", 1},
          {"maxLength", maximum},
          {"pattern", "^[A-Za-z0-9_-]+$"}};
}

QJsonObject strictObject(const QJsonObject& properties,
                         const QStringList& required) {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", properties},
          {"required", QJsonArray::fromStringList(required)}};
}

QJsonObject drawingSchema() {
  return strictObject({{"number", integerSchema(1, 999999)},
                       {"suffix", QJsonObject{{"type", "string"},
                                              {"maxLength", 8},
                                              {"pattern", "^[a-z]{0,8}$"}}}},
                      {"number", "suffix"});
}

QJsonObject drawingsSchema() {
  return {{"type", "array"},
          {"items", drawingSchema()},
          {"minItems", 1},
          {"maxItems", ConversionDrawingsPerJob}};
}

// One object per alternative would list every name twice; the kind or mode
// discriminates and the handler checks each alternative's fields.
QJsonObject sourceSchema() {
  return strictObject(
      {{"kind", QJsonObject{{"type", "string"},
                            {"enum", QJsonArray{"level", "job_input"}}}},
       {"level_id", handleSchema(128)},
       {"drawings", drawingsSchema()},
       {"job_id", handleSchema(JobIdMaximumSize)}},
      {"kind"});
}

QJsonObject vectorizeSettingsSchema() {
  const QJsonObject channel = integerSchema(0, 255);
  return strictObject(
      {{"mode", QJsonObject{{"type", "string"},
                            {"enum", QJsonArray{"centerline", "outline"}}}},
       {"threshold", integerSchema(1, 10)},
       {"accuracy", integerSchema(0, 10)},
       {"despeckling", integerSchema(0, 10)},
       {"max_thickness", integerSchema(0, 1000)},
       {"thickness_ratio_first", numberSchema(0, 100)},
       {"thickness_ratio_last", numberSchema(0, 100)},
       {"make_frame", booleanSchema()},
       {"adherence", integerSchema(0, 100)},
       {"relative", integerSchema(0, 100)},
       {"angle", integerSchema(0, 180)},
       {"max_colors", integerSchema(1, 256)},
       {"tone_threshold", channel},
       {"transparent_color", QJsonObject{{"type", "array"},
                                         {"items", channel},
                                         {"minItems", 4},
                                         {"maxItems", 4}}},
       {"paint_fill", booleanSchema()},
       {"align_boundary_strokes", booleanSchema()}},
      {"mode"});
}

QJsonObject jobProperties() {
  return {{"document_id", handleSchema(128)},
          {"source", sourceSchema()},
          {"on_drawing_failure",
           QJsonObject{{"type", "string"},
                       {"enum", QJsonArray{"fail_job", "continue"}}}},
          {"deadline_ms", integerSchema(10000, ConversionMaxDeadlineMs)}};
}

QJsonObject backgroundSchema() {
  return strictObject(
      {{"kind", QJsonObject{{"type", "string"},
                            {"enum", QJsonArray{"opaque", "transparent"}}}},
       {"color", QJsonObject{{"type", "array"},
                             {"items", integerSchema(0, 255)},
                             {"minItems", 3},
                             {"maxItems", 3}}}},
      {"kind"});
}

QJsonObject rasterizeProperties() {
  QJsonObject properties = jobProperties();
  properties.insert("output_format",
                    QJsonObject{{"type", "string"},
                                {"enum", QJsonArray{"rgba8", "toonzRaster"}}});
  properties.insert("camera", strictObject({{"width", integerSchema(1, 8192)},
                                            {"height", integerSchema(1, 8192)},
                                            {"dpi", numberSchema(10, 2400)}},
                                           {"width", "height", "dpi"}));
  properties.insert("antialias", booleanSchema());
  properties.insert("background", backgroundSchema());
  return properties;
}

QJsonObject publishProperties() {
  return {
      {"document_id", handleSchema(128)},
      {"job_id", handleSchema(JobIdMaximumSize)},
      {"name", boundedNameSchema(128, true)},
      {"exposures",
       QJsonObject{{"type", "string"},
                   {"enum", QJsonArray{"none", "retarget_source_exposures"}}}},
      {"failed_drawings", QJsonObject{{"type", "string"},
                                      {"enum", QJsonArray{"refuse", "omit"}}}}};
}

}  // namespace

QJsonArray conversionOperations() {
  QJsonObject vectorize = jobProperties();
  vectorize.insert("settings", vectorizeSettingsSchema());
  return {
      operation("conversion.capabilities",
                "Read the conversion catalog: each mode's parameters with "
                "bounds, defaults and native mapping, formats, OpenGL needs "
                "and limits.",
                {}, {}),
      operation("conversion.vectorize",
                "Start a job that vectorizes RGBA or Toonz raster drawings "
                "into a staged, verified vector level; the source is never "
                "changed.",
                vectorize,
                {"document_id", "source", "settings", "on_drawing_failure"},
                true),
      operation("conversion.rasterize",
                "Start a job that rasterizes vector drawings into a staged, "
                "verified RGBA or Toonz raster level at an explicit size and "
                "DPI.",
                rasterizeProperties(),
                {"document_id", "source", "output_format", "camera",
                 "antialias", "on_drawing_failure"},
                true),
      operation(
          "conversion.publish",
          "Add a completed conversion job's verified output to the "
          "document as a new level, optionally retargeting the source "
          "level's exposures.",
          publishProperties(),
          {"document_id", "job_id", "name", "exposures", "failed_drawings"},
          true)};
}

QJsonValue executeConversion(Context& context, const QString& method,
                             const QJsonObject& params) {
  if (method == "conversion.capabilities") return capabilities(context);
  if (method == "conversion.vectorize")
    return submit(context, "vectorize", params);
  if (method == "conversion.rasterize")
    return submit(context, "rasterize", params);
  if (method == "conversion.publish") return publish(context, params);
  throw Error("unknown_operation", "Unknown conversion operation.");
}

void sweepAbandonedConversions(Context& context) {
  OwnershipClaim::removeAbandoned(
      QDir(context.workspace()).filePath(ConversionsDir), {"job_*"});
}

}  // namespace GroundzeroAutomation
