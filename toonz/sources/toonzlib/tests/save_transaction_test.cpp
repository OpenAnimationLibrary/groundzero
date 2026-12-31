// SPDX-License-Identifier: BSD-3-Clause

// Exercise real save failures and retries using replacement collisions and
// serialization failures, without relying on permissions or a full test disk.
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/txsheet.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshleveltypes.h"
#include "toonz/levelproperties.h"
#include "toonz/preferences.h"
#include "toonz/studiopalette.h"
#include "tenv.h"
#include "texception.h"
#include "timagecache.h"
#include "tnzimage.h"
#include "tpalette.h"
#include "tcolorstyles.h"
#include "tsimplecolorstyles.h"
#include "tstream.h"
#include "tthread.h"
#include "ttoonzimage.h"
#include "trop.h"
#include "timage_io.h"
#include "tlevel_io.h"
#include "toonz/fill.h"
#include "toonz/toonzimageutils.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QXmlStreamReader>

#include <iostream>
#include <stdexcept>
#include <utility>

namespace {

void require(bool value, const char *message) {
  if (!value) throw std::runtime_error(message);
}

TFilePath pathOf(const QString &path) { return TFilePath(path); }

QByteArray bytesOf(const QString &path) {
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "cannot read test file");
  return file.readAll();
}

bool sameFileNames(const QStringList &left, const QStringList &right) {
  // Qt 5's QList equality uses stdext iterators removed by newer MSVC versions.
  if (left.size() != right.size()) return false;
  for (int i = 0; i < left.size(); ++i) {
    if (left.at(i) != right.at(i)) return false;
  }
  return true;
}

void blockDestination(const QString &path) {
  require(QDir().mkpath(path), "cannot create blocking directory");
  QFile marker(QDir(path).filePath("keep"));
  require(marker.open(QIODevice::WriteOnly), "cannot create directory marker");
  require(marker.write("keep") == 4, "cannot write directory marker");
}

void sceneFailureAndRetry(const QDir &dir, bool untitled, bool child) {
  ToonzScene scene;
  TProjectManager::instance()->initializeScene(&scene);
  if (!untitled) scene.setScenePath(pathOf(dir.filePath("original.tnz")));
  const TFilePath original = scene.getScenePath();
  const TFilePath alias("$scenefolder/levels/drawing.tlv");
  const TFilePath originalResource = scene.decodeFilePath(alias);
  const QString name = QString("scene-%1-%2.tnz").arg(untitled).arg(child);
  TFilePath destination = pathOf(dir.filePath(name));
  blockDestination(destination.getQString());

  bool rejected = false;
  try {
    // Skip icons: this checks persistence without an OpenGL context.
    scene.save(destination, child ? scene.getTopXsheet() : nullptr, false);
  } catch (const TException &) {
    rejected = true;
  }
  require(rejected, "scene replacement failure was not reported");
  require(scene.getScenePath() == original, "failed save changed scene path");
  require(scene.isUntitled() == untitled, "failed save changed untitled state");
  require(scene.decodeFilePath(alias) == originalResource,
          "failed save redirected scene-folder resources");
  require(bytesOf(QDir(destination.getQString()).filePath("keep")) == "keep",
          "failed replacement changed the existing destination");

  require(QDir(destination.getQString()).removeRecursively(),
          "cannot remove blocking directory");
  scene.save(destination, child ? scene.getTopXsheet() : nullptr, false);
  require(scene.getScenePath() == (child ? original : destination),
          "successful save committed the wrong scene path");
  require(scene.isUntitled() == (child && untitled),
          "successful save committed the wrong untitled state");
  ToonzScene reopened;
  reopened.loadTnzFile(destination);
}

// W6X-1: exporting a sub-xsheet does not save the open scene, so it must not
// record the current version as the open scene's saved version.
void subXsheetExportKeepsSavedVersion(const QDir &dir) {
  ToonzScene scene;
  TProjectManager::instance()->initializeScene(&scene);
  scene.setScenePath(pathOf(dir.filePath("version.tnz")));
  const VersionNumber before(1, 2);
  scene.setVersionNumber(before);

  TFilePath exported = pathOf(dir.filePath("version-sub.tnz"));
  scene.save(exported, scene.getTopXsheet(), false);
  require(scene.getVersionNumber() == before,
          "a sub-xsheet export changed the open scene's saved version");

  TFilePath whole = pathOf(dir.filePath("version-whole.tnz"));
  scene.save(whole, nullptr, false);
  require(scene.getVersionNumber() != before,
          "a scene save did not record the saved version");
}

