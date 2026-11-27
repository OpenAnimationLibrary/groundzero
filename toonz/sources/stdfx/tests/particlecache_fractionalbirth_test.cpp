// SPDX-License-Identifier: BSD-3-Clause

// A fractional birth rate and a render that resumes from stored state.
//
// The engine adds the fractional part of "birth_rate" up frame by frame in a
// local (fractpart in Particles_Engine::render_particles). A reading of the
// code took that local to be reset to 0 by a render that resumes from the
// state a previous frame stored, so that a resumed render would give birth to
// different particles than a cold one. It is not: the frame loop always runs
// from the starting frame and adds the fraction of every frame, rolling only
// the frames after the stored one, so the resumed render has the same
// remainder at each frame as a cold one.
//
// This test renders frame 8 of the same generator cold, and after the render
// of one, several and all earlier frames in the same render (the second and
// later frames resume from stored state), for fractional rates, and checks
// the pixels are equal. It also checks that the fractional part changes the
// pixels at all (a rate of 2.5 draws neither what 2 nor what 3 draws), so the
// equality is not vacuous. Particles that never die and never trail, with the
// older ones on top, keep every other source of difference out.

#include "../stdfx.h"
#include "tfx.h"
#include "tfxparam.h"
#include "tnotanimatableparam.h"
#include "tparamset.h"
#include "trasterfx.h"
#include "trenderer.h"
#include "tthread.h"
#include "trop.h"

#include <QGuiApplication>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

DV_IMPORT_API void initStdFx();

namespace {
const TRectD Domain(-32, -32, 32, 32);
const double LastFrame = 8;
const int TopOlder     = 1;

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}
template <class Parameter>
Parameter* parameter(TFx* fx, const char* name) {
  auto* p = dynamic_cast<Parameter*>(fx->getParams()->getParam(name));
  require(p != nullptr, std::string("Missing parameter: ") + name);
  return p;
}
void number(TFx* fx, const char* name, double value) {
  parameter<TDoubleParam>(fx, name)->setDefaultValue(value);
}
void integer(TFx* fx, const char* name, int value) {
  parameter<TIntParam>(fx, name)->setValue(value);
}
void range(TFx* fx, const char* name, double first, double last) {
  parameter<TRangeParam>(fx, name)->setDefaultValue(DoublePair(first, last));
}
}  // namespace

class ParticleFractionArtwork final : public TStandardRasterFx {
  FX_PLUGIN_DECLARATION(ParticleFractionArtwork)
public:
  bool canHandle(const TRenderSettings&, double) override { return true; }
  std::string getAlias(double frame, const TRenderSettings&) const override {
    return "particle-fraction-artwork:" + std::to_string(frame) + ":" +
           std::to_string(getIdentifier());
  }
  TFxTimeRegion getTimeRegion() const override { return TFxTimeRegion(0, 2); }
  bool doGetBBox(double, TRectD& box, const TRenderSettings&) override {
    box = TRectD(-4, -4, 4, 4);
    return true;
  }
  void doCompute(TTile& tile, double frame,
                 const TRenderSettings& settings) override {
    TRaster32P pixels(tile.getRaster()->getSize());
    const TAffine inverse = settings.m_affine.inv();
    for (int y = 0; y < pixels->getLy(); ++y)
      for (int x = 0; x < pixels->getLx(); ++x) {
        const TPointD p = inverse * (tile.m_pos + TPointD(x, y));
        pixels->pixels(y)[x] =
            p.x >= -4 && p.x < 4 && p.y >= -4 && p.y < 4
                ? (frame == 0 ? TPixel32(240, 70, 40) : TPixel32(40, 190, 230))
                : TPixel32::Transparent;
      }
    if (TRaster32P output = tile.getRaster())
      output->copy(pixels);
    else
      TRop::convert(tile.getRaster(), pixels);
  }
};
FX_PLUGIN_IDENTIFIER(ParticleFractionArtwork, "particleFractionArtwork")

namespace {
// The manager that keeps a generator's state between frames lives as long as
// the render, so frames rendered in one session resume from one another
class RenderSession {
  TRenderer renderer;
  unsigned long id;

public:
  RenderSession() : renderer(1), id(TRenderer::buildRenderId()) {
    renderer.install(id);
    renderer.declareRenderStart(id);
  }
  ~RenderSession() {
    renderer.declareRenderEnd(id);
    renderer.uninstall();
  }

