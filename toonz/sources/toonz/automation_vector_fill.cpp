#include "automation_vector_fill.h"
#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_drawing_inspection.h"
#include "automation_vector_groups.h"
#include "automation_vector_regions.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "tregion.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/txshsimplelevel.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <numeric>
#include <set>

namespace GroundzeroAutomation {
namespace DrawingCommon {

namespace {

using VectorBase::RegionRow;
using VectorBase::RegionSet;

constexpr int kMaxTargets      = 128;
constexpr int kListedPerTarget = 64;
constexpr int kListedStrokes   = 64;
constexpr int kMaxGapCenti     = 1000;

QJsonObject boxJson(const TRectD& box) {
  return {{"x0", box.x0}, {"y0", box.y0}, {"x1", box.x1}, {"y1", box.y1}};
}

QJsonObject pointJson(const TPointD& point) {
  return {{"x", point.x}, {"y", point.y}};
}

QJsonValue nullableInt(int value) {
  return value < 0 ? QJsonValue() : QJsonValue(value);
}

QJsonArray firstIndices(const std::vector<int>& values, int limit) {
  QJsonArray result;
  for (size_t index = 0; index < values.size() && int(index) < limit; ++index)
    result.append(values[index]);
  return result;
}

[[noreturn]] void invalidFields(const QString& message,
                                const QString& reason = "fields") {
  throw Error("invalid_params", message, {{"reason", reason}});
}

// ---- The drawing a call reads or writes -------------------------------------

struct Drawing final {
  TXshSimpleLevel* level = nullptr;
  TFrameId frame;
  QString levelId;
  QJsonObject id;
  TVectorImageP image;

  TImageP asImage() const { return TImageP(image.getPointer()); }
};

Drawing loadDrawing(Document& document, const QJsonObject& params) {
  Drawing drawing;
  drawing.level   = simpleLevel(document, params);
  drawing.frame   = frameId(params);
  drawing.levelId = requiredString(params, "level_id");
  drawing.id      = frameJson(drawing.frame);
  drawing.image   = vectorFor(drawing.level, drawing.frame);
  return drawing;
}

void requireRevision(const Document& document, const QJsonObject& params) {
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error("stale_revision",
                "The document changed; read the regions again.",
                {{"revision", document.revisionText()}});
}

// A level or drawing the editor shows as read-only is never written (P-VW-7:
// a worker document holds the level flag and, for a drawing whose file is not
// writable, the drawing flag).
void requireWritable(const Drawing& drawing) {
  const char* reason = nullptr;
  if (drawing.level->isReadOnly())
    reason = "level_read_only";
  else if (drawing.level->isFrameReadOnly(drawing.frame))
    reason = "frame_read_only";
  if (!reason) return;
  throw Error("locked", "The drawing is read-only; nothing changed.",
              {{"level_id", drawing.levelId},
               {"drawing_id", drawing.id},
               {"reason", reason}});
}

void requireFlatGroups(const Drawing& drawing) {
  const GroupStructure structure = groupStructure(drawing.image);
  if (structure.nested || structure.entered)
    throw Error("unsupported_grouping",
                "Regions are read and recomputed for flat groups only.",
                {{"reason", "nested_content"}});
}

// ---- The regions of a drawing, with handles and nesting ---------------------

struct Topology final {
  Topology(Document& owner, const Drawing& source)
      : document(owner)
      , drawing(source)
      , set(VectorBase::drawingRegions(*source.image)) {
    std::vector<int> last;
    for (size_t index = 0; index < set.rows.size(); ++index) {
      const size_t depth = size_t(set.rows[index].depth);
      last.resize(depth + 1);
      parent.push_back(depth == 0 ? -1 : last[depth - 1]);
      last[depth] = int(index);
      byKey.emplace(set.rows[index].key, int(index));
    }
  }

  const RegionRow& row(int index) const { return set.rows[size_t(index)]; }

  // The handle of a row, issued on first use in this call.
  QString handle(int index) {
    const auto found = handles.find(index);
    if (found != handles.end()) return found->second;
    const QString id =
        VectorBase::issueRegionHandle(document, drawing.levelId, drawing.id,
                                      set.topologyDigest, row(index).key);
    handles.emplace(index, id);
    return id;
  }

  // The row a handle names in the drawing's current topology.
  int resolve(const QString& id) {
    const QString key = VectorBase::resolveRegionHandle(
        document, id, drawing.levelId, drawing.id, set.topologyDigest);
    const auto found = byKey.find(key);
    if (found == byKey.end())
      throw Error("stale_handle",
                  "The region handle no longer applies; read the regions "
                  "again.",
                  {{"reason", "boundary_changed"}, {"region_id", id}});
    return found->second;
  }

  int topLevelOf(int index) const {
    while (parent[size_t(index)] >= 0) index = parent[size_t(index)];
    return index;
  }