// W8-57: a scene that was neither loaded nor saved has no saved version, and
// a scene cleared for a new one does not keep the version of the file it held.
void newSceneHasNoSavedVersion(const QDir &dir) {
  const VersionNumber none(0, 0);
  ToonzScene scene;
  require(scene.getVersionNumber() == none,
          "a new scene reports a saved version");

  scene.setScenePath(pathOf(dir.filePath("cleared.tnz")));
  scene.setVersionNumber(VersionNumber(1, 2));
  scene.clear();
  require(scene.getVersionNumber() == none,
          "a cleared scene kept the version of its file");

  TProjectManager::instance()->initializeScene(&scene);
  scene.setScenePath(pathOf(dir.filePath("noversion.tnz")));
  scene.save(pathOf(dir.filePath("noversion.tnz")), nullptr, false);
  require(scene.getVersionNumber() == ToonzScene::currentVersionNumber(),
          "a saved scene does not report the current version");
}

void inkMaskRoundTrip(const QDir &dir) {
  const auto path = pathOf(dir.filePath("masked.tlv"));
  TPaletteP palette(new TPalette);
  TRasterCM32P raster(16, 16);
  raster->clear();
  TToonzImageP drawing(raster, raster->getBounds());
  drawing->setPalette(palette.getPointer());
  drawing->setDpi(72, 72);

  TToonzImage::InkMask mask;
  for (int y = 0; y < 16; ++y) {
    raster->pixels(y)[8] = TPixelCM32(1, 0, 0);
    mask.push_back({8, y, 1, 0, true});
  }
  raster->pixels(4)[9] = TPixelCM32(1, 0, 181);
  mask.push_back({9, 4, 1, 181, false});
  drawing->setInkMask(mask);
  drawing->setSavebox(TRect());
  mask = drawing->inkMask();
  require(mask.size() == 17 && drawing->getSavebox().contains(TPoint(8, 15)),
          "fully masked ink lost its savebox");
  // Resize and clip through the same path used by Canvas Size.
  {
    TRasterCM32P cropped(12, 8);
    cropped->clear();
    const TPoint offset(-5, -2);
    cropped->copy(drawing->getRaster(), offset);
    TToonzImageP resized(cropped, TRect());
    ToonzImageUtils::copyInkMask(resized, drawing, offset);
    require(resized->inkMask().size() == 9 &&
                resized->getSavebox().contains(TPoint(3, 7)) &&
                resized->inkRaster()->pixels(2)[4] == TPixelCM32(1, 0, 181),
            "canvas crop detached recoverable ink from its pixel");
  }
  auto write = [&](const TToonzImageP &frame) {
    TLevelWriterP writer(path);
    writer->getFrameWriter(TFrameId(1))->save(TImageP(frame.getPointer()));
  };
  auto read = [&]() -> TToonzImageP {
    TLevelReaderP reader(path);
    reader->loadInfo();
    return reader->getFrameReader(TFrameId(1))->load();
  };
  write(drawing);
  // Preserve a second, fully masked drawing while replacing the first,
  // including when the replacement no longer needs a mask extension.
  const auto otherMask = drawing->inkMask();
  {
    TLevelWriterP writer(path);
    writer->getFrameWriter(TFrameId(5))->save(TImageP(drawing.getPointer()));
  }
  TToonzImageP loaded = read();
  require(loaded && loaded->inkMask() == mask, "masked frame lost its data");
  require(loaded->getRaster()->pixels(4)[9].isPurePaint() &&
              loaded->inkRaster()->pixels(4)[9] == TPixelCM32(1, 0, 181),
          "antialiased sample did not round trip");
  TToonzImageP hidden = loaded->clone();
  for (auto &s : mask) s.invisible = false;
  hidden->setInkMask(mask);
  require(loaded->inkMask().front().invisible, "clone modified original mask");
  for (const auto &image : {loaded, hidden}) {
    auto work = image->inkRaster(true);
    FillParameters params;
    params.m_styleId = 1;
    params.m_p       = TPoint(2, 5);
    fill(work, params);
    image->commitFillRaster(work, TPoint());
    // Like the Fill tool, expand the saved bounds for new paint beyond
    // the old divider. The mask still contributes its source bounds.
    TRect painted;
    TRop::computeBBox(image->getRaster(), painted);
    image->setSavebox(painted);
    require(image->getRaster()->pixels(5)[2].getPaint() == 1 &&
                image->getRaster()->pixels(5)[13].getPaint() ==
                    (image.getPointer() == loaded.getPointer() ? 0 : 1),
            "Hidden and Invisible did not separate fill behavior");
    require(image->getRaster()->pixels(5)[8].isPurePaint(),
            "fill exposed the masked divider");
  }
  write(hidden);
  loaded = read();
  require(loaded && loaded->inkMask() == mask, "incremental save lost mask");
  require(loaded->getRaster()->pixels(5)[2].getPaint() == 1 &&
              loaded->getRaster()->pixels(5)[13].getPaint() == 1,
          "paint beyond the original masked savebox was cropped");
  loaded->setInkMask({});
  require(loaded->getRaster()->pixels(5)[8] == TPixelCM32(1, 1, 0) &&
              loaded->getRaster()->pixels(4)[9] == TPixelCM32(1, 1, 181),
          "unhide lost paint or antialiasing");
  write(loaded);
  loaded = read();
  require(loaded && !loaded->hasInkMask(), "old mask survived replacement");

  {
    TLevelReaderP reader(path);
    reader->loadInfo();
    TToonzImageP other = reader->getFrameReader(TFrameId(5))->load();
    require(other && other->inkMask() == otherMask,
            "rewriting one drawing damaged another drawing's mask");
  }

  hidden->getRaster()->pixels(6)[8] = TPixelCM32(1, 1, 37);
  hidden->setInkMask({});
  require(hidden->getRaster()->pixels(6)[8].getTone() == 37,
          "unhide overwrote a newer ink edit");
}

