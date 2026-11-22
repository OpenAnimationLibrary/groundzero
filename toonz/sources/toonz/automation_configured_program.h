#pragma once

#include "automation.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>

class QProcess;

namespace GroundzeroAutomation {

struct HelperPolicy;

// Programs the person configures at launch (FFmpeg, Rhubarb) and the rule
// every run of them obeys (R-PROG, contract w7-audio §2). The tool trees come
// only from launch options; each is checked and pinned on first use and
// re-checked before every run; runs start only through startHelper() under a
// configured-program kind, with a fixed argument list, the fixed environment
// the launcher gives configured programs, and bounds this supervisor enforces.

// One file of a pinned tool tree.
struct PinnedFile final {
  // Relative to the tool directory: "ffmpeg", "res/sphinx/acoustic-model".
  QString path;
  qint64 size   = 0;
  quint64 inode = 0;
  qint64 mtimeMs = 0;
  QString sha256;
};

// What one launch option's directory must hold (R-PROG-2).
struct ToolTreeSpec final {
  // The launch option that names the directory, for messages.
  QString option;
  // Executables directly inside it, by base name (".exe" added on Windows).
  QStringList executables;
  // True: a res/ directory beside them holds the program's resources.
  bool resources = false;
};

// Bounds of a resource tree (R-PROG-2).
constexpr int ToolResourceFiles         = 4096;
constexpr qint64 ToolResourceBytes      = 1024LL * 1024 * 1024;

// The pinned identity of a configured tool directory (R-PROG-3).
struct ToolTree final {
  QString directory;
  QVector<PinnedFile> executables;
  QVector<PinnedFile> resources;
  // SHA-256 over "path\tsize\tsha256\n" of every resource file in path
  // order; empty without a resource tree.
  QString resourcesDigest;
  qint64 resourceBytes = 0;
  // Empty while the tree is usable; else the R-PROG-12 reason: missing,
  // tool_layout (a link, special file or a resource tree over its bounds),
  // tool_permissions (an entry writable by group or others, an executable
  // the user cannot run), quarantined, hash_mismatch or changed.
  QString failure;

