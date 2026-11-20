#pragma once

#include "automation_drawing_common.h"

#include <QJsonArray>
#include <QJsonObject>

class TStroke;

namespace GroundzeroAutomation {

/// Vector geometry and width (w5-vector slice VG): primitives as native
/// strokes (vector.shape.add), split, join, close and reverse
/// (vector.stroke.edit), and the outline options vector.edit and
/// vector.inspect read and write.
namespace DrawingCommon {

/// The outline input of a stroke: {cap, join, miter_lower, miter_upper}.
QJsonObject outlineSchema();

/// Set a stroke's cap, join and miter bounds from an outline input; its
/// opacity and pattern options stay as they are.
///
/// Throws:
///   Error: invalid_params for an unknown cap or join, a missing field or a
///   miter bound outside 0..1000 or with miter_lower above miter_upper.
void applyOutline(const QJsonObject& outline, TStroke& stroke);

/// The outline of a stroke as vector.inspect reports it.
QJsonObject outlineJson(const TStroke& stroke);

void vectorGeometryCatalog(QJsonArray& tools);
void addVectorGeometryHandlers(DrawingHandlers& handlers);

}  // namespace DrawingCommon

#ifdef BUILD_UI_PORT_TESTS
void runAutomationVectorGeometryTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
