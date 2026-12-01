#include "automation_intake.h"
#include "automation_shared_parse.h"
#include "automation_resources.h"
#include "automation_fx_color.h"
#include "automation_brush_preset.h"
#include "automation_export.h"
#include "automation_helper_launch.h"
#include "automation_media_decode.h"
#include "automation_meta_model.h"
#include "automation_runtime.h"
#include "automation_sandbox.h"
#include "automation_scene_host.h"
#include "librarycommand.h"

#include "tcolorstyles.h"
#include "texception.h"
#include "tlevel.h"
#include "tlevel_io.h"
#include "tpalette.h"
#include "tsimplecolorstyles.h"
#include "toonz/levelset.h"
#include "toonz/poselibrary.h"
#include "toonz/studiopalette.h"
#include "toonz/toonzscene.h"
#include "toonz/txsheet.h"
#include "toonz/txshlevel.h"
#include "toonz/txshleveltypes.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <memory>
#include <thread>
#include <typeinfo>

#ifdef _WIN32
#include <qt_windows.h>
#include <psapi.h>
#elif defined(__APPLE__)
#include <libproc.h>
#include <sys/clonefile.h>
#include <sys/resource.h>
#else
#include <unistd.h>
#endif

#ifndef _WIN32
#include <csignal>
#include <unistd.h>
#endif

