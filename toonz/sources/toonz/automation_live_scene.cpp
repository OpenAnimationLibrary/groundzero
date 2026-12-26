#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_fx.h"
#include "automation_live_history.h"
#include "automation_live_limits.h"
#include "automation_live_snapshot.h"
#include "automation_live_w6.h"
#include "automation_animation.h"
#include "automation_expression.h"
#include "automation_expression_graph.h"
#include "automation_expression_scan.h"
#include "automation_live_sheet.h"
#include "automation_live_intake.h"

#include "tapp.h"
#include "tdoubleparam.h"
#include "tfxattributes.h"
#include "tnotanimatableparam.h"
#include "toutputproperties.h"
#include "tparamcontainer.h"
#include "tparamset.h"
#include "tundo.h"
#include "tunit.h"
#include "toonz/fxdag.h"
#include "toonz/levelset.h"
#include "toonz/sceneproperties.h"
#include "toonz/tcamera.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/tfxhandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshzeraryfxcolumn.h"

#include <QCryptographicHash>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSet>
#include <QThread>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <unordered_map>

namespace GroundzeroAutomation {
namespace Live {
namespace {

constexpr int MaxIssued = 4096;
// Parameter identities kept for one membership before they are renumbered
// (which only makes earlier fingerprints stale).
constexpr int MaxParameterIdentities =
    4 * (MaxStageObjects * MaxStageChannels + MaxFxParameters);

void limit(bool exceeded, const QString& message) {
  if (exceeded) throw Error("resource_limit", message);
}

// For a literal message: the check runs per curve key, name and parameter, so
// the message is not built unless it is thrown.
void limit(bool exceeded, const char* message) {
  if (exceeded) throw Error("resource_limit", QString::fromUtf8(message));
}

void guiThread() {
  if (!QCoreApplication::instance() ||
      QThread::currentThread() != QCoreApplication::instance()->thread())
    throw Error("gui_busy",
                "Native live scene access requires the GUI thread.");
}

QString text(const std::string& value) {
  limit(value.size() > 4096, "Native metadata string exceeds 4096 bytes.");
  return QString::fromStdString(value);
}

QString text(const std::wstring& value) {
  limit(value.size() > 4096, "Native metadata string exceeds 4096 characters.");
  return QString::fromStdWString(value);
}

double finite(double value) {
  if (!std::isfinite(value))
    throw Error("unsupported_target",
                "Native metadata contains a nonfinite number.");
  return value;
}

void point(SnapshotWriter& writer, const char* key, const TPointD& value) {
  writer.array(key, [&]() {
    writer.number(nullptr, finite(value.x));
    writer.number(nullptr, finite(value.y));
  });
}

// One member of a snapshot section: its handle, its native identity and
// where its digested bytes start.
struct MemberRecord final {
  QString id;
  const void* identity;
  int start;
};

struct ReadBudget final {
  QElapsedTimer timer;
  int parameters = 0;
  int keys       = 0;
  // A parameter once for each owner that read it.
  std::vector<TParam*> owners;
  QJsonArray reasons;
  // The members of the section being written (a level, column, stage object
  // or FX each) and where each one's bytes start; with `only`, the members
  // to write.
  std::vector<MemberRecord> members;
  const QSet<QString>* only = nullptr;
  int deadline;
  int calls = 0;
  explicit ReadBudget(int milliseconds = FingerprintDeadlineMs)
      : deadline(milliseconds) {
    timer.start();
  }
  // Reads the clock every 32nd call: the snapshot calls it per item.
  void check() {
    if (++calls % 32 != 1) return;
    if (timer.elapsed() >= deadline)
      throw Error("deadline_exceeded",
                  QString("Live inspection exceeded its %1 ms traversal "
                          "budget.")
                      .arg(deadline));
  }
  // Whether to write this member; records where its bytes start.
  bool member(const QString& id, const void* identity,
              const SnapshotWriter& writer) {
    if (only && !only->contains(id)) return false;
    members.push_back({id, identity, writer.bytes().size()});
    return true;
  }
  void unsupported(const QString& reason) {
    if (!reasons.contains(reason)) {
      limit(reasons.size() >= 64,
            "Live inspection has too many unsupported constructs.");
      reasons.append(reason);
    }
  }
};

// A key lists frame, value and type; every other field only when it differs
// from its native default (TDoubleKeyframe's constructor, and previous_type
// from the type of the key before, which the curve derives).
void writeKey(SnapshotWriter& writer, const TDoubleKeyframe& key,
              TDoubleKeyframe::Type previousType) {
  const QString file = key.m_fileParams.m_path.isEmpty()
                           ? QString()
                           : key.m_fileParams.m_path.getQString();
  limit(file.size() > 4096, "Native keyframe path exceeds 4096 characters.");
  writer.object(nullptr, [&]() {
    writer.number("frame", finite(key.m_frame));
    writer.number("value", finite(key.m_value));
    writer.integer("type", int(key.m_type));
    if (key.m_prevType != previousType)
      writer.integer("previous_type", int(key.m_prevType));
    if (!key.m_isKeyframe) writer.boolean("is_keyframe", false);
    if (key.m_step != 1) writer.integer("step", key.m_step);
    if (key.m_speedIn != TPointD()) point(writer, "speed_in", key.m_speedIn);
    if (key.m_speedOut != TPointD()) point(writer, "speed_out", key.m_speedOut);
    if (!key.m_linkedHandles) writer.boolean("linked_handles", false);
    if (!key.m_expressionText.empty())
      writer.string("expression", text(key.m_expressionText));
    if (!file.isEmpty()) writer.string("file", file);
    if (key.m_fileParams.m_fieldIndex != 0)
      writer.integer("file_field", key.m_fileParams.m_fieldIndex);
    if (!key.m_unitName.empty())
      writer.string("unit_name", text(key.m_unitName));
    if (key.m_similarShapeOffset != 0)
      writer.number("similar_shape_offset", finite(key.m_similarShapeOffset));
  });
}

void writeDisplayUnit(SnapshotWriter& writer, TDoubleParam* curve) {
  // Marked: a length unit follows the output camera's dpi, so a camera
  // edit changes it on every curve (EditScope::markedParts).
  writer.marked("display_unit", [&]() {
    writer.object("display_unit", [&]() {
      if (!curve->getMeasure() || !curve->getMeasure()->getCurrentUnit())
        return;
      const auto* unit = curve->getMeasure()->getCurrentUnit();
      writer.string("name", text(unit->getDefaultExtension()));
      writer.number("zero", finite(unit->convertTo(0)));
      writer.number("one", finite(unit->convertTo(1)));
    });
  });
}

void writeChoices(SnapshotWriter& writer, TDoubleParam* curve) {
  const auto& values = curve->getUIChoices();
  limit(values.size() > 256,
        "Native scalar choice schema exceeds 256 entries.");
  writer.array("choices", [&]() {
    for (const auto& value : values) writer.string(nullptr, text(value));
  });
}

bool expressionKey(const TDoubleKeyframe& key) {
  return key.m_type == TDoubleKeyframe::Expression ||
         key.m_type == TDoubleKeyframe::SimilarShape;
}

bool namesEffect(const ExpressionScan& scan) {
  for (const ExpressionReference& reference : scan.references)
    if (reference.object == ExpressionReference::Object::Fx) return true;
  return false;
}

// AM-LC-2-2: expression and similar-shape keys are present data on a stage
// base channel whose keys the detached expression profile admits (its scan,
// its curve check and, for a key that names an effect, the sheet's own
// resolution: the grammar the curve carries, as expression.validate reads it,
// W8-28); anywhere else they leave the profile, as before.
bool expressionsAdmitted(const TDoubleParam& curve, CyclePolicy cycles,
                         int stageChannel) {
  if (stageChannel < 0 || !expressionChannel(stageChannel)) return false;
  for (int index = 0; index < curve.getKeyframeCount(); ++index) {
    const TDoubleKeyframe& key = curve.getKeyframe(index);
    if (!expressionKey(key)) continue;
    const ExpressionScan scan = scanExpression(key.m_expressionText);
    if (!scan.admitted()) return false;
    if (namesEffect(scan) &&
        !nativeSyntaxCorrect(curve.getGrammar(), key.m_expressionText))
      return false;
  }
  return animationUnsupportedReason(
             curve, cycles, {true, expressionUnits(stageChannel), nullptr})
      .isEmpty();
}

// Whether a curve the profile reads names a reason: Profile for the curves
// live tools edit, Present for W6 curves no live tool edits (offset layers,
// time remaps, Plastic), which are covered and never a reason.
enum class CurveRule { Profile, Present };

// The fields of one curve record, written into the current object. Counts
// its keys; the caller counts its owner and its parameter budget.
void writeCurve(SnapshotWriter& writer, TDoubleParam* curve, ReadBudget& budget,
                CyclePolicy cycles = CyclePolicy::Refuse, int stageChannel = -1,
                CurveRule rule = CurveRule::Profile) {
  budget.check();
  budget.keys += curve->getKeyframeCount();
  if (budget.keys > MaxCurveKeys)
    limit(true,
          QString("Live inspection exceeds %1 curve keys.").arg(MaxCurveKeys));
  // The scene leaves the qualified profile only for keys no detached tool
  // reads (AM-LS-2, AM-LC-2-2).
  bool readableKeys   = true;
  bool expressionKeys = false;
  writer.string("type", "double");
  writer.number("default", finite(curve->getDefaultValue()));
  writer.string("measure", text(curve->getMeasureName()));
  writer.boolean("locked", curve->isEditorLocked());
  writer.boolean("cycle", curve->isCycleEnabled());
  writeDisplayUnit(writer, curve);
  writeChoices(writer, curve);
  writer.boolean("checkbox", curve->isUICheckbox());
  writer.array("keys", [&]() {
    auto previous = TDoubleKeyframe::None;
    for (int index = 0; index < curve->getKeyframeCount(); ++index) {
      budget.check();
      const auto& key = curve->getKeyframe(index);
      if (expressionKey(key))
        expressionKeys = true;
      else
        readableKeys &= readableKey(key);
      writeKey(writer, key, previous);
      previous = key.m_type;
    }
  });
  double minimum, maximum, step;
  if (curve->getValueRange(minimum, maximum, step))
    writer.array("range", [&]() {
      writer.number(nullptr, finite(minimum));
      writer.number(nullptr, finite(maximum));
      writer.number(nullptr, finite(step));
    });
  if (rule == CurveRule::Present) return;
  // A cycle leaves the qualified scene only where the detached tools refuse
  // one (stageChannelCyclePolicy).
  const bool admitted =
      readableKeys &&
      (!curve->isCycleEnabled() || cycles == CyclePolicy::Allow) &&
      (!expressionKeys || expressionsAdmitted(*curve, cycles, stageChannel));
  if (!admitted)
    budget.unsupported("A curve has unsupported interpolation or cycling.");
}

// The core's traversal for the W6 writers (automation_live_w6.h).
W6Reader w6Reader(SnapshotWriter& writer, ReadBudget& budget) {
  return {writer,
          [&writer, &budget](TDoubleParam* curve) {
            writeCurve(writer, curve, budget, CyclePolicy::Allow, -1,
                       CurveRule::Present);
          },
          [&budget]() { budget.check(); }};
}

QString jsonDigest(const QJsonObject& value) {
  return sha256Hex(QJsonDocument(value).toJson(QJsonDocument::Compact));
}

// Issued handles by id, and the id of each native object (a snapshot looks
// one up per member and per exposure, so the lookup is not a scan).
template <typename T>
struct Handles final {
  std::map<QString, TSmartPointerT<T>> ids;
  std::unordered_map<const T*, QString> pointers;
  void clear() {
    ids.clear();
    pointers.clear();
  }
};

template <typename T>
QString identity(Handles<T>& handles, T* object, int& issued) {
  if (!object) return {};
  const auto found = handles.pointers.find(object);
  if (found != handles.pointers.end()) return found->second;
  limit(issued >= MaxHandles,
        QString("Live scene membership exhausted its %1 native handles.")
            .arg(MaxHandles));
  const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
  handles.ids.emplace(id, TSmartPointerT<T>(object));
  handles.pointers.emplace(object, id);
  ++issued;
  return id;
}

template <typename T>
T* resolve(const Handles<T>& handles, const QString& id) {
  const auto found = handles.ids.find(id);
  if (found == handles.ids.end())
    throw Error(
        "target_deleted",
        "Native target is unknown or retired; inspect the current scene.");
  return found->second.getPointer();
}

// A parameter's identity inside the fingerprint. Parameters are never
// addressed by a client, so they take no handle: a number held with the
// parameter, which keeps its address from being reused while it is known.
struct ParameterIdentity final {
  TSmartPointerT<TParam> parameter;
  quint64 serial;
};

}  // namespace

// What one issued fingerprint covered, to explain a later stale edit.
struct IssuedFingerprint final {
  QString content;
};

// A section's digested bytes as last read, with their digest: a section
// whose bytes did not change is not hashed again.
struct DigestedBytes final {
  QByteArray bytes;
  QString digest;
};

// The same for each member of the section, by native identity: an edit to
// one member hashes that member, not the section.
struct DigestedSection final {
  QByteArray bytes;
  QString digest;
  std::map<const void*, DigestedBytes> members;
};

struct Snapshot;

class SceneState final {
public:
  QString instance;
  ToonzScene* scene = nullptr;
  TXsheet* sheet    = nullptr;
  std::shared_ptr<void> lease;
  quint64 epoch        = 0;
  quint64 serial       = 0;
  quint64 binding      = 0;
  quint64 historyReset = 0;
  quint64 historySeen  = 0;
  // The native membership generations last seen, and the members they had.
  QString generations;
  // Every object of the stage tree at the last observation, document member
  // or not, to tell the editor's lazy creations from a member that left.
  std::set<const TStageObject*> treeObjects;
  QString membership;
  QString observed;
  QString caller;
  QList<LiveRoot> roots;
  std::shared_ptr<OwnedEntries> owned;
  bool started = false;
  int issued   = 0;
  Handles<TStageObject> objects;
  Handles<TFx> effects;
  Handles<TFx> nativeEffects;
  Handles<TXshLevel> levels;
  Handles<TXshColumn> columns;
  std::unordered_map<TParam*, ParameterIdentity> parameters;
  quint64 nextParameter = 0;
  std::map<QString, IssuedFingerprint> fingerprints;
  QJsonArray reasons;
  std::map<QString, DigestedSection> digested;
  // The snapshot a write's freshness check read, for the scope check of the
  // same call, and the one its scope check read after the edit, for the
  // call's after-fingerprint while the scene binding and every native
  // membership are as they were then (`verifiedAt`). Handles that retired
  // since (`retirements`) leave its sections as read: they digest members
  // by identity; only the digests over the sections are made again.
  std::shared_ptr<Snapshot> admitted;
  std::shared_ptr<Snapshot> verified;
  QString verifiedAt;
  quint64 verifiedRetirements = 0;
  quint64 retirements         = 0;