  Document& document;
  const Drawing& drawing;
  RegionSet set;
  std::vector<int> parent;
  std::map<QString, int> byKey;
  std::map<int, QString> handles;
};

// ---- Gap closure ------------------------------------------------------------

void notifyAllStrokes(TVectorImage& image) {
  std::vector<int> all(image.getStrokeCount());
  std::iota(all.begin(), all.end(), 0);
  image.notifyChangedStrokes(all, std::vector<TStroke*>(), false);
}

// The editor's Maximum Gap change (filltool.cpp, m_maxGapDistance): set the
// tolerance, notify every stroke, recompute.
void applyGapTolerance(TVectorImage& image, int centi) {
  image.findRegions();
  image.setAutocloseTolerance(centi / 100.0);
  notifyAllStrokes(image);
  image.findRegions();
}

bool enclosedAt(const TVectorImage& image, const TPointD& point, int centi) {
  TVectorImageP copy = image.clone();
  applyGapTolerance(*copy, centi);
  return copy->getRegion(point) != nullptr;
}

bool hasOpenStroke(const TVectorImage& image) {
  for (UINT index = 0; index < image.getStrokeCount(); ++index)
    if (!image.getStroke(index)->isSelfLoop()) return true;
  return false;
}

// The least tolerance above the stored one at which the native region finder
// encloses `point`, or 0 when even the largest does not. Found on clones,
// never applied (D-VW-7).
int requiredGapCenti(const TVectorImage& image, const TPointD& point) {
  const int stored = gapToleranceCenti(image);
  if (stored >= kMaxGapCenti || !hasOpenStroke(image) ||
      !enclosedAt(image, point, kMaxGapCenti))
    return 0;
  int low = stored + 1, high = kMaxGapCenti;
  while (low < high) {
    const int middle = low + (high - low) / 2;
    if (enclosedAt(image, point, middle))
      high = middle;
    else
      low = middle + 1;
  }
  return high;
}

// ---- A point in the drawing's regions ---------------------------------------

struct PointFacts final {
  // The regions holding the point in the topmost group, innermost first.
  std::vector<int> chain;
  // The regions holding it in the other groups, topmost group first.
  std::vector<int> others;
  // Strokes whose outline holds the point.
  std::vector<int> boundary;
  // First stroke index of each group whose regions hold the point, when more
  // than one does.
  std::vector<int> overlapping;
  int requiredCenti = 0;
  QString outcome;

