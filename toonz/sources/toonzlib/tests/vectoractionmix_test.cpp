// Standalone C++17 regression test. Run with assertions enabled.
#include "../vectoractionmix.h"

#include <cassert>
#include <map>
#include <utility>

int main() {
  using Point = std::pair<int, int>;
  using Map   = std::map<Point, double>;
  Map result;
  auto add = [&](const Map &keys, const std::vector<int> &slotsByIndex,
                 double time) {
    vector_action_detail::addChannels(
        keys, slotsByIndex, time,
        [&](Point p, double t) { return keys.at(p) * t; }, result);
  };
  const Map body{{{0, 0}, 3}, {{1, 1}, 2}};
  const Map turn{{{0, 1}, 5}, {{1, 0}, -1}, {{2, 0}, 100}};
  add(body, {1, 0}, 2);
  add(turn, {0, 1, -1}, -1);
  assert(result.size() == 2 && result.at({1, 0}) == 6 &&
         result.at({0, 1}) == 4);
  add(turn, {0, 1, -1}, 1);
  assert(result.size() == 2 && result.at({1, 0}) == 5 &&
         result.at({0, 1}) == 9);
  const auto expected = result;
  result.clear();
  add(turn, {0, 1, -1}, 1);
  add(body, {1, 0}, 2);
  assert(result == expected);
  add(body, {}, 2);
  assert(result == expected);
}
