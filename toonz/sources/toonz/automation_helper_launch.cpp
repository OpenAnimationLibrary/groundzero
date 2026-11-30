#include "automation_helper_launch.h"

#include "automation_conversion.h"
#include "automation_export.h"
#include "automation_media_decode.h"
#include "automation_sandbox.h"
#include "automation_scene_host.h"
#include "automation_shared_parse.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>

namespace GroundzeroAutomation {
namespace {

constexpr qint64 MiB = 1024LL * 1024;

HelperPolicy selfHelper(const QString& kind, const QString& processClass,
                        bool gpu, int deadlineMs, qint64 memoryBytes,
                        qint64 outputBytes) {
  HelperPolicy policy;
  policy.kind          = kind;
  policy.processClass  = processClass;
  policy.reads         = QStringList{"application", "staging"};
  policy.writesStaging = true;
  policy.gpu           = gpu;
  policy.deadlineMs    = deadlineMs;
  policy.memoryBytes   = memoryBytes;
  policy.outputBytes   = outputBytes;
  return policy;
}

HelperPolicy mediaTool(const QString& kind, const QStringList& reads,
                       int deadlineMs, qint64 outputBytes) {
  HelperPolicy policy;
  policy.kind              = kind;
  policy.processClass      = "media_tools";
  policy.configuredProgram = true;
  policy.reads             = reads;
  policy.deadlineMs        = deadlineMs;
  policy.outputBytes       = outputBytes;
  return policy;
}

// A configured program run in a job directory, which it reads and writes
// (contract w7-audio §4, §5): the bounds are the largest a run may ask for.
HelperPolicy jobProgram(const QString& kind, const QString& processClass,
                        int deadlineMs, qint64 memoryBytes,
                        qint64 outputBytes) {
  HelperPolicy policy;
  policy.kind              = kind;
  policy.processClass      = processClass;
  policy.configuredProgram = true;
  policy.reads             = QStringList{processClass, "staging"};
  policy.writesStaging     = true;
  policy.deadlineMs        = deadlineMs;
  policy.memoryBytes       = memoryBytes;
  policy.outputBytes       = outputBytes;
  return policy;
}

// A program the editor's readers and writers start through toonzlib. It reads
// the folders and files the start names and writes the folders it names: the
// writer's destination, the media cache. The caller supervises it, so no
// bound but the deadline of its slowest start (a movie render) is stated.
HelperPolicy nativeProgram(const QString& kind, bool writes) {
  HelperPolicy policy = mediaTool(
      kind, {"media_tools", "named_files", "named_directories"}, 600000, -1);
  policy.writesNamedDirectories = writes;
  return policy;
}

HelperPolicy lipsyncProbe() {
  HelperPolicy policy = mediaTool(HelperKinds::LipsyncToolsProbe,
                                  {"lipsync_tools"}, 10000, 64 * 1024);
  policy.processClass = "lipsync_tools";
  return policy;
}

QVector<HelperPolicy> registeredPolicies() {
  using namespace HelperKinds;
  HelperPolicy host =
      selfHelper(SceneHost, "scene_host", true, SceneHostOpenDeadlineMs,
                 SceneHostMemoryBytes, 9 * MiB);
  host.reads.append("input_roots");
  // A project file is read where it lies, named by the parse that needs it.
  HelperPolicy parse = selfHelper(ParseHelper, "parse_helper", false,
                                  SharedParseDeadlineMs, SharedParseMemoryBytes,
                                  8 * MiB);
  parse.reads.append("named_files");
  QVector<HelperPolicy> policies{
      parse,
      selfHelper(GraphicsProbe, "parse_helper", true, GraphicsProbeDeadlineMs,
                 SharedParseMemoryBytes, 8 * MiB),
      // The decoder's reply is one line beside the PNG it writes; the
      // supervisor kills it past this bound like the other helpers.
      selfHelper(ImageDecode, "parse_helper", false, SharedParseDeadlineMs,
                 SharedParseMemoryBytes, 1 * MiB),
      host,
      // The exporter renders raster drawings with the native level writers,
      // never through OpenGL; the reply is one line.
      selfHelper(HelperKinds::LottieExport, "parse_helper", false,
                 LottieExportDeadlineMs, LottieExportMemoryBytes, 1 * MiB),
      // Every drawing of a relink probe's copies; it writes nothing and
      // reads only its staging folder.
      selfHelper(MediaDecodeFull, "parse_helper", false, MediaFullDeadlineMs,
                 MediaFullMemoryBytes, MediaFullOutputBytes),
      // Rasterize and SVG export draw vectors through offline GL.
      selfHelper(ConversionHelper, "conversion_helper", true,
                 ConversionMaxDeadlineMs, ConversionHelperMemoryBytes,
                 ConversionHelperOutputBytes),
      // The deadline covers the whole verification, two hashes and the probe,
      // plus ProbeMsPerFrame for every frame (automation_media.cpp).
      mediaTool(MovieProbe, {"media_tools", "named_files"}, 60000, 1 * MiB),
      mediaTool(MediaToolsProbe, {"media_tools"}, 10000, 1 * MiB),
      jobProgram(ProgramFfprobe, "media_tools", 10000, 1024 * MiB, 1 * MiB),
      jobProgram(ProgramFfmpeg, "media_tools", 600000, 1024 * MiB, 64 * 1024),
      jobProgram(ProgramRhubarb, "lipsync_tools", 600000, 2048 * MiB, 1 * MiB),
      lipsyncProbe(), nativeProgram(NativeFfmpeg, true),
      nativeProgram(NativeFfprobe, false)};
#ifdef BUILD_UI_PORT_TESTS
  policies.append(selfHelper(SandboxProbe, "parse_helper", false,
                             SharedParseDeadlineMs, SharedParseMemoryBytes,
                             1 * MiB));
#endif
  return policies;
}

[[noreturn]] void refuseLaunch(const HelperLaunch& launch,
                               const QString& reason) {
  throw Error("internal_error",
              "A helper start does not fit its registered policy.",
              {{"kind", launch.kind}, {"reason", reason}});
}

void requireFits(const HelperPolicy& policy, const HelperLaunch& launch) {
  if (policy.configuredProgram == launch.program.isEmpty())
    refuseLaunch(launch, policy.configuredProgram ? "program_missing"
                                                  : "program_not_allowed");
  if (policy.writesStaging == launch.stagingDirectory.isEmpty())
    refuseLaunch(launch, policy.writesStaging ? "staging_missing"
                                              : "staging_not_allowed");
  if (!launch.readPaths.isEmpty() && !policy.reads.contains("named_files"))
    refuseLaunch(launch, "named_files_not_allowed");
  if (!launch.inputRoots.isEmpty() && !policy.reads.contains("input_roots"))
    refuseLaunch(launch, "input_roots_not_allowed");
  if (!launch.readDirectories.isEmpty() &&
      !policy.reads.contains("named_directories"))
    refuseLaunch(launch, "named_directories_not_allowed");
  if (!launch.writeDirectories.isEmpty() && !policy.writesNamedDirectories)
    refuseLaunch(launch, "write_directories_not_allowed");
  // A folder that is the whole disk would make the grant meaningless.
  for (const QStringList* directories :
       {&launch.readDirectories, &launch.writeDirectories})
    for (const QString& directory : *directories)
      if (QDir(directory).isRoot()) refuseLaunch(launch, "directory_is_root");
  if (policy.configuredProgram && !launch.environment.isEmpty())
    refuseLaunch(launch, "environment_not_allowed");
  // No caller supplies or overrides a sandbox profile.
  if (launch.environment.contains(SandboxProfileVariable))
    refuseLaunch(launch, "environment_not_allowed");
}

// R-PROG-8 (contract w7-audio §2): a configured program inherits nothing from
// the worker, so no DYLD_, LD_, proxy or user variable changes what it runs.
// The one exception is LOCALAPPDATA on Windows, below.
QProcessEnvironment programEnvironment(const QString& staging) {
  QProcessEnvironment environment;
#ifdef _WIN32
  const QProcessEnvironment inherited =
      QProcessEnvironment::systemEnvironment();
  const QString system = inherited.value("SystemRoot", "C:\\Windows");
  environment.insert("PATH", system + "\\System32");
  // The Windows loader and C runtime look the system folder up through it.
  environment.insert("SystemRoot", system);
  // CreateProcess starts a program in an AppContainer only when the block
  // names LOCALAPPDATA (ERROR_ENVVAR_NOT_FOUND otherwise): it rewrites
  // LOCALAPPDATA, TEMP and TMP to folders of the container's own profile, so
  // the program sees those, not the user's folder or the staging folder.
  environment.insert(
      "LOCALAPPDATA",
      inherited.value("LOCALAPPDATA",
                      QDir::toNativeSeparators(QDir::homePath() +
                                               "/AppData/Local")));
#else
  environment.insert("PATH", "/usr/bin:/bin");
#endif
  environment.insert("LC_ALL", "C");
  if (staging.isEmpty()) return environment;
  environment.insert("HOME", staging);
#ifdef _WIN32
  environment.insert("TEMP", staging);
  environment.insert("TMP", staging);
#else
  environment.insert("TMPDIR", staging);
#endif
  return environment;
}

#ifdef BUILD_UI_PORT_TESTS
// Tests only: the configured-program kinds GROUNDZERO_TEST_UNSANDBOXED_KINDS
// names (comma separated) start without their sandbox, for a fixture that
// signals its start by writing a file the profile does not allow (the movie
// probe fixture's marker). Every other test runs the profile.
bool testUnsandboxed(const HelperPolicy& policy) {
  if (!policy.configuredProgram) return false;
  const QStringList kinds =
      qEnvironmentVariable("GROUNDZERO_TEST_UNSANDBOXED_KINDS")
          .split(',', Qt::SkipEmptyParts);
  return kinds.contains(policy.kind);
}

// Tests only: a configured program inherits nothing, so the mode the encoder
// fixture reads (no-read: never drain the pipe) is handed to it by name. The
// macOS sandbox trampoline passes it on (automation_sandbox_macos.cpp).
void passTestEncoderMode(QProcessEnvironment& environment) {
  if (qEnvironmentVariableIsSet(TestEncoderModeVariable))
    environment.insert(TestEncoderModeVariable,
                       qEnvironmentVariable(TestEncoderModeVariable));
}
#endif

QProcessEnvironment helperEnvironment(const HelperLaunch& launch) {
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.remove("GROUNDZERO_AUTOMATION_CONTROL_FD");
  environment.remove(SandboxProfileVariable);
  for (auto entry = launch.environment.cbegin();
       entry != launch.environment.cend(); ++entry)
    environment.insert(entry.key(), entry.value());
  return environment;
}

}  // namespace

const QVector<HelperPolicy>& helperPolicies() {
  static const QVector<HelperPolicy> policies = registeredPolicies();
  return policies;
}

const HelperPolicy& helperPolicy(const QString& kind) {
  for (const HelperPolicy& policy : helperPolicies())
    if (policy.kind == kind) return policy;
  throw Error("internal_error", "A helper kind has no registered policy.",
              {{"kind", kind}});
}

const HelperPolicy& startHelper(QProcess& process, const HelperLaunch& launch) {
  const HelperPolicy& policy = helperPolicy(launch.kind);
  requireFits(policy, launch);
  SandboxPlan plan;
#ifdef BUILD_UI_PORT_TESTS
  if (testUnsandboxed(policy)) {
    plan.program   = launch.program;
    plan.arguments = launch.arguments;
  } else
#endif
    plan = planHelperSandbox(policy, launch);
  QProcessEnvironment environment =
      policy.configuredProgram ? programEnvironment(launch.stagingDirectory)
                               : helperEnvironment(launch);
#ifdef BUILD_UI_PORT_TESTS
  if (policy.configuredProgram) passTestEncoderMode(environment);
#endif
  if (!plan.profile.isEmpty()) {
    environment.insert(SandboxProfileVariable, plan.profile);
    // A contained helper cannot write the system temporary folder.
    if (!policy.configuredProgram && !launch.stagingDirectory.isEmpty() &&
        !launch.environment.contains("TMPDIR"))
      environment.insert("TMPDIR", launch.stagingDirectory);
  }
#ifdef _WIN32
  // Nor can one in an AppContainer write the user's temporary folder.
  if (containsOnWindows(policy) && !policy.configuredProgram &&
      !launch.stagingDirectory.isEmpty())
    for (const char* name : {"TEMP", "TMP"})
      if (!launch.environment.contains(QLatin1String(name)))
        environment.insert(QLatin1String(name),
                           QDir::toNativeSeparators(launch.stagingDirectory));
#endif
  process.setProcessEnvironment(environment);
  if (!launch.stagingDirectory.isEmpty())
    process.setWorkingDirectory(launch.stagingDirectory);
  process.setProcessChannelMode(QProcess::SeparateChannels);
  if (!launch.standardInput)
    process.setStandardInputFile(QProcess::nullDevice());
  if (!launch.standardError)
    process.setStandardErrorFile(QProcess::nullDevice());
  process.setProgram(plan.program);
  process.setArguments(plan.arguments);
#ifdef _WIN32
#ifdef BUILD_UI_PORT_TESTS
  if (!testUnsandboxed(policy))
#endif
  {
    // A program with no staging folder would inherit the worker's working
    // folder, which its container may not read; the folder of the program
    // itself is one it is granted.
    if (containsOnWindows(policy) && launch.stagingDirectory.isEmpty() &&
        !launch.program.isEmpty())
      process.setWorkingDirectory(QFileInfo(launch.program).absolutePath());
    containHelperProcess(process, policy, launch);
  }
#endif
  process.start();
  return policy;
}

}  // namespace GroundzeroAutomation
