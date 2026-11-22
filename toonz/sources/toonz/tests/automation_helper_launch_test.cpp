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
// runner, automation_configured_program.cpp).
const QStringList& launchedKinds() {
  static const QStringList kinds{
      HelperKinds::ParseHelper,      HelperKinds::GraphicsProbe,
      HelperKinds::ImageDecode,      HelperKinds::SceneHost,
      HelperKinds::LottieExport,
      HelperKinds::ConversionHelper, HelperKinds::MovieProbe,
      HelperKinds::MediaToolsProbe,  HelperKinds::ProgramFfprobe,
      HelperKinds::ProgramFfmpeg,    HelperKinds::ProgramRhubarb,
      HelperKinds::LipsyncToolsProbe, HelperKinds::SandboxProbe,
      HelperKinds::MediaDecodeFull};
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
  const QStringList categories{"application", "staging",     "input_roots",
                               "media_tools", "lipsync_tools", "named_files"};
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
#endif

}  // namespace

void runAutomationHelperLaunchTests() {
  const std::pair<const char*, std::function<void()>> cases[]{
      {"every launched kind has a policy", everyLaunchedKindHasAPolicy},
      {"policies are complete", policiesAreComplete},
      {"starts outside the policy are refused",
       startsOutsideThePolicyAreRefused},
#ifndef _WIN32
      {"start configures the process", startConfiguresTheProcess},
#endif
  };
  for (const auto& test : cases) {
    test.second();
    std::cout << "automation-helper-launch-test: " << test.first << " PASS\n";
  }
}

}  // namespace GroundzeroAutomation
