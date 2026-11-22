#pragma once

#include "tfilepath.h"
#include "tsound.h"

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <utility>
#include <vector>

class TDoubleParam;
class ToonzScene;
class TXshLevel;
class TXshSoundColumn;
class TXshSoundLevel;

namespace GroundzeroAutomation {
class Context;
struct Document;

constexpr qint64 AutomationAudioFileBytes = 160LL * 1024 * 1024;

// Validated layout of an admitted WAV or AIFF source.
struct AutomationAudioInfo final {
  QString container;
  qint64 sampleRate  = 0;
  int channels       = 0;
  int bitsPerSample  = 0;
  int sampleType     = 0;
  qint64 sampleCount = 0;
  qint64 pcmBytes    = 0;
  // SHA-256 of the little-endian interleaved samples the native reader yields.
  QByteArray pcmSha256;
  // Set for a file admitted only by canonicalization (AIFC, extensible WAV,
  // 32-bit integer samples): its original container, the conversion, whether
  // a sample did not survive it, and the canonical file the worker stores.
  // The fields above then describe the canonical file.
  QString sourceContainer;
  QString conversion = "none";
  bool lossy         = false;
  QByteArray canonical;
};

// Validate a whole WAV, AIFF or AIFC file before any native reader sees it.
//
// Args:
//   bytes: Complete file content, at most AutomationAudioFileBytes.
// Returns:
//   The admitted format, sample count and PCM digest; for AIFC, extensible
//   WAV and 32-bit integer samples also the canonical file to store.
// Throws:
//   Error: invalid_asset for corrupt files, unsupported_format for audio
//   outside the admitted codecs, resource_limit for size or duration.
AutomationAudioInfo parseAutomationAudio(const QByteArray& bytes);

// Return the SHA-256 of a native track's interleaved sample memory.
QByteArray automationTrackSha256(const TSoundTrackP& track);

// Return strict descriptors for the detached audio operations.
QJsonArray audioOperations();

// Execute a revision-bound audio operation after dispatcher validation.
//
// Args:
//   context: Worker ownership, path permissions and mutation tracking.
//   method: Registered audio operation name.
//   params: Strict-schema arguments including the document revision.
// Returns:
//   The operation's bounded result; the dispatcher adds the receipt fields.
// Throws:
//   Error: Invalid placement, timing, locks, limits, files or native failures.
QJsonValue executeAudio(Context& context, const QString& method,
                        const QJsonObject& params);

// Require the sound sources and columns of a scene to fit the worker profile
// that save, render and reopen admit.
void validateAutomationAudio(ToonzScene& scene);

// PCM digest of a document's sound source, as audio.inspect reports it.
//
// Throws:
//   Error: invalid_params when the level is not a sound source.
QString automationSoundPcmSha256(Document& document, TXshLevel* level);

// Decoded PCM bytes a sound source adds to the document asset estimate.
qint64 automationSoundBytes(TXshSoundLevel& level);

// Whether any sound column of the scene contains a clip.
bool automationSceneHasSoundClips(ToonzScene& scene);

// Give every sound source the scene frame rate after a rate change.
void setAutomationSoundFrameRate(ToonzScene& scene, double fps);

// Exclude every sound column from a private render snapshot's mix.
void muteAutomationSound(ToonzScene& scene);

// The origin of each sound source of a document, keyed by source name, for
// writeAutomationSounds.
QJsonObject automationSoundOrigins(Document& document);

// Copy each sound source byte-exactly into a package being written.
//
// Args:
//   scene: Admitted scene whose sources are verified against their PCM.
//   directory: Package staging directory with an existing assets folder.
//   origins: automationSoundOrigins of the document, or empty when unknown;
//     each known origin is written into the source's manifest row.
// Returns:
//   The sounds, sound_columns and frame_rate manifest keys, or an empty
//   object when the scene has no sound.
QJsonObject writeAutomationSounds(ToonzScene& scene, const QString& directory,
                                  const QJsonObject& origins);

// Where writeAutomationSounds copies the sound source at cast index `index`,
// relative to the package directory.
QString automationSoundPackagePath(int index, const TXshSoundLevel& level);

// List the sound sources whose private copy a render snapshot could not read.
//
// A snapshot copies every sound source of the scene, exposed or not, after
// verifying it against its decoded track.
//
// Args:
//   scene: Admitted scene.
// Returns:
//   One {kind: "sound", name, code} row per missing, unreadable or changed
//   source, at most 64.
QJsonArray missingAutomationSounds(ToonzScene& scene);

// Decode and compare a reopened package's sound with its manifest.
//
// Throws:
//   Error: invalid_package when any source, column, clip or rate differs.
void reopenAutomationSounds(ToonzScene& scene, const QJsonObject& manifest);

// Copy a reopened scene's sound sources into private worker storage, so the
// document stops depending on its package files.
//
// Returns:
//   Verified file metadata for Document::soundSources, keyed by cast level,
//   with the origin each manifest row records.
QHash<TXshLevel*, QJsonObject> adoptAutomationSounds(
    Context& context, ToonzScene& scene, const QJsonObject& manifest);

// Point sound sources at their package assets while a scene file is written.
class AutomationSoundPaths final {
public:
  explicit AutomationSoundPaths(ToonzScene& scene);
  ~AutomationSoundPaths();
  AutomationSoundPaths(const AutomationSoundPaths&)            = delete;
  AutomationSoundPaths& operator=(const AutomationSoundPaths&) = delete;

private:
  std::vector<std::pair<TXshSoundLevel*, TFilePath>> m_paths;
};

// ---------------------------------------------------------------------------
// Shared by the audio tools of automation_audio.cpp and the gain and waveform
// tools of automation_audio_gain.cpp.

// The document a revision-bound audio call addresses, after the revision and
// sound profile checks.
//
// Throws:
//   Error: revision_conflict, or unsupported_level outside the profile.
Document& automationAudioDocument(Context& context, const QJsonObject& params);

// Refuse audio timing at a frame rate the native scene file does not store
// exactly (timing_conflict).
void requireAutomationAudioRate(ToonzScene& scene);

// The sound column a column_id names (incompatible_column otherwise).
TXshSoundColumn* automationSoundColumn(Document& document, const QString& id);

// The sound source a level_id names (invalid_params otherwise).
TXshSoundLevel* automationSoundSource(Document& document, const QString& id);

// Refuse an edit of a locked sound column or column object (locked).
void requireAutomationSoundEditable(Document& document,
                                    TXshSoundColumn* column);

// The bits, channels, codec, rate and sample type of a native track format.
QJsonObject automationSoundFormat(const TSoundTrackFormat& format);

// The native offline mix of frames [start, end] and the columns it includes.
struct AutomationOfflineMix final {
  TSoundTrackP track;
  QJsonArray included;
  QJsonArray excluded;
};

// What automationOfflineMix would mix, decided without mixing: the columns it
// includes and excludes, the mix's format and its sample count.
struct AutomationMixPlan final {
  QJsonArray included;
  QJsonArray excluded;
  QJsonObject format;
  qint64 sampleCount = 0;
};

// Plan the mix of frames [start, end] as automationOfflineMix checks it.
//
// Throws:
//   Error: the refusals of automationOfflineMix before it mixes.
AutomationMixPlan automationPlanOfflineMix(Document& document, int start,
                                           int end);

// Mix frames [start, end] as audio.mixdown does, without writing a file.
//
// Throws:
//   Error: invalid_params for an empty range or no audible column,
//   resource_limit beyond 600 seconds, 64 MiB of PCM or 256 MiB of memory,
//   native_error when the native mix differs from its plan.
AutomationOfflineMix automationOfflineMix(Document& document, int start,
                                          int end);

// Require a sound column's volume curve to fit the gain profile: default 1,
// no cycle, at most 4096 constant or linear keys of step 1 at integer frames
// from 0 through 1000000, values from 0 through 1 (unsupported_level).
void requireAutomationGainProfile(const TDoubleParam& curve);

// The keys of an admitted volume curve as {frame, value, interpolation}.
QJsonArray automationGainKeys(const TDoubleParam& curve);

// SHA-256 of a volume curve's default value and keys.
QString automationGainSha256(const TDoubleParam& curve);

// audio.gain.set: replace a sound column's volume curve.
QJsonValue setAutomationGain(Context& context, const QJsonObject& params);

// audio.waveform: per-bucket minimum and maximum of a source or the mix.
QJsonValue automationWaveform(Context& context, const QJsonObject& params);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationAudioTests(Context& context);
#endif
}  // namespace GroundzeroAutomation
