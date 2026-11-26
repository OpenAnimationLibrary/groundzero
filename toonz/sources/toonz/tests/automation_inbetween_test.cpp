// Domain tests of inbetween.review and inbetween.generate (contract
// drawing-tools I1 with w6-inbetween IA-1 to IA-8). They also pin probes
// P-DT-1 (the worker's generation equals the editor command's TInbetween
// calls), P-DT-2 (the canonical form is a fixed point; quantization sizes)
// and P-DT-3 (fills transfer from edited sources). With
// GROUNDZERO_INBETWEEN_PROBES=1 they print the P-DT-2 sizes and the P-DT-4
// timings.

#include "automation.h"
#include "automation_drawing.h"
#include "automation_drawing_digest.h"
#include "automation_inbetween.h"
#include "automation_vector_groups.h"
#include "automation_vector_regions.h"

#include "tinbetween.h"
#include "tpalette.h"
#include "tregion.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"

#include <QElapsedTimer>
#include <QJsonArray>

#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

// The documents a test made; removed after it, so the domain run stays
// under the context's document limit.
std::vector<QString>& madeDocuments() {
  static std::vector<QString> documents;
  return documents;
}

bool probes() {
  return qEnvironmentVariableIsSet("GROUNDZERO_INBETWEEN_PROBES");
}

QJsonObject drawingId(int number) {
  return {{"number", number}, {"suffix", ""}};
}

struct Fixture final {
  Context* context       = nullptr;
  Document* document     = nullptr;
  TXshSimpleLevel* level = nullptr;
  QString levelId;
  int ink   = 0;
  int paint = 0;
};

Fixture vectorLevel(Context& context, const QString& name) {
  Fixture fixture;
  fixture.context  = &context;
  fixture.document = &context.addDocument(std::make_unique<ToonzScene>());
  madeDocuments().push_back(fixture.document->id);
  const auto created = executeScene(context, "level.create",
                                    {{"document_id", fixture.document->id},
                                     {"name", name},
                                     {"format", "vector"}})
                           .toObject();
  fixture.levelId    = created.value("level_id").toString();
  fixture.level = fixture.document->level(fixture.levelId)->getSimpleLevel();
  TPalette::Page* page = fixture.level->getPalette()->getPage(0);
  fixture.ink   = page->getStyleId(page->addStyle(TPixel32(20, 20, 140)));
  fixture.paint = page->getStyleId(page->addStyle(TPixel32(200, 120, 30)));
  return fixture;
}

QJsonObject drawingParams(const Fixture& fixture, int number) {
  return {{"document_id", fixture.document->id},
          {"level_id", fixture.levelId},
          {"drawing_id", drawingId(number)}};
}

void createDrawing(const Fixture& fixture, int number) {
  auto params = drawingParams(fixture, number);
  params.insert("format", "vector");
  fixture.context->resetMutationStarted();
  executeDrawing(*fixture.context, "drawing.create", params);
}

QJsonObject squareEdit(double x, double y, double half, double thickness,
                       int style) {
  const int corners[][2] = {{-1, -1}, {0, -1}, {1, -1}, {1, 0},  {1, 1},
                            {0, 1},   {-1, 1}, {-1, 0}, {-1, -1}};
  QJsonArray points;
  for (const auto& corner : corners)
    points.append(QJsonObject{{"x", x + corner[0] * half},
                              {"y", y + corner[1] * half},
                              {"thickness", thickness}});
  return {{"action", "add"},
          {"style_id", style},
          {"closed", true},
          {"points", points}};
}

QJsonObject segmentEdit(double x0, double y0, double x1, double y1,
                        double thickness, int style) {
  QJsonArray points;
  for (double f : {0.0, 0.5, 1.0})
    points.append(QJsonObject{{"x", x0 + (x1 - x0) * f},
                              {"y", y0 + (y1 - y0) * f},
                              {"thickness", thickness}});
  return {{"action", "add"},
          {"style_id", style},
          {"closed", false},
          {"points", points}};
}

void edit(const Fixture& fixture, int number, const QJsonArray& edits) {
  auto params = drawingParams(fixture, number);
  params.insert("coordinate_space", "drawing_native");
  params.insert("sharing", "all_exposures");
  params.insert("edits", edits);
  fixture.context->resetMutationStarted();
  executeDrawing(*fixture.context, "vector.edit", params);
}

