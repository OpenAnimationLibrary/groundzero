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
void copyMerge3DPixels(TRasterPT<PIXEL> raster,
                       const std::vector<otglb::ColorPixel> &pixels, int y0) {
  using Channel        = typename PIXEL::Channel;
  const double maximum = PIXEL::maxChannelValue;
  raster->lock();
  for (int y = 0; y < int(pixels.size() / raster->getLx()); ++y)
    for (int x = 0; x < raster->getLx(); ++x) {
      const auto p = otglb::outputPixel(
          pixels[std::size_t(y) * raster->getLx() + x], raster->isLinear());
      raster->pixels(y + y0)[x] =
          PIXEL(otglb::displayChannel<Channel>(p.r, maximum),
                otglb::displayChannel<Channel>(p.g, maximum),
                otglb::displayChannel<Channel>(p.b, maximum),
                otglb::displayChannel<Channel>(p.alpha, maximum));
    }
  raster->unlock();
}
}  // namespace

// Keep each source unevaluated until downstream lighting/transforms have been
// forwarded. New nodes share depth across all models; saved two-input nodes
// retain their original layer composition until Shared Depth is enabled.
class Merge3DFx final : public TStandardRasterFx,
                        public T3DRenderSource,
                        public T3DRenderGroup,
                        public TFxDynamicPortFactory {
  FX_PLUGIN_DECLARATION(Merge3DFx)
  T3DSourcePort m_foreground, m_background;
  TFxPortDG m_models;
  TBoolParamP m_sharedDepth;
  std::vector<TAffine> m_affines;  // Render-tree-only column placement.

  std::shared_ptr<const otglb::RenderScene> scene(
      double frame, const int *canceled, const otglb::LightingRig *lighting,
      const std::vector<otglb::ModelTransform> *transforms,
      const TRenderSettings *settings, bool geometryOnly,
      const otam::MaterialBindings *materials     = nullptr,
      const otam::InkBindings *ink                = nullptr,
      const otam::NormalSmoothingStack *smoothing = nullptr) const {
    auto result                  = std::make_shared<otglb::RenderScene>();
    result->sharedDepth          = m_sharedDepth->getValue();
    TRectD bounds;
    for (int i = getInputPortCount() - 1; i >= 0; --i) {
      if (canceled && *canceled) return {};
      const auto *port = dynamic_cast<const T3DSourcePort *>(getInputPort(i));
      if (!port) throw std::runtime_error("Invalid 3D Merge model input");
      auto *source = port->source();
      if (!source) continue;
      auto child =
          geometryOnly
              ? source->get3DRenderGeometry(frame, canceled, transforms,
                                            settings, ink)
              : source->get3DRenderScene(frame, canceled, lighting, transforms,
                                         settings, materials, ink, smoothing);
      if (!child) continue;
      for (const auto &group : child->splineGroups)
        if (std::find(result->splineGroups.begin(), result->splineGroups.end(),
                      group) == result->splineGroups.end())
          result->splineGroups.push_back(group);
      if (child->worldBounds) {
        if (!result->worldBounds)
          result->worldBounds = child->worldBounds;
        else
          for (int k = 0; k < 3; ++k) {
            (*result->worldBounds)[k] =
                std::min((*result->worldBounds)[k], (*child->worldBounds)[k]);
            (*result->worldBounds)[k + 3] = std::max(
                (*result->worldBounds)[k + 3], (*child->worldBounds)[k + 3]);
          }
      }
      if (child->empty()) continue;
      const auto a  = i < int(m_affines.size()) ? m_affines[i] : TAffine();
      const auto &b = child->bounds;
      bounds += a * TRectD(b[0], b[1], b[2], b[3]);
      result->linearSampling |= child->linearSampling;
      result->layers.push_back(
          {child, {{a.a11, a.a12, a.a13, a.a21, a.a22, a.a23}}});
      result->warnings.insert(result->warnings.end(), child->warnings.begin(),
                              child->warnings.end());
      for (const auto &group : child->materialGroups)
        if (std::find(result->materialGroups.begin(),
                      result->materialGroups.end(),
                      group) == result->materialGroups.end())
          result->materialGroups.push_back(group);
    }
    result->bounds = {{bounds.x0, bounds.y0, bounds.x1, bounds.y1}};
    return result;
  }

public:
  Merge3DFx() : m_models("Model", 1), m_sharedDepth(true) {
    addInputPort("Foreground", m_foreground);
    addInputPort("Background", m_background);
    bindParam(this, "sharedDepth", m_sharedDepth);
    enableComputeInFloat(true);
  }
  int dynamicPortGroupsCount() const override { return 1; }
  const TFxPortDG *dynamicPortGroup(int group) const override {
    return group == 0 ? &m_models : nullptr;
  }
  TFxPort *createDynamicPort(int group) const override {
    return group == 0 ? new T3DSourcePort : nullptr;
  }
  void loadData(TIStream &stream) override {
    // The old node had no parameters and composited Foreground over Background.
    m_sharedDepth->setValue(false);
    TStandardRasterFx::loadData(stream);
  }
  void set3DInputAffine(int input, const TAffine &affine) override {
    if (input < 0 || input >= getInputPortCount()) return;
    m_affines.resize(getInputPortCount());
    m_affines[input] = affine;
  }
  TFx *clone(bool recursive = true) const override {
    auto *result = static_cast<Merge3DFx *>(TFx::clone(recursive));
    result->m_affines = m_affines;
    return result;
  }
  std::string getAlias(double frame,
                       const TRenderSettings &settings) const override {
    std::ostringstream out;
    out << TStandardRasterFx::getAlias(frame, settings)
        << std::setprecision(17);
    for (const auto &a : m_affines)
      out << '[' << a.a11 << ',' << a.a12 << ',' << a.a13 << ',' << a.a21 << ','
          << a.a22 << ',' << a.a23 << ']';
    return out.str();
  }
  std::shared_ptr<const otglb::RenderScene> get3DRenderScene(
      double frame, const int *canceled,
      const otglb::LightingRig *lighting                   = nullptr,
      const std::vector<otglb::ModelTransform> *transforms = nullptr,
      const TRenderSettings *settings                      = nullptr,
      const otam::MaterialBindings *materials              = nullptr,
      const otam::InkBindings *ink                         = nullptr,
      const otam::NormalSmoothingStack *smoothing = nullptr,
      const std::shared_ptr<const otglb::SurfaceRequest> & = {}) const override {
    return scene(frame, canceled, lighting, transforms, settings, false,
                 materials, ink, smoothing);
  }
  std::shared_ptr<const otglb::RenderScene> get3DRenderGeometry(
      double frame, const int *canceled,
      const std::vector<otglb::ModelTransform> *transforms = nullptr,
      const TRenderSettings *settings                      = nullptr,
      const otam::InkBindings *ink = nullptr,
      const std::shared_ptr<const otglb::SurfaceRequest> & = {}) const override {
    return scene(frame, canceled, nullptr, transforms, settings, true, nullptr,
                 ink);
  }
  bool doGetBBox(double frame, TRectD &bbox,
                 const TRenderSettings &info) override {
    bbox = TRectD();
    const auto geometry =
        get3DRenderGeometry(frame, info.m_isCanceled, nullptr, &info);
    if (!geometry || geometry->empty()) return false;
    const auto &b = geometry->bounds;
    bbox          = TRectD(b[0], b[1], b[2], b[3]);
    return !bbox.isEmpty();
  }
  bool canHandle(const TRenderSettings &, double) override { return true; }
  bool toBeComputedInLinearColorSpace(bool, bool tileIsLinear) const override {
    return tileIsLinear;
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
      const auto merged =
          get3DRenderScene(frame, info.m_isCanceled, nullptr, nullptr, &info);
      if (!merged || merged->empty()) return;
      auto raster = tile.getRaster();
      if (!raster->getLx() || !raster->getLy()) return;
      otglb::RenderTile request;
      request.width  = raster->getLx();
      request.x      = tile.m_pos.x;
      const auto &a  = info.m_affine;
      request.affine = {{a.a11, a.a12, a.a13, a.a21, a.a22, a.a23}};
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
          copyMerge3DPixels<TPixelF>(r, pixels, y);
        else if (TRaster64P r = raster)
          copyMerge3DPixels<TPixel64>(r, pixels, y);
        else if (TRaster32P r = raster)
          copyMerge3DPixels<TPixel32>(r, pixels, y);
        else
          throw std::runtime_error("Unsupported 3D Merge output pixel type.");
      }
    } catch (const std::exception &error) {
      throw TException(QString("3D Merge [%1]: %2")
                           .arg(QString::fromStdWString(getFxId()),
                                QString::fromUtf8(error.what()))
                           .toStdWString());
    }
  }
};

FX_PLUGIN_IDENTIFIER(Merge3DFx, "merge3DFx")
