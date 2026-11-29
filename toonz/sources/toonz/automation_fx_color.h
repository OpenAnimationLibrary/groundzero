#pragma once

// The colour work of slice S8 (contract w8-colour) outside the FX table:
// what a render records about the colour effects it evaluates, and
// color.match.analyze, which builds a reference colour match profile from
// two samples.

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

class TFx;

namespace GroundzeroAutomation {

// The fields a render's fx_provenance row adds for a colour effect: for the
// EXR AOV its interpretation, output mode, resource and the resource frames
// the range reads; for the LUT its resource. Empty for any other effect.
QJsonObject automationColorProvenance(TFx* effect, int start, int end,
                                      int step);

// The helper side of kind color_stats:<left>,<top>,<width>,<height>: the
// sample (and its mask) under <workspace>/input, decoded and scaled to the
// native 1024 x 1024 analysis bound, and their statistics.
QJsonObject colorStatsSummary(Context& context, const QString& kind);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationFxColorTests(Context& context);
#endif

QJsonArray colorOperations();
QJsonValue executeColor(Context& context, const QString& method,
                        const QJsonObject& params);

}  // namespace GroundzeroAutomation
