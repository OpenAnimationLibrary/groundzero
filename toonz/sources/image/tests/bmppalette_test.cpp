// SPDX-License-Identifier: BSD-3-Clause

// A palette BMP (1, 4 or 8 bits per pixel) opens with the colours of its
// palette. The image reader loaded every palette BMP as a greymap taken from
// the red channel of the palette's colours, so a red, green, blue, white
// palette opened as grey levels that kept only the red of each entry. A BMP
// whose palette is grey still opens as a greymap. A 4-bit BMP also read one
// byte per pixel, so every row after the first was shifted. A top-down BMP (a
// negative height) opened as no image, and a 4-bit run-length coded BMP had no
// line reader.
//
// The test writes palette BMPs byte by byte, opens them with the native image
// reader and compares every pixel with the palette entry its index names. It
// also checks the header sizes the reader takes (a larger header, V4 and V5
// among them, was read as the 12 byte OS/2 header, and its colour table was
// read from inside the header; a size it does not know is refused), that a
// file whose bit depth and compression no reader decodes is refused, and that
// an 8-bit file cut short opens, with the pixels it lost at palette index 0.

#include "tconvert.h"
#include "tenv.h"
#include "texception.h"
#include "timage_io.h"
#include "timageinfo.h"
#include "tiio.h"
#include "tiio_std.h"
#include "tnzimage.h"
#include "trasterimage.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

void putLittleEndian(QByteArray& bytes, std::uint32_t value, int size) {
  for (int i = 0; i < size; ++i) bytes.append(char((value >> (8 * i)) & 0xff));
}

struct PaletteBmp {
  int bitCount = 8;
  // The entries of the colour table in the file; the header's biClrUsed is 0
  // (the full table) when it is as long as the bit count allows.
  std::vector<TPixel32> table;
  // The palette index of each pixel, top row first.
  std::vector<std::vector<int>> rows;
  // The rows are stored from the top down and the height is negative.
  bool topDown = false;
  // biCompression (1 is RLE8, 2 is RLE4); a coded file holds `coded` as its
  // pixel data, the bytes of the run-length codes, bottom row first.
  int compression = 0;
  std::vector<unsigned char> coded;
  // biSize: the 40 bytes of the Windows header, then zeros up to the size.
  int headerSize = 40;
};

QByteArray bmpBytes(const PaletteBmp& bmp) {
  const int width       = int(bmp.rows.front().size());
  const int height      = int(bmp.rows.size());
  const int rowBytes    = (width * bmp.bitCount + 7) / 8;
  const int paddedBytes = (rowBytes + 3) & ~3;
  QByteArray pixels(reinterpret_cast<const char*>(bmp.coded.data()),
                    int(bmp.coded.size()));
  for (int step = 0; bmp.compression == 0 && step < height; ++step) {
    // BMP rows run bottom to top unless the height is negative
    const int y = bmp.topDown ? step : height - 1 - step;
    QByteArray row(paddedBytes, '\0');
    for (int x = 0; x < width; ++x) {
      const int index = bmp.rows[size_t(y)][size_t(x)];
      const int bit   = x * bmp.bitCount;
      // Pixels are packed from the high bits of each byte.
      row[bit / 8] =
          char(row[bit / 8] | (index << (8 - bmp.bitCount - bit % 8)));
    }
    pixels.append(row);
  }
  // The 12 byte OS/2 core header keeps its colours as three bytes each.
  const bool coreHeader = bmp.headerSize == 12;
  QByteArray table;
  for (const TPixel32& colour : bmp.table) {
    table.append(char(colour.b));
    table.append(char(colour.g));
    table.append(char(colour.r));
    if (!coreHeader) table.append('\0');
  }
  const bool fullTable = int(bmp.table.size()) == (1 << bmp.bitCount);
  const int headerSize = coreHeader ? 12 : std::max(bmp.headerSize, 40);
  const int offset     = 14 + headerSize + int(table.size());
  QByteArray bytes("BM");
  putLittleEndian(bytes, std::uint32_t(offset + pixels.size()), 4);
  putLittleEndian(bytes, 0, 4);
  putLittleEndian(bytes, std::uint32_t(offset), 4);
  putLittleEndian(bytes, std::uint32_t(bmp.headerSize), 4);
  if (coreHeader) {
    putLittleEndian(bytes, std::uint32_t(width), 2);
    putLittleEndian(bytes, std::uint32_t(height), 2);
    putLittleEndian(bytes, 1, 2);
    putLittleEndian(bytes, std::uint32_t(bmp.bitCount), 2);
    return bytes + table + pixels;
  }
  putLittleEndian(bytes, std::uint32_t(width), 4);
  putLittleEndian(bytes, std::uint32_t(bmp.topDown ? -height : height), 4);
  putLittleEndian(bytes, 1, 2);
  putLittleEndian(bytes, std::uint32_t(bmp.bitCount), 2);
  putLittleEndian(bytes, std::uint32_t(bmp.compression), 4);
  putLittleEndian(bytes, std::uint32_t(pixels.size()), 4);
  putLittleEndian(bytes, 2835, 4);
  putLittleEndian(bytes, 2835, 4);
  putLittleEndian(bytes, fullTable ? 0 : std::uint32_t(bmp.table.size()), 4);
  putLittleEndian(bytes, 0, 4);
  bytes.append(QByteArray(headerSize - 40, '\0'));
  return bytes + table + pixels;
}

