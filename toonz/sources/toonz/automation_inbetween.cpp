#include "automation_inbetween.h"
#include "automation.h"
#include "automation_drawing.h"
#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_hook.h"
#include "automation_level_lifecycle.h"
#include "automation_morph_hints.h"
#include "automation_vector_groups.h"
#include "automation_vector_opacity.h"
#include "automation_vector_regions.h"

#include "tinbetween.h"
#include "tinbetweenmatch.h"
#include "tpalette.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QJsonDocument>

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <vector>

// Reviewed vector inbetweens (contract drawing-tools I1, amended by
// w6-inbetween IA-1 to IA-8). The worker calls TInbetween as the editor's
// Inbetween command does (filmstripcommand.cpp inbetweenWithoutUndo), on
// clones of the two key drawings with their regions computed, as the
// editor's dialog does (filmstrip.cpp), and never writes the key drawings.
// Unlike the command it refuses what the native code skips (bad manual
// pairs), names its curves by effect (D-DT-3), writes only explicit targets,
// replaces a drawing only when its content digest still matches (D-DT-5), and
// computes and canonicalizes every target before publishing any (D-DT-6).
namespace GroundzeroAutomation {
using namespace DrawingCommon;
namespace {

constexpr int kMaxManualPairs = 4096;
constexpr int kMaxZoneHints   = 64;
constexpr int kMaxAutoFree    = 512;
constexpr int kMaxTargets     = 64;
constexpr int kMaxLevelFrames = 4096;
constexpr int kMaxPoints      = 32768;
constexpr int kMaxKnots       = 4096;
constexpr int kMaxColumns     = 1024;
constexpr int kMaxRows        = 4096;
constexpr int kDeadlineMs     = 10000;
// Strokes one call may generate, targets times the larger key drawing's
// stroke count: 8 targets of 4096 strokes took 5.5 s in probe P-DT-4,
// within the 10 s deadline on a loaded machine (AM-W6I-1-1).
constexpr qint64 kMaxGeneratedStrokes = 32768;

int deadlineMs = kDeadlineMs;

[[noreturn]] void refuseInbetween(const QString& message,
                                  const QJsonObject& details = {}) {
  throw Error("invalid_params", message, details);
}

QString inbetweenDigest(const QByteArray& bytes) {
  return "sha256:" + QString::fromLatin1(QCryptographicHash::hash(
                                             bytes, QCryptographicHash::Sha256)
                                             .toHex());
}

// The two key drawings of a request: the document's drawings for their
// digests, and clones with computed regions for TInbetween (IA-4).
struct Sources final {
  TXshSimpleLevel* level = nullptr;
  TFrameId first, last;
  TVectorImageP firstImage, lastImage;
  QString firstDigest, lastDigest;
};

Sources loadInbetweenSources(Document& document, const QJsonObject& params) {
  Sources sources;
  sources.level = simpleLevel(document, params);
  if (sources.level->getType() != PLI_XSHLEVEL)
    throw Error("unsupported_type", "Inbetweens need a vector level.");
  sources.first = frameId(params, "first_drawing_id");
  sources.last  = frameId(params, "last_drawing_id");
  if (sources.first == sources.last)
    refuseInbetween("first_drawing_id and last_drawing_id must differ.",
                    {{"reason", "same_drawing"}});
  for (const TFrameId& frame : {sources.first, sources.last}) {
    const TVectorImageP drawing = vectorFor(sources.level, frame);
    TVectorImageP clone         = drawing->clone();
    clone->findRegions();
    (frame == sources.first ? sources.firstImage : sources.lastImage) = clone;
    (frame == sources.first ? sources.firstDigest : sources.lastDigest) =
        drawingContentDigest(TImageP(drawing.getPointer()));
  }
  return sources;
}

TInbetween::UnmatchedPolicy policyOf(const QString& name) {
  if (name == "hold") return TInbetween::HoldUnmatched;
  if (name == "collapse") return TInbetween::CollapseUnmatched;
  if (name == "fade") return TInbetween::FadeUnmatched;
  return TInbetween::OmitUnmatched;
}

struct Matching final {
  TInbetween::StrokeCorrespondence manual;
  TInbetween::MatchOptions options;
  // The pairs and records of the saved hints in use (I2, use_saved_hints).
  std::set<std::pair<int, int>> savedPairs;
  QJsonArray savedRecords;
};

// Manual pairs out of range or conflicting are refused, each listed; the
// native review would skip them silently (DRW-17 F1).
// The caller's pairs come first, then the saved hints' pairs; a saved pair
// that conflicts with another is refused the same way, marked saved_hint.
TInbetween::StrokeCorrespondence requireManualPairs(
    QJsonArray values, int firstCount, int lastCount,
    const TInbetween::StrokeCorrespondence& saved) {
  for (const auto& [first, last] : saved)
    values.append(QJsonObject{
        {"first_index", first}, {"last_index", last}, {"saved_hint", true}});
  TInbetween::StrokeCorrespondence pairs;
  QJsonArray problems;
  std::set<int> firsts, lasts;
  for (const QJsonValue& value : values) {
    const QJsonObject pair = value.toObject();
    const int first        = pair.value("first_index").toInt();
    const int last         = pair.value("last_index").toInt();
    QString reason;
    if (first >= firstCount || last >= lastCount)
      reason = "out_of_range";
    else if (!firsts.insert(first).second || !lasts.insert(last).second)
      reason = "conflict";
    if (reason.isEmpty())
      pairs.emplace_back(first, last);
    else
      problems.append(QJsonObject{{"first_index", first},
                                  {"last_index", last},
                                  {"reason", reason},
                                  {"saved_hint", pair.contains("saved_hint")}});
  }
  if (!problems.isEmpty())
    refuseInbetween(
        "Manual pairs must name existing strokes, each at most once.",
        {{"reason", "manual_pairs"}, {"pairs", problems}});
  return pairs;
}

TRectD zoneRect(const QJsonObject& rect, int hint, const char* side) {
  const TRectD result(rect.value("x0").toDouble(), rect.value("y0").toDouble(),
                      rect.value("x1").toDouble(), rect.value("y1").toDouble());
  if (result.x0 > result.x1 || result.y0 > result.y1)
    refuseInbetween(
        "A zone rectangle needs x0 <= x1 and y0 <= y1.",
        {{"reason", "inverted_rect"}, {"hint", hint}, {"side", side}});
  return result;
}

Matching parseInbetweenMatching(const QJsonObject& params,
                                const Sources& sources) {
  const QJsonObject matching = params.value("matching").toObject();
  Matching result;
  SavedMorphHints saved;
  if (matching.value("use_saved_hints").toBool())
    saved = savedMorphHints(*sources.level, sources.first, sources.last,
                            sources.firstImage, sources.lastImage);
  result.manual =
      requireManualPairs(matching.value("manual_pairs").toArray(),
                         sources.firstImage->getStrokeCount(),
                         sources.lastImage->getStrokeCount(), saved.pairs);
  result.savedPairs.insert(saved.pairs.begin(), saved.pairs.end());
  result.savedRecords    = saved.records;
  const QJsonArray hints = matching.value("zone_hints").toArray();
  for (int index = 0; index < hints.size(); ++index) {
    const QJsonObject hint = hints.at(index).toObject();
    result.options.m_zoneHints.emplace_back(
        zoneRect(hint.value("first_rect").toObject(), index, "first"),
        zoneRect(hint.value("last_rect").toObject(), index, "last"));
  }
  for (const TInbetween::ZoneHint& zone : saved.zones)
    result.options.m_zoneHints.push_back(zone);
  result.options.m_autoMatch = matching.value("auto_match").toBool();
  result.options.m_unmatchedPolicy =
      policyOf(params.value("unmatched_policy").toString());
  return result;
}

std::vector<TInbetweenMatch::Point> strokeCentroids(
    const TVectorImageP& image) {
  std::vector<TInbetweenMatch::Point> points(image->getStrokeCount());
  for (UINT index = 0; index < image->getStrokeCount(); ++index) {
    const TStroke* stroke = image->getStroke(index);
    const int count       = stroke->getControlPointCount();
    for (int point = 0; point < count; ++point) {
      points[index].x += stroke->getControlPoint(point).x;
      points[index].y += stroke->getControlPoint(point).y;
    }
    if (count > 0) {
      points[index].x /= count;
      points[index].y /= count;
    }
  }
  return points;
}

TInbetweenMatch::Rect zoneMatchRect(const TRectD& rect) {
  TInbetweenMatch::Rect result;
  result.x0 = rect.x0;
  result.y0 = rect.y0;
  result.x1 = rect.x1;
  result.y1 = rect.y1;
  return result;
}

// The zone pass replayed hint by hint with the native matcher and
// strokeCentroids (tinbetween.cpp zonePairs), after the manual pairs: the pairs
// each hint made and the strokes left free for automatic matching.
struct ZonePass final {
  std::vector<int> perHint;
  int pairs     = 0;
  int freeFirst = 0;
  int freeLast  = 0;
};

ZonePass replayZones(const Sources& sources, const Matching& matching) {
  std::vector<bool> usedFirst(sources.firstImage->getStrokeCount(), false);
  std::vector<bool> usedLast(sources.lastImage->getStrokeCount(), false);
  for (const auto& pair : matching.manual)
    usedFirst[pair.first] = usedLast[pair.second] = true;
  ZonePass pass;
  if (!matching.options.m_zoneHints.empty()) {
    const auto first = strokeCentroids(sources.firstImage);
    const auto last  = strokeCentroids(sources.lastImage);
    for (const auto& hint : matching.options.m_zoneHints) {
      const int found = int(TInbetweenMatch::zoneMatch(
                                first, last, zoneMatchRect(hint.m_first),
                                zoneMatchRect(hint.m_last), usedFirst, usedLast)
                                .size());
      pass.perHint.push_back(found);
      pass.pairs += found;
    }
  }
  pass.freeFirst = int(std::count(usedFirst.begin(), usedFirst.end(), false));
  pass.freeLast  = int(std::count(usedLast.begin(), usedLast.end(), false));
  return pass;
}

struct Reviewed final {
  Sources sources;
  Matching matching;
  ZonePass zones;
  TInbetween::CorrespondenceReview review;
  bool fadeBlocked = false;
  QString digest;
};

QString reviewDigest(const QJsonObject& params, const Sources& sources,
                     const QJsonArray& savedRecords) {
  const QJsonObject record{
      {"level_id", params.value("level_id")},
      {"first_drawing_id", frameJson(sources.first)},
      {"last_drawing_id", frameJson(sources.last)},
      {"source_digests", QJsonObject{{"first", sources.firstDigest},
                                     {"last", sources.lastDigest}}},
      {"matching", params.value("matching")},
      {"unmatched_policy", params.value("unmatched_policy")},
      {"saved_hints", savedRecords}};
  return inbetweenDigest(QJsonDocument(record).toJson(QJsonDocument::Compact));
}

Reviewed reviewInbetweenPair(Document& document, const QJsonObject& params) {
  Reviewed result;
  result.sources  = loadInbetweenSources(document, params);
  result.matching = parseInbetweenMatching(params, result.sources);
  result.zones    = replayZones(result.sources, result.matching);
  if (result.matching.options.m_autoMatch &&
      (result.zones.freeFirst > kMaxAutoFree ||
       result.zones.freeLast > kMaxAutoFree))
    throw Error("resource_limit",
                "Automatic matching takes at most 512 unpaired strokes per "
                "drawing; pair more strokes by hand or zone.",
                {{"bound", "auto_match_free_strokes"},
                 {"limit", kMaxAutoFree},
                 {"first", result.zones.freeFirst},
                 {"last", result.zones.freeLast}});
  result.review = TInbetween::reviewCorrespondence(
      result.sources.firstImage, result.sources.lastImage,
      result.matching.manual, result.matching.options);
  result.fadeBlocked = TInbetween::fadeHasPaintedBoundaries(
      result.sources.firstImage, result.sources.lastImage, result.review);
  result.digest =
      reviewDigest(params, result.sources, result.matching.savedRecords);
  return result;
}

// The native index pass pairs (i, i) first and then the leftovers in order;
// a leftover pair never has equal indices (IA-6).
QString pairSourceName(const TInbetween::ResolvedPair& pair,
                       const Matching& matching) {
  switch (pair.source) {
  case TInbetween::ManualMatch:
    return matching.savedPairs.count({pair.first, pair.last}) ? "saved_hint"
                                                              : "manual";
  case TInbetween::ZoneMatch:
    return "zone";
  case TInbetween::AutomaticMatch:
    return "automatic";
  case TInbetween::IndexMatch:
    return pair.first == pair.last ? "index_diagonal" : "index_leftover";
  }
  return "index_leftover";
}

QJsonArray reviewPairsJson(const Reviewed& reviewed) {
  QJsonArray pairs;
  for (const auto& pair : reviewed.review.pairs) {
    const TStroke* first = reviewed.sources.firstImage->getStroke(pair.first);
    const TStroke* last  = reviewed.sources.lastImage->getStroke(pair.last);
    pairs.append(QJsonObject{
        {"first_index", pair.first},
        {"last_index", pair.last},
        {"source", pairSourceName(pair, reviewed.matching)},
        {"first_native_id", first->getId()},
        {"last_native_id", last->getId()},
        {"style_differs", first->getStyle() != last->getStyle()},
        {"closure_differs", first->isSelfLoop() != last->isSelfLoop()}});
  }
  return pairs;
}

QJsonArray indexArray(const std::vector<int>& values) {
  QJsonArray result;
  for (int value : values) result.append(value);
  return result;
}

int zonePairCount(const TInbetween::CorrespondenceReview& review) {
  return int(std::count_if(review.pairs.begin(), review.pairs.end(),
                           [](const TInbetween::ResolvedPair& pair) {
                             return pair.source == TInbetween::ZoneMatch;
                           }));
}

// Fills transfer only when the regions of the first drawing (or, keeping
// unmatched strokes, of the last) were computed (tinbetween.cpp tween).
bool fillsTransferable(const Reviewed& reviewed) {
  return reviewed.sources.firstImage->isComputedRegionAlmostOnce() ||
         (reviewed.matching.options.m_unmatchedPolicy !=
              TInbetween::OmitUnmatched &&
          reviewed.sources.lastImage->isComputedRegionAlmostOnce());
}

QJsonObject reviewResultJson(const Reviewed& reviewed, const Document& document,
                             const QJsonObject& params) {
  if (zonePairCount(reviewed.review) != reviewed.zones.pairs)
    throw Error("native_error",
                "The zone pass replay disagrees with the native review.");
  const auto& review = reviewed.review;
  const bool hold =
      reviewed.matching.options.m_unmatchedPolicy == TInbetween::HoldUnmatched;
  return {
      {"document_id", document.id},
      {"revision", document.revisionText()},
      {"level_id", params.value("level_id")},
      {"first_drawing_id", frameJson(reviewed.sources.first)},
      {"last_drawing_id", frameJson(reviewed.sources.last)},
      {"stroke_counts",
       QJsonObject{
           {"first", int(reviewed.sources.firstImage->getStrokeCount())},
           {"last", int(reviewed.sources.lastImage->getStrokeCount())}}},
      {"pairs", reviewPairsJson(reviewed)},
      {"unmatched_first", indexArray(review.unmatchedFirst)},
      {"unmatched_last", indexArray(review.unmatchedLast)},
      {"zone_hint_matches", indexArray(reviewed.zones.perHint)},
      {"unmatched_policy", params.value("unmatched_policy")},
      {"fade_blocked_by_painted_boundaries", reviewed.fadeBlocked},
      {"hold_keeps_both_sides", hold && (!review.unmatchedFirst.empty() ||
                                         !review.unmatchedLast.empty())},
      {"stacking", "first_drawing_order_last_only_on_top"},
      {"fills_transferable", fillsTransferable(reviewed)},
      {"fill_rule", "source_drawing_of_each_stroke"},
      {"source_digests", QJsonObject{{"first", reviewed.sources.firstDigest},
                                     {"last", reviewed.sources.lastDigest}}},
      {"review_digest", reviewed.digest}};
}

void requireReviewRevision(const Document& document,
                           const QJsonObject& params) {
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error("stale_revision",
                "The document changed; review the drawings again.",
                {{"revision", document.revisionText()}});
}

QJsonObject reviewInbetween(Context&, Document& document,
                            const QJsonObject& params) {
  requireReviewRevision(document, params);
  const Reviewed reviewed = reviewInbetweenPair(document, params);
  return reviewResultJson(reviewed, document, params);
}

// The timing curves by effect (D-DT-3): slow_start is t squared (native
// EaseOut), slow_end t(2 - t) (native EaseIn), slow_both t squared (3 - 2t).
double inbetweenCurve(const QJsonObject& curve, double t) {
  const QString kind = curve.value("kind").toString();
  if (kind == "slow_start")
    return TInbetween::interpolation(t, TInbetween::EaseOutInterpolation);
  if (kind == "slow_end")
    return TInbetween::interpolation(t, TInbetween::EaseInInterpolation);
  if (kind == "slow_both")
    return TInbetween::interpolation(t, TInbetween::EaseInOutInterpolation);
  if (kind == "custom")
    return TInbetween::customEaseInterpolation(
        t, curve.value("slow_start").toDouble(),
        curve.value("slow_end").toDouble());
  return t;
}

struct Target final {
  TFrameId frame;
  double t    = 0;
  double s    = 0;
  bool exists = false;
  QString previousDigest;
  QJsonArray exposures;
  int nestedCells = 0;
};

Target parseInbetweenTarget(const QJsonObject& value, const Reviewed& reviewed,
                            const QString& onExisting) {
  Target target;
  target.frame = frameId(value);
  validateFrameNumber(reviewed.sources.level, target.frame);
  target.t = value.value("t").toDouble();
  if (!(target.t > 0 && target.t < 1))
    refuseInbetween("Each target needs 0 < t < 1.",
                    {{"reason", "t_out_of_range"}});
  if (target.frame == reviewed.sources.first ||
      target.frame == reviewed.sources.last)
    refuseInbetween("A target cannot be one of the key drawings.",
                    {{"reason", "target_is_source"}});
  target.exists       = reviewed.sources.level->isFid(target.frame);
  const bool expected = value.contains("expected_content_digest");
  if (!target.exists && expected)
    refuseInbetween("A new target takes no expected_content_digest.",
                    {{"reason", "digest_for_new_target"},
                     {"drawing_id", frameJson(target.frame)}});
  if (!target.exists) return target;
  if (onExisting == "reject")
    throw Error("already_exists",
                "The target drawing exists; replace it with on_existing "
                "replace_if_unchanged and its content digest.",
                {{"drawing_id", frameJson(target.frame)}});
  target.previousDigest = drawingContentDigest(
      TImageP(vectorFor(reviewed.sources.level, target.frame).getPointer()));
  if (!expected || value.value("expected_content_digest").toString() !=
                       target.previousDigest)
    throw Error("stale_target",
                "The target drawing changed since it was read; it is replaced "
                "only while its content digest matches.",
                {{"drawing_id", frameJson(target.frame)},
                 {"content_digest", target.previousDigest}});
  return target;
}

std::vector<Target> parseInbetweenTargets(const QJsonObject& params,
                                          const Reviewed& reviewed) {
  const QString onExisting = params.value("on_existing").toString();
  const QJsonObject curve  = params.value("curve").toObject();
  std::vector<Target> targets;
  std::set<TFrameId> seen;
  int created = 0;
  for (const QJsonValue& value : params.value("targets").toArray()) {
    Target target =
        parseInbetweenTarget(value.toObject(), reviewed, onExisting);
    if (!seen.insert(target.frame).second)
      refuseInbetween("Each target drawing appears once.",
                      {{"reason", "duplicate_target"},
                       {"drawing_id", frameJson(target.frame)}});
    target.s = inbetweenCurve(curve, target.t);
    created += target.exists ? 0 : 1;
    targets.push_back(target);
  }
  const qint64 widest = std::max(reviewed.sources.firstImage->getStrokeCount(),
                                 reviewed.sources.lastImage->getStrokeCount());
  if (qint64(targets.size()) * widest > kMaxGeneratedStrokes)
    throw Error("resource_limit",
                "One call generates at most 32768 strokes (targets times the "
                "larger key drawing's strokes); split the targets.",
                {{"bound", "generated_strokes"},
                 {"limit", kMaxGeneratedStrokes},
                 {"requested", qint64(targets.size()) * widest}});
  if (reviewed.sources.level->getFrameCount() + created > kMaxLevelFrames)
    throw Error("resource_limit", "A level holds at most 4096 drawings.",
                {{"bound", "drawings_per_level"}, {"limit", kMaxLevelFrames}});
  return targets;
}

// The exposures of a replaced drawing: top-sheet columns with their rows,
// and the count of cells in sub-xsheets. A locked exposing column refuses
// the whole request (DRW-17 #4).
void inbetweenExposures(Document& document, TXshSimpleLevel* level,
                        Target& target) {
  const std::set<TFrameId> frames{target.frame};
  const LevelUsage usage = scanLevelUsage(document, level, &frames);
  requireEditableUsage(document, usage);
  for (const LevelUsageColumn& column : usage.columns) {
    if (column.sheetLevel) {
      target.nestedCells += int(column.rows.size());
      continue;
    }
    if (target.exposures.size() >= kMaxColumns) continue;
    QJsonArray rows;
    for (int row : column.rows)
      if (rows.size() < kMaxRows) rows.append(row);
    target.exposures.append(QJsonObject{
        {"column_id",
         document.idForColumn(column.sheet->getColumn(column.index))},
        {"rows", rows}});
  }
}

class InbetweenDeadline final {
public:
  InbetweenDeadline() { m_timer.start(); }
  void requireTime() const {
    if (m_timer.elapsed() > deadlineMs)
      throw Error("deadline_exceeded",
                  "Generation passed its 10 s compute deadline; nothing "
                  "changed. Ask for fewer targets.",
                  {{"limit_ms", deadlineMs}});
  }

private:
  QElapsedTimer m_timer;
};

double roundPerMille(double value) { return std::round(value * 1000) / 1000; }

// Blended opacity rounded to the profile's per-mille units (IA-3,
// D-W6I-5); true when the stroke changed.
bool quantizeOpacity(TStroke& stroke) {
  bool changed         = false;
  const double opacity = roundPerMille(stroke.getOpacity());
  if (opacity != stroke.getOpacity()) {
    stroke.setOpacity(opacity);
    changed = true;
  }
  StrokeOpacity::Profile knots = stroke.getOpacityProfile();
  bool knotChanged             = false;
  for (TPointD& knot : knots) {
    const double rounded = roundPerMille(knot.y);
    knotChanged          = knotChanged || rounded != knot.y;
    knot.y               = rounded;
  }
  if (knotChanged && !stroke.setOpacityProfile(knots))
    throw Error("unsupported_geometry",
                "A rounded opacity envelope is not representable.",
                {{"cause", "opacity_knots"}});
  return changed || knotChanged;
}

struct Candidate final {
  VectorBase::CanonicalVector canonical;
  QString digest;
  int strokes            = 0;
  int points             = 0;
  int opacityQuantized   = 0;
  double coordinateError = 0;
  double thicknessError  = 0;
};

void requireGeneratedProfile(const TVectorImageP& image, TPalette* palette,
                             Candidate& candidate) {
  candidate.strokes = int(image->getStrokeCount());
  for (UINT index = 0; index < image->getStrokeCount(); ++index) {
    TStroke& stroke = *image->getStroke(index);
    candidate.points += stroke.getControlPointCount();
    if (quantizeOpacity(stroke)) ++candidate.opacityQuantized;
    if (stroke.getOpacityProfile().size() > size_t(kMaxKnots))
      throw Error("resource_limit",
                  "A generated stroke has more than 4096 opacity knots.",
                  {{"bound", "knots_per_stroke"}, {"limit", kMaxKnots}});
  }
  if (candidate.strokes > kMaxStrokes || candidate.points > kMaxPoints)
    throw Error("resource_limit",
                "A generated drawing exceeds 4096 strokes or 32768 control "
                "points.",
                {{"bound", "generated_drawing"},
                 {"strokes", candidate.strokes},
                 {"control_points", candidate.points}});
  validateVectorOpacity(image);
  for (UINT index = 0; index < image->getStrokeCount(); ++index)
    validateNativeStroke(*image->getStroke(index), palette);
  requireWritableTree(image, groupStructure(image));
}

// How far the canonical round trip moved the generated geometry (IA-2).
void measureQuantization(const TVectorImageP& before, Candidate& candidate) {
  const TVectorImageP& after = candidate.canonical.image;
  const UINT strokes =
      std::min(before->getStrokeCount(), after->getStrokeCount());
  for (UINT index = 0; index < strokes; ++index) {
    const TStroke* a = before->getStroke(index);
    const TStroke* b = after->getStroke(index);
    const int points =
        std::min(a->getControlPointCount(), b->getControlPointCount());
    for (int point = 0; point < points; ++point) {
      const TThickPoint p = a->getControlPoint(point);
      const TThickPoint q = b->getControlPoint(point);
      candidate.coordinateError =
          std::max({candidate.coordinateError, std::abs(p.x - q.x),
                    std::abs(p.y - q.y)});
      candidate.thicknessError =
          std::max(candidate.thicknessError, std::abs(p.thick - q.thick));
    }
  }
}

Candidate computeInbetweenTarget(Context& context, const TInbetween& inbetween,
                                 const Reviewed& reviewed,
                                 const Target& target) {
  TVectorImageP image;
  try {
    image = inbetween.tween(target.s);
  } catch (const TException&) {
    throw Error(
        "unsupported_geometry",
        "A blended opacity envelope exceeds the native knot limit.",
        {{"cause", "opacity_knots"}, {"drawing_id", frameJson(target.frame)}});
  }
  TPalette* palette = paletteFor(reviewed.sources.level);
  image->setPalette(palette);
  Candidate candidate;
  requireGeneratedProfile(image, palette, candidate);
  const TVectorImageP generated = image->clone();
  candidate.canonical =
      VectorBase::canonicalVector(context, image, palette, target.frame);
  measureQuantization(generated, candidate);
  candidate.digest =
      drawingContentDigest(TImageP(candidate.canonical.image.getPointer()));
  return candidate;
}

// IA-5: the fade check throws from the TInbetween constructor.
std::unique_ptr<TInbetween> makeInbetween(const Reviewed& reviewed) {
  if (reviewed.fadeBlocked &&
      reviewed.matching.options.m_unmatchedPolicy == TInbetween::FadeUnmatched)
    throw Error("unsupported_geometry",
                "Fade cannot animate unmatched strokes that bound painted "
                "regions; match them or choose hold, collapse or omit.",
                {{"cause", "fade_painted_boundary"}});
  try {
    return std::make_unique<TInbetween>(
        reviewed.sources.firstImage, reviewed.sources.lastImage,
        reviewed.matching.manual, reviewed.matching.options);
  } catch (const TException&) {
    throw Error("unsupported_geometry",
                "Fade cannot animate unmatched strokes that bound painted "
                "regions; match them or choose hold, collapse or omit.",
                {{"cause", "fade_painted_boundary"}});
  }
}

void requireCurrentReview(const Reviewed& reviewed, const QJsonObject& params) {
  if (params.value("review_digest").toString() == reviewed.digest) return;
  throw Error(
      "stale_target",
      "The key drawings or the matching differ from the review; "
      "review again.",
      {{"reason", "review_changed"},
       {"review_digest", reviewed.digest},
       {"source_digests", QJsonObject{{"first", reviewed.sources.firstDigest},
                                      {"last", reviewed.sources.lastDigest}}}});
}

qint64 inbetweenGrowth(const std::vector<Target>& targets,
                       const std::vector<Candidate>& candidates,
                       TXshSimpleLevel* level) {
  qint64 bytes = 0;
  for (size_t index = 0; index < targets.size(); ++index) {
    bytes += automationImageBytes(
        TImageP(candidates[index].canonical.image.getPointer()));
    if (targets[index].exists)
      bytes -= automationImageBytes(imageFor(level, targets[index].frame));
  }
  return bytes;
}

QJsonObject generatedDrawingJson(const Target& target,
                                 const Candidate& candidate, int hooksKept) {
  return {{"drawing_id", frameJson(target.frame)},
          {"t", target.t},
          {"s", target.s},
          {"created", !target.exists},
          {"previous_content_digest",
           target.exists ? QJsonValue(target.previousDigest) : QJsonValue()},
          {"content_digest", candidate.digest},
          {"stroke_count", candidate.strokes},
          {"control_point_count", candidate.points},
          {"max_quantization_error",
           QJsonObject{{"coordinate", candidate.coordinateError},
                       {"thickness", candidate.thicknessError}}},
          {"opacity_quantized", candidate.opacityQuantized},
          {"hooks_kept", hooksKept},
          {"exposures", target.exposures},
          {"nested_sheet_cells", target.nestedCells}};
}

QJsonObject generateInbetween(Context& context, Document& document,
                              const QJsonObject& params) {
  const InbetweenDeadline deadline;
  sharing(params);
  const Reviewed reviewed = reviewInbetweenPair(document, params);
  requireCurrentReview(reviewed, params);
  std::vector<Target> targets = parseInbetweenTargets(params, reviewed);
  TXshSimpleLevel* level      = reviewed.sources.level;
  for (Target& target : targets)
    if (target.exists) inbetweenExposures(document, level, target);
  const auto inbetween = makeInbetween(reviewed);
  std::vector<Candidate> candidates;
  for (const Target& target : targets) {
    candidates.push_back(
        computeInbetweenTarget(context, *inbetween, reviewed, target));
    deadline.requireTime();
  }
  const int created =
      int(std::count_if(targets.begin(), targets.end(),
                        [](const Target& target) { return !target.exists; }));
  requireAssetGrowth(*document.scene,
                     inbetweenGrowth(targets, candidates, level), created);
  QJsonArray generated;
  for (size_t index = 0; index < targets.size(); ++index) {
    const Target& target = targets[index];
    if (candidates[index].digest != target.previousDigest)
      publish(context, level, target.frame, candidates[index].canonical);
    generated.append(generatedDrawingJson(
        target, candidates[index], automationHookKeys(*level, target.frame)));
  }
  if (context.mutationStarted()) level->setDirtyFlag(true);
  return {{"level_id", params.value("level_id")},
          {"generated", generated},
          {"pair_count", int(reviewed.review.pairs.size())},
          {"unmatched",
           QJsonObject{{"first", int(reviewed.review.unmatchedFirst.size())},
                       {"last", int(reviewed.review.unmatchedLast.size())}}},
          {"review_digest", reviewed.digest},
          {"sharing", "all_exposures"}};
}

QJsonObject inbetweenNumber(double minimum, double maximum) {
  return {{"type", "number"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject inbetweenObject(const QJsonObject& properties,
                            const QStringList& required) {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", properties},
          {"required", QJsonArray::fromStringList(required)}};
}

QJsonObject zoneRectSchema() {
  const auto coordinate = inbetweenNumber(-kMaxCoordinate, kMaxCoordinate);
  return inbetweenObject({{"x0", coordinate},
                          {"y0", coordinate},
                          {"x1", coordinate},
                          {"y1", coordinate}},
                         {"x0", "y0", "x1", "y1"});
}

QJsonObject matchingSchema() {
  const QJsonObject pair =
      inbetweenObject({{"first_index", range(0, kMaxStrokes - 1)},
                       {"last_index", range(0, kMaxStrokes - 1)}},
                      {"first_index", "last_index"});
  const QJsonObject zone = inbetweenObject(
      {{"first_rect", zoneRectSchema()}, {"last_rect", zoneRectSchema()}},
      {"first_rect", "last_rect"});
  return inbetweenObject(
      {{"manual_pairs", boundedArray(pair, 0, kMaxManualPairs)},
       {"zone_hints", boundedArray(zone, 0, kMaxZoneHints)},
       {"auto_match", typed("boolean")},
       {"use_saved_hints", typed("boolean")}},
      {"manual_pairs", "zone_hints", "auto_match"});
}

QJsonObject reviewProperties() {
  QJsonObject properties = target(false);
  properties.insert(
      "expected_revision",
      QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 80}});
  properties.insert("first_drawing_id", drawingIdentity(kMaxVectorFrame));
  properties.insert("last_drawing_id", drawingIdentity(kMaxVectorFrame));
  properties.insert("coordinate_space",
                    QJsonObject{{"const", "drawing_native"}});
  properties.insert("matching", matchingSchema());
  properties.insert("unmatched_policy",
                    choice({"omit", "hold", "collapse", "fade"}));
  return properties;
}

const QStringList& reviewRequired() {
  static const QStringList required{
      "document_id",     "expected_revision", "level_id", "first_drawing_id",
      "last_drawing_id", "coordinate_space",  "matching", "unmatched_policy"};
  return required;
}

QJsonObject inbetweenCurveSchema() {
  const QJsonObject named = inbetweenObject(
      {{"kind", choice({"linear", "slow_start", "slow_end", "slow_both"})}},
      {"kind"});
  const QJsonObject custom =
      inbetweenObject({{"kind", QJsonObject{{"const", "custom"}}},
                       {"slow_start", inbetweenNumber(0, 1)},
                       {"slow_end", inbetweenNumber(0, 1)}},
                      {"kind", "slow_start", "slow_end"});
  return {{"oneOf", QJsonArray{named, custom}}};
}

QJsonObject inbetweenDigestSchema() {
  return {{"type", "string"}, {"pattern", "^sha256:[0-9a-f]{64}$"}};
}

QJsonObject generateProperties() {
  QJsonObject properties = reviewProperties();
  properties.insert("sharing", choice({"all_exposures"}));
  properties.insert("review_digest", inbetweenDigestSchema());
  properties.insert("curve", inbetweenCurveSchema());
  properties.insert(
      "targets",
      boundedArray(inbetweenObject(
                       {{"drawing_id", drawingIdentity(kMaxVectorFrame)},
                        {"t", inbetweenNumber(0, 1)},
                        {"expected_content_digest", inbetweenDigestSchema()}},
                       {"drawing_id", "t"}),
                   1, kMaxTargets));
  properties.insert("on_existing", choice({"reject", "replace_if_unchanged"}));
  properties.insert("geometry_policy",
                    QJsonObject{{"const", "native_pli_roundtrip"}});
  return properties;
}

}  // namespace

QJsonArray inbetweenOperations() {
  QJsonArray tools;
  tools.append(operation(
      "inbetween.review",
      "Review the stroke correspondence of two vector drawings of one level. "
      "Manual pairs, then zone hints, automatic matching and index order "
      "pair the strokes as the editor's Inbetween does; out-of-range or "
      "conflicting manual pairs are refused, never skipped. Returns the "
      "pairs with their source, the unmatched strokes, whether fade is "
      "blocked by painted boundaries, and review_digest for "
      "inbetween.generate. matching.use_saved_hints adds the level's saved "
      "hints for the pair (inbetween.hints.set); a stale one is refused.",
      reviewProperties(), QJsonArray::fromStringList(reviewRequired())));
  QStringList required = reviewRequired();
  required << "sharing" << "review_digest" << "curve" << "targets"
           << "on_existing" << "geometry_policy";
  tools.append(operation(
      "inbetween.generate",
      "Generate editable vector inbetweens at explicit target drawings and "
      "t values (0 < t < 1) with a curve named by effect: slow_start t^2, "
      "slow_end t(2-t), slow_both t^2(3-2t), linear, or custom. The review "
      "is pinned by review_digest. An existing target is replaced only with "
      "on_existing replace_if_unchanged and its current content digest. "
      "Every target is computed and made canonical (PLI round trip) before "
      "any is published; a refusal or the 10 s deadline changes nothing. "
      "Opacity is rounded to per-mille.",
      generateProperties(), QJsonArray::fromStringList(required), true));
  return tools;
}

QJsonValue executeInbetween(Context& context, const QString& method,
                            const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  if (method == "inbetween.review")
    return reviewInbetween(context, document, params);
  if (method == "inbetween.generate")
    return generateInbetween(context, document, params);
  throw Error("method_not_found", "Unknown inbetween operation: " + method);
}

#ifdef BUILD_UI_PORT_TESTS
void setInbetweenDeadlineForTests(int milliseconds) {
  deadlineMs = milliseconds > 0 ? milliseconds : kDeadlineMs;
}
#endif

}  // namespace GroundzeroAutomation