void paletteBackupRotation(const QDir &dir) {
  ToonzScene scene;
  TProjectManager::instance()->initializeScene(&scene);
  const auto path        = pathOf(dir.filePath("palette-rotation.tlv"));
  const QString tpl      = path.withType("tpl").getQString();
  const QString latest   = tpl + ".bak";
  const QString previous = tpl + ".bak1";
  TXshSimpleLevelP level = new TXshSimpleLevel(L"palette-rotation");
  level->setScene(&scene);
  level->setType(TZP_XSHLEVEL);
  level->setPath(path, true);
  level->setPalette(new TPalette);
  level->getProperties()->setImageRes(TDimension(16, 16));
  auto draw = [&](int x) {
    TRasterCM32P raster(16, 16);
    raster->clear();
    raster->pixels(4)[x] = TPixelCM32(1, 0, 0);
    TToonzImageP image(raster, raster->getBounds());
    image->setDpi(72, 72);
    level->setFrame(TFrameId(1), image);
    level->setDirtyFlag(true);
  };
  auto recolor = [&](const TPixel32 &color) {
    level->getPalette()->setStyle(1, color);
    level->getPalette()->setDirtyFlag(true);
  };

  auto *prefs        = Preferences::instance();
  const int keep     = prefs->getBackupKeepCount();
  const bool enabled = prefs->isBackupEnabled();
  prefs->setValue(backupKeepCount, 2, false);
  prefs->setValue(backupEnabled, true, false);
  draw(1);
  recolor(TPixel32(15, 20, 25));
  level->save();
  const QByteArray first = bytesOf(tpl);
  require(!first.isEmpty() && !QFile::exists(latest),
          "first save made a spurious palette backup");

  draw(2);
  recolor(TPixel32(120, 30, 220));
  level->save();
  const QByteArray second = bytesOf(tpl);
  require(
      second != first && bytesOf(latest) == first && !QFile::exists(previous),
      "combined save must back up the previous palette exactly once");

  recolor(TPixel32(30, 220, 120));
  level->save();
  const QByteArray third = bytesOf(tpl);
  auto checkHistory      = [&]() {
    require(bytesOf(latest) == second && bytesOf(previous) == first,
                 "unexpected palette backup rotation");
  };
  require(third != second, "palette-only save did not change the palette");
  checkHistory();
  draw(3);
  level->save();
  checkHistory();

  recolor(TPixel32(220, 120, 30));
  level->save(path, TFilePath(), false);
  require(bytesOf(tpl) == third && level->getPalette()->getDirtyFlag(),
          "save with palette overwrite off lost a pending edit");
  checkHistory();
  prefs->setValue(backupEnabled, false, false);
  level->save();
  require(bytesOf(tpl) != third, "saving with backups off skipped the edit");
  checkHistory();
  prefs->setValue(backupKeepCount, keep, false);
  prefs->setValue(backupEnabled, enabled, false);
}