  explicit SceneState(QString id)
      : instance(std::move(id)), owned(std::make_shared<OwnedEntries>()) {}
  void retire() {
    fingerprints.clear();
    objects.clear();
    effects.clear();
    nativeEffects.clear();
    parameters.clear();
    levels.clear();
    columns.clear();
    observed.clear();
    admitted.reset();
    ++retirements;
    // R-S4: the budget bounds the handles that exist, not those retired.
    issued = 0;
    ++serial;
  }
  QString objectId(TStageObject* value) {
    return identity(objects, value, issued);
  }
  QString fxId(TFx* value) { return identity(effects, value, issued); }
  QString nativeFxId(TFx* value) {
    return identity(nativeEffects, value, issued);
  }
  quint64 parameterSerial(TParam* value) {
    const auto found = parameters.find(value);
    if (found != parameters.end()) return found->second.serial;
    parameters.emplace(value, ParameterIdentity{TSmartPointerT<TParam>(value),
                                                ++nextParameter});
    return nextParameter;
  }
  QString levelId(TXshLevel* value) { return identity(levels, value, issued); }
  QString columnId(TXshColumn* value) {
    return identity(columns, value, issued);
  }
};

namespace {

void availableGeneration(std::uint64_t generation) {
  limit(generation == std::numeric_limits<std::uint64_t>::max(),
        "A native lifecycle generation is exhausted; restart the editor.");
}

QString generations(SceneState& state) {
  auto* graph = state.sheet->getFxDag();
  const std::uint64_t values[] = {
      state.sheet->getStageObjectTree()->membershipGeneration(),
      graph->getInternalFxs()->membershipGeneration(),
      graph->getTerminalFxs()->membershipGeneration(),
      state.sheet->columnGeneration(),
      state.scene->getLevelSet()->membershipGeneration(),
      graph->outputGeneration()};
  QStringList parts;
  for (const auto value : values) {
    availableGeneration(value);
    parts.append(QString::number(qulonglong(value)));
  }
  return parts.join(':');
}

// Moves when the scene binding or a native membership generation moves.
QString scopeStamp(SceneState& state) {
  return QString::number(state.epoch) + "/" + generations(state);
}

// A stage object belongs to the document unless it is the object of a column
// the root sheet does not have: the editor creates those lazily (painting an
// empty Xsheet column does) and never saves them (TStageObjectTree::saveData).
bool documentObject(const TXsheet& sheet, const TStageObjectId& id) {
  return !id.isColumn() || id.getIndex() < sheet.getColumnCount();
}

template <typename T>
void addMember(QByteArray& bytes, const T* member) {
  bytes.append(reinterpret_cast<const char*>(&member), sizeof member);
}

// The members the snapshot covers, by identity and position. Handles retire
// when it changes (R-S4), not when a native generation moves for a member
// the document does not have.
QString memberSignature(SceneState& state) {
  QByteArray bytes;
  auto* tree = state.sheet->getStageObjectTree();
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    auto* object = tree->getStageObject(index);
    if (!documentObject(*state.sheet, object->getId())) continue;
    bytes.append(object->getId().toString().c_str()).append('\0');
    addMember(bytes, object);
  }
  bytes.append(tree->getCurrentCameraId().toString().c_str()).append('\0');
  bytes.append(tree->getCurrentPreviewCameraId().toString().c_str())
      .append('\0');
  for (int index = 0; index < tree->getSplineCount(); ++index)
    addMember(bytes, tree->getSpline(index));
  for (int index = 0; index < state.sheet->getColumnCount(); ++index)
    addMember(bytes, state.sheet->getColumn(index));
  auto* graph = state.sheet->getFxDag();
  for (auto* set : {graph->getInternalFxs(), graph->getTerminalFxs()}) {
    bytes.append('|');
    for (int index = 0; index < set->getFxCount(); ++index)
      addMember(bytes, set->getFx(index));
  }
  for (int index = 0; index < graph->getOutputFxCount(); ++index)
    addMember(bytes, graph->getOutputFx(index));
  addMember(bytes, graph->getCurrentOutputFx());
  auto* levels = state.scene->getLevelSet();
  for (int index = 0; index < levels->getLevelCount(); ++index)
    addMember(bytes, levels->getLevel(index));
  return snapshotDigest(bytes);
}

std::set<const TStageObject*> stageObjectSet(SceneState& state) {
  std::set<const TStageObject*> result;
  auto* tree = state.sheet->getStageObjectTree();
  for (int index = 0; index < tree->getStageObjectCount(); ++index)
    result.insert(tree->getStageObject(index));
  return result;
}

// R-S4: owner membership changed only by the editor's lazy creation of
// objects for columns the sheet does not have: every other generation is
// as before, and the stage tree only gained such objects. Anything else (a
// member removed, even one that came back) retires the handles.
bool onlyLazyStageObjects(SceneState& state, const QString& current) {
  const QStringList before = state.generations.split(':');
  const QStringList now    = current.split(':');
  if (state.generations.isEmpty() || before.size() != now.size()) return false;
  for (int index = 1; index < now.size(); ++index)
    if (before.at(index) != now.at(index)) return false;
  auto* tree = state.sheet->getStageObjectTree();
  int kept = 0, created = 0;
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    TStageObject* object = tree->getStageObject(index);
    if (state.treeObjects.count(object))
      ++kept;
    else if (documentObject(*state.sheet, object->getId()))
      return false;
    else
      ++created;
  }
  // Each creation advances the tree's generation once; a removal and
  // reinsertion of the same object advances it with nothing created.
  const qulonglong moved = now.at(0).toULongLong() - before.at(0).toULongLong();
  return kept == int(state.treeObjects.size()) && moved == qulonglong(created);
}

// P-LC-7: the editor gives a column its stage object the first time anything
// asks for it; creating them here, as the Xsheet does when it paints, keeps
// that creation out of every later observation. It adds no undo entry and
// does not dirty the scene.
void materializeColumnObjects(TXsheet* sheet) {
  if (TUndoManager::manager()->isBusy()) return;
  for (int index = 0; index < sheet->getColumnCount(); ++index)
    if (sheet->getColumn(index))
      sheet->getStageObject(TStageObjectId::ColumnId(index));
}

bool bindingChanged(const SceneState& state, TSceneHandle* handle) {
  return state.binding != handle->bindingGeneration() ||
         state.historyReset != TUndoManager::manager()->resetGeneration() ||
         state.scene != handle->getScene() ||
         (state.scene && state.sheet != state.scene->getTopXsheet());
}

void observeHistory(SceneState& state, quint64 generation) {
  if (state.historySeen == generation) return;
  state.historySeen = generation;
  ++state.serial;
  if (!state.observed.isEmpty()) {
    state.observed.clear();
    state.reasons = {
        "Native history changed; inspect the current metadata again."};
  }
}

void refresh(SceneState& state) {
  guiThread();
  auto* handle  = TApp::instance()->getCurrentScene();
  auto* history = TUndoManager::manager();
  availableGeneration(handle->bindingGeneration());
  availableGeneration(history->resetGeneration());
  availableGeneration(history->changeGeneration());
  observeHistory(state, history->changeGeneration());
  if (bindingChanged(state, handle)) {
    state.retire();
    state.binding      = handle->bindingGeneration();
    state.historyReset = history->resetGeneration();
    state.lease        = handle->retainScene();
    state.scene        = handle->getScene();
    // R-O8: the root sheet, also while the person is inside a sub-xsheet.
    state.sheet = state.scene ? state.scene->getTopXsheet() : nullptr;
    state.generations.clear();
    state.membership.clear();
    state.issued  = 0;
    state.reasons = {"Inspect the current scene before editing."};
    ++state.epoch;
  }
  if (!state.sheet) return;
  materializeColumnObjects(state.sheet);
  const QString current = generations(state);
  if (current == state.generations) return;
  const bool lazyOnly   = onlyLazyStageObjects(state, current);
  state.generations     = current;
  state.treeObjects     = stageObjectSet(state);
  const QString members = memberSignature(state);
  if (lazyOnly && members == state.membership) return;
  state.retire();
  state.membership = members;
  state.reasons    = {"Native owner membership changed; inspect again."};
}

}  // namespace

