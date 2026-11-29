#include "automation_live_sheet.h"

#include "automation_live_core.h"
#include "automation_live_history.h"
#include "automation_live_sheet_undo.h"
#include "automation_scene_settings.h"

#include "toutputproperties.h"
#include "toonz/sceneproperties.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"

#include <functional>
#include <memory>

// Live scene and output settings: slice S4 of the W4 live sheet contract (gap
// item 9). Each tool plans with the detached tool's planner on the live scene
// (the same checks and errors as scene.settings and scene.output.set),
// applies the plan with the same native setters and adds one
// LiveScenePropertiesUndo (shape (a) of R-U2): the editor's settings windows
// write these fields with no undo (D-LS-7). Equality with the detached tool
// holds by construction; the three-way case compares it with the setters the
// settings windows call.

namespace GroundzeroAutomation {
namespace Live {
namespace {

using SceneShared::OutputBlock;
using SceneShared::OutputChange;
using SceneShared::SettingsChange;

// The fields one edit writes; undo and redo restore only these.
enum PropertyField : unsigned {
  CameraField     = 1u << 0,  // the output camera's TCamera
  FrameRateField  = 1u << 1,  // output and preview frame rate
  BackgroundField = 1u << 2,
  OutputField     = 1u << 3,  // output block: range, step, shrink, bpp, aspect
  PreviewField    = 1u << 4,  // preview block, as above
  SyncField       = 1u << 5,  // preview color settings synced
  FiltersField    = 1u << 6,  // column color filters on render
};

// The scene settings window's notifications (scenesettingspopup.cpp).
constexpr unsigned SettingsSignals =
    SceneChanged | SceneDirty | FrameCount | XsheetChanged;

// Exactly the written scene properties before and after one edit; the editor
// has no undo for them (D-LS-7). Restores with the setters the scene, output
// and camera settings windows call.
class LiveScenePropertiesUndo final : public SheetUndo {
public:
  LiveScenePropertiesUndo(ToonzScene* scene, TXsheet* sheet,
                          TStageObject* camera, unsigned fields)
      : SheetUndo("settings", "Scene settings", scene, sheet, SettingsSignals)
      , m_scene(scene)
      , m_camera(camera)
      , m_fields(fields)
      , m_before(read()) {}

  void captureAfter() { m_after = read(); }
  void undo() const override {
    write(m_before);
    notify();
  }
  void redo() const override {
    write(m_after);
    notify();
  }

private:
  struct Image final {
    // The whole camera: a new resolution also clears its interest rect.
    TCamera camera;
    double outputFps = 0, previewFps = 0;
    TPixel32 background;
    OutputBlock output, preview;
    bool sync = false, filters = false;
  };

  Image read() const {
    TSceneProperties& properties = *m_scene->getProperties();
    TOutputProperties& output    = *properties.getOutputProperties();
    TOutputProperties& preview   = *properties.getPreviewProperties();
    Image image;
    if (m_camera) image.camera = *m_camera->getCamera();
    image.outputFps  = output.getFrameRate();
    image.previewFps = preview.getFrameRate();
    image.background = properties.getBgColor();
    image.output     = SceneShared::readOutputBlock(output);
    image.preview    = SceneShared::readOutputBlock(preview);
    image.sync       = preview.isColorSettingsSynced();
    image.filters    = properties.isColumnColorFilterOnRenderEnabled();
    return image;
  }

  void write(const Image& image) const {
    TSceneProperties& properties = *m_scene->getProperties();
    TOutputProperties& output    = *properties.getOutputProperties();
    TOutputProperties& preview   = *properties.getPreviewProperties();
    if (m_fields & CameraField) *m_camera->getCamera() = image.camera;
    if (m_fields & FrameRateField) {
      output.setFrameRate(image.outputFps);
      preview.setFrameRate(image.previewFps);
    }
    if (m_fields & BackgroundField) properties.setBgColor(image.background);
    if (m_fields & OutputField)
      SceneShared::writeOutputBlock(output, image.output);
    if (m_fields & PreviewField)
      SceneShared::writeOutputBlock(preview, image.preview);
    if (m_fields & SyncField) preview.syncColorSettings(image.sync);
    if (m_fields & FiltersField)
      properties.enableColumnColorFilterOnRender(image.filters);
  }

