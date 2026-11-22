#include "automation_helper_launch.h"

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
// automation_conversion.cpp, automation_media.cpp, automation_runtime.cpp).
const QStringList& launchedKinds() {
  static const QStringList kinds{
      HelperKinds::ParseHelper,      HelperKinds::GraphicsProbe,
      HelperKinds::ImageDecode,      HelperKinds::SceneHost,
      HelperKinds::ConversionHelper, HelperKinds::MovieProbe,
      HelperKinds::MediaToolsProbe};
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
  const QStringList categories{"application", "staging", "input_roots",
                               "media_tools", "named_files"};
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
      require(!policy.writesStaging && policy.reads.contains("media_tools"),
              "A configured program may write or reads outside its tools");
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
  HelperLaunch unknown;
  unknown.kind = "unregistered_helper";
  QProcess process;
  require(refused([&]() { startHelper(process, unknown); }).code ==
                  "internal_error" &&
              process.state() == QProcess::NotRunning,
          "An unregistered helper kind was started");
}

#ifndef _WIN32
// A configured program starts with the worker's environment less its control
// channel, the start's additions, a null standard input and its arguments.
void startConfiguresTheProcess() {
  qputenv("GROUNDZERO_AUTOMATION_CONTROL_FD", "9");
  HelperLaunch launch;
  launch.kind      = HelperKinds::MovieProbe;
  launch.program   = "/bin/sh";
  launch.arguments = QStringList{
      "-c",
      "printf '%s|%s|' \"${GROUNDZERO_AUTOMATION_CONTROL_FD-unset}\" "
      "\"$HELPER_TEST\"; cat; printf end"};
  launch.readPaths   = QStringList{"/bin/sh"};
  launch.environment = {{"HELPER_TEST", "added"}};
  QProcess process;
  const HelperPolicy& policy = startHelper(process, launch);
  qunsetenv("GROUNDZERO_AUTOMATION_CONTROL_FD");
  require(process.waitForFinished(10000) && policy.kind == launch.kind,
          "The started helper did not finish");
  require(process.readAllStandardOutput() == "unset|added|end",
          "The helper's environment or standard input is not the policy's");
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
