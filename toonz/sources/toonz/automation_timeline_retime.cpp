#include "automation_timeline_retime.h"

#include "automation.h"
#include "automation_annotations.h"
#include "automation_cell_retime.h"
#include "automation_cells.h"
#include "automation_consequences.h"
#include "automation_expression_graph.h"
#include "automation_fx_parameter.h"
#include "automation_ik.h"
#include "automation_remap.h"
#include "automation_rig.h"
#include "automation_scene_host.h"
#include "automation_scene_shared.h"
#include "automation_timing_planner.h"

#include "tdoubleparam.h"
#include "tfx.h"
#include "tparamcontainer.h"
#include "tparamset.h"
#include "toonz/fxdag.h"
#include "toonz/navigationtags.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/timeremap.h"
#include "toonz/toonzscene.h"
#include "toonz/tpinnedrangeset.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshnoteset.h"
#include "toonz/txshsoundcolumn.h"
#include "toonz/txshzeraryfxcolumn.h"

#include <QSet>

#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <vector>

namespace GroundzeroAutomation {
namespace {

using Stage = TStageObject;

constexpr int MaxRow          = 999999;
constexpr int MaxListed       = 256;
constexpr int MaxReported     = 256;
constexpr int MaxTracks       = 16384;
constexpr int MaxBakedRows    = 100000;
constexpr int LastPinFrame    = 1000000;
constexpr qint64 MaxStored    = 1000000;
constexpr qint64 MaxRemapRows = 1000000;

[[noreturn]] void refuseRetime(const QString& reason, const QString& message,
                               QJsonObject details = {}) {
  details.insert("reason", reason);
  throw Error("invalid_params", message, details);
}

// ------------------------------------------------------------------ request

struct Selection final {
  bool all = true;
  QSet<TXshColumn*> columns;
  bool camera = false;
  QSet<TStageObject*> objects;
};

struct Request final {
  TimingRowMap map;
  Selection tracks;
  TimingCurvePolicy curves;
  bool soundShift = false;
  bool notes      = true;
  bool marks      = true;
  bool tags       = true;
  ConsequenceRequest consequences;
};

int requiredInt(const QJsonObject& object, const QString& field) {
  const QJsonValue value = object.value(field);
  if (!value.isDouble())
    refuseRetime("missing_field", "The operation needs " + field + ".",
                 {{"field", field}});
  return value.toInt();
}

void refuseField(const QJsonObject& object, const QString& field,
                 const QString& message) {
  if (object.contains(field))
    refuseRetime("unexpected_field", message, {{"field", field}});
}

TimingRowMap readMap(const QJsonObject& interval,
                     const QJsonObject& operation) {
  const int start  = interval.value("start_row").toInt();
  const int length = interval.value("length").toInt();
  if (operation.value("kind").toString() == "stretch") {
    refuseField(operation, "rows", "A stretch takes new_length, not rows.");
    const int newLength = requiredInt(operation, "new_length");
    if (qint64(start) + length - 1 > MaxRow)
      refuseRetime("frame_range", "The interval ends past row 999999.");
    return TimingRowMap::stretch(start, length, newLength);
  }
  refuseField(operation, "new_length", "A shift takes rows, not new_length.");
  const int rows = requiredInt(operation, "rows");
  if (rows == 0) refuseRetime("zero_rows", "A shift moves at least one row.");
  if (rows > 0) return TimingRowMap::insert(start, rows);
  if (-rows != length)
    refuseRetime("interval_mismatch",
                 "A removal's interval is the removed span: length must equal "
                 "-rows.",
                 {{"length", length}, {"rows", rows}});
  if (qint64(start) + length - 1 > MaxRow)
    refuseRetime("frame_range", "The interval ends past row 999999.");
  return TimingRowMap::remove(start, -rows);
}

Selection readSelection(Document& document, TXsheet& sheet,
                        const QJsonObject& tracks) {
  Selection selection;
  selection.all = tracks.value("kind").toString() == "all";
  if (selection.all) {
    for (const char* field :
         {"column_ids", "include_camera", "include_objects"})
      refuseField(tracks, field, "tracks kind all takes no list.");
    return selection;
  }
  const QJsonArray columns = tracks.value("column_ids").toArray();
  if (columns.isEmpty())
    refuseRetime("missing_field", "tracks kind listed needs column_ids.",
                 {{"field", "column_ids"}});
  for (const QJsonValue& value : columns) {
    TXshColumn* column = document.column(value.toString());
    SceneShared::columnIndex(document, column);
    if (selection.columns.contains(column))
      refuseRetime("duplicate_column", "A column is listed twice.",
                   {{"column_id", value}});
    selection.columns.insert(column);
  }
  selection.camera = tracks.value("include_camera").toBool();
  for (const QJsonValue& value : tracks.value("include_objects").toArray()) {
    TStageObject* object = document.object(value.toString());
    if (sheet.getStageObjectTree()->getStageObject(object->getId(), false) !=
        object)
      throw Error("stale_handle", "The object is not on the current sheet.",
                  {{"object_id", value}});
    selection.objects.insert(object);
  }
  return selection;
}

Request readRequest(Document& document, TXsheet& sheet,
                    const QJsonObject& params) {
  Request request;
  request.map = readMap(params.value("interval").toObject(),
                        params.value("operation").toObject());
  request.tracks =
      readSelection(document, sheet, params.value("tracks").toObject());
  const QJsonObject curves = params.value("curve_policy").toObject();
  request.curves.bakeInexact =
      curves.value("kind").toString() == "bake_inexact";
  if (!request.curves.bakeInexact)
    refuseField(curves, "new_key_interpolation",
                "new_key_interpolation belongs to bake_inexact.");
  request.curves.constantKeys =
      curves.value("new_key_interpolation").toString() == "constant";
  request.soundShift = params.value("sound_policy").toString() == "shift_only";
  const QJsonObject notes = params.value("annotation_policy").toObject();
  request.notes           = notes.value("notes").toString() == "move_with_rows";
  request.marks = notes.value("cell_marks").toString() == "move_with_rows";
  request.tags  = notes.value("tags").toString() == "move_with_rows";
  request.consequences = consequenceRequest(params, timingLossKinds());
  return request;
}

QJsonObject retimeMapJson(const TimingRowMap& map) {
  switch (map.kind()) {
  case TimingRowMap::Kind::Insert:
    return {
        {"interval", QJsonObject{{"start_row", map.start()}, {"length", 1}}},
        {"operation",
         QJsonObject{{"kind", "shift"}, {"rows", map.newLength()}}}};
  case TimingRowMap::Kind::Remove:
    return {{"interval", QJsonObject{{"start_row", map.start()},
                                     {"length", map.oldLength()}}},
            {"operation",
             QJsonObject{{"kind", "shift"}, {"rows", -map.oldLength()}}}};
  case TimingRowMap::Kind::Stretch:
  case TimingRowMap::Kind::Move:
    break;
  }
  return {{"interval", QJsonObject{{"start_row", map.start()},
                                   {"length", map.oldLength()}}},
          {"operation",
           QJsonObject{{"kind", "stretch"}, {"new_length", map.newLength()}}}};
}

// ------------------------------------------------------------------- tracks

struct Track final {
  QJsonObject id;
  QString kind;
  QString treatment;
  QStringList reasons;
  bool locked     = false;
  bool roundTrips = true;
  int bakedRows   = 0;
  int dropped     = 0;
  QJsonObject extra;
  TStageObject* object = nullptr;
  int channel          = -1;
  std::function<void()> apply;
  std::function<bool()> verify;