void fillAt(const Fixture& fixture, int number, double x, double y) {
  auto params = drawingParams(fixture, number);
  params.insert("coordinate_space", "drawing_native");
  params.insert("sharing", "all_exposures");
  params.insert("x", x);
  params.insert("y", y);
  params.insert("style_id", fixture.paint);
  fixture.context->resetMutationStarted();
  executeDrawing(*fixture.context, "vector.fill", params);
}

TVectorImageP vector(const Fixture& fixture, int number) {
  return fixture.level->getFrame(TFrameId(number), false);
}

QString digest(const Fixture& fixture, int number) {
  return drawingContentDigest(TImageP(vector(fixture, number).getPointer()));
}

QJsonObject matching(const QJsonArray& manual = {},
                     const QJsonArray& zones = {}, bool automatic = false) {
  return {{"manual_pairs", manual},
          {"zone_hints", zones},
          {"auto_match", automatic}};
}

QJsonObject reviewParams(const Fixture& fixture, const QJsonObject& match,
                         const QString& policy = "omit") {
  return {{"document_id", fixture.document->id},
          {"expected_revision", fixture.document->revisionText()},
          {"level_id", fixture.levelId},
          {"first_drawing_id", drawingId(1)},
          {"last_drawing_id", drawingId(3)},
          {"coordinate_space", "drawing_native"},
          {"matching", match},
          {"unmatched_policy", policy}};
}

QJsonObject review(const Fixture& fixture, const QJsonObject& params) {
  fixture.context->resetMutationStarted();
  return executeInbetween(*fixture.context, "inbetween.review", params)
      .toObject();
}

QJsonObject target(int number, double t, const QString& expected = {}) {
  QJsonObject result{{"drawing_id", drawingId(number)}, {"t", t}};
  if (!expected.isEmpty()) result.insert("expected_content_digest", expected);
  return result;
}

QJsonObject generateParams(const Fixture& fixture, QJsonObject params,
                           const QJsonArray& targets,
                           const QJsonObject& curve  = {{"kind", "linear"}},
                           const QString& onExisting = "reject") {
  params.insert("review_digest",
                review(fixture, params).value("review_digest"));
  params.insert("sharing", "all_exposures");
  params.insert("curve", curve);
  params.insert("targets", targets);
  params.insert("on_existing", onExisting);
  params.insert("geometry_policy", "native_pli_roundtrip");
  params.insert("operation_id", "generate");
  return params;
}

QJsonObject generate(const Fixture& fixture, const QJsonObject& params) {
  fixture.context->resetMutationStarted();
  return executeInbetween(*fixture.context, "inbetween.generate", params)
      .toObject();
}

// The call is refused with `code` (and `reason` or `cause` when given) and
// changes nothing.
void refused(const Fixture& fixture, const QString& method,
             const QJsonObject& params, const QString& code,
             const QString& reason, const char* message) {
  std::vector<QString> before;
  for (const TFrameId& frame : fixture.level->getFids())
    before.push_back(digest(fixture, frame.getNumber()));
  const int frames = fixture.level->getFrameCount();
  fixture.context->resetMutationStarted();
  try {
    executeInbetween(*fixture.context, method, params);
  } catch (const Error& error) {
    if (error.code != code) std::cerr << error.code.toStdString() << '\n';
    require(error.code == code, message);
    const QString detail = error.details.value("reason").toString() +
                           error.details.value("cause").toString();
    require(reason.isEmpty() || detail == reason, message);
    require(!fixture.context->mutationStarted() &&
                fixture.level->getFrameCount() == frames,
            "A refused inbetween call changed the level");
    std::vector<QString> after;
    for (const TFrameId& frame : fixture.level->getFids())
      after.push_back(digest(fixture, frame.getNumber()));
    require(after == before, "A refused inbetween call changed a drawing");
    return;
  }
  throw std::runtime_error(message);
}

