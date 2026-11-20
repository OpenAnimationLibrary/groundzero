#include "automation_brush_common.h"
#include "automation_drawing.h"
#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_schema_check.h"
#include "automation_vector_regions.h"

#include "tpalette.h"
#include "tvectorimage.h"
#include "toonz/txshsimplelevel.h"
#include "tools/brushpaintmode.h"
#include "tools/vectorbrushbuilder.h"

#include <algorithm>
#include <map>

namespace GroundzeroAutomation {
namespace BrushTool {
using namespace DrawingCommon;

namespace {

constexpr int kMaxDestinations = 256;

QJsonObject endSchema() {
  return strictObject({{"drawing_id", drawingIdentity(kMaxVectorFrame)},
                       {"samples", samplesSchema(true)}},
                      {"drawing_id", "samples"});
}

QJsonObject rangeSchema() {
  return strictObject(
      {{"brush", vectorBrushSchema(false)},
       {"first", endSchema()},
       {"last", endSchema()},
       {"curve", choice({"linear", "slow_start", "slow_end", "slow_both"})},
       {"include_first", typed("boolean")},
       {"include_last", typed("boolean")},
       {"pressure_input", choice({"none", "samples"})}},
      {"brush", "first", "last", "curve", "include_first", "include_last",
       "pressure_input"});
}

// The Range option's curves by effect (D-DT-3): slow_start is t squared,
// slow_end t(2 - t), slow_both t squared (3 - 2t).
int interpolation(const QString& curve) {
  if (curve == "slow_end") return 2;
  if (curve == "slow_start") return 3;
  if (curve == "slow_both") return 4;
  return 1;
}

[[noreturn]] void refuseRange(const VectorBrush::RangeProblem& problem) {
  static const char* reasons[] = {
      "none",         "unplannable",     "paint_shape",
      "paint_inside", "paint_selection", "generation"};
  QString message = "The range cannot be drawn; no drawing changed.";
  if (problem.kind == VectorBrush::RangeProblem::PaintInside)
    message =
        "Every generated stroke must start in an editable filled region; "
        "no drawing changed.";
  if (!problem.detail.isEmpty()) message += " " + problem.detail;
  throw Error("unsupported_geometry", message,
              {{"reason", reasons[problem.kind]}});
}

struct RangeRun final {
  TXshSimpleLevel* level = nullptr;
  TFrameId first, last;
  BrushEngine::VectorSettings settings;
  VectorBrush::RangeRequest request;
  std::vector<std::unique_ptr<TStroke>> firstStrokes, lastStrokes;
  // The copies the range is drawn on, by drawing.
  std::map<TFrameId, TVectorImageP> copies;
  std::map<TFrameId, int> added;
  std::map<TFrameId, double> position;
};

std::vector<TFrameId> destinations(TXshSimpleLevel* level, TFrameId first,
                                   TFrameId last) {
  if (first > last) std::swap(first, last);
  std::vector<TFrameId> fids;
  level->getFids(fids);
  std::vector<TFrameId> range;
  for (const TFrameId& fid : fids)
    if (!(fid < first) && !(last < fid)) range.push_back(fid);
  if (int(range.size()) > kMaxDestinations)
    throw Error("resource_limit",
                "A range spans at most 256 drawings; nothing changed.",
                {{"bound", "destinations"}, {"limit", kMaxDestinations}});
  return range;
}

BrushEngine::FittedStrokes fitEnd(const QJsonObject& end, const RangeRun& run,
                                  const QString& pressureInput,
                                  const BrushEngine::Deadline& deadline) {
  const BrushEngine::Gesture gesture =
      parseGesture(end.value("samples").toArray(), pressureInput);
  preflightPoints(gesture, run.settings.pixelSize, 1);
  // The Frame Range Brush closes a self-snapped track only with Auto Close.
  return BrushEngine::fitVector(gesture, run.settings, {},
                                run.settings.autoClose, deadline);
}

RangeRun prepareRange(Document& document, const QJsonObject& params,
                      const BrushEngine::Deadline& deadline) {
  const QJsonObject range = params.value("range").toObject();
  RangeRun run;
  run.level = simpleLevel(document, params);
  run.first = frameId(range.value("first").toObject());
  run.last  = frameId(range.value("last").toObject());
  if (run.first == run.last)
    throw Error("invalid_params", "first and last must be distinct drawings",
                {{"reason", "same_drawing"}});
  vectorFor(run.level, run.first);
  vectorFor(run.level, run.last);
  const std::vector<TFrameId> fids =
      destinations(run.level, run.first, run.last);
  for (size_t i = 0; i < fids.size(); ++i) {
    vectorFor(run.level, fids[i]);
    run.position[fids[i]] =
        fids.size() > 1 ? double(i) / double(fids.size() - 1) : 0.0;
  }
  run.settings = vectorSettings(range.value("brush").toObject(),
                                paletteFor(run.level), cameraDpi(document));
  const QString pressure = range.value("pressure_input").toString();
  run.firstStrokes =
      fitEnd(range.value("first").toObject(), run, pressure, deadline).strokes;
  run.lastStrokes =
      fitEnd(range.value("last").toObject(), run, pressure, deadline).strokes;
  VectorBrush::RangeRequest& request = run.request;
  request.firstFid                   = run.first;
  request.lastFid                    = run.last;
  request.drawFirst                  = range.value("include_first").toBool();
  request.drawLast                   = range.value("include_last").toBool();
  run.level->getFids(request.levelFids);
  request.interpolation = interpolation(range.value("curve").toString());
  request.autoClose     = run.settings.autoClose;
  request.paintMode     = BrushPaintMode::Mode(run.settings.paintMode);
  return run;
}

// Plans every pair of strokes before any is drawn, then draws pair by pair
// on the copies, planning each again as the tool does.
void drawRange(RangeRun& run, const BrushEngine::Deadline& deadline) {
  run.request.image = [&run](const TFrameId& fid) -> TVectorImageP {
    auto found = run.copies.find(fid);
    if (found == run.copies.end())
      found =
          run.copies
              .emplace(fid,
                       TVectorImageP(vectorFor(run.level, fid)->cloneImage()))
              .first;
    return found->second;
  };
  const size_t pairs =
      std::min(run.firstStrokes.size(), run.lastStrokes.size());
  std::vector<VectorBrush::RangeStroke> plan;
  for (int pass = 0; pass < 2; ++pass)
    for (size_t i = 0; i < pairs; ++i) {
      run.request.firstStroke = run.firstStrokes[i].get();
      run.request.lastStroke  = run.lastStrokes[i].get();
      const VectorBrush::RangeProblem problem =
          VectorBrush::planFrameRange(run.request, plan);
      if (problem.kind != VectorBrush::RangeProblem::None) refuseRange(problem);
      deadline.check();
      if (pass == 0) continue;
      const bool constrained =
          run.request.paintMode == BrushPaintMode::MODE_PAINT_INSIDE;
      for (VectorBrush::RangeStroke& entry : plan)
        run.added[entry.fid] += int(
            BrushEngine::insertVector(entry.image, *entry.stroke, run.settings,
                                      constrained ? &entry.constraint : nullptr)
                .size());
    }
}

}  // namespace

QJsonObject brushStrokeRange(Context& context, Document& document,
                             const QJsonObject& params) {
  const BrushEngine::Deadline deadline;
  sharing(params);
  validate(params.value("range"), rangeSchema(), "params.range", 0);
  RangeRun run = prepareRange(document, params, deadline);
  drawRange(run, deadline);
  std::map<TFrameId, VectorBase::CanonicalVector> canonical;
  TPalette* palette = paletteFor(run.level);
  for (const auto& [fid, count] : run.added) {
    if (count == 0) continue;
    const TVectorImageP& copy = run.copies.at(fid);
    std::vector<int> ids;
    for (UINT i = 0; i < copy->getStrokeCount(); ++i)
      ids.push_back(copy->getStroke(i)->getId());
    requireVectorBounds(*copy, ids, palette);
    canonical[fid] = VectorBase::canonicalVector(context, copy, palette, fid);
    deadline.check();
  }
  QJsonArray drawings;
  for (const auto& [fid, made] : canonical) {
    publish(context, run.level, fid, made);
    drawings.append(
        QJsonObject{{"drawing_id", frameJson(fid)},
                    {"t", run.position.at(fid)},
                    {"strokes_added", run.added.at(fid)},
                    {"content_digest",
                     drawingContentDigest(TImageP(made.image.getPointer()))}});
  }
  return {{"level_id", params.value("level_id")},
          {"drawings", drawings},
          {"inputs_digest", inputsDigest(params)},
          {"sharing", "all_exposures"},
          {"warnings", QJsonArray()}};
}

void rangeCatalog(QJsonArray& tools) {
  QJsonObject properties = target(false);
  properties.insert("sharing", choice({"all_exposures"}));
  properties.insert(
      "range",
      describedObject(
          "{brush, first, last, curve, include_first, include_last, "
          "pressure_input}, all required. brush: the vector engine's fields "
          "as brush.stroke takes them, without paint_selection. first and "
          "last: {drawing_id, samples}, two distinct vector drawings of the "
          "level. curve linear|slow_start|slow_end|slow_both. Every drawing "
          "between them in level order (at most 256) gets the stroke "
          "interpolated for it."));
  properties.insert(
      "expected_revision",
      QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 80}});
  tools.append(operation(
      "brush.stroke.range",
      "Paint a vector Frame Range stroke. One gesture on the first drawing "
      "and one on the last give interpolated strokes on every drawing between "
      "them, as the Brush's Frame Range does; every destination is planned "
      "before any changes, and a refusal changes nothing.",
      properties,
      {"document_id", "expected_revision", "operation_id", "level_id",
       "sharing", "range"},
      true));
}

}  // namespace BrushTool
}  // namespace GroundzeroAutomation
