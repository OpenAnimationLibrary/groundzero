// SPDX-License-Identifier: BSD-3-Clause

// A render farm server used to run whatever command line its controller sent:
// only the names tcomposer and tcleanup were remapped to the local programs,
// and any other command, or any program whose name merely contained one of the
// two, ran as sent. Anyone who could reach a farm node could run any command
// on it. The server now runs only tcomposer and tcleanup from its own install
// folder, with the arguments TFarmTask builds, and refuses every other
// command line with a reason (TFarmCommand::check).
//
// This test builds command lines the way the farm controller does (through
// TFarmTask) and checks that they are accepted and give the arguments the
// local executor would run; then that a foreign command, a program path
// outside the install folder and every unexpected or malformed argument are
// refused.

#include "tfarmcommand.h"
#include "tfarmtask.h"

#include <QCoreApplication>
#include <QString>
#include <QStringList>

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

const QString cInstall = "/opt/groundzero/bin";
const QString cScene   = "/farm/scenes/shot 01.tnz";
const QString cOutput  = "/farm/renders/shot 01.png";

QString programIn(const QString& name) {
#ifdef _WIN32
  return cInstall + "/" + name + ".exe";
#else
  return cInstall + "/" + name;
#endif
}

std::string shown(const QString& text) { return text.toStdString(); }

// A path as the controller writes it into a command line on this platform
QString native(const QString& path) {
  return QString::fromStdWString(TFilePath(path.toStdString()).getWideString());
}

std::string shown(const QStringList& list) {
  return "[" + list.join(" | ").toStdString() + "]";
}

// A render chunk the way the editor's batch builds it for a farm
std::unique_ptr<TFarmTask> renderTask(int threadsIndex, int maxTileSizeIndex) {
  return std::make_unique<TFarmTask>(
      "7.01", "shot 01", true, "artist", "desk", 24, 50,
      TFilePath(cScene.toStdString()), TFilePath(cOutput.toStdString()), 1, 24,
      1, 1, 0, 24, threadsIndex, maxTileSizeIndex, Overwrite_Off, false);
}

std::unique_ptr<TFarmTask> cleanupTask(OverwriteBehavior overwrite,
                                       bool onlyVisible) {
  return std::make_unique<TFarmTask>("8", "cleanup", false, "artist", "desk", 1,
                                     50, TFilePath(cScene.toStdString()),
                                     TFilePath(), 0, 0, 0, 0, 0, 0, 0, 0,
                                     overwrite, onlyVisible);
}

TFarmCommand::Result requireAccepted(const QString& line) {
  TFarmCommand::Result result = TFarmCommand::check(line, cInstall);
  require(result.accepted,
          "refused " + shown(line) + " because " + shown(result.reason));
  require(result.reason.isEmpty(),
          "accepted " + shown(line) + " with a reason " + shown(result.reason));
  return result;
}

void requireProgram(const TFarmCommand::Result& result, bool composer,
                    const QString& line) {
  const QString name = composer ? "tcomposer" : "tcleanup";
  require(result.composer == composer,
          shown(line) + " is taken for the wrong program");
  require(result.program == programIn(name),
          shown(line) + " runs " + shown(result.program) + " instead of " +
              shown(programIn(name)));
}

void requireArguments(const TFarmCommand::Result& result,
                      const QStringList& expected, const QString& line) {
  require(result.arguments == expected, shown(line) + " gives the arguments " +
                                            shown(result.arguments) +
                                            " instead of " + shown(expected));
}

void requireRefused(const QString& line, const QString& reasonPart) {
  TFarmCommand::Result result = TFarmCommand::check(line, cInstall);
  require(!result.accepted, "accepted " + shown(line));
  require(result.program.isEmpty() && result.arguments.isEmpty(),
          "refused " + shown(line) + " but left a program to run");
  require(result.reason.contains(reasonPart),
          "refused " + shown(line) + " with the reason " +
              shown(result.reason) + ", not one with " + shown(reasonPart));
}

//------------------------------------------------------------------------------

