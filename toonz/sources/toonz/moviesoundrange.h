#pragma once

#ifndef MOVIESOUNDRANGE_H
#define MOVIESOUNDRANGE_H

#include <cmath>
#include <cstdint>

// Which samples of a scene's sound belong to a run of its frames. Frame f
// begins at sample round(f * sampleRate / fps), so frames neither overlap nor
// leave a gap at a rate such as 23.976, where a frame is not a whole number
// of samples.
namespace MovieSoundRange {

struct Range {
  int32_t first;  // the first sample of the first frame
  int32_t last;   // the last sample of the last frame, inclusive
  int32_t count() const { return last - first + 1; }
};

inline int32_t frameStart(int sampleRate, double fps, int frame) {
  return int32_t(std::llround(double(frame) * double(sampleRate) / fps));
}

// The samples of frames [firstFrame, firstFrame + frameCount). `last` is
// inclusive, as TSoundTrack::extract takes it.
inline Range of(int sampleRate, double fps, int firstFrame, int frameCount) {
  return {frameStart(sampleRate, fps, firstFrame),
          frameStart(sampleRate, fps, firstFrame + frameCount) - 1};
}

// The samples of silence that stand for frameCount frames of a scene with no
// sound, at the sample rate of the soundtrack they join: the length of the
// samples of those frames, whatever the rate.
inline int32_t silence(int sampleRate, double fps, int frameCount) {
  return of(sampleRate, fps, 0, frameCount).count();
}

}  // namespace MovieSoundRange

#endif  // MOVIESOUNDRANGE_H
