#pragma once

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

// Parameter-space operations shared by the destructive and reversible tools.
// A parameter always refers to the unsplit source stroke.
namespace VectorSegment {
using Ranges = std::vector<std::pair<double, double>>;

inline Ranges complement(const Ranges &ranges) {
  Ranges out;
  double from = 0;
  for (const auto &span : ranges) {
    if (from < span.first) out.emplace_back(from, span.first);
    from = std::max(from, span.second);
  }
  if (from < 1) out.emplace_back(from, 1);
  return out;
}

inline Ranges clip(const Ranges &ranges, const Ranges &allowed) {
  Ranges out;
  auto a = ranges.begin(), b = allowed.begin();
  while (a != ranges.end() && b != allowed.end()) {
    const double from = std::max(a->first, b->first);
    const double to   = std::min(a->second, b->second);
    if (from < to) out.emplace_back(from, to);
    if (a->second < b->second)
      ++a;
    else
      ++b;
  }
  return out;
}

// Only true intersections belong in cuts. On a loop the parameter seam is
// internal to a segment unless another stroke actually meets it there.
inline Ranges touched(std::vector<double> cuts, const std::vector<double> &hits,
                      bool loop) {
  // Match the numerical endpoint tolerance of intersect(TStroke*, TStroke*).
  constexpr double eps = 1e-8;
  cuts.erase(std::remove_if(
                 cuts.begin(), cuts.end(),
                 [](double w) { return !std::isfinite(w) || w < 0 || w > 1; }),
             cuts.end());
  std::sort(cuts.begin(), cuts.end());
  std::size_t count = 0;
  for (double cut : cuts) {
    if (cut <= eps) cut = 0;
    if (cut >= 1 - eps) cut = 1;
    if (!count || cut - cuts[count - 1] > eps) cuts[count++] = cut;
  }
  cuts.resize(count);
  if (loop && !cuts.empty() &&
      (cuts.front() <= eps || cuts.back() >= 1 - eps)) {
    if (cuts.front() > eps) cuts.insert(cuts.begin(), 0);
    if (cuts.back() < 1 - eps) cuts.push_back(1);
  }
  std::vector<bool> selected(cuts.size() + 1);
  for (double w : hits) {
    if (!std::isfinite(w) || w < 0 || w > 1) continue;
    const auto right = std::lower_bound(cuts.begin(), cuts.end(), w);
    // A hit exactly on a junction cannot choose one incident arm.
    if ((right != cuts.end() && *right - w <= eps) ||
        (right != cuts.begin() && w - *(right - 1) <= eps))
      continue;
    selected[right - cuts.begin()] = true;
  }
  if (loop && (selected.front() || selected.back()))
    selected.front() = selected.back() = true;
  Ranges result;
  for (std::size_t i = 0; i < selected.size(); ++i) {
    if (!selected[i]) continue;
    const double from = i == 0 ? 0 : cuts[i - 1];
    const double to   = i == cuts.size() ? 1 : cuts[i];
    if (from >= to) continue;
    if (!result.empty() && result.back().second == from)
      result.back().second = to;
    else
      result.emplace_back(from, to);
  }
  return result;
}
}  // namespace VectorSegment