void requireEpoch(SceneState& state, const QJsonObject& params) {
  refresh(state);
  if (params.contains("instance_id") &&
      params.value("instance_id") != state.instance)
    throw Error("scene_changed",
                "The target belongs to another live instance.");
  if (TUndoManager::manager()->isBusy())
    throw Error("gui_busy",
                "Native undo history is executing or has an open block.",
                {{"reasons", QJsonArray{"native_history"}}});
  if (!state.scene ||
      requiredString(params, "scene_epoch") != QString::number(state.epoch))
    throw Error("scene_changed",
                "The editor scene changed; inspect its current epoch.");
}

void requireWritable(SceneState& state, const QJsonObject& params) {
  requireEpoch(state, params);
  if (questionPending(state))
    throw Error("gui_busy",
                "A question to the person is open in the Live Automation "
                "panel; live writes wait for their answer.",
                {{"reasons", QJsonArray{"awaiting_person"}}});
  if (TApp::instance()->getCurrentXsheet()->getXsheet() != state.sheet)
    throw Error("gui_busy",
                "The person is inside a sub-xsheet; live writes wait for the "
                "root sheet.",
                {{"reasons", QJsonArray{"sub_xsheet_open"}}});
}

namespace {

void writeCameraSize(SnapshotWriter& writer, const TCamera* camera) {
  writer.integer("width_px", camera->getRes().lx);
  writer.integer("height_px", camera->getRes().ly);
  writer.number("width_in", finite(camera->getSize().lx));
  writer.number("height_in", finite(camera->getSize().ly));
}

void writeScene(SceneState& state, SnapshotWriter& writer) {
  auto* tree   = state.sheet->getStageObjectTree();
  auto* object = tree->getStageObject(tree->getCurrentCameraId(), false);
  if (!object || !object->getCamera())
    throw Error("unsupported_target", "The active native camera is missing.");
  writer.object("scene", [&]() {
    writer.string("name", text(state.scene->getSceneName()));
    writer.viewOnly("dirty",
                    TApp::instance()->getCurrentScene()->getDirtyFlag());
    writer.number("fps", finite(state.scene->getProperties()
                                    ->getOutputProperties()
                                    ->getFrameRate()));
    writer.object("camera", [&]() {
      writer.handle("object_id", object, state.objectId(object));
      writeCameraSize(writer, object->getCamera());
    });
  });
}

void writeLevels(SceneState& state, SnapshotWriter& writer,
                 ReadBudget& budget) {
  auto* levels = state.scene->getLevelSet();
  limit(levels->getLevelCount() > MaxLevels,
        QString("Live inspection exceeds %1 levels.").arg(MaxLevels));
  writer.array("levels", [&]() {
    for (int index = 0; index < levels->getLevelCount(); ++index) {
      budget.check();
      auto* level    = levels->getLevel(index);
      if (!budget.member(state.levelId(level), level, writer)) continue;
      const int type = level->getType();
      const bool supported =
          type == PLI_XSHLEVEL || type == TZP_XSHLEVEL || type == OVL_XSHLEVEL;
      // AM-LC-2-2: W6 kinds are present; others leave the profile.
      const QString kind = liveLevelKind(*level);
      if (kind.isEmpty())
        budget.unsupported(
            "The root scene contains an unsupported level type.");
      writer.object(nullptr, [&]() {
        writer.handle("level_id", level, state.levelId(level));
        writer.string("name", text(level->getName()));
        writer.integer("native_type", type);
        writer.string("kind", kind.isEmpty() ? QString("unsupported") : kind);
        writer.integer("drawing_count", level->getFrameCount());
        writer.boolean("supported", supported);
        // The intake domain's level settings (R-S3, AM-LI-2).
        if (TXshSimpleLevel* simple = level->getSimpleLevel())
          writeLiveLevelProperties(writer, *simple);
        W6Reader reader = w6Reader(writer, budget);
        writeW6LevelFields(reader, *level);
      });
    }
  });
}

void writeColumns(SceneState& state, SnapshotWriter& writer,
                  ReadBudget& budget) {
  limit(
      state.sheet->getColumnCount() > MaxRootColumns,
      QString("Live inspection exceeds %1 root columns.").arg(MaxRootColumns));
  SnapshotReader reader;
  reader.check       = [&budget]() { budget.check(); };
  reader.unsupported = [&budget](const QString& reason) {
    budget.unsupported(reason);
  };
  writer.array("columns", [&]() {
    for (int index = 0; index < state.sheet->getColumnCount(); ++index) {
      budget.check();
      auto* column = state.sheet->getColumn(index);
      if (!column) continue;
      if (!budget.member(state.columnId(column), column, writer)) continue;
      if (liveColumnKind(*column).isEmpty())
        budget.unsupported("A root column has an unsupported native type.");
      writer.object(nullptr, [&]() {
        writer.integer("index", index);
        writer.handle("column_id", column, state.columnId(column));
        writer.boolean("locked", column->isLocked());
        writer.boolean("visible", column->isPreviewVisible());
        // Exposure runs and the sheet domain's column fields (AM-LS-1).
        writeSheetColumnFields(state, writer, *state.sheet, index, reader);
        W6Reader w6 = w6Reader(writer, budget);
        writeW6ColumnFields(w6, *column);
      });
    }
  });
}

const char* channelName(int index) {
  static const char* const names[] = {
      "rotation", "x",          "y",          "z",       "stacking_order",
      "scale_x",  "scale_y",    "scale",      "path",    "shear_x",
      "shear_y",  "rotation_x", "rotation_y", "focus_z", "aperture",
      "am_rotation_x", "am_rotation_y", "am_scale_z", "am_center_z"};
  static_assert(sizeof names / sizeof *names == MaxStageChannels,
                "One name per native stage channel");
  return names[index];
}

// A curve with no keys, no lock and no cycle is its default value at every
// frame; the rest of its record is the channel's (measure, range, unit).
bool plainCurve(TDoubleParam* curve) {
  return !curve->getKeyframeCount() && !curve->isEditorLocked() &&
         !curve->isCycleEnabled();
}

// Every channel's default in `channel_defaults`, and a full record in
// `curves` for each channel that is not plain (AM-LC-1-2).
void writeStageCurves(SnapshotWriter& writer, TStageObject* object,
                      ReadBudget& budget) {
  static_assert(TStageObject::T_ChannelCount == MaxStageChannels,
                "The stage channel count is declared in the limits");
  // Keep ordinary drawing snapshots unchanged. Spatial channels follow
  // the existing tilt and camera channels in the native enumeration.
  const int channelCount = object->hasSpatialChannelsInUse()
                               ? MaxStageChannels
                               : int(TStageObject::T_RotationX);
  writer.object("channel_defaults", [&]() {
    for (int index = 0; index < channelCount; ++index) {
      auto* curve = object->getParam(TStageObject::Channel(index));
      budget.owners.push_back(curve);
      writer.number(channelName(index), finite(curve->getDefaultValue()));
    }
  });
  writer.array("curves", [&]() {
    for (int index = 0; index < channelCount; ++index) {
      auto* curve = object->getParam(TStageObject::Channel(index));
      if (plainCurve(curve)) continue;
      writer.object(nullptr, [&]() {
        writer.string("channel", channelName(index));
        writeCurve(writer, curve, budget, stageChannelCyclePolicy(index),
                   index);
      });
    }
  });
}

void writeStage(SceneState& state, SnapshotWriter& writer, TStageObject* object,
                ReadBudget& budget) {
  TPointD center, offset;
  object->getCenterAndOffset(center, offset);
  auto* parent = state.sheet->getStageObjectTree()->getStageObject(
      object->getParent(), false);
  const auto id      = object->getId();
  const QString kind = id.isCamera()   ? "camera"
                       : id.isPegbar() ? "pegbar"
                                       : "other";
  writer.object(nullptr, [&]() {
    writer.handle("object_id", object, state.objectId(object));
    writer.string("kind", kind);
    writer.string("name", text(object->getName()));
    writer.handle("parent_id", parent, state.objectId(parent));
    writer.boolean("locked", object->isLocked());
    writer.object("camera", [&]() {
      if (object->getCamera()) writeCameraSize(writer, object->getCamera());
    });
    point(writer, "center", center);
    point(writer, "offset", offset);
    writer.string("handle", text(object->getHandle()));
    writer.string("parent_handle", text(object->getParentHandle()));
    writeStageCurves(writer, object, budget);
    // Group stack, cycle and full camera of the sheet domain (R-S3).
    writeSheetStageFields(writer, *object);
    // Paths, layers, controls, pins and Plastic, where present (AM-LC-2-2).
    W6Reader reader = w6Reader(writer, budget);
    writeW6StageFields(reader, *object);
  });
}

void writeStages(SceneState& state, SnapshotWriter& writer,
                 ReadBudget& budget) {
  auto* tree = state.sheet->getStageObjectTree();
  std::vector<TStageObject*> objects;
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    auto* object = tree->getStageObject(index);
    if (documentObject(*state.sheet, object->getId()))
      objects.push_back(object);
  }
  limit(int(objects.size()) > MaxStageObjects,
        QString("Live inspection exceeds %1 stage objects.")
            .arg(MaxStageObjects));
  writer.array("stage_objects", [&]() {
    for (auto* object : objects) {
      budget.check();
      if (!budget.member(state.objectId(object), object, writer)) continue;
      writeStage(state, writer, object, budget);
    }
  });
}

