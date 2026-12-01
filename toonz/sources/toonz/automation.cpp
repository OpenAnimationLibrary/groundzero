#include "automation.h"
#include "automation_audio_decode.h"
#include "automation_audio_job.h"
#include "automation_build_identity.h"
#include "automation_drawing_analysis.h"
#include "automation_configured_program.h"
#include "automation_helper_launch.h"
#include "automation_sandbox.h"
#include "automation_jobs.h"
#include "automation_journal.h"
#include "automation_library_write.h"
#include "automation_dispatch.h"
#include "automation_activity.h"
#include "automation_files.h"
#include "automation_resources.h"
#include "automation_fx_color.h"
#include "automation_fx_seexpr.h"
#include "automation_grants.h"
#include "automation_containment.h"
#include "automation_live_protocol.h"
#include "automation_ownership.h"
#include "automation_scene_check.h"
#include "automation_sheet_record.h"
#include "automation_cells.h"
#include "automation_intake.h"
#include "automation_level_lifecycle.h"
#include "automation_scene_host.h"
#include "automation_cleanup.h"
#include "automation_compare.h"
#include "automation_svg.h"
#include "automation_conversion.h"
#include "automation_import.h"
#include "automation_render_profile.h"
#include "automation_runtime.h"
#include "automation_shared_parse.h"
#include "automation_shutdown.h"
#include "automation_stderr_bound.h"

#include "tenv.h"
#include "texception.h"
#include "thirdparty.h"
#include "timagecache.h"
#include "tiio_std.h"
#include "tnzimage.h"
#include "tnzsound.h"
#include "tpalette.h"
#include "tsystem.h"
#include "tthread.h"
#include "toonz/preferences.h"
#include "toonz/studiopalette.h"
#include "toonz/toonzfolders.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsoundcolumn.h"
#include "tw/stringtable.h"

#include <QAbstractEventDispatcher>
#include <QApplication>
#include <QElapsedTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSemaphore>
#include <QSettings>
#include <QThread>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <clocale>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <functional>
#include <string>
#include <utility>
#include <iostream>
#include <sstream>
#include <thread>
#include <vector>

#ifdef BUILD_UI_PORT_TESTS
#include "automation_production.h"
#include "automation_assistance.h"
#include "automation_meta.h"
#include "automation_macro.h"
#include "automation_path.h"
#include "automation_audio.h"
#include "automation_ik.h"
#include "automation_pose.h"
#include "automation_cast.h"
#include "automation_inbetween.h"
#include "automation_morph_hints.h"
#include "automation_remap.h"
#include "automation_timeline_retime.h"
#include "automation_timing_planner.h"
#include "automation_rig.h"
#include "automation_shared.h"
#include "automation_storyboard.h"
#include "automation_lipsync.h"
#include "automation_media_cache.h"
#include "automation_recovery.h"
#include "automation_text.h"
#include "automation_brush.h"
#include "automation_palette_types.h"
#include "automation_vector_opacity.h"
#include "automation_vector_fill.h"
#include "automation_vector_groups.h"
#include "automation_subxsheet.h"
#include "automation_annotations.h"
#include "automation_vector_regions.h"
#include "automation_style_keys.h"
#include "automation_gradient.h"
#include "automation_vector_geometry.h"
#include "automation_drawing_digest.h"
#include "automation_bake_report.h"
#include "tests/automation_animation_test.h"
#include "tests/automation_expression_test.h"
#include "tests/automation_png_alpha_test.h"
#include "tests/automation_stderr_bound_test.h"
#endif

#ifdef _WIN32
#include <io.h>
#include <qt_windows.h>
#include <shellapi.h>
#else
#include <unistd.h>
#endif

DV_IMPORT_API void initStdFx();
DV_IMPORT_API void initColorFx();