  QJsonObject trackRecord() const {
    QJsonObject record{{"track", id},
                       {"kind", kind},
                       {"treatment", treatment},
                       {"reasons", QJsonArray::fromStringList(reasons)}};
    for (auto it = extra.begin(); it != extra.end(); ++it)
      record.insert(it.key(), it.value());
    return record;
  }
};

bool sameRetimedCurve(const TDoubleParam& curve,
                      const AnimationCurveEdit& edit) {
  if (curve.getKeyframeCount() != int(edit.keys.size()) ||
      curve.isCycleEnabled() != edit.cycle ||
      curve.getDefaultValue() != edit.defaultValue)
    return false;
  for (int index = 0; index < curve.getKeyframeCount(); ++index) {
    const TDoubleKeyframe key   = curve.getKeyframe(index);
    const TDoubleKeyframe& want = edit.keys[index];
    if (key.m_frame != want.m_frame || key.m_value != want.m_value ||
        key.m_type != want.m_type || key.m_step != want.m_step ||
        key.m_speedIn != want.m_speedIn || key.m_speedOut != want.m_speedOut)
      return false;
  }
  return true;
}

bool showsChildLevel(const CellModel& cells) {
  for (int row = cells.first(); row <= cells.last(); ++row) {
    const TXshCell cell = cells.at(row);
    if (!cell.isEmpty() && cell.m_level->getChildLevel()) return true;
  }
  return false;
}

CellOp retimeCellOp(const TimingRowMap& map, const CellModel& before) {
  switch (map.kind()) {
  case TimingRowMap::Kind::Insert:
    return CellOp{CellOp::Insert, map.start(), map.newLength(), {}, {}, {}};
  case TimingRowMap::Kind::Remove:
    return CellOp{CellOp::Remove, map.start(), map.oldLength(), {}, {}, {}};
  case TimingRowMap::Kind::Stretch:
  case TimingRowMap::Kind::Move:
    break;
  }
  RetimeRequest request;
  request.kind      = RetimeKind::TimeStretch;
  request.start     = map.start();
  request.length    = map.oldLength();
  request.newLength = map.newLength();
  return retimeOp(request, before);
}

using Ranges = std::vector<std::pair<int, int>>;

Ranges pinRanges(const TStageObject& object) {
  Ranges ranges;
  const TPinnedRangeSet* set = object.getPinnedRangeSet();
  for (int index = 0; index < set->getRangeCount(); ++index)
    ranges.push_back({set->getRangeByIndex(index)->first,
                      set->getRangeByIndex(index)->second});
  return ranges;
}

// Pinned ranges under a shift: rows inserted at a pinned row join its range,
// so an IK skeleton stays covered; removed rows leave their ranges, and a
// range that reaches the last frame keeps reaching it.
Ranges shiftedRanges(const Ranges& ranges, const TimingRowMap& map) {
  const int s = map.start();
  Ranges result;
  for (const auto& [a, b] : ranges) {
    int first = a;
    int last  = b;
    if (map.kind() == TimingRowMap::Kind::Insert) {
      const int r = map.newLength();
      first =
          a <= s ? a : int(std::min<qint64>(qint64(a) + r, LastPinFrame + 1));
      last = b < s ? b : int(std::min<qint64>(qint64(b) + r, LastPinFrame));
    } else {
      const int n = map.oldLength();
      first       = a < s ? a : (a < s + n ? s : a - n);
      last = b == LastPinFrame ? b : (b < s ? b : (b < s + n ? s - 1 : b - n));
    }
    if (first <= last) result.push_back({first, last});
  }
  return result;
}

bool coversAll(Ranges ranges) {
  std::sort(ranges.begin(), ranges.end());
  int next = 0;
  for (const auto& [first, last] : ranges) {
    if (first != next) return false;
    next = last + 1;
  }
  return next > LastPinFrame;
}

bool isIkRoot(const TStageObject& object) {
  return (object.getStatus() & Stage::STATUS_MASK) == Stage::IK;
}

struct Clip final {
  TXshSoundLevel* level;
  int start;
  int startOffset;
  int endOffset;
  int visibleStart;
  int visibleEnd;
  bool operator==(const Clip& other) const {
    return level == other.level && start == other.start &&
           startOffset == other.startOffset && endOffset == other.endOffset;
  }
};

std::vector<Clip> clipsOf(const TXshSoundColumn& column) {
  std::vector<Clip> clips;
  for (int index = 0; index < column.getClipCount(); ++index) {
    const ColumnLevel* clip = column.getClip(index);
    clips.push_back({clip->getSoundLevel(), clip->getStartFrame(),
                     clip->getStartOffset(), clip->getEndOffset(),
                     clip->getVisibleStartFrame(), clip->getVisibleEndFrame()});
  }
  return clips;
}

int remappedRow(const TDoubleParam& curve, int row) {
  const int count = curve.getKeyframeCount();
  if (count == 0) return row;
  return TimeRemap::remapRow(row, count, curve.keyframeIndexToFrame(0),
                             curve.keyframeIndexToFrame(count - 1),
                             curve.isCycleEnabled(), curve.getValue(row));
}

// ------------------------------------------------------------------ planner

class Retime final {
public:
  Retime(Context& context, Document& document, const Request& request)
      : m_context(context)
      , m_document(document)
      , m_sheet(*document.scene->getXsheet())
      , m_request(request)
      , m_map(request.map) {}

