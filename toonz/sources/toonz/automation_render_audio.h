#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace GroundzeroAutomation {

struct Document;

// What a render does with the scene's sound (contract w7-audio section 6,
// AU-6): nothing, or the mix of its audible sound columns over the rendered
// range. A movie carries the mix as its audio stream; every render of the
// mix also writes it as audio.wav.
enum class RenderAudio { None, SceneMix };

// The mode a request names; invalid_params for any other text.
RenderAudio renderAudioFromText(const QString& text);
const char* renderAudioName(RenderAudio audio);

// The `audio` input of render.submit and render.preflight.
QJsonObject renderAudioSchema();

// The mix of a document's frames [start, end] as audio.mixdown would write
// it, decided without mixing: the audible columns, the format and the size
// of audio.wav.
struct RenderAudioPlan final {
  QJsonObject details;
  qint64 wavBytes = 0;
};

// Throws:
//   Error: invalid_params (details.reason no_audible_columns) when no sound
//   column is audible, timing_conflict at a frame rate the scene file does
//   not store exactly, render_limit (details.reason audio_mix_limit) beyond
//   the mixdown limits.
RenderAudioPlan planRenderAudio(Document& document, int start, int end);

// The audio.wav a render job wrote from the mix of its snapshot's revision.
struct RenderAudioFile final {
  QString path;
  QString sha256;
  // The digest audio.mixdown reports as pcm_sha256 for the same range.
  QString pcmSha256;
  qint64 bytes       = 0;
  qint64 sampleCount = 0;
  bool silent        = false;
  QDateTime lastModified;
  QJsonObject format;
  QJsonArray included;
  QJsonArray excluded;

  // The artifact's metadata, without its identity.
  QJsonObject metadata() const;
};

// Mix frames [start, end] of the document and write the mix to `path` as WAV,
// then read the file back through the bounded parser and compare its samples
// with the mix.
//
// Throws:
//   Error: the refusals of planRenderAudio, or render_output_failed when the
//   file cannot be written or does not decode to the mix.
RenderAudioFile writeRenderAudio(Document& document, int start, int end,
                                 const QString& path);

}  // namespace GroundzeroAutomation
