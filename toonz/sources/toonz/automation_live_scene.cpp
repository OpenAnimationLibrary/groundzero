#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_history.h"
#include "automation_live_limits.h"
#include "automation_live_snapshot.h"
#include "automation_animation.h"
#include "automation_live_sheet.h"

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

struct ReadBudget final {
  QElapsedTimer timer;
  int parameters = 0;
  int keys       = 0;
  std::map<TParam*, int> owners;
  QJsonArray reasons;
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

bool simpleKey(const TDoubleKeyframe& key) {
  const bool simpleType = key.m_type == TDoubleKeyframe::Constant ||
                          key.m_type == TDoubleKeyframe::Linear;
  return simpleType && key.m_step == 1 && key.m_isKeyframe &&
         key.m_frame >= 0 && key.m_frame <= 999999 &&
         std::floor(key.m_frame) == key.m_frame;
}

void writeDisplayUnit(SnapshotWriter& writer, TDoubleParam* curve) {
  writer.object("display_unit", [&]() {
    if (!curve->getMeasure() || !curve->getMeasure()->getCurrentUnit()) return;
    const auto* unit = curve->getMeasure()->getCurrentUnit();
    writer.string("name", text(unit->getDefaultExtension()));
    writer.number("zero", finite(unit->convertTo(0)));
    writer.number("one", finite(unit->convertTo(1)));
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

// The fields of one curve record, written into the current object. Counts
// its keys; the caller counts its owner and its parameter budget.
void writeCurve(SnapshotWriter& writer, TDoubleParam* curve, ReadBudget& budget,
                CyclePolicy cycles = CyclePolicy::Refuse) {
  budget.check();
  budget.keys += curve->getKeyframeCount();
  limit(budget.keys > MaxCurveKeys,
        QString("Live inspection exceeds %1 curve keys.").arg(MaxCurveKeys));
  bool simpleKeys = true;
  // The scene leaves the qualified profile only for keys no detached tool
  // reads (AM-LS-2); `supported` is the scalar tools' narrower profile.
  bool readableKeys = true;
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
      simpleKeys &= simpleKey(key);
      readableKeys &= readableKey(key);
      writeKey(writer, key, previous);
      previous = key.m_type;
    }
  });
  // The scalar tools' own profile: simple keys and no cycle.
  writer.boolean("supported", simpleKeys && !curve->isCycleEnabled());
  double minimum, maximum, step;
  if (curve->getValueRange(minimum, maximum, step))
    writer.array("range", [&]() {
      writer.number(nullptr, finite(minimum));
      writer.number(nullptr, finite(maximum));
      writer.number(nullptr, finite(step));
    });
  // A cycle leaves the qualified scene only where the detached tools refuse
  // one (stageChannelCyclePolicy).
  if (!readableKeys ||
      (curve->isCycleEnabled() && cycles != CyclePolicy::Allow))
    budget.unsupported("A curve has unsupported interpolation or cycling.");
}

// One curve record as JSON, to compare a curve before and after an edit.
QJsonObject curveView(TDoubleParam* curve) {
  ReadBudget budget;
  SnapshotWriter writer(SnapshotWriter::Mode::View);
  writeCurve(writer, curve, budget);
  return writer.take();
}

QString jsonDigest(const QJsonObject& value) {
  return sha256Hex(QJsonDocument(value).toJson(QJsonDocument::Compact));
}

// Issued handles by id, and the id of each native object (a snapshot looks
// one up per member and per exposure, so the lookup is not a scan).
template <typename T>
struct Handles final {
  std::map<QString, TSmartPointerT<T>> ids;
  std::map<const T*, QString> pointers;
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
  QString parameter;
};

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
  std::map<TParam*, ParameterIdentity> parameters;
  quint64 nextParameter = 0;
  std::map<QString, IssuedFingerprint> fingerprints;
  QJsonArray reasons;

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
  QString parameterId(TParam* value) {
    return value ? QString::number(parameterSerial(value)) : QString();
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
                "Native undo history is executing or has an open block.");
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
      writer.string("object_id", state.objectId(object));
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
      const int type = level->getType();
      const bool supported =
          type == PLI_XSHLEVEL || type == TZP_XSHLEVEL || type == OVL_XSHLEVEL;
      if (!supported)
        budget.unsupported(
            "The root scene contains an unsupported level type.");
      writer.object(nullptr, [&]() {
        writer.string("level_id", state.levelId(level));
        writer.string("name", text(level->getName()));
        writer.integer("native_type", type);
        writer.integer("drawing_count", level->getFrameCount());
        writer.boolean("supported", supported);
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
      if (!column->getLevelColumn() && !column->getZeraryFxColumn())
        budget.unsupported("A root column has an unsupported native type.");
      writer.object(nullptr, [&]() {
        writer.integer("index", index);
        writer.string("column_id", state.columnId(column));
        writer.boolean("locked", column->isLocked());
        writer.boolean("visible", column->isPreviewVisible());
        // Exposure runs and the sheet domain's column fields (AM-LS-1).
        const QJsonObject fields =
            sheetColumnFields(state, *state.sheet, index, reader);
        for (auto it = fields.begin(); it != fields.end(); ++it)
          writer.json(it.key().toUtf8().constData(), it.value());
      });
    }
  });
}