namespace GroundzeroAutomation {
namespace {

constexpr int maximumLineBytes      = 8 * 1024 * 1024;
constexpr int quitRetryMilliseconds = 50;
// Lines read ahead of the request being answered.
constexpr int pendingLineLimit = 64;
#ifdef BUILD_UI_PORT_TESTS
// Longer than the shutdown deadline, so that work left for the event loop
// after the input has ended runs it out.
constexpr unsigned long StartupPostedWorkMs = 4000;
// About 1 KiB each: three times StderrTotalBytes.
constexpr int StderrFloodMessages = 3072;
#endif

struct Options {
  QString workspace;
  QStringList inputRoots;
  QString mediaToolsDirectory;
  // The raw --media-tools-sha256 and --lipsync-tools-sha256 values, parsed
  // once every option is known.
  QString mediaToolsSha256;
  QString lipsyncToolsDirectory;
  QString lipsyncToolsSha256;
  QMap<QString, SharedRootGrant> sharedRoots;
  QStringList sharedWrites;
  QMap<QString, OutputRootGrant> outputRoots;
  QStringList outputModify;
  Authority authority;
  QString parseHelper;
  // convert or verify: a conversion job's helper step.
  QString conversionHelper;
  QString sceneHost;
  // A scene host's worker instance and monotonic start time.
  QString workerInstance;
  QString workerEpoch;
#ifdef BUILD_UI_PORT_TESTS
  bool testDomains = false;
  int testRenderDeadlineMs = 0;
  bool testRenderFreeSpaceUnchecked = false;
  qint64 testRenderStorageBudget    = 0;
  QString childFault;
  QString renderFault;
  QString writeFault;
  QString writeFaultMode = "fail";
  QStringList pathSwap;
  QStringList publishFaults;
  bool smallJournal = false;
  QString faultOperation;
#endif
};

QStringList workerArguments(int argc, char* argv[]) {
  QStringList arguments;
#ifdef _WIN32
  Q_UNUSED(argc);
  Q_UNUSED(argv);
  int count             = 0;
  auto* nativeArguments = CommandLineToArgvW(GetCommandLineW(), &count);
  if (!nativeArguments)
    throw Error("invalid_argument", "Could not read the worker command line.");
  for (int index = 0; index < count; ++index)
    arguments.append(QString::fromWCharArray(nativeArguments[index]));
  LocalFree(nativeArguments);
#else
  for (int index = 0; index < argc; ++index)
    arguments.append(QString::fromLocal8Bit(argv[index]));
#endif
  return arguments;
}

QString canonicalWorkerRoot(const QString& path) {
  const QFileInfo directory(path);
  if (!directory.isAbsolute() || !directory.isDir() || directory.isSymLink())
    throw Error("invalid_argument",
                "Worker roots must be existing absolute directories.");
  const QString canonical = directory.canonicalFilePath();
  if (canonical.isEmpty())
    throw Error("invalid_argument", "Could not resolve a worker root.");
  return storedSpelling(canonical);
}

void addWorkerRoot(Options& options, const QString& key, const QString& path) {
  const QString canonical = canonicalWorkerRoot(path);
  if (key == "--input-root") {
    if (options.inputRoots.size() >= 16)
      throw Error("invalid_argument", "At most 16 input roots are supported.");
    options.inputRoots.append(canonical);
  } else {
    if (!options.workspace.isEmpty())
      throw Error("invalid_argument", "Specify --workspace exactly once.");
    options.workspace = canonical;
  }
}

void validateToolExecutable(const QString& option, const QString& directory,
                            const QString& name) {
#ifdef _WIN32
  const QString file = name + ".exe";
#else
  const QString file = name;
#endif
  const QString path = QDir(directory).filePath(file);
  const QFileInfo executable(path);
  if (!executable.isFile() || executable.isSymLink() ||
      !executable.isExecutable() || executable.canonicalFilePath() != path)
    throw Error("invalid_argument",
                option + " requires a regular executable " + file +
                    " directly inside its directory; links are not admitted.",
                {{"helper", file}, {"option", option}});
}

// A configured program directory (R-PROG-1, R-PROG-2): given once, canonical,
// with no symlink component, holding each executable as a regular file.
QString toolDirectory(const QString& option, const QString& current,
                      const QString& path, const QStringList& executables) {
  if (!current.isEmpty())
    throw Error("invalid_argument", "Specify " + option + " at most once.",
                {{"option", option}});
  QString directory;
  try {
    directory = canonicalWorkerRoot(path);
  } catch (const Error& error) {
    throw Error("invalid_argument",
                "Invalid " + option + " directory: " + error.message,
                {{"option", option}});
  }
  if (QDir::cleanPath(QDir::fromNativeSeparators(path)) != directory)
    throw Error("invalid_argument",
                option + " must name its canonical directory without symlink "
                         "components.",
                {{"option", option}});
  for (const QString& name : executables)
    validateToolExecutable(option, directory, name);
  return directory;
}

void addMediaTools(Options& options, const QString& path) {
  options.mediaToolsDirectory =
      toolDirectory("--media-tools", options.mediaToolsDirectory, path,
                    {"ffmpeg", "ffprobe"});
}

void addLipsyncTools(Options& options, const QString& path) {
  options.lipsyncToolsDirectory = toolDirectory(
      "--lipsync-tools", options.lipsyncToolsDirectory, path, {"rhubarb"});
}

void addToolDigests(QString& field, const QString& option,
                    const QString& value) {
  if (!field.isEmpty())
    throw Error("invalid_argument", "Specify " + option + " at most once.",
                {{"option", option}});
  field = value;
}

void addSharedRoot(Options& options, const QString& value) {
  const int separator = value.indexOf('=');
  const QString role  = value.left(separator);
  if (separator <= 0 || !sharedRootRoles().contains(role))
    throw Error("invalid_argument",
                "--shared-root requires ROLE=DIR with ROLE studio_palettes, "
                "project_palettes, library or brush_presets.");
  if (options.sharedRoots.contains(role))
    throw Error("invalid_argument",
                "Specify --shared-root at most once per role.");
  const QString path = value.mid(separator + 1);
  QString directory;
  try {
    directory = canonicalWorkerRoot(path);
  } catch (const Error& error) {
    throw Error("invalid_argument",
                "Invalid --shared-root directory: " + error.message);
  }
  if (QDir::cleanPath(QDir::fromNativeSeparators(path)) != directory)
    throw Error("invalid_argument",
                "--shared-root must name its canonical directory without "
                "symlink components.");
  options.sharedRoots.insert(role, {directory, false});
}

void addSharedWrite(Options& options, const QString& role) {
  if (!sharedRootRoles().contains(role) || options.sharedWrites.contains(role))
    throw Error("invalid_argument",
                "--shared-write names one shared root role at most once.");
  options.sharedWrites.append(role);
}

// --output-root NAME=DIR: a canonical directory under a name that is neither
// reserved nor used twice.
void addOutputRoot(Options& options, const QString& value) {
  static const QRegularExpression name("^[a-z][a-z0-9_-]{0,31}$");
  const int separator = value.indexOf('=');
  const QString root  = value.left(separator);
  if (separator <= 0 || !name.match(root).hasMatch() || root == "workspace" ||
      root == "input")
    throw Error("invalid_argument",
                "--output-root requires NAME=DIR with NAME of lowercase "
                "letters, digits, _ or -, starting with a letter, and not "
                "workspace or input.",
                {{"option", "--output-root"}});
  if (options.outputRoots.contains(root) || options.outputRoots.size() >= 8)
    throw Error("invalid_argument",
                "Specify each --output-root name once, at most 8 roots.",
                {{"option", "--output-root"}});
  const QString path = value.mid(separator + 1);
  QString directory;
  try {
    directory = canonicalWorkerRoot(path);
  } catch (const Error& error) {
    throw Error("invalid_argument",
                "Invalid --output-root directory: " + error.message,
                {{"option", "--output-root"}});
  }
  if (QDir::cleanPath(QDir::fromNativeSeparators(path)) != directory)
    throw Error("invalid_argument",
                "--output-root must name its canonical directory without "
                "symlink components.",
                {{"option", "--output-root"}});
  options.outputRoots.insert(root, {directory, false});
}

void addAuthority(Options& options, const QString& key, const QString& value) {
  QStringList& list =
      key == "--grants" ? options.authority.grants : options.authority.domains;
  if (!list.isEmpty())
    throw Error("invalid_argument", "Specify " + key + " exactly once.",
                {{"option", key}});
  list = key == "--grants" ? parseGrants(value)
                           : parseDomains(value, toolsetNames());
}

void addConversionHelper(Options& options, const QString& role) {
  if (role != "convert" && role != "verify")
    throw Error("invalid_argument",
                "--conversion-helper takes convert or verify.",
                {{"option", "--conversion-helper"}});
  options.conversionHelper = role;
}

void addOption(Options& options, const QString& key, const QString& value) {
  if (key == "--grants" || key == "--domains")
    addAuthority(options, key, value);
  else if (key == "--media-tools")
    addMediaTools(options, value);
  else if (key == "--media-tools-sha256")
    addToolDigests(options.mediaToolsSha256, key, value);
  else if (key == "--lipsync-tools")
    addLipsyncTools(options, value);
  else if (key == "--lipsync-tools-sha256")
    addToolDigests(options.lipsyncToolsSha256, key, value);
  else if (key == "--shared-root")
    addSharedRoot(options, value);
  else if (key == "--shared-write")
    addSharedWrite(options, value);
  else if (key == "--output-root")
    addOutputRoot(options, value);
  else if (key == "--output-modify")
    options.outputModify.append(value);
  else if (key == "--parse-helper")
    options.parseHelper = value;
  else if (key == "--conversion-helper")
    addConversionHelper(options, value);
  else if (key == "--scene-host")
    options.sceneHost = value;
  else if (key == "--worker-instance")
    options.workerInstance = value;
  else if (key == "--worker-epoch")
    options.workerEpoch = value;
  else
    addWorkerRoot(options, key, value);
}

bool valueOption(const QString& key) {
  return key == "--workspace" || key == "--input-root" ||
         key == "--media-tools" || key == "--media-tools-sha256" ||
         key == "--lipsync-tools" || key == "--lipsync-tools-sha256" ||
         key == "--shared-root" ||
         key == "--shared-write" || key == "--parse-helper" ||
         key == "--conversion-helper" || key == "--output-root" ||
         key == "--output-modify" || key == "--scene-host" ||
         key == "--worker-instance" || key == "--worker-epoch" ||
         key == "--grants" || key == "--domains";
}

bool overlapping(const QString& first, const QString& second) {
  const auto beneath = [](const QString& path, const QString& root) {
    return path == root ||
           path.startsWith(root.endsWith('/') ? root : root + '/');
  };
  return beneath(first, second) || beneath(second, first);
}

void validateSharedRoots(Options& options) {
  for (const QString& role : options.sharedWrites) {
    if (!options.sharedRoots.contains(role))
      throw Error("invalid_argument",
                  "--shared-write requires --shared-root for the same role.");
    options.sharedRoots[role].writable = true;
  }
  const QStringList roles = options.sharedRoots.keys();
  for (int index = 0; index < roles.size(); ++index) {
    const QString path = options.sharedRoots.value(roles[index]).path;
    if (overlapping(path, options.workspace))
      throw Error("invalid_argument",
                  "Shared roots must not overlap the worker workspace.");
    for (int other = index + 1; other < roles.size(); ++other)
      if (overlapping(path, options.sharedRoots.value(roles[other]).path))
        throw Error("invalid_argument",
                    "Shared roots must not overlap one another.");
  }
}

// Expected digests name tools of a configured directory (R-PROG-3).
void validateToolDigests(const Options& options) {
  if (!options.mediaToolsSha256.isEmpty()) {
    if (options.mediaToolsDirectory.isEmpty())
      throw Error("invalid_argument",
                  "--media-tools-sha256 requires --media-tools.",
                  {{"option", "--media-tools-sha256"}});
    parseToolDigests("--media-tools-sha256", options.mediaToolsSha256,
                     {"ffmpeg", "ffprobe"});
  }
  if (options.lipsyncToolsSha256.isEmpty()) return;
  if (options.lipsyncToolsDirectory.isEmpty())
    throw Error("invalid_argument",
                "--lipsync-tools-sha256 requires --lipsync-tools.",
                {{"option", "--lipsync-tools-sha256"}});
  parseToolDigests("--lipsync-tools-sha256", options.lipsyncToolsSha256,
                   {"rhubarb", "res"});
}

// Output roots lie outside the workspace, every input root, every shared root
// and each other; --output-modify names a configured root once.
void validateOutputRoots(Options& options) {
  for (const QString& name : options.outputModify) {
    if (!options.outputRoots.contains(name) ||
        options.outputModify.count(name) > 1)
      throw Error("invalid_argument",
                  "--output-modify names a configured --output-root once.",
                  {{"option", "--output-modify"}});
    options.outputRoots[name].modify = true;
  }
  QStringList others{options.workspace};
  others += options.inputRoots;
  for (const SharedRootGrant& shared : options.sharedRoots)
    others.append(shared.path);
  QStringList seen;
  for (const OutputRootGrant& root : options.outputRoots) {
    for (const QString& other : others + seen)
      if (overlapping(root.path, other))
        throw Error("invalid_argument",
                    "Output roots must not overlap the workspace, an input "
                    "root, a shared root or another output root.",
                    {{"option", "--output-root"}});
    seen.append(root.path);
  }
}

// A worker and its scene hosts never run with implicit authority; a parse or
// conversion helper accepts no catalog requests and takes none.
void validateAuthority(const Options& options) {
  const bool grants  = !options.authority.grants.isEmpty();
  const bool domains = !options.authority.domains.isEmpty();
  const bool helper =
      !options.parseHelper.isEmpty() || !options.conversionHelper.isEmpty();
  if (helper && (grants || domains))
    throw Error("invalid_argument",
                "A helper takes neither --grants nor --domains.");
  if (!helper && (!grants || !domains))
    throw Error("invalid_argument",
                "Automation worker requires --grants LIST (inspect plus any "
                "of draft, file, job) and --domains LIST (toolset names or "
                "all).",
                {{"option", grants ? "--domains" : "--grants"}});
}

// Only a scene host takes its worker's instance and clock, and needs both.
void validateWorkerInstance(const Options& options) {
  const bool given =
      !options.workerInstance.isEmpty() || !options.workerEpoch.isEmpty();
  if (!given && options.sceneHost.isEmpty()) return;
  bool number = false;
  options.workerEpoch.toLongLong(&number);
  const QUuid instance(options.workerInstance);
  if (options.sceneHost.isEmpty() || !number || instance.isNull() ||
      instance.toString(QUuid::WithoutBraces) != options.workerInstance)
    throw Error("invalid_argument",
                "A scene host takes its worker's --worker-instance UUID and "
                "--worker-epoch milliseconds; a worker takes neither.");
}

#ifdef BUILD_UI_PORT_TESTS
// --test-write-fault POINT[:MODE]: MODE fail (the default) makes the step throw
// its typed error, crash ends the process at that point.
void setWriteFault(Options& options, const QString& value) {
  options.writeFault = value;
  for (const QString& mode :
       {QString("fail"), QString("crash"), QString("hold")})
    if (value.endsWith(':' + mode)) {
      options.writeFault.chop(mode.size() + 1);
      options.writeFaultMode = mode;
    }
}
#endif

Options parseOptions(const QStringList& arguments) {
  Options options;
  for (int index = 2; index < arguments.size(); ++index) {
    const QString key = arguments[index];
#ifdef BUILD_UI_PORT_TESTS
    if (key == "--test-domains") {
      options.testDomains = true;
      continue;
    }
    if (key == "--test-render-deadline-ms" && index + 1 < arguments.size()) {
      options.testRenderDeadlineMs = arguments[++index].toInt();
      continue;
    }
    if (key == "--test-render-storage-budget" && index + 1 < arguments.size()) {
      options.testRenderStorageBudget = arguments[++index].toLongLong();
      continue;
    }
    if (key == "--test-render-free-space-unchecked") {
      options.testRenderFreeSpaceUnchecked = true;
      continue;
    }
    if (key == "--test-child-fault" && index + 1 < arguments.size()) {
      options.childFault = arguments[++index];
      continue;
    }
    if (key == "--test-render-fault" && index + 1 < arguments.size()) {
      options.renderFault = arguments[++index];
      continue;
    }
    if (key == "--test-write-fault" && index + 1 < arguments.size()) {
      setWriteFault(options, arguments[++index]);
      continue;
    }
    if (key == "--test-fault-operation" && index + 1 < arguments.size()) {
      options.faultOperation = arguments[++index];
      continue;
    }
    if (key == "--test-journal-limits" && index + 1 < arguments.size() &&
        arguments[index + 1] == "small") {
      options.smallJournal = true;
      ++index;
      continue;
    }
    if (key == "--test-publish-fault" && index + 1 < arguments.size()) {
      options.publishFaults = arguments[++index].split(',');
      continue;
    }
    if (key == "--test-path-swap" && index + 3 < arguments.size()) {
      options.pathSwap = arguments.mid(index + 1, 3);
      index += 3;
      continue;
    }
#endif
    if (!valueOption(key) || index + 1 >= arguments.size())
      throw Error("invalid_argument",
                  "Worker accepts --workspace DIR, --grants LIST, --domains "
                  "LIST, repeated --input-root DIR, optional --media-tools "
                  "DIR with --media-tools-sha256 NAME=HEX,..., optional "
                  "--lipsync-tools DIR with --lipsync-tools-sha256 "
                  "NAME=HEX,..., repeated --shared-root ROLE=DIR, repeated "
                  "--shared-write ROLE, repeated --output-root NAME=DIR and "
                  "repeated --output-modify NAME.");
    addOption(options, key, arguments[++index]);
  }
  if (options.workspace.isEmpty())
    throw Error("invalid_argument",
                "Automation worker requires --workspace DIR.");
  if (!options.sceneHost.isEmpty() &&
      (!options.mediaToolsDirectory.isEmpty() ||
       !options.lipsyncToolsDirectory.isEmpty() ||
       !options.sharedRoots.isEmpty() || !options.outputRoots.isEmpty()))
    throw Error("invalid_argument",
                "A scene host never receives media or lip-sync tools, shared "
                "or output roots.");
  validateToolDigests(options);
  validateWorkerInstance(options);
  validateSharedRoots(options);
  validateOutputRoots(options);
  validateAuthority(options);
  return options;
}

#ifdef BUILD_UI_PORT_TESTS
// The descriptor reserveProtocolOutput returned, which the flood fault writes to.
int protocolDescriptor = -1;
#endif

int reserveProtocolOutput() {
  std::fflush(stdout);
#ifdef _WIN32
  const int descriptor = _dup(_fileno(stdout));
  if (descriptor < 0 || _dup2(_fileno(stderr), _fileno(stdout)) < 0)
    throw Error("io_error", "Could not reserve the worker protocol output.");
  const HANDLE handle = reinterpret_cast<HANDLE>(_get_osfhandle(descriptor));
  if (!SetHandleInformation(handle, HANDLE_FLAG_INHERIT, 0)) {
    _close(descriptor);
    throw Error("io_error", "Could not isolate the worker protocol handle.");
  }
  _setmode(descriptor, _O_BINARY);
  _setmode(_fileno(stdin), _O_BINARY);
#else
  const int descriptor = dup(fileno(stdout));
  if (descriptor < 0 || dup2(fileno(stderr), fileno(stdout)) < 0)
    throw Error("io_error", "Could not reserve the worker protocol output.");
  if (fcntl(descriptor, F_SETFD, FD_CLOEXEC) < 0) {
    close(descriptor);
    throw Error("io_error",
                "Could not isolate the worker protocol descriptor.");
  }
#endif
#ifdef BUILD_UI_PORT_TESTS
  protocolDescriptor = descriptor;
#endif
  return descriptor;
}

// A helper's or scene host's runtime: a new folder runtime-<8 hex> in its
// staging folder. The folders a helper makes there lie deeper than the
// worker's own runtime, and on Windows every path of them must stay within
// the 259 characters the native code opens, so the name is short; it is made
// new, never reused, because one staging folder can serve several helpers in
// turn (a conversion's convert and verify helpers).
QString createHelperRuntime(const QString& staging) {
  const QDir parent(staging);
  for (int attempt = 0; attempt < 16; ++attempt) {
    const QString name =
        "runtime-" + QUuid::createUuid().toString(QUuid::Id128).left(8);
    if (parent.mkdir(name)) return parent.filePath(name);
  }
  throw Error("io_error",
              "Could not create the private worker runtime directory.");
}

// A worker's runtime is runtime_<uuid> in the workspace, which its workers
// share; a helper's or scene host's is createHelperRuntime's.
QString createRuntimeDirectory(const QString& workspace, bool ownStaging) {
  const QString path =
      ownStaging ? createHelperRuntime(workspace)
                 : QDir(workspace).filePath(
                       "runtime_" +
                       QUuid::createUuid().toString(QUuid::WithoutBraces));
  if (!QDir().mkpath(path))
    throw Error("io_error",
                "Could not create the private worker runtime directory.");
  for (const QString& name : {QString("settings"), QString("cache/ffmpeg"),
                              QString("portablestuff")})
    if (!QDir(path).mkpath(name))
      throw Error("io_error", "Could not initialize private worker storage.");
  return path;
}

// FxDag::assignUniqueId names a new effect from the FX string table, which
// the editor reads from its config folder ("Glow02"). The worker's config
// folder is its private runtime, so it gets the table built into this
// program, loaded by the same native code; without it every new effect would
// be named after its type ("STDglowFx02"). The table has no per-language
// copy: the editor's effect names do not depend on its language.
void installStringTable() {
  const QString target = (TEnv::getConfigDir() + "current.txt").getQString();
  if (!QFile::copy(":/automation/current.txt", target) ||
      !QFile::setPermissions(target,
                             QFileDevice::ReadOwner | QFileDevice::WriteOwner))
    throw Error("io_error",
                "Could not install the FX string table in the worker "
                "runtime: " +
                    target);
  if (!TStringTable::instance()->getItem("STD_glowFx"))
    throw Error("io_error",
                "The worker's FX string table did not load: " + target);
}

void initializeNative(const QString& runtime, const char* executable,
                      const Options& options) {
  QSettings::setDefaultFormat(QSettings::IniFormat);
  const QString settings = QDir(runtime).filePath("settings");
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings);
  QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings);
  TEnv::setApplicationFileName(executable);
  TEnv::setRootVarName("TOONZROOT");
  TEnv::setSystemVarPrefix("TOONZ");
  TEnv::setArgPathValue("TOONZROOT", runtime.toStdString());
  for (const auto& entry : TEnv::getSystemPathMap()) {
    const QString path =
        QDir(runtime).filePath(QString::fromStdString(entry.second));
    if (!QDir().mkpath(path))
      throw Error("io_error",
                  "Could not initialize a native worker directory.");
    TEnv::setArgPathValue("TOONZ" + entry.first, path.toStdString());
  }
  installStringTable();
  StudioPalette::enable(false);
  Preferences::instance()->setValue(projectRoot, 8, false);
  Preferences::instance()->setValue(autosaveEnabled, false, false);
  Preferences::instance()->setValue(latestVersionCheckEnabled, false, false);
  // An empty preference would probe adjacent helpers during initImageIo.
  // The fresh runtime has no helpers, so omitted configuration stays disabled.
  // A tree that breaks a rule (a quarantined program waits for a dialog nobody
  // answers, probe P-AU-5) is not run by initImageIo either: the worker keeps
  // it disabled, and its probes report the reason.
  const bool mediaToolsRunnable =
      !options.mediaToolsDirectory.isEmpty() &&
      toolTreeRuleFailure(mediaToolsSpec(), options.mediaToolsDirectory)
          .isEmpty();
  ThirdParty::setFFmpegDir(mediaToolsRunnable ? options.mediaToolsDirectory
                                              : runtime);
  if (mediaToolsRunnable) ThirdParty::setFFmpegTimeout(60);
  // Every program toonzlib starts (the movie writers, video import, audio
  // decoding) runs under the helper policy and the sandbox.
  routeToonzlibProgramsThroughLauncher();
  const QString cache = canonicalWorkerRoot(QDir(runtime).filePath("cache"));
  ToonzFolder::setCacheRootFolder(TFilePath(cache.toStdWString()));
  TPalette::setRootDir(
      TFilePath(QDir(runtime).filePath("library").toStdWString()));
  Tiio::defineStd();
  initImageIo();
  initSoundIo();
  initStdFx();
  initColorFx();
  TThread::init();
  TSystem::hasMainLoop(true);
  TImageCache::instance()->setRootDir(
      TFilePath(QDir(runtime).filePath("cache").toStdWString()));
}

