#pragma once

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>

#include "tpalettekeyinterpolation.h"

class TColorStyle;
class TPalette;

namespace GroundzeroAutomation {

/// The tools of the styles toolset (drawing-tools slice G1): palette style
/// sampling and the key lifecycle palette.keys.set, .delete, .retime and
/// .copy.
QJsonArray styleKeyOperations();
QJsonValue executeStyleKeys(Context& context, const QString& method,
                            const QJsonObject& params);

namespace StyleKeys {

/// The named timing of a palette key (decision D-DT-3): linear, hold,
/// slow_start (t squared), slow_end or slow_both.
QString timingName(TPaletteKeyInterpolation::Timing timing);
/// The named color space of a palette key: palette_rgb or linear_light.
QString spaceName(TPaletteKeyInterpolation::Space space);
/// The value of a style as the style tools report it: {kind: solid, color}
/// for a native solid style, the named colors and parameters of a linear or
/// radial gradient (Gradients::value), {kind: not_admitted, native_tag}
/// otherwise.
QJsonObject styleValue(const TColorStyle& style);
/// The keys of a style as [{frame, value, timing, color_space}], in frame
/// order.
QJsonArray keysJson(TPalette* palette, int id);
/// A style as the style tools return it: {style_id, name, kind, native_tag,
/// animated, static_value (null while it has keys), keys}.
QJsonObject styleRecord(TPalette* palette, int id);

}  // namespace StyleKeys

#ifdef BUILD_UI_PORT_TESTS
void runAutomationStyleKeyTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
