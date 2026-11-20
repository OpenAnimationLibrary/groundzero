#include "automation_live_sheet.h"

#include "automation_animation_keys.h"
#include "automation_live_core.h"
#include "automation_live_history.h"
#include "automation_live_sheet_undo.h"

#include "tapp.h"
#include "tdoubleparam.h"
#include "toonz/doubleparamcmd.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"

#include <QApplication>
#include <QJsonDocument>
#include <QMouseEvent>
#include <QPointer>
#include <QWidget>

#include <memory>

// Live animation curves: slice S7 of the W4 live sheet contract (gap item
// 11). Five key tools plan with the detached key service
// (automation_animation_keys.h) on the live root sheet, apply it with the same
// native calls and add one LiveCurveUndo holding the curve's exact before and
// after images (shape (a) of R-U2), so equality with the detached tool holds
// by construction. live.animation.set_cycle runs the editor's own
// KeyframeSetter::enableCycle inside one core block (shape (b)), whose
// EnableCycleUndo is the entry's native undo.
//
// Targets are stage base channels (x, y, z, rotation, scale_x, scale_y,
// scale) of objects on the root sheet. live.inspect issues no offset layer
// handles and the snapshot does not cover motion paths (R-S3), so layer_id,
// weight and path_position are refused.
//
// SEAM S7b (marked below): fx_id + channel targets (D-LS-22) resolve in
// liveTarget() through the W3 K1 curve target once that branch is on the base.
// SEAM notifyObjectChanged: the contract names objectChanged(false) and the
// dirty flag; at this base the only R-X3-clean notifications are the sheet's
// (xsheetChanged and the dirty flag, the set the Xsheet's own key commands
// send in keyframeselection.cpp). The core's notifyObjectChanged(scene)
// (mcp/w4-core 853ccae19) joins them where marked.