// Three squares on drawing 1, two moved squares on drawing 3: the third
// stroke of the first is unmatched.
Fixture squares(Context& context) {
  Fixture fixture = vectorLevel(context, "Squares");
  createDrawing(fixture, 1);
  createDrawing(fixture, 3);
  edit(fixture, 1,
       {squareEdit(-10, 0, 3, 0.5, fixture.ink),
        squareEdit(10, 0, 3, 0.5, fixture.ink),
        squareEdit(0, 10, 2, 0.5, fixture.ink)});
  edit(fixture, 3,
       {squareEdit(-10, 8, 3, 0.5, fixture.ink),
        squareEdit(10, 8, 3, 0.5, fixture.ink)});
  return fixture;
}

QJsonArray pairList(std::initializer_list<std::pair<int, int>> pairs) {
  QJsonArray result;
  for (const auto& [first, last] : pairs)
    result.append(QJsonObject{{"first_index", first}, {"last_index", last}});
  return result;
}

void reviewSourcesAndUnmatched(Context& context) {
  const Fixture fixture = squares(context);
  QJsonObject result    = review(fixture, reviewParams(fixture, matching()));
  QJsonArray pairs      = result.value("pairs").toArray();
  require(pairs.size() == 2 &&
              pairs.at(0).toObject().value("source") == "index_diagonal" &&
              pairs.at(1).toObject().value("source") == "index_diagonal",
          "The index pass pairs (i, i) as index_diagonal");
  require(result.value("unmatched_first").toArray() == QJsonArray{2} &&
              result.value("unmatched_last").toArray().isEmpty(),
          "The third square of the first drawing is unmatched");
  // A manual pair (1, 0) leaves 0 to the leftover pass, which pairs it with
  // the last drawing's free stroke 1.
  result = review(fixture, reviewParams(fixture, matching(pairList({{1, 0}}))));
  pairs  = result.value("pairs").toArray();
  require(pairs.at(0).toObject().value("source") == "index_leftover" &&
              pairs.at(0).toObject().value("last_index") == 1 &&
              pairs.at(1).toObject().value("source") == "manual",
          "A manual pair, then the leftover pass in order");
  require(!fixture.context->mutationStarted(), "A review changed the document");
  // A zone hint around the right squares pairs them; the hint counts one.
  const QJsonObject zone{
      {"first_rect", QJsonObject{{"x0", 5}, {"y0", -5}, {"x1", 15}, {"y1", 5}}},
      {"last_rect", QJsonObject{{"x0", 5}, {"y0", 3}, {"x1", 15}, {"y1", 13}}}};
  result = review(fixture, reviewParams(fixture, matching({}, {zone})));
  require(result.value("zone_hint_matches").toArray() == QJsonArray{1} &&
              result.value("pairs").toArray().at(1).toObject().value(
                  "source") == "zone",
          "A zone hint pairs the strokes inside its rectangles");
}

void reviewRefusals(Context& context) {
  const Fixture fixture = squares(context);
  refused(fixture, "inbetween.review",
          reviewParams(fixture, matching(pairList({{0, 0}, {1, 0}}))),
          "invalid_params", "manual_pairs",
          "A last stroke paired twice is refused, not skipped");
  refused(fixture, "inbetween.review",
          reviewParams(fixture, matching(pairList({{0, 2}}))), "invalid_params",
          "manual_pairs", "An out-of-range manual pair is refused");
  const QJsonObject inverted{
      {"first_rect", QJsonObject{{"x0", 5}, {"y0", 5}, {"x1", -5}, {"y1", 6}}},
      {"last_rect", QJsonObject{{"x0", 0}, {"y0", 0}, {"x1", 1}, {"y1", 1}}}};
  refused(fixture, "inbetween.review",
          reviewParams(fixture, matching({}, {inverted})), "invalid_params",
          "inverted_rect", "An inverted zone rectangle is refused");
  QJsonObject same = reviewParams(fixture, matching());
  same.insert("last_drawing_id", drawingId(1));
  refused(fixture, "inbetween.review", same, "invalid_params", "same_drawing",
          "Both key drawings must differ");
  QJsonObject stale = reviewParams(fixture, matching());
  stale.insert("expected_revision", "999");
  refused(fixture, "inbetween.review", stale, "stale_revision", {},
          "A review at another revision is refused");
  QJsonObject missing = reviewParams(fixture, matching());
  missing.insert("last_drawing_id", drawingId(7));
  refused(fixture, "inbetween.review", missing, "not_found", {},
          "A missing key drawing is not_found");
}

