#pragma once

#include "automation_drawing_common.h"

#include <vector>

namespace GroundzeroAutomation {
namespace DrawingCommon {

struct GroupSpan final {
  int first;
  int count;
  int parent;
  int depth;
};

struct GroupStructure final {
  std::vector<GroupSpan> groups;
  std::vector<int> membership;
  int entered = 0;
  bool nested = false;
};

/// Read the group spans of a drawing's native stroke order.
GroupStructure groupStructure(const TVectorImageP& image);
/// Return a group or selection result after checking that it stays within 1
/// MiB.
QJsonObject boundedGroupResult(const QJsonObject& result);

}  // namespace DrawingCommon
}  // namespace GroundzeroAutomation
