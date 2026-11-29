#pragma once

#include "automation_drawing_common.h"
#include "automation_vector_groups.h"

#include <vector>

namespace GroundzeroAutomation {
namespace DrawingCommon {

/// The strokes a vector write targets: `stroke_indices` (unique, each below
/// `count`) or a `selection_id` bound to this drawing and revision, sorted.
///
/// Throws:
///   Error: invalid_params with details.reason targets unless exactly one of
///   the two is given; stale_selection or unknown_selection for a handle.
std::vector<int> strokeTargets(Document& document, const QJsonObject& params,
                               int count);

/// Refuse a write to a read-only level or drawing with locked, details
/// {level_id, drawing_id, reason}.
void requireWritableDrawing(TXshSimpleLevel* level, const TFrameId& frame,
                            const QString& levelId);

/// Refuse a drawing left in an entered group context, and any of `indices`
/// that lies in a nested group: unsupported_grouping with details.reason
/// nested_content (the w5-vector tools write root and flat-group content
/// only).
void requireFlatTargets(const GroupStructure& structure,
                        const std::vector<int>& indices);

/// The root unit of each stroke: the first index of its root group, or the
/// stroke itself when it is ungrouped.
std::vector<int> rootUnits(const GroupStructure& structure);

/// Whether `before` is a boundary between root units (0 and the stroke
/// count are).
bool rootBoundary(const std::vector<int>& units, int before);

void vectorRolesCatalog(QJsonArray& tools);
void addVectorRolesHandlers(DrawingHandlers& handlers);

}  // namespace DrawingCommon
}  // namespace GroundzeroAutomation
