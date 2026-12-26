#include "media.h"

#include <cerrno>
#include <filesystem>
#include <memory>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libswscale/swscale.h>
}

namespace gzmedia {
namespace {
std::string errorText(int code) {
  char buffer[AV_ERROR_MAX_STRING_SIZE] = {};
  av_strerror(code, buffer, sizeof(buffer));
  return buffer;
}
void closeInput(AVFormatContext *ctx) { avformat_close_input(&ctx); }
void freeCodec(AVCodecContext *ctx) { avcodec_free_context(&ctx); }
int openLocal(AVFormatContext *ctx, AVIOContext **io, const char *url,
              int flags, AVDictionary **options) {
  if (io != &ctx->pb || ctx->pb || flags != AVIO_FLAG_READ)
    return AVERROR(EACCES);
  return avio_open2(io, url, flags, &ctx->interrupt_callback, options);
}
}  // namespace

std::vector<Codec> codecs() {
  std::vector<Codec> result;
  void *state = nullptr;
  while (const AVCodec *c = av_codec_iterate(&state)) {
    if (c->type == AVMEDIA_TYPE_VIDEO || c->type == AVMEDIA_TYPE_AUDIO)
      result.push_back({c->name, av_codec_is_encoder(c) != 0,
                        c->type == AVMEDIA_TYPE_VIDEO});
  }
  return result;
}

std::string inspectMovie(const std::string &path, MovieInfo &out) {
  out = {};
  if (path.empty() || path.find('\0') != std::string::npos ||
      path.compare(0, 2, "//") == 0 || path.compare(0, 2, "\\\\") == 0)
    return "Expected a local movie";
  std::error_code ec;
  const auto file = std::filesystem::u8path(path);
  if (!file.is_absolute() || !std::filesystem::is_regular_file(file, ec))
    return "Expected an absolute regular file path";
  AVFormatContext *input = avformat_alloc_context();
  if (!input) return "Cannot allocate input";
  input->io_open        = openLocal;
  AVDictionary *options = nullptr;
  av_dict_set(&options, "protocol_whitelist", "file", 0);
  av_dict_set(&options, "format_whitelist",
              "mov,mp4,m4a,3gp,3g2,mj2,matroska,webm,avi,gif,apng", 0);
  int status = avformat_open_input(&input, path.c_str(), nullptr, &options);
  av_dict_free(&options);
  if (status < 0) return errorText(status);
  std::unique_ptr<AVFormatContext, decltype(&closeInput)> owner(input,
                                                                closeInput);

  status = avformat_find_stream_info(input, nullptr);
  if (status < 0) return errorText(status);
  int index =
      av_find_best_stream(input, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (index < 0) return errorText(index);
  auto *stream = input->streams[index];
  auto *params = stream->codecpar;
  if ((stream->disposition & AV_DISPOSITION_ATTACHED_PIC) ||
      params->width <= 0 || params->height <= 0)
    return "No playable video stream";
  out.width       = params->width;
  out.height      = params->height;
  out.videoCodec  = avcodec_get_name(params->codec_id);
  const auto rate = av_guess_frame_rate(input, stream, nullptr);
  if (rate.num > 0 && rate.den > 0) {
    out.fpsNumerator   = rate.num;
    out.fpsDenominator = rate.den;
  }
  if (input->duration != AV_NOPTS_VALUE) out.durationUs = input->duration;
  out.hasAudio =
      av_find_best_stream(input, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0) >= 0;
  return {};
}

std::string checkRecording(const std::string &encoder, int width, int height,
                           int fps) {
  if (width <= 0 || height <= 0 || width % 2 || height % 2 || fps <= 0)
    return "Expected even dimensions and positive frame rate";
  const auto *codec = avcodec_find_encoder_by_name(encoder.c_str());
  if (!codec || codec->id != AV_CODEC_ID_H264)
    return "H.264 encoder unavailable";
  const auto *format = av_guess_format("mp4", nullptr, nullptr);
  if (!format ||
      avformat_query_codec(format, codec->id, FF_COMPLIANCE_NORMAL) <= 0)
    return "MP4 muxer lacks H.264 support";
  if (!sws_isSupportedInput(AV_PIX_FMT_BGRA) ||
      !sws_isSupportedOutput(AV_PIX_FMT_NV12))
    return "BGRA to NV12 conversion unavailable";
  std::unique_ptr<AVCodecContext, decltype(&freeCodec)> ctx(
      avcodec_alloc_context3(codec), freeCodec);
  if (!ctx) return "Cannot allocate encoder";
  ctx->width     = width;
  ctx->height    = height;
  ctx->time_base = {1, fps};
  ctx->framerate = {fps, 1};
  ctx->pix_fmt   = AV_PIX_FMT_NV12;
  ctx->bit_rate  = 8000000;
  ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
  int status = avcodec_open2(ctx.get(), codec, nullptr);
  return status < 0 ? errorText(status) : std::string{};
}
}  // namespace gzmedia
