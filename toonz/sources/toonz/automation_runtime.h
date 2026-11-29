#pragma once

#include "automation.h"
#include "automation_configured_program.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <optional>

namespace GroundzeroAutomation {

// One capability's layered state as runtime.inspect reports it.
//
// An empty optional reports null: the layer does not apply to the capability.
struct CapabilityState final {
  bool compiled = true;
  std::optional<bool> installed;
  std::optional<bool> configured;
  std::optional<bool> loaded;
  // passed, failed, not_run or not_applicable.
  QString verified = "not_run";
  // always, launch_option, toolset or unavailable; name only for the middle
  // two.
  QString activationKind = "always";
  QString activationName;
  QStringList reasons;

  // Every applicable layer holds and a probe passed or none applies.
  bool usable() const;
  QJsonObject toJson() const;
};

// The result of one graphics probe helper run.
struct GraphicsProbe final {
  // context_ready, no_context, no_framebuffer, readback_mismatch, crashed,
  // timeout, memory or disk_full.
  QString result;
  QString vendor;
  QString renderer;
  QString version;
  qint64 elapsedMs = 0;
  // How each helper run that did not end cleanly ended (HelperEnding::toJson),
  // in order, kept even when a later run gave a verdict: a pass after a
  // crash shows the crash.
  QJsonArray endings;

  QJsonObject toJson() const;
};

// A graphics check the worker runs in its own process, on its application
// thread, through the native code a tool uses (contract w6-deformers D-W6D-1).
struct InWorkerGraphicsCheck final {
  // qualified, unavailable, or not_run in a report before the first check.
  QString status;
  // Empty when qualified; else a reason code.
  QString reason;
  qint64 elapsedMs = 0;

  bool qualified() const { return status == "qualified"; }
  QJsonObject toJson() const;
};

// Identity and version of one granted media executable.
struct MediaFile final {
  QString file;
  qint64 size = 0;
  QString sha256;
  quint64 inode  = 0;
  qint64 mtimeMs = 0;
  QString versionLine;
  QJsonArray libraries;

  QJsonObject toJson() const;
};

// The result of the media probe: identities, versions, the mp4 encoder and
// the audio decoders and demuxers audio.decode names.
struct MediaProbe final {
  // The pinned tool directory (R-PROG-2 to R-PROG-5).
  ToolTree tree;
  MediaFile ffmpeg;
  MediaFile ffprobe;
  QString muxerCodec;
  QString encoder;
  // The mp4 muxer's default audio codec and the first non-experimental
  // encoder for it. Unlike the video encoder, their absence leaves the mp4
  // capability as it is and refuses only movie audio.
  QString muxerAudioCodec;
  QString audioEncoder;
  // Every name `ffmpeg -decoders` and `-demuxers` list; empty when the
  // command failed.
  QStringList decoders;
  QStringList demuxers;
  // Empty when every command succeeded; else a reason code.
  QString failure;
  qint64 elapsedMs = 0;