void writeBytes(const QString& directory, const std::string& name,
                const QByteArray& bytes) {
  QFile file(QDir(directory).filePath(QString::fromStdString(name)));
  require(file.open(QIODevice::WriteOnly), name + ": cannot write the file");
  require(file.write(bytes) == bytes.size(), name + ": cannot write the file");
}

TImageP openBytes(const QString& directory, const std::string& name,
                  const QByteArray& bytes, int* samplesPerPixel) {
  writeBytes(directory, name, bytes);
  const QString path = QDir(directory).filePath(QString::fromStdString(name));
  TImageReaderP reader(TFilePath(path.toStdWString()));
  const TImageInfo* info = reader ? reader->getImageInfo() : nullptr;
  require(info != nullptr, name + ": the reader found no image");
  *samplesPerPixel = info->m_samplePerPixel;
  const TImageP image = reader->load();
  require(bool(image), name + ": the reader decoded no image");
  return image;
}

// Whether the reader gives no picture for the file: it throws, finds no image
// or decodes none.
bool isRefused(const QString& directory, const std::string& name,
               const QByteArray& bytes) {
  writeBytes(directory, name, bytes);
  const QString path = QDir(directory).filePath(QString::fromStdString(name));
  try {
    TImageReaderP reader(TFilePath(path.toStdWString()));
    const TImageInfo* info = reader ? reader->getImageInfo() : nullptr;
    return !info || !reader->load();
  } catch (const TException&) {
    return true;
  }
}

TImageP openBmp(const QString& directory, const std::string& name,
                const PaletteBmp& bmp, int* samplesPerPixel,
                const TRect& region = TRect(), int shrink = 1) {
  writeBytes(directory, name, bmpBytes(bmp));
  const QString path = QDir(directory).filePath(QString::fromStdString(name));
  TImageReaderP reader(TFilePath(path.toStdWString()));
  const TImageInfo* info = reader ? reader->getImageInfo() : nullptr;
  require(info != nullptr, name + ": the reader found no image");
  *samplesPerPixel = info->m_samplePerPixel;
  if (!region.isEmpty()) reader->setRegion(region);
  reader->setShrink(shrink);
  const TImageP image = reader->load();
  require(bool(image), name + ": the reader decoded no image");
  return image;
}

