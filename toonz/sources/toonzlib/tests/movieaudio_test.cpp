// SPDX-License-Identifier: BSD-3-Clause

// Movie soundtracks. Each case builds a scene with a sound clip, renders an
// MP4 through MovieRenderer (the path of the editor's render and tcomposer)
// and decodes the movie's audio stream with ffmpeg. The decoded audio must be
// the scene's mix of exactly the rendered frames r0 to r1: the same sample
// rate and channel count, no lag, the length of the range and every frame
// audible, the last one included. The expected mix is computed here from the
// clip's samples; the native offline mix, and the soundtrack the renderer
// hands to the movie writer, must equal it sample for sample.
//
// The movie's audio is AAC, a lossy codec, so it is compared with a bound
// instead of bit for bit. Measured with FFmpeg 8.1 on these fixtures: every
// frame with sound decodes with a signal-to-error ratio of 25 dB or more and
// silent frames decode to silence, but for the first frame of a range cut
// from the middle of a clip, a hard onset that decodes at 13.9 dB. The bound
// is 15 dB per frame with sound (10 dB for that first frame) and an RMS of at
// most 16 (of 32768) per silent frame. A frame left silent
// or shifted by even a few milliseconds has a ratio of 0 dB or less. AAC
// codes whole frames of 1024 samples, so the decoder may return up to one
// frame more than the range; the extra samples are not compared.

#include "toonz/movierenderer.h"
#include "toonz/preferences.h"
#include "toonz/scenefx.h"
#include "toonz/sceneproperties.h"
#include "toonz/levelset.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/toonzfolders.h"
#include "toonz/txsheet.h"
#include "toonz/txshsoundcolumn.h"
#include "toonz/txshcell.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsoundlevel.h"
#include "tenv.h"
#include "timagecache.h"
#include "tsystem.h"
#include "tthread.h"
#include "texception.h"
#include "tconvert.h"
#include "tnzimage.h"
#include "toutputproperties.h"
#include "trasterfx.h"
#include "trenderer.h"
#include "tsound.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

const double Pi = 3.14159265358979323846;

struct Case {
  const char* name;
  double fps;
  int rate;
  int channels;
  int r0, r1;     // rendered frames, inclusive
  int clipStart;  // frame of the clip's first sample
  int clipFrames;
  bool audible;  // the column is switched on for rendering
};

// A chirp with a different sweep per channel, faded in and out over 512
// samples so that the codec adds no pre-echo before an onset, followed by a
// second of silence: a clip that ends inside the range ends quietly.
TSoundTrackP makeClip(const Case& c) {
  const int signal   = int(c.clipFrames * c.rate / c.fps);
  const int count    = signal + c.rate;
  TSoundTrackP track = TSoundTrack::create(
      TSoundTrackFormat(c.rate, 16, c.channels, TSound::INT), count);
  // The track owns its buffer; TSoundTrack only exposes it read-only
  auto* samples =
      reinterpret_cast<int16_t*>(const_cast<UCHAR*>(track->getRawData()));
  for (int i = 0; i < signal; ++i) {
    const double t    = double(i) / c.rate;
    const double fade = std::min({1.0, i / 512.0, (signal - 1 - i) / 512.0});
    for (int ch = 0; ch < c.channels; ++ch) {
      const double f0 = ch ? 3000.0 : 300.0, f1 = ch ? 500.0 : 4000.0;
      const double v =
          0.5 * fade * std::sin(2 * Pi * (f0 * t + 0.25 * (f1 - f0) * t * t));
      samples[i * c.channels + ch] = int16_t(std::lround(v * 32767));
    }
  }
  return track;
}

