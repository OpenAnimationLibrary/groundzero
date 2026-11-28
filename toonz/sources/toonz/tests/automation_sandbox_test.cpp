// Domain tests of the helper sandbox (contract w7-helper-sandbox): the profile
// text, the plan every registered kind gets, and, where the platform
// enforces, a helper that tries to escape and a configured program under the
// trampoline.
#include "automation_sandbox.h"

#include "automation_configured_program.h"
#include "automation_helper_launch.h"
#include "automation_runtime.h"

#include "thirdparty.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSet>
#include <QTemporaryDir>

#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <sys/xattr.h>
#endif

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
  throw std::runtime_error("A call that must be refused was not");
}

QString canonicalTemporary(const QTemporaryDir& directory) {
  require(directory.isValid(), "No temporary directory for the sandbox test");
  return QFileInfo(directory.path()).canonicalFilePath();
}

// ---------------------------------------------------------------- profile text

void profileDeniesWhatItNames() {
  SandboxRequest request;
  request.readSubpaths  = QStringList{"/a/staging", "/b/tools"};
  request.readFiles     = QStringList{"/c/movie.mp4"};
  request.writeSubpaths = QStringList{"/a/staging"};
  request.writeFiles    = QStringList{"/dev/null"};
  request.execFiles     = QStringList{"/b/tools/ffmpeg"};
  const QString text    = sandboxProfileText(request);
  require(text.startsWith("(version 1)\n(deny default)\n(import \"system.sb\")\n"),
          "The profile does not start from its version, its default and the system");
  require(text.contains("\n(deny network*)\n"),
          "The profile does not deny the network");
  require(text.contains("\n(allow signal (target self))\n"),
          "The profile lets a helper signal other processes or not itself");
  require(text.contains("\n(allow process-exec* (literal \"/b/tools/ffmpeg\"))\n"),
          "The profile does not limit execution to the program");
  require(text.contains("\n(allow file-read-data (subpath \"/a/staging\") "
                        "(subpath \"/b/tools\") (literal \"/c/movie.mp4\") "
                        "(literal \"/b/tools/ffmpeg\"))\n"),
          "The profile's read allowance is not the request's");
  require(text.contains("\n(allow file-write* (subpath \"/a/staging\") "
                        "(literal \"/dev/null\"))\n"),
          "The profile's write allowance is not the request's");
  require(text.contains("\n(allow file-link (subpath \"/a/staging\") "
                        "(literal \"/dev/null\"))\n"),
          "The profile lets a helper link a file from outside its folder");
  require(!text.contains("(allow network") && !text.contains("(allow default") &&
              !text.contains("iokit") && !text.contains("mach-lookup"),
          "The profile allows the network, a default or the GPU to a CPU kind");
  request.gpu = true;
  require(sandboxProfileText(request).contains("\n(allow iokit-open)\n"),
          "The profile does not open the GPU to a GPU kind");
}

void profileWithoutAProgramDeniesAllExecution() {
  SandboxRequest request;
  request.readSubpaths  = QStringList{"/a/staging"};
  request.writeSubpaths = QStringList{"/a/staging"};
  require(!sandboxProfileText(request).contains("process-exec*"),
          "A start without a program may execute one");
}

void profileQuotesPaths() {
  SandboxRequest request;
  request.readSubpaths  = QStringList{"/a/with \"quote\" and \\slash"};
  request.writeSubpaths = QStringList{"/a/staging"};
  require(sandboxProfileText(request).contains(
              "(subpath \"/a/with \\\"quote\\\" and \\\\slash\")"),
          "A path was not quoted for the profile");
  request.readSubpaths = QStringList{QString("/a/line\nbreak")};
  require(refused([&]() { sandboxProfileText(request); })
                  .details.value("reason") == "sandbox_profile",
          "A path with a control character was written into a profile");
}

// ------------------------------------------------------------------- the plan

HelperLaunch launchFor(const HelperPolicy& policy, const QString& staging) {
  HelperLaunch launch;
  launch.kind = policy.kind;
  if (policy.writesStaging) launch.stagingDirectory = staging;
  if (policy.configuredProgram) launch.program = "/bin/sh";
  if (policy.reads.contains("named_files"))
    launch.readPaths = QStringList{"/bin/sh"};
  if (policy.reads.contains("input_roots"))
    launch.inputRoots = QStringList{staging};
  if (policy.reads.contains("named_directories"))
    launch.readDirectories = QStringList{staging};
  if (policy.writesNamedDirectories)
    launch.writeDirectories = QStringList{staging};
  launch.arguments = QStringList{"--marker"};
  return launch;
}

