#pragma once

#include "automation.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

namespace GroundzeroAutomation {

// audio.decode (contract w7-audio §4): the descriptor, and its handler, which
// admits the job and returns its record. The job itself is in
// automation_audio_decode.cpp.
QJsonArray audioDecodeOperations();
QJsonValue automationDecodeAudio(Context& context, const QJsonObject& params);

// What audio.import takes from a completed audio_decode job.
struct DecodedAudio final {
  // The job's decoded.wav, a canonical 16-bit stereo 44,100 Hz WAV.
  QString path;
  // The PCM digest the job verified; the import compares its own parse.
  QString pcmSha256;
  // {kind: decoded, container, codec, source_sha256, decoder_sha256,
  // lossy_source}, as the import result and the package manifest carry it.
  QJsonObject origin;
};

// The decoded audio of a job of this worker.
//
// Throws:
//   Error: unknown_job for an id that is not a retained audio_decode job,
//   job_discarded after job.discard, result_unavailable until the job has
//   completed, artifacts_unavailable when its file is gone.
DecodedAudio decodedAudioOfJob(Context& context, const QString& jobId);

// The container family of a file extension (mp3, ogg, flac, m4a or aac), or
// empty for an extension audio.decode does not admit.
QString decodeContainerOf(const QString& extension);
// Whether the first bytes of a private copy are the container's signature.
bool decodeMagicMatches(const QString& container, const QByteArray& header);

// The first audio stream ffprobe reported.
struct ProbedAudio final {
  QString codec;
  QString decoder;
  qint64 sampleRate = 0;
  int channels      = 0;
  // Negative when the container does not say.
  double durationSeconds = -1;
};

// The outcome of reading ffprobe's JSON.
struct ProbeOutcome final {
  ProbedAudio audio;
  // Empty when the stream is admitted; else malformed_output or rejected.
  QString cause;
  QString message;
};

// Read ffprobe's `-of json` output for a file of `container` and check it
// against the admitted codecs, rates, channels and 600 seconds.
ProbeOutcome parseDecodeProbe(const QByteArray& output,
                              const QString& container);
// The fixed argument lists of §4, relative to the job directory.
QStringList decodeProbeArguments(const QString& container,
                                 const QString& sourceName);
QStringList decodeArguments(const QString& container, const QString& decoder,
                            const QString& sourceName);
// Whether the codec is one the format loses information in.
bool decodeLossySource(const QString& codec);
// A canonical 44-byte WAV header for 16-bit stereo 44,100 Hz PCM.
QByteArray decodedWavHeader(qint64 pcmBytes);
// Standard error for a result: at most 2 KiB, the source file and the job
// directory replaced.
QString decodeStderrExcerpt(const QByteArray& text, const QString& sourceName,
                            const QString& directory);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationAudioDecodeTests();
#endif

}  // namespace GroundzeroAutomation
