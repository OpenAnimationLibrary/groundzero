#pragma once

// The planners and appliers of scene.settings and scene.output.set, shared by
// the detached tools and their live twins (W4 live sheet contract, slice S4).
// A plan reads and checks the input and changes nothing; the apply writes
// exactly what the plan says, with the native setters.

#include "automation.h"

#include "tpixel.h"

#include <QJsonArray>
#include <QJsonObject>

class TOutputProperties;
class TStageObject;
class ToonzScene;

namespace GroundzeroAutomation {
namespace SceneShared {

// The output camera's size and resolution and the scene frame rate.
struct SceneSettings final {
  int width = 0, height = 0;
  double widthIn = 0, heightIn = 0, fps = 0;
};

// scene.settings on one scene: what it reads now and what it would write.
struct SettingsChange final {
  SceneSettings current, next;
  // The object of the output camera the change writes.
  TStageObject* camera   = nullptr;
  bool cameraChanged     = false;
  bool backgroundChanged = false;
  bool changed() const { return cameraChanged || backgroundChanged; }
};

// Reads and bounds the input against the scene (invalid_params,
// resource_limit); changes nothing.
SettingsChange planSceneSettings(ToonzScene& scene, const QJsonObject& params);
// timing_conflict when the frame rate changes while sound clips exist.
void requireSettingsTiming(ToonzScene& scene, const SettingsChange& change);
// Writes the planned camera size, resolution and frame rates, then the
// background when params name one.
void applySceneSettings(ToonzScene& scene, const SettingsChange& change,
                        const QJsonObject& params);

// One stored output block (the output or the preview properties).
struct OutputBlock final {
  int first = 0, last = -1, step = 1, shrink = 1, bpp = 32, aspect = 0;
  double ratio = 0;
  TPixel32 color;
  bool operator==(const OutputBlock& other) const;
};
OutputBlock readOutputBlock(TOutputProperties& output);
void writeOutputBlock(TOutputProperties& output, const OutputBlock& block);

// scene.output.set on one scene: both blocks and both flags, before and
// after, and the names of what changes.
struct OutputChange final {
  OutputBlock outputBefore, outputAfter, previewBefore, previewAfter;
  bool syncBefore = false, syncAfter = false;
  bool filtersBefore = false, filtersAfter = false;
  QJsonArray changed;
};

// Reads and checks the input (invalid_params); changes nothing.
OutputChange planOutput(ToonzScene& scene, const QJsonObject& params);
void applyOutput(ToonzScene& scene, const OutputChange& change);
// The scene.output.set result for the scene as it is now.
QJsonObject describeOutput(ToonzScene& scene, const QJsonArray& changed);

}  // namespace SceneShared
}  // namespace GroundzeroAutomation
