#include "automation_audio_decode.h"

#include "automation_audio.h"
#include "automation_audio_job.h"
#include "automation_files.h"
#include "automation_helper_launch.h"
#include "automation_runtime.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

namespace GroundzeroAutomation {
namespace {

constexpr qint64 CopyChunkBytes  = 4LL * 1024 * 1024;
constexpr int ProbeDeadlineMs    = 10000;
constexpr int DefaultDeadlineMs  = 120000;
constexpr int MinimumDeadlineMs  = 10000;
constexpr int MaximumDeadlineMs  = 600000;
constexpr double MaxSourceSecond = 600;
constexpr qint64 DecodedRate     = 44100;
// 600 s of 16-bit stereo 44,100 Hz PCM (contract w7-audio §4 step 4).
constexpr qint64 MaxDecodedBytes = 600LL * DecodedRate * 4;
constexpr int MaxHeaderBytes     = 64;
constexpr int StderrExcerptBytes = 2048;
const char DecodedFile[]         = "decoded.pcm";
const char DecodedWavFile[]      = "decoded.wav";

// One container family: its extensions, the demuxer ffmpeg is told, and the
// codecs it admits with the decoder named for each (contract w7-audio §4).
struct Container final {
  QString name;
  QStringList extensions;
  QString demuxer;
  std::vector<std::pair<QString, QString>> codecs;
};

const std::vector<Container>& containers() {
  static const std::vector<Container> table{
      {"mp3", {"mp3"}, "mp3", {{"mp3", "mp3float"}}},
      {"ogg",
       {"ogg", "oga", "opus"},
       "ogg",
       {{"vorbis", "vorbis"}, {"opus", "opus"}, {"flac", "flac"}}},
      {"flac", {"flac"}, "flac", {{"flac", "flac"}}},
      {"m4a", {"m4a"}, "mov", {{"aac", "aac"}, {"alac", "alac"}}},
      {"aac", {"aac"}, "aac", {{"aac", "aac"}}}};
  return table;
}

const Container& containerNamed(const QString& name) {
  for (const Container& container : containers())
    if (container.name == name) return container;
  throw Error("internal_error", "An audio container is not registered.",
              {{"container", name}});
}

QJsonObject stringSchema(int maximum) {
  return {{"type", "string"}, {"minLength", 1}, {"maxLength", maximum}};
}

QString hexOf(const QByteArray& digest) {
  return QString::fromLatin1(digest.toHex());
}

Error unavailable(const QString& reason, const QString& container) {
  return Error("decoder_unavailable",
               "Audio cannot be decoded now (" + reason + "). " +
                   configuredProgramHint(reason),
               {{"reason", reason}, {"container", container}});
}

// R-PROG-12 for a decode: the media tools are usable, contained and report a
// demuxer and a decoder for the container.
void requireDecodeTools(Context& context, const QString& container) {
  const QString reason = mediaToolsRunReason(context);
  if (!reason.isEmpty()) throw unavailable(reason, container);
  const MediaProbe& probe = *mediaProbeResult(context);
  const Container& spec   = containerNamed(container);
  bool decoder            = false;
  for (const auto& codec : spec.codecs)
    decoder = decoder || probe.decoders.contains(codec.second);
  if (!probe.demuxers.contains(spec.demuxer) || !decoder)
    throw unavailable("decoder_missing", container);
}

// ---------------------------------------------------------------------------
// The job.

enum class Phase { Copy, Probe, Decode };

class AudioDecodeJob final : public AudioProgramJob {
public:
  QString inputPath;
  QString extension;
  QString container;
  QString sourceName;
  Phase phase = Phase::Copy;

  QFile input;
  QFile output;
  QCryptographicHash hash{QCryptographicHash::Sha256};
  qint64 sourceBytes = 0;
  QByteArray header;
  QString sourceSha256;

  ProbedAudio probed;
  QString ffmpegSha256;
  QString versionLine;
  QString stderrExcerpt;
  QJsonObject resultObject;
  QJsonObject originObject;
  QString pcmSha256;