void checkRenderBuiltByTheController() {
  auto task         = renderTask(2, 0);
  QString line      = task->getCommandLine();
  const auto result = requireAccepted(line);
  requireProgram(result, true, line);
  requireArguments(result,
                   {native(cScene), "-o", native(cOutput), "-range", "1", "24",
                    "-step", "1", "-shrink", "1", "-multimedia", "0",
                    "-nthreads", "all", "-maxtilesize", "none"},
                   line);
  requireArguments(result, task->getCommandLineArgumentsList(), line);

  // A single thread, a tile size and the submitting machine
  auto tiled                 = renderTask(0, 2);
  tiled->m_callerMachineName = "127.0.0.1";
  line                       = tiled->getCommandLine();
  const auto tiledResult     = requireAccepted(line);
  requireProgram(tiledResult, true, line);
  requireArguments(tiledResult, tiled->getCommandLineArgumentsList(), line);

  // The controller keeps a task as parsed fields and sends the line it builds
  // from them
  TFarmTask parsed("9", "shot 01", line, "artist", "desk", 24, 50);
  line                = parsed.getCommandLine();
  const auto reparsed = requireAccepted(line);
  requireArguments(reparsed, tiled->getCommandLineArgumentsList(), line);
  std::cout << "  a render built by TFarmTask is accepted with its own "
               "arguments"
            << std::endl;
}

void checkCleanupBuiltByTheController() {
  auto task         = cleanupTask(Overwrite_All, true);
  QString line      = task->getCommandLine();
  const auto result = requireAccepted(line);
  requireProgram(result, false, line);
  require(result.arguments.first() == native(cScene) &&
              result.arguments.contains("-overwriteAll") &&
              result.arguments.contains("-onlyvisible"),
          "cleanup arguments are " + shown(result.arguments));
  requireArguments(result, task->getCommandLineArgumentsList(), line);

  auto plain         = cleanupTask(Overwrite_Off, false);
  line               = plain->getCommandLine();
  const auto minimal = requireAccepted(line);
  requireArguments(minimal, {native(cScene)}, line);
  std::cout << "  a cleanup built by TFarmTask is accepted with its own "
               "arguments"
            << std::endl;
}

void checkPlatformSpellings() {
  const QString render = "  \"/farm/scenes/a.tnz\"  -range 1 2 -nthreads half";
  for (const char* name : {"tcomposer", "tcomposer.exe",
                           "OpenToonz.app/Contents/MacOS/tcomposer"}) {
    const QString line = QString(name) + render;
    const auto result  = requireAccepted(line);
    requireProgram(result, true, line);
    requireArguments(
        result, {"/farm/scenes/a.tnz", "-range", "1", "2", "-nthreads", "half"},
        line);
  }
  for (const char* name :
       {"tcleanup", "tcleanup.exe", "OpenToonz.app/Contents/MacOS/tcleanup"}) {
    const QString line =
        QString(name) + " \"/farm/scenes/a.tnz\" -tmsg 10.0.0.7 -onlyvisible ";
    const auto result = requireAccepted(line);
    requireProgram(result, false, line);
    requireArguments(
        result, {"/farm/scenes/a.tnz", "-tmsg", "10.0.0.7", "-onlyvisible"},
        line);
  }
  std::cout << "  the Windows and macOS spellings of the programs run the "
               "install folder's own"
            << std::endl;
}

void checkPathIsOneArgument() {
  // No shell reads the line: what looks like one is part of a path
  const QString path = "/farm/a b;touch pwned $(id) `id` &.tnz";
  const QString line = "tcomposer \"" + path + "\" -range 1 2";
  const auto result  = requireAccepted(line);
  requireArguments(result, {path, "-range", "1", "2"}, line);
  std::cout << "  a path with spaces and shell characters is one argument"
            << std::endl;
}

void checkForeignCommandsAreRefused() {
  const QString foreign = "is not tcomposer or tcleanup";
  for (const char* line :
       {"/bin/sh -c \"touch /tmp/pwned\"", "sh -c id", "cmd /C calc.exe",
        "python evil.py", "runcasm \"/farm/scenes/a.tnz\"",
        "zrender \"/farm/scenes/a.tnz\"",
        "tcomposer.bat \"/farm/scenes/a.tnz\"",
        "tcomposerx \"/farm/scenes/a.tnz\" -range 1 2",
        "mytcomposer_wrapper \"/farm/scenes/a.tnz\"",
        "TCOMPOSER \"/farm/scenes/a.tnz\"", "echo tcomposer tcleanup"})
    requireRefused(line, foreign);
  requireRefused("", "the command line is empty");
  requireRefused("   ", "the command line is empty");
  std::cout << "  a foreign command is refused" << std::endl;
}

void checkProgramOutsideTheInstallIsRefused() {
  const QString outside = "outside the install folder";
  const QString tail    = " \"/farm/scenes/a.tnz\" -range 1 2";
  for (const char* program :
       {"/tmp/evil/tcomposer", "./tcomposer", "../tcleanup.exe",
        "C:\\tmp\\tcomposer.exe", "\\\\host\\share\\tcleanup",
        "/Applications/OpenToonz.app/Contents/MacOS/tcomposer",
        "Evil.app/Contents/MacOS/../../../tmp/tcomposer", "evil/tcomposer",
        "Contents/MacOS/tcomposer"})
    requireRefused(QString(program) + tail, outside);
  require(!TFarmCommand::check("tcomposer" + tail, "").accepted,
          "accepted a command line with no install folder");
  std::cout << "  a program path outside the install folder is refused"
            << std::endl;
}

