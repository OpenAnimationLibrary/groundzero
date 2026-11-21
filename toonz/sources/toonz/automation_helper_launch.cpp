#include "automation_helper_launch.h"

#include "automation_conversion.h"
#include "automation_scene_host.h"
#include "automation_shared_parse.h"

#include <QCoreApplication>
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

QVector<HelperPolicy> registeredPolicies() {
  using namespace HelperKinds;
  HelperPolicy host =
      selfHelper(SceneHost, "scene_host", true, SceneHostOpenDeadlineMs,
                 SceneHostMemoryBytes, 9 * MiB);
  host.reads.append("input_roots");
  return {
      selfHelper(ParseHelper, "parse_helper", false, SharedParseDeadlineMs,
                 SharedParseMemoryBytes, 8 * MiB),
      selfHelper(GraphicsProbe, "parse_helper", true, GraphicsProbeDeadlineMs,
                 SharedParseMemoryBytes, 8 * MiB),
      // The decoder's reply is one line beside the PNG it writes; its
      // supervisor does not bound the output (BUGS.md, w7-base).
      selfHelper(ImageDecode, "parse_helper", false, SharedParseDeadlineMs,
                 SharedParseMemoryBytes, -1),
      host,
      // Rasterize and SVG export draw vectors through offline GL.
      selfHelper(ConversionHelper, "conversion_helper", true,
                 ConversionMaxDeadlineMs, ConversionHelperMemoryBytes,
                 ConversionHelperOutputBytes),
      // The deadline covers the whole verification: two hashes and the probe.
      mediaTool(MovieProbe, {"media_tools", "named_files"}, 60000, 1 * MiB),
      mediaTool(MediaToolsProbe, {"media_tools"}, 10000, 1 * MiB)};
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
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.remove("GROUNDZERO_AUTOMATION_CONTROL_FD");
  for (auto entry = launch.environment.cbegin();
       entry != launch.environment.cend(); ++entry)
    environment.insert(entry.key(), entry.value());
  process.setProcessEnvironment(environment);
  if (!launch.stagingDirectory.isEmpty())
    process.setWorkingDirectory(launch.stagingDirectory);
  process.setProcessChannelMode(QProcess::SeparateChannels);
  if (!launch.standardInput)
    process.setStandardInputFile(QProcess::nullDevice());
  if (!launch.standardError)
    process.setStandardErrorFile(QProcess::nullDevice());
  process.setProgram(launch.program.isEmpty()
                         ? QCoreApplication::applicationFilePath()
                         : launch.program);
  process.setArguments(launch.arguments);
  process.start();
  return policy;
}

}  // namespace GroundzeroAutomation
