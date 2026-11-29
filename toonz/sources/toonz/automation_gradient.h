#pragma once

#include "automation.h"

#include "tcolorstyles.h"
#include "tgeometry.h"

#include <QJsonArray>
#include <QJsonObject>

namespace GroundzeroAutomation {

/// The gradient tools of the styles toolset (drawing-tools slice G2):
/// palette.gradient.set and vector.region.isolate_style.
QJsonArray gradientOperations();
QJsonValue executeGradient(Context& context, const QString& method,
                           const QJsonObject& params);

/// Linear (tag 1138) and radial (tag 1139) gradient styles as values: the
/// two colors and the four native parameters by name (D-DT-9).
namespace Gradients {

/// Whether the style is a linear or radial gradient.
bool isGradient(const TColorStyle& style);
/// linear_gradient or radial_gradient; empty for any other style.
QString kindName(const TColorStyle& style);
/// {kind, main_color, point_color, angle_deg, x_percent, y_percent, size} or
/// {kind, main_color, point_color, x_percent, y_percent, radius_percent,
/// smooth_percent}.
QJsonObject value(const TColorStyle& style);
/// The input schema of one gradient value kind.
QJsonObject valueSchema(const QString& kind);

/// A gradient style as a requested value made it and as the palette file
/// gives it back.
struct Canonical final {
  TColorStyleP style;
  /// The largest change the native serializer made to a parameter.
  double error = 0.0;
};

/// `base` with the colors and parameters of `value`, made canonical through
/// the native palette serializer (D-DT-9).
///
/// Throws:
///   Error: invalid_params with details {reason: param_error, max_param_error,
///   observed} when the serializer changes a parameter by more than
///   `maxError`; native_error when the round trip fails.
Canonical canonicalValue(const Context& context, const TColorStyle& base,
                         const QJsonObject& value, double maxError);
/// The same for a style whose parameters are already set.
Canonical canonicalStyle(const Context& context, const TColorStyle& style,
                         double maxError);
/// Move the handles `geometry` names (center, then head or tail of a linear
/// gradient; center, outer, inner of a radial one) inside a region box, as
/// the Gradient Transform tool does (GradientHandles) but without clamping:
/// the result may lie outside the native ranges, which canonicalValue
/// refuses.
///
/// Throws:
///   Error: unsupported_geometry with details.cause degenerate_region_bounds
///   when a handle needs a box axis without extent; invalid_params when no
///   handle, or both linear ends, are given.
void applyHandles(QJsonObject& value, const TRectD& box,
                  const QJsonObject& geometry);

}  // namespace Gradients

#ifdef BUILD_UI_PORT_TESTS
void runAutomationGradientTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
