// SPDX-License-Identifier: BSD-3-Clause

// Exercise the public factories without installing any external codecs.
#include "tenv.h"
#include "texception.h"
#include "tiio.h"
#include "timage_io.h"
#include "tnzimage.h"
#include "toonz/preferences.h"
#include "toonz/toonzfolders.h"
#include "tproperty.h"
#include "trasterimage.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <iostream>
#include <memory>
#include <stdexcept>

namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

void checkFailedSave(const QString& path, const TImageP& image) {
  const QByteArray original("existing drawing");
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) &&
              file.write(original) == original.size(),
          "Cannot prepare the existing drawing");
  file.close();

  bool failed = false;
  try {
    TImageWriterP(TFilePath(path))->save(image);
  } catch (const TException& error) {
    failed = QString::fromStdWString(error.getMessage()).contains("JPEG XL");
  }
  require(failed, "Missing tools should report a JPEG XL error");
  require(file.open(QIODevice::ReadOnly) && file.readAll() == original,
          "Failed export damaged the existing drawing");
}

void checkPng(const QString& path, const TImageP& image) {
  const TFilePath png(path);
  TImageWriterP(png)->save(image);
  const TRasterImageP loaded = TImageReaderP(png)->load();
  require(!!loaded, "Cannot read the native PNG");
  const TRaster32P pixels = loaded->getRaster();
  require(pixels && pixels->getLx() == 2 && pixels->getLy() == 2 &&
              pixels->pixels(0)[0] == TPixel32(12, 34, 56, 255) &&
              pixels->pixels(1)[1] == TPixel32(0, 0, 0, 0),
          "PNG color or transparency changed");
}

// When a matched set of tools is supplied, exercise both external helpers
// and the real PNG staging codec, including the properties used on resave.
void checkRoundTrip(const TFilePath& path) {
  TRaster64P pixels(2, 2);
  pixels->clear();
  pixels->pixels(0)[0] = TPixel64(12345, 45678, 3210, 65535);
  pixels->pixels(1)[1] = TPixel64(0, 1234, 0, 24567);
  TRasterImageP image(pixels);
  image->setDpi(72.5, 144.25);
  std::unique_ptr<TPropertyGroup> props(Tiio::makeWriterProperties("jxl"));
  auto* depth =
      dynamic_cast<TEnumProperty*>(props->getProperty("Bits Per Pixel"));
  require(depth != nullptr, "Missing bit depth option");
  depth->setValue(L"64(RGBM)");
  TImageWriterP writer(path);
  writer->setProperties(props.get());
  writer->save(image);

  TImageReaderP reader(path);
  reader->enable16BitRead(true);
  const TImageInfo* info = reader->getImageInfo();
  require(info && info->m_bitsPerSample == 16 && info->m_dpix == 72.5 &&
              info->m_dpiy == 144.25 && info->m_properties,
          "JPEG XL depth, DPI or level properties changed");
  auto* savedDepth = dynamic_cast<TEnumProperty*>(
      info->m_properties->getProperty("Bits Per Pixel"));
  require(savedDepth && savedDepth->getValue() == L"64(RGBM)",
          "Save Level would lose 16-bit depth");
  const TRasterImageP loaded = reader->load();
  require(!!loaded, "Cannot read the exported JPEG XL image");
  const TRaster64P actual = loaded->getRaster();
  require(actual && actual->getSize() == pixels->getSize() &&
              actual->pixels(0)[0] == pixels->pixels(0)[0] &&
              actual->pixels(1)[1] == pixels->pixels(1)[1],
          "JPEG XL changed 16-bit pixels or transparency");
}

}  // namespace

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  QStandardPaths::setTestModeEnabled(true);
  try {
    QTemporaryDir root;
    require(root.isValid(), "Cannot create test storage");
    const QDir dir(root.path());
    const QString stuff = dir.filePath("stuff");
    require(QDir().mkpath(stuff + "/profiles/layouts/rooms/Default") &&
                QDir().mkpath(stuff + "/config"),
            "Cannot prepare private preferences");
    require(TEnv::setArgPathValue(TEnv::getRootVarName(), stuff.toStdString()),
            "Cannot set the test root");
    TEnv::setApplicationFullName("tiio_jxl_test");
    const TFilePath settings = ToonzFolder::getMyModuleDir();
    require(TFilePath(stuff).isAncestorOf(settings) &&
                QDir().mkpath(settings.getQString()),
            "Cannot isolate the settings folder");
    auto* prefs = Preferences::instance();
    require(!prefs->isJxlExperimentalEnabled(), "JXL routing must be opt-in");
    prefs->setValue(jxlPath, root.path(), false);
    prefs->setValue(ffmpegPath, root.path(), false);
    initImageIo(true);

    std::unique_ptr<Tiio::Reader> reader(Tiio::makeReader("jxl"));
    std::unique_ptr<Tiio::Writer> writer(Tiio::makeWriter("jxl"));
    std::unique_ptr<TPropertyGroup> props(Tiio::makeWriterProperties("jxl"));
    require(reader && writer && props && props->getProperty("Bits Per Pixel") &&
                props->getProperty("Alpha Channel") &&
                props->getProperty("Effort"),
            "JPEG XL registration or output options missing");

    TRaster32P raster(2, 2);
    raster->clear();
    raster->pixels(0)[0] = TPixel32(12, 34, 56, 255);
    TRasterImageP image(raster);
    checkFailedSave(dir.filePath("existing drawing.jxl"), image);
    checkFailedSave(dir.filePath("disabled.ppm"), image);
    checkPng(dir.filePath("native.png"), image);
    prefs->setValue(jxlExperimental, true, false);
    checkPng(dir.filePath("fallback.png"), image);
    if (app.arguments().size() == 2) {
      prefs->setValue(jxlExperimental, false, false);
      prefs->setValue(jxlPath, app.arguments().at(1), false);
      checkRoundTrip(TFilePath(dir.filePath("round trip.0001.jxl")));
    }
    return 0;
  } catch (const TException& error) {
    std::cerr << QString::fromStdWString(error.getMessage()).toStdString()
              << '\n';
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
  }
  return 1;
}
