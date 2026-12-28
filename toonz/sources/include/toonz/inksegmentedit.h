// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include "toonz/fill.h"
#include "ttoonzimage.h"

#include <algorithm>
#include <mutex>
#include <vector>

namespace InkSegmentEdit {

enum class Action { Delete, Hidden, Invisible, Unhide };
using Runs = std::vector<InkSegmentRun>;

// A held drawing can occur more than once in a scene range. Combine all
// targets before applying the edit, including partially overlapping sweeps.
inline void unite(Runs &runs) {
  std::sort(runs.begin(), runs.end(), [](const auto &a, const auto &b) {
    return a.y < b.y || (a.y == b.y && a.x0 < b.x0);
  });
  auto out = runs.begin();
  for (auto run : runs) {
    if (out != runs.begin() && (out - 1)->y == run.y &&
        run.x0 <= (out - 1)->x1 + 1)
      (out - 1)->x1 = std::max((out - 1)->x1, run.x1);
    else
      *out++ = run;
  }
  runs.erase(out, runs.end());
}

// Tracing uses the intact source in every mode. Preview and commit then
// exclude protected samples or samples already in the requested state.
inline Runs affected(const Runs &runs, const TToonzImage::InkMask &mask,
                     Action action) {
  if (mask.empty()) return action == Action::Unhide ? Runs{} : runs;
  Runs result;
  auto sample = mask.begin();
  for (auto run : runs) {
    for (int x = run.x0; x <= run.x1; ++x) {
      const TToonzImage::MaskedInk key{x, run.y, 0, 0, false};
      while (sample != mask.end() && *sample < key) ++sample;
      const bool masked = sample != mask.end() && !(key < *sample);
      if (masked ? (action == Action::Delete ||
                    (action != Action::Unhide &&
                     sample->invisible == (action == Action::Invisible)))
                 : action == Action::Unhide)
        continue;
      if (!result.empty() && result.back().y == run.y &&
          result.back().x1 == x - 1)
        result.back().x1 = x;
      else
        result.push_back({run.y, x, x});
    }
  }
  return result;
}

// Merge ordered disjoint runs with the old sparse mask in one pass.
// Replacing a mode retains the original ink and antialias coverage.
inline TToonzImage::InkMask replace(const TRasterCM32P &raster,
                                    const TToonzImage::InkMask &old,
                                    const Runs &runs, Action action) {
  if (action == Action::Delete || runs.empty()) return old;
  TToonzImage::InkMask next;
  next.reserve(old.size());
  auto existing = old.begin();
  std::lock_guard<TRaster> lock(*raster.getPointer());
  for (auto run : runs) {
    const auto *row = raster->pixels(run.y);
    for (int x = run.x0; x <= run.x1; ++x) {
      const auto &pixel = row[x];
      TToonzImage::MaskedInk sample{x, run.y,
                                    static_cast<unsigned short>(pixel.getInk()),
                                    static_cast<unsigned char>(pixel.getTone()),
                                    action == Action::Invisible};
      while (existing != old.end() && *existing < sample)
        next.push_back(*existing++);
      if (existing != old.end() && !(sample < *existing)) {
        sample.ink  = existing->ink;
        sample.tone = existing++->tone;
      }
      if (action != Action::Unhide && sample.ink != 0 && sample.tone != 255)
        next.push_back(sample);
    }
  }
  next.insert(next.end(), existing, old.end());
  return next;
}

}  // namespace InkSegmentEdit