  ToonzScene* m_scene;
  TStageObjectP m_camera;
  unsigned m_fields;
  Image m_before, m_after;
};

QJsonObject without(QJsonObject object, const QStringList& keys) {
  for (const QString& key : keys) object.remove(key);
  return object;
}

// R-C3: scene.settings changes only the output camera (size, resolution and
// the interest rect a new resolution clears; the curves' display units
// follow its dpi), the frame rates and the background.
QJsonObject outsideSettings(QJsonObject snapshot, const QString& camera) {
  snapshot["scene"] =
      without(snapshot.value("scene").toObject(), {"dirty", "fps", "camera"});
  QJsonArray objects;
  for (const QJsonValue& value : snapshot.value("stage_objects").toArray()) {
    QJsonObject object = value.toObject();
    if (object.value("object_id").toString() == camera)
      object = without(object, {"camera", "interest_rect"});
    // A length curve's display unit follows the output camera's dpi.
    QJsonArray curves;
    for (const QJsonValue& curve : object.value("curves").toArray())
      curves.append(without(curve.toObject(), {"display_unit"}));
    object["curves"] = curves;
    objects.append(object);
  }
  snapshot["stage_objects"] = objects;
  QJsonObject properties    = snapshot.value("scene_properties").toObject();
  for (const char* block : {"output", "preview"})
    properties[block] =
        without(properties.value(block).toObject(), {"frame_rate"});
  snapshot["scene_properties"] = without(properties, {"background_color"});
  return snapshot;
}

// R-C3: scene.output.set changes only the two stored blocks (not their
// frame rate) and the two flags.
QJsonObject outsideOutput(QJsonObject snapshot) {
  snapshot["scene"] = without(snapshot.value("scene").toObject(), {"dirty"});
  QJsonObject properties = snapshot.value("scene_properties").toObject();
  for (const char* block : {"output", "preview"})
    properties[block] =
        without(properties.value(block).toObject(),
                {"range", "step", "shrink", "bpp", "aspect_export"});
  snapshot["scene_properties"] =
      without(properties, {"sync_color_settings", "column_filters_on_render"});
  return snapshot;
}

TStageObject* outputCamera(SceneState& state) {
  TStageObjectTree* tree = rootSheet(state)->getStageObjectTree();
  return tree->getStageObject(tree->getCurrentCameraId(), false);
}

// The detached scene.settings result's domain fields, with the camera's live
// handle (R-T3). Its column, level and object lists are read with
// live.inspect: they do not fit a 4096-byte receipt.
QJsonObject settingsFields(SceneState& state) {
  ToonzScene* scene     = sceneOf(state);
  TStageObject* object  = outputCamera(state);
  const TCamera* camera = object->getCamera();
  return {{"name", QString::fromStdWString(scene->getSceneName())},
          {"frame_rate",
           scene->getProperties()->getOutputProperties()->getFrameRate()},
          {"frame_count", scene->getFrameCount()},
          {"frame_origin", 0},
          {"camera", QJsonObject{{"object_id", objectHandle(state, object)},
                                 {"width_px", camera->getRes().lx},
                                 {"height_px", camera->getRes().ly},
                                 {"width_in", camera->getSize().lx},
                                 {"height_in", camera->getSize().ly}}}};
}

unsigned settingsFieldsWritten(const SettingsChange& change) {
  unsigned fields = 0;
  if (change.next.width != change.current.width ||
      change.next.height != change.current.height ||
      change.next.widthIn != change.current.widthIn ||
      change.next.heightIn != change.current.heightIn)
    fields |= CameraField;
  if (change.next.fps != change.current.fps) fields |= FrameRateField;
  if (change.backgroundChanged) fields |= BackgroundField;
  return fields;
}

// Notify (R-C4), then verify (R-C3): the planner now finds nothing to change,
// and nothing outside the declared scope moved.
void finish(SceneState& state, ScopeCheck& check,
            const std::function<bool()>& reachedPlan,
            const std::function<QJsonObject(QJsonObject)>& outside) {
  // The settings windows' order: the scene first, then the sheet.
  notifySheet(sceneOf(state), rootSheet(state), SceneChanged | SceneDirty);
  notifySheet(sceneOf(state), rootSheet(state), FrameCount | XsheetChanged);
  if (!reachedPlan())
    throw Error("native_error",
                "The live settings edit did not reach the planned state.");
  check.verify(outside);
}

SheetOutcome applySettings(SceneState& state, const QJsonObject& params) {
  ToonzScene& scene           = *sceneOf(state);
  const SettingsChange change = SceneShared::planSceneSettings(scene, params);
  const auto describe         = [](SceneState& current) {
    return settingsFields(current);
  };
  if (!change.changed()) return {unchangedHistory(state), describe};
  // The detached tool's order: lock, then timing. The timing check refuses a
  // frame rate change while sound clips exist (AM-LC-2-2: sound is present
  // data), so no sound source's rate changes.
  if (change.cameraChanged && change.camera->isLocked())
    throw Error("locked", "Unlock the target before modifying it.");
  SceneShared::requireSettingsTiming(scene, change);
  const QString camera = objectHandle(state, change.camera);
  // The scene record, the properties and the output camera's own record in
  // part; a camera change also moves the display unit of every length
  // curve, which follows the camera's dpi.
  EditScope declared;
  declared.partSections                 = {"scene", "scene_properties"};
  declared.partMembers["stage_objects"] = {camera};
  if (change.cameraChanged)
    declared.markedParts["stage_objects"] = "display_unit";
  ScopeCheck check(state, declared);
  auto undo                = std::make_unique<LiveScenePropertiesUndo>(
      &scene, rootSheet(state), change.camera, settingsFieldsWritten(change));
  const QJsonObject history = commitUndo(
      state,
      {"settings", params.value("operation_id").toString(), "Scene settings"},
      [&]() {
        changeOrRestore(state, *undo, [&]() {
          SceneShared::applySceneSettings(scene, change, params);
          undo->captureAfter();
        });
        return std::unique_ptr<LiveUndo>(std::move(undo));
      });
  finish(
      state, check,
      [&]() {
        return !SceneShared::planSceneSettings(scene, params).changed();
      },
      [&](QJsonObject snapshot) {
        return outsideSettings(std::move(snapshot), camera);
      });
  return {history, describe};
}

unsigned outputFieldsWritten(const OutputChange& change) {
  unsigned fields = 0;
  if (change.changed.contains("output")) fields |= OutputField;
  if (change.changed.contains("preview")) fields |= PreviewField;
  if (change.changed.contains("sync_color_settings")) fields |= SyncField;
  if (change.changed.contains("column_filters_on_render"))
    fields |= FiltersField;
  return fields;
}

SheetOutcome applyOutput(SceneState& state, const QJsonObject& params) {
  ToonzScene& scene         = *sceneOf(state);
  const OutputChange change = SceneShared::planOutput(scene, params);
  const QJsonArray changed  = change.changed;
  const auto describe       = [changed](SceneState& current) {
    return SceneShared::describeOutput(*sceneOf(current), changed);
  };
  if (changed.isEmpty()) return {unchangedHistory(state), describe};
  EditScope declared;
  declared.partSections = {"scene", "scene_properties"};
  ScopeCheck check(state, declared);
  auto undo = std::make_unique<LiveScenePropertiesUndo>(
      &scene, rootSheet(state), nullptr, outputFieldsWritten(change));
  const QJsonObject history = commitUndo(
      state,
      {"settings", params.value("operation_id").toString(), "Output settings"},
      [&]() {
        changeOrRestore(state, *undo, [&]() {
          SceneShared::applyOutput(scene, change);
          undo->captureAfter();
        });
        return std::unique_ptr<LiveUndo>(std::move(undo));
      });
  finish(
      state, check,
      [&]() {
        return SceneShared::planOutput(scene, params).changed.isEmpty();
      },
      outsideOutput);
  return {history, describe};
}

SheetTool settingsTool(const QString& mirrors, const QString& description,
                       SheetApply apply) {
  SheetTool tool;
  tool.mirrors     = mirrors;
  tool.description = description;
  tool.busyReasons =
      QStringList{"sub_xsheet_open", "scene_settings_open",
                  "output_settings_open", "camera_settings_open"};
  tool.apply = std::move(apply);
  return tool;
}

}  // namespace

QList<SheetTool> settingsTools() {
  return {
      settingsTool(
          "scene.settings",
          "Set the open scene's frame rate (output and preview), the output "
          "camera's pixels and physical inches, and the background color as "
          "one undo step. An open scene, output or camera settings window "
          "makes it gui_busy.",
          applySettings),
      settingsTool(
          "scene.output.set",
          "Set the open scene's stored output or preview settings named in "
          "apply_to (range, step, shrink, bpp, aspect export) and the two "
          "render flags as one undo step. An open scene, output or camera "
          "settings window makes it gui_busy.",
          applyOutput)};
}

}  // namespace Live
}  // namespace GroundzeroAutomation
