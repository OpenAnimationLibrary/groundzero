#pragma once

#include "vectorsegment.h"
#include <stdexcept>

namespace VectorSegment {
// Never bridge a narrow Invisible interval using the fill graph's tolerance.
template <class Mask, class Mode>
Ranges hiddenCuts(const std::vector<Mask> &masks, Mode hidden) {
  VectorSegment::Ranges cuts, invisible;
  for (const auto &mask : masks) {
    if (!(0 <= mask.m_w0 && mask.m_w0 < mask.m_w1 && mask.m_w1 <= 1))
      throw std::invalid_argument("Invalid vector mask interval.");
    auto &out = mask.m_mode == hidden ? cuts : invisible;
    out.emplace_back(mask.m_w0, mask.m_w1);
  }
  std::sort(cuts.begin(), cuts.end());
  std::sort(invisible.begin(), invisible.end());
  return VectorSegment::clip(cuts, VectorSegment::complement(invisible));
}

}  // namespace VectorSegment
