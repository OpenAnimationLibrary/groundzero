#pragma once

#include <cstddef>
#include <vector>

namespace vector_action_detail {

// Stored channel numbers are Action-local. Combine only after resolving
// them to the same drawing's stroke indices.
template <class Channels, class Sample, class Offsets>
void addChannels(const Channels &channels, const std::vector<int> &indices,
                 double seconds, Sample sample, Offsets &result) {
  if (seconds < 0) return;
  for (const auto &channel : channels) {
    const auto &point = channel.first;
    if (std::size_t(point.first) >= indices.size()) continue;
    const int stroke = indices[point.first];
    if (stroke < 0) continue;
    const auto delta = sample(point, seconds);
    if (delta == typename Offsets::mapped_type{}) continue;
    auto &sum = result[{stroke, point.second}];
    sum       = sum + delta;
  }
}

}  // namespace vector_action_detail
