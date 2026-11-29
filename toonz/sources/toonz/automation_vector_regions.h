#pragma once

#include "automation.h"
#include "automation_consequences.h"
#include "tgeometry.h"
#include "tvectorimage.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <set>
#include <vector>

class TFrameId;
class TPalette;
class TRegion;

namespace GroundzeroAutomation {

/// The vector base shared by every vector writer (w5-vector slice V0): the
/// canonical publication step, the region service, the plan of a vector
/// write and the region handles.
///
/// A vector write follows the candidate pipeline: load the drawing, check
/// inputs and pre-state bounds, apply the native operation to a clone, make
/// the clone canonical (canonicalVector), compute the plan against the
/// pre-state (vectorPlan), then return it for a dry run, refuse it
/// (requireAcceptedPlan) or publish the canonical drawing
/// (DrawingCommon::publish). Nothing reaches the document before the last
/// check.
namespace VectorBase {

/// A vector drawing as the native PLI writer and reader give it back, which
/// is what a saved package reopens to.
struct CanonicalVector final {
  TVectorImageP image;
  /// Native round trips run until one changed nothing.
  int roundTrips = 0;
};

/// Encode `candidate` with the level writer the package save uses and decode
/// it with the level reader its reopen uses, in a private scratch folder,
/// until the encoding of the decoded drawing equals the encoding it came
/// from (D-VW-4). Stroke ids, the palette and the stacking order of the
/// candidate are kept; nothing of the candidate is changed.
///
/// Throws:
///   Error: native_error with details.reason canonical_round_trip when the
///   native writer or reader fails, changes the stroke count, or no fixed
///   point is reached within the bounded number of round trips.
CanonicalVector canonicalVector(const Context& context,
                                const TVectorImageP& candidate,
                                TPalette* palette, const TFrameId& frame);

/// Region bounds of one drawing (w5-vector global_limits).
constexpr int kMaxRegions     = 4096;
constexpr int kMaxRegionEdges = 65536;
constexpr int kMaxRegionDepth = 16;
constexpr int kMaxPlanRows    = 256;
constexpr int kRegionHandles  = 1024;

/// One region of a drawing, as the region service reports it.
struct RegionRow final {
  /// Region identity within its drawing's topology: the SHA-256 of its sorted
  /// boundary edges with native stroke ids, styles excluded.
  QString key;
  /// The key of the enclosing region; empty for a top-level region.
  QString parentKey;
  int style = 0;
  int depth = 0;
  TRectD box;
  TPointD internalPoint;
  /// Whether TRegion::getInternalPoint succeeded; otherwise internalPoint is
  /// the center of the box.
  bool internalPointFound = false;
  /// First stroke index of the innermost group of the boundary, -1 when the
  /// boundary strokes are ungrouped.
  int groupFirst = -1;
  /// Native id of that stroke, -1 when ungrouped.
  int groupId = -1;
  /// First stroke index of the top-level group (or run of ungrouped strokes)
  /// the region is drawn with.
  int renderGroup = 0;
  /// Native ids and indices of the boundary strokes, sorted, unique;
  /// autoclose edges excluded.
  std::vector<int> strokeIds{};
  std::vector<int> strokeIndices{};
  /// Whether an edge lies on an autoclose segment.
  bool gapClosed = false;
  int children   = 0;
  /// The native region, alive as long as its RegionSet.
  TRegion* region = nullptr;
};

/// Every region of a drawing, computed on a clone, depth first from the
/// top-level regions through their subregions.
struct RegionSet final {
  std::vector<RegionRow> rows;
  /// SHA-256 over the sorted region keys with their parents' keys and the
  /// centerlines of the bounding strokes: equal for equal boundaries whatever
  /// the styles, opacity or palette, changed by any boundary edit (P-VW-3).
  QString topologyDigest;
  /// The clone the rows point into.
  TVectorImageP clone;
};

/// The regions of `image` on a clone.
///
/// Throws:
///   Error: resource_limit with details.bound regions_per_drawing,
///   region_edges_per_drawing or region_nesting_depth past the bounds;
///   unsupported_geometry for a region without native edges.
RegionSet drawingRegions(const TVectorImage& image);

/// The consequence kinds of a vector write's plan (accept_losses values).
const QStringList& vectorLossKinds();

/// What a write asks for, so the plan can tell requested consequences from
/// unrequested ones.
struct PlanRequest final {
  int strokesAdded    = 0;
  int strokesRemoved  = 0;
  int strokesChanged  = 0;
  int regionsRestyled = 0;
  /// Native ids of the strokes the write adds, removes or changes; regions
  /// bounded by them, or in their groups, are the write's own.
  std::set<int> touchedIds{};
  /// Native ids of strokes whose role or render visibility the write asks to
  /// change; a stroke the write adds counts as requested.
  std::set<int> roleRequestedIds{};
  /// Keys of pre-state regions the write asks to restyle.
  std::set<QString> restyleRequestedKeys{};
};

/// A vector write's plan with the topology digests of both drawings.
struct VectorPlan final {
  Plan plan;
  QString topologyBefore;
  QString topologyAfter;
};

/// The difference between the pre-state `before` and the canonical
/// candidate `after`: region counts, regions restyled, lost and created,
/// derived role changes, strokes hidden or revealed in render, strokes newly
/// covered by a painted region drawn above them (bounding-box overlap,
/// conservative) and the unrequested kinds.
///
/// Throws:
///   Error: resource_limit when either drawing is past the region bounds.
VectorPlan vectorPlan(const TVectorImage& before, const TVectorImage& after,
                      const PlanRequest& request);

/// Issue a handle for one region of a drawing: `region_<uuid>`, valid while
/// the drawing's topology digest stays `topologyDigest`. At most
/// kRegionHandles stay resolvable per document, the oldest evicted first.
QString issueRegionHandle(Document& document, const QString& levelId,
                          const QJsonObject& drawingId,
                          const QString& topologyDigest, const QString& key);

/// The region key a handle names, for this document, level and drawing whose
/// current topology digest is `topologyDigest`.
///
/// Throws:
///   Error: stale_handle with details.reason boundary_changed, other_drawing
///   or evicted; invalid_handle for an id this worker never issued.
QString resolveRegionHandle(Document& document, const QString& id,
                            const QString& levelId,
                            const QJsonObject& drawingId,
                            const QString& topologyDigest);

}  // namespace VectorBase

#ifdef BUILD_UI_PORT_TESTS
void runAutomationVectorRegionsTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
