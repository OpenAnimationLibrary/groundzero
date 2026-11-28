#include "automation_drawing.h"
#include "automation_drawing_digest.h"
#include "automation_vector_fill.h"
#include "automation_vector_regions.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "tregion.h"
#include "tstroke.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"

#include <QJsonArray>
#include <QJsonDocument>

#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <vector>

namespace GroundzeroAutomation {
namespace {

using VectorBase::canonicalVector;
using VectorBase::drawingRegions;

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

struct Fixture final {
  Document* document     = nullptr;
  TXshSimpleLevel* level = nullptr;
  QJsonObject target;

  TVectorImageP image() const {
    return TVectorImageP(level->getFrame(TFrameId(1), false));
  }
  QString digest() const { return drawingContentDigest(image()); }
};

Fixture vectorLevel(Context& context, const QString& name) {
  Fixture fixture;
  fixture.document   = &context.addDocument(std::make_unique<ToonzScene>());
  const auto created = executeScene(context, "level.create",
                                    {{"document_id", fixture.document->id},
                                     {"name", name},
                                     {"format", "vector"}})
                           .toObject();
  fixture.level  = fixture.document->level(created.value("level_id").toString())
                       ->getSimpleLevel();
  fixture.target = {{"document_id", fixture.document->id},
                    {"level_id", created.value("level_id")},
                    {"drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}}}};
  return fixture;
}

TStroke* stroke(const std::vector<TThickPoint>& points, int style = 1) {
  auto* result = new TStroke(points);
  result->setStyle(style);
  return result;
}

// A closed square of side `size` at (x, y).
TStroke* square(double x, double y, double size, double thickness) {
  auto* result = stroke({{x, y, thickness},
                         {x + size / 2, y, thickness},
                         {x + size, y, thickness},
                         {x + size, y + size / 2, thickness},
                         {x + size, y + size, thickness},
                         {x + size / 2, y + size, thickness},
                         {x, y + size, thickness},
                         {x, y + size / 2, thickness},
                         {x, y, thickness}});
  result->setSelfLoop(true);
  return result;
}

// An open path through `corners` with straight chunks.
TStroke* path(const std::vector<TPointD>& corners, double thickness) {
  std::vector<TThickPoint> points;
  for (size_t index = 0; index + 1 < corners.size(); ++index) {
    points.emplace_back(corners[index].x, corners[index].y, thickness);
    points.emplace_back((corners[index].x + corners[index + 1].x) / 2,
                        (corners[index].y + corners[index + 1].y) / 2,
                        thickness);
  }
  points.emplace_back(corners.back().x, corners.back().y, thickness);
  return stroke(points);
}

void install(Context& context, Fixture& fixture, const TVectorImageP& image) {
  TPalette* palette = fixture.level->getPalette();
  image->setPalette(palette);
  fixture.level->setFrame(
      TFrameId(1), canonicalVector(context, image, palette, TFrameId(1)).image);
}

// A ring (outer loop, inner loop) whose hole holds an island, one ghost
// group, the ring painted with style 1.
TVectorImageP ringDrawing() {
  TVectorImageP image = new TVectorImage();
  image->addStroke(square(0, 0, 100, 1));
  image->addStroke(square(20, 20, 60, 1));
  image->addStroke(square(40, 40, 20, 1));
  image->findRegions();
  require(image->fill(TPointD(10, 10), 1) >= 0, "Ring fixture has no ring");
  return image;
}

// Two overlapping squares, each in a group of its own.
TVectorImageP overlapDrawing() {
  TVectorImageP image = new TVectorImage();
  image->addStroke(square(0, 0, 100, 1));
  image->addStroke(square(50, 50, 100, 1));
  image->group(0, 1);
  image->group(1, 1);
  image->findRegions();
  return image;
}

// A square whose first and last points are 3 units apart on one side.
TVectorImageP openContourDrawing() {
  TVectorImageP image = new TVectorImage();
  image->addStroke(
      path({{40, 0}, {100, 0}, {100, 100}, {0, 100}, {0, 0}, {37, 0}}, 1.0));
  image->findRegions();
  return image;
}

// A style on the first palette page: a write refuses a style that sits on no
// page, as a removed one does (M46).
int onFirstPage(Fixture& fixture, int style) {
  fixture.level->getPalette()->getPage(0)->addStyle(style);
  return style;
}

int addSolid(Fixture& fixture, int red) {
  return onFirstPage(
      fixture, fixture.level->getPalette()->addStyle(TPixel32(red, 20, 30)));
}

// A style of the native kind: stroke-only or region-only.
int addKind(Fixture& fixture, bool region) {
  std::vector<int> tags;
  TColorStyle::getAllTags(tags);
  for (int tag : tags) {
    std::unique_ptr<TColorStyle> style(TColorStyle::create(tag));
    if (!style || style->isRegionStyle() == style->isStrokeStyle() ||
        style->isRegionStyle() != region)
      continue;
    return onFirstPage(fixture,
                       fixture.level->getPalette()->addStyle(style.release()));
  }
  throw std::runtime_error("No native style of the wanted kind");
}

QJsonObject call(Context& context, const char* tool,
                 const QJsonObject& params) {
  return executeDrawing(context, tool, params).toObject();
}

QJsonObject withFields(const QJsonObject& base, const QJsonObject& fields) {
  QJsonObject result = base;
  for (auto it = fields.begin(); it != fields.end(); ++it)
    result.insert(it.key(), it.value());
  return result;
}

QJsonObject regions(Context& context, const Fixture& fixture,
                    const QJsonObject& query) {
  return call(
      context, "vector.regions",
      withFields(fixture.target,
                 withFields(query, {{"expected_revision",
                                     fixture.document->revisionText()}})));
}

QJsonObject fillParams(const Fixture& fixture, int style,
                       const QJsonObject& fields) {
  return withFields(fixture.target,
                    withFields(fields, {{"coordinate_space", "drawing_native"},
                                        {"sharing", "all_exposures"},
                                        {"style_id", style}}));
}

QJsonObject policy(const char* kind, bool emptyOnly = false,
                   const char* onBoundary = "region",
                   const char* onOverlap = "topmost", int gap = 115) {
  return {{"kind", kind},
          {"empty_only", emptyOnly},
          {"include_nested", true},
          {"on_boundary", onBoundary},
          {"on_overlap", onOverlap},
          {"gap_tolerance_centi", gap}};
}

QJsonObject pointTarget(double x, double y) {
  return {{"point", QJsonObject{{"x", x}, {"y", y}}}};
}

QJsonObject handleTarget(const QString& id) { return {{"region_id", id}}; }

QJsonObject polygonTarget(const QJsonArray& polygon) {
  return {{"area", QJsonObject{{"polygon", polygon}}}};
}

QJsonObject rectTarget(double x0, double y0, double x1, double y1) {
  return {{"area",
           QJsonObject{
               {"rect",
                QJsonObject{{"x0", x0}, {"y0", y0}, {"x1", x1}, {"y1", y1}}}}}};
}

QJsonObject fillTargets(const Fixture& fixture, int style,
                        const QJsonArray& targets, const QJsonObject& rules) {
  return fillParams(fixture, style, withFields(rules, {{"targets", targets}}));
}

Error refusal(Context& context, const char* tool, const QJsonObject& params) {
  context.resetMutationStarted();
  try {
    executeDrawing(context, tool, params);
  } catch (const Error& error) {
    require(!context.mutationStarted(),
            "A refused fill crossed the publication boundary");
    return error;
  }
  throw std::runtime_error("A call that must be refused succeeded");
}

// Region key to style: independent of the order regions are listed in.
std::map<QString, int> styleMap(const TVectorImageP& image) {
  std::map<QString, int> result;
  for (const auto& row : drawingRegions(*image).rows)
    result[row.parentKey + "/" + row.key] = row.style;
  return result;
}

std::vector<int> strokeStyles(const TVectorImageP& image) {
  std::vector<int> result;
  for (UINT index = 0; index < image->getStrokeCount(); ++index)
    result.push_back(image->getStroke(index)->getStyle());
  return result;
}

// What the native editor's call does to a copy of the drawing.
TVectorImageP replay(const TVectorImageP& image) {
  TVectorImageP copy = image->clone();
  copy->findRegions();
  return copy;
}

int regionRows(const QJsonObject& result) {
  return result.value("regions").toArray().size();
}

// ---- Reading regions -------------------------------------------------------

void readsNestedRegions(Context& context) {
  auto fixture = vectorLevel(context, "Read");
  install(context, fixture, ringDrawing());
  const auto all  = regions(context, fixture, {{"query", "all"}});
  const int total = all.value("region_count").toInt();
  require(total >= 3 && regionRows(all) == total &&
              all.value("next_offset").isNull() &&
              all.value("built_on").toString() == "detached_clone",
          "The ring is not read as nested regions");
  const auto rows = all.value("regions").toArray();
  std::map<QString, int> depthOf;
  for (const auto& value : rows) {
    const auto row                             = value.toObject();
    depthOf[row.value("region_id").toString()] = row.value("depth").toInt();
  }
  for (const auto& value : rows) {
    const auto row = value.toObject();
    if (row.value("depth").toInt() == 0) {
      require(row.value("parent_region_id").isNull(),
              "A top-level region has a parent");
      continue;
    }
    require(depthOf.at(row.value("parent_region_id").toString()) ==
                row.value("depth").toInt() - 1,
            "A nested region's parent is not one level up");
  }
  require(all.value("topology_digest").toString() ==
              drawingRegions(*fixture.image()).topologyDigest,
          "vector.regions reports another topology digest");
  const auto painted =
      regions(context, fixture, {{"query", "style"}, {"style_id", 1}});
  const auto empty = regions(context, fixture, {{"query", "unfilled"}});
  require(regionRows(painted) == 1 && regionRows(empty) == total - 1,
          "The style and unfilled queries do not split the regions");
  QJsonArray collected;
  for (int offset = 0;;) {
    const auto page = regions(
        context, fixture, {{"query", "all"}, {"offset", offset}, {"limit", 1}});
    for (const auto& row : page.value("regions").toArray())
      collected.append(row);
    if (page.value("next_offset").isNull()) break;
    offset = page.value("next_offset").toInt();
  }
  require(collected.size() == total, "Paging skipped or repeated a region");
  const Error mixed = refusal(
      context, "vector.regions",
      withFields(fixture.target,
                 {{"expected_revision", fixture.document->revisionText()},
                  {"query", "point"}}));
  require(mixed.code == "invalid_params" &&
              mixed.details.value("reason").toString() == "query_fields",
          "A point query without a point was not refused");
  const Error stale =
      refusal(context, "vector.regions",
              withFields(fixture.target,
                         {{"expected_revision", "0-stale"}, {"query", "all"}}));
  require(stale.code == "stale_revision", "A stale revision read succeeded");
  context.removeDocument(fixture.document->id);
}

void resolvesPoints(Context& context) {
  auto fixture = vectorLevel(context, "Points");
  install(context, fixture, ringDrawing());
  const auto ring = regions(context, fixture,
                            {{"query", "point"},
                             {"point", QJsonObject{{"x", 10}, {"y", 10}}}})
                        .value("point")
                        .toObject();
  require(ring.value("outcome").toString() == "region" &&
              ring.value("containing_innermost_first").toArray().size() == 1,
          "The ring point is not one region");
  const auto island = regions(context, fixture,
                              {{"query", "point"},
                               {"point", QJsonObject{{"x", 50}, {"y", 50}}}})
                          .value("point")
                          .toObject();
  require(island.value("containing_innermost_first").toArray().size() >= 2 &&
              island.value("outcome").toString() == "region",
          "The island point does not list its enclosing regions");
  const auto outside = regions(context, fixture,
                               {{"query", "point"},
                                {"point", QJsonObject{{"x", 500}, {"y", 500}}}})
                           .value("point")
                           .toObject();
  require(outside.value("outcome").toString() == "outside_all_regions" &&
              outside.value("required_gap_tolerance_centi").isNull() &&
              outside.value("target_region_id").isNull(),
          "A point in no region is not outside_all_regions");
  const auto edge = regions(context, fixture,
                            {{"query", "point"},
                             {"point", QJsonObject{{"x", 50}, {"y", 0.5}}}})
                        .value("point")
                        .toObject();
  require(edge.value("outcome").toString() == "on_boundary" &&
              edge.value("on_boundary_stroke_indices").toArray().size() == 1,
          "A point inside a stroke's outline is not on_boundary");
  context.removeDocument(fixture.document->id);
}

void reportsOverlappingGroups(Context& context) {
  auto fixture = vectorLevel(context, "Overlap");
  install(context, fixture, overlapDrawing());
  const auto both = regions(context, fixture,
                            {{"query", "point"},
                             {"point", QJsonObject{{"x", 75}, {"y", 75}}}})
                        .value("point")
                        .toObject();
  require(both.value("outcome").toString() == "overlapping_groups" &&
              both.value("overlapping_groups").toArray().size() == 2,
          "A point in two groups is not overlapping_groups");
  context.removeDocument(fixture.document->id);
}

// ---- Fills equal the editor's
// ------------------------------------------------

void pointFillEqualsNative(Context& context) {
  auto fixture = vectorLevel(context, "Point");
  install(context, fixture, ringDrawing());
  const int style     = addSolid(fixture, 200);
  const auto expected = replay(fixture.image());
  require(expected->fill(TPointD(50, 50), style) >= 0, "Native fill failed");
  const auto done = call(context, "vector.fill",
                         fillParams(fixture, style, {{"x", 50}, {"y", 50}}));
  require(done.value("changed").toBool() &&
              done.value("previous_style_id").toInt() == 0 &&
              done.value("plan")
                  .toObject()
                  .value("unrequested")
                  .toArray()
                  .isEmpty(),
          "The single-point fill reported the wrong result");
  require(styleMap(fixture.image()) == styleMap(expected),
          "The single-point fill differs from the native fill");
  const auto again = call(context, "vector.fill",
                          fillParams(fixture, style, {{"x", 50}, {"y", 50}}));
  require(!again.value("changed").toBool(),
          "A fill with the same style changed");
  const Error none =
      refusal(context, "vector.fill",
              fillParams(fixture, style, {{"x", 500}, {"y", 500}}));
  require(none.code == "not_found",
          "A point in no region did not fail as not_found");
  context.removeDocument(fixture.document->id);
}

void areaFillEqualsNative(Context& context) {
  auto fixture = vectorLevel(context, "Area");
  install(context, fixture, ringDrawing());
  const int style     = addSolid(fixture, 90);
  const auto expected = replay(fixture.image());
  require(expected->selectFill(TRectD(15, 15, 85, 85), nullptr, style, false,
                               true, false),
          "Native area fill hit nothing");
  call(context, "vector.fill",
       fillTargets(fixture, style, {rectTarget(15, 15, 85, 85)},
                   policy("areas")));
  require(styleMap(fixture.image()) == styleMap(expected),
          "A rectangle fill differs from the native selectFill");
  call(
      context, "vector.fill",
      fillTargets(fixture, 0, {rectTarget(-5, -5, 105, 105)}, policy("areas")));
  require(strokeStyles(fixture.image()) == std::vector<int>({1, 1, 1}),
          "Paint removal touched strokes");
  for (const auto& entry : styleMap(fixture.image()))
    require(entry.second == 0, "Paint removal left paint");
  context.removeDocument(fixture.document->id);
}

void nestedPolicyKeepsHoles(Context& context) {
  auto fixture = vectorLevel(context, "Nested");
  install(context, fixture, ringDrawing());
  const int style   = addSolid(fixture, 120);
  const auto before = styleMap(fixture.image());
  const auto result = call(
      context, "vector.fill",
      fillTargets(fixture, style, {rectTarget(15, 15, 85, 85)},
                  withFields(policy("areas"), {{"include_nested", false}})));
  const auto filled = result.value("filled").toArray().at(0).toObject();
  require(filled.value("regions_total").toInt() == 1,
          "Without include_nested an area fills a hole and what is in it");
  int changed    = 0;
  const auto now = styleMap(fixture.image());
  for (const auto& entry : now)
    changed += before.at(entry.first) != entry.second;
  require(changed == 1,
          "Without include_nested more than the outermost region changed");
  context.removeDocument(fixture.document->id);
}

TVectorImageP twoSquaresDrawing() {
  TVectorImageP image = new TVectorImage();
  image->addStroke(square(0, 0, 40, 1));
  image->addStroke(square(60, 0, 40, 1));
  image->findRegions();
  return image;
}

QJsonArray polygonJson(const std::vector<TPointD>& polygon) {
  QJsonArray result;
  for (const TPointD& point : polygon)
    result.append(QJsonObject{{"x", point.x}, {"y", point.y}});
  return result;
}

// The closed stroke the native freehand area fill takes for a polygon.
std::unique_ptr<TStroke> lassoOf(const std::vector<TPointD>& around) {
  std::vector<TThickPoint> points;
  for (size_t index = 0; index < around.size(); ++index) {
    const TPointD& a = around[index];
    const TPointD& b = around[(index + 1) % around.size()];
    points.emplace_back(a.x, a.y, 0);
    points.emplace_back((a.x + b.x) / 2, (a.y + b.y) / 2, 0);
  }
  points.emplace_back(around[0].x, around[0].y, 0);
  auto lasso = std::make_unique<TStroke>(points);
  lasso->setSelfLoop(true);
  return lasso;
}

// The native freehand area fill (selectFill with a stroke) fills the regions
// the lasso holds, nested ones too; the worker fills the same ones.
void polygonFillEqualsNative(Context& context) {
  auto fixture = vectorLevel(context, "Polygon");
  install(context, fixture, twoSquaresDrawing());
  const int style = addSolid(fixture, 60);
  const std::vector<TPointD> around{{-10, -10}, {50, -10}, {50, 50}, {-10, 50}};
  const auto lasso    = lassoOf(around);
  const auto expected = replay(fixture.image());
  require(expected->selectFill(TRectD(), lasso.get(), style, false, true,
                               false),
          "Native polygon fill hit nothing");
  call(context, "vector.fill",
       fillTargets(fixture, style, {polygonTarget(polygonJson(around))},
                   policy("areas")));
  require(styleMap(fixture.image()) == styleMap(expected),
          "A polygon fill differs from the native freehand area fill");
  const Error flat = refusal(
      context, "vector.fill",
      fillTargets(fixture, style,
                  {polygonTarget(QJsonArray{QJsonObject{{"x", 0}, {"y", 0}},
                                            QJsonObject{{"x", 5}, {"y", 5}},
                                            QJsonObject{{"x", 9}, {"y", 9}}})},
                  policy("areas")));
  require(flat.code == "invalid_params" &&
              flat.details.value("reason").toString() == "polygon",
          "A flat polygon was not refused");
  context.removeDocument(fixture.document->id);
}

// A polygon that cuts the corner off a square but holds the middle of its
// first edge (the opposite corner) does not hold the square: the worker and
// the native lasso fill leave it unpainted (BUGS.md M39).
void polygonCuttingARegionHoldsNothing(Context& context) {
  auto fixture        = vectorLevel(context, "Polygon cut");
  TVectorImageP image = new TVectorImage();
  image->addStroke(square(0, 0, 100, 1));
  image->findRegions();
  install(context, fixture, image);
  const int style = addSolid(fixture, 64);
  const std::vector<TPointD> cut{
      {60, -10}, {110, -10}, {110, 110}, {-10, 110}, {-10, 60}};
  const auto lasso    = lassoOf(cut);
  const auto expected = replay(fixture.image());
  require(!expected->selectFill(TRectD(), lasso.get(), style, false, true,
                                false),
          "The native lasso fill painted a region the lasso cuts through");
  const auto before = styleMap(fixture.image());
  const auto result = call(
      context, "vector.fill",
      fillTargets(fixture, style, {polygonTarget(polygonJson(cut))},
                  policy("areas")));
  require(result.value("filled")
                  .toArray()
                  .at(0)
                  .toObject()
                  .value("regions_total")
                  .toInt() == 0,
          "A polygon that cuts through a region was said to hold it");
  require(!result.value("changed").toBool() &&
              styleMap(fixture.image()) == before,
          "A polygon that cuts through a region painted it");
  context.removeDocument(fixture.document->id);
}

// A polygon that cuts a diagonal stroke at both ends but holds its middle
// does not hold the stroke: neither the worker nor the native lasso fill of
// lines recolours it, and a polygon around it does (W8-42).
void polygonCuttingAStrokeHoldsNothing(Context& context) {
  auto fixture        = vectorLevel(context, "Polygon cut stroke");
  TVectorImageP image = new TVectorImage();
  image->addStroke(path({{-25, -25}, {125, 125}}, 1.0));
  install(context, fixture, image);
  const int style = addSolid(fixture, 65);
  const std::vector<TPointD> cut{{50, -30}, {130, 50}, {50, 130}, {-30, 50}};
  const auto lasso    = lassoOf(cut);
  const auto expected = replay(fixture.image());
  require(
      !expected->selectFill(TRectD(), lasso.get(), style, false, false, true),
      "The native lasso fill recoloured a stroke the lasso cuts through");
  const auto before = strokeStyles(fixture.image());
  const auto result =
      call(context, "vector.fill",
           fillTargets(fixture, style, {polygonTarget(polygonJson(cut))},
                       policy("lines")));
  require(result.value("filled")
                  .toArray()
                  .at(0)
                  .toObject()
                  .value("strokes_total")
                  .toInt() == 0,
          "A polygon that cuts through a stroke was said to hold it");
  require(!result.value("changed").toBool() &&
              strokeStyles(fixture.image()) == before,
          "A polygon that cuts through a stroke recoloured it");
  const std::vector<TPointD> around{
      {50, -150}, {250, 50}, {50, 250}, {-150, 50}};
  const auto held =
      call(context, "vector.fill",
           fillTargets(fixture, style, {polygonTarget(polygonJson(around))},
                       policy("lines")));
  const auto lassoAround = lassoOf(around);
  require(expected->selectFill(TRectD(), lassoAround.get(), style, false, false,
                               true),
          "The native lasso fill missed a stroke it holds");
  require(held.value("changed").toBool() &&
              strokeStyles(fixture.image()) == strokeStyles(expected),
          "A polygon around a stroke differs from the native lasso fill");
  context.removeDocument(fixture.document->id);
}

// The worker applies the rectangle rule to a polygon (P-VW-5): regions inside
// the polygon, nested ones with include_nested. The native polygon fill
// reaches nested regions too, as the rectangle fill does (BUGS.md M38).
void polygonHonoursNestedPolicy(Context& context) {
  auto fixture = vectorLevel(context, "Polygon nested");
  install(context, fixture, ringDrawing());
  const int style    = addSolid(fixture, 61);
  const auto diamond = polygonJson({{10, 10}, {90, 10}, {90, 90}, {10, 90}});
  const auto outer   = call(
      context, "vector.fill",
      fillTargets(fixture, style, {polygonTarget(diamond)},
                  withFields(policy("areas"), {{"include_nested", false}})));
  require(
      outer.value("filled")
              .toArray()
              .at(0)
              .toObject()
              .value("regions_total")
              .toInt() == 1,
      "Without include_nested a polygon fills what is nested in its regions");
  const int other = addSolid(fixture, 62);
  const auto all  = call(
      context, "vector.fill",
      fillTargets(fixture, other, {polygonTarget(diamond)}, policy("areas")));
  require(all.value("filled")
                  .toArray()
                  .at(0)
                  .toObject()
                  .value("regions_total")
                  .toInt() == 2,
          "With include_nested a polygon does not fill the island too");
  context.removeDocument(fixture.document->id);
}

void lineFillEqualsNative(Context& context) {
  auto fixture = vectorLevel(context, "Lines");
  install(context, fixture, ringDrawing());
  const int style     = addSolid(fixture, 33);
  const auto expected = replay(fixture.image());
  require(expected->fillStrokes(TPointD(50, 0.4), style) == 1,
          "Native stroke fill failed");
  const auto regionsBefore = styleMap(fixture.image());
  call(context, "vector.fill",
       fillTargets(fixture, style, {pointTarget(50, 0.4)}, policy("lines")));
  require(strokeStyles(fixture.image()) == strokeStyles(expected),
          "A line fill differs from the native fillStrokes");
  require(styleMap(fixture.image()) == regionsBefore,
          "A line fill changed paint");
  const auto both = call(context, "vector.fill",
                         fillTargets(fixture, style, {pointTarget(10, 10)},
                                     policy("lines_and_areas")));
  require(both.value("filled")
                  .toArray()
                  .at(0)
                  .toObject()
                  .value("regions_total")
                  .toInt() == 1,
          "A point away from strokes did not fill its region");
  const auto expectedLines = replay(fixture.image());
  expectedLines->selectFill(TRectD(-5, -5, 105, 105), nullptr, style, false,
                            false, true);
  call(context, "vector.fill",
       fillTargets(fixture, style, {rectTarget(-5, -5, 105, 105)},
                   policy("lines")));
  require(strokeStyles(fixture.image()) == strokeStyles(expectedLines),
          "An area line fill differs from the native selectFill");
  context.removeDocument(fixture.document->id);
}

void emptyOnlySkipsPaint(Context& context) {
  auto fixture = vectorLevel(context, "Empty");
  install(context, fixture, ringDrawing());
  const int style = addSolid(fixture, 77);
  const auto result =
      call(context, "vector.fill",
           fillTargets(fixture, style, {rectTarget(-5, -5, 105, 105)},
                       policy("areas", true)));
  const auto filled = result.value("filled").toArray().at(0).toObject();
  require(filled.value("skipped_not_empty").toInt() == 1 &&
              result.value("skipped_not_empty").toInt() == 1,
          "Empty-only did not skip the painted ring");
  for (const auto& entry : styleMap(fixture.image()))
    require(entry.second == style || entry.second == 1,
            "Empty-only changed painted regions");
  context.removeDocument(fixture.document->id);
}

void overlapPolicies(Context& context) {
  auto fixture = vectorLevel(context, "Overlap policies");
  install(context, fixture, overlapDrawing());
  const int style = addSolid(fixture, 140);
  const QJsonArray target{pointTarget(75, 75)};
  const auto before = fixture.digest();
  const Error refused =
      refusal(context, "vector.fill",
              fillTargets(fixture, style, target,
                          policy("areas", false, "region", "refuse")));
  require(
      refused.code == "unsupported_target" &&
          refused.details.value("reason").toString() == "overlapping_groups" &&
          refused.details.value("target_index").toInt() == 0 &&
          refused.details.value("point")
                  .toObject()
                  .value("outcome")
                  .toString() == "overlapping_groups" &&
          fixture.digest() == before,
      "An ambiguous overlap was not refused whole");
  const auto expected = replay(fixture.image());
  require(expected->fill(TPointD(75, 75), style) >= 0,
          "Native overlap fill failed");
  // Paint in the upper group hides the lower group's stroke: the plan lists
  // it as the fill's own consequence and the call needs no acceptance.
  const auto done = call(context, "vector.fill",
                         fillTargets(fixture, style, target, policy("areas")));
  require(
      done.value("plan").toObject().value("covered_by_fill").toArray().size() ==
              1 &&
          done.value("plan")
              .toObject()
              .value("unrequested")
              .toArray()
              .isEmpty(),
      "Covering another group's stroke was not listed as the fill's own");
  require(styleMap(fixture.image()) == styleMap(expected),
          "topmost does not fill what the native fill fills");
  context.removeDocument(fixture.document->id);
}

void boundaryPolicies(Context& context) {
  auto fixture = vectorLevel(context, "Boundary");
  install(context, fixture, ringDrawing());
  const int style   = addSolid(fixture, 150);
  const auto before = fixture.digest();
  const Error refused =
      refusal(context, "vector.fill",
              fillTargets(fixture, style, {pointTarget(50, 0.5)},
                          policy("areas", false, "refuse")));
  require(refused.code == "unsupported_target" &&
              refused.details.value("reason").toString() == "on_boundary" &&
              fixture.digest() == before,
          "A point on an outline was not refused");
  call(context, "vector.fill",
       fillTargets(fixture, style, {pointTarget(50, 0.5)}, policy("areas")));
  require(fixture.digest() != before, "on_boundary region did not fill");
  context.removeDocument(fixture.document->id);
}

// ---- Refusals leave the drawing alone ---------------------------------------

void staleHandleRefusesBatch(Context& context) {
  auto fixture = vectorLevel(context, "Handles");
  install(context, fixture, ringDrawing());
  const int style      = addSolid(fixture, 180);
  const auto all       = regions(context, fixture, {{"query", "unfilled"}});
  const QString handle = all.value("regions")
                             .toArray()
                             .at(0)
                             .toObject()
                             .value("region_id")
                             .toString();
  const auto done      = call(
      context, "vector.fill",
      fillTargets(fixture, style, {handleTarget(handle)}, policy("areas")));
  require(done.value("changed").toBool() &&
              done.value("filled").toArray().at(0).toObject().value("target") ==
                  "region_id",
          "A region handle did not fill its region");
  call(context, "vector.fill",
       fillTargets(fixture, 0, {handleTarget(handle)}, policy("areas")));
  auto edit = withFields(
      fixture.target,
      {{"coordinate_space", "drawing_native"}, {"sharing", "all_exposures"}});
  edit.insert(
      "edits",
      QJsonArray{QJsonObject{
          {"action", "add"},
          {"style_id", 1},
          {"points",
           QJsonArray{QJsonObject{{"x", 10}, {"y", 50}, {"thickness", 1}},
                      QJsonObject{{"x", 50}, {"y", 50}, {"thickness", 1}},
                      QJsonObject{{"x", 90}, {"y", 50}, {"thickness", 1}}}}}});
  const auto plan =
      call(context, "vector.edit", withFields(edit, {{"dry_run", true}}));
  QJsonObject accept{{"plan_digest", plan.value("plan_digest")}};
  const auto unrequested =
      plan.value("plan").toObject().value("unrequested").toArray();
  if (!unrequested.isEmpty()) accept.insert("accept_losses", unrequested);
  call(context, "vector.edit", withFields(edit, accept));
  const auto before = fixture.digest();
  const Error stale = refusal(
      context, "vector.fill",
      fillTargets(fixture, style, {pointTarget(10, 10), handleTarget(handle)},
                  policy("areas")));
  require(stale.code == "stale_handle" &&
              stale.details.value("reason").toString() == "boundary_changed" &&
              stale.details.value("target_index").toInt() == 1 &&
              fixture.digest() == before,
          "A handle outlived its boundary or the batch was partly applied");
  const Error unknown =
      refusal(context, "vector.fill",
              fillTargets(fixture, style, {handleTarget("region_unknown")},
                          policy("areas")));
  require(unknown.code == "invalid_handle",
          "An unknown handle was not invalid_handle");
  context.removeDocument(fixture.document->id);
}

void lockedAndMismatchedCallsChangeNothing(Context& context) {
  auto fixture = vectorLevel(context, "Refusals");
  install(context, fixture, ringDrawing());
  const int style   = addSolid(fixture, 20);
  const auto before = fixture.digest();
  const QJsonArray target{pointTarget(50, 50)};
  fixture.level->setIsReadOnly(true);
  const Error locked =
      refusal(context, "vector.fill",
              fillTargets(fixture, style, target, policy("areas")));
  require(locked.code == "locked" && fixture.digest() == before,
          "A read-only level was written");
  fixture.level->setIsReadOnly(false);
  const Error gap = refusal(
      context, "vector.fill",
      fillTargets(fixture, style, target,
                  withFields(policy("areas"), {{"gap_tolerance_centi", 200}})));
  require(gap.code == "stale_target" &&
              gap.details.value("reason").toString() == "gap_tolerance" &&
              gap.details.value("gap_tolerance_centi").toInt() == 115,
          "A fill under another gap tolerance was not refused");
  const int strokeOnly = addKind(fixture, false);
  const int regionOnly = addKind(fixture, true);
  const Error notRegion =
      refusal(context, "vector.fill",
              fillTargets(fixture, strokeOnly, target, policy("areas")));
  require(
      notRegion.code == "unsupported_style" &&
          notRegion.details.value("reason").toString() == "not_region_style" &&
          notRegion.details.contains("native_tag"),
      "A stroke style filled a region");
  const Error notStroke =
      refusal(context, "vector.fill",
              fillTargets(fixture, regionOnly, {pointTarget(50, 0.4)},
                          policy("lines")));
  require(
      notStroke.code == "unsupported_style" &&
          notStroke.details.value("reason").toString() == "not_stroke_style",
      "A region style filled a stroke");
  const Error removal = refusal(
      context, "vector.fill", fillTargets(fixture, 0, target, policy("lines")));
  require(removal.code == "unsupported_style",
          "Style 0 was admitted for strokes");
  const Error bad = refusal(
      context, "vector.fill",
      fillTargets(fixture, style, {pointTarget(50, 50), pointTarget(500, 500)},
                  policy("areas")));
  require(bad.code == "not_found" &&
              bad.details.value("target_index").toInt() == 1 &&
              fixture.digest() == before,
          "A batch with a point in no region was partly applied");
  const Error missing = refusal(
      context, "vector.fill",
      fillParams(fixture, style, {{"targets", target}, {"kind", "areas"}}));
  require(missing.code == "invalid_params",
          "A batch without its policy was admitted");
  context.removeDocument(fixture.document->id);
}

// ---- Gap closure
// -------------------------------------------------------------

void gapClosureIsNeverGuessed(Context& context) {
  auto fixture = vectorLevel(context, "Gap");
  install(context, fixture, openContourDrawing());
  const int style = addSolid(fixture, 240);
  const QJsonObject inside{{"x", 50}, {"y", 50}};
  const auto open =
      regions(context, fixture, {{"query", "point"}, {"point", inside}})
          .value("point")
          .toObject();
  const int required = open.value("required_gap_tolerance_centi").toInt();
  require(open.value("outcome").toString() == "open_contour" && required > 115,
          "An open contour does not report the tolerance that closes it");
  // The native rule d^2 <= t * (r0 + r1)^2 with d = 3 and r0 + r1 = 2.
  require(required == 225, "The required tolerance is not the native rule's");
  const Error refused = refusal(
      context, "vector.fill",
      fillTargets(fixture, style, {pointTarget(50, 50)}, policy("areas")));
  require(refused.code == "not_found" &&
              refused.details.value("reason").toString() == "open_contour" &&
              refused.details.value("required_gap_tolerance_centi").toInt() ==
                  required,
          "A fill in an open contour was not refused with the tolerance");
  const QJsonObject setBase =
      withFields(fixture.target, {{"sharing", "all_exposures"}});
  const auto below =
      call(context, "vector.gap_tolerance.set",
           withFields(setBase, {{"gap_tolerance_centi", required - 1}}));
  require(below.value("gap_tolerance_centi").toInt() == required - 1 &&
              regions(context, fixture, {{"query", "point"}, {"point", inside}})
                      .value("point")
                      .toObject()
                      .value("outcome")
                      .toString() == "open_contour",
          "One hundredth below the required tolerance closed the gap");
  call(context, "vector.gap_tolerance.set",
       withFields(setBase, {{"gap_tolerance_centi", required}}));
  const auto closed =
      regions(context, fixture, {{"query", "point"}, {"point", inside}});
  require(closed.value("point").toObject().value("outcome").toString() ==
                  "region" &&
              closed.value("gap_tolerance_centi").toInt() == required &&
              closed.value("regions")
                  .toArray()
                  .at(0)
                  .toObject()
                  .value("gap_closed")
                  .toBool(),
          "The required tolerance did not close the gap");
  const auto filled = call(
      context, "vector.fill",
      fillTargets(
          fixture, style, {pointTarget(50, 50)},
          withFields(policy("areas"), {{"gap_tolerance_centi", required}})));
  require(filled.value("changed").toBool(),
          "A fill inside the closed contour failed");
  const TVectorImageP now = fixture.image();
  require(std::lround(now->getAutocloseTolerance() * 100) == required,
          "The stored tolerance is not the hundredth that was set");
  context.removeDocument(fixture.document->id);
}

void gapToleranceMatchesTheEditorSequence(Context& context) {
  auto fixture = vectorLevel(context, "Gap sequence");
  install(context, fixture, openContourDrawing());
  const auto expected = replay(fixture.image());
  expected->setAutocloseTolerance(3.0);
  std::vector<int> all(expected->getStrokeCount());
  for (size_t index = 0; index < all.size(); ++index) all[index] = int(index);
  expected->notifyChangedStrokes(all, std::vector<TStroke*>(), false);
  expected->findRegions();
  const QJsonObject params =
      withFields(fixture.target,
                 {{"sharing", "all_exposures"}, {"gap_tolerance_centi", 300}});
  const auto digest = fixture.digest();
  const auto dry    = call(context, "vector.gap_tolerance.set",
                           withFields(params, {{"dry_run", true}}));
  require(!dry.value("changed").toBool() && dry.value("dry_run").toBool() &&
              dry.value("plan")
                      .toObject()
                      .value("regions")
                      .toObject()
                      .value("created")
                      .toArray()
                      .size() == 1 &&
              fixture.digest() == digest,
          "The dry run changed the drawing or missed the created region");
  const auto done = call(context, "vector.gap_tolerance.set", params);
  require(done.value("changed").toBool() &&
              done.value("gap_tolerance_centi_before").toInt() == 115 &&
              done.value("plan_digest") == dry.value("plan_digest"),
          "The tolerance change did not return the previewed plan");
  require(styleMap(fixture.image()) == styleMap(expected),
          "The tolerance change differs from the editor's Maximum Gap change");
  const auto same = call(context, "vector.gap_tolerance.set", params);
  require(!same.value("changed").toBool(),
          "An equal tolerance changed the drawing");
  context.removeDocument(fixture.document->id);
}

void losingPaintNeedsAnAcceptedPlan(Context& context) {
  auto fixture = vectorLevel(context, "Gap loss");
  install(context, fixture, openContourDrawing());
  const int style = addSolid(fixture, 10);
  const QJsonObject base =
      withFields(fixture.target, {{"sharing", "all_exposures"}});
  call(context, "vector.gap_tolerance.set",
       withFields(base, {{"gap_tolerance_centi", 300}}));
  call(
      context, "vector.fill",
      fillTargets(fixture, style, {pointTarget(50, 50)},
                  withFields(policy("areas"), {{"gap_tolerance_centi", 300}})));
  const auto before       = fixture.digest();
  const QJsonObject lower = withFields(base, {{"gap_tolerance_centi", 115}});
  const Error refused     = refusal(context, "vector.gap_tolerance.set", lower);
  require(refused.code == "losses_not_accepted" &&
              refused.details.value("missing").toArray().contains(
                  "painted_region_lost") &&
              fixture.digest() == before,
          "Opening a painted region was not refused with its plan");
  const auto dry  = call(context, "vector.gap_tolerance.set",
                         withFields(lower, {{"dry_run", true}}));
  const auto done = call(
      context, "vector.gap_tolerance.set",
      withFields(lower, {{"plan_digest", dry.value("plan_digest")},
                         {"accept_losses",
                          dry.value("plan").toObject().value("unrequested")}}));
  require(done.value("changed").toBool() &&
              done.value("gap_tolerance_centi").toInt() == 115,
          "An accepted plan was not applied");
  context.removeDocument(fixture.document->id);
}

// Three squares in one group, the last two in a group nested in it (M56): a
// point inside a nested square fills that square's region, not the outer one.
void nestedGroupFill(Context& context) {
  auto fixture          = vectorLevel(context, "Nested groups");
  TVectorImageP drawing = new TVectorImage();
  drawing->addStroke(square(0, 0, 12, 0.25));
  drawing->addStroke(square(2, 5, 3, 0.25));
  drawing->addStroke(square(7, 5, 3, 0.25));
  drawing->group(1, 2);
  drawing->group(0, 3);
  drawing->findRegions();
  install(context, fixture, drawing);
  const int style = addSolid(fixture, 44);
  const QJsonArray target{pointTarget(3.5, 6.5)};
  const auto before = fixture.digest();
  const Error refused =
      refusal(context, "vector.fill",
              fillTargets(fixture, style, target,
                          policy("areas", false, "region", "refuse")));
  require(refused.code == "unsupported_target" &&
              refused.details.value("reason") == "overlapping_groups" &&
              fixture.digest() == before,
          "A point held by a nested group's region and the outer one was not "
          "refused as overlapping");
  const auto dry =
      call(context, "vector.fill",
           withFields(fillTargets(fixture, style, target, policy("areas")),
                      {{"dry_run", true}}));
  const auto rows = dry.value("plan")
                        .toObject()
                        .value("regions")
                        .toObject()
                        .value("restyled")
                        .toArray();
  const auto box  = rows.at(0).toObject().value("bbox").toObject();
  require(rows.size() == 1 &&
              box.value("x1").toDouble() - box.value("x0").toDouble() < 6,
          "The nested square's region was not the one restyled");
  call(context, "vector.fill",
       fillTargets(fixture, style, target, policy("areas")));
  int painted = 0;
  for (const auto& row : drawingRegions(*fixture.image()).rows)
    painted += row.style == style;
  require(painted == 1, "More than the nested square's region was painted");
  const auto legacy =
      call(context, "vector.fill",
           fillParams(fixture, style, {{"x", 8.5}, {"y", 6.5}}));
  const auto legacyBox = legacy.value("plan")
                             .toObject()
                             .value("regions")
                             .toObject()
                             .value("restyled")
                             .toArray()
                             .at(0)
                             .toObject()
                             .value("bbox")
                             .toObject();
  require(
      legacyBox.value("x1").toDouble() - legacyBox.value("x0").toDouble() < 6,
      "The single-point form filled the outer group's region");
  context.removeDocument(fixture.document->id);
}

void dryRunsChangeNothing(Context& context) {
  auto fixture = vectorLevel(context, "Dry");
  install(context, fixture, ringDrawing());
  const int style   = addSolid(fixture, 5);
  const auto before = fixture.digest();
  context.resetMutationStarted();
  const auto dry = call(
      context, "vector.fill",
      withFields(
          fillTargets(fixture, style, {pointTarget(10, 10)}, policy("areas")),
          {{"dry_run", true}}));
  require(!context.mutationStarted() && !dry.value("changed").toBool() &&
              dry.value("dry_run").toBool() && fixture.digest() == before &&
              dry.value("plan")
                      .toObject()
                      .value("regions")
                      .toObject()
                      .value("restyled")
                      .toArray()
                      .size() == 1,
          "A fill dry run changed the drawing or missed the restyled region");
  const auto done =
      call(context, "vector.fill",
           fillTargets(fixture, style, {pointTarget(10, 10)}, policy("areas")));
  require(
      done.value("plan_digest") == dry.value("plan_digest") &&
          done.value("plan")
              .toObject()
              .value("unrequested")
              .toArray()
              .isEmpty(),
      "A repainted region's plan was not the previewed one or was unrequested");
  context.removeDocument(fixture.document->id);
}

// Names the failing case and shows what a refusal carried.
void step(const char* name, void (*run)(Context&), Context& context) {
  try {
    run(context);
  } catch (const Error& error) {
    throw std::runtime_error(std::string(name) + ": " +
                             error.code.toStdString() + ": " +
                             error.message.toStdString() + " " +
                             QJsonDocument(error.details)
                                 .toJson(QJsonDocument::Compact)
                                 .toStdString());
  } catch (const std::exception& error) {
    throw std::runtime_error(std::string(name) + ": " + error.what());
  }
}

}  // namespace

void runAutomationVectorFillTests(Context& context) {
  step("readsNestedRegions", readsNestedRegions, context);
  step("resolvesPoints", resolvesPoints, context);
  step("reportsOverlappingGroups", reportsOverlappingGroups, context);
  step("pointFillEqualsNative", pointFillEqualsNative, context);
  step("areaFillEqualsNative", areaFillEqualsNative, context);
  step("nestedPolicyKeepsHoles", nestedPolicyKeepsHoles, context);
  step("polygonFillEqualsNative", polygonFillEqualsNative, context);
  step("polygonHonoursNestedPolicy", polygonHonoursNestedPolicy, context);
  step("polygonCuttingARegionHoldsNothing", polygonCuttingARegionHoldsNothing,
       context);
  step("polygonCuttingAStrokeHoldsNothing", polygonCuttingAStrokeHoldsNothing,
       context);
  step("lineFillEqualsNative", lineFillEqualsNative, context);
  step("emptyOnlySkipsPaint", emptyOnlySkipsPaint, context);
  step("overlapPolicies", overlapPolicies, context);
  step("boundaryPolicies", boundaryPolicies, context);
  step("staleHandleRefusesBatch", staleHandleRefusesBatch, context);
  step("lockedAndMismatchedCallsChangeNothing",
       lockedAndMismatchedCallsChangeNothing, context);
  step("gapClosureIsNeverGuessed", gapClosureIsNeverGuessed, context);
  step("gapToleranceMatchesTheEditorSequence",
       gapToleranceMatchesTheEditorSequence, context);
  step("losingPaintNeedsAnAcceptedPlan", losingPaintNeedsAnAcceptedPlan,
       context);
  step("dryRunsChangeNothing", dryRunsChangeNothing, context);
  step("nestedGroupFill", nestedGroupFill, context);
  std::cout << "automation-vector-fill-test: regions, fills, gap closure PASS"
            << std::endl;
}

}  // namespace GroundzeroAutomation