// Every pixel of the opened image is the palette entry its index names. The
// raster's first row is the bottom row of the picture. A region and a shrink
// open the sampled part of the picture: the region cut to the picture, then
// every `shrink`-th pixel of it from its lower left corner.
void colourPaletteOpensWithItsColours(const QString& directory,
                                      const std::string& name,
                                      const PaletteBmp& bmp,
                                      const TRect& region = TRect(),
                                      int shrink          = 1) {
  int samples = 0;
  const TRasterImageP image =
      openBmp(directory, name, bmp, &samples, region, shrink);
  require(samples == 3, name + ": a coloured palette reports " +
                            std::to_string(samples) + " samples per pixel");
  const TRaster32P raster = image->getRaster();
  require(bool(raster), name + ": a coloured palette did not open as RGBA");
  const int width  = int(bmp.rows.front().size());
  const int height = int(bmp.rows.size());
  TRect window(0, 0, width - 1, height - 1);
  if (!region.isEmpty()) window *= region;
  window.x1 -= (window.x1 - window.x0) % shrink;
  window.y1 -= (window.y1 - window.y0) % shrink;
  require(raster->getLx() == (window.x1 - window.x0) / shrink + 1 &&
              raster->getLy() == (window.y1 - window.y0) / shrink + 1,
          name + ": the size is " + std::to_string(raster->getLx()) + " by " +
              std::to_string(raster->getLy()));
  for (int y = 0; y < raster->getLy(); ++y)
    for (int x = 0; x < raster->getLx(); ++x) {
      const int row           = height - 1 - (window.y0 + y * shrink);
      const int column        = window.x0 + x * shrink;
      const TPixel32 expected =
          bmp.table[size_t(bmp.rows[size_t(row)][size_t(column)])];
      const TPixel32 actual = raster->pixels(y)[x];
      require(actual.r == expected.r && actual.g == expected.g &&
                  actual.b == expected.b && actual.m == 255,
              name + ": pixel (" + std::to_string(x) + ", " +
                  std::to_string(y) + ") is " + std::to_string(actual.r) +
                  "," + std::to_string(actual.g) + "," +
                  std::to_string(actual.b) + " and not " +
                  std::to_string(expected.r) + "," +
                  std::to_string(expected.g) + "," +
                  std::to_string(expected.b));
    }
}

std::vector<TPixel32> sixteenColours() {
  std::vector<TPixel32> table;
  for (int i = 0; i < 16; ++i)
    table.push_back(TPixel32(i * 16, 255 - i * 9, (i * 53) % 256, 255));
  return table;
}

void eightBitPaletteWithItsEntriesOnly(const QString& directory) {
  PaletteBmp bmp;
  bmp.bitCount = 8;
  bmp.table    = {TPixel32(255, 0, 0), TPixel32(0, 255, 0),
                  TPixel32(0, 0, 255), TPixel32(255, 255, 255)};
  bmp.rows     = {{0, 1}, {2, 3}};
  colourPaletteOpensWithItsColours(directory, "entries4.bmp", bmp);
}

void eightBitPaletteWithAFullTable(const QString& directory) {
  PaletteBmp bmp;
  bmp.bitCount = 8;
  for (int i = 0; i < 256; ++i)
    bmp.table.push_back(TPixel32(i, (i * 7) % 256, 255 - i, 255));
  // A width of 3 leaves one byte of padding in every row.
  bmp.rows = {{0, 17, 255}, {128, 1, 99}, {254, 3, 200}};
  colourPaletteOpensWithItsColours(directory, "full256.bmp", bmp);
}

void fourBitPalette(const QString& directory) {
  PaletteBmp bmp;
  bmp.bitCount = 4;
  bmp.table    = sixteenColours();
  // A width of 5 leaves one byte of padding in every row.
  bmp.rows = {{0, 1, 2, 3, 4}, {15, 14, 13, 12, 11}, {5, 5, 9, 9, 0}};
  colourPaletteOpensWithItsColours(directory, "four.bmp", bmp);
  bmp.rows = {{0, 1, 2, 3, 4, 5, 6, 7}, {8, 9, 10, 11, 12, 13, 14, 15}};
  colourPaletteOpensWithItsColours(directory, "four8.bmp", bmp);
}

void oneBitPaletteWithColour(const QString& directory) {
  PaletteBmp bmp;
  bmp.bitCount = 1;
  bmp.table    = {TPixel32(200, 30, 30), TPixel32(30, 30, 200)};
  bmp.rows     = {{0, 1, 0, 1, 1, 0, 0, 1, 1, 0},
                  {1, 1, 1, 0, 0, 0, 1, 0, 1, 1}};
  colourPaletteOpensWithItsColours(directory, "one.bmp", bmp);
}

