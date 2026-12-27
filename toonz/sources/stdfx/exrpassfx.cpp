// SPDX-License-Identifier: BSD-3-Clause
#include "stdfx.h"

// A schematic tap. Rename the node to choose the output layer name.
class ExrPassFx final : public TStandardRasterFx {
  FX_PLUGIN_DECLARATION(ExrPassFx)
  TRasterFxPort m_source;

public:
  ExrPassFx() {
    addInputPort("Source", m_source);
    enableComputeInFloat(true);
  }
  bool canHandle(const TRenderSettings &, double) override { return true; }
  bool toBeComputedInLinearColorSpace(bool, bool linear) const override {
    return linear;
  }
  bool doGetBBox(double frame, TRectD &box,
                 const TRenderSettings &info) override {
    box = TRectD();
    return m_source.isConnected() && m_source->getBBox(frame, box, info);
  }
  void doCompute(TTile &tile, double frame,
                 const TRenderSettings &info) override {
    if (m_source.isConnected())
      m_source->compute(tile, frame, info);
    else
      tile.getRaster()->clear();
  }
};
FX_PLUGIN_IDENTIFIER(ExrPassFx, "exrPassFx")
