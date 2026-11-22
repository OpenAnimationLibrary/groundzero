#include "automation_audio.h"
#include "automation.h"

#include "tdoubleparam.h"
#include "tdoublekeyframe.h"
#include "toutputproperties.h"
#include "toonz/sceneproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsoundcolumn.h"
#include "toonz/txshsoundlevel.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QImage>
#include <QJsonDocument>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace GroundzeroAutomation {
namespace {

constexpr int MaxGainKeys           = 4096;
constexpr int MaxFrame              = 1000000;
constexpr int DefaultBuckets        = 512;
constexpr int MaxImageBuckets       = 2048;
constexpr int DefaultImageHeight    = 128;
constexpr qint64 MaxWaveformBytes   = 1024 * 1024;
constexpr qint64 MaxImageBytes      = 4 * 1024 * 1024;
const char* const NormalizationRule = "full_scale_permille";

[[noreturn]] void invalid(const QString& message, QJsonObject details = {}) {
  throw Error("invalid_params", message, details);
}

[[noreturn]] void outsideGainProfile(const QString& reason,
                                     QJsonObject details = {}) {
  details.insert("reason", reason);
  throw Error("unsupported_level",
              "A sound column gain curve is outside the profile: a default "
              "of 1, no cycle and at most 4096 constant or linear keys at "
              "frames 0 through 1000000 with values 0 through 1.",
              details);
}

QString interpolationName(TDoubleKeyframe::Type type) {
  return type == TDoubleKeyframe::Constant ? "constant" : "linear";
}

// ---------------------------------------------------------------------------
// audio.gain.set

struct GainKey final {
  int frame;
  double value;
  TDoubleKeyframe::Type type;
};

std::vector<GainKey> readGainKeys(const QJsonObject& params) {
  const QJsonArray keys = params.value("keys").toArray();
  std::vector<GainKey> result;
  result.reserve(keys.size());
  for (int index = 0; index < keys.size(); ++index) {
    const QJsonObject key = keys.at(index).toObject();
    const int frame       = key.value("frame").toInt();
    if (!result.empty() && frame <= result.back().frame)
      invalid("Gain key frames must increase strictly.",
              {{"reason", "keys_not_increasing"}, {"index", index}});
    const bool constant = key.value("interpolation").toString() == "constant";
    result.push_back(
        {frame, key.value("value").toDouble(),
         constant ? TDoubleKeyframe::Constant : TDoubleKeyframe::Linear});
  }
  return result;
}

QJsonArray gainKeysJson(const std::vector<GainKey>& keys) {
  QJsonArray result;
  for (const GainKey& key : keys)
    result.append(QJsonObject{{"frame", key.frame},
                              {"interpolation", interpolationName(key.type)},
                              {"value", key.value}});
  return result;
}

void writeCurve(TDoubleParam& curve, const std::vector<GainKey>& keys) {
  curve.clearKeyframes();
  for (const GainKey& key : keys) {
    TDoubleKeyframe keyframe(key.frame, key.value);
    keyframe.m_type = key.type;
    curve.setKeyframe(keyframe);
  }
}

// ---------------------------------------------------------------------------
// audio.waveform

struct WaveformRequest final {
  bool source     = true;
  int buckets     = DefaultBuckets;
  bool image      = false;
  int imageHeight = DefaultImageHeight;
};

void requireAbsent(const QJsonObject& params, const QStringList& names,
                   const QString& kind) {
  for (const QString& name : names)
    if (params.contains(name))
      invalid(name + " does not apply to target_kind " + kind + ".",
              {{"field", name}, {"reason", "field_not_for_target"}});
}

WaveformRequest readWaveformRequest(const QJsonObject& params) {
  WaveformRequest request;
  request.source = params.value("target_kind").toString() == "source";
  if (request.source) {
    requireAbsent(params, {"start_frame", "end_frame"}, "source");
    requiredString(params, "level_id");
  } else {
    requireAbsent(params, {"level_id"}, "mix");
    if (!params.contains("start_frame") || !params.contains("end_frame"))
      invalid("target_kind mix needs start_frame and end_frame.",
              {{"reason", "missing_field"}});
  }
  request.buckets = params.value("bucket_count").toInt(DefaultBuckets);
  request.image   = params.value("include_image").toBool(false);
  if (params.contains("image_height") && !request.image)
    invalid("image_height applies only with include_image true.",
            {{"field", "image_height"}, {"reason", "field_not_for_target"}});
  request.imageHeight = params.value("image_height").toInt(DefaultImageHeight);
  if (request.image && request.buckets > MaxImageBuckets)
    invalid("include_image admits at most 2048 buckets.",
            {{"bucket_count", request.buckets}});
  return request;
}

struct WaveformTrack final {
  TSoundTrackP track;
  qint64 firstSample = 0;
};

WaveformTrack waveformTrack(Document& document, const QJsonObject& params,
                            bool source) {
  if (source) {
    TXshSoundLevel* level =
        automationSoundSource(document, requiredString(params, "level_id"));
    return {level->getSoundTrack(), 0};
  }
  const int start = params.value("start_frame").toInt();
  const TSoundTrackP mix =
      automationOfflineMix(document, start, params.value("end_frame").toInt())
          .track;
  const double perFrame =
      mix->getSampleRate() /
      document.scene->getProperties()->getOutputProperties()->getFrameRate();
  return {mix, qint64(start * perFrame)};
}

// Round value * 1000 / scale half away from zero, exactly.
int permille(qint64 value, qint64 scale) {
  const qint64 rounded = (std::llabs(value) * 1000 + scale / 2) / scale;
  return int(value < 0 ? -rounded : rounded);
}

// A sample reader for one native format: the sample as an integer at its
// full-scale denominator, or as a float.
class SampleReader final {
public:
  explicit SampleReader(const TSoundTrackP& track)
      : m_raw(track->getRawData())
      , m_bits(track->getBitPerSample())
      , m_type(track->getSampleType()) {}

