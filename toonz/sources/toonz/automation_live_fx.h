#pragma once

// The live FX domain (W4 live FX contract, slices LF1 to LF4): the
// live.fx.* tools, each the detached fx.* tool of the same name run in the
// open editor as one undo step. Every refusal is the detached handler's,
// checked before the core's commit; the native change is the editor's own
// TFxCommand route, or for parameters and the output choice a live undo.

#include "automation.h"

#include <QJsonObject>
#include <QString>

class TFx;

namespace GroundzeroAutomation {
namespace Live {

class SceneState;

// GUI thread, inside the service's commit interval: run one live.fx.* write.
// Throws Error like every live write.
QJsonObject runFxTool(SceneState& state, const QString& method,
                      const QJsonObject& params);

// What the live snapshot reads of an effect (AM-LF-3, R-S3): whether its
// type is in the shared detached profile, and its linked group and dynamic
// port groups.
bool fxTypeAdmitted(TFx* native);
QJsonObject fxSnapshotFields(SceneState& state, TFx* fx);

#ifdef BUILD_UI_PORT_TESTS
// Test hooks of the GUI suite: "fx-route-noop" makes the next route add
// nothing, "fx-second-route-throws" throws after a composed edit's first
// route. Empty clears.
void setLiveFxFault(const QString& fault);
#endif

}  // namespace Live
}  // namespace GroundzeroAutomation