void checkUnexpectedArgumentsAreRefused() {
  const QString render      = "tcomposer \"/farm/scenes/a.tnz\" ";
  const QString notAccepted = "is not accepted for tcomposer";
  for (const char* tail :
       {"-range 1 24 -allowexternalprograms", "-farm 8000@evil -id 3", "-id 3",
        "-range 1 24 ; touch /tmp/pwned", "-step 1 /etc/passwd",
        "-overwriteAll", "-onlyvisible", "-TOONZROOT /tmp/evil",
        "-range 1 24 && id", "-nthreads=all"})
    requireRefused(render + tail, notAccepted);

  requireRefused("tcleanup \"/farm/scenes/a.tnz\" -range 1 2",
                 "is not accepted for tcleanup");
  requireRefused("tcleanup \"/farm/scenes/a.tnz\" -farm 8000@evil",
                 "is not accepted for tcleanup");

  for (const char* tail :
       {"-nthreads 99", "-nthreads 0", "-range 1 x", "-range -1 5",
        "-range 1 99999999999", "-step 1.5", "-maxtilesize huge",
        "-maxtilesize -1", "-tmsg evil.example.com", "-tmsg 127.0.0.256",
        "-tmsg 127.0.0", "-o -evil", "-o \"\""})
    requireRefused(render + tail, "is not valid");

  requireRefused(render + "-range 1", "is missing its value");
  requireRefused(render + "-o", "is missing its value");
  requireRefused(render + "-step 1 -step 2", "is repeated");
  requireRefused(render + "-tmsg 10.0.0.7 -tmsg 10.0.0.8", "is repeated");
  std::cout << "  an unexpected, repeated or malformed argument is refused"
            << std::endl;
}

void checkTheSceneArgumentIsChecked() {
  const QString scene = "the first argument is not a .tnz scene file";
  requireRefused("tcomposer", scene);
  requireRefused("tcomposer -range 1 2", scene);
  requireRefused("tcomposer \"/etc/passwd\" -range 1 2", scene);
  requireRefused("tcomposer \"-a.tnz\" -range 1 2", scene);
  requireRefused("tcomposer \"\" -range 1 2", scene);
  requireRefused("tcleanup \"/farm/scenes/a.bat\"", scene);
  std::cout << "  the scene argument must be a .tnz file" << std::endl;
}

void checkMalformedQuotingIsRefused() {
  requireRefused("tcomposer \"/farm/scenes/a.tnz\"x -range 1 2",
                 "text follows a closing quote");
  requireRefused("tcomposer \"/farm/scenes/a.tnz -range 1 2",
                 "a quote is not closed");
  requireRefused("tcomposer /farm/scenes/a\".tnz -range 1 2",
                 "a quote starts inside a word");
  requireRefused("tcomposer \"/farm/scenes/a.tnz\"\n-range 1 2",
                 "control character");
  requireRefused("tcomposer \"/farm/scenes/a.tnz\"\t-range 1 2",
                 "control character");
  requireRefused(
      QString("tcomposer \"/farm/scenes/a.tnz\" -o \"a") + QChar(0) + ".png\"",
      "control character");
  std::cout << "  malformed quoting and control characters are refused"
            << std::endl;
}

// The controller a server is told to report to (attachController) becomes the
// host of the "-farm" argument of the renders it runs, so it is checked like
// an argument: a host name, an address that is an IPv4 address or a host
// name, and a port.
void requireControllerAccepted(const QString& name, const QString& address,
                               int port) {
  const QString reason = TFarmCommand::checkController(name, address, port);
  require(reason.isEmpty(), "refused the controller " + shown(name) + " at " +
                                shown(address) + ":" + std::to_string(port) +
                                " because " + shown(reason));
}

void requireControllerRefused(const QString& name, const QString& address,
                              int port, const QString& expected) {
  const QString reason = TFarmCommand::checkController(name, address, port);
  require(!reason.isEmpty(), "accepted the controller " + shown(name) +
                                 " at " + shown(address) + ":" +
                                 std::to_string(port));
  require(reason.contains(expected), "refused the controller " + shown(name) +
                                         " for " + shown(reason) +
                                         ", not for " + shown(expected));
}

