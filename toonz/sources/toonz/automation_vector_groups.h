#pragma once

#include "automation_drawing_common.h"

#include <set>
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

/// The deepest group a group write may leave (w5-nested-groups D-NG-3);
/// reads admit 16.
constexpr int kWriteGroupDepth = 8;

/// Why a drawing's groups would not reopen as they are (w5-nested-groups
/// section 2.5): a group split into runs (C1), a group whose own strokes are
/// not one run (C2), or a group deeper than kWriteGroupDepth.
struct GroupTreeIssues final {
  bool splitGroup  = false;
  bool interleaved = false;
  bool tooDeep     = false;
};

GroupTreeIssues groupTreeIssues(const TVectorImageP& image,
                                const GroupStructure& structure);

/// Refuse a group write on a drawing with tree issues: resource_limit with
/// details.reason depth_limit, or unsupported_grouping with details.reason
/// split_group or interleaved_strokes.
void requireWritableTree(const TVectorImageP& image,
                         const GroupStructure& structure);
/// The entered group of a drawing, as the native ids of its strokes and of
/// each of its ancestors' strokes (root first), with one member to reach it.
struct EnteredContext final {
  int depth  = 0;
  int member = -1;
  std::vector<std::set<int>> chain{};
};
EnteredContext enteredContext(const TVectorImageP& image,
                              const GroupStructure& structure);
/// D-NG-6: enter the same group again (same member strokes), else the nearest
/// surviving ancestor, else stay at the root. Returns the result's
/// entered_context {before_depth, after_depth, restored}.
QJsonObject restoreEnteredContext(const TVectorImageP& image,
                                  const EnteredContext& entered);

/// Return a group or selection result after checking that it stays within 1
/// MiB.
QJsonObject boundedGroupResult(const QJsonObject& result);

}  // namespace DrawingCommon

#ifdef BUILD_UI_PORT_TESTS
namespace DrawingCommon {
/// Test hook: with `force`, every group write is redone with the native
/// region upkeep of every call, as when the regions computed once lose
/// paint; stepwiseGroupWrites() counts the writes that took that path.
void forceStepwiseGroupWrites(bool force);
int stepwiseGroupWrites();
}  // namespace DrawingCommon

void runAutomationNestedGroupProbeTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
