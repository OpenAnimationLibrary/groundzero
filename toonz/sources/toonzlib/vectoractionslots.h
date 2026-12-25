#pragma once

#include <map>
#include <vector>

namespace vector_action_detail {

// A duplicate in the drawing is ambiguous. Leave that slot unresolved until
// the original can be distinguished again. Never discard the channel itself.
template <class Id, class IdAt, class CountAt>
std::vector<int> resolveSlots(const std::vector<Id> &ids,
                              const std::vector<int> &topology, unsigned count,
                              IdAt idAt, CountAt countAt) {
  if (ids.size() != topology.size()) return {};
  std::vector<int> indices(ids.size(), -1);
  std::map<Id, int> positions;
  for (unsigned i = 0; i < count; ++i) {
    const auto id = idAt(i);
    if (id == Id{}) continue;
    auto entry = positions.emplace(id, int(i));
    if (!entry.second) entry.first->second = -1;
  }
  bool found = false;
  for (size_t i = 0; i < indices.size(); ++i) {
    const auto it = positions.find(ids[i]);
    if (it == positions.end() || it->second < 0) continue;
    if (countAt(it->second) != topology[i]) continue;
    indices[i] = it->second;
    found      = true;
  }
  if (!found) return {};
  return indices;
}

}  // namespace vector_action_detail
