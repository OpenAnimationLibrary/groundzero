#pragma once
#include "ammodel.h"

namespace otam {
// Camera-local translation that frames all eight world-bounds corners with a
// fixed focal distance/film size. Authored model coordinates are unchanged.
Vec3 cameraFrameOffset(const std::array<double, 6> &worldBounds,
                       const Matrix &cameraPose, double filmWidth,
                       double filmHeight, double margin = 1.1,
                       double focus = 1000);
}  // namespace otam
