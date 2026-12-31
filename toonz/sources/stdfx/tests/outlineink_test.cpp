// Exercise the Outline mask before the direction and radius maps are built.
#include "../../toonzlib/sandor_fxs/outlineink.h"

#include <array>
#include <iostream>

int main() {
  CCIL ink;
  ink.m_nb    = 3;
  ink.m_ci[0] = 0;
  ink.m_ci[1] = 1;
  ink.m_ci[2] = 2;

  // Six pixels per row with a solid ink pixel in each padding slot.
  // The solid core at (1, 0) protects its own fringe, including diagonals.
  // A different ink next to it and the thin line at x=5 must survive.
  const auto cm = [](std::uint32_t style, std::uint32_t tone) {
    return (style << 20) | (7u << 8) | tone;
  };
  const std::uint32_t pixels[] = {
      cm(1, 128), cm(1, 0),   cm(1, 30),  cm(2, 80),  cm(3, 100), cm(1, 180), cm(1, 0),
      cm(1, 40),  cm(0, 120), cm(2, 150), cm(1, 255), cm(2, 128), cm(1, 135), cm(1, 0)};
  using Mask = std::array<unsigned char, 12>;
  Mask mask  = {0, 254, 0, 0, 0, 0, 0, 0, 0, 0, 17, 0};
  const Mask expected = {0, 254, 0, 255, 0, 255, 0, 0, 255, 0, 17, 255};
  if (OutlineInk::addThinLines(pixels, 6, 2, 7, mask.data(), ink) != 4 ||
      mask != expected) {
    std::cerr << "Thin strokes, existing coverage or the solid fringe changed\n";
    return 1;
  }
  if (OutlineInk::addThinLines(pixels, 6, 2, 7, mask.data(), ink) != 0 ||
      mask != expected) {
    std::cerr << "Outline promoted an already selected pixel\n";
    return 1;
  }
  return 0;
}