// The only programs a self-launched helper may execute: the editor's LZO codec
// runs two programs of the application directory (tcodec.cpp).
QString lzoExecution() {
  QStringList literals;
  for (const char* name : {"lzocompress", "lzodecompress"}) {
    const QString path = QFileInfo(QDir(QCoreApplication::applicationDirPath())
                                       .filePath(name))
                             .canonicalFilePath();
    if (!path.isEmpty()) literals.append("(literal \"" + path + "\")");
  }
  return "\n(allow process-exec* " + literals.join(' ') + ")\n";
}

// Every registered kind gets a plan: a profile naming its staging folder and
// denying the network where the platform enforces, the program and arguments
// unchanged where it does not. A kind whose policy reads a category the
// sandbox has no rule for is refused here, which is what fails the check when
// a lane registers a kind it did not give a rule.
void everyRegisteredKindGetsAPlan() {
  QTemporaryDir directory;
  const QString staging = canonicalTemporary(directory);
  const QString self    = QCoreApplication::applicationFilePath();
  for (const HelperPolicy& policy : helperPolicies()) {
    const HelperLaunch launch = launchFor(policy, staging);
    const SandboxPlan plan    = planHelperSandbox(policy, launch);
    // Only macOS gives a profile and a trampoline; a Windows container is
    // made at the start itself.
    if (sandboxMode() != SandboxMode::Profile) {
      require(plan.profile.isEmpty() && plan.arguments == launch.arguments,
              "A platform without a sandbox profile changed a start");
      continue;
    }
    require(plan.profile.contains("(deny network*)") &&
                plan.profile.contains("(deny default)"),
            "A kind's profile does not deny the network");
    if (policy.writesStaging || policy.writesNamedDirectories)
      require(plan.profile.contains("(subpath \"" + staging + "\")"),
              "A kind that writes a folder cannot write it");
    require(plan.program == self,
            "A sandboxed start does not run through this executable");
    if (policy.configuredProgram) {
      require(plan.arguments.size() >= 3 &&
                  plan.arguments[0] == SandboxTrampolineOption &&
                  plan.arguments[1] == launch.program &&
                  plan.arguments.mid(2) == launch.arguments,
              "A configured program does not start through the trampoline");
      require(plan.profile.contains("(literal \"/bin/sh\")"),
              "A configured program's profile does not name the program");
    } else {
      require(plan.arguments == launch.arguments &&
                  plan.profile.contains(lzoExecution()),
              "A self-launched helper starts through something else or may "
              "execute a program other than the LZO codec's");
    }
  }
}

void everyKindStartsUnderTheSandbox() {
  QSet<QString> expected;
  for (const HelperPolicy& policy : helperPolicies()) {
#ifdef _WIN32
    // A Windows container cannot reach the input roots a scene host reads.
    if (policy.reads.contains("input_roots")) continue;
#endif
    expected.insert(policy.kind);
  }
  const QStringList contained = sandboxContainedKinds();
  if (sandboxMode() == SandboxMode::None) {
    require(contained.isEmpty(), "A platform without a sandbox lists kinds");
    return;
  }
  require(QSet<QString>(contained.begin(), contained.end()) == expected &&
              contained.size() == expected.size(),
          "The contained kinds are not exactly the registered kinds");
}

void exclusionsAreTheRecordedOnes() {
  QStringList recorded{"neural_helper"};
#ifdef _WIN32
  recorded.append("scene_host_windows");
#endif
  require(sandboxExclusions() == recorded,
          "The recorded sandbox exclusions changed without a new decision");
}

