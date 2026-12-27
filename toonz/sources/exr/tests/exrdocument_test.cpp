// SPDX-License-Identifier: BSD-3-Clause

#include "deepimage.h"
#include "deepmerge.h"
#include "exrdocument.h"

#include <OpenEXR/ImfChannelList.h>
#include <OpenEXR/ImfDeepFrameBuffer.h>
#include <OpenEXR/ImfDeepScanLineOutputFile.h>
#include <OpenEXR/ImfHeader.h>
#include <OpenEXR/ImfPartType.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace Exr = OPENEXR_IMF_NAMESPACE;
using namespace otexr;
namespace {
void check(bool value, const char *message) {
  if (!value) throw std::runtime_error(message);
}
template <class F>
void rejects(F f) {
  bool caught = false;
  try {
    f();
  } catch (const std::exception &) {
    caught = true;
  }
  check(caught, "Expected explicit rejection");
}
DeepImage fixture() {
  DeepImage image;
  image.dataWindow = image.displayWindow = {-5, -7, -4, -7};
  image.sampleCounts                     = {2, 0};
  auto channel = [&](const char *name, std::vector<float> values) {
    image.channels.push_back({name, SampleType::Float, std::move(values)});
  };
  channel("R", {4, 0});
  channel("G", {0, 1});
  channel("B", {-2, 0});
  channel("A", {0.5f, 0.5f});
  channel("Z", {2, 1});
  channel("ZBack", {2, 1});
  image.channels.push_back(
      {"ID", SampleType::UInt,
       std::vector<std::uint32_t>{0xffffffffu, 16777217u}});
  return image;
}
void testPointMerge() {
  using Floats = std::vector<float>;
  using UInts  = std::vector<std::uint32_t>;
  auto a       = fixture();
  auto b       = fixture();
  b.channels.resize(5);  // RGBA + Z. The source alone has ZBack and ID.
  a.channels[0].type = SampleType::Half;
  b.channels.push_back({"SO", SampleType::Float, Floats{0, 1}});
  b.channels.push_back({"ColumnIndex", SampleType::UInt, UInts{5, 0}});
  b.channels.push_back({"mask", SampleType::Half, Floats{0.25f, 0.5f}});

  const auto merged = mergePointLayers(a, b);
  validateDeepImage(merged);
  auto channel = [](const DeepImage &image,
                    const char *name) -> const DeepChannel & {
    for (const auto &c : image.channels)
      if (c.name == name) return c;
    throw std::runtime_error(std::string("Missing merged channel: ") + name);
  };
  check(merged.sampleCounts == UInts{4, 0} && merged.channels.size() == 10 &&
            merged.dataWindow.minX == -5 && merged.displayWindow.minY == -7,
        "Deep merge changed windows, count spans or channels");
  // At Z=1 the higher SO wins. At Z=2 the higher column index wins.
  check(std::get<Floats>(channel(merged, "Z").samples) == Floats{1, 1, 2, 2} &&
            channel(merged, "ZBack").samples == channel(merged, "Z").samples &&
            std::get<UInts>(channel(merged, "ID").samples) ==
                UInts{0, 16777217u, 0, 0xffffffffu} &&
            std::get<UInts>(channel(merged, "ColumnIndex").samples) ==
                UInts{0, 0, 5, 0},
        "Deep merge lost exact IDs, point depth or SO/column ordering");
  check(channel(merged, "R").type == SampleType::Float &&
            channel(merged, "mask").type == SampleType::Half &&
            std::get<Floats>(channel(merged, "mask").samples) ==
                Floats{0.5f, 0, 0.25f, 0},
        "Deep merge lost channel precision or auxiliary values");

  auto tied = b;
  tied.channels.resize(5);
  const auto stable = mergePointLayers(a, tied);
  check(std::get<UInts>(channel(stable, "ID").samples) ==
            UInts{16777217u, 0, 0xffffffffu, 0},
        "Deep merge did not preserve input order on exact ties");
  auto split         = b;
  split.sampleCounts = {1, 1};
  const auto spans   = mergePointLayers(a, split);
  check(
      spans.sampleCounts == UInts{3, 1} &&
          std::get<Floats>(channel(spans, "Z").samples) == Floats{1, 2, 2, 1} &&
          std::get<Floats>(channel(spans, "mask").samples) ==
              Floats{0, 0.25f, 0, 0.5f},
      "Deep merge crossed pixel boundaries");
  auto bad = b;
  bad.dataWindow.minX++;
  bad.dataWindow.maxX++;
  rejects([&] { mergePointLayers(a, bad); });
  bad = b;
  bad.displayWindow.minX--;
  rejects([&] { mergePointLayers(a, bad); });
  bad                     = a;
  bad.channels[5].samples = Floats{3, 1};
  rejects([&] { mergePointLayers(a, bad); });
  bad                     = b;
  bad.channels[5].samples = Floats{0, std::numeric_limits<float>::infinity()};
  rejects([&] { mergePointLayers(a, bad); });
  bad                     = b;
  bad.channels[4].samples = Floats{0, std::numeric_limits<float>::quiet_NaN()};
  rejects([&] { mergePointLayers(a, bad); });
  bad                      = b;
  bad.channels.back().name = "ID";
  rejects([&] { mergePointLayers(a, bad); });
  bad = b;
  bad.channels.erase(bad.channels.begin());
  rejects([&] { mergePointLayers(a, bad); });

  DeepLimits limits;
  limits.samplesPerPixel = 3;
  rejects([&] { mergePointLayers(a, b, limits); });
  limits         = DeepLimits();
  limits.samples = 3;
  rejects([&] { mergePointLayers(a, b, limits); });
  limits          = DeepLimits();
  limits.channels = 9;
  rejects([&] { mergePointLayers(a, b, limits); });
  limits = DeepLimits();
  // Enough for the merged layout alone, but not the per-pixel sort buffer.
  limits.bytes = 2 * sizeof(std::uint32_t) + 3 * sizeof(std::uint64_t) +
                 4 * 10 * sizeof(std::uint32_t);
  rejects([&] { mergePointLayers(a, b, limits); });
}

void writeDeepFixture(const std::filesystem::path &path) {
  Exr::Header header(1, 1);
  header.setType(Exr::DEEPSCANLINE);
  header.compression() = Exr::ZIPS_COMPRESSION;
  header.channels().insert("Z", Exr::Channel(Exr::FLOAT));
  header.channels().insert("A", Exr::Channel(Exr::FLOAT));
  header.channels().insert("ID", Exr::Channel(Exr::UINT));
  Exr::DeepScanLineOutputFile output(path.string().c_str(), header);
  std::uint32_t count = 2;
  float depths[] = {2, 1}, alpha[] = {0.5f, 0.5f};
  float *z = depths, *a = alpha;
  Exr::DeepFrameBuffer buffer;
  buffer.insertSampleCountSlice(Exr::Slice(Exr::UINT,
                                           reinterpret_cast<char *>(&count),
                                           sizeof(count), sizeof(count)));
  buffer.insert("Z", Exr::DeepSlice(Exr::FLOAT, reinterpret_cast<char *>(&z),
                                    sizeof(z), sizeof(z), sizeof(float)));
  buffer.insert("A", Exr::DeepSlice(Exr::FLOAT, reinterpret_cast<char *>(&a),
                                    sizeof(a), sizeof(a), sizeof(float)));
  std::uint32_t ids[] = {16777217u, 0xffffffffu};
  auto *id            = ids;
  buffer.insert("ID", Exr::DeepSlice(Exr::UINT, reinterpret_cast<char *>(&id),
                                     sizeof(id), sizeof(id), sizeof(*id)));
  output.setFrameBuffer(buffer);
  output.writePixels(1);
}

void testDeepOutput(const std::filesystem::path &directory) {
  const auto path = directory / std::filesystem::u8path(u8"render-\u00e9.exr");
  auto source     = fixture();
  source.dataWindow.maxY++;
  source.displayWindow = {-6, -8, 0, 0};
  source.sampleCounts  = {2, 0, 0, 1};
  for (auto &ch : source.channels)
    std::visit([](auto &v) { v.push_back(v.front()); }, ch.samples);
  source.channels[0].type = SampleType::Half;
  source.channels.push_back(
      {"SO", SampleType::Float, std::vector<float>{-3.5f, 7, -3.5f}});
  source.channels.push_back(
      {"ColumnZ", SampleType::Float, std::vector<float>{12, -2, 12}});
  source.channels.push_back(
      {"aux.mask", SampleType::Half, std::vector<float>{0.125f, -2, 65504}});
  source.channels.push_back(
      {"aux.weight", SampleType::Float, std::vector<float>{0.1f, -2, 1}});
  source.channels.push_back(
      {"ColumnIndex", SampleType::UInt, std::vector<std::uint32_t>{2, 5, 2}});

  DeepLimits limits;
  // Exact allowance for count and prefix tables, grids and packed planes.
  limits.bytes = 4 * sizeof(std::uint32_t) + 5 * sizeof(std::uint64_t) +
                 source.channels.size() *
                     (4 * sizeof(char *) + 3 * sizeof(std::uint32_t)) +
                 2 * 3 * sizeof(std::uint16_t);  // Packed R and aux.mask.
  --limits.bytes;
  rejects([&] { writeDeepScanlines(path, source, limits); });
  ++limits.bytes;
  auto invalid                = source;
  invalid.channels[5].samples = std::vector<float>{3, 1, 2};  // ZBack != Z.
  rejects([&] { writeDeepScanlines(path, invalid); });
  invalid = source;
  invalid.channels[7].samples =
      std::vector<float>{std::numeric_limits<float>::infinity(), 7, 0};
  rejects([&] { writeDeepScanlines(path, invalid); });
  invalid                     = source;
  invalid.channels[3].samples = std::vector<float>{1.1f, 0.5f, 0.5f};
  rejects([&] { writeDeepScanlines(path, invalid); });
  invalid                     = source;
  invalid.channels[0].samples = std::vector<float>{0.1f, 0, 4};
  rejects([&] { writeDeepScanlines(path, invalid); });
  invalid.channels[0].samples = std::vector<float>{65536, 0, 4};
  rejects([&] { writeDeepScanlines(path, invalid); });
  invalid                         = source;
  invalid.channels.back().type    = SampleType::Float;
  invalid.channels.back().samples = std::vector<float>{2, 5, 2};
  rejects([&] { writeDeepScanlines(path, invalid); });
  invalid = source;
  invalid.channels.erase(invalid.channels.begin() + 4);
  rejects([&] { writeDeepScanlines(path, invalid); });
  check(!std::filesystem::exists(path), "Invalid input created a deep file");
  rejects([&] { writeDeepScanlines(directory, source); });

  writeDeepScanlines(path, source, limits);
  const auto decoded = readDeepScanlines(path, 0, limits);
  check(decoded.dataWindow.minX == -5 && decoded.dataWindow.minY == -7 &&
            decoded.dataWindow.maxX == -4 && decoded.dataWindow.maxY == -6 &&
            decoded.displayWindow.minX == -6 &&
            decoded.displayWindow.minY == -8 &&
            decoded.displayWindow.maxX == 0 &&
            decoded.displayWindow.maxY == 0 &&
            decoded.sampleCounts == source.sampleCounts &&
            decoded.channels.size() == source.channels.size(),
        "Deep output windows, counts or channels changed");
  for (const auto &ch : source.channels) {
    const auto it = std::find_if(
        decoded.channels.begin(), decoded.channels.end(),
        [&](const DeepChannel &other) { return other.name == ch.name; });
    check(it != decoded.channels.end() && it->type == ch.type &&
              it->samples == ch.samples,
          "Deep output changed sample order, precision or values");
  }
  check(flattenPointSamples(decoded) == flattenPointSamples(source),
        "Deep output changed premultiplied color or opacity");

  // A frame with no visible columns has a valid all-zero count table.
  source.channels.erase(source.channels.begin() + 5);  // Optional ZBack.
  source.sampleCounts = {0, 0, 0, 0};
  for (auto &ch : source.channels)
    std::visit([](auto &v) { v.clear(); }, ch.samples);
  const auto empty = directory / "empty.exr";
  writeDeepScanlines(empty, source);
  check(readDeepScanlines(empty).sampleCounts == source.sampleCounts,
        "Empty deep frame lost transparency");
}
}  // namespace

