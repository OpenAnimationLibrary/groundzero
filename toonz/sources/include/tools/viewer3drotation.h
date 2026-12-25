#pragma once
#include "tgeometry.h"
#include <cmath>

// Screen-axis roll precedes the existing pitch/yaw orbit. Share this matrix
// between OpenGL drawing and the Viewer geometry/picking transform.
inline TAffine4 viewer3DRotation(double phi, double theta, double roll) {
  constexpr double radians = 3.14159265358979323846 / 180.0;
  return TAffine4::rotationZ(roll * radians) *
         TAffine4::rotationX(theta * radians) *
         TAffine4::rotationY(phi * radians);
}
inline TPointD viewer3DUnroll(const TPointD &point, double roll) {
  return TRotation(-roll) * point;
}
inline double viewer3DRoll(double degrees) {
  return std::isfinite(degrees) ? std::remainder(degrees, 360.0) : 0.0;
}