  int target() const { return chain.empty() ? -1 : chain.front(); }
};

std::vector<int> strokesHoldingPoint(const TVectorImage& image,
                                     const TPointD& point) {
  std::vector<int> result;
  for (UINT index = 0; index < image.getStrokeCount(); ++index) {
    TStroke& stroke    = *image.getStroke(index);
    const double reach = stroke.getMaxThickness() + 1e-6;
    if (!stroke.getBBox().enlarge(reach).contains(point)) continue;
    double parameter = 0, distance2 = 0;
    if (!stroke.getNearestW(point, parameter, distance2, false)) continue;
    const double radius = stroke.getThickPoint(parameter).thick;
    if (distance2 <= radius * radius) result.push_back(int(index));
  }
  return result;
}

// The regions of one group that hold the point, innermost first.
struct HeldGroup final {
  std::vector<int> rows;
  // The first stroke index the group is reported by.
  int first = 0;
};

// The highest stroke index of the group a stroke is in: groups, nested ones
// included, stack by it, as the native fill walks strokes from the top.
int topOfGroup(const TVectorImage& image, int stroke) {
  int top = stroke;
  for (UINT index = UINT(stroke) + 1; index < image.getStrokeCount(); ++index)
    if (image.areDifferentGroup(stroke, false, index, false) == -1)
      top = int(index);
  return top;
}

// Rows holding the point, keyed by the stacking position of the group their
// top-level region belongs to (a group nested in another is a group of its
// own). A region is held when its parent is and its outer boundary contains
// the point, as TRegion::fill descends.
std::map<int, HeldGroup> holdingByGroup(const Topology& topology,
                                        const TPointD& point) {
  const size_t count = topology.set.rows.size();
  std::vector<bool> inside(count, false);
  std::map<int, HeldGroup> groups;
  for (size_t index = 0; index < count; ++index) {
    const int parent = topology.parent[index];
    if (parent >= 0 && !inside[size_t(parent)]) continue;
    if (!topology.set.rows[index].region->contains(point)) continue;
    inside[index]   = true;
    const auto& top = topology.row(topology.topLevelOf(int(index)));
    const int stroke =
        top.strokeIndices.empty() ? top.renderGroup : top.strokeIndices.front();
    HeldGroup& held = groups[topOfGroup(*topology.set.clone, stroke)];
    held.first      = top.groupFirst >= 0 ? top.groupFirst : top.renderGroup;
    held.rows.push_back(int(index));
  }
  for (auto& entry : groups)
    std::sort(entry.second.rows.begin(), entry.second.rows.end(),
              [&](int a, int b) {
                return topology.row(a).depth > topology.row(b).depth;
              });
  return groups;
}

PointFacts pointFacts(const Topology& topology, const TPointD& point) {
  PointFacts facts;
  const auto groups = holdingByGroup(topology, point);
  facts.boundary    = strokesHoldingPoint(*topology.set.clone, point);
  if (groups.empty()) {
    facts.requiredCenti = requiredGapCenti(*topology.drawing.image, point);
    facts.outcome =
        facts.requiredCenti > 0 ? "open_contour" : "outside_all_regions";
    return facts;
  }
  bool top = true;
  for (auto it = groups.rbegin(); it != groups.rend(); ++it) {
    auto& rows = top ? facts.chain : facts.others;
    rows.insert(rows.end(), it->second.rows.begin(), it->second.rows.end());
    if (groups.size() > 1) facts.overlapping.push_back(it->second.first);
    top = false;
  }
  if (!facts.boundary.empty())
    facts.outcome = "on_boundary";
  else if (!facts.overlapping.empty())
    facts.outcome = "overlapping_groups";
  else
    facts.outcome = "region";
  return facts;
}

QJsonObject pointFactsJson(Topology& topology, const PointFacts& facts) {
  QJsonArray chain;
  for (int row : facts.chain) chain.append(topology.handle(row));
  const QJsonValue target = facts.target() < 0
                                ? QJsonValue()
                                : QJsonValue(topology.handle(facts.target()));
  const QJsonValue required =
      facts.requiredCenti > 0 ? QJsonValue(facts.requiredCenti) : QJsonValue();
  return {
      {"containing_innermost_first", chain},
      {"target_region_id", target},
      {"on_boundary_stroke_indices",
       firstIndices(facts.boundary, kListedStrokes)},
      {"overlapping_groups", firstIndices(facts.overlapping, kListedStrokes)},
      {"outcome", facts.outcome},
      {"required_gap_tolerance_centi", required}};
}

TPointD pointOf(const QJsonObject& point) {
  keys(point, {"x", "y"});
  return TPointD(number(point, "x", -kMaxCoordinate, kMaxCoordinate),
                 number(point, "y", -kMaxCoordinate, kMaxCoordinate));
}

// ---- Areas ------------------------------------------------------------------

struct Area final {
  bool isRect = false;
  TRectD rect;
  // The polygon's own region, on a detached image.
  TVectorImageP polygon;
};

std::unique_ptr<TStroke> polygonLoop(const std::vector<TPointD>& polygon) {
  std::vector<TThickPoint> points;
  const size_t count = polygon.size();
  for (size_t index = 0; index < count; ++index) {
    const TPointD& a = polygon[index];
    const TPointD& b = polygon[(index + 1) % count];
    points.emplace_back(a.x, a.y, 0);
    points.emplace_back((a.x + b.x) / 2, (a.y + b.y) / 2, 0);
  }
  points.emplace_back(polygon.front().x, polygon.front().y, 0);
  auto stroke = std::make_unique<TStroke>(points);
  stroke->setSelfLoop(true);
  return stroke;
}

TRectD rectOf(const QJsonObject& rect) {
  keys(rect, {"x0", "y0", "x1", "y1"});
  const double x0 = number(rect, "x0", -kMaxCoordinate, kMaxCoordinate);
  const double y0 = number(rect, "y0", -kMaxCoordinate, kMaxCoordinate);
  const double x1 = number(rect, "x1", -kMaxCoordinate, kMaxCoordinate);
  const double y1 = number(rect, "y1", -kMaxCoordinate, kMaxCoordinate);
  return TRectD(std::min(x0, x1), std::min(y0, y1), std::max(x0, x1),
                std::max(y0, y1));
}

[[noreturn]] void invalidPolygon(const QString& message) {
  throw Error("invalid_params", message, {{"reason", "polygon"}});
}

Area parsePolygonArea(const QJsonObject& area) {
  std::vector<TPointD> polygon;
  try {
    polygon = lassoPolygon(QJsonObject{{"points", area.value("polygon")}});
  } catch (const Error& error) {
    invalidPolygon(error.message);
  }
  Area result;
  result.polygon = new TVectorImage;
  result.polygon->addStroke(polygonLoop(polygon).release());
  result.polygon->findRegions();
  if (result.polygon->getRegionCount() == 0)
    invalidPolygon("The area polygon encloses no region.");
  return result;
}

Area parseArea(const QJsonObject& area) {
  keys(area, {"rect", "polygon"});
  if (area.contains("rect") == area.contains("polygon"))
    invalidFields("An area has exactly one of rect and polygon.",
                  "query_fields");
  if (area.contains("polygon")) return parsePolygonArea(area);
  Area result;
  result.isRect = true;
  result.rect   = rectOf(area.value("rect").toObject());
  if (result.rect.getLx() <= 0 || result.rect.getLy() <= 0)
    invalidPolygon("The area rectangle has no area.");
  return result;
}

bool areaHoldsRegion(const Area& area, const RegionRow& row) {
  if (area.isRect) return area.rect.contains(row.box);
  for (UINT index = 0; index < area.polygon->getRegionCount(); ++index)
    if (area.polygon->getRegion(index)->contains(*row.region, true))
      return true;
  return false;
}

bool areaHoldsStroke(const Area& area, const TStroke& stroke) {
  if (area.isRect) return area.rect.contains(stroke.getBBox());
  for (UINT index = 0; index < area.polygon->getRegionCount(); ++index)
    if (area.polygon->getRegion(index)->contains(stroke, true)) return true;
  return false;
}

// The regions an area holds: every region inside it with include_nested,
// else those whose parent is not inside it as well.
std::vector<int> regionsInArea(const Topology& topology, const Area& area,
                               bool includeNested) {
  const size_t count = topology.set.rows.size();
  std::vector<bool> held(count, false);
  std::vector<int> result;
  for (size_t index = 0; index < count; ++index) {
    held[index]      = areaHoldsRegion(area, topology.set.rows[index]);
    const int parent = topology.parent[index];
    if (held[index] && (includeNested || parent < 0 || !held[size_t(parent)]))
      result.push_back(int(index));
  }
  return result;
}

// ---- Which regions and strokes a call fills ---------------------------------

struct FillPolicy final {
  QString kind       = "areas";
  bool emptyOnly     = false;
  bool includeNested = false;
  QString onOverlap  = "topmost";
  QString onBoundary = "region";
  int styleId        = 0;

