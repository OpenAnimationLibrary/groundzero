// SPDX-License-Identifier: BSD-3-Clause
#include "stdfx.h"
#include "tfxparam.h"
#include "tnotanimatableparam.h"
#include "../exr/exrdocument.h"
#include <QDateTime>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>

namespace {
float integerChannel(float value) {
  if (std::isnan(value)) return 0.0f;
  if (!std::isfinite(value)) return value > 0.0f ? 1.0f : 0.0f;
  return std::clamp(value, 0.0f, 1.0f);
}

template <class PIXEL>
void writePixel(PIXEL &pixel, const std::array<float, 4> &rgba) {
  using Channel        = typename PIXEL::Channel;
  const double maximum = PIXEL::maxChannelValue;
  pixel.r              = Channel(integerChannel(rgba[0]) * maximum + 0.5);
  pixel.g              = Channel(integerChannel(rgba[1]) * maximum + 0.5);
  pixel.b              = Channel(integerChannel(rgba[2]) * maximum + 0.5);
  pixel.m              = Channel(integerChannel(rgba[3]) * maximum + 0.5);
}

template <>
void writePixel<TPixelF>(TPixelF &pixel, const std::array<float, 4> &rgba) {
  pixel.r = rgba[0];
  pixel.g = rgba[1];
  pixel.b = rgba[2];
  pixel.m = rgba[3];
}

std::filesystem::path deepPath(const TStringParamP &param) {
#ifdef Q_OS_WIN
  return std::filesystem::path(param->getValue());
#else
  return std::filesystem::u8path(
      QString::fromStdWString(param->getValue()).toUtf8().constData());
#endif
}
TRectD displayBounds(otexr::Window w) {
  double x = (double(w.maxX) - w.minX + 1) * .5,
         y = (double(w.maxY) - w.minY + 1) * .5;
  return TRectD(-x, -y, x, y);
}
struct DeepPreview {
  otexr::Window data, display;
  std::vector<std::array<float, 4>> pixels;
};
struct PreviewCache {
  QMutex mutex;
  std::string key;
  std::shared_ptr<const DeepPreview> image;
};
}  // namespace
class DeepExrCompositeFx final : public TStandardZeraryFx {
  FX_PLUGIN_DECLARATION(DeepExrCompositeFx)
  TStringParamP m_first, m_second;
  TIntParamP m_partA, m_partB;
  TBoolParamP m_holdout;
  std::shared_ptr<PreviewCache> m_cache = std::make_shared<PreviewCache>();
  std::string revision() const {
    std::string key;
    for (auto param : {m_first, m_second}) {
      QFileInfo file(QString::fromStdWString(param->getValue()));
      auto name = file.absoluteFilePath().toUtf8().toStdString();
      key += std::to_string(name.size()) + ":" + name + ":" +
             std::to_string(file.size()) + ":" +
             std::to_string(file.lastModified().toMSecsSinceEpoch()) + ";";
    }
    return key + std::to_string(m_partA->getValue()) + ":" +
           std::to_string(m_partB->getValue()) + ":" +
           std::to_string(m_holdout->getValue());
  }
  std::shared_ptr<const DeepPreview> preview() const {
    QMutexLocker lock(&m_cache->mutex);
    auto key = revision();
    if (m_cache->image && m_cache->key == key) return m_cache->image;
    m_cache->image.reset();
    const auto limits = otexr::frameLimits();
    auto a = otexr::readDeepScanlines(deepPath(m_first), m_partA->getValue(),
                                      limits);
    auto b = otexr::readDeepScanlines(deepPath(m_second), m_partB->getValue(),
                                      limits);
    auto image     = std::make_shared<DeepPreview>();
    image->data    = a.dataWindow;
    image->display = a.displayWindow;
    image->pixels =
        otexr::compositePointSamples(a, b, m_holdout->getValue(), limits);
    if (key != revision())
      throw std::runtime_error("Deep source changed during decode");
    m_cache->key   = key;
    m_cache->image = image;
    return image;
  }

public:
  DeepExrCompositeFx()
      : m_first(L""), m_second(L""), m_partA(0), m_partB(0), m_holdout(false) {
    bindParam(this, "firstFile", m_first);
    bindParam(this, "firstPart", m_partA);
    bindParam(this, "secondFile", m_second);
    bindParam(this, "secondPart", m_partB);
    bindParam(this, "secondHoldout", m_holdout);
    enableComputeInFloat(true);
  }
  bool isZerary() const override { return true; }
  TFx *clone(bool recursive = true) const override {
    auto *copy =
        static_cast<DeepExrCompositeFx *>(TStandardZeraryFx::clone(recursive));
    copy->m_cache = m_cache;
    return copy;
  }
  std::string getAlias(double frame,
                       const TRenderSettings &info) const override {
    return TRasterFx::getAlias(frame, info) + "[deep:" + revision() + "]";
  }
  bool canHandle(const TRenderSettings &, double) override { return false; }
  TAffine handledAffine(const TRenderSettings &, double) override {
    return TAffine();
  }
  bool toBeComputedInLinearColorSpace(bool, bool) const override {
    return true;
  }
  bool doGetBBox(double, TRectD &bbox, const TRenderSettings &) override {
    if (m_first->getValue().empty() || m_second->getValue().empty()) {
      bbox = TRectD();
      return false;
    }
    try {
      bbox = displayBounds(otexr::inspectDocument(deepPath(m_first))
                               .at(m_partA->getValue())
                               .displayWindow);
    } catch (const std::exception &) {
      bbox = TRectD(-500, -500, 500, 500);
    }
    return true;
  }
  void doCompute(TTile &tile, double, const TRenderSettings &info) override {
    tile.getRaster()->clear();
    if (m_first->getValue().empty() || m_second->getValue().empty() ||
        (info.m_isCanceled && *info.m_isCanceled))
      return;
    try {
      auto image = preview();
      auto d = image->data, w = image->display;
      auto bounds = displayBounds(w);
      auto render = [&](auto raster) {
        raster->lock();
        for (int y = 0; y < raster->getLy(); ++y) {
          if (info.m_isCanceled && *info.m_isCanceled) break;
          double sy = w.maxY - std::floor(tile.m_pos.y + y - bounds.y0);
          if (sy < d.minY || sy > d.maxY || sy < w.minY || sy > w.maxY)
            continue;
          auto *row = raster->pixels(y);
          for (int x = 0; x < raster->getLx(); ++x) {
            double sx = w.minX + std::floor(tile.m_pos.x + x - bounds.x0);
            if (sx < d.minX || sx > d.maxX || sx < w.minX || sx > w.maxX)
              continue;
            size_t index =
                size_t(sy - d.minY) * size_t(double(d.maxX) - d.minX + 1) +
                size_t(sx - d.minX);
            writePixel(row[x], image->pixels[index]);
          }
        }
        raster->unlock();
      };
      if (TRasterFP r = tile.getRaster())
        render(r);
      else if (TRaster64P r = tile.getRaster())
        render(r);
      else if (TRaster32P r = tile.getRaster())
        render(r);
      else
        throw std::runtime_error("Unsupported deep preview raster");
    } catch (const std::exception &e) {
      throw TException(QString("Deep EXR Composite: %1")
                           .arg(QString::fromUtf8(e.what()))
                           .toStdWString());
    }
  }
};
FX_PLUGIN_IDENTIFIER(DeepExrCompositeFx, "deepExrCompositeFx")
