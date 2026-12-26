#include "stdfx.h"
#include "t3dsource.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <locale>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace {
template <class PIXEL>
void copyPixels(TRasterPT<PIXEL> raster,
                const std::vector<otglb::ColorPixel> &pixels, int offset) {
  using Channel = typename PIXEL::Channel;
  const double maximum = PIXEL::maxChannelValue;
  raster->lock();
  const int width = raster->getLx();
  const int rows = int(pixels.size() / width);
  for (int y = 0; y < rows; ++y) {
    auto *row = raster->pixels(y + offset);
    for (int x = 0; x < width; ++x) {
      const auto p = otglb::outputPixel(pixels[std::size_t(y) * width + x],
                                        raster->isLinear());
      row[x]       = PIXEL(otglb::displayChannel<Channel>(p.r, maximum),
                           otglb::displayChannel<Channel>(p.g, maximum),
                           otglb::displayChannel<Channel>(p.b, maximum),
                           otglb::displayChannel<Channel>(p.alpha, maximum));
    }
  }
  raster->unlock();
}
// Premultiplied colours of a raster, rows from the bottom
template <class PIXEL>
void readColorPixels(const TRasterPT<PIXEL> &raster,
                     std::vector<otglb::ColorPixel> &pixels) {
  const float maximum = float(PIXEL::maxChannelValue);
  const int w = raster->getLx(), h = raster->getLy();
  raster->lock();
  for (int y = 0; y < h; ++y) {
    const PIXEL *row = raster->pixels(y);
    for (int x = 0; x < w; ++x) {
      const PIXEL &p                 = row[x];
      pixels[std::size_t(y) * w + x] = {p.r / maximum, p.g / maximum,
                                        p.b / maximum, p.m / maximum};
    }
  }
  raster->unlock();
}
}  // namespace

class ImagePlaneFx final : public TStandardRasterFx, public T3DRenderSource {
  FX_PLUGIN_DECLARATION(ImagePlaneFx)
  TRasterFxPort m_input;

  // The input rendered last: the tiles of a frame, and the 3D nodes
  // downstream, all ask for the same texture, which would otherwise be
  // rendered again for each of them
  struct Texture {
    std::string key;
    std::shared_ptr<const std::vector<otglb::ColorPixel>> pixels;
  };
  mutable std::mutex m_textureMutex;
  mutable Texture m_texture;

