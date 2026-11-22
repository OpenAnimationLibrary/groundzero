#pragma once

#include <QJsonObject>
#include <QString>
#include <functional>
#include <memory>

namespace GroundzeroAutomation {

struct MovieVerificationConfig final {
  QString mediaToolsDirectory;
  QString moviePath;
  int width           = 0;
  int height          = 0;
  int frameCount      = 0;
  double frameRate    = 0;
  qint64 maximumBytes = 0;
  // The audio stream the movie must carry beside its video stream: the
  // muxer's default audio codec, and the mix's rate and channels. An empty
  // codec means the movie must have no audio stream.
  QString audioCodec;
  int audioSampleRate = 0;
  int audioChannels   = 0;

  bool expectsAudio() const { return !audioCodec.isEmpty(); }
};

class MovieVerification {
public:
  virtual ~MovieVerification() = default;
  virtual void cancel()        = 0;
  // Whether the probe was killed before it exited by itself.
  virtual bool forcedExit() const = 0;
};

using MovieVerificationCompletion =
    std::function<void(QJsonObject metadata, QString error)>;

// Checks the closed, owned movie using a bounded asynchronous native probe.
// Completion is queued after the probe exits; keep the returned owner alive.
std::shared_ptr<MovieVerification> startMovieVerification(
    MovieVerificationConfig config, MovieVerificationCompletion completion);

}  // namespace GroundzeroAutomation
