#include "vectorhiddencuts.h"
#include <cassert>

enum class Mode { Invisible, Hidden };
struct Mask {
  double m_w0, m_w1;
  Mode m_mode;
};
int main() {
  using namespace VectorSegment;
  const auto H = Mode::Hidden, I = Mode::Invisible;
  auto cuts = [=](std::vector<Mask> masks) { return hiddenCuts(masks, H); };
  assert(cuts({}).empty());
  assert(cuts({{0, 1, I}}).empty());
  assert(complement(cuts({{0, 1, H}})).empty());
  assert((complement(cuts({{.7, 1, H}, {0, .1, H}, {.2, .3, I}})) ==
          Ranges{{.1, .7}}));
  assert((complement(cuts({{0, .5, H}, {.5, .5001, I}, {.5001, 1, H}})) ==
          Ranges{{.5, .5001}}));
  assert((complement(cuts({{0, 1, H}, {.3, .6, I}})) ==
          Ranges{{.3, .6}}));
  try {
    cuts({{.7, .3, H}});
    assert(false);
  } catch (const std::invalid_argument &) {
  }
}
