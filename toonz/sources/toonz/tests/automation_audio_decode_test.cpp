#include "automation_audio.h"
#include "automation_audio_decode.h"

#include <QJsonArray>
#include <QJsonDocument>

#include <iostream>
#include <stdexcept>

namespace GroundzeroAutomation {
namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

QByteArray probeJson(const QString& codec, const QString& rate, int channels,
                     const QString& streamDuration,
                     const QString& formatDuration = QString()) {
  QJsonObject stream{{"index", 0},
                     {"codec_name", codec},
                     {"sample_rate", rate},
                     {"channels", channels}};
  if (!streamDuration.isEmpty()) stream.insert("duration", streamDuration);
  QJsonObject format{{"format_name", "mp3"}};
  if (!formatDuration.isEmpty()) format.insert("duration", formatDuration);
  return QJsonDocument(QJsonObject{{"programs", QJsonArray()},
                                   {"streams", QJsonArray{stream}},
                                   {"format", format}})
      .toJson(QJsonDocument::Compact);
}

void containersAndSignatures() {
  require(decodeContainerOf("mp3") == "mp3" && decodeContainerOf("MP3") == "mp3",
          "mp3 is not an admitted container");
  for (const char* extension : {"ogg", "oga", "opus"})
    require(decodeContainerOf(extension) == "ogg",
            "An Ogg extension is not the ogg container");
  require(decodeContainerOf("flac") == "flac" &&
              decodeContainerOf("m4a") == "m4a" &&
              decodeContainerOf("aac") == "aac",
          "An admitted extension is not recognised");
  for (const char* extension : {"wav", "aiff", "mp4", "wma", "mov", ""})
    require(decodeContainerOf(extension).isEmpty(),
            "An extension outside the list was admitted");

  require(decodeMagicMatches("mp3", "ID3\x04\x00") &&
              decodeMagicMatches("mp3", QByteArray("\xFF\xFB\x90\x00", 4)) &&
              !decodeMagicMatches("mp3", QByteArray("\xFF\x1B\x90\x00", 4)) &&
              !decodeMagicMatches("mp3", "RIFF"),
          "The mp3 signature is wrong");
  require(decodeMagicMatches("ogg", "OggS\x00\x02") &&
              !decodeMagicMatches("ogg", "fLaC"),
          "The Ogg signature is wrong");
  require(decodeMagicMatches("flac", "fLaC\x00") &&
              !decodeMagicMatches("flac", "OggS"),
          "The FLAC signature is wrong");
  QByteArray m4a(4, '\0');
  m4a.append("ftypM4A ");
  require(decodeMagicMatches("m4a", m4a), "The M4A brand was refused");
  QByteArray other(4, '\0');
  other.append("ftypqt  ");
  require(!decodeMagicMatches("m4a", other) &&
              !decodeMagicMatches("m4a", "ftyp"),
          "An unlisted brand or a short header was accepted");
  require(decodeMagicMatches("aac", QByteArray("\xFF\xF1\x50\x80", 4)) &&
              !decodeMagicMatches("aac", QByteArray("\xFF\xFB\x90\x00", 4)),
          "The ADTS sync is wrong (layer 0 only)");
  require(!decodeMagicMatches("mp3", QByteArray()),
          "An empty header matched a signature");
}

void probeReading() {
  const ProbeOutcome good =
      parseDecodeProbe(probeJson("mp3", "44100", 2, "12.5"), "mp3");
  require(good.cause.isEmpty() && good.audio.codec == "mp3" &&
              good.audio.decoder == "mp3float" &&
              good.audio.sampleRate == 44100 && good.audio.channels == 2 &&
              good.audio.durationSeconds == 12.5,
          "A plain mp3 probe was not read");
  const ProbeOutcome fromFormat =
      parseDecodeProbe(probeJson("aac", "48000", 1, "", "3.25"), "aac");
  require(fromFormat.cause.isEmpty() && fromFormat.audio.durationSeconds == 3.25,
          "The format duration was not used when the stream gives none");
  const ProbeOutcome unknown =
      parseDecodeProbe(probeJson("opus", "48000", 2, ""), "ogg");
  require(unknown.cause.isEmpty() && unknown.audio.durationSeconds < 0 &&
              unknown.audio.decoder == "opus",
          "An unknown duration was refused");
  require(parseDecodeProbe(probeJson("alac", "44100", 2, "1"), "m4a")
                  .audio.decoder == "alac",
          "alac in m4a has no decoder");

  struct Refusal final {
    QByteArray output;
    QString container;
    QString cause;
    const char* message;
  };
  const Refusal refusals[] = {
      {probeJson("pcm_s16le", "44100", 2, "1"), "ogg", "rejected",
       "A codec outside the container's list was admitted"},
      {probeJson("aac", "44100", 2, "1"), "mp3", "rejected",
       "A codec of another container was admitted"},
      {probeJson("mp3", "7999", 2, "1"), "mp3", "rejected",
       "A sample rate under 8,000 Hz was admitted"},
      {probeJson("mp3", "192001", 2, "1"), "mp3", "rejected",
       "A sample rate over 192,000 Hz was admitted"},
      {probeJson("mp3", "44100", 9, "1"), "mp3", "rejected",
       "Nine channels were admitted"},
      {probeJson("mp3", "44100", 0, "1"), "mp3", "rejected",
       "No channels were admitted"},
      {probeJson("mp3", "44100", 2, "600.5"), "mp3", "rejected",
       "Audio over 600 seconds was admitted"},
      {QJsonDocument(QJsonObject{{"streams", QJsonArray()}})
           .toJson(QJsonDocument::Compact),
       "mp3", "rejected", "A file with no audio stream was admitted"},
      {"not json", "mp3", "malformed_output", "Malformed output was admitted"},
      {"[1,2]", "mp3", "malformed_output", "A JSON array was admitted"},
      {QByteArray(), "mp3", "malformed_output", "Empty output was admitted"}};
  for (const Refusal& refusal : refusals) {
    const ProbeOutcome outcome =
        parseDecodeProbe(refusal.output, refusal.container);
    require(outcome.cause == refusal.cause && !outcome.message.isEmpty(),
            refusal.message);
  }
  require(parseDecodeProbe(probeJson("mp3", "44100", 2, "600"), "mp3")
              .cause.isEmpty(),
          "Exactly 600 seconds was refused");
}

void argumentLists() {
  const QStringList probe = decodeProbeArguments("m4a", "source.m4a");
  require(probe ==
              QStringList({"-v", "error", "-hide_banner", "-protocol_whitelist",
                           "file", "-f", "mov", "-select_streams", "a",
                           "-show_entries",
                           "stream=index,codec_name,sample_rate,channels,"
                           "duration:format=format_name,duration",
                           "-of", "json", "source.m4a"}),
          "The ffprobe argument list differs from the contract");
  const QStringList decode = decodeArguments("ogg", "vorbis", "source.oga");
  require(decode ==
              QStringList({"-nostdin", "-hide_banner", "-loglevel", "error",
                           "-protocol_whitelist", "file", "-f", "ogg", "-c:a",
                           "vorbis", "-i", "source.oga", "-map", "0:a:0",
                           "-vn", "-sn", "-dn", "-t", "600", "-ac", "2", "-ar",
                           "44100", "-f", "s16le", "decoded.pcm"}),
          "The ffmpeg argument list differs from the contract");
  for (const QString& argument : decode + probe)
    require(!argument.contains('/') || argument.startsWith("stream="),
            "An argument names a path");
}

void lossyCodecs() {
  for (const char* codec : {"mp3", "vorbis", "opus", "aac"})
    require(decodeLossySource(codec), "A lossy codec was called lossless");
  for (const char* codec : {"flac", "alac"})
    require(!decodeLossySource(codec), "A lossless codec was called lossy");
}

void wavHeader() {
  const QByteArray header = decodedWavHeader(8);
  require(header.size() == 44, "The decoded WAV header is not 44 bytes");
  QByteArray file = header;
  file.append(QByteArray("\x01\x00\xFF\xFF\x02\x00\xFE\xFF", 8));
  const AutomationAudioInfo info = parseAutomationAudio(file);
  require(info.container == "wav" && info.sampleRate == 44100 &&
              info.channels == 2 && info.bitsPerSample == 16 &&
              info.sampleCount == 2 && info.canonical.isEmpty(),
          "The decoded WAV header is not 16-bit stereo 44,100 Hz PCM");
}

void stderrExcerpts() {
  const QString excerpt = decodeStderrExcerpt(
      "[mp3 @ 0x1] Error in /jobs/job_1/source.mp3\nsource.mp3: failed\n",
      "source.mp3", "/jobs/job_1");
  require(!excerpt.contains("/jobs/") && !excerpt.contains("source.mp3") &&
              excerpt.contains("<source>"),
          "A path was left in the standard error excerpt");
  require(decodeStderrExcerpt(QByteArray(5000, 'x'), "source.mp3", "/jobs/a")
                  .size() == 2048,
          "The standard error excerpt is not 2 KiB");
}

}  // namespace

void runAutomationAudioDecodeTests() {
  containersAndSignatures();
  probeReading();
  argumentLists();
  lossyCodecs();
  wavHeader();
  stderrExcerpts();
  std::cout << "automation-audio-decode-test: containers, probe, arguments, "
               "WAV header PASS\n";
}

}  // namespace GroundzeroAutomation