  bool areas() const { return kind != "lines"; }
  bool lines() const { return kind != "areas"; }
};

// What one target selects, after the empty-only policy.
struct Selection final {
  QString target;
  std::vector<int> regions;
  std::vector<int> strokes;
  int skipped = 0;
};

[[noreturn]] void refusePoint(Topology& topology, const PointFacts& facts,
                              const QString& reason, const QString& message) {
  throw Error("unsupported_target", message,
              {{"reason", reason}, {"point", pointFactsJson(topology, facts)}});
}

int strokeUnderPoint(const TVectorImage& image, const TPointD& point) {
  double parameter = 0, distance2 = 0;
  UINT index = 0;
  if (!image.getNearestStroke(point, parameter, index, distance2, true))
    return -1;
  const double reach = std::max(
      image.getStroke(index)->getThickPoint(parameter).thick * 1.25, 0.5);
  return distance2 > reach * reach ? -1 : int(index);
}

[[noreturn]] void refuseNoRegion(Topology& topology, const PointFacts& facts,
                                 bool legacy) {
  QJsonObject details{{"reason", facts.outcome},
                      {"point", pointFactsJson(topology, facts)}};
  if (facts.outcome == "open_contour")
    details.insert("required_gap_tolerance_centi", facts.requiredCenti);
  throw Error("not_found",
              legacy ? "No closed vector region contains the fill point"
                     : "No region contains the point; a fill never changes "
                       "the gap tolerance.",
              details);
}

int regionAtPoint(Topology& topology, const PointFacts& facts,
                  const FillPolicy& policy, bool legacy) {
  if (facts.chain.empty()) refuseNoRegion(topology, facts, legacy);
  if (!facts.boundary.empty() && policy.onBoundary == "refuse")
    refusePoint(topology, facts, "on_boundary",
                "The point lies on a stroke's outline; use a point inside "
                "the region or set on_boundary to region.");
  if (!facts.overlapping.empty() && policy.onOverlap == "refuse")
    refusePoint(topology, facts, "overlapping_groups",
                "Regions of more than one group hold the point; target a "
                "region handle or set on_overlap to topmost.");
  return facts.target();
}

Selection selectPoint(Topology& topology, const FillPolicy& policy,
                      const QJsonObject& point, bool legacy) {
  const TPointD at = pointOf(point);
  Selection selection{"point", {}, {}, 0};
  if (policy.lines()) {
    const int stroke = strokeUnderPoint(*topology.set.clone, at);
    if (stroke >= 0) {
      selection.strokes.push_back(stroke);
      return selection;
    }
    if (!policy.areas())
      throw Error("not_found", "No stroke lies under the point.",
                  {{"reason", "no_stroke_at_point"}});
  }
  const PointFacts facts = pointFacts(topology, at);
  selection.regions.push_back(regionAtPoint(topology, facts, policy, legacy));
  return selection;
}

Selection selectRegion(Topology& topology, const FillPolicy& policy,
                       const QString& id) {
  Selection selection{"region_id", {}, {}, 0};
  const int row = topology.resolve(id);
  if (policy.areas()) selection.regions.push_back(row);
  if (policy.lines()) selection.strokes = topology.row(row).strokeIndices;
  return selection;
}

Selection selectArea(Topology& topology, const FillPolicy& policy,
                     const QJsonObject& areaJson) {
  const Area area = parseArea(areaJson);
  Selection selection{"area", {}, {}, 0};
  if (policy.areas())
    selection.regions = regionsInArea(topology, area, policy.includeNested);
  if (policy.lines())
    for (UINT index = 0; index < topology.set.clone->getStrokeCount(); ++index)
      if (areaHoldsStroke(area, *topology.set.clone->getStroke(index)))
        selection.strokes.push_back(int(index));
  return selection;
}

Selection selectTarget(Topology& topology, const FillPolicy& policy,
                       const QJsonObject& target) {
  if (target.contains("point"))
    return selectPoint(topology, policy, target.value("point").toObject(),
                       false);
  if (target.contains("region_id"))
    return selectRegion(topology, policy, requiredString(target, "region_id"));
  return selectArea(topology, policy, target.value("area").toObject());
}

void applyEmptyOnly(Selection& selection, const Topology& topology) {
  std::vector<int> regions, strokes;
  for (int row : selection.regions)
    if (topology.row(row).style == 0)
      regions.push_back(row);
    else
      ++selection.skipped;
  for (int stroke : selection.strokes)
    if (topology.set.clone->getStroke(stroke)->getStyle() == 0)
      strokes.push_back(stroke);
    else
      ++selection.skipped;
  selection.regions = regions;
  selection.strokes = strokes;
}

// Every target is resolved against the drawing as the call found it; one
// refusal refuses the batch and names the target.
std::vector<Selection> resolveTargets(Topology& topology,
                                      const FillPolicy& policy,
                                      const QJsonArray& targets) {
  std::vector<Selection> selections;
  for (int index = 0; index < targets.size(); ++index) {
    try {
      Selection selection =
          selectTarget(topology, policy, targets[index].toObject());
      if (policy.emptyOnly) applyEmptyOnly(selection, topology);
      selections.push_back(selection);
    } catch (const Error& error) {
      QJsonObject details = error.details;
      details.insert("target_index", index);
      throw Error(error.code, error.message, details);
    }
  }
  return selections;
}

// ---- Parsing a fill call ----------------------------------------------------

QString styleKind(const TColorStyle& style) {
  if (style.isRegionStyle() && style.isStrokeStyle())
    return "region_and_stroke";
  return style.isRegionStyle() ? "region" : "stroke";
}

[[noreturn]] void refuseStyle(const TColorStyle& style, int id,
                              const QString& reason, const QString& message) {
  throw Error("unsupported_style", message,
              {{"style_id", id},
               {"native_tag", style.getTagId()},
               {"kind", styleKind(style)},
               {"reason", reason}});
}

void requireStyleKind(const FillPolicy& policy, TPalette* palette) {
  const TColorStyle& style = *palette->getStyle(policy.styleId);
  if (policy.styleId == 0) {
    if (policy.lines())
      refuseStyle(style, 0, "paint_removal_areas_only",
                  "Style 0 removes paint from regions; it is not a stroke "
                  "style.");
    return;
  }
  if (policy.areas() && !style.isRegionStyle())
    refuseStyle(style, policy.styleId, "not_region_style",
                "The style does not paint regions.");
  if (policy.lines() && !style.isStrokeStyle())
    refuseStyle(style, policy.styleId, "not_stroke_style",
                "The style does not paint strokes.");
}

QJsonArray targetList(const QJsonObject& params) {
  const QJsonArray targets = array(params, "targets", 1, kMaxTargets);
  for (const QJsonValue& entry : targets) {
    if (!entry.isObject()) invalidFields("Each target must be an object.");
    const QJsonObject target = entry.toObject();
    keys(target, {"point", "region_id", "area"});
    if (target.size() != 1)
      invalidFields("A target has exactly one of point, region_id and area.");
  }
  return targets;
}

bool anyArea(const QJsonArray& targets) {
  for (const QJsonValue& entry : targets)
    if (entry.toObject().contains("area")) return true;
  return false;
}

void requireBatchFields(const QJsonObject& params, const QJsonArray& targets) {
  QStringList required{"kind", "empty_only", "on_overlap", "on_boundary",
                       "gap_tolerance_centi"};
  if (anyArea(targets)) required.append("include_nested");
  for (const QString& name : required)
    if (!params.contains(name))
      invalidFields(QString("targets need %1.").arg(name));
}

FillPolicy batchPolicy(const QJsonObject& params, const QJsonArray& targets,
                       TPalette* palette) {
  requireBatchFields(params, targets);
  FillPolicy policy;
  policy.styleId = pagedStyleId(params, palette);
  policy.kind    = requiredString(params, "kind");
  if (!QStringList{"areas", "lines", "lines_and_areas"}.contains(policy.kind))
    invalidFields("kind must be areas, lines or lines_and_areas.");
  policy.emptyOnly     = boolean(params, "empty_only");
  policy.includeNested = boolean(params, "include_nested");
  policy.onOverlap     = requiredString(params, "on_overlap");
  policy.onBoundary    = requiredString(params, "on_boundary");
  if (!QStringList{"refuse", "topmost"}.contains(policy.onOverlap) ||
      !QStringList{"refuse", "region"}.contains(policy.onBoundary))
    invalidFields(
        "on_overlap is refuse or topmost; on_boundary is refuse or region.");
  requireStyleKind(policy, palette);
  return policy;
}

void requireStatedGap(const QJsonObject& params, const TVectorImage& image) {
  const int stated  = integer(params, "gap_tolerance_centi", 1, kMaxGapCenti);
  const int current = gapToleranceCenti(image);
  if (stated != current)
    throw Error(
        "stale_target",
        "gap_tolerance_centi differs from the drawing's stored gap "
        "tolerance; a fill never closes a gap it was not told about.",
        {{"reason", "gap_tolerance"}, {"gap_tolerance_centi", current}});
}

// ---- Applying a fill --------------------------------------------------------

struct FillChange final {
  std::vector<int> regions;
  std::vector<int> strokes;

