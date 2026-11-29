#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_vector_opacity.h"
#include "automation_vector_regions.h"

#include "tpalette.h"
#include "trasterimage.h"
#include "tregion.h"
#include "tstroke.h"
#include "ttoonzimage.h"
#include "tvectorimage.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"

#include <QJsonArray>

#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

TStroke* line(double y, int style = 1) {
  auto* stroke = new TStroke(
      std::vector<TThickPoint>{{0, y, 1}, {5, y + 5, 1}, {10, y, 1}});
  stroke->setStyle(style);
  return stroke;
}

// A closed square: corners and side midpoints, so every corner is on the
// curve and the loop bounds a region.
TStroke* loop(double x, double size) {
  const double half = size / 2;
  auto* stroke      = new TStroke(std::vector<TThickPoint>{{x, 0, 1},
                                                           {x + half, 0, 1},
                                                           {x + size, 0, 1},
                                                           {x + size, half, 1},
                                                           {x + size, size, 1},
                                                           {x + half, size, 1},
                                                           {x, size, 1},
                                                           {x, half, 1},
                                                           {x, 0, 1}});
  stroke->setStyle(1);
  stroke->setSelfLoop(true);
  return stroke;
}

TVectorImageP drawing(TPalette* palette) {
  TVectorImageP image = new TVectorImage();
  image->setPalette(palette);
  image->addStroke(loop(0, 40));
  image->addStroke(line(60));
  image->addStroke(line(80));
  return image;
}

QString digestOf(const TVectorImageP& image) {
  return drawingContentDigest(TImageP(image.getPointer()));
}

// Every part of the canonical record changes the digest; equal drawings have
// equal digests.
void vectorDigestCoversTheRecord(TPalette* palette) {
  const QString base = digestOf(drawing(palette));
  require(base.startsWith("sha256:") && base.size() == 71,
          "The content digest is not sha256 and 64 hex digits");
  require(digestOf(drawing(palette)) == base,
          "Equal drawings have different content digests");
  const std::vector<std::pair<const char*, void (*)(const TVectorImageP&)>>
      changes{
          {"point",
           [](const TVectorImageP& i) {
             TThickPoint p = i->getStroke(1)->getControlPoint(1);
             p.x += 1.0 / 16384;
             i->getStroke(1)->setControlPoint(1, p);
           }},
          {"radius",
           [](const TVectorImageP& i) {
             TThickPoint p = i->getStroke(1)->getControlPoint(1);
             p.thick       = 2;
             i->getStroke(1)->setControlPoint(1, p);
           }},
          {"style",
           [](const TVectorImageP& i) { i->getStroke(1)->setStyle(2); }},
          {"opacity",
           [](const TVectorImageP& i) { i->getStroke(1)->setOpacity(0.5); }},
          {"knots",
           [](const TVectorImageP& i) {
             i->getStroke(1)->outlineOptions().m_opacityProfile = {{0, 0.5},
                                                                   {1, 1}};
           }},
          {"cap",
           [](const TVectorImageP& i) {
             i->getStroke(1)->outlineOptions().m_capStyle =
                 TStroke::OutlineOptions::BUTT_CAP;
           }},
          {"group", [](const TVectorImageP& i) { i->group(1, 2); }},
          {"gap tolerance",
           [](const TVectorImageP& i) { i->setAutocloseTolerance(2.0); }},
          {"region paint",
           [](const TVectorImageP& i) {
             i->findRegions();
             require(i->fill(TPointD(20, 20), 2) >= 0,
                     "The digest fixture's loop has no region");
           }},
      };
  for (const auto& [name, change] : changes) {
    const auto image = drawing(palette);
    change(image);
    if (digestOf(image) == base)
      throw std::runtime_error(std::string("The content digest ignores the ") +
                               name);
  }
}