// The native offline mix of one column over [from, to), modelled after its
// documented rules: a range of n frames is ceil(n * rate / fps) samples; a
// clip covering whole frames lands at trunc((clipStart - from) * rate / fps)
// and is read from trunc((from - clipStart) * rate / fps) through the
// inclusive sample trunc((end - clipStart) * rate / fps); the column volume
// scales every sample with truncation.
std::vector<int16_t> expectedMix(const Case& c, const TSoundTrackP& clip,
                                 double volume) {
  const int from = c.r0, to = c.r1 + 1;
  const double spf   = c.rate / c.fps;
  const double dsamp = double(to - from) / c.fps * c.rate;
  int count          = int(dsamp);
  if (count < dsamp - 1e-8) ++count;
  std::vector<int16_t> mix(size_t(count) * c.channels, 0);

  const int clipFrames = int(clip->getDuration() * c.fps);
  const int start = c.clipStart, end = c.clipStart + clipFrames;
  if ((start < from && end < from) || (start > to && end > to)) return mix;
  const int s0 = int(std::max(0, from - start) * spf);
  const int s1 = int((clipFrames - std::max(0, end - to)) * spf);
  if (s1 <= 0 || s1 < s0) return mix;
  const int last  = clip->getSampleCount() - 1;
  const int first = std::clamp(s0, 0, last);
  const int stop  = std::clamp(s1, 0, last);
  const int at    = std::clamp(int((start - from) * spf), 0, count - 1);
  const auto* in  = reinterpret_cast<const int16_t*>(clip->getRawData());
  for (int i = first, o = at; i <= stop && o < count; ++i, ++o)
    for (int ch = 0; ch < c.channels; ++ch) {
      const double v = in[i * c.channels + ch] * volume;
      mix[size_t(o) * c.channels + ch] =
          int16_t(std::clamp(int(v), -32768, 32767));
    }
  return mix;
}

struct Scene {
  ToonzScene scene;
  TXshSoundColumn* column = nullptr;
  TSoundTrackP clip;
};

void buildScene(Scene& s, const Case& c, const QString& path) {
  ToonzScene& scene = s.scene;
  scene.getCurrentCamera()->setRes(TDimension(64, 64));
  scene.getCurrentCamera()->setSize(TDimensionD(64.0 / 72.0, 64.0 / 72.0));
  TOutputProperties* output = scene.getProperties()->getOutputProperties();
  output->setFrameRate(c.fps);
  output->setRange(c.r0, c.r1, 1);
  output->setPath(TFilePath(path.toStdWString()));
  if (c.clipFrames <= 0) return;

  // A sound source and a column exposing all its frames from clipStart, as
  // the editor's import does
  s.clip              = makeClip(c);
  TXshSoundLevel* snd = new TXshSoundLevel(L"chirp");
  snd->setType(SND_XSHLEVEL);
  snd->setScene(&scene);
  snd->setSoundTrack(s.clip);
  require(scene.getLevelSet()->insertLevel(snd), "cannot add the sound");
  s.column = new TXshSoundColumn();
  s.column->setPreviewVisible(c.audible);
  scene.getXsheet()->insertColumn(0, s.column);
  std::vector<TXshCell> cells;
  for (int frame = 0; frame < snd->getFrameCount(); ++frame)
    cells.emplace_back(snd, TFrameId(frame));
  require(s.column->setCells(c.clipStart, int(cells.size()), cells.data()),
          "cannot place the sound clip");
  scene.getXsheet()->updateFrameCount();
}

class Listener final : public MovieRenderer::Listener {
public:
  bool finished = false;
  MovieRenderer::CompletionStatus status =
      MovieRenderer::CompletionStatus::Failed;
  std::wstring error;
  bool onFrameCompleted(int) override { return true; }
  bool onFrameFailed(int, TException&) override { return true; }
  void onSequenceCompleted(const TFilePath&) override {}
  void onSequenceFinished(const TFilePath&, MovieRenderer::CompletionStatus s,
                          const std::wstring& e) override {
    finished = true;
    status   = s;
    error    = e;
  }
};