namespace GroundzeroAutomation {
namespace Live {
namespace {

constexpr int MaxKeysPerCall    = 512;
constexpr int MaxKeysPerCurve   = 1024;
constexpr int MaxInspectedKeys  = 4096;
constexpr int ResultListBytes   = 1536;
constexpr unsigned CurveSignals = XsheetChanged | SceneDirty;
const QString Domain            = "curves";

// ------------------------------------------------- function_editor_drag

// A press on a function spreadsheet panel until its release. The function
// sheet's drag tools keep KeyframeSetters open on the curves they drag, with
// no undo block and no public state, so the core's native_history does not
// see them; an application event filter does.
class FunctionSheetPresses final : public QObject {
public:
  bool held() const { return m_pressed && m_pressed->isVisible(); }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    const QEvent::Type type = event->type();
    if (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonRelease)
      return false;
    auto* widget = qobject_cast<QWidget*>(watched);
    if (!widget || !inFunctionSheet(widget)) return false;
    if (type == QEvent::MouseButtonPress)
      m_pressed = widget;
    else if (static_cast<QMouseEvent*>(event)->buttons() == Qt::NoButton)
      m_pressed = nullptr;
    return false;
  }

private:
  static bool inFunctionSheet(const QWidget* widget) {
    if (!widget->inherits("Spreadsheet::GenericPanel")) return false;
    for (const QWidget* parent = widget; parent;
         parent                = parent->parentWidget())
      if (parent->inherits("FunctionSheet")) return true;
    return false;
  }
  QPointer<QWidget> m_pressed;
};

FunctionSheetPresses* functionSheetPresses = nullptr;

void installFunctionSheetPresses() {
  auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
  if (!app || functionSheetPresses) return;
  functionSheetPresses = new FunctionSheetPresses();
  functionSheetPresses->setParent(app);
  app->installEventFilter(functionSheetPresses);
}

Q_COREAPP_STARTUP_FUNCTION(installFunctionSheetPresses)

// R-O3: the reason this slice adds to the sheet's (the base maps the function
// panel's drags, which hold an open undo block, to the core's native_history).
void requireNoFunctionSheetDrag() {
  if (functionSheetPresses && functionSheetPresses->held())
    throw Error("gui_busy",
                "The person is editing what this tool changes. Reinspect "
                "after the gesture or the settings window closes.",
                {{"reasons", QJsonArray{"function_editor_drag"}}});
}

// ------------------------------------------------------------- targets

// The object a handle names, on the live root sheet.
TStageObject* liveObject(SceneState& state, const QString& id) {
  TStageObject* object    = resolveObject(state, id);
  TStageObjectTree* stage = rootSheet(state)->getStageObjectTree();
  for (int index = 0; index < stage->getStageObjectCount(); ++index)
    if (stage->getStageObject(index) == object) return object;
  throw Error("target_deleted",
              "The object left the root sheet; inspect the current scene.");
}

AnimationKeyTarget liveTarget(SceneState& state, const QJsonObject& params) {
  // SEAM S7b: an fx_id + channel request resolves here through the K1
  // generalized curve target, with the detached FX checks.
  TStageObject* object = liveObject(state, requiredString(params, "object_id"));
  const AnimationChannel channel = readAnimationChannel(params);
  if (params.contains("layer_id"))
    throw Error("unsupported_target",
                "live.inspect issues no offset layer handles; edit offset "
                "layer curves with the detached animation tools.",
                {{"reason", "offset_layer"}});
  const AnimationKeyTarget target = animationBaseTarget(object, channel);
  if (channel.native == TStageObject::T_Path)
    throw Error("unsupported_target",
                "Motion paths are outside the live snapshot; edit "
                "path_position with animation.set_keys.",
                {{"reason", "path_position"}});
  return target;
}

// The detached lock check (requireEditable) on the live root sheet.
void requireLiveEditable(SceneState& state, TStageObject& object) {
  bool locked = object.isLocked();
  if (object.getId().isColumn()) {
    TXshColumn* column = rootSheet(state)->getColumn(object.getId().getIndex());
    locked             = locked || (column && column->isLocked());
  }
  if (locked) throw Error("locked", "Unlock the target before modifying it.");
}

// A curve shared by two channels is refused: one image would change both.
void requireUniqueOwner(SceneState& state, TDoubleParam* curve) {
  TStageObjectTree* stage = rootSheet(state)->getStageObjectTree();
  int owners              = 0;
  for (int index = 0; index < stage->getStageObjectCount(); ++index)
    for (int channel = 0; channel < TStageObject::T_ChannelCount; ++channel)
      if (stage->getStageObject(index)->getParam(
              TStageObject::Channel(channel)) == curve)
        ++owners;
  if (owners != 1)
    throw Error("unsupported_target",
                "The curve is shared by several channels.",
                {{"reason", "shared_curve"}});
}

// --------------------------------------------------------- verification

bool sameKey(const TDoubleKeyframe& left, const TDoubleKeyframe& right) {
  return left.m_type == right.m_type && left.m_prevType == right.m_prevType &&
         left.m_frame == right.m_frame && left.m_value == right.m_value &&
         left.m_isKeyframe == right.m_isKeyframe &&
         left.m_step == right.m_step && left.m_speedIn == right.m_speedIn &&
         left.m_speedOut == right.m_speedOut &&
         left.m_linkedHandles == right.m_linkedHandles;
}

bool sameCurve(const TDoubleParam& left, const TDoubleParam& right) {
  if (left.getKeyframeCount() != right.getKeyframeCount() ||
      left.isCycleEnabled() != right.isCycleEnabled() ||
      left.getDefaultValue() != right.getDefaultValue())
    return false;
  for (int index = 0; index < left.getKeyframeCount(); ++index)
    if (!sameKey(left.getKeyframe(index), right.getKeyframe(index)))
      return false;
  return true;
}

// The curve the detached planner says the edit gives.
TDoubleParamP prospective(const AnimationKeyPlan& plan) {
  TDoubleParamP copy(new TDoubleParam(*plan.target.curve));
  AnimationKeyPlan onCopy = plan;
  onCopy.target.curve     = copy.getPointer();
  applyAnimationKeys(onCopy);
  return copy;
}

int keysIn(const QJsonValue& value) {
  int count = 0;
  if (value.isArray())
    for (const QJsonValue& item : value.toArray()) count += keysIn(item);
  if (!value.isObject()) return count;
  const QJsonObject object = value.toObject();
  for (auto it = object.begin(); it != object.end(); ++it)
    count += it.key() == "keys" && it.value().isArray()
                 ? it.value().toArray().size()
                 : keysIn(it.value());
  return count;
}

// D-LS-18: 1024 keys on the curve after the edit, and the scene still within
// live.inspect's 4096 keys.
void requireRoom(const QJsonObject& before, const TDoubleParam& curve,
                 const TDoubleParam& after) {
  if (after.getKeyframeCount() > MaxKeysPerCurve)
    throw Error("resource_limit",
                "A live curve edit leaves at most 1024 keys on the curve.");
  const int total =
      keysIn(before) - curve.getKeyframeCount() + after.getKeyframeCount();
  if (total > MaxInspectedKeys)
    throw Error("resource_limit",
                "A live curve edit leaves at most 4096 keys in the scene.");
}

// R-C3, the scope half: everything but the target curve and the dirty flag.
QJsonObject outsideScope(QJsonObject snapshot, const QString& object,
                         const QString& channel) {
  QJsonObject scene = snapshot.value("scene").toObject();
  scene.remove("dirty");
  snapshot["scene"] = scene;
  QJsonArray objects;
  for (const QJsonValue& value : snapshot.value("stage_objects").toArray()) {
    QJsonObject record = value.toObject();
    if (record.value("object_id").toString() == object) {
      QJsonArray curves;
      for (const QJsonValue& curve : record.value("curves").toArray())
        if (curve.toObject().value("channel").toString() != channel)
          curves.append(curve);
      record["curves"]   = curves;
      QJsonObject preset = record.value("channel_defaults").toObject();
      preset.remove(channel);
      if (record.contains("channel_defaults"))
        record["channel_defaults"] = preset;
    }
    objects.append(record);
  }
  snapshot["stage_objects"] = objects;
  return snapshot;
}

void requirePlanned(bool holds) {
  if (!holds)
    throw Error("native_error",
                "The live curve edit left the curve other than planned.");
}

// --------------------------------------------------------------- result

int compactSize(const QJsonValue& value) {
  return int(
      QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact).size());
}

// R-T3: a list the receipt cannot hold whole is cut to its first records;
// <field>_complete says whether it is whole and live.inspect reads the rest.
void capList(QJsonObject& result, const QString& field, int bytes) {
  if (!result.contains(field)) return;
  const QJsonArray whole = result.value(field).toArray();
  QJsonArray kept;
  int used = 0;
  for (const QJsonValue& item : whole) {
    used += compactSize(item);
    if (used > bytes) break;
    kept.append(item);
  }
  result[field]               = kept;
  result[field + "_complete"] = kept.size() == whole.size();
}

QJsonObject describe(SceneState& state, const AnimationKeyPlan& plan,
                     const QJsonObject& params) {
  QJsonObject result = describeAnimationKeys(
      plan, *sceneOf(state), objectHandle(state, plan.target.object), params);
  result["key_count"] = plan.target.curve->getKeyframeCount();
  capList(result, "keys", ResultListBytes);
  capList(result, "moved_frames", ResultListBytes / 3);
  capList(result, "created_frames", ResultListBytes / 3);
  return result;
}

// ---------------------------------------------------------------- tools

struct CurveCall final {
  AnimationKeyPlan plan;
  QString channel;
};

CurveCall prepare(SceneState& state, const QJsonObject& params,
                  AnimationKeyTool tool) {
  requireNoFunctionSheetDrag();
  const AnimationKeyTarget target = liveTarget(state, params);
  requireLiveEditable(state, *target.object);
  requireUniqueOwner(state, target.curve);
  return {planAnimationKeys(tool, *sceneOf(state), target, params),
          params.value("channel").toString()};
}

CommitLabel label(const QJsonObject& params, const QString& text) {
  return {Domain, params.value("operation_id").toString(), text};
}

SheetOutcome applyKeys(SceneState& state, const QJsonObject& params,
                       AnimationKeyTool tool, const QString& text) {
  const CurveCall call         = prepare(state, params, tool);
  const AnimationKeyPlan& plan = call.plan;
  const auto fields            = [plan, params](SceneState& after) {
    return describe(after, plan, params);
  };
  if (!plan.changed) return {unchangedHistory(state), fields};
  TDoubleParam* curve         = plan.target.curve;
  const QJsonObject before    = snapshotValue(state);
  const TDoubleParamP planned = prospective(plan);
  requireRoom(before, *curve, *planned);
  const QString object = objectHandle(state, plan.target.object);
  TXsheet* sheet       = rootSheet(state);
  auto undo = std::make_unique<LiveCurveUndo>(Domain, text, sceneOf(state),
                                              sheet, CurveSignals);
  undo->addCurve(curve);
  const QJsonObject history = commitUndo(state, label(params, text), [&]() {
    applyAnimationKeys(plan);
    undo->captureAfter();
    return std::unique_ptr<LiveUndo>(std::move(undo));
  });
  requirePlanned(sameCurve(*curve, *planned));
  requireOutsideUnchanged(before, snapshotValue(state), [&](QJsonObject value) {
    return outsideScope(std::move(value), object, call.channel);
  });
  notifySheet(sceneOf(state), sheet, CurveSignals);
  // SEAM notifyObjectChanged: Live::notifyObjectChanged(sceneOf(state)) here
  // and in LiveCurveUndo's notify.
  return {history, fields};
}

// Shape (b): the editor's cycle toggle as the function sheet runs it, with
// the scene handle the editor passes; EnableCycleUndo notifies sceneChanged
// and sets the dirty flag on do, undo and redo.
SheetOutcome applyCycle(SceneState& state, const QJsonObject& params) {
  const CurveCall call = prepare(state, params, AnimationKeyTool::SetCycle);
  const AnimationKeyPlan& plan = call.plan;
  const auto fields            = [plan, params](SceneState& after) {
    return describe(after, plan, params);
  };
  if (!plan.changed) return {unchangedHistory(state), fields};
  TDoubleParam* curve       = plan.target.curve;
  const QJsonObject before  = snapshotValue(state);
  const QString object      = objectHandle(state, plan.target.object);
  const QJsonObject history = commitBlock(state, label(params, "Cycle"), [&]() {
    KeyframeSetter::enableCycle(curve, plan.cycle,
                                TApp::instance()->getCurrentScene());
  });
  requirePlanned(curve->isCycleEnabled() == plan.cycle);
  requireOutsideUnchanged(before, snapshotValue(state), [&](QJsonObject value) {
    return outsideScope(std::move(value), object, call.channel);
  });
  return {history, fields};
}

SheetTool curveTool(const QString& mirrors, const QString& description,
                    const QString& list, SheetApply apply) {
  SheetTool tool;
  tool.mirrors     = mirrors;
  tool.description = description;
  if (!list.isEmpty())
    tool.narrowing = {{{list}, "maxItems", double(MaxKeysPerCall)}};
  tool.busyReasons = QStringList{"sub_xsheet_open", "xsheet_drag",
                                 "function_editor_drag", "viewer_drag"};
  tool.apply       = std::move(apply);
  return tool;
}

SheetApply keys(AnimationKeyTool tool, const QString& text) {
  return [tool, text](SceneState& state, const QJsonObject& params) {
    return applyKeys(state, params, tool, text);
  };
}

const QString Targets =
    " Stage base channels of root-sheet objects only (no layer_id, weight or "
    "path_position). The result lists the curve's keys up to the receipt "
    "size; keys_complete tells whether live.inspect holds more.";

}  // namespace