TFx* parameterFx(TFx* fx) {
  if (auto* wrapper = dynamic_cast<TZeraryColumnFx*>(fx))
    return wrapper->getZeraryFx();
  return fx;
}

std::set<TFx*> graphMembers(SceneState& state) {
  auto* graph = state.sheet->getFxDag();
  limit(graph->getInternalFxs()->getFxCount() > MaxFxNodes,
        QString("Live inspection exceeds %1 FX nodes.").arg(MaxFxNodes));
  limit(graph->getOutputFxCount() > MaxOutputFx,
        QString("Live inspection exceeds %1 output nodes.").arg(MaxOutputFx));
  std::set<TFx*> result;
  graph->getInternalFxs()->getFxs(result);
  result.insert(graph->getXsheetFx());
  for (int index = 0; index < graph->getOutputFxCount(); ++index)
    result.insert(graph->getOutputFx(index));
  for (int index = 0; index < state.sheet->getColumnCount(); ++index) {
    auto* column = state.sheet->getColumn(index);
    if (column && column->getFx()) result.insert(column->getFx());
  }
  return result;
}

void writeParameter(SnapshotWriter& writer, TParam* param, ReadBudget& budget,
                    int depth, CurveRule rule = CurveRule::Profile);

void writeGroup(SnapshotWriter& writer, TParamSet* group, ReadBudget& budget,
                int depth) {
  limit(depth >= 8 || group->getParamCount() > MaxFxParameters,
        "Native parameter group exceeds live inspection limits.");
  writer.string("type", "group");
  writer.array("children", [&]() {
    for (int index = 0; index < group->getParamCount(); ++index)
      writer.object(nullptr, [&]() {
        writer.string("name", text(group->getParamName(index)));
        writeParameter(writer, group->getParam(index).getPointer(), budget,
                       depth + 1);
      });
  });
}