void paletteFailureAndRetry(const QDir &dir, bool studio) {
  ToonzScene scene;
  TProjectManager::instance()->initializeScene(&scene);
  const TFilePath path = pathOf(dir.filePath(
      studio ? "studio-palette-save.tlv" : "palette-save.tlv"));
  const QString palettePath = path.withType("tpl").getQString();
  TXshSimpleLevelP level =
      new TXshSimpleLevel(studio ? L"studio-palette-save" : L"palette-save");
  level->setScene(&scene);
  level->setType(TZP_XSHLEVEL);
  level->setPath(path, true);
  level->setPalette(new TPalette);
  if (studio) level->getPalette()->setGlobalName(L"save-transaction-studio");
  level->getProperties()->setImageRes(TDimension(2, 2));
  TRasterCM32P raster(2, 2);
  raster->clear();
  TToonzImageP drawing(raster, raster->getBounds());
  drawing->setPalette(level->getPalette());
  drawing->setDpi(72, 72);
  level->setFrame(TFrameId(1), drawing);
  level->setDirtyFlag(true);
  level->save();
  require(!level->getProperties()->getDirtyFlag(), "initial level save failed");

  const QByteArray oldPalette = bytesOf(palettePath);
  const QByteArray oldLevel   = bytesOf(path.getQString());
  require(QFile::rename(palettePath, palettePath + ".saved"),
          "cannot move palette fixture");
  blockDestination(palettePath);
  level->getPalette()->setStyle(1, TPixel32(120, 30, 220));
  level->getPalette()->setDirtyFlag(true);
  const QStringList blockedEntries =
      dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot);

  bool rejected = false;
  try {
    level->save();
  } catch (const TException &) {
    rejected = true;
  }
  require(rejected, "palette replacement failure was not reported");
  require(level->getPalette()->getDirtyFlag(), "failed palette save cleared dirty state");
  require(bytesOf(path.getQString()) == oldLevel,
          "palette-only failure changed level pixels");
  require(bytesOf(palettePath + ".saved") == oldPalette,
          "palette failure changed the original palette fixture");
  require(sameFileNames(dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot),
                        blockedEntries),
          "failed palette save left temporary files or folders behind");

  require(QDir(palettePath).removeRecursively(), "cannot unblock palette path");
  require(QFile::rename(palettePath + ".saved", palettePath),
          "cannot restore palette fixture");
  const QStringList retryEntries =
      dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
  level->save();
  require(!level->getPalette()->getDirtyFlag(), "palette retry did not clear dirty state");
  require(bytesOf(palettePath) != oldPalette, "palette retry skipped changed colors");
  require(bytesOf(path.getQString()) == oldLevel, "palette retry changed level pixels");
  require(sameFileNames(dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot),
                        retryEntries),
          "palette retry left temporary files or folders behind");
  // Confirm that the replacement can be parsed, not just that bytes changed.
  TPaletteP reopened;
  if (studio) {
    reopened = StudioPalette::instance()->getPalette(path.withType("tpl"));
  } else {
    TIStream input(path.withType("tpl"));
    TPersist *persist = nullptr;
    input >> persist;
    reopened = dynamic_cast<TPalette *>(persist);
    if (!reopened) delete persist;
  }
  require(!!reopened, "palette retry did not write a palette");
  require(reopened->getStyleCount() == level->getPalette()->getStyleCount(),
          "palette retry produced an incomplete palette");
  require(reopened->getStyle(1)->getMainColor() == TPixel32(120, 30, 220),
          "palette retry did not persist the edited color");
  if (studio)
    require(reopened->getGlobalName() == level->getPalette()->getGlobalName(),
            "palette retry lost the studio palette identity");
}

class CountedStyle final : public TSolidColorStyle {
  int &m_destroyed;

public:
  explicit CountedStyle(int &destroyed) : m_destroyed(destroyed) {}
  ~CountedStyle() override { ++m_destroyed; }
};

void paletteStyleOwnership() {
  int destroyed = 0;
  {
    TPaletteP palette = new TPalette;
    TColorStyle *owned = new CountedStyle(destroyed);
    palette->setStyle(1, owned);
    TColorStyle *originalZero = palette->getStyle(0);
    for (int target : {1, 0, -1, palette->getStyleCount()}) {
      palette->setStyle(target, owned);
      require(destroyed == 0, "aliased palette style was deleted");
      require(palette->getStyle(1) == owned &&
                  palette->getStyle(0) == originalZero,
              "aliased style assignment changed the palette");
    }
    palette->setStyle(-1, new CountedStyle(destroyed));
    palette->setStyle(palette->getStyleCount(), new CountedStyle(destroyed));
    require(destroyed == 2, "rejected new palette styles were not released");
  }
  require(destroyed == 3, "accepted palette style was not released exactly once");
}

