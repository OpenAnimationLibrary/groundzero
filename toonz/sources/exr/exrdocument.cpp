// SPDX-License-Identifier: BSD-3-Clause

#include "exrdocument.h"

#include <Imath/half.h>
#include <OpenEXR/ImfChannelList.h>
#include <OpenEXR/ImfDeepFrameBuffer.h>
#include <OpenEXR/ImfDeepScanLineInputPart.h>
#include <OpenEXR/ImfDeepScanLineOutputFile.h>
#include <OpenEXR/ImfHeader.h>
#include <OpenEXR/ImfIO.h>
#include <OpenEXR/ImfMultiPartInputFile.h>
#include <OpenEXR/ImfName.h>
#include <OpenEXR/ImfPartType.h>

#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace otexr {
namespace {
namespace Exr = OPENEXR_IMF_NAMESPACE;
using Half    = IMATH_NAMESPACE::half;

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

class NativeOutputStream final : public Exr::OStream {
  std::ofstream m_file;
  std::uint64_t m_position = 0;

public:
  explicit NativeOutputStream(const std::filesystem::path &path)
      : Exr::OStream("OT3D deep EXR output"), m_file(path, std::ios::binary) {
    if (!m_file) throw std::runtime_error("Cannot open deep EXR output");
  }
  void write(const char buffer[], int size) override {
    if (size < 0) throw std::runtime_error("Invalid EXR write size");
    m_file.write(buffer, size);
    if (!m_file) throw std::runtime_error("Cannot write deep EXR output");
    m_position += size;
  }
  // OpenEXR queries this from its destructor, even after an I/O failure.
  std::uint64_t tellp() override { return m_position; }
  void seekp(std::uint64_t position) override {
    if (position > std::uint64_t(std::numeric_limits<std::streamoff>::max()))
      throw std::runtime_error("Invalid deep EXR output position");
    m_file.seekp(std::streamoff(position));
    if (!m_file) throw std::runtime_error("Cannot seek in deep EXR output");
    m_position = position;
  }
  void close() {
    m_file.close();
    if (!m_file) throw std::runtime_error("Cannot finalize deep EXR output");
  }
};

Window window(const IMATH_NAMESPACE::Box2i &value) {
  return {value.min.x, value.min.y, value.max.x, value.max.y};
}

IMATH_NAMESPACE::Box2i box(Window w) {
  return {{w.minX, w.minY}, {w.maxX, w.maxY}};
}

Exr::Header pointHeader(const DeepImage &image) {
  Exr::Header header(box(image.displayWindow), box(image.dataWindow));
  header.setType(Exr::DEEPSCANLINE);
  header.compression()        = Exr::ZIPS_COMPRESSION;
  const std::vector<float> *z = nullptr, *back = nullptr;
  for (const auto &ch : image.channels) {
    if (ch.name.size() > Exr::Name::MAX_LENGTH ||
        ch.name.find('\0') != std::string::npos)
      throw std::runtime_error("Invalid deep EXR channel name");
    if (((ch.name == "ZBack" || ch.name == "ColumnZ" || ch.name == "SO") &&
         ch.type == SampleType::UInt) ||
        (ch.name == "ColumnIndex" && ch.type != SampleType::UInt))
      throw std::runtime_error("Invalid deep channel type: " + ch.name);
    if (ch.type != SampleType::UInt) {
      const auto &values = std::get<std::vector<float>>(ch.samples);
      if (ch.name == "Z") z = &values;
      if (ch.name == "ZBack") back = &values;
      const bool alpha = ch.name == "A";
      for (float value : values) {
        if (!std::isfinite(value))
          throw std::runtime_error("Non-finite deep output sample");
        if (alpha && (value < 0 || value > 1))
          throw std::runtime_error("Invalid deep output alpha");
      }
    }
    const auto type = ch.type == SampleType::UInt   ? Exr::UINT
                      : ch.type == SampleType::Half ? Exr::HALF
                                                    : Exr::FLOAT;
    header.channels().insert(ch.name, Exr::Channel(type));
  }
  for (auto name : {"R", "G", "B", "A", "Z"}) {
    const auto *ch = header.channels().findChannel(name);
    if (!ch || ch->type == Exr::UINT)
      throw std::runtime_error(
          "Deep output requires floating-point RGBA and Z");
  }
  if (back && *back != *z)
    throw std::runtime_error("Deep output supports point samples only");
  header.sanityCheck();
  return header;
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

void writeDeepScanlines(const std::filesystem::path &path,
                        const DeepImage &image, const DeepLimits &limits) {
  if (image.channels.empty() || image.channels.size() > 256)
    throw std::runtime_error("Unsupported deep output channel count");
  const auto pixels = image.sampleCounts.size();
  const auto stride = image.channels.size() * sizeof(char *);
  if (pixels > limits.bytes / stride)
    throw std::runtime_error("Deep output pointer table exceeds budget");
  auto remaining = limits;
  remaining.bytes -= pixels * stride;
  // DeepImage stores expanded HALF values. OpenEXR's output slices require
  // the declared file type, so account for the temporary packed planes too.
  for (const auto &ch : image.channels) {
    if (ch.type != SampleType::Half) continue;
    const auto *values = std::get_if<std::vector<float>>(&ch.samples);
    if (!values || values->size() > remaining.bytes / sizeof(Half))
      throw std::runtime_error("Invalid or oversized deep HALF plane");
    remaining.bytes -= values->size() * sizeof(Half);
  }
  const auto layout = validateDeepImage(image, remaining);
  const auto header = pointHeader(image);
  const auto &dw    = header.dataWindow();

  Exr::DeepFrameBuffer buffer;
  buffer.insertSampleCountSlice(
      Exr::Slice::Make(Exr::UINT, image.sampleCounts.data(), dw));
  std::vector<std::vector<const char *>> grids(image.channels.size());
  std::vector<std::vector<Half>> packed(image.channels.size());
  for (std::size_t i = 0; i < grids.size(); ++i) {
    auto &grid     = grids[i];
    const auto &ch = image.channels[i];
    grid.resize(pixels);
    auto populate = [&](const auto &values) {
      for (std::size_t j = 0; j < pixels; ++j)
        if (image.sampleCounts[j])
          grid[j] =
              reinterpret_cast<const char *>(values.data() + layout.offsets[j]);
    };
    if (ch.type == SampleType::Half) {
      const auto &values = std::get<std::vector<float>>(ch.samples);
      packed[i].reserve(values.size());
      for (float value : values) {
        if (std::abs(value) > float(std::numeric_limits<Half>::max()))
          throw std::runtime_error("Deep HALF sample overflow: " + ch.name);
        packed[i].emplace_back(value);
        if (float(packed[i].back()) != value)
          throw std::runtime_error("Inexact deep HALF sample: " + ch.name);
      }
      populate(packed[i]);
    } else {
      std::visit(populate, ch.samples);
    }
    const auto type  = header.channels()[ch.name].type;
    const auto slice = Exr::Slice::Make(type, grid.data(), dw, sizeof(char *),
                                        layout.width * sizeof(char *));
    const auto sampleStride = type == Exr::HALF ? sizeof(Half) : sizeof(float);
    buffer.insert(ch.name, Exr::DeepSlice(type, slice.base, slice.xStride,
                                          slice.yStride, sampleStride));
  }
  NativeOutputStream stream(path);
  {
    Exr::DeepScanLineOutputFile file(stream, header, 1);
    file.setFrameBuffer(buffer);
    file.writePixels(int(layout.height));
  }
  // The file destructor writes the final scanline offset table.
  stream.close();
}
}  // namespace otexr