void checkControllerDataIsChecked() {
  requireControllerAccepted("farm-01.studio.local", "192.168.1.20", 8000);
  requireControllerAccepted("controller_a", "controller_a", 65535);
  requireControllerAccepted("C", "10.0.0.1", 1);

  const QString name = "is not a host name";
  requireControllerRefused("", "10.0.0.1", 8000, name);
  requireControllerRefused("-farm", "10.0.0.1", 8000, name);
  requireControllerRefused(".hidden", "10.0.0.1", 8000, name);
  requireControllerRefused("two words", "10.0.0.1", 8000, name);
  requireControllerRefused("a@b", "10.0.0.1", 8000, name);
  requireControllerRefused("a\"b", "10.0.0.1", 8000, name);
  requireControllerRefused("a;b", "10.0.0.1", 8000, name);
  requireControllerRefused("a\nb", "10.0.0.1", 8000, name);
  requireControllerRefused(QString("a") + QChar(0) + "b", "10.0.0.1", 8000,
                           name);
  requireControllerRefused(QString("a").repeated(254), "10.0.0.1", 8000, name);
  requireControllerAccepted(QString("a").repeated(253), "10.0.0.1", 8000);

  const QString address = "is not an IPv4 address or a host name";
  requireControllerRefused("farm", "", 8000, address);
  requireControllerRefused("farm", "-x", 8000, address);
  requireControllerRefused("farm", "10.0.0.1 -o /etc/x", 8000, address);
  requireControllerRefused("farm", "$(id)", 8000, address);
  requireControllerRefused("farm", "[::1]", 8000, address);

  const QString port = "is not between 1 and 65535";
  requireControllerRefused("farm", "10.0.0.1", 0, port);
  requireControllerRefused("farm", "10.0.0.1", -1, port);
  requireControllerRefused("farm", "10.0.0.1", 65536, port);
  std::cout << "  the controller a server is told to report to is checked"
            << std::endl;
}

// The server a controller is told about (attachServer, detachServer) is the
// controller's connection target and the key of its server list, so it is
// checked like a controller is, and two servers are the same only when their
// address and port both agree.
void checkServerDataIsChecked() {
  const auto accepted = [](const QString& name, const QString& address,
                           int port) {
    const QString reason = TFarmCommand::checkServer(name, address, port);
    require(reason.isEmpty(), "refused the server " + shown(name) + " at " +
                                  shown(address) + ":" + std::to_string(port) +
                                  " because " + shown(reason));
  };
  const auto refused = [](const QString& name, const QString& address, int port,
                          const QString& expected) {
    const QString reason = TFarmCommand::checkServer(name, address, port);
    require(!reason.isEmpty(), "accepted the server " + shown(name) + " at " +
                                   shown(address) + ":" + std::to_string(port));
    require(reason.contains(expected) && reason.contains("server"),
            "refused the server " + shown(name) + " for " + shown(reason) +
                ", not for " + shown(expected));
  };
  accepted("render-02.studio.local", "192.168.1.31", 8002);
  accepted("node_b", "node_b", 65535);

  refused("", "10.0.0.2", 8002, "is not a host name");
  refused("-farm", "10.0.0.2", 8002, "is not a host name");
  refused("a b", "10.0.0.2", 8002, "is not a host name");
  refused("a\nb", "10.0.0.2", 8002, "is not a host name");
  refused("node", "", 8002, "is not an IPv4 address or a host name");
  refused("node", "10.0.0.2 -o /etc/x", 8002,
          "is not an IPv4 address or a host name");
  refused("node", "$(id)", 8002, "is not an IPv4 address or a host name");
  refused("node", "10.0.0.2", 0, "is not between 1 and 65535");
  refused("node", "10.0.0.2", 65536, "is not between 1 and 65535");

  require(TFarmCommand::sameServer("10.0.0.2", 8002, "10.0.0.2", 8002),
          "the same address and port are not the same server");
  require(TFarmCommand::sameServer("Node-A", 8002, "node-a", 8002),
          "the case of an address told a server apart");
  require(!TFarmCommand::sameServer("10.0.0.2", 8002, "10.0.0.2", 8003),
          "another port was taken for the same server");
  require(!TFarmCommand::sameServer("10.0.0.2", 8002, "10.0.0.3", 8002),
          "another address was taken for the same server");
  std::cout << "  the server a controller is told about is checked"
            << std::endl;
}

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  try {
    checkRenderBuiltByTheController();
    checkCleanupBuiltByTheController();
    checkPlatformSpellings();
    checkPathIsOneArgument();
    checkForeignCommandsAreRefused();
    checkProgramOutsideTheInstallIsRefused();
    checkUnexpectedArgumentsAreRefused();
    checkTheSceneArgumentIsChecked();
    checkMalformedQuotingIsRefused();
    checkControllerDataIsChecked();
    checkServerDataIsChecked();
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "farmcommand: PASS" << std::endl;
  return 0;
}