namespace GroundzeroAutomation {
namespace {

constexpr int MaxStyles          = 4096;
constexpr int MaxPages           = 128;
constexpr int MaxLevels          = 256;
constexpr int MaxColumns         = 4096;
constexpr int MaxFrames          = 1000000;
constexpr int MaxChildSheets     = 128;
constexpr int MaxPoses           = 1024;
constexpr int MaxPoseEntries     = 4096;
constexpr int MaxThumbnailBytes  = 1024 * 1024;
constexpr int TimeoutExit        = 124;
constexpr int MemoryExit         = 125;
// The last bytes of a helper's standard error the supervisor keeps
// (HelperEnding::stderrTail).
constexpr int StderrTailBytes    = 4096;
// The helper's fatal-signal note on standard error (noteFatalSignal).
constexpr char FatalSignalNote[] = "gz-fatal-signal:";

[[noreturn]] void outOfBounds(const QString& message) {
  throw Error("resource_limit", message);
}

QString extension(const QString& kind) {
  if (kind.startsWith("brush_preset:") || kind.startsWith("brush_preset_edit:"))
    return "txt";
  if (kind == "brush_resource:mypaint") return "myb";
  if (kind == "abr_tips") return "abr";
  if (kind == "studio_palette") return "tpl";
  if (kind == "template") return "tnz";
  if (kind == "project") return "path";
  if (kind == "tzm") return "tzm";
  if (kind == "pli_palette") return "pli";
  return "tposes";
}

QString text(const std::wstring& value) {
  return QString::fromStdWString(value);
}

// Whether a style keeps state beyond its names, flags, color and picked
// position, such as trail or extra settings: the worker cannot rebuild it
// from this summary.
bool hasExtraState(const TColorStyle& style) {
  if (TrailStyles::getMode(&style) != TrailCycle::Mode::Off ||
      TrailStyles::getFrameOffset(&style) != 0 ||
      TrailStyles::getSizeMultiplier(&style) != 1.0)
    return true;
  for (const std::string& name : style.getExtraSettingNames())
    if (!style.getExtraSetting(name).empty()) return true;
  return false;
}

QJsonObject styleSummary(TPalette& palette, int id) {
  TColorStyle* style   = palette.getStyle(id);
  TPalette::Page* page = palette.getStylePage(id);
  const QString origin = text(style->getOriginalName());
  const QString global = text(style->getGlobalName());
  const bool solid     = typeid(*style) == typeid(TSolidColorStyle);
  const TColorStyle::PickedPosition picked = style->getPickedPosition();
  QJsonObject summary{
      {"style_id", id},
      {"name", text(style->getName())},
      {"native_tag", style->getTagId()},
      {"solid", solid},
      {"keyframe_count", palette.getKeyframeCount(id)},
      {"page_index", page ? QJsonValue(page->getIndex()) : QJsonValue()},
      {"global_name", global},
      {"original_name", origin},
      {"edited", style->getIsEditedFlag()},
      {"rebuildable", solid && !hasExtraState(*style)},
      {"flags", double(style->getFlags())},
      {"picked", QJsonArray{picked.pos.x, picked.pos.y, picked.frame}}};
  if (style->hasMainColor()) {
    const TPixel32 color = style->getMainColor();
    summary.insert(
        "color",
        QJsonObject{
            {"r", color.r}, {"g", color.g}, {"b", color.b}, {"a", color.m}});
  }
  return summary;
}

QJsonObject paletteSummary(TPalette* palette);

QJsonObject paletteSummary(const TFilePath& path) {
  std::unique_ptr<TPalette> palette(StudioPalette::load(path));
  if (!palette) throw Error("rejected", "The studio palette cannot be read.");
  return paletteSummary(palette.get());
}

// The palette of a vector PLI level, read by the native level reader.
QJsonObject pliPaletteSummary(const TFilePath& path) {
  TLevelReaderP reader(path);
  if (!reader) throw Error("rejected", "The PLI file cannot be opened.");
  TLevelP level = reader->loadInfo();
  if (!level || !level->getPalette())
    throw Error("rejected", "The PLI file has no palette.");
  return paletteSummary(level->getPalette());
}

QJsonObject paletteSummary(TPalette* palette) {
  if (palette->getStyleCount() > MaxStyles ||
      palette->getPageCount() > MaxPages)
    outOfBounds("The palette exceeds 4096 styles or 128 pages.");
  QJsonArray pages;
  for (int index = 0; index < palette->getPageCount(); ++index) {
    const TPalette::Page* page = palette->getPage(index);
    QJsonArray ids;
    for (int slot = 0; slot < page->getStyleCount(); ++slot)
      ids.append(page->getStyleId(slot));
    pages.append(
        QJsonObject{{"name", text(page->getName())}, {"style_ids", ids}});
  }
  QJsonArray styles;
  for (int id = 0; id < palette->getStyleCount(); ++id)
    styles.append(styleSummary(*palette, id));
  return {{"global_name", text(palette->getGlobalName())},
          {"locked", palette->isLocked()},
          {"cleanup_palette", palette->isCleanupPalette()},
          {"animated", palette->isAnimated()},
          {"color_model", !palette->getRefImgPath().isEmpty()},
          {"pages", pages},
          {"styles", styles}};
}

QString levelFormat(TXshLevel* level) {
  if (!level->getSimpleLevel()) return "unsupported";
  switch (level->getType()) {
  case PLI_XSHLEVEL:
    return "vector";
  case TZP_XSHLEVEL:
    return "toonzRaster";
  case OVL_XSHLEVEL:
    return "rgba8";
  default:
    return "unsupported";
  }
}

QJsonObject templateSummary(Context& context, const TFilePath& path) {
  requireReadableSceneVersion(QString::fromStdWString(path.getWideString()));
  auto scene = std::make_unique<ToonzScene>();
  scene->setProject(context.project());
  scene->loadTnzFile(path);
  scene->getXsheet()->updateFrameCount();
  TLevelSet* set = scene->getLevelSet();
  QJsonArray levels;
  int children = 0, others = 0;
  for (int index = 0; index < set->getLevelCount(); ++index) {
    TXshLevel* level = set->getLevel(index);
    if (level->getChildLevel()) {
      ++children;
      continue;
    }
    const QString reference = text(level->getPath().getWideString());
    if (reference.isEmpty()) {
      ++others;
      continue;
    }
    if (levels.size() == MaxLevels)
      outOfBounds("The template has >256 levels.");
    levels.append(QJsonObject{{"name", text(level->getName())},
                              {"format", levelFormat(level)},
                              {"reference", reference}});
  }
  const int frames  = scene->getFrameCount();
  const int columns = scene->getXsheet()->getColumnCount();
  if (frames > MaxFrames || columns > MaxColumns || children > MaxChildSheets)
    outOfBounds("The template exceeds its frame, column or sheet bounds.");
  return {{"frame_count", frames},
          {"column_count", columns},
          {"child_sheet_count", children},
          {"pathless_levels", others},
          {"unrecognized_scene_data", scene->hasUnrecognizedSceneData()},
          {"levels", levels}};
}

QJsonObject poseSummary(const TFilePath& path, int thumbnail) {
  PoseLibrary poses;
  if (!LibraryCmd::readPoseSet(path, poses))
    throw Error("rejected", "The pose set cannot be read.");
  if (poses.getPoseCount() > MaxPoses)
    outOfBounds("The pose set has more than 1024 poses.");
  QJsonArray rows;
  for (int index = 0; index < poses.getPoseCount(); ++index) {
    const PoseLibrary::Pose& pose = poses.getPose(index);
    if (int(pose.m_entries.size()) > MaxPoseEntries || pose.m_name.size() > 256)
      outOfBounds("A pose exceeds 4096 entries or a 256-character name.");
    rows.append(QJsonObject{{"name", pose.m_name},
                            {"entry_count", int(pose.m_entries.size())},
                            {"has_thumbnail", !pose.m_thumbnail.isEmpty()}});
  }
  QJsonObject summary{{"has_base", !poses.getBase().empty()}, {"poses", rows}};
  if (thumbnail >= 0 && thumbnail < poses.getPoseCount()) {
    const QByteArray& bytes = poses.getPose(thumbnail).m_thumbnail;
    if (bytes.size() > MaxThumbnailBytes)
      outOfBounds("The pose thumbnail exceeds 1 MiB.");
    if (!bytes.isEmpty())
      summary.insert("thumbnail", QString::fromLatin1(bytes.toBase64()));
  }
  return summary;
}

// Every entry of a pose set, for library.pose_set.load: the base and each
// pose's entries as {object, channel, value}, at most 65,536 in all; the
// thumbnails are only counted (worker poses carry none, RA-13).
QJsonArray poseEntries(const std::vector<PoseLibrary::Entry>& entries) {
  QJsonArray rows;
  for (const PoseLibrary::Entry& entry : entries)
    rows.append(QJsonObject{
        {"object", QString::fromStdString(entry.m_objectId.toString())},
        {"channel", QString::fromStdString(entry.m_channel).left(256)},
        {"value", std::isfinite(entry.m_value) ? QJsonValue(entry.m_value)
                                               : QJsonValue()}});
  return rows;
}

QJsonObject poseSetEntries(const TFilePath& path) {
  PoseLibrary poses;
  if (!LibraryCmd::readPoseSet(path, poses))
    throw Error("rejected", "The pose set cannot be read.");
  if (poses.getPoseCount() > MaxPoses)
    outOfBounds("The pose set has more than 1024 poses.");
  std::size_t total = poses.getBase().size();
  QJsonArray rows;
  for (int index = 0; index < poses.getPoseCount(); ++index) {
    const PoseLibrary::Pose& pose = poses.getPose(index);
    total += pose.m_entries.size();
    if (total > 65536 || pose.m_name.size() > 256)
      outOfBounds(
          "The pose set exceeds 65,536 entries or a 256-character "
          "name.");
    rows.append(QJsonObject{{"name", pose.m_name},
                            {"has_thumbnail", !pose.m_thumbnail.isEmpty()},
                            {"entries", poseEntries(pose.m_entries)}});
  }
  return {{"base", poseEntries(poses.getBase())}, {"poses", rows}};
}

// The worker passes the real project file's path, not a copy: relative
// project folders resolve against the folder that holds it.
QJsonObject projectSummary(const TFilePath& input) {
  QFile file(input.getQString());
  if (!file.open(QIODevice::ReadOnly))
    throw Error("rejected", "The project path cannot be read.");
  return nativeProjectSummary(QString::fromUtf8(file.read(8192)));
}

// A .tzm file the worker did not write, checked before any native load.
QJsonObject metaFileSummary(const TFilePath& input) {
  QFile file(input.getQString());
  if (!file.open(QIODevice::ReadOnly))
    throw Error("rejected", "The .tzm file cannot be read.");
  return Meta::tzmSummary(file.read(Meta::MaxFileBytes + 1));
}

QJsonObject summarize(Context& context, const QString& kind) {
  if (kind.startsWith("image_decode:"))
    return intakeDecodeSummary(context, kind.mid(13));
  if (kind == "psd_layers") return intakePsdLayersSummary(context);
  if (kind.startsWith("brush_preset:"))
    return brushPresetSummary(context, kind.mid(13));
  if (kind.startsWith("brush_preset_edit:"))
    return brushPresetEdit(context, kind.mid(18));
  if (kind == "brush_resource:mypaint") return brushResourceSummary(context);
  if (kind == "abr_tips") return abrTipsSummary(context);
  if (kind == "lut") return resourceHelperSummary(context, kind);
  if (kind == "exr") return resourceHelperSummary(context, kind);
  if (kind == "image") return resourceHelperSummary(context, kind);
  if (kind == "particle_cache") return resourceHelperSummary(context, kind);
  if (kind.startsWith("color_stats:")) return colorStatsSummary(context, kind);
  static const QRegularExpression shape(QRegularExpression::anchoredPattern(
      "(studio_palette|pli_palette|template|project|tzm|pose_set|"
      "pose_set_entries|"
      "pose_thumbnail:([0-9]{1,4}))"));
  const auto match = shape.match(kind);
  if (!match.hasMatch()) throw Error("rejected", "Unknown parse kind.");
  const TFilePath path(QDir(context.workspace())
                           .filePath("input." + extension(kind))
                           .toStdWString());
  if (kind == "studio_palette") return paletteSummary(path);
  if (kind == "pli_palette") return pliPaletteSummary(path);
  if (kind == "template") return templateSummary(context, path);
  if (kind == "project") return projectSummary(path);
  if (kind == "tzm") return metaFileSummary(path);
  if (kind == "pose_set_entries") return poseSetEntries(path);
  const int thumbnail =
      match.captured(2).isEmpty() ? -1 : match.captured(2).toInt();
  return poseSummary(path, thumbnail);
}

// A file of a version this build does not read is refused with the typed
// cause and the versions it names; the worker passes these on.
bool versionRefusal(const QJsonObject& details) {
  const QString cause = details.value("cause").toString();
  return cause == "newer_version" || cause == "unknown_version";
}

QJsonObject rejectedReply(const Error& error) {
  QJsonObject reply{
      {"status", error.code == "resource_limit" ? "limit" : "rejected"},
      {"message", error.message.left(512)}};
  if (versionRefusal(error.details)) reply.insert("refusal", error.details);
  return reply;
}

QJsonObject parsedReply(const std::function<QJsonObject()>& summary) {
  try {
    return {{"status", "parsed"}, {"summary", summary()}};
  } catch (const Error& error) {
    return rejectedReply(error);
  } catch (const TException& error) {
    return {{"status", "rejected"},
            {"message", text(error.getMessage()).left(512)}};
  } catch (const std::exception& error) {
    return {{"status", "rejected"},
            {"message", QString::fromUtf8(error.what()).left(512)}};
  } catch (...) {
    return {{"status", "rejected"}, {"message", "Unrecognized native error."}};
  }
}

QJsonObject helperReply(Context& context, const QString& kind) {
  return parsedReply([&] { return summarize(context, kind); });
}

int helperDeadlineMs(const QString& kind) {
  if (kind == "lottie_export") return LottieExportDeadlineMs;
  if (kind == MediaFullParseKind) return MediaFullDeadlineMs;
  return kind == "gl_probe" ? GraphicsProbeDeadlineMs : SharedParseDeadlineMs;
}

qint64 helperMemoryBytes(const QString& kind) {
  return kind == "lottie_export" ? LottieExportMemoryBytes
                                 : SharedParseMemoryBytes;
}

void startSelfWatchdog(int deadlineMs, qint64 memoryBytes) {
  const qint64 process = QCoreApplication::applicationPid();
  std::thread([process, deadlineMs, memoryBytes] {
    const auto start = std::chrono::steady_clock::now();
    for (;;) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      if (std::chrono::steady_clock::now() - start >
          std::chrono::milliseconds(deadlineMs + 5000))
        std::_Exit(TimeoutExit);
      if (processMemoryBytes(process) > memoryBytes) std::_Exit(MemoryExit);
    }
  }).detach();
}

#ifndef _WIN32
// Async-signal-safe: one line on standard error, then the default action, so
// the supervisor learns which signal ended the helper (QProcess reports only
// that it crashed).
void noteFatalSignal(int number) {
  const char digits[] = {char('0' + (number / 10) % 10), char('0' + number % 10),
                         '\n'};
  ssize_t written = write(STDERR_FILENO, FatalSignalNote,
                          sizeof(FatalSignalNote) - 1);
  written += write(STDERR_FILENO, digits, sizeof(digits));
  static_cast<void>(written);
  std::signal(number, SIG_DFL);
  std::raise(number);
}
#endif

#ifdef _WIN32
// The note's prefix, as FatalSignalNote is for a POSIX signal.
constexpr char FatalExceptionNote[] = "gz-fatal-exception:";

// Append `text` to the note, always leaving room for its final newline.
void appendNote(char* line, size_t capacity, size_t& used, const char* text) {
  while (*text && used + 1 < capacity) line[used++] = *text++;
}

void appendHex(char* line, size_t capacity, size_t& used,
               unsigned long long value, int digits) {
  char text[2 + 16 + 1] = {'0', 'x'};
  for (int index = 0; index < digits; ++index)
    text[2 + index] =
        "0123456789ABCDEF"[(value >> (4 * (digits - 1 - index))) & 0xF];
  text[2 + digits] = '\0';
  appendNote(line, capacity, used, text);
}

// One line on standard error for an exception nothing handled: its code, the
// file name of the module that faulted and the offset in it, and for an
// access violation the address it touched, so a helper that "crashed" with
// 0xC0000005 says where. Static buffers and no allocation, for a process
// whose heap may be what broke; only the first exception is noted. The
// search goes on, so Windows Error Reporting still writes its dump.
LONG WINAPI noteUnhandledException(EXCEPTION_POINTERS* pointers) {
  static volatile LONG noted = 0;
  if (InterlockedExchange(&noted, 1) != 0 || !pointers ||
      !pointers->ExceptionRecord)
    return EXCEPTION_CONTINUE_SEARCH;
  const EXCEPTION_RECORD& record = *pointers->ExceptionRecord;
  static char line[768];
  static wchar_t path[MAX_PATH];
  const size_t capacity = sizeof(line);
  size_t used           = 0;
  appendNote(line, capacity, used, FatalExceptionNote);
  appendNote(line, capacity, used, " code=");
  appendHex(line, capacity, used, record.ExceptionCode, 8);
  const ULONG_PTR address = ULONG_PTR(record.ExceptionAddress);
  HMODULE module          = nullptr;
  if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCWSTR>(record.ExceptionAddress),
                         &module) &&
      module) {
    const DWORD length = GetModuleFileNameW(module, path, MAX_PATH);
    // The file name alone: the folder can name the machine's user.
    DWORD start = length;
    while (start > 0 && path[start - 1] != L'\\' && path[start - 1] != L'/')
      --start;
    appendNote(line, capacity, used, " module=");
    for (DWORD index = start; index < length && used + 1 < capacity; ++index)
      line[used++] = path[index] >= 0x20 && path[index] < 0x7F
                         ? char(path[index])
                         : '?';
    appendNote(line, capacity, used, " offset=");
    appendHex(line, capacity, used, address - ULONG_PTR(module), 8);
  } else {
    appendNote(line, capacity, used, " module=? address=");
    appendHex(line, capacity, used, address, 16);
  }
  if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
      record.NumberParameters >= 2) {
    const ULONG_PTR kind = record.ExceptionInformation[0];
    appendNote(line, capacity, used,
               kind == 0 ? " read=" : kind == 8 ? " execute=" : " write=");
    appendHex(line, capacity, used, record.ExceptionInformation[1], 16);
  }
  line[used++] = '\n';
  DWORD written = 0;
  WriteFile(GetStdHandle(STD_ERROR_HANDLE), line, DWORD(used), &written,
            nullptr);
  return EXCEPTION_CONTINUE_SEARCH;
}
#endif