QList<SheetTool> curvesTools() {
  return {
      curveTool("animation.set_keys",
                "Replace sparse keys of a stage channel in the open scene as "
                "one undo step, with explicit interpolation, steps and "
                "incoming and outgoing controls; the person's keyframe "
                "preferences play no part." +
                    Targets,
                "keys", keys(AnimationKeyTool::SetKeys, "Set keys")),
      curveTool("animation.delete_keys",
                "Delete existing keys of a stage channel in the open scene as "
                "one undo step, after complete validation." +
                    Targets,
                "frames", keys(AnimationKeyTool::DeleteKeys, "Delete keys")),
      curveTool("animation.move_keys",
                "Shift existing keys of a stage channel by frame_offset and "
                "value_offset in the open scene as one undo step; each keeps "
                "its interpolation, step and handles, and a shift that lands "
                "on or crosses another key is refused." +
                    Targets,
                "frames", keys(AnimationKeyTool::MoveKeys, "Move keys")),
      curveTool("animation.duplicate_keys",
                "Copy existing keys of a stage channel verbatim to "
                "frame_offset frames away with value_offset added, in the "
                "open scene as one undo step." +
                    Targets,
                "frames",
                keys(AnimationKeyTool::DuplicateKeys, "Duplicate keys")),
      curveTool("animation.insert_breakdown",
                "Insert a key inside a segment of a stage channel as the "
                "editor's Set Breakdown Key, in the open scene as one undo "
                "step: favour_percent of the way from the previous key's "
                "value to the next one's, or an explicit value." +
                    Targets,
                QString(),
                keys(AnimationKeyTool::InsertBreakdown, "Insert breakdown")),
      curveTool("animation.set_cycle",
                "Turn the editor's Cycle on or off for a stage base channel "
                "curve in the open scene as one undo step, as the function "
                "sheet's Cycle command does; keys and default value are "
                "unchanged." +
                    Targets,
                QString(), applyCycle)};
}

}  // namespace Live
}  // namespace GroundzeroAutomation
