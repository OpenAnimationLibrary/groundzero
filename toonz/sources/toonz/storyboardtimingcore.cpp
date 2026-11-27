#include "storyboardtimingcore.h"

#include "tdoublekeyframe.h"
#include "tfx.h"
#include "toonz/timeremap.h"
#include "toonz/tpinnedrangeset.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshsoundcolumn.h"
#include "toonzqt/functiontreeviewer.h"

#include <QObject>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace StoryboardTiming {
namespace {

// Native cuts preserve full interpolation inside each contiguous run. At a
// shot boundary the last source frame holds until the next shot begins.
bool canCut(TDoubleParam *curve, int frame) {
  if (curve->isKeyframe(frame)) return true;
  int previous = curve->getPrevKeyframe(frame);
  if (previous < 0 || previous == curve->getKeyframeCount() - 1) return true;
  const auto &key = curve->getKeyframe(previous);
  return key.m_step == 1 &&
         (key.m_type == TDoubleKeyframe::Constant || key.m_type == TDoubleKeyframe::Linear);
}
TDoubleKeyframe cutKey(TDoubleParam *curve, int frame) {
  if (curve->isKeyframe(frame)) return curve->getKeyframeAt(frame);
  const double value = curve->getValue(frame);
  if (!std::isfinite(value)) throw std::runtime_error("Nonfinite storyboard boundary");
  TDoubleKeyframe key(frame, value);
  const int previous = curve->getPrevKeyframe(frame);
  key.m_type = previous >= 0 && previous < curve->getKeyframeCount() - 1
                   ? curve->getKeyframe(previous).m_type : TDoubleKeyframe::Constant;
  return key;
}
TDoubleParamP nativeMove(TDoubleParam *curve, int start, const std::vector<int> &source) {
  TDoubleParamP result = new TDoubleParam(*curve);
  // Only copied/moved keys and cut neighbours need fixed effective handles.
  // Keep the destination's untouched keys byte-for-byte in their native state.
  TDoubleParamP frozen = new TDoubleParam(*curve);
  for (int i = 0; i < frozen->getKeyframeCount(); ++i) {
    auto key = curve->getKeyframe(i);
    if (i > 0 && curve->getKeyframe(i - 1).m_type == TDoubleKeyframe::SpeedInOut)
      key.m_speedIn = curve->getSpeedIn(i);
    if (key.m_type == TDoubleKeyframe::SpeedInOut) key.m_speedOut = curve->getSpeedOut(i);
    key.m_linkedHandles = false;
    frozen->setKeyframe(key);
  }
  const int end = start + int(source.size());
  for (int i = result->getKeyframeCount() - 1; i >= 0; --i) {
    const double frame = result->getKeyframe(i).m_frame;
    if (frame >= start && frame < end) result->deleteKeyframe(frame);
  }
  // Scene frame zero has no preceding editable scene frame. Do not create
  // negative keys unless the original curve already contains negative timing.
  if (start > 0 || curve->getKeyframe(0).m_frame < 0) {
    auto key = cutKey(frozen.getPointer(), start - 1);
    key.m_type = TDoubleKeyframe::Constant;
    result->setKeyframe(key);
  }
  result->setKeyframe(cutKey(frozen.getPointer(), end));
  for (int a = 0; a < int(source.size());) {
    int b = a;
    while (b + 1 < int(source.size()) && source[b + 1] == source[b] + 1) ++b;
    const int delta = start + a - source[a];
    auto put = [&](TDoubleKeyframe key) {
      if (key.m_frame == source[b]) key.m_type = TDoubleKeyframe::Constant;
      key.m_frame += delta;
      result->setKeyframe(key);
    };
    put(cutKey(frozen.getPointer(), source[a]));
    for (int i = 0; i < frozen->getKeyframeCount(); ++i) {
      const auto &key = frozen->getKeyframe(i);
      if (key.m_frame > source[a] && key.m_frame < source[b]) put(key);
    }
    put(cutKey(frozen.getPointer(), source[b]));
    a = b + 1;
  }
  return result;
}

// The curves of the Function Editor's tree, each with its owner. The tree is
// the editor's own enumeration, so the plan sees the same curves the editor's
// timing command moves (stage channels, offset layers, Plastic, sound gain and
// FX parameters).
class CurveCollector {
public:
  explicit CurveCollector(std::vector<CurveEntry> &entries) : m_entries(entries) {}