void installFatalSignalNote() {
#ifndef _WIN32
  for (const int number : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP})
    std::signal(number, noteFatalSignal);
#endif
  installFatalExceptionNote();
}

struct HelperRun final {
  QByteArray output;
  QString cause;
  qint64 elapsedMs = 0;
  HelperEnding ending;
};

QString processErrorName(const QProcess& helper) {
  switch (helper.error()) {
  case QProcess::FailedToStart: return "failed_to_start";
  case QProcess::Crashed: return "crashed";
  case QProcess::Timedout: return "timed_out";
  case QProcess::WriteError: return "write_error";
  case QProcess::ReadError: return "read_error";
  case QProcess::UnknownError: return {};
  }
  return {};
}

int noteSignal(const QByteArray& standardError) {
  const int at = standardError.lastIndexOf(FatalSignalNote);
  if (at < 0) return 0;
  const int begin = at + int(sizeof(FatalSignalNote)) - 1;
  const int end   = standardError.indexOf('\n', begin);
  return end < 0 ? 0 : standardError.mid(begin, end - begin).toInt();
}

// The last StderrTailBytes bytes, kept while the helper runs so a chatty
// helper cannot grow the supervisor's buffer.
void keepTail(QByteArray& tail, const QByteArray& more) {
  tail += more;
  if (tail.size() > 4 * StderrTailBytes)
    tail = tail.right(2 * StderrTailBytes);
}