void paletteAddStyleOwnership() {
  int destroyed = 0;
  {
    TPaletteP palette = new TPalette;
    const int styleId = palette->addStyle(new CountedStyle(destroyed));
    require(styleId == 2, "new palette style was not appended");
    TColorStyle *owned = palette->getStyle(styleId);
    require(palette->addStyle(owned) == -1 && destroyed == 0,
            "duplicate add deleted a palette-owned style");
    require(palette->getStyleCount() == 3 && palette->getStyle(styleId) == owned,
            "duplicate add changed the palette");

    TPalette::Page *page = palette->getPage(0);
    page->addStyle(styleId);
    while (page->getStyleCount() < 8)
      require(page->addStyle(TPixel32::Black) >= 0,
              "cannot fill the cleanup palette fixture");
    palette->setIsCleanupPalette(true);
    require(palette->addStyle(owned) == -1 && destroyed == 0,
            "cleanup limit deleted a borrowed style");
    require(palette->addStyle(new CountedStyle(destroyed)) == -1 && destroyed == 1,
            "cleanup limit did not release the rejected new style");
  }
  require(destroyed == 2, "appended palette style was not released exactly once");
}

class FailingStyle final : public TSolidColorStyle {
  void saveData(TOutputStreamInterface &os) const override {
    TSolidColorStyle::saveData(os);
    throw TException("Intentional style serialization failure");
  }
};

void streamChannelOwnership(const QDir &dir) {
  const QString abortedPath = dir.filePath("aborted-stream.xml");
  try {
    TOStream output(pathOf(abortedPath));
    require(output.checkStatus(), "cannot open aborted stream fixture");
    output.openChild("root");
    output.openChild("nested");
    output << 17;
    throw TException("Intentional nested stream serialization failure");
  } catch (const TException &) {
  }
  // Destruction must flush and release the channel even with unclosed tags.
  // Windows also rejects removal while the owning file handle remains open.
  require(bytesOf(abortedPath).contains("17 "),
          "aborted stream did not flush its channel");
  require(QFile::remove(abortedPath), "aborted stream kept its file open");

  const QString nestedPath = dir.filePath("nested-stream.xml");
  {
    TOStream output(pathOf(nestedPath));
    require(output.checkStatus(), "cannot open nested stream fixture");
    {
      TOStream root = output.child("root");
      {
        TOStream first = root.child("first");
        first << 19;
      }
      root.child("second") << 23;
    }
    require(output.checkStatus(), "child destruction closed the parent channel");
  }
  QXmlStreamReader nested(bytesOf(nestedPath));
  require(
      nested.readNextStartElement() && nested.name() == QLatin1String("root"),
      "nested stream lost its root");
  require(nested.readNextStartElement() &&
              nested.name() == QLatin1String("first") &&
              nested.readElementText().trimmed() == "19",
          "nested stream lost its first child");
  require(nested.readNextStartElement() &&
              nested.name() == QLatin1String("second") &&
              nested.readElementText().trimmed() == "23",
          "child destruction prevented subsequent writes");
  while (!nested.atEnd()) nested.readNext();
  require(!nested.hasError(), "nested stream did not close its tags");
  require(QFile::remove(nestedPath), "nested stream kept its file open");

  const QString replacedPath = dir.filePath("replaced-stream.xml");
  const QString movedPath = dir.filePath("moved-stream.xml");
  {
    TOStream output(pathOf(replacedPath));
    require(output.checkStatus(), "cannot open replaced stream fixture");
    output.openChild("root");
    output << 29;
    TOStream replacement(pathOf(movedPath));
    require(replacement.checkStatus(), "cannot open moved stream fixture");
    replacement.openChild("root");
    output = std::move(replacement);
    require(bytesOf(replacedPath).contains("29 "),
            "move assignment did not flush the replaced channel");
    require(QFile::remove(replacedPath),
            "move assignment kept the replaced file open");
    output << 31;
    output.closeChild();
  }
  QXmlStreamReader moved(bytesOf(movedPath));
  require(moved.readNextStartElement() &&
              moved.name() == QLatin1String("root") &&
              moved.readElementText().trimmed() == "31",
          "move assignment lost the replacement channel");
  while (!moved.atEnd()) moved.readNext();
  require(!moved.hasError(), "moved stream did not close its tags");
  require(QFile::remove(movedPath), "moved stream kept its file open");
}

