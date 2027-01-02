#pragma once

#include "vectorsegment.h"
#include <cstddef>

namespace VectorSegment {
// One entry per stroke in ascending index order. Consume deletion ranges
// once, before any image is edited. An empty retained set deletes the stroke.
template <class Image, class Targets>
void prepare(const Image &image, Targets &targets) {
  for (auto &target : targets) {
    std::sort(target.ranges.begin(), target.ranges.end());
    target.ranges = complement(target.ranges);
    if (!target.ranges.empty())
      image->validateStrokeSplit(target.strokeIndex, target.ranges);
  }
}

// Pass a null recorder when checking an edit on a disposable copy.
template <class Image, class Targets, class Record>
void apply(const Image &image, const Targets &splits, Record *record) {
  // Split from the right so pending indices stay valid. Record the actual
  // piece counts, including any joined seam on a self-loop.
  std::vector<int> counts(splits.size(), 0);
  for (int i = static_cast<int>(splits.size()) - 1; i >= 0; --i) {
    const int index = splits[i].strokeIndex;
    if (record) record->oldStroke(index, image->getVIStroke(index));
    if (splits[i].ranges.empty()) {
      image->deleteStroke(index);
    } else {
      const int before = image->getStrokeCount();
      image->splitStroke(index, splits[i].ranges);
      counts[i] = static_cast<int>(image->getStrokeCount()) - before + 1;
    }
  }
  if (!record) return;
  int offset = 0;
  for (std::size_t i = 0; i < splits.size(); ++i) {
    const int start = splits[i].strokeIndex + offset;
    for (int j = 0; j < counts[i]; ++j)
      record->newStroke(start + j, image->getVIStroke(start + j));
    offset += counts[i] - 1;
  }
}

}  // namespace VectorSegment