  bool empty() const { return regions.empty() && strokes.empty(); }
};

// The regions and strokes whose style the fill changes, each once.
FillChange changesOf(const std::vector<Selection>& selections,
                     const Topology& topology, int style) {
  std::set<int> regions, strokes;
  for (const Selection& selection : selections) {
    for (int row : selection.regions)
      if (topology.row(row).style != style) regions.insert(row);
    for (int stroke : selection.strokes)
      if (topology.set.clone->getStroke(stroke)->getStyle() != style)
        strokes.insert(stroke);
  }
  return {{regions.begin(), regions.end()}, {strokes.begin(), strokes.end()}};
}

// The call asks for its own paint: the regions and strokes it restyles are
// requested; anything else the plan finds is not.
VectorBase::PlanRequest fillPlanRequest(const FillChange& change,
                                        const Topology& topology) {
  VectorBase::PlanRequest request;
  request.regionsRestyled = int(change.regions.size());
  request.strokesChanged  = int(change.strokes.size());
  for (int row : change.regions)
    request.restyleRequestedKeys.insert(topology.row(row).key);
  for (int stroke : change.strokes)
    request.touchedIds.insert(topology.set.clone->getStroke(stroke)->getId());
  return request;
}

void paint(Topology& topology, const FillChange& change, int style) {
  for (int row : change.regions) topology.row(row).region->setStyle(style);
  for (int stroke : change.strokes)
    topology.set.clone->getStroke(stroke)->setStyle(style);
}

QJsonObject filledJson(Topology& topology, const Selection& selection,
                       const FillPolicy& policy) {
  QJsonArray regionIds, previous;
  const size_t listed = size_t(kListedPerTarget);
  for (size_t index = 0; index < selection.regions.size() && index < listed;
       ++index) {
    regionIds.append(topology.handle(selection.regions[index]));
    previous.append(topology.row(selection.regions[index]).style);
  }
  return {{"target", selection.target},
          {"kind", policy.kind},
          {"region_ids", regionIds},
          {"previous_style_ids", previous},
          {"regions_total", int(selection.regions.size())},
          {"stroke_indices", firstIndices(selection.strokes, kListedPerTarget)},
          {"strokes_total", int(selection.strokes.size())},
          {"truncated", selection.regions.size() > listed ||
                            selection.strokes.size() > listed},
          {"skipped_not_empty", selection.skipped}};
}

QJsonObject planFields(const TImageP& image, bool changed,
                       const VectorBase::VectorPlan& plan) {
  return {
      {"content_digest", drawingContentDigest(image)},
      {"topology_digest", changed ? plan.topologyAfter : plan.topologyBefore},
      {"plan", plan.plan.reported},
      {"plan_digest", plan.plan.digest}};
}

void merge(QJsonObject& into, const QJsonObject& fields) {
  for (auto it = fields.begin(); it != fields.end(); ++it)
    into.insert(it.key(), it.value());
}

// A fill only restyles regions, so the strokes its paint newly covers are the
// fill's own consequence: they stay listed in covered_by_fill and are not
// asked for again (AM-VF-4). The digest is taken over the plan as reported.
VectorBase::VectorPlan ownCoverage(VectorBase::VectorPlan plan) {
  if (!plan.plan.unrequested.removeAll("newly_covered")) return plan;
  plan.plan.reported.insert("unrequested",
                            QJsonArray::fromStringList(plan.plan.unrequested));
  plan.plan.digest = planDigest(plan.plan.reported);
  return plan;
}

// Paint the clone, make it canonical, compare it with the document's drawing
// and, unless this is a dry run, publish it once the plan is accepted.
QJsonObject writeFill(Context& context, Topology& topology,
                      const FillPolicy& policy, const FillChange& change,
                      const ConsequenceRequest& request) {
  const Drawing& drawing = topology.drawing;
  if (change.empty()) {
    const auto plan =
        VectorBase::vectorPlan(*drawing.image, *drawing.image, {});
    QJsonObject result{{"changed", false}, {"dry_run", request.dryRun}};
    merge(result, planFields(drawing.asImage(), false, plan));
    return result;
  }
  const auto planRequest = fillPlanRequest(change, topology);
  paint(topology, change, policy.styleId);
  const auto canonical = VectorBase::canonicalVector(
      context, topology.set.clone, paletteFor(drawing.level), drawing.frame);
  const auto plan = ownCoverage(
      VectorBase::vectorPlan(*drawing.image, *canonical.image, planRequest));
  if (request.dryRun) {
    QJsonObject result{{"changed", false}, {"dry_run", true}};
    merge(result, planFields(drawing.asImage(), false, plan));
    return result;
  }
  requireAcceptedPlan(plan.plan, request);
  publish(context, drawing.level, drawing.frame, canonical);
  QJsonObject result{{"changed", true}, {"dry_run", false}};
  merge(result, planFields(TImageP(canonical.image.getPointer()), true, plan));
  return result;
}

QJsonObject runFill(Context& context, Topology& topology,
                    const FillPolicy& policy,
                    const std::vector<Selection>& selections,
                    const ConsequenceRequest& request) {
  const FillChange change = changesOf(selections, topology, policy.styleId);
  QJsonArray filled;
  int skipped = 0;
  for (const Selection& selection : selections) {
    filled.append(filledJson(topology, selection, policy));
    skipped += selection.skipped;
  }
  QJsonObject result = writeFill(context, topology, policy, change, request);
  result.insert("sharing", "all_exposures");
  result.insert("style_id", policy.styleId);
  result.insert("level_id", topology.drawing.levelId);
  result.insert("drawing_id", topology.drawing.id);
  result.insert("filled", filled);
  result.insert("skipped_not_empty", skipped);
  return result;
}

QJsonObject fillVector(Context& context, Document& document,
                       const QJsonObject& params) {
  sharing(params);
  if (requiredString(params, "coordinate_space") != "drawing_native")
    invalid("Vector fill uses drawing_native coordinates");
  const bool batch = params.contains("targets");
  if (batch == (params.contains("x") || params.contains("y")) ||
      (!batch && !(params.contains("x") && params.contains("y"))))
    invalidFields("Give x and y, or targets.");
  const auto request =
      consequenceRequest(params, VectorBase::vectorLossKinds());
  const Drawing drawing = loadDrawing(document, params);
  requireWritable(drawing);
  TPalette* palette = paletteFor(drawing.level);
  if (batch) {
    const QJsonArray targets = targetList(params);
    const FillPolicy policy  = batchPolicy(params, targets, palette);
    requireStatedGap(params, *drawing.image);
    Topology topology(document, drawing);
    return runFill(context, topology, policy,
                   resolveTargets(topology, policy, targets), request);
  }
  for (const char* name : {"kind", "empty_only", "include_nested", "on_overlap",
                           "on_boundary", "gap_tolerance_centi"})
    if (params.contains(name))
      invalidFields(
          QString("%1 goes with targets, not with x and y.").arg(name));
  FillPolicy policy;
  policy.styleId = pagedStyleId(params, palette);
  Topology topology(document, drawing);
  const Selection selection =
      selectPoint(topology, policy,
                  {{"x", params.value("x")}, {"y", params.value("y")}}, true);
  QJsonObject result = runFill(context, topology, policy, {selection}, request);
  result.insert("previous_style_id",
                topology.row(selection.regions.front()).style);
  return result;
}

// ---- vector.regions ---------------------------------------------------------

void requireOnly(const QJsonObject& params, const QStringList& allowed) {
  for (const char* name : {"point", "area", "include_nested", "style_id"})
    if (params.contains(name) && !allowed.contains(name))
      invalidFields(QString("%1 does not go with this query.").arg(name),
                    "query_fields");
  for (const QString& name : allowed)
    if (!params.contains(name))
      invalidFields(QString("This query needs %1.").arg(name), "query_fields");
}

std::vector<int> rowsAtPoint(Topology& topology, const QJsonObject& params,
                             QJsonObject& pointOut) {
  requireOnly(params, {"point"});
  const PointFacts facts =
      pointFacts(topology, pointOf(params.value("point").toObject()));
  pointOut              = pointFactsJson(topology, facts);
  std::vector<int> rows = facts.chain;
  rows.insert(rows.end(), facts.others.begin(), facts.others.end());
  return rows;
}

std::vector<int> rowsInArea(const Topology& topology,
                            const QJsonObject& params) {
  requireOnly(params, {"area", "include_nested"});
  return regionsInArea(topology, parseArea(params.value("area").toObject()),
                       boolean(params, "include_nested"));
}

std::vector<int> rowsOfStyle(const Topology& topology,
                             const QJsonObject& params, const QString& kind) {
  if (kind == "style")
    requireOnly(params, {"style_id"});
  else
    requireOnly(params, {});
  const int style = kind == "style" ? integer(params, "style_id", 0, 4095) : 0;
  std::vector<int> rows;
  for (size_t index = 0; index < topology.set.rows.size(); ++index)
    if (kind == "all" || topology.set.rows[index].style == style)
      rows.push_back(int(index));
  return rows;
}

int groupSize(const GroupStructure& groups, int first) {
  int deepest = -1, count = 0;
  for (const GroupSpan& span : groups.groups)
    if (span.first == first && span.depth > deepest) {
      deepest = span.depth;
      count   = span.count;
    }
  return count;
}

QJsonObject regionJson(Topology& topology, int index,
                       const GroupStructure& groups) {
  const RegionRow& row = topology.row(index);
  const int parent     = topology.parent[size_t(index)];
  const QJsonValue parentId =
      parent < 0 ? QJsonValue() : QJsonValue(topology.handle(parent));
  const QJsonValue groupCount =
      row.groupFirst < 0 ? QJsonValue()
                         : QJsonValue(groupSize(groups, row.groupFirst));
  return {
      {"region_id", topology.handle(index)},
      {"parent_region_id", parentId},
      {"depth", row.depth},
      {"group_first_index", nullableInt(row.groupFirst)},
      {"group_count", groupCount},
      {"style_id", row.style},
      {"bbox", boxJson(row.box)},
      {"internal_point", pointJson(row.internalPoint)},
      {"boundary_stroke_indices",
       firstIndices(row.strokeIndices, kListedStrokes)},
      {"boundary_truncated", int(row.strokeIndices.size()) > kListedStrokes},
      {"gap_closed", row.gapClosed},
      {"child_count", row.children}};
}

QJsonObject regionsVector(Context&, Document& document,
                          const QJsonObject& params) {
  requireRevision(document, params);
  const Drawing drawing = loadDrawing(document, params);
  requireFlatGroups(drawing);
  const QString kind = requiredString(params, "query");
  const int offset   = integerParam(params, "offset", 0, 4096, 0);
  const int limit    = integerParam(params, "limit", 1, 128, 32);
  Topology topology(document, drawing);
  QJsonObject point;
  std::vector<int> rows;
  if (kind == "point")
    rows = rowsAtPoint(topology, params, point);
  else if (kind == "area")
    rows = rowsInArea(topology, params);
  else
    rows = rowsOfStyle(topology, params, kind);
  const GroupStructure groups = groupStructure(drawing.image);
  const int end               = std::min(offset + limit, int(rows.size()));
  QJsonArray page;
  for (int index = offset; index < end; ++index)
    page.append(regionJson(topology, rows[size_t(index)], groups));
  return {
      {"document_id", document.id},
      {"revision", document.revisionText()},
      {"level_id", drawing.levelId},
      {"drawing_id", drawing.id},
      {"topology_digest", topology.set.topologyDigest},
      {"content_digest", drawingContentDigest(drawing.asImage())},
      {"gap_tolerance_centi", gapToleranceCenti(*drawing.image)},
      {"region_count", int(topology.set.rows.size())},
      {"built_on", "detached_clone"},
      {"regions", page},
      {"point", point.isEmpty() ? QJsonValue() : QJsonValue(point)},
      {"next_offset", end < int(rows.size()) ? QJsonValue(end) : QJsonValue()}};
}

// ---- vector.gap_tolerance.set -----------------------------------------------

// The call changes how every stroke closes, so every region is its own.
VectorBase::PlanRequest everyStrokeIsTheCalls(const TVectorImage& image) {
  VectorBase::PlanRequest request;
  for (UINT index = 0; index < image.getStrokeCount(); ++index)
    request.touchedIds.insert(image.getStroke(index)->getId());
  return request;
}

QJsonObject gapResult(const Drawing& drawing, int before, int now,
                      const TImageP& image, bool changed, bool dryRun,
                      const VectorBase::VectorPlan& plan) {
  QJsonObject result{{"changed", changed},
                     {"dry_run", dryRun},
                     {"level_id", drawing.levelId},
                     {"drawing_id", drawing.id},
                     {"stroke_count", int(drawing.image->getStrokeCount())},
                     {"geometry_indices_invalidated", false},
                     {"scope", "detached"},
                     {"sharing", "all_exposures"},
                     {"undo_available", false},
                     {"gap_tolerance_centi_before", before},
                     {"gap_tolerance_centi", now}};
  merge(result, planFields(image, changed, plan));
  return result;
}

QJsonObject setGapTolerance(Context& context, Document& document,
                            const QJsonObject& params) {
  sharing(params);
  const auto request =
      consequenceRequest(params, VectorBase::vectorLossKinds());
  const int wanted = integer(params, "gap_tolerance_centi", 1, kMaxGapCenti);
  const Drawing drawing = loadDrawing(document, params);
  requireWritable(drawing);
  requireFlatGroups(drawing);
  const int before = gapToleranceCenti(*drawing.image);
  if (wanted == before) {
    const auto plan =
        VectorBase::vectorPlan(*drawing.image, *drawing.image, {});
    return gapResult(drawing, before, before, drawing.asImage(), false,
                     request.dryRun, plan);
  }
  TVectorImageP candidate(drawing.image->cloneImage());
  applyGapTolerance(*candidate, wanted);
  const auto canonical = VectorBase::canonicalVector(
      context, candidate, paletteFor(drawing.level), drawing.frame);
  const auto plan = VectorBase::vectorPlan(
      *drawing.image, *canonical.image, everyStrokeIsTheCalls(*drawing.image));
  if (request.dryRun)
    return gapResult(drawing, before, before, drawing.asImage(), false, true,
                     plan);
  requireAcceptedPlan(plan.plan, request);
  publish(context, drawing.level, drawing.frame, canonical);
  return gapResult(drawing, before, gapToleranceCenti(*canonical.image),
                   TImageP(canonical.image.getPointer()), true, false, plan);
}

// ---- Catalog ----------------------------------------------------------------

QJsonObject coordinate() {
  return {{"type", "number"},
          {"minimum", -kMaxCoordinate},
          {"maximum", kMaxCoordinate}};
}

QJsonObject pointSchema() {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", QJsonObject{{"x", coordinate()}, {"y", coordinate()}}},
          {"required", QJsonArray{"x", "y"}}};
}

QJsonObject areaSchema() {
  const QJsonObject rect{{"type", "object"},
                         {"additionalProperties", false},
                         {"properties", QJsonObject{{"x0", coordinate()},
                                                    {"y0", coordinate()},
                                                    {"x1", coordinate()},
                                                    {"y1", coordinate()}}},
                         {"required", QJsonArray{"x0", "y0", "x1", "y1"}}};
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties",
           QJsonObject{{"rect", rect},
                       {"polygon", boundedArray(pointSchema(), 3, 256)}}}};
}

