// Domain tests of inbetween.hints.list, inbetween.hints.set and
// matching.use_saved_hints (contract drawing-tools I2 with w6-inbetween
// IA-9). They also pin probe P-DT-17: an anchor taken from the canonical
// drawing resolves after a package round trip of thick strokes, where one
// taken from a drawing that was never made canonical does not.

#include "automation.h"
#include "automation_drawing.h"
#include "automation_inbetween.h"
#include "automation_morph_hints.h"
#include "automation_vector_regions.h"

#include "tpalette.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/morphhints.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"

#include <QJsonArray>

#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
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

QJsonObject drawingId(int number) {
  return {{"number", number}, {"suffix", ""}};
}

struct Fixture final {
  Context* context       = nullptr;
  Document* document     = nullptr;
  TXshSimpleLevel* level = nullptr;
  QString levelId;
  int ink = 0;
};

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

void edit(const Fixture& fixture, int number, const QJsonArray& edits) {
  fixture.context->resetMutationStarted();
  executeDrawing(*fixture.context, "vector.edit",
                 {{"document_id", fixture.document->id},
                  {"level_id", fixture.levelId},
                  {"drawing_id", drawingId(number)},
                  {"coordinate_space", "drawing_native"},
                  {"sharing", "all_exposures"},
                  {"edits", edits}});
}

// Two squares on drawing 1 (left, right), two on drawing 3 (right, left).
Fixture crossed(Context& context, double thickness = 0.5) {
  Fixture fixture;
  fixture.context  = &context;
  fixture.document = &context.addDocument(std::make_unique<ToonzScene>());
  madeDocuments().push_back(fixture.document->id);
  const auto created = executeScene(context, "level.create",
                                    {{"document_id", fixture.document->id},
                                     {"name", "Hints"},
                                     {"format", "vector"}})
                           .toObject();
  fixture.levelId    = created.value("level_id").toString();
  fixture.level = fixture.document->level(fixture.levelId)->getSimpleLevel();
  TPalette::Page* page = fixture.level->getPalette()->getPage(0);
  fixture.ink = page->getStyleId(page->addStyle(TPixel32(20, 20, 140)));
  for (int number : {1, 3}) {
    context.resetMutationStarted();
    executeDrawing(context, "drawing.create",
                   {{"document_id", fixture.document->id},
                    {"level_id", fixture.levelId},
                    {"drawing_id", drawingId(number)},
                    {"format", "vector"}});
  }
  edit(fixture, 1,
       {squareEdit(-10.123, 0.31, 3, thickness, fixture.ink),
        squareEdit(10.456, 0.77, 2, thickness, fixture.ink)});
  edit(fixture, 3,
       {squareEdit(12.25, 4.4, 2, thickness, fixture.ink),
        squareEdit(-8.5, 4.1, 3, thickness, fixture.ink)});
  return fixture;
}

QJsonObject pairRecord(int first, int last) {
  return {{"kind", "pair"}, {"first_index", first}, {"last_index", last}};
}

QJsonObject rect(double x0, double y0, double x1, double y1) {
  return {{"x0", x0}, {"y0", y0}, {"x1", x1}, {"y1", y1}};
}

QJsonObject setHints(const Fixture& fixture, int first, int last,
                     const QJsonArray& records) {
  fixture.context->resetMutationStarted();
  return executeMorphHints(*fixture.context, "inbetween.hints.set",
                           {{"document_id", fixture.document->id},
                            {"level_id", fixture.levelId},
                            {"first_drawing_id", drawingId(first)},
                            {"last_drawing_id", drawingId(last)},
                            {"records", records},
                            {"operation_id", "hints"}})
      .toObject();
}

QJsonObject listHints(const Fixture& fixture, int first = 0, int last = 0) {
  QJsonObject params{{"document_id", fixture.document->id},
                     {"expected_revision", fixture.document->revisionText()},
                     {"level_id", fixture.levelId}};
  if (first > 0) {
    params.insert("first_drawing_id", drawingId(first));
    params.insert("last_drawing_id", drawingId(last));
  }
  return executeMorphHints(*fixture.context, "inbetween.hints.list", params)
      .toObject();
}

QJsonObject reviewParams(const Fixture& fixture, bool saved) {
  return {{"document_id", fixture.document->id},
          {"expected_revision", fixture.document->revisionText()},
          {"level_id", fixture.levelId},
          {"first_drawing_id", drawingId(1)},
          {"last_drawing_id", drawingId(3)},
          {"coordinate_space", "drawing_native"},
          {"matching", QJsonObject{{"manual_pairs", QJsonArray()},
                                   {"zone_hints", QJsonArray()},
                                   {"auto_match", false},
                                   {"use_saved_hints", saved}}},
          {"unmatched_policy", "omit"}};
}

