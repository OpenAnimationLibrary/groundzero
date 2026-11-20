#include "automation_drawing.h"
#include "automation_drawing_digest.h"
#include "automation_vector_regions.h"

#include "tlevel_io.h"
#include "tpalette.h"
#include "tregion.h"
#include "tstroke.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>

#include <algorithm>
#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace GroundzeroAutomation {
namespace {

using VectorBase::canonicalVector;

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

// Probe measurements go to stderr only when asked for, so the domain run
// stays quiet.
void report(const char* probe, const QString& text) {
  if (qEnvironmentVariableIsSet("GROUNDZERO_VECTOR_PROBES"))
    std::cerr << "probe " << probe << ": " << text.toStdString() << '\n';
}

struct Fixture final {
  Document* document     = nullptr;
  TXshSimpleLevel* level = nullptr;
  QJsonObject target;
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

// A closed square of side `size` at (x, y), counterclockwise.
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

// Strokes off the PLI grid, a filled loop, an opacity envelope, butt caps,
// one group and a gap tolerance other than the native default.
TVectorImageP detailedDrawing(TPalette* palette) {
  TVectorImageP image = new TVectorImage();
  image->setPalette(palette);
  image->addStroke(square(0.1, 1.0 / 3, 40.07, 1.37));
  auto* line = stroke({{-30.123456789, -5, 2.5}, {0, 7.77, 0.9}, {30, -5, 3}});
  line->setOpacity(0.5);
  line->outlineOptions().m_capStyle       = TStroke::OutlineOptions::BUTT_CAP;
  line->outlineOptions().m_opacityProfile = {{0, 0.25}, {0.4, 1}, {1, 0.5}};
  image->addStroke(line);
  image->addStroke(stroke({{50, 50, 1}, {60, 55, 1}, {70, 50, 1}}));
  image->addStroke(stroke({{50, 60, 1}, {60, 65, 1}, {70, 60, 1}}));
  image->group(2, 2);
  image->setAutocloseTolerance(2.0);
  image->findRegions();
  require(image->fill(TPointD(20, 20), 1) >= 0, "Fixture loop has no region");
  return image;
}

bool samePoints(const TVectorImageP& a, const TVectorImageP& b) {
  if (a->getStrokeCount() != b->getStrokeCount()) return false;
  for (UINT index = 0; index < a->getStrokeCount(); ++index) {
    const TStroke& left  = *a->getStroke(index);
    const TStroke& right = *b->getStroke(index);
    if (left.getControlPointCount() != right.getControlPointCount())
      return false;
    for (int point = 0; point < left.getControlPointCount(); ++point)
      if (left.getControlPoint(point) != right.getControlPoint(point))
        return false;
  }
  return true;
}

int regionTotal(TRegion* region) {
  int total = 1;
  for (UINT child = 0; child < region->getSubregionCount(); ++child)
    total += regionTotal(region->getSubregion(child));
  return total;
}

int regionTotal(const TVectorImageP& image) {
  int total = 0;
  for (UINT index = 0; index < image->getRegionCount(); ++index)
    total += regionTotal(image->getRegion(index));
  return total;
}

int regionStyleAt(const TVectorImageP& image, const TPointD& point) {
  image->findRegions();
  TRegion* region = image->getRegion(point);
  return region ? region->getStyle() : -1;
}

void canonicalKeepsDrawing(Context& context) {
  auto fixture        = vectorLevel(context, "Canonical");
  TPalette* palette   = fixture.level->getPalette();
  const auto source   = detailedDrawing(palette);
  const double before = source->getStroke(1)->getControlPoint(0).x;
  const auto result   = canonicalVector(context, source, palette, TFrameId(1));
  const auto& image   = result.image;
  require(source->getStroke(1)->getControlPoint(0).x == before,
          "The canonical step changed its candidate");
  require(image->getStrokeCount() == source->getStrokeCount(),
          "The canonical step changed the stroke count");
  for (UINT index = 0; index < image->getStrokeCount(); ++index) {
    const TStroke& left  = *source->getStroke(index);
    const TStroke& right = *image->getStroke(index);
    require(left.getId() == right.getId(), "The canonical step lost an id");
    require(left.getStyle() == right.getStyle() &&
                left.isSelfLoop() == right.isSelfLoop(),
            "The canonical step changed a style or a loop");
    require(source->getGroupDepth(index) == image->getGroupDepth(index),
            "The canonical step changed grouping");
  }
  const TStroke& line = *image->getStroke(1);
  require(
      line.getOpacity() == 0.5 && line.getOpacityProfile().size() == 3 &&
          line.outlineOptions().m_capStyle == TStroke::OutlineOptions::BUTT_CAP,
      "The canonical step lost opacity or outline options");
  require(std::lround(image->getAutocloseTolerance() * 100) == 200,
          "The canonical step lost the gap tolerance");
  require(regionStyleAt(image, TPointD(20, 20)) == 1,
          "The canonical step lost region paint");
  require(image->getPalette() == palette,
          "The canonical drawing lost the level palette");
  require(!samePoints(image, source),
          "Off-grid points were not quantized as PLI keeps them");
  const auto again = canonicalVector(context, image, palette, TFrameId(1));
  require(again.roundTrips == 1 && samePoints(again.image, image),
          "A canonical drawing is not a fixed point of the round trip");
  report("P-VW-1 fixture", QString("round trips %1").arg(result.roundTrips));
  context.removeDocument(fixture.document->id);
}

// The reader nudges a zero first or second control-point delta
// (readThickQuadraticChainTag), so such a stroke needs a second trip.
void canonicalReachesFixedPoint(Context& context) {
  auto fixture        = vectorLevel(context, "Fixed point");
  TPalette* palette   = fixture.level->getPalette();
  TVectorImageP image = new TVectorImage();
  image->setPalette(palette);
  image->addStroke(stroke({{0, 0, 1}, {0, 0, 1}, {800, 0, 1}}));
  image->addStroke(stroke({{0, 10, 1}, {700, 10, 1}, {700, 10, 1}}));
  const auto result = canonicalVector(context, image, palette, TFrameId(1));
  const auto again =
      canonicalVector(context, result.image, palette, TFrameId(1));
  require(again.roundTrips == 1 && samePoints(again.image, result.image),
          "A nudged stroke did not reach a fixed point");
  report("P-VW-1 nudge", QString("round trips %1").arg(result.roundTrips));
  context.removeDocument(fixture.document->id);
}

void publicationIsCanonical(Context& context) {
  auto fixture = vectorLevel(context, "Published");
  auto create  = fixture.target;
  create.insert("format", "vector");
  executeDrawing(context, "drawing.create", create);
  auto edit = fixture.target;
  edit.insert("coordinate_space", "drawing_native");
  edit.insert("sharing", "all_exposures");
  edit.insert(
      "edits",
      QJsonArray{QJsonObject{
          {"action", "add"},
          {"style_id", 1},
          {"points",
           QJsonArray{QJsonObject{{"x", 0.1}, {"y", 0}, {"thickness", 1}},
                      QJsonObject{{"x", 5}, {"y", 3}, {"thickness", 1}},
                      QJsonObject{{"x", 10}, {"y", 0}, {"thickness", 1}}}}}});
  executeDrawing(context, "vector.edit", edit);
  TVectorImageP image = fixture.level->getFrame(TFrameId(1), false);
  const double scaled = image->getStroke(0)->getControlPoint(0).x * 16384;
  require(scaled == std::floor(scaled),
          "vector.edit published a drawing its file would change");
  context.removeDocument(fixture.document->id);
}

// One level file with frames of different gap tolerances and an opacity
// envelope before a frame whose tolerance tag is written (P-VW-1): the
// package save writes levels this way.
void mixedLevelSurvives(Context& context) {
  auto fixture      = vectorLevel(context, "Mixed");
  TPalette* palette = fixture.level->getPalette();
  std::vector<TVectorImageP> frames;
  for (int centi : {115, 37, 115, 640}) {
    TVectorImageP image = new TVectorImage();
    image->setPalette(palette);
    auto* line = stroke({{0, 0, 1}, {5, 5, 1}, {10, 0, 1}});
    if (centi == 115)
      line->outlineOptions().m_opacityProfile = {{0, 0.5}, {1, 1}};
    image->addStroke(line);
    image->setAutocloseTolerance(centi / 100.0);
    frames.push_back(image);
  }
  const QString path = QDir(context.scratchDirectory()).filePath("mixed.pli");
  {
    TLevelWriterP writer(TFilePath(path.toStdWString()));
    writer->setPalette(palette);
    for (size_t index = 0; index < frames.size(); ++index)
      writer->getFrameWriter(TFrameId(int(index) + 1))->save(frames[index]);
  }
  TLevelReaderP reader(TFilePath(path.toStdWString()));
  reader->loadInfo();
  for (size_t index = 0; index < frames.size(); ++index) {
    TVectorImageP loaded =
        reader->getFrameReader(TFrameId(int(index) + 1))->load();
    require(std::lround(loaded->getAutocloseTolerance() * 100) ==
                std::lround(frames[index]->getAutocloseTolerance() * 100),
            "A per-drawing gap tolerance did not survive its level file");
    require(loaded->getStroke(0)->getOpacityProfile() ==
                frames[index]->getStroke(0)->getOpacityProfile(),
            "An opacity envelope did not survive its level file");
  }
  QFile::remove(path);
  context.removeDocument(fixture.document->id);
}

// Every hundredth the tolerance accepts survives one round trip.
void everyToleranceSurvives(Context& context) {
  auto fixture      = vectorLevel(context, "Tolerances");
  TPalette* palette = fixture.level->getPalette();
  for (int centi = 1; centi <= 1000; centi += 37) {
    TVectorImageP image = new TVectorImage();
    image->setPalette(palette);
    image->addStroke(stroke({{0, 0, 1}, {5, 5, 1}, {10, 0, 1}}));
    image->setAutocloseTolerance(centi / 100.0);
    const auto result = canonicalVector(context, image, palette, TFrameId(1));
    require(std::lround(result.image->getAutocloseTolerance() * 100) == centi,
            "A gap tolerance in hundredths changed in the round trip");
  }
  context.removeDocument(fixture.document->id);
}

// P-VW-1 cost at the drawing bounds: 4096 strokes, 32768 control points.
void canonicalCostAtBounds(Context& context) {
  auto fixture        = vectorLevel(context, "Bounds");
  TPalette* palette   = fixture.level->getPalette();
  TVectorImageP image = new TVectorImage();
  image->setPalette(palette);
  for (int index = 0; index < 4096; ++index) {
    const int count = index < 2048 ? 7 : 9;
    std::vector<TThickPoint> points;
    for (int point = 0; point < count; ++point)
      points.emplace_back(index % 64 * 13.37 + point * 1.1,
                          index / 64 * 11.13 + (point % 2) * 0.7, 0.5);
    image->addStroke(stroke(points), false);
  }
  QElapsedTimer timer;
  timer.start();
  const auto result = canonicalVector(context, image, palette, TFrameId(1));
  report("P-VW-1 bounds", QString("4096 strokes, 32768 points: %1 ms, %2 trips")
                              .arg(timer.elapsed())
                              .arg(result.roundTrips));
  require(result.image->getStrokeCount() == 4096,
          "The canonical step lost strokes at the bounds");
  context.removeDocument(fixture.document->id);
}

// P-VW-2: regions on a clone of a dense grid of `lines` horizontal and
// `lines` vertical strokes, (lines - 1)^2 cells.
void regionCost(Context& context, int lines) {
  auto fixture        = vectorLevel(context, "Grid");
  TPalette* palette   = fixture.level->getPalette();
  TVectorImageP image = new TVectorImage();
  image->setPalette(palette);
  const double span = lines * 10.0;
  for (int index = 0; index < lines; ++index) {
    const double at = index * 10.0;
    image->addStroke(
        stroke({{-5, at, 0.5}, {span / 2, at, 0.5}, {span, at, 0.5}}), false);
    image->addStroke(
        stroke({{at, -5, 0.5}, {at, span / 2, 0.5}, {at, span, 0.5}}), false);
  }
  QElapsedTimer timer;
  timer.start();
  const TVectorImageP clone = image->clone();
  clone->findRegions();
  report("P-VW-2 grid", QString("%1 strokes, %2 regions: %3 ms")
                            .arg(clone->getStrokeCount())
                            .arg(regionTotal(clone))
                            .arg(timer.elapsed()));
  require(regionTotal(clone) >= (lines - 1) * (lines - 1),
          "The dense grid computed too few regions");
  context.removeDocument(fixture.document->id);
}

// A ring (outer and inner loop) whose hole holds an island, all closed
// loops of one ghost group, the ring painted.
TVectorImageP ringDrawing(TPalette* palette) {
  TVectorImageP image = new TVectorImage();
  image->setPalette(palette);
  image->addStroke(square(0, 0, 100, 1));
  image->addStroke(square(20, 20, 60, 1));
  image->addStroke(square(40, 40, 20, 1));
  image->findRegions();
  require(image->fill(TPointD(10, 10), 1) >= 0, "Ring fixture has no ring");
  return image;
}

// P-VW-3: every subregion is enumerated with an internal point, the topology
// digest ignores fills, opacity and palette edits and follows boundaries.
void regionIdentity(Context& context) {
  auto fixture       = vectorLevel(context, "Regions");
  TPalette* palette  = fixture.level->getPalette();
  const auto image   = ringDrawing(palette);
  const auto regions = VectorBase::drawingRegions(*image);
  require(int(regions.rows.size()) == regionTotal(regions.clone),
          "Depth-first enumeration missed a subregion");
  int deepest = 0, found = 0;
  for (const auto& row : regions.rows) {
    deepest = std::max(deepest, row.depth);
    found += row.internalPointFound;
    require(row.region->contains(row.internalPoint),
            "A region's internal point lies outside it");
  }
  require(deepest >= 1, "Nested regions were not enumerated");
  report("P-VW-3", QString("%1 regions, %2 internal points found, depth %3")
                       .arg(regions.rows.size())
                       .arg(found)
                       .arg(deepest));
  const QString topology     = regions.topologyDigest;
  const TVectorImageP filled = image->clone();
  filled->findRegions();
  require(filled->fill(TPointD(50, 50), 1) >= 0, "Island fill failed");
  filled->getStroke(0)->setOpacity(0.25);
  require(VectorBase::drawingRegions(*filled).topologyDigest == topology,
          "A fill or an opacity change changed the topology digest");
  palette->getStyle(1)->setMainColor(TPixel32(1, 2, 3));
  require(VectorBase::drawingRegions(*image).topologyDigest == topology,
          "A palette edit changed the topology digest");
  const TVectorImageP moved = image->clone();
  TThickPoint point         = moved->getStroke(2)->getControlPoint(1);
  point.y -= 2;
  moved->getStroke(2)->setControlPoint(1, point);
  moved->notifyChangedStrokes(2, image->getStroke(2));
  require(VectorBase::drawingRegions(*moved).topologyDigest != topology,
          "A boundary edit kept the topology digest");
  const auto after =
      VectorBase::canonicalVector(context, image, palette, TFrameId(1));
  require(VectorBase::drawingRegions(*after.image).topologyDigest == topology,
          "The canonical step changed the region identity");
  context.removeDocument(fixture.document->id);
}

void staleHandle(const std::function<void()>& resolve, const QString& code,
                 const QString& reason) {
  try {
    resolve();
  } catch (const Error& error) {
    require(error.code == code &&
                error.details.value("reason").toString() == reason,
            "A region handle failed with the wrong error");
    return;
  }
  throw std::runtime_error("A stale region handle resolved");
}

void regionHandles(Context& context) {
  auto fixture       = vectorLevel(context, "Handles");
  Document& document = *fixture.document;
  const QJsonObject one{{"number", 1}, {"suffix", ""}};
  const QJsonObject two{{"number", 2}, {"suffix", ""}};
  const QString id =
      VectorBase::issueRegionHandle(document, "level", one, "sha256:a", "key");
  require(id.startsWith("region_"), "A region handle is not region_<uuid>");
  require(VectorBase::resolveRegionHandle(document, id, "level", one,
                                          "sha256:a") == "key",
          "A current region handle did not resolve");
  staleHandle(
      [&] {
        VectorBase::resolveRegionHandle(document, id, "level", one, "sha256:b");
      },
      "stale_handle", "boundary_changed");
  staleHandle(
      [&] {
        VectorBase::resolveRegionHandle(document, id, "level", two, "sha256:a");
      },
      "stale_handle", "other_drawing");
  staleHandle(
      [&] {
        VectorBase::resolveRegionHandle(document, "region_unknown", "level",
                                        one, "sha256:a");
      },
      "invalid_handle", "");
  for (int index = 0; index < VectorBase::kRegionHandles; ++index)
    VectorBase::issueRegionHandle(document, "level", one, "sha256:a", "k");
  staleHandle(
      [&] {
        VectorBase::resolveRegionHandle(document, id, "level", one, "sha256:a");
      },
      "stale_handle", "evicted");
  context.removeDocument(document.id);
}

QJsonObject editParams(const Fixture& fixture, const QJsonArray& edits) {
  auto params = fixture.target;
  params.insert("coordinate_space", "drawing_native");
  params.insert("sharing", "all_exposures");
  params.insert("edits", edits);
  return params;
}

Error refusal(Context& context, const QJsonObject& params) {
  context.resetMutationStarted();
  try {
    executeDrawing(context, "vector.edit", params);
  } catch (const Error& error) {
    require(!context.mutationStarted(),
            "A refused vector edit crossed the publication boundary");
    return error;
  }
  throw std::runtime_error("A vector edit with unaccepted losses succeeded");
}

QJsonArray missingOf(const Error& error) {
  return error.details.value("missing").toArray();
}

// D-VW-3: deleting a painted region's boundary and an update that changes a
// stroke's derived role need the plan accepted; a dry run changes nothing.
void editPlans(Context& context) {
  auto fixture = vectorLevel(context, "Plans");
  fixture.level->setFrame(
      TFrameId(1),
      canonicalVector(context, ringDrawing(fixture.level->getPalette()),
                      fixture.level->getPalette(), TFrameId(1))
          .image);
  const TImageP before = fixture.level->getFrame(TFrameId(1), false);
  const QString digest = drawingContentDigest(before);
  // The outer loop bounds the painted ring; the inner loop bounds its hole,
  // whose removal only lets the paint grow.
  auto remove = editParams(
      fixture, QJsonArray{QJsonObject{{"action", "delete"}, {"index", 0}}});
  const Error lost = refusal(context, remove);
  require(lost.code == "losses_not_accepted" &&
              missingOf(lost).contains("painted_region_lost"),
          "Deleting a painted boundary was not refused");
  const QString planDigest = lost.details.value("plan_digest").toString();
  auto preview             = remove;
  preview.insert("dry_run", true);
  context.resetMutationStarted();
  const auto dry = executeDrawing(context, "vector.edit", preview).toObject();
  require(!context.mutationStarted() && !dry.value("changed").toBool() &&
              dry.value("plan_digest").toString() == planDigest &&
              dry.value("content_digest").toString() == digest,
          "A dry run changed the drawing or reported another plan");
  require(drawingContentDigest(fixture.level->getFrame(TFrameId(1), false)) ==
              digest,
          "A refusal or a dry run changed the drawing");
  auto stale = remove;
  stale.insert("plan_digest", QString("sha256:") + QString(64, '0'));
  stale.insert("accept_losses", QJsonArray{"painted_region_lost"});
  require(refusal(context, stale).code == "plan_changed",
          "A stale plan digest was accepted");
  auto accepted = remove;
  accepted.insert("plan_digest", planDigest);
  accepted.insert("accept_losses",
                  dry.value("plan").toObject().value("unrequested"));
  const auto done = executeDrawing(context, "vector.edit", accepted).toObject();
  require(
      done.value("changed").toBool() &&
          done.value("content_digest").toString() ==
              drawingContentDigest(fixture.level->getFrame(TFrameId(1), false)),
      "An accepted plan was not applied");
  auto points = QJsonArray{};
  for (int index = 0; index < 9; ++index)
    points.append(QJsonObject{{"x", index * 2}, {"y", 200}, {"thickness", 0}});
  auto colour =
      editParams(fixture, QJsonArray{QJsonObject{{"action", "update"},
                                                 {"index", 0},
                                                 {"style_id", 1},
                                                 {"points", points}}});
  const Error role = refusal(context, colour);
  require(missingOf(role).contains("role_shift") &&
              missingOf(role).contains("stroke_hidden"),
          "Turning a stroke into Colour Art was not refused");
  auto plain = editParams(
      fixture,
      QJsonArray{QJsonObject{
          {"action", "add"},
          {"style_id", 1},
          {"points",
           QJsonArray{QJsonObject{{"x", 300}, {"y", 0}, {"thickness", 1}},
                      QJsonObject{{"x", 305}, {"y", 5}, {"thickness", 1}},
                      QJsonObject{{"x", 310}, {"y", 0}, {"thickness", 1}}}}}});
  const auto added = executeDrawing(context, "vector.edit", plain).toObject();
  require(
      added.value("plan").toObject().value("unrequested").toArray().isEmpty(),
      "An addition with no consequence reported unrequested kinds");
  context.removeDocument(fixture.document->id);
}
}  // namespace

void runAutomationVectorRegionsTests(Context& context) {
  canonicalKeepsDrawing(context);
  canonicalReachesFixedPoint(context);
  publicationIsCanonical(context);
  mixedLevelSurvives(context);
  everyToleranceSurvives(context);
  canonicalCostAtBounds(context);
  regionIdentity(context);
  regionHandles(context);
  editPlans(context);
  regionCost(context, 65);
  if (qEnvironmentVariableIsSet("GROUNDZERO_VECTOR_PROBES"))
    regionCost(context, 129);
  std::cout << "automation-vector-regions-test: canonical, regions, plans PASS"
            << std::endl;
}

}  // namespace GroundzeroAutomation