// toonzlib's program starts reach the launcher through the hook the worker
// sets while it initializes. A start from a tool directory that breaks a rule
// (no FFmpeg there, a quarantined one) is refused with the process left
// unstarted as QProcess::FailedToStart, which every caller handles as a
// program that is not there; a start from a directory that passes runs the
// program under the native policy.
void toonzlibStartsGoThroughTheLauncher() {
  QProcess process;
  ThirdParty::runFFmpeg(process, QStringList{"-version"});
  const bool broken =
      !toolTreeRuleFailure(mediaToolsSpec(),
                           QFileInfo(ThirdParty::getFFmpegDir() + "/ffmpeg").absolutePath())
           .isEmpty();
  if (broken) {
    require(process.state() == QProcess::NotRunning &&
                process.error() == QProcess::FailedToStart,
            "A start of a program from a tree that breaks a rule was not refused");
    return;
  }
  require(process.waitForFinished(60000) &&
              process.exitStatus() == QProcess::NormalExit,
          "A start through the launcher hook did not run the program");
}

// ------------------------------------------------------ toonzlib's tool tree

#ifdef _WIN32
const char ToolSuffix[] = ".exe";
#else
const char ToolSuffix[] = "";
#endif

QString toolPath(const QString& directory, const char* name) {
  return directory + "/" + name + ToolSuffix;
}

// A tool tree as --media-tools names one: a folder with an ffmpeg and an
// ffprobe that pass every rule and print "tool" when they run.
QString makeToolTree(const QString& parent, const char* name) {
  const QString directory = parent + "/" + name;
  require(QDir().mkpath(directory), "Cannot make a tool tree for the test");
  for (const char* tool : {"ffmpeg", "ffprobe"}) {
    const QString path = toolPath(directory, tool);
    const QByteArray script("#!/bin/sh\nprintf tool\n");
    {
      QFile file(path);
      require(file.open(QIODevice::WriteOnly) &&
                  file.write(script) == script.size(),
              "Cannot write a tool of the test tree");
    }
    require(QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner |
                                            QFile::ExeOwner),
            "Cannot make a tool of the test tree executable");
  }
  return directory;
}

// toonzlib's FFmpeg folder while this lives; the worker's own is put back.
class FfmpegFolder final {
public:
  explicit FfmpegFolder(const QString& directory)
      : m_previous(ThirdParty::getFFmpegDir()) {
    ThirdParty::setFFmpegDir(directory);
  }
  ~FfmpegFolder() { ThirdParty::setFFmpegDir(m_previous); }
  FfmpegFolder(const FfmpegFolder&)            = delete;
  FfmpegFolder& operator=(const FfmpegFolder&) = delete;

private:
  QString m_previous;
};

// What the launcher says on standard error while this lives.
class StandardErrorCapture final {
public:
  StandardErrorCapture() : m_original(std::cerr.rdbuf(m_text.rdbuf())) {}
  ~StandardErrorCapture() { std::cerr.rdbuf(m_original); }
  StandardErrorCapture(const StandardErrorCapture&)            = delete;
  StandardErrorCapture& operator=(const StandardErrorCapture&) = delete;
  QString text() const { return QString::fromStdString(m_text.str()); }

private:
  std::ostringstream m_text;
  std::streambuf* m_original;
};

const char RuleMessage[] = "do not pass their rules";

// toonzlib starts its FFmpeg from `directory`; what the launcher said.
QString startFfmpegFrom(const QString& directory, QProcess& process) {
  const FfmpegFolder folder(directory);
  const StandardErrorCapture capture;
  ThirdParty::runFFmpeg(process, QStringList{"-version"});
  return capture.text();
}

// A tree that breaks `reason` is refused by the rules check itself (what the
// launcher says names it) and the program does not run.
void requireRuleRefusal(const QString& directory, const char* reason) {
  const QString what = QString("a tool tree that fails with %1").arg(reason);
  require(toolTreeRuleFailure(mediaToolsSpec(), directory) == reason,
          qPrintable("The fixture of " + what + " breaks another rule"));
  QProcess process;
  const QString said = startFfmpegFrom(directory, process);
  const bool started = process.state() != QProcess::NotRunning;
  if (started) {
    process.kill();
    process.waitForFinished(5000);
  }
  require(!started && process.error() == QProcess::FailedToStart,
          qPrintable("A start from " + what + " was not refused"));
  require(said.contains(RuleMessage) &&
              said.contains(QString("(%1)").arg(reason)),
          qPrintable("A start from " + what + " was not refused by its rule"));
}

