#pragma once

#include "automation.h"

#include <QString>
#include <QStringList>

class QFile;
class QProcess;

namespace GroundzeroAutomation {

struct HelperLaunch;
struct HelperPolicy;

// Containment of helper processes by the operating system (contract
// w7-helper-sandbox). startHelper() asks for a plan for each start; the
// plan is the program and arguments to start and, where the platform
// restricts by profile, the profile the process applies before it reads
// input.

// The variable that carries a helper's profile. Only startHelper() sets it;
// a start whose environment names it is refused.
inline constexpr char SandboxProfileVariable[] = "GROUNDZERO_SANDBOX_PROFILE";
// Tests only (BUILD_UI_PORT_TESTS): the one variable of the worker's
// environment that reaches a configured program. The encoder fixture reads
// it (no-read: never drain the input pipe).
inline constexpr char TestEncoderModeVariable[] =
    "GROUNDZERO_TEST_ENCODER_MODE";
// The first argument of this executable acting as the trampoline: it applies
// the profile and then executes the configured program that follows.
inline constexpr char SandboxTrampolineOption[] = "--automation-sandbox-exec";
// What the trampoline writes to standard error when it cannot start the
// program; the supervisor of a configured program maps it to the cause.
inline constexpr char SandboxFailureMarker[] = "gz-sandbox-failed:";
// The cause a supervisor reports for a sandbox that did not apply.
inline constexpr char SandboxFailedCause[] = "sandbox_failed";
// Exit codes of a self-launched helper that fails closed: no profile was
// given, or it was not applied.
constexpr int SandboxMissingExit = 126;
constexpr int SandboxFailedExit  = 127;

inline bool isSandboxExit(int exitCode) {
  return exitCode == SandboxMissingExit || exitCode == SandboxFailedExit;
}

enum class SandboxMode {
  // No containment beyond the helper's lifetime (Linux, other systems).
  None,
  // macOS: a sandbox profile applied by the process itself.
  Profile,
  // Windows: an AppContainer the process is created in.
  AppContainer
};

// The mode this build enforces; fixed by the platform.
SandboxMode sandboxMode();
// profile, app_container or none.
QString sandboxModeName(SandboxMode mode);

// What one start may touch. Every path is canonical and exists (the sandbox
// compares resolved paths); the rules that turn it into a profile are in
// sandboxProfileText() only.
struct SandboxRequest final {
  // Directories whose files the process may read.
  QStringList readSubpaths;
  // Single files it may read.
  QStringList readFiles;
  // Directories it may write.
  QStringList writeSubpaths;
  // Single files it may write.
  QStringList writeFiles;
  // Programs it may execute; empty for none.
  QStringList execFiles;
  // Whether it renders on the GPU.
  bool gpu = false;
};

// The macOS sandbox profile for a request: deny everything, then allow what
// the system profile gives any process, the metadata of any path, the signals
// to itself, execution of execFiles, the contents of the read lists and the
// write lists. The network and every other process stay refused.
//
// Throws:
//   Error: internal_error, details.reason sandbox_profile, for a path with a
//   control character.
QString sandboxProfileText(const SandboxRequest& request);

// The start a helper gets: the program and arguments to give QProcess and the
// profile text for the child (empty when the platform applies none).
struct SandboxPlan final {
  QString program;
  QStringList arguments;
  QString profile;
};

// The plan for a start that already fits its policy.
//
// Throws:
//   Error: internal_error, details.reason sandbox_profile, when a path the
//   policy names does not exist or cannot be written into a profile.
SandboxPlan planHelperSandbox(const HelperPolicy& policy,
                              const HelperLaunch& launch);

// Child side of a self-launched helper: apply the profile the parent gave in
// SandboxProfileVariable. Where the platform enforces by profile, a helper
// without one, or whose profile does not apply, writes one line to standard
// error and exits with SandboxMissingExit or SandboxFailedExit before it
// reads any input. A no-op elsewhere.
void enterHelperSandbox();

// The trampoline's body: argv[1] is SandboxTrampolineOption, argv[2] the
// program, the rest its arguments. Returns only on failure (exit code).
int runSandboxTrampoline(int argc, char* argv[]);

// The registered helper kinds that start under the platform's sandbox: all of
// them where the mode enforces, none otherwise.
QStringList sandboxContainedKinds();

// Starts that stay outside the launcher, by name (contract w7-helper-sandbox
// D-SB-10). One row each; removing a row is the whole change when its start
// is routed.
QStringList sandboxExclusions();

#ifdef _WIN32
// Whether the AppContainer contains this kind: not a kind that reads the
// worker's input roots (the scene host), which stays under the job alone.
bool containsOnWindows(const HelperPolicy& policy);
// Create the start's AppContainer and make `process` start inside it.
//
// Throws:
//   Error: unsupported_containment when the container cannot be set up.
void containHelperProcess(QProcess& process, const HelperPolicy& policy,
                          const HelperLaunch& launch);
#endif

#ifdef BUILD_UI_PORT_TESTS
void runAutomationSandboxTests();
// The test-only helper kind sandbox_probe: try to escape, report each errno.
int runSandboxProbeHelper(QFile& output);
#endif

}  // namespace GroundzeroAutomation