void studioPaletteSerializationFailure(const QDir &dir) {
  const TFilePath path = pathOf(dir.filePath("studio-transaction.tpl"));
  TPaletteP palette = new TPalette;
  palette->setGlobalName(L"save-transaction-studio");
  StudioPalette *studio = StudioPalette::instance();
  studio->save(path, palette.getPointer());
  const QByteArray original = bytesOf(path.getQString());
  const QFile::Permissions permissions = QFile::permissions(path.getQString());
  const QStringList entries =
      dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot);

  palette->setStyle(1, new FailingStyle);
  palette->setDirtyFlag(true);
  bool rejected = false;
  try {
    studio->save(path, palette.getPointer());
  } catch (const TException &) {
    rejected = true;
  }
  require(rejected, "studio palette serialization failure was not reported");
  require(bytesOf(path.getQString()) == original,
          "failed serialization truncated the last studio palette");
  require(palette->getDirtyFlag(), "failed studio save cleared dirty state");
  require(sameFileNames(dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot),
                        entries),
          "failed studio save left temporary files or folders behind");

  palette->setStyle(1, TPixel32(10, 90, 180));
  studio->save(path, palette.getPointer());
  TPaletteP reopened = studio->getPalette(path);
  require(!!reopened, "studio palette retry could not be read");
  require(reopened->getGlobalName() == palette->getGlobalName(),
          "studio palette retry lost the palette identity");
  require(reopened->getStyle(1)->getMainColor() == TPixel32(10, 90, 180),
          "studio palette retry did not persist the edited color");
  require(QFile::permissions(path.getQString()) == permissions,
          "studio palette retry changed existing file permissions");
  require(sameFileNames(dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot),
                        entries),
          "studio palette retry left temporary files or folders behind");
}

}  // namespace

int main(int argc, char **argv) {
  QCoreApplication application(argc, argv);
  QString phase = "test initialization";
  try {
    QTemporaryDir storage;
    require(storage.isValid(), "cannot create test storage");
    QDir dir(storage.path());
    const QString stuff = dir.filePath("stuff");
    QDir().mkpath(QDir(stuff).filePath("profiles/layouts/rooms/Default"));
    QDir().mkpath(QDir(stuff).filePath("library"));
    TEnv::setStuffDir(pathOf(stuff));
    TEnv::setApplicationFullName("save_transaction_test");
    Preferences::instance()->setValue(backupEnabled, false);
    Preferences::instance()->setValue(compressSceneFiles, false);
    QDir().mkpath(dir.filePath("cache"));
    TImageCache::instance()->setRootDir(pathOf(dir.filePath("cache")));
    TThread::init();
    initImageIo();
    for (bool untitled : {false, true}) {
      for (bool child : {false, true}) {
        phase = QString("scene save (untitled=%1, child=%2)")
                    .arg(untitled).arg(child);
        sceneFailureAndRetry(dir, untitled, child);
      }
    }
    phase = "saved version after a sub-xsheet export";
    subXsheetExportKeepsSavedVersion(dir);
    phase = "saved version of a new and a cleared scene";
    newSceneHasNoSavedVersion(dir);
    for (bool studio : {false, true}) {
      phase = QString("TLV palette save (studio=%1)").arg(studio);
      paletteFailureAndRetry(dir, studio);
    }
    phase = "TLV palette backup rotation";
    paletteBackupRotation(dir);
    phase = "TLV Hidden and Invisible round trip";
    inkMaskRoundTrip(dir);
    phase = "palette style replacement ownership";
    paletteStyleOwnership();
    phase = "palette style insertion ownership";
    paletteAddStyleOwnership();
    phase = "studio palette serialization";
    studioPaletteSerializationFailure(dir);
    phase = "stream channel ownership";
    streamChannelOwnership(dir);
    std::cout << "Scene and palette save transactions passed\n";
    return 0;
  } catch (const TException &error) {
    std::cerr << phase.toStdString() << ": "
              << QString::fromStdWString(error.getMessage()).toStdString()
              << '\n';
  } catch (const std::exception &error) {
    std::cerr << phase.toStdString() << ": " << error.what() << '\n';
  }
  return 1;
}