// The fields of one FX parameter, written into the current object.
void writeParameter(SnapshotWriter& writer, TParam* param, ReadBudget& budget,
                    int depth, CurveRule rule) {
  budget.check();
  if (++budget.parameters > MaxFxParameters)
    limit(true, QString("Live inspection exceeds %1 FX parameters.")
                    .arg(MaxFxParameters));
  budget.owners.push_back(param);
  if (auto* curve = dynamic_cast<TDoubleParam*>(param)) {
    // A plain curve is its default; its range and unit are its FX type's.
    if (!plainCurve(curve))
      return writeCurve(writer, curve, budget, CyclePolicy::Refuse, -1, rule);
    writer.string("type", "double");
    return writer.number("default", finite(curve->getDefaultValue()));
  }
  if (auto* group = dynamic_cast<TParamSet*>(param))
    return writeGroup(writer, group, budget, depth);
  if (auto* value = dynamic_cast<TIntParam*>(param)) {
    writer.string("type", "integer");
    return writer.integer("value", value->getValue());
  }
  if (auto* value = dynamic_cast<TBoolParam*>(param)) {
    writer.string("type", "boolean");
    return writer.boolean("value", value->getValue());
  }
  if (auto* value = dynamic_cast<TEnumParam*>(param)) {
    writer.string("type", "enum");
    return writer.integer("value", value->getValue());
  }
  // AM-LC-2-2: types no live tool edits are covered and present.
  if (writeOpaqueParameter(writer, *param)) return;
  budget.unsupported("An FX parameter has an unsupported native type.");
  writer.string("type", "unsupported");
}

void writeFxParameters(SnapshotWriter& writer, TFx* fx, ReadBudget& budget) {
  auto* parameters = fx->getParams();
  // A level column's time remap curve (its column effect's timeRemap) is
  // present data (AM-LC-2-2): a loop remap cycles it.
  auto* column        = dynamic_cast<TLevelColumnFx*>(fx);
  const TParam* remap = column ? column->getTimeRemapParam() : nullptr;
  if (parameters->getParamCount() > MaxFxParameters)
    limit(true, QString("FX parameter count exceeds %1.").arg(MaxFxParameters));
  writer.array("parameters", [&]() {
    for (int index = 0; index < parameters->getParamCount(); ++index)
      writer.object(nullptr, [&]() {
        writer.string("name", text(parameters->getParamName(index)));
        writer.boolean("hidden", parameters->isParamHidden(index));
        TParam* param = parameters->getParam(index);
        writeParameter(
            writer, param, budget, 0,
            param == remap ? CurveRule::Present : CurveRule::Profile);
      });
  });
}

void writePorts(SceneState& state, SnapshotWriter& writer, TFx* fx,
                const std::set<TFx*>& members) {
  limit(fx->getInputPortCount() > 64, "An FX exceeds 64 native input ports.");
  writer.array("ports", [&]() {
    for (int index = 0; index < fx->getInputPortCount(); ++index) {
      auto* source = fx->getInputPort(index)->getFx();
      if (source && !members.count(source))
        throw Error("unsupported_target",
                    "An FX port refers outside the root graph.");
      writer.object(nullptr, [&]() {
        writer.string("name", text(fx->getInputPortName(index)));
        writer.handle("source_fx_id", source, state.fxId(source));
      });
    }
  });
}

bool structuralFx(TFx* fx, TFx* native, FxDag* graph) {
  if (fx == graph->getXsheetFx() || dynamic_cast<TOutputFx*>(fx)) return true;
  return dynamic_cast<TColumnFx*>(fx) && fx == native;
}

void writeFx(SceneState& state, SnapshotWriter& writer, TFx* fx,
             ReadBudget& budget, const std::set<TFx*>& members) {
  auto* native = parameterFx(fx);
  if (!native)
    throw Error("unsupported_target", "An FX wrapper has no native effect.");
  auto* graph          = state.sheet->getFxDag();
  // AM-LF-3: the shared detached profile, linked groups included.
  const bool supported =
      structuralFx(fx, native, graph) || fxTypeAdmitted(native);
  if (!supported)
    budget.unsupported("The root graph contains an unsupported FX type.");
  if (fx->getAttributes()->hasGlobalControl())
    budget.unsupported(
        "The root graph contains an unsupported global FX control.");
  writer.object(nullptr, [&]() {
    writer.handle("fx_id", fx, state.fxId(fx));
    writer.handle("native_identity", native, state.nativeFxId(native));
    writer.string("type", text(native->getFxType()));
    writer.string("name", text(native->getName()));
    writer.boolean("supported", supported);
    writer.boolean("enabled", fx->getAttributes()->isEnabled());
    writer.integer("version", fx->getAttributes()->getFxVersion());
    writer.boolean("global_control", fx->getAttributes()->hasGlobalControl());
    writePorts(state, writer, fx, members);
    writer.boolean("terminal", graph->getTerminalFxs()->containsFx(fx));
    writer.boolean("current_output", graph->getCurrentOutputFx() == fx);
    if (supported) writeFxParameters(writer, native, budget);
    // Linked group and dynamic port groups of the FX domain (R-S3).
    const QJsonObject fields = fxSnapshotFields(state, fx);
    writer.json("port_groups", fields.value("port_groups"));
    // The group's handle names its first member: digested by identity.
    if (TFx* first = fxLinkedGroupFirst(state, fx))
      writer.handle("linked_group_id", first,
                    fields.value("linked_group_id").toString());
    else
      writer.json("linked_group_id", QJsonValue());
  });
}