const char* channelName(int index) {
  static const char* const names[] = {
      "rotation", "x",          "y",          "z",       "stacking_order",
      "scale_x",  "scale_y",    "scale",      "path",    "shear_x",
      "shear_y",  "rotation_x", "rotation_y", "focus_z", "aperture"};
  static_assert(sizeof names / sizeof *names == MaxStageChannels,
                "One name per native stage channel");
  return names[index];
}

bool artworkHandle(const std::string& value) {
  return !value.empty() && value.front() == 'H';
}

void stageDependencies(TStageObject* object, ReadBudget& budget) {
  if (object->getStatus() != TStageObject::XY || object->getSpline() ||
      object->getOffsetLayerCount() || object->getPlasticSkeletonDeformation())
    budget.unsupported(
        "A stage object has spline, offset, or Plastic dependencies.");
  if (artworkHandle(object->getHandle()) ||
      artworkHandle(object->getParentHandle()))
    budget.unsupported(
        "A stage object depends on drawing hooks or skeleton handles.");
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
  writer.object("channel_defaults", [&]() {
    for (int index = 0; index < MaxStageChannels; ++index) {
      auto* curve = object->getParam(TStageObject::Channel(index));
      ++budget.owners[curve];
      writer.number(channelName(index), finite(curve->getDefaultValue()));
    }
  });
  writer.array("curves", [&]() {
    for (int index = 0; index < MaxStageChannels; ++index) {
      auto* curve = object->getParam(TStageObject::Channel(index));
      if (plainCurve(curve)) continue;
      writer.object(nullptr, [&]() {
        writer.string("channel", channelName(index));
        writeCurve(writer, curve, budget, stageChannelCyclePolicy(index));
      });
    }
  });
}

