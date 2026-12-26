#include "stdfx.h"
#include "t3dsource.h"
#include "tnotanimatableparam.h"
#include "tfxparam.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <sstream>
#include <type_traits>

namespace {
template <class PIXEL>
void copyPassPixels(TRasterPT<PIXEL> raster,
                    const std::vector<otglb::ColorPixel> &pixels, int y0,
                    bool matte) {
  using Channel        = typename PIXEL::Channel;
  const double maximum = PIXEL::maxChannelValue;
  raster->lock();
  for (int y = 0; y < int(pixels.size() / raster->getLx()); ++y)
    for (int x = 0; x < raster->getLx(); ++x) {
      auto p = pixels[std::size_t(y) * raster->getLx() + x];
      if (matte) p.r = p.g = p.b = p.alpha;
      raster->pixels(y + y0)[x] =
          PIXEL(otglb::displayChannel<Channel>(p.r, maximum),
                otglb::displayChannel<Channel>(p.g, maximum),
                otglb::displayChannel<Channel>(p.b, maximum),
                otglb::displayChannel<Channel>(p.alpha, maximum));
    }
  raster->unlock();
}
}  // namespace

class RenderPass3DFx final : public TStandardRasterFx {
  FX_PLUGIN_DECLARATION(RenderPass3DFx)
  T3DSourcePort m_source;
  TIntEnumParamP m_pass;
  TDoubleParamP m_black, m_white;

public:
  RenderPass3DFx()
      : m_pass(new TIntEnumParam(0, "Coverage")), m_black(-10.0), m_white(0.0) {
    addInputPort("Source", m_source);
    m_pass->addItem(1, "Projected Depth");
    bindParam(this, "pass", m_pass);
    bindParam(this, "depthBlack", m_black);
    bindParam(this, "depthWhite", m_white);
    enableComputeInFloat(true);
  }
  bool doGetBBox(double frame, TRectD &bbox,
                 const TRenderSettings &info) override {
    bbox         = TRectD();
    auto *source = m_source.source();
    if (!source) return false;
    try {
      auto scene =
          source->get3DRenderGeometry(frame, info.m_isCanceled, nullptr, &info);
      if (!scene || scene->empty()) return false;
      auto &b = scene->bounds;
      bbox    = TRectD(b[0], b[1], b[2], b[3]);
      return !bbox.isEmpty();
    } catch (const std::exception &) {
      bbox = TRectD(-500, -500, 500, 500);
      return true;
    }
  }
  bool canHandle(const TRenderSettings &, double) override { return true; }
  bool toBeComputedInLinearColorSpace(bool, bool linear) const override {
    return linear;
  }
  int getMemoryRequirement(const TRectD &rect, double,
                           const TRenderSettings &) override {
    if (rect.isEmpty()) return 0;
    const double mb = std::ceil(rect.getLx()) * std::ceil(rect.getLy()) *
                      144.0 / (1024.0 * 1024.0);
    return int(
        std::min(double(std::numeric_limits<int>::max()), std::ceil(mb)));
  }
  void doCompute(TTile &tile, double frame,
                 const TRenderSettings &info) override {
    tile.getRaster()->clear();
    try {
      auto *source = m_source.source();
      if (!source) return;
      const auto merged = source->get3DRenderScene(frame, info.m_isCanceled,
                                                   nullptr, nullptr, &info);
      if (!merged || merged->empty()) return;
      auto raster = tile.getRaster();
      if (!raster->getLx() || !raster->getLy()) return;
      otglb::RenderTile request;
      request.depthPass  = m_pass->getValue() == 1;
      request.depthBlack = m_black->getValue(frame);
      request.depthWhite = m_white->getValue(frame);
      request.width      = raster->getLx();
      request.x          = tile.m_pos.x;
      const auto &a      = info.m_affine;
      request.affine     = {{a.a11, a.a12, a.a13, a.a21, a.a22, a.a23}};
      const int band =
          std::max(1, std::min(128, 2 * 1024 * 1024 / request.width));
      for (int y = 0; y < raster->getLy(); y += band) {
        request.y      = tile.m_pos.y + y;
        request.height = std::min(band, raster->getLy() - y);
        const auto pixels =
            otglb::renderTile(*merged, request, info.m_isCanceled);
        if (pixels.empty()) {
          raster->clear();
          return;
        }
        if (TRasterFP r = raster)
          copyPassPixels<TPixelF>(r, pixels, y, !request.depthPass);
        else if (TRaster64P r = raster)
          copyPassPixels<TPixel64>(r, pixels, y, !request.depthPass);
        else if (TRaster32P r = raster)
          copyPassPixels<TPixel32>(r, pixels, y, !request.depthPass);
        else
          throw std::runtime_error(
              "Unsupported 3D Render Pass output pixel type.");
      }
    } catch (const std::exception &error) {
      throw TException(QString("3D Render Pass [%1]: %2")
                           .arg(QString::fromStdWString(getFxId()),
                                QString::fromUtf8(error.what()))
                           .toStdWString());
    }
  }
};

FX_PLUGIN_IDENTIFIER(RenderPass3DFx, "renderPass3DFx")
