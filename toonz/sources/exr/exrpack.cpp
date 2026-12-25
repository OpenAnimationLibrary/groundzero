// SPDX-License-Identifier: BSD-3-Clause
#include "exrpack.h"
#include <OpenEXR/ImfChannelList.h>
#include <OpenEXR/ImfFrameBuffer.h>
#include <OpenEXR/ImfHeader.h>
#include <OpenEXR/ImfInputPart.h>
#include <OpenEXR/ImfMultiPartInputFile.h>
#include <OpenEXR/ImfOutputFile.h>
#include <OpenEXR/ImfPartType.h>
#include <cstdint>
#include <stdexcept>
#include <set>
#include <memory>

namespace otexr {
namespace Exr = OPENEXR_IMF_NAMESPACE;

void packPasses(const std::vector<PassFile> &passes,
                const std::string &temporary) {
  if (passes.size() < 2 || passes.size() > 32)
    throw std::runtime_error("Choose 2 to 32 EXR passes");
  std::unique_ptr<Exr::Header> header;
  std::vector<std::vector<std::uint32_t>> planes;
  Exr::FrameBuffer output;
  std::set<std::string> names;
  std::uint64_t remaining = 512ull * 1024 * 1024;
  for (const auto &pass : passes) {
    if (pass.filename == temporary)
      throw std::runtime_error("Output is an input");
    Exr::MultiPartInputFile file(pass.filename.c_str(), 1, false);
    const auto &h = file.header(0);
    if (file.parts() != 1 || h.type() != Exr::SCANLINEIMAGE)
      throw std::runtime_error("Expected single-part flat scanline EXRs");
    const auto &dw = h.dataWindow();
    if (!header) {
      header.reset(new Exr::Header(
          h.displayWindow(), dw, h.pixelAspectRatio(), h.screenWindowCenter(),
          h.screenWindowWidth(), Exr::INCREASING_Y, Exr::ZIP_COMPRESSION));
    }
    if (header->dataWindow() != dw ||
        header->displayWindow() != h.displayWindow() ||
        header->pixelAspectRatio() != h.pixelAspectRatio())
      throw std::runtime_error("Pass windows or pixel aspect ratios differ");
    const std::int64_t w      = std::int64_t(dw.max.x) - dw.min.x + 1;
    const std::int64_t height = std::int64_t(dw.max.y) - dw.min.y + 1;
    if (w <= 0 || height <= 0 || std::uint64_t(w) > remaining / 4 / height)
      throw std::runtime_error("Invalid or oversized EXR pass");
    Exr::FrameBuffer input;
    for (auto it = h.channels().begin(); it != h.channels().end(); ++it) {
      const auto &channel    = it.channel();
      const std::string name = pass.layer.empty()
                                   ? std::string(it.name())
                                   : pass.layer + "." + it.name();
      if (name.size() > 255 || !names.insert(name).second)
        throw std::runtime_error("Duplicate or oversized output channel");
      if (channel.xSampling != 1 || channel.ySampling != 1)
        throw std::runtime_error("Subsampled channels cannot be packed");
      const auto pixels = std::uint64_t(w) * height;
      if (planes.size() >= 256 || pixels > remaining / 4)
        throw std::runtime_error("EXR channel or memory budget exceeded");
      remaining -= pixels * 4;
      // One aligned word per pixel, including HALF. No color or ID conversions.
      planes.emplace_back(pixels);
      auto slice =
          Exr::Slice::Make(channel.type, planes.back().data(), dw, 4, w * 4);
      input.insert(it.name(), slice);
      output.insert(name, slice);
      header->channels().insert(name, channel);
    }
    Exr::InputPart part(file, 0);
    part.setFrameBuffer(input);
    part.readPixels(dw.min.y, dw.max.y);
  }
  Exr::OutputFile writer(temporary.c_str(), *header);
  writer.setFrameBuffer(output);
  const auto &dw = header->dataWindow();
  writer.writePixels(dw.max.y - dw.min.y + 1);
}
}  // namespace otexr
