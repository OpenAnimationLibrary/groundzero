// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include "../exr/deepmerge.h"
#include "../exr/exrdocument.h"
#include "../toonzlib/exrlevelloader.h"
#include "toonz/dpiscale.h"
#include "toonz/scenefx.h"
#include "toonz/sceneproperties.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshexrlevel.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toutputproperties.h"
#include "trenderer.h"
#include "trop.h"
#include "ttile.h"
#include "tutil.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace DeepExrExport {

struct Plane {
  int index;  // Xsheet column, zero-based
  double z, so, distance;
  TXshLevelColumn *column;
  TXshDeepExrLevel *deep;
};

// Export the visible source columns, like flat render. A downstream FX graph
// may combine several inputs and cannot be assigned a single column depth.
inline std::vector<Plane> collectPlanes(TXsheet *xsh, double frame) {
  const auto cameraId  = xsh->getStageObjectTree()->getCurrentCameraId();
  const double cameraZ = xsh->getStageObject(cameraId)->getZ(frame);
  std::vector<Plane> planes;
  for (int index = 0; index < xsh->getColumnCount(); ++index) {
    auto *source = xsh->getColumn(index);
    auto *column = source ? source->getLevelColumn() : nullptr;
    if (!column || !column->isPreviewVisible() || column->isEmpty()) continue;

    // Remapping selects the exposure only. As in FxBuilder, stage channels
    // use scene time, including parent pegbars, cycles and animation offsets.
    const auto cell = column->getRemappedCell(tfloor(frame));
    if (cell.isEmpty()) continue;
    auto *object = xsh->getStageObject(TStageObjectId::ColumnId(index));
    if (column->isMask() || !cell.getSimpleLevel() ||
        isNativeModelLevel(cell.m_level->getType()) ||
        object->hasSpatialOrientation())
      throw std::runtime_error(
          "Only flat drawing columns are supported. Hide masks, sub-scenes, "
          "3D models and tilted drawings before exporting.");
    const double z = object->getZ(frame), so = object->getSO(frame);
    // TStageObject::perspective uses a camera-to-table distance of 1000.
    const double distance = 1000.0 + cameraZ - z;
    for (double value : {z, so, distance})
      if (!std::isfinite(value) ||
          std::abs(value) > (std::numeric_limits<float>::max)())
        throw std::runtime_error("Invalid camera or column depth or order.");
    TAffine placement;
    if (!getColumnPlacement(placement, xsh, frame, index, false)) continue;
    auto *deep = dynamic_cast<TXshDeepExrLevel *>(cell.getSimpleLevel());
    planes.push_back({index, z, so, distance, column, deep});
  }

  // Reverse the normal back-to-front PlacedFx order. Keep camera distance
  // exact: equal Z samples are ordered by SO and then by column, not offsets.
  std::sort(planes.begin(), planes.end(), [](const Plane &a, const Plane &b) {
    return std::tie(a.z, a.so, a.index) > std::tie(b.z, b.so, b.index);
  });
  return planes;
}

class RenderScope {
  TRenderer renderer;
  unsigned long id;
  double time;

public:
  explicit RenderScope(double frame)
      : renderer(1), id(TRenderer::buildRenderId()), time(frame) {
    if (TRenderer::renderId() != static_cast<unsigned long>(-1))
      throw std::runtime_error("A render is already active on this thread.");
    renderer.enablePrecomputing(false);
    renderer.install(id);
    try {
      renderer.declareRenderStart(id);
      renderer.declareFrameStart(time);
    } catch (...) {
      renderer.uninstall();
      throw;
    }
  }
  ~RenderScope() {
    renderer.declareFrameEnd(time);
    renderer.declareRenderEnd(id);
    renderer.uninstall();
  }
};

