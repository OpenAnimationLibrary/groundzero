#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gzmedia {
struct MovieInfo {
  int width               = 0;
  int height              = 0;
  int fpsNumerator        = 0;
  int fpsDenominator      = 1;
  std::int64_t durationUs = -1;
  bool hasAudio           = false;
  std::string videoCodec;
};

struct Codec {
  std::string name;
  bool encoder;
  bool video;
};

std::vector<Codec> codecs();
// Absolute UTF-8 paths only. Returns an empty string on success.
std::string inspectMovie(const std::string &path, MovieInfo &out);
// Explicit device probe. Does not start capture or write a file.
std::string checkRecording(const std::string &encoder, int width, int height,
                           int fps);
}  // namespace gzmedia
