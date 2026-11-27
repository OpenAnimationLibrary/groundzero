#include "automation_sandbox.h"

#include "automation_helper_launch.h"

#include <QCoreApplication>

#include <iostream>

namespace GroundzeroAutomation {
namespace {

// The starts outside the launcher, one row each (contract w7-helper-sandbox
// D-SB-10): the Neural helper (toonzlib/neuralstyle.cpp). The native MP4
// writer's FFmpeg and the other starts of toonzlib/thirdparty.cpp were the
// second row (D-SB-11, "for W7 only"); they now start through the launcher
// hook (routeToonzlibProgramsThroughLauncher), so that row is gone.
constexpr const char* Exclusions[] = {"neural_helper"};

[[noreturn]] void refuseProfile(const char* message) {
  throw Error("internal_error", QString::fromUtf8(message),
              {{"reason", "sandbox_profile"}});
}

QString quoted(const QString& text) {
  QString result = "\"";
  for (const QChar character : text) {
    if (character.unicode() < 0x20 || character.unicode() == 0x7f)
      refuseProfile("A sandbox profile path has a control character.");
    if (character == '\\' || character == '"') result += '\\';
    result += character;
  }
  return result + '"';
}

QStringList filters(const QStringList& subpaths, const QStringList& files) {
  QStringList result;
  for (const QString& path : subpaths)
    result.append("(subpath " + quoted(path) + ")");
  for (const QString& path : files)
    result.append("(literal " + quoted(path) + ")");
  return result;
}

// What every helper needs that system.sb does not give it: the metadata of any
// path (stat; no contents), forks for the programs it may execute, and its own
// signals. Other processes' signals, execution and every read and write outside
// the request are refused by the default; the network is refused outright.
QStringList baseRules() {
  // The system profile allows some network sockets; no helper may use one.
  return {"(deny network*)", "(allow file-read-metadata)",
          "(allow process-fork)", "(allow signal (target self))"};
}

QStringList execRules(const SandboxRequest& request) {
  if (request.execFiles.isEmpty()) return {};
  return {"(allow process-exec* " + filters({}, request.execFiles).join(' ') +
          ")"};
}

// A program that may be executed may also be read.
QStringList fileRules(const SandboxRequest& request) {
  const QStringList reads =
      filters(request.readSubpaths, request.readFiles + request.execFiles);
  const QStringList writes = filters(request.writeSubpaths, request.writeFiles);
  QStringList rules;
  if (!reads.isEmpty())
    rules.append("(allow file-read-data " + reads.join(' ') + ")");
  if (!writes.isEmpty()) {
    // A hard link would give a file outside the write set a name inside it,
    // so a link is allowed only where the write is.
    rules.append("(allow file-write* " + writes.join(' ') + ")");
    rules.append("(allow file-link " + writes.join(' ') + ")");
  }
  return rules;
}

// The graphics kinds open the GPU's user clients and look up its services.
QStringList gpuRules(const SandboxRequest& request) {
  if (!request.gpu) return {};
  return {"(allow iokit-open)", "(allow mach-lookup)"};
}

}  // namespace

SandboxMode sandboxMode() {
#if defined(__APPLE__)
  return SandboxMode::Profile;
#elif defined(_WIN32)
  return SandboxMode::AppContainer;
#else
  return SandboxMode::None;
#endif
}

QString sandboxModeName(SandboxMode mode) {
  switch (mode) {
  case SandboxMode::Profile: return "profile";
  case SandboxMode::AppContainer: return "app_container";
  case SandboxMode::None: return "none";
  }
  return "none";
}

QString sandboxProfileText(const SandboxRequest& request) {
  QStringList lines{"(version 1)", "(deny default)", "(import \"system.sb\")"};
  lines += baseRules();
  lines += execRules(request);
  lines += fileRules(request);
  lines += gpuRules(request);
  return lines.join('\n') + '\n';
}

QStringList sandboxContainedKinds() {
  QStringList kinds;
  if (sandboxMode() == SandboxMode::None) return kinds;
  for (const HelperPolicy& policy : helperPolicies()) {
#ifdef _WIN32
    if (!containsOnWindows(policy)) continue;
#endif
    kinds.append(policy.kind);
  }
  return kinds;
}

QStringList sandboxExclusions() {
  QStringList names;
  for (const char* name : Exclusions) names.append(QString::fromLatin1(name));
#ifdef _WIN32
  // The scene host reads the worker's input roots (contract section 4).
  names.append("scene_host_windows");
#endif
  return names;
}

#ifndef __APPLE__
SandboxPlan planHelperSandbox(const HelperPolicy&, const HelperLaunch& launch) {
  SandboxPlan plan;
  plan.program   = launch.program.isEmpty()
                       ? QCoreApplication::applicationFilePath()
                       : launch.program;
  plan.arguments = launch.arguments;
  return plan;
}

void enterHelperSandbox() {}

int runSandboxTrampoline(int, char*[]) {
  std::cerr << SandboxFailureMarker
            << " this platform has no sandbox trampoline\n";
  return SandboxFailedExit;
}
#endif

}  // namespace GroundzeroAutomation