// The editor command's own calls (filmstripcommand.cpp inbetweenWithoutUndo
// on the dialog's region-computed clones), rounded as IA-3 states and made
// canonical: P-DT-1.
QString nativeDigest(const Fixture& fixture, const QJsonObject& match,
                     TInbetween::UnmatchedPolicy policy, double s) {
  TVectorImageP first = vector(fixture, 1)->clone();
  TVectorImageP last  = vector(fixture, 3)->clone();
  first->findRegions();
  last->findRegions();
  TInbetween::StrokeCorrespondence pairs;
  for (const QJsonValue& value : match.value("manual_pairs").toArray())
    pairs.emplace_back(value.toObject().value("first_index").toInt(),
                       value.toObject().value("last_index").toInt());
  TInbetween::MatchOptions options;
  options.m_autoMatch       = match.value("auto_match").toBool();
  options.m_unmatchedPolicy = policy;
  TVectorImageP image       = TInbetween(first, last, pairs, options).tween(s);
  for (UINT index = 0; index < image->getStrokeCount(); ++index) {
    TStroke& stroke = *image->getStroke(index);
    stroke.setOpacity(std::round(stroke.getOpacity() * 1000) / 1000);
  }
  TPalette* palette = fixture.level->getPalette();
  image->setPalette(palette);
  const auto canonical = VectorBase::canonicalVector(*fixture.context, image,
                                                     palette, TFrameId(2));
  return drawingContentDigest(TImageP(canonical.image.getPointer()));
}

void generationEqualsTheEditor(Context& context) {
  struct Policy {
    const char* name;
    TInbetween::UnmatchedPolicy native;
  };
  const Policy policies[] = {{"omit", TInbetween::OmitUnmatched},
                             {"hold", TInbetween::HoldUnmatched},
                             {"collapse", TInbetween::CollapseUnmatched},
                             {"fade", TInbetween::FadeUnmatched}};
  struct Curve {
    QJsonObject json;
    double s;
  };
  const double t       = 0.25;
  const Curve curves[] = {
      {{{"kind", "linear"}}, t},
      {{{"kind", "slow_start"}}, t * t},
      {{{"kind", "slow_end"}}, t * (2 - t)},
      {{{"kind", "slow_both"}}, t * t * (3 - 2 * t)},
      {{{"kind", "custom"}, {"slow_start", 0.5}, {"slow_end", 0.25}},
       TInbetween::customEaseInterpolation(t, 0.5, 0.25)}};
  int number = 10;
  for (const Policy& policy : policies)
    for (const Curve& curve : curves) {
      const Fixture fixture   = squares(context);
      const QJsonObject match = matching(pairList({{1, 0}}));
      const auto params =
          generateParams(fixture, reviewParams(fixture, match, policy.name),
                         {target(number, t)}, curve.json);
      const QJsonObject result = generate(fixture, params);
      const QJsonObject made =
          result.value("generated").toArray().at(0).toObject();
      require(std::abs(made.value("s").toDouble() - curve.s) < 1e-12,
              "s is the named curve at t");
      require(
          made.value("content_digest").toString() == digest(fixture, number),
          "The result names the published drawing's digest");
      require(digest(fixture, number) ==
                  nativeDigest(fixture, match, policy.native, curve.s),
              "The worker's inbetween equals the editor command's (P-DT-1)");
      ++number;
    }
}