  void collect(TreeModel::Item *item, const CurveEntry &owner, TDoubleParam *gain,
               const std::set<TDoubleParam *> &offsets,
               FunctionTreeModel::ChannelGroup *plastic) {
    if (!item) return;
    CurveEntry entry = owner;
    if (item == plastic) entry.owner = CurveOwner::Other;
    if (auto *channel = dynamic_cast<FunctionTreeModel::Channel *>(item)) {
      TDoubleParam *curve = channel->getParam();
      if (curve->hasKeyframes() && m_seen.insert(curve).second) {
        entry.curve = curve;
        if (curve == gain) entry.owner = CurveOwner::SoundGain;
        entry.offsetLayer = offsets.count(curve) > 0;
        m_entries.push_back(entry);
      }
    }
    for (int i = 0; i < item->getChildCount(); ++i)
      collect(item->getChild(i), entry, gain, offsets, plastic);
  }

private:
  std::vector<CurveEntry> &m_entries;
  std::set<TDoubleParam *> m_seen;
};

std::set<TDoubleParam *> offsetCurves(TStageObject *object) {
  std::set<TDoubleParam *> curves;
  for (int layer = 0; layer < object->getOffsetLayerCount(); ++layer) {
    const auto &offset = object->getOffsetLayer(layer);
    curves.insert(offset.m_weight.getPointer());
    for (int channel = 0; channel < TStageObject::T_ChannelCount; ++channel)
      if (offset.m_channels[channel]) curves.insert(offset.m_channels[channel].getPointer());
  }
  return curves;
}

void addCycleOwners(TStageObject *object, Plan &plan) {
  plan.cycledObjects.push_back(object);
  for (int channel = 0; channel < TStageObject::T_ChannelCount; ++channel)
    if (auto *curve = object->getParam(TStageObject::Channel(channel)))
      plan.cycleOwners[curve] = object;
  for (int layer = 0; layer < object->getOffsetLayerCount(); ++layer) {
    const auto &offset = object->getOffsetLayer(layer);
    plan.cycleOwners[offset.m_weight.getPointer()] = object;
    for (int channel = 0; channel < TStageObject::T_ChannelCount; ++channel)
      if (offset.m_channels[channel]) plan.cycleOwners[offset.m_channels[channel].getPointer()] = object;
  }
}

void collectCurves(TXsheet *sheet, Plan &plan) {
  FunctionTreeModel model;
  model.refreshReferenceData(sheet);
  CurveCollector collector(plan.curves);
  for (int i = 0; i < model.getStageObjectsChannelCount(); ++i) {
    auto *group = model.getStageObjectChannel(i);
    auto *stage = dynamic_cast<StageObjectChannelGroup *>(group);
    CurveEntry owner;
    owner.owner = CurveOwner::StageObject;
    TDoubleParam *gain = nullptr;
    std::set<TDoubleParam *> offsets;
    FunctionTreeModel::ChannelGroup *plastic = nullptr;
    if (stage) {
      owner.stageObject = stage->getStageObject();
      offsets = offsetCurves(stage->getStageObject());
      plastic = stage->m_plasticGroup;
      const auto id = stage->getStageObject()->getId();
      auto *column = id.isColumn() ? sheet->getColumn(id.getIndex()) : nullptr;
      // Audio gain lives in the same UI group but does not use stage cycling.
      if (column && column->getSoundColumn()) gain = column->getSoundColumn()->getVolumeCurve();
    }
    const size_t known = plan.curves.size();
    collector.collect(group, owner, gain, offsets, plastic);
    if (stage && stage->getStageObject()->isCycleEnabled())
      for (size_t index = known; index < plan.curves.size(); ++index)
        if (plan.curves[index].curve != gain)
          plan.cycleOwners[plan.curves[index].curve] = stage->getStageObject();
  }
  for (int i = 0; i < model.getFxsChannelCount(); ++i) {
    auto *group = model.getFxChannel(i);
    CurveEntry owner;
    owner.owner = CurveOwner::FxParameter;
    if (auto *fxGroup = dynamic_cast<FxChannelGroup *>(group)) owner.fx = fxGroup->getFx();
    collector.collect(group, owner, nullptr, {}, nullptr);
  }
}

}  // namespace