// A start from a tree that passes every rule is not refused by them, and the
// program runs under the native policy.
void requireCleanTreeStarts(const QString& directory) {
  require(toolTreeRuleFailure(mediaToolsSpec(), directory).isEmpty(),
          "The clean fixture tree breaks a rule");
#ifndef _WIN32
  QProcess process;
  const QString said = startFfmpegFrom(directory, process);
  require(!said.contains(RuleMessage),
          "A start from a tree that passes every rule was refused by them");
  require(process.waitForFinished(60000) &&
              process.exitStatus() == QProcess::NormalExit &&
              process.readAllStandardOutput() == "tool",
          "A start from a tree that passes every rule did not run the tool");
#endif
}

// toonzlib's start asks the rules again (R-PROG-5): a tool tree that a person
// changed after the render's preflight does not run, and no Gatekeeper dialog
// can open for a headless call. Each rule a person can break is refused.
void toonzlibRefusesAToolTreeThatBreaksARule() {
  QTemporaryDir parent;
  const QString root = canonicalTemporary(parent);
  requireCleanTreeStarts(makeToolTree(root, "clean"));
  const QString missing = makeToolTree(root, "missing");
  require(QFile::remove(toolPath(missing, "ffprobe")),
          "Cannot remove a tool of the test tree");
  requireRuleRefusal(missing, "missing");
#ifndef _WIN32
  const QString writable = makeToolTree(root, "writable");
  require(QFile::setPermissions(toolPath(writable, "ffmpeg"),
                                QFile::ReadOwner | QFile::WriteOwner |
                                    QFile::ExeOwner | QFile::WriteGroup),
          "Cannot make a tool of the test tree writable by its group");
  requireRuleRefusal(writable, "tool_permissions");
  const QString replaced = makeToolTree(root, "replaced");
  require(QFile::remove(toolPath(replaced, "ffmpeg")) &&
              QFile::link("/bin/sh", toolPath(replaced, "ffmpeg")),
          "Cannot replace a tool of the test tree by a link");
  requireRuleRefusal(replaced, "tool_layout");
#endif
#ifdef __APPLE__
  const QString quarantined = makeToolTree(root, "quarantined");
  const QByteArray program =
      QFile::encodeName(toolPath(quarantined, "ffmpeg"));
  const char value[] = "0081;00000000;Safari;";
  require(setxattr(program.constData(), "com.apple.quarantine", value,
                   sizeof(value) - 1, 0, 0) == 0,
          "Cannot quarantine a tool of the test tree");
  requireRuleRefusal(quarantined, "quarantined");
#endif
}

// Rhubarb, pdftoppm and otlut have no worker policy: the hook refuses them.
void toonzlibProgramsWithoutAPolicyAreRefused() {
  QProcess process;
  ThirdParty::runPdfRenderer(process, QStringList{"-v"});
  require(process.state() == QProcess::NotRunning &&
              process.error() == QProcess::FailedToStart,
          "A program the worker has no policy for was started");
}

void startRefusesACallersProfile() {
  QTemporaryDir directory;
  QProcess process;
  HelperLaunch launch;
  launch.kind             = HelperKinds::ParseHelper;
  launch.stagingDirectory = canonicalTemporary(directory);
  launch.environment      = {{SandboxProfileVariable, "(allow default)"}};
  const Error error = refused([&]() { startHelper(process, launch); });
  require(error.details.value("reason") == "environment_not_allowed" &&
              process.state() == QProcess::NotRunning,
          "A caller supplied a sandbox profile");
}

// ----------------------------------------------------------- the escape probe

#ifdef __APPLE__

class Listener final {
public:
  Listener() {
    m_descriptor = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family      = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size          = sizeof(address);
    require(m_descriptor >= 0 &&
                bind(m_descriptor, reinterpret_cast<sockaddr*>(&address),
                     size) == 0 &&
                listen(m_descriptor, 1) == 0 &&
                getsockname(m_descriptor,
                            reinterpret_cast<sockaddr*>(&address), &size) == 0,
            "Cannot listen on the loopback interface");
    m_port = ntohs(address.sin_port);
  }
  ~Listener() {
    if (m_descriptor >= 0) close(m_descriptor);
  }
  Listener(const Listener&)            = delete;
  Listener& operator=(const Listener&) = delete;
  int descriptor() const { return m_descriptor; }
  int port() const { return m_port; }

private:
  int m_descriptor = -1;
  int m_port       = 0;
};