// A negative height stores the rows from the top down: the picture is the same
// as the bottom-up file of the same rows, whole, cut to a region and shrunk.
void topDownPalettesOpenTheSamePicture(const QString& directory) {
  PaletteBmp bmp;
  bmp.topDown  = true;
  bmp.bitCount = 8;
  for (int i = 0; i < 256; ++i)
    bmp.table.push_back(TPixel32(i, (i * 7) % 256, 255 - i, 255));
  bmp.rows = {{0, 17, 255, 3, 4},
              {128, 1, 99, 5, 6},
              {254, 3, 200, 7, 8},
              {9, 10, 11, 12, 13}};
  colourPaletteOpensWithItsColours(directory, "top8.bmp", bmp);
  colourPaletteOpensWithItsColours(directory, "top8region.bmp", bmp,
                                   TRect(1, 1, 3, 2));
  colourPaletteOpensWithItsColours(directory, "top8shrunk.bmp", bmp, TRect(),
                                   2);
  bmp.bitCount = 4;
  bmp.table    = sixteenColours();
  bmp.rows     = {{0, 1, 2, 3, 4}, {15, 14, 13, 12, 11}, {5, 5, 9, 9, 0}};
  colourPaletteOpensWithItsColours(directory, "top4.bmp", bmp);
  colourPaletteOpensWithItsColours(directory, "top4region.bmp", bmp,
                                   TRect(1, 0, 3, 1));
  bmp.bitCount = 1;
  bmp.table    = {TPixel32(200, 30, 30), TPixel32(30, 30, 200)};
  bmp.rows     = {{0, 1, 0, 1, 1, 0, 0, 1, 1, 0},
                  {1, 1, 1, 0, 0, 0, 1, 0, 1, 1}};
  colourPaletteOpensWithItsColours(directory, "top1.bmp", bmp);
}

// A run-length coded top-down bitmap is not valid: it is refused, not shown as
// a damaged picture.
void compressedTopDownIsRefused(const QString& directory) {
  PaletteBmp bmp;
  bmp.topDown     = true;
  bmp.bitCount    = 8;
  bmp.compression = 1;
  bmp.table       = {TPixel32(255, 0, 0), TPixel32(0, 255, 0)};
  bmp.rows        = {{0, 1}, {1, 0}};
  bmp.coded       = {2, 0, 0, 0, 2, 1, 0, 1};
  require(isRefused(directory, "coded_top.bmp", bmpBytes(bmp)),
          "a compressed top-down bitmap opened as a picture");
}

// A header larger than the Windows one begins with the Windows one's 40 bytes
// and holds more before the colour table: the OS/2 2.x header (64 bytes), the
// 52 and 56 byte ones, V4 and V5. The colour table, read from where the whole
// header ends, gives every pixel its palette colour.
void largerHeadersKeepTheirColourTable(const QString& directory) {
  for (int headerSize : {52, 56, 64, 108, 124}) {
    PaletteBmp bmp;
    bmp.headerSize = headerSize;
    bmp.bitCount   = 8;
    bmp.table      = {TPixel32(255, 0, 0), TPixel32(0, 255, 0),
                      TPixel32(0, 0, 255), TPixel32(255, 255, 255)};
    bmp.rows       = {{0, 1, 2}, {3, 2, 1}};
    colourPaletteOpensWithItsColours(
        directory, "header" + std::to_string(headerSize) + ".bmp", bmp);
  }
  PaletteBmp bmp;
  bmp.headerSize = 108;
  bmp.bitCount   = 4;
  bmp.table      = sixteenColours();
  bmp.rows       = {{0, 1, 2, 3, 4}, {15, 14, 13, 12, 11}};
  colourPaletteOpensWithItsColours(directory, "header108x4.bmp", bmp);
}

// The colour table of the 12 byte OS/2 core header holds three bytes per
// colour, not the four of a Windows header: read with four, every colour after
// the first is shifted into its neighbour's bytes and the pixel data starts
// late (W8-69). The table of a core header is always whole.
void coreHeaderColoursAreThreeBytes(const QString& directory) {
  PaletteBmp bmp;
  bmp.headerSize = 12;
  bmp.bitCount   = 8;
  for (int i = 0; i < 256; ++i)
    bmp.table.push_back(TPixel32(i, (i * 7) % 256, 255 - i, 255));
  bmp.rows = {{0, 17, 255}, {128, 1, 99}, {254, 3, 200}};
  colourPaletteOpensWithItsColours(directory, "core8.bmp", bmp);
  bmp.bitCount = 4;
  bmp.table    = sixteenColours();
  bmp.rows     = {{0, 1, 2, 3, 4}, {15, 14, 13, 12, 11}, {5, 5, 9, 9, 0}};
  colourPaletteOpensWithItsColours(directory, "core4.bmp", bmp);
  bmp.bitCount = 1;
  bmp.table    = {TPixel32(200, 30, 30), TPixel32(30, 30, 200)};
  bmp.rows     = {{0, 1, 0, 1, 1, 0, 0, 1, 1, 0}, {1, 1, 1, 0, 0, 0, 1, 0, 1, 1}};
  colourPaletteOpensWithItsColours(directory, "core1.bmp", bmp);
}

