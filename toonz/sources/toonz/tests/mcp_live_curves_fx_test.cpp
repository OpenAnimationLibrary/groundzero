#include "tests/mcp_live_sheet_test.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <functional>
#include <iostream>
#include <memory>
#include <random>
#include <set>
#include <stdexcept>
#include <vector>

#include "automation.h"
#include "automation_fx.h"
#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_domains.h"
#include "automation_live_history.h"
#include "nativeuiintegrationtest.h"
#include "tapp.h"
#include "tdoubleparam.h"
#include "tfx.h"
#include "tparamcontainer.h"
#include "tparamset.h"
#include "tests/mcp_live_sheet_fixture.h"
#include "toonz/doubleparamcmd.h"
#include "toonz/fxdag.h"
#include "toonz/preferences.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/tfxhandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshzeraryfxcolumn.h"
#include "toonzqt/functionselection.h"
#include "tundo.h"

// Slice S7b of the W4 live sheet contract (D-LS-22): the five live key tools
// on effect channels, on the sheet fixture plus a linked pair of glows:
//   "Curve glow"       STD_glowFx, internal and unconnected; its value:
//                      linear 10 at 0 -> ease 50 at 10 -> speed 20 at 20 ->
//                      linear step 2 80 at 30 -> 60 at 40 (bounds 0..200);
//                      color.Red 0.2 at 0 and 0.8 at 12, color.Green 0.5 at 6
//   "Curve glow twin"  linked to it: one set of parameters for both.
// Each three-way case edits the glow's value and compares the live tool, the
// editor's KeyframeSetter route (the function editor's key commands) and the
// detached tool (ci-scripts/mcp_live_sheet_oracle.py) by saved scene. The
// refusal cases add a linear gradient, a body highlight and linked cards.

