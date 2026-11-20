#pragma once

#include "automation_fx.h"

#include <QJsonObject>

class TDoubleParam;
class TFx;

namespace GroundzeroAutomation {

struct Document;

// True when an animation request names an effect or a column instead of a
// stage object.
bool isAnimationExternalRequest(const QJsonObject& params);

// The animation.channels result for fx_id (every numeric parameter component
// of the effect) or column_id (the time remap curve of a level column).
//
// Throws:
//   Error: invalid_params when several of object_id, fx_id and column_id are
//   given, invalid_handle for an unknown handle, unsupported_target for a
//   macro or a column that is not a level column.
QJsonObject describeAnimationExternalChannels(Document& document,
                                              const QJsonObject& params);

// The animation.keys result for a channel the descriptors above publish.
QJsonObject inspectAnimationExternalKeys(Document& document,
                                         const QJsonObject& params);

// The effect channel that fx_id and channel name, checked against unit, for
// the animation write tools.
//
// Throws:
//   Error: invalid_params with layer_id, invalid_handle or STALE_ENTITY for
//   the handle, unsupported_target for a macro, unsupported_channel for a
//   name the effect does not publish, invalid_unit for another unit.
AutomationFxChannel automationFxChannel(Document& document,
                                        const QJsonObject& params);

// automationFxChannel for an effect the caller has resolved (the live key
// tools resolve fx_id in the editor's root graph).
//
// Throws:
//   Error: invalid_params with layer_id, unsupported_target for a macro,
//   unsupported_channel for a name the effect does not publish, invalid_unit
//   for another unit.
AutomationFxChannel automationEffectChannel(TFx* fx, const QJsonObject& params);

// The animation.keys record of a resolved effect channel, as
// inspectAnimationExternalKeys gives it: params' fx_id, channel, unit, value
// space, lock, cycle and keys.
QJsonObject automationEffectKeys(const AutomationFxChannel& channel,
                                 const QJsonObject& params);

// The animation.sample result for a channel the descriptors above publish.
// Curves with expression, file or other content outside the profile are
// refused with unsupported_interpolation.
QJsonObject sampleAnimationExternal(Document& document,
                                    const QJsonObject& params);

}  // namespace GroundzeroAutomation