void generateRefusals(Context& context) {
  const Fixture fixture = squares(context);
  createDrawing(fixture, 2);
  const QString existing = digest(fixture, 2);
  const QJsonObject base = reviewParams(fixture, matching());
  refused(fixture, "inbetween.generate",
          generateParams(fixture, base, {target(2, 0.5)}), "already_exists", {},
          "on_existing reject refuses an existing target");
  refused(fixture, "inbetween.generate",
          generateParams(fixture, base,
                         {target(2, 0.5, "sha256:" + QString(64, '0'))},
                         {{"kind", "linear"}}, "replace_if_unchanged"),
          "stale_target", {}, "A changed target is not replaced");
  refused(fixture, "inbetween.generate",
          generateParams(fixture, base, {target(5, 0.5, existing)},
                         {{"kind", "linear"}}, "replace_if_unchanged"),
          "invalid_params", "digest_for_new_target",
          "A new target carries no expected digest");
  refused(fixture, "inbetween.generate",
          generateParams(fixture, base, {target(5, 0.5), target(5, 0.25)}),
          "invalid_params", "duplicate_target", "A target appears once");
  refused(fixture, "inbetween.generate",
          generateParams(fixture, base, {target(1, 0.5)}), "invalid_params",
          "target_is_source", "A key drawing is never a target");
  refused(fixture, "inbetween.generate",
          generateParams(fixture, base, {target(5, 1)}), "invalid_params",
          "t_out_of_range", "t = 1 is refused");
  // A changed key drawing makes the review stale (DRW-17 F3).
  QJsonObject params = generateParams(fixture, base, {target(5, 0.5)});
  edit(fixture, 3, {segmentEdit(-20, -20, -15, -20, 0.5, fixture.ink)});
  params.insert("expected_revision", fixture.document->revisionText());
  refused(fixture, "inbetween.generate", params, "stale_target",
          "review_changed", "A changed source refuses the pinned review");
  // The deadline passes before anything is published.
  setInbetweenDeadlineForTests(1);
  struct Restore {
    ~Restore() { setInbetweenDeadlineForTests(0); }
  } restore;
  QJsonArray many;
  for (int number = 20; number < 40; ++number) many.append(target(number, 0.5));
  refused(fixture, "inbetween.generate", generateParams(fixture, base, many),
          "deadline_exceeded", {}, "A passed deadline publishes nothing");
}

// More than 32768 generated strokes in one call are refused before any is
// computed (AM-W6I-1-1); the key drawing is filled natively, which is fast.
void generatedStrokeBudget(Context& context) {
  const Fixture fixture     = squares(context);
  const TVectorImageP first = vector(fixture, 1);
  for (int index = 0; index < 4093; ++index) {
    const double x = (index % 64) * 3.0, y = 40 + (index / 64) * 3.0;
    std::vector<TThickPoint> points{
        {x, y, 0.5}, {x + 1, y, 0.5}, {x + 2, y, 0.5}};
    TStroke* stroke = new TStroke(points);
    stroke->setStyle(fixture.ink);
    first->addStroke(stroke);
  }
  QJsonArray targets;
  for (int number = 20; number < 29; ++number)
    targets.append(target(number, 0.5));
  refused(fixture, "inbetween.generate",
          generateParams(fixture, reviewParams(fixture, matching()), targets),
          "resource_limit", {}, "Nine targets of 4096 strokes are refused");
}

// A filled square that unmatched strokes bound refuses fade (IA-5).
void fadeOverPaintedBoundaries(Context& context) {
  Fixture fixture = vectorLevel(context, "Fade");
  createDrawing(fixture, 1);
  createDrawing(fixture, 3);
  edit(fixture, 1,
       {segmentEdit(-20, -20, -10, -20, 0.5, fixture.ink),
        squareEdit(0, 0, 4, 0.5, fixture.ink)});
  fillAt(fixture, 1, 0, 0);
  edit(fixture, 3, {segmentEdit(-20, -10, -10, -10, 0.5, fixture.ink)});
  const QJsonObject result =
      review(fixture, reviewParams(fixture, matching(), "fade"));
  require(result.value("fade_blocked_by_painted_boundaries").toBool(),
          "Review reports fade blocked by the painted square");
  refused(fixture, "inbetween.generate",
          generateParams(fixture, reviewParams(fixture, matching(), "fade"),
                         {target(2, 0.5)}),
          "unsupported_geometry", "fade_painted_boundary",
          "Generation refuses fade over painted boundaries");
  // Hold keeps the square and its fill (P-DT-3, edited sources).
  const auto held = generateParams(
      fixture, reviewParams(fixture, matching(), "hold"), {target(2, 0.5)});
  generate(fixture, held);
  bool painted       = false;
  TVectorImageP made = vector(fixture, 2)->clone();
  made->findRegions();
  for (UINT index = 0; index < made->getRegionCount(); ++index)
    painted = painted || made->getRegion(index)->getStyle() == fixture.paint;
  require(painted, "The held square keeps its fill in the inbetween");
}

