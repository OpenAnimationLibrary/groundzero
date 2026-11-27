#include "automation_live_limits.h"
#include "automation_live_sheet.h"

#include "automation_animation_keys.h"
#include "automation_animation_targets.h"
#include "automation_fx.h"
#include "automation_fx_journal.h"
#include "automation_fx_parameter.h"
#include "automation_live_core.h"
#include "automation_live_fx.h"
#include "automation_live_history.h"
#include "automation_live_protocol.h"
#include "automation_live_sheet_undo.h"

#include "tapp.h"
#include "tdoubleparam.h"
#include "tparamcontainer.h"
#include "tparamset.h"
#include "toonz/doubleparamcmd.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"

#include <QApplication>
#include <QJsonDocument>
#include <QSet>
#include <QMouseEvent>
#include <QPointer>
#include <QWidget>

#include <functional>
#include <memory>
#include <set>

// Live animation curves: slice S7 of the W4 live sheet contract (gap item
// 11). Five key tools plan with the detached key service
// (automation_animation_keys.h) on the live root sheet, apply it with the same
// native calls and add one LiveCurveUndo holding the curve's exact before and
// after images (shape (a) of R-U2), so equality with the detached tool holds
// by construction. live.animation.set_cycle runs the editor's own
// KeyframeSetter::enableCycle inside one core block (shape (b)), whose
// EnableCycleUndo is the entry's native undo.
//
// Stage targets are base channels (x, y, z, rotation, scale_x, scale_y,
// scale) of objects on the root sheet. live.inspect issues no offset layer
// handles and the snapshot does not cover motion paths (R-S3), so layer_id,
// weight and path_position are refused.
//
// Slice S7b (D-LS-22): the five key tools also take an fx_id + channel target,
// one channel of an effect parameter in the root graph, resolved and checked
// as the detached tools do after W3 K1 (automationEffectChannel,
// automationRequireEffectChannelWritable and the profile check of the edit on
// a copy of the effect). A linked group shares that curve: it is one owner,
// one LiveCurveUndo image restores every member, a locked column of any
// member refuses, and the result names every member (affected_fx_ids), as
// the live FX tools do. set_cycle stays on stage channels (FL-A3).
// Notifications: the sheet's (xsheetChanged and the dirty flag, the set the
// Xsheet's own key commands send in keyframeselection.cpp) and the core's
// objectChanged(false) for a stage channel, fxChanged for an effect channel,
// on the forward edit and on undo and redo. graph_delta is the live FX tools'
// (D-LF-12): null when nothing changed, the graph's diff for an effect channel
// and an empty step for a stage channel.