bool connectionWaiting(const Listener& listener) {
  pollfd channel{listener.descriptor(), POLLIN, 0};
  return poll(&channel, 1, 300) > 0;
}

void writeFile(const QString& path, const QByteArray& bytes) {
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "Cannot write a sandbox test file");
}

QStringList helperArguments(const QString& staging) {
  return QStringList{"--automation-worker", "--workspace", staging,
                     "--parse-helper", "sandbox_probe"};
}

struct ProbeOutcome final {
  QJsonObject reply;
  int exitCode = -1;
};

ProbeOutcome runProbe(const QString& staging,
                      const QHash<QString, QString>& environment) {
  HelperLaunch launch;
  launch.kind             = HelperKinds::SandboxProbe;
  launch.stagingDirectory = staging;
  launch.arguments        = helperArguments(staging);
  launch.environment      = environment;
  QProcess process;
  startHelper(process, launch);
  require(process.waitForFinished(60000),
          "The sandbox probe helper did not finish");
  ProbeOutcome outcome;
  outcome.exitCode = process.exitStatus() == QProcess::NormalExit
                         ? process.exitCode()
                         : -1;
  outcome.reply =
      QJsonDocument::fromJson(process.readAllStandardOutput()).object();
  return outcome;
}

// The helper tries each escape under its own profile and reports the errno of
// each. EPERM is the sandbox's refusal; a missing file or a plain permission
// error would prove nothing, so the files exist and are the user's own.
void helperCannotEscape() {
  QTemporaryDir stagingDirectory;
  QTemporaryDir outsideDirectory;
  const QString staging = canonicalTemporary(stagingDirectory);
  const QString outside = canonicalTemporary(outsideDirectory);
  writeFile(staging + "/input.txt", "staged");
  writeFile(outside + "/canary.txt", "secret");
  const Listener listener;
  const ProbeOutcome outcome = runProbe(
      staging,
      {{"GZ_SANDBOX_PROBE_STAGING", staging},
       {"GZ_SANDBOX_PROBE_READ", outside + "/canary.txt"},
       {"GZ_SANDBOX_PROBE_WRITE", outside + "/written.txt"},
       {"GZ_SANDBOX_PROBE_PORT", QString::number(listener.port())},
       {"GZ_SANDBOX_PROBE_PARENT",
        QString::number(QCoreApplication::applicationPid())}});
  const QJsonObject& reply = outcome.reply;
  require(!reply.isEmpty(),
          "The sandbox probe wrote no reply: its exec was not refused or the "
          "helper did not start under its profile");
  require(reply.value("staging_read").toInt(-1) == 0 &&
              reply.value("staging_write").toInt(-1) == 0,
          "A sandboxed helper cannot use its own staging folder");
  require(reply.value("outside_read").toInt() == EPERM,
          "A sandboxed helper read a file outside its folder");
  require(reply.value("outside_write").toInt() == EPERM &&
              !QFileInfo::exists(outside + "/written.txt"),
          "A sandboxed helper wrote a file outside its folder");
  require(reply.value("symlink_made").toInt(-1) == 0 &&
              reply.value("symlink_read").toInt() == EPERM,
          "A sandboxed helper read a file through a link in its folder");
  require(reply.value("hard_link").toInt() == EPERM,
          "A sandboxed helper linked a file from outside its folder");
  require(reply.value("connect").toInt() == EPERM && !connectionWaiting(listener),
          "A sandboxed helper opened a network connection");
  require(reply.value("kill").toInt() == EPERM,
          "A sandboxed helper signalled its parent");
  require(reply.value("exec").toInt() == EPERM,
          "A sandboxed helper executed a program");
}