QString exitCause(const QProcess& helper) {
  if (helper.exitStatus() == QProcess::CrashExit) return "crashed";
  if (helper.exitCode() == TimeoutExit) return "timeout";
  if (helper.exitCode() == MemoryExit) return "memory";
  if (isSandboxExit(helper.exitCode())) return SandboxFailedCause;
  return helper.exitCode() == 0 ? QString() : QString("crashed");
}

QString breach(const QProcess& helper, const QElapsedTimer& timer,
               qint64 output, const HelperPolicy& policy,
               qint64* peakMemory = nullptr) {
  if (output > policy.outputBytes) return "crashed";
  if (timer.elapsed() > policy.deadlineMs) return "timeout";
  const qint64 memory = processMemoryBytes(helper.processId());
  if (peakMemory && memory > *peakMemory) *peakMemory = memory;
  if (memory > policy.memoryBytes) return "memory";
  return {};
}

// The last StderrTailBytes of standard error as text: decoded as UTF-8 from
// the first whole character (what does not decode is replaced), with every
// control character but newline and tab left out.
QString stderrText(const QByteArray& standardError) {
  QByteArray tail = standardError.right(StderrTailBytes);
  int start       = 0;
  while (start < tail.size() && start < 4 &&
         (static_cast<unsigned char>(tail.at(start)) & 0xC0) == 0x80)
    ++start;
  const QString decoded = QString::fromUtf8(tail.constData() + start,
                                            tail.size() - start);
  QString text;
  text.reserve(decoded.size());
  for (const QChar character : decoded)
    if (character == '\n' || character == '\t' ||
        (character.category() != QChar::Other_Control &&
         character.category() != QChar::Other_Format))
      text.append(character);
  return text.left(StderrTailBytes);
}

