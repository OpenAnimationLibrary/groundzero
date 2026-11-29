#include "automation_palette_types.h"

#include "automation_consequences.h"
#include "automation_drawing.h"
#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_jobs.h"
#include "automation_vector_regions.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "tregion.h"
#include "tsimplecolorstyles.h"
#include "tstroke.h"
#include "ttoonzimage.h"
#include "tvectorimage.h"
#include "toonz/toonzimageutils.h"
#include "toonz/toonzscene.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QElapsedTimer>

#include <map>
#include <memory>
#include <set>
#include <vector>

namespace GroundzeroAutomation {
namespace PaletteTypes {
namespace {

using namespace DrawingCommon;

constexpr int kMaxSources   = 64;
constexpr int kReportedRows = 256;
constexpr qint64 kDeadline  = 10000;
// The name the native file keeps for an unpaged style: it reads back "color".
const wchar_t* const kTombstoneName = L"color";

// What one drawing holds of one style (the style_usage job's row).
struct Usage final {
  qint64 strokes = 0;
  qint64 regions = 0;
  qint64 ink     = 0;
  qint64 paint   = 0;

  bool operator==(const Usage& other) const {
    return strokes == other.strokes && regions == other.regions &&
           ink == other.ink && paint == other.paint;
  }
  bool any() const { return strokes || regions || ink || paint; }
};

using DrawingUsage = std::map<int, Usage>;
using LevelUsage   = std::map<TFrameId, DrawingUsage>;

struct Request final {
  std::vector<int> sources;
  int target = -1;  // -1: none (delete)
  bool remove = false;
  QString jobId;
  ConsequenceRequest consequences;
};

const QStringList& lossKinds() {
  static const QStringList kinds{"discarded_keys", "removed_style"};
  return kinds;
}

Request readRequest(const QJsonObject& params) {
  Request request;
  request.consequences = consequenceRequest(params, lossKinds());
  std::set<int> seen;
  for (const QJsonValue& value : params.value("style_ids").toArray()) {
    const int id = value.toInt(-1);
    if (!seen.insert(id).second)
      throw Error("invalid_params", "A source style is named twice",
                  {{"reason", "duplicate_style"}, {"style_id", id}});
    request.sources.push_back(id);
  }
  if (request.sources.empty() || int(request.sources.size()) > kMaxSources)
    invalid("style_ids must hold 1 to 64 style ids");
  if (!params.value("to_style_id").isNull())
    request.target = params.value("to_style_id").toInt(-1);
  request.remove = boolean(params, "remove_sources");
  request.jobId  = requiredString(params, "usage_job_id");
  return request;
}

[[noreturn]] void refuseId(int id, const QString& reason,
                           const QString& code = "invalid_params") {
  throw Error(code,
              QString("Style %1 cannot be remapped (%2); nothing changed")
                  .arg(id)
                  .arg(reason),
              {{"reason", reason}, {"style_id", id}});
}

// Every id of the request is checked before anything is read (DRW-09 F3).
void checkStyles(TPalette* palette, const Request& request) {
  std::vector<int> ids = request.sources;
  if (request.target >= 0) ids.push_back(request.target);
  for (const int id : ids) {
    if (id < 2) refuseId(id, "reserved_style");
    if (id >= palette->getStyleCount()) refuseId(id, "index_out_of_range");
    if (!palette->getStylePage(id)) refuseId(id, "removed_style");
    const TColorStyle& style = *palette->getStyle(id);
    if (!style.getGlobalName().empty() || !style.getOriginalName().empty())
      refuseId(id, "linked", "unsupported_style");
  }
  for (const int id : request.sources)
    if (id == request.target) refuseId(id, "target_is_source");
}

[[noreturn]] void stale(const QString& reason, const QString& message,
                        const QString& jobId) {
  throw Error("stale_analysis", message + "; run drawing.analysis.submit again",
              {{"reason", reason}, {"usage_job_id", jobId}});
}

QJsonArray allRows(Context& context, Job& job) {
  QJsonArray rows;
  int offset = 0;
  for (;;) {
    const auto page =
        job.result(context, {{"offset", offset}, {"limit", 256}}).toObject();
    for (const QJsonValue& row : page.value("rows").toArray()) rows.append(row);
    if (page.value("next_offset").isNull()) return rows;
    offset = page.value("next_offset").toInt();
  }
}

// The usage job must be a finished, complete style_usage analysis of this
// level at the document's revision that covers every drawing and source
// (D-SR-8).
void requireFreshJob(const QJsonObject& record, Document& document,
                     const QString& levelId, const Request& request) {
  const auto analysis = record.value("analysis").toObject();
  const auto inputs   = record.value("inputs").toObject().value("request").toObject();
  const QString job   = record.value("job_id").toString();
  if (record.value("document_id") != document.id ||
      inputs.value("level_id") != levelId)
    stale("level", "The usage job analysed another level", job);
  if (inputs.value("check") != "style_usage")
    stale("check", "The job is not a style_usage analysis", job);
  if (!record.value("terminal").toBool() ||
      record.value("status") != "completed" ||
      analysis.value("complete") != true)
    stale("incomplete", "The usage job is not a complete analysis", job);
  if (record.value("source_revision").toString() != document.revisionText())
    stale("revision", "The document changed after the usage job ran", job);
  if (inputs.contains("drawing_ids"))
    stale("drawings", "The usage job did not cover every drawing", job);
  if (inputs.contains("style_ids")) {
    std::set<int> covered;
    for (const QJsonValue& id : inputs.value("style_ids").toArray())
      covered.insert(id.toInt());
    for (const int id : request.sources)
      if (!covered.count(id))
        stale("styles", "The usage job did not cover every source style", job);
  }
}

LevelUsage jobUsage(const QJsonArray& rows, const Request& request,
                    const QString& levelId) {
  LevelUsage usage;
  const std::set<int> sources(request.sources.begin(), request.sources.end());
  for (const QJsonValue& value : rows) {
    const QJsonObject row = value.toObject();
    const int style       = row.value("style_id").toInt(-1);
    if (row.value("row_kind") != "style_usage" ||
        row.value("level_id") != levelId || !sources.count(style))
      continue;
    const TFrameId frame =
        frameId(QJsonObject{{"drawing_id", row.value("drawing_id")}});
    usage[frame][style] = {qint64(row.value("strokes").toDouble()),
                           qint64(row.value("regions").toDouble()),
                           qint64(row.value("ink_pixels").toDouble()),
                           qint64(row.value("paint_pixels").toDouble())};
  }
  return usage;
}

void requireTime(const QElapsedTimer& clock) {
  if (clock.elapsed() > kDeadline)
    throw Error("resource_limit",
                "The recount exceeded its 10 second deadline; nothing "
                "changed");
}

DrawingUsage vectorUsage(const TVectorImageP& image,
                         const std::set<int>& sources) {
  DrawingUsage usage;
  for (UINT index = 0; index < image->getStrokeCount(); ++index) {
    const int style = image->getStroke(index)->getStyle();
    if (sources.count(style)) ++usage[style].strokes;
  }
  const TVectorImageP clone = image->cloneWithoutRegions();
  clone->findRegions();
  for (UINT index = 0; index < clone->getRegionCount(); ++index) {
    const int style = clone->getRegion(index)->getStyle();
    if (sources.count(style)) ++usage[style].regions;
  }
  return usage;
}

DrawingUsage rasterUsage(const TToonzImageP& image,
                         const std::set<int>& sources) {
  DrawingUsage usage;
  const TRasterCM32P pixels = image->getRaster();
  pixels->lock();
  for (int y = 0; y < pixels->getLy(); ++y) {
    const TPixelCM32* pixel = pixels->pixels(y);
    for (int x = 0; x < pixels->getLx(); ++x) {
      if (sources.count(pixel[x].getInk())) ++usage[pixel[x].getInk()].ink;
      if (sources.count(pixel[x].getPaint()))
        ++usage[pixel[x].getPaint()].paint;
    }
  }
  pixels->unlock();
  return usage;
}

// The usage of the sources in every drawing of the level, counted on the
// document's own images (the job's counts must equal them).
LevelUsage recount(TXshSimpleLevel* level, const std::set<int>& sources,
                   const QElapsedTimer& clock) {
  LevelUsage usage;
  for (const TFrameId& frame : level->getFids()) {
    requireTime(clock);
    const TImageP image = imageFor(level, frame);
    DrawingUsage found  = TVectorImageP(image)
                              ? vectorUsage(TVectorImageP(image), sources)
                              : rasterUsage(TToonzImageP(image), sources);
    if (!found.empty()) usage[frame] = found;
  }
  return usage;
}

Usage sum(const DrawingUsage& usage) {
  Usage total;
  for (const auto& entry : usage) {
    total.strokes += entry.second.strokes;
    total.regions += entry.second.regions;
    total.ink += entry.second.ink;
    total.paint += entry.second.paint;
  }
  return total;
}

[[noreturn]] void refuseInUse(const LevelUsage& usage) {
  QJsonArray rows;
  for (const auto& [frame, found] : usage) {
    if (rows.size() >= kMaxSources) break;
    const Usage total = sum(found);
    rows.append(QJsonObject{{"drawing_id", frameJson(frame)},
                            {"strokes", double(total.strokes)},
                            {"regions", double(total.regions)},
                            {"ink_pixels", double(total.ink)},
                            {"paint_pixels", double(total.paint)}});
  }
  throw Error("in_use",
              "A source style is still used and no target style was given",
              {{"affected", rows}, {"affected_total", int(usage.size())}});
}

// A target must be able to draw every use of a source.
void checkTarget(TPalette* palette, const Request& request,
                 const LevelUsage& usage, bool vectorPalette) {
  if (request.target < 0) return;
  const TColorStyle& target = *palette->getStyle(request.target);
  const auto refuse         = [&](const QString& reason) {
    refuseId(request.target, reason, "unsupported_style");
  };
  if (!admitsStyle(&target, vectorPalette)) refuse("not_in_profile");
  qint64 strokes = 0, regions = 0;
  for (const auto& entry : usage) {
    const Usage total = sum(entry.second);
    strokes += total.strokes;
    regions += total.regions;
  }
  if ((strokes && !target.isStrokeStyle()) ||
      (regions && !target.isRegionStyle()))
    refuse("incompatible_use");
}

// The drawing as the remap leaves it, prepared before anything is published.
TImageP remapped(Context& context, TXshSimpleLevel* level,
                 const TFrameId& frame, const std::map<int, int>& table,
                 VectorBase::CanonicalVector& canonical) {
  const TImageP image = imageFor(level, frame);
  if (TToonzImageP raster = image) {
    TToonzImageP copy(raster->cloneImage());
    ToonzImageUtils::scrambleStyles(copy, table);
    return copy;
  }
  TVectorImageP copy(TVectorImageP(image)->cloneImage());
  copy->findRegions();
  for (UINT index = 0; index < copy->getRegionCount(); ++index) {
    const auto found = table.find(copy->getRegion(index)->getStyle());
    if (found != table.end()) copy->getRegion(index)->setStyle(found->second);
  }
  for (UINT index = 0; index < copy->getStrokeCount(); ++index) {
    const auto found = table.find(copy->getStroke(index)->getStyle());
    if (found != table.end()) copy->getStroke(index)->setStyle(found->second);
  }
  copy->findRegions();
  canonical = VectorBase::canonicalVector(context, copy, level->getPalette(),
                                          frame);
  return TImageP(canonical.image.getPointer());
}

std::unique_ptr<TColorStyle> tombstone() {
  auto style = std::make_unique<TSolidColorStyle>(TPixel32(255, 0, 0, 255));
  style->setName(kTombstoneName);
  return style;
}

struct Prepared final {
  TFrameId frame;
  TImageP image;
  VectorBase::CanonicalVector canonical;
  bool vector = false;
};

QJsonObject drawingRow(const Prepared& drawing, const DrawingUsage& usage) {
  const Usage total = sum(usage);
  return {{"drawing_id", frameJson(drawing.frame)},
          {"strokes", double(total.strokes)},
          {"regions", double(total.regions)},
          {"ink_pixels", double(total.ink)},
          {"paint_pixels", double(total.paint)},
          {"content_digest", drawingContentDigest(drawing.image)}};
}

struct Candidate final {
  std::vector<Prepared> drawings;
  QJsonArray affected;  // every row, untruncated
  QJsonArray discarded;
};

Candidate prepare(Context& context, TXshSimpleLevel* level,
                  TPalette* palette, const Request& request,
                  const LevelUsage& usage) {
  std::map<int, int> table;
  for (const int id : request.sources) table[id] = request.target;
  Candidate candidate;
  if (request.target >= 0)
    for (const auto& [frame, found] : usage) {
      Prepared drawing;
      drawing.frame  = frame;
      drawing.vector = bool(TVectorImageP(imageFor(level, frame)));
      drawing.image  = remapped(context, level, frame, table, drawing.canonical);
      candidate.affected.append(drawingRow(drawing, found));
      candidate.drawings.push_back(std::move(drawing));
    }
  if (request.remove)
    for (const int id : request.sources) {
      QJsonArray frames;
      for (const auto& key : palette->getStyleAnimation(id))
        frames.append(key.first);
      if (!frames.isEmpty())
        candidate.discarded.append(
            QJsonObject{{"style_id", id}, {"frames", frames}});
    }
  return candidate;
}

QJsonArray reported(const QJsonArray& rows) {
  QJsonArray first;
  for (const QJsonValue& row : rows) {
    if (first.size() >= kReportedRows) break;
    first.append(row);
  }
  return first;
}

Plan makePlan(TPalette* palette, const Request& request,
              const Candidate& candidate) {
  QJsonArray sources, removed;
  for (const int id : request.sources) {
    sources.append(id);
    if (request.remove) removed.append(id);
  }
  QJsonObject full{{"operation", "remap"},
                   {"style_ids", sources},
                   {"to_style_id", request.target < 0 ? QJsonValue()
                                                      : QJsonValue(request.target)},
                   {"remove_sources", request.remove},
                   {"affected", candidate.affected},
                   {"removed_style_ids", removed},
                   {"discarded_keys", candidate.discarded},
                   {"palette_digest", paletteDigest(palette)}};
  QJsonObject shown = full;
  shown.insert("affected", reported(candidate.affected));
  shown.remove("palette_digest");
  Plan plan;
  plan.reported = shown;
  plan.digest   = planDigest(full);
  if (!candidate.discarded.isEmpty()) plan.unrequested.append("discarded_keys");
  if (request.remove) plan.unrequested.append("removed_style");
  return plan;
}

QJsonObject remapResult(TPalette* palette, const Plan& plan,
                        const Candidate& candidate, bool dryRun,
                        bool changed) {
  return {{"dry_run", dryRun},
          {"plan_digest", plan.digest},
          {"losses", QJsonArray::fromStringList(plan.unrequested)},
          {"changed", changed},
          {"scope", "whole_level"},
          {"usage_complete", true},
          {"external_consumers", "none_document_owned_copy"},
          {"affected", plan.reported.value("affected")},
          {"affected_total", candidate.affected.size()},
          {"removed_style_ids", plan.reported.value("removed_style_ids")},
          {"palette_digest", paletteDigest(palette)}};
}

void removeSources(TPalette* palette, const Request& request) {
  for (const int id : request.sources) {
    palette->setStyle(id, tombstone().release());
    if (palette->getKeyframeCount(id) > 0)
      palette->replaceStyleAnimation(id, {}, *tombstone());
    auto* page = palette->getStylePage(id);
    page->removeStyle(page->search(id));
  }
}

QJsonObject remap(Context& context, Document& document,
                  const QJsonObject& params) {
  QElapsedTimer clock;
  clock.start();
  const auto request = readRequest(params);
  auto* level        = simpleLevel(document, params);
  auto* original     = paletteFor(level, true);
  const bool vector  = level->getType() == PLI_XSHLEVEL;
  checkStyles(original, request);
  const QString levelId = requiredString(params, "level_id");
  auto& jobs            = jobRegistry(context);
  const auto job        = jobs.require(request.jobId);
  requireFreshJob(job->record(), document, levelId, request);
  const std::set<int> sources(request.sources.begin(), request.sources.end());
  const LevelUsage counted = recount(level, sources, clock);
  if (jobUsage(allRows(context, *job), request, levelId) != counted)
    stale("recount_differs", "The usage job's counts differ from the level's",
          request.jobId);
  if (request.target < 0 && !counted.empty()) refuseInUse(counted);
  checkTarget(original, request, counted, vector);
  const Candidate candidate = prepare(context, level, original, request, counted);
  const Plan plan           = makePlan(original, request, candidate);
  const bool nothing = candidate.drawings.empty() && !request.remove;
  if (request.consequences.dryRun || nothing)
    return remapResult(original, plan, candidate, request.consequences.dryRun,
                       false);
  requireAcceptedPlan(plan, request.consequences);
  requireAssetGrowth(*document.scene, 0);
  for (const auto& drawing : candidate.drawings) {
    if (drawing.vector)
      publish(context, level, drawing.frame, drawing.canonical);
    else
      publish(context, level, drawing.frame, drawing.image);
  }
  const TPaletteP palette(level->getPalette()->clone());
  if (request.remove) removeSources(palette.getPointer(), request);
  publishPalette(context, level, palette);
  return remapResult(palette.getPointer(), plan, candidate, false, true);
}

}  // namespace

bool isTombstone(const TColorStyle& style) {
  return style.getTagId() == 3 &&
         style.getMainColor() == TPixel32(255, 0, 0, 255) &&
         style.getGlobalName().empty() && style.getOriginalName().empty();
}

void requireTombstonesUnused(TXshSimpleLevel& level) {
  TPalette* palette = level.getPalette();
  if (!palette) return;
  std::set<int> removed;
  for (int id = 0; id < palette->getStyleCount(); ++id)
    if (!palette->getStylePage(id)) removed.insert(id);
  if (removed.empty()) return;
  for (const TFrameId& frame : level.getFids()) {
    const TImageP image = level.getFrame(frame, false);
    bool used           = false;
    if (const TVectorImageP vector = image)
      for (UINT index = 0; index < vector->getStrokeCount(); ++index)
        used = used || removed.count(vector->getStroke(index)->getStyle());
    if (const TToonzImageP raster = image)
      used = !rasterUsage(raster, removed).empty();
    if (used)
      throw Error("unsupported_style",
                  "A drawing still refers to a removed style",
                  {{"reason", "tombstone_in_use"},
                   {"drawing_id", frameJson(frame)}});
  }
}

QJsonObject remapStyles(Context& context, Document& document,
                        const QJsonObject& params) {
  return remap(context, document, params);
}

QJsonObject remapInputProperties() {
  QJsonObject properties = target(false);
  properties.insert("style_ids",
                    boundedArray(range(1, kMaxStyles - 1), 1, kMaxSources));
  properties.insert("to_style_id",
                    QJsonObject{{"oneOf", QJsonArray{range(1, kMaxStyles - 1),
                                                     QJsonObject{{"type", "null"}}}}});
  properties.insert("remove_sources", typed("boolean"));
  properties.insert("usage_job_id", boundedNameSchema(80));
  const auto consequences = consequenceInputProperties(lossKinds());
  for (auto it = consequences.begin(); it != consequences.end(); ++it)
    properties.insert(it.key(), it.value());
  return properties;
}

}  // namespace PaletteTypes
}  // namespace GroundzeroAutomation
