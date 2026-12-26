// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <stdexcept>
#include <string>

namespace otexr {
struct NumberedPass {
  std::string prefix, suffix;
  int width, first;
  explicit NumberedPass(const std::string &path) {
    auto end = path.find_last_of('.');
    if (end == std::string::npos || end + 4 != path.size())
      throw std::invalid_argument("Expected a numbered EXR filename");
    auto begin = end;
    while (begin && path[begin - 1] >= '0' && path[begin - 1] <= '9') --begin;
    if (begin == end || end - begin > 9)
      throw std::invalid_argument("Use 1 to 9 digits before .exr");
    prefix = path.substr(0, begin);
    suffix = path.substr(end);
    width  = int(end - begin);
    first  = std::stoi(path.substr(begin, width));
  }
  std::string at(int frame) const {
    auto digits = std::to_string(frame);
    return prefix +
           std::string(
               digits.size() < size_t(width) ? width - digits.size() : 0, '0') +
           digits + suffix;
  }
};
}  // namespace otexr