  // The pinned executable `name` (base name), or null.
  const PinnedFile* executable(const QString& name) const;
  // The absolute path of executable `name`.
  QString executablePath(const QString& name) const;
};

// Check a tool directory against its layout (R-PROG-2), its permissions and
// the macOS quarantine attribute (R-PROG-5), then pin every file's SHA-256
// and compare the expected digests the person gave (R-PROG-3).
//
// Args:
//   spec: What the directory holds.
//   directory: The canonical directory of the launch option.
//   expected: Expected SHA-256 by executable base name, and by "res" for the
//     resources digest; names not given are trusted on this first use.
// Returns:
//   The pinned tree; `failure` names the first rule it breaks.
ToolTree pinToolTree(const ToolTreeSpec& spec, const QString& directory,
                     const QHash<QString, QString>& expected);

// The first layout, permission, quarantine or signature rule the tree's folder
// and executables break, or empty. Nothing is hashed or run: a start that must
// not run a program of a broken tree (its version check, a format query) asks
// this first.
QString toolTreeRuleFailure(const ToolTreeSpec& spec, const QString& directory);

// Re-check a pinned tree before a run (R-PROG-4): layout, permissions and
// quarantine again, every file re-stated and re-hashed when its size, inode
// or modification time differs, the resource listing unchanged. A change is
// final for the worker's life: the tree keeps failure "changed".
//
// Returns:
//   Empty when the tree is still the pinned one; else its failure.
QString recheckToolTree(const ToolTreeSpec& spec, ToolTree& tree);

// Parse an expected-digest launch option, NAME=HEX[,NAME=HEX].
//
// Throws:
//   Error: invalid_argument for a name outside `names`, a name given twice
//   or a value that is not 64 lowercase hexadecimal digits.
QHash<QString, QString> parseToolDigests(const QString& option,
                                         const QString& value,
                                         const QStringList& names);

// What the person can do about an unavailable configured program, for the
// message of a refusal with that reason (R-PROG-12).
QString configuredProgramHint(const QString& reason);

// One run of a configured program (R-PROG-7 to R-PROG-9).
struct ProgramRun final {
  // A configured-program helper kind (automation_helper_launch.h).
  QString kind;
  // The declared code a start refuses with when the program cannot run now
  // (decoder_unavailable, recognizer_unavailable); internal_error if empty.
  QString refusalCode;
  QString program;
  // The fixed argument list the worker built; no caller text.
  QStringList arguments;
  // The job directory: working directory, HOME and TMPDIR, the one place the
  // program writes. Empty for a probe that writes nothing.
  QString directory;
  // Bounds, each at most the kind's policy; -1 takes the policy's.
  int deadlineMs     = -1;
  qint64 memoryBytes = -1;
  qint64 stdoutBytes = -1;
  qint64 stderrBytes = -1;
  // Files the program writes in its directory, with their size bounds,
  // polled while it runs.
  QVector<QPair<QString, qint64>> outputFiles;
};

// A started configured program, supervised from the application thread: its
// output, its bounds (deadline, resident memory every poll, stdout, stderr,
// output files) and how it ended.
class ProgramProcess final {
public:
  // Start `run` through startHelper(), after a last check that the program
  // carries no quarantine attribute (R-PROG-5): a quarantined program is
  // never started, so no Gatekeeper dialog can appear for a headless call.
  //
  // Throws:
  //   Error: run.refusalCode with details {reason: quarantined, program} for
  //   a quarantined program; internal_error when the start does not fit its
  //   kind's policy or asks for more than the policy allows.
  explicit ProgramProcess(const ProgramRun& run);
  ~ProgramProcess();
  ProgramProcess(const ProgramProcess&)            = delete;
  ProgramProcess& operator=(const ProgramProcess&) = delete;

  // Read output and check the bounds; false once the program has ended or
  // was ended for a breach.
  bool poll();
  // Block the calling thread up to `milliseconds` while the program runs,
  // reading its output; for a run awaited on one thread (runProgram).
  void waitMs(int milliseconds);
  // Kill the program and wait at most 3 s for its exit (R-PROG-10). True
  // when it exited in that time; an ended program returns true at once.
  bool stop();
  bool running() const { return !m_ended; }
  // Empty after exit status 0; else exit_status, crashed, timeout, memory,
  // output_limit or sandbox_failed (the trampoline could not apply the
  // profile).
  QString cause() const { return m_cause; }
  int exitCode() const { return m_exitCode; }
  // True when the worker ended the program (a breach or stop()).
  bool forced() const { return m_forced; }
  const QByteArray& standardOutput() const { return m_stdout; }
  const QByteArray& standardError() const { return m_stderr; }
  qint64 elapsedMs() const { return m_timer.elapsed(); }
  qint64 peakMemoryBytes() const { return m_peakMemory; }

private:
  bool breach(const QString& cause);
  void finished();
  bool outputFilesWithinBounds() const;

  std::unique_ptr<QProcess> m_process;
  ProgramRun m_run;
  QElapsedTimer m_timer;
  QByteArray m_stdout;
  QByteArray m_stderr;
  QString m_cause;
  int m_exitCode      = -1;
  qint64 m_peakMemory = 0;
  bool m_ended        = false;
  bool m_forced       = false;
};

// The outcome of a run awaited on the calling thread.
struct ProgramResult final {
  QString cause;
  int exitCode = -1;
  QByteArray standardOutput;
  QByteArray standardError;
  qint64 elapsedMs = 0;
};

// Run a short configured program (a probe) to its end, polling every 20 ms.
ProgramResult runProgram(const ProgramRun& run);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationConfiguredProgramTests();
#endif

}  // namespace GroundzeroAutomation