// Replace if unchanged: the drawing is rewritten, its hooks stay, its
// exposures are listed; an unchanged result keeps the revision.
void replaceIfUnchanged(Context& context) {
  const Fixture fixture = squares(context);
  createDrawing(fixture, 2);
  const QJsonObject base = reviewParams(fixture, matching());
  QJsonObject result     = generate(
      fixture,
      generateParams(fixture, base, {target(2, 0.5, digest(fixture, 2))},
                     {{"kind", "linear"}}, "replace_if_unchanged"));
  QJsonObject made = result.value("generated").toArray().at(0).toObject();
  require(!made.value("created").toBool() &&
              made.value("previous_content_digest").isString() &&
              made.value("content_digest").toString() == digest(fixture, 2),
          "replace_if_unchanged rewrites the drawing");
  require(fixture.context->mutationStarted(), "A replacement is a change");
  const QJsonObject again = reviewParams(fixture, matching());
  result                  = generate(
      fixture,
      generateParams(fixture, again, {target(2, 0.5, digest(fixture, 2))},
                     {{"kind", "linear"}}, "replace_if_unchanged"));
  require(!fixture.context->mutationStarted(),
          "The same inbetween again changes nothing");
  made = result.value("generated").toArray().at(0).toObject();
  require(made.value("max_quantization_error").toObject().contains("thickness"),
          "Quantization is reported for coordinates and thickness");
}

// Opacity blends to per-mille units and is counted (IA-3).
void opacityIsRoundedPerMille(Context& context) {
  const Fixture fixture = squares(context);
  vector(fixture, 3)->getStroke(0)->setOpacity(0.333);
  const auto params = generateParams(fixture, reviewParams(fixture, matching()),
                                     {target(2, 1.0 / 3)});
  const QJsonObject made =
      generate(fixture, params).value("generated").toArray().at(0).toObject();
  require(made.value("opacity_quantized").toInt() == 1,
          "One blended stroke opacity was rounded");
  const double opacity = vector(fixture, 2)->getStroke(0)->getOpacity();
  require(opacity == std::round(opacity * 1000) / 1000,
          "The published opacity is a per-mille value");
}

// Nested groups of the first drawing reach the inbetween and pass the
// group verifier (IA-7).
void nestedGroupsPassTheVerifier(Context& context) {
  const Fixture fixture = squares(context);
  for (auto [first, count, depth] :
       {std::tuple{0, 3, 0}, std::tuple{0, 2, 1}}) {
    auto params = drawingParams(fixture, 1);
    params.insert("sharing", "all_exposures");
    params.insert("first_index", first);
    params.insert("count", count);
    params.insert("parent_depth", depth);
    fixture.context->resetMutationStarted();
    executeDrawing(context, "vector.group.create", params);
  }
  generate(fixture,
           generateParams(fixture, reviewParams(fixture, matching(), "hold"),
                          {target(2, 0.5)}));
  const TVectorImageP made = vector(fixture, 2);
  const auto structure     = DrawingCommon::groupStructure(made);
  const auto issues        = DrawingCommon::groupTreeIssues(made, structure);
  require(structure.nested && !issues.splitGroup && !issues.interleaved &&
              !issues.tooDeep,
          "The inbetween keeps the nested groups whole");
}

// A generated drawing whose groups nest deeper than group writes admit is
// refused before anything is published (IA-7).
void groupsDeeperThanWritesAdmitAreRefused(Context& context) {
  const Fixture fixture     = squares(context);
  const TVectorImageP first = vector(fixture, 1);
  for (int depth = 0; depth <= DrawingCommon::kWriteGroupDepth; ++depth)
    first->group(0, 1);
  refused(fixture, "inbetween.generate",
          generateParams(fixture, reviewParams(fixture, matching(), "hold"),
                         {target(2, 0.5)}),
          "resource_limit", "depth_limit",
          "An inbetween nested deeper than 8 groups was published");
}