// Renders the scene and returns the soundtrack the renderer handed to the
// movie writer
TSoundTrackP render(Scene& s, const Case& c, const QString& path) {
  Listener listener;
  TSoundTrackP handed;
  {
    MovieRenderer renderer(&s.scene, TFilePath(path.toStdWString()), 1, false);
    renderer.setRenderSettings(TRenderSettings());
    renderer.setDpi(72, 72);
    renderer.addListener(&listener);
    for (int r = c.r0; r <= c.r1; ++r) {
      TRasterFxP fx = (TRasterFxP)buildSceneFx(&s.scene, r, 1, false);
      TRasterFxP none;
      renderer.addFrame(r, TFxPair(fx, none));
    }
    renderer.start();
    QElapsedTimer timer;
    timer.start();
    while (!listener.finished && timer.elapsed() < 120000)
      QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents, 50);
    handed = renderer.getSoundTrack();
  }
  require(listener.finished, "the render did not finish");
  require(listener.status == MovieRenderer::CompletionStatus::Completed,
          "the render failed: " + ::to_string(listener.error));
  return handed;
}

QByteArray run(const QString& program, const QStringList& args) {
  QProcess process;
  process.start(program, args);
  require(process.waitForStarted(10000),
          "cannot start " + program.toStdString());
  if (!process.waitForFinished(60000)) {
    process.kill();
    process.waitForFinished(5000);
    throw std::runtime_error(program.toStdString() + " timed out");
  }
  require(
      process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0,
      program.toStdString() +
          " failed: " + process.readAllStandardError().toStdString());
  return process.readAllStandardOutput();
}

struct Stream {
  QString codec;
  int rate = 0, channels = 0;
};

std::vector<Stream> audioStreams(const QString& ffprobe, const QString& path) {
  const QString text = QString::fromUtf8(
      run(ffprobe,
          {"-v", "error", "-select_streams", "a", "-show_entries",
           "stream=codec_name,sample_rate,channels", "-of", "csv=p=0", path}));
  std::vector<Stream> streams;
  for (const QString& line : text.split('\n', Qt::SkipEmptyParts)) {
    const QStringList fields = line.trimmed().split(',');
    require(fields.size() == 3,
            "unexpected ffprobe line: " + line.toStdString());
    streams.push_back({fields[0], fields[1].toInt(), fields[2].toInt()});
  }
  return streams;
}

std::vector<int16_t> decode(const QString& ffmpeg, const QString& path) {
  const QByteArray pcm =
      run(ffmpeg, {"-v", "error", "-i", path, "-map", "0:a:0", "-f", "s16le",
                   "-acodec", "pcm_s16le", "-"});
  std::vector<int16_t> samples(size_t(pcm.size()) / 2);
  std::memcpy(samples.data(), pcm.constData(), samples.size() * 2);
  return samples;
}

// The lag in [-2048, 2048] at which channel 0 of the decoded audio best
// matches the expected mix.
int bestLag(const std::vector<int16_t>& expected,
            const std::vector<int16_t>& decoded, int channels, int count) {
  const int decodedCount = int(decoded.size()) / channels;
  int best               = 0;
  double bestValue       = -1;
  for (int lag = -2048; lag <= 2048; ++lag) {
    double sum = 0;
    for (int i = 0; i < count; ++i) {
      const int j = i + lag;
      if (j < 0 || j >= decodedCount) continue;
      sum += double(expected[size_t(i) * channels]) *
             decoded[size_t(j) * channels];
    }
    if (sum > bestValue) bestValue = sum, best = lag;
  }
  return best;
}