// One of point, region_id and area; the handler refuses any other mix.
QJsonObject targetSchema() {
  const QJsonObject handle{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", QJsonObject{{"point", pointSchema()},
                                     {"region_id", handle},
                                     {"area", areaSchema()}}}};
}

void addConsequenceInputs(QJsonObject& properties) {
  const auto consequences =
      consequenceInputProperties(VectorBase::vectorLossKinds());
  for (auto it = consequences.begin(); it != consequences.end(); ++it)
    properties.insert(it.key(), it.value());
}

QJsonObject fillProperties() {
  auto properties = target();
  properties.insert("coordinate_space", choice({"drawing_native"}));
  properties.insert("sharing", choice({"all_exposures"}));
  properties.insert("x", coordinate());
  properties.insert("y", coordinate());
  properties.insert("style_id", range(0, kMaxStyles - 1));
  properties.insert("targets", boundedArray(targetSchema(), 1, kMaxTargets));
  properties.insert("kind", choice({"areas", "lines", "lines_and_areas"}));
  properties.insert("empty_only", typed("boolean"));
  properties.insert("include_nested", typed("boolean"));
  properties.insert("on_overlap", choice({"refuse", "topmost"}));
  properties.insert("on_boundary", choice({"refuse", "region"}));
  properties.insert("gap_tolerance_centi", range(1, kMaxGapCenti));
  addConsequenceInputs(properties);
  return properties;
}

