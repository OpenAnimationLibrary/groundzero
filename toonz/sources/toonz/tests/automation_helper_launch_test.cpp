#include "automation_helper_launch.h"

#include "automation_sandbox.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QSet>
#include <QTemporaryDir>

#include <functional>
#include <iostream>
#include <stdexcept>

namespace GroundzeroAutomation {
namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

Error refused(const std::function<void()>& call) {
  try {
    call();
  } catch (const Error& error) {
    return error;
  }
  throw std::runtime_error("A helper start was not refused");
}

// The kinds every launch site starts (automation_shared_parse.cpp,
// automation_intake.cpp, automation_scene_access.cpp,
// automation_conversion.cpp, automation_media.cpp, automation_runtime.cpp;
// the program:* and lipsync_tools_probe kinds through the configured-program
// runner, automation_configured_program.cpp; the native:* kinds through the
// launcher hook toonzlib's program starts go through,
// routeToonzlibProgramsThroughLauncher()).
const QStringList& launchedKinds() {
  static const QStringList kinds{
      HelperKinds::ParseHelper,      HelperKinds::GraphicsProbe,
      HelperKinds::ImageDecode,      HelperKinds::SceneHost,
      HelperKinds::LottieExport,
      HelperKinds::ConversionHelper, HelperKinds::MovieProbe,
      HelperKinds::MediaToolsProbe,  HelperKinds::ProgramFfprobe,
      HelperKinds::ProgramFfmpeg,    HelperKinds::ProgramRhubarb,
      HelperKinds::LipsyncToolsProbe, HelperKinds::SandboxProbe,
      HelperKinds::MediaDecodeFull,  HelperKinds::NativeFfmpeg,
      HelperKinds::NativeFfprobe};
  return kinds;
}

void everyLaunchedKindHasAPolicy() {
  QSet<QString> registered;
  for (const HelperPolicy& policy : helperPolicies()) {
    require(!registered.contains(policy.kind),
            "A helper kind is registered twice");
    registered.insert(policy.kind);
  }
  for (const QString& kind : launchedKinds())
    require(registered.contains(kind) && helperPolicy(kind).kind == kind,
            "A helper kind a launch site starts has no policy");
  require(registered.size() == launchedKinds().size(),
          "A registered helper kind is started by no launch site");
  const Error unknown = refused([]() { helperPolicy("unregistered_helper"); });
  require(unknown.code == "internal_error" &&
              unknown.details.value("kind") == "unregistered_helper",
          "An unregistered helper kind was given a policy");
}

void policiesAreComplete() {
  const QStringList classes{"parse_helper",      "media_tools",
                            "neural_helper",     "scene_host",
                            "conversion_helper", "lipsync_tools"};
  const QStringList categories{"application",  "staging",
                               "input_roots",  "media_tools",
                               "lipsync_tools", "named_files",
                               "named_directories"};
  for (const HelperPolicy& policy : helperPolicies()) {
    require(classes.contains(policy.processClass),
            "A helper policy names a process class tools cannot declare");
    require(!policy.network, "A helper policy allows the network");
    require(policy.deadlineMs > 0 && policy.outputBytes != 0 &&
                policy.memoryBytes != 0,
            "A helper policy has no deadline or a zero bound");
    require(!policy.reads.isEmpty(), "A helper policy reads nothing");
    for (const QString& read : policy.reads)
      require(categories.contains(read),
              "A helper policy reads an unknown category");
    if (policy.configuredProgram)
      require((policy.reads.contains("media_tools") ||
               policy.reads.contains("lipsync_tools")) &&
                  policy.writesStaging == policy.reads.contains("staging") &&
                  !policy.reads.contains("application") &&
                  !policy.reads.contains("input_roots"),
              "A configured program reads outside its tools and staging");
    else
      require(policy.writesStaging && policy.reads.contains("application") &&
                  policy.reads.contains("staging"),
              "A self-launched helper does not read and write its staging");
  }
  require(helperPolicy(HelperKinds::GraphicsProbe).gpu &&
              !helperPolicy(HelperKinds::ParseHelper).gpu,
          "Only the graphics probe among parse helpers may use the GPU");
  require(helperPolicy(HelperKinds::SceneHost).reads.contains("input_roots"),
          "A scene host cannot read the levels of its scene");
  // Only the programs that write where their caller asked may name write
  // directories, and none of them is a self-launched helper.
  for (const HelperPolicy& policy : helperPolicies())
    require(!policy.writesNamedDirectories ||
                (policy.configuredProgram &&
                 policy.kind == HelperKinds::NativeFfmpeg),
            "A kind other than the native FFmpeg may write named directories");
  require(helperPolicy(HelperKinds::NativeFfmpeg).writesNamedDirectories &&
              !helperPolicy(HelperKinds::NativeFfprobe)
                   .writesNamedDirectories,
          "The native writer cannot write its destination, or the probe can");
}

QString refusalReason(const HelperLaunch& launch) {
  QProcess process;
  const Error error = refused([&]() { startHelper(process, launch); });
  require(
      error.code == "internal_error" && process.state() == QProcess::NotRunning,
      "A start outside its policy was not refused before it began");
  return error.details.value("reason").toString();
}

void startsOutsideThePolicyAreRefused() {
  HelperLaunch parse;
  parse.kind = HelperKinds::ParseHelper;
  require(refusalReason(parse) == "staging_missing",
          "A self-launched helper started without its staging directory");
  parse.stagingDirectory = "/nonexistent-staging";
  parse.program          = "/bin/sh";
  require(refusalReason(parse) == "program_not_allowed",
          "A self-launched kind started another program");
  parse.program.clear();
  parse.inputRoots = QStringList{"/nonexistent-root"};
  require(refusalReason(parse) == "input_roots_not_allowed",
          "A helper read input roots its policy does not allow");
  parse.inputRoots.clear();
  parse.environment = {{SandboxProfileVariable, "(allow default)"}};
  require(refusalReason(parse) == "environment_not_allowed",
          "A caller supplied a sandbox profile");
  HelperLaunch probe;
  probe.kind = HelperKinds::MediaToolsProbe;
  require(refusalReason(probe) == "program_missing",
          "A configured-program kind started without its program");
  probe.program          = "/nonexistent-ffmpeg";
  probe.stagingDirectory = "/nonexistent-staging";
  require(refusalReason(probe) == "staging_not_allowed",
          "A helper that writes nothing was given a writable directory");
  probe.stagingDirectory.clear();
  probe.readPaths = QStringList{"/nonexistent-movie.mp4"};
  require(refusalReason(probe) == "named_files_not_allowed",
          "A helper read a named file its policy does not allow");
  probe.readPaths.clear();
  probe.environment = {{"DYLD_INSERT_LIBRARIES", "/nonexistent.dylib"}};
  require(refusalReason(probe) == "environment_not_allowed",
          "A configured program was given variables of the caller's choosing");
  HelperLaunch unknown;
  unknown.kind = "unregistered_helper";
  QProcess process;
  require(refused([&]() { startHelper(process, unknown); }).code ==
                  "internal_error" &&
              process.state() == QProcess::NotRunning,
          "An unregistered helper kind was started");
}

// The native kinds are given the folders their arguments name and nothing
// that widens them: no staging directory, no write access for the probe, and
// never a filesystem root.
void nativeStartsOutsideThePolicyAreRefused() {
  HelperLaunch writer;
  writer.kind    = HelperKinds::NativeFfmpeg;
  writer.program = "/nonexistent-ffmpeg";
  writer.stagingDirectory = "/nonexistent-staging";
  require(refusalReason(writer) == "staging_not_allowed",
          "A native program was given a staging directory");
  writer.stagingDirectory.clear();
  writer.writeDirectories = QStringList{"/"};
  require(refusalReason(writer) == "directory_is_root",
          "A native program was allowed to write the whole disk");
  writer.writeDirectories.clear();
  writer.readDirectories = QStringList{"/"};
  require(refusalReason(writer) == "directory_is_root",
          "A native program was allowed to read the whole disk");
  HelperLaunch probe;
  probe.kind             = HelperKinds::NativeFfprobe;
  probe.program          = "/nonexistent-ffprobe";
  probe.writeDirectories = QStringList{"/nonexistent-folder"};
  require(refusalReason(probe) == "write_directories_not_allowed",
          "A native probe was allowed to write a folder");
  HelperLaunch parse;
  parse.kind             = HelperKinds::ParseHelper;
  parse.stagingDirectory = "/nonexistent-staging";
  parse.readDirectories  = QStringList{"/nonexistent-folder"};
  require(refusalReason(parse) == "named_directories_not_allowed",
          "A helper read a folder its policy does not allow");
  parse.readDirectories.clear();
  parse.writeDirectories = QStringList{"/nonexistent-folder"};
  require(refusalReason(parse) == "write_directories_not_allowed",
          "A helper wrote a folder its policy does not allow");
}

#ifndef _WIN32
QByteArray shellOutput(HelperLaunch launch, const QString& script) {
  launch.program   = "/bin/sh";
  launch.arguments = QStringList{"-c", script};
  QProcess process;
  const HelperPolicy& policy = startHelper(process, launch);
  require(process.waitForFinished(10000) && policy.kind == launch.kind,
          "The started helper did not finish");
  return process.readAllStandardOutput();
}

// A configured program starts with the fixed R-PROG-8 environment and nothing
// of the worker's: no control channel, no variable the worker holds; with a
// staging directory it runs there and finds it as HOME and TMPDIR, with a
// null standard input.
void startConfiguresTheProcess() {
  qputenv("GROUNDZERO_AUTOMATION_CONTROL_FD", "9");
  qputenv("GROUNDZERO_HELPER_TEST_MARKER", "inherited");
  const QString script =
      "printf '%s|%s|%s|%s|%s|%s|' \"${GROUNDZERO_AUTOMATION_CONTROL_FD-unset}\" "
      "\"${GROUNDZERO_HELPER_TEST_MARKER-unset}\" \"$PATH\" \"${LC_ALL-unset}\" "
      "\"${HOME-unset}\" \"${TMPDIR-unset}\"; read -r input_line; "
      "printf '%s|' \"$input_line\"; pwd -P";
  HelperLaunch probe;
  probe.kind      = HelperKinds::MovieProbe;
  probe.readPaths = QStringList{"/bin/sh"};
  const QByteArray fixed = shellOutput(probe, script);
  QTemporaryDir staging;
  require(staging.isValid(), "No staging directory for the launch test");
  const QString directory = QDir(staging.path()).canonicalPath();
  HelperLaunch program;
  program.kind             = HelperKinds::ProgramFfmpeg;
  program.stagingDirectory = directory;
  const QByteArray job     = shellOutput(program, script);
  qunsetenv("GROUNDZERO_AUTOMATION_CONTROL_FD");
  qunsetenv("GROUNDZERO_HELPER_TEST_MARKER");
  require(fixed.startsWith("unset|unset|/usr/bin:/bin|C|unset|unset||"),
          "A configured program inherited the worker's environment");
  const QByteArray home = QFile::encodeName(directory);
  require(job == "unset|unset|/usr/bin:/bin|C|" + home + "|" + home + "||" +
                     home + "\n",
          "A configured program's environment or directory is not R-PROG-8's");
}

#ifdef BUILD_UI_PORT_TESTS
// Test builds hand the encoder fixture's mode to a configured program and
// nothing else of the worker's environment: the fixture never enters its
// no-read mode otherwise and the pipe-full cancel case cannot run.
void startPassesTheEncoderModeToAConfiguredProgram() {
  qputenv("GROUNDZERO_TEST_ENCODER_MODE", "no-read");
  qputenv("GROUNDZERO_HELPER_TEST_MARKER", "inherited");
  const QString script =
      "printf '%s|%s' \"${GROUNDZERO_TEST_ENCODER_MODE-unset}\" "
      "\"${GROUNDZERO_HELPER_TEST_MARKER-unset}\"";
  QTemporaryDir staging;
  require(staging.isValid(), "No staging directory for the launch test");
  HelperLaunch program;
  program.kind             = HelperKinds::ProgramFfmpeg;
  program.stagingDirectory = QDir(staging.path()).canonicalPath();
  const QByteArray passed  = shellOutput(program, script);
  qunsetenv("GROUNDZERO_TEST_ENCODER_MODE");
  const QByteArray unset = shellOutput(program, script);
  qunsetenv("GROUNDZERO_HELPER_TEST_MARKER");
  require(passed == "no-read|unset",
          "A configured program did not get the encoder mode alone");
  require(unset == "unset|unset",
          "A configured program got an encoder mode nobody set");
}
#endif
#endif

}  // namespace

void runAutomationHelperLaunchTests() {
  const std::pair<const char*, std::function<void()>> cases[]{
      {"every launched kind has a policy", everyLaunchedKindHasAPolicy},
      {"policies are complete", policiesAreComplete},
      {"starts outside the policy are refused",
       startsOutsideThePolicyAreRefused},
      {"native starts outside the policy are refused",
       nativeStartsOutsideThePolicyAreRefused},
#ifndef _WIN32
      {"start configures the process", startConfiguresTheProcess},
#ifdef BUILD_UI_PORT_TESTS
      {"start passes the encoder mode to a configured program",
       startPassesTheEncoderModeToAConfiguredProgram},
#endif
#endif
  };
  for (const auto& test : cases) {
    test.second();
    std::cout << "automation-helper-launch-test: " << test.first << " PASS\n";
  }
}

}  // namespace GroundzeroAutomation
