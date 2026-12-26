#pragma once
#include "ammodel.h"

namespace otam {
// Apply one view-plane affine to a point cloud at a common reference depth.
// Individual eye depths stay unchanged, avoiding perspective-dependent warping.
inline Vec3 transformSelectedPoint(const Vec3 &point, const Matrix &modelToEye,
                                   const Matrix &eyeToModel,
                                   const Matrix &filmToScreen,
                                   const Matrix &screenToFilm, bool perspective,
                                   double depth,
                                   const std::array<double, 6> &affine) {
  const auto eye     = transform(modelToEye, point);
  auto plane         = eye;
  plane[2]           = depth;
  const double scale = perspective ? -1000.0 / depth : 1;
  plane[0] *= scale;
  plane[1] *= scale;
  const auto screen = transform(filmToScreen, plane);
  auto film         = transform(
              screenToFilm,
              {{affine[0] * screen[0] + affine[1] * screen[1] + affine[2],
                affine[3] * screen[0] + affine[4] * screen[1] + affine[5], screen[2]}});
  film[0] /= scale;
  film[1] /= scale;
  film[2] = eye[2];
  return transform(eyeToModel, film);
}
}  // namespace otam