  void plan() {
    planColumns();
    planObjects();
    planIkCover();
    planEffects();
    planNotes();
    planTags();
    planExpressions();
  }
  void requireUnlocked() const;
  void requireBudgets() const;
  Plan consequences() const;
  bool blocked() const;
  bool apply();

private:
  Track& add(const QJsonObject& id, const QString& kind, bool included,
             const QString& excluded = TimingReason::ExcludedByCaller) {
    m_tracks.emplace_back();
    Track& track = m_tracks.back();
    track.id     = id;
    track.kind   = kind;
    if (!included) {
      track.treatment = TimingTreatment::Excluded;
      track.reasons   = QStringList{excluded};
    }
    return track;
  }
  bool columnIncluded(TXshColumn* column) const {
    return m_request.tracks.all || m_request.tracks.columns.contains(column);
  }
  bool objectIncluded(TStageObject* object) const;
  bool columnLocked(int index) const {
    TXshColumn* column   = m_sheet.getColumn(index);
    TStageObject* object = m_sheet.getStageObjectTree()->getStageObject(
        TStageObjectId::ColumnId(index), false);
    return (column && column->isLocked()) || (object && object->isLocked());
  }
  void planColumns();
  void planCells(int index, TXshColumn* column, const QString& id);
  void planRemap(int index, TXshLevelColumn* column, const QString& id,
                 const CellPlan& cells, bool changed);
  void planSound(int index, TXshSoundColumn* column, const QString& id);
  void planMarks(int index, TXshColumn* column, const QString& id);
  void planObjects();
  void planCurve(TDoubleParam* curve, const QJsonObject& id,
                 const QString& kind, bool included, bool locked,
                 TStageObject* object = nullptr, int channel = -1);
  void planPins(TStageObject* object, bool included, bool locked);
  void planIkCover();
  void planEffects();
  void planEffect(TFx* handle, TFx* owner);
  void planNotes();
  void planTags();
  void planExpressions();