Plan planMove(TXsheet *sheet, int first, int last, int insertion, bool allowBake) {
  Plan plan;
  auto block = [&plan](const QString &kind, const QString &text, int column = -1,
                       TDoubleParam *curve = nullptr, TStageObject *object = nullptr) {
    plan.blockers.push_back(Blocker{kind, text, column, curve, object});
  };
  if (!sheet || first < 0 || last < first || last >= sheet->getFrameCount() ||
      insertion < 0 || insertion > sheet->getFrameCount()) {
    block("invalid_range",
          QObject::tr("The storyboard range is no longer valid. Refresh the panel and try again."));
    return plan;
  }
  plan.valid = true;
  if (insertion >= first && insertion <= last + 1) {
    plan.inPlace = true;
    return plan;
  }
  for (int c = 0; c < sheet->getColumnCount(); ++c) {
    auto *column = sheet->getColumn(c);
    if (!column) continue;
    if (column->isLocked())
      block("locked_column",
            QObject::tr("Unlock column %1 before moving all storyboard tracks.").arg(c + 1), c);
    auto *level = column->getLevelColumn();
    if (level && level->isTimeRemapActive()) {
      if (!allowBake)
        block("time_remap",
              QObject::tr("Column %1 uses source time remapping. Choose Bake Unsupported Timing to sample and rebase its playback curve together with the source exposures.").arg(c + 1), c);
      plan.remapped[level->getTimeRemapParam()] = level;
    }
  }
  auto *objects = sheet->getStageObjectTree();
  for (int i = 0; i < objects->getStageObjectCount(); ++i) {
    auto *object = objects->getStageObject(i);
    if (!object->isCycleEnabled()) continue;
    if (!allowBake)
      block("stage_cycle",
            QObject::tr("A stage object is cycling. Choose Bake Unsupported Timing to preserve its scene-frame output as finite keys."));
    addCycleOwners(object, plan);
  }

  plan.start = std::min(first, insertion);
  if (insertion > last + 1) {
    for (int row = last + 1; row < insertion; ++row) plan.source.push_back(row);
    for (int row = first; row <= last; ++row) plan.source.push_back(row);
  } else {
    for (int row = first; row <= last; ++row) plan.source.push_back(row);
    for (int row = insertion; row < first; ++row) plan.source.push_back(row);
  }
  if (static_cast<long long>(plan.source.size()) * sheet->getColumnCount() > 2000000) {
    block("snapshot_budget",
          QObject::tr("This move needs more than two million exposure snapshots. Split the scene into smaller sub-xsheets first."));
    return plan;
  }
  collectCurves(sheet, plan);
  // This command edits every animated track, including camera, offset, Plastic
  // and FX channels that have no column lock. Validate the complete set before
  // preparing samples or publishing any exposure/curve undo transaction.
  for (const auto &entry : plan.curves)
    if (entry.curve->isEditorLocked())
      block("locked_channel",
            QObject::tr("A Function Editor channel is locked. Unlock all animated channels in this xsheet before moving storyboard timing."),
            -1, entry.curve);
  // A locked stage object keeps its curves, the camera's included, where
  // they are; moving them would edit what the lock protects.
  std::set<TStageObject *> lockedObjects;
  for (const auto &entry : plan.curves)
    if (entry.stageObject && entry.stageObject->isLocked() &&
        lockedObjects.insert(entry.stageObject).second)
      block("locked_object",
            QObject::tr("Unlock the stage object %1 before moving its curves.")
                .arg(QString::fromStdString(entry.stageObject->getName())),
            -1, nullptr, entry.stageObject);
  std::set<int> cuts{plan.start + int(plan.source.size())};
  cuts.insert(plan.start - 1);
  const auto &source = plan.source;
  for (int row = 0; row < int(source.size()); ++row)
    if (row == 0 || row + 1 == int(source.size()) ||
        source[row] != source[row - 1] + 1 || source[row + 1] != source[row] + 1)
      cuts.insert(source[row]);
  plan.sampleStart = 0;
  plan.sampleEnd   = sheet->getFrameCount() - 1;
  for (auto &entry : plan.curves) {
    TDoubleParam *curve = entry.curve;
    if (curve->isCycleEnabled() || plan.cycleOwners.count(curve))
      entry.reasons.append("cycle");
    if (plan.remapped.count(curve)) entry.reasons.append("time_remap");
    for (int i = 0; i < curve->getKeyframeCount(); ++i) {
      const auto &key = curve->getKeyframe(i);
      if (!TDoubleKeyframe::isKeyframeBased(key.m_type)) {
        const QString reason = key.m_type == TDoubleKeyframe::File ? "non_keyframe_segment"
                                                                   : "expression";
        if (!entry.reasons.contains(reason)) entry.reasons.append(reason);
      }
      if (key.m_step != 1 && !entry.reasons.contains("step_not_one"))
        entry.reasons.append("step_not_one");
    }
    for (int frame : cuts)
      if (!canCut(curve, frame)) {
        if (!entry.reasons.contains("unrepresentable_cut"))
          entry.reasons.append("unrepresentable_cut");
        break;
      }
    entry.baked = !entry.reasons.isEmpty();
    if (entry.baked && entry.offsetLayer) entry.reasons.append("offset_layer");
    if (entry.baked && !allowBake)
      block("bake_required",
            QObject::tr("A channel crosses a panel boundary with interpolation or an expression that cannot be moved exactly. Choose Bake Unsupported Timing to sample it, or add boundary keys first."),
            -1, curve);
    const double a = std::floor(curve->getKeyframe(0).m_frame);
    const double b = std::ceil(curve->getKeyframe(curve->getKeyframeCount() - 1).m_frame);
    if (!std::isfinite(a) || !std::isfinite(b) || a < -1000000 || b > 1000000) {
      block("sample_range",
            QObject::tr("A function has keyframes outside the supported storyboard sampling range."),
            -1, curve);
      continue;
    }
    plan.sampleStart = std::min(plan.sampleStart, int(a));
    plan.sampleEnd   = std::max(plan.sampleEnd, int(b));
  }
  long long bakedCount = 0;
  for (const auto &entry : plan.curves) bakedCount += entry.baked ? 1 : 0;
  // A bounded, inspectable allocation instead of an unresponsive large bake.
  if (static_cast<long long>(plan.sampleEnd - plan.sampleStart + 1) * bakedCount > 2000000)
    block("sample_budget",
          QObject::tr("This move would create more than two million sampled keys. Split the scene into smaller sub-xsheets first."));
  return plan;
}