// A header size that is none of the sizes the reader knows is refused, not
// read as the 12 byte OS/2 header.
void unknownHeaderSizesAreRefused(const QString& directory) {
  for (int headerSize : {16, 20, 36, 44, 100, 200}) {
    PaletteBmp bmp;
    bmp.headerSize = headerSize;
    bmp.bitCount   = 8;
    bmp.table      = {TPixel32(255, 0, 0), TPixel32(0, 255, 0)};
    bmp.rows       = {{0, 1}, {1, 0}};
    const std::string name = "header" + std::to_string(headerSize) + ".bmp";
    require(isRefused(directory, name, bmpBytes(bmp)),
            name + ": a header size the reader does not know opened as a picture");
  }
}

// A bit depth and compression that no line reader decodes is refused; the
// reader used to keep the rows it had and hand them over as the picture.
void depthsWithoutAReaderAreRefused(const QString& directory) {
  struct Combination {
    int bitCount, compression;
  };
  const Combination none[] = {{8, 2}, {8, 3}, {4, 1}, {4, 3},
                              {2, 0}, {16, 1}, {16, 2}};
  for (const Combination& combination : none) {
    PaletteBmp bmp;
    bmp.bitCount    = combination.bitCount;
    bmp.compression = combination.compression;
    bmp.table       = {TPixel32(255, 0, 0), TPixel32(0, 255, 0)};
    bmp.rows        = {{0, 1}, {1, 0}};
    bmp.coded       = std::vector<unsigned char>(16, 0);
    const std::string name = "none" + std::to_string(combination.bitCount) +
                             "x" + std::to_string(combination.compression) +
                             ".bmp";
    require(isRefused(directory, name, bmpBytes(bmp)),
            name + ": a bit depth and compression with no reader opened");
  }
}

// An 8-bit file cut short in its pixel data opens: the pixels it lost are
// palette index 0, and none reads outside the palette.
void truncatedEightBitFileOpens(const QString& directory) {
  PaletteBmp bmp;
  bmp.bitCount = 8;
  bmp.table    = {TPixel32(255, 0, 0), TPixel32(0, 255, 0),
                  TPixel32(0, 0, 255), TPixel32(255, 255, 255)};
  bmp.rows     = {{1, 1, 1}, {2, 3, 2}, {3, 2, 3}};
  // Each row takes four bytes. The file holds the bottom row, the first byte
  // of the next, and nothing more.
  const QByteArray whole = bmpBytes(bmp);
  const int kept         = whole.size() - 12 + 5;
  int samples            = 0;
  const TRasterImageP image = openBytes(directory, "cut8.bmp",
                                        whole.left(kept), &samples);
  const TRaster32P raster = image->getRaster();
  require(bool(raster) && raster->getLx() == 3 && raster->getLy() == 3,
          "a cut 8-bit file did not open at its size");
  auto same = [](const TPixel32& a, const TPixel32& b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.m == b.m;
  };
  for (int x = 0; x < 3; ++x) {
    require(same(raster->pixels(0)[x], bmp.table[size_t(bmp.rows[2][size_t(x)])]),
            "the bottom row of a cut 8-bit file is not whole");
    require(same(raster->pixels(2)[x], bmp.table[0]),
            "a pixel past the end of a cut 8-bit file is not palette index 0");
  }
  require(same(raster->pixels(1)[0], bmp.table[size_t(bmp.rows[1][0])]),
          "the pixel kept of a cut row is wrong");
  require(same(raster->pixels(1)[1], bmp.table[0]) &&
              same(raster->pixels(1)[2], bmp.table[0]),
          "a pixel past the end of a cut 8-bit file is not palette index 0");
}