// How a helper that ended by itself ended (HelperEnding::how).
QString endedHow(const QProcess& helper) {
  if (helper.error() == QProcess::FailedToStart) return "failed_to_start";
  if (helper.exitStatus() == QProcess::CrashExit) return "crashed";
  if (helper.exitCode() == 0) return "exited";
  return isSandboxExit(helper.exitCode()) ? "sandbox_failed" : "exit_status";
}

// Fill the ending of a helper that has stopped.
void recordEnding(HelperEnding& ending, const QProcess& helper,
                  const QElapsedTimer& timer, const QByteArray& standardError,
                  const QString& how) {
  const bool exited =
      how == "exited" || how == "exit_status" || how == "sandbox_failed";
  ending.how          = how;
  ending.exitCode     = exited ? helper.exitCode() : -1;
  ending.signal       = noteSignal(standardError);
  ending.processError = processErrorName(helper);
  ending.processErrorText =
      ending.processError.isEmpty() ? QString()
                                    : helper.errorString().left(256);
  ending.elapsedMs  = timer.elapsed();
  ending.stderrTail = stderrText(standardError);
#ifdef _WIN32
  // A crash on Windows leaves no signal: the process ends with the status
  // that stopped it (0xC0000005 an access violation, 0xC0000135 a missing
  // DLL, 0xC0000142 a DLL that failed to initialize), the only account of
  // why. It is kept as the unsigned number, as is any other exit code.
  if (exited || how == "crashed")
    ending.exitCode = qint64(quint32(helper.exitCode()));
#endif
}

HelperRun superviseHelper(QProcess& helper, const HelperLaunch& launch) {
  QElapsedTimer timer;
  timer.start();
  const HelperPolicy& policy = startHelper(helper, launch);
  HelperRun run;
  QByteArray standardError;
  if (!helper.waitForStarted(policy.deadlineMs)) {
    run.cause     = "crashed";
    run.elapsedMs = timer.elapsed();
    recordEnding(run.ending, helper, timer, standardError,
                 helper.error() == QProcess::FailedToStart ? "failed_to_start"
                                                           : "start_timeout");
    return run;
  }
  run.ending.startMs = timer.elapsed();
  qint64 peakMemory  = -1;
  while (helper.state() != QProcess::NotRunning) {
    helper.waitForFinished(20);
    run.output += helper.readAllStandardOutput();
    keepTail(standardError, helper.readAllStandardError());
    run.cause = breach(helper, timer, run.output.size(), policy, &peakMemory);
    if (run.cause.isEmpty()) continue;
    helper.kill();
    helper.waitForFinished(3000);
    keepTail(standardError, helper.readAllStandardError());
    run.elapsedMs = timer.elapsed();
    recordEnding(run.ending, helper, timer, standardError,
                 "killed_by_worker");
    run.ending.peakMemoryBytes = peakMemory;
    return run;
  }
  run.output += helper.readAllStandardOutput();
  keepTail(standardError, helper.readAllStandardError());
  run.cause     = exitCause(helper);
  run.elapsedMs = timer.elapsed();
  recordEnding(run.ending, helper, timer, standardError, endedHow(helper));
  run.ending.peakMemoryBytes = peakMemory;
  return run;
}