// What a saved drawing reopens to has the digest of the published drawing.
void canonicalDrawingKeepsItsDigest(Context& context, TPalette* palette) {
  auto image = drawing(palette);
  image->findRegions();
  require(image->fill(TPointD(20, 20), 1) >= 0,
          "The digest fixture's loop has no region");
  const auto first =
      VectorBase::canonicalVector(context, image, palette, TFrameId(1));
  const auto second =
      VectorBase::canonicalVector(context, first.image, palette, TFrameId(1));
  require(digestOf(second.image) == digestOf(first.image),
          "A canonical drawing's digest changed in its native round trip");
}

// The generic publish makes a vector drawing canonical: a drawing built off
// the PLI grid is stored as its native file reopens it, never as built.
void publishStoresTheCanonicalDrawing(Context& context, TXshSimpleLevel& level,
                                      TPalette* palette) {
  TVectorImageP built = new TVectorImage();
  built->setPalette(palette);
  std::vector<TThickPoint> points;
  for (int index = 0; index < 7; ++index)
    points.emplace_back(0.1 + index * 1.37, (index % 2) * 0.731,
                        0.5 + index / 7.0);
  auto* stroke = new TStroke(points);
  stroke->setStyle(1);
  built->addStroke(stroke);
  const auto canonical =
      VectorBase::canonicalVector(context, built, palette, TFrameId(1));
  require(digestOf(canonical.image) != digestOf(built),
          "The publish fixture is already on the PLI grid");
  DrawingCommon::publish(context, &level, TFrameId(1),
                         TImageP(built.getPointer()));
  const TVectorImageP stored = level.getFrame(TFrameId(1), false);
  require(stored && digestOf(stored) == digestOf(canonical.image),
          "A published vector drawing is not the one its file reopens to");
}

void rasterDigests() {
  TRaster32P pixels(4, 3);
  pixels->fill(TPixel32(10, 20, 30, 255));
  TRasterImageP fullcolor(pixels);
  fullcolor->setDpi(72, 72);
  const QString base = drawingContentDigest(fullcolor);
  require(drawingContentDigest(TImageP(fullcolor->cloneImage())) == base,
          "Equal RGBA drawings have different digests");
  TRasterImageP other = TImageP(fullcolor->cloneImage());
  TRaster32P(other->getRaster())->pixels(2)[3] = TPixel32(10, 20, 31, 255);
  require(drawingContentDigest(other) != base,
          "The RGBA digest ignores a pixel of the top row");
  TRasterImageP dense = TImageP(fullcolor->cloneImage());
  dense->setDpi(144, 72);
  require(drawingContentDigest(dense) == base,
          "The RGBA digest covers DPI, which is its level's setting");
  TRasterCM32P indexed(4, 3);
  indexed->fill(TPixelCM32());
  TToonzImageP toonz(indexed, indexed->getBounds());
  const QString ink                  = drawingContentDigest(toonz);
  TToonzImageP painted               = TImageP(toonz->cloneImage());
  painted->getRaster()->pixels(0)[0] = TPixelCM32(1, 2, 0);
  require(drawingContentDigest(painted) != ink,
          "The Toonz raster digest ignores ink and paint");
  TToonzImageP denser = TImageP(toonz->cloneImage());
  denser->setDpi(144, 72);
  require(drawingContentDigest(denser) != ink,
          "The Toonz raster digest ignores DPI");
  require(drawingContentDigest(fullcolor) != ink,
          "Different formats share a digest");
}

// The vector and RGBA8 records are pinned to the digests they had before the
// META form joined the digest, so adding a form keeps every existing record.
void existingDigestsArePinned(TPalette* palette) {
  TRaster32P pixels(4, 3);
  pixels->fill(TPixel32(10, 20, 30, 255));
  TRasterImageP fullcolor(pixels);
  const QString vector = digestOf(drawing(palette));
  const QString rgba   = drawingContentDigest(fullcolor);
  if (vector !=
          "sha256:3c0571a05a252396edec0a9b60131b4a3ba3b1f8c5070b09e1ea3"
          "2459cdb5893" ||
      rgba !=
          "sha256:d31dea0b4ff4d1eea629aa6794e38e81c7c8b9ece37296f06f798f0"
          "fa2baba84")
    throw std::runtime_error(
        ("Existing digests changed: vector " + vector + ", rgba8 " + rgba)
            .toStdString());
}