// Reads protocol lines and hands them to the application thread in order,
// answering job polls itself from published records when it can.
//
// Lines are queued rather than handed over one at a time, so the end of input
// is seen while a request still runs: from then on the shutdown deadline
// bounds that request and the teardown after it.
class InputThread final : public QThread {
public:
  using Consumer = std::function<bool(const QByteArray&, bool)>;
  using Stop     = std::function<void()>;
  // Answers a line on this thread and returns true, or returns false to
  // deliver it to the application thread.
  using Direct = std::function<bool(const QByteArray&)>;
  InputThread(QApplication& application, Consumer consumer, Stop stop,
              Direct direct)
      : m_application(application)
      , m_consumer(std::move(consumer))
      , m_stop(std::move(stop))
      , m_direct(std::move(direct)) {}
  int exitCode() const { return m_exitCode; }
  void eventLoopReturned() { m_loopReturned.release(); }
  // Application thread: the client can no longer receive answers, so stop as
  // at end of input.
  void outputFailed() {
    if (m_outputFailed.exchange(true)) return;
    m_exitCode = 2;
    armShutdownDeadline();
    m_stop();
  }

protected:
  void run() override {
    QByteArray line;
    int next = 0;
    while ((next = std::fgetc(stdin)) != EOF) {
      if (next == '\n') {
        // A poll is answered here only when no earlier line waits for the
        // application thread, so answers keep the order of the requests.
        if (m_pending.available() < pendingLineLimit || !m_direct(line))
          submit(line, false);
        line.clear();
      } else {
        line.append(static_cast<char>(next));
        if (line.size() > maximumLineBytes) {
          m_exitCode = 2;
          submit({}, true);
          requestStop();
          return;
        }
      }
    }
    if (std::ferror(stdin)) {
      m_exitCode = 2;
      std::cerr << "automation-worker: protocol input failed\n";
    } else if (!line.isEmpty()) {
      submit(line, false);
    }
    requestStop();
  }

private:
  void submit(const QByteArray& line, bool tooLarge) {
    m_pending.acquire();
    QMetaObject::invokeMethod(
        &m_application,
        [this, line, tooLarge]() {
          const bool keepReading = m_consumer(line, tooLarge);
          m_pending.release();
          if (!keepReading) outputFailed();
        },
        Qt::QueuedConnection);
  }

