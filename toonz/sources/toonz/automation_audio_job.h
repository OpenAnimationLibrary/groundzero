#pragma once

#include "automation.h"
#include "automation_configured_program.h"
#include "automation_jobs.h"
#include "automation_ownership.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>

namespace GroundzeroAutomation {

// The interval at which a running program is polled.
constexpr int AudioJobPollMs = 20;

enum class AudioJobState {
  Running,
  Completed,
  Failed,
  Canceled,
  DeadlineExceeded
};

// A job of the audio lane that runs configured programs (contract w7-audio
// §3): FFmpeg decoding a compressed audio file, Rhubarb analysing audio. It
// owns one private directory, `<workspace>/audio-jobs/<job_id>`, claimed
// like render directories, which is the only place its programs read and
// write. The work is a sequence of short steps on the application thread
// (advance); a program is polled every 20 ms, and CPU-heavy work that needs
// no native state runs on a pool thread (offload). Kind-specific work is in
// the subclasses; this class owns the record, the bounds, cancel, discard,
// and the typed failures.
class AudioProgramJob : public Job,
                        public std::enable_shared_from_this<AudioProgramJob> {
public:
  Context* context = nullptr;
  JobCommon common;
  // The job's private directory (absolute) and its workspace.
  QString directory;
  QString workspace;
  // The wall budget in milliseconds from the job's start.
  int deadlineMs = 120000;
  // The process class a forced exit names: media_tools or lipsync_tools.
  QString toolClass;

  QString id() const override { return common.id; }
  JobLane lane() const override { return JobLane::Audio; }
  QString documentId() const override { return common.documentId; }
  bool terminal() const override { return state != AudioJobState::Running; }
  // An audio job reserves AudioJobStorageBytes while it runs and the bytes
  // it keeps once it is terminal.
  qint64 reservedBytes() const override;
  QJsonObject record() const override;
  // The job's cancellation kills its program, waits for its exit (3 s at
  // most), removes the job directory, and only then is the job canceled
  // (R-PROG-10). Work on a pool thread ends first.
  void cancel() override;
  void interrupt(qint64 requestedMs) override;
  // job.discard: the claim goes first, then the directory.
  qint64 removeOutputs() override;

  // Claim the directory and begin stepping. The caller has created the
  // directory and registered the job.
  void start();
  // Create and claim `<workspace>/audio-jobs/<id>` for a new job.
  //
  // Throws:
  //   Error: io_error when the directory cannot be made or claimed.
  void prepareDirectory();
  // Remove the directory of a job that is not registered: its start failed
  // after the directory was made.
  void abandon() { discardDirectory(); }

  bool completed() const { return state == AudioJobState::Completed; }
  QString statusText() const;
  qint64 now() const;

protected:
  // One step of the work. Returns the milliseconds until the next step, or
  // -1 when nothing is scheduled: the job ended, or a task on a pool thread
  // will resume it. An Error or exception from a step fails the job.
  virtual int advance() = 0;
  // Extra record fields of the kind.
  virtual QJsonObject extraRecord() const { return {}; }
  // Close the files the job holds open; called before its directory is
  // removed.
  virtual void releaseFiles() {}

  // Start a configured program; refusals of its start propagate.
  void startProgram(const ProgramRun& run);
  // Poll the running program once: true while it runs. After false the
  // program has ended and programCause() says how.
  bool programRunning();
  bool hasProgram() const { return bool(process); }
  const ProgramProcess& program() const { return *process; }
  // Empty after a clean exit; else exit_status, crashed, timeout, memory,
  // output_limit or sandbox_failed.
  QString programCause() const;
  // Release the finished program, noting a forced exit.
  void releaseProgram();

  // End the job as failed. `cause` is the failure cause (empty: none).
  void fail(const QString& code, const QString& cause, const QString& phase,
            const QString& message);
  // End the job for the cause its program ended with: a deadline as
  // deadline_exceeded when `jobDeadline`, else failed with `code`.
  void endForProgram(const QString& code, const QString& phase,
                     bool jobDeadline, const QString& what);
  void end(AudioJobState outcome);
  // Run `work` on a pool thread; the closure it returns runs on the
  // application thread and may end the job. No step runs meanwhile.
  void offload(std::function<std::function<void()>()> work);
  // The remaining wall budget, at least 1 ms.
  int remainingMs() const;
  void discardDirectory();

  AudioJobState state = AudioJobState::Running;
  std::atomic<qint64> interruptMs{-1};
  bool inFlight = false;
  qint64 keptBytes = 0;
  // Held while the job's output is unfinished, so a later worker can tell
  // abandoned output from a live worker's.
  OwnershipClaim ownership{true};

private:
  void schedule(int delayMs);
  void tick();
  void settleCancel();
  void stopProgram();
  void noteForced();

  std::unique_ptr<ProgramProcess> process;
  bool scheduled = false;
};

// Remove the audio job directories an earlier worker abandoned.
void sweepAbandonedAudioJobs(Context& context);

// The bytes of the files directly inside a job directory.
qint64 audioJobDirectoryBytes(const QString& directory);

}  // namespace GroundzeroAutomation