Transaction::Transaction(TXsheet *sheet, const Plan &plan)
    : m_sheet(sheet), m_start(plan.start), m_cycledObjects(plan.cycledObjects) {
  const int start = plan.start;
  const auto &source = plan.source;
  const int count = int(source.size());
  std::set<TDoubleParam *> baked;
  for (const auto &entry : plan.curves)
    if (entry.baked) baked.insert(entry.curve);
  std::vector<int> destination(count);
  for (int row = 0; row < count; ++row) destination[source[row] - start] = start + row;
  // Read every curve against the original graph before any track changes.
  for (const auto &entry : plan.curves) {
    TDoubleParam *parameter = entry.curve;
    CurveState state;
    state.target = parameter;
    state.before = new TDoubleParam(*parameter);
    if (baked.count(parameter)) state.after = new TDoubleParam(*parameter);
    else state.after = nativeMove(parameter, start, source);
    if (baked.count(parameter)) {
      state.after->clearKeyframes();
      state.after->enableCycle(false);
    }
    for (int row = plan.sampleStart; baked.count(parameter) && row <= plan.sampleEnd; ++row) {
      const int original = row >= start && row < start + count
                               ? source[row - start] : row;
      double sample = original;
      auto owner = plan.cycleOwners.find(parameter);
      if (owner != plan.cycleOwners.end()) sample = owner->second->paramsTime(original);
      double value = 0;
      std::string sampleError;
      // Batch sampling must reject a driven channel's GUI-safe fallback,
      // including errors in time-shifted or offset-layer references. Use the
      // shared native evaluator against our immutable source snapshot before
      // any exposure, audio, curve or undo entry is changed.
      if (!state.before->getValueChecked(sample, value, sampleError))
        throw std::runtime_error(QObject::tr("Frame %1: %2")
            .arg(sample + 1).arg(QString::fromStdString(sampleError)).toStdString());
      auto remap = plan.remapped.find(parameter);
      if (remap != plan.remapped.end()) {
        // Keep exposure editing and remapped playback in sync: translate
        // each looked-up source row through the same exposure permutation.
        const int keys = state.before->getKeyframeCount();
        int sourceRow = TimeRemap::remapRow(original, keys,
            state.before->keyframeIndexToFrame(0),
            state.before->keyframeIndexToFrame(keys - 1),
            state.before->isCycleEnabled(), value);
        if (sourceRow >= start && sourceRow < start + count)
          sourceRow = destination[sourceRow - start];
        value = sourceRow + 1.0;
      }
      if (!std::isfinite(value)) throw std::runtime_error("Nonfinite storyboard sample");
      TDoubleKeyframe key(row, value);
      key.m_type = key.m_prevType = TDoubleKeyframe::Linear;
      state.after->setKeyframe(key);
    }
    m_curves.push_back(state);
  }
  for (int c = 0; c < sheet->getColumnCount(); ++c) {
    auto *column = sheet->getColumn(c);
    if (!column || !column->getCellColumn()) continue;
    std::vector<TXshCell> before(count), after(count);
    sheet->getCells(start, c, count, before.data());
    for (int row = 0; row < count; ++row) after[row] = before[source[row] - start];
    if (auto *sound = column->getSoundColumn()) {
      // Snapshot clips rather than reconstructing the undo from cells:
      // crossings split on the cut and retain their original source offsets.
      SoundState state{c, sound->clone(), sound->clone()};
      auto *moved = state.after->getSoundColumn();
      moved->clearCells(start, count);
      moved->setCells(start, count, after.data());
      m_sounds.push_back(state);
    } else {
      m_columns.push_back(c);
      m_before.push_back(before);
      m_after.push_back(after);
    }
  }
  auto *tree = sheet->getStageObjectTree();
  for (int i = 0; i < tree->getStageObjectCount(); ++i) {
    auto *object = tree->getStageObject(i);
    auto *pins = object->getPinnedRangeSet();
    if (!pins || !pins->getRangeCount()) continue;
    PinState state{object, *pins, *pins};
    state.after.removeRange(start, start + count - 1);
    for (int row = 0; row < count;) {
      if (!pins->isPinned(source[row])) { ++row; continue; }
      int end = row;
      while (end + 1 < count && pins->isPinned(source[end + 1])) ++end;
      state.after.setRange(start + row, start + end);
      row = end + 1;
    }
    m_pins.push_back(state);
  }
  m_tagsBefore = sheet->getNavigationTags()->m_tags;
  m_tagsAfter = m_tagsBefore;
  for (auto &tag : m_tagsAfter)
    if (tag.m_frame >= start && tag.m_frame < start + count)
      tag.m_frame = destination[tag.m_frame - start];
  std::sort(m_tagsAfter.begin(), m_tagsAfter.end());
}