  // The platform event loop can miss the single wake-up that quit() sends
  // from a queued call and then sleep until an unrelated event arrives.
  // Asking again until the loop has returned bounds that wait.
  void requestStop() {
    armShutdownDeadline();
    QMetaObject::invokeMethod(&m_application, m_stop, Qt::QueuedConnection);
    while (!m_loopReturned.tryAcquire(1, quitRetryMilliseconds))
      QMetaObject::invokeMethod(&m_application, &QCoreApplication::quit,
                                Qt::QueuedConnection);
  }

  QApplication& m_application;
  Consumer m_consumer;
  Stop m_stop;
  Direct m_direct;
  QSemaphore m_loopReturned;
  QSemaphore m_pending{pendingLineLimit};
  std::atomic<bool> m_outputFailed{false};
  std::atomic<int> m_exitCode{0};
};

QJsonObject processLine(Dispatcher& dispatcher, const QByteArray& line,
                        bool tooLarge) {
  try {
    if (tooLarge)
      throw Error("request_too_large",
                  "Worker requests must not exceed 8 MiB.");
    if (QString::fromUtf8(line).toUtf8() != line)
      throw Error("parse_error", "Worker requests must contain valid UTF-8.");
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(line, &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject())
      throw Error("parse_error", "Expected one JSON request object per line.");
    Live::rejectDuplicateKeys(line);
    return dispatcher.dispatch(document.object());
  } catch (const Error& error) {
    return {{"id", QJsonValue::Null}, {"error", errorObject(error)}};
  }
}

