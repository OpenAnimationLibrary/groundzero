#include <cstdio>
#include <cstring>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

static bool valid(const char *license, unsigned version, unsigned header,
                  unsigned major) {
  if (std::strcmp(license, "LGPL version 2.1 or later") == 0 &&
      (version >> 16) == major && header == major)
    return true;
  std::fprintf(stderr,
               "Unexpected SDK component %s (ABI %u, header %u, expected %u)\n",
               license, version >> 16, header, major);
  return false;
}

int main() {
  return valid(avcodec_license(), avcodec_version(), LIBAVCODEC_VERSION_MAJOR,
               62) &&
                 valid(avformat_license(), avformat_version(),
                       LIBAVFORMAT_VERSION_MAJOR, 62) &&
                 valid(avutil_license(), avutil_version(),
                       LIBAVUTIL_VERSION_MAJOR, 60) &&
                 valid(swscale_license(), swscale_version(),
                       LIBSWSCALE_VERSION_MAJOR, 9) &&
                 valid(swresample_license(), swresample_version(),
                       LIBSWRESAMPLE_VERSION_MAJOR, 6)
             ? 0
             : 1;
}
