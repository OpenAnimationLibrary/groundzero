// SPDX-License-Identifier: BSD-3-Clause

#pragma once

#include "deepimage.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>
#include <type_traits>

namespace otexr {

// Combine camera-aligned point samples without flattening. Absent auxiliary
// channels default to zero, except ZBack, which defaults to the sample's Z.
inline DeepImage mergePointLayers(const DeepImage &a, const DeepImage &b,
                                  const DeepLimits &limits = DeepLimits()) {
  auto same = [](Window x, Window y) {
    return x.minX == y.minX && x.maxX == y.maxX && x.minY == y.minY &&
           x.maxY == y.maxY;
  };
  if (!same(a.dataWindow, b.dataWindow) ||
      !same(a.displayWindow, b.displayWindow))
    throw std::runtime_error("Align deep windows before merging");
  // Validate one input at a time. Running cursors below avoid retaining two
  // additional full-frame offset tables.
  validateDeepImage(a, limits);
  validateDeepImage(b, limits);

  using Floats = std::vector<float>;
  using UInts  = std::vector<std::uint32_t>;
  std::map<std::string, std::array<const DeepChannel *, 2>> fields;
  for (const auto &c : a.channels) fields[c.name][0] = &c;
  for (const auto &c : b.channels) fields[c.name][1] = &c;
  if (fields.size() > limits.channels)
    throw std::runtime_error("Merged deep channel budget exceeded");

  const Floats *z[2], *so[2];
  const UInts *column[2] = {};
  for (unsigned s = 0; s < 2; ++s) {
    auto floats = [&](const char *name,
                      bool required = true) -> const Floats * {
      auto it = fields.find(name);
      auto *c = it == fields.end() ? nullptr : it->second[s];
      if (!c && !required) return nullptr;
      if (!c || c->type == SampleType::UInt)
        throw std::runtime_error(
            std::string("Expected floating deep channel: ") + name);
      return &std::get<Floats>(c->samples);
    };
    for (auto name : {"R", "G", "B", "A"}) floats(name);
    z[s]  = floats("Z");
    so[s] = floats("SO", false);
    if (const auto *back = floats("ZBack", false); back && *back != *z[s])
      throw std::runtime_error("Cannot merge deep volume samples");
    auto it = fields.find("ColumnIndex");
    if (it != fields.end() && it->second[s]) {
      column[s] = std::get_if<UInts>(&it->second[s]->samples);
      if (!column[s]) throw std::runtime_error("ColumnIndex must be UINT");
    }
  }

  struct Sample {
    std::size_t index;
    float depth, so;
    std::uint32_t column;
    unsigned source;
  };
  DeepImage out;
  out.dataWindow    = a.dataWindow;
  out.displayWindow = a.displayWindow;
  out.sampleCounts.reserve(a.sampleCounts.size());
  std::uint64_t largest = 0;
  for (std::size_t p = 0; p < a.sampleCounts.size(); ++p) {
    const auto n = std::uint64_t(a.sampleCounts[p]) + b.sampleCounts[p];
    if (n > (std::numeric_limits<std::uint32_t>::max)() ||
        n > limits.samplesPerPixel)
      throw std::runtime_error("Merged deep pixel budget exceeded");
    largest = (std::max)(largest, n);
    out.sampleCounts.push_back(std::uint32_t(n));
  }
  if (largest > limits.bytes / sizeof(Sample))
    throw std::runtime_error("Deep merge sorting budget exceeded");
  auto remaining = limits;
  remaining.bytes -= largest * sizeof(Sample);
  const auto total = planDeepStorage(out.dataWindow, out.sampleCounts,
                                     fields.size(), remaining)
                         .offsets.back();
  out.channels.reserve(fields.size());
  for (auto &[name, pair] : fields) {
    if (name == "ZBack")
      for (unsigned s = 0; s < 2; ++s)
        if (!pair[s]) pair[s] = fields.at("Z")[s];
    auto type = (pair[0] ? pair[0] : pair[1])->type;
    if (pair[0] && pair[1] && pair[0]->type != pair[1]->type) {
      if (pair[0]->type == SampleType::UInt ||
          pair[1]->type == SampleType::UInt)
        throw std::runtime_error("Conflicting deep channel types: " + name);
      type = SampleType::Float;
    }
    out.channels.push_back({name, type, {}});
    auto &values = out.channels.back().samples;
    if (type == SampleType::UInt) values.emplace<UInts>();
    std::visit([&](auto &v) { v.reserve(total); }, values);
  }

  std::vector<Sample> order;
  order.reserve(largest);
  std::size_t cursor[2]     = {};
  const DeepImage *inputs[] = {&a, &b};
  for (std::size_t p = 0; p < out.sampleCounts.size(); ++p) {
    if (!out.sampleCounts[p]) continue;
    order.clear();
    for (unsigned s = 0; s < 2; ++s) {
      const auto stop = cursor[s] + inputs[s]->sampleCounts[p];
      while (cursor[s] < stop) {
        const auto i      = cursor[s]++;
        const auto depth  = (*z[s])[i];
        const auto offset = so[s] ? (*so[s])[i] : 0.f;
        if (!std::isfinite(depth) || !std::isfinite(offset))
          throw std::runtime_error("Non-finite deep Z or SO");
        order.push_back(
            {i, depth, offset, column[s] ? (*column[s])[i] : 0u, s});
      }
    }
    std::sort(order.begin(), order.end(), [](const Sample &x, const Sample &y) {
      if (x.depth != y.depth) return x.depth < y.depth;
      if (x.so != y.so) return x.so > y.so;
      if (x.column != y.column) return x.column > y.column;
      if (x.source != y.source) return x.source < y.source;
      return x.index < y.index;
    });
    auto field = fields.begin();
    for (auto &channel : out.channels) {
      const auto &pair = (field++)->second;
      std::visit(
          [&](auto &values) {
            using V = std::decay_t<decltype(values)>;
            for (const auto &sample : order) {
              const auto *c = pair[sample.source];
              values.push_back(c ? std::get<V>(c->samples)[sample.index] : 0);
            }
          },
          channel.samples);
    }
  }
  return out;
}
}  // namespace otexr
