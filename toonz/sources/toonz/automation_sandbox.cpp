#include "automation_sandbox.h"

#include "automation_helper_launch.h"

#include <QCoreApplication>

#include <iostream>

namespace GroundzeroAutomation {
namespace {

// The starts outside the launcher, one row each (contract w7-helper-sandbox
// D-SB-10 and D-SB-11): the Neural helper (toonzlib/neuralstyle.cpp) and the
// native MP4 writer's FFmpeg (toonzlib/thirdparty.cpp runFFmpeg).
constexpr const char* Exclusions[] = {"neural_helper", "mp4_writer_ffmpeg"};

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

// One denial that names its own exceptions, so the profile does not depend on
// the order of its rules.
QString denyUnless(const QString& operation, const QStringList& allowed) {
  if (allowed.isEmpty()) return "(deny " + operation + ")";
  return "(deny " + operation + " (require-not (require-any " +
         allowed.join(' ') + ")))";
}

QStringList networkRules() { return {"(deny network*)"}; }

QStringList signalRules() {
  return {"(deny signal (require-not (target self)))"};
}

QStringList execRules(const SandboxRequest& request) {
  return {denyUnless("process-exec*", filters({}, request.execFiles))};
}

// A program that may be executed may also be read.
QStringList fileRules(const SandboxRequest& request) {
  return {denyUnless("file-read-data",
                     filters(request.readSubpaths,
                             request.readFiles + request.execFiles)),
          denyUnless("file-write*",
                     filters(request.writeSubpaths, request.writeFiles)),
          // A hard link would give a file outside the write set a name
          // inside it.
          denyUnless("file-link",
                     filters(request.writeSubpaths, request.writeFiles))};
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
  QStringList lines{"(version 1)", "(allow default)"};
  lines += networkRules();
  lines += signalRules();
  lines += execRules(request);
  lines += fileRules(request);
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
