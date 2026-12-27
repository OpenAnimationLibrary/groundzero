// SPDX-License-Identifier: BSD-3-Clause

#pragma once

#include "deepimage.h"
#include <filesystem>

namespace otexr {
struct ChannelDescription {
  std::string name;
  SampleType type;
  int xSampling = 1, ySampling = 1;
};
struct PartDescription {
  std::string name, storage;
  Window dataWindow, displayWindow;
  bool deep = false;
  std::vector<ChannelDescription> channels;
};

// Metadata only: no color transform, implicit flattening or pixel allocation.
// Native-path streams preserve Unicode filenames on Windows.
std::vector<PartDescription> inspectDocument(const std::filesystem::path &path);

// Explicit decode. Keep original sample order and exact integer IDs.
// The byte budget includes pointer tables but excludes library internals.
DeepImage readDeepScanlines(const std::filesystem::path &path, int index = 0,
                            const DeepLimits &limits = DeepLimits());

// Write premultiplied scene-linear RGBA and point Z in sample order.
// Preserve FLOAT, UINT and exactly representable HALF planes, including
// auxiliary channels. Optional ZBack must equal Z. The byte budget includes
// pointer grids and packed HALF samples in addition to the source image.
// The caller owns the scratch path and publishes it only after success.
void writeDeepScanlines(const std::filesystem::path &path,
                        const DeepImage &image,
                        const DeepLimits &limits = DeepLimits());
}  // namespace otexr