  bool isFloat() const { return m_type == TSound::FLOAT; }

  qint64 scale() const { return qint64(1) << (m_bits - 1); }

  qint64 integer(qint64 index) const {
    if (m_bits == 8)
      return m_type == TSound::UINT
                 ? int(m_raw[index]) - 128
                 : int(static_cast<signed char>(m_raw[index]));
    if (m_bits == 16) {
      qint16 sample = 0;
      std::memcpy(&sample, m_raw + index * 2, 2);
      return sample;
    }
    const UCHAR* bytes = m_raw + index * 3;
    qint64 sample      = bytes[0] | bytes[1] << 8 | bytes[2] << 16;
    return (sample & 0x800000) ? sample - 0x1000000 : sample;
  }

  float floating(qint64 index) const {
    float sample = 0;
    std::memcpy(&sample, m_raw + index * 4, 4);
    return sample;
  }

  // Every sample converts to double exactly; minimum and maximum are found
  // on those values and only then rounded.
  int toPermille(double value) const {
    return isFloat() ? int(std::lround(value * 1000.0))
                     : permille(qint64(value), scale());
  }

  double value(qint64 index) const {
    return isFloat() ? double(floating(index)) : double(integer(index));
  }

private:
  const UCHAR* m_raw;
  int m_bits;
  int m_type;
};

struct Bucket final {
  std::vector<int> minimum;
  std::vector<int> maximum;
};

// Bucket b holds samples [b * N / B, (b + 1) * N / B), with B at most N.
std::vector<Bucket> waveformBuckets(const TSoundTrackP& track, int count) {
  const SampleReader reader(track);
  const qint64 samples = track->getSampleCount();
  const int channels   = track->getChannelCount();
  std::vector<Bucket> result(count);
  for (int bucket = 0; bucket < count; ++bucket) {
    const qint64 first = qint64(bucket) * samples / count;
    const qint64 end   = qint64(bucket + 1) * samples / count;
    for (int channel = 0; channel < channels; ++channel) {
      double low = reader.value(first * channels + channel), high = low;
      for (qint64 sample = first + 1; sample < end; ++sample) {
        const double value = reader.value(sample * channels + channel);
        low                = std::min(low, value);
        high               = std::max(high, value);
      }
      result[bucket].minimum.push_back(reader.toPermille(low));
      result[bucket].maximum.push_back(reader.toPermille(high));
    }
  }
  return result;
}

QJsonArray bucketsJson(const std::vector<Bucket>& buckets) {
  QJsonArray result;
  for (const Bucket& bucket : buckets) {
    QJsonArray minimum, maximum;
    for (int value : bucket.minimum) minimum.append(value);
    for (int value : bucket.maximum) maximum.append(value);
    result.append(
        QJsonObject{{"max_permille", maximum}, {"min_permille", minimum}});
  }
  return result;
}

// One band per channel, top to bottom; full scale spans each band's height.
QJsonObject waveformImage(const std::vector<Bucket>& buckets, int channels,
                          int height) {
  QImage image(int(buckets.size()), height, QImage::Format_ARGB32);
  image.fill(QColor(255, 255, 255));
  const QRgb ink = qRgb(32, 32, 32);
  for (int channel = 0; channel < channels; ++channel) {
    const int top  = channel * height / channels;
    const int rows = (channel + 1) * height / channels - top;
    auto row       = [&](int value) {
      const int clamped = std::clamp(value, -1000, 1000);
      return top + (1000 - clamped) * (rows - 1) / 2000;
    };
    for (int x = 0; x < int(buckets.size()); ++x)
      for (int y = row(buckets[x].maximum[channel]);
           y <= row(buckets[x].minimum[channel]); ++y)
        image.setPixel(x, y, ink);
  }
  QByteArray png;
  QBuffer buffer(&png);
  if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG"))
    throw Error("native_error", "Cannot encode the waveform image.");
  if (png.size() > MaxImageBytes)
    throw Error("resource_limit", "The waveform image exceeds 4 MiB.");
  return {{"mimeType", "image/png"},
          {"data", QString::fromLatin1(png.toBase64())}};
}

}  // namespace

