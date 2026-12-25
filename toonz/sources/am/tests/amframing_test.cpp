#include "amframing.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

int main() {
  try {
    constexpr double unitsPerCm = 53.33333 / 2.54;
    const std::array<double, 6> village{{-3600 * unitsPerCm, 0,
                                         -3600 * unitsPerCm, 3600 * unitsPerCm,
                                         800 * unitsPerCm, 3600 * unitsPerCm}};
    const auto check = [&](const otam::Matrix &pose, double width,
                           double height) {
      const auto offset = otam::cameraFrameOffset(village, pose, width, height);
      const auto framed = otam::multiply(
          pose, otam::translation(offset[0], offset[1], offset[2]));
      const auto view = otam::inverse(framed);
      for (int i = 0; i < 8; ++i) {
        const auto p = otam::transform(
            view, {{village[(i & 1) ? 3 : 0], village[(i & 2) ? 4 : 1],
                    village[(i & 4) ? 5 : 2]}});
        if (p[2] >= 0 ||
            std::abs(1000 * p[0] / -p[2]) > width / 2 / 1.1 + 1e-7 ||
            std::abs(1000 * p[1] / -p[2]) > height / 2 / 1.1 + 1e-7)
          throw std::runtime_error("Framed village exceeds camera field");
      }
    };
    check(otam::translation(0, 0, 1000), 16 * 53.33333, 9 * 53.33333);
    check(otam::multiply(otam::translation(200, 400, 1000),
                         otam::rotation(-25, 35, 10)),
          9 * 53.33333, 16 * 53.33333);
    check(otam::translation(0, 0, 1000000), 16 * 53.33333, 9 * 53.33333);
    bool rejected = false;
    try {
      otam::cameraFrameOffset(village, otam::identity(), 0, 100);
    } catch (const std::runtime_error &) {
      rejected = true;
    }
    if (!rejected) throw std::runtime_error("Invalid camera field accepted");
    std::cout << "Camera framing covers a 72m village, rotated/portrait "
                 "cameras and distant cameras\n";
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