// The members in an order that does not depend on where each node is
// allocated: the Xsheet node, the outputs, the column nodes by column, then
// the others by their id in the scene. An undo and redo that re-creates a
// node must give the same snapshot and the same digests.
std::vector<TFx*> orderedMembers(SceneState& state,
                                 const std::set<TFx*>& members) {
  std::vector<TFx*> ordered;
  std::set<TFx*> placed;
  const auto place = [&](TFx* fx) {
    if (fx && members.count(fx) && placed.insert(fx).second)
      ordered.push_back(fx);
  };
  auto* graph = state.sheet->getFxDag();
  place(graph->getXsheetFx());
  for (int index = 0; index < graph->getOutputFxCount(); ++index)
    place(graph->getOutputFx(index));
  for (int index = 0; index < state.sheet->getColumnCount(); ++index) {
    auto* column = state.sheet->getColumn(index);
    if (column) place(column->getFx());
  }
  std::vector<TFx*> others;
  for (auto* fx : members)
    if (!placed.count(fx)) others.push_back(fx);
  std::stable_sort(others.begin(), others.end(), [](TFx* left, TFx* right) {
    return left->getFxId() < right->getFxId();
  });
  ordered.insert(ordered.end(), others.begin(), others.end());
  return ordered;
}

void writeEffects(SceneState& state, SnapshotWriter& writer,
                  ReadBudget& budget) {
  const auto members = graphMembers(state);
  writer.array("fx", [&]() {
    for (auto* fx : orderedMembers(state, members)) {
      budget.check();
      if (!budget.member(state.fxId(fx), fx, writer)) continue;
      writeFx(state, writer, fx, budget, members);
    }
  });
}

}  // namespace

// What one section of the snapshot contributed: its digest and budget, and
// its digested bytes with where each member's start, so the scope check can
// compare a section, or one member of it, before and after an edit (R-C3).
struct SectionRecord final {
  QString digest;
  std::vector<TParam*> owners;
  QJsonArray reasons;
  int parameters = 0;
  int keys       = 0;
  QByteArray bytes;
  std::vector<MemberRecord> members;
  std::vector<SnapshotWriter::Mark> marks;
};

struct Snapshot final {
  // What live.inspect shows (View mode only).
  QJsonObject value;
  QJsonArray reasons;
  std::map<QString, SectionRecord> sections;
  // A digest per section (`documentParts`), the content digest over all of
  // them, and the metadata digest that adds the history generation.
  QJsonObject parts;
  QString metadataDigest;
  QString contentDigest;
};