// A 16-bit bit-field bitmap holds its channel masks right after the 40 byte
// header, or inside a larger one. The same two pixels of pure 5-6-5 green
// open the same either way: no red, which a 5-5-5 reading would leave.
void bitFieldMasksOfALargerHeader(const QString& directory) {
  for (int headerSize : {40, 108, 124}) {
    QByteArray bytes("BM");
    const int masksAfter = headerSize == 40 ? 12 : 0;
    const int offset     = 14 + headerSize + masksAfter;
    putLittleEndian(bytes, std::uint32_t(offset + 4), 4);
    putLittleEndian(bytes, 0, 4);
    putLittleEndian(bytes, std::uint32_t(offset), 4);
    putLittleEndian(bytes, std::uint32_t(headerSize), 4);
    putLittleEndian(bytes, 2, 4);  // width
    putLittleEndian(bytes, 1, 4);  // height
    putLittleEndian(bytes, 1, 2);
    putLittleEndian(bytes, 16, 2);
    putLittleEndian(bytes, 3, 4);  // BI_BITFIELDS
    putLittleEndian(bytes, 4, 4);
    putLittleEndian(bytes, 2835, 4);
    putLittleEndian(bytes, 2835, 4);
    putLittleEndian(bytes, 0, 4);
    putLittleEndian(bytes, 0, 4);
    // the masks: red, green, blue
    putLittleEndian(bytes, 0xF800, 4);
    putLittleEndian(bytes, 0x07E0, 4);
    putLittleEndian(bytes, 0x001F, 4);
    bytes.append(QByteArray(headerSize - 40 - (headerSize == 40 ? 0 : 12), '\0'));
    putLittleEndian(bytes, 0x07E0, 2);
    putLittleEndian(bytes, 0x07E0, 2);
    int samples = 0;
    const std::string name = "bitfields" + std::to_string(headerSize) + ".bmp";
    const TRasterImageP image = openBytes(directory, name, bytes, &samples);
    const TRaster32P raster   = image->getRaster();
    require(bool(raster) && raster->getLx() == 2,
            name + ": the bit-field bitmap did not open at its size");
    for (int x = 0; x < 2; ++x) {
      const TPixel32 pixel = raster->pixels(0)[x];
      require(pixel.r == 0 && pixel.g == 255 && pixel.b == 0,
              name + ": the masks were not read as 5-6-5: " +
                  std::to_string(pixel.r) + "," + std::to_string(pixel.g) +
                  "," + std::to_string(pixel.b));
    }
  }
}

// Run-length coded rows: encoded runs, absolute runs with their padding, an end
// of line, a delta that moves down and leaves blank rows, and the end of the
// bitmap. The picture's rows are listed top first; the codes run bottom first.
void runLengthCodedPalettes(const QString& directory) {
  PaletteBmp bmp;
  bmp.bitCount    = 4;
  bmp.compression = 2;
  bmp.table       = sixteenColours();
  bmp.rows        = {{0, 0, 0, 0, 6, 10},
                     {9, 9, 0, 0, 0, 0},
                     {1, 2, 3, 4, 5, 7},
                     {3, 5, 3, 5, 3, 5}};
  bmp.coded       = {0x06, 0x35, 0x00, 0x00,              // 3,5 three times
                     0x00, 0x05, 0x12, 0x34, 0x50, 0x00,  // 1 to 5 and padding
                     0x01, 0x70, 0x00, 0x00,              // 7
                     0x02, 0x99, 0x00, 0x02, 0x02, 0x01,  // 9,9; delta 2, 1
                     0x02, 0x6a, 0x00, 0x01};             // 6,10; the end
  colourPaletteOpensWithItsColours(directory, "rle4.bmp", bmp);
  colourPaletteOpensWithItsColours(directory, "rle4region.bmp", bmp,
                                   TRect(1, 1, 4, 3));
  colourPaletteOpensWithItsColours(directory, "rle4shrunk.bmp", bmp, TRect(),
                                   2);

  // A delta of two rows leaves one blank row and starts the next at its column.
  bmp.rows  = {{0, 0, 0, 4, 5, 4}, {0, 0, 0, 0, 0, 0}, {1, 2, 1, 0, 0, 0}};
  bmp.coded = {0x03, 0x12, 0x00, 0x02, 0x00, 0x02, 0x03, 0x45, 0x00, 0x01};
  colourPaletteOpensWithItsColours(directory, "rle4blank.bmp", bmp);

  bmp.bitCount    = 8;
  bmp.compression = 1;
  bmp.rows  = {{4, 4, 4, 4, 4, 4}, {1, 2, 3, 15, 15, 15}, {7, 7, 7, 7, 10, 11}};
  // An absolute run holds three pixels or more (00 02 is a delta), so the two
  // single pixels 10 and 11 are runs of one.
  bmp.coded = {0x04, 0x07, 0x01, 0x0a, 0x01, 0x0b, 0x00, 0x00,  // 7 x4, 10, 11
               0x00, 0x03, 0x01, 0x02, 0x03, 0x00, 0x03, 0x0f, 0x00, 0x00,
               0x06, 0x04, 0x00, 0x01};                        // 4 x6; the end
  colourPaletteOpensWithItsColours(directory, "rle8.bmp", bmp);
  colourPaletteOpensWithItsColours(directory, "rle8shrunk.bmp", bmp, TRect(),
                                   2);

  // Runs longer than the row stop at its end instead of running past it.
  bmp.rows  = {{5, 5, 5, 5, 5, 5}, {1, 2, 3, 4, 5, 6}, {6, 6, 6, 6, 6, 6}};
  bmp.coded = {0xff, 0x06, 0x00, 0x00,
               0x00, 0x08, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
               0x00, 0x00, 0xff, 0x05, 0x00, 0x01};
  colourPaletteOpensWithItsColours(directory, "rle8long.bmp", bmp);
}

