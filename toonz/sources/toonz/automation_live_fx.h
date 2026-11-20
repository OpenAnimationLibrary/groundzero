#pragma once

// The live FX domain (W4 live FX contract, slices LF1 to LF4): the
// live.fx.* tools, each the detached fx.* tool of the same name run in the
// open editor as one undo step. Every refusal is the detached handler's,
// checked before the core's commit; the native change is the editor's own
// TFxCommand route, or for parameters and the output choice a live undo.

#include "automation.h"

#include <QJsonObject>
#include <QString>

#include <set>

class TFx;
class TXsheet;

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
// The first member of the FX's linked group in sheet order, which names the
// group (`linked_group_id`); null when the FX is not linked.
TFx* fxLinkedGroupFirst(SceneState& state, TFx* fx);

// The pieces of the live FX tools that the live key tools reuse on an effect
// channel (W4 live sheet S7b, D-LS-22), so both refuse and report alike.
//
// gui_busy with the FX reasons that hold (R-O3, D-LF-16): fx_schematic_drag,
// fx_settings_drag, function_editor_drag.
void requireFxNotBusy();
// The effect params[field] names, still in the root graph; target_deleted
// otherwise (R-S4).
TFx* liveGraphFx(SceneState& state, const QJsonObject& params,
                 const char* field);
// The effects of sheet's graph: internal, output, the Xsheet node and every
// column's effect.
std::set<TFx*> liveGraphMembers(TXsheet* sheet);
// UNSUPPORTED_FX when a member of fx's linked group is outside the root
// graph or the profile (D-LF-8).
void requireLinkedRingInGraph(SceneState& state, TFx* fx);
// fx_id, affected_fx_ids (every member of fx's linked group in creation
// order, or fx) and linked_group_id, as live handles (D-LF-8).
void addLiveFxAffected(SceneState& state, TFx* fx, QJsonObject& result);
// A graph_delta cut to its first entries within budget bytes, with
// truncated (D-LF-12, R-T3).
QJsonObject truncatedGraphDelta(const QJsonObject& delta, int budget);

#ifdef BUILD_UI_PORT_TESTS
// Test hooks of the GUI suite: "fx-route-noop" makes the next route add
// nothing, "fx-second-route-throws" throws after a composed edit's first
// route. Empty clears.
void setLiveFxFault(const QString& fault);
#endif

}  // namespace Live
}  // namespace GroundzeroAutomation
