#include "automation_audio_job.h"

#include "automation_files.h"
#include "automation_sandbox.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QRunnable>
#include <QThreadPool>
#include <QTimer>

#include <algorithm>

namespace GroundzeroAutomation {

qint64 audioJobDirectoryBytes(const QString& directory) {
  qint64 bytes = 0;
  QDirIterator walk(directory, QDir::Files | QDir::Hidden);
  while (walk.hasNext()) {
    walk.next();
    bytes += walk.fileInfo().size();
  }
  return bytes;
}

void sweepAbandonedAudioJobs(Context& context) {
  OwnershipClaim::removeAbandoned(context.workspace() + "/audio-jobs",
                                  {"job_*"});
}

qint64 AudioProgramJob::now() const {
  return jobRegistry(*context).elapsedMs();
}

qint64 AudioProgramJob::reservedBytes() const {
  return terminal() ? keptBytes : AudioJobStorageBytes;
}

QString AudioProgramJob::statusText() const {
  switch (state) {
  case AudioJobState::Completed:
    return "completed";
  case AudioJobState::Failed:
    return "failed";
  case AudioJobState::Canceled:
    return "canceled";
  case AudioJobState::DeadlineExceeded:
    return "deadline_exceeded";
  case AudioJobState::Running:
    break;
  }
  return common.cancelRequested ? "cancellation_requested" : "running";
}

QJsonObject AudioProgramJob::record() const {
  const bool kept = completed();
  const QJsonObject limits{{"deadline_ms", deadlineMs},
                           {"storage_reserved_bytes", double(reservedBytes())},
                           {"cancel_grace_ms", CancelGraceMs}};
  const QJsonObject progress{{"unit", "files"},
                             {"done", kept ? 1 : 0},
                             {"total", 1}};
  const QJsonObject outputs{
      {"directory", kept ? QJsonValue(QDir(workspace).relativeFilePath(
                               directory))
                         : QJsonValue()},
      {"artifact_count", 0},
      {"result_rows", kept ? 1 : 0}};
  QJsonObject result = commonRecord(*context, common, statusText(), terminal(),
                                    limits, progress, outputs);
  // A job on no document names none.
  if (common.documentId.isEmpty()) {
    result.insert("document_id", QJsonValue());
    result.insert("source_revision", QJsonValue());
  }
  const QJsonObject extra = extraRecord();
  for (auto field = extra.begin(); field != extra.end(); ++field)
    result.insert(field.key(), field.value());
  return result;
}

void AudioProgramJob::interrupt(qint64 requestedMs) {
  qint64 unset = -1;
  interruptMs.compare_exchange_strong(unset, requestedMs);
}

void AudioProgramJob::prepareDirectory() {
  try {
    directory = context->resolvePath(
        context->workspace() + "/audio-jobs/" + common.id, true);
  } catch (const Error&) {
    throw Error("io_error",
                "The worker's private audio job folder is unavailable.");
  }
  workspace = context->workspace();
  if (QFileInfo::exists(directory) || !QDir().mkpath(directory))
    throw Error("io_error",
                "A new private audio job directory could not be created.");
  if (!ownership.acquire(directory)) {
    removeApprovedTree(directory);
    throw Error("io_error",
                "A new private audio job directory could not be claimed.");
  }
}

void AudioProgramJob::start() {
  common.startedMs = now();
  schedule(0);
}

void AudioProgramJob::schedule(int delayMs) {
  if (scheduled || terminal()) return;
  scheduled = true;
  QTimer::singleShot(delayMs, QCoreApplication::instance(),
                     [self = shared_from_this()]() { self->tick(); });
}

int AudioProgramJob::remainingMs() const {
  return int(std::max<qint64>(1, deadlineMs - (now() - common.startedMs)));
}

void AudioProgramJob::tick() {
  scheduled = false;
  if (terminal() || inFlight) return;
  if (common.cancelRequested) return settleCancel();
  if (now() - common.startedMs > deadlineMs)
    return end(AudioJobState::DeadlineExceeded);
  int next = -1;
  try {
    next = advance();
  } catch (const Error& error) {
    fail(error.code, error.code.endsWith("_unavailable") ? "rejected" : "native",
         "executor", error.message);
  } catch (const std::exception& error) {
    fail("native_error", "native", "executor", QString::fromUtf8(error.what()));
  }
  jobRegistry(*context).publish();
  if (next >= 0 && !terminal()) schedule(next);
}

void AudioProgramJob::offload(std::function<std::function<void()>()> work) {
  inFlight        = true;
  const auto self = shared_from_this();
  QThreadPool::globalInstance()->start(QRunnable::create([self, work]() {
    std::function<void()> done;
    try {
      done = work();
    } catch (const Error& error) {
      done = [self, error]() {
        self->fail(error.code, "native", "verify", error.message);
      };
    } catch (const std::exception& error) {
      const QString message = QString::fromUtf8(error.what());
      done                  = [self, message]() {
        self->fail("native_error", "native", "verify", message);
      };
    }
    QTimer::singleShot(0, QCoreApplication::instance(), [self, done]() {
      self->inFlight = false;
      if (self->terminal()) return;
      if (self->common.cancelRequested) return self->settleCancel();
      done();
      jobRegistry(*self->context).publish();
      self->schedule(0);
    });
  }));
}

void AudioProgramJob::cancel() {
  if (!common.cancelRequested) {
    const qint64 asked     = interruptMs.load();
    common.cancelRequested = true;
    common.cancelMs        = asked >= 0 ? asked : now();
  }
  if (terminal() || inFlight) return;
  settleCancel();
}

void AudioProgramJob::settleCancel() {
  stopProgram();
  end(AudioJobState::Canceled);
}

void AudioProgramJob::noteForced() {
  if (!common.forced.contains(toolClass)) common.forced.append(toolClass);
}

void AudioProgramJob::startProgram(const ProgramRun& run) {
  process = std::make_unique<ProgramProcess>(run);
}

bool AudioProgramJob::programRunning() {
  if (!process) return false;
  if (process->poll()) return true;
  return false;
}

QString AudioProgramJob::programCause() const {
  const QString cause = process ? process->cause() : QString();
  if (cause == "exit_status" && isSandboxExit(process->exitCode()))
    return SandboxFailedCause;
  return cause;
}

void AudioProgramJob::releaseProgram() {
  if (!process) return;
  if (process->forced()) noteForced();
  process.reset();
}

// Kill a running program and wait for its exit (3 s at most). The job record
// names a program the worker ended.
void AudioProgramJob::stopProgram() {
  if (!process) return;
  process->stop();
  releaseProgram();
}

void AudioProgramJob::discardDirectory() {
  releaseFiles();
  ownership.release();
  try {
    removeApprovedTree(directory);
  } catch (const Error&) {
  }
  keptBytes = 0;
}

void AudioProgramJob::end(AudioJobState outcome) {
  if (terminal()) return;
  stopProgram();
  state          = outcome;
  common.endedMs = now();
  if (outcome == AudioJobState::Completed)
    keptBytes = audioJobDirectoryBytes(directory);
  else
    discardDirectory();
  jobRegistry(*context).publish();
}

void AudioProgramJob::fail(const QString& code, const QString& cause,
                           const QString& phase, const QString& message) {
  if (terminal()) return;
  QJsonObject failure{{"code", code},
                      {"phase", phase},
                      {"message", message.left(2048)}};
  if (!cause.isEmpty()) failure.insert("cause", cause);
  common.failure = failure;
  end(AudioJobState::Failed);
}

void AudioProgramJob::endForProgram(const QString& code, const QString& phase,
                                    bool jobDeadline, const QString& what) {
  const QString cause = programCause();
  if (process && process->forced()) noteForced();
  if (cause == "timeout" && jobDeadline) {
    releaseProgram();
    return end(AudioJobState::DeadlineExceeded);
  }
  const QString status =
      cause == "exit_status" && process
          ? " (exit status " + QString::number(process->exitCode()) + ")"
          : QString();
  releaseProgram();
  fail(code, cause.isEmpty() ? QString("exit_status") : cause, phase,
       what + " ended with " + cause + status + ".");
}

qint64 AudioProgramJob::removeOutputs() {
  ownership.release();
  if (!QFileInfo::exists(directory)) return 0;
  return removeJobDirectory(directory);
}

}  // namespace GroundzeroAutomation
