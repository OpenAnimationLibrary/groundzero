// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <string>
#include <vector>
namespace otexr {
struct PassFile {
  std::string layer, filename;
};
// UTF-8 paths. The caller owns the temporary output path.
void packPasses(const std::vector<PassFile>& passes,
                const std::string& temporary);
}  // namespace otexr