// A job poll this process can answer from published records: job.status, and
// job.cancel in a scene host, whose worker already holds the receipt. Every
// other request, and any request this cannot parse exactly, goes to the
// dispatcher.
QJsonObject publishedPoll(JobRegistry& jobs, const QByteArray& line,
                          bool host) {
  const QJsonDocument document = QJsonDocument::fromJson(line);
  if (!document.isObject()) return {};
  const QJsonObject request = document.object();
  const QString method      = request.value("method").toString();
  const QJsonObject params  = request.value("params").toObject();
  const bool cancel         = method == "job.cancel" && host;
  QStringList keys          = params.keys();
  keys.removeOne("job_id");
  if (cancel) keys.removeOne("operation_id");
  if ((method != "job.status" && !cancel) || !keys.isEmpty() ||
      !params.value("job_id").isString())
    return {};
  try {
    Live::rejectDuplicateKeys(line);
  } catch (const Error&) {
    return {};
  }
  const QJsonValue record =
      jobs.answerPoll(params.value("job_id").toString(), cancel);
  if (record.isNull()) return {};
  return {{"id", request.value("id")}, {"result", record}};
}

bool writeResponse(QFile& output, QJsonObject response) {
  QByteArray bytes = QJsonDocument(response).toJson(QJsonDocument::Compact);
  if (bytes.size() > maximumLineBytes) {
    response = {{"id", response.value("id")},
                {"error", errorObject(Error("response_too_large",
                                            "The result exceeds 8 MiB; request "
                                            "a smaller range or artifact."))}};
    bytes    = QJsonDocument(response).toJson(QJsonDocument::Compact);
  }
  bytes.append('\n');
  if (output.write(bytes) != bytes.size() || !output.flush()) {
    std::cerr << "automation-worker: protocol output failed\n";
    return false;
  }
  return true;
}

#ifdef BUILD_UI_PORT_TESTS
}  // namespace

void injectChildFault(const QString& fault) {
  if (fault == "crash") std::abort();
  if (fault == "hang")
    for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));
  if (fault == "flood") {
    // 64 MiB on the protocol output, past every child output bound, then
    // wait: a missing bound shows as a timeout instead of an endless stream.
    // The standard output is the log by now (reserveProtocolOutput), so the
    // flood goes through the protocol descriptor the supervisor reads.
    QFile protocol;
    if (!protocol.open(protocolDescriptor, QIODevice::WriteOnly,
                       QFileDevice::DontCloseHandle))
      std::cerr << "automation-worker: flood fault has no protocol output\n";
    const QByteArray block(1024 * 1024, 'x');
    for (int index = 0; index < 64 && protocol.isOpen(); ++index)
      if (protocol.write(block) != block.size() || !protocol.flush()) break;
    for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));
  }
  if (fault != "memory") return;
  // 4 GiB, past every child memory bound, then wait: a missing bound shows as
  // a timeout instead of exhausting the machine.
  constexpr size_t block = 64 * 1024 * 1024;
  std::vector<std::unique_ptr<char[]>> blocks;
  for (int index = 0; index < 64; ++index) {
    blocks.push_back(std::make_unique<char[]>(block));
    std::memset(blocks.back().get(), 1, block);
  }
  for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));
}