namespace GroundzeroAutomation {
namespace Live {
namespace {

constexpr int MaxKeysPerCall    = 512;
constexpr int MaxKeysPerCurve   = 1024;
constexpr int ResultListBytes   = 1536;
constexpr unsigned CurveSignals = XsheetChanged | SceneDirty | ObjectChanged;
constexpr unsigned EffectSignals = XsheetChanged | SceneDirty | FxChanged;
// What a receipt may spend on graph_delta beside the tool's own fields: the
// sheet's common fields (history, fingerprints) and the service's.
constexpr int CommonReceiptBytes = 900;
const QString Domain            = "curves";

// ------------------------------- function_editor_drag, fx_settings_drag

// A press on a function spreadsheet panel or inside FX Settings until its
// release. The function sheet's drag tools keep KeyframeSetters open on the
// curves they drag and an FX Settings slider writes its parameter while it
// moves, both with no undo block and no public state, so the core's
// native_history does not see them; an application event filter does.
class PanelPresses final : public QObject {
public:
  QString held() const {
    return m_pressed && m_pressed->isVisible() ? m_reason : QString();
  }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    const QEvent::Type type = event->type();
    if (type == QEvent::MouseButtonPress)
      pressed(qobject_cast<QWidget*>(watched));
    // A release no widget saw (a drop, a popup) ends with the next move.
    else if ((type == QEvent::MouseButtonRelease ||
              type == QEvent::MouseMove) &&
             static_cast<QMouseEvent*>(event)->buttons() == Qt::NoButton)
      m_pressed = nullptr;
    return false;
  }

private:
  void pressed(QWidget* widget) {
    if (!widget) return;
    const QString reason = reasonOf(widget);
    if (reason.isEmpty()) return;
    m_pressed = widget;
    m_reason  = reason;
  }
  static QString reasonOf(const QWidget* widget) {
    const bool panel = widget->inherits("Spreadsheet::GenericPanel");
    for (const QWidget* parent = widget; parent;
         parent                = parent->parentWidget()) {
      if (parent->inherits("FxSettings")) return "fx_settings_drag";
      if (panel && parent->inherits("FunctionSheet"))
        return "function_editor_drag";
    }
    return {};
  }
  QPointer<QWidget> m_pressed;
  QString m_reason;
};

PanelPresses* panelPresses = nullptr;

void installPanelPresses() {
  auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
  if (!app || panelPresses) return;
  panelPresses = new PanelPresses();
  panelPresses->setParent(app);
  app->installEventFilter(panelPresses);
}

Q_COREAPP_STARTUP_FUNCTION(installPanelPresses)

// R-O3: the reason this slice adds to the sheet's (the base maps the function
// panel's drags, which hold an open undo block, to the core's native_history).
void requireNoFunctionSheetDrag() {
  if (heldPanelPress() == "function_editor_drag")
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

// ------------------------------------------------------- effect targets

QString liveFxName(SceneState& state, TFx* fx) { return fxHandle(state, fx); }

// Whether param is `curve` or holds it as a channel of a point or color.
bool holdsCurve(TParam* param, const TDoubleParam* curve, int depth = 0) {
  if (param == curve) return true;
  auto* set = dynamic_cast<TParamSet*>(param);
  if (!set || depth > 16) return false;
  for (int index = 0; index < set->getParamCount(); ++index)
    if (holdsCurve(set->getParam(index).getPointer(), curve, depth + 1))
      return true;
  return false;
}

// D-LS-22: the members of a linked group share the curve and count as one
// owner; any other effect of the root graph that holds it is refused, as the
// stage channels refuse a shared curve.
void requireRingOwnsCurve(SceneState& state,
                          const AutomationFxChannel& channel) {
  std::set<TFx*> ring;
  for (TFx* member : automationLinkedNodes(channel.fx))
    ring.insert(automationParameterFx(member));
  for (TFx* member : liveGraphMembers(rootSheet(state))) {
    TFx* native = automationParameterFx(member);
    if (!native || ring.count(native)) continue;
    TParamContainer* params = native->getParams();
    for (int index = 0; index < params->getParamCount(); ++index)
      if (holdsCurve(params->getParam(index), channel.curve))
        throw Error("unsupported_target",
                    "The curve is shared outside the effect's linked group.",
                    {{"reason", "shared_curve"}});
  }
}

// The detached animation tools' effect target (automation_scene.cpp
// readFxTarget and editFxKeys) on the live root graph: the write checks, then
// the live FX tools' ring rule (D-LF-8), then the shared-curve rule.
AutomationFxChannel liveEffect(SceneState& state, const QJsonObject& params,
                               AnimationKeyTool tool) {
  if (params.contains("column_id"))
    throw Error("unsupported_target",
                "Time remap curves are read only; no animation tool writes "
                "them.");
  TFx* fx                           = liveGraphFx(state, params, "fx_id");
  const AutomationFxChannel channel = automationEffectChannel(fx, params);
  if (tool == AnimationKeyTool::SetCycle) return channel;
  automationRequireEffectChannelWritable(
      rootSheet(state), channel,
      [&state](TFx* node) { return liveFxName(state, node); });
  requireLinkedRingInGraph(state, fx);
  requireRingOwnsCurve(state, channel);
  return channel;
}

// The handles of the ring's members, as the snapshot names them.
QSet<QString> ringHandles(SceneState& state, TFx* fx) {
  QSet<QString> handles;
  for (TFx* member : automationLinkedNodes(fx))
    handles.insert(liveFxName(state, member));
  return handles;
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

// D-LS-18: 1024 keys on the curve after the edit, and the scene still within
// live.inspect's curve key limit, which counts a shared curve once per owner
// record (each member of a linked group).
void requireRoom(int sceneKeys, const TDoubleParam& curve,
                 const TDoubleParam& after, int owners) {
  if (after.getKeyframeCount() > MaxKeysPerCurve)
    throw Error("resource_limit",
                "A live curve edit leaves at most 1024 keys on the curve.");
  const int total = sceneKeys + owners * (after.getKeyframeCount() -
                                          curve.getKeyframeCount());
  if (total > MaxCurveKeys)
    throw Error("resource_limit",
                QString("A live curve edit leaves at most %1 keys in the "
                        "scene.")
                    .arg(MaxCurveKeys));
}

// R-C3, the scope half: the target object but for the target curve.
QJsonObject outsideScope(QJsonObject snapshot, const QString& object,
                         const QString& channel) {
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

// The parameter record without the edited channel: the whole record of a
// scalar, the component's child of a point or color.
QJsonObject withoutChannel(QJsonObject record, int component) {
  if (component < 0) return {{"name", record.value("name")}};
  QJsonArray children = record.value("children").toArray();
  if (component < children.size()) children.removeAt(component);
  record["children"] = children;
  return record;
}

// R-C3 for an effect channel: everything but that channel in each member of
// the linked group (each record holds the shared curve).
QJsonObject outsideEffect(QJsonObject snapshot, const QSet<QString>& ring,
                          const AutomationFxChannel& channel) {
  QJsonArray effects;
  for (const QJsonValue& value : snapshot.value("fx").toArray()) {
    QJsonObject record = value.toObject();
    if (ring.contains(record.value("fx_id").toString())) {
      QJsonArray parameters;
      for (const QJsonValue& parameter : record.value("parameters").toArray())
        parameters.append(
            parameter.toObject().value("name").toString() == channel.parameter
                ? withoutChannel(parameter.toObject(), channel.component)
                : parameter);
      record["parameters"] = parameters;
    }
    effects.append(record);
  }
  snapshot["fx"] = effects;
  return snapshot;
}

// R-C3 on the graph: an effect key edit changes the edited parameter of the
// ring's members and nothing else.
void requireRingParameterOnly(const QJsonObject& delta,
                              const QSet<QString>& ring,
                              const QString& parameter) {
  for (const QJsonValue& item : delta.value("entries").toArray()) {
    const QJsonObject entry = item.toObject();
    if (entry.value("kind") != "node" ||
        !ring.contains(entry.value("fx_id").toString()) ||
        entry.value("aspects") != QJsonArray{"parameters"} ||
        entry.value("parameters_changed") != QJsonArray{parameter})
      throw Error("native_error",
                  "The live key edit changed the FX graph outside the edit.",
                  {{"entry_kind", entry.value("kind")}});
  }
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

// ---------------------------------------------------------------- tools

// One key tool call, checked in full: the plan and the curve's owner (a
// stage object, or `effect.fx` for an effect channel).
struct CurveCall final {
  AnimationKeyPlan plan;
  QString channel;
  AutomationFxChannel effect;
  bool isEffect() const { return effect.fx != nullptr; }
};

using ResultFields = std::function<QJsonObject(SceneState&)>;

// The detached result's domain fields with live handles (R-T3): the target's
// record and each tool's own fields; an effect channel also names every
// member of its linked group (FL-A5).
QJsonObject describe(SceneState& state, const CurveCall& call,
                     const QJsonObject& params) {
  const AnimationKeyPlan& plan = call.plan;
  QJsonObject result;
  if (call.isEffect()) {
    result = automationEffectKeys(call.effect, params);
    addLiveFxAffected(state, call.effect.fx, result);
    addAnimationToolFields(plan, result);
  } else
    result = describeAnimationKeys(
        plan, *sceneOf(state), objectHandle(state, plan.target.object), params);
  result["key_count"] = plan.target.curve->getKeyframeCount();
  capList(result, "keys", ResultListBytes);
  capList(result, "moved_frames", ResultListBytes / 3);
  capList(result, "created_frames", ResultListBytes / 3);
  return result;
}

// AM-LC-2-2: a curve holding expression, similar-shape or file keys is W6
// data the live key tools do not write; every key tool on it is refused by
// the twin's reason for expression keys, before any planning.
void refuseExpressionCurve(const TDoubleParam& curve, const QString& channel) {
  for (int index = 0; index < curve.getKeyframeCount(); ++index) {
    const TDoubleKeyframe& key = curve.getKeyframe(index);
    if (key.m_type == TDoubleKeyframe::Expression ||
        key.m_type == TDoubleKeyframe::SimilarShape ||
        key.m_type == TDoubleKeyframe::File)
      throw Error("unsupported_interpolation",
                  "The curve holds expression, similar-shape or file keys, "
                  "which are not live edits; edit it with the detached "
                  "animation tools.",
                  {{"channel", channel},
                   {"frame", key.m_frame},
                   {"reason", "expression_keys_not_live"}});
  }
}

CurveCall prepareStage(SceneState& state, const QJsonObject& params,
                       AnimationKeyTool tool) {
  const AnimationKeyTarget target = liveTarget(state, params);
  refuseExpressionCurve(*target.curve, params.value("channel").toString());
  requireLiveEditable(state, *target.object);
  requireUniqueOwner(state, target.curve);
  return {planAnimationKeys(tool, *sceneOf(state), target, params),
          params.value("channel").toString(),
          {}};
}

// The edit of an effect channel is planned with the detached tools' profile
// check: run on a copy of the effect, which must stay inside its bounds.
CurveCall prepareEffect(SceneState& state, const QJsonObject& params,
                        AnimationKeyTool tool) {
  const AutomationFxChannel effect = liveEffect(state, params, tool);
  AnimationKeyTarget target;
  target.curve      = effect.curve;
  target.valueSpace = "fx_parameter";
  target.effect     = true;
  const auto name   = [&state](TFx* node) { return liveFxName(state, node); };
  const AnimationKeyPlan plan = planAnimationKeys(
      tool, *sceneOf(state), target, params, [&](const AnimationKeyEdit& edit) {
        automationValidateEffectChannelEdit(
            effect, name, [&edit](TDoubleParam& curve) {
              applyAnimationKeyEdit(curve, edit);
            });
      });
  return {plan, effect.channel, effect};
}

// Expression, similar-shape and file keys are not qualified live edits
// (contract w6-structure; W6 decision 3): the listing drops them and a call
// that still names them is refused by name, before any planning.
void refuseExpressionKeys(const QJsonObject& params) {
  if (params.contains("bindings"))
    throw Error(
        "unsupported_interpolation",
        "Expression bindings are not live edits; write expression "
        "keys with the detached animation.set_keys.",
        {{"field", "bindings"}, {"reason", "expression_keys_not_live"}});
  for (const QJsonValue& key : params.value("keys").toArray()) {
    const QJsonObject record = key.toObject();
    const QString kind       = record.value("interpolation").toString();
    const bool expressionField = record.contains("expression") ||
                                 record.contains("offset_frames") ||
                                 record.contains("file");
    if (kind == "expression" || kind == "similar_shape" || kind == "file" ||
        expressionField)
      throw Error("unsupported_interpolation",
                  "Expression, similar-shape and file keys are not live "
                  "edits; write them with the detached animation.set_keys.",
                  {{"frame", record.value("frame")},
                   {"field", "interpolation"},
                   {"reason", "expression_keys_not_live"}});
  }
}

// Plastic channels (column_id, plastic_vertex; contract w6-deformers PA-8)
// are not qualified live edits: the listing drops them and a call that still
// names them is refused by name, before any planning.
void refusePlasticChannels(const QJsonObject& params) {
  for (const char* field : {"column_id", "plastic_vertex"})
    if (params.contains(field))
      throw Error("unsupported_target",
                  "Plastic channels are not live edits; write them with the "
                  "detached animation key tools.",
                  {{"field", field}, {"reason", "plastic_channel_not_live"}});
}

CurveCall prepare(SceneState& state, const QJsonObject& params,
                  AnimationKeyTool tool) {
  refusePlasticChannels(params);
  if (tool == AnimationKeyTool::SetKeys) refuseExpressionKeys(params);
  requireNoFunctionSheetDrag();
  if (!isAnimationExternalRequest(params))
    return prepareStage(state, params, tool);
  requireFxNotBusy();
  return prepareEffect(state, params, tool);
}

CommitLabel label(const QJsonObject& params, const QString& text) {
  return {Domain, params.value("operation_id").toString(), text};
}

// graph_delta of a stage channel edit: the empty step the detached tools
// record; the scope check proved the FX section unchanged.
QJsonObject emptyGraphStep(const QString& tool) {
  return {{"tool", tool},
          {"entries", QJsonArray()},
          {"total_entries", 0},
          {"evidence_kind", "structural"},
          {"truncated", false}};
}

// The result fields of a committed edit, graph_delta cut to what the receipt
// can hold beside them.
ResultFields committedFields(const CurveCall& call, const QJsonObject& params,
                             const QJsonObject& delta) {
  return [call, params, delta](SceneState& after) {
    QJsonObject result    = describe(after, call, params);
    result["graph_delta"] = truncatedGraphDelta(
        delta, maximumReceiptBytes - CommonReceiptBytes - compactSize(result));
    return result;
  };
}

// The graph diff of an effect key edit after the commit, checked to name only
// the edited parameter of the ring's members.
QJsonObject effectDelta(SceneState& state, FxGraphChange& change,
                        const QString& tool, const CurveCall& call,
                        const QJsonObject& params) {
  const QJsonObject delta = change.delta(
      tool, params, [&state](TFx* fx) { return liveFxName(state, fx); });
  requireRingParameterOnly(delta, ringHandles(state, call.effect.fx),
                           call.effect.parameter);
  return delta;
}

// The scope check of R-C3 for the call's target.
std::function<QJsonObject(QJsonObject)> scopeOf(SceneState& state,
                                                const CurveCall& call) {
  if (call.isEffect()) {
    const QSet<QString> ring          = ringHandles(state, call.effect.fx);
    const AutomationFxChannel channel = call.effect;
    return [ring, channel](QJsonObject value) {
      return outsideEffect(std::move(value), ring, channel);
    };
  }
  const QString object  = objectHandle(state, call.plan.target.object);
  const QString channel = call.channel;
  return [object, channel](QJsonObject value) {
    return outsideScope(std::move(value), object, channel);
  };
}

// What the call declares it changes: its stage object, or every member of
// its effect's linked group; scopeOf() then leaves out the curve itself.
EditScope declaredScope(SceneState& state, const CurveCall& call) {
  EditScope scope;
  if (call.isEffect())
    scope.partMembers["fx"] = ringHandles(state, call.effect.fx);
  else
    scope.partMembers["stage_objects"] = {
        objectHandle(state, call.plan.target.object)};
  return scope;
}

SheetOutcome applyKeys(SceneState& state, const QJsonObject& params,
                       AnimationKeyTool tool, const QString& mirrors,
                       const QString& text) {
  const CurveCall call         = prepare(state, params, tool);
  const AnimationKeyPlan& plan = call.plan;
  if (!plan.changed) {
    const ResultFields fields = [call, params](SceneState& after) {
      QJsonObject result    = describe(after, call, params);
      result["graph_delta"] = QJsonValue();
      return result;
    };
    return {unchangedHistory(state), fields};
  }
  TDoubleParam* curve         = plan.target.curve;
  ScopeCheck scope(state, declaredScope(state, call));
  const TDoubleParamP planned = prospective(plan);
  const int owners =
      call.isEffect() ? ringHandles(state, call.effect.fx).size() : 1;
  requireRoom(scope.curveKeys(), *curve, *planned, owners);
  const auto outside      = scopeOf(state, call);
  const unsigned notified = call.isEffect() ? EffectSignals : CurveSignals;
  std::unique_ptr<FxGraphChange> change;
  if (call.isEffect()) change.reset(new FxGraphChange(rootSheet(state)));
  TXsheet* sheet = rootSheet(state);
  auto undo      = std::make_unique<LiveCurveUndo>(Domain, text, sceneOf(state),
                                                   sheet, notified);
  undo->addCurve(curve);
  const QJsonObject history = commitUndo(state, label(params, text), [&]() {
    changeOrRestore(state, *undo, [&]() {
      applyAnimationKeys(plan);
      undo->captureAfter();
    });
    return std::unique_ptr<LiveUndo>(std::move(undo));
  });
  requirePlanned(sameCurve(*curve, *planned));
  const QJsonObject delta =
      call.isEffect() ? effectDelta(state, *change, mirrors, call, params)
                      : emptyGraphStep(mirrors);
  notifySheet(sceneOf(state), sheet, notified);
  scope.verify(outside);
  return {history, committedFields(call, params, delta)};
}

// Shape (b): the editor's cycle toggle as the function sheet runs it, with
// the scene handle the editor passes; EnableCycleUndo notifies sceneChanged
// and sets the dirty flag on do, undo and redo.
SheetOutcome applyCycle(SceneState& state, const QJsonObject& params) {
  const CurveCall call = prepare(state, params, AnimationKeyTool::SetCycle);
  const AnimationKeyPlan& plan = call.plan;
  const ResultFields fields    = [call, params](SceneState& after) {
    return describe(after, call, params);
  };
  if (!plan.changed) return {unchangedHistory(state), fields};
  TDoubleParam* curve       = plan.target.curve;
  ScopeCheck scope(state, declaredScope(state, call));
  const QString object      = objectHandle(state, plan.target.object);
  const QJsonObject history = commitBlock(state, label(params, "Cycle"), [&]() {
    KeyframeSetter::enableCycle(curve, plan.cycle,
                                TApp::instance()->getCurrentScene());
  });
  requirePlanned(curve->isCycleEnabled() == plan.cycle);
  scope.verify([&](QJsonObject value) {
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

const QString KeyTargets =
    " Targets: a stage base channel of a root-sheet object (object_id; no "
    "layer_id, weight or path_position) or an effect channel of the root "
    "graph (fx_id); an effect edit changes every linked member "
    "(affected_fx_ids). "
    "The result lists the curve's keys up to the receipt size; keys_complete "
    "tells whether live.inspect holds more.";

const QString CycleTargets =
    " Stage base channels of root-sheet objects only (no layer_id, weight or "
    "path_position). The result lists the curve's keys up to the receipt "
    "size; keys_complete tells whether live.inspect holds more.";

// One of the five key tools: a stage channel or an effect channel (S7b).
SheetTool keyTool(const QString& mirrors, const QString& description,
                  const QString& list, AnimationKeyTool tool,
                  const QString& text) {
  SheetTool sheet = curveTool(
      mirrors, description + KeyTargets, list,
      [tool, mirrors, text](SceneState& state, const QJsonObject& params) {
        return applyKeys(state, params, tool, mirrors, text);
      });
  sheet.narrowing.append(
      {{}, "properties", 0, {"column_id", "plastic_vertex"}});
  return sheet;
}

// The expression parts of the detached animation.set_keys input, which the
// live twin does not take (refuseExpressionKeys).
QList<SchemaNarrowing> expressionNarrowing() {
  return {{{"keys", "items", "interpolation"},
           "enum",
           0,
           {"expression", "similar_shape", "file"}},
          {{"keys", "items"},
           "properties",
           0,
           {"expression", "offset_frames", "file"}},
          {{}, "properties", 0, {"bindings"}}};
}

SheetTool setKeysTool() {
  SheetTool tool = keyTool(
      "animation.set_keys",
      "Replace sparse keys of a channel in the open scene as one undo step, "
      "with explicit interpolation, steps and incoming and outgoing "
      "controls; the person's keyframe preferences play no part. Expression "
      "and similar-shape keys are not live edits.",
      "keys", AnimationKeyTool::SetKeys, "Set keys");
  tool.narrowing.append(expressionNarrowing());
  return tool;
}

}  // namespace

QString heldPanelPress() {
  return panelPresses ? panelPresses->held() : QString();
}

QList<SheetTool> curvesTools() {
  return {
      setKeysTool(),
      keyTool("animation.delete_keys",
              "Delete existing keys of a channel in the open scene as one "
              "undo step, after complete validation.",
              "frames", AnimationKeyTool::DeleteKeys, "Delete keys"),
      keyTool("animation.move_keys",
              "Shift existing keys of a channel by frame_offset and "
              "value_offset in the open scene as one undo step; each keeps "
              "its interpolation, step and handles, and a shift that lands on "
              "or crosses another key is refused.",
              "frames", AnimationKeyTool::MoveKeys, "Move keys"),
      keyTool("animation.duplicate_keys",
              "Copy existing keys of a channel verbatim to frame_offset frames "
              "away with value_offset added, in the open scene as one undo "
              "step.",
              "frames", AnimationKeyTool::DuplicateKeys, "Duplicate keys"),
      keyTool("animation.insert_breakdown",
              "Insert a key inside a segment of a channel as the editor's Set "
              "Breakdown Key, in the open scene as one undo step: "
              "favour_percent of the way from the previous key's value to the "
              "next one's, or an explicit value.",
              QString(), AnimationKeyTool::InsertBreakdown, "Insert breakdown"),
      curveTool("animation.set_cycle",
                "Turn the editor's Cycle on or off for a stage base channel "
                "curve in the open scene as one undo step, as the function "
                "sheet's Cycle command does; keys and default value are "
                "unchanged." +
                    CycleTargets,
                QString(), applyCycle)};
}

}  // namespace Live
}  // namespace GroundzeroAutomation
