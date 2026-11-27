// SPDX-License-Identifier: BSD-3-Clause

// A palette BMP (1, 4 or 8 bits per pixel) opens with the colours of its
// palette. The image reader loaded every palette BMP as a greymap taken from
// the red channel of the palette's colours, so a red, green, blue, white
// palette opened as grey levels that kept only the red of each entry. A BMP
// whose palette is grey still opens as a greymap. A 4-bit BMP also read one
// byte per pixel, so every row after the first was shifted.
//
// The test writes palette BMPs byte by byte, opens them with the native image
// reader and compares every pixel with the palette entry its index names.

#include "tconvert.h"
#include "tenv.h"
#include "texception.h"
#include "timage_io.h"
#include "timageinfo.h"
#include "tiio.h"
#include "tnzimage.h"
#include "trasterimage.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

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
};

QByteArray bmpBytes(const PaletteBmp& bmp) {
  const int width       = int(bmp.rows.front().size());
  const int height      = int(bmp.rows.size());
  const int rowBytes    = (width * bmp.bitCount + 7) / 8;
  const int paddedBytes = (rowBytes + 3) & ~3;
  QByteArray pixels;
  for (int y = height - 1; y >= 0; --y) {  // BMP rows run bottom to top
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
  QByteArray table;
  for (const TPixel32& colour : bmp.table) {
    table.append(char(colour.b));
    table.append(char(colour.g));
    table.append(char(colour.r));
    table.append('\0');
  }
  const bool fullTable = int(bmp.table.size()) == (1 << bmp.bitCount);
  const int offset     = 14 + 40 + int(table.size());
  QByteArray bytes("BM");
  putLittleEndian(bytes, std::uint32_t(offset + pixels.size()), 4);
  putLittleEndian(bytes, 0, 4);
  putLittleEndian(bytes, std::uint32_t(offset), 4);
  putLittleEndian(bytes, 40, 4);
  putLittleEndian(bytes, std::uint32_t(width), 4);
  putLittleEndian(bytes, std::uint32_t(height), 4);
  putLittleEndian(bytes, 1, 2);
  putLittleEndian(bytes, std::uint32_t(bmp.bitCount), 2);
  putLittleEndian(bytes, 0, 4);
  putLittleEndian(bytes, std::uint32_t(pixels.size()), 4);
  putLittleEndian(bytes, 2835, 4);
  putLittleEndian(bytes, 2835, 4);
  putLittleEndian(bytes, fullTable ? 0 : std::uint32_t(bmp.table.size()), 4);
  putLittleEndian(bytes, 0, 4);
  return bytes + table + pixels;
}

TImageP openBmp(const QString& directory, const std::string& name,
                const PaletteBmp& bmp, int* samplesPerPixel) {
  const QString path = QDir(directory).filePath(QString::fromStdString(name));
  QFile file(path);
  require(file.open(QIODevice::WriteOnly), name + ": cannot write the file");
  file.write(bmpBytes(bmp));
  file.close();
  TImageReaderP reader(TFilePath(path.toStdWString()));
  const TImageInfo* info = reader ? reader->getImageInfo() : nullptr;
  require(info != nullptr, name + ": the reader found no image");
  *samplesPerPixel = info->m_samplePerPixel;
  const TImageP image = reader->load();
  require(bool(image), name + ": the reader decoded no image");
  return image;
}

// Every pixel of the opened image is the palette entry its index names. The
// raster's first row is the bottom row of the picture.
void colourPaletteOpensWithItsColours(const QString& directory,
                                      const std::string& name,
                                      const PaletteBmp& bmp) {
  int samples = 0;
  const TRasterImageP image = openBmp(directory, name, bmp, &samples);
  require(samples == 3, name + ": a coloured palette reports " +
                            std::to_string(samples) + " samples per pixel");
  const TRaster32P raster = image->getRaster();
  require(bool(raster), name + ": a coloured palette did not open as RGBA");
  const int height = int(bmp.rows.size());
  require(raster->getLx() == int(bmp.rows.front().size()) &&
              raster->getLy() == height,
          name + ": the size changed");
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < raster->getLx(); ++x) {
      const TPixel32 expected =
          bmp.table[size_t(bmp.rows[size_t(height - 1 - y)][size_t(x)])];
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
    initImageIo();
    eightBitPaletteWithItsEntriesOnly(storage.path());
    eightBitPaletteWithAFullTable(storage.path());
    fourBitPalette(storage.path());
    oneBitPaletteWithColour(storage.path());
    greyPaletteStillOpensAsAGreymap(storage.path());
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