QJsonObject review(const Fixture& fixture, bool saved) {
  return executeInbetween(*fixture.context, "inbetween.review",
                          reviewParams(fixture, saved))
      .toObject();
}

QString errorOf(const std::function<void()>& call) {
  try {
    call();
  } catch (const Error& error) {
    return error.code + "/" + error.details.value("reason").toString() +
           error.details.value("cause").toString();
  }
  return {};
}

QJsonObject firstPair(const QJsonObject& reviewed) {
  return reviewed.value("pairs").toArray().at(0).toObject();
}

// Saved pairs cross the squares the index order would pair straight; the
// review names them saved_hint and the review digest covers them.
void savedPairsFeedTheReview(Context& context) {
  const Fixture fixture   = crossed(context);
  const QJsonObject plain = review(fixture, false);
  require(firstPair(plain).value("last_index") == 0, "index order pairs 0-0");
  const QJsonObject set =
      setHints(fixture, 1, 3, {pairRecord(0, 1), pairRecord(1, 0)});
  require(fixture.context->mutationStarted(), "Setting hints is a change");
  require(set.value("level_record_count").toInt() == 2 &&
              set.value("records").toArray().at(0).toObject().value("status") ==
                  "resolved",
          "Both records are stored and resolve");
  const QJsonObject saved = review(fixture, true);
  require(firstPair(saved).value("last_index") == 1 &&
              firstPair(saved).value("source") == "saved_hint",
          "The saved pair is used and named");
  require(saved.value("review_digest") != plain.value("review_digest"),
          "The review digest covers the saved hints");
  require(review(fixture, false).value("review_digest") ==
              plain.value("review_digest"),
          "Without use_saved_hints the hints are ignored");
  setHints(fixture, 1, 3, {pairRecord(0, 1), pairRecord(1, 0)});
  require(!fixture.context->mutationStarted(), "The same hints again: no-op");
}

// A record stored as (3, 1) is listed for the pair (1, 3) as reversed and
// read turned around, as the editor's dialog reads it.
void reversedRecordsAreReported(Context& context) {
  const Fixture fixture = crossed(context);
  setHints(fixture, 3, 1, {pairRecord(1, 0)});
  const QJsonObject row =
      listHints(fixture, 1, 3).value("records").toArray().at(0).toObject();
  require(row.value("reversed").toBool() && row.value("first_index") == 0 &&
              row.value("last_index") == 1,
          "The reversed record is reported and turned");
  require(firstPair(review(fixture, true)).value("last_index") == 1,
          "A reversed record pairs like its forward form");
}

// A changed stroke makes its record stale: listed, and refused by a review
// that uses saved hints.
void staleRecordsAreReportedAndRefused(Context& context) {
  const Fixture fixture = crossed(context);
  const QJsonObject zone{{"kind", "zone"},
                         {"first_rect", rect(-14, -4, -6, 4)},
                         {"last_rect", rect(-12, 0, -4, 8)},
                         {"first_members", QJsonArray{0}},
                         {"last_members", QJsonArray{1}}};
  setHints(fixture, 1, 3, {pairRecord(1, 0), zone});
  require(review(fixture, true).value("zone_hint_matches").toArray() ==
              QJsonArray{1},
          "A saved zone joins the zone pass");
  edit(fixture, 3,
       {QJsonObject{{"action", "delete"}, {"index", 0}},
        squareEdit(30, 30, 1, 0.5, fixture.ink)});
  const QJsonArray rows = listHints(fixture).value("records").toArray();
  require(rows.at(0).toObject().value("status") == "stale",
          "A record whose stroke changed is stale");
  require(errorOf([&] { review(fixture, true); }) ==
              "stale_target/saved_hint_unresolved",
          "A stale saved hint refuses the review");
  require(errorOf([&] { review(fixture, false); }).isEmpty(),
          "Without saved hints the review runs");
}

