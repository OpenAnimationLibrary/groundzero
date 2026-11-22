#include "automation_configured_program.h"
#include "automation_helper_launch.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <functional>
#include <iostream>
#include <stdexcept>

#ifdef __APPLE__
#include <sys/xattr.h>
#endif

namespace GroundzeroAutomation {
namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

#ifndef _WIN32
// A run of /bin/sh standing in for a configured program in a job directory.
// Under the helper sandbox (contract w7-helper-sandbox) a program executes
// nothing but itself, so the scripts below use shell built-ins only.
ProgramResult shell(const QString& directory, const QString& script,
                    ProgramRun run = {}) {
  run.kind      = HelperKinds::ProgramFfmpeg;
  run.program   = "/bin/sh";
  run.arguments = QStringList{"-c", script};
  run.directory = directory;
  return runProgram(run);
}

// Wait without a child process: until the supervisor ends the run.
const QString Spin = "while :; do :; done";

// The built-in equivalent of writing `count` hundred-byte blocks, as a
// compound command whose output the caller redirects.
QString blocks(int count) {
  return "{ i=0; while [ $i -lt " + QString::number(count) +
         " ]; do printf '%100s' x; i=$((i+1)); done; }";
}

void runsEndWithTheirCause() {
  QTemporaryDir job;
  require(job.isValid(), "No job directory for the program test");
  const QString directory = QDir(job.path()).canonicalPath();
  const ProgramResult clean = shell(directory, "printf out; printf err >&2");
  require(clean.cause.isEmpty() && clean.exitCode == 0 &&
              clean.standardOutput == "out" && clean.standardError == "err",
          "A clean run lost its output or its exit");
  require(shell(directory, "exit 3").cause == "exit_status",
          "A failing exit status was not reported");
  require(shell(directory, "kill -SEGV $$").cause == "crashed",
          "A crash was not reported");
  ProgramRun bounded;
  bounded.deadlineMs = 300;
  const ProgramResult late = shell(directory, Spin, bounded);
  require(late.cause == "timeout" && late.elapsedMs < 5000,
          "A run past its deadline was not ended");
  bounded            = {};
  bounded.stdoutBytes = 1000;
  require(shell(directory, blocks(2000) + "; " + Spin, bounded)
                  .cause == "output_limit",
          "Standard output past its bound was not ended");
  bounded             = {};
  bounded.stderrBytes = 1000;
  require(shell(directory, blocks(2000) + " >&2; " + Spin, bounded)
                  .cause == "output_limit",
          "Standard error past its bound was not ended");
  bounded             = {};
  bounded.outputFiles = {{"decoded.pcm", 1000}};
  require(shell(directory, blocks(50) + " > decoded.pcm; " + Spin, bounded)
                  .cause == "output_limit",
          "An output file past its bound was not ended");
  bounded.deadlineMs = 700000;
  bool refused       = false;
  try {
    shell(directory, "true", bounded);
  } catch (const Error& error) {
    refused = error.code == "internal_error";
  }
  require(refused, "A run asking for more than its policy was started");
}

void stopWaitsForTheExit() {
  QTemporaryDir job;
  require(job.isValid(), "No job directory for the program test");
  ProgramRun run;
  run.kind      = HelperKinds::ProgramFfmpeg;
  run.program   = "/bin/sh";
  run.arguments = QStringList{"-c", Spin};
  run.directory = QDir(job.path()).canonicalPath();
  ProgramProcess process(run);
  process.waitMs(100);
  require(process.poll(), "The program ended before it was stopped");
  require(process.stop() && process.forced() && !process.running(),
          "A stopped program did not exit within 3 s");
  require(process.elapsedMs() < 5000, "Stopping a program took too long");
}

void writeFile(const QString& path, const QByteArray& bytes,
               QFile::Permissions permissions) {
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "Could not write a tool tree fixture");
  file.close();
  require(QFile::setPermissions(path, permissions),
          "Could not set a tool tree fixture's permissions");
}

const QFile::Permissions Executable =
    QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup |
    QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther;
const QFile::Permissions Readable = QFile::ReadOwner | QFile::WriteOwner |
                                    QFile::ReadGroup | QFile::ReadOther;

QString toolTree(const QTemporaryDir& root) {
  const QString directory = QDir(root.path()).canonicalPath();
  writeFile(QDir(directory).filePath("rhubarb"), "fake rhubarb", Executable);
  QDir(directory).mkpath("res/sphinx");
  writeFile(QDir(directory).filePath("res/sphinx/model"), "model", Readable);
  writeFile(QDir(directory).filePath("res/words"), "words", Readable);
  return directory;
}

void treesArePinnedAndRechecked() {
  const ToolTreeSpec spec{"--lipsync-tools", {"rhubarb"}, true};
  QTemporaryDir root;
  require(root.isValid(), "No directory for the tool tree test");
  const QString directory = toolTree(root);
  ToolTree tree           = pinToolTree(spec, directory, {});
  require(tree.failure.isEmpty() && tree.resources.size() == 2 &&
              tree.resources[0].path == "res/sphinx/model" &&
              tree.resourcesDigest.size() == 64 && tree.resourceBytes == 10,
          "A valid tool tree was not pinned in path order");
  const QString rhubarb = tree.executable("rhubarb")->sha256;
  require(pinToolTree(spec, directory, {{"rhubarb", rhubarb},
                                        {"res", tree.resourcesDigest}})
                  .failure.isEmpty(),
          "Matching expected digests were refused");
  require(pinToolTree(spec, directory, {{"res", rhubarb}}).failure ==
              "hash_mismatch",
          "An expected digest that differs was accepted");
  require(recheckToolTree(spec, tree).isEmpty(),
          "An unchanged tree failed its re-check");
  writeFile(QDir(directory).filePath("res/extra"), "x", Readable);
  require(recheckToolTree(spec, tree) == "changed",
          "A new resource file was not seen as a change");
  QFile::remove(QDir(directory).filePath("res/extra"));
  require(recheckToolTree(spec, tree) == "changed",
          "A changed tree became usable again before a restart");
}

