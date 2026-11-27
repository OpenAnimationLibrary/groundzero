// Standalone checks of the sample range a movie export takes from a scene's
// sound; no GUI or application initialization.
// g++ -std=c++17 -I.. moviesoundrange_test.cpp -o /tmp/moviesoundrange_test
#include "moviesoundrange.h"

#include <cstdlib>
#include <iostream>

using MovieSoundRange::of;
using MovieSoundRange::Range;

namespace {

void fail(const char *what) {
  std::cerr << what << '\n';
  std::exit(1);
}

void expect(bool condition, const char *what) {
  if (!condition) fail(what);
}

// A whole frame of sound at 48 kHz and 24 fps is 2000 samples.
void wholeFrames() {
  const Range range = of(48000, 24, 3, 5);
  expect(range.first == 6000, "the range starts at its first frame");
  expect(range.last == 16000 - 1, "the range ends with its last frame's sound");
  expect(range.count() == 5 * 2000, "five frames are five frames of samples");
}

// The last frame is inside the range: the range of a run ends where the range
// of its last frame alone ends.
void lastFrameIsKept() {
  for (const double fps : {12.0, 23.976, 24.0, 25.0, 29.97, 30.0}) {
    for (const int rate : {22050, 44100, 48000}) {
      for (int first = 0; first < 3; ++first) {
        for (int count = 1; count < 40; ++count) {
          const Range run  = of(rate, fps, first, count);
          const Range last = of(rate, fps, first + count - 1, 1);
          expect(run.last == last.last,
                 "the last frame's sound is missing from the range");
          expect(run.last >= last.first + 1,
                 "the last frame has no samples in the range");
        }
      }
    }
  }
}

// Consecutive frames neither share a sample nor leave one out, whatever the
// rate, so a run's length is the sum of its frames'.
void framesTile() {
  for (const double fps : {23.976, 29.97, 24000.0 / 1001.0}) {
    for (const int rate : {44100, 48000}) {
      int total = 0;
      for (int frame = 0; frame < 500; ++frame) {
        const Range now  = of(rate, fps, frame, 1);
        const Range next = of(rate, fps, frame + 1, 1);
        expect(next.first == now.last + 1,
               "two consecutive frames overlap or leave a gap");
        total += now.count();
      }
      const Range all = of(rate, fps, 0, 500);
      expect(all.count() == total, "a run is not the sum of its frames");
      expect(std::abs(all.count() - 500.0 * rate / fps) <= 1,
             "a run is more than a sample off its true length");
    }
  }
}

}  // namespace

int main() {
  wholeFrames();
  lastFrameIsKept();
  framesTile();
  std::cout << "moviesoundrange: PASS\n";
  return 0;
}