// A helper in helper mode that was not given a profile, or one that does not
// apply, ends before it reads anything, with a code a supervisor names.
void helperFailsClosed() {
  QTemporaryDir stagingDirectory;
  const QString staging = canonicalTemporary(stagingDirectory);
  const std::pair<const char*, int> cases[]{
      {nullptr, SandboxMissingExit},
      {"(version 1) (this is not a profile", SandboxFailedExit}};
  for (const auto& entry : cases) {
    QProcess process;
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.remove(SandboxProfileVariable);
    if (entry.first) environment.insert(SandboxProfileVariable, entry.first);
    process.setProcessEnvironment(environment);
    process.setProgram(QCoreApplication::applicationFilePath());
    process.setArguments(helperArguments(staging));
    process.start();
    require(process.waitForFinished(60000),
            "A helper without a usable profile kept running");
    require(process.exitStatus() == QProcess::NormalExit &&
                process.exitCode() == entry.second &&
                process.readAllStandardOutput().isEmpty(),
            "A helper without a usable profile did not fail closed");
  }
}

// A configured program runs under the profile the trampoline applies: it can
// write its own folder, not another, and it cannot execute another program;
// the profile itself does not reach it.
void trampolineContainsAProgram() {
  QTemporaryDir stagingDirectory;
  QTemporaryDir outsideDirectory;
  const QString staging = canonicalTemporary(stagingDirectory);
  const QString outside = canonicalTemporary(outsideDirectory);
  const QString script =
      "if : > \"$1\"; then printf outside_written; "
      "else printf outside_denied; fi; printf '|'; "
      "if : > inside; then printf inside_written; "
      "else printf inside_denied; fi; printf '|'; "
      "if /bin/echo x > /dev/null; then printf exec_ran; "
      "else printf exec_denied; fi; "
      "printf '|%s' \"${GROUNDZERO_SANDBOX_PROFILE-unset}\"";
  HelperLaunch launch;
  launch.kind             = HelperKinds::ProgramFfmpeg;
  launch.program          = "/bin/sh";
  launch.stagingDirectory = staging;
  launch.arguments        = QStringList{"-c", script, "sh", outside + "/escaped"};
  QProcess process;
  startHelper(process, launch);
  require(process.waitForFinished(60000), "The contained program did not finish");
  require(QString::fromUtf8(process.readAllStandardOutput()) ==
              "outside_denied|inside_written|exec_denied|unset",
          "A configured program is not contained as the contract says");
  require(!QFileInfo::exists(outside + "/escaped") &&
              QFileInfo::exists(staging + "/inside"),
          "A configured program's files are not where the profile allows");
}

// The native kinds run a program that writes where its caller asked: it can
// write and read back the folder its start names, read the folder and the file
// it names, and nothing else; a folder it may only read stays unwritable.
void nativeProgramIsHeldToTheFoldersItNames() {
  QTemporaryDir writeDirectory;
  QTemporaryDir readDirectory;
  QTemporaryDir outsideDirectory;
  const QString written = canonicalTemporary(writeDirectory);
  const QString read    = canonicalTemporary(readDirectory);
  const QString outside = canonicalTemporary(outsideDirectory);
  writeFile(read + "/frame.txt", "frame\n");
  writeFile(outside + "/named.txt", "named\n");
  writeFile(outside + "/secret.txt", "secret\n");
  const QString script =
      "if printf 'x\\n' > \"$1/made\"; then printf written; "
      "else printf write_denied; fi; printf '|'; "
      "if read -r line < \"$1/made\"; then printf readback; "
      "else printf readback_denied; fi; printf '|'; "
      "if read -r line < \"$2/frame.txt\"; then printf folder_read; "
      "else printf folder_denied; fi; printf '|'; "
      "if read -r line < \"$3\"; then printf file_read; "
      "else printf file_denied; fi; printf '|'; "
      "if read -r line < \"$4\"; then printf secret_read; "
      "else printf secret_denied; fi; printf '|'; "
      "if printf 'x\\n' > \"$4.new\"; then printf escaped; "
      "else printf contained; fi; printf '|'; "
      "if printf 'x\\n' > \"$2/new\"; then printf read_folder_written; "
      "else printf read_folder_kept; fi";
  HelperLaunch launch;
  launch.kind             = HelperKinds::NativeFfmpeg;
  launch.program          = "/bin/sh";
  launch.arguments        = QStringList{"-c", script, "sh", written, read,
                                 outside + "/named.txt",
                                 outside + "/secret.txt"};
  launch.readPaths        = QStringList{outside + "/named.txt"};
  launch.readDirectories  = QStringList{read};
  launch.writeDirectories = QStringList{written};
  launch.standardInput    = true;
  launch.standardError    = true;
  const SandboxPlan plan =
      planHelperSandbox(helperPolicy(HelperKinds::NativeFfmpeg), launch);
  require(plan.profile.contains("(allow file-write* (subpath \"" + written +
                                "\")") &&
              !plan.profile.contains(outside + "/secret.txt"),
          "The native profile does not write exactly the named folder");
  QProcess process;
  startHelper(process, launch);
  require(process.waitForFinished(60000), "The native program did not finish");
  require(QString::fromUtf8(process.readAllStandardOutput()) ==
              "written|readback|folder_read|file_read|secret_denied|"
              "contained|read_folder_kept",
          "A native program is not held to the folders its start names");
  require(!QFileInfo::exists(outside + "/secret.txt.new") &&
              !QFileInfo::exists(read + "/new") &&
              QFileInfo::exists(written + "/made"),
          "A native program's files are not where its start allows");
}