namespace {

// The digest of the parameters read and of how many owners read each, by the
// serial the state gives a parameter. `owners` lists a parameter once for each
// owner, in read order: a parameter met here for the first time takes the
// next serial in that order, not in address order, so shared parameters give
// the same digest whatever their addresses.
QString parameterIdentities(SceneState& state,
                            const std::vector<TParam*>& owners) {
  std::vector<TParam*> firstRead;
  std::unordered_map<TParam*, int> readers;
  for (TParam* owner : owners)
    if (++readers[owner] == 1) firstRead.push_back(owner);
  std::vector<std::pair<quint64, int>> identities;
  for (TParam* param : firstRead)
    identities.emplace_back(state.parameterSerial(param), readers.at(param));
  std::sort(identities.begin(), identities.end());
  QByteArray bytes;
  for (const auto& identity : identities) {
    bytes.append(reinterpret_cast<const char*>(&identity.first),
                 sizeof identity.first);
    bytes.append(reinterpret_cast<const char*>(&identity.second),
                 sizeof identity.second);
  }
  return snapshotDigest(bytes);
}

const std::vector<const char*>& sectionNames() {
  static const std::vector<const char*> names{
      "scene", "levels",           "columns",      "stage_objects",
      "fx",    "scene_properties", "camera_roles", "scene_content"};
  return names;
}

// Each section's digest, then the content digest over the sections and the
// qualification (instance, epoch, membership, reasons, parameter
// identities), then the metadata digest over content and history generation.
void digestSnapshot(SceneState& state, Snapshot& result) {
  result.parts   = {};
  result.reasons = {};
  std::vector<TParam*> owners;
  for (const char* name : sectionNames()) {
    const SectionRecord& section = result.sections.at(name);
    result.parts.insert(QLatin1String(name), section.digest);
    owners.insert(owners.end(), section.owners.begin(), section.owners.end());
    for (const QJsonValue& reason : section.reasons)
      if (!result.reasons.contains(reason)) result.reasons.append(reason);
  }
  result.parts.insert("instance_id", sha256Hex(state.instance.toUtf8()));
  result.parts.insert("scene_epoch",
                      sha256Hex(QByteArray::number(qulonglong(state.epoch))));
  result.parts.insert("membership", sha256Hex(state.membership.toLatin1()));
  result.parts.insert(
      "unsupported",
      sha256Hex(QJsonDocument(result.reasons).toJson(QJsonDocument::Compact)));
  result.parts.insert("parameter_identities",
                      parameterIdentities(state, owners));
  result.contentDigest =
      jsonDigest({{"profile", "qualified_target_dependencies_v1"},
                  {"parts", result.parts}});
  const QString history =
      QString::number(qulonglong(TUndoManager::manager()->changeGeneration()));
  result.parts.insert("history_generation", sha256Hex(history.toLatin1()));
  result.metadataDigest = jsonDigest(
      {{"content", result.contentDigest}, {"history_generation", history}});
}

// The sheet domain's camera_roles section: the output and the preview
// camera, null when the tree has none.
void writeCameraRoles(SceneState& state, SnapshotWriter& writer) {
  auto* tree = state.sheet->getStageObjectTree();
  const std::pair<const char*, TStageObjectId> roles[] = {
      {"output_camera_id", tree->getCurrentCameraId()},
      {"preview_camera_id", tree->getCurrentPreviewCameraId()}};
  writer.object("camera_roles", [&]() {
    for (const auto& role : roles) {
      TStageObject* object = tree->getStageObject(role.second, false);
      if (object)
        writer.handle(role.first, object, state.objectId(object));
      else
        writer.json(role.first, QJsonValue());
    }
  });
}

void writeSection(SceneState& state, const QString& name,
                  SnapshotWriter& writer, ReadBudget& budget) {
  if (name == "scene") return writeScene(state, writer);
  if (name == "levels") return writeLevels(state, writer, budget);
  if (name == "columns") return writeColumns(state, writer, budget);
  if (name == "stage_objects") return writeStages(state, writer, budget);
  if (name == "scene_properties")
    return writer.json("scene_properties", sheetSceneProperties(state));
  if (name == "camera_roles") return writeCameraRoles(state, writer);
  if (name == "scene_content") {
    W6Reader reader = w6Reader(writer, budget);
    return writeSceneContent(reader, *state.scene);
  }
  writeEffects(state, writer, budget);
}

// The section's digest: of its bytes, or for a section with members of the
// bytes before the first member and each member's digest in order. Bytes
// that are as last digested, of the section or of a member, are not hashed
// again.
QString sectionDigest(SceneState& state, const char* name,
                      const SectionRecord& section) {
  DigestedSection& known = state.digested[name];
  if (!known.digest.isEmpty() && known.bytes == section.bytes)
    return known.digest;
  if (section.members.empty()) {
    known = {section.bytes, snapshotDigest(section.bytes), {}};
    return known.digest;
  }
  std::map<const void*, DigestedBytes> members;
  QByteArray folded = section.bytes.left(section.members.front().start);
  for (size_t index = 0; index < section.members.size(); ++index) {
    const MemberRecord& member = section.members[index];
    const int end              = index + 1 < section.members.size()
                                     ? section.members[index + 1].start
                                     : section.bytes.size();
    const QByteArray bytes     = QByteArray::fromRawData(
        section.bytes.constData() + member.start, end - member.start);
    const auto found = known.members.find(member.identity);
    DigestedBytes digested =
        found != known.members.end() && found->second.bytes == bytes
            ? std::move(found->second)
            : DigestedBytes{QByteArray(bytes.constData(), bytes.size()),
                            snapshotDigest(bytes)};
    folded.append(digested.digest.toLatin1());
    members[member.identity] = std::move(digested);
  }
  known = {section.bytes, snapshotDigest(folded), std::move(members)};
  return known.digest;
}

// The whole snapshot: every section's record, the digests and, in View mode,
// what live.inspect shows.
Snapshot snapshot(SceneState& state, SnapshotWriter::Mode mode) {
  if (int(state.parameters.size()) > MaxParameterIdentities)
    state.parameters.clear();
  ReadBudget budget(mode == SnapshotWriter::Mode::View ? InspectionDeadlineMs
                                                       : FingerprintDeadlineMs);
  SnapshotWriter writer(mode);
  Snapshot result;
  for (const char* name : sectionNames()) {
    const int start      = writer.bytes().size();
    const int parameters = budget.parameters, keys = budget.keys;
    budget.owners.clear();
    budget.members.clear();
    budget.reasons = {};
    writeSection(state, name, writer, budget);
    SectionRecord& section = result.sections[name];
    section.bytes          = writer.bytes().mid(start);
    section.owners         = std::move(budget.owners);
    section.reasons        = budget.reasons;
    section.parameters     = budget.parameters - parameters;
    section.keys           = budget.keys - keys;
    for (const MemberRecord& member : budget.members)
      section.members.push_back(
          {member.id, member.identity, member.start - start});
    for (const SnapshotWriter::Mark& mark : writer.marks())
      if (mark.start >= start)
        section.marks.push_back(
            {mark.name, mark.start - start, mark.end - start});
    section.digest = sectionDigest(state, name, section);
  }
  digestSnapshot(state, result);
  result.value = writer.take();
  budget.check();
  return result;
}

// What live.inspect shows of the parts an edit may change in part.
QJsonObject partView(SceneState& state, const EditScope& scope) {
  ReadBudget budget(InspectionDeadlineMs);
  SnapshotWriter writer(SnapshotWriter::Mode::View);
  for (const char* name : sectionNames()) {
    const auto members = scope.partMembers.constFind(name);
    const bool whole   = scope.partSections.contains(name);
    if (!whole && members == scope.partMembers.constEnd()) continue;
    budget.only = whole ? nullptr : &members.value();
    writeSection(state, name, writer, budget);
  }
  return writer.take();
}

// The path of the first difference between two JSON values, for the error.
QString firstDifference(const QJsonValue& left, const QJsonValue& right,
                        const QString& path) {
  if (left.isObject() && right.isObject()) {
    const QJsonObject a = left.toObject(), b = right.toObject();
    QStringList keys = a.keys() + b.keys();
    keys.removeDuplicates();
    for (const QString& key : keys)
      if (a.value(key) != b.value(key))
        return firstDifference(a.value(key), b.value(key), path + "." + key);
  }
  if (left.isArray() && right.isArray()) {
    const QJsonArray a = left.toArray(), b = right.toArray();
    for (int index = 0; index < std::min(a.size(), b.size()); ++index)
      if (a.at(index) != b.at(index))
        return firstDifference(a.at(index), b.at(index),
                               path + "[" + QString::number(index) + "]");
    if (a.size() != b.size()) return path + ".length";
  }
  return path;
}

[[noreturn]] void outsideScope(const QString& path) {
  throw Error("native_error",
              "The live edit changed scene data outside its declared scope: " +
                  path + ".",
              {{"path", path}});
}

// Each member's bytes by handle: from its start to the next member's.
std::map<QString, QByteArray> memberBytes(const SectionRecord& section) {
  std::map<QString, QByteArray> result;
  for (size_t index = 0; index < section.members.size(); ++index) {
    const int start = section.members[index].start;
    const int end   = index + 1 < section.members.size()
                          ? section.members[index + 1].start
                          : section.bytes.size();
    result[section.members[index].id] =
        QByteArray::fromRawData(section.bytes.constData() + start, end - start);
  }
  return result;
}

// The section without its parts marked `name`: bytes and member starts.
SectionRecord withoutMarked(const SectionRecord& section, const QString& name) {
  SectionRecord result;
  size_t member     = 0;
  int from          = 0;
  const auto copyTo = [&](int end) {
    for (;
         member < section.members.size() && section.members[member].start < end;
         ++member)
      result.members.push_back(
          {section.members[member].id, section.members[member].identity,
           int(result.bytes.size()) + section.members[member].start - from});
    result.bytes.append(section.bytes.constData() + from, end - from);
  };
  for (const SnapshotWriter::Mark& mark : section.marks) {
    if (name != QLatin1String(mark.name)) continue;
    copyTo(mark.start);
    from = mark.end;
  }
  copyTo(section.bytes.size() + 1);
  return result;
}

// A section that differs is declared whole, or differs only in the members
// the edit declared and in its marked parts; members are matched by handle,
// not by position.
void requireSectionInScope(const EditScope& scope, const QString& name,
                           const SectionRecord& before,
                           const SectionRecord& after) {
  if (before.bytes == after.bytes || scope.sections.contains(name) ||
      scope.partSections.contains(name))
    return;
  const QString marked = scope.markedParts.value(name);
  if (!marked.isEmpty()) {
    EditScope rest = scope;
    rest.markedParts.remove(name);
    return requireSectionInScope(rest, name, withoutMarked(before, marked),
                                 withoutMarked(after, marked));
  }
  const QSet<QString> declared =
      scope.members.value(name) + scope.partMembers.value(name);
  if (declared.isEmpty()) outsideScope(name);
  const auto left = memberBytes(before), right = memberBytes(after);
  for (const auto& member : left) {
    if (declared.contains(member.first)) continue;
    const auto found = right.find(member.first);
    if (found == right.end() || found->second != member.second)
      outsideScope(name + "[" + member.first + "]");
  }
  for (const auto& member : right)
    if (!declared.contains(member.first) && !left.count(member.first))
      outsideScope(name + "[" + member.first + "]");
}

QJsonObject documentTarget() { return {{"kind", "document"}}; }

QString fingerprint(const Snapshot& data, const QJsonObject& target) {
  return jsonDigest({{"profile", "qualified_target_dependencies_v1"},
                     {"metadata_digest", data.metadataDigest},
                     {"target", target}});
}

// Records what the fingerprint covered so a later refusal can say why it is
// stale. The record is bounded and retired with the handles it refers to.
QString issue(SceneState& state, const Snapshot& data) {
  const QString value = fingerprint(data, documentTarget());
  if (state.fingerprints.size() >= MaxIssued) state.fingerprints.clear();
  state.fingerprints[value] = {data.contentDigest};
  return value;
}

// Fingerprints are bound to the undo history's change generation, so an undo
// or redo that restores earlier content still refuses an earlier fingerprint.
QString staleReason(SceneState& state, const Snapshot& data,
                    const QString& expected) {
  const auto found = state.fingerprints.find(expected);
  if (found == state.fingerprints.end()) return "content_changed";
  if (found->second.content != data.contentDigest) return "content_changed";
  return "history_changed";
}

void observe(SceneState& state, const Snapshot& data) {
  const QString current = data.metadataDigest;
  if (state.observed != current) {
    state.observed = current;
    ++state.serial;
  }
  state.reasons     = data.reasons;
  state.historySeen = TUndoManager::manager()->changeGeneration();
}

}  // namespace

/// Create a GUI-owned registry without taking ownership of the editor scene.
/// Args:
///   instanceId: The authenticated live service instance identity.
/// Returns:
///   Shared opaque state for both clients of that service.
std::shared_ptr<SceneState> createSceneState(const QString& instanceId) {
  guiThread();
  return std::make_shared<SceneState>(instanceId);
}

/// Refresh lifecycle identities and return the last observed domain admission.
/// Args:
///   state: The service's GUI-thread registry.
/// Returns:
///   Scene epoch, observation serial, cached admission and bounded reasons.
QJsonObject refreshScene(SceneState& state) {
  refresh(state);
  return {{"scene_epoch", state.scene ? QJsonValue(QString::number(state.epoch))
                                      : QJsonValue()},
          {"observation_serial", QString::number(state.serial)},
          {"admission_observation_cached", true},
          {"write_admission", state.scene && state.reasons.isEmpty()},
          {"reasons", state.reasons},
          {"history",
           state.scene ? QJsonValue(historyStatus(state)) : QJsonValue()}};
}

