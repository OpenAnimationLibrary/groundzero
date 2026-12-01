#pragma once

#include "automation.h"

#include <QHash>
#include <QStringList>
#include <QVector>

class QProcess;

namespace GroundzeroAutomation {

// The kinds of helper process the worker starts. Every start goes through
// startHelper() under the policy its kind registers below; a kind that is
// not registered is never started.
namespace HelperKinds {
// This executable parsing one private copy of a user file (palettes,
// templates, pose sets, brushes, projects, media for scene checks).
inline constexpr char ParseHelper[] = "parse_helper";
// This executable creating a GL context to report the graphics capability.
inline constexpr char GraphicsProbe[] = "graphics_probe";
// This executable decoding one image for intake through its native reader.
inline constexpr char ImageDecode[] = "image_decode";
// This executable holding one read-only user scene (scene access).
inline constexpr char SceneHost[] = "scene_host";
// This executable converting or verifying drawings for a conversion job.
inline constexpr char ConversionHelper[] = "conversion_helper";
// This executable exporting one private snapshot of a document to Lottie
// (export.submit): it reads the snapshot in its staging directory and writes
// animation.json and images/ there; no network, no GPU.
inline constexpr char LottieExport[] = "lottie_export";
// This executable decoding every drawing of private copies of a .pli, .tlv or
// PNG files (cast.relink.probe, full mode of the media helper).
inline constexpr char MediaDecodeFull[] = "media_decode_full";
// The configured ffprobe checking a rendered movie.
inline constexpr char MovieProbe[] = "movie_probe";
// The configured FFmpeg programs reporting their versions and abilities.
inline constexpr char MediaToolsProbe[] = "media_tools_probe";
// The configured ffprobe checking a private copy of a compressed audio file
// in its job directory (audio.decode).
inline constexpr char ProgramFfprobe[] = "program:ffprobe";
// The configured ffmpeg decoding that copy into its job directory.
inline constexpr char ProgramFfmpeg[] = "program:ffmpeg";
// The configured Rhubarb analysing a job's input.wav (lipsync.analyze).
inline constexpr char ProgramRhubarb[] = "program:rhubarb";
// The configured Rhubarb reporting its version.
inline constexpr char LipsyncToolsProbe[] = "lipsync_tools_probe";
// The configured FFmpeg that the editor's own readers and writers start
// (toonzlib/thirdparty.cpp, through the launcher hook): the MP4, GIF, WebM and
// APNG writers, video frame extraction, the audio decoders and the capability
// query. It reads and writes the folders the arguments of that start name.
inline constexpr char NativeFfmpeg[] = "native:ffmpeg";
// The configured ffprobe those readers start to read a video's streams.
inline constexpr char NativeFfprobe[] = "native:ffprobe";
#ifdef BUILD_UI_PORT_TESTS
// This executable trying to escape its sandbox (tests only; a release build
// has no such kind).
inline constexpr char SandboxProbe[] = "sandbox_probe";
#endif
}  // namespace HelperKinds

// What one kind of helper may do. The policy is declarative: the launcher
// checks a start against it, and an OS sandbox applied inside startHelper()
// restricts the process to it (reads, writes, network, GPU); the deadline,
// memory and output bounds are enforced by the code that supervises the
// helper, which reads them from here.
struct HelperPolicy final {
  QString kind;
  // The process class tool effects name (automation_effects.cpp).
  QString processClass;
  // True when the program is one the user configured (FFmpeg, Rhubarb);
  // false when it is this executable in a helper mode.
  bool configuredProgram = false;
  // What it reads: application (this executable and its bundle), staging
  // (its staging directory), input_roots (the worker's input roots),
  // media_tools (the configured media tools directory), lipsync_tools (the
  // configured lip-sync tools directory and its res/ tree), named_files
  // (files the start names in HelperLaunch::readPaths), named_directories
  // (folders the start names in HelperLaunch::readDirectories).
  QStringList reads;
  // True when its staging directory is its one writable directory; false
  // when it writes no file.
  bool writesStaging = false;
  // True when the folders the start names in HelperLaunch::writeDirectories
  // are writable (and readable): a program that writes where its caller asked,
  // outside any staging directory. A start names the folders; the policy only
  // says that this kind may.
  bool writesNamedDirectories = false;
  bool network       = false;
  bool gpu           = false;
  // Longest wall-clock run the supervisor allows; a scene host's bound is
  // its start and open, each later request has its own.
  int deadlineMs = 0;
  // Memory and output bounds; -1 when the supervisor does not bound it.
  qint64 memoryBytes = -1;
  qint64 outputBytes = -1;
};

// One start of a helper.
struct HelperLaunch final {
  QString kind;
  // The configured program's path; empty for this executable.
  QString program;
  QStringList arguments;
  // The working directory, which the helper may write when its policy
  // allows; empty for a helper that writes nothing.
  QString stagingDirectory;
  // Files outside its categories the helper reads (named_files).
  QStringList readPaths;
  // Folders the helper reads (named_directories) and writes
  // (HelperPolicy::writesNamedDirectories). Each exists and is not a
  // filesystem root.
  QStringList readDirectories;
  QStringList writeDirectories;
  // The directories a helper that reads input_roots may read (the worker's
  // input roots).
  QStringList inputRoots;
  // Variables added to the worker's environment, which a self-launched
  // helper inherits without the worker's private control channel. The
  // sandbox profile variable is never accepted here: startHelper() alone
  // sets it. A
  // configured program inherits nothing and takes none: it starts with the
  // fixed environment of R-PROG-8 (contract w7-audio §2), PATH of the system
  // directories, LC_ALL=C and, when the start has a staging directory, HOME
  // and TMPDIR (Windows TEMP and TMP) set to it. Windows adds SystemRoot and
  // LOCALAPPDATA, which the loader and an AppContainer start require.
  QHash<QString, QString> environment;
  // True: standard input is a pipe the caller writes; false: null device.
  bool standardInput = false;
  // True: the caller reads standard error; false: it is discarded.
  bool standardError = false;
};

// Every registered helper policy.
const QVector<HelperPolicy>& helperPolicies();

// The policy of a registered kind.
//
// Throws:
//   Error: internal_error for a kind that is not registered.
const HelperPolicy& helperPolicy(const QString& kind);

// Configure `process` for `launch` under its kind's policy and start it,
// under the platform's sandbox (automation_sandbox.h).
//
// Args:
//   process: A process that has not been started; the caller supervises it.
//   launch: The start; its kind must be registered.
// Returns:
//   The policy the helper runs under, for its supervisor's bounds.
// Throws:
//   Error: internal_error, before anything starts, when the kind is not
//   registered or the start does not fit the policy (a program for a
//   self-launched kind or none for a configured one, no staging directory
//   for a kind that writes it, named files or input roots the policy does
//   not read, added environment variables for a configured program or the
//   sandbox profile variable), or, with details.reason sandbox_profile, a
//   path the sandbox profile cannot name.
const HelperPolicy& startHelper(QProcess& process, const HelperLaunch& launch);

// Route every program toonzlib starts (ThirdParty::run*) through startHelper(),
// under the native:ffmpeg and native:ffprobe policies. A start the hook
// refuses (a tree that breaks a tool rule, a program no policy covers, an
// access outside the policy, a sandbox that cannot be built) is logged and
// leaves the process unstarted with QProcess::FailedToStart, which the callers
// already handle as a program that is not there. Called once while the worker
// initializes, before any thread starts a program.
void routeToonzlibProgramsThroughLauncher();

#ifdef BUILD_UI_PORT_TESTS
void runAutomationHelperLaunchTests();
#endif

}  // namespace GroundzeroAutomation
