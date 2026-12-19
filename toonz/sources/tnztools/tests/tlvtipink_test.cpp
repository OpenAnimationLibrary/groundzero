#include "../tlvtipink.h"
#include <cstdlib>

// Minimal CM pixel interface for the standalone tnztools tests.
struct Pixel {
  int ink, paint, tone;
  Pixel(int i, int p, int t) : ink(i), paint(p), tone(t) {}
  int getInk() const { return ink; }
  int getPaint() const { return paint; }
  int getTone() const { return tone; }
};

static void check(Pixel p, int ink, int paint, int tone) {
  if (p.ink != ink || p.paint != paint || p.tone != tone) std::abort();
}

int main() {
  using TlvTipInk::apply;
  Pixel empty(0, 0, 255), filled(3, 8, 100);
  for (int a = 1; a <= 255; ++a) {
    check(apply(empty, 7, a, false, false, false), 7, 0, 255 - a);
    check(apply(filled, 3, a, false, false, false), 3, 8, 100 * (255 - a) / 255);
  }
  check(apply(filled, 7, 0, false, false, false), 3, 8, 100);
  check(apply(filled, 7, 64, false, false, false), 3, 8, 100);
  check(apply(filled, 7, 255, false, false, false), 7, 8, 0);
  check(apply(filled, 7, 255, false, false, true), 3, 8, 100);
  check(apply(filled, 7, 255, false, true, false), 7, 8, 100);
  check(apply(empty, 7, 255, false, true, false), 0, 0, 255);
  check(apply(empty, 7, 127, true, false, false), 0, 0, 255);
  check(apply(empty, 7, 128, true, false, false), 7, 0, 0);
}