  std::shared_ptr<const otglb::RenderScene> scene(
      double frame, const int *canceled,
      const std::vector<otglb::ModelTransform> *transforms,
      const TRenderSettings *settings,
      const std::shared_ptr<const otglb::SurfaceRequest> &surface = {},
      const otglb::LightingRig *lighting = nullptr) const {
    if (!m_input.isConnected()) return {};
    TRenderSettings neutral = settings ? *settings : TRenderSettings();
    neutral.m_affine = TAffine();
    // 16 bits per channel for a deeper output, not to band its gradients
    const bool deep            = neutral.m_bpp > 32;
    neutral.m_bpp              = deep ? 64 : 32;
    neutral.m_linearColorSpace = false;
    auto *input = static_cast<TRasterFx *>(m_input.getFx());
    TRectD bbox;
    if (!input->doGetBBox(frame, bbox, neutral) || bbox.isEmpty()) return {};
    if (!std::isfinite(bbox.x0) || !std::isfinite(bbox.y0) ||
        !std::isfinite(bbox.x1) || !std::isfinite(bbox.y1))
      throw std::runtime_error("Image Plane requires a finite input bounding box.");
    const double x0 = std::floor(bbox.x0), y0 = std::floor(bbox.y0);
    const double width = std::ceil(bbox.x1) - x0;
    const double height = std::ceil(bbox.y1) - y0;
    if (!(width > 0 && height > 0 && width <= 8192 && height <= 8192 &&
          width * height <= 16.0 * 1024 * 1024))
      throw std::runtime_error("Image Plane input exceeds the 16 megapixel limit.");
    const int w = int(width), h = int(height);

    std::ostringstream key;
    key.imbue(std::locale::classic());
    key.precision(17);
    key << frame << ' ' << neutral.m_bpp << ' ' << x0 << ' ' << y0 << ' ' << w
        << ' ' << h << ' ' << input->getAlias(frame, neutral);

    std::shared_ptr<const std::vector<otglb::ColorPixel>> texture;
    {
      // Held while rendering: the other tiles wait for this texture
      std::lock_guard<std::mutex> lock(m_textureMutex);
      if (m_texture.pixels && m_texture.key == key.str())
        texture = m_texture.pixels;
      else {
        auto pixels = std::make_shared<std::vector<otglb::ColorPixel>>(
            std::size_t(w) * h);
        if (deep) {
          TRaster64P raster(w, h);
          raster->clear();
          TTile source(raster, TPointD(x0, y0));
          input->compute(source, frame, neutral);
          if (canceled && *canceled) return {};
          readColorPixels(raster, *pixels);
        } else {
          TRaster32P raster(w, h);
          raster->clear();
          TTile source(raster, TPointD(x0, y0));
          input->compute(source, frame, neutral);
          if (canceled && *canceled) return {};
          readColorPixels(raster, *pixels);
        }
        m_texture.key    = key.str();
        m_texture.pixels = pixels;
        texture          = pixels;
      }
    }
    auto prepared = otglb::prepareImagePlane(
        w, h, std::move(texture),
        transforms ? *transforms : std::vector<otglb::ModelTransform>{}, surface, canceled);
    if (surface && lighting) {
      prepared.useLightingRig = true;
      prepared.lighting = *lighting;
    }
    return std::make_shared<otglb::RenderScene>(std::move(prepared));
  }

public:
  void dryCompute3D(double frame, const TRenderSettings &settings) const override {
    if (!m_input.isConnected()) return;
    TRenderSettings neutral(settings);
    neutral.m_affine = TAffine();
    neutral.m_bpp = neutral.m_bpp > 32 ? 64 : 32;
    neutral.m_linearColorSpace = false;
    auto *input = static_cast<TRasterFx *>(m_input.getFx());
    TRectD bounds;
    if (!input->doGetBBox(frame, bounds, neutral) || bounds.isEmpty()) return;
    if (!(std::isfinite(bounds.x0) && std::isfinite(bounds.y0) &&
          std::isfinite(bounds.x1) && std::isfinite(bounds.y1)))
      throw TException("Image Plane requires a finite source bounding box");
    bounds = TRectD(std::floor(bounds.x0), std::floor(bounds.y0),
                     std::ceil(bounds.x1), std::ceil(bounds.y1));
    if (!(bounds.getLx() <= 8192 && bounds.getLy() <= 8192 &&
          bounds.getLx() * bounds.getLy() <= 16.0 * 1024 * 1024))
      throw TException("Image Plane input exceeds the 16 megapixel limit");
    input->dryCompute(bounds, frame, neutral);
  }
  void doDryCompute(TRectD &, double frame, const TRenderSettings &settings) override {
    dryCompute3D(frame, settings);
  }

  ImagePlaneFx() {
    addInputPort("Source", m_input);
    enableComputeInFloat(true);
  }

  std::shared_ptr<const otglb::RenderScene> get3DRenderScene(
      double frame, const int *canceled,
      const otglb::LightingRig *lighting = nullptr,
      const std::vector<otglb::ModelTransform> *transforms = nullptr,
      const TRenderSettings *settings                      = nullptr,
      const otam::MaterialBindings *materials              = nullptr,
      const otam::InkBindings                            * = nullptr,
      const otam::NormalSmoothingStack * = nullptr,
      const std::shared_ptr<const otglb::SurfaceRequest> &surface = {}) const override {
    if (materials && !materials->empty())
      throw std::runtime_error(
          "A:M Material requires a native A:M model source");
    return scene(frame, canceled, transforms, settings, surface, lighting);
  }