// An identical twin cannot be anchored; undecodable hints are reported and
// never replaced; the admission bound is 2 MiB.
void refusalsAndUndecodableHints(Context& context) {
  const Fixture fixture = crossed(context);
  // An identical twin of stroke 0, added natively: vector.edit would ask to
  // accept the region it duplicates.
  const TVectorImageP last = fixture.level->getFrame(TFrameId(3), false);
  last->addStroke(new TStroke(*last->getStroke(0)));
  require(errorOf([&] { setHints(fixture, 1, 3, {pairRecord(0, 0)}); }) ==
              "unsupported_geometry/ambiguous_anchor",
          "A stroke with an identical twin is refused");
  require(errorOf([&] {
            setHints(fixture, 1, 3, {pairRecord(0, 0), pairRecord(1, 0)});
          }) == "invalid_params/conflict",
          "Two records on one stroke conflict");
  require(errorOf([&] { setHints(fixture, 1, 3, {pairRecord(5, 0)}); }) ==
              "invalid_params/out_of_range",
          "A missing stroke is refused");
  fixture.level->setMorphHints("{not hints");
  require(!listHints(fixture).value("decoded").toBool(),
          "Undecodable hints are reported");
  require(errorOf([&] { setHints(fixture, 1, 3, {}); }) ==
                  "unsupported_type/undecodable_hints" &&
              fixture.level->getMorphHints() == "{not hints",
          "Undecodable hints are never replaced");
  validateAutomationMorphHints(*fixture.document->scene);
  fixture.level->setMorphHints(std::string(MorphHints::MaxBytes + 1, ' '));
  require(errorOf([&] {
            validateAutomationMorphHints(*fixture.document->scene);
          }).startsWith("resource_limit"),
          "Admission refuses hints over 2 MiB");
}

// The native renumber carries the records to the new drawing ids.
void renumberCarriesTheRecords(Context& context) {
  const Fixture fixture = crossed(context);
  setHints(fixture, 1, 3, {pairRecord(0, 1)});
  context.resetMutationStarted();
  executeDrawing(context, "drawing.renumber",
                 {{"document_id", fixture.document->id},
                  {"level_id", fixture.levelId},
                  {"sharing", "all_exposures"},
                  {"mapping", QJsonArray{QJsonObject{
                                  {"drawing_id", drawingId(3)},
                                  {"destination_drawing_id", drawingId(5)}}}}});
  const QJsonObject row =
      listHints(fixture).value("records").toArray().at(0).toObject();
  require(row.value("last_drawing_id").toObject().value("number") == 5 &&
              row.value("status") == "resolved",
          "The record follows the renumbered drawing");
}

// P-DT-17 with IA-9: on strokes thicker than 4 units the PLI keeps
// thickness to ceil(max) / 255, past the 1/128 anchor tolerance (9.5 and
// 9.0 lie a quarter and a half step off that grid), so an
// anchor taken from a drawing that was never canonical does not resolve
// on its reopened form; the canonical anchor does.
void canonicalAnchorsSurviveTheRoundTrip(Context& context) {
  const Fixture fixture = crossed(context);
  TVectorImageP raw     = new TVectorImage;
  std::vector<TThickPoint> points{
      {0, 0, 9.5}, {5.1, 2.2, 9.0}, {10.3, 0.7, 9.0}};
  TStroke* stroke = new TStroke(points);
  stroke->setStyle(fixture.ink);
  raw->addStroke(stroke);
  TPalette* palette = fixture.level->getPalette();
  raw->setPalette(palette);
  const TVectorImageP once =
      VectorBase::canonicalVector(context, raw, palette, TFrameId(9)).image;
  const TVectorImageP twice =
      VectorBase::canonicalVector(context, once, palette, TFrameId(9)).image;
  const QJsonObject rawAnchor = MorphHints::anchor(raw, 0);
  const QJsonObject anchor    = MorphHints::anchor(once, 0);
  require(MorphHints::resolve(anchor, twice) == 0,
          "The canonical anchor resolves after another round trip");
  const bool rawResolves = MorphHints::resolve(rawAnchor, once) == 0;
  if (qEnvironmentVariableIsSet("GROUNDZERO_INBETWEEN_PROBES"))
    std::cout << "P-DT-17 raw anchor resolves after the round trip: "
              << (rawResolves ? "yes" : "no") << '\n';
  require(!rawResolves,
          "The anchor of the raw thick stroke misses its reopened form");
}

}  // namespace

void runAutomationMorphHintTests(Context& context) {
  const std::vector<std::pair<const char*, std::function<void(Context&)>>>
      tests{{"savedPairsFeedTheReview", savedPairsFeedTheReview},
            {"reversedRecordsAreReported", reversedRecordsAreReported},
            {"staleRecordsAreReportedAndRefused",
             staleRecordsAreReportedAndRefused},
            {"refusalsAndUndecodableHints", refusalsAndUndecodableHints},
            {"renumberCarriesTheRecords", renumberCarriesTheRecords},
            {"canonicalAnchorsSurviveTheRoundTrip",
             canonicalAnchorsSurviveTheRoundTrip}};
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
      throw std::runtime_error(std::string("morph hints ") + name + ": " +
                               error.code.toStdString() + ": " +
                               error.message.toStdString());
    } catch (const std::exception& error) {
      throw std::runtime_error(std::string("morph hints ") + name + ": " +
                               error.what());
    }
  }
}

}  // namespace GroundzeroAutomation