// Float colours above their alpha are limited to it; valid pixels stay.
void coloursAreLimitedToAlpha() {
  TRaster32P pixels(3, 1);
  pixels->pixels(0)[0] = TPixel32(200, 90, 10, 100);
  pixels->pixels(0)[1] = TPixel32(40, 50, 60, 70);
  pixels->pixels(0)[2] = TPixel32(9, 0, 3, 0);
  limitColoursToAlpha(pixels);
  require(pixels->pixels(0)[0] == TPixel32(100, 90, 10, 100),
          "A colour above its alpha was not limited to it");
  require(pixels->pixels(0)[1] == TPixel32(40, 50, 60, 70),
          "Limiting colours to alpha changed a premultiplied pixel");
  require(pixels->pixels(0)[2] == TPixel32(0, 0, 0, 0),
          "A transparent pixel kept a colour");
}

void requireRefused(TXshSimpleLevel& level, const QJsonObject& entry,
                    const char* message) {
  try {
    requireReopenedDrawings(level, entry);
  } catch (const Error& error) {
    require(error.code == "invalid_package" &&
                error.details.value("section").toString() == "drawings",
            message);
    return;
  }
  throw std::runtime_error(message);
}

// A recorded digest must match the reopened drawing; a package from before
// C0 has none and is checked by its level's stroke opacity record.
void reopenedDrawingsAreChecked(TXshSimpleLevel& level, TPalette* palette) {
  const TVectorImageP image = drawing(palette);
  level.setFrame(TFrameId(1), TImageP(image.getPointer()));
  const QJsonObject frame{{"number", 1}, {"suffix", ""}};
  QJsonObject current = frame;
  current.insert("content_digest", digestOf(image));
  requireReopenedDrawings(
      level, {{"name", "Digest"}, {"drawings", QJsonArray{current}}});
  current.insert("content_digest", "sha256:" + QString(64, '0'));
  requireRefused(level, {{"name", "Digest"}, {"drawings", QJsonArray{current}}},
                 "A reopened drawing with another digest was accepted");
  const QJsonArray older{frame};
  requireReopenedDrawings(
      level, {{"name", "Digest"},
              {"drawings", older},
              {"stroke_opacity_sha256", vectorLevelOpacityDigest(level)}});
  requireReopenedDrawings(level, {{"name", "Digest"},
                                  {"drawings", older},
                                  {"stroke_opacity_sha256", QJsonValue()}});
  requireRefused(level,
                 {{"name", "Digest"},
                  {"drawings", older},
                  {"stroke_opacity_sha256", "sha256:" + QString(64, '0')}},
                 "An older package with other stroke opacity was accepted");
}

}  // namespace

void runAutomationDrawingDigestTests(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto level  = executeScene(context, "level.create",
                                   {{"document_id", document.id},
                                    {"name", "Digest"},
                                    {"format", "vector"}})
                          .toObject();
  TPalette* palette = document.level(level.value("level_id").toString())
                          ->getSimpleLevel()
                          ->getPalette();
  while (palette->getStyleCount() < 3)
    palette->addStyle(TPixel32(200, 10, 10, 255));
  vectorDigestCoversTheRecord(palette);
  canonicalDrawingKeepsItsDigest(context, palette);
  publishStoresTheCanonicalDrawing(
      context,
      *document.level(level.value("level_id").toString())->getSimpleLevel(),
      palette);
  rasterDigests();
  existingDigestsArePinned(palette);
  coloursAreLimitedToAlpha();
  reopenedDrawingsAreChecked(
      *document.level(level.value("level_id").toString())->getSimpleLevel(),
      palette);
  context.removeDocument(document.id);
  std::cout << "automation-drawing-digest-test: canonical record PASS"
            << std::endl;
}

}  // namespace GroundzeroAutomation
