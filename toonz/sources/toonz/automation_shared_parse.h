#pragma once

#include "automation.h"

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QElapsedTimer>
#include <QString>

#include <memory>

class QFile;
class QProcess;

namespace GroundzeroAutomation {

struct HelperPolicy;

// Wall-clock and memory bounds of one helper parse, start-up included.
constexpr int SharedParseDeadlineMs     = 10000;
// The graphics probe's bound: it starts a whole application and a GL context,
// which on a loaded machine can take far longer than the 0.5 s it usually does.
constexpr int GraphicsProbeDeadlineMs   = 20000;
constexpr qint64 SharedParseMemoryBytes = 1024LL * 1024 * 1024;

// Parse a user-authored shared file in a short-lived helper process.
//
// The helper is this executable in parse mode. It reads a private copy of the
// exact hashed bytes, so a native parser never sees the shared path, and its
// crash, hang or memory growth ends only the helper.
//
// Args:
//   context: Worker owning the private runtime directory for the copy.
//   kind: studio_palette, pli_palette, template, pose_set or
//   pose_thumbnail:<index>.
//   bytes: The hashed file bytes.
//   failureCode: Code for an unparseable file: unsupported_palette or
//   invalid_library_item.
// Returns:
//   The helper's bounded native summary.
// Throws:
//   Error: failureCode with details.cause crashed, timeout, memory or
//   rejected; out-of-profile files raise unsupported_palette for palettes
//   and resource_limit otherwise, with details.cause out_of_bounds. A helper
//   that gave no answer adds details.ending (HelperEnding::toJson).
QJsonObject parseSharedFile(Context& context, const QString& kind,
                            const QByteArray& bytes,
                            const QString& failureCode);

// Parse a resource store entry (contract w8-resources) in the helper: the
// entry, a file or a folder of files, is copied (cloned where the volume can)
// under <private>/input, and the helper reads only that copy.
//
// Args:
//   context: Worker owning the private runtime directory for the copy.
//   kind: lut, exr, image or particle_cache.
//   entry: Absolute path of the store entry, written by this worker.
// Returns:
//   The helper's bounded summary.
// Throws:
//   Error: invalid_asset with details.cause crashed, timeout, memory or
//   rejected; resource_limit with details.cause out_of_bounds.
QJsonObject parseResourceEntry(Context& context, const QString& kind,
                               const QString& entry);

// Parse several files in the helper: each (name, source) pair is copied
// (cloned where the volume can) to <private>/input/<name>. Throws as
// parseResourceEntry.
QJsonObject parseHelperInputs(Context& context, const QString& kind,
                              const QList<QPair<QString, QString>>& inputs);

// Run the helper side: parse <workspace>/input.<ext> and write one JSON line.
//
// Args:
//   context: Private helper context whose workspace holds the copy.
//   kind: The parse kind passed by the parent worker.
//   output: Reserved protocol output that receives the reply.
// Returns:
//   Process exit code; 0 when a reply was written.
int runSharedParseHelper(Context& context, const QString& kind, QFile& output);

// How a helper process ended, kept so that a result that says only "crashed"
// can be traced to its cause (contract w7-helper-sandbox section 7).
struct HelperEnding final {
  // exited, exit_status, crashed, failed_to_start, start_timeout, no_reply,
  // killed_by_worker or sandbox_failed.
  QString how;
  // The exit code of a process that exited; -1 when it did not. On Windows a
  // crashed process has one too: the status that ended it (an NTSTATUS such
  // as 0xC0000005), and every Windows code is kept unsigned.
  qint64 exitCode = -1;
  // The fatal signal the helper noted on standard error before it died; 0
  // when none was noted (a kill from outside leaves no note).
  int signal = 0;
  // The process error QProcess reported: failed_to_start, crashed,
  // timed_out, write_error, read_error; empty for none.
  QString processError;
  // QProcess's text for that error, such as the system's reason a start
  // failed; empty for none.
  QString processErrorText;
  // Milliseconds until the process reported started; -1 when it never did.
  qint64 startMs = -1;
  qint64 elapsedMs = 0;
  // Largest memory footprint the supervisor polled; -1 when never read.
  qint64 peakMemoryBytes = -1;
  // The last 4 KiB the helper wrote to standard error, decoded as UTF-8 with
  // control characters other than newline and tab left out. On Windows a
  // helper notes an unhandled exception there ("gz-fatal-exception: code=
  // ... module=... offset=..."; installFatalExceptionNote).
  QString stderrTail;

