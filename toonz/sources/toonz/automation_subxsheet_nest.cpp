#include "automation_subxsheet.h"
#include "automation_scene_host.h"

#include "toonz/levelset.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txsheet.h"

#include <QHash>

#include <algorithm>
#include <vector>

namespace GroundzeroAutomation {
namespace {

void addEdges(NestGraph& graph, TXsheet* sheet) {
  std::vector<NestEdge>& edges = graph.edges[sheet];
  for (int index = 0; index < sheet->getColumnCount(); ++index) {
    TXshLevelColumn* cells = sheet->getColumn(index)
                                ? sheet->getColumn(index)->getLevelColumn()
                                : nullptr;
    int first = 0, last = -1;
    if (!cells || !cells->getRange(first, last)) continue;
    std::vector<TXshChildLevel*> seen;
    for (int row = first; row <= last; ++row) {
      TXshLevel* level      = cells->getCell(row).m_level.getPointer();
      TXshChildLevel* child = level ? level->getChildLevel() : nullptr;
      if (!child || std::count(seen.begin(), seen.end(), child)) continue;
      seen.push_back(child);
      edges.push_back({index, child, child->getXsheet()});
    }
  }
}

// Post-order of every sheet, iteratively; throws cycle on a back edge.
std::vector<TXsheet*> postOrder(const NestGraph& graph) {
  enum class Mark { Fresh, Open, Done };
  QHash<TXsheet*, Mark> marks;
  std::vector<TXsheet*> order;
  for (TXsheet* root : graph.sheets) {
    if (marks.value(root, Mark::Fresh) != Mark::Fresh) continue;
    std::vector<std::pair<TXsheet*, size_t>> stack{{root, 0}};
    marks[root] = Mark::Open;
    while (!stack.empty()) {
      auto& [sheet, next]                = stack.back();
      const std::vector<NestEdge>& edges = graph.edges.at(sheet);
      if (next == edges.size()) {
        marks[sheet] = Mark::Done;
        order.push_back(sheet);
        stack.pop_back();
        continue;
      }
      TXsheet* child  = edges[next++].sheet;
      const Mark mark = marks.value(child, Mark::Fresh);
      if (mark == Mark::Open)
        throw Error("cycle", "A sub-xsheet contains itself.",
                    {{"reason", "containment_cycle"}});
      if (mark == Mark::Fresh) {
        marks[child] = Mark::Open;
        stack.push_back({child, 0});
      }
    }
  }
  return order;
}

}  // namespace

NestGraph nestGraph(ToonzScene& scene) {
  NestGraph graph;
  graph.top = scene.getTopXsheet();
  graph.sheets.push_back(graph.top);
  const TLevelSet* cast = scene.getLevelSet();
  for (int index = 0; index < cast->getLevelCount(); ++index) {
    TXshChildLevel* child = cast->getLevel(index)->getChildLevel();
    if (!child || !child->getXsheet()) continue;
    ++graph.definitions;
    if (std::count(graph.sheets.begin(), graph.sheets.end(),
                   child->getXsheet()) == 0)
      graph.sheets.push_back(child->getXsheet());
  }
  // A child shown but missing from the cast is walked too.
  for (size_t index = 0; index < graph.sheets.size(); ++index) {
    addEdges(graph, graph.sheets[index]);
    for (const NestEdge& edge : graph.edges.at(graph.sheets[index]))
      if (std::count(graph.sheets.begin(), graph.sheets.end(), edge.sheet) == 0)
        graph.sheets.push_back(edge.sheet);
  }
  return graph;
}

std::vector<TXshChildLevel*> reachableDefinitions(ToonzScene& scene) {
  const NestGraph graph = nestGraph(scene);
  std::vector<TXsheet*> queue{graph.top};
  std::vector<TXshChildLevel*> reached;
  for (size_t index = 0; index < queue.size(); ++index)
    for (const NestEdge& edge : graph.edges.at(queue[index])) {
      if (std::count(reached.begin(), reached.end(), edge.level)) continue;
      reached.push_back(edge.level);
      if (std::count(queue.begin(), queue.end(), edge.sheet) == 0)
        queue.push_back(edge.sheet);
    }
  return reached;
}

QJsonArray lostDefinitions(Document& document,
                           const std::vector<TXshChildLevel*>& before,
                           const std::vector<TXshChildLevel*>& after) {
  QJsonArray lost;
  for (TXshChildLevel* level : before)
    if (std::count(after.begin(), after.end(), level) == 0)
      lost.append(document.idForLevel(level));
  return lost;
}

QJsonObject nestingSummary(ToonzScene& scene) {
  const NestGraph graph = nestGraph(scene);
  try {
    const NestStats stats = nestStats(graph);
    return {{"definitions", graph.definitions},
            {"nesting_depth", stats.depth},
            {"expanded_instances", double(stats.totalExpanded)}};
  } catch (const Error& error) {
    if (error.code != "cycle") throw;
    return {{"definitions", graph.definitions},
            {"nesting_depth", QJsonValue()},
            {"expanded_instances", QJsonValue()}};
  }
}

NestStats nestStats(const NestGraph& graph) {
  NestStats stats;
  const std::vector<TXsheet*> order = postOrder(graph);
  for (TXsheet* sheet : order) {
    qint64 expanded = 0;
    int height      = 0;
    for (const NestEdge& edge : graph.edges.at(sheet)) {
      expanded += 1 + stats.expanded.value(edge.sheet);
      height = std::max(height, 1 + stats.height.value(edge.sheet));
    }
    stats.expanded[sheet] = std::min<qint64>(expanded, 1 << 30);
    stats.height[sheet]   = height;
  }
  // Occurrences in the expansion of the top sheet, parents before children.
  stats.occurrences[graph.top] = 1;
  for (auto it = order.rbegin(); it != order.rend(); ++it)
    for (const NestEdge& edge : graph.edges.at(*it))
      stats.occurrences[edge.sheet] = std::min<qint64>(
          stats.occurrences.value(edge.sheet) + stats.occurrences.value(*it),
          1 << 30);
  stats.depth = stats.height.value(graph.top);
  for (TXsheet* sheet : graph.sheets)
    stats.maxHeight = std::max(stats.maxHeight, stats.height.value(sheet));
  stats.totalExpanded = stats.expanded.value(graph.top);
  return stats;
}

void requireNestBounds(const NestGraph& graph, const NestStats& stats,
                       const QString& code) {
  if (graph.definitions > MaxDefinitions)
    throw Error(code, "A document holds at most 64 sub-xsheet definitions.",
                {{"limit", MaxDefinitions}, {"count", graph.definitions}});
  if (stats.maxHeight > SheetDepthLimit)
    throw Error(code, "Sub-xsheets nest at most 16 deep.",
                {{"limit", SheetDepthLimit}, {"depth", stats.maxHeight}});
  if (stats.totalExpanded > MaxExpandedInstances)
    throw Error(code, "The scene expands to more than 4096 sheet instances.",
                {{"limit", MaxExpandedInstances},
                 {"expanded_instances", double(stats.totalExpanded)}});
}

bool reaches(const NestGraph& graph, TXsheet* from, TXsheet* target) {
  std::vector<TXsheet*> stack{from};
  std::vector<TXsheet*> seen;
  while (!stack.empty()) {
    TXsheet* sheet = stack.back();
    stack.pop_back();
    if (sheet == target) return true;
    if (std::count(seen.begin(), seen.end(), sheet)) continue;
    seen.push_back(sheet);
    const auto found = graph.edges.find(sheet);
    if (found == graph.edges.end()) continue;
    for (const NestEdge& edge : found->second) stack.push_back(edge.sheet);
  }
  return false;
}

}  // namespace GroundzeroAutomation
