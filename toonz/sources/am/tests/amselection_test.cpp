#include "amselection.h"
#include <cmath>
#include <stdexcept>
#include <iostream>

int main() {
  const auto id = otam::identity();
  const std::array<double, 6> rotate{{0, -1, 0, 1, 0, 0}};
  const std::array<double, 6> scale{{2, 0, 0, 0, .5, 0}};
  const std::array<double, 6> move{{1, 0, 10, 0, 1, -20}};
  auto near = [](const otam::Vec3 &a, const otam::Vec3 &b) {
    for (int i = 0; i < 3; ++i)
      if (std::abs(a[i] - b[i]) > 1e-8)
        throw std::runtime_error("Selection plane transform mismatch");
  };
  // A depth-spanning selection must have the same displacement and scale at
  // every depth. Screen-space per-point perspective transforms fail this.
  for (bool perspective : {false, true}) {
    for (double depth : {-250., -1000., -2000.}) {
      const otam::Vec3 p{{20, 10, depth}};
      near(otam::transformSelectedPoint(p, id, id, id, id, perspective, -1000,
                                        move),
           {{30, -10, depth}});
      near(otam::transformSelectedPoint(p, id, id, id, id, perspective, -1000,
                                        scale),
           {{40, 5, depth}});
      near(otam::transformSelectedPoint(p, id, id, id, id, perspective, -1000,
                                        rotate),
           {{-10, 20, depth}});
    }
  }
  // Viewer zoom/pan and a rotated model must compose through the same mapping.
  auto view = id;
  view[0] = view[5] = 2;
  view[3]           = 30;
  view[7]           = -40;
  const auto model  = otam::rotation(0, 0, 90);
  const auto result = otam::transformSelectedPoint(
      {{20, 10, -2000}}, model, otam::inverse(model), view, otam::inverse(view),
      true, -1000, move);
  near(result, {{10, 5, -2000}});
  std::cout << "PASS common-depth selection translation, scale, rotation and "
               "viewer transforms\n";
}
