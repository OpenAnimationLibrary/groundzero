// macOS containment of helper processes (contract w7-helper-sandbox section 3):
// the sandbox profile a start gets, the call that applies it, and the
// trampoline that applies it before a configured program starts.
#ifdef __APPLE__

#include "automation_sandbox.h"

#include "automation_helper_launch.h"
#include "automation_shutdown.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <mach-o/dyld.h>
#include <sandbox.h>
#include <unistd.h>

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace GroundzeroAutomation {
namespace {

// What every Qt process reads while it runs (fonts, frameworks, the time
// zone database). The first revision of the profile lists only what is known
// to be needed; probe P-SB-1 adds what the sandbox log shows denied.
const QStringList SystemReadSubpaths{
    "/System",          "/usr/lib",           "/usr/share",
    "/Library/Apple",   "/Library/Frameworks", "/Library/Fonts",
    "/Library/ColorSync", "/private/var/db/timezone"};
// "/" is read by every shell resolving its working directory, and the system
// library opens /dev/dtracehelper in each process (P-SB-1: Sandbox log).
const QStringList SystemReadFiles{"/",          "/private/etc/localtime",
                                  "/dev/null",  "/dev/zero",
                                  "/dev/random", "/dev/urandom",
                                  "/dev/dtracehelper"};
// Where a package manager keeps the libraries a configured program links by
// absolute path (probes P-AU-5 and P-SB-2: the pinned FFmpeg is a Homebrew
// build, and the 18 files its start and a decode open are dylibs under
// Cellar/<formula>/<version>/lib; the lib and opt folders are links into it,
// and the sandbox compares resolved paths).
const QStringList PackagePrefixes{"/opt/homebrew/Cellar", "/usr/local/Cellar"};
const QStringList FixedWriteFiles{"/dev/null", "/dev/dtracehelper"};

// A path the sandbox compares: the resolved one.
QString canonicalPath(const QString& path, const char* role,
                      const QString& kind) {
  const QString resolved = QFileInfo(path).canonicalFilePath();
  if (resolved.isEmpty())
    throw Error("internal_error",
                "A path the helper's sandbox profile needs does not exist.",
                {{"reason", "sandbox_profile"},
                 {"kind", kind},
                 {"role", QString::fromLatin1(role)}});
  return resolved;
}

QStringList existing(const QStringList& paths) {
  QStringList result;
  for (const QString& path : paths)
    if (QFileInfo::exists(path)) result.append(path);
  return result;
}

QStringList existingDirectories(const QStringList& paths) {
  QStringList result;
  for (const QString& path : paths) {
    const QString resolved = QFileInfo(path).canonicalFilePath();
    if (!resolved.isEmpty()) result.append(resolved);
  }
  return result;
}

bool coveredBy(const QString& path, const QStringList& roots) {
  for (const QString& root : roots)
    if (path == root || path.startsWith(root + '/')) return true;
  return false;
}

// The application bundle, or the folder of a bare executable.
QString applicationRoot(const QString& executable) {
  const int bundle = executable.indexOf(".app/");
  if (bundle > 0) return executable.left(bundle + 4);
  return QFileInfo(executable).absolutePath();
}

// The application, the folders of every library it has loaded (a build tree
// keeps Qt outside the bundle) and Qt's own library paths, minus what the
// system paths already cover.
QStringList applicationReadSubpaths() {
  QStringList paths{applicationRoot(
      QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath())};
  paths += existingDirectories(QCoreApplication::libraryPaths());
  for (uint32_t index = 0; index < _dyld_image_count(); ++index) {
    const char* name = _dyld_get_image_name(index);
    if (!name) continue;
    const QString directory =
        QFileInfo(QFileInfo(QFile::decodeName(name)).absolutePath())
            .canonicalFilePath();
    if (!directory.isEmpty() && !coveredBy(directory, SystemReadSubpaths))
      paths.append(directory);
  }
  paths.removeDuplicates();
  return paths;
}

// The folder where the graphics driver keeps its shader caches.
QStringList gpuCacheSubpaths() {
  char buffer[PATH_MAX];
  if (confstr(_CS_DARWIN_USER_CACHE_DIR, buffer, sizeof(buffer)) == 0)
    return {};
  return existingDirectories({QFile::decodeName(buffer)});
}

// A configured program carried in an application bundle
// (Contents/Resources/ffmpeg) links the bundle's own libraries by
// @loader_path (Contents/Frameworks), which its start must be able to read: a
// library it cannot open ends the program in the loader, before main.
QStringList bundleLibraries(const QString& tools) {
  const QString inside = tools + '/';
  const int resources  = inside.lastIndexOf("/Contents/Resources/");
  if (resources < 0 || !inside.left(resources).endsWith(".app")) return {};
  return existingDirectories(
      {inside.left(resources) + "/Contents/Frameworks"});
}

// The program, and the interpreter a script names on its first line: a
// script is executed through its interpreter.
QStringList executableFiles(const QString& program, const QString& kind) {
  QStringList files{canonicalPath(program, "program", kind)};
  QFile file(files.first());
  if (!file.open(QIODevice::ReadOnly)) return files;
  const QByteArray head = file.read(256);
  if (!head.startsWith("#!")) return files;
  const QByteArray line = head.mid(2).split('\n').first().trimmed();
  const QString interpreter =
      QFileInfo(QString::fromUtf8(line.split(' ').first()))
          .canonicalFilePath();
  if (!interpreter.isEmpty()) files.append(interpreter);
  return files;
}

// macOS starts /bin/sh by executing /bin/bash as its variant, so a program or
// interpreter that is /bin/sh may execute and read /bin/bash too.
QStringList withShellVariant(QStringList files) {
  const QString shell = QFileInfo("/bin/sh").canonicalFilePath();
  const QString bash  = QFileInfo("/bin/bash").canonicalFilePath();
  if (!shell.isEmpty() && !bash.isEmpty() && files.contains(shell) &&
      !files.contains(bash))
    files.append(bash);
  return files;
}

[[noreturn]] void unknownCategory(const HelperPolicy& policy,
                                  const QString& category) {
  throw Error("internal_error",
              "A helper policy reads a category the sandbox has no rule for.",
              {{"reason", "sandbox_profile"},
               {"kind", policy.kind},
               {"category", category}});
}

void addReads(SandboxRequest& request, const HelperPolicy& policy,
              const HelperLaunch& launch) {
  for (const QString& category : policy.reads) {
    if (category == "application") {
      request.readSubpaths += applicationReadSubpaths();
    } else if (category == "staging") {
      request.readSubpaths.append(
          canonicalPath(launch.stagingDirectory, "staging", policy.kind));
    } else if (category == "input_roots") {
      for (const QString& root : launch.inputRoots)
        request.readSubpaths.append(
            canonicalPath(root, "input_root", policy.kind));
    } else if (category == "media_tools" || category == "lipsync_tools") {
      const QString tools = canonicalPath(
          QFileInfo(launch.program).absolutePath(), "tools", policy.kind);
      request.readSubpaths.append(tools);
      request.readSubpaths += bundleLibraries(tools);
      request.readSubpaths += existingDirectories(PackagePrefixes);
    } else if (category == "named_files") {
      for (const QString& path : launch.readPaths)
        request.readFiles.append(
            canonicalPath(path, "named_file", policy.kind));
    } else if (category == "named_directories") {
      for (const QString& path : launch.readDirectories)
        request.readSubpaths.append(
            canonicalPath(path, "named_directory", policy.kind));
    } else {
      unknownCategory(policy, category);
    }
  }
}

// The editor's LZO codec runs two programs of the application directory to
// compress and decompress rasters (common/trasterimage/tcodec.cpp), so a
// helper that reads a TLV level or an LZO-coded raster may execute them
// (P-SB-1: Sandbox log).
QStringList lzoPrograms() {
  QStringList files;
  const QDir directory(QCoreApplication::applicationDirPath());
  for (const char* name : {"lzocompress", "lzodecompress"}) {
    const QString resolved =
        QFileInfo(directory.filePath(name)).canonicalFilePath();
    if (!resolved.isEmpty()) files.append(resolved);
  }
  return files;
}

SandboxRequest requestFor(const HelperPolicy& policy,
                          const HelperLaunch& launch) {
  SandboxRequest request;
  request.readSubpaths = existing(SystemReadSubpaths);
  request.readFiles    = existing(SystemReadFiles);
  addReads(request, policy, launch);
  request.writeFiles = existing(FixedWriteFiles);
  if (policy.writesStaging)
    request.writeSubpaths.append(
        canonicalPath(launch.stagingDirectory, "staging", policy.kind));
  // A folder it may write it may also read: the MP4 muxer reads back the file
  // it wrote to move its index to the front.
  for (const QString& path : launch.writeDirectories) {
    const QString resolved = canonicalPath(path, "write_directory", policy.kind);
    request.writeSubpaths.append(resolved);
    request.readSubpaths.append(resolved);
  }
  request.gpu = policy.gpu;
  // The graphics driver reads and writes its shader cache; refused, it tries
  // again on every start (P-SB-3).
  if (policy.gpu) {
    const QStringList cache = gpuCacheSubpaths();
    request.readSubpaths += cache;
    request.writeSubpaths += cache;
  }
  if (policy.configuredProgram)
    request.execFiles =
        withShellVariant(executableFiles(launch.program, policy.kind));
  else
    request.execFiles = lzoPrograms();
  request.readSubpaths.removeDuplicates();
  return request;
}

[[noreturn]] void failClosed(int exitCode, const QString& message) {
  std::cerr << "automation-sandbox: " << message.toStdString() << '\n';
  std::_Exit(exitCode);
}

// sandbox_init is marked deprecated in the SDK header, and no other call
// applies a profile text to the calling process (it is what the major
// browsers use). The error text is the profile compiler's.
std::string applyProfile(const char* profile) {
  char* error = nullptr;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  const int result = sandbox_init(profile, 0, &error);
#pragma clang diagnostic pop
  if (result == 0) return {};
  std::string message = error ? error : "sandbox_init failed";
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  if (error) sandbox_free_error(error);
#pragma clang diagnostic pop
  return message.substr(0, 256);
}

// The fixed environment of a configured program (R-PROG-8): the variables the
// parent set, without the ones CoreFoundation adds to this process on start
// (__CF_USER_TEXT_ENCODING). Test builds add the encoder fixture's mode.
std::vector<std::string> fixedEnvironment() {
  std::vector<const char*> names{"PATH", "LC_ALL", "HOME", "TMPDIR"};
#ifdef BUILD_UI_PORT_TESTS
  names.push_back(TestEncoderModeVariable);
#endif
  std::vector<std::string> entries;
  for (const char* name : names) {
    const char* value = std::getenv(name);
    if (value) entries.push_back(std::string(name) + '=' + value);
  }
  return entries;
}

[[noreturn]] void trampolineFailure(const std::string& reason) {
  std::cerr << SandboxFailureMarker << ' ' << reason << '\n';
  std::_Exit(SandboxFailedExit);
}

}  // namespace

SandboxPlan planHelperSandbox(const HelperPolicy& policy,
                              const HelperLaunch& launch) {
  SandboxPlan plan;
  plan.profile = sandboxProfileText(requestFor(policy, launch));
  plan.program = QCoreApplication::applicationFilePath();
  if (policy.configuredProgram) {
    plan.arguments = QStringList{SandboxTrampolineOption, launch.program};
    plan.arguments += launch.arguments;
  } else {
    plan.arguments = launch.arguments;
  }
  return plan;
}

void enterHelperSandbox() {
  const char* profile = std::getenv(SandboxProfileVariable);
  if (!profile || !*profile)
    failClosed(SandboxMissingExit, "no sandbox profile was given to this helper");
  const std::string text = profile;
  unsetenv(SandboxProfileVariable);
  // The profile denies /tmp, so the runtime could not remove it at exit.
  removeOpenMpRegistration();
  const std::string failure = applyProfile(text.c_str());
  if (!failure.empty())
    failClosed(SandboxFailedExit, QString::fromStdString(failure));
}

int runSandboxTrampoline(int argc, char* argv[]) {
  if (argc < 3) trampolineFailure("no program was named");
  const char* profile = std::getenv(SandboxProfileVariable);
  if (!profile || !*profile) trampolineFailure("no sandbox profile was given");
  const std::string text = profile;
  unsetenv(SandboxProfileVariable);
  // execve() runs no destructors, and the profile denies /tmp afterwards.
  removeOpenMpRegistration();
  const std::string failure = applyProfile(text.c_str());
  if (!failure.empty()) trampolineFailure(failure);
  std::vector<std::string> entries = fixedEnvironment();
  std::vector<char*> environment;
  for (std::string& entry : entries) environment.push_back(entry.data());
  environment.push_back(nullptr);
  execve(argv[2], argv + 2, environment.data());
  trampolineFailure(std::string("exec failed: ") + std::strerror(errno));
}

}  // namespace GroundzeroAutomation

#endif  // __APPLE__