namespace {

using GroundzeroAutomation::Error;
using LiveSheetTest::require;
namespace Live = GroundzeroAutomation::Live;

const std::wstring glowName = L"Curve glow";
const std::wstring twinName = L"Curve glow twin";
QJsonObject probes;
// One live client for the refusal cases of a scene: the handles a case
// names are the ones this client's inspection issued.
std::unique_ptr<LiveSheetTest::Session> checks;

// ------------------------------------------------------------- the scene

FxDag* graph() { return LiveSheetTest::rootSheet()->getFxDag(); }

std::set<TFx*> effects() {
  TXsheet* sheet = LiveSheetTest::rootSheet();
  std::set<TFx*> result;
  graph()->getInternalFxs()->getFxs(result);
  for (int index = 0; index < sheet->getColumnCount(); ++index)
    if (sheet->getColumn(index) && sheet->getColumn(index)->getFx())
      result.insert(sheet->getColumn(index)->getFx());
  return result;
}

TFx* native(TFx* fx) { return GroundzeroAutomation::automationParameterFx(fx); }

TFx* findFx(const std::wstring& name) {
  for (TFx* fx : effects())
    if (native(fx)->getName() == name) return fx;
  throw std::runtime_error("A curve FX fixture effect is missing");
}

TDoubleParam* channelOf(TFx* fx, const char* parameter, int component = -1) {
  TParam* param = native(fx)->getParams()->getParam(parameter);
  if (component < 0) return dynamic_cast<TDoubleParam*>(param);
  auto* set = dynamic_cast<TParamSet*>(param);
  require(set && component < set->getParamCount(),
          "A curve FX fixture channel is missing");
  return dynamic_cast<TDoubleParam*>(set->getParam(component).getPointer());
}

TDoubleParam* glowValue() { return channelOf(findFx(glowName), "value"); }

QString unitOf(const TDoubleParam* curve) {
  const std::string measure = curve->getMeasureName();
  return measure.empty() ? "scalar"
                         : "native_" + QString::fromStdString(measure);
}

int indexAt(TDoubleParam* curve, double frame) {
  const int index = curve->getClosestKeyframe(frame);
  require(index >= 0 && curve->keyframeIndexToFrame(index) == frame,
          "A curve FX fixture key is missing");
  return index;
}

TDoubleKeyframe key(double frame, double value, TDoubleKeyframe::Type type,
                    TPointD in = TPointD(), TPointD out = TPointD(),
                    int step = 1) {
  TDoubleKeyframe result(frame, value);
  result.m_type          = type;
  result.m_step          = step;
  result.m_speedIn       = in;
  result.m_speedOut      = out;
  result.m_linkedHandles = in == TPointD() && out == TPointD() &&
                           type != TDoubleKeyframe::EaseInOut &&
                           type != TDoubleKeyframe::SpeedInOut;
  return result;
}

void settle() {
  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  QApplication::processEvents();
  TUndoManager::manager()->reset();
  TApp::instance()->getCurrentScene()->setDirtyFlag(false);
}

TFx* addEffect(const QString& type, const std::wstring& name) {
  TFxP fx = GroundzeroAutomation::makeAutomationEffect(type);
  fx->setName(name);
  graph()->assignUniqueId(fx.getPointer());
  graph()->getInternalFxs()->addFx(fx.getPointer());
  return fx.getPointer();
}

// A generator column, with its stage object made now rather than lazily.
TFx* addGenerator(const QString& type, const std::wstring& name) {
  TXsheet* sheet = LiveSheetTest::rootSheet();
  TFxP fx        = GroundzeroAutomation::makeAutomationEffect(type);
  fx->setName(name);
  auto* column = new TXshZeraryFxColumn(4);
  column->getZeraryColumnFx()->setZeraryFx(fx.getPointer());
  const int index = sheet->getFirstFreeColumnIndex();
  sheet->insertColumn(index, column);
  graph()->assignUniqueId(fx.getPointer());
  sheet->getStageObject(TStageObjectId::ColumnId(index));
  sheet->updateFrameCount();
  return column->getZeraryColumnFx();
}

void buildEffectScene() {
  checks.reset();
  QString error;
  require(resetNativeUiIntegrationScene(&error), error.toUtf8().constData());
  LiveSheetTest::buildSheetScene();
  TFx* glow = addEffect("STD_glowFx", glowName);
  addEffect("STD_glowFx", twinName)->linkParams(glow);
  TDoubleParam* value = channelOf(glow, "value");
  value->setKeyframe(key(0, 10, TDoubleKeyframe::Linear));
  value->setKeyframe(
      key(10, 50, TDoubleKeyframe::EaseInOut, TPointD(), TPointD(3, 0)));
  value->setKeyframe(
      key(20, 20, TDoubleKeyframe::SpeedInOut, TPointD(-2, 0), TPointD(4, 10)));
  value->setKeyframe(
      key(30, 80, TDoubleKeyframe::Linear, TPointD(-3, -10), TPointD(), 2));
  value->setKeyframe(key(40, 60, TDoubleKeyframe::Linear));
  channelOf(glow, "color", 0)
      ->setKeyframe(key(0, 0.2, TDoubleKeyframe::Linear));
  channelOf(glow, "color", 0)
      ->setKeyframe(key(12, 0.8, TDoubleKeyframe::Linear));
  channelOf(glow, "color", 1)
      ->setKeyframe(key(6, 0.5, TDoubleKeyframe::Linear));
  settle();
}

void undoOnce() { TUndoManager::manager()->undo(); }

QString handleOf(LiveSheetTest::Session& session, const std::wstring& name) {
  for (const QJsonValue& fx : session.inspect().value("fx").toArray())
    if (fx["name"].toString() == QString::fromStdWString(name))
      return fx["fx_id"].toString();
  throw std::runtime_error("A curve FX fixture effect is missing from inspect");
}

QJsonObject target(const QJsonValue& fx, QJsonObject fields,
                   const QString& channel = "value") {
  fields["fx_id"]   = fx;
  fields["channel"] = channel;
  fields["unit"]    = unitOf(glowValue());
  return fields;
}

QJsonObject linearKey(int frame, double value) {
  return {{"frame", frame}, {"value", value}, {"interpolation", "linear"}};
}

void setPreferences(int type, int step) {
  Preferences::instance()->setValue(keyframeType, type);
  Preferences::instance()->setValue(animationStep, step);
}

struct KeptPreferences final {
  int type = Preferences::instance()->getKeyframeType();
  int step = Preferences::instance()->getAnimationStep();
  ~KeptPreferences() { setPreferences(type, step); }
};

// ------------------------------------------------------------- the cases

struct Case final {
  QString tool;
  QJsonObject fields;
  std::function<void()> editor;
  std::function<void()> restore = nullptr;
};

// The function editor's key commands on the glow's value, KeyframeSetter
// with every field explicit, as the stage cases run them.
void editorSetKeys() {
  TDoubleParam* curve = glowValue();
  {
    KeyframeSetter setter(curve, indexAt(curve, 30));
    setter.setValue(90);
  }
  KeyframeSetter setter(curve);
  setter.createKeyframe(50);
  setter.setValue(30);
  setter.setAllParams(1, TDoubleKeyframe::Linear, TPointD(), TPointD(), "", "",
                      TDoubleKeyframe::FileParams(), 0);
}

void editorDeleteKeys() {
  KeyframeSetter::removeKeyframeAt(glowValue(), 0);
  KeyframeSetter::removeKeyframeAt(glowValue(), 40);
}

void editorMoveKeys() {
  KeyframeSetter setter(glowValue(), indexAt(glowValue(), 30));
  setter.moveKeyframes(2, 1.0);
}

// D-LS-9: the function editor's paste data by hand (AM-LS-1-S7-6).
void editorDuplicateKeys() {
  FunctionKeyframesData data;
  data.setColumnCount(1);
  data.getData(0, glowValue(), 10, QSet<int>{indexAt(glowValue(), 10)});
  data.setData(0, glowValue(), 45);
}

void editorInsertBreakdown() {
  require(KeyframeSetter::insertBreakdown(glowValue(), 5, 0.5),
          "The editor's breakdown on the glow was refused");
}

std::vector<Case> cases() {
  const QJsonArray setKeys{
      QJsonObject{{"frame", 30},
                  {"value", 90},
                  {"interpolation", "linear"},
                  {"step", 2},
                  {"incoming", QJsonObject{{"kind", "speed"},
                                           {"frame_delta", -3},
                                           {"value_delta", -10}}}},
      linearKey(50, 30)};
  return {
      {"animation.set_keys", {{"keys", setKeys}}, editorSetKeys},
      {"animation.delete_keys",
       {{"frames", QJsonArray{0, 40}}},
       editorDeleteKeys},
      {"animation.move_keys",
       {{"frames", QJsonArray{30}}, {"frame_offset", 2}, {"value_offset", 1}},
       editorMoveKeys},
      {"animation.duplicate_keys",
       {{"frames", QJsonArray{10}}, {"frame_offset", 35}},
       editorDuplicateKeys,
       []() { glowValue()->deleteKeyframe(45); }},
      {"animation.insert_breakdown",
       {{"frame", 5}, {"favour_percent", 50}},
       editorInsertBreakdown}};
}

QJsonObject detachedInput(const Case& edit) {
  return target(QJsonObject{{"$fx", QString::fromStdWString(glowName)}},
                edit.fields);
}

// ------------------------------------------------------------ the proofs

// one_entry, notifications_once and same_edit_three_ways on an effect
// channel of a linked group, with the keyframe preferences at their
// defaults so the editor's route is explicit (preferences() records where
// it is not).
void threeWays(const Case& edit) {
  KeptPreferences kept;
  setPreferences(TDoubleKeyframe::Linear, 1);
  settle();
  LiveSheetTest::Session session;
  LiveSheetTest::oneEntryThreeWays(
      session,
      LiveSheetTest::ThreeWayCase{
          edit.tool, target(handleOf(session, glowName), edit.fields),
          detachedInput(edit), edit.editor, edit.restore, "fx-" + edit.tool});
  LiveSheetTest::keepScene("curves-fx-" + edit.tool);
}

QJsonObject liveWrite(const QString& tool, const std::wstring& fx,
                      const QJsonObject& fields) {
  LiveSheetTest::Session session;
  return session.write("live." + tool, target(handleOf(session, fx), fields));
}

QJsonObject historyStepParams(LiveSheetTest::Session& session,
                              const QString& entry, int operation) {
  return {
      {"instance_id", session.params({}).value("instance_id")},
      {"scene_epoch", session.epoch()},
      {"operation_id", LiveSheetTest::operation(operation)},
      {"entry_id", entry},
      {"history_token", Live::historyStatus(session.state()).value("token")}};
}

// agent_undo_owned_only: the agent undoes its own effect key edit (both
// linked members), and is refused once the person's step is on top.
void agentUndoOwnedOnly(const Case& edit) {
  LiveSheetTest::Session session;
  const QString before = LiveSheetTest::savedDigest();
  const QString entry =
      session
          .write("live." + edit.tool,
                 target(handleOf(session, twinName), edit.fields))
          .value("history")
          .toObject()
          .value("entry_id")
          .toString();
  Live::historyStep(session.state(), historyStepParams(session, entry, 900),
                    false);
  require(LiveSheetTest::savedDigest() == before,
          "Agent undo of a live effect key edit was not exact");
  Live::historyStep(session.state(), historyStepParams(session, entry, 901),
                    true);
  KeyframeSetter::removeKeyframeAt(channelOf(findFx(glowName), "color", 1), 6);
  QString refusal;
  try {
    Live::historyStep(session.state(), historyStepParams(session, entry, 902),
                      false);
  } catch (const Error& error) {
    refusal = error.code;
  }
  require(refusal == "history_not_owned",
          "Agent undo over the person's step was not history_not_owned");
  undoOnce();
  undoOnce();
  require(LiveSheetTest::savedDigest() == before,
          "The person's undo did not restore the effect fixture");
}

// stale_target: the person's key on the glow's brightness since the read.
void staleRejected(const Case& edit) {
  LiveSheetTest::Session session;
  const QJsonObject params =
      session.params(target(handleOf(session, glowName), edit.fields));
  TDoubleParam* brightness = channelOf(findFx(glowName), "brightness");
  brightness->setValue(5, 40);
  QString code;
  try {
    code = session.refused("live." + edit.tool, params);
  } catch (...) {
    brightness->deleteKeyframe(5);
    throw;
  }
  brightness->deleteKeyframe(5);
  require(code == "stale_target",
          "A live effect key edit after the person's change was not stale");
}

// ----------------------------------------------------- linked group (D-LF-8)

QSet<QString> stringsOf(const QJsonValue& value) {
  QSet<QString> result;
  for (const QJsonValue& item : value.toArray()) result.insert(item.toString());
  return result;
}

// A write through one member changes the shared curve of both, names both
// in affected_fx_ids and graph_delta, and one Undo restores both.
void linkedGroup() {
  LiveSheetTest::Session session;
  const QString glow = handleOf(session, glowName);
  const QString twin = handleOf(session, twinName);
  require(channelOf(findFx(twinName), "value") == glowValue(),
          "The linked glows do not share their value curve");
  const QString before = LiveSheetTest::savedDigest();
  const QJsonObject result =
      session.write("live.animation.set_keys",
                    target(twin, {{"keys", QJsonArray{linearKey(60, 5)}}}));
  const QJsonObject delta = result.value("graph_delta").toObject();
  QSet<QString> changed;
  for (const QJsonValue& entry : delta.value("entries").toArray()) {
    require(entry["kind"] == "node" &&
                entry["aspects"] == QJsonArray{"parameters"} &&
                entry["parameters_changed"] == QJsonArray{"value"},
            "A linked key edit's graph_delta named more than the parameter");
    changed.insert(entry["fx_id"].toString());
  }
  require(
      result.value("fx_id") == twin &&
          stringsOf(result.value("affected_fx_ids")) ==
              QSet<QString>{glow, twin} &&
          result.value("linked_group_id").toString().startsWith("fxlink_") &&
          changed == QSet<QString>{glow, twin} && glowValue()->isKeyframe(60),
      "A linked key edit did not change and name both members");
  undoOnce();
  require(
      LiveSheetTest::savedDigest() == before && !glowValue()->isKeyframe(60),
      "One Undo did not restore both linked members");
  probes["fx_linked_group"] =
      QJsonObject{{"affected_fx_ids", result.value("affected_fx_ids")},
                  {"linked_group_id", result.value("linked_group_id")},
                  {"graph_delta_entries", delta.value("total_entries")}};
}

// A key edit through a linked card is refused while the other member's
// column is locked, and admitted once it is unlocked (D-LF-8).
void lockedMemberColumn() {
  TFx* card = addGenerator("colorCardFx", L"Curve card");
  TFx* twin = addGenerator("colorCardFx", L"Curve card twin");
  native(twin)->linkParams(native(card));
  settle();
  TXshColumn* column = static_cast<TColumnFx*>(twin)->getXshColumn();
  LiveSheetTest::Session session;
  QJsonObject fields =
      target(handleOf(session, L"Curve card"),
             {{"keys", QJsonArray{linearKey(2, 0.5)}}}, "color.Red");
  fields["unit"] = unitOf(channelOf(card, "color", 0));
  column->lock(true);
  QString code;
  try {
    code = session.refused("live.animation.set_keys", session.params(fields));
  } catch (...) {
    column->lock(false);
    throw;
  }
  column->lock(false);
  require(code == "locked",
          "A key edit with a linked member's column locked was not locked");
  session.write("live.animation.set_keys", fields);
  undoOnce();
}

// ----------------------------------------------------------- refusals

struct Refusal final {
  QString code;
  QJsonObject details;
};

LiveSheetTest::Session& checker() {
  if (!checks) checks = std::make_unique<LiveSheetTest::Session>();
  return *checks;
}

// The error of a write that must change nothing (history, saved scene and
// dirty flag stay as they were).
Refusal refusal(const QString& tool, const QJsonObject& fields) {
  LiveSheetTest::Session& session = checker();
  const QJsonObject params        = session.params(fields);
  const LiveSheetTest::History at = LiveSheetTest::history();
  const QString digest            = LiveSheetTest::savedDigest();
  try {
    Live::runDomainTool(session.state(), "live." + tool, params);
  } catch (const Error& error) {
    require(LiveSheetTest::history() == at &&
                LiveSheetTest::savedDigest() == digest,
            "A refused live effect key edit changed the scene");
    return {error.code, error.details};
  }
  throw std::runtime_error(
      (tool + " on an effect was not refused").toStdString());
}

QString fxIdOf(const std::wstring& name) { return handleOf(checker(), name); }

// The fixture's speed key at 20 as set_keys states it: its incoming control
// belongs to the ease segment from 10, its outgoing handle is changed.
QJsonObject speedKey(int frame, double value, double outDelta) {
  return {
      {"frame", frame},
      {"value", value},
      {"interpolation", "speed_in_out"},
      {"incoming", QJsonObject{{"kind", "ease"}, {"frames", 2}}},
      {"outgoing", QJsonObject{{"frame_delta", 4}, {"value_delta", outDelta}}}};
}

// The detached tools' bounds (D-FL-2): a key value or a speed handle outside
// 0..200 is OUT_OF_RANGE naming the effect, parameter, channel and frame.
void boundsRefused() {
  const QString glow = fxIdOf(glowName);
  for (const QJsonObject& keyRecord :
       {linearKey(50, 250), speedKey(20, 20, 190)}) {
    const Refusal refused = refusal(
        "animation.set_keys", target(glow, {{"keys", QJsonArray{keyRecord}}}));
    require(refused.code == "OUT_OF_RANGE" &&
                refused.details.value("fx_id") == glow &&
                refused.details.value("parameter") == "value" &&
                refused.details.value("channel") == "value" &&
                refused.details.value("frame").toInt() ==
                    keyRecord.value("frame").toInt(),
            ("An effect key outside its bounds was not OUT_OF_RANGE: " +
             refused.code + " " +
             QJsonDocument(refused.details).toJson(QJsonDocument::Compact))
                .toUtf8()
                .constData());
  }
}

// K2 (D-LF-9): the editor's curve lock refuses with curve_locked.
void curveLockRefused() {
  const QString glow = fxIdOf(glowName);
  glowValue()->setEditorLocked(true);
  Refusal refused;
  try {
    refused = refusal("animation.delete_keys",
                      target(glow, {{"frames", QJsonArray{10}}}));
  } catch (...) {
    glowValue()->setEditorLocked(false);
    throw;
  }
  glowValue()->setEditorLocked(false);
  require(refused.code == "locked" &&
              refused.details.value("reason") == "curve_locked" &&
              refused.details.value("fx_id") == glow &&
              refused.details.value("channel") == "value",
          "A locked effect curve was not refused with curve_locked");
}

QJsonObject on(const QString& fx, const QString& channel, const QString& unit,
               QJsonObject fields) {
  fields["fx_id"]   = fx;
  fields["channel"] = channel;
  fields["unit"]    = unit;
  return fields;
}

// The detached refusals of channels the profile does not admit: a
// non-animatable parameter is no channel, a gradient's point is linear only
// (FL-A2), a color without a matte has no alpha (FL-A4); and of malformed
// targets.
void profileRefused() {
  TFx* gradient  = addGenerator("STD_iwa_LinearGradientFx", L"Curve gradient");
  TFx* highlight = addEffect("STD_bodyHighLightFx", L"Curve highlight");
  settle();
  const QString gradientId  = fxIdOf(L"Curve gradient");
  const QString highlightId = fxIdOf(L"Curve highlight");
  const QString glow        = fxIdOf(glowName);
  QJsonObject easedEnd      = linearKey(10, 1);
  easedEnd["incoming"]      = QJsonObject{{"kind", "ease"}, {"frames", 3}};
  const QJsonObject eased{
      {"keys", QJsonArray{QJsonObject{{"frame", 0},
                                      {"value", 0},
                                      {"interpolation", "ease_in_out"},
                                      {"outgoing", QJsonObject{{"frames", 2}}}},
                          easedEnd}}};
  const QJsonObject keys{{"keys", QJsonArray{linearKey(3, 0.5)}}};
  const QString point = unitOf(channelOf(gradient, "startPoint", 0));
  const QString color = unitOf(channelOf(highlight, "color", 3));
  const struct {
    QJsonObject fields;
    QString code;
  } expected[] = {
      {on(gradientId, "curveType", "scalar", keys), "unsupported_channel"},
      {on(gradientId, "startPoint.x", point, eased), "UNSUPPORTED_PARAMETER"},
      {on(highlightId, "color.Alpha", color, keys), "UNSUPPORTED_PARAMETER"},
      {on(glow, "color.Cyan", color, keys), "unsupported_channel"},
      {on(glow, "color.Red", "inch", keys), "invalid_unit"}};
  QJsonObject seen;
  for (const auto& item : expected) {
    const QString code = refusal("animation.set_keys", item.fields).code;
    seen[item.fields.value("channel").toString()] = code;
    require(code == item.code,
            ("An inadmissible effect channel " +
             item.fields.value("channel").toString() + " gave " + code)
                .toUtf8()
                .constData());
  }
  QJsonObject both  = target(glow, keys);
  both["object_id"] = "object";
  QJsonObject remap = target(glow, keys);
  remap.remove("fx_id");
  remap["column_id"] = "column";
  require(refusal("animation.set_keys", both).code == "invalid_params" &&
              refusal("animation.set_keys", remap).code == "unsupported_target",
          "A malformed effect target was not refused as the detached tool");
  probes["fx_profile_refusals"] = seen;
}

// D-LS-22: a curve another effect holds outside the linked group is refused,
// as a stage curve two channels share is.
void sharedCurveRefused() {
  TFx* thief        = addEffect("STD_glowFx", L"Curve thief");
  TParamVar* slot   = native(thief)->getParams()->getParamVar("value");
  const TParamP own = slot->getParam();
  slot->setParam(glowValue());
  settle();
  Refusal refused;
  try {
    refused = refusal("animation.delete_keys",
                      target(fxIdOf(glowName), {{"frames", QJsonArray{10}}}));
  } catch (...) {
    slot->setParam(own.getPointer());
    throw;
  }
  slot->setParam(own.getPointer());
  require(refused.code == "unsupported_target" &&
              refused.details.value("reason") == "shared_curve",
          "A curve shared outside the linked group was not refused");
}

// ----------------------------------------------------- FXR-07 #4, reset

struct Image final {
  std::vector<TDoubleKeyframe> keys;
  double defaultValue = 0;
};

bool sameKey(const TDoubleKeyframe& a, const TDoubleKeyframe& b) {
  return a.m_frame == b.m_frame && a.m_value == b.m_value &&
         a.m_type == b.m_type && a.m_step == b.m_step &&
         a.m_speedIn == b.m_speedIn && a.m_speedOut == b.m_speedOut &&
         a.m_linkedHandles == b.m_linkedHandles;
}

bool sameImage(const Image& a, const Image& b) {
  if (a.defaultValue != b.defaultValue || a.keys.size() != b.keys.size())
    return false;
  for (size_t index = 0; index < a.keys.size(); ++index)
    if (!sameKey(a.keys[index], b.keys[index])) return false;
  return true;
}

// Every channel of the glow by name, with its keys and default.
std::map<QString, Image> channelImages(TFx* fx) {
  std::map<QString, Image> images;
  TParamContainer* params = native(fx)->getParams();
  for (int index = 0; index < params->getParamCount(); ++index) {
    const QString name = QString::fromStdString(params->getParamName(index));
    std::vector<std::pair<QString, TDoubleParam*>> curves;
    if (auto* curve = dynamic_cast<TDoubleParam*>(params->getParam(index)))
      curves.emplace_back(name, curve);
    if (auto* set = dynamic_cast<TParamSet*>(params->getParam(index)))
      for (int child = 0; child < set->getParamCount(); ++child)
        curves.emplace_back(
            name + "." + QString::fromStdString(set->getParamName(child)),
            dynamic_cast<TDoubleParam*>(set->getParam(child).getPointer()));
    for (const auto& [channel, curve] : curves) {
      if (!curve) continue;
      Image& image = images[channel];
      for (int key = 0; key < curve->getKeyframeCount(); ++key)
        image.keys.push_back(curve->getKeyframe(key));
      image.defaultValue = curve->getDefaultValue();
    }
  }
  return images;
}

bool sameImages(const std::map<QString, Image>& a,
                const std::map<QString, Image>& b) {
  if (a.size() != b.size()) return false;
  for (const auto& [channel, image] : a)
    if (!b.count(channel) || !sameImage(image, b.at(channel))) return false;
  return true;
}

// FXR-07 #4, the frame-reset clause ("Frame reset, unlink and undo preserve
// unrelated keys and metadata"): deleting the value key at frame 0 live
// removes that key only. The value's other keys keep frame, value,
// interpolation, step and handles and its default stays; every other
// channel of the effect (the color's red and green keys, brightness, fade)
// keeps its keys and default; the linked twin reads the same curves. Undo
// restores the key and Redo removes it again, nothing else changing.
void frameResetKeepsUnrelatedKeys() {
  const auto before = channelImages(findFx(glowName));
  require(before.at("color.Red").keys.size() == 2 &&
              before.at("color.Green").keys.size() == 1 &&
              before.at("value").keys.size() == 5,
          "The frame-reset fixture lacks its keys");
  const QJsonObject result =
      liveWrite("animation.delete_keys", glowName, {{"frames", QJsonArray{0}}});
  const auto after                  = channelImages(findFx(glowName));
  std::map<QString, Image> expected = before;
  expected["value"].keys.erase(expected["value"].keys.begin());
  require(result.value("changed").toBool() && sameImages(after, expected),
          "Deleting an effect key changed other keys, channels or defaults");
  require(sameImages(channelImages(findFx(twinName)), after),
          "The linked twin does not read the reset curves");
  undoOnce();
  require(sameImages(channelImages(findFx(glowName)), before),
          "Undo of an effect key delete did not restore every channel");
  TUndoManager::manager()->redo();
  require(sameImages(channelImages(findFx(glowName)), after),
          "Redo of an effect key delete changed another key or channel");
  undoOnce();
  probes["fxr07_frame_reset"] =
      QJsonObject{{"deleted_frame", 0},
                  {"channels_compared", int(before.size())},
                  {"unrelated_keys_kept", true}};
}

// --------------------------------------------- the person's context (R-X1)

// The person's current FX is a member of the edited group; no live edit,
// Undo or Redo switches it.
void currentFxKept() {
  TFxHandle* handle = TApp::instance()->getCurrentFx();
  TFx* person       = findFx(twinName);
  handle->setFx(person);
  int switched                       = 0;
  const QMetaObject::Connection seen = QObject::connect(
      handle, &TFxHandle::fxSwitched, [&switched]() { ++switched; });
  LiveSheetTest::Session session;
  const auto kept = [&](const char* when) {
    require(handle->getFx() == person && switched == 0 &&
                Live::isCurrentFx(session.state(), person),
            when);
  };
  session.write("live.animation.set_keys",
                target(handleOf(session, glowName),
                       {{"keys", QJsonArray{linearKey(60, 5)}}}));
  kept("A live effect key edit moved the person's current FX");
  undoOnce();
  kept("Undo of a live effect key edit moved the person's current FX");
  TUndoManager::manager()->redo();
  kept("Redo of a live effect key edit moved the person's current FX");
  undoOnce();
  QObject::disconnect(seen);
  handle->setFx(nullptr);
}

// ------------------------------------------------------------ P-LS11 again

QString digestOf(const std::function<void()>& route,
                 const std::function<void()>& back) {
  const LiveSheetTest::History at = LiveSheetTest::history();
  route();
  const QString digest = LiveSheetTest::savedDigest();
  const int steps      = LiveSheetTest::history().index - at.index;
  for (int step = 0; step < steps; ++step) undoOnce();
  if (steps == 0 && back) back();
  return digest;
}

// P-LS11 on an effect channel: the live result is the same under every
// keyframe type and animation step preference; KeyframeSetter's route is
// recorded against it (the editor's own route reads the preferences).
void preferences() {
  KeptPreferences kept;
  const QString fixture = LiveSheetTest::savedDigest();
  QJsonObject records;
  for (const Case& edit : cases()) {
    QString live;
    QJsonObject editor;
    for (int type : {1, 2, 3, 4})
      for (int step : {1, 4}) {
        setPreferences(type, step);
        const QString digest = digestOf(
            [&]() { liveWrite(edit.tool, glowName, edit.fields); }, nullptr);
        require(live.isEmpty() || digest == live,
                "A live effect key edit depended on the keyframe preferences");
        live = digest;
        editor[QString("type_%1_step_%2").arg(type).arg(step)] =
            digestOf(edit.editor, edit.restore) == live;
      }
    records[edit.tool] = editor;
  }
  require(LiveSheetTest::savedDigest() == fixture,
          "The effect preference cases did not undo to the fixture");
  probes["fx_keyframe_setter_equal_by_preference"] = records;
}

// P-LS11 on an effect channel of a linked group: LiveCurveUndo exactness over
// generated edits made through either member.
void generatedEdits() {
  std::mt19937 random(17);
  const auto pick = [&](int low, int high) {
    return std::uniform_int_distribution<int>(low, high)(random);
  };
  int applied = 0, refused = 0;
  for (int attempt = 0; attempt < 60; ++attempt) {
    TDoubleParam* curve = glowValue();
    const int frame     = int(
        curve->keyframeIndexToFrame(pick(0, curve->getKeyframeCount() - 1)));
    QJsonObject fields;
    QString tool;
    switch (pick(0, 3)) {
    case 0:
      tool   = "animation.set_keys";
      fields = {
          {"keys", QJsonArray{QJsonObject{
                       {"frame", pick(0, 70)},
                       {"value", pick(0, 800) / 4.0},
                       {"interpolation", pick(0, 1) ? "linear" : "constant"},
                       {"step", pick(1, 3)}}}}};
      break;
    case 1:
      tool   = "animation.delete_keys";
      fields = {{"frames", QJsonArray{frame}}};
      break;
    case 2:
      tool   = "animation.move_keys";
      fields = {{"frames", QJsonArray{frame}},
                {"frame_offset", pick(-3, 3)},
                {"value_offset", pick(-20, 20)}};
      break;
    default:
      tool   = "animation.duplicate_keys";
      fields = {{"frames", QJsonArray{frame}}, {"frame_offset", pick(1, 25)}};
    }
    const QString before = LiveSheetTest::savedDigest();
    try {
      liveWrite(tool, attempt % 2 ? twinName : glowName, fields);
    } catch (const Error&) {
      ++refused;
      require(LiveSheetTest::savedDigest() == before,
              "A refused generated effect key edit changed the scene");
      continue;
    }
    const QString after = LiveSheetTest::savedDigest();
    undoOnce();
    require(LiveSheetTest::savedDigest() == before,
            "Undo of a generated live effect key edit was not exact");
    TUndoManager::manager()->redo();
    require(LiveSheetTest::savedDigest() == after,
            "Redo of a generated live effect key edit was not exact");
    ++applied;
  }
  probes["fx_generated_edits"] =
      QJsonObject{{"applied_and_exact", applied}, {"refused", refused}};
  require(applied >= 15, "Too few generated effect key edits applied");
}

// ------------------------------------------------------------- the rest

// R-U4: an effect key edit that changes nothing adds nothing; graph_delta is
// null as the live FX tools report it.
void unchangedEditsAddNothing() {
  const LiveSheetTest::History at = LiveSheetTest::history();
  const QJsonObject results[]     = {
      liveWrite("animation.move_keys", glowName, {{"frames", QJsonArray{10}}}),
      liveWrite("animation.set_keys", twinName,
                {{"keys", QJsonArray{linearKey(40, 60)}}})};
  for (const QJsonObject& result : results)
    require(!result.value("changed").toBool() &&
                result.value("graph_delta").isNull() &&
                LiveSheetTest::history() == at,
            "A live effect key edit that changes nothing added an entry");
}

// P-LS12 on an effect channel of a linked pair: the time of set_keys in the
// domain tool by key count; R-T3: the receipt stays within 4096 bytes.
double setKeysMs(int count, QJsonObject* result) {
  QJsonArray keys;
  for (int frame = 100; frame < 100 + count; ++frame)
    keys.append(linearKey(frame, frame % 7));
  LiveSheetTest::Session session;
  const QJsonObject params =
      session.params(target(handleOf(session, glowName), {{"keys", keys}}));
  QElapsedTimer timer;
  timer.start();
  *result =
      Live::runDomainTool(session.state(), "live.animation.set_keys", params);
  const double ms = double(timer.nsecsElapsed()) / 1e6;
  undoOnce();
  return ms;
}

void receiptIsBounded() {
  QJsonObject timings, result;
  for (int count : {64, 128, 256, 512})
    timings[QString::number(count)] = setKeysMs(count, &result);
  probes["fx_set_keys_ms_by_keys"] = timings;
  const int bytes =
      int(QJsonDocument(result).toJson(QJsonDocument::Compact).size());
  probes["fx_receipt_bytes"] = bytes;
  require(bytes <= 4096 && !result.value("keys_complete").toBool() &&
              result.value("key_count").toInt() == 517 &&
              result.value("graph_delta").isObject(),
          "A long effect curve's result was not a bounded receipt");
}

// R-O3 on an effect channel: each key tool waits for the FX gestures (a
// schematic node or link drag, an FX Settings slider, a function spreadsheet
// press) with the live FX tools' reasons, and passes once the gesture ends.
QString refusedWhileHeld(const LiveSheetTest::FxGesture& gesture,
                         const Case& edit) {
  buildEffectScene();
  LiveSheetTest::Session session;
  const QString tool                  = "live." + edit.tool;
  const std::function<void()> release = gesture.press(findFx(glowName));
  const QJsonObject params =
      session.params(target(handleOf(session, glowName), edit.fields));
  const LiveSheetTest::History before = LiveSheetTest::history();
  QString detail                      = "admitted";
  try {
    Live::runDomainTool(session.state(), tool, params);
  } catch (const Error& error) {
    detail =
        error.code + ":" +
        error.details.value("reasons").toVariant().toStringList().join(",");
  }
  const bool unchanged = LiveSheetTest::history() == before;
  release();
  if (detail != "gui_busy:" + gesture.reason || !unchanged)
    throw std::runtime_error((tool + " on an effect channel during " +
                              gesture.name + " was not refused as " +
                              gesture.reason + ": " + detail)
                                 .toStdString());
  session.write(tool, target(handleOf(session, glowName), edit.fields));
  return detail;
}

void busyGestures() {
  QJsonObject seen;
  for (const LiveSheetTest::FxGesture& gesture : LiveSheetTest::fxGestures()) {
    QJsonObject tools;
    for (const Case& edit : cases())
      tools[edit.tool] = refusedWhileHeld(gesture, edit);
    seen[gesture.name] = tools;
  }
  LiveSheetTest::closeFxGesturePanels();
  TApp::instance()->getCurrentFx()->setFx(nullptr);
  probes["busy_gestures"] = seen;
}

void writeProbes() {
  std::cout
      << "mcp-live-curves-fx: "
      << QJsonDocument(probes).toJson(QJsonDocument::Compact).toStdString()
      << std::endl;
  LiveSheetTest::keepScene("curves-fx-final");
}

}  // namespace

