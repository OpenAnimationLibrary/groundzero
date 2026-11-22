#pragma once

// The checks and native steps of the detached FX tools that the live FX domain
// runs too (W4 live FX contract, D-LF-3 and D-LF-7), so a live edit refuses
// and changes exactly what fx.parameter.*, fx.connect, fx.terminal.set and
// fx.delete refuse and change. None reads a Document: a refusal that names an
// effect takes its handle from the caller.

#include "automation_fx_parameter_kinds.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <functional>
#include <vector>

class FxDag;
class TDoubleParam;
class TFx;
class TFxPort;
class TParam;
class TXsheet;
class TXshColumn;

namespace GroundzeroAutomation {

struct AutomationFxChannel;

// UNSUPPORTED_FX when the effect (a generator's own effect for a column
// wrapper) is outside the admitted profile.
void automationRequireProfileFx(TFx* fx);
// locked when fx is a column effect whose column or column stage object in
// sheet is locked; INVALID_GRAPH when either is missing.
void automationRequireColumnUnlocked(TXsheet* sheet, TFx* fx);
// The nodes sharing fx's parameters, fx first, in ring order.
std::vector<TFx*> automationLinkedNodes(TFx* fx);
// automationRequireColumnUnlocked for every member of fx's linked group.
void automationRequireLinkedUnlocked(TXsheet* sheet, TFx* fx);
// locked (reason curve_locked, with fx_id, parameter and channel) when a curve
// of param is locked in the editor.
void automationRequireUnlockedCurve(TFx* fx, TParam* param, const QString& name,
                                    const QString& fxId);

// A public parameter of an admitted effect that the profile can edit; throws
// UNSUPPORTED_FX, UNKNOWN_PARAMETER or UNSUPPORTED_PARAMETER.
TParam* automationEditableParameter(TFx* fx, const QString& name);
// The admitted JSON schema of the parameter's value.
QJsonObject automationParameterValueSchema(TFx* fx, TParam* param,
                                           const QString& name);
// INVALID_PARAMS or OUT_OF_RANGE when value leaves schema.
// edit comes from automationFxEdit (automation_fx_profile.h).
void automationValidateParameterValue(const AutomationFxEdit& edit,
                                      const QJsonValue& value,
                                      const QJsonObject& schema);
// NOT_ANIMATABLE for a key on a constant parameter, ANIMATED_PARAMETER for a
// default on a keyed one.
void automationValidateParameterKind(TParam* param, bool key);
// Applies the edit to a clone of the effect and validates the clone's profile,
// so key limits and cross-parameter constraints refuse before any change.
void automationValidateEditedProfile(TFx* fx, const QString& name,
                                     const QJsonValue& value, int frame,
                                     bool key);
bool automationParameterUnchanged(TParam* param, const QJsonValue& value,
                                  const AutomationFxEdit& edit);
// The native step: a default, or a key with step 1 on every channel, linear
// unless the parameter keeps constant keys (seeds and holds).
void automationApplyParameter(TParam* param, const QJsonValue& value,
                              const AutomationFxEdit& edit);
// NATIVE_FAILURE when the parameter does not read back the requested value.
void automationVerifyParameterEdit(TParam* param, const QJsonValue& value,
                                   const AutomationFxEdit& edit);
// What fx.parameter.set returns for the parameter at frame.
QJsonObject automationDescribeParameter(TFx* fx, TParam* param,
                                        const QString& name, double frame);

// The named input port of an effect the profile admits; UNKNOWN_PORT names a
// dynamic port group the name falls in.
TFxPort* automationEditablePort(TFx* fx, const QString& name);
// INVALID_CONNECTION, PORT_TYPE_MISMATCH or GRAPH_CYCLE for source on port of
// destination; a null source always passes.
void automationValidateConnection(FxDag* graph, TFx* destination, TFxPort* port,
                                  TFx* source);
// Whether target is upstream of fx, Xsheet terminal links included.
bool automationFxDependsOn(TFx* fx, TFx* target, FxDag* graph);
void automationRequireTerminalEditable(TFx* fx);
// fx.delete's refusals: LAST_OUTPUT, the profile, locked columns, and
// has_dependents for a generator column with stage children.
void automationRequireFxDeletable(TXsheet* sheet, TFx* fx);
// Where fx.create puts a generator's column: the first slot after the last
// used column that holds no column object, so an empty column a caller made
// keeps its place (BUGS W6E-9). The live fx.create uses it too (W6L-1).
int automationGeneratorColumnIndex(TXsheet& sheet);

// The animation write checks of one effect channel (W3 K1) without a
// document, for the live key tools (W4 live sheet S7b); refusals name effects
// with `name`. automationRequireFxChannelWritable and
// automationValidateFxChannelEdit (automation_fx.h) are these with the
// document's handles.
using AutomationFxChannelNames = std::function<QString(TFx*)>;
// UNSUPPORTED_FX, UNKNOWN_PARAMETER or UNSUPPORTED_PARAMETER for the
// parameter, UNSUPPORTED_PARAMETER for a color's detached alpha, locked when
// a column of any linked member in sheet is locked, and locked (reason
// curve_locked) for a locked curve.
void automationRequireEffectChannelWritable(
    TXsheet* sheet, const AutomationFxChannel& channel,
    const AutomationFxChannelNames& name);
// Runs edit on the channel's curve in a detached clone of the effect and
// validates the clone's profile (OUT_OF_RANGE, PARAMETER_CONSTRAINT,
// UNSUPPORTED_PARAMETER with fx_id) before anything changes.
void automationValidateEffectChannelEdit(
    const AutomationFxChannel& channel, const AutomationFxChannelNames& name,
    const std::function<void(TDoubleParam&)>& edit);

// The handles a description names effects and columns by.
struct AutomationFxNames final {
  std::function<QString(TFx*)> fx;
  std::function<QString(TXshColumn*)> column;
};
// fx.graph's description of an effect (not of a macro's members) in graph.
QJsonObject automationDescribeFx(TFx* fx, FxDag* graph,
                                 const AutomationFxNames& names);

}  // namespace GroundzeroAutomation
