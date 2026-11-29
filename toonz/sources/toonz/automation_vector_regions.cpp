#include "automation_vector_regions.h"
#include "automation_drawing_digest.h"
#include "automation_drawing_inspection.h"

#include "tpalette.h"
#include "tregion.h"
#include "tstroke.h"

#include <QCryptographicHash>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>

#include <algorithm>
#include <deque>
#include <map>

namespace GroundzeroAutomation {
namespace VectorBase {

CanonicalVector canonicalVector(const Context& context,
                                const TVectorImageP& candidate,
                                TPalette* palette, const TFrameId& frame) {
  const CanonicalDrawing canonical = canonicalDrawing(
      context, TImageP(candidate.getPointer()), palette, frame);
  const TVectorImageP image = canonical.image;
  // The decoded strokes stand where the candidate's stood, so they take the
  // candidate's native ids, as cloneImage gives a clone its source's ids.
  if (!image || image->getStrokeCount() != candidate->getStrokeCount())
    throw Error("native_error",
                "The native PLI reader changed the stroke count; nothing "
                "changed.",
                {{"reason", "canonical_round_trip"}});
  for (UINT index = 0; index < candidate->getStrokeCount(); ++index)
    image->getStroke(index)->setId(candidate->getStroke(index)->getId());
  return {image, canonical.roundTrips};
}

// ---- Region service -------------------------------------------------------

namespace {

QString sha256Hex(const QByteArray& bytes) {
  return QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

[[noreturn]] void refuseBound(const QString& bound, const QString& message) {
  throw Error("resource_limit", message, {{"bound", bound}});
}

// One boundary edge with its stroke's native id and parameter range, or the
// autoclose segment it lies on; the style is left out, so a fill keeps it.
QString edgeSignature(const TEdge& edge) {
  QJsonArray signature;
  if (edge.m_index >= 0) {
    signature = {edge.m_s->getId(), edge.m_w0, edge.m_w1};
  } else {
    signature = {"autoclose", edge.m_s->getChunkCount()};
    for (double parameter :
         {edge.m_w0, (edge.m_w0 + edge.m_w1) * 0.5, edge.m_w1}) {
      const TPointD point = edge.m_s->getPoint(parameter);
      signature.append(QJsonArray{point.x, point.y});
    }
  }
  return QString::fromUtf8(
      QJsonDocument(signature).toJson(QJsonDocument::Compact));
}

// Per stroke: the first index of its innermost group (-1 ungrouped) and of
// the top-level group or run of ungrouped strokes it is drawn with.
struct StrokeGroups final {
  std::vector<int> innermost;
  std::vector<int> render;
};

StrokeGroups strokeGroups(const TVectorImage& image) {
  StrokeGroups groups;
  std::vector<int> stack;
  for (UINT index = 0; index < image.getStrokeCount(); ++index) {
    const int depth = image.getGroupDepth(index);
    const int common =
        index == 0 ? 0
                   : std::min({depth, int(stack.size()),
                               image.getCommonGroupDepth(index - 1, index)});
    stack.resize(std::max(common, 0));
    while (int(stack.size()) < depth) stack.push_back(int(index));
    groups.innermost.push_back(stack.empty() ? -1 : stack.back());
    const int differ =
        index == 0 ? 0
                   : image.areDifferentGroup(index - 1, false, index, false);
    groups.render.push_back(index > 0 && (differ == -1 || differ >= 1)
                                ? groups.render.back()
                                : int(index));
  }
  return groups;
}

struct RegionWalk final {
  const TVectorImage& image;
  const StrokeGroups& groups;
  RegionSet& set;
  qint64 edges = 0;
};

void describeBoundary(RegionRow& row, TRegion& region, RegionWalk& walk) {
  QStringList signatures;
  std::set<int> ids, indices;
  for (UINT index = 0; index < region.getEdgeCount(); ++index) {
    const TEdge* edge = region.getEdge(index);
    if (!edge || !edge->m_s)
      throw Error("unsupported_geometry", "A vector region has no native edge");
    signatures.append(edgeSignature(*edge));
    if (edge->m_index < 0 ||
        edge->m_index >= int(walk.image.getStrokeCount())) {
      row.gapClosed = true;
      continue;
    }
    ids.insert(edge->m_s->getId());
    indices.insert(edge->m_index);
  }
  if (signatures.isEmpty())
    throw Error("unsupported_geometry",
                "A vector region has no native boundary");
  std::sort(signatures.begin(), signatures.end());
  row.key = sha256Hex(signatures.join('\n').toUtf8());
  row.strokeIds.assign(ids.begin(), ids.end());
  row.strokeIndices.assign(indices.begin(), indices.end());
  if (row.strokeIndices.empty()) return;
  const int first = row.strokeIndices.front();
  row.groupFirst  = walk.groups.innermost[first];
  row.groupId =
      row.groupFirst < 0 ? -1 : walk.image.getStroke(row.groupFirst)->getId();
  row.renderGroup = walk.groups.render[first];
}

void walkRegion(TRegion& region, int depth, const QString& parent,
                RegionWalk& walk) {
  if (depth >= kMaxRegionDepth)
    refuseBound("region_nesting_depth",
                "Vector regions nest at most 16 deep in one drawing");
  if (int(walk.set.rows.size()) >= kMaxRegions)
    refuseBound("regions_per_drawing",
                "A vector drawing admits at most 4096 regions");
  walk.edges += region.getEdgeCount();
  if (walk.edges > kMaxRegionEdges)
    refuseBound("region_edges_per_drawing",
                "A vector drawing admits at most 65536 region edges");
  RegionRow row;
  row.region             = &region;
  row.parentKey          = parent;
  row.depth              = depth;
  row.style              = region.getStyle();
  row.box                = region.getBBox();
  row.children           = int(region.getSubregionCount());
  row.internalPointFound = region.getInternalPoint(row.internalPoint);
  if (!row.internalPointFound)
    row.internalPoint =
        TPointD((row.box.x0 + row.box.x1) / 2, (row.box.y0 + row.box.y1) / 2);
  describeBoundary(row, region, walk);
  const QString key = row.key;
  walk.set.rows.push_back(std::move(row));
  for (UINT child = 0; child < region.getSubregionCount(); ++child)
    walkRegion(*region.getSubregion(child), depth + 1, key, walk);
}

// The centerline of every stroke that bounds a region, in stacking order:
// region keys stay with a reshaped boundary, the topology digest does not.
QString boundaryGeometry(const RegionSet& set) {
  std::set<int> bounding;
  for (const RegionRow& row : set.rows)
    bounding.insert(row.strokeIds.begin(), row.strokeIds.end());
  QStringList strokes;
  for (UINT index = 0; index < set.clone->getStrokeCount(); ++index) {
    const TStroke& stroke = *set.clone->getStroke(index);
    if (!bounding.count(stroke.getId())) continue;
    QStringList points{QString::number(stroke.getId())};
    for (int point = 0; point < stroke.getControlPointCount(); ++point) {
      const TThickPoint control = stroke.getControlPoint(point);
      points.append(QString::number(control.x, 'g', 17) + "," +
                    QString::number(control.y, 'g', 17));
    }
    strokes.append(points.join(' '));
  }
  return strokes.join('\n');
}

}  // namespace

RegionSet drawingRegions(const TVectorImage& image) {
  RegionSet set;
  set.clone = image.clone();
  set.clone->findRegions();
  const StrokeGroups groups = strokeGroups(*set.clone);
  RegionWalk walk{*set.clone, groups, set};
  for (UINT index = 0; index < set.clone->getRegionCount(); ++index)
    walkRegion(*set.clone->getRegion(index), 0, QString(), walk);
  QStringList keys;
  for (const RegionRow& row : set.rows)
    keys.append(row.parentKey + "/" + row.key);
  std::sort(keys.begin(), keys.end());
  set.topologyDigest =
      "sha256:" +
      sha256Hex((keys.join('\n') + "\n\n" + boundaryGeometry(set)).toUtf8());
  return set;
}

// ---- Plan ---------------------------------------------------------------

const QStringList& vectorLossKinds() {
  static const QStringList kinds{
      "painted_region_lost", "painted_region_restyled",
      "stroke_hidden",       "stroke_revealed",
      "role_shift",          "other_group_regions_changed",
      "newly_covered"};
  return kinds;
}

namespace {

QJsonObject boxJson(const TRectD& box) {
  return {{"x0", box.x0}, {"y0", box.y0}, {"x1", box.x1}, {"y1", box.y1}};
}

QJsonObject regionJson(const RegionRow& row) {
  return {{"region_id", QJsonValue()},
          {"style_id", row.style},
          {"bbox", boxJson(row.box)},
          {"internal_point",
           QJsonObject{{"x", row.internalPoint.x}, {"y", row.internalPoint.y}}},
          {"group_first_index",
           row.groupFirst < 0 ? QJsonValue() : QJsonValue(row.groupFirst)},
          {"depth", row.depth}};
}

// For each pre-state region, the candidate region it became: the one with
// the same boundary, else the innermost one that contains its internal
// point and keeps one of its boundary strokes; -1 when it is gone.
std::vector<int> correspondence(const RegionSet& before,
                                const RegionSet& after) {
  QHash<QString, int> exact;
  for (int index = 0; index < int(after.rows.size()); ++index)
    exact.insert(after.rows[index].parentKey + "/" + after.rows[index].key,
                 index);
  std::vector<int> result;
  for (const RegionRow& row : before.rows) {
    const int same = exact.value(row.parentKey + "/" + row.key, -1);
    if (same >= 0) {
      result.push_back(same);
      continue;
    }
    int found = -1;
    for (int index = 0; index < int(after.rows.size()); ++index) {
      const RegionRow& candidate = after.rows[index];
      if (found >= 0 && candidate.depth <= after.rows[found].depth) continue;
      std::vector<int> shared;
      std::set_intersection(row.strokeIds.begin(), row.strokeIds.end(),
                            candidate.strokeIds.begin(),
                            candidate.strokeIds.end(),
                            std::back_inserter(shared));
      if (!shared.empty() && candidate.region->contains(row.internalPoint))
        found = index;
    }
    result.push_back(found);
  }
  return result;
}

bool ownRegion(const RegionRow& row, const PlanRequest& request,
               const std::set<int>& touchedGroups) {
  for (int id : row.strokeIds)
    if (request.touchedIds.count(id)) return true;
  return row.groupId >= 0 && touchedGroups.count(row.groupId);
}

std::set<int> touchedGroups(const TVectorImage& image,
                            const PlanRequest& request) {
  std::set<int> result;
  const StrokeGroups groups = strokeGroups(image);
  for (UINT index = 0; index < image.getStrokeCount(); ++index)
    if (request.touchedIds.count(image.getStroke(index)->getId()) &&
        groups.innermost[index] >= 0)
      result.insert(image.getStroke(groups.innermost[index])->getId());
  return result;
}

struct PlanBuilder final {
  const TVectorImage& before;
  const TVectorImage& after;
  const PlanRequest& request;
  RegionSet regionsBefore;
  RegionSet regionsAfter;
  std::set<int> groups;
  std::set<QString> unrequested;
  QJsonArray restyled, lost, created, roles, visibility, covered;
  int kept = 0, paintedLost = 0;
  // Pre-state region keys, per candidate region that corresponds to one.
  std::vector<QString> identity;