QJsonObject regionsDescriptor() {
  auto properties = target();
  properties.insert(
      "expected_revision",
      QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 80}});
  properties.insert("query",
                    choice({"all", "point", "area", "style", "unfilled"}));
  properties.insert("point", pointSchema());
  properties.insert("area", areaSchema());
  properties.insert("include_nested", typed("boolean"));
  properties.insert("style_id", range(0, kMaxStyles - 1));
  properties.insert("offset", range(0, 4096));
  properties.insert("limit", range(1, 128));
  return operation(
      "vector.regions",
      "Read a drawing's regions as handles bound to its boundaries. Built on "
      "a detached clone: nesting, group, style, bounds, internal point, "
      "boundary strokes and whether a gap closure forms the region. query "
      "all, unfilled, style (style_id), area "
      "(rect or polygon, with include_nested) or point (the containing "
      "regions innermost first, the target, the strokes whose outline holds "
      "the point, overlapping groups, and an outcome: region, on_boundary, "
      "overlapping_groups, outside_all_regions or open_contour with the gap "
      "tolerance that would close it, reported and never applied). A handle "
      "dies when the drawing's boundaries change",
      properties,
      {"document_id", "expected_revision", "level_id", "drawing_id", "query"});
}

QJsonObject gapToleranceDescriptor() {
  auto properties = target();
  properties.insert("sharing", choice({"all_exposures"}));
  properties.insert("gap_tolerance_centi", range(1, kMaxGapCenti));
  addConsequenceInputs(properties);
  return operation(
      "vector.gap_tolerance.set",
      "Set a drawing's gap-closure tolerance in hundredths. This is the Fill "
      "tool's Maximum Gap, applied as the editor does: every stroke is "
      "notified and "
      "the regions recomputed with existing paint carried over. The plan "
      "lists regions created and lost; losing a painted region needs the "
      "plan accepted. dry_run returns the plan and changes nothing",
      properties,
      {"document_id", "level_id", "drawing_id", "sharing",
       "gap_tolerance_centi"},
      true);
}

}  // namespace

