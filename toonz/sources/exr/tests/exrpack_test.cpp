// SPDX-License-Identifier: BSD-3-Clause
#include "exrpack.h"
#include "numberedpass.h"
#include <OpenEXR/ImfOutputFile.h>
#include <OpenEXR/ImfInputFile.h>
#include <OpenEXR/ImfHeader.h>
#include <OpenEXR/ImfChannelList.h>
#include <OpenEXR/ImfFrameBuffer.h>
#include <filesystem>
#include <stdexcept>
#include <cstdint>
#include <chrono>
namespace E = OPENEXR_IMF_NAMESPACE;
int main() {
  otexr::NumberedPass numbered("dir2/beauty.0099.EXR");
  if (numbered.first != 99 || numbered.at(100) != "dir2/beauty.0100.EXR" ||
      otexr::NumberedPass("a9.exr").at(10) != "a10.exr")
    throw std::runtime_error("Sequence numbering");
  try {
    otexr::NumberedPass invalid("dir2/beauty.exr");
    throw std::runtime_error("Unnumbered sequence accepted");
  } catch (const std::invalid_argument &) {
  }
  namespace fs = std::filesystem;
  auto dir     = fs::temp_directory_path() /
             ("ot3d-pack-" +
              std::to_string(
                  std::chrono::steady_clock::now().time_since_epoch().count()));
  if (!fs::create_directory(dir)) return 1;
  auto a = (dir / "a.exr").string(), b = (dir / "b.exr").string(),
       out = (dir / "out.exr").string();
  try {
    E::Header h(2, 1);
    h.dataWindow()      = IMATH_NAMESPACE::Box2i({-3, 7}, {-2, 7});
    h.displayWindow()   = h.dataWindow();
    float red[]         = {-2, 4};
    std::uint32_t ids[] = {16777217u, 0xffffffffu};
    E::FrameBuffer frame;
    frame.insert("R", E::Slice::Make(E::FLOAT, red, h.dataWindow()));
    frame.insert("ID", E::Slice::Make(E::UINT, ids, h.dataWindow()));
    h.channels().insert("R", E::Channel(E::FLOAT));
    h.channels().insert("ID", E::Channel(E::UINT));
    for (const auto &file : {a, b}) {
      E::OutputFile writer(file.c_str(), h);
      writer.setFrameBuffer(frame);
      writer.writePixels(1);
    }
    bool rejected = false;
    try {
      otexr::packPasses({{"", a}, {"", b}}, out);
    } catch (const std::exception &) {
      rejected = true;
    }
    if (!rejected) throw std::runtime_error("Duplicate accepted");
    // Interactive rendering packs Beauty, a named tap, a selected column
    // and an automatic data pass in the same frame.
    otexr::packPasses({{"", a}, {"geo", b}, {"Col2", a}, {"Col2_Depth", b}},
                      out);
    E::InputFile reader(out.c_str());
    if (reader.header().dataWindow() != h.dataWindow())
      throw std::runtime_error("Offset lost");
    E::FrameBuffer result;
    result.insert("R", E::Slice::Make(E::FLOAT, red, h.dataWindow()));
    result.insert("geo.ID", E::Slice::Make(E::UINT, ids, h.dataWindow()));
    float column[2] = {}, depth[2] = {};
    result.insert("Col2.R", E::Slice::Make(E::FLOAT, column, h.dataWindow()));
    result.insert("Col2_Depth.R",
                  E::Slice::Make(E::FLOAT, depth, h.dataWindow()));
    red[0] = red[1] = 0;
    ids[0] = ids[1] = 0;
    reader.setFrameBuffer(result);
    reader.readPixels(7);
    if (column[0] != -2 || column[1] != 4 || depth[0] != -2 || depth[1] != 4)
      throw std::runtime_error("EXR render layers lost HDR samples");
    if (red[0] != -2 || red[1] != 4 || ids[0] != 16777217u ||
        ids[1] != 0xffffffffu)
      throw std::runtime_error("Channel values changed");
  } catch (...) {
    fs::remove_all(dir);
    throw;
  }
  fs::remove_all(dir);
}