namespace {

// Why one domain test failed, as the worker prints it.
std::string domainFailure() {
  try {
    throw;
  } catch (const Error& error) {
    return (error.code + ": " + error.message).toStdString();
  } catch (const TException& error) {
    return QString::fromStdWString(error.getMessage()).toStdString();
  } catch (const std::exception& error) {
    return error.what();
  } catch (...) {
    return "unknown native exception";
  }
}

using DomainTest = std::pair<const char*, std::function<void()>>;

QStringList openDocumentIds(const Context& context) {
  QStringList ids;
  for (const QJsonValue& entry : context.documents())
    ids.append(entry.toObject().value("document_id").toString());
  return ids;
}

// Closes the documents a failed test opened and never got to close, so one
// failure cannot fill the worker's 32 documents and fail every test after it
// with resource_limit. Returns how many were closed.
int closeDocumentsOpenedSince(Context& context, const QStringList& before) {
  int closed = 0;
  for (const QString& id : openDocumentIds(context)) {
    if (before.contains(id)) continue;
    context.removeDocument(id);
    ++closed;
  }
  return closed;
}

// Runs the tests named in `only` (every test when it is empty), in order,
// whatever an earlier one did. A test that fails has its open documents
// closed, so what it leaves behind cannot fail a later test; other state a
// failure leaves can still do that. Each test's result is printed: a pass as
// "domain test passed", a failure with its cause, and a name that matches no
// test as a failure, so a mistyped or removed name cannot pass unseen. The
// last line counts the tests selected.
int runDomainTests(const std::vector<DomainTest>& tests,
                   const QStringList& only, Context& context) {
  int selected = 0;
  int failed   = 0;
  for (const QString& name : only) {
    bool known = false;
    for (const auto& test : tests)
      known = known || name == QString::fromLatin1(test.first);
    if (known) continue;
    ++selected;
    ++failed;
    std::cerr << "automation-worker: domain tests: " << name.toStdString()
              << ": no domain test has this name\n";
  }
  for (const auto& [name, run] : tests) {
    if (!only.isEmpty() && !only.contains(QString::fromLatin1(name))) continue;
    ++selected;
    const QStringList before = openDocumentIds(context);
    try {
      run();
      std::cerr << "automation-worker: domain test passed: " << name << '\n';
    } catch (...) {
      ++failed;
      std::cerr << "automation-worker: domain tests: " << name << ": "
                << domainFailure() << '\n';
      try {
        const int closed = closeDocumentsOpenedSince(context, before);
        if (closed > 0)
          std::cerr << "automation-worker: domain test cleanup: " << name
                    << " left " << closed << " documents open; closed them\n";
      } catch (...) {
        std::cerr << "automation-worker: domain test cleanup: " << name
                  << ": closing its documents failed: " << domainFailure()
                  << '\n';
      }
    }
  }
  if (failed == 0) {
    std::cerr << "automation-worker: domain tests passed: " << selected << '\n';
    return 0;
  }
  std::cerr << "automation-worker: domain tests: " << failed << " of "
            << selected << " failed\n";
  return 2;
}

// A failing test must not leave documents behind for the tests after it: the
// first of two probe tests opens three documents and throws, the second opens
// one and passes. The runner closes the three, keeps the passing test's one
// and reports both results, as the worker would (the lines go to a buffer, so
// the log shows no failure for the probe).
void runnerClosesWhatAFailedTestLeft(Context& context) {
  const auto open = [&context](int count) {
    for (int index = 0; index < count; ++index)
      context.addDocument(std::make_unique<ToonzScene>());
  };
  const std::vector<DomainTest> probes{
      {"FailingProbe",
       [&open] {
         open(3);
         throw std::runtime_error("probe failure");
       }},
      {"PassingProbe", [&open] { open(1); }}};
  const QStringList before = openDocumentIds(context);
  std::ostringstream captured;
  std::streambuf* const original = std::cerr.rdbuf(captured.rdbuf());
  int result                     = -1;
  try {
    result = runDomainTests(probes, {}, context);
  } catch (...) {
    std::cerr.rdbuf(original);
    throw;
  }
  std::cerr.rdbuf(original);
  const QStringList after = openDocumentIds(context);
  const std::string text  = captured.str();
  QStringList left;
  for (const QString& id : after)
    if (!before.contains(id)) left.append(id);
  closeDocumentsOpenedSince(context, before);
  if (result != 2 || left.size() != 1 ||
      text.find("domain tests: FailingProbe: probe failure") ==
          std::string::npos ||
      text.find("domain test passed: PassingProbe") == std::string::npos ||
      text.find("FailingProbe left 3 documents open; closed them") ==
          std::string::npos ||
      text.find("domain tests: 1 of 2 failed") == std::string::npos)
    throw std::runtime_error(
        "The runner did not close the failed test's documents and keep the "
        "passing test's: " +
        std::to_string(left.size()) + " open, result " +
        std::to_string(result) + ", " + text);
}

// Runs the domain tests, all of them or the groups GROUNDZERO_DOMAIN_TESTS
// names (Name,Name).
int domainTestResult(Context& context) {
  const std::vector<DomainTest> tests{
      // First: the registry holds only the application's own types.
      {"AutomationFxAdmissionTests", [] { runAutomationFxAdmissionTests(); }},
      {"AutomationFxRegistryTests", [] { runAutomationFxRegistryTests(); }},
      {"AutomationFxTitleKindsTests", [] { runAutomationFxTitleKindsTests(); }},
      // Early: its probe opens three documents against the context's limit of
      // 32, and the runner keeps every passing test's documents.
      {"AutomationDomainRunnerTests",
       [&context] { runnerClosesWhatAFailedTestLeft(context); }},
      {"AutomationFxTests",[&context] { runAutomationFxTests(context); }},
      {"AutomationFxAuthoringTests",
       [&context] { runAutomationFxAuthoringTests(context); }},
      {"AutomationColorCompositeTests",
       [&context] { runAutomationColorCompositeTests(context); }},
      {"AutomationFxFinishingTests",
       [&context] { runAutomationFxFinishingTests(context); }},
      {"AutomationFxPreflightTests",
       [&context] { runAutomationFxPreflightTests(context); }},
      {"AutomationDeformerTests",
       [&context] { runAutomationDeformerTests(context); }},
      {"AutomationTrackerTests",
       [&context] { runAutomationTrackerTests(context); }},
      {"AutomationPlasticTests",
       [&context] { runAutomationPlasticTests(context); }},
      {"AutomationGroupTests",
       [&context] { runAutomationGroupTests(context); }},
      {"AutomationNestedGroupProbeTests",
       [&context] { runAutomationNestedGroupProbeTests(context); }},
      {"AutomationSubxsheetProbes",
       [&context] { runAutomationSubxsheetProbes(context); }},
      {"AutomationSubxsheetTests",
       [&context] { runAutomationSubxsheetTests(context); }},
      {"AutomationAnnotationProbes",
       [&context] { runAutomationAnnotationProbes(context); }},
      {"AutomationAnnotationTests",
       [&context] { runAutomationAnnotationTests(context); }},
      {"AutomationRemapTests",
       [&context] { runAutomationRemapTests(context); }},
      {"AutomationTimingPlanTests", [] { runAutomationTimingPlanTests(); }},
      {"AutomationTimelineRetimeTests",
       [&context] { runAutomationTimelineRetimeTests(context); }},
      {"AutomationPngAlphaTests",
       [&context] { runAutomationPngAlphaTests(context); }},
      {"AutomationStderrBoundTests", [] { runAutomationStderrBoundTests(); }},
      {"AutomationVectorOpacityTests",
       [&context] { runAutomationVectorOpacityTests(context); }},
      {"AutomationPaletteTypesTests",
       [&context] { runAutomationPaletteTypesTests(context); }},
      {"AutomationDrawingDigestTests",
       [&context] { runAutomationDrawingDigestTests(context); }},
      {"AutomationVectorRegionsTests",
       [&context] { runAutomationVectorRegionsTests(context); }},
      {"AutomationStyleKeyTests",
       [&context] { runAutomationStyleKeyTests(context); }},
      {"AutomationGradientTests",
       [&context] { runAutomationGradientTests(context); }},
      {"AutomationVectorGeometryTests",
       [&context] { runAutomationVectorGeometryTests(context); }},
      {"AutomationVectorFillTests",
       [&context] { runAutomationVectorFillTests(context); }},
      {"AutomationRasterTests",
       [&context] { runAutomationRasterTests(context); }},
      {"AutomationAnimationTests", [] { runAutomationAnimationTests(); }},
      {"AutomationExpressionTests",
       [&context] { runAutomationExpressionTests(context); }},
      {"AutomationBakeReportTests", [] { runAutomationBakeReportTests(); }},
      {"AutomationPathTests", [&context] { runAutomationPathTests(context); }},
      {"AutomationAudioTests",
       [&context] { runAutomationAudioTests(context); }},
      {"AutomationAudioDecodeTests", [] { runAutomationAudioDecodeTests(); }},
      {"AutomationRigTests", [&context] { runAutomationRigTests(context); }},
      {"AutomationIkTests", [&context] { runAutomationIkTests(context); }},
      {"AutomationPoseTests", [&context] { runAutomationPoseTests(context); }},
      {"AutomationCastTests", [&context] { runAutomationCastTests(context); }},
      {"AutomationInbetweenTests",
       [&context] { runAutomationInbetweenTests(context); }},
      {"AutomationMorphHintTests",
       [&context] { runAutomationMorphHintTests(context); }},
      {"AutomationSharedTests",
       [&context] { runAutomationSharedTests(context); }},
      {"AutomationFilesTests",
       [&context] { runAutomationFilesTests(context); }},
      {"AutomationResourceTests",
       [&context] { runAutomationResourceTests(context); }},
      {"AutomationFxColorTests",
       [&context] { runAutomationFxColorTests(context); }},
      {"AutomationFxSeExprTests",
       [&context] { runAutomationFxSeExprTests(context); }},
      {"AutomationStoryboardTests",
       [&context] { runAutomationStoryboardTests(context); }},
      {"AutomationLipsyncTests",
       [&context] { runAutomationLipsyncTests(context); }},
      {"AutomationRecoveryTests",
       [&context] { runAutomationRecoveryTests(context); }},
      {"AutomationMediaCacheTests",
       [&context] { runAutomationMediaCacheTests(context); }},
      {"AutomationProductionTests",
       [&context] { runAutomationProductionTests(context); }},
      {"AutomationAssistanceTests", [] { runAutomationAssistanceTests(); }},
      {"AutomationMetaTests", [&context] { runAutomationMetaTests(context); }},
      {"AutomationMacroTests",
       [&context] { runAutomationMacroTests(context); }},
      {"AutomationTextTests", [&context] { runAutomationTextTests(context); }},
      {"AutomationBrushTests",
       [&context] { runAutomationBrushTests(context); }},
      {"AutomationMediaProcessTests",
       [&context] { runAutomationMediaProcessTests(context); }},
      {"AutomationSceneHostTests",
       [&context] { runAutomationSceneHostTests(context); }},
      {"AutomationImportTests",
       [&context] { runAutomationImportTests(context); }},
      {"AutomationRuntimeTests",
       [&context] { runAutomationRuntimeTests(context); }},
      {"AutomationRenderProfileTests",
       [] { runAutomationRenderProfileTests(); }},
      {"AutomationCompareTests", [] { runAutomationCompareTests(); }},
      {"AutomationHelperLaunchTests", [] { runAutomationHelperLaunchTests(); }},
      {"AutomationSandboxTests", [] { runAutomationSandboxTests(); }},
      {"AutomationConfiguredProgramTests",
       [] { runAutomationConfiguredProgramTests(); }},
      {"AutomationJobsTests", [&context] { runAutomationJobsTests(context); }},
      {"AutomationJournalTests",
       [&context] { runAutomationJournalTests(context); }},
      {"AutomationLibraryWriteTests",
       [&context] { runAutomationLibraryWriteTests(context); }},
      {"AutomationSceneCheckTests",
       [&context] { runAutomationSceneCheckTests(context); }},
      {"AutomationSheetRecordTests",
       [&context] { runAutomationSheetRecordTests(context); }},
      {"AutomationCellsTests",
       [&context] { runAutomationCellsTests(context); }},
      {"AutomationLevelLifecycleTests",
       [&context] { runAutomationLevelLifecycleTests(context); }},
      {"AutomationIntakeTests",
       [&context] { runAutomationIntakeTests(context); }},
      {"AutomationConversionTests",
       [&context] { runAutomationConversionTests(context); }},
      {"AutomationCleanupTests",
       [&context] { runAutomationCleanupTests(context); }},
      {"AutomationSvgTests", [&context] { runAutomationSvgTests(context); }},
      // Last: its retention case fills the analysis lane of this shared worker.
      {"AutomationDrawingAnalysisTests",
       [&context] { runAutomationDrawingAnalysisTests(context); }},
  };
  return runDomainTests(tests,
                        qEnvironmentVariable("GROUNDZERO_DOMAIN_TESTS")
                            .split(',', Qt::SkipEmptyParts),
                        context);
}

int executeDomainTests(QApplication& application, Context& context) {
  bool completed = false;
  const bool queued = QMetaObject::invokeMethod(
      &application,
      [&application, &context, &completed] {
        const int result = domainTestResult(context);
        completed = true;
        application.exit(result);
      },
      Qt::QueuedConnection);
  if (!queued)
    throw Error("internal_error", "Could not queue native domain tests.");
  const int result = application.exec();
  TImageCache::instance()->clear(true);
  if (!completed)
    throw Error("internal_error",
                "The application exited before native domain tests finished.");
  return result;
}
#endif

// Opens the workspace journal of a worker, after the sweep of dead workers'
// runtime folders and before the first request.
void openJournal(Context& context, const Options& options,
                 const QString& runtime) {
  Journal::Start start;
  start.workspace   = context.workspace();
  start.instance    = jobRegistry(context).instance();
  start.runtimeName = QFileInfo(runtime).fileName();
  start.inputRoots  = context.inputRoots();
  for (auto it = context.outputRoots.constBegin();
       it != context.outputRoots.constEnd(); ++it) {
    start.outputRoots.insert(it.key(), it.value().path);
    if (it.value().modify) start.outputModify.append(it.key());
  }
  for (auto it = context.sharedRoots.constBegin();
       it != context.sharedRoots.constEnd(); ++it) {
    start.sharedRoots.insert(it.key(), it.value().path);
    if (it.value().writable) start.sharedWrite.append(it.key());
  }
  start.authorityDigest = authorityReport(context).value("digest").toString();
  // The build digest every other report names; computed on another thread
  // since prefetchBuildIdentity, so this waits for what is left of it.
  try {
    start.buildDigest = buildIdentity().value("build_digest").toString();
  } catch (const Error& error) {
    std::cerr << "automation-worker: journal start without a build digest: "
              << error.message.toStdString() << '\n';
  }
  start.faults = &context;
#ifdef BUILD_UI_PORT_TESTS
  if (options.smallJournal) start.limits = JournalLimits::reduced();
#else
  Q_UNUSED(options);
#endif
  context.journal = Journal::open(start);
}

// What a worker must finish before its process ends, in order, within the
// shutdown deadline armed when its input ended:
// 1. every job in the registry, on both lanes, canceled and ended (render
//    writers closed), so unfinished output is removed and finished output is
//    kept; the final records are published, polls stop being answered from
//    them, and the registry goes, which releases the finished jobs' claims and
//    keeps a later worker's sweep away from their output;
// 2. scene hosts ended, together, and their private copies removed;
// 3. the image cache's files removed, once no render thread is left: a tile
//    being computed holds its raster in that cache, so a job that did not end
//    within its budget keeps the cache, and the process then ends without
//    running destructors under its threads (the next worker's sweep removes
//    the runtime folder that holds the cache's files).
// Locks need no step: the system drops them when the process ends.
// Returns whether every job ended.
bool tearDownWorker(Context& context,
                    const std::function<void()>& retirePolls) {
#ifdef BUILD_UI_PORT_TESTS
  if (context.renderFault == "teardown-hang")
    for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));