void vectorFillCatalog(QJsonArray& tools) {
  tools.append(operation(
      "vector.fill",
      "Assign a style to native regions or strokes. x and y fill the region "
      "containing a point (the native topmost region). targets (up to 128: "
      "{point}, {region_id} from vector.regions, or {area: rect or polygon}) "
      "with kind areas, lines or lines_and_areas, empty_only, on_overlap, "
      "on_boundary and the drawing's stored gap_tolerance_centi are resolved "
      "on one clone before anything changes; one stale handle, ambiguous "
      "point, point in no region or style of the wrong kind refuses the "
      "whole batch. A fill never closes a gap: a point inside an open "
      "contour is not_found with the tolerance that would close it. Style 0 "
      "removes paint from regions and never touches strokes. Every call "
      "returns its plan; dry_run returns it and changes nothing, and "
      "consequences the call did not ask for need plan_digest and "
      "accept_losses",
      fillProperties(),
      {"document_id", "level_id", "drawing_id", "coordinate_space", "sharing",
       "style_id"},
      true));
}

QJsonArray vectorFillToolsetOperations() {
  return {regionsDescriptor(), gapToleranceDescriptor()};
}

void addVectorFillHandlers(DrawingHandlers& handlers) {
  handlers.insert({{"vector.fill", fillVector},
                   {"vector.regions", regionsVector},
                   {"vector.gap_tolerance.set", setGapTolerance}});
}

}  // namespace DrawingCommon
}  // namespace GroundzeroAutomation
