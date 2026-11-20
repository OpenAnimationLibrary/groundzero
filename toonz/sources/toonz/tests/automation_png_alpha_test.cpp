#include "tests/automation_png_alpha_test.h"
#include "automation.h"
#include "automation_files.h"

#include "tfilepath.h"
#include "tlevel_io.h"
#include "trasterimage.h"

#include <QDir>
#include <QFile>

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error(message);
}

// Row y holds alpha y. Red takes every value from 0 to the alpha (columns
// past it repeat the alpha); green and blue spread over the same range.
TRaster32P everyPremultipliedPixel() {
  TRaster32P raster(256, 256);
  for (int alpha = 0; alpha < 256; ++alpha) {
    TPixel32* row = raster->pixels(alpha);
    for (int x = 0; x < 256; ++x)
      row[x] = TPixel32(std::min(x, alpha), (x * 37 + 11) % (alpha + 1),
                        (255 - x) * alpha / 255, alpha);
  }
  return raster;
}

// Premultiplied pixels whose colour exceeds their alpha: no straight-alpha
// PNG can hold them.
TRaster32P coloursAboveAlpha() {
  TRaster32P raster(256, 4);
  for (int x = 0; x < 256; ++x) {
    raster->pixels(0)[x] = TPixel32(255, x, 0, x);
    raster->pixels(1)[x] = TPixel32(x, 255 - x, 128, 0);
    raster->pixels(2)[x] = TPixel32(x, x, x, 7);
    raster->pixels(3)[x] = TPixel32(200, 100, 50, x);
  }
  return raster;
}

QString writePng(const TRaster32P& raster, const QString& path) {
  {
    TLevelWriterP writer(TFilePath(path.toStdWString()));
    require(bool(writer), "The PNG level writer is unavailable");
    writer->getFrameWriter(TFrameId(1))
        ->save(TRasterImageP(new TRasterImage(raster)));
  }
  return TFilePath(path.toStdWString()).withFrame(TFrameId(1)).getQString();
}

TRaster32P readPng(const QString& path) {
  TLevelReaderP reader(TFilePath(path.toStdWString()));
  require(bool(reader), "The PNG level reader is unavailable");
  reader->loadInfo();
  const TRasterImageP image = reader->getFrameReader(TFrameId(1))->load();
  require(bool(image), "The PNG level reader decoded no drawing");
  return image->getRaster();
}

QByteArray fileBytes(const QString& path) {
  QFile file;
  require(openApprovedFile(file, path) == OpenResult::Opened,
          "The PNG level writer wrote nothing");
  return file.readAll();
}

// The first pixel where `actual` differs from `expected`, or an empty string.
std::string firstDifference(const TRaster32P& expected,
                            const TRaster32P& actual) {
  if (expected->getSize() != actual->getSize()) return "the size";
  for (int y = 0; y < expected->getLy(); ++y)
    for (int x = 0; x < expected->getLx(); ++x) {
      const TPixel32 a = expected->pixels(y)[x], b = actual->pixels(y)[x];
      if (a != b)
        return "pixel (" + std::to_string(x) + ", " + std::to_string(y) +
               "): " + std::to_string(a.r) + "," + std::to_string(a.g) + "," +
               std::to_string(a.b) + "," + std::to_string(a.m) + " became " +
               std::to_string(b.r) + "," + std::to_string(b.g) + "," +
               std::to_string(b.b) + "," + std::to_string(b.m);
    }
  return {};
}

// Every premultiplied pixel survives a save and reopen exactly, and a second
// save of the reopened drawing writes the same bytes.
void everyAlphaRoundTrips(const PrivateDirectory& scratch) {
  const TRaster32P source      = everyPremultipliedPixel();
  const QString first          = writePng(source, scratch.filePath("a..png"));
  const TRaster32P reopened    = readPng(scratch.filePath("a..png"));
  const std::string difference = firstDifference(source, reopened);
  require(difference.empty(), "A PNG save and reopen changed " + difference);
  const QString second = writePng(reopened, scratch.filePath("b..png"));
  require(fileBytes(first) == fileBytes(second),
          "A second PNG save of a reopened drawing wrote other bytes");
}

// A colour above its alpha is stored as the alpha: the reopened pixel is
// each channel limited to the alpha.
void coloursAboveAlphaAreLimited(const PrivateDirectory& scratch) {
  const TRaster32P source = coloursAboveAlpha();
  writePng(source, scratch.filePath("c..png"));
  const TRaster32P reopened = readPng(scratch.filePath("c..png"));
  TRaster32P expected       = source->clone();
  for (int y = 0; y < expected->getLy(); ++y)
    for (int x = 0; x < expected->getLx(); ++x) {
      TPixel32& pixel = expected->pixels(y)[x];
      pixel.r         = std::min(pixel.r, pixel.m);
      pixel.g         = std::min(pixel.g, pixel.m);
      pixel.b         = std::min(pixel.b, pixel.m);
    }
  const std::string difference = firstDifference(expected, reopened);
  require(
      difference.empty(),
      "A colour above its alpha did not reopen as the alpha at " + difference);
}

}  // namespace

void runAutomationPngAlphaTests(Context& context) {
  PrivateDirectory scratch(context.scratchDirectory() + "/png-alpha-XXXXXX");
  require(scratch.isValid(), "Cannot create the PNG test folder");
  everyAlphaRoundTrips(scratch);
  coloursAboveAlphaAreLimited(scratch);
  std::cout << "automation-png-alpha-test: every alpha round trips PASS"
            << std::endl;
}

}  // namespace GroundzeroAutomation
