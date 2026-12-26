#include "media.h"
#include <iostream>
int main(int argc, char **argv) {
  using namespace gzmedia;
  MovieInfo info;
  if (codecs().empty() || checkRecording("missing", 1280, 720, 30).empty() ||
      checkRecording("h264_mf", 1279, 720, 30).empty() ||
      inspectMovie("https://example.invalid/movie.mp4", info).empty())
    return 1;
  if (argc > 1) {
    auto err = inspectMovie(argv[1], info);
    if (!err.empty()) {
      std::cerr << err << '\n';
      return 2;
    }
    std::cout << info.videoCodec << " " << info.width << "x" << info.height
              << " " << info.fpsNumerator << "/" << info.fpsDenominator
              << " audio=" << info.hasAudio
              << " duration_us=" << info.durationUs << '\n';
  }
  if (argc > 2) {
    auto err = checkRecording(argv[2], 1280, 720, 30);
    if (!err.empty()) {
      std::cerr << err << '\n';
      return 3;
    }
  }
  return 0;
}