  Context& m_context;
  Document& m_document;
  TXsheet& m_sheet;
  const Request& m_request;
  const TimingRowMap m_map;
  std::deque<Track> m_tracks;
  std::vector<CellPlan> m_cells;
  QSet<TStageObject*> m_changedObjects;
  QSet<TDoubleParam*> m_seenCurves;
  std::map<TStageObject*, Ranges> m_plannedPins;
  qint64 m_stored = 0;
};

bool Retime::objectIncluded(TStageObject* object) const {
  const Selection& selection = m_request.tracks;
  if (selection.all) return true;
  const TStageObjectId id = object->getId();
  if (id.isColumn())
    return selection.columns.contains(m_sheet.getColumn(id.getIndex()));
  if (id.isCamera()) return selection.camera;
  return selection.objects.contains(object);
}

void Retime::planColumns() {
  for (int index = 0; index < m_sheet.getColumnCount(); ++index) {
    TXshColumn* column = m_sheet.getColumn(index);
    if (!column || column->isEmpty()) continue;
    const QString id = m_document.idForColumn(column);
    if (TXshSoundColumn* sound = column->getSoundColumn())
      planSound(index, sound, id);
    else if (column->getCellColumn())
      planCells(index, column, id);
    planMarks(index, column, id);
  }
  if (m_stored > MaxStored)
    throw Error("scene_limit",
                "The document would store more than 1,000,000 cells.");
}

void Retime::planCells(int index, TXshColumn* column, const QString& id) {
  CellPlan plan;
  plan.column   = column;
  plan.index    = index;
  plan.columnId = id;
  plan.before   = CellModel::read(m_sheet, index);
  plan.ops.push_back(retimeCellOp(m_map, plan.before));
  modelCellPlan(plan);
  m_stored += plan.after.span();
  const bool changed = !plan.before.equals(plan.after);
  if (TXshLevelColumn* level = column->getLevelColumn())
    if (level->isTimeRemapActive()) planRemap(index, level, id, plan, changed);
  if (!changed) return;
  if (plan.after.last() > MaxRow)
    throw Error("scene_limit", "No cell may be stored past row 999999.",
                {{"column_id", id}});
  const bool nested = showsChildLevel(plan.before);
  const bool listed = columnIncluded(column);
  Track& track =
      add({{"column_id", id}},
          nested ? TimingKind::NestedInstance : TimingKind::Cells, listed);
  track.locked = columnLocked(index);
  if (!listed) return;
  track.treatment = TimingTreatment::Exact;
  if (nested) track.reasons.append(TimingReason::NestedDefinition);
  CellPlan back;
  back.before = plan.after;
  back.ops.push_back(retimeCellOp(m_map.inverse(), plan.after));
  modelCellPlan(back);
  track.roundTrips = back.after.equals(plan.before);
  m_cells.push_back(plan);
}

// A remap moves with its column's rows under a shift: key rows and the
// source rows they show move as the cells do; the plan holds only when every
// output row outside the inserted rows shows the cell it showed before.
void Retime::planRemap(int index, TXshLevelColumn* column, const QString& id,
                       const CellPlan& cells, bool changed) {
  const TDoubleParam& curve = *column->getTimeRemapParam();
  TDoubleParamP moved(new TDoubleParam(curve));
  bool exact   = true;
  bool touched = changed;
  std::map<int, TDoubleKeyframe> keys;
  for (int key = 0; key < curve.getKeyframeCount(); ++key) {
    TDoubleKeyframe record = curve.getKeyframe(key);
    const qint64 source    = qint64(record.m_value) - 1;
    touched =
        touched || record.m_frame >= m_map.start() || source >= m_map.start();
    qint64 row = 0, shown = 0;
    exact          = exact && m_map.image(qint64(record.m_frame), row) &&
                     m_map.image(source, shown);
    record.m_frame = double(row);
    record.m_value = double(shown + 1);
    keys[key]      = record;
  }
  if (!touched) return;
  if (m_map.kind() == TimingRowMap::Kind::Stretch) exact = false;
  const bool listed = columnIncluded(column);
  Track& track      = add({{"column_id", id}}, TimingKind::Remap, listed);
  track.locked      = columnLocked(index);
  if (!listed) return;
  track.treatment = TimingTreatment::Exact;
  if (exact) {
    moved->setKeyframes(keys);
    const int count  = curve.getKeyframeCount();
    const int period = int(curve.keyframeIndexToFrame(count - 1) -
                           curve.keyframeIndexToFrame(0)) +
                       1;
    const qint64 last =
        std::max<qint64>({cells.before.last(), cells.after.last(),
                          qint64(moved->keyframeIndexToFrame(count - 1))}) +
        (curve.isCycleEnabled() ? 2 * qint64(period) : 0) + 2;
    exact = last <= MaxRemapRows;
    for (qint64 row = 0; exact && row <= last; ++row) {
      qint64 image = 0;
      if (!m_map.image(row, image)) continue;
      exact = cells.before.at(remappedRow(curve, int(row))) ==
              cells.after.at(remappedRow(*moved, int(image)));
    }
  }
  if (!exact) {
    track.treatment = TimingTreatment::Blocked;
    track.reasons.append(TimingReason::TimeRemap);
    return;
  }
  TDoubleParam* target = column->getTimeRemapParam();
  track.apply          = [target, moved] { target->copy(moved.getPointer()); };
  AnimationCurveEdit edit;
  for (const auto& [key, record] : keys) edit.keys.push_back(record);
  edit.defaultValue = curve.getDefaultValue();
  edit.cycle        = curve.isCycleEnabled();
  track.verify = [target, edit] { return sameRetimedCurve(*target, edit); };
}

void Retime::planSound(int index, TXshSoundColumn* column, const QString& id) {
  const std::vector<Clip> clips = clipsOf(*column);
  const int s                   = m_map.start();
  const int end                 = s + m_map.oldLength();
  bool moves = false, crosses = false;
  std::vector<Clip> after;
  for (Clip clip : clips) {
    if (m_map.kind() == TimingRowMap::Kind::Remove) {
      crosses = crosses || (clip.visibleStart < end && clip.visibleEnd >= s);
      if (clip.visibleStart >= end) clip.start -= m_map.oldLength();
    } else {
      crosses = crosses || (clip.visibleStart < s && clip.visibleEnd >= s);
      if (clip.visibleStart >= s) clip.start += m_map.newLength();
    }
    moves = moves || clip.visibleStart >= s;
    after.push_back(clip);
  }
  if (!moves) return;
  const bool listed  = columnIncluded(column);
  const bool stretch = m_map.kind() == TimingRowMap::Kind::Stretch;
  const QString why  = !listed || !stretch ? TimingReason::ExcludedByCaller
                                           : TimingReason::SoundStretch;
  Track& track       = add({{"column_id", id}}, TimingKind::Sound,
                           listed && !stretch && m_request.soundShift, why);
  track.locked       = columnLocked(index);
  if (track.treatment == TimingTreatment::Excluded) return;
  if (crosses) {
    track.treatment = TimingTreatment::Blocked;
    track.reasons.append(TimingReason::UnrepresentableCut);
    return;
  }
  track.treatment        = TimingTreatment::Exact;
  TXsheet* sheet         = &m_sheet;
  const TimingRowMap map = m_map;
  track.apply            = [sheet, index, map] {
    if (map.kind() == TimingRowMap::Kind::Insert)
      sheet->insertCells(map.start(), index, map.newLength());
    else
      sheet->removeCells(map.start(), index, map.oldLength());
  };
  track.verify = [column, after] { return clipsOf(*column) == after; };
}

void Retime::planMarks(int index, TXshColumn* owner, const QString& id) {
  TXshCellColumn* column = owner->getCellColumn();
  if (!column) return;
  const QMap<int, int> marks = column->getCellMarks();
  QMap<int, int> moved;
  int dropped = 0;
  for (auto it = marks.begin(); it != marks.end(); ++it) {
    const int row = m_map.place(it.key());
    if (m_map.removes(it.key()) || moved.contains(row) || row > MaxRow)
      ++dropped;
    else
      moved.insert(row, it.value());
  }
  if (moved == marks) return;
  const bool listed = columnIncluded(owner) && m_request.marks;
  Track& track      = add({{"column_id", id}}, TimingKind::CellMarks, listed);
  track.locked      = columnLocked(index);
  if (!listed) return;
  track.treatment = TimingTreatment::Exact;
  track.dropped   = dropped;
  if (dropped) track.extra.insert("dropped_cell_marks", dropped);
  const TimingRowMap back = m_map.inverse();
  bool roundTrips         = dropped == 0;
  for (auto it = moved.begin(); roundTrips && it != moved.end(); ++it)
    roundTrips = marks.contains(back.place(it.key()));
  track.roundTrips = roundTrips;
  track.apply      = [column, moved] {
    column->clearCellMarks();
    for (auto it = moved.begin(); it != moved.end(); ++it)
      column->setCellMark(it.key(), it.value());
  };
  track.verify = [column, moved] { return column->getCellMarks() == moved; };
}

void Retime::planObjects() {
  TStageObjectTree* tree = m_sheet.getStageObjectTree();
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    TStageObject* object    = tree->getStageObject(index);
    const TStageObjectId id = object->getId();
    if (id.isColumn() && id.getIndex() >= m_sheet.getColumnCount()) continue;
    const bool included = objectIncluded(object);
    const bool locked =
        object->isLocked() || (id.isColumn() && columnLocked(id.getIndex()));
    const QString handle = m_document.idForObject(object);
    for (int channel = 0; channel < Stage::T_ChannelCount; ++channel)
      planCurve(
          object->getParam(Stage::Channel(channel)),
          {{"object_id", handle}, {"channel", expressionChannelName(channel)}},
          TimingKind::StageCurve, included, locked, object, channel);
    for (int layer = 0; layer < object->getOffsetLayerCount(); ++layer) {
      const Stage::OffsetLayer& offset = object->getOffsetLayer(layer);
      const QString name               = QString::fromStdWString(offset.m_name);
      planCurve(offset.m_weight.getPointer(),
                {{"object_id", handle}, {"layer", name}, {"channel", "weight"}},
                TimingKind::OffsetLayer, included, locked, object);
      for (int channel = 0; channel < Stage::T_ChannelCount; ++channel)
        if (offset.m_channels[channel])
          planCurve(offset.m_channels[channel].getPointer(),
                    {{"object_id", handle},
                     {"layer", name},
                     {"channel", expressionChannelName(channel)}},
                    TimingKind::OffsetLayer, included, locked, object);
    }
    planPins(object, included, locked);
  }
}

void Retime::planCurve(TDoubleParam* curve, const QJsonObject& id,
                       const QString& kind, bool included, bool locked,
                       TStageObject* object, int channel) {
  if (!curve || m_seenCurves.contains(curve)) return;
  m_seenCurves.insert(curve);
  const TimingCurvePlan plan = planTimingCurve(*curve, m_map, m_request.curves);
  if (plan.unchanged) return;
  if (object) m_changedObjects.insert(object);
  Track& track  = add(id, kind, included);
  track.locked  = locked;
  track.object  = object;
  track.channel = channel;
  if (!included) return;
  track.treatment = plan.treatment;
  track.reasons   = plan.reasons;
  if (plan.treatment == TimingTreatment::Blocked) return;
  if (plan.baked) {
    track.extra.insert("bake_report", plan.report.toJsonObject());
    track.bakedRows  = plan.bakedRows;
    track.roundTrips = false;
  } else {
    track.roundTrips = timingCurveRoundTrips(*curve, m_map, plan.edit);
  }
  const AnimationCurveEdit edit = plan.edit;
  track.apply  = [curve, edit] { applyAnimationCurveEdit(*curve, edit); };
  track.verify = [curve, edit] { return sameRetimedCurve(*curve, edit); };
}

void Retime::planPins(TStageObject* object, bool included, bool locked) {
  if (!object->getId().isColumn()) return;
  const Ranges ranges = pinRanges(*object);
  if (ranges.empty()) return;
  const bool stretch = m_map.kind() == TimingRowMap::Kind::Stretch;
  Ranges moved       = ranges;
  bool touched       = false;
  for (const auto& range : ranges)
    touched = touched || range.second >= m_map.start();
  if (!stretch) moved = shiftedRanges(ranges, m_map);
  if (stretch ? !touched : moved == ranges) return;
  Track& track = add({{"object_id", m_document.idForObject(object)}},
                     TimingKind::Pins, included);
  track.locked = locked;
  track.object = object;
  if (!included) return;
  if (stretch) {
    track.treatment = TimingTreatment::Blocked;
    track.reasons.append(TimingReason::PinStretch);
    return;
  }
  track.treatment       = TimingTreatment::Exact;
  m_plannedPins[object] = moved;
  track.roundTrips      = shiftedRanges(moved, m_map.inverse()) == ranges;
  track.apply           = [object, moved] {
    TPinnedRangeSet* set = object->getPinnedRangeSet();
    set->removeAllRanges();
    for (const auto& [first, last] : moved) set->setRange(first, last);
  };
  track.verify = [object, moved] { return pinRanges(*object) == moved; };
}

// IK-COVER after the move: every IK root's skeleton keeps exactly one pinned
// bone at every frame; a listed retime that moves only some bones' pins can
// break it, and then the root's pins are blocked.
void Retime::planIkCover() {
  for (int index = 0; index < m_sheet.getColumnCount(); ++index) {
    TStageObject* root = m_sheet.getStageObjectTree()->getStageObject(
        TStageObjectId::ColumnId(index), false);
    if (!root || !isIkRoot(*root)) continue;
    Ranges all;
    for (TStageObject* bone :
         automationSkeletonBones(*m_document.scene, *root)) {
      const auto planned = m_plannedPins.find(bone);
      const Ranges ranges =
          planned != m_plannedPins.end() ? planned->second : pinRanges(*bone);
      all.insert(all.end(), ranges.begin(), ranges.end());
    }
    if (coversAll(all)) continue;
    Track& track    = add({{"object_id", m_document.idForObject(root)}},
                          TimingKind::Pins, true);
    track.object    = root;
    track.treatment = TimingTreatment::Blocked;
    track.reasons.append(TimingReason::UnrepresentableCut);
  }
}

void Retime::planEffects() {
  std::vector<std::pair<TFx*, TFx*>> effects;
  // The tracks, the plan digest and the capped track list follow this order,
  // so it must not be the address order of the set.
  for (TFx* fx : m_sheet.getFxDag()->getInternalFxs()->orderedFxs())
    effects.push_back({fx, fx});
  for (int index = 0; index < m_sheet.getColumnCount(); ++index) {
    TXshColumn* column         = m_sheet.getColumn(index);
    TXshZeraryFxColumn* zerary = column ? column->getZeraryFxColumn() : nullptr;
    TZeraryColumnFx* wrapper   = zerary ? zerary->getZeraryColumnFx() : nullptr;
    if (wrapper && wrapper->getZeraryFx())
      effects.push_back({wrapper, wrapper->getZeraryFx()});
  }
  for (const auto& [handle, owner] : effects) planEffect(handle, owner);
}

void Retime::planEffect(TFx* handle, TFx* owner) {
  bool locked = false;
  try {
    automationRequireColumnUnlocked(&m_sheet, handle);
  } catch (const Error& error) {
    if (error.code != "locked") throw;
    locked = true;
  }
  const QString fxId      = m_document.idForFx(handle);
  const bool included     = m_request.tracks.all;
  TParamContainer* params = owner->getParams();
  for (int index = 0; index < params->getParamCount(); ++index) {
    const TParamVar* entry = params->getParamVar(index);
    TParam* param          = entry->getParam();
    const QString name     = QString::fromStdString(entry->getName());
    if (auto* curve = dynamic_cast<TDoubleParam*>(param)) {
      planCurve(curve, {{"fx_id", fxId}, {"channel", name}},
                TimingKind::FxCurve, included, locked);
      continue;
    }
    if (auto* set = dynamic_cast<TParamSet*>(param)) {
      for (int part = 0; part < set->getParamCount(); ++part)
        planCurve(
            dynamic_cast<TDoubleParam*>(set->getParam(part).getPointer()),
            {{"fx_id", fxId},
             {"channel",
              name + "." + QString::fromStdString(set->getParamName(part))}},
            TimingKind::FxCurve, included, locked);
      continue;
    }
    if (!param || !param->hasKeyframes()) continue;
    Track& track = add({{"fx_id", fxId}, {"channel", name}},
                       TimingKind::FxCurve, included);
    track.locked = locked;
    if (!included) continue;
    track.treatment = TimingTreatment::Blocked;
    track.reasons.append(TimingReason::NonKeyframeSegment);
  }
}

void Retime::planNotes() {
  TXshNoteSet* notes = m_sheet.getNotes();
  std::vector<int> rows;
  bool changed = false, roundTrips = true;
  for (int index = 0; index < notes->getCount(); ++index) {
    const int row   = notes->getNoteRow(index);
    const int moved = m_map.place(row);
    if (moved > MaxRow)
      throw Error("scene_limit", "A note would move past row 999999.");
    changed    = changed || moved != row;
    roundTrips = roundTrips && !m_map.removes(row) &&
                 m_map.inverse().place(moved) == row;
    rows.push_back(moved);
  }
  if (!changed) return;
  Track& track = add({}, TimingKind::Notes, m_request.notes);
  if (!m_request.notes) return;
  track.treatment  = TimingTreatment::Exact;
  track.roundTrips = roundTrips;
  track.apply      = [notes, rows] {
    for (int index = 0; index < int(rows.size()); ++index)
      notes->setNoteRow(index, rows[index]);
  };
  track.verify = [notes, rows] {
    for (int index = 0; index < int(rows.size()); ++index)
      if (notes->getNoteRow(index) != rows[index]) return false;
    return true;
  };
}

void Retime::planTags() {
  NavigationTags* tags = m_sheet.getNavigationTags();
  std::vector<int> frames;
  QSet<int> taken;
  bool changed = false, roundTrips = true;
  QJsonArray collisions;
  for (const NavigationTags::Tag& tag : tags->getTags()) {
    const int frame = m_map.place(tag.m_frame);
    if (taken.contains(frame)) collisions.append(frame);
    taken.insert(frame);
    changed    = changed || frame != tag.m_frame;
    roundTrips = roundTrips && !m_map.removes(tag.m_frame) &&
                 m_map.inverse().place(frame) == tag.m_frame;
    frames.push_back(frame);
  }
  if (!changed) return;
  Track& track = add({}, TimingKind::Tags, m_request.tags);
  if (!m_request.tags) return;
  if (!collisions.isEmpty())
    throw Error("already_exists",
                "Two tags would land on one row; move or remove one first, "
                "or keep tag rows.",
                {{"frames", collisions}});
  for (const int frame : frames)
    if (frame > MaxRow)
      throw Error("scene_limit", "A tag would move past row 999999.");
  track.treatment  = TimingTreatment::Exact;
  track.roundTrips = roundTrips;
  track.apply      = [tags, frames] {
    for (int index = 0; index < int(frames.size()); ++index)
      tags->m_tags[index].m_frame = frames[index];
    std::sort(tags->m_tags.begin(), tags->m_tags.end());
  };
  track.verify = [tags] {
    return std::is_sorted(tags->m_tags.begin(), tags->m_tags.end());
  };
}

// Under a listed retime, an expression and the curves it reads must move
// together: one that moves while the other stays would read another frame's
// value. Such an expression curve is blocked.
void Retime::planExpressions() {
  if (m_request.tracks.all) return;
  const ExpressionGraph graph(m_sheet);
  for (const ExpressionCurveInfo& info : graph.curves()) {
    TStageObject* owner = info.id.object;
    bool split          = false;
    for (const ExpressionSegment& segment : info.segments)
      for (TStageObject* target : segment.targets)
        split = split ||
                (target && objectIncluded(owner) != objectIncluded(target) &&
                 (m_changedObjects.contains(owner) ||
                  m_changedObjects.contains(target)));
    if (!split) continue;
    Track* found = nullptr;
    for (Track& track : m_tracks)
      if (track.kind == TimingKind::StageCurve && track.object == owner &&
          track.channel == info.id.channel)
        found = &track;
    if (!found)
      found = &add({{"object_id", m_document.idForObject(owner)},
                    {"channel", expressionChannelName(info.id.channel)}},
                   TimingKind::StageCurve, true);
    found->treatment = TimingTreatment::Blocked;
    found->reasons   = QStringList{TimingReason::Expression};
    found->apply     = nullptr;
  }
}

void Retime::requireUnlocked() const {
  QJsonArray targets;
  for (const Track& track : m_tracks)
    if (track.locked && track.treatment != TimingTreatment::Excluded)
      targets.append(QJsonObject{{"track", track.id}, {"kind", track.kind}});
  if (!targets.isEmpty())
    throw Error("locked",
                "Unlock every track the retime moves, or leave it out of a "
                "listed retime.",
                {{"targets", targets}});
}

void Retime::requireBudgets() const {
  if (m_tracks.size() > MaxTracks)
    throw Error("resource_limit", "A retime changes at most 16,384 tracks.");
  qint64 baked = 0;
  for (const Track& track : m_tracks) baked += track.bakedRows;
  if (baked > MaxBakedRows)
    throw Error("resource_limit",
                "A retime bakes at most 100,000 rows over all curves.");
}

bool Retime::blocked() const {
  for (const Track& track : m_tracks)
    if (track.treatment == TimingTreatment::Blocked) return true;
  return false;
}

Plan Retime::consequences() const {
  QJsonArray all, reported;
  int baked = 0, excluded = 0, dropped = 0, bakedRows = 0;
  bool invertible = true;
  for (const Track& track : m_tracks) {
    const QJsonObject record = track.trackRecord();
    all.append(record);
    if (reported.size() < MaxReported) reported.append(record);
    baked += track.treatment == TimingTreatment::Bake;
    excluded += track.treatment == TimingTreatment::Excluded;
    dropped += track.dropped;
    bakedRows += track.bakedRows;
    invertible =
        invertible &&
        (track.treatment == TimingTreatment::Excluded ||
         (track.treatment == TimingTreatment::Exact && track.roundTrips));
  }
  Plan plan;
  QJsonArray losses;
  const std::pair<QString, int> counts[] = {{"baked_curves", baked},
                                            {"excluded_tracks", excluded},
                                            {"dropped_cell_marks", dropped}};
  for (const auto& [kind, count] : counts) {
    if (count == 0) continue;
    losses.append(QJsonObject{{"kind", kind}, {"count", count}});
    plan.unrequested.append(kind);
  }
  const QJsonObject budgets{{"tracks", int(m_tracks.size())},
                            {"tracks_limit", MaxTracks},
                            {"baked_rows", bakedRows},
                            {"baked_rows_limit", MaxBakedRows}};
  const QJsonValue inverse =
      invertible ? QJsonValue(retimeMapJson(m_map.inverse())) : QJsonValue();
  QJsonObject full{{"tracks", all},
                   {"losses", losses},
                   {"budgets", budgets},
                   {"inverse", inverse},
                   {"rows_delta", m_map.delta()}};
  plan.digest = planDigest(full);
  full.insert("tracks", reported);
  full.insert("tracks_truncated", all.size() > reported.size());
  full.insert("plan_digest", plan.digest);
  plan.reported = full;
  return plan;
}

bool Retime::apply() {
  if (!m_cells.empty()) applyCellPlans(m_context, m_document, m_cells);
  bool curvesMoved = false;
  for (const Track& track : m_tracks) {
    if (!track.apply) continue;
    m_context.markMutationStarted();
    track.apply();
    curvesMoved = curvesMoved || track.kind == TimingKind::StageCurve ||
                  track.kind == TimingKind::FxCurve ||
                  track.kind == TimingKind::OffsetLayer;
  }
  for (const Track& track : m_tracks)
    if (track.verify && !track.verify())
      throw Error("native_error",
                  "A moved track differs from its plan after the write.",
                  {{"track", track.id}, {"kind", track.kind}});
  return curvesMoved;
}

QJsonValue retimeTimeline(Context& context, const QJsonObject& params) {
  Document& document    = SceneShared::getDocument(context, params);
  TXsheet& sheet        = *document.scene->getXsheet();
  const Request request = readRequest(document, sheet, params);
  Retime retime(context, document, request);
  retime.plan();
  retime.requireUnlocked();
  retime.requireBudgets();
  const Plan plan = retime.consequences();
  QJsonObject result{{"plan", plan.reported},
                     {"plan_digest", plan.digest},
                     {"rows_delta", request.map.delta()},
                     {"dry_run", request.consequences.dryRun},
                     {"applied", false},
                     {"curves_moved", false}};
  if (request.consequences.dryRun) return result;
  if (retime.blocked())
    throw Error("timing_conflict",
                "A track cannot follow the retime; the plan lists each "
                "blocked track and its reasons.",
                {{"plan", plan.reported}, {"plan_digest", plan.digest}});
  requireAcceptedPlan(plan, request.consequences);
  result.insert("curves_moved", retime.apply());
  result.insert("applied", true);
  return result;
}

// ------------------------------------------------------------------- schema

QJsonObject retimeInteger(int minimum, int maximum) {
  return {{"type", "integer"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject retimeChoice(const QJsonArray& values) {
  return {{"type", "string"}, {"enum", values}};
}

QJsonObject retimeObject(const QJsonObject& properties,
                         const QJsonArray& required) {
  return {{"type", "object"},
          {"properties", properties},
          {"required", required},
          {"additionalProperties", false}};
}

QJsonObject retimeHandles() {
  return {
      {"type", "array"},
      {"items",
       QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 128}}},
      {"minItems", 1},
      {"maxItems", MaxListed}};
}

QJsonObject retimeProperties() {
  const QJsonArray rowPolicy{"move_with_rows", "keep_rows"};
  QJsonObject properties{
      {"document_id", QJsonObject{{"type", "string"}}},
      {"sheet_path", sheetPathSchema()},
      {"interval", retimeObject({{"start_row", retimeInteger(0, MaxRow)},
                                 {"length", retimeInteger(1, MaxRow + 1)}},
                                {"start_row", "length"})},
      {"operation", retimeObject({{"kind", retimeChoice({"shift", "stretch"})},
                                  {"rows", retimeInteger(-MaxRow, MaxRow)},
                                  {"new_length", retimeInteger(1, MaxRow + 1)}},
                                 {"kind"})},
      {"tracks",
       retimeObject({{"kind", retimeChoice({"all", "listed"})},
                     {"column_ids", retimeHandles()},
                     {"include_camera", QJsonObject{{"type", "boolean"}}},
                     {"include_objects", retimeHandles()}},
                    {"kind"})},
      {"curve_policy",
       retimeObject(
           {{"kind", retimeChoice({"exact_only", "bake_inexact"})},
            {"new_key_interpolation", retimeChoice({"linear", "constant"})}},
           {"kind"})},
      {"sound_policy", retimeChoice({"exclude", "shift_only"})},
      {"annotation_policy",
       retimeObject({{"notes", retimeChoice(rowPolicy)},
                     {"cell_marks", retimeChoice(rowPolicy)},
                     {"tags", retimeChoice(rowPolicy)}},
                    {"notes", "cell_marks", "tags"})}};
  const QJsonObject protocol = consequenceInputProperties(timingLossKinds());
  for (auto it = protocol.begin(); it != protocol.end(); ++it)
    properties.insert(it.key(), it.value());
  return properties;
}

}  // namespace

QJsonArray timelineRetimeOperations() {
  return {operation(
      "timeline.retime",
      "Shift or stretch an interval across a sheet's tracks in one write: "
      "cells, stage, FX and layer curves, remaps, sound, pins, notes, marks "
      "and tags. dry_run returns the plan; losses need plan_digest and "
      "accept_losses.",
      retimeProperties(),
      {"document_id", "interval", "operation", "tracks", "curve_policy",
       "sound_policy", "annotation_policy"},
      true)};
}

QJsonValue executeTimelineRetime(Context& context, const QString& method,
                                 const QJsonObject& params) {
  if (method != "timeline.retime")
    throw Error("unknown_method", "Unknown timeline operation: " + method);
  return retimeTimeline(context, params);
}

}  // namespace GroundzeroAutomation