  QJsonValue result(Context& owner, const QJsonObject& params) override;
  DecodedAudio decoded() const;

protected:
  int advance() override;
  void releaseFiles() override {
    input.close();
    output.close();
  }

private:
  int copyStep();
  int probeStep();
  int decodeStep();
  ProgramRun programRun(const QString& kind, const QString& name,
                        const QStringList& arguments) const;
  void requireTools();
  void verify();
  QJsonObject buildResult(qint64 wavBytes, qint64 sampleCount) const;
};

ProgramRun AudioDecodeJob::programRun(const QString& kind, const QString& name,
                                      const QStringList& arguments) const {
  ProgramRun run;
  run.kind        = kind;
  run.refusalCode = "decoder_unavailable";
  run.program     = mediaProbeResult(*context)->tree.executablePath(name);
  run.arguments   = arguments;
  run.directory   = directory;
  return run;
}

// R-PROG-4: the pinned files are checked again before every run.
void AudioDecodeJob::requireTools() {
  requireDecodeTools(*context, container);
  const MediaProbe& probe = *mediaProbeResult(*context);
  ffmpegSha256            = probe.ffmpeg.sha256;
  versionLine             = probe.ffmpeg.versionLine;
}

int AudioDecodeJob::advance() {
  switch (phase) {
  case Phase::Copy:
    return copyStep();
  case Phase::Probe:
    return probeStep();
  case Phase::Decode:
    return decodeStep();
  }
  return -1;
}

// The private copy is written through the descriptor the approved open
// pinned, a chunk a step; the input file is never read again (§4 step 1).
int AudioDecodeJob::copyStep() {
  if (!input.isOpen()) {
    if (openApprovedFile(input, inputPath) != OpenResult::Opened) {
      fail("decoder_failed", "rejected", "prepare",
           "The audio source cannot be opened as a regular file.");
      return -1;
    }
    output.setFileName(QDir(directory).filePath(sourceName));
    if (!output.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
      fail("decoder_failed", "native", "prepare",
           "The private copy of the audio source cannot be created.");
      return -1;
    }
  }
  const QByteArray chunk = input.read(CopyChunkBytes);
  if (!chunk.isEmpty()) {
    sourceBytes += chunk.size();
    if (sourceBytes > AutomationAudioFileBytes) {
      fail("decoder_failed", "rejected", "prepare",
           "Audio source files are limited to 160 MiB.");
      return -1;
    }
    if (output.write(chunk) != chunk.size()) {
      fail("decoder_failed", "native", "prepare",
           "The private copy of the audio source cannot be written.");
      return -1;
    }
    hash.addData(chunk);
    if (header.size() < MaxHeaderBytes)
      header.append(chunk.left(MaxHeaderBytes - header.size()));
    return 0;
  }
  if (input.error() != QFileDevice::NoError || sourceBytes == 0 ||
      !output.flush()) {
    fail("decoder_failed", "rejected", "prepare",
         "The audio source is empty or cannot be read completely.");
    return -1;
  }
  input.close();
  output.close();
  sourceSha256 = hexOf(hash.result());
  if (!decodeMagicMatches(container, header)) {
    fail("decoder_failed", "rejected", "prepare",
         "The file does not begin as ." + extension + " audio does.");
    return -1;
  }
  phase = Phase::Probe;
  return 0;
}

int AudioDecodeJob::probeStep() {
  if (!hasProgram()) {
    requireTools();
    ProgramRun run = programRun(HelperKinds::ProgramFfprobe, "ffprobe",
                                decodeProbeArguments(container, sourceName));
    run.deadlineMs = ProbeDeadlineMs;
    startProgram(run);
    return AudioJobPollMs;
  }
  if (programRunning()) return AudioJobPollMs;
  if (!programCause().isEmpty()) {
    endForProgram("decoder_failed", "prepare", false, "ffprobe");
    return -1;
  }
  const ProbeOutcome outcome =
      parseDecodeProbe(program().standardOutput(), container);
  releaseProgram();
  if (!outcome.cause.isEmpty()) {
    fail("decoder_failed", outcome.cause, "prepare", outcome.message);
    return -1;
  }
  probed = outcome.audio;
  const MediaProbe& probe = *mediaProbeResult(*context);
  if (!probe.decoders.contains(probed.decoder))
    throw unavailable("decoder_missing", container);
  phase = Phase::Decode;
  return 0;
}

int AudioDecodeJob::decodeStep() {
  if (!hasProgram()) {
    requireTools();
    ProgramRun run = programRun(
        HelperKinds::ProgramFfmpeg, "ffmpeg",
        decodeArguments(container, probed.decoder, sourceName));
    run.deadlineMs  = remainingMs();
    run.outputFiles = {{DecodedFile, MaxDecodedBytes}};
    startProgram(run);
    return AudioJobPollMs;
  }
  if (programRunning()) return AudioJobPollMs;
  if (!programCause().isEmpty()) {
    endForProgram("decoder_failed", "decode", true, "ffmpeg");
    return -1;
  }
  stderrExcerpt =
      decodeStderrExcerpt(program().standardError(), sourceName, directory);
  releaseProgram();
  // The copy served the decoder only; its digest is in the result.
  QFile::remove(QDir(directory).filePath(sourceName));
  verify();
  return -1;
}

struct VerifiedWav final {
  QString problem;
  QString pcmSha256;
  qint64 wavBytes    = 0;
  qint64 sampleCount = 0;
};

// Write decoded.wav from decoded.pcm and read it back through the bounded
// WAV parser (§4 step 5). Touches only files of the job directory and runs on
// a pool thread.
VerifiedWav writeAndVerifyWav(const QString& directory) {
  VerifiedWav verified;
  const QString pcmPath = QDir(directory).filePath(DecodedFile);
  const QString wavPath = QDir(directory).filePath(DecodedWavFile);
  QFile pcm(pcmPath);
  if (!pcm.open(QIODevice::ReadOnly)) {
    verified.problem = "The decoder wrote no PCM.";
    return verified;
  }
  const qint64 size = pcm.size();
  if (size <= 0 || size % 4 != 0 || size > MaxDecodedBytes) {
    verified.problem =
        "The decoded PCM is empty, not whole stereo samples, or longer than "
        "600 s.";
    return verified;
  }
  QFile wav(wavPath);
  if (!wav.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
    verified.problem = "The decoded WAV cannot be created.";
    return verified;
  }
  QCryptographicHash digest(QCryptographicHash::Sha256);
  const QByteArray header = decodedWavHeader(size);
  bool written            = wav.write(header) == header.size();
  qint64 copied           = 0;
  while (written && copied < size) {
    const QByteArray chunk = pcm.read(CopyChunkBytes);
    if (chunk.isEmpty()) break;
    digest.addData(chunk);
    written = wav.write(chunk) == chunk.size();
    copied += chunk.size();
  }
  written = written && wav.flush();
  wav.close();
  pcm.close();
  QFile::remove(pcmPath);
  if (!written || copied != size) {
    verified.problem = "The decoded WAV cannot be written.";
    return verified;
  }
  QFile again(wavPath);
  if (!again.open(QIODevice::ReadOnly)) {
    verified.problem = "The decoded WAV cannot be read back.";
    return verified;
  }
  const QByteArray bytes = again.readAll();
  AutomationAudioInfo info;
  try {
    info = parseAutomationAudio(bytes);
  } catch (const Error& error) {
    verified.problem = "The decoded WAV does not parse: " + error.message;
    return verified;
  }
  verified.pcmSha256   = hexOf(digest.result());
  verified.wavBytes    = bytes.size();
  verified.sampleCount = info.sampleCount;
  if (info.container != "wav" || !info.canonical.isEmpty() ||
      info.sampleRate != DecodedRate || info.channels != 2 ||
      info.bitsPerSample != 16 || info.sampleCount * 4 != size ||
      QString::fromLatin1(info.pcmSha256) != verified.pcmSha256)
    verified.problem =
        "The decoded WAV does not hold the decoder's samples.";
  return verified;
}

QJsonObject AudioDecodeJob::buildResult(qint64 wavBytes,
                                        qint64 sampleCount) const {
  const double decodedSeconds = double(sampleCount) / DecodedRate;
  return {
      {"job_id", common.id},
      {"kind", common.kind},
      {"status", "completed"},
      {"label", "externally_generated"},
      {"source",
       QJsonObject{{"extension", extension},
                   {"container", container},
                   {"codec", probed.codec},
                   {"sample_rate", double(probed.sampleRate)},
                   {"channels", probed.channels},
                   {"duration_seconds", probed.durationSeconds >= 0
                                            ? probed.durationSeconds
                                            : decodedSeconds},
                   {"bytes", double(sourceBytes)},
                   {"sha256", sourceSha256}}},
      {"decoded", QJsonObject{{"sample_rate", int(DecodedRate)},
                              {"channels", 2},
                              {"bits_per_sample", 16},
                              {"sample_count", double(sampleCount)},
                              {"pcm_sha256", pcmSha256},
                              {"bytes", double(wavBytes)}}},
      {"lossy_source", decodeLossySource(probed.codec)},
      {"resampled", probed.sampleRate != DecodedRate},
      {"downmixed", probed.channels > 2},
      {"decoder", QJsonObject{{"ffmpeg_sha256", ffmpegSha256},
                              {"version_line", versionLine.left(256)},
                              {"decoder", probed.decoder}}},
      {"stderr_excerpt", stderrExcerpt}};
}

void AudioDecodeJob::verify() {
  const auto self =
      std::static_pointer_cast<AudioDecodeJob>(shared_from_this());
  const QString where = directory;
  offload([self, where]() -> std::function<void()> {
    const VerifiedWav verified = writeAndVerifyWav(where);
    return [self, verified]() {
      if (!verified.problem.isEmpty())
        return self->fail("decoder_failed", "malformed_output", "verify",
                          verified.problem);
      self->pcmSha256    = verified.pcmSha256;
      self->resultObject =
          self->buildResult(verified.wavBytes, verified.sampleCount);
      self->originObject = QJsonObject{
          {"kind", "decoded"},
          {"container", self->container},
          {"codec", self->probed.codec},
          {"source_sha256", self->sourceSha256},
          {"decoder_sha256", self->ffmpegSha256},
          {"lossy_source", decodeLossySource(self->probed.codec)}};
      self->end(AudioJobState::Completed);
    };
  });
}

QJsonValue AudioDecodeJob::result(Context&, const QJsonObject&) {
  if (!completed())
    throw Error("result_unavailable",
                state == AudioJobState::Running
                    ? "The job has not finished; poll job.status."
                    : "The job did not complete and has no result.",
                {{"status", statusText()}});
  return resultObject;
}

DecodedAudio AudioDecodeJob::decoded() const {
  return {QDir(directory).filePath(DecodedWavFile), pcmSha256, originObject};
}

}  // namespace

// ---------------------------------------------------------------------------
// Pure parts.

QString decodeContainerOf(const QString& extension) {
  for (const Container& container : containers())
    if (container.extensions.contains(extension.toLower()))
      return container.name;
  return {};
}

bool decodeMagicMatches(const QString& container, const QByteArray& header) {
  const auto at = [&header](int index) {
    return index < header.size() ? quint8(header.at(index)) : quint8(0);
  };
  if (container == "mp3")
    return header.startsWith("ID3") || (at(0) == 0xFF && (at(1) & 0xE0) == 0xE0);
  if (container == "ogg") return header.startsWith("OggS");
  if (container == "flac") return header.startsWith("fLaC");
  if (container == "m4a") {
    static const QList<QByteArray> brands{"M4A ", "mp42", "isom", "iso2"};
    return header.size() >= 12 && header.mid(4, 4) == "ftyp" &&
           brands.contains(header.mid(8, 4));
  }
  // An ADTS frame: twelve sync bits and layer 0.
  if (container == "aac") return at(0) == 0xFF && (at(1) & 0xF6) == 0xF0;
  return false;
}

bool decodeLossySource(const QString& codec) {
  static const QStringList lossy{"mp3", "vorbis", "opus", "aac"};
  return lossy.contains(codec);
}

QStringList decodeProbeArguments(const QString& container,
                                 const QString& sourceName) {
  return {"-v",
          "error",
          "-hide_banner",
          "-protocol_whitelist",
          "file",
          "-f",
          containerNamed(container).demuxer,
          "-select_streams",
          "a",
          "-show_entries",
          "stream=index,codec_name,sample_rate,channels,duration:"
          "format=format_name,duration",
          "-of",
          "json",
          sourceName};
}

QStringList decodeArguments(const QString& container, const QString& decoder,
                            const QString& sourceName) {
  return {"-nostdin",
          "-hide_banner",
          "-loglevel",
          "error",
          "-protocol_whitelist",
          "file",
          "-f",
          containerNamed(container).demuxer,
          "-c:a",
          decoder,
          "-i",
          sourceName,
          "-map",
          "0:a:0",
          "-vn",
          "-sn",
          "-dn",
          "-t",
          QString::number(int(MaxSourceSecond)),
          "-ac",
          "2",
          "-ar",
          QString::number(DecodedRate),
          "-f",
          "s16le",
          DecodedFile};
}

QByteArray decodedWavHeader(qint64 pcmBytes) {
  QByteArray header;
  const auto u32 = [&header](quint32 value) {
    for (int shift = 0; shift < 32; shift += 8)
      header.append(char((value >> shift) & 0xFF));
  };
  const auto u16 = [&header](quint16 value) {
    header.append(char(value & 0xFF));
    header.append(char((value >> 8) & 0xFF));
  };
  header.append("RIFF", 4);
  u32(quint32(36 + pcmBytes));
  header.append("WAVE", 4);
  header.append("fmt ", 4);
  u32(16);
  u16(1);
  u16(2);
  u32(quint32(DecodedRate));
  u32(quint32(DecodedRate * 4));
  u16(4);
  u16(16);
  header.append("data", 4);
  u32(quint32(pcmBytes));
  return header;
}

QString decodeStderrExcerpt(const QByteArray& text, const QString& sourceName,
                            const QString& directory) {
  QString excerpt = QString::fromUtf8(text.left(StderrExcerptBytes));
  excerpt.replace(QDir(directory).filePath(sourceName), "<source>");
  excerpt.replace(directory, "<job>");
  excerpt.replace(sourceName, "<source>");
  return excerpt;
}

ProbeOutcome parseDecodeProbe(const QByteArray& output,
                              const QString& container) {
  ProbeOutcome outcome;
  const auto malformed = [&outcome](const QString& message) {
    outcome.cause   = "malformed_output";
    outcome.message = message;
    return outcome;
  };
  const auto rejected = [&outcome](const QString& message) {
    outcome.cause   = "rejected";
    outcome.message = message;
    return outcome;
  };
  QJsonParseError parseError;
  const QJsonDocument document = QJsonDocument::fromJson(output, &parseError);
  if (parseError.error != QJsonParseError::NoError || !document.isObject())
    return malformed("ffprobe did not report JSON.");
  const QJsonObject root     = document.object();
  const QJsonArray streams   = root.value("streams").toArray();
  if (streams.isEmpty()) return rejected("The file has no audio stream.");
  const QJsonObject stream = streams.at(0).toObject();
  const QString codec      = stream.value("codec_name").toString();
  const Container& spec    = containerNamed(container);
  QString decoder;
  for (const auto& entry : spec.codecs)
    if (entry.first == codec) decoder = entry.second;
  if (decoder.isEmpty())
    return rejected("The first audio stream's codec (" + codec.left(32) +
                    ") is not admitted for ." + container + " audio.");
  const qint64 rate = stream.value("sample_rate").toString().toLongLong();
  const int channels = stream.value("channels").toInt();
  if (rate < 8000 || rate > 192000)
    return rejected("The sample rate is outside 8,000 to 192,000 Hz.");
  if (channels < 1 || channels > 8)
    return rejected("The channel count is outside 1 to 8.");
  bool known = false;
  double seconds = stream.value("duration").toString().toDouble(&known);
  if (!known)
    seconds = root.value("format")
                  .toObject()
                  .value("duration")
                  .toString()
                  .toDouble(&known);
  if (known && seconds > MaxSourceSecond)
    return rejected("The audio is longer than 600 seconds.");
  outcome.audio = {codec, decoder, rate, channels, known ? seconds : -1.0};
  return outcome;
}

// ---------------------------------------------------------------------------
// The tool.

QJsonArray audioDecodeOperations() {
  return {operation(
      "audio.decode",
      "Decode MP3, OGG, FLAC, M4A or AAC audio with the configured FFmpeg as "
      "a job; audio.import then takes the decoded WAV.",
      {{"path", stringSchema(4096)},
       {"deadline_ms", QJsonObject{{"type", "integer"},
                                   {"minimum", MinimumDeadlineMs},
                                   {"maximum", MaximumDeadlineMs}}}},
      {"path"}, true)};
}

QJsonValue automationDecodeAudio(Context& context, const QJsonObject& params) {
  const QString given    = requiredString(params, "path");
  const int deadline     = integerParam(params, "deadline_ms", MinimumDeadlineMs,
                                        MaximumDeadlineMs, DefaultDeadlineMs);
  const QString resolved = context.resolvePath(given, false);
  const QFileInfo info(resolved);
  const QString extension = info.suffix().toLower();
  const QString container = decodeContainerOf(extension);
  if (container.isEmpty()) {
    QJsonObject details{{"extension", extension}};
    if (QStringList{"wav", "aif", "aiff", "aifc"}.contains(extension))
      details.insert("next", "audio.import");
    throw Error("unsupported_format",
                "audio.decode admits .mp3, .ogg, .oga, .opus, .flac, .m4a and "
                ".aac files.",
                details);
  }
  if (!info.isFile() || info.isSymLink() || info.size() == 0)
    throw Error("invalid_asset", "The audio source is not a nonempty regular file.");
  if (info.size() > AutomationAudioFileBytes)
    throw Error("resource_limit", "Audio source files are limited to 160 MiB.");
  requireDecodeTools(context, container);
  JobRegistry& registry = jobRegistry(context);
  registry.admitAudio();
  auto job                = std::make_shared<AudioDecodeJob>();
  job->context            = &context;
  job->common.id          = registry.newJobId();
  job->common.kind        = "audio_decode";
  job->common.lane        = JobLane::Audio;
  job->common.executor    = "configured_program";
  job->common.submittedMs = registry.elapsedMs();
  job->common.request     = QJsonObject{{"path", given}, {"deadline_ms", deadline}};
  job->deadlineMs         = deadline;
  job->toolClass          = "media_tools";
  job->inputPath          = resolved;
  job->extension          = extension;
  job->container          = container;
  job->sourceName         = "source." + extension;
  context.markMutationStarted();
  job->prepareDirectory();
  registry.add(job);
  job->start();
  return job->record();
}

DecodedAudio decodedAudioOfJob(Context& context, const QString& jobId) {
  const auto found = retainedJobForResult(context, jobId);
  const auto job   = std::dynamic_pointer_cast<AudioDecodeJob>(found);
  if (!job)
    throw Error("unknown_job", "The job is not an audio_decode job.",
                {{"job_id", jobId}});
  if (!job->completed())
    throw Error("result_unavailable",
                "The decode job has not completed.",
                {{"job_id", jobId}, {"status", job->statusText()}});
  const DecodedAudio decoded = job->decoded();
  if (!QFileInfo(decoded.path).isFile())
    throw Error("artifacts_unavailable",
                "The decoded WAV of the job is no longer there.",
                {{"job_id", jobId}});
  return decoded;
}

}  // namespace GroundzeroAutomation