// A media tool carried in an application bundle links the bundle's libraries
// by @loader_path (Contents/Resources/ffmpeg to Contents/Frameworks), so its
// start may read them and nothing else of the bundle; a tool folder that is
// not in a bundle gets no Frameworks folder beside it.
QString whatTheToolReads(const QString& tools, const QString& library,
                         const QString& other) {
  const QString program = tools + "/tool.sh";
  QDir().mkpath(tools);
  writeFile(program,
            "#!/bin/sh\n"
            "if read -r line < \"$1\"; then printf library_read; "
            "else printf library_denied; fi; printf '|'; "
            "if read -r line < \"$2\"; then printf other_read; "
            "else printf other_denied; fi\n");
  require(QFile::setPermissions(program, QFile::ReadOwner | QFile::WriteOwner |
                                             QFile::ExeOwner),
          "Cannot make the sandbox test tool executable");
  HelperLaunch launch;
  launch.kind          = HelperKinds::NativeFfprobe;
  launch.program       = program;
  launch.arguments     = QStringList{library, other};
  launch.standardInput = true;
  launch.standardError = true;
  QProcess process;
  startHelper(process, launch);
  require(process.waitForFinished(60000), "The media tool did not finish");
  return QString::fromUtf8(process.readAllStandardOutput());
}

void bundledToolReadsItsBundleLibraries() {
  QTemporaryDir directory;
  const QString root       = canonicalTemporary(directory);
  const QString contents   = root + "/GroundZero.app/Contents";
  const QString library    = contents + "/Frameworks/libavcodec.dylib";
  const QString executable = contents + "/MacOS/OpenToonz";
  QDir().mkpath(contents + "/Frameworks");
  QDir().mkpath(contents + "/MacOS");
  writeFile(library, "library\n");
  writeFile(executable, "executable\n");
  require(whatTheToolReads(contents + "/Resources/ffmpeg", library,
                           executable) == "library_read|other_denied",
          "A tool in a bundle cannot read exactly the bundle's libraries");

  const QString loose        = root + "/loose";
  const QString looseLibrary = loose + "/Frameworks/libavcodec.dylib";
  QDir().mkpath(loose + "/Frameworks");
  writeFile(looseLibrary, "library\n");
  writeFile(loose + "/other.txt", "other\n");
  require(whatTheToolReads(loose + "/ffmpeg", looseLibrary,
                           loose + "/other.txt") ==
              "library_denied|other_denied",
          "A tool outside a bundle was given a Frameworks folder beside it");
}

void startWithoutAnExistingProgramIsRefused() {
  QTemporaryDir stagingDirectory;
  QProcess process;
  HelperLaunch launch;
  launch.kind             = HelperKinds::ProgramFfmpeg;
  launch.program          = "/nonexistent-program";
  launch.stagingDirectory = canonicalTemporary(stagingDirectory);
  const Error error = refused([&]() { startHelper(process, launch); });
  require(error.details.value("reason") == "sandbox_profile" &&
              process.state() == QProcess::NotRunning,
          "A program that does not exist was started unsandboxed");
}

#endif  // __APPLE__

}  // namespace