/// Read one bounded root metadata observation without loading drawing images.
/// Args:
///   state: The service's GUI-thread registry.
///   params: Validated arguments containing the expected scene epoch.
/// Returns:
///   Qualified root metadata and its document fingerprint.
QJsonObject inspectScene(SceneState& state, const QJsonObject& params) {
  ReadBudget totalBudget(InspectionDeadlineMs);
  requireEpoch(state, params);
  const auto data = snapshot(state, SnapshotWriter::Mode::View);
  observe(state, data);
  QJsonObject result           = data.value;
  result["instance_id"]        = state.instance;
  result["scene_epoch"]        = QString::number(state.epoch);
  result["observation_serial"] = QString::number(state.serial);
  result["consistency"]        = "qualified_target_dependencies_v1";
  result["unsupported"]        = data.reasons;
  result["document_fingerprint"] = issue(state, data);
  result["history"]              = historyStatus(state);
  result["document"]             = documentSection(state);
  // The response size limit is enforced where the response is framed
  // (bounded() in the service, frameMessage()), not by a third serialization
  // here.
  totalBudget.check();
  return result;
}

void resetMutationStarted(SceneState& state) {
  state.started = false;
  state.admitted.reset();
  state.verified.reset();
}

void setCaller(SceneState& state, const QString& clientId) {
  state.caller = clientId;
}

void setRoots(SceneState& state, const QStringList& roots) {
  state.roots = labelRoots(roots);
}

QList<LiveRoot> liveRoots(const SceneState& state) { return state.roots; }

QList<LiveRoot> labelRoots(const QStringList& roots) {
  QList<LiveRoot> result;
  QSet<QString> used;
  for (const QString& path : roots) {
    const QString base = QFileInfo(path).fileName().left(48);
    QString label      = base.isEmpty() ? QString("root") : base;
    for (int suffix = 2; used.contains(label); ++suffix)
      label = QString("%1-%2").arg(base).arg(suffix);
    used.insert(label);
    result.append({label, path});
  }
  return result;
}

QString documentFingerprint(SceneState& state) {
  // The scope check of this call read the scene after the edit: that read
  // stands while no handle retired and no native membership moved since.
  std::shared_ptr<Snapshot> verified = std::move(state.verified);
  state.verified.reset();
  if (!verified || state.verifiedAt != scopeStamp(state))
    verified = std::make_shared<Snapshot>(
        snapshot(state, SnapshotWriter::Mode::Digest));
  else if (state.verifiedRetirements != state.retirements)
    digestSnapshot(state, *verified);
  observe(state, *verified);
  return issue(state, *verified);
}

struct ScopeCheck::Impl final {
  SceneState& state;
  EditScope scope;
  std::shared_ptr<Snapshot> before;
  QJsonObject view;
  bool parts() const {
    return !scope.partSections.isEmpty() || !scope.partMembers.isEmpty();
  }
};

ScopeCheck::ScopeCheck(SceneState& state, EditScope scope)
    : m_impl(new Impl{state, std::move(scope), std::move(state.admitted), {}}) {
  state.admitted.reset();
  state.verified.reset();
  if (!m_impl->before)
    m_impl->before = std::make_shared<Snapshot>(
        snapshot(state, SnapshotWriter::Mode::Digest));
  if (m_impl->parts()) m_impl->view = partView(state, m_impl->scope);
}

ScopeCheck::~ScopeCheck() = default;

void ScopeCheck::verifyAfter(SceneState& state, const EditScope& scope) {
  if (!state.admitted || !scope.partSections.isEmpty() ||
      !scope.partMembers.isEmpty())
    throw Error("native_error",
                "A live edit's scope check has no read from before the edit.");
  ScopeCheck(state, scope).verify();
}

int ScopeCheck::curveKeys() const {
  int keys = 0;
  for (const auto& section : m_impl->before->sections)
    keys += section.second.keys;
  return keys;
}

void ScopeCheck::allowMember(const QString& section, const QString& id) {
  m_impl->scope.members[section].insert(id);
}

void ScopeCheck::verify(
    const std::function<QJsonObject(QJsonObject)>& outside) {
  SceneState& state = m_impl->state;
  auto after =
      std::make_shared<Snapshot>(snapshot(state, SnapshotWriter::Mode::Digest));
  for (const char* name : sectionNames())
    requireSectionInScope(m_impl->scope, name,
                          m_impl->before->sections.at(name),
                          after->sections.at(name));
  if (m_impl->parts()) {
    const QJsonObject now   = partView(state, m_impl->scope);
    const QJsonObject left  = outside ? outside(m_impl->view) : m_impl->view;
    const QJsonObject right = outside ? outside(now) : now;
    if (left != right) outsideScope(firstDifference(left, right, ""));
  }
  state.verified            = std::move(after);
  state.verifiedAt          = scopeStamp(state);
  state.verifiedRetirements = state.retirements;
}

void requireDocumentFresh(SceneState& state, const QJsonObject& params) {
  state.admitted.reset();
  auto read =
      std::make_shared<Snapshot>(snapshot(state, SnapshotWriter::Mode::Digest));
  const Snapshot& data = *read;
  if (!data.reasons.isEmpty())
    throw Error("unsupported_target",
                "Live writes require the admitted root metadata profile.",
                {{"reasons", data.reasons}});
  const QString expected = requiredString(params, "expected_fingerprint");
  if (expected == fingerprint(data, documentTarget())) {
    // The scope check of this call starts from this read.
    state.admitted = std::move(read);
    return;
  }
  const QString reason = staleReason(state, data, expected);
  throw Error(
      "stale_target",
      "The document changed since it was read; inspect again, or "
      "retry with current_fingerprint after checking it.",
      {{"reason", reason}, {"current_fingerprint", issue(state, data)}});
}

std::shared_ptr<OwnedEntries> ownedEntries(SceneState& state) {
  return state.owned;
}

QString instanceOf(const SceneState& state) { return state.instance; }

quint64 epochOf(const SceneState& state) { return state.epoch; }

QString callerOf(const SceneState& state) { return state.caller; }

std::shared_ptr<void> sceneLease(const SceneState& state) {
  return state.lease;
}

void markMutationStarted(SceneState& state) { state.started = true; }

TXsheet* rootSheet(const SceneState& state) { return state.sheet; }

ToonzScene* sceneOf(const SceneState& state) { return state.scene; }

QString columnHandle(SceneState& state, TXshColumn* column) {
  return state.columnId(column);
}

QString objectHandle(SceneState& state, TStageObject* object) {
  return state.objectId(object);
}

QString fxHandle(SceneState& state, TFx* fx) { return state.fxId(fx); }

QString levelHandle(SceneState& state, TXshLevel* level) {
  return state.levelId(level);
}

TXshColumn* resolveColumn(SceneState& state, const QString& id) {
  return resolve(state.columns, id);
}

TStageObject* resolveObject(SceneState& state, const QString& id) {
  return resolve(state.objects, id);
}

TFx* resolveFx(SceneState& state, const QString& id) {
  return resolve(state.effects, id);
}

TXshLevel* resolveLevel(SceneState& state, const QString& id) {
  return resolve(state.levels, id);
}

QString documentDigest(SceneState& state) {
  return snapshot(state, SnapshotWriter::Mode::Digest).metadataDigest;
}

QStringList documentDifferences(SceneState& state, const QJsonObject& before) {
  const QJsonObject now = documentParts(state);
  QStringList keys;
  for (auto it = now.begin(); it != now.end(); ++it)
    if (before.value(it.key()) != it.value()) keys.append(it.key());
  return keys;
}

QJsonObject documentParts(SceneState& state) {
  return snapshot(state, SnapshotWriter::Mode::Digest).parts;
}
bool mutationStarted(const SceneState& state) { return state.started; }

}  // namespace Live
}  // namespace GroundzeroAutomation
