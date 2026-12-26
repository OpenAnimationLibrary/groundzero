// SPDX-License-Identifier: BSD-3-Clause

#include "exrdocument.h"

#include <OpenEXR/ImfChannelList.h>
#include <OpenEXR/ImfDeepFrameBuffer.h>
#include <OpenEXR/ImfDeepScanLineInputPart.h>
#include <OpenEXR/ImfHeader.h>
#include <OpenEXR/ImfIO.h>
#include <OpenEXR/ImfMultiPartInputFile.h>
#include <OpenEXR/ImfPartType.h>

#include <fstream>
#include <stdexcept>

namespace otexr {
namespace {
namespace Exr = OPENEXR_IMF_NAMESPACE;
class NativeInputStream final : public Exr::IStream {
  std::ifstream m_file;
  std::int64_t m_size = 0;

public:
  explicit NativeInputStream(const std::filesystem::path &path)
      : Exr::IStream("OT3D EXR document"), m_file(path, std::ios::binary) {
    if (!m_file) throw std::runtime_error("Cannot open EXR document");
    const auto size = std::filesystem::file_size(path);
    if (size > 512ull * 1024 * 1024)
      throw std::runtime_error("EXR inspection file budget exceeded");
    m_size = std::int64_t(size);
  }
  bool read(char buffer[], int size) override {
    if (size < 0) throw std::runtime_error("Invalid EXR read size");
    m_file.read(buffer, size);
    if (m_file.gcount() != size)
      throw std::runtime_error("Truncated EXR document");
    return tellg() < std::uint64_t(m_size);
  }
  std::uint64_t tellg() override {
    const auto position = m_file.tellg();
    if (position < 0)
      throw std::runtime_error("Cannot query EXR stream position");
    return std::uint64_t(position);
  }
  void seekg(std::uint64_t position) override {
    if (position > std::uint64_t(m_size))
      throw std::runtime_error("EXR seek exceeds document size");
    m_file.seekg(std::streamoff(position));
    if (!m_file) throw std::runtime_error("Cannot seek in EXR document");
  }
  void clear() override { m_file.clear(); }
  std::int64_t size() override { return m_size; }
};

Window window(const IMATH_NAMESPACE::Box2i &value) {
  return {value.min.x, value.min.y, value.max.x, value.max.y};
}
}  // namespace

std::vector<PartDescription> inspectDocument(
    const std::filesystem::path &path) {
  NativeInputStream stream(path);
  // Header inspection does not need chunk-table reconstruction or worker jobs.
  Exr::MultiPartInputFile document(stream, 1, false);
  if (document.parts() > 256)
    throw std::runtime_error("EXR inspection part budget exceeded");
  std::vector<PartDescription> result;
  for (int part = 0; part < document.parts(); ++part) {
    const auto &header = document.header(part);
    PartDescription description;
    description.name          = header.hasName() ? header.name() : "";
    description.storage       = header.type();
    description.deep          = Exr::isDeepData(description.storage);
    description.dataWindow    = window(header.dataWindow());
    description.displayWindow = window(header.displayWindow());
    for (auto c = header.channels().begin(); c != header.channels().end();
         ++c) {
      if (description.channels.size() == 256)
        throw std::runtime_error("EXR inspection channel budget exceeded");
      const auto type = c.channel().type;
      description.channels.push_back({c.name(),
                                      type == Exr::UINT   ? SampleType::UInt
                                      : type == Exr::HALF ? SampleType::Half
                                                          : SampleType::Float,
                                      c.channel().xSampling,
                                      c.channel().ySampling});
    }
    result.push_back(std::move(description));
  }
  return result;
}

DeepImage readDeepScanlines(const std::filesystem::path &path, int index,
                            const DeepLimits &limits) {
  NativeInputStream stream(path);
  Exr::MultiPartInputFile doc(stream, 1, false);
  if (doc.parts() > 256 || index < 0 || index >= doc.parts())
    throw std::runtime_error("Invalid deep part index or part count");
  const auto &header = doc.header(index);
  if (header.type() != Exr::DEEPSCANLINE)
    throw std::runtime_error("Select a deep scanline part");
  DeepImage image;
  image.dataWindow          = window(header.dataWindow());
  image.displayWindow       = window(header.displayWindow());
  const auto &dw            = header.dataWindow();
  const std::int64_t width  = std::int64_t(dw.max.x) - dw.min.x + 1;
  const std::int64_t height = std::int64_t(dw.max.y) - dw.min.y + 1;
  if (width <= 0 || height <= 0 ||
      std::uint64_t(width) > limits.pixels / height)
    throw std::runtime_error("Invalid deep image dimensions");
  for (auto it = header.channels().begin(); it != header.channels().end();
       ++it) {
    const auto &ch = it.channel();
    if (image.channels.size() >= limits.channels ||
        image.channels.size() >= 256 || ch.xSampling != 1 || ch.ySampling != 1)
      throw std::runtime_error("Unsupported deep channel count or sampling");
    DeepChannel channel;
    channel.name = it.name();
    channel.type = ch.type == Exr::UINT   ? SampleType::UInt
                   : ch.type == Exr::HALF ? SampleType::Half
                                          : SampleType::Float;
    if (ch.type == Exr::UINT) channel.samples = std::vector<std::uint32_t>();
    image.channels.push_back(std::move(channel));
  }
  const auto pixels = std::uint64_t(width) * height;
  const auto stride = image.channels.size() * sizeof(char *);
  if (!stride || pixels > limits.bytes / (stride + sizeof(std::uint32_t)) ||
      pixels > image.sampleCounts.max_size())
    throw std::runtime_error("Deep pointer table exceeds budget");
  auto remaining = limits;
  remaining.bytes -= pixels * stride;
  image.sampleCounts.resize(pixels);
  Exr::DeepFrameBuffer buffer;
  buffer.insertSampleCountSlice(
      Exr::Slice::Make(Exr::UINT, image.sampleCounts.data(), dw));
  // Install the pointer grids once. OpenEXR retains sample-count state
  // between the two reads; populate their entries only after planning.
  std::vector<std::vector<char *>> grids(image.channels.size());
  for (std::size_t i = 0; i < grids.size(); ++i) {
    grids[i].resize(pixels);
    const auto &ch = image.channels[i];
    auto type      = ch.type == SampleType::UInt ? Exr::UINT : Exr::FLOAT;
    auto slice     = Exr::Slice::Make(type, grids[i].data(), dw, sizeof(char *),
                                      width * sizeof(char *));
    buffer.insert(ch.name, Exr::DeepSlice(type, slice.base, slice.xStride,
                                          slice.yStride, sizeof(float)));
  }
  Exr::DeepScanLineInputPart part(doc, index);
  part.setFrameBuffer(buffer);
  part.readPixelSampleCounts(dw.min.y, dw.max.y);
  const auto layout = planDeepStorage(image.dataWindow, image.sampleCounts,
                                      image.channels.size(), remaining);
  for (std::size_t i = 0; i < grids.size(); ++i) {
    std::visit(
        [&](auto &values) {
          values.resize(layout.offsets.back());
          for (std::size_t j = 0; j < pixels; ++j)
            if (image.sampleCounts[j])
              grids[i][j] =
                  reinterpret_cast<char *>(values.data() + layout.offsets[j]);
        },
        image.channels[i].samples);
  }
  part.readPixels(dw.min.y, dw.max.y);
  return image;
}
}  // namespace otexr
