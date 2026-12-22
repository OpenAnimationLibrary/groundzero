#include "amframing.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace otam {
Vec3 cameraFrameOffset(const std::array<double, 6> &bounds, const Matrix &pose,
                       double width, double height, double margin,
                       double focus) {
  if (!std::isfinite(width) || !std::isfinite(height) || width <= 0 ||
      height <= 0 || !std::isfinite(margin) || margin < 1 ||
      !std::isfinite(focus) || focus <= 0)
    throw std::runtime_error("Invalid camera framing dimensions");
  for (int k = 0; k < 3; ++k)
    if (!std::isfinite(bounds[k]) || !std::isfinite(bounds[k + 3]) ||
        bounds[k] > bounds[k + 3])
      throw std::runtime_error("Invalid model group bounds");
  const auto view = inverse(pose);
  std::array<Vec3, 8> corners;
  Vec3 low{{1e30, 1e30, 1e30}}, high{{-1e30, -1e30, -1e30}};
  for (int i = 0; i < 8; ++i) {
    corners[i] =
        transform(view, {{bounds[(i & 1) ? 3 : 0], bounds[(i & 2) ? 4 : 1],
                          bounds[(i & 4) ? 5 : 2]}});
    for (int k = 0; k < 3; ++k) {
      low[k]  = std::min(low[k], corners[i][k]);
      high[k] = std::max(high[k], corners[i][k]);
    }
  }
  Vec3 result{{(low[0] + high[0]) * 0.5, (low[1] + high[1]) * 0.5,
               -std::numeric_limits<double>::infinity()}};
  for (const auto &p : corners)
    result[2] = std::max(
        {result[2], p[2] + 1,
         p[2] + 2 * margin * focus * std::abs(p[0] - result[0]) / width,
         p[2] + 2 * margin * focus * std::abs(p[1] - result[1]) / height});
  return result;
}
}  // namespace otam
