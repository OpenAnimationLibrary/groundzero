#include "automation_storyboard.h"

#include "automation.h"
#include "automation_expression_graph.h"
#include "automation_timing_planner.h"
#include "storyboardtimingcore.h"

#include "tdoubleparam.h"
#include "tfx.h"
#include "tmacrofx.h"
#include "tparamcontainer.h"
#include "tparamset.h"
#include "toonz/navigationtags.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshnoteset.h"
#include "toonz/txsheet.h"
#include "toonz/txshsoundcolumn.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QMap>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <exception>
#include <map>
#include <memory>
#include <vector>

namespace GroundzeroAutomation {
namespace {

using Core   = StoryboardTiming::Plan;
using Entry  = StoryboardTiming::CurveEntry;
using Owner  = StoryboardTiming::CurveOwner;

constexpr int MaxFrame             = 1000000;
constexpr int MaxPageLimit         = 512;
constexpr int DefaultPageLimit     = 128;
constexpr int MaxClipSplits        = 4096;
constexpr int SnapshotLimit        = 2000000;
constexpr int BakeSampleLimit      = 2000000;
constexpr qint64 MaxResultBytes    = 1024 * 1024;

[[noreturn]] void refuse(const QString& reason, const QString& message,
                         QJsonObject details = {}) {
  details.insert("reason", reason);
  throw Error("invalid_params", message, details);
}

// ------------------------------------------------------------------ request

struct Request final {
  int first     = 0;
  int last      = 0;
  int insertion = 0;
  bool bake     = false;
  bool split    = false;
  int offset    = 0;
  int limit     = DefaultPageLimit;
  QString digest;
  // annotation_policy: given at all, and whether each kind follows its rows.
  bool hasAnnotationPolicy = false;
  bool moveNotes           = false;
  bool moveMarks           = false;
};

int requiredFrame(const QJsonObject& params, const QString& field) {
  const QJsonValue value = params.value(field);
  if (!value.isDouble())
    refuse("missing_field", "The operation needs " + field + ".",
           {{"field", field}});
  return value.toInt();
}

Request readRequest(const QJsonObject& params) {
  Request request;
  request.first     = requiredFrame(params, "first_frame");
  request.last      = requiredFrame(params, "last_frame");
  request.insertion = requiredFrame(params, "insertion_frame");
  request.bake      = params.value("timing_policy").toString() == "bake";
  request.split =
      params.value("sound_clip_policy").toString() == "split_at_cuts";
  request.offset = params.value("offset").toInt(0);
  request.limit  = params.value("limit").toInt(DefaultPageLimit);
  request.digest = params.value("plan_digest").toString();
  const QJsonObject annotation = params.value("annotation_policy").toObject();
  request.hasAnnotationPolicy  = params.value("annotation_policy").isObject();
  request.moveNotes = annotation.value("notes").toString() == "move_with_rows";
  request.moveMarks =
      annotation.value("cell_marks").toString() == "move_with_rows";
  return request;
}

// ------------------------------------------------------------ curve records

QString stageChannelName(TStageObject* object, const TDoubleParam* curve,
                         QString& layer) {
  for (int channel = 0; channel < TStageObject::T_ChannelCount; ++channel)
    if (object->getParam(TStageObject::Channel(channel)) == curve)
      return expressionChannelName(channel);
  for (int index = 0; index < object->getOffsetLayerCount(); ++index) {
    const TStageObject::OffsetLayer& offset = object->getOffsetLayer(index);
    layer = QString::fromStdWString(offset.m_name);
    if (offset.m_weight.getPointer() == curve) return "weight";
    for (int channel = 0; channel < TStageObject::T_ChannelCount; ++channel)
      if (offset.m_channels[channel].getPointer() == curve)
        return expressionChannelName(channel);
  }
  layer.clear();
  return "plastic";
}

QString fxChannelName(TFx* fx, const TDoubleParam* curve) {
  if (!fx) return QString();
  if (auto* macro = dynamic_cast<TMacroFx*>(fx)) {
    for (const TFxP& inner : macro->getFxs()) {
      const QString name = fxChannelName(inner.getPointer(), curve);
      if (!name.isEmpty()) return name;
    }
    return QString();
  }
  TParamContainer* params = fx->getParams();
  for (int index = 0; index < params->getParamCount(); ++index) {
    const TParamVar* entry = params->getParamVar(index);
    TParam* param          = entry->getParam();
    const QString name     = QString::fromStdString(entry->getName());
    if (param == curve) return name;
    if (auto* set = dynamic_cast<TParamSet*>(param))
      for (int part = 0; part < set->getParamCount(); ++part)
        if (set->getParam(part).getPointer() == curve)
          return name + "." + QString::fromStdString(set->getParamName(part));
  }
  return QString();
}

bool hasSubframeKey(const TDoubleParam& curve) {
  for (int index = 0; index < curve.getKeyframeCount(); ++index) {
    const double frame = curve.keyframeIndexToFrame(index);
    if (frame != std::floor(frame)) return true;
  }
  return false;
}

QString ownerName(Owner owner) {
  switch (owner) {
  case Owner::StageObject:
    return "stage_object";
  case Owner::FxParameter:
    return "fx_parameter";
  case Owner::SoundGain:
    return "sound_gain";
  case Owner::Other:
    break;
  }
  return "other_native";
}

int ownerRank(Owner owner) {
  switch (owner) {
  case Owner::StageObject:
    return 0;
  case Owner::SoundGain:
    return 1;
  case Owner::FxParameter:
    return 2;
  case Owner::Other:
    break;
  }
  return 3;
}

struct CurveRecord final {
  QString sortKey;
  QJsonObject json;
};

CurveRecord describeCurve(Document& document, TXsheet& sheet,
                          const Entry& entry, const Core& core, bool bake) {
  CurveRecord record;
  QJsonObject& curve = record.json;
  QString channel    = "parameter";
  QString layer;
  QString id;
  curve.insert("owner", ownerName(entry.owner));
  switch (entry.owner) {
  case Owner::StageObject:
  case Owner::Other:
    if (entry.stageObject) {
      id = document.idForObject(entry.stageObject);
      curve.insert("object_id", id);
      channel = entry.owner == Owner::Other
                    ? QString("plastic")
                    : stageChannelName(entry.stageObject, entry.curve, layer);
    }
    break;
  case Owner::SoundGain: {
    channel = "volume";
    TXshColumn* column =
        entry.stageObject
            ? sheet.getColumn(entry.stageObject->getId().getIndex())
            : nullptr;
    if (column) {
      id = document.idForColumn(column);
      curve.insert("column_id", id);
    }
    break;
  }
  case Owner::FxParameter: {
    if (entry.fx) {
      id = document.idForFx(entry.fx);
      curve.insert("fx_id", id);
      const QString name = fxChannelName(entry.fx, entry.curve);
      if (!name.isEmpty()) channel = name;
    }
    break;
  }
  }
  curve.insert("channel", channel);
  if (!layer.isEmpty() && entry.offsetLayer) curve.insert("layer", layer);
  const QString treatment =
      !entry.baked ? TimingTreatment::Exact
                   : (bake ? TimingTreatment::Bake : TimingTreatment::Blocked);
  curve.insert("treatment", treatment);
  curve.insert("reasons",
               QJsonArray::fromStringList(entry.baked ? entry.reasons
                                                      : QStringList()));
  const bool sampled = entry.baked && bake;
  curve.insert("sampled_range",
               sampled ? QJsonValue(QJsonObject{
                             {"first_frame", core.sampleStart},
                             {"last_frame", core.sampleEnd}})
                       : QJsonValue());
  curve.insert(
      "loss",
      sampled
          ? QJsonValue(QJsonObject{
                {"expression",
                 entry.reasons.contains(TimingReason::Expression) ||
                     entry.reasons.contains(TimingReason::NonKeyframeSegment)},
                {"cycle", entry.reasons.contains(TimingReason::Cycle)},
                {"time_remap", entry.reasons.contains(TimingReason::TimeRemap)},
                {"subframe_keys", hasSubframeKey(*entry.curve)}})
          : QJsonValue());
  record.sortKey = QString::number(ownerRank(entry.owner)) + "|" + id + "|" +
                   layer + "|" + channel;
  return record;
}

// ------------------------------------------------------------------- the plan

struct MarkMove final {
  TXshCellColumn* column = nullptr;
  QMap<int, int> marks;
};

struct MovePlan final {
  Document* document = nullptr;
  TXsheet* sheet     = nullptr;
  Request request;
  Core core;
  TimingRowMap map = TimingRowMap::move(0, 0, 0);
  bool inPlace     = false;
  bool admissible  = true;
  QJsonArray blocking;
  QJsonObject full;
  QString digest;
  int exactCurves = 0;
  int bakedCurves = 0;
  int blockedCurves = 0;
  int movedColumns  = 0;
  int soundColumns  = 0;
  int clipSplits    = 0;
  int movedPanels   = 0;
  // Sticky notes and cell marks in the moved rows (AU-7b): the notes whose
  // row changes, the marks of each column after the move, and the counts.
  std::vector<std::pair<int, int>> noteRows;
  std::vector<MarkMove> markMoves;
  int notesInRange = 0;
  int marksInRange = 0;
  int notesMoved   = 0;
  int marksMoved   = 0;
};

Document& currentDocument(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  if (document.revisionText() != requiredString(params, "expected_revision"))
    throw Error(
        "revision_conflict",
        "The document changed; inspect its current revision first.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
  validateAutomationStoryboard(*document.scene);
  return document;
}

QJsonObject moveJson(int first, int last, int insertion) {
  return {{"first_frame", first},
          {"last_frame", last},
          {"insertion_frame", insertion}};
}

QJsonObject blockingItem(const QString& kind, const QString& message,
                         QJsonObject extra = {}) {
  extra.insert("kind", kind);
  extra.insert("message", message);
  return extra;
}

bool lockedKind(const QString& kind) {
  return kind == "locked_column" || kind == "locked_channel" ||
         kind == "locked_object";
}

bool collisionKind(const QString& kind) { return kind == "tag_collision"; }

bool budgetKind(const QString& kind) {
  return kind == "snapshot_budget" || kind == "sample_budget" ||
         kind == "sample_range" || kind == "clip_split_budget";
}

// Blockers of the core, as the plan reports them. The bake_required blockers
// of the core are one item: the curves themselves carry the reasons.
void addCoreBlockers(MovePlan& plan, const std::map<TDoubleParam*, QString>& owners) {
  int needBake = 0;
  for (const StoryboardTiming::Blocker& blocker : plan.core.blockers) {
    if (blocker.kind == "bake_required") {
      ++needBake;
      continue;
    }
    QJsonObject extra;
    if (blocker.column >= 0) {
      TXshColumn* column = plan.sheet->getColumn(blocker.column);
      if (column) extra.insert("column_id", plan.document->idForColumn(column));
    }
    const auto owner = owners.find(blocker.curve);
    if (blocker.curve && owner != owners.end())
      extra.insert("owner_id", owner->second);
    plan.blocking.append(blockingItem(blocker.kind, blocker.text, extra));
  }
  if (needBake > 0)
    plan.blocking.append(blockingItem(
        "bake_required",
        QString("%1 curves cannot move exactly; choose timing_policy bake "
                "after reviewing them in the plan.")
            .arg(needBake),
        {{"curve_count", needBake}}));
}

// The source rows where the permutation cuts the timeline: a clip that holds
// both frames f-1 and f is split at f.
std::vector<int> cutFrames(const MovePlan& plan) {
  std::vector<int> cuts;
  const int start = plan.core.start;
  const int count = int(plan.core.source.size());
  for (int row = start - 1; row < start + count; ++row)
    if (plan.map.place(row) + 1 != plan.map.place(row + 1))
      cuts.push_back(row + 1);
  return cuts;
}

void planSoundColumn(MovePlan& plan, TXshSoundColumn* sound,
                     const QString& columnId, const std::vector<int>& cuts,
                     QJsonArray& splits) {
  for (int index = 0; index < sound->getClipCount(); ++index) {
    const ColumnLevel* clip = sound->getClip(index);
    for (const int cut : cuts) {
      if (clip->getVisibleStartFrame() > cut - 1 ||
          clip->getVisibleEndFrame() < cut)
        continue;
      if (splits.size() >= MaxClipSplits) {
        plan.blocking.append(blockingItem(
            "clip_split_budget", "A move splits at most 4096 sound clips."));
        return;
      }
      splits.append(QJsonObject{{"column_id", columnId},
                                {"clip_start_frame", clip->getStartFrame()},
                                {"cut_frame", cut}});
      ++plan.clipSplits;
      if (!plan.request.split)
        plan.blocking.append(blockingItem(
            "clip_crosses_cut",
            "A sound clip crosses a cut; choose sound_clip_policy "
            "split_at_cuts to split it there.",
            {{"column_id", columnId}, {"cut_frame", cut}}));
    }
  }
}

bool sameCell(const TXshCell& a, const TXshCell& b) {
  return a.m_level.getPointer() == b.m_level.getPointer() &&
         a.m_frameId == b.m_frameId;
}

QJsonArray planColumns(MovePlan& plan, QJsonArray& splits) {
  QJsonArray columns;
  const int start = plan.core.start;
  const int count = int(plan.core.source.size());
  const std::vector<int> cuts = cutFrames(plan);
  for (int index = 0; index < plan.sheet->getColumnCount(); ++index) {
    TXshColumn* column = plan.sheet->getColumn(index);
    if (!column || column->isEmpty() || !column->getCellColumn()) continue;
    std::vector<TXshCell> cells(count);
    plan.sheet->getCells(start, index, count, cells.data());
    bool moves = false;
    for (int row = 0; row < count && !moves; ++row)
      moves = !sameCell(cells[row], cells[plan.core.source[row] - start]);
    const QString id    = plan.document->idForColumn(column);
    TXshSoundColumn* sound = column->getSoundColumn();
    if (sound) {
      ++plan.soundColumns;
      planSoundColumn(plan, sound, id, cuts, splits);
    }
    plan.movedColumns += moves;
    columns.append(QJsonObject{
        {"column_id", id}, {"kind", sound ? "sound" : "cells"}, {"moves", moves}});
  }
  return columns;
}

QJsonArray planPanels(MovePlan& plan, QJsonArray& collisions) {
  QJsonArray panels;
  const int start = plan.core.start;
  const int count = int(plan.core.source.size());
  QSet<int> taken;
  for (const NavigationTags::Tag& tag :
       plan.sheet->getNavigationTags()->getTags()) {
    const int frame = plan.map.place(tag.m_frame);
    if (taken.contains(frame)) collisions.append(frame);
    taken.insert(frame);
    if (tag.m_frame < start || tag.m_frame >= start + count) continue;
    ++plan.movedPanels;
    panels.append(QJsonObject{{"from_frame", tag.m_frame},
                              {"to_frame", frame},
                              {"caption", tag.m_label}});
  }
  for (const QJsonValue& frame : collisions)
    plan.blocking.append(blockingItem(
        "tag_collision", "Two panels would start on one frame.",
        {{"frame", frame}}));
  return panels;
}

// Sticky notes and cell marks in the moved rows follow their rows under
// move_with_rows and stay under keep_rows. The policy is required when the
// moved rows hold any, so a move never decides it silently.
QJsonObject planAnnotations(MovePlan& plan) {
  const int start = plan.core.start;
  const int end   = start + int(plan.core.source.size());
  TXshNoteSet* notes = plan.sheet->getNotes();
  for (int index = 0; index < notes->getCount(); ++index) {
    const int row = notes->getNoteRow(index);
    if (row < start || row >= end) continue;
    ++plan.notesInRange;
    const int moved = plan.map.place(row);
    if (plan.request.moveNotes && moved != row) {
      plan.noteRows.push_back({index, moved});
      ++plan.notesMoved;
    }
  }
  for (int index = 0; index < plan.sheet->getColumnCount(); ++index) {
    TXshColumn* column = plan.sheet->getColumn(index);
    TXshCellColumn* cells = column ? column->getCellColumn() : nullptr;
    if (!cells) continue;
    const QMap<int, int> marks = cells->getCellMarks();
    MarkMove move;
    move.column = cells;
    bool changes = false;
    for (auto it = marks.begin(); it != marks.end(); ++it) {
      const int row = it.key();
      const bool inside = row >= start && row < end;
      plan.marksInRange += inside;
      const int moved = inside && plan.request.moveMarks ? plan.map.place(row) : row;
      move.marks.insert(moved, it.value());
      changes = changes || moved != row;
      plan.marksMoved += moved != row;
    }
    if (changes) plan.markMoves.push_back(move);
  }
  if ((plan.notesInRange > 0 || plan.marksInRange > 0) &&
      !plan.request.hasAnnotationPolicy)
    refuse("annotation_policy_required",
           "The moved rows hold notes or cell marks: give annotation_policy "
           "with move_with_rows or keep_rows for each.",
           {{"notes_in_range", plan.notesInRange},
            {"cell_marks_in_range", plan.marksInRange}});
  return {{"notes_in_range", plan.notesInRange},
          {"cell_marks_in_range", plan.marksInRange},
          {"notes_moved", plan.notesMoved},
          {"cell_marks_moved", plan.marksMoved}};
}

QJsonArray planRuns(const MovePlan& plan) {
  QJsonArray runs;
  const std::vector<int>& source = plan.core.source;
  for (int a = 0; a < int(source.size());) {
    int b = a;
    while (b + 1 < int(source.size()) && source[b + 1] == source[b] + 1) ++b;
    runs.append(QJsonObject{{"source_first_frame", source[a]},
                            {"source_last_frame", source[b]},
                            {"destination_first_frame", plan.core.start + a}});
    a = b + 1;
  }
  return runs;
}

// The locks of the move: a locked stage object whose curves would move,
// camera included, which the editor's command does not check.
void addObjectLocks(MovePlan& plan) {
  QSet<TStageObject*> seen;
  for (const Entry& entry : plan.core.curves) {
    TStageObject* object = entry.stageObject;
    if (!object || !object->isLocked() || seen.contains(object)) continue;
    seen.insert(object);
    plan.blocking.append(blockingItem(
        "locked_object", "Unlock the stage object before moving its curves.",
        {{"object_id", plan.document->idForObject(object)}}));
  }
}

void sortCurves(std::vector<CurveRecord>& records) {
  std::stable_sort(records.begin(), records.end(),
                   [](const CurveRecord& a, const CurveRecord& b) {
                     return a.sortKey < b.sortKey;
                   });
}

QJsonArray describeCurves(MovePlan& plan,
                          std::map<TDoubleParam*, QString>& owners) {
  std::vector<CurveRecord> records;
  for (const Entry& entry : plan.core.curves) {
    CurveRecord record = describeCurve(*plan.document, *plan.sheet, entry,
                                       plan.core, plan.request.bake);
    owners[entry.curve] = record.json.value("object_id").toString() +
                          record.json.value("fx_id").toString() +
                          record.json.value("column_id").toString();
    const QString treatment = record.json.value("treatment").toString();
    plan.exactCurves += treatment == TimingTreatment::Exact;
    plan.bakedCurves += treatment == TimingTreatment::Bake;
    plan.blockedCurves += treatment == TimingTreatment::Blocked;
    records.push_back(record);
  }
  sortCurves(records);
  QJsonArray curves;
  for (int index = 0; index < int(records.size()); ++index) {
    QJsonObject json = records[index].json;
    json.insert("index", index);
    curves.append(json);
  }
  return curves;
}

QJsonObject budgetsJson(const MovePlan& plan) {
  qint64 baked = 0;
  for (const Entry& entry : plan.core.curves) baked += entry.baked ? 1 : 0;
  const qint64 rows = plan.core.sampleEnd - plan.core.sampleStart + 1;
  return {{"snapshots",
           qint64(plan.core.source.size()) * plan.sheet->getColumnCount()},
          {"snapshots_limit", SnapshotLimit},
          {"bake_samples", rows > 0 ? rows * baked : 0},
          {"bake_samples_limit", BakeSampleLimit}};
}

QString digestOf(const QJsonObject& full) {
  return QString::fromLatin1(
      QCryptographicHash::hash(
          QJsonDocument(full).toJson(QJsonDocument::Compact),
          QCryptographicHash::Sha256)
          .toHex());
}

MovePlan buildPlan(Context& context, const QJsonObject& params) {
  MovePlan plan;
  plan.document = &currentDocument(context, params);
  plan.sheet    = plan.document->scene->getXsheet();
  plan.request  = readRequest(params);
  const Request& request = plan.request;
  const int frames       = plan.sheet->getFrameCount();
  if (request.first < 0 || request.last < request.first ||
      request.last >= frames || request.insertion < 0 ||
      request.insertion > frames)
    refuse("frame_range",
           "The range and the insertion frame must lie within the sheet's "
           "frames.",
           {{"frame_count", frames}});
  plan.map = TimingRowMap::move(request.first, request.last, request.insertion);
  plan.core = StoryboardTiming::planMove(plan.sheet, request.first,
                                         request.last, request.insertion,
                                         request.bake);
  plan.inPlace = plan.core.inPlace;

  QJsonArray splits, collisions, columns, panels, curves, runs;
  QJsonObject annotations = {{"notes_in_range", 0},
                             {"cell_marks_in_range", 0},
                             {"notes_moved", 0},
                             {"cell_marks_moved", 0}};
  std::map<TDoubleParam*, QString> owners;
  if (!plan.inPlace) {
    curves = describeCurves(plan, owners);
    addCoreBlockers(plan, owners);
    addObjectLocks(plan);
    // The snapshot budget stops the core before curves are collected; the
    // exposure walk is skipped with it.
    bool overBudget = false;
    for (const StoryboardTiming::Blocker& blocker : plan.core.blockers)
      overBudget = overBudget || blocker.kind == "snapshot_budget";
    if (!overBudget) {
      columns     = planColumns(plan, splits);
      panels      = planPanels(plan, collisions);
      annotations = planAnnotations(plan);
    }
    runs = planRuns(plan);
  }
  plan.admissible = plan.blocking.isEmpty();
  const QJsonObject inverse =
      plan.inPlace ? moveJson(request.first, request.last, request.insertion)
                   : moveJson(plan.map.inverse().first(),
                              plan.map.inverse().last(),
                              plan.map.inverse().insertion());
  plan.full = QJsonObject{
      {"range", moveJson(request.first, request.last, request.insertion)},
      {"timing_policy", request.bake ? "bake" : "exact"},
      {"sound_clip_policy", request.split ? "split_at_cuts" : "reject"},
      {"annotation_policy",
       request.hasAnnotationPolicy
           ? QJsonValue(QJsonObject{
                 {"notes", request.moveNotes ? "move_with_rows" : "keep_rows"},
                 {"cell_marks",
                  request.moveMarks ? "move_with_rows" : "keep_rows"}})
           : QJsonValue()},
      {"annotations", annotations},
      {"in_place", plan.inPlace},
      {"admissible", plan.admissible},
      {"blocking", plan.blocking},
      {"permutation",
       QJsonObject{{"start_frame", plan.core.start},
                   {"frame_count", int(plan.core.source.size())},
                   {"runs", runs}}},
      {"columns", columns},
      {"clip_splits", splits},
      {"panels", panels},
      {"tag_collisions", collisions},
      {"budgets", budgetsJson(plan)},
      {"inverse", inverse},
      {"curve_counts", QJsonObject{{"exact", plan.exactCurves},
                                   {"bake", plan.bakedCurves},
                                   {"blocked", plan.blockedCurves}}},
      {"curves", curves}};
  plan.digest = digestOf(plan.full);
  return plan;
}

// ------------------------------------------------------------------ the tools

QJsonValue movePlanTool(Context& context, const QJsonObject& params) {
  const MovePlan plan = buildPlan(context, params);
  const QJsonArray all = plan.full.value("curves").toArray();
  const int offset     = std::min(plan.request.offset, int(all.size()));
  const int end        = std::min(int(all.size()), offset + plan.request.limit);
  QJsonArray page;
  for (int index = offset; index < end; ++index) page.append(all.at(index));
  QJsonObject result = plan.full;
  result.insert("document_id", plan.document->id);
  result.insert("revision", plan.document->revisionText());
  result.insert("plan_digest", plan.digest);
  result.insert("curve_count", int(all.size()));
  result.insert("offset", offset);
  result.insert("next_offset",
                end < all.size() ? QJsonValue(end) : QJsonValue());
  result.insert("curves", page);
  if (QJsonDocument(result).toJson(QJsonDocument::Compact).size() >
      MaxResultBytes)
    throw Error("resource_limit",
                "The plan exceeds 1 MiB; page its curves with a smaller "
                "limit.");
  return result;
}

[[noreturn]] void refuseLocked(const MovePlan& plan) {
  QJsonArray targets;
  for (const QJsonValue& item : plan.blocking)
    if (lockedKind(item.toObject().value("kind").toString()))
      targets.append(item);
  throw Error("locked",
              "Unlock every column, object and channel the move touches.",
              {{"targets", targets}});
}

QJsonObject countsJson(const MovePlan& plan) {
  return {{"columns_moved", plan.movedColumns},
          {"sound_columns", plan.soundColumns},
          {"clips_split", plan.clipSplits},
          {"curves_exact", plan.exactCurves},
          {"curves_baked", plan.bakedCurves},
          {"panels_moved", plan.movedPanels},
          {"notes_moved", plan.notesMoved},
          {"cell_marks_moved", plan.marksMoved}};
}

QJsonObject rangeResult(const MovePlan& plan, bool changed) {
  return {{"changed", changed},
          {"plan_digest", plan.digest},
          {"counts", countsJson(plan)},
          {"inverse", plan.full.value("inverse")},
          {"curves_baked", plan.bakedCurves}};
}

void requireApplicable(const MovePlan& plan) {
  bool locked = false, limited = false;
  QString limit;
  for (const QJsonValue& item : plan.blocking) {
    const QString kind = item.toObject().value("kind").toString();
    locked  = locked || lockedKind(kind);
    if (budgetKind(kind) && !limited) {
      limited = true;
      limit   = kind;
    }
  }
  if (locked) refuseLocked(plan);
  if (limited)
    throw Error("resource_limit",
                "The move is over a budget; split it or reduce the sheet.",
                {{"limit", limit}, {"blocking", plan.blocking}});
  for (const QJsonValue& item : plan.blocking)
    if (collisionKind(item.toObject().value("kind").toString()))
      throw Error("already_exists",
                  "Two panels would start on one frame; move or remove one "
                  "first.",
                  {{"blocking", plan.blocking}});
  if (plan.digest != plan.request.digest)
    throw Error("revision_conflict",
                "The plan changed since plan_digest was read; plan the move "
                "again.",
                {{"scope", "plan"}, {"plan_digest", plan.digest}});
  if (!plan.admissible)
    throw Error("timing_conflict",
                "The move cannot be applied as planned; the blocking items "
                "name each cause.",
                {{"plan_digest", plan.digest}, {"blocking", plan.blocking}});
}

void applyAnnotations(const MovePlan& plan) {
  TXshNoteSet* notes = plan.sheet->getNotes();
  for (const auto& [index, row] : plan.noteRows) notes->setNoteRow(index, row);
  for (const MarkMove& move : plan.markMoves) {
    move.column->clearCellMarks();
    for (auto it = move.marks.begin(); it != move.marks.end(); ++it)
      move.column->setCellMark(it.key(), it.value());
  }
}

QJsonValue moveRangeTool(Context& context, const QJsonObject& params) {
  const MovePlan plan = buildPlan(context, params);
  requireApplicable(plan);
  if (plan.inPlace) return rangeResult(plan, false);
  std::unique_ptr<StoryboardTiming::Transaction> transaction;
  try {
    transaction = StoryboardTiming::prepareMove(plan.sheet, plan.core);
  } catch (const std::exception& failure) {
    throw Error("timing_conflict",
                QString("A driven curve could not be sampled: %1")
                    .arg(QString::fromUtf8(failure.what())),
                {{"plan_digest", plan.digest}});
  }
  context.markMutationStarted();
  transaction->apply(true);
  applyAnnotations(plan);
  return rangeResult(plan, true);
}

// ----------------------------------------------------------------- the schema

QJsonObject integerField(int minimum, int maximum) {
  return {{"type", "integer"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject choiceField(const QJsonArray& values) {
  return {{"type", "string"}, {"enum", values}};
}

QJsonObject moveInputs() {
  return {{"first_frame", integerField(0, MaxFrame)},
          {"last_frame", integerField(0, MaxFrame)},
          {"insertion_frame", integerField(0, MaxFrame)},
          {"timing_policy", choiceField({"exact", "bake"})},
          {"sound_clip_policy", choiceField({"reject", "split_at_cuts"})},
          {"annotation_policy",
           QJsonObject{
               {"type", "object"},
               {"properties",
                QJsonObject{
                    {"notes", choiceField({"move_with_rows", "keep_rows"})},
                    {"cell_marks",
                     choiceField({"move_with_rows", "keep_rows"})}}},
               {"required", QJsonArray{"notes", "cell_marks"}},
               {"additionalProperties", false}}}};
}

QJsonObject moveTool(const QString& name, const QString& description,
                     QJsonObject fields, QJsonArray required, bool writes) {
  const QJsonObject inputs = moveInputs();
  for (auto it = inputs.begin(); it != inputs.end(); ++it)
    fields.insert(it.key(), it.value());
  fields.insert("document_id",
                QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 128}});
  fields.insert("expected_revision",
                QJsonObject{{"type", "string"},
                            {"minLength", 1},
                            {"maxLength", 20},
                            {"pattern", "^(0|[1-9][0-9]*)$"}});
  for (const char* field : {"document_id", "expected_revision", "first_frame",
                            "last_frame", "insertion_frame", "timing_policy",
                            "sound_clip_policy"})
    required.append(field);
  if (writes) {
    fields.insert("operation_id", QJsonObject{{"type", "string"},
                                              {"minLength", 1},
                                              {"maxLength", 128}});
    required.append("operation_id");
  }
  QJsonObject descriptor = operation(name, description, {}, {}, writes);
  descriptor.insert("inputSchema", QJsonObject{{"type", "object"},
                                               {"properties", fields},
                                               {"required", required},
                                               {"additionalProperties", false}});
  return descriptor;
}

}  // namespace

QJsonArray storyboardMoveOperations() {
  QJsonObject planFields{{"offset", integerField(0, MaxFrame)},
                         {"limit", integerField(1, MaxPageLimit)}};
  QJsonObject rangeFields{
      {"plan_digest", QJsonObject{{"type", "string"},
                                  {"minLength", 64},
                                  {"maxLength", 64},
                                  {"pattern", "^[0-9a-f]{64}$"}}}};
  return {
      moveTool("storyboard.move_plan",
               "Plan moving a frame range before another frame: rows, sound "
               "clips, panels and every curve.",
               planFields, {}, false),
      moveTool("storyboard.move_range",
               "Move a frame range before another frame with its sound, "
               "panels and curves, as planned.",
               rangeFields, {"plan_digest"}, true)};
}

QJsonValue storyboardMovePlan(Context& context, const QJsonObject& params) {
  return movePlanTool(context, params);
}

QJsonValue storyboardMoveRange(Context& context, const QJsonObject& params) {
  return moveRangeTool(context, params);
}

}  // namespace GroundzeroAutomation