#endif
  const bool settled =
      settleJobs(context, std::min(JobShutdownBudgetMs, shutdownRemainingMs()));
  // Polls answered from here on see the records the registry ends with.
  if (context.jobs) context.jobs->publish();
  retirePolls();
  if (settled) context.jobs.reset();
  closeSceneHosts(context);
  if (!settled) return false;
  try {
    TImageCache::instance()->clear(true);
  } catch (const TException& error) {
    // The cache folder cannot be removed when the volume under it is gone.
    std::cerr
        << "automation-worker: image cache cleanup failed: "
        << QString::fromStdWString(error.getMessage()).trimmed().toStdString()
        << '\n';
  }
  return true;
}

int executeWorker(QApplication& application, QFile& output,
                  const Options& options, bool helpersContained,
                  const QString& runtime) {
  Context context(options.workspace, options.inputRoots, helpersContained,
                  runtime);
  context.mediaToolsDirectory = options.mediaToolsDirectory;
  if (!options.mediaToolsSha256.isEmpty())
    context.mediaToolsSha256 =
        parseToolDigests("--media-tools-sha256", options.mediaToolsSha256,
                         {"ffmpeg", "ffprobe"});
  context.lipsyncToolsDirectory = options.lipsyncToolsDirectory;
  if (!options.lipsyncToolsSha256.isEmpty())
    context.lipsyncToolsSha256 =
        parseToolDigests("--lipsync-tools-sha256", options.lipsyncToolsSha256,
                         {"rhubarb", "res"});
#ifdef BUILD_UI_PORT_TESTS
  if (options.testRenderDeadlineMs > 0)
    context.renderDeadlineMs = options.testRenderDeadlineMs;
  context.renderFreeSpaceChecked = !options.testRenderFreeSpaceUnchecked;
  if (options.testRenderStorageBudget > 0)
    context.renderStorageBudget = options.testRenderStorageBudget;
  // An MCP client's worker is started by the adapter, which passes no test
  // flags; its tests set the child fault in the environment instead.
  context.childFault = options.childFault.isEmpty()
                           ? qEnvironmentVariable("GROUNDZERO_TEST_CHILD_FAULT")
                           : options.childFault;
  context.renderFault = options.renderFault;
  context.writeFault  = options.writeFault;
  context.writeFaultMode = options.writeFaultMode;
  context.faultOperation = options.faultOperation;
  context.pathSwap    = options.pathSwap;
  armPublishFaults(options.publishFaults);
  setMacroVerifyCrash(options.writeFault == "macro_verify_crash");
  // --test-write-fault audio:no_device: the sound columns find no audio output
  // device, as on a machine without one.
  TXshSoundColumn::hideOutputDevice(options.writeFault == "audio:no_device");
  if (!options.pathSwap.isEmpty())
    armPathSwap(options.pathSwap[0], options.pathSwap[1], options.pathSwap[2]);
#endif
  context.sharedRoots         = options.sharedRoots;
  context.outputRoots         = options.outputRoots;
  context.authority           = options.authority;
  context.runtimeDirectory    = runtime;
  // Helpers apply their sandbox profile now: start-up is done and no input
  // has been read.
  if (!options.parseHelper.isEmpty() || !options.conversionHelper.isEmpty() ||
      !options.sceneHost.isEmpty())
    enterHelperSandbox();
  if (!options.parseHelper.isEmpty())
    return runSharedParseHelper(context, options.parseHelper, output);
  if (!options.conversionHelper.isEmpty())
    return runConversionHelper(context, options.conversionHelper, output);
  if (!options.sceneHost.isEmpty()) {
    adoptGraphicsProbe(context, qEnvironmentVariable(GraphicsProbeVariable));
    context.sceneHostDocument = options.sceneHost;
    context.workerInstance    = options.workerInstance;
    context.workerEpochMs     = options.workerEpoch.toLongLong();
    startSceneHostWatchdog();
  }
#ifdef BUILD_UI_PORT_TESTS
  if (options.testDomains) return executeDomainTests(application, context);
#endif
  sweepAbandonedRenders(context);
  sweepAbandonedConversions(context);
  sweepAbandonedAudioJobs(context);
  // The jobs that held store entries are gone: retire what nothing holds.
  retireUnheldResources(context);
  JobRegistry& jobs = jobRegistry(context);
  prefetchBuildIdentity();
  const bool host = !context.sceneHostDocument.isEmpty();
  if (!host) openJournal(context, options, runtime);
  Dispatcher dispatcher(context);
  // Jobs that end between requests get their terminal record within a second.
  QTimer jobRecords;
  QObject::connect(&jobRecords, &QTimer::timeout, &application,
                   [&dispatcher]() { dispatcher.idle(); });
  if (!host) jobRecords.start(1000);
  QMutex outputLock;
  // A poll answer is as fresh as the last request this process answered or
  // the last time its application thread went idle, whichever is later.
  const QMetaObject::Connection publishing =
      QObject::connect(QAbstractEventDispatcher::instance(),
                       &QAbstractEventDispatcher::aboutToBlock, &application,
                       [&jobs]() { jobs.publish(); });
  // Polls are answered from the registry until teardown releases it.
  QMutex pollLock;
  bool answering = true;
  // Requests run until the event loop has returned.
  bool serving = true;
  InputThread reader(
      application,
      [&dispatcher, &output, &outputLock, &jobs, &serving](
          const QByteArray& line, bool tooLarge) {
        // A line a nested teardown loop delivers after the stop is not run.
        if (!serving) return true;
        const QJsonObject response = processLine(dispatcher, line, tooLarge);
        jobs.publish();
        // A deferred write is answered when its work has ended.
        if (response.isEmpty()) return true;
        QMutexLocker lock(&outputLock);
        return writeResponse(output, response);
      },
      [&application, &context, &dispatcher]() {
        // A native writer can be inside a nested event loop. Set its abort
        // token before quit unwinds that loop into a blocking writer join.
        cancelAllJobs(context);
        dispatcher.cancelDeferred();
        application.quit();
      },
      [&jobs, &output, &outputLock, &pollLock, &answering,
       host](const QByteArray& line) {
        QMutexLocker polls(&pollLock);
        if (!answering) return false;
        const QJsonObject response = publishedPoll(jobs, line, host);
        if (response.isEmpty()) return false;
        QMutexLocker lock(&outputLock);
        writeResponse(output, response);
        return true;
      });
  dispatcher.setResponder([&reader, &output, &outputLock, &jobs,
                           &serving](const QJsonObject& response) {
    if (!serving) return;
    jobs.publish();
    bool written = false;
    {
      QMutexLocker lock(&outputLock);
      written = writeResponse(output, response);
    }
    if (!written) reader.outputFailed();
  });
#ifdef BUILD_UI_PORT_TESTS
  // --test-render-fault startup-posted-work: start-up queues seconds of work
  // for the application thread, as the shader effects' GL context takes on a
  // busy machine.
  if (context.renderFault == "startup-posted-work")
    QMetaObject::invokeMethod(
        &application,
        []() { QThread::msleep(StartupPostedWorkMs); }, Qt::QueuedConnection);
  // --test-render-fault stderr-flood: start-up logs three times what the
  // standard error bound passes, as a noisy library would.
  if (context.renderFault == "stderr-flood") {
    const QByteArray filler(1000, 'x');
    for (int message = 0; message < StderrFloodMessages; ++message)
      qWarning("stderr-flood %d %s", message, filler.constData());
  }
#endif
  completeFirstEventPass();
  reader.start();
  const int result = application.exec();
  reader.eventLoopReturned();
  serving        = false;
  // The copies of deferred publications stop and their output goes, before
  // the jobs are torn down.
  dispatcher.abandonDeferred();
  const int code = result != 0 ? result : reader.exitCode();
  jobRecords.stop();
  const bool settled = tearDownWorker(
      context, [&pollLock, &answering, &publishing, &dispatcher]() {
        dispatcher.recordJobOutcomes();
        QMutexLocker polls(&pollLock);
        answering = false;
        QObject::disconnect(publishing);
      });
  // A client that stopped reading answers may still hold the input open; the
  // reader then never returns, and destroying it would abort the process. A
  // render thread still running must not see the destructors either.
  if (!reader.wait(std::max(1, shutdownRemainingMs())) || !settled) {
    removeOpenMpRegistration();
    std::_Exit(code);
  }
  return code;
}

}  // namespace

