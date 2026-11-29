// SPDX-License-Identifier: BSD-3-Clause

// A scanned black-and-white image is written with the one-bit choice of the
// writer's "Bits Per Pixel" property. The two places that chose it took the
// third entry of the property's range, which is the TIFF writer's " 1(BW)" and
// nothing else: the BMP writer offers two entries, so its third was past the
// end of the range. Tiio::selectBlackAndWhite finds the one-bit entry by its
// value, and leaves the property as it is for a format that has none.
//
// This test selects the choice on the writer properties of each format that
// has a "Bits Per Pixel" property, and writes a scanned black-and-white image
// as a BMP and as a TGA.

#include "tenv.h"
#include "texception.h"
#include "timage_io.h"
#include "tiio.h"
#include "tiio_std.h"
#include "tnzimage.h"
#include "tproperty.h"
#include "trasterimage.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

std::unique_ptr<TPropertyGroup> writerProperties(const std::string& format) {
  return std::unique_ptr<TPropertyGroup>(Tiio::makeWriterProperties(format));
}

TEnumProperty* bitsPerPixel(TPropertyGroup& group) {
  return dynamic_cast<TEnumProperty*>(group.getProperty("Bits Per Pixel"));
}

void tiffHasAOneBitChoice() {
  auto group = writerProperties("tif");
  TEnumProperty* bits = bitsPerPixel(*group);
  require(bits != nullptr, "the TIFF writer has no Bits Per Pixel property");
  bits->setValue(bits->getRange().front());
  require(Tiio::selectBlackAndWhite(bits),
          "the TIFF writer's one-bit choice was not found");
  require(bits->getValue() == L" 1(BW)",
          "the TIFF writer's one-bit choice was not selected");
  std::cout << "  tif: the one-bit choice is selected" << std::endl;
}

void otherFormatsAreLeftAlone() {
  for (const char* format : {"bmp", "tga", "exr", "sgi"}) {
    auto group = writerProperties(format);
    TEnumProperty* bits = bitsPerPixel(*group);
    if (!bits) continue;
    const std::wstring before = bits->getValue();
    require(!Tiio::selectBlackAndWhite(bits),
            std::string(format) + " has no one-bit choice but one was found");
    require(bits->getValue() == before,
            std::string(format) + ": the property changed without a choice");
  }
  require(!Tiio::selectBlackAndWhite(nullptr), "a null property was selected");
  std::cout << "  bmp, tga, exr, sgi: left as they are" << std::endl;
}

void scannedBlackAndWhiteIsWritten(const QString& directory) {
  for (const char* format : {"bmp", "tga"}) {
    TRaster32P raster(8, 8);
    raster->fill(TPixel32::White);
    TRasterImageP image(raster);
    image->setScanBWFlag(true);

    const QString file =
        QDir(directory).filePath(QString("scan.") + format);
    TImageWriterP writer(TFilePath(file.toStdWString()));
    auto group = writerProperties(format);
    writer->setProperties(group.get());
    writer->save(TImageP(image));
    require(QFileInfo(file).size() > 0,
            std::string(format) + ": the scanned image was not written");
  }
  std::cout << "  bmp, tga: a scanned black-and-white image is written"
            << std::endl;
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
    tiffHasAOneBitChoice();
    otherFormatsAreLeftAlone();
    scannedBlackAndWhiteIsWritten(storage.path());
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    ++failures;
  } catch (const TException& error) {
    std::cerr << "FAIL: " << ::to_string(error.getMessage()) << std::endl;
    ++failures;
  }
  std::cout << (failures ? "bitsperpixel: FAILED" : "bitsperpixel: PASS")
            << std::endl;
  return failures ? 1 : 0;
}