void writeStage(SceneState& state, SnapshotWriter& writer, TStageObject* object,
                ReadBudget& budget) {
  stageDependencies(object, budget);
  TPointD center, offset;
  object->getCenterAndOffset(center, offset);
  auto* parent = state.sheet->getStageObjectTree()->getStageObject(
      object->getParent(), false);
  const auto id      = object->getId();
  const QString kind = id.isCamera()   ? "camera"
                       : id.isPegbar() ? "pegbar"
                                       : "other";
  writer.object(nullptr, [&]() {
    writer.string("object_id", state.objectId(object));
    writer.string("kind", kind);
    writer.string("name", text(object->getName()));
    writer.string("parent_id", state.objectId(parent));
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
    const QJsonObject fields = sheetStageFields(*object);
    for (auto it = fields.begin(); it != fields.end(); ++it)
      writer.json(it.key().toUtf8().constData(), it.value());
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

bool builtin(TFx* fx) {
  static const std::set<std::string> types{
      "colorCardFx",          "overFx",     "STD_iwa_LinearGradientFx",
      "STD_radialGradientFx", "STD_blurFx", "STD_glowFx"};
  return fx && types.count(fx->getFxType());
}

void writeParameter(SnapshotWriter& writer, TParam* param, ReadBudget& budget,
                    int depth);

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
                    int depth) {
  budget.check();
  limit(++budget.parameters > MaxFxParameters,
        QString("Live inspection exceeds %1 FX parameters.")
            .arg(MaxFxParameters));
  ++budget.owners[param];
  if (auto* curve = dynamic_cast<TDoubleParam*>(param)) {
    // A plain curve is its default; its range and unit are its FX type's.
    if (!plainCurve(curve)) return writeCurve(writer, curve, budget);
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
  budget.unsupported("An FX parameter has an unsupported native type.");
  writer.string("type", "unsupported");
}

void writeFxParameters(SnapshotWriter& writer, TFx* fx, ReadBudget& budget) {
  auto* parameters = fx->getParams();
  limit(parameters->getParamCount() > MaxFxParameters,
        QString("FX parameter count exceeds %1.").arg(MaxFxParameters));
  writer.array("parameters", [&]() {
    for (int index = 0; index < parameters->getParamCount(); ++index)
      writer.object(nullptr, [&]() {
        writer.string("name", text(parameters->getParamName(index)));
        writer.boolean("hidden", parameters->isParamHidden(index));
        writeParameter(writer, parameters->getParam(index), budget, 0);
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
        writer.string("source_fx_id", state.fxId(source));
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
  const bool supported = structuralFx(fx, native, graph) || builtin(native);
  if (!supported)
    budget.unsupported("The root graph contains an unsupported FX type.");
  if (native->getLinkedFx() != native)
    budget.unsupported("The root graph contains linked FX parameters.");
  if (fx->getAttributes()->hasGlobalControl())
    budget.unsupported(
        "The root graph contains an unsupported global FX control.");
  writer.object(nullptr, [&]() {
    writer.string("fx_id", state.fxId(fx));
    writer.string("native_identity", state.nativeFxId(native));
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
  });
}

void writeEffects(SceneState& state, SnapshotWriter& writer,
                  ReadBudget& budget) {
  const auto members = graphMembers(state);
  writer.array("fx", [&]() {
    for (auto* fx : members) {
      budget.check();
      writeFx(state, writer, fx, budget, members);
    }
  });
}

// What one section of the snapshot contributed, so an edit can re-read only
// the section it changed (R-C3: its declared scope).
struct SectionRecord final {
  QString digest;
  std::map<TParam*, int> owners;
  QJsonArray reasons;
  int parameters = 0;
  int keys       = 0;
};

struct Snapshot final {
  // What live.inspect shows (View mode only).
  QJsonObject value;
  QJsonArray reasons;
  std::map<TParam*, int> owners;
  std::map<QString, SectionRecord> sections;
  // A digest per section (`documentParts`), the content digest over all of
  // them, and the metadata digest that adds the history generation.
  QJsonObject parts;
  QString metadataDigest;
  QString contentDigest;
};

QString parameterIdentities(SceneState& state, const Snapshot& data) {
  std::vector<std::pair<quint64, int>> identities;
  identities.reserve(data.owners.size());
  for (const auto& entry : data.owners)
    if (entry.second > 0)
      identities.emplace_back(state.parameterSerial(entry.first), entry.second);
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
      "scene",         "levels", "columns",
      "stage_objects", "fx",     "scene_properties",
      "camera_roles"};
  return names;
}

// Each section's digest, then the content digest over the sections and the
// qualification (instance, epoch, membership, reasons, parameter
// identities), then the metadata digest over content and history generation.
void digestSnapshot(SceneState& state, Snapshot& result) {
  for (const char* name : sectionNames()) {
    const SectionRecord& section = result.sections.at(name);
    result.parts.insert(QLatin1String(name), section.digest);
    for (const auto& owner : section.owners)
      result.owners[owner.first] += owner.second;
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
                      parameterIdentities(state, result));
  result.contentDigest =
      jsonDigest({{"profile", "qualified_target_dependencies_v1"},
                  {"parts", result.parts}});
  const QString history =
      QString::number(qulonglong(TUndoManager::manager()->changeGeneration()));
  result.parts.insert("history_generation", sha256Hex(history.toLatin1()));
  result.metadataDigest = jsonDigest(
      {{"content", result.contentDigest}, {"history_generation", history}});
}

void writeSection(SceneState& state, const QString& name,
                  SnapshotWriter& writer, ReadBudget& budget) {
  if (name == "scene") return writeScene(state, writer);
  if (name == "levels") return writeLevels(state, writer, budget);
  if (name == "columns") return writeColumns(state, writer, budget);
  if (name == "stage_objects") return writeStages(state, writer, budget);
  if (name == "scene_properties")
    return writer.json("scene_properties", sheetSceneProperties(state));
  if (name == "camera_roles")
    return writer.json("camera_roles", sheetCameraRoles(state));
  writeEffects(state, writer, budget);
}

// The whole snapshot, or with `reuse` and `only` the snapshot after an edit
// whose declared scope is that one section: the other sections are taken
// from `reuse`, read before the edit in the same commit.
Snapshot snapshot(SceneState& state, SnapshotWriter::Mode mode,
                  const Snapshot* reuse = nullptr, const char* only = nullptr) {
  if (int(state.parameters.size()) > MaxParameterIdentities)
    state.parameters.clear();
  ReadBudget budget(mode == SnapshotWriter::Mode::View ? InspectionDeadlineMs
                                                       : FingerprintDeadlineMs);
  SnapshotWriter writer(mode);
  Snapshot result;
  if (reuse) {
    result.sections = reuse->sections;
    for (const auto& entry : reuse->sections)
      if (entry.first != only) {
        budget.parameters += entry.second.parameters;
        budget.keys += entry.second.keys;
      }
  }
  for (const char* name : sectionNames()) {
    if (reuse && name != QString(only)) continue;
    const int start      = writer.bytes().size();
    const int parameters = budget.parameters, keys = budget.keys;
    budget.owners.clear();
    budget.reasons = {};
    writeSection(state, name, writer, budget);
    result.sections[name] = {
        snapshotDigest(QByteArray::fromRawData(
            writer.bytes().constData() + start, writer.bytes().size() - start)),
        std::move(budget.owners),
        budget.reasons,
        budget.parameters - parameters,
        budget.keys - keys};
  }
  digestSnapshot(state, result);
  result.value = writer.take();
  budget.check();
  return result;
}

QString fingerprint(const Snapshot& data, const QJsonObject& target) {
  return jsonDigest({{"profile", "qualified_target_dependencies_v1"},
                     {"metadata_digest", data.metadataDigest},
                     {"target", target}});
}

// Records what the fingerprint covered so a later refusal can say why it is
// stale. The record is bounded and retired with the handles it refers to.
QString issue(SceneState& state, const Snapshot& data,
              const QJsonObject& target, TDoubleParam* curve) {
  const QString value = fingerprint(data, target);
  if (state.fingerprints.size() >= MaxIssued) state.fingerprints.clear();
  state.fingerprints[value] = {data.contentDigest, state.parameterId(curve)};
  return value;
}

// Fingerprints are bound to the undo history's change generation, so an undo
// or redo that restores earlier content still refuses an earlier fingerprint.
QString staleReason(SceneState& state, const Snapshot& data,
                    TDoubleParam* curve, const QString& expected) {
  const auto found = state.fingerprints.find(expected);
  if (found == state.fingerprints.end()) return "content_changed";
  if (found->second.parameter != state.parameterId(curve))
    return "target_replaced";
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

struct Channel final {
  TStageObject::Channel native;
  QString name;
  QString unit;
};

const std::vector<Channel>& channels() {
  static const std::vector<Channel> result{
      {TStageObject::T_X, "x", "inch"},
      {TStageObject::T_Y, "y", "inch"},
      {TStageObject::T_Angle, "rotation", "degree"}};
  return result;
}

const Channel& channel(const QString& name) {
  for (const auto& value : channels())
    if (value.name == name) return value;
  throw Error("invalid_params",
              "Live stage edits support x, y, or rotation only.");
}

QJsonObject stageTarget(const QString& id, const Channel& value) {
  return {{"object_id", id}, {"channel", value.name}, {"unit", value.unit}};
}

QJsonObject documentTarget() { return {{"kind", "document"}}; }

QJsonObject fxTarget(const QString& id) {
  return {{"fx_id", id}, {"parameter", "value"}, {"unit", "fxLength_native"}};
}

bool uniqueOwner(const Snapshot& data, TDoubleParam* curve) {
  const auto owner = data.owners.find(curve);
  return owner != data.owners.end() && owner->second == 1;
}

bool editableStage(TStageObject* object) {
  return !object->isLocked() &&
         (object->getId().isCamera() || object->getId().isPegbar());
}

// The scalar tools' own key profile (AM-LS-2): every key simple, no cycle.
bool scalarCurve(TDoubleParam* curve) {
  if (curve->isCycleEnabled()) return false;
  for (int index = 0; index < curve->getKeyframeCount(); ++index)
    if (!simpleKey(curve->getKeyframe(index))) return false;
  return true;
}

void requireScalarCurve(TDoubleParam* curve) {
  if (!scalarCurve(curve))
    throw Error("unsupported_target",
                "The target curve has keys outside the scalar edit profile.");
}

bool editableCurve(const Snapshot& data, TDoubleParam* curve) {
  return curve && !curve->isEditorLocked() && uniqueOwner(data, curve) &&
         scalarCurve(curve);
}

// The scalar tools edit a key or a default; a cycling curve is outside
// their profile even where the scene admits it.
void requireNotCycling(TDoubleParam* curve) {
  if (curve->isCycleEnabled())
    throw Error("unsupported_target",
                "The scalar tools do not edit a cycling curve.");
}

struct CurveFields final {
  QString collection, identity, curves, field;
};

const CurveFields& curveFields(bool fx) {
  static const CurveFields effect{"fx", "fx_id", "parameters", "name"};
  static const CurveFields stage{"stage_objects", "object_id", "curves",
                                 "channel"};
  return fx ? effect : stage;
}

QJsonObject targetCurve(const Snapshot& data, const QString& id,
                        const QString& field, bool fx) {
  const auto& fields = curveFields(fx);
  for (const auto& item : data.value.value(fields.collection).toArray()) {
    const auto owner = item.toObject();
    if (owner.value(fields.identity).toString() != id) continue;
    for (const auto& curve : owner.value(fields.curves).toArray())
      if (curve.toObject().value(fields.field).toString() == field)
        return curve.toObject();
  }
  throw Error("unsupported_target",
              "The target curve is absent from bounded metadata.");
}

QJsonArray editableStages(SceneState& state, const Snapshot& data) {
  QJsonArray result;
  for (const auto& entry : state.objects.ids) {
    auto* object = entry.second.getPointer();
    if (!editableStage(object)) continue;
    for (const auto& value : channels()) {
      auto* curve = object->getParam(value.native);
      if (!editableCurve(data, curve) || !curve->getKeyframeCount()) continue;
      auto target       = stageTarget(entry.first, value);
      target["tool"]    = "live.stage.set_key_value";
      target["minimum"] = -1000000;
      target["maximum"] = 1000000;
      target["curve"]   = targetCurve(data, entry.first, value.name, false);
      target["expected_fingerprint"] =
          issue(state, data, stageTarget(entry.first, value), curve);
      result.append(target);
    }
  }
  return result;
}

QJsonArray editableEffects(SceneState& state, const Snapshot& data) {
  QJsonArray result;
  for (const auto& entry : state.effects.ids) {
    auto* fx = parameterFx(entry.second.getPointer());
    if (!fx || fx->getFxType() != "STD_blurFx") continue;
    auto* curve =
        dynamic_cast<TDoubleParam*>(fx->getParams()->getParam("value"));
    if (!editableCurve(data, curve)) continue;
    auto target        = fxTarget(entry.first);
    target["tool"]     = "live.fx.set_scalar_value";
    target["minimum"]  = 0;
    target["maximum"]  = 10000;
    target["curve"]    = targetCurve(data, entry.first, "value", true);
    target["location"] = curve->getKeyframeCount() ? "existing_key" : "default";
    target["expected_fingerprint"] =
        issue(state, data, fxTarget(entry.first), curve);
    result.append(target);
  }
  return result;
}

void requireFresh(SceneState& state, const Snapshot& data,
                  const QJsonObject& target, TDoubleParam* curve,
                  const QJsonObject& params) {
  if (!data.reasons.isEmpty())
    throw Error("unsupported_target",
                "Live writes require the admitted root metadata profile.",
                {{"reasons", data.reasons}});
  const QString expected = requiredString(params, "expected_fingerprint");
  if (expected == fingerprint(data, target)) return;
  const QString reason = staleReason(state, data, curve, expected);
  throw Error("stale_target",
              "Target dependencies changed; inspect before editing, or retry "
              "with current_fingerprint after checking the current value.",
              {{"reason", reason},
               {"current_fingerprint", issue(state, data, target, curve)}});
}

double newValue(const QJsonObject& params, TDoubleParam* curve, double bound) {
  const auto input   = params.value("value");
  const double value = input.toDouble();
  if (!input.isDouble() || !std::isfinite(value) || std::abs(value) > bound)
    throw Error("invalid_params",
                "The scalar value exceeds the admitted finite range.");
  double minimum, maximum, step;
  if (curve->getValueRange(minimum, maximum, step) &&
      (value < minimum || value > maximum))
    throw Error("invalid_params",
                "The scalar value exceeds its native parameter range.");
  if (curve->isEditorLocked())
    throw Error("locked", "The native curve is editor-locked.");
  return value;
}

int existingKey(TDoubleParam* curve, const QJsonObject& params) {
  if (!params.contains("frame"))
    throw Error("invalid_params", "An existing key requires frame.");
  const int frame = integerParam(params, "frame", 0, 999999, -1);
  for (int index = 0; index < curve->getKeyframeCount(); ++index)
    if (curve->getKeyframe(index).m_frame == frame) return index;
  throw Error("unsupported_target",
              "Live edits require an existing key at the exact frame.");
}

TDoubleParam* fxCurve(SceneState& state, const QJsonObject& params) {
  auto* owner = resolve(state.effects, requiredString(params, "fx_id"));
  if (!graphMembers(state).count(owner))
    throw Error("target_deleted",
                "The FX no longer belongs to the root graph.");
  auto* fx = parameterFx(owner);
  if (!fx || fx->getFxType() != "STD_blurFx" ||
      requiredString(params, "parameter") != "value")
    throw Error("unsupported_target",
                "Live scalar FX edits support only STD_blurFx.value.");
  if (requiredString(params, "unit") != "fxLength_native")
    throw Error("invalid_params", "Blur value requires fxLength_native units.");
  auto* curve = dynamic_cast<TDoubleParam*>(fx->getParams()->getParam("value"));
  if (!curve)
    throw Error("unsupported_target",
                "Blur value is not a native double parameter.");
  return curve;
}

int fxKey(TDoubleParam* curve, const QJsonObject& params) {
  const QString location = requiredString(params, "location");
  if (location == "existing_key") return existingKey(curve, params);
  if (location != "default")
    throw Error("invalid_params",
                "FX location must be default or existing_key.");
  if (curve->getKeyframeCount() || params.contains("frame"))
    throw Error("unsupported_target",
                "Default edits require an unkeyed curve and no frame.");
  return -1;
}

TStageObject* stageObject(SceneState& state, const QJsonObject& params) {
  auto* object = resolve(state.objects, requiredString(params, "object_id"));
  const auto* owned =
      state.sheet->getStageObjectTree()->getStageObject(object->getId(), false);
  if (owned != object)
    throw Error("target_deleted", "The stage object left the root tree.");
  if (!object->getId().isCamera() && !object->getId().isPegbar())
    throw Error("unsupported_target",
                "Live stage edits require a camera or pegbar.");
  if (object->isLocked())
    throw Error("locked", "The native stage object is locked.");
  return object;
}

void notifyNative(ToonzScene* scene, bool fx) {
  auto* app = TApp::instance();
  if (app->getCurrentScene()->getScene() != scene) return;
  if (fx) app->getCurrentFx()->notifyFxChanged();
  app->getCurrentXsheet()->notifyXsheetChanged();
  app->getCurrentScene()->notifySceneChanged();
}

class ScalarUndo final : public LiveUndo {
  TDoubleParamP m_curve;
  TDoubleKeyframe m_before, m_after;
  int m_index;
  ToonzScene* m_scene;
  bool m_fx;

  void setScalar(double value) const {
    if (m_index < 0) {
      m_curve->setDefaultValue(value);
      return;
    }
    if (!m_curve->isKeyframe(m_before.m_frame))
      throw Error("native_error",
                  "The native scalar key disappeared before restoration.");
    if (m_curve->setValue(m_before.m_frame, value))
      throw Error("native_error",
                  "A scalar-only edit unexpectedly created a native key.");
  }

  void restore(const TDoubleKeyframe& key) const {
    setScalar(key.m_value);
    notifyNative(m_scene, m_fx);
  }

public:
  ScalarUndo(TDoubleParam* curve, int index, ToonzScene* scene, bool fx)
      : LiveUndo(fx ? "fx" : "stage", fx ? "Blur Value" : "Stage Key",
                 TSceneHandle::retainScene(scene))
      , m_curve(curve)
      , m_index(index)
      , m_scene(scene)
      , m_fx(fx) {
    if (index < 0) {
      m_before.m_prevType = TDoubleKeyframe::None;
      m_before.m_value    = curve->getDefaultValue();
    } else
      m_before = curve->getKeyframe(index);
    m_after = m_before;
  }
  void setValue(double value) { m_after.m_value = value; }
  // Runs inside commitUndo, which owns the mutation-started marker.
  void apply() const { setScalar(m_after.m_value); }
  void undo() const override { restore(m_before); }
  void redo() const override { restore(m_after); }
  int getSize() const override { return static_cast<int>(sizeof(*this)); }
};

void verifyCommitOwner(SceneState& state) {
  if (bindingChanged(state, TApp::instance()->getCurrentScene()))
    throw Error("native_error",
                "The scene binding changed during the native scalar edit.");
  if (memberSignature(state) != state.membership)
    throw Error("native_error",
                "Native ownership changed during the scalar edit.");
}

QJsonObject commitScalar(SceneState& state, const Snapshot& before,
                         const QJsonObject& target, TDoubleParam* curve,
                         const QJsonObject& edit) {
  const int index    = edit.value("key_index").toInt();
  const double value = edit.value("value").toDouble();
  const double previous =
      index < 0 ? curve->getDefaultValue() : curve->getKeyframe(index).m_value;
  const QString initial = issue(state, before, target, curve);
  QJsonObject result{{"changed", previous != value},
                     {"before_fingerprint", initial},
                     {"after_fingerprint", initial},
                     {"before_value", previous},
                     {"after_value", value},
                     {"undo_entry_added", false},
                     {"observation_serial", QString::number(state.serial)}};
  if (previous == value) {
    result["history"] = unchangedHistory(state);
    return result;
  }
  const bool fx = target.contains("fx_id");
  auto expected = curveView(curve);
  if (index < 0)
    expected["default"] = value;
  else {
    auto keys        = expected.value("keys").toArray();
    auto key         = keys[index].toObject();
    key["value"]     = value;
    keys[index]      = key;
    expected["keys"] = keys;
  }
  const CommitLabel label{fx ? "fx" : "stage",
                          edit.value("operation_id").toString(),
                          fx ? "Blur Value" : "Stage Key"};
  result["history"] = commitUndo(state, label, [&]() {
    auto undo = std::make_unique<ScalarUndo>(curve, index, state.scene, fx);
    undo->setValue(value);
    undo->apply();
    verifyCommitOwner(state);
    if (TUndoManager::manager()->changeGeneration() != state.historySeen)
      throw Error(
          "native_error",
          "Native ownership or history changed during the scalar edit.");
    if (curveView(curve) != expected)
      throw Error("native_error",
                  "Native scalar edit changed unexpected curve metadata.");
    return std::unique_ptr<LiveUndo>(std::move(undo));
  });
  verifyCommitOwner(state);
  notifyNative(state.scene, fx);
  verifyCommitOwner(state);
  const auto after = snapshot(state, SnapshotWriter::Mode::Digest, &before,
                              fx ? "fx" : "stage_objects");
  observe(state, after);
  result["after_fingerprint"]  = issue(state, after, target, curve);
  result["observation_serial"] = QString::number(state.serial);
  result["undo_entry_added"]   = true;
  return result;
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
///   Metadata and qualified fingerprints for supported existing scalar targets.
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
  result["document_fingerprint"] =
      issue(state, data, documentTarget(), nullptr);
  result["history"]  = historyStatus(state);
  result["document"] = documentSection(state);
  QJsonArray targets;
  if (data.reasons.isEmpty()) {
    targets = editableStages(state, data);
    for (const auto& target : editableEffects(state, data))
      targets.append(target);
  }
  result["editable_targets"] = targets;
  limit(
      QJsonDocument(result).toJson(QJsonDocument::Compact).size() > 1024 * 1024,
      "Live inspection exceeds its 1 MiB response limit.");
  totalBudget.check();
  return result;
}

/// Change one existing camera or pegbar key with one native undo entry.
/// Args:
///   state: The service's GUI-thread registry and mutation marker.
///   params: Validated target, value, units, epoch and expected fingerprint.
/// Returns:
///   Exact before/after values and fingerprints, including unchanged outcomes.
QJsonObject editStage(SceneState& state, const QJsonObject& params) {
  requireWritable(state, params);
  auto* object             = stageObject(state, params);
  const auto& valueChannel = channel(requiredString(params, "channel"));
  if (requiredString(params, "unit") != valueChannel.unit)
    throw Error("invalid_params",
                "The stage channel requires its explicit native unit.");
  auto* curve        = object->getParam(valueChannel.native);
  requireNotCycling(curve);
  requireScalarCurve(curve);
  const double value = newValue(params, curve, 1000000);
  const int index    = existingKey(curve, params);
  const auto before  = snapshot(state, SnapshotWriter::Mode::Digest);
  if (!uniqueOwner(before, curve))
    throw Error("unsupported_target",
                "The target curve has shared native owners.");
  const auto target =
      stageTarget(requiredString(params, "object_id"), valueChannel);
  requireFresh(state, before, target, curve, params);
  auto result = commitScalar(state, before, target, curve,
                             {{"key_index", index},
                              {"value", value},
                              {"operation_id", params.value("operation_id")}});
  for (auto it = target.begin(); it != target.end(); ++it)
    result[it.key()] = it.value();
  result["frame"] = params.value("frame");
  return result;
}

/// Change an unshared native Blur default or existing scalar key with undo.
/// Args:
///   state: The service's GUI-thread registry and mutation marker.
///   params: Validated target, location, value, unit, epoch and fingerprint.
/// Returns:
///   Exact before/after values and fingerprints, including unchanged outcomes.
QJsonObject editFx(SceneState& state, const QJsonObject& params) {
  requireWritable(state, params);
  auto* curve        = fxCurve(state, params);
  requireNotCycling(curve);
  requireScalarCurve(curve);
  const int index    = fxKey(curve, params);
  const double value = newValue(params, curve, 10000);
  if (value < 0)
    throw Error("invalid_params", "Blur value cannot be negative.");
  const auto before = snapshot(state, SnapshotWriter::Mode::Digest);
  if (!uniqueOwner(before, curve))
    throw Error("unsupported_target",
                "The target curve has shared native owners.");
  const auto target = fxTarget(requiredString(params, "fx_id"));
  requireFresh(state, before, target, curve, params);
  auto result = commitScalar(state, before, target, curve,
                             {{"key_index", index},
                              {"value", value},
                              {"operation_id", params.value("operation_id")}});
  for (auto it = target.begin(); it != target.end(); ++it)
    result[it.key()] = it.value();
  result["location"] = params.value("location");
  if (index >= 0) result["frame"] = params.value("frame");
  return result;
}

void resetMutationStarted(SceneState& state) { state.started = false; }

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
  const auto data = snapshot(state, SnapshotWriter::Mode::Digest);
  observe(state, data);
  return issue(state, data, documentTarget(), nullptr);
}

void requireDocumentFresh(SceneState& state, const QJsonObject& params) {
  const auto data = snapshot(state, SnapshotWriter::Mode::Digest);
  if (!data.reasons.isEmpty())
    throw Error("unsupported_target",
                "Live writes require the admitted root metadata profile.",
                {{"reasons", data.reasons}});
  const QString expected = requiredString(params, "expected_fingerprint");
  if (expected == fingerprint(data, documentTarget())) return;
  const QString reason = staleReason(state, data, nullptr, expected);
  throw Error(
      "stale_target",
      "The document changed since it was read; inspect again, or "
      "retry with current_fingerprint after checking it.",
      {{"reason", reason},
       {"current_fingerprint", issue(state, data, documentTarget(), nullptr)}});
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

QJsonObject snapshotValue(SceneState& state) {
  return snapshot(state, SnapshotWriter::Mode::View).value;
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
