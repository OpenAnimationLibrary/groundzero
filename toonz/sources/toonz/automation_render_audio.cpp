#include "automation_render_audio.h"

#include "automation.h"
#include "automation_audio.h"

#include "texception.h"
#include "tsound_io.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>

#include <algorithm>

namespace GroundzeroAutomation {
namespace {

// A WAV file's header, with the margin the native writer's chunks need.
constexpr qint64 WavHeaderBytes = 4096;

// The mixdown refusals, as a render states them: render.submit declares
// render_limit, not resource_limit, and a missing mix names its reason.
Error renderRefusal(const Error& error) {
  QJsonObject details = error.details;
  if (error.code == "resource_limit") {
    details.insert("reason", "audio_mix_limit");
    return Error("render_limit", error.message, details);
  }
  if (error.code == "invalid_params" && details.contains("audible_columns")) {
    details.insert("reason", "no_audible_columns");
    return Error(error.code, error.message, details);
  }
  return error;
}

qint64 blockBytes(const QJsonObject& format) {
  return qint64(format.value("channels").toInt()) *
         format.value("bits_per_sample").toInt() / 8;
}

bool allZero(const TSoundTrackP& track) {
  const UCHAR* raw = track->getRawData();
  const qint64 size = qint64(track->getSampleCount()) * track->getSampleSize();
  return std::none_of(raw, raw + size, [](UCHAR byte) { return byte != 0; });
}

QByteArray readBounded(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly) ||
      file.size() > AutomationAudioFileBytes)
    throw Error("render_output_failed", "The written audio.wav cannot be read.");
  return file.readAll();
}

}  // namespace

RenderAudio renderAudioFromText(const QString& text) {
  if (text == "none") return RenderAudio::None;
  if (text == "scene_mix") return RenderAudio::SceneMix;
  throw Error("invalid_params", "audio must be none or scene_mix.",
              {{"audio", text.left(32)}});
}

const char* renderAudioName(RenderAudio audio) {
  return audio == RenderAudio::SceneMix ? "scene_mix" : "none";
}

QJsonObject renderAudioSchema() {
  return {{"type", "string"},
          {"enum", QJsonArray{"none", "scene_mix"}},
          {"default", "none"},
          {"description",
           "scene_mix mixes the scene's audible sound into an MP4 and writes "
           "audio.wav."}};
}

RenderAudioPlan planRenderAudio(Document& document, int start, int end) {
  AutomationMixPlan plan;
  try {
    plan = automationPlanOfflineMix(document, start, end);
  } catch (const Error& error) {
    throw renderRefusal(error);
  }
  RenderAudioPlan result;
  result.details  = {{"audible_columns", plan.included},
                     {"excluded_columns", plan.excluded},
                     {"format", plan.format},
                     {"sample_count", double(plan.sampleCount)}};
  result.wavBytes = plan.sampleCount * blockBytes(plan.format) + WavHeaderBytes;
  return result;
}

QJsonObject RenderAudioFile::metadata() const {
  return {{"kind", "audio"},
          {"mime_type", "audio/wav"},
          {"container", "wav"},
          {"size_bytes", double(bytes)},
          {"sha256", sha256},
          {"pcm_sha256", pcmSha256},
          {"sample_count", double(sampleCount)},
          {"format", format},
          {"silent", silent},
          {"included_columns", included},
          {"excluded_columns", excluded}};
}

RenderAudioFile writeRenderAudio(Document& document, int start, int end,
                                 const QString& path) {
  AutomationOfflineMix mix;
  try {
    mix = automationOfflineMix(document, start, end);
  } catch (const Error& error) {
    throw renderRefusal(error);
  }
  try {
    TSoundTrackWriter::save(TFilePath(path.toStdWString()), mix.track);
  } catch (const TException& error) {
    throw Error("render_output_failed",
                "Cannot write audio.wav: " +
                    QString::fromStdWString(error.getMessage()).left(256));
  }
  const QByteArray bytes = readBounded(path);
  AutomationAudioInfo info;
  try {
    info = parseAutomationAudio(bytes);
  } catch (const Error& error) {
    throw Error("render_output_failed",
                "The written audio.wav is not a valid WAV file: " +
                    error.message.left(256));
  }
  const QByteArray pcm            = automationTrackSha256(mix.track);
  const TSoundTrackFormat written = mix.track->getFormat();
  if (info.container != "wav" || info.pcmSha256 != pcm ||
      info.sampleCount != mix.track->getSampleCount() ||
      info.sampleRate != qint64(written.m_sampleRate) ||
      info.channels != written.m_channelCount ||
      info.bitsPerSample != written.m_bitPerSample ||
      info.sampleType != written.m_sampleType)
    throw Error("render_output_failed",
                "The written audio.wav does not decode to the computed mix.");
  RenderAudioFile file;
  file.path         = path;
  file.sha256       = QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
  file.pcmSha256    = QString::fromLatin1(pcm);
  file.bytes        = bytes.size();
  file.sampleCount  = mix.track->getSampleCount();
  file.silent       = allZero(mix.track);
  file.lastModified = QFileInfo(path).lastModified();
  file.format       = automationSoundFormat(mix.track->getFormat());
  file.included     = mix.included;
  file.excluded     = mix.excluded;
  return file;
}

}  // namespace GroundzeroAutomation
