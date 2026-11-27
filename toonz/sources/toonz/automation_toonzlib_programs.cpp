// Every program toonzlib starts (the movie writers, video import, the audio
// decoders and the capability query: thirdparty.cpp) runs under the worker's
// helper policy and operating-system sandbox. toonzlib has no knowledge of
// either, so it hands each start to a launcher (ThirdParty::setProgramLauncher)
// and this file is that launcher. It lifts the exclusion contract
// w7-helper-sandbox recorded as D-SB-11 "for W7 only".
#include "automation_helper_launch.h"

#include "automation_configured_program.h"
#include "automation_runtime.h"

#include "thirdparty.h"

#include <QFileInfo>
#include <QProcess>

#include <iostream>

namespace GroundzeroAutomation {
namespace {

// The policy kind of a program toonzlib starts, or empty when the worker has
// none: pdftoppm, otlut and the editor's Rhubarb are started by the editor
// alone, and the worker's Rhubarb runs through its configured-program kind.
QString nativeKind(ThirdParty::Program program) {
  switch (program) {
  case ThirdParty::Program::FFmpeg: return HelperKinds::NativeFfmpeg;
  case ThirdParty::Program::FFprobe: return HelperKinds::NativeFfprobe;
  case ThirdParty::Program::PdfRenderer:
  case ThirdParty::Program::Otlut:
  case ThirdParty::Program::Rhubarb: return {};
  }
  return {};
}

HelperLaunch nativeLaunch(const ThirdParty::ProgramStart& start) {
  const QString kind = nativeKind(start.program);
  if (kind.isEmpty())
    throw Error("internal_error",
                "The worker has no policy for a program that toonzlib starts.",
                {{"reason", "no_policy"},
                 {"program", QFileInfo(start.executable).fileName()}});
  // R-PROG-5 asked again at the start: a tool tree that a person changed after
  // the render's preflight (quarantined, writable, replaced by a link, a
  // signature that no longer verifies) does not run, and no Gatekeeper dialog
  // can open for a headless call.
  const QString failure = toolTreeRuleFailure(
      mediaToolsSpec(), QFileInfo(start.executable).absolutePath());
  if (!failure.isEmpty())
    throw Error("internal_error",
                "The configured media tools do not pass their rules: " +
                    configuredProgramHint(failure),
                {{"reason", failure},
                 {"program", QFileInfo(start.executable).fileName()}});
  HelperLaunch launch;
  launch.kind             = kind;
  launch.program          = start.executable;
  launch.arguments        = start.arguments;
  launch.readPaths        = start.access.readFiles;
  launch.readDirectories  = start.access.readDirectories;
  launch.writeDirectories = start.access.writeDirectories;
  // The caller configured the channels it writes to and reads from (the
  // writer's frame pipe, its log file, the decoder's output), which the
  // launcher leaves as they are.
  launch.standardInput = true;
  launch.standardError = true;
  return launch;
}

void launchToonzlibProgram(QProcess& process,
                           const ThirdParty::ProgramStart& start) {
  try {
    startHelper(process, nativeLaunch(start));
  } catch (const Error& error) {
    std::cerr << "automation-programs: a start of "
              << QFileInfo(start.executable).fileName().toStdString()
              << " was refused: " << error.message.toStdString() << " ("
              << error.details.value("reason").toString().toStdString()
              << ")\n";
    // A start without a program is QProcess::FailedToStart, which every
    // caller already handles as a program that is not there.
    process.setProgram(QString());
    process.start();
  }
}

}  // namespace

void routeToonzlibProgramsThroughLauncher() {
  ThirdParty::setProgramLauncher(launchToonzlibProgram);
}

}  // namespace GroundzeroAutomation
