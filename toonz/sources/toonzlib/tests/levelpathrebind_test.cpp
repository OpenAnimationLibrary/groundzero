// SPDX-License-Identifier: BSD-3-Clause

// TXshSimpleLevel::setPath(path, true) keeps the frames and gives them a new
// path. The loader that setFrame bound to a frame the first time stayed bound
// with the old path: a frame whose image was dropped from the image cache,
// after the level was made local or relinked, reloaded from the file the level
// no longer reads. setFrame now binds a loader with the level's path when the
// bound one holds another.
//
// This test loads two frames of a level from one folder, moves the level to a
// second folder that holds other pixels with setPath(path, true), gives the
// frames their images with setFrame as a caller that keeps the images does,
// drops them from the cache, and checks that the frames reload from the second
// folder.

#include "toonz/levelproperties.h"
#include "toonz/preferences.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "tconvert.h"
#include "tenv.h"
#include "texception.h"
#include "tfilepath.h"
#include "timage.h"
#include "tnzimage.h"
#include "trasterimage.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

void put16(QByteArray& out, int value) {
  out.append(char(value & 0xff));
  out.append(char((value >> 8) & 0xff));
}

void put32(QByteArray& out, int value) {
  put16(out, value & 0xffff);
  put16(out, (value >> 16) & 0xffff);
}

void entry(QByteArray& out, int tag, int type, int count, int value) {
  put16(out, tag);
  put16(out, type);
  put32(out, count);
  if (type == 3 && count == 1) {
    put16(out, value);
    put16(out, 0);
  } else {
    put32(out, value);
  }
}

// A little-endian, uncompressed, 8-bit, interleaved RGBA TIFF of pixels that
// hold one value in every sample
QByteArray makeTiff(int width, int height, int value) {
  const int samples   = 4;
  const int entries   = 11;
  const int bitsAt    = 8 + 2 + 12 * entries + 4;
  const int dataAt    = bitsAt + 2 * samples;
  const int dataBytes = width * height * samples;
  QByteArray out;
  out.append("II");
  put16(out, 42);
  put32(out, 8);
  put16(out, entries);
  entry(out, 256, 3, 1, width);
  entry(out, 257, 3, 1, height);
  entry(out, 258, 3, samples, bitsAt);
  entry(out, 259, 3, 1, 1);
  entry(out, 262, 3, 1, 2);
  entry(out, 273, 4, 1, dataAt);
  entry(out, 277, 3, 1, samples);
  entry(out, 278, 3, 1, height);
  entry(out, 279, 4, 1, dataBytes);
  entry(out, 284, 3, 1, 1);
  // The extra sample is unassociated alpha
  put16(out, 338);
  put16(out, 3);
  put32(out, samples - 3);
  put16(out, 2);
  put16(out, 0);
  put32(out, 0);
  for (int sample = 0; sample < samples; ++sample) put16(out, 8);
  out.append(QByteArray(dataBytes, char(value)));
  return out;
}

void writeFrames(const QString& dir, int value) {
  require(QDir().mkpath(dir), "cannot create " + dir.toStdString());
  for (int frame = 1; frame <= 2; ++frame) {
    QFile file(QDir(dir).filePath(
        QString("look.%1.tif").arg(frame, 4, 10, QChar('0'))));
    const QByteArray bytes = makeTiff(2, 2, value);
    require(file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
                file.write(bytes) == bytes.size(),
            "cannot write a frame in " + dir.toStdString());
  }
}

TFilePath levelPath(const QString& dir) {
  return TFilePath(QDir(dir).filePath("look..tif").toStdWString());
}

TXshSimpleLevel* loadLevel(ToonzScene& scene, const QString& dir) {
  auto* level = new TXshSimpleLevel(L"look");
  level->setScene(&scene);
  level->setType(OVL_XSHLEVEL);
  level->setPath(levelPath(dir), true);
  level->load();
  require(level->getFrameCount() == 2,
          "the level did not load its two frames from " + dir.toStdString());
  return level;
}

TPixel32 firstPixel(const TImageP& image) {
  TRasterImageP raster(image);
  require(bool(raster) && bool(raster->getRaster()),
          "a frame did not come back as a raster image");
  TRaster32P pixels = raster->getRaster();
  require(bool(pixels), "a frame is not 32-bit");
  return pixels->pixels(0)[0];
}

void reloadsFromTheNewPath(ToonzScene& scene, const QString& before,
                           const QString& after) {
  TXshSimpleLevel* from = loadLevel(scene, before);
  TXshSimpleLevel* to   = loadLevel(scene, after);
  const TFrameId first(1), second(2);
  const TPixel32 old1 = firstPixel(from->getFrame(first, false));
  const TPixel32 new1 = firstPixel(to->getFrame(first, false));
  const TPixel32 new2 = firstPixel(to->getFrame(second, false));
  require(old1 != new1, "the two folders hold the same pixels");

  // The caller keeps the images it holds, as the make-local and relink
  // operations do: it moves the level, then gives each frame its image back
  TImageP held1 = from->getFrame(first, false)->cloneImage();
  TImageP held2 = from->getFrame(second, false)->cloneImage();
  from->setPath(levelPath(after), true);
  from->setFrame(first, held1);
  from->setFrame(second, held2);

  // The images are dropped from the cache, so that the next read loads them
  from->invalidateFrame(first);
  from->invalidateFrame(second);
  require(firstPixel(from->getFrame(first, false)) == new1,
          "frame 1 reloaded from the old path");
  require(firstPixel(from->getFrame(second, false)) == new2,
          "frame 2 reloaded from the old path");
  std::cout << "  frames reload from the level's new path" << std::endl;
  from->release();
  to->release();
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
    ToonzScene scene;
    TProjectManager::instance()->initializeScene(&scene);
    const QString before = QDir(storage.path()).filePath("before");
    const QString after  = QDir(storage.path()).filePath("after");
    writeFrames(before, 200);
    writeFrames(after, 40);
    reloadsFromTheNewPath(scene, before, after);
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    ++failures;
  } catch (const TException& error) {
    std::cerr << "FAIL: " << ::to_string(error.getMessage()) << std::endl;
    ++failures;
  }
  std::cout << (failures ? "levelpathrebind: FAILED" : "levelpathrebind: PASS")
            << std::endl;
  return failures ? 1 : 0;
}