// P-DT-2: the published drawing is a fixed point of the canonical round
// trip; the sizes of the change for a thick stroke are printed.
void canonicalFormIsStable(Context& context) {
  Fixture fixture = vectorLevel(context, "Thick");
  createDrawing(fixture, 1);
  createDrawing(fixture, 3);
  edit(fixture, 1,
       {segmentEdit(-30.1234567, 1.7654321, 25.33, 9.1, 7.3, fixture.ink)});
  edit(fixture, 3,
       {segmentEdit(-20.987654, -11.1, 31.4159, 2.71828, 11.9, fixture.ink)});
  const QJsonObject made =
      generate(fixture,
               generateParams(fixture, reviewParams(fixture, matching()),
                              {target(2, 0.37)}))
          .value("generated")
          .toArray()
          .at(0)
          .toObject();
  const auto again = VectorBase::canonicalVector(
      context, vector(fixture, 2), fixture.level->getPalette(), TFrameId(2));
  require(drawingContentDigest(TImageP(again.image.getPointer())) ==
              digest(fixture, 2),
          "A published inbetween is a fixed point of the round trip");
  const QJsonObject error = made.value("max_quantization_error").toObject();
  require(error.value("coordinate").toDouble() <= 1.0 / 128 &&
              error.value("thickness").toDouble() <= 12.0 / 255,
          "Quantization stays within the PLI grids");
  if (probes()) {
    const TThickPoint point =
        vector(fixture, 2)->getStroke(0)->getControlPoint(1);
    std::cout.precision(17);
    std::cout << "P-DT-2 published point " << point.x << " " << point.y << " "
              << point.thick << '\n';
  }
  if (probes())
    std::cout << "P-DT-2 coordinate " << error.value("coordinate").toDouble()
              << " thickness " << error.value("thickness").toDouble()
              << " round trips " << again.roundTrips << '\n';
}

// vector.edit takes at most 128 edits per call.
void editInBatches(const Fixture& fixture, int number,
                   const QJsonArray& edits) {
  QJsonArray batch;
  for (const QJsonValue& value : edits) {
    batch.append(value);
    if (batch.size() == 128) {
      edit(fixture, number, batch);
      batch = QJsonArray();
    }
  }
  if (!batch.isEmpty()) edit(fixture, number, batch);
}

// P-DT-2: does making a drawing canonical leave the drawing it was given as
// it was? Printed with the probes.
void canonicalizationKeepsItsInput(Context& context) {
  if (!probes()) return;
  Fixture fixture   = vectorLevel(context, "Input");
  TVectorImageP raw = new TVectorImage;
  std::vector<TThickPoint> points{
      {0.001, 0.0023, 1.01}, {5.0003, 2.00007, 1.3}, {10.00011, 0.5, 0.7}};
  TStroke* stroke = new TStroke(points);
  stroke->setStyle(fixture.ink);
  raw->addStroke(stroke);
  raw->setPalette(fixture.level->getPalette());
  const TVectorImageP copy = raw->clone();
  const TVectorImageP made =
      VectorBase::canonicalVector(context, raw, fixture.level->getPalette(),
                                  TFrameId(1))
          .image;
  double moved = 0, coordinate = 0, thickness = 0;
  for (int point = 0; point < 3; ++point) {
    const TThickPoint a = copy->getStroke(0)->getControlPoint(point);
    const TThickPoint b = raw->getStroke(0)->getControlPoint(point);
    const TThickPoint c = made->getStroke(0)->getControlPoint(point);
    moved = std::max({moved, std::abs(a.x - b.x), std::abs(a.y - b.y),
                      std::abs(a.thick - b.thick)});
    coordinate =
        std::max({coordinate, std::abs(a.x - c.x), std::abs(a.y - c.y)});
    thickness = std::max(thickness, std::abs(a.thick - c.thick));
  }
  std::cout << "P-DT-2 input moved by canonicalization: " << moved
            << "; canonical moved coordinates " << coordinate << ", thickness "
            << thickness << '\n';
}

