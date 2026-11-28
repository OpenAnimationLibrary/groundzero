#include "automation_media.h"
#include "automation_helper_launch.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace GroundzeroAutomation {
namespace {

constexpr qint64 HashChunkBytes = 1024 * 1024;
// ffprobe decodes every frame to count them: 17.7 ms a frame single-threaded
// for 2048 x 2048 full-frame noise on Apple M-series, so 40 ms a frame on top
// of the policy's fixed deadline for the hashes and the probe's start.
constexpr qint64 ProbeMsPerFrame = 40;

bool ratesMatch(double actual, double expected) {
  return std::isfinite(actual) && actual > 0 &&
         std::abs(actual - expected) <= std::max(0.000001, expected * 0.000006);
}

double rate(const QString& text) {
  const QStringList parts = text.split('/');
  if (parts.size() != 2) return 0;
  bool validNumerator = false, validDenominator = false;
  const double numerator   = parts[0].toDouble(&validNumerator);
  const double denominator = parts[1].toDouble(&validDenominator);
  if (!validNumerator || !validDenominator || denominator <= 0) return 0;
  return numerator / denominator;
}

// The two integers of an "n/d" rate as ffprobe wrote them.
QJsonObject rateFraction(const QString& text) {
  const QStringList parts = text.split('/');
  bool validNumerator = false, validDenominator = false;
  const qint64 numerator   = parts.value(0).toLongLong(&validNumerator);
  const qint64 denominator = parts.value(1).toLongLong(&validDenominator);
  if (parts.size() != 2 || !validNumerator || !validDenominator ||
      numerator <= 0 || denominator <= 0)
    return {};
  return {{"numerator", double(numerator)}, {"denominator", double(denominator)}};
}

bool validStream(const QJsonObject& stream,
                 const MovieVerificationConfig& config) {
  return stream.value("codec_type").toString() == "video" &&
         stream.value("pix_fmt").toString() == "yuv420p" &&
         !stream.value("codec_name").toString().isEmpty() &&
         stream.value("width").toInt() == config.width &&
         stream.value("height").toInt() == config.height;
}

bool validDuration(double duration, double expected) {
  // MP4 movie timescales can round container duration to one millisecond.
  return std::isfinite(duration) && duration > 0 &&
         std::abs(duration - expected) <= std::max(0.0011, expected * 0.000006);
}

// The one stream of `type`, or an empty object when there is none or more.
QJsonObject onlyStream(const QJsonArray& streams, const char* type) {
  QJsonObject found;
  int count = 0;
  for (const QJsonValue& value : streams) {
    const QJsonObject stream = value.toObject();
    if (stream.value("codec_type").toString() != type) continue;
    found = stream;
    ++count;
  }
  return count == 1 ? found : QJsonObject();
}

QJsonObject movieTiming(const QJsonObject& stream, const QString& durationText,
                        const MovieVerificationConfig& config) {
  bool validCount = false, durationParsed = false;
  const int count =
      stream.value("nb_read_frames").toString().toInt(&validCount);
  const double fps = rate(stream.value("avg_frame_rate").toString());
  if (!validCount || count != config.frameCount ||
      !ratesMatch(fps, config.frameRate))
    return {};
  const double duration = durationText.toDouble(&durationParsed);
  if (!durationParsed || !validDuration(duration, double(count) / fps))
    return {};
  return {{"frame_count", count},
          {"frame_rate", fps},
          {"frame_rate_rational",
           rateFraction(stream.value("avg_frame_rate").toString())},
          {"duration_seconds", duration}};
}

// The audio stream of a movie that must carry one: the muxer's default
// codec, the mix's rate and channels, and a duration within one AAC frame
// and one video frame of the video's.
QJsonObject audioMetadata(const QJsonObject& stream, double videoDuration,
                          const MovieVerificationConfig& config) {
  bool rateParsed = false, durationParsed = false;
  const int sampleRate =
      stream.value("sample_rate").toString().toInt(&rateParsed);
  const double duration =
      stream.value("duration").toString().toDouble(&durationParsed);
  const double tolerance =
      1024.0 / config.audioSampleRate + 1.0 / config.frameRate;
  if (stream.value("codec_name").toString() != config.audioCodec ||
      !rateParsed || sampleRate != config.audioSampleRate ||
      stream.value("channels").toInt() != config.audioChannels ||
      !durationParsed || !std::isfinite(duration) || duration <= 0 ||
      std::abs(duration - videoDuration) > tolerance)
    return {};
  return {{"codec", config.audioCodec},
          {"sample_rate", sampleRate},
          {"channels", config.audioChannels},
          {"duration_seconds", duration}};
}

bool validContainer(const QJsonObject& format) {
  const QStringList brands{"isom", "iso2", "iso3", "iso4", "iso5",
                           "iso6", "mp41", "mp42", "avc1"};
  return format.value("format_name").toString().split(',').contains("mp4") &&
         brands.contains(
             format.value("tags").toObject().value("major_brand").toString());
}

QJsonObject movieMetadata(const QByteArray& bytes,
                          const MovieVerificationConfig& config) {
  QJsonParseError error;
  const QJsonDocument document = QJsonDocument::fromJson(bytes, &error);
  if (error.error != QJsonParseError::NoError || !document.isObject())
    return {};
  const QJsonObject object = document.object();
  const QJsonArray streams = object.value("streams").toArray();
  // Exactly one video stream, and one audio stream only when expected.
  if (streams.size() != (config.expectsAudio() ? 2 : 1)) return {};
  const QJsonObject stream = onlyStream(streams, "video");
  if (stream.isEmpty() || !validStream(stream, config)) return {};
  const QJsonObject format = object.value("format").toObject();
  if (!validContainer(format)) return {};
  // An audio stream can outlast the video, so the video's own duration
  // is checked then, not the container's.
  QJsonObject metadata = movieTiming(
      stream,
      (config.expectsAudio() ? stream : format).value("duration").toString(),
      config);
  if (metadata.isEmpty()) return {};
  QJsonValue audio(false);
  if (config.expectsAudio()) {
    const QJsonObject track = audioMetadata(
        onlyStream(streams, "audio"),
        metadata.value("duration_seconds").toDouble(), config);
    if (track.isEmpty()) return {};
    audio = track;
  }
  metadata.insert("width", config.width);
  metadata.insert("height", config.height);
  metadata.insert("codec", stream.value("codec_name"));
  metadata.insert("pixel_format", "yuv420p");
  metadata.insert("audio", audio);
  metadata.insert("alpha", "opaque");
  metadata.insert("matte", "black");
  metadata.insert("container", "mp4");
  metadata.insert("major_brand",
                  format.value("tags").toObject().value("major_brand"));
  return metadata;
}

class Verification final : public MovieVerification,
                           public std::enable_shared_from_this<Verification> {
  MovieVerificationConfig m_config;
  MovieVerificationCompletion m_completion;
  const HelperPolicy& m_policy = helperPolicy(HelperKinds::MovieProbe);
  QProcess m_process;
  QTimer m_deadline;
  QFile m_file;
  QCryptographicHash m_hash{QCryptographicHash::Sha256};
  QByteArray m_stdout, m_stderr, m_initialHash;
  QJsonObject m_metadata;
  QString m_failure;
  qint64 m_size     = 0;
  qint64 m_hashed   = 0;
  bool m_secondHash = false;
  bool m_done       = false;
  bool m_forced     = false;

public:
  Verification(MovieVerificationConfig config,
               MovieVerificationCompletion completion)
      : m_config(std::move(config)), m_completion(std::move(completion)) {}

  void start() {
    const auto weak = weak_from_this();
    QObject::connect(&m_deadline, &QTimer::timeout, &m_process, [weak]() {
      if (auto self = weak.lock()) self->abort("Movie verification timed out.");
    });
    QObject::connect(&m_process, &QProcess::readyReadStandardOutput, &m_process,
                     [weak]() {
                       if (auto self = weak.lock()) self->collect();
                     });
    QObject::connect(&m_process, &QProcess::readyReadStandardError, &m_process,
                     [weak]() {
                       if (auto self = weak.lock()) self->collect();
                     });
    QObject::connect(
        &m_process, &QProcess::errorOccurred, &m_process,
        [weak](QProcess::ProcessError error) {
          if (error == QProcess::FailedToStart)
            if (auto self = weak.lock())
              self->finish("Cannot start the configured ffprobe executable.");
        });
    QObject::connect(&m_process,
                     qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                     &m_process, [weak](int code, QProcess::ExitStatus status) {
                       if (auto self = weak.lock()) self->probed(code, status);
                     });
    m_deadline.setSingleShot(true);
    m_deadline.start(int(std::min<qint64>(
        qint64(m_policy.deadlineMs) +
            qint64(std::max(0, m_config.frameCount)) * ProbeMsPerFrame,
        std::numeric_limits<int>::max())));
    beginHash();
  }

  void cancel() override { abort("Movie verification canceled."); }
  bool forcedExit() const override { return m_forced; }

private:
  bool validFile() const {
    const QFileInfo info(m_config.moviePath);
    return info.isFile() && !info.isSymLink() && info.size() > 0 &&
           info.size() <= m_config.maximumBytes &&
           info.canonicalFilePath() == QDir::cleanPath(m_config.moviePath);
  }

  void beginHash() {
    if (m_done) return;
    if (!validFile())
      return finish("The movie is missing or outside its owned file bounds.");
    const qint64 size = QFileInfo(m_config.moviePath).size();
    if (m_secondHash && size != m_size)
      return finish("The movie changed during verification.");
    m_size   = size;
    m_hashed = 0;
    m_hash.reset();
    m_file.setFileName(m_config.moviePath);
    if (!m_file.open(QIODevice::ReadOnly))
      return finish("Cannot read the rendered movie.");
    scheduleHash();
  }

  void scheduleHash() {
    const auto weak = weak_from_this();
    QTimer::singleShot(0, &m_process, [weak]() {
      if (auto self = weak.lock()) self->hashChunk();
    });
  }

  void hashChunk() {
    if (m_done) return;
    const QByteArray bytes = m_file.read(HashChunkBytes);
    m_hashed += bytes.size();
    if (m_file.error() != QFileDevice::NoError || m_hashed > m_size)
      return finish("Cannot read a stable complete movie file.");
    m_hash.addData(bytes);
    if (!m_file.atEnd()) return scheduleHash();
    m_file.close();
    if (m_hashed != m_size || !validFile())
      return finish("The movie changed while its hash was calculated.");
    if (m_secondHash) return checked();
    m_initialHash = m_hash.result().toHex();
    probe();
  }

  void probe() {
#ifdef _WIN32
    const QString executable = "ffprobe.exe";
#else
    const QString executable = "ffprobe";
#endif
    const QString program =
        QDir(m_config.mediaToolsDirectory).filePath(executable);
    const QStringList arguments{
        "-v",
        "error",
        "-count_frames",
        "-show_entries",
        "stream=codec_type,codec_name,pix_fmt,width,height,nb_read_frames,avg_"
        "frame_rate,sample_rate,channels,duration:format=format_name,duration:"
        "format_tags=major_brand",
        "-of",
        "json",
        m_config.moviePath};
    HelperLaunch launch;
    launch.kind          = HelperKinds::MovieProbe;
    launch.program       = program;
    launch.arguments     = arguments;
    launch.readPaths     = QStringList{m_config.moviePath};
    launch.standardError = true;
    try {
      startHelper(m_process, launch);
    } catch (const Error&) {
      // The sandbox cannot name a program that is not there.
      finish("Cannot start the configured ffprobe executable.");
    }
  }

  void collect() {
    m_process.setReadChannel(QProcess::StandardOutput);
    m_stdout += m_process.read(
        std::max<qint64>(0, m_policy.outputBytes + 1 - m_stdout.size()));
    m_process.setReadChannel(QProcess::StandardError);
    m_stderr += m_process.read(
        std::max<qint64>(0, m_policy.outputBytes + 1 - m_stderr.size()));
    if (m_stdout.size() > m_policy.outputBytes ||
        m_stderr.size() > m_policy.outputBytes)
      abort("The movie probe exceeded its diagnostic output bound.");
  }

  void probed(int code, QProcess::ExitStatus status) {
    if (m_done) return;
    collect();
    if (!m_failure.isEmpty()) return finish(m_failure);
    if (status != QProcess::NormalExit || code != 0)
      return finish("ffprobe could not decode the complete rendered movie.");
    m_metadata = movieMetadata(m_stdout, m_config);
    if (m_metadata.isEmpty())
      return finish(
          "Decoded movie streams, dimensions, frame count, timing, or format "
          "differ.");
    m_secondHash = true;
    beginHash();
  }

  void checked() {
    if (m_hash.result().toHex() != m_initialHash)
      return finish("The rendered movie changed during the independent probe.");
    m_metadata.insert("sha256", QString::fromLatin1(m_initialHash));
    m_metadata.insert("size_bytes", double(m_size));
    finish({});
  }

  // The first reason stands: a cancel that arrives while the timed-out probe
  // is being killed does not turn the timeout into a cancellation.
  void abort(const QString& error) {
    if (m_done || !m_failure.isEmpty()) return;
    m_failure = error;
    if (m_process.state() != QProcess::NotRunning) {
      m_forced = true;
      m_process.kill();
    } else
      finish(error);
  }

  void finish(const QString& error) {
    if (m_done) return;
    m_done = true;
    m_deadline.stop();
    m_file.close();
    const auto self = shared_from_this();
    QTimer::singleShot(0, &m_process, [self, error]() {
      auto completion = std::move(self->m_completion);
      completion(error.isEmpty() ? self->m_metadata : QJsonObject{}, error);
    });
  }
};

}  // namespace

std::shared_ptr<MovieVerification> startMovieVerification(
    MovieVerificationConfig config, MovieVerificationCompletion completion) {
  auto verification =
      std::make_shared<Verification>(std::move(config), std::move(completion));
  verification->start();
  return verification;
}

}  // namespace GroundzeroAutomation