void compare(const Case& c, const std::vector<int16_t>& expected,
             const std::vector<int16_t>& decoded) {
  const int count        = int(expected.size()) / c.channels;
  const int decodedCount = int(decoded.size()) / c.channels;
  const std::string name = c.name;
  require(decodedCount >= count && decodedCount < count + 2048,
          name + ": decoded " + std::to_string(decodedCount) +
              " samples for a range of " + std::to_string(count));
  bool silent = true;
  for (int16_t v : expected) silent = silent && v == 0;
  if (!silent) {
    const int lag = bestLag(expected, decoded, c.channels, count);
    require(lag == 0, name + ": the audio is shifted by " +
                          std::to_string(lag) + " samples");
  }
  const double spf = c.rate / c.fps;
  for (int frame = 0; frame < c.r1 - c.r0 + 1; ++frame) {
    const int a   = int(frame * spf);
    const int b   = std::min(count, int((frame + 1) * spf));
    double signal = 0, error = 0;
    for (int i = a * c.channels; i < b * c.channels; ++i) {
      const double e = expected[size_t(i)], d = decoded[size_t(i)];
      signal += e * e;
      error += (d - e) * (d - e);
    }
    const std::string where =
        name + " frame " + std::to_string(c.r0 + frame) + ": ";
    if (signal == 0) {
      const double rms = std::sqrt(error / ((b - a) * c.channels));
      require(rms <= 16,
              where + "silence decodes with an RMS of " + std::to_string(rms));
    } else if (error > 0) {
      const double ratio = 10 * std::log10(signal / error);
      // A range that starts inside the clip starts on a hard onset, which AAC
      // codes worse (13.9 dB measured for the first frame of offset-29.97; the
      // other frames of every case are 24 dB or more). The mix and the lag
      // are checked exactly before this.
      const bool hardOnset = frame == 0 && c.r0 > c.clipStart;
      const double bound   = hardOnset ? 10 : 15;
      require(ratio >= bound,
              where + "signal to error " + std::to_string(ratio) + " dB");
    }
  }
}

void checkNativeMix(Scene& s, const Case& c,
                    const std::vector<int16_t>& expected) {
  const std::vector<TXshSoundColumn*> columns{s.column};
  TSoundTrackP mix =
      s.column->mixingTogetherOffline(columns, c.r0, c.r1 + 1, c.fps);
  require(mix && int(mix->getSampleRate()) == c.rate &&
              mix->getChannelCount() == c.channels &&
              mix->getBitPerSample() == 16,
          std::string(c.name) + ": the native mix has another format");
  require(size_t(mix->getSampleCount()) * c.channels == expected.size() &&
              std::memcmp(mix->getRawData(), expected.data(),
                          expected.size() * 2) == 0,
          std::string(c.name) + ": the native mix differs from the model");
}

// The renderer hands the writer exactly the model's mix, byte for byte, or
// nothing when no sound is switched on for rendering
void checkHandedTrack(const Case& c, const TSoundTrackP& handed,
                      const std::vector<int16_t>& expected) {
  const std::string name = c.name;
  if (expected.empty()) {
    require(!handed, name + ": a soundtrack was handed to the writer");
    return;
  }
  require(handed && int(handed->getSampleRate()) == c.rate &&
              handed->getChannelCount() == c.channels &&
              handed->getBitPerSample() == 16,
          name + ": the handed soundtrack has another format");
  require(size_t(handed->getSampleCount()) * c.channels == expected.size() &&
              std::memcmp(handed->getRawData(), expected.data(),
                          expected.size() * 2) == 0,
          name + ": the handed soundtrack differs from the model");
}

void runCase(const Case& c, const QDir& directory, const QString& ffmpeg,
             const QString& ffprobe) {
  const QString path = directory.filePath(QString(c.name) + ".mp4");
  Scene s;
  buildScene(s, c, path);
  std::vector<int16_t> expected;
  if (s.column && c.audible) {
    expected = expectedMix(c, s.clip, s.column->getVolume());
    checkNativeMix(s, c, expected);
  }
  checkHandedTrack(c, render(s, c, path), expected);
  const std::vector<Stream> streams = audioStreams(ffprobe, path);
  if (!s.column || !c.audible) {
    require(streams.empty(), std::string(c.name) +
                                 ": a movie without sound has an audio stream");
    std::cout << "  " << c.name << ": no audio stream\n";
    return;
  }
  require(streams.size() == 1,
          std::string(c.name) + ": expected one audio stream");
  require(streams[0].codec == "aac", std::string(c.name) +
                                         ": the bound is for AAC, not " +
                                         streams[0].codec.toStdString());
  require(streams[0].rate == c.rate && streams[0].channels == c.channels,
          std::string(c.name) + ": the stream has " +
              std::to_string(streams[0].rate) + " Hz, " +
              std::to_string(streams[0].channels) + " channels");
  compare(c, expected, decode(ffmpeg, path));
  std::cout << "  " << c.name << ": " << expected.size() / c.channels
            << " samples at " << c.rate << " Hz match the mix\n";
}

}  // namespace