  PlanBuilder(const TVectorImage& b, const TVectorImage& a,
              const PlanRequest& r)
      : before(b)
      , after(a)
      , request(r)
      , regionsBefore(drawingRegions(b))
      , regionsAfter(drawingRegions(a)) {
    groups                    = touchedGroups(before, request);
    const std::set<int> later = touchedGroups(after, request);
    groups.insert(later.begin(), later.end());
  }

  void flagRegion(const RegionRow& row, const char* kind) {
    if (!ownRegion(row, request, groups))
      unrequested.insert("other_group_regions_changed");
    if (kind) unrequested.insert(kind);
  }

  void compareRegions() {
    const std::vector<int> map = correspondence(regionsBefore, regionsAfter);
    std::vector<bool> matched(regionsAfter.rows.size(), false);
    identity.assign(regionsAfter.rows.size(), QString());
    for (size_t index = 0; index < map.size(); ++index) {
      const RegionRow& row = regionsBefore.rows[index];
      if (map[index] < 0) {
        lost.append(regionJson(row));
        paintedLost += row.style != 0;
        flagRegion(row, row.style != 0 ? "painted_region_lost" : nullptr);
        continue;
      }
      const RegionRow& now = regionsAfter.rows[map[index]];
      matched[map[index]]  = true;
      identity[map[index]] = row.key;
      if (now.style == row.style) {
        ++kept;
        continue;
      }
      QJsonObject json = regionJson(now);
      json.insert("style_before", row.style);
      json.insert("style_after", now.style);
      restyled.append(json);
      if (!request.restyleRequestedKeys.count(row.key))
        flagRegion(row, "painted_region_restyled");
    }
    for (size_t index = 0; index < matched.size(); ++index) {
      if (matched[index]) continue;
      created.append(regionJson(regionsAfter.rows[index]));
      flagRegion(regionsAfter.rows[index], nullptr);
    }
  }