// P-DT-4: timing of automatic matching and of generation at the bounds.
void timingAtTheBounds(Context& context) {
  if (!probes()) return;
  for (int count : {128, 256, 512}) {
    Fixture fixture = vectorLevel(context, "Cost");
    createDrawing(fixture, 1);
    createDrawing(fixture, 3);
    QJsonArray first, last;
    for (int i = 0; i < count; ++i) {
      const double x = (i % 32) * 4.0, y = (i / 32) * 4.0;
      first.append(segmentEdit(x, y, x + 2, y, 0.5, fixture.ink));
      last.append(segmentEdit(x + 1, y + 1, x + 2, y + 2, 0.5, fixture.ink));
    }
    editInBatches(fixture, 1, first);
    editInBatches(fixture, 3, last);
    QElapsedTimer timer;
    timer.start();
    review(fixture, reviewParams(fixture, matching({}, {}, true)));
    std::cout << "P-DT-4 review auto " << count << " strokes "
              << timer.elapsed() << " ms\n";
  }
  Fixture fixture = vectorLevel(context, "Generation");
  createDrawing(fixture, 1);
  createDrawing(fixture, 3);
  for (int drawing : {1, 3}) {
    QJsonArray strokes;
    for (int i = 0; i < 4096; ++i) {
      const double x = (i % 64) * 3.0 + drawing, y = (i / 64) * 3.0;
      strokes.append(segmentEdit(x, y, x + 2, y + 1, 0.5, fixture.ink));
    }
    editInBatches(fixture, drawing, strokes);
  }
  for (int count : {1, 8}) {
    QJsonArray few;
    for (int i = 0; i < count; ++i)
      few.append(target(200 + count * 10 + i, (i + 1) / 10.0));
    QElapsedTimer timer;
    timer.start();
    try {
      generate(fixture,
               generateParams(fixture, reviewParams(fixture, matching()), few));
      std::cout << "P-DT-4 generate " << count << " targets of 4096 strokes "
                << timer.elapsed() << " ms\n";
    } catch (const Error& error) {
      std::cout << "P-DT-4 generate " << count
                << " targets of 4096 strokes: " << error.code.toStdString()
                << " after " << timer.elapsed() << " ms\n";
    }
  }
  QJsonArray targets;
  for (int i = 0; i < 64; ++i) targets.append(target(100 + i, (i + 1) / 65.0));
  QElapsedTimer timer;
  timer.start();
  try {
    generate(fixture, generateParams(fixture, reviewParams(fixture, matching()),
                                     targets));
    std::cout << "P-DT-4 generate 64 targets of 4096 strokes "
              << timer.elapsed() << " ms\n";
  } catch (const Error& error) {
    std::cout << "P-DT-4 generate 64 targets of 4096 strokes: "
              << error.code.toStdString() << " after " << timer.elapsed()
              << " ms\n";
  }
}

}  // namespace

void runAutomationInbetweenTests(Context& context) {
  const std::vector<std::pair<const char*, std::function<void(Context&)>>>
      tests{{"reviewSourcesAndUnmatched", reviewSourcesAndUnmatched},
            {"reviewRefusals", reviewRefusals},
            {"generationEqualsTheEditor", generationEqualsTheEditor},
            {"generateRefusals", generateRefusals},
            {"generatedStrokeBudget", generatedStrokeBudget},
            {"fadeOverPaintedBoundaries", fadeOverPaintedBoundaries},
            {"replaceIfUnchanged", replaceIfUnchanged},
            {"opacityIsRoundedPerMille", opacityIsRoundedPerMille},
            {"nestedGroupsPassTheVerifier", nestedGroupsPassTheVerifier},
            {"groupsDeeperThanWritesAdmitAreRefused",
             groupsDeeperThanWritesAdmitAreRefused},
            {"canonicalFormIsStable", canonicalFormIsStable},
            {"canonicalizationKeepsItsInput", canonicalizationKeepsItsInput},
            {"timingAtTheBounds", timingAtTheBounds}};
  for (const auto& [name, run] : tests) {
    struct Cleanup {
      Context& context;
      ~Cleanup() {
        for (const QString& id : madeDocuments()) context.removeDocument(id);
        madeDocuments().clear();
      }
    } cleanup{context};
    try {
      run(context);
    } catch (const Error& error) {
      throw std::runtime_error(std::string("inbetween ") + name + ": " +
                               error.code.toStdString() + ": " +
                               error.message.toStdString());
    } catch (const std::exception& error) {
      throw std::runtime_error(std::string("inbetween ") + name + ": " +
                               error.what());
    }
  }
}

}  // namespace GroundzeroAutomation