// The start of this executable in helper mode `kind` in `directory`.
HelperLaunch helperLaunch(const Context& context, const QString& directory,
                          const QString& kind) {
  HelperLaunch launch;
  launch.kind = kind == "gl_probe"
                    ? HelperKinds::GraphicsProbe
                    : kind == MediaFullParseKind
                          ? HelperKinds::MediaDecodeFull
                          : kind == "lottie_export" ? HelperKinds::LottieExport
                                                    : HelperKinds::ParseHelper;
  launch.stagingDirectory = directory;
  // A helper's standard error says why it ended (a loader or Qt message, a
  // start-up refusal, the fatal signal or exception note), which a bare
  // "crashed" cannot; its supervisor keeps the tail.
  launch.standardError    = true;
  launch.arguments        = QStringList{"--automation-worker", "--workspace",
                                        directory, "--parse-helper", kind};
#ifdef BUILD_UI_PORT_TESTS
  if (!context.childFault.isEmpty())
    launch.arguments << "--test-child-fault" << context.childFault;
#else
  Q_UNUSED(context);
#endif
  return launch;
}

QString causeText(const QString& cause) {
  if (cause == "timeout") return "did not finish within 10 seconds";
  if (cause == "memory") return "exceeded its 1 GiB memory bound";
  if (cause == SandboxFailedCause) return "could not start under its sandbox";
  return "terminated abnormally";
}

// What the worker takes of a helper's version refusal: the cause and the
// versions, each bounded, and nothing else the helper wrote.
QJsonObject refusalDetails(const QJsonObject& refusal) {
  QJsonObject details;
  for (const char* key : {"cause", "scene_version", "project_version",
                          "supported_version"}) {
    const QJsonValue value = refusal.value(key);
    if (value.isString()) details.insert(key, value.toString().left(64));
  }
  return details;
}

// The details of a helper that did not answer: the cause and, for a helper
// process, how it ended (HelperEnding::toJson).
QJsonObject failureDetails(const HelperRun& run, const QString& cause) {
  QJsonObject details{{"cause", cause}};
  if (!run.ending.how.isEmpty()) details.insert("ending", run.ending.toJson());
  return details;
}

QJsonObject interpret(const HelperRun& run, const QString& failureCode) {
  if (!run.cause.isEmpty())
    throw Error(failureCode,
                "The native parser " + causeText(run.cause) +
                    "; the worker discarded its private copy.",
                failureDetails(run, run.cause));
  QJsonParseError parse;
  const QJsonDocument reply = QJsonDocument::fromJson(run.output, &parse);
  const QJsonObject object  = reply.object();
  const QString status      = object.value("status").toString();
  if (parse.error != QJsonParseError::NoError || !reply.isObject())
    throw Error(failureCode, "The parse helper returned no summary.",
                failureDetails(run, "crashed"));
  if (status == "parsed" && object.value("summary").isObject())
    return object.value("summary").toObject();
  const QString message = object.value("message").toString().left(256);
  const QJsonObject refusal = refusalDetails(object.value("refusal").toObject());
  if (versionRefusal(refusal)) throw Error(failureCode, message, refusal);
  if (status == "limit")
    throw Error(
        failureCode == "unsupported_palette" ? failureCode : "resource_limit",
        "The file is outside the admitted bounds: " + message,
        {{"cause", "out_of_bounds"}});
  throw Error(failureCode, "The native parser rejected the file.",
              {{"cause", "rejected"}, {"native_message", message}});
}

// A copy of a file or a folder tree of regular files, cloned where the
// volume can; links and other entries are not copied.
bool copyEntryTree(const QString& from, const QString& to) {
  const QFileInfo source(from);
  if (source.isSymLink()) return false;
  if (source.isFile()) {
#ifdef __APPLE__
    if (clonefile(QFile::encodeName(from).constData(),
                  QFile::encodeName(to).constData(), CLONE_NOFOLLOW) == 0)
      return true;
#endif
    return QFile::copy(from, to);
  }
  if (!source.isDir() || !QDir().mkdir(to)) return false;
  for (const QFileInfo& child :
       QDir(from).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot |
                                QDir::Hidden | QDir::System))
    if (!copyEntryTree(child.filePath(), QDir(to).filePath(child.fileName())))
      return false;
  return true;
}

}  // namespace