void runNativeLiveCurvesFxTests() {
  probes = {};
  busyGestures();
  std::cout << "mcp-live-curves-fx busy gestures PASS" << std::endl;
  buildEffectScene();
  generatedEdits();
  std::cout << "mcp-live-curves-fx generated edits PASS" << std::endl;
  buildEffectScene();
  preferences();
  for (const Case& edit : cases()) {
    threeWays(edit);
    agentUndoOwnedOnly(edit);
    staleRejected(edit);
    std::cout << "mcp-live-curves-fx " << edit.tool.toStdString() << " PASS"
              << std::endl;
  }
  linkedGroup();
  frameResetKeepsUnrelatedKeys();
  currentFxKept();
  unchangedEditsAddNothing();
  boundsRefused();
  curveLockRefused();
  sharedCurveRefused();
  receiptIsBounded();
  buildEffectScene();
  profileRefused();
  lockedMemberColumn();
  writeProbes();
  std::cout << "mcp-live-curves-fx-native: PASS" << std::endl;
}

namespace {

// The person's edit of the SDK journey (tools/mcp/fixtures/live-curves.mjs):
// a key on the journey scene's "Live keyed blur" value at frame 30, no undo.
void journeyPersonFxEdit() {
  TFx* blur           = findFx(L"Live keyed blur");
  TDoubleParam* value = channelOf(blur, "value");
  value->setValue(30, 7);
  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
}

}  // namespace

LivePhases liveCurvesFxPhases() {
  return {{"curves-person-fx-edit", journeyPersonFxEdit}};
}