int main(int argc, char** argv) {
  QCoreApplication application(argc, argv);
  QCoreApplication::setApplicationName("movieaudio_test");
  QStandardPaths::setTestModeEnabled(true);
  try {
    require(argc == 2, "Usage: movieaudio_test <ffmpeg-executable>");
    const QFileInfo executable(QString::fromLocal8Bit(argv[1]));
    require(executable.isExecutable(), "the ffmpeg executable is unavailable");
    const QDir tools(executable.absolutePath());
#ifdef _WIN32
    const QString ffprobe = tools.filePath("ffprobe.exe");
#else
    const QString ffprobe = tools.filePath("ffprobe");
#endif
    require(QFileInfo(ffprobe).isExecutable(), "ffprobe must be beside ffmpeg");
    QTemporaryDir temporary;
    require(temporary.isValid(), "cannot create test storage");
    const QDir directory(temporary.path());
    const QString stuff = directory.filePath("stuff");
    require(QDir().mkpath(stuff + "/profiles/layouts/rooms/Default") &&
                QDir().mkpath(stuff + "/config"),
            "cannot create test preferences");
    TEnv::setStuffDir(TFilePath(stuff.toStdWString()));
    TEnv::setApplicationFullName("movieaudio_test");
    require(QDir().mkpath(ToonzFolder::getMyModuleDir().getQString()),
            "cannot create the settings folder");
    Preferences::instance()->setValue(ffmpegPath, tools.absolutePath());
    Preferences::instance()->setValue(ffmpegMultiThread, false);
    TImageCache::instance()->setRootDir(
        TFilePath(directory.filePath("cache").toStdWString()));
    // As tcomposer: render threads report to this thread's event loop
    TThread::init();
    TSystem::hasMainLoop(true);
    initImageIo();

    // name, fps, rate, channels, r0, r1, clip start, clip frames, audible
    const Case cases[] = {
        // The clip runs past the last frame, which must be heard
        {"last-frame-24", 24, 44100, 2, 0, 23, 6, 60, true},
        // Fractional rates: the clip must start at its frame's time
        {"fractional-23.976", 24000.0 / 1001, 48000, 1, 0, 47, 12, 80, true},
        {"fractional-12.5", 12.5, 44100, 2, 0, 24, 5, 40, true},
        // A range starting after the clip's start (an offset into the clip)
        {"offset-29.97", 30000.0 / 1001, 44100, 2, 10, 40, 4, 80, true},
        // A clip that ends inside the range: silence to the range's end
        {"short-25", 25, 48000, 2, 0, 29, 3, 12, true},
        // A clip after the range: a silent stream as long as the range
        {"after-range-25", 25, 44100, 1, 0, 9, 15, 10, true},
        // No sound column, and a column switched off for rendering
        {"no-sound", 24, 44100, 2, 0, 11, 0, 0, true},
        {"switched-off", 24, 44100, 2, 0, 11, 2, 10, false},
    };
    for (const Case& c : cases)
      runCase(c, directory, executable.absoluteFilePath(), ffprobe);
    std::cout << "movieaudio: PASS\n";
    return 0;
  } catch (const TException& error) {
    std::cerr << "FAIL: " << ::to_string(error.getMessage()) << '\n';
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
  }
  return 1;
}
