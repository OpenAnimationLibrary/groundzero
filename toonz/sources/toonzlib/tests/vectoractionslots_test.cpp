// Standalone C++17 regression test. Run with assertions enabled.
#include "../vectoractionslots.h"

#include <cassert>

int main() {
  using vector_action_detail::resolveSlots;
  const std::vector<int> ids{10, 20};
  const std::vector<int> topology{3, 3};
  auto check = [&](std::vector<int> drawing, std::vector<int> counts,
                   std::vector<int> expected) {
    auto actual = resolveSlots(
        ids, topology, unsigned(drawing.size()),
        [&](unsigned i) { return drawing.at(i); },
        [&](int i) { return counts.at(i); });
    assert(actual == expected);
  };
  check({10, 20}, {3, 3}, {0, 1});
  check({20, 10}, {3, 3}, {1, 0});
  check({0, 20, 30, 10}, {3, 3, 3, 3}, {3, 1});
  check({20}, {3}, {-1, 0});
  check({10, 20}, {5, 3}, {-1, 1});
  check({10, 20}, {3, -3}, {0, -1});
  check({10, 20, 10}, {3, 3, 3}, {-1, 1});
  check({30, 40}, {3, 3}, {});
  check({}, {}, {});
  check({10, 20}, {3, 3}, {0, 1});
}