  void compareRoles() {
    const DrawingRoles rolesBefore = drawingRoles(before);
    const DrawingRoles rolesAfter  = drawingRoles(after);
    std::map<int, int> previous;
    for (UINT index = 0; index < before.getStrokeCount(); ++index)
      previous[before.getStroke(index)->getId()] = rolesBefore.byStroke[index];
    for (UINT index = 0; index < after.getStrokeCount(); ++index) {
      const int id     = after.getStroke(index)->getId();
      const int role   = rolesAfter.byStroke[index];
      const auto found = previous.find(id);
      const bool asked = request.roleRequestedIds.count(id) > 0;
      if (found != previous.end() && found->second == role) continue;
      roles.append(QJsonObject{
          {"index_after", int(index)},
          {"before", found == previous.end() ? QString("absent")
                                             : roleName(found->second)},
          {"after", roleName(role)},
          {"requested", asked}});
      if (!asked) unrequested.insert("role_shift");
      if (found == previous.end()) continue;
      const bool hiddenBefore = found->second == 1, hiddenAfter = role == 1;
      if (hiddenBefore == hiddenAfter) continue;
      visibility.append(
          QJsonObject{{"index_after", int(index)},
                      {"change", hiddenAfter ? "hidden" : "revealed"},
                      {"requested", asked}});
      if (!asked)
        unrequested.insert(hiddenAfter ? "stroke_hidden" : "stroke_revealed");
    }
  }