  bool encoderAvailable() const { return !encoder.isEmpty(); }
  bool audioEncoderAvailable() const { return !audioEncoder.isEmpty(); }
};

// The result of the lip-sync tools probe: the pinned tree (R-PROG-2 to
// R-PROG-5), Rhubarb's version and the recognizers it can run.
struct LipsyncProbe final {
  // The pinned tool directory: rhubarb and its res/ tree.
  ToolTree tree;
  QString versionLine;
  // "1.13.0" for the admitted line; empty when the version was not read.
  QString version;
  // pocketsphinx needs the models under res/sphinx; phonetic needs none.
  bool pocketsphinx = false;
  bool phonetic     = true;
  // Empty when every check passed; else a reason code: lipsync_tools_missing,
  // probe_timeout, probe_failed, sandbox_failed or unqualified_version.
  QString failure;
  qint64 elapsedMs = 0;
};

// Per-worker cache of probe results; probes run lazily and are cached for
// the worker's life.
struct RuntimeState final {
  // The probe's verdict: a context was made or it could not be.
  std::optional<GraphicsProbe> graphics;
  // A probe that gave no verdict (it did not finish in time, or its helper
  // died with the runtime volume full): nothing is cached and the next
  // render, preflight or probe request tries again.
  std::optional<GraphicsProbe> graphicsTimeout;
  // Set when a render job failed for want of GL although the helper had GL.
  bool graphicsFailedInWorker = false;
  // P10: vector rasterization through TOfflineGL inside the worker.
  std::optional<InWorkerGraphicsCheck> offscreenGl;
  // P11: a Plastic deformation rendered by the worker's render path.
  std::optional<InWorkerGraphicsCheck> plasticRender;
  std::optional<MediaProbe> media;
  // Set when a re-stat before an mp4 job found a granted file replaced.
  bool mediaChanged = false;
  std::optional<LipsyncProbe> lipsync;
  // Set when a re-stat before an analysis found a granted file replaced.
  bool lipsyncChanged = false;
};

// Version line and library versions from `-hide_banner -version` output.
struct VersionReport final {
  QString line;
  QJsonArray libraries;
};

VersionReport parseVersionOutput(const QByteArray& output);
// The codec named by "Default video codec:" in `-h muxer=mp4`, or empty.
QString parseMuxerDefaultVideoCodec(const QByteArray& output);
// The first non-experimental video encoder `-encoders` lists for codec.
QString parseEncoder(const QByteArray& output, const QString& codec);
// The codec named by "Default audio codec:" in `-h muxer=mp4`, or empty.
QString parseMuxerDefaultAudioCodec(const QByteArray& output);
// The first non-experimental audio encoder `-encoders` lists for codec.
QString parseAudioEncoder(const QByteArray& output, const QString& codec);
// Every name `-decoders` or `-demuxers` lists after its "------" line; a
// demuxer row naming several formats ("mov,mp4,m4a") gives each of them.
QStringList parseFfmpegList(const QByteArray& output);
// The audio decoders audio.decode names explicitly and the demuxers it
// forces, each reported by the media probe (contract w7-audio §4).
const QStringList& audioDecoderNames();
const QStringList& audioDemuxerNames();
// The tree a --media-tools directory must hold.
const ToolTreeSpec& mediaToolsSpec();
// hardware, software or unknown from GL_VENDOR and GL_RENDERER.
QString classifyRenderer(const QString& vendor, const QString& renderer);

// Run the graphics probe unless cached (or always when forced).
//
// Args:
//   context: Worker owning the runtime cache and private runtime directory.
//   force: Run a new probe even when a result is cached.
// Returns:
//   Whether a probe ran now.
bool ensureGraphicsProbe(Context& context, bool force = false);

// The graphics probe's verdict as the text a scene host takes from its
// environment (GraphicsProbeVariable), probing first when no verdict is cached;
// empty when the probe gave none. A host runs under the sandbox, which cannot
// start the probe's helper, so the worker probes for it.
QString graphicsProbeForHost(Context& context);

// Adopt the verdict `graphicsProbeForHost` made; false when the text is not one.
bool adoptGraphicsProbe(Context& context, const QString& text);

inline constexpr char GraphicsProbeVariable[] = "GROUNDZERO_GRAPHICS_PROBE";
// Rasterize a fixed vector drawing through TOfflineGL, as the tracker reads
// a vector frame, on the application thread, unless cached (or always when
// forced), and compare the pixels.
//
// Args:
//   context: Worker owning the runtime cache.
//   force: Run the check again even when a verdict is cached.
// Returns:
//   The verdict. Off the application thread nothing runs and the verdict is
//   unavailable (not_application_thread), never cached: TOfflineGL would
//   block on the application thread there.
InWorkerGraphicsCheck ensureOffscreenGlCheck(Context& context,
                                             bool force = false);
// Render a fixed Plastic rig (a raster bar bent by a two-vertex skeleton)
// through the render jobs' MovieRenderer, on the application thread, unless
// cached (or always when forced), and compare the frames (contract
// w6-deformers PA-2, the in-worker form of probe P11).
//
// Args:
//   context: Worker owning the runtime cache and scratch directory.
//   force: Run the check again even when a verdict is cached.
// Returns:
//   The verdict: qualified, or unavailable with a reason (cleared_tile,
//   undeformed, render_failed). Off the application thread nothing runs and
//   the verdict is unavailable (not_application_thread), never cached: the
//   native Plastic render makes its surface only on that thread.
InWorkerGraphicsCheck ensurePlasticRenderCheck(Context& context,
                                               bool force = false);
// Run the media probe unless cached; no process starts without --media-tools.
// A probe whose tree broke a rule the person can fix is taken again.
bool ensureMediaProbe(Context& context, bool force = false);
// The media tools probe of this worker; null before the first probe.
const MediaProbe* mediaProbeResult(Context& context);
// Why the configured media tools cannot run a decode of a caller's file now,
// as the R-PROG-12 reason (not_configured, missing, tool_layout,
// tool_permissions, invalid_signature, quarantined, hash_mismatch, changed,
// unsupported_containment, probe_failed, decoder_missing), or empty. Probes
// on first use and re-checks the pinned files (R-PROG-4).
QString mediaToolsRunReason(Context& context);
// The tree a --lipsync-tools directory must hold: rhubarb and res/.
const ToolTreeSpec& lipsyncToolsSpec();
// Run the lip-sync tools probe unless cached; no process starts without
// --lipsync-tools.
bool ensureLipsyncProbe(Context& context, bool force = false);
// The lip-sync tools probe of this worker; null before the first probe.
const LipsyncProbe* lipsyncProbeResult(Context& context);
// Why the configured Rhubarb cannot analyse a caller's audio now, as the
// R-PROG-12 reason (not_configured, missing, tool_layout, tool_permissions,
// invalid_signature, quarantined, hash_mismatch, changed,
// unsupported_containment, probe_failed, unqualified_version), or empty.
QString lipsyncToolsRunReason(Context& context);
CapabilityState lipsyncState(Context& context);
// {state, rhubarb, res, version, recognizers, probed_ms} as runtime.inspect
// reports it; the parts are null before the first probe.
QJsonObject lipsyncReport(Context& context);
CapabilityState graphicsState(Context& context);
CapabilityState mediaState(Context& context);
// {state, qpa_platform, probe, required_by, offscreen_gl, plastic_render} as
// runtime.inspect reports it; offscreen_gl and plastic_render are the cached
// in-worker checks, or not_run.
QJsonObject graphicsReport(Context& context);
// {writer_registered, muxer_default_video_codec, encoder, encoder_available}.
QJsonObject mp4Report(Context& context);
// {ffmpeg, ffprobe} as {version_line, sha256} once the media tools were
// probed in this process; null before.
QJsonValue mediaToolIdentity(Context& context);
// Whether the native mp4 level writer is registered in this process.
bool mp4WriterRegistered();
// Re-check the pinned media tools before a run (R-PROG-4): false when a file
// changed or the tree breaks a rule now.
bool mediaToolsUnchanged(Context& context);
// Whether the last graphics probe gave no verdict because its helper died
// with the runtime volume full (BUGS W6D-3): the caller reports the full disk,
// not missing OpenGL, and the next probe runs again.
bool graphicsProbeDiskFull(Context& context);
// Record that a render job found no GL although the helper probe passed.
void markGraphicsFailedInWorker(Context& context);

// The folders of the worker's private runtime ("stuff") directory that it made
// at start and that are gone now, as paths below the runtime directory ("."
// for the directory itself); empty when all are there. The worker reads and
// writes its settings, cache and stuff folders there for its whole life.
QStringList missingRuntimeFolders(const Context& context);

// {os, os_version, cpu_architecture, build_cpu_architecture, ...}.
QJsonObject runtimePlatform();

QJsonArray runtimeOperations();
QJsonValue executeRuntime(Context& context, const QString& method,
                          const QJsonObject& params);

// Helper side of the graphics probe: build what QtOfflineGL builds, clear and
// read back a framebuffer and report the GL strings.
QJsonObject graphicsProbeReply();

#ifdef BUILD_UI_PORT_TESTS
void runAutomationRuntimeTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
