#pragma once

#include "automation_fx.h"

#include <QJsonObject>

class TDoubleParam;
class TFx;

namespace GroundzeroAutomation {

class Context;
struct Document;
enum class AnimationKeyTool;

// Refuses a stage channel no tool exposes by name: focus_z and aperture act
// only through Multiplane Depth, which the worker does not expose (D-AC-3).
//
// Throws:
//   Error: unsupported_channel with details.reason
//   multiplane_depth_not_exposed for focus_z and aperture, on every object
//   kind.
void requireExposedStageChannel(const QString& channel);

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

// True when column_id names a mesh column: the request addresses its Plastic
// channels (contract w6-deformers PA-8) instead of a time remap curve.
bool isAnimationPlasticRequest(Document& document, const QJsonObject& params);

// A key tool on one Plastic channel of a mesh column: vertex_angle,
// vertex_distance (inch: the native fxLength value over Stage::inch) or
// vertex_so of the vertex plastic_vertex names, or plastic_skeleton_id
// (constant keys naming attached skeletons). The edit is planned and checked
// on a copy in the caller's unit, then written in native units.
//
// Returns:
//   The animation.keys record of the channel after the edit, with each
//   tool's own fields.
// Throws:
//   Error: the key tools' refusals, invalid_params for a vertex channel
//   without plastic_vertex, unsupported_channel for an unknown vertex or
//   channel, invalid_argument for a skeleton id no skeleton has or a key
//   that is not constant, locked for a locked column; all before a change.
QJsonObject editAnimationPlasticKeys(Context& context, Document& document,
                                     const QJsonObject& params,
                                     AnimationKeyTool tool);

}  // namespace GroundzeroAutomation
