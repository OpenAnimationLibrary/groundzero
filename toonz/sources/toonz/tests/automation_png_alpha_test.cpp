#include "tests/automation_png_alpha_test.h"
#include "automation.h"
#include "automation_files.h"

#include "tfilepath.h"
#include "tiio.h"
#include "timage_io.h"
#include "tlevel_io.h"
#include "tproperty.h"
#include "trasterimage.h"

#include <QDir>
#include <QFile>

#include <algorithm>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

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

// 16-bit rows: the alphas 1 to 300 and then every 211th up to 65535, each
// with colours spread from 0 to the alpha in three different ways.
TRaster64P everyPremultipliedPixel16() {
  std::vector<int> alphas;
  for (int alpha = 1; alpha <= 300; ++alpha) alphas.push_back(alpha);
  for (int alpha = 511; alpha < 65535; alpha += 211) alphas.push_back(alpha);
  alphas.push_back(65535);
  const int width = 1024;
  TRaster64P raster(width, int(alphas.size()));
  for (int y = 0; y < raster->getLy(); ++y) {
    const long long alpha = alphas[size_t(y)];
    TPixel64* row         = raster->pixels(y);
    for (int x = 0; x < width; ++x)
      row[x] = TPixel64(int(x * alpha / (width - 1)),
                        int((x * 40503LL + alpha) % (alpha + 1)),
                        int((width - 1 - x) * alpha / (width - 1)), int(alpha));
  }
  return raster;
}

// 16-bit premultiplied pixels whose colour exceeds their alpha.
TRaster64P coloursAboveAlpha16() {
  TRaster64P raster(1024, 4);
  for (int x = 0; x < 1024; ++x) {
    const int alpha       = x * 64;
    raster->pixels(0)[x] = TPixel64(65535, alpha, 0, alpha);
    raster->pixels(1)[x] = TPixel64(alpha, 65535, 1, 7);
    raster->pixels(2)[x] = TPixel64(1, 2, 3, alpha);
    raster->pixels(3)[x] = TPixel64(x, 0, 0, 0);
  }
  return raster;
}

QString writePng16(const TRaster64P& raster, const QString& path) {
  {
    std::unique_ptr<TPropertyGroup> properties(
        Tiio::makeWriterProperties("png"));
    require(bool(properties), "The PNG writer has no properties");
    auto* sixteenBit = dynamic_cast<TBoolProperty*>(
        properties->getProperty("16 Bit Channels"));
    require(sixteenBit != nullptr, "The PNG writer has no 16-bit switch");
    sixteenBit->setValue(true);
    TLevelWriterP writer(TFilePath(path.toStdWString()), properties.get());
    require(bool(writer), "The PNG level writer is unavailable");
    writer->getFrameWriter(TFrameId(1))
        ->save(TRasterImageP(new TRasterImage(raster)));
  }
  return TFilePath(path.toStdWString()).withFrame(TFrameId(1)).getQString();
}

TRaster64P readPng16(const QString& path) {
  TLevelReaderP reader(TFilePath(path.toStdWString()));
  require(bool(reader), "The PNG level reader is unavailable");
  reader->loadInfo();
  TImageReaderP frame = reader->getFrameReader(TFrameId(1));
  frame->enable16BitRead(true);
  const TRasterImageP image = frame->load();
  require(bool(image), "The PNG level reader decoded no drawing");
  const TRaster64P raster = image->getRaster();
  require(bool(raster), "The 16-bit PNG did not reopen as a 16-bit drawing");
  return raster;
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

std::string firstDifference16(const TRaster64P& expected,
                              const TRaster64P& actual) {
  if (expected->getSize() != actual->getSize()) return "the size";
  for (int y = 0; y < expected->getLy(); ++y)
    for (int x = 0; x < expected->getLx(); ++x) {
      const TPixel64 a = expected->pixels(y)[x], b = actual->pixels(y)[x];
      if (a.r != b.r || a.g != b.g || a.b != b.b || a.m != b.m)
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

// The same for 16-bit channels: every premultiplied pixel survives a 16-bit
// save and reopen exactly (the reader premultiplies and the writer divides
// with rounding), and a second save of the reopened drawing writes the same
// bytes.
void sixteenBitAlphaRoundTrips(const PrivateDirectory& scratch) {
  const TRaster64P source   = everyPremultipliedPixel16();
  const QString first       = writePng16(source, scratch.filePath("d..png"));
  const TRaster64P reopened = readPng16(scratch.filePath("d..png"));
  const std::string difference = firstDifference16(source, reopened);
  require(difference.empty(),
          "A 16-bit PNG save and reopen changed " + difference);
  const QString second = writePng16(reopened, scratch.filePath("e..png"));
  require(fileBytes(first) == fileBytes(second),
          "A second 16-bit PNG save of a reopened drawing wrote other bytes");
}

// A 16-bit colour above its alpha is stored as the alpha: the reopened pixel
// is each channel limited to the alpha.
void sixteenBitColoursAboveAlphaAreLimited(const PrivateDirectory& scratch) {
  const TRaster64P source = coloursAboveAlpha16();
  writePng16(source, scratch.filePath("f..png"));
  const TRaster64P reopened = readPng16(scratch.filePath("f..png"));
  TRaster64P expected       = source->clone();
  for (int y = 0; y < expected->getLy(); ++y)
    for (int x = 0; x < expected->getLx(); ++x) {
      TPixel64& pixel = expected->pixels(y)[x];
      pixel.r         = std::min(pixel.r, pixel.m);
      pixel.g         = std::min(pixel.g, pixel.m);
      pixel.b         = std::min(pixel.b, pixel.m);
    }
  const std::string difference = firstDifference16(expected, reopened);
  require(difference.empty(),
          "A 16-bit colour above its alpha did not reopen as the alpha at " +
              difference);
}

}  // namespace

void runAutomationPngAlphaTests(Context& context) {
  PrivateDirectory scratch(context.scratchDirectory() + "/png-alpha-XXXXXX");
  require(scratch.isValid(), "Cannot create the PNG test folder");
  everyAlphaRoundTrips(scratch);
  coloursAboveAlphaAreLimited(scratch);
  sixteenBitAlphaRoundTrips(scratch);
  sixteenBitColoursAboveAlphaAreLimited(scratch);
  std::cout << "automation-png-alpha-test: every alpha round trips PASS"
            << std::endl;
}

}  // namespace GroundzeroAutomation