void Transaction::apply(bool after) const {
  auto *sheet = m_sheet.getPointer();
  const auto &cells = after ? m_after : m_before;
  for (size_t i = 0; i < cells.size(); ++i)
    sheet->setCells(m_start, m_columns[i], int(cells[i].size()), cells[i].data());
  for (const auto &sound : m_sounds) {
    auto *column = sheet->getColumn(sound.column)->getSoundColumn();
    column->assignLevels((after ? sound.after : sound.before)->getSoundColumn());
  }
  for (const auto &curve : m_curves)
    curve.target->copy((after ? curve.after : curve.before).getPointer());
  for (const auto &pin : m_pins) {
    *pin.object->getPinnedRangeSet() = after ? pin.after : pin.before;
    pin.object->invalidate();
  }
  for (const auto &object : m_cycledObjects) {
    object->enableCycle(!after);
    object->invalidate();
  }
  sheet->getNavigationTags()->m_tags = after ? m_tagsAfter : m_tagsBefore;
  sheet->invalidateSound();
  sheet->updateFrameCount();
}

int Transaction::size() const {
  size_t size = sizeof(*this);
  for (const auto &cells : m_before) size += 2 * cells.size() * sizeof(TXshCell);
  for (const auto &curve : m_curves)
    size += (curve.before->getKeyframeCount() + curve.after->getKeyframeCount()) * sizeof(TDoubleKeyframe);
  for (const auto &pin : m_pins)
    size += sizeof(PinState) + (pin.before.getRangeCount() + pin.after.getRangeCount()) * sizeof(TPinnedRangeSet::Range);
  for (const auto &sound : m_sounds)
    size += (sound.before->getSoundColumn()->getRowCount() +
             sound.after->getSoundColumn()->getRowCount()) * sizeof(TXshCell);
  return int(std::min<size_t>(size, std::numeric_limits<int>::max()));
}

std::unique_ptr<Transaction> prepareMove(TXsheet *sheet, const Plan &plan) {
  return std::make_unique<Transaction>(sheet, plan);
}

}  // namespace StoryboardTiming
