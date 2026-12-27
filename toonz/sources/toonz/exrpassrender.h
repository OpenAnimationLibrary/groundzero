// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "exrpassplan.h"
#include "../exr/exrpack.h"
#include "toonz/boardsettings.h"
#include "timage_io.h"
#include "trasterimage.h"
#include "tproperty.h"
#include "trop.h"
#include "trenderscale.h"
#include <cstdint>
#include <QEventLoop>
#include <QFile>
#include <QProgressDialog>
#include <QTemporaryDir>
#include <memory>
#include <cmath>

namespace exrrender {
// One render at a time. The renderer recycles its output raster after
// notification, so retain a private copy until the scanline writer finishes.
class Capture final : public TRenderPort {
public:
  QEventLoop loop;
  TRasterP image;
  void onRenderRasterCompleted(const RenderData &data) override {
    try {
      if (!data.m_rasA) return;
      image = data.m_rasA->clone();
      image->setLinear(data.m_rasA->isLinear());
    } catch (...) {
      image = TRasterP();
    }
  }
  void onRenderFinished(bool = false) override {
    QMetaObject::invokeMethod(&loop, "quit", Qt::QueuedConnection);
  }
};

inline TRasterP capture(ToonzScene *scene, double frame, const Pass &pass,
                        TRenderSettings settings) {
  auto size   = scene->getCurrentCamera()->getRes();
  const int w = TRenderScale::pixels(size.lx, settings.m_shrinkX);
  const int h = TRenderScale::pixels(size.ly, settings.m_shrinkY);
  if (w <= 0 || h <= 0 || std::uint64_t(w) * h > (1ull << 25))
    throw std::runtime_error("Reduce the EXR pass output resolution.");
  settings.m_activeChecks.m_enabled = false;
  settings.m_bpp                    = 128;
  if (pass.raw) {
    settings.m_gamma            = 1;
    settings.m_linearColorSpace = false;
  }
  TFxPair pair;
  // Standard Beauty includes the scene background. Auxiliary roots
  // intentionally preserve transparent pixels outside their content.
  if (pass.root)
    pair.m_frameA =
        buildSceneFx(scene, frame, scene->getXsheet(), pass.root,
                     BSFX_DEFAULT_TR, false, -1, settings.m_shrinkX);
  else
    pair.m_frameA = buildSceneFx(scene, frame, settings.m_shrinkX, false);
  if (!pair.m_frameA) {
    TRasterFP blank(w, h);
    blank->clear();
    return blank;
  }
  Capture port;
  double x = -0.5 * size.lx, y = -0.5 * size.ly;
  port.setRenderArea(TRectD(x, y, x + w, y + h));
  TRenderer renderer(1);
  renderer.addPort(&port);
  renderer.startRendering(frame, settings, pair);
  port.loop.exec();
  renderer.removePort(&port);
  if (!port.image) throw std::runtime_error("EXR pass render failed.");
  return port.image;
}

inline void writePass(const QString &path, TRasterP raster, bool raw,
                      TOutputProperties *output) {
  std::unique_ptr<TPropertyGroup> props(
      output->getFileFormatProperties("exr")->clone());
  auto bits =
      dynamic_cast<TEnumProperty *>(props->getProperty("Bits Per Pixel"));
  if (!bits) throw std::runtime_error("Missing EXR pixel format.");
  if (auto compression =
          dynamic_cast<TEnumProperty *>(props->getProperty("Compression Type")))
    compression->setValue(L"ZIP");
  if (raw)
    bits->setValue(L"128(RGBA)_F");
  else {
    if (bits->getValue() == L"96(RGB)_HF") bits->setValue(L"128(RGBA)_HF");
    if (bits->getValue() == L"96(RGB)_F") bits->setValue(L"128(RGBA)_F");
    auto &rs = output->getRenderSettings();
    if (rs.m_gamma != 1.0) TRop::gammaCorrect(raster, rs.m_gamma);
    auto gamma = dynamic_cast<TDoubleProperty *>(
        props->getProperty("Color Space Gamma"));
    double target = gamma ? gamma->getValue() : 2.2;
    if (!raster->isLinear())
      TRop::toLinearRGB(raster, target);
    else if (target != rs.m_colorSpaceGamma) {
      raster->setLinear(false);
      TRop::toLinearRGB(raster, target / rs.m_colorSpaceGamma);
    }
  }
  TImageWriterP writer(TFilePath(path.toStdWString()));
  writer->setProperties(props.get());
  writer->save(TRasterImageP(raster));
}

inline void run(ToonzScene *scene, const TFilePath &level, double first,
                double step, int count) {
  auto output = scene->getProperties()->getOutputProperties();
  auto &rs    = output->getRenderSettings();
  if (output->getMultimediaRendering() || rs.m_stereoscopic ||
      rs.m_fieldPrevalence != TRenderSettings::NoField ||
      output->getBoardSettings()->isActive() || rs.m_shrinkX != rs.m_shrinkY ||
      output->getAspectMode() != TOutputProperties::NoAspectExport ||
      rs.m_timeStretchFrom != rs.m_timeStretchTo)
    throw std::runtime_error(
        "Use progressive, unstretched EXR with uniform scale. Disable "
        "aspect export, Multiple Rendering, stereo and clapperboard.");
  if (rs.m_flatRender)
    throw std::runtime_error(
        "Disable Flat Render to evaluate EXR pass effects.");
  Plan plan;
  int mask = output->getExrPasses();
  if (mask & TOutputProperties::NamedFx) plan.named(scene->getXsheet());
  if (mask & (TOutputProperties::Depth3D | TOutputProperties::Coverage3D))
    plan.models(scene->getXsheet(), mask);
  if (mask & TOutputProperties::SelectedColumns)
    plan.columns(scene->getXsheet());
  if (plan.passes.size() < 2 || plan.passes.size() > 32)
    throw std::runtime_error("Choose 1 to 31 additional EXR passes.");
  const auto format = output->formatTemplateFId();
  auto destination  = [&](int i) {
    TFrameId id(int(first + i * step) + 1, char(0), format.getZeroPadding(),
                 format.getStartSeqInd());
    return QString::fromStdWString(
         level.withFrame(id, format.getCurrentFormat()).getWideString());
  };
  for (int i = 0; i < count; ++i)
    if (QFile::exists(destination(i)))
      throw std::runtime_error(
          "An EXR frame already exists. Choose a new output name or range.");
  QProgressDialog progress(QObject::tr("Rendering EXR"), QObject::tr("Cancel"),
                           0, count);
  progress.setWindowModality(Qt::ApplicationModal);
  progress.setAutoClose(false);
  progress.show();
  for (int i = 0; i < count; ++i) {
    QTemporaryDir dir(
        QString::fromStdWString(level.getParentDir().getWideString()) +
        "/.otexr-XXXXXX");
    if (!dir.isValid())
      throw std::runtime_error("Cannot create EXR staging folder.");
    std::vector<otexr::PassFile> files;
    for (const auto &pass : plan.passes) {
      progress.setLabelText(
          QObject::tr("Frame %1 of %2 — %3")
              .arg(i + 1)
              .arg(count)
              .arg(pass.name.isEmpty() ? QStringLiteral("Beauty") : pass.name));
      progress.setValue(i);
      if (progress.wasCanceled()) return;
      auto raster = capture(scene, first + i * step, pass, rs);
      if (progress.wasCanceled()) return;
      QString path =
          dir.filePath(QStringLiteral("pass%1.exr").arg(int(files.size())));
      writePass(path, raster, pass.raw, output);
      files.push_back({pass.name.toStdString(), path.toStdString()});
    }
    QString packed = dir.filePath("packed.exr");
    otexr::packPasses(files, packed.toStdString());
    if (!QFile::rename(packed, destination(i)))
      throw std::runtime_error("Cannot publish packed EXR frame.");
  }
  progress.setValue(count);
}
}  // namespace exrrender