  // {how, exit_code, exit_code_hex ("0xC0000005"), signal, process_error,
  // process_error_text, start_ms, elapsed_ms, peak_memory_bytes,
  // stderr_tail}; unknown values are null.
  QJsonObject toJson() const;
};

// For a supervisor of a self-launched helper (HelperLaunch::standardError
// set): keep the last bytes of its standard error in `tail`, so a chatty
// helper cannot grow the buffer.
void keepHelperStderr(QByteArray& tail, const QByteArray& more);

// Fill `ending` for a helper that has stopped, from the process, the timer
// started before it, and the tail keepHelperStderr kept. `how` is one of
// HelperEnding::how; empty takes it from the way the process ended by itself.
// startMs and peakMemoryBytes are left to the caller.
void recordHelperEnding(HelperEnding& ending, const QProcess& helper,
                        const QElapsedTimer& timer,
                        const QByteArray& standardError,
                        const QString& how = QString());

// On Windows, have this process write one line to standard error for an
// exception nothing handled (its code, faulting module and offset) before
// Windows Error Reporting takes it; elsewhere nothing (POSIX helpers note
// fatal signals instead).
void installFatalExceptionNote();

// Bounded outcome of a probe helper, which reads no input file.
struct HelperProbeRun final {
  // The helper's JSON reply; empty when it wrote none.
  QJsonObject reply;
  // Empty, crashed, timeout or memory.
  QString cause;
  qint64 elapsedMs = 0;
  // How the helper ended; how is empty when no process was started.
  HelperEnding ending;
};

// Run this executable in helper mode `kind` in a private directory, with the
// worker's environment and the parse helper bounds.
//
// Args:
//   context: Worker owning the private runtime directory.
//   kind: A probe kind the helper answers without input, such as gl_probe.
// Returns:
//   The reply and how the helper ended; a crash, hang or memory growth ends
//   only the helper.
HelperProbeRun runProbeHelper(Context& context, const QString& kind);

// A parse helper started without waiting for it, for jobs whose steps must
// not block: poll() between steps reads its output and enforces the deadline,
// memory and output bounds; a breach kills the helper.
class ParseHelperRun final {
public:
  // Start this executable in helper mode `kind` in `directory`.
  ParseHelperRun(Context& context, const QString& directory,
                 const QString& kind);
  ~ParseHelperRun();
  ParseHelperRun(const ParseHelperRun&)            = delete;
  ParseHelperRun& operator=(const ParseHelperRun&) = delete;

  // Read new output and check the bounds; true while the helper runs.
  bool poll();
  // Remove and return the complete output lines read so far.
  QList<QByteArray> takeLines();
  // Empty after a clean exit; crashed, timeout or memory otherwise.
  QString cause() const { return m_cause; }
  // How the helper ended, once it has; how is empty while it runs. For an
  // error's details: ending().toJson().
  const HelperEnding& ending() const { return m_ending; }
  // End the helper at once.
  void kill();

private:
  std::unique_ptr<QProcess> m_process;
  const HelperPolicy* m_policy = nullptr;
  QElapsedTimer m_timer;
  QByteArray m_output;
  QByteArray m_stderr;
  qint64 m_read = 0;
  qint64 m_peakMemory = -1;
  QString m_cause;
  HelperEnding m_ending;
  bool m_running = false;
};

// Return a process's physical memory footprint in bytes, or -1 if unknown.
qint64 processMemoryBytes(qint64 processId);

}  // namespace GroundzeroAutomation