QString failureAfter(const std::function<void(const QString&)>& change) {
  QTemporaryDir root;
  require(root.isValid(), "No directory for the tool tree test");
  const QString directory = toolTree(root);
  change(directory);
  return pinToolTree({"--lipsync-tools", {"rhubarb"}, true}, directory, {})
      .failure;
}

void layoutBreachesAreRefused() {
  require(failureAfter([](const QString& directory) {
            QFile::remove(QDir(directory).filePath("rhubarb"));
          }) == "missing",
          "A missing executable was not refused");
  require(failureAfter([](const QString& directory) {
            QFile::link("/bin/sh", QDir(directory).filePath("res/link"));
          }) == "tool_layout",
          "A link in the resource tree was not refused");
  require(failureAfter([](const QString& directory) {
            QFile::setPermissions(QDir(directory).filePath("res/words"),
                                  Readable | QFile::WriteOther);
          }) == "tool_permissions",
          "A resource writable by others was not refused");
  require(failureAfter([](const QString& directory) {
            QFile::setPermissions(QDir(directory).filePath("rhubarb"),
                                  Readable);
          }) == "tool_permissions",
          "An executable the user cannot run was not refused");
#ifdef __APPLE__
  require(failureAfter([](const QString& directory) {
            const QByteArray path =
                QFile::encodeName(QDir(directory).filePath("res/words"));
            const char value[] = "0081;00000000;Safari;";
            setxattr(path.constData(), "com.apple.quarantine", value,
                     sizeof(value) - 1, 0, 0);
          }) == "quarantined",
          "A quarantined resource was not refused");
#endif
}

#ifdef __APPLE__
// The runner refuses a quarantined program before startHelper(). The file is
// not executable either, so a runner that did start it would fail to exec it
// instead of putting a Gatekeeper dialog in front of the person.
void quarantinedProgramsNeverStart() {
  QTemporaryDir job;
  require(job.isValid(), "No job directory for the program test");
  const QString directory = QDir(job.path()).canonicalPath();
  const QString program   = QDir(directory).filePath("ffmpeg");
  writeFile(program, "#!/bin/sh\ntouch started\n", Readable);
  const char value[] = "0081;00000000;Safari;";
  require(setxattr(QFile::encodeName(program).constData(),
                   "com.apple.quarantine", value, sizeof(value) - 1, 0,
                   0) == 0,
          "Could not mark the program fixture quarantined");
  ProgramRun run;
  run.kind        = HelperKinds::ProgramFfmpeg;
  run.refusalCode = "decoder_unavailable";
  run.program     = program;
  run.directory   = directory;
  bool refused    = false;
  try {
    ProgramProcess process(run);
  } catch (const Error& error) {
    refused = error.code == "decoder_unavailable" &&
              error.details.value("reason") == "quarantined" &&
              error.details.value("program") == "ffmpeg" &&
              error.message.contains("xattr -d com.apple.quarantine");
  }
  require(refused, "A quarantined program was not refused by name");
  require(!QFile::exists(QDir(directory).filePath("started")),
          "A quarantined program was started");
}
#endif
#endif

void digestOptionsAreStrict() {
  const QString hex(64, 'a');
  const QHash<QString, QString> digests = parseToolDigests(
      "--lipsync-tools-sha256", "rhubarb=" + hex + ",res=" + hex,
      {"rhubarb", "res"});
  require(digests.size() == 2 && digests.value("res") == hex,
          "Expected digests were not parsed");
  for (const QString& value :
       {QString("rhubarb=" + hex + ",rhubarb=" + hex), QString("ffmpeg=" + hex),
        QString("rhubarb=" + hex.toUpper()), QString("rhubarb=abc"),
        QString("=" + hex), QString()}) {
    bool refused = false;
    try {
      parseToolDigests("--lipsync-tools-sha256", value, {"rhubarb", "res"});
    } catch (const Error& error) {
      refused = error.code == "invalid_argument";
    }
    require(refused, "A malformed expected digest option was accepted");
  }
}

}  // namespace

void runAutomationConfiguredProgramTests() {
  const std::pair<const char*, std::function<void()>> cases[]{
#ifndef _WIN32
      {"runs end with their cause", runsEndWithTheirCause},
      {"stop waits for the exit", stopWaitsForTheExit},
      {"trees are pinned and rechecked", treesArePinnedAndRechecked},
      {"layout breaches are refused", layoutBreachesAreRefused},
#endif
#ifdef __APPLE__
      {"quarantined programs never start", quarantinedProgramsNeverStart},
#endif
      {"digest options are strict", digestOptionsAreStrict},
  };
  for (const auto& test : cases) {
    test.second();
    std::cout << "automation-configured-program-test: " << test.first
              << " PASS\n";
  }
}

}  // namespace GroundzeroAutomation