  // Pairs (stroke id, region identity) where a painted region drawn with a
  // later group overlaps the stroke's box.
  static std::set<std::pair<int, QString>> coverage(
      const TVectorImage& image, const RegionSet& regions,
      const std::vector<QString>& identity) {
    std::set<std::pair<int, QString>> result;
    const StrokeGroups groups = strokeGroups(image);
    for (size_t index = 0; index < regions.rows.size(); ++index) {
      const RegionRow& row = regions.rows[index];
      if (row.style == 0 || row.strokeIndices.empty()) continue;
      const QString name = identity.empty() || identity[index].isEmpty()
                               ? row.key
                               : identity[index];
      for (UINT stroke = 0; stroke < image.getStrokeCount(); ++stroke)
        if (groups.render[stroke] < row.renderGroup &&
            image.getStroke(stroke)->getBBox().overlaps(row.box))
          result.insert({image.getStroke(stroke)->getId(), name});
    }
    return result;
  }

  void compareCoverage() {
    const auto previous = coverage(before, regionsBefore, {});
    const auto current  = coverage(after, regionsAfter, identity);
    std::map<int, int> indexOf;
    for (UINT index = 0; index < after.getStrokeCount(); ++index)
      indexOf[after.getStroke(index)->getId()] = int(index);
    QHash<QString, int> rowOf;
    for (size_t index = 0; index < regionsAfter.rows.size(); ++index)
      rowOf.insert(identity[index].isEmpty() ? regionsAfter.rows[index].key
                                             : identity[index],
                   int(index));
    for (const auto& pair : current) {
      if (previous.count(pair)) continue;
      covered.append(QJsonObject{
          {"index_after", indexOf[pair.first]},
          {"region", regionJson(regionsAfter.rows[rowOf.value(pair.second)])},
          {"basis", "bbox_overlap"}});
      unrequested.insert("newly_covered");
    }
  }