  std::shared_ptr<const otglb::RenderScene> get3DRenderGeometry(
      double frame, const int *canceled,
      const std::vector<otglb::ModelTransform> *transforms = nullptr,
      const TRenderSettings *settings                      = nullptr,
      const otam::InkBindings * = nullptr,
      const std::shared_ptr<const otglb::SurfaceRequest> &surface = {}) const override {
    if (!m_input.isConnected()) return {};
    TRenderSettings neutral = settings ? *settings : TRenderSettings();
    neutral.m_affine = TAffine();
    TRectD source;
    auto *input = static_cast<TRasterFx *>(m_input.getFx());
    if (!input->doGetBBox(frame, source, neutral) || source.isEmpty())
      return {};
    if (!std::isfinite(source.x0) || !std::isfinite(source.y0) ||
        !std::isfinite(source.x1) || !std::isfinite(source.y1))
      throw std::runtime_error("Image Plane requires a finite input bounding box.");
    const double width = std::ceil(source.x1) - std::floor(source.x0);
    const double height = std::ceil(source.y1) - std::floor(source.y0);
    if (!(width > 0 && height > 0 && width <= 8192 && height <= 8192 &&
          width * height <= 16.0 * 1024 * 1024))
      throw std::runtime_error("Image Plane input exceeds the 16 megapixel limit.");
    return std::make_shared<otglb::RenderScene>(otglb::projectImagePlane(
        int(width), int(height),
        transforms ? *transforms : std::vector<otglb::ModelTransform>{}, surface, canceled));
  }

  bool doGetBBox(double frame, TRectD &bbox,
                 const TRenderSettings &settings) override {
    bbox = TRectD();
    if (!m_input.isConnected()) return false;
    try {
      TRenderSettings neutral = settings;
      neutral.m_affine = TAffine();
      TRectD source;
      if (!m_input->doGetBBox(frame, source, neutral) || source.isEmpty())
        return false;
      const double width = std::ceil(source.x1) - std::floor(source.x0);
      const double height = std::ceil(source.y1) - std::floor(source.y0);
      if (!(std::isfinite(width) && std::isfinite(height) && width > 0 &&
            height > 0 && width <= 8192 && height <= 8192))
        throw std::runtime_error("Image Plane requires a bounded input.");
      bbox = TRectD(-width / 2, -height / 2, width / 2, height / 2);
      return true;
    } catch (const std::exception &) {
      bbox = TRectD(-500, -500, 500, 500);
      return true;
    }
  }

  bool canHandle(const TRenderSettings &, double) override { return true; }
  int getMemoryRequirement(const TRectD &rect, double,
                           const TRenderSettings &) override {
    if (rect.isEmpty()) return 0;
    const double mb = std::ceil(rect.getLx()) * std::ceil(rect.getLy()) *
                      112.0 / (1024.0 * 1024.0);
    return int(std::min(double(std::numeric_limits<int>::max()), std::ceil(mb)));
  }
  bool toBeComputedInLinearColorSpace(bool, bool tileIsLinear) const override {
    return tileIsLinear;
  }
  void doCompute(TTile &tile, double frame,
                 const TRenderSettings &settings) override {
    tile.getRaster()->clear();
    if (!m_input.isConnected()) return;
    try {
      const auto result = scene(frame, settings.m_isCanceled, nullptr, &settings);
      if (!result || result->triangles.empty()) return;
      otglb::RenderTile request;
      request.width = tile.getRaster()->getLx();
      request.height = tile.getRaster()->getLy();
      request.x = tile.m_pos.x;
      request.y = tile.m_pos.y;
      const auto &a = settings.m_affine;
      request.affine = {{a.a11, a.a12, a.a13, a.a21, a.a22, a.a23}};
      if (!request.width || !request.height) return;
      const int height = request.height;
      const int band = std::max(1, std::min(128, 2 * 1024 * 1024 / request.width));
      for (int y = 0; y < height; y += band) {
        request.height = std::min(band, height - y);
        request.y = tile.m_pos.y + y;
        const auto pixels = otglb::renderTile(*result, request, settings.m_isCanceled);
        if (pixels.empty()) {
          tile.getRaster()->clear();
          return;
        }
        if (TRasterFP raster = tile.getRaster())
          copyPixels<TPixelF>(raster, pixels, y);
        else if (TRaster64P raster = tile.getRaster())
          copyPixels<TPixel64>(raster, pixels, y);
        else if (TRaster32P raster = tile.getRaster())
          copyPixels<TPixel32>(raster, pixels, y);
        else
          throw std::runtime_error("Unsupported Image Plane output pixel type.");
      }
    } catch (const std::exception &e) {
      throw TException(QString("Image Plane [%1]: %2")
                           .arg(QString::fromStdWString(getFxId()),
                                QString::fromUtf8(e.what()))
                           .toStdWString());
    }
  }
};

FX_PLUGIN_IDENTIFIER(ImagePlaneFx, "imagePlaneFx")
