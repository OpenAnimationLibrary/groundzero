#include "automation_vector_groups.h"
#include "automation_drawing_digest.h"
#include "automation_vector_regions.h"

#include "tgeometry.h"
#include "tpalette.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"

#include <QJsonDocument>

#include <algorithm>
#include <set>
#include <vector>

namespace GroundzeroAutomation {
namespace DrawingCommon {

namespace {

void appendGroupStroke(GroupStructure& result, std::vector<int>& stack,
                       int index, int depth, int common) {
  stack.resize(common);
  while (int(stack.size()) < depth) {
    if (result.groups.size() >= size_t(kMaxStrokes))
      throw Error("resource_limit",
                  "Vector structure is limited to 4096 groups");
    const int parent = stack.empty() ? -1 : stack.back();
    stack.push_back(static_cast<int>(result.groups.size()));
    result.groups.push_back({index, 0, parent, static_cast<int>(stack.size())});
  }
  for (int group : stack) ++result.groups[group].count;
  result.membership.push_back(stack.empty() ? -1 : stack.back());
  result.nested |= depth > 1;
}

}  // namespace

GroupStructure groupStructure(const TVectorImageP& image) {
  GroupStructure result;
  result.entered = image->isInsideGroup();
  if (result.entered < 0 || result.entered > 16)
    throw Error("resource_limit", "Vector structure admits group depths 0..16");
  std::vector<int> stack;
  std::set<int> ids;
  for (UINT index = 0; index < image->getStrokeCount(); ++index) {
    const int depth = image->getGroupDepth(index);
    if (depth < 0 || depth > 16)
      throw Error("resource_limit",
                  "Vector structure admits group depths 0..16");
    if (!ids.insert(image->getStroke(index)->getId()).second)
      throw Error("unsupported_geometry",
                  "Native stroke IDs must be unique within a drawing");
    const int common =
        index == 0 ? 0
                   : std::min({depth, int(stack.size()),
                               image->getCommonGroupDepth(index - 1, index)});
    appendGroupStroke(result, stack, index, depth, common);
  }
  return result;
}

namespace {

QJsonValue nullableIndex(int index) {
  return index < 0 ? QJsonValue(QJsonValue::Null) : QJsonValue(index);
}

// The group spans of a drawing; with `image`, each span also carries the
// content digest of its strokes, so a caller can prove an owned group
// unchanged wherever it stands.
QJsonArray groupSpans(const GroupStructure& structure,
                      const TVectorImage* image = nullptr) {
  QJsonArray result;
  for (size_t index = 0; index < structure.groups.size(); ++index) {
    const auto& group = structure.groups[index];
    QJsonObject span{{"index", static_cast<int>(index)},
                     {"parent_index", nullableIndex(group.parent)},
                     {"first_index", group.first},
                     {"count", group.count},
                     {"depth", group.depth}};
    if (image)
      span.insert("content_digest",
                  vectorStrokesDigest(*image, group.first, group.count,
                                      group.depth - 1));
    result.append(span);
  }
  return result;
}

}  // namespace

QJsonObject boundedGroupResult(const QJsonObject& result) {
  if (QJsonDocument(result).toJson(QJsonDocument::Compact).size() > 1024 * 1024)
    throw Error("resource_limit",
                "Vector structure results are limited to 1 MiB");
  return result;
}

GroupTreeIssues groupTreeIssues(const TVectorImageP& image,
                                const GroupStructure& structure) {
  GroupTreeIssues issues;
  const auto& groups = structure.groups;
  std::vector<std::vector<int>> own(groups.size());
  for (size_t index = 0; index < structure.membership.size(); ++index)
    if (structure.membership[index] >= 0)
      own[structure.membership[index]].push_back(int(index));
  for (size_t node = 0; node < groups.size(); ++node) {
    issues.tooDeep |= groups[node].depth > kWriteGroupDepth;
    const auto& mine = own[node];
    issues.interleaved |=
        !mine.empty() && mine.back() - mine.front() + 1 != int(mine.size());
    // C1: another run of the same id chain is a second node at this depth
    // whose strokes share the whole chain.
    for (size_t other = node + 1; other < groups.size(); ++other)
      issues.splitGroup |=
          groups[other].depth == groups[node].depth &&
          image->getCommonGroupDepth(groups[node].first, groups[other].first) >=
              groups[node].depth;
  }
  return issues;
}

void requireWritableTree(const TVectorImageP& image,
                         const GroupStructure& structure) {
  const auto issues = groupTreeIssues(image, structure);
  if (issues.tooDeep)
    throw Error("resource_limit",
                "Group writes admit drawings at most 8 groups deep",
                {{"reason", "depth_limit"}});
  if (issues.splitGroup || issues.interleaved)
    throw Error("unsupported_grouping",
                "A group of this drawing is split or interleaves its own "
                "strokes; the native loader would reorder it",
                {{"reason",
                  issues.splitGroup ? "split_group" : "interleaved_strokes"}});
}

namespace {

QJsonObject inspectVectorStructure(Context&, Document& document,
                                   const QJsonObject& params) {
  auto* level      = simpleLevel(document, params);
  const auto frame = frameId(params);
  validateFrameNumber(level, frame);
  const auto image     = vectorFor(level, frame);
  const auto structure = groupStructure(image);
  QJsonArray strokes;
  for (UINT index = 0; index < image->getStrokeCount(); ++index)
    strokes.append(QJsonObject{
        {"index", static_cast<int>(index)},
        {"native_id", image->getStroke(index)->getId()},
        {"group_depth", image->getGroupDepth(index)},
        {"innermost_group_index", nullableIndex(structure.membership[index])}});
  const auto issues = groupTreeIssues(image, structure);
  QJsonArray reasons;
  if (issues.splitGroup) reasons.append("split_group");
  if (issues.interleaved) reasons.append("interleaved_strokes");
  if (issues.tooDeep) reasons.append("depth_limit");
  return boundedGroupResult(
      {{"document_id", document.id},
       {"level_id", requiredString(params, "level_id")},
       {"drawing_id", frameJson(frame)},
       {"geometry_revision", document.revisionText()},
       {"scope", "detached"},
       {"order", "bottom_to_top"},
       {"inside_group_depth", structure.entered},
       {"stroke_count", static_cast<int>(image->getStrokeCount())},
       {"strokes", strokes},
       {"groups", groupSpans(structure, image.getPointer())},
       {"write_admission", reasons.isEmpty()},
       {"write_depth_limit", kWriteGroupDepth},
       {"unsupported_reasons", reasons}});
}

enum class GroupAction { Create, Remove, Move };

[[noreturn]] void refuseGroupWrite(const QString& reason,
                                   const QString& message,
                                   QJsonObject details = {}) {
  details.insert("reason", reason);
  throw Error("unsupported_grouping", message, details);
}

// Per stroke, the group nodes that hold it, root first (w5-nested-groups
// tree model: a node of groupStructure is one run of one id chain).
std::vector<std::vector<int>> nodePaths(const GroupStructure& structure) {
  std::vector<std::vector<int>> paths;
  for (int node : structure.membership) {
    std::vector<int> path;
    for (; node >= 0; node = structure.groups[node].parent)
      path.insert(path.begin(), node);
    paths.push_back(path);
  }
  return paths;
}

// The group spans of strokes in `order` whose chains are `paths` (labels per
// pre-edit stroke), built exactly as groupStructure builds them.
std::vector<GroupSpan> spansFromPaths(
    const std::vector<int>& order, const std::vector<std::vector<int>>& paths) {
  std::vector<GroupSpan> spans;
  std::vector<int> stack;
  const std::vector<int>* previous = nullptr;
  for (int position = 0; position < int(order.size()); ++position) {
    const auto& path = paths[order[position]];
    size_t common    = 0;
    while (previous && common < path.size() && common < previous->size() &&
           (*previous)[common] == path[common])
      ++common;
    stack.resize(std::min(common, stack.size()));
    while (stack.size() < path.size()) {
      const int parent = stack.empty() ? -1 : stack.back();
      stack.push_back(int(spans.size()));
      spans.push_back({position, 0, parent, int(stack.size())});
    }
    for (int span : stack) ++spans[span].count;
    previous = &path;
  }
  return spans;
}

bool sameSpans(const std::vector<GroupSpan>& left,
               const std::vector<GroupSpan>& right) {
  if (left.size() != right.size()) return false;
  for (size_t index = 0; index < left.size(); ++index)
    if (left[index].first != right[index].first ||
        left[index].count != right[index].count ||
        left[index].parent != right[index].parent ||
        left[index].depth != right[index].depth)
      return false;
  return true;
}

struct GroupEdit final {
  GroupAction action;
  int first;
  int count;
  int depth    = 0;
  int before   = 0;
  bool changed = true;
  // order[new index] = pre-edit index.
  std::vector<int> order{};
  // Expected group chains per pre-edit stroke, as node labels.
  std::vector<std::vector<int>> paths{};
  // A1 (root) .. Ak (the container) for parent_depth k.
  std::vector<int> ancestors{};
};

// One child of a container: a whole child group or one own stroke.
struct Child final {
  int first;
  int count;
  int node;  // -1 for an own stroke
};

struct Container final {
  int node  = -1;
  int first = 0;
  int end   = 0;
  std::vector<Child> children{};
  std::vector<int> own{};
};

Container groupContainer(const GroupStructure& structure,
                    const std::vector<std::vector<int>>& paths, int depth,
                    int first) {
  Container result;
  result.end = int(paths.size());
  if (depth > 0) {
    for (size_t node = 0; node < structure.groups.size(); ++node) {
      const auto& span = structure.groups[node];
      if (span.depth == depth && first >= span.first &&
          first < span.first + span.count)
        result = {int(node), span.first, span.first + span.count};
    }
    if (result.node < 0)
      throw Error("invalid_params",
                  "No group at parent_depth holds first_index",
                  {{"reason", "no_container"}, {"parent_depth", depth}});
  }
  for (int index = result.first; index < result.end;) {
    if (int(paths[index].size()) == depth) {
      result.children.push_back({index, 1, -1});
      result.own.push_back(index);
      ++index;
      continue;
    }
    const int node   = paths[index][depth];
    const auto& span = structure.groups[node];
    result.children.push_back({span.first, span.count, node});
    index = span.first + span.count;
  }
  return result;
}

bool oneRun(std::vector<int> indices) {
  std::sort(indices.begin(), indices.end());
  return indices.empty() ||
         indices.back() - indices.front() + 1 == int(indices.size());
}

// The deepest group that holds the range without being it: the depth a
// caller should send as parent_depth.
int containerDepth(const GroupStructure& structure, int first, int count) {
  int depth = 0;
  for (const auto& span : structure.groups)
    if (span.first <= first && first + count <= span.first + span.count &&
        !(span.first == first && span.count == count))
      depth = std::max(depth, span.depth);
  return depth;
}

// The children the range covers, or a partial_group refusal.
std::vector<Child> coveredChildren(const Container& box,
                                   const GroupStructure& structure,
                                   const GroupEdit& edit) {
  std::vector<Child> covered;
  int at = edit.first;
  for (const Child& child : box.children) {
    if (child.first + child.count <= edit.first) continue;
    if (child.first >= edit.first + edit.count) break;
    if (child.first != at) break;
    covered.push_back(child);
    at += child.count;
  }
  if (edit.first < box.first || at != edit.first + edit.count)
    refuseGroupWrite(
        "partial_group",
        "The range must be whole children of the parent_depth container",
        {{"container_depth",
          containerDepth(structure, edit.first, edit.count)}});
  return covered;
}

int deepestChain(const std::vector<std::vector<int>>& paths, int first, int count) {
  int depth = 0;
  for (int index = first; index < first + count; ++index)
    depth = std::max(depth, int(paths[index].size()));
  return depth;
}

void requireOwnRun(const std::vector<int>& own) {
  if (!oneRun(own))
    refuseGroupWrite("interleaved_strokes",
                     "The container's own strokes must stay one run");
}

void prepareCreateGroup(GroupEdit& edit, const GroupStructure& structure,
                        const Container& box) {
  const auto covered = coveredChildren(box, structure, edit);
  const bool oneGroup = covered.size() == 1 && covered.front().node >= 0;
  if (oneGroup) {
    edit.changed = false;
    return;
  }
  if (edit.depth > 0 && edit.first == box.first &&
      edit.first + edit.count == box.end)
    refuseGroupWrite("single_child_group",
                     "A group of every child of its container changes nothing");
  // C2 for the container and for the new group: the own strokes left out,
  // and those taken in, each stay one run (at the root, ungrouped strokes
  // outside the range may be split).
  std::vector<int> rest, taken;
  for (int index : box.own)
    (index < edit.first || index >= edit.first + edit.count ? rest : taken)
        .push_back(index);
  requireOwnRun(taken);
  if (edit.depth > 0) requireOwnRun(rest);
  if (deepestChain(edit.paths, edit.first, edit.count) + 1 > kWriteGroupDepth)
    throw Error("resource_limit", "Group writes keep depth at most 8",
                {{"reason", "depth_limit"}});
  const int label = int(structure.groups.size());
  for (int index = edit.first; index < edit.first + edit.count; ++index)
    edit.paths[index].insert(edit.paths[index].begin() + edit.depth, label);
}

void prepareRemoveGroup(GroupEdit& edit, const GroupStructure& structure,
                        const Container& box) {
  if (edit.paths[edit.first].empty())
    throw Error("not_found", "There is no group at first_index");
  const Child* target = nullptr;
  for (const Child& child : box.children)
    if (child.node >= 0 && child.first == edit.first) target = &child;
  if (!target)
    invalid(
        "first_index must address the first stroke of a child group of "
        "the parent_depth container");
  edit.count = target->count;
  if (edit.depth > 0) {
    std::vector<int> own = box.own;
    for (int index = target->first; index < target->first + target->count;
         ++index)
      if (int(edit.paths[index].size()) == edit.depth + 1) own.push_back(index);
    requireOwnRun(own);
  }
  for (int index = edit.first; index < edit.first + edit.count; ++index)
    edit.paths[index].erase(edit.paths[index].begin() + edit.depth);
}

bool childBoundary(const Container& box, int before) {
  if (before == box.first || before == box.end) return true;
  for (const Child& child : box.children)
    if (child.first == before) return true;
  return false;
}

void prepareMoveGroup(GroupEdit& edit, const GroupStructure& structure,
                      const Container& box) {
  const auto covered = coveredChildren(box, structure, edit);
  const bool group   = covered.size() == 1 && covered.front().node >= 0;
  if (!group)
    for (const Child& child : covered)
      if (child.node >= 0)
        refuseGroupWrite("partial_group",
                         "Move one whole group or a run of ungrouped strokes",
                         {{"container_depth",
                           containerDepth(structure, edit.first, edit.count)}});
  if (edit.before > int(edit.order.size()))
    invalid("before_index exceeds the drawing");
  if (edit.before < box.first || edit.before > box.end)
    refuseGroupWrite("cross_group_move",
                     "before_index must lie inside the container");
  if (edit.before >= edit.first && edit.before <= edit.first + edit.count) {
    edit.changed = false;
    return;
  }
  if (!childBoundary(box, edit.before))
    refuseGroupWrite("split_destination",
                     "before_index cannot split another group");
  auto begin = edit.order.begin();
  if (edit.before < edit.first)
    std::rotate(begin + edit.before, begin + edit.first,
                begin + edit.first + edit.count);
  else
    std::rotate(begin + edit.first, begin + edit.first + edit.count,
                begin + edit.before);
  if (edit.depth == 0) return;
  std::vector<int> own;
  for (int position = 0; position < int(edit.order.size()); ++position)
    if (std::find(box.own.begin(), box.own.end(), edit.order[position]) !=
        box.own.end())
      own.push_back(position);
  requireOwnRun(own);
}

GroupEdit prepareGroupEdit(GroupAction action, const TVectorImageP& image,
                           const GroupStructure& structure,
                           const QJsonObject& params) {
  requireWritableTree(image, structure);
  GroupEdit edit{action, integer(params, "first_index", 0, kMaxStrokes - 1), 1};
  edit.depth = integerParam(params, "parent_depth", 0, kWriteGroupDepth - 1, 0);
  edit.paths = nodePaths(structure);
  for (size_t index = 0; index < edit.paths.size(); ++index)
    edit.order.push_back(static_cast<int>(index));
  if (action != GroupAction::Remove)
    edit.count = integer(params, "count", 1, kMaxStrokes);
  if (edit.first > int(edit.order.size()) - edit.count)
    invalid("The requested stroke range exceeds the drawing");
  const Container box =
      groupContainer(structure, edit.paths, edit.depth, edit.first);
  if (box.node >= 0) edit.ancestors = edit.paths[edit.first];
  edit.ancestors.resize(edit.depth);
  switch (action) {
  case GroupAction::Create:
    prepareCreateGroup(edit, structure, box);
    break;
  case GroupAction::Remove:
    prepareRemoveGroup(edit, structure, box);
    break;
  case GroupAction::Move:
    edit.before = integer(params, "before_index", 0, kMaxStrokes);
    prepareMoveGroup(edit, structure, box);
    break;
  }
  return edit;
}

std::vector<int> strokeIds(const TVectorImage& image) {
  std::vector<int> ids;
  for (UINT index = 0; index < image.getStrokeCount(); ++index)
    ids.push_back(image.getStroke(index)->getId());
  return ids;
}

// I-3: no native call may move a stroke the model did not move.
void requireOrder(const TVectorImage& image, const std::vector<int>& ids) {
  if (strokeIds(image) != ids)
    refuseGroupWrite("native_reorder",
                     "The native grouping model reordered strokes; nothing "
                     "changed");
}

void nativeUngroup(TVectorImage& image, int first, int count,
                   const std::vector<int>& ids) {
  if (image.ungroup(first) != count)
    throw Error("native_error",
                "Native ungroup changed an unexpected stroke range");
  requireOrder(image, ids);
}

void nativeGroup(TVectorImage& image, int first, int count,
                 const std::vector<int>& ids) {
  image.group(first, count);
  requireOrder(image, ids);
}

// Root writes are the editor's own calls. Inside a group (D-NG-1) the
// ancestors are ungrouped from the root down, the write runs at the root,
// and the ancestors are regrouped from the container up; spans never move.
void applyGroupEdit(TVectorImage& candidate, const GroupEdit& edit,
                    const GroupStructure& structure) {
  const std::vector<int> ids = strokeIds(candidate);
  if (edit.action == GroupAction::Move) {
    if (!candidate.canMoveStrokes(edit.first, edit.count, edit.before))
      refuseGroupWrite("split_group",
                       "The native grouping model rejects this move");
    candidate.moveStrokes(edit.first, edit.count, edit.before);
    std::vector<int> expected;
    for (int index : edit.order) expected.push_back(ids[index]);
    requireOrder(candidate, expected);
    return;
  }
  for (int node : edit.ancestors)
    nativeUngroup(candidate, structure.groups[node].first,
                  structure.groups[node].count, ids);
  if (edit.action == GroupAction::Create)
    nativeGroup(candidate, edit.first, edit.count, ids);
  else
    nativeUngroup(candidate, edit.first, edit.count, ids);
  for (auto node = edit.ancestors.rbegin(); node != edit.ancestors.rend();
       ++node)
    nativeGroup(candidate, structure.groups[*node].first,
                structure.groups[*node].count, ids);
}

// I-5 and I-6: every stroke is where the model put it, unchanged, and the
// group tree is exactly the model's.
void verifyGroupEdit(const TVectorImageP& original,
                     const TVectorImageP& candidate, const GroupEdit& edit) {
  if (candidate->getStrokeCount() != original->getStrokeCount())
    throw Error("native_error", "Native grouping changed the stroke count");
  for (size_t index = 0; index < edit.order.size(); ++index) {
    const auto& before = *original->getStroke(edit.order[index]);
    const auto& after  = *candidate->getStroke(index);
    verifyStrokeTransform(before, after, TAffine(), 1.0);
    if (before.getOpacity() != after.getOpacity() ||
        before.getOpacityProfile() != after.getOpacityProfile())
      throw Error("native_error", "Native grouping changed stroke opacity");
  }
  if (!sameSpans(groupStructure(candidate).groups,
                 spansFromPaths(edit.order, edit.paths)))
    throw Error("native_error",
                "Native grouping built another group tree than the model");
}

// The decoded drawing takes its native ids by place, so the order is
// compared by where each stroke lies (within the PLI's precision).
bool samePlaces(const TVectorImage& left, const TVectorImage& right) {
  if (left.getStrokeCount() != right.getStrokeCount()) return false;
  for (UINT index = 0; index < left.getStrokeCount(); ++index) {
    const TRectD a = left.getStroke(index)->getBBox();
    const TRectD b = right.getStroke(index)->getBBox();
    if (tdistance(0.5 * (a.getP00() + a.getP11()),
                  0.5 * (b.getP00() + b.getP11())) > 0.01)
      return false;
  }
  return true;
}

void verifyGroupTree(const TVectorImageP& image, const TVectorImage& candidate,
                     const GroupEdit& edit) {
  if (!samePlaces(*image, candidate) ||
      !sameSpans(groupStructure(image).groups,
                 spansFromPaths(edit.order, edit.paths)))
    throw Error("native_error",
                "The native PLI round trip changed the group tree",
                {{"reason", "canonical_round_trip"}});
}

std::set<int> spanIds(const TVectorImage& image, const GroupSpan& span) {
  std::set<int> ids;
  for (int index = span.first; index < span.first + span.count; ++index)
    ids.insert(image.getStroke(index)->getId());
  return ids;
}

}  // namespace

EnteredContext enteredContext(const TVectorImageP& image,
                              const GroupStructure& structure) {
  EnteredContext context;
  context.depth = structure.entered;
  if (context.depth == 0) return context;
  for (UINT index = 0; index < image->getStrokeCount(); ++index) {
    if (!image->isEnteredGroupStroke(int(index))) continue;
    context.member = image->getStroke(index)->getId();
    std::vector<int> path;
    for (int node = structure.membership[index]; node >= 0;
         node     = structure.groups[node].parent)
      path.insert(path.begin(), node);
    path.resize(std::min<size_t>(path.size(), size_t(context.depth)));
    for (int node : path)
      context.chain.push_back(spanIds(*image, structure.groups[node]));
    break;
  }
  return context;
}

// D-NG-6: enter the same group again (same member strokes), else the
// nearest surviving ancestor, else stay at the root.
QJsonObject restoreEnteredContext(const TVectorImageP& image,
                                  const EnteredContext& entered) {
  QJsonObject result{{"before_depth", entered.depth},
                     {"after_depth", 0},
                     {"restored", entered.depth == 0 ? "same" : "root"}};
  if (entered.depth == 0 || entered.member < 0) return result;
  int member = -1;
  for (UINT index = 0; index < image->getStrokeCount(); ++index)
    if (image->getStroke(index)->getId() == entered.member) member = int(index);
  if (member < 0) return result;
  const auto structure = groupStructure(image);
  std::vector<int> path;
  for (int node = structure.membership[member]; node >= 0;
       node     = structure.groups[node].parent)
    path.insert(path.begin(), node);
  for (int level = int(entered.chain.size()); level >= 1; --level)
    for (int node : path) {
      if (spanIds(*image, structure.groups[node]) != entered.chain[level - 1])
        continue;
      const int depth = structure.groups[node].depth;
      while (image->isInsideGroup() < depth && image->enterGroup(member)) {
      }
      result.insert("after_depth", image->isInsideGroup());
      result.insert("restored", level == entered.depth ? "same" : "ancestor");
      return result;
    }
  return result;
}

namespace {

QJsonObject groupEditResult(const TVectorImageP& original,
                            const TVectorImageP& candidate,
                            const GroupEdit& edit, const QJsonObject& params,
                            const QJsonObject& entered) {
  std::vector<int> positions(edit.order.size());
  for (size_t index = 0; index < edit.order.size(); ++index)
    positions[edit.order[index]] = static_cast<int>(index);
  QJsonArray mapping;
  for (size_t index = 0; index < positions.size(); ++index)
    mapping.append(
        QJsonObject{{"native_id", original->getStroke(index)->getId()},
                    {"previous_index", static_cast<int>(index)},
                    {"index", positions[index]}});
  return boundedGroupResult(
      {{"level_id", requiredString(params, "level_id")},
       {"drawing_id", frameJson(frameId(params))},
       {"scope", "detached"},
       {"sharing", "all_exposures"},
       {"changed", edit.changed},
       {"geometry_indices_invalidated", edit.changed},
       {"undo_available", false},
       {"stroke_count", static_cast<int>(candidate->getStrokeCount())},
       {"groups",
        groupSpans(groupStructure(candidate), candidate.getPointer())},
       {"order_mapping", mapping},
       {"entered_context", entered}});
}

// I-8: the painted regions, keyed by native stroke ids. Unpainted regions
// may come and go as strokes change group (regions form within one group).
QStringList paintedTopology(const TVectorImageP& image) {
  QStringList painted;
  for (const QJsonValue& value : vectorTopology(image, TAffine(), true)) {
    const QString record = value.toString();
    if (QJsonDocument::fromJson(record.toUtf8())
            .object()
            .value("style")
            .toInt() != 0)
      painted.append(record);
  }
  return painted;
}

// The write with the native region upkeep of every call, as the editor runs
// it: each group or ungroup recomputes the regions and carries their paint.
TVectorImageP composedStepwise(const TVectorImageP& reference,
                               const GroupEdit& edit,
                               const GroupStructure& structure) {
  TVectorImageP candidate = reference->clone();
  applyGroupEdit(*candidate, edit, structure);
  candidate->findRegions();
  return candidate;
}

// Test hook (see forceStepwiseGroupWrites): every write takes the stepwise
// path, and the writes that did are counted.
bool stepwiseForced = false;
int stepwiseWrites  = 0;

TVectorImageP stepwiseRedo(const TVectorImageP& reference,
                           const GroupEdit& edit,
                           const GroupStructure& structure) {
  ++stepwiseWrites;
  return composedStepwise(reference, edit, structure);
}

// The same native calls with region upkeep suspended (D-NG-7 option b,
// AM-NG-1-8): no call recomputes regions, which are then computed once and
// given each stroke's paint back from the pre-state, stroke by stroke. Every
// call is still checked against the model; the caller compares the painted
// regions with the pre-state's and falls back to composedStepwise when they
// differ, so this path admits nothing the stepwise one would refuse.
TVectorImageP composedOnce(const TVectorImageP& reference,
                           const GroupEdit& edit,
                           const GroupStructure& structure) {
  TVectorImageP candidate = reference->clone();
  candidate->enableRegionComputing(false, false);
  applyGroupEdit(*candidate, edit, structure);
  candidate->enableRegionComputing(true, false);
  std::vector<int> all(edit.order.size());
  for (size_t index = 0; index < all.size(); ++index) all[index] = int(index);
  if (!all.empty())
    candidate->notifyChangedStrokes(all, std::vector<TStroke*>(), false);
  for (size_t index = 0; index < all.size(); ++index)
    TVectorImage::transferStrokeColors(reference, edit.order[index], candidate,
                                       all[index]);
  candidate->findRegions();
  return candidate;
}

QJsonObject editVectorGroups(Context& context, Document& document,
                             const QJsonObject& params, GroupAction action) {
  sharing(params);
  auto* level      = simpleLevel(document, params);
  const auto frame = frameId(params);
  validateFrameNumber(level, frame);
  const auto original  = vectorFor(level, frame);
  const auto structure = groupStructure(original);
  const auto edit      = prepareGroupEdit(action, original, structure, params);
  for (UINT index = 0; index < original->getStrokeCount(); ++index)
    validateNativeStroke(*original->getStroke(index), paletteFor(level));
  requireAssetGrowth(*document.scene, 0);
  const auto entered = enteredContext(original, structure);
  if (!edit.changed)
    return groupEditResult(original, original, edit, params,
                           {{"before_depth", entered.depth},
                            {"after_depth", entered.depth},
                            {"restored", "same"}});
  TVectorImageP reference = original->clone();
  reference->findRegions();
  const auto topology = paintedTopology(reference);
  auto candidate      = composedOnce(reference, edit, structure);
  if (paintedTopology(candidate) != topology || stepwiseForced)
    candidate = stepwiseRedo(reference, edit, structure);
  verifyGroupEdit(original, candidate, edit);
  if (paintedTopology(candidate) != topology)
    refuseGroupWrite("painted_boundary",
                     "Grouping would change painted boundaries; select "
                     "complete boundaries or keep the current group "
                     "structure");
  const auto canonical =
      VectorBase::canonicalVector(context, candidate, paletteFor(level), frame);
  // I-9: the drawing the package reopens to keeps the model's order and tree.
  verifyGroupTree(canonical.image, *candidate, edit);
  const auto restored = restoreEnteredContext(canonical.image, entered);
  const auto result =
      groupEditResult(original, canonical.image, edit, params, restored);
  publish(context, level, frame, canonical);
  return result;
}

QJsonObject createVectorGroup(Context& context, Document& document,
                              const QJsonObject& params) {
  return editVectorGroups(context, document, params, GroupAction::Create);
}

QJsonObject removeVectorGroup(Context& context, Document& document,
                              const QJsonObject& params) {
  return editVectorGroups(context, document, params, GroupAction::Remove);
}

QJsonObject moveVectorOrder(Context& context, Document& document,
                            const QJsonObject& params) {
  return editVectorGroups(context, document, params, GroupAction::Move);
}

}  // namespace

QJsonObject groupOperation(const QString& name, const QString& description,
                           QJsonObject properties, QJsonArray required,
                           bool writes) {
  properties.insert("drawing_id", drawingIdentity(kMaxVectorFrame));
  auto result = operation(name, description, properties, required, writes);
  auto schema = result.value("inputSchema").toObject();
  properties  = schema.value("properties").toObject();
  for (const auto& key : QStringList{"document_id", "level_id", "operation_id",
                                     "expected_revision"}) {
    if (!properties.contains(key)) continue;
    properties.insert(
        key, QJsonObject{{"type", "string"},
                         {"minLength", 1},
                         {"maxLength", key == "expected_revision" ? 20 : 128}});
  }
  schema.insert("properties", properties);
  result.insert("inputSchema", schema);
  return result;
}

#ifdef BUILD_UI_PORT_TESTS
void forceStepwiseGroupWrites(bool force) { stepwiseForced = force; }

int stepwiseGroupWrites() { return stepwiseWrites; }
#endif

void vectorGroupCatalog(QJsonArray& tools) {
  auto properties = target();
  QJsonArray required{"document_id", "level_id", "drawing_id"};
  tools.append(groupOperation(
      "vector.structure",
      "Inspect revision-bound native stroke order and group spans. Spans "
      "include nested groups and carry the content_digest of their strokes; "
      "at most 4096 strokes/groups, depth 16 and 1 MiB of metadata. "
      "write_admission is false only for a split group, a group whose own "
      "strokes are not one run, or a group deeper than write_depth_limit (8)",
      properties, required, false));
  properties.insert("sharing", choice({"all_exposures"}));
  properties.insert("first_index", range(0, kMaxStrokes - 1));
  properties.insert("parent_depth", range(0, kWriteGroupDepth - 1));
  required.append("sharing");
  required.append("first_index");
  tools.append(groupOperation(
      "vector.group.remove",
      "Ungroup one child group of the parent_depth container (0, the default, "
      "is the drawing root; k names the group at depth k holding "
      "first_index) at its first stroke; its children move up one level. "
      "Refuse a result that interleaves the container's own strokes or "
      "changes painted boundaries; restore an entered group by its members",
      properties, required, true));
  properties.insert("count", range(1, kMaxStrokes));
  required.append("count");
  tools.append(groupOperation(
      "vector.group.create",
      "Group a run of whole children (child groups and own strokes) of the "
      "parent_depth container without reordering; a range exactly one child "
      "group is a no-op, a range inside a group needs that group's depth as "
      "parent_depth (partial_group names it). Results stay at most 8 deep; "
      "refuse changed painted boundaries",
      properties, required, true));
  properties.insert("before_index", range(0, kMaxStrokes));
  required.append("before_index");
  tools.append(groupOperation(
      "vector.order.move",
      "Move one whole child group or a run of own strokes of the "
      "parent_depth container before a pre-edit index that is a child "
      "boundary inside the container; stroke_count means front/end at the "
      "root. Destinations within the range are no-ops. Refuse destinations "
      "outside the container or inside another group and changed painted "
      "boundaries",
      properties, required, true));
}

void addVectorGroupHandlers(DrawingHandlers& handlers) {
  handlers.insert({{"vector.structure", inspectVectorStructure},
                   {"vector.group.create", createVectorGroup},
                   {"vector.group.remove", removeVectorGroup},
                   {"vector.order.move", moveVectorOrder}});
}

}  // namespace DrawingCommon
}  // namespace GroundzeroAutomation