inline otexr::DeepImage renderDrawings(ToonzScene *scene, double frame,
                                       const std::vector<Plane> &planes,
                                       const otexr::DeepLimits &limits) {
  TXsheet *xsh    = scene->getXsheet();
  const auto size = scene->getCurrentCamera()->getRes();
  // Account for the writer's pointer grids, sample counts, prefix table and
  // eight 32-bit channels before rendering, even for completely empty pixels.
  constexpr std::uint64_t channels = 8;
  constexpr auto perPixel =
      channels * sizeof(char *) + sizeof(std::uint32_t) + sizeof(std::uint64_t);
  const auto pixels = std::uint64_t(size.lx) * size.ly;
  const auto tables = perPixel * pixels + sizeof(std::uint64_t);
  if (channels > limits.channels || tables >= limits.bytes)
    throw std::runtime_error(
        "Reduce the camera resolution for Deep EXR export.");
  const auto capacity = std::min<std::uint64_t>(
      {limits.samples, pixels * planes.size(),
       (limits.bytes - tables) / (channels * sizeof(float))});

  otexr::DeepImage image;
  image.dataWindow = image.displayWindow = {0, 0, size.lx - 1, size.ly - 1};
  image.sampleCounts.resize(pixels);
  for (const char *name : {"R", "G", "B", "A", "Z", "SO", "ColumnZ"})
    image.channels.push_back(
        {name, otexr::SampleType::Float, std::vector<float>()});
  image.channels.push_back(
      {"ColumnIndex", otexr::SampleType::UInt, std::vector<std::uint32_t>()});
  if (planes.empty()) return image;  // Transparent gaps in a sequence.
  for (auto &channel : image.channels)
    std::visit([capacity](auto &values) { values.reserve(capacity); },
               channel.samples);
  auto values = [&](int i) -> std::vector<float> & {
    return std::get<std::vector<float>>(image.channels[i].samples);
  };
  auto &indices =
      std::get<std::vector<std::uint32_t>>(image.channels[7].samples);

  // Render bounded horizontal bands so the number of columns does not
  // multiply the full-frame working set. Render order is OpenEXR top down.
  constexpr std::uint64_t bandBytes = 64ull * 1024 * 1024;
  const auto rowBytes =
      sizeof(TPixelF) * std::uint64_t(size.lx) * planes.size();
  if (rowBytes > bandBytes)
    throw std::runtime_error("Too many columns for Deep EXR export.");
  const int rows = std::min<int>(size.ly, int(bandBytes / rowBytes));

  RenderScope scope(frame);
  TRenderSettings settings =
      scene->getProperties()->getOutputProperties()->getRenderSettings();
  settings.m_bpp                    = 128;
  settings.m_linearColorSpace       = true;
  settings.m_activeChecks.m_enabled = false;
  settings.m_shrinkX = settings.m_shrinkY = 1;
  settings.m_cameraBox =
      TRectD(-0.5 * size.lx, -0.5 * size.ly, 0.5 * size.lx, 0.5 * size.ly);
  std::vector<TRasterFxP> roots;
  for (const auto &plane : planes) {
    TRasterFxP root =
        buildSceneFx(scene, frame, xsh, TFxP(plane.column->getFx()),
                     BSFX_DEFAULT_TR, false, TOutputProperties::AllLevels, 1.0);
    if (!root) throw std::runtime_error("Cannot build a column render.");
    roots.push_back(root);
  }

  std::vector<TPixelF> band(std::size_t(rows) * size.lx * planes.size());
  for (int top = 0; top < size.ly; top += rows) {
    const int height = std::min(rows, size.ly - top);
    const TPointD origin(-0.5 * size.lx, 0.5 * size.ly - top - height);
    const auto area = std::size_t(size.lx) * height;
    for (std::size_t i = 0; i < planes.size(); ++i) {
      TRasterFP raster(size.lx, height);
      raster->clear();
      raster->setLinear(true);
      TTile tile(raster, origin);
      roots[i]->compute(tile, frame, settings);
      raster = tile.getRaster();
      if (!raster) throw std::runtime_error("Expected a float column render.");
      if (!raster->isLinear())
        TRop::toLinearRGB(raster, settings.m_colorSpaceGamma);
      raster->lock();
      for (int y = 0; y < height; ++y)
        std::copy_n(raster->pixels(height - 1 - y), size.lx,
                    band.data() + i * area + std::size_t(y) * size.lx);
      raster->unlock();
    }

    for (std::size_t p = 0; p < area; ++p) {
      auto &count = image.sampleCounts[std::size_t(top) * size.lx + p];
      for (std::size_t i = 0; i < planes.size(); ++i) {
        const auto &pixel = band[i * area + p];
        if (pixel.m == 0) continue;
        if (indices.size() >= capacity || count >= limits.samplesPerPixel)
          throw std::runtime_error(
              "Deep EXR sample budget exceeded. Reduce the camera resolution "
              "or hide some columns.");
        ++count;
        values(0).push_back(pixel.r);
        values(1).push_back(pixel.g);
        values(2).push_back(pixel.b);
        values(3).push_back(pixel.m);
        values(4).push_back(float(planes[i].distance));
        values(5).push_back(float(planes[i].so));
        values(6).push_back(float(planes[i].z));
        indices.push_back(std::uint32_t(planes[i].index));
      }
    }
  }
  return image;
}
// A deep plate already contains camera-space samples. Reopen the selected
// source frame directly. Never generate points from its Viewer preview.
inline otexr::DeepImage readPlate(ToonzScene *scene, double frame,
                                  const Plane &plane,
                                  const otexr::DeepLimits &limits) {
  TXsheet *xsh        = scene->getXsheet();
  const auto cell     = plane.column->getRemappedCell(tfloor(frame));
  const auto cameraId = xsh->getStageObjectTree()->getCurrentCameraId();
  auto *camera        = xsh->getStageObject(cameraId);
  const auto cameraZ  = camera->getZ(frame);
  const TAffine view =
      camera->getPlacement(frame) * TScale((1000.0 + cameraZ) / 1000.0);
  TAffine placement;
  if (!getColumnPlacement(placement, xsh, frame, plane.index, false) ||
      std::abs(view.det()) < 1.e-12 ||
      !(getDpiAffine(scene->getCurrentCamera()).inv() * view.inv() * placement *
        getDpiAffine(plane.deep, cell.m_frameId, true))
           .isIdentity() ||
      plane.z != 0 || plane.so != 0)
    throw std::runtime_error(
        "Keep Deep EXR inputs camera-aligned with original DPI and neutral Z "
        "and SO. "
        "Their samples already contain depth and order.");
  if (scene->getProperties()->isColumnColorFilterOnRenderEnabled() &&
      (plane.column->getColorFilterId() != 0 ||
       (plane.column->isCamstandVisible() &&
        plane.column->getOpacity() != 255)))
    throw std::runtime_error(
        "Remove color filters and opacity changes from Deep EXR inputs.");

  int part = -1;
  const auto source =
      ExrLevel::resolveDeepFrame(plane.deep, cell.m_frameId, part);
#ifdef Q_OS_WIN
  const auto path = std::filesystem::path(source.getQString().toStdWString());
#else
  const auto path =
      std::filesystem::u8path(source.getQString().toUtf8().constData());
#endif
  auto image      = otexr::readDeepScanlines(path, part, limits);
  const auto size = scene->getCurrentCamera()->getRes();
  const auto w    = image.displayWindow;
  if (std::int64_t(w.maxX) - w.minX + 1 != size.lx ||
      std::int64_t(w.maxY) - w.minY + 1 != size.ly)
    throw std::runtime_error(
        "Match the camera resolution to the Deep EXR display window.");
  return image;
}

inline otexr::DeepImage renderFrame(ToonzScene *scene, double frame,
                                    const otexr::DeepLimits &limits) {
  const auto size = scene->getCurrentCamera()->getRes();
  if (size.lx <= 0 || size.ly <= 0 ||
      std::uint64_t(size.lx) > limits.pixels / size.ly)
    throw std::runtime_error("Invalid or excessive camera resolution.");
  const auto planes = collectPlanes(scene->getXsheet(), frame);
  std::vector<Plane> drawings;
  for (const auto &plane : planes)
    if (!plane.deep) drawings.push_back(plane);

  otexr::DeepImage result;
  if (!drawings.empty() || planes.empty())
    result = renderDrawings(scene, frame, drawings, limits);
  for (const auto &plane : planes) {
    if (!plane.deep) continue;
    auto plate = readPlate(scene, frame, plane, limits);
    if (result.channels.empty())
      result = std::move(plate);
    else
      result = otexr::mergePointLayers(result, plate, limits);
  }
  return result;
}
}  // namespace DeepExrExport