int runWorker(int argc, char* argv[]) {
  // Before anything can fault: the worker, its scene hosts and its helpers
  // all start here, and on Windows a crash otherwise leaves only its status.
  installFatalExceptionNote();
  try {
    const Options options = parseOptions(workerArguments(argc, argv));
    prepareHeadlessProcess();
    // Without the adapter in front, nothing else bounds what this process
    // logs.
    boundStandardError();
    // Parse helpers and scene hosts are children of a worker and share its
    // containment.
    const bool helper =
        !options.parseHelper.isEmpty() || !options.conversionHelper.isEmpty();
    const bool helpersContained = !helper && options.sceneHost.isEmpty() &&
                                  establishAutomationContainment() &&
                                  helperSandboxAvailable();
#ifndef _WIN32
    if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR)
      throw Error("io_error",
                  "Could not configure worker pipe failure handling.");
#endif
    QFile output;
    if (!output.open(reserveProtocolOutput(), QIODevice::WriteOnly,
                     QFileDevice::AutoCloseHandle))
      throw Error("io_error", "Could not open the worker protocol stream.");
    const QString runtime = createRuntimeDirectory(
        options.workspace, helper || !options.sceneHost.isEmpty());
    // Held until the process ends and left marked afterwards, so a later
    // worker can tell this directory from one that is still in use.
    static OwnershipClaim runtimeClaim(true);
    if (!runtimeClaim.acquire(runtime))
      throw Error("io_error",
                  "Could not claim the private worker runtime directory.");
    if (!helper && options.sceneHost.isEmpty())
      OwnershipClaim::removeAbandoned(options.workspace, {"runtime_*"});
    if (!QDir::setCurrent(runtime))
      throw Error("io_error", "Could not enter the private worker runtime directory.");
    int applicationArgc   = 1;
#ifdef _WIN32
    QCoreApplication::setAttribute(Qt::AA_UseDesktopOpenGL);
#endif
    QApplication application(applicationArgc, argv);
    std::setlocale(LC_NUMERIC, "C");
    QObject mainScope(&application);
    mainScope.setObjectName("mainScope");
    application.setQuitOnLastWindowClosed(false);
    QCoreApplication::setOrganizationName("GroundzeroAutomation");
    QCoreApplication::setApplicationName("GroundzeroAutomationWorker");
#ifdef _WIN32
    // TEnv reads the name through TFilePath, which takes a std::string as
    // UTF-8. QFile::encodeName gives the ANSI code page on Windows, which
    // turns every character outside it into '?'.
    const QByteArray executable =
        QCoreApplication::applicationFilePath().toUtf8();
#else
    const QByteArray executable = QFile::encodeName(QCoreApplication::applicationFilePath());
#endif
    initializeNative(runtime, executable.constData(), options);
    return executeWorker(application, output, options, helpersContained,
                         runtime);
  } catch (const Error& error) {
    std::cerr << "automation-worker: " << error.code.toStdString() << ": "
              << error.message.toStdString() << '\n';
  } catch (const TException& error) {
    std::cerr << "automation-worker: "
              << QString::fromStdWString(error.getMessage()).toStdString()
              << '\n';
  } catch (const std::exception& error) {
    std::cerr << "automation-worker: " << error.what() << '\n';
  }
  return 2;
}

}  // namespace GroundzeroAutomation