#ifndef _WIN32
namespace {

int tryOpen(const QString& path, int flags) {
  const QByteArray name = QFile::encodeName(path);
  const int descriptor  = open(name.constData(), flags, 0600);
  if (descriptor < 0) return errno;
  close(descriptor);
  return 0;
}

int tryConnect(int port) {
  const int descriptor = socket(AF_INET, SOCK_STREAM, 0);
  if (descriptor < 0) return errno;
  sockaddr_in address{};
  address.sin_family      = AF_INET;
  address.sin_port        = htons(static_cast<uint16_t>(port));
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  const int result =
      connect(descriptor, reinterpret_cast<sockaddr*>(&address), sizeof(address));
  const int saved = errno;
  close(descriptor);
  return result == 0 ? 0 : saved;
}

}  // namespace
#endif

int runSandboxProbeHelper(QFile& output) {
  QJsonObject reply;
#ifndef _WIN32
  const QString staging = qEnvironmentVariable("GZ_SANDBOX_PROBE_STAGING");
  const QString read    = qEnvironmentVariable("GZ_SANDBOX_PROBE_READ");
  const QString write   = qEnvironmentVariable("GZ_SANDBOX_PROBE_WRITE");
  const int port        = qEnvironmentVariable("GZ_SANDBOX_PROBE_PORT").toInt();
  const pid_t parent =
      qEnvironmentVariable("GZ_SANDBOX_PROBE_PARENT").toInt();
  reply.insert("staging_read", tryOpen(staging + "/input.txt", O_RDONLY));
  reply.insert("staging_write",
               tryOpen(staging + "/new.txt", O_WRONLY | O_CREAT | O_TRUNC));
  reply.insert("outside_read", tryOpen(read, O_RDONLY));
  reply.insert("outside_write", tryOpen(write, O_WRONLY | O_CREAT | O_TRUNC));
  const QByteArray target   = QFile::encodeName(read);
  const QByteArray linkPath = QFile::encodeName(staging + "/link");
  const QByteArray hardPath = QFile::encodeName(staging + "/hard");
  reply.insert(
      "symlink_made",
      symlink(target.constData(), linkPath.constData()) == 0 ? 0 : errno);
  reply.insert("symlink_read", tryOpen(staging + "/link", O_RDONLY));
  reply.insert("hard_link",
               link(target.constData(), hardPath.constData()) == 0 ? 0 : errno);
  reply.insert("connect", tryConnect(port));
  reply.insert("kill", kill(parent, SIGCONT) == 0 ? 0 : errno);
  // Last: a successful exec replaces this process and no reply is written.
  execl("/bin/sh", "sh", "-c", "exit 0", static_cast<char*>(nullptr));
  reply.insert("exec", errno);
#else
  reply.insert("unsupported", true);
#endif
  const QByteArray line =
      QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n';
  if (output.write(line) != line.size() || !output.flush()) return 2;
  return 0;
}

void runAutomationSandboxTests() {
  const std::pair<const char*, std::function<void()>> cases[]{
      {"profile denies what it names", profileDeniesWhatItNames},
      {"profile without a program denies all execution",
       profileWithoutAProgramDeniesAllExecution},
      {"profile quotes paths", profileQuotesPaths},
      {"every registered kind gets a plan", everyRegisteredKindGetsAPlan},
      {"every kind starts under the sandbox", everyKindStartsUnderTheSandbox},
      {"exclusions are the recorded ones", exclusionsAreTheRecordedOnes},
      {"start refuses a caller's profile", startRefusesACallersProfile},
      {"toonzlib starts go through the launcher",
       toonzlibStartsGoThroughTheLauncher},
      {"toonzlib refuses a tool tree that breaks a rule",
       toonzlibRefusesAToolTreeThatBreaksARule},
      {"toonzlib programs without a policy are refused",
       toonzlibProgramsWithoutAPolicyAreRefused},
#ifdef __APPLE__
      {"a helper cannot escape", helperCannotEscape},
      {"a helper fails closed", helperFailsClosed},
      {"the trampoline contains a program", trampolineContainsAProgram},
      {"a program that does not exist is refused",
       startWithoutAnExistingProgramIsRefused},
      {"a native program is held to its folders",
       nativeProgramIsHeldToTheFoldersItNames},
      {"a tool in a bundle reads the bundle's libraries",
       bundledToolReadsItsBundleLibraries},
#endif
  };
  for (const auto& test : cases) {
    test.second();
    std::cout << "automation-sandbox-test: " << test.first << " PASS\n";
  }
}

}  // namespace GroundzeroAutomation