int main() {
  std::filesystem::path directory;
  try {
    testPointMerge();
    auto foreground = fixture();
    auto back       = fixture();
    for (auto &c : back.channels)
      if (c.name == "Z" || c.name == "ZBack")
        c.samples = std::vector<float>{4, 3};
    auto held = compositePointSamples(back, foreground, true);
    check(held[0][3] == 0.1875f && held[0][0] == 0.5f && held[1][3] == 0,
          "Holdout must attenuate color and opacity");
    auto merged = compositePointSamples(back, foreground, false);
    check(merged[0][3] == 0.9375f && merged[0][0] == 2.5f,
          "Point composite ordering failed");
    auto tied = compositePointSamples(back, back, true);
    check(tied[0][3] == 0.625f, "First input must win equal depth");
    DeepLimits small;
    small.samplesPerPixel = 3;
    rejects([&] { compositePointSamples(back, foreground, false, small); });
    back.displayWindow.minX++;
    rejects([&] { compositePointSamples(back, foreground, false); });
    auto image        = fixture();
    const auto layout = validateDeepImage(image);
    check(layout.width == 2 && layout.height == 1 &&
              layout.offsets == std::vector<std::uint64_t>({0, 2, 2}),
          "Offset window or zero-sample span lost");
    const auto flat = flattenPointSamples(image);
    check(flat[0] == std::array<float, 4>({2, 1, -1, 0.75f}) &&
              flat[1] == std::array<float, 4>({0, 0, 0, 0}),
          "Depth sorting, HDR, signed values or alpha-over differ");
    const auto &ids =
        std::get<std::vector<std::uint32_t>>(image.channels[6].samples);
    check(ids[0] == 0xffffffffu && ids[1] == 16777217u,
          "UINT IDs lost precision");
    check(image.sampleCounts == std::vector<std::uint32_t>({2, 0}),
          "Flatten modified source samples");
    DeepLimits limits;
    limits.samples = 1;
    rejects([&] { validateDeepImage(image, limits); });
    limits       = DeepLimits();
    limits.bytes = 1;
    rejects([&] {
      planDeepStorage(image.dataWindow, image.sampleCounts, 7, limits);
    });
    image.channels[5].samples = std::vector<float>{3, 1};
    rejects([&] { flattenPointSamples(image); });
    image                      = fixture();
    image.channels.back().name = "Z";
    rejects([&] { validateDeepImage(image); });
    image                 = fixture();
    image.sampleCounts[0] = 3;
    rejects([&] { validateDeepImage(image); });

    directory =
        std::filesystem::temp_directory_path() /
        ("ot3d-exr-" + std::to_string(std::chrono::high_resolution_clock::now()
                                          .time_since_epoch()
                                          .count()));
    std::filesystem::create_directories(directory);
    testDeepOutput(directory);
    const auto path = directory / "deep.exr";
    writeDeepFixture(path);
    // Rename after writing to exercise the native-path inspector on Windows.
    const auto unicode =
        directory / std::filesystem::u8path(u8"deep-\u00e9.exr");
    std::filesystem::rename(path, unicode);
    const auto metadata = inspectDocument(unicode);
    check(metadata.size() == 1 && metadata[0].deep &&
              metadata[0].storage == Exr::DEEPSCANLINE &&
              metadata[0].channels.size() == 3,
          "Official OpenEXR deep metadata discovery failed");
    const auto decoded = readDeepScanlines(unicode);
    check(decoded.sampleCounts == std::vector<std::uint32_t>{2}, "Deep count");
    check(
        decoded.channels.at(1).name == "ID" &&
            std::get<std::vector<std::uint32_t>>(decoded.channels[1].samples) ==
                std::vector<std::uint32_t>{16777217u, 0xffffffffu},
        "Exact decoded IDs");
    check(std::get<std::vector<float>>(decoded.channels.at(2).samples) ==
              std::vector<float>{2, 1},
          "Depth order");
    rejects([&] { readDeepScanlines(unicode, 1); });
    DeepLimits capped;
    capped.samples = 1;
    rejects([&] { readDeepScanlines(unicode, 0, capped); });
    capped.bytes = 1;
    rejects([&] { readDeepScanlines(unicode, 0, capped); });
    std::ofstream(directory / "bad.exr") << "invalid";
    rejects([&] { inspectDocument(directory / "bad.exr"); });
    std::filesystem::remove_all(directory);
    std::cout
        << "PASS deep round trip, exact UINT IDs, point flattening, limits, "
           "volume rejection and native OpenEXR metadata inspection\n";
    return 0;
  } catch (const std::exception &error) {
    if (!directory.empty()) std::filesystem::remove_all(directory);
    std::cerr << error.what() << '\n';
    return 1;
  }
}