  QJsonObject full() const {
    QJsonArray kinds;
    for (const QString& kind : vectorLossKinds())
      if (unrequested.count(kind)) kinds.append(kind);
    return {{"requested",
             QJsonObject{{"strokes_added", request.strokesAdded},
                         {"strokes_removed", request.strokesRemoved},
                         {"strokes_changed", request.strokesChanged},
                         {"regions_restyled", request.regionsRestyled}}},
            {"regions", QJsonObject{{"before", int(regionsBefore.rows.size())},
                                    {"after", int(regionsAfter.rows.size())},
                                    {"kept", kept},
                                    {"restyled", restyled},
                                    {"lost", lost},
                                    {"created", created},
                                    {"painted_lost", paintedLost},
                                    {"truncated", false}}},
            {"roles", roles},
            {"render_visibility", visibility},
            {"covered_by_fill", covered},
            {"unrequested", kinds},
            {"truncated", false}};
  }
};

QJsonArray firstRows(const QJsonArray& rows, bool& truncated) {
  if (rows.size() <= kMaxPlanRows) return rows;
  truncated = true;
  QJsonArray result;
  for (int index = 0; index < kMaxPlanRows; ++index) result.append(rows[index]);
  return result;
}

QJsonObject reportedPlan(QJsonObject plan) {
  bool any = false, regional = false;
  QJsonObject regions = plan.value("regions").toObject();
  for (const char* key : {"restyled", "lost", "created"})
    regions.insert(key, firstRows(regions.value(key).toArray(), regional));
  regions.insert("truncated", regional);
  plan.insert("regions", regions);
  for (const char* key : {"roles", "render_visibility", "covered_by_fill"})
    plan.insert(key, firstRows(plan.value(key).toArray(), any));
  plan.insert("truncated", any || regional);
  return plan;
}

}  // namespace

VectorPlan vectorPlan(const TVectorImage& before, const TVectorImage& after,
                      const PlanRequest& request) {
  PlanBuilder builder(before, after, request);
  builder.compareRegions();
  builder.compareRoles();
  builder.compareCoverage();
  const QJsonObject full = builder.full();
  VectorPlan result;
  result.plan.digest   = planDigest(full);
  result.plan.reported = reportedPlan(full);
  for (const QJsonValue& kind : full.value("unrequested").toArray())
    result.plan.unrequested.append(kind.toString());
  result.topologyBefore = builder.regionsBefore.topologyDigest;
  result.topologyAfter  = builder.regionsAfter.topologyDigest;
  return result;
}

}  // namespace VectorBase

// ---- Region handles -----------------------------------------------------

struct RegionHandleRecord final {
  QString id;
  QString levelId;
  QJsonObject drawingId;
  QString topologyDigest;
  QString key;
};

struct RegionHandleRegistry final {
  std::deque<RegionHandleRecord> live;
  std::deque<QString> evicted;
};

namespace VectorBase {
namespace {

RegionHandleRegistry& handlesOf(Document& document) {
  if (!document.regionHandles)
    document.regionHandles = std::make_shared<RegionHandleRegistry>();
  return *document.regionHandles;
}

[[noreturn]] void refuseStaleHandle(const QString& id, const QString& reason) {
  throw Error("stale_handle",
              "The region handle no longer applies; read the regions again.",
              {{"reason", reason}, {"region_id", id}});
}

}  // namespace

QString issueRegionHandle(Document& document, const QString& levelId,
                          const QJsonObject& drawingId,
                          const QString& topologyDigest, const QString& key) {
  RegionHandleRegistry& registry = handlesOf(document);
  RegionHandleRecord record{
      "region_" + QUuid::createUuid().toString(QUuid::WithoutBraces), levelId,
      drawingId, topologyDigest, key};
  registry.live.push_back(record);
  while (int(registry.live.size()) > kRegionHandles) {
    registry.evicted.push_back(registry.live.front().id);
    registry.live.pop_front();
    if (int(registry.evicted.size()) > kRegionHandles)
      registry.evicted.pop_front();
  }
  return record.id;
}

QString resolveRegionHandle(Document& document, const QString& id,
                            const QString& levelId,
                            const QJsonObject& drawingId,
                            const QString& topologyDigest) {
  RegionHandleRegistry& registry = handlesOf(document);
  for (const RegionHandleRecord& record : registry.live) {
    if (record.id != id) continue;
    if (record.levelId != levelId || record.drawingId != drawingId)
      refuseStaleHandle(id, "other_drawing");
    if (record.topologyDigest != topologyDigest)
      refuseStaleHandle(id, "boundary_changed");
    return record.key;
  }
  if (std::find(registry.evicted.begin(), registry.evicted.end(), id) !=
      registry.evicted.end())
    refuseStaleHandle(id, "evicted");
  throw Error("invalid_handle",
              "This worker issued no region handle with this id for this "
              "document.",
              {{"region_id", id}});
}

}  // namespace VectorBase
}  // namespace GroundzeroAutomation