  TRaster32P render(TRasterFx* fx, double frame) {
    TRenderSettings settings;
    settings.m_cameraBox = Domain;
    TRaster32P pixels(64, 64);
    pixels->clear();
    TTile tile(pixels, TPointD(-32, -32));
    renderer.declareFrameStart(frame);
    try {
      fx->compute(tile, frame, settings);
    } catch (...) {
      renderer.declareFrameEnd(frame);
      throw;
    }
    renderer.declareFrameEnd(frame);
    TRaster32P result = tile.getRaster();
    require(bool(result), "The generator returned no 32-bit raster");
    return result;
  }
};

TRasterFxP generator(double birthRate) {
  TFxP fx = TFx::create("STD_particlesFx");
  require(bool(fx), "STD_particlesFx was not registered");
  fx->getInputPort("Texture1")->setFx(new ParticleFractionArtwork);
  integer(fx.getPointer(), "random_seed", 127);
  integer(fx.getPointer(), "starting_frame", 1);
  number(fx.getPointer(), "birth_rate", birthRate);
  number(fx.getPointer(), "length", 32);
  number(fx.getPointer(), "height", 32);
  range(fx.getPointer(), "lifetime", 40, 40);
  range(fx.getPointer(), "speed", 0, 0);
  range(fx.getPointer(), "scale", 100, 100);
  range(fx.getPointer(), "opacity", 100, 100);
  parameter<TIntEnumParam>(fx.getPointer(), "top_layer")->setValue(TopOlder);
  auto* raster = dynamic_cast<TRasterFx*>(fx.getPointer());
  require(raster != nullptr, "STD_particlesFx is not a raster generator");
  return TRasterFxP(raster);
}

// The last of `frames`, rendered after the others in one render session
TRaster32P renderAfter(double birthRate, const std::vector<double>& frames) {
  TRasterFxP fx = generator(birthRate);
  RenderSession session;
  TRaster32P last;
  for (double frame : frames) last = session.render(fx.getPointer(), frame);
  return last;
}

std::size_t differences(const TRaster32P& a, const TRaster32P& b) {
  std::size_t count = 0;
  for (int y = 0; y < a->getLy(); ++y)
    for (int x = 0; x < a->getLx(); ++x)
      if (!(a->pixels(y)[x] == b->pixels(y)[x])) ++count;
  return count;
}

std::size_t occupied(const TRaster32P& a) {
  std::size_t count = 0;
  for (int y = 0; y < a->getLy(); ++y)
    for (int x = 0; x < a->getLx(); ++x)
      if (a->pixels(y)[x].m) ++count;
  return count;
}

void testResumedRenderEqualsColdRender() {
  const std::vector<std::vector<double>> earlier = {
      {1}, {4}, {7}, {1, 2, 3, 4, 5, 6, 7}};
  for (double rate : {2.5, 0.4, 1.75}) {
    const TRaster32P cold = renderAfter(rate, {LastFrame});
    require(occupied(cold) > 0, "Birth rate " + std::to_string(rate) +
                                    " drew no particles at frame 8");
    for (std::vector<double> frames : earlier) {
      const std::size_t first = std::size_t(frames.front());
      frames.push_back(LastFrame);
      const std::size_t changed = differences(cold, renderAfter(rate, frames));
      const std::string label =
          "Birth rate " + std::to_string(rate) + ", frame 8 after " +
          std::to_string(frames.size() - 1) + " earlier frames from frame " +
          std::to_string(first);
      require(changed == 0, label + " differs from the cold render in " +
                                std::to_string(changed) + " pixels");
    }
  }
}

void testFractionChangesTheFrame() {
  const TRaster32P fractional = renderAfter(2.5, {LastFrame});
  for (double whole : {2.0, 3.0})
    require(
        differences(fractional, renderAfter(whole, {LastFrame})) > 0,
        "A birth rate of 2.5 draws what " + std::to_string(whole) + " draws");
}
}  // namespace

int main(int argc, char** argv) {
  QGuiApplication application(argc, argv);
  TThread::init();
  initStdFx();
  try {
    testResumedRenderEqualsColdRender();
    testFractionChangesTheFrame();
    std::cout << "particlecache_fractionalbirth: PASS\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "particlecache_fractionalbirth: " << error.what() << '\n';
    return 1;
  } catch (const TException& error) {
    std::cerr << "particlecache_fractionalbirth: "
              << QString::fromStdWString(error.getMessage()).toStdString()
              << '\n';
    return 1;
  }
}