// A grey palette still opens as a greymap whose values are the palette's
// grey levels, as it did before.
void greyPaletteStillOpensAsAGreymap(const QString& directory) {
  PaletteBmp bmp;
  bmp.bitCount = 8;
  bmp.table    = {TPixel32(0, 0, 0), TPixel32(85, 85, 85),
                  TPixel32(170, 170, 170), TPixel32(255, 255, 255)};
  bmp.rows     = {{0, 1}, {2, 3}};
  int samples  = 0;
  const TRasterImageP image = openBmp(directory, "grey.bmp", bmp, &samples);
  require(samples == 1, "a grey palette reports " + std::to_string(samples) +
                            " samples per pixel");
  const TRasterGR8P raster = image->getRaster();
  require(bool(raster), "a grey palette did not open as a greymap");
  const TPixelGR8* bottom = raster->pixels(0);
  const TPixelGR8* top    = raster->pixels(1);
  require(bottom[0].value == 170 && bottom[1].value == 255 &&
              top[0].value == 0 && top[1].value == 85,
          "the greymap values are not the palette's grey levels");
}

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  int failures = 0;
  try {
    QTemporaryDir storage;
    require(storage.isValid(), "cannot create a temporary directory");
    const QString stuff = QDir(storage.path()).filePath("stuff");
    require(
        QDir().mkpath(QDir(stuff).filePath("profiles/layouts/rooms/Default")),
        "cannot create the stuff directory");
    TEnv::setStuffDir(TFilePath(stuff.toStdWString()));
    // BMP and JPEG are defined by the standard formats, not by initImageIo
    Tiio::defineStd();
    initImageIo();
    eightBitPaletteWithItsEntriesOnly(storage.path());
    eightBitPaletteWithAFullTable(storage.path());
    fourBitPalette(storage.path());
    oneBitPaletteWithColour(storage.path());
    greyPaletteStillOpensAsAGreymap(storage.path());
    topDownPalettesOpenTheSamePicture(storage.path());
    compressedTopDownIsRefused(storage.path());
    runLengthCodedPalettes(storage.path());
    largerHeadersKeepTheirColourTable(storage.path());
    coreHeaderColoursAreThreeBytes(storage.path());
    unknownHeaderSizesAreRefused(storage.path());
    depthsWithoutAReaderAreRefused(storage.path());
    truncatedEightBitFileOpens(storage.path());
    bitFieldMasksOfALargerHeader(storage.path());
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    ++failures;
  } catch (const TException& error) {
    std::cerr << "FAIL: " << ::to_string(error.getMessage()) << std::endl;
    ++failures;
  }
  std::cout << (failures ? "bmppalette: FAILED" : "bmppalette: PASS")
            << std::endl;
  return failures ? 1 : 0;
}
