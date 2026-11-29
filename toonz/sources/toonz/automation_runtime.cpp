#include "automation_runtime.h"
#include "automation_helper_launch.h"
#include "automation_jobs.h"
#include "automation_plastic.h"
#include "automation_sandbox.h"
#include "automation_shared_parse.h"

#include "tenv.h"
#include "tiio.h"
#include "tlevel_io.h"
#include "tofflinegl.h"
#include "tpalette.h"
#include "tsound_io.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "tvectorrenderdata.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QOpenGLFunctions>
#include <QProcess>
#include <QRegularExpression>
#include <QStorageInfo>
#include <QSysInfo>
#include <QThread>

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif
#ifdef __APPLE__
#include <sys/sysctl.h>
#endif

namespace GroundzeroAutomation {
namespace {

constexpr qint64 ResponseBytes     = 256 * 1024;
constexpr int MaxNativeFormats     = 128;
constexpr int MaxSoundFormats      = 64;
constexpr int MaxLibraryVersions   = 16;
constexpr int GraphicsProbeSize    = 16;
constexpr int MaxGraphicsElapsedMs = GraphicsProbeDeadlineMs;
// A helper that ended in a crash is run once more before the worker caches
// "crashed" for its life (a transient end must not disable rendering).
constexpr int MaxGraphicsProbeRuns = 2;
const QStringList GraphicsResults{
    "context_ready", "no_context", "no_framebuffer", "readback_mismatch",
    "crashed",       "timeout",    "memory",         "disk_full",
    "sandbox_failed"};
// Below this much free space on the runtime volume a helper that died is
// taken to have died for want of disk: it builds a private runtime folder
// (settings, string table, caches) before it reaches OpenGL.
constexpr qint64 ProbeHelperFreeBytes = 64 * 1024 * 1024;

QJsonValue optionalBool(const std::optional<bool>& value) {
  return value ? QJsonValue(*value) : QJsonValue(QJsonValue::Null);
}

QJsonValue optionalText(const QString& value) {
  return value.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(value);
}

RuntimeState& runtimeState(Context& context) {
  if (!context.runtimeState)
    context.runtimeState = std::make_shared<RuntimeState>();
  return *context.runtimeState;
}

QString executableName(const QString& name) {
#ifdef _WIN32
  return name + ".exe";
#else
  return name;
#endif
}

}  // namespace

bool CapabilityState::usable() const {
  return compiled && installed.value_or(true) && configured.value_or(true) &&
         loaded.value_or(true) &&
         (verified == "passed" || verified == "not_applicable");
}

QJsonObject CapabilityState::toJson() const {
  QJsonArray codes;
  for (const QString& reason : reasons.mid(0, 16)) codes.append(reason);
  return {{"compiled", compiled},
          {"installed", optionalBool(installed)},
          {"configured", optionalBool(configured)},
          {"loaded", optionalBool(loaded)},
          {"verified", verified},
          {"usable", usable()},
          {"activation", QJsonObject{{"kind", activationKind},
                                     {"name", optionalText(activationName)}}},
          {"reasons", codes}};
}

QJsonObject GraphicsProbe::toJson() const {
  return {{"result", result},
          {"vendor", vendor.left(256)},
          {"renderer", renderer.left(256)},
          {"version", version.left(256)},
          {"renderer_class", classifyRenderer(vendor, renderer)},
          {"elapsed_ms",
           double(std::clamp<qint64>(elapsedMs, 0, MaxGraphicsElapsedMs))},
          {"endings", endings}};
}

QJsonObject InWorkerGraphicsCheck::toJson() const {
  return {{"status", status},
          {"reason", optionalText(reason)},
          {"elapsed_ms",
           double(std::clamp<qint64>(elapsedMs, 0, MaxGraphicsElapsedMs))}};
}

QJsonObject MediaFile::toJson() const {
  return {{"file", file},
          {"size_bytes", double(size)},
          {"sha256", sha256},
          {"version_line", versionLine.left(256)},
          {"library_versions", libraries}};
}

VersionReport parseVersionOutput(const QByteArray& output) {
  static const QRegularExpression library(
      "^\\s*(lib[a-z0-9_]{1,29})\\s+([0-9]+)\\.\\s*([0-9]+)\\.\\s*([0-9]+)");
  VersionReport report;
  const QStringList lines = QString::fromUtf8(output).split('\n');
  if (!lines.isEmpty()) report.line = lines.first().trimmed().left(256);
  for (const QString& line : lines) {
    const auto match = library.match(line);
    if (!match.hasMatch() || report.libraries.size() >= MaxLibraryVersions)
      continue;
    report.libraries.append(
        QJsonObject{{"name", match.captured(1)},
                    {"version", match.captured(2) + "." + match.captured(3) +
                                    "." + match.captured(4)}});
  }
  return report;
}

QString parseMuxerDefaultVideoCodec(const QByteArray& output) {
  static const QRegularExpression codec(
      "^\\s*Default video codec:\\s*([A-Za-z0-9_]{1,32})\\.?\\s*$",
      QRegularExpression::MultilineOption);
  const auto match = codec.match(QString::fromUtf8(output));
  return match.hasMatch() ? match.captured(1) : QString();
}

QString parseMuxerDefaultAudioCodec(const QByteArray& output) {
  static const QRegularExpression codec(
      "^\\s*Default audio codec:\\s*([A-Za-z0-9_]{1,32})\\.?\\s*$",
      QRegularExpression::MultilineOption);
  const auto match = codec.match(QString::fromUtf8(output));
  return match.hasMatch() ? match.captured(1) : QString();
}

namespace {

// The first encoder row of `-encoders` that `row` matches, is not
// experimental and encodes `codec`.
QString firstEncoder(const QByteArray& output, const QString& codec,
                     const QRegularExpression& row) {
  static const QRegularExpression named(
      "\\(codec ([A-Za-z0-9_]{1,32})\\)\\s*$");
  if (codec.isEmpty()) return {};
  for (const QString& line : QString::fromUtf8(output).split('\n')) {
    const auto match = row.match(QString(line).remove('\r'));
    if (!match.hasMatch() || match.captured(3) == "X") continue;
    const QString encoder = match.captured(4);
    const auto declared   = named.match(match.captured(5));
    const QString rowCodec =
        declared.hasMatch() ? declared.captured(1) : encoder;
    if (rowCodec == codec) return encoder;
  }
  return {};
}

}  // namespace

QString parseEncoder(const QByteArray& output, const QString& codec) {
  static const QRegularExpression row(
      "^ V([.F])([.S])([.X])[.B][.D] ([A-Za-z0-9_-]{1,64}) +(.*)$");
  return firstEncoder(output, codec, row);
}

QString parseAudioEncoder(const QByteArray& output, const QString& codec) {
  static const QRegularExpression row(
      "^ A([.F])([.S])([.X])[.B][.D] ([A-Za-z0-9_-]{1,64}) +(.*)$");
  return firstEncoder(output, codec, row);
}

QStringList parseFfmpegList(const QByteArray& output) {
  QStringList names;
  bool rows = false;
  for (const QString& raw : QString::fromUtf8(output).split('\n')) {
    const QString line = raw.trimmed();
    if (!rows) {
      rows = line.startsWith("---");
      continue;
    }
    const QStringList fields = line.split(' ', Qt::SkipEmptyParts);
    if (fields.size() < 2 || names.size() >= 4096) continue;
    for (const QString& name : fields[1].split(',', Qt::SkipEmptyParts))
      if (name.size() <= 64) names.append(name);
  }
  return names;
}

QString classifyRenderer(const QString& vendor, const QString& renderer) {
  for (const char* marker :
       {"llvmpipe", "softpipe", "SwiftShader", "Software", "GDI Generic"})
    if (renderer.contains(QLatin1String(marker), Qt::CaseInsensitive))
      return "software";
  for (const char* known :
       {"Apple", "NVIDIA", "AMD", "ATI Technologies", "Intel", "Qualcomm",
        "ARM", "Imagination", "Broadcom"})
    if (vendor.contains(QLatin1String(known))) return "hardware";
  return "unknown";
}

bool mp4WriterRegistered() {
  QStringList formats;
  TLevelWriter::getSupportedFormats(formats, true);
  return formats.contains("mp4");
}

bool ensureGraphicsProbe(Context& context, bool force) {
  RuntimeState& state = runtimeState(context);
  if (state.graphics && !force) return false;
  const auto diskFull = [&context] {
    return QStorageInfo(context.runtimeDirectory).bytesAvailable() <
           ProbeHelperFreeBytes;
  };
  HelperProbeRun run;
  QJsonArray endings;
  for (int runs = 1; runs <= MaxGraphicsProbeRuns; ++runs) {
    run = HelperProbeRun();
    try {
      run = runProbeHelper(context, "gl_probe");
    } catch (const Error& error) {
      // The helper's private folder could not be made.
      if (error.code != "io_error" || !diskFull()) throw;
      run.cause = "crashed";
    }
    if (run.cause.isEmpty()) break;
    if (!run.ending.how.isEmpty()) endings.append(run.ending.toJson());
    if (run.cause != "crashed" || diskFull()) break;
  }
  GraphicsProbe probe;
  probe.endings   = endings;
  probe.elapsedMs = run.elapsedMs;
  probe.result =
      run.cause.isEmpty() ? run.reply.value("result").toString() : run.cause;
  if (!GraphicsResults.contains(probe.result)) probe.result = "crashed";
  probe.vendor   = run.reply.value("vendor").toString();
  probe.renderer = run.reply.value("renderer").toString();
  probe.version  = run.reply.value("version").toString();
  if (probe.result == "crashed" && diskFull()) probe.result = "disk_full";
  if (probe.result == "timeout" || probe.result == "disk_full") {
    state.graphicsTimeout = probe;
    return true;
  }
  state.graphics = probe;
  state.graphicsTimeout.reset();
  state.graphicsFailedInWorker = false;
  return true;
}

QString graphicsProbeForHost(Context& context) {
  ensureGraphicsProbe(context);
  const RuntimeState& state = runtimeState(context);
  if (!state.graphics) return {};
  return QString::fromUtf8(
      QJsonDocument(state.graphics->toJson()).toJson(QJsonDocument::Compact));
}

bool adoptGraphicsProbe(Context& context, const QString& text) {
  const QJsonDocument parsed = QJsonDocument::fromJson(text.toUtf8());
  if (!parsed.isObject()) return false;
  const QJsonObject object = parsed.object();
  GraphicsProbe probe;
  probe.result = object.value("result").toString();
  if (!GraphicsResults.contains(probe.result)) return false;
  probe.vendor    = object.value("vendor").toString();
  probe.renderer  = object.value("renderer").toString();
  probe.version   = object.value("version").toString();
  probe.elapsedMs = qint64(object.value("elapsed_ms").toDouble());
  probe.endings   = object.value("endings").toArray();
  runtimeState(context).graphics = probe;
  return true;
}

namespace {

constexpr int OffscreenCheckSize = 64;

// A red bar in the upper right quadrant (stage units, origin at the centre):
// the pixels show the colour order and that row 0 is the bottom row, as in
// every native raster.
TVectorImageP offscreenCheckDrawing() {
  TVectorImageP image = new TVectorImage();
  std::vector<TThickPoint> points{{8, 16, 3}, {16, 16, 3}, {24, 16, 3}};
  auto* stroke = new TStroke(points);
  stroke->setStyle(2);
  image->addStroke(stroke);
  return image;
}

bool offscreenCheckPixels(const TRaster32P& raster) {
  if (!raster || raster->getLx() != OffscreenCheckSize ||
      raster->getLy() != OffscreenCheckSize)
    return false;
  const auto at = [&raster](int x, int y) { return raster->pixels(y)[x]; };
  // The bar's centre after the tracker's half-size translation: (47.5, 47.5).
  const TPixel32 bar = at(47, 47);
  if (bar.m < 250 || bar.r < 250 || bar.g > 5 || bar.b > 5) return false;
  for (const auto& empty : {std::pair{47, 16}, std::pair{16, 47},
                            std::pair{16, 16}, std::pair{0, 0}})
    if (at(empty.first, empty.second).m != 0) return false;
  return true;
}

InWorkerGraphicsCheck runOffscreenGlCheck() {
  InWorkerGraphicsCheck check;
  QElapsedTimer timer;
  timer.start();
  try {
    TPaletteP palette = new TPalette();
    palette->getPage(0)->addStyle(TPixel32(255, 0, 0, 255));
    const TDimension size(OffscreenCheckSize, OffscreenCheckSize);
    TVectorImageP image = offscreenCheckDrawing();
    image->transform(TTranslation((size.lx - 1) * 0.5, (size.ly - 1) * 0.5),
                     true);
    const TVectorRenderData data(TVectorRenderData::ProductionSettings(),
                                 TAffine(), size, palette.getPointer());
    TOfflineGL offline(size);
    offline.makeCurrent();
    offline.clear(TPixel32(0, 0, 0, 0));
    offline.draw(image, data);
    const TRaster32P raster = offline.getRaster();
    offline.doneCurrent();
    check.status = offscreenCheckPixels(raster) ? "qualified" : "unavailable";
    if (!check.qualified()) check.reason = "readback_mismatch";
  } catch (const TException&) {
    check.status = "unavailable";
    check.reason = "no_context";
  }
  check.elapsedMs = timer.elapsed();
  return check;
}

}  // namespace

InWorkerGraphicsCheck ensureOffscreenGlCheck(Context& context, bool force) {
  RuntimeState& state = runtimeState(context);
  if (!QCoreApplication::instance() ||
      QThread::currentThread() != QCoreApplication::instance()->thread())
    return {"unavailable", "not_application_thread", 0};
  if (!state.offscreenGl || force) state.offscreenGl = runOffscreenGlCheck();
  return *state.offscreenGl;
}

InWorkerGraphicsCheck ensurePlasticRenderCheck(Context& context, bool force) {
  RuntimeState& state            = runtimeState(context);
  const QCoreApplication* worker = QCoreApplication::instance();
  if (!worker || QThread::currentThread() != worker->thread())
    return {"unavailable", "not_application_thread", 0};
  if (state.plasticRender && !force) return *state.plasticRender;
  QElapsedTimer timer;
  timer.start();
  const QString reason = runPlasticRenderCheck(context);
  InWorkerGraphicsCheck check{reason.isEmpty() ? "qualified" : "unavailable",
                              reason, timer.elapsed()};
  state.plasticRender = check;
  return check;
}

bool graphicsProbeDiskFull(Context& context) {
  const RuntimeState& state = runtimeState(context);
  return !state.graphics && state.graphicsTimeout &&
         state.graphicsTimeout->result == "disk_full";
}

void markGraphicsFailedInWorker(Context& context) {
  runtimeState(context).graphicsFailedInWorker = true;
}

CapabilityState graphicsState(Context& context) {
  const RuntimeState& state = runtimeState(context);
  CapabilityState capability;
  if (!state.graphics) {
    if (!state.graphicsTimeout)
      capability.reasons = QStringList{"probe_not_run"};
    else if (state.graphicsTimeout->result == "disk_full")
      capability.reasons = QStringList{"disk_full"};
    else
      capability.reasons = QStringList{"probe_timeout"};
    return capability;
  }
  if (state.graphicsFailedInWorker) {
    capability.verified = "failed";
    capability.reasons =
        QStringList{"gl_unavailable", "render_failed_without_gl"};
  } else if (state.graphics->result == "context_ready") {
    capability.verified = "passed";
  } else {
    capability.verified = "failed";
    capability.reasons  = QStringList{"gl_unavailable", state.graphics->result};
  }
  return capability;
}

QJsonObject graphicsReport(Context& context) {
  const RuntimeState& state = runtimeState(context);
  const InWorkerGraphicsCheck offscreenGl =
      state.offscreenGl ? *state.offscreenGl
                        : InWorkerGraphicsCheck{"not_run", "probe_not_run", 0};
  const InWorkerGraphicsCheck plasticRender =
      state.plasticRender
          ? *state.plasticRender
          : InWorkerGraphicsCheck{"not_run", "probe_not_run", 0};
  return {{"state", graphicsState(context).toJson()},
          {"qpa_platform", QGuiApplication::platformName().left(32)},
          {"probe", state.graphics ? QJsonValue(state.graphics->toJson())
                    : state.graphicsTimeout
                        ? QJsonValue(state.graphicsTimeout->toJson())
                        : QJsonValue(QJsonValue::Null)},
          {"required_by", "every_render"},
          {"offscreen_gl", offscreenGl.toJson()},
          {"plastic_render", plasticRender.toJson()}};
}

namespace {

struct CommandRun final {
  QByteArray output;
  QString failure;
};

CommandRun runMediaCommand(const QString& program,
                           const QStringList& arguments) {
  ProgramRun run;
  run.kind      = HelperKinds::MediaToolsProbe;
  run.program   = program;
  run.arguments = arguments;
  const ProgramResult result = runProgram(run);
  CommandRun command;
  command.output = result.standardOutput;
  if (result.cause == "timeout")
    command.failure = "probe_timeout";
  else if (result.cause == "output_limit")
    command.failure = "probe_output_limit";
  else if (!result.cause.isEmpty())
    command.failure = "probe_failed";
  return command;
}

MediaFile identify(const ToolTree& tree, const QString& name) {
  MediaFile file;
  file.file = executableName(name);
  if (const PinnedFile* pinned = tree.executable(name)) {
    file.size    = pinned->size;
    file.inode   = pinned->inode;
    file.mtimeMs = pinned->mtimeMs;
    file.sha256  = pinned->sha256;
  }
  return file;
}

QString probeVersion(MediaFile& file, const QString& directory) {
  const CommandRun run = runMediaCommand(QDir(directory).filePath(file.file),
                                         {"-hide_banner", "-version"});
  const VersionReport report = parseVersionOutput(run.output);
  file.versionLine           = report.line;
  file.libraries             = report.libraries;
  if (!run.failure.isEmpty()) return run.failure;
  return report.line.isEmpty() ? "probe_failed" : QString();
}

QString probeEncoder(MediaProbe& probe, const QString& directory) {
  const QString ffmpeg = QDir(directory).filePath(probe.ffmpeg.file);
  const CommandRun muxer =
      runMediaCommand(ffmpeg, {"-hide_banner", "-h", "muxer=mp4"});
  if (!muxer.failure.isEmpty()) return muxer.failure;
  probe.muxerCodec      = parseMuxerDefaultVideoCodec(muxer.output);
  probe.muxerAudioCodec = parseMuxerDefaultAudioCodec(muxer.output);
  if (probe.muxerCodec.isEmpty()) return "probe_failed";
  const CommandRun encoders =
      runMediaCommand(ffmpeg, {"-hide_banner", "-encoders"});
  if (!encoders.failure.isEmpty()) return encoders.failure;
  probe.encoder      = parseEncoder(encoders.output, probe.muxerCodec);
  probe.audioEncoder =
      parseAudioEncoder(encoders.output, probe.muxerAudioCodec);
  return probe.encoder.isEmpty() ? "codec_unavailable" : QString();
}

// The decoders and demuxers audio.decode needs; a failed listing leaves the
// list empty, which makes every container decoder_missing and leaves the mp4
// capability as it is.
void probeAudioCodecs(MediaProbe& probe, const QString& directory) {
  const QString ffmpeg = QDir(directory).filePath(probe.ffmpeg.file);
  const CommandRun decoders =
      runMediaCommand(ffmpeg, {"-hide_banner", "-decoders"});
  if (decoders.failure.isEmpty())
    probe.decoders = parseFfmpegList(decoders.output);
  const CommandRun demuxers =
      runMediaCommand(ffmpeg, {"-hide_banner", "-demuxers"});
  if (demuxers.failure.isEmpty())
    probe.demuxers = parseFfmpegList(demuxers.output);
}

QString firstFailure(const QStringList& failures) {
  for (const QString& failure : failures)
    if (!failure.isEmpty()) return failure;
  return {};
}

QJsonObject listed(const QStringList& names, const QStringList& available) {
  QJsonObject result;
  for (const QString& name : names)
    result.insert(name, available.contains(name));
  return result;
}

}  // namespace

const ToolTreeSpec& mediaToolsSpec() {
  static const ToolTreeSpec spec{"--media-tools", {"ffmpeg", "ffprobe"},
                                 false};
  return spec;
}

const QStringList& audioDecoderNames() {
  static const QStringList names{"mp3float", "vorbis", "opus",
                                 "flac",     "aac",    "alac"};
  return names;
}

const QStringList& audioDemuxerNames() {
  static const QStringList names{"mp3", "ogg", "flac", "mov", "aac"};
  return names;
}

namespace {

// A probe whose tool tree broke a rule the person can fix (a quarantined or
// writable file, a link, a broken signature, a missing program) is taken
// again on the next request, so the fix needs no new worker. A changed or
// mismatching tree stays final for the worker's life (R-PROG-3, R-PROG-4).
bool repinnable(const ToolTree& tree) {
  static const QStringList fixable{"missing", "tool_layout",
                                   "tool_permissions", "quarantined",
                                   "invalid_signature"};
  return fixable.contains(tree.failure);
}

}  // namespace

bool ensureMediaProbe(Context& context, bool force) {
  RuntimeState& state     = runtimeState(context);
  const QString directory = context.mediaToolsDirectory;
  if (directory.isEmpty() ||
      (state.media && !force && !repinnable(state.media->tree)))
    return false;
  QElapsedTimer timer;
  timer.start();
  MediaProbe probe;
  probe.tree =
      pinToolTree(mediaToolsSpec(), directory, context.mediaToolsSha256);
  probe.ffmpeg  = identify(probe.tree, "ffmpeg");
  probe.ffprobe = identify(probe.tree, "ffprobe");
  // No command runs on a tree that breaks a rule: a quarantined program
  // would wait for a dialog nobody answers (probe P-AU-5).
  const QString tree =
      probe.tree.failure == "missing" ? QString("media_tools_missing")
                                      : probe.tree.failure;
  const QString ffmpeg =
      tree.isEmpty() ? probeVersion(probe.ffmpeg, directory) : QString();
  const QString ffprobe =
      tree.isEmpty() ? probeVersion(probe.ffprobe, directory) : QString();
  const QString encoder = tree.isEmpty() && ffmpeg.isEmpty()
                              ? probeEncoder(probe, directory)
                              : QString();
  if (tree.isEmpty() && ffmpeg.isEmpty()) probeAudioCodecs(probe, directory);
  probe.failure         = firstFailure({tree, ffmpeg, ffprobe, encoder});
  probe.elapsedMs       = timer.elapsed();
  state.media           = probe;
  state.mediaChanged    = false;
  return true;
}

bool mediaToolsUnchanged(Context& context) {
  RuntimeState& state = runtimeState(context);
  if (!state.media || state.mediaChanged) return !state.mediaChanged;
  // A tree that never pinned cleanly has no pin to compare with.
  if (repinnable(state.media->tree)) return false;
  const QString failure = recheckToolTree(mediaToolsSpec(), state.media->tree);
  if (failure == "changed") state.mediaChanged = true;
  state.media->ffmpeg.inode    = identify(state.media->tree, "ffmpeg").inode;
  state.media->ffmpeg.mtimeMs  = identify(state.media->tree, "ffmpeg").mtimeMs;
  state.media->ffprobe.inode   = identify(state.media->tree, "ffprobe").inode;
  state.media->ffprobe.mtimeMs = identify(state.media->tree, "ffprobe").mtimeMs;
  return failure.isEmpty();
}

const MediaProbe* mediaProbeResult(Context& context) {
  const RuntimeState& state = runtimeState(context);
  return state.media ? &*state.media : nullptr;
}

QString mediaToolsRunReason(Context& context) {
  if (context.mediaToolsDirectory.isEmpty()) return "not_configured";
  ensureMediaProbe(context);
  const RuntimeState& state = runtimeState(context);
  if (!state.media) return "not_configured";
  if (!mediaToolsUnchanged(context))
    return state.mediaChanged ? QString("changed")
                              : state.media->tree.failure;
  const MediaProbe& probe = *state.media;
  if (!probe.tree.failure.isEmpty()) return probe.tree.failure;
  if (!context.helpersContained()) return "unsupported_containment";
  if (probe.ffmpeg.versionLine.isEmpty() ||
      probe.ffprobe.versionLine.isEmpty())
    return "probe_failed";
  if (probe.decoders.isEmpty() || probe.demuxers.isEmpty())
    return "decoder_missing";
  return {};
}

CapabilityState mediaState(Context& context) {
  const RuntimeState& state = runtimeState(context);
  CapabilityState capability;
  capability.activationKind = "launch_option";
  capability.activationName = "--media-tools";
  const bool configured     = !context.mediaToolsDirectory.isEmpty();
  capability.configured     = configured;
  capability.installed      = configured;
  capability.loaded         = mp4WriterRegistered();
  if (!configured) capability.reasons.append("not_configured");
  if (!*capability.loaded) capability.reasons.append("mp4_writer_unregistered");
  if (!configured) return capability;
  if (!state.media) {
    capability.reasons.append("probe_not_run");
    return capability;
  }
  capability.installed  = !state.media->ffmpeg.sha256.isEmpty() &&
                          !state.media->ffprobe.sha256.isEmpty();
  const QString tree    = state.media->tree.failure;
  const QString failure = state.mediaChanged ? QString("media_tools_changed")
                          : !tree.isEmpty() && tree != "missing"
                              ? tree
                              : state.media->failure;
  capability.verified   = failure.isEmpty() ? "passed" : "failed";
  if (!failure.isEmpty()) capability.reasons.append(failure);
  return capability;
}

QJsonObject mp4Report(Context& context) {
  const RuntimeState& state = runtimeState(context);
  const bool probed         = bool(state.media);
  return {
      {"writer_registered", mp4WriterRegistered()},
      {"muxer_default_video_codec", probed
                                        ? optionalText(state.media->muxerCodec)
                                        : QJsonValue(QJsonValue::Null)},
      {"encoder", probed ? optionalText(state.media->encoder)
                         : QJsonValue(QJsonValue::Null)},
      {"encoder_available", probed && !state.media->muxerCodec.isEmpty()
                                ? QJsonValue(state.media->encoderAvailable())
                                : QJsonValue(QJsonValue::Null)},
      {"muxer_default_audio_codec",
       probed ? optionalText(state.media->muxerAudioCodec)
              : QJsonValue(QJsonValue::Null)},
      {"audio_encoder", probed ? optionalText(state.media->audioEncoder)
                               : QJsonValue(QJsonValue::Null)},
      {"audio_encoder_available",
       probed && !state.media->muxerAudioCodec.isEmpty()
           ? QJsonValue(state.media->audioEncoderAvailable())
           : QJsonValue(QJsonValue::Null)}};
}

QJsonValue mediaToolIdentity(Context& context) {
  const RuntimeState& state = runtimeState(context);
  if (!state.media) return QJsonValue::Null;
  const auto identity = [](const MediaFile& file) {
    return QJsonObject{{"version_line", file.versionLine.left(256)},
                       {"sha256", file.sha256}};
  };
  return QJsonObject{{"ffmpeg", identity(state.media->ffmpeg)},
                     {"ffprobe", identity(state.media->ffprobe)}};
}

namespace {

// The lines of `rhubarb --version`: "Rhubarb Lip Sync version 1.13.0".
QString parseRhubarbVersion(const QByteArray& output) {
  static const QRegularExpression pattern(
      "version\\s+(\\d+\\.\\d+\\.\\d+)",
      QRegularExpression::CaseInsensitiveOption);
  const QRegularExpressionMatch match =
      pattern.match(QString::fromUtf8(output.left(4096)));
  return match.hasMatch() ? match.captured(1) : QString();
}

// Only the 1.13 line is qualified (contract w7-audio §5; probe P-AU-1).
bool qualifiedRhubarb(const QString& version) {
  return version.startsWith("1.13.");
}

QString probeRhubarb(LipsyncProbe& probe) {
  ProgramRun run;
  run.kind      = HelperKinds::LipsyncToolsProbe;
  run.program   = probe.tree.executablePath("rhubarb");
  run.arguments = QStringList{"--version"};
  ProgramResult result;
  try {
    result = runProgram(run);
  } catch (const Error&) {
    return "probe_failed";
  }
  if (result.cause == "timeout") return "probe_timeout";
  if (result.cause == "sandbox_failed") return "sandbox_failed";
  if (!result.cause.isEmpty()) return "probe_failed";
  const QString text = QString::fromUtf8(result.standardOutput.left(4096));
  probe.versionLine  = text.section('\n', 0, 0).trimmed().left(256);
  probe.version      = parseRhubarbVersion(result.standardOutput);
  if (probe.version.isEmpty()) return "probe_failed";
  return qualifiedRhubarb(probe.version) ? QString()
                                         : QString("unqualified_version");
}

// pocketsphinx reads its models from res/sphinx; the phonetic recognizer
// needs no file. Probe P-AU-1 qualifies the layout of a real build.
bool hasSphinxModels(const ToolTree& tree) {
  for (const PinnedFile& file : tree.resources)
    if (file.path.startsWith("res/sphinx/")) return true;
  return false;
}

}  // namespace

const ToolTreeSpec& lipsyncToolsSpec() {
  static const ToolTreeSpec spec{"--lipsync-tools", {"rhubarb"}, true};
  return spec;
}

bool ensureLipsyncProbe(Context& context, bool force) {
  RuntimeState& state     = runtimeState(context);
  const QString directory = context.lipsyncToolsDirectory;
  if (directory.isEmpty() ||
      (state.lipsync && !force && !repinnable(state.lipsync->tree)))
    return false;
  QElapsedTimer timer;
  timer.start();
  LipsyncProbe probe;
  probe.tree =
      pinToolTree(lipsyncToolsSpec(), directory, context.lipsyncToolsSha256);
  // No command runs on a tree that breaks a rule (a quarantined program
  // would wait for a dialog nobody answers).
  if (!probe.tree.failure.isEmpty())
    probe.failure = probe.tree.failure == "missing"
                        ? QString("lipsync_tools_missing")
                        : probe.tree.failure;
  else
    probe.failure = probeRhubarb(probe);
  probe.pocketsphinx = probe.tree.failure.isEmpty() && hasSphinxModels(probe.tree);
  probe.elapsedMs    = timer.elapsed();
  state.lipsync        = probe;
  state.lipsyncChanged = false;
  return true;
}

const LipsyncProbe* lipsyncProbeResult(Context& context) {
  const RuntimeState& state = runtimeState(context);
  return state.lipsync ? &*state.lipsync : nullptr;
}

namespace {

bool lipsyncToolsUnchanged(Context& context) {
  RuntimeState& state = runtimeState(context);
  if (!state.lipsync || state.lipsyncChanged) return !state.lipsyncChanged;
  if (repinnable(state.lipsync->tree)) return false;
  const QString failure =
      recheckToolTree(lipsyncToolsSpec(), state.lipsync->tree);
  if (failure == "changed") state.lipsyncChanged = true;
  return failure.isEmpty();
}

}  // namespace

QString lipsyncToolsRunReason(Context& context) {
  if (context.lipsyncToolsDirectory.isEmpty()) return "not_configured";
  ensureLipsyncProbe(context);
  const RuntimeState& state = runtimeState(context);
  if (!state.lipsync) return "not_configured";
  if (!lipsyncToolsUnchanged(context))
    return state.lipsyncChanged ? QString("changed")
                                : state.lipsync->tree.failure;
  const LipsyncProbe& probe = *state.lipsync;
  if (!probe.tree.failure.isEmpty()) return probe.tree.failure;
  if (!context.helpersContained()) return "unsupported_containment";
  if (probe.failure == "unqualified_version") return probe.failure;
  if (!probe.failure.isEmpty()) return "probe_failed";
  return {};
}

CapabilityState lipsyncState(Context& context) {
  const RuntimeState& state = runtimeState(context);
  CapabilityState capability;
  capability.activationKind = "launch_option";
  capability.activationName = "--lipsync-tools";
  const bool configured     = !context.lipsyncToolsDirectory.isEmpty();
  capability.configured     = configured;
  capability.installed      = configured;
  capability.loaded         = std::nullopt;
  if (!configured) {
    capability.reasons.append("not_configured");
    return capability;
  }
  if (!state.lipsync) {
    capability.reasons.append("probe_not_run");
    return capability;
  }
  const LipsyncProbe& probe = *state.lipsync;
  capability.installed      = !probe.tree.executables.isEmpty();
  const QString tree        = probe.tree.failure;
  const QString failure =
      state.lipsyncChanged ? QString("lipsync_tools_changed")
      : !tree.isEmpty() && tree != "missing" ? tree
                                             : probe.failure;
  capability.verified = failure.isEmpty() ? "passed" : "failed";
  if (!failure.isEmpty()) capability.reasons.append(failure);
  return capability;
}

QJsonObject lipsyncReport(Context& context) {
  const RuntimeState& state = runtimeState(context);
  const bool probed         = bool(state.lipsync);
  QJsonValue rhubarb(QJsonValue::Null);
  QJsonValue resources(QJsonValue::Null);
  if (probed && !state.lipsync->tree.executables.isEmpty()) {
    const PinnedFile& file = state.lipsync->tree.executables.first();
    rhubarb                = QJsonObject{{"sha256", file.sha256},
                          {"size_bytes", double(file.size)}};
  }
  if (probed && !state.lipsync->tree.resourcesDigest.isEmpty())
    resources =
        QJsonObject{{"digest", state.lipsync->tree.resourcesDigest},
                    {"files", int(state.lipsync->tree.resources.size())},
                    {"bytes", double(state.lipsync->tree.resourceBytes)}};
  const bool versioned = probed && !state.lipsync->version.isEmpty();
  return {{"state", lipsyncState(context).toJson()},
          {"rhubarb", rhubarb},
          {"res", resources},
          {"version", versioned ? QJsonValue(state.lipsync->version)
                                : QJsonValue(QJsonValue::Null)},
          {"recognizers",
           probed && state.lipsync->failure.isEmpty()
               ? QJsonValue(QJsonObject{
                     {"pocketsphinx", state.lipsync->pocketsphinx},
                     {"phonetic", state.lipsync->phonetic}})
               : QJsonValue(QJsonValue::Null)},
          {"probed_ms", probed ? QJsonValue(double(state.lipsync->elapsedMs))
                               : QJsonValue(QJsonValue::Null)}};
}

namespace {

QJsonObject mediaReport(Context& context) {
  const RuntimeState& state = runtimeState(context);
  const bool probed         = bool(state.media);
  return {{"state", mediaState(context).toJson()},
          {"ffmpeg", probed ? QJsonValue(state.media->ffmpeg.toJson())
                            : QJsonValue(QJsonValue::Null)},
          {"ffprobe", probed ? QJsonValue(state.media->ffprobe.toJson())
                             : QJsonValue(QJsonValue::Null)},
          {"mp4", mp4Report(context)},
          {"audio_decoders",
           probed ? QJsonValue(listed(audioDecoderNames(),
                                      state.media->decoders))
                  : QJsonValue(QJsonValue::Null)},
          {"audio_demuxers",
           probed ? QJsonValue(listed(audioDemuxerNames(),
                                      state.media->demuxers))
                  : QJsonValue(QJsonValue::Null)},
          {"probed_ms", probed ? QJsonValue(double(state.media->elapsedMs))
                               : QJsonValue(QJsonValue::Null)}};
}

QJsonArray formatList(QStringList names, int limit) {
  for (QString& name : names) name = name.toLower();
  names.removeDuplicates();
  names.sort();
  QJsonArray result;
  for (const QString& name : names)
    if (!name.isEmpty() && name.size() <= 16 && result.size() < limit)
      result.append(name);
  return result;
}

QJsonObject nativeFormats() {
  QStringList imageRead, imageWrite, levelRead, levelWrite, soundRead,
      soundWrite;
  Tiio::Reader::getSupportedFormats(imageRead);
  Tiio::Writer::getSupportedFormats(imageWrite, true);
  TLevelReader::getSupportedFormats(levelRead);
  TLevelWriter::getSupportedFormats(levelWrite, false);
  TSoundTrackReader::getSupportedFormats(soundRead);
  TSoundTrackWriter::getSupportedFormats(soundWrite);
  return {{"image_read", formatList(imageRead, MaxNativeFormats)},
          {"image_write", formatList(imageWrite, MaxNativeFormats)},
          {"level_read", formatList(levelRead, MaxNativeFormats)},
          {"level_write", formatList(levelWrite, MaxNativeFormats)},
          {"sound_read", formatList(soundRead, MaxSoundFormats)},
          {"sound_write", formatList(soundWrite, MaxSoundFormats)}};
}

QJsonObject admission(const QString& tool, const QString& direction,
                      const QStringList& formats) {
  return {{"tool", tool},
          {"direction", direction},
          {"formats", QJsonArray::fromStringList(formats)}};
}

QJsonArray admittedFormats(Context& context) {
  QStringList rendered{"png"};
  if (mediaState(context).usable()) rendered.append("mp4");
  std::unique_ptr<Tiio::Writer> exr(Tiio::makeWriter("exr"));
  if (exr) rendered.append("exr");
  return {admission("level.import", "read", {"png"}),
          admission("raster.import_png", "read", {"png"}),
          admission("raster.export_png", "write", {"png"}),
          admission("audio.import", "read", {"wav", "aiff"}),
          admission("audio.mixdown", "write", {"wav"}),
          admission("lipsync.import", "read", {"dat", "tsv", "json"}),
          admission("studio_palette.inspect", "read", {"tpl"}),
          admission("library.inspect", "read", {"tnz", "tposes"}),
          admission("scene.open", "read", {"worker-package"}),
          admission("scene.save_copy", "write", {"worker-package"}),
          admission("render.preview", "render", {"png"}),
          admission("render.submit", "render", rendered)};
}

QJsonObject fontsReport() {
  const int families = QFontDatabase().families().size();
  CapabilityState capability;
  capability.installed = families > 0;
  capability.verified  = "not_applicable";
  if (families == 0) capability.reasons = QStringList{"no_font_families"};
  return {{"state", capability.toJson()},
          {"families", std::min(families, 65536)}};
}

// What contains the helpers this worker starts (contract w7-helper-sandbox).
QJsonObject sandboxReport(const Context& context) {
  const SandboxMode mode = sandboxMode();
  return {{"mode", sandboxModeName(mode)},
          {"enforced", mode != SandboxMode::None},
          {"helpers_contained", context.helpersContained()},
          {"contained_kinds",
           QJsonArray::fromStringList(sandboxContainedKinds())},
          {"excluded", QJsonArray::fromStringList(sandboxExclusions())}};
}

QJsonArray toolsetsReport(const Context& context) {
  QJsonArray result;
  for (const QString& name : context.toolsets) {
    CapabilityState capability;
    capability.configured = true;
    capability.verified   = "not_applicable";
    if (name != "core") {
      capability.activationKind = "toolset";
      capability.activationName = name;
    }
    result.append(QJsonObject{{"name", name}, {"state", capability.toJson()}});
  }
  return result;
}

// Whether this process runs under binary translation (Rosetta).
bool translatedProcess() {
#ifdef __APPLE__
  int translated = 0;
  size_t size    = sizeof(translated);
  return sysctlbyname("sysctl.proc_translated", &translated, &size, nullptr,
                      0) == 0 &&
         translated == 1;
#else
  return false;
#endif
}

// The machine's native architecture; a translated process's uname reports
// the emulated one.
QString runningArchitecture() {
  return translatedProcess() ? QString("arm64")
                             : QSysInfo::currentCpuArchitecture();
}

QString operatingSystem() {
#if defined(Q_OS_MACOS)
  return "macos";
#elif defined(Q_OS_WIN)
  return "windows";
#elif defined(Q_OS_LINUX)
  return "linux";
#else
  return "other";
#endif
}

QString boundedText(const QString& value, int limit) {
  const QString text = value.trimmed().left(limit);
  return text.isEmpty() ? QString("unknown") : text;
}

QStringList requestedProbes(const QJsonObject& params) {
  QStringList probes;
  for (const QJsonValue& value : params.value("probes").toArray())
    if (!probes.contains(value.toString())) probes.append(value.toString());
  return probes;
}

QJsonValue inspect(Context& context, const QJsonObject& params) {
  const QStringList probes = requestedProbes(params);
  if (probes.contains("graphics")) {
    ensureGraphicsProbe(context, true);
    ensureOffscreenGlCheck(context, true);
    ensurePlasticRenderCheck(context, true);
  }
  if (probes.contains("media")) ensureMediaProbe(context, true);
  if (probes.contains("lipsync")) ensureLipsyncProbe(context, true);
  const QStringList missing = missingRuntimeFolders(context);
  const QString stuffState =
      QString(missing.isEmpty() ? "present" : "missing");
  const QJsonObject result{
      {"worker", workerIdentity(context)},
      {"platform", runtimePlatform()},
      {"graphics", graphicsReport(context)},
      {"media", mediaReport(context)},
      {"lipsync", lipsyncReport(context)},
      {"formats", QJsonObject{{"native", nativeFormats()},
                              {"admitted", admittedFormats(context)}}},
      {"plugins",
       QJsonObject{
           {"policy", "builtin_only"}, {"plugin_fx", 0}, {"shader_fx", 0}}},
      {"stuff", QJsonObject{{"kind", "private_runtime"},
                            {"library", "empty"},
                            {"state", stuffState},
                            {"missing", QJsonArray::fromStringList(missing)}}},
      {"fonts", fontsReport()},
      {"components", QJsonObject{{"see", "assistance.inspect"}}},
      {"sandbox", sandboxReport(context)},
      {"toolsets", toolsetsReport(context)}};
  if (QJsonDocument(result).toJson(QJsonDocument::Compact).size() >
      ResponseBytes)
    throw Error("response_too_large",
                "The runtime report exceeds its 256 KiB bound.");
  return result;
}

bool readbackMatches(const std::vector<unsigned char>& pixels) {
  for (size_t index = 0; index < pixels.size(); index += 4) {
    const int expected[] = {64, 128, 191, 255};
    for (int channel = 0; channel < 4; ++channel)
      if (std::abs(int(pixels[index + channel]) - expected[channel]) > 1)
        return false;
  }
  return true;
}

QString glString(QOpenGLFunctions* functions, unsigned int name) {
  const auto* value = functions->glGetString(name);
  return value ? QString::fromLatin1(reinterpret_cast<const char*>(value))
                     .left(256)
               : QString();
}

QString clearAndReadBack(QOpenGLFunctions* functions) {
  QOpenGLFramebufferObjectFormat format;
  format.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
  QOpenGLFramebufferObject framebuffer(GraphicsProbeSize, GraphicsProbeSize,
                                       format);
  if (!framebuffer.isValid() || !framebuffer.bind()) return "no_framebuffer";
  functions->glViewport(0, 0, GraphicsProbeSize, GraphicsProbeSize);
  functions->glClearColor(64 / 255.0f, 128 / 255.0f, 191 / 255.0f, 1.0f);
  functions->glClear(GL_COLOR_BUFFER_BIT);
  std::vector<unsigned char> pixels(GraphicsProbeSize * GraphicsProbeSize * 4);
  functions->glReadPixels(0, 0, GraphicsProbeSize, GraphicsProbeSize, GL_RGBA,
                          GL_UNSIGNED_BYTE, pixels.data());
  framebuffer.release();
  return readbackMatches(pixels) ? "context_ready" : "readback_mismatch";
}

}  // namespace

QStringList missingRuntimeFolders(const Context& context) {
  QStringList missing;
  if (context.runtimeDirectory.isEmpty()) return missing;
  // The folders createRuntimeDirectory and initializeNative make at start
  // (automation.cpp).
  QStringList folders{".", "settings", "cache/ffmpeg", "portablestuff"};
  for (const auto& entry : TEnv::getSystemPathMap())
    folders.append(QString::fromStdString(entry.second));
  const QDir runtime(context.runtimeDirectory);
  for (const QString& folder : folders)
    if (!QFileInfo(runtime.filePath(folder)).isDir()) missing.append(folder);
  return missing;
}

QJsonObject runtimePlatform() {
  return {
      {"os", operatingSystem()},
      {"os_version", boundedText(QSysInfo::productVersion(), 64)},
      {"cpu_architecture", boundedText(runningArchitecture(), 32)},
      {"translated", translatedProcess()},
      {"build_cpu_architecture",
       boundedText(QSysInfo::buildCpuArchitecture(), 32)},
      {"qt_runtime_version", boundedText(QString::fromLatin1(qVersion()), 32)},
      {"qt_build_version", boundedText(QStringLiteral(QT_VERSION_STR), 32)}};
}

QJsonObject graphicsProbeReply() {
  QSurfaceFormat format;
  format.setRenderableType(QSurfaceFormat::OpenGL);
  format.setProfile(QSurfaceFormat::CompatibilityProfile);
  format.setVersion(2, 1);
  format.setDepthBufferSize(24);
  format.setStencilBufferSize(8);
  QOffscreenSurface surface;
  surface.setFormat(format);
  surface.create();
  QOpenGLContext context;
  context.setFormat(format);
  if (!surface.isValid() || !context.create() || !context.makeCurrent(&surface))
    return {{"result", "no_context"}};
  QOpenGLFunctions* functions = context.functions();
  const QJsonObject strings{{"vendor", glString(functions, GL_VENDOR)},
                            {"renderer", glString(functions, GL_RENDERER)},
                            {"version", glString(functions, GL_VERSION)}};
  QJsonObject reply = strings;
  reply.insert("result", clearAndReadBack(functions));
  context.doneCurrent();
  return reply;
}

QJsonArray runtimeOperations() {
  const QJsonObject probes{
      {"type", "array"},
      {"items", QJsonObject{{"type", "string"},
                            {"enum", QJsonArray{"graphics", "media", "lipsync"}}}},
      {"minItems", 1},
      {"maxItems", 3}};
  return {operation(
      "runtime.inspect",
      "Report what this worker can actually run: build and platform, a "
      "graphics readiness probe, media tool identity and mp4 encoder, native "
      "and admitted formats, plugin policy and toolset states, each with "
      "compiled, installed, configured, loaded, verified and usable states.",
      {{"probes", probes}}, {})};
}

QJsonValue executeRuntime(Context& context, const QString& method,
                          const QJsonObject& params) {
  if (method == "runtime.inspect") return inspect(context, params);
  throw Error("method_not_found", "Unknown runtime operation: " + method);
}

}  // namespace GroundzeroAutomation