void requireAutomationGainProfile(const TDoubleParam& curve) {
  if (curve.getDefaultValue() != 1.0)
    outsideGainProfile("gain_default", {{"default", curve.getDefaultValue()}});
  if (curve.isCycleEnabled()) outsideGainProfile("gain_cycle");
  if (curve.getKeyframeCount() > MaxGainKeys)
    outsideGainProfile("gain_keys_limit",
                       {{"key_count", curve.getKeyframeCount()}});
  for (int index = 0; index < curve.getKeyframeCount(); ++index) {
    const TDoubleKeyframe& key = curve.getKeyframe(index);
    const bool keyType         = key.m_type == TDoubleKeyframe::Constant ||
                                 key.m_type == TDoubleKeyframe::Linear;
    if (!keyType || key.m_step != 1)
      outsideGainProfile("gain_interpolation", {{"index", index}});
    if (key.m_frame != std::floor(key.m_frame) || key.m_frame < 0 ||
        key.m_frame > MaxFrame || !(key.m_value >= 0 && key.m_value <= 1))
      outsideGainProfile("gain_key_range", {{"index", index}});
  }
}

QJsonArray automationGainKeys(const TDoubleParam& curve) {
  QJsonArray keys;
  for (int index = 0; index < curve.getKeyframeCount(); ++index) {
    const TDoubleKeyframe& key = curve.getKeyframe(index);
    keys.append(QJsonObject{{"frame", int(key.m_frame)},
                            {"interpolation", interpolationName(key.m_type)},
                            {"value", key.m_value}});
  }
  return keys;
}

QString automationGainSha256(const TDoubleParam& curve) {
  QJsonArray keys;
  for (int index = 0; index < curve.getKeyframeCount(); ++index) {
    const TDoubleKeyframe& key = curve.getKeyframe(index);
    keys.append(QJsonArray{key.m_frame, key.m_value, int(key.m_type)});
  }
  const QJsonObject value{{"default", curve.getDefaultValue()}, {"keys", keys}};
  return QString::fromLatin1(
      QCryptographicHash::hash(
          QJsonDocument(value).toJson(QJsonDocument::Compact),
          QCryptographicHash::Sha256)
          .toHex());
}

QJsonValue setAutomationGain(Context& context, const QJsonObject& params) {
  Document& document = automationAudioDocument(context, params);
  requireAutomationAudioRate(*document.scene);
  const QString id        = requiredString(params, "column_id");
  TXshSoundColumn* column = automationSoundColumn(document, id);
  requireAutomationSoundEditable(document, column);
  const std::vector<GainKey> keys = readGainKeys(params);
  TDoubleParam& curve             = *column->getVolumeCurve();
  const QJsonArray previous       = automationGainKeys(curve);
  const QJsonArray requested      = gainKeysJson(keys);
  const bool changed              = previous != requested;
  if (changed) {
    context.markMutationStarted();
    writeCurve(curve, keys);
    if (automationGainKeys(curve) != requested)
      throw Error("native_error",
                  "The native volume curve did not store the exact keys.");
  }
  return QJsonObject{{"changed", changed},
                     {"column_id", id},
                     {"gain_sha256", automationGainSha256(curve)},
                     {"key_count", curve.getKeyframeCount()},
                     {"older_reader_compatible", !curve.hasKeyframes()},
                     {"previous_keys", previous}};
}

QJsonValue automationWaveform(Context& context, const QJsonObject& params) {
  Document& document            = automationAudioDocument(context, params);
  const WaveformRequest request = readWaveformRequest(params);
  const WaveformTrack target = waveformTrack(document, params, request.source);
  const TSoundTrackP& track  = target.track;
  const qint64 samples       = track->getSampleCount();
  const int count            = int(std::min<qint64>(request.buckets, samples));
  const std::vector<Bucket> buckets = waveformBuckets(track, count);
  QJsonObject result{
      {"bucket_count", count},
      {"buckets", bucketsJson(buckets)},
      {"document_id", document.id},
      {"first_sample", double(target.firstSample)},
      {"format", automationSoundFormat(track->getFormat())},
      {"normalization", NormalizationRule},
      {"pcm_sha256", QString::fromLatin1(automationTrackSha256(track))},
      {"revision", document.revisionText()},
      {"sample_count", double(samples)},
      {"samples_per_bucket", double(samples) / count},
      {"target_kind", request.source ? "source" : "mix"}};
  if (QJsonDocument(result).toJson(QJsonDocument::Compact).size() >
      MaxWaveformBytes)
    throw Error("resource_limit", "The waveform exceeds 1 MiB.");
  if (request.image)
    result.insert("image", waveformImage(buckets, track->getChannelCount(),
                                         request.imageHeight));
  return result;
}

}  // namespace GroundzeroAutomation