ParseHelperRun::ParseHelperRun(Context& context, const QString& directory,
                               const QString& kind)
    : m_process(std::make_unique<QProcess>()) {
  m_timer.start();
  // The process is this run's own, so the connection ends with the run.
  QObject::connect(m_process.get(), &QProcess::started,
                   [this] { m_ending.startMs = m_timer.elapsed(); });
  m_policy  = &startHelper(*m_process, helperLaunch(context, directory, kind));
  m_running = true;
}

ParseHelperRun::~ParseHelperRun() { kill(); }

bool ParseHelperRun::poll() {
  if (!m_running) return false;
  const QByteArray chunk = m_process->readAllStandardOutput();
  m_read += chunk.size();
  m_output += chunk;
  keepTail(m_stderr, m_process->readAllStandardError());
  if (m_process->state() == QProcess::NotRunning) {
    m_process->waitForFinished(0);
    m_output += m_process->readAllStandardOutput();
    keepTail(m_stderr, m_process->readAllStandardError());
    m_cause   = m_process->error() == QProcess::FailedToStart
                    ? QString("crashed")
                    : exitCause(*m_process);
    m_running = false;
    recordEnding(m_ending, *m_process, m_timer, m_stderr,
                 endedHow(*m_process));
    m_ending.peakMemoryBytes = m_peakMemory;
    return false;
  }
  const QString cause =
      breach(*m_process, m_timer, m_read, *m_policy, &m_peakMemory);
  if (cause.isEmpty()) return true;
  kill();
  m_cause = cause;
  return false;
}

QList<QByteArray> ParseHelperRun::takeLines() {
  QList<QByteArray> lines;
  for (int end = m_output.indexOf('\n'); end >= 0;
       end     = m_output.indexOf('\n')) {
    lines.append(m_output.left(end));
    m_output.remove(0, end + 1);
  }
  return lines;
}

void ParseHelperRun::kill() {
  if (!m_running) return;
  m_running = false;
  m_cause   = "crashed";
  m_process->kill();
  m_process->waitForFinished(3000);
  keepTail(m_stderr, m_process->readAllStandardError());
  recordEnding(m_ending, *m_process, m_timer, m_stderr, "killed_by_worker");
  m_ending.peakMemoryBytes = m_peakMemory;
}

QJsonObject parseSharedFile(Context& context, const QString& kind,
                            const QByteArray& bytes,
                            const QString& failureCode) {
  if (context.runtimeDirectory.isEmpty())
    throw Error("io_error", "The worker has no private runtime directory.");
  QTemporaryDir directory(
      QDir(context.runtimeDirectory).filePath("shared-parse-XXXXXX"));
  QFile copy(QDir(directory.path()).filePath("input." + extension(kind)));
  if (!directory.isValid() || !copy.open(QIODevice::WriteOnly) ||
      copy.write(bytes) != bytes.size() || !copy.flush())
    throw Error("io_error", "Cannot write the private parse copy.");
  copy.close();
  HelperLaunch launch = helperLaunch(context, directory.path(), kind);
  // The helper reads the project file where it lies (the copy holds its path),
  // so the folders it names resolve against the folder that holds it. The
  // native loader also lists that folder for the project file's versions;
  // naming the folder allows its listing, not the files in it.
  if (kind == "project") {
    const QString file = QString::fromUtf8(bytes);
    launch.readPaths   = QStringList{file, QFileInfo(file).absolutePath()};
  }
  QProcess helper;
  return interpret(superviseHelper(helper, launch), failureCode);
}

// A contained process cannot start another contained helper (the system
// refuses the second profile), so the scene host, itself bounded and ended on
// a failure, parses the resource copy in process and answers as the helper
// would.
QJsonObject parseResourceInProcess(const QString& directory,
                                   const QString& kind) {
  HelperRun run;
  run.output = QJsonDocument(parsedReply([&] {
                 const QFileInfoList entries =
                     QDir(QDir(directory).filePath("input"))
                         .entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot |
                                        QDir::Hidden | QDir::System);
                 if (entries.size() != 1)
                   throw Error("rejected", "The parse copy is incomplete.");
                 return resourceSummaryOf(entries.first(), kind);
               })).toJson(QJsonDocument::Compact);
  return interpret(run, "invalid_asset");
}

QJsonObject parseHelperInputs(Context& context, const QString& kind,
                              const QList<QPair<QString, QString>>& inputs) {
  if (context.runtimeDirectory.isEmpty())
    throw Error("io_error", "The worker has no private runtime directory.");
  QTemporaryDir directory(
      QDir(context.runtimeDirectory).filePath("resource-parse-XXXXXX"));
  const QString input = QDir(directory.path()).filePath("input");
  bool copied         = directory.isValid() && QDir().mkpath(input);
  for (const auto& item : inputs)
    copied =
        copied && copyEntryTree(item.second, QDir(input).filePath(item.first));
  if (!copied) throw Error("io_error", "Cannot write the private parse copy.");
  static const QStringList resourceKinds{"lut", "exr", "image", "particle_cache"};
  if (!context.sceneHostDocument.isEmpty() && resourceKinds.contains(kind))
    return parseResourceInProcess(directory.path(), kind);
  QProcess helper;
  return interpret(
      superviseHelper(helper, helperLaunch(context, directory.path(), kind)),
      "invalid_asset");
}

QJsonObject parseResourceEntry(Context& context, const QString& kind,
                               const QString& entry) {
  return parseHelperInputs(context, kind,
                           {{QFileInfo(entry).fileName(), entry}});
}

HelperProbeRun runProbeHelper(Context& context, const QString& kind) {
  if (context.runtimeDirectory.isEmpty())
    throw Error("io_error", "The worker has no private runtime directory.");
  QTemporaryDir directory(
      QDir(context.runtimeDirectory).filePath("probe-XXXXXX"));
  if (!directory.isValid())
    throw Error("io_error", "Cannot create the private probe directory.");
  QProcess helper;
  const HelperRun run =
      superviseHelper(helper, helperLaunch(context, directory.path(), kind));
  HelperProbeRun result;
  result.cause              = run.cause;
  result.elapsedMs          = run.elapsedMs;
  result.ending             = run.ending;
  const QJsonDocument reply = QJsonDocument::fromJson(run.output);
  if (run.cause.isEmpty() && !reply.isObject()) {
    result.cause      = "crashed";
    result.ending.how = "no_reply";
  }
  if (reply.isObject()) result.reply = reply.object();
  return result;
}

QJsonObject HelperEnding::toJson() const {
  const auto optionalNumber = [](qint64 value) {
    return value < 0 ? QJsonValue(QJsonValue::Null) : QJsonValue(double(value));
  };
  const auto optionalText = [](const QString& value) {
    return value.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(value);
  };
  // The exit code in hex as well: a Windows status (3221225477) is read as
  // 0xC0000005.
  const QString hex =
      exitCode < 0 ? QString()
                   : "0x" + QString::number(quint32(exitCode), 16)
                                .toUpper()
                                .rightJustified(8, '0');
  return {{"how", how},
          {"exit_code", exitCode < 0 ? QJsonValue(QJsonValue::Null)
                                     : QJsonValue(exitCode)},
          {"exit_code_hex", optionalText(hex)},
          {"signal", signal <= 0 ? QJsonValue(QJsonValue::Null)
                                 : QJsonValue(signal)},
          {"process_error", optionalText(processError)},
          {"process_error_text", optionalText(processErrorText.left(256))},
          {"start_ms", optionalNumber(startMs)},
          {"elapsed_ms", double(elapsedMs)},
          {"peak_memory_bytes", optionalNumber(peakMemoryBytes)},
          {"stderr_tail", stderrTail.left(StderrTailBytes)}};
}

void keepHelperStderr(QByteArray& tail, const QByteArray& more) {
  keepTail(tail, more);
}

void recordHelperEnding(HelperEnding& ending, const QProcess& helper,
                        const QElapsedTimer& timer,
                        const QByteArray& standardError, const QString& how) {
  recordEnding(ending, helper, timer, standardError,
               how.isEmpty() ? endedHow(helper) : how);
}

void installFatalExceptionNote() {
#ifdef _WIN32
  SetUnhandledExceptionFilter(noteUnhandledException);
#endif
}

int runSharedParseHelper(Context& context, const QString& kind, QFile& output) {
  installFatalSignalNote();
  startSelfWatchdog(helperDeadlineMs(kind), helperMemoryBytes(kind));
#ifdef BUILD_UI_PORT_TESTS
  injectChildFault(context.childFault);
#endif
  if (kind == "media") return runMediaDecodeHelper(context, output);
  if (kind == "lottie_export") return runLottieExportHelper(context, output);
  if (kind == MediaFullParseKind)
    return runMediaDecodeFullHelper(context, output);
#ifdef BUILD_UI_PORT_TESTS
  if (kind == "sandbox_probe") return runSandboxProbeHelper(output);
#endif
  const QJsonObject reply =
      kind == "gl_probe" ? graphicsProbeReply() : helperReply(context, kind);
  const QByteArray line =
      QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n';
  if (output.write(line) != line.size() || !output.flush()) return 2;
  return 0;
}

qint64 processMemoryBytes(qint64 processId) {
#ifdef _WIN32
  // A process reads its own counters through the handle it always has; a
  // contained one may not be let to open itself by id.
  const bool own = DWORD(processId) == GetCurrentProcessId();
  const HANDLE process =
      own ? GetCurrentProcess()
          : OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ,
                        FALSE, DWORD(processId));
  if (!process) return -1;
  PROCESS_MEMORY_COUNTERS_EX counters{};
  const BOOL read = K32GetProcessMemoryInfo(
      process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
      sizeof(counters));
  if (!own) CloseHandle(process);
  return read ? qint64(counters.PrivateUsage) : -1;
#elif defined(__APPLE__)
  rusage_info_v2 usage{};
  if (proc_pid_rusage(int(processId), RUSAGE_INFO_V2,
                      reinterpret_cast<rusage_info_t*>(&usage)) != 0)
    return -1;
  return qint64(usage.ri_phys_footprint);
#else
  QFile statm(QString("/proc/%1/statm").arg(processId));
  if (!statm.open(QIODevice::ReadOnly)) return -1;
  const QList<QByteArray> fields = statm.readAll().split(' ');
  bool valid                     = false;
  const qint64 pages = fields.size() > 1 ? fields[1].toLongLong(&valid) : 0;
  return valid ? pages * sysconf(_SC_PAGESIZE) : -1;
#endif
}

}  // namespace GroundzeroAutomation
