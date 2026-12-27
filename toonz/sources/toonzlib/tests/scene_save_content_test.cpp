// SPDX-License-Identifier: BSD-3-Clause

// What a scene save writes about the columns it drops. A save keeps the
// columns up to the last one with cells and drops the empty ones after it,
// with their stage objects. The pose library written with the scene must
// drop its entries on those columns too (BUGS W6R-7): left in the file, they
// name no object after a reload and drive the next column added at that
// index. A level's custom DPI and colour space gamma are written with all their
// digits (BUGS W8-22, W8-29).

#include "toonz/levelproperties.h"
#include "toonz/levelset.h"
#include "toonz/poselibrary.h"
#include "toonz/preferences.h"
#include "toonz/tcolumnfx.h"
#include "toonz/toonzscene.h"
#include "toonz/sceneproperties.h"
#include "toutputproperties.h"
#include "toonz/tproject.h"
#include "toonz/tstageobjectid.h"
#include "toonz/txshcell.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txsheet.h"
#include "tconvert.h"
#include "tenv.h"
#include "texception.h"
#include "tfilepath.h"

#include <QCoreApplication>
#include <QDir>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const std::string &message) {
  if (!condition) throw std::runtime_error(message);
}

PoseLibrary::Entry entry(int column, const char *channel, double value) {
  return PoseLibrary::Entry(TStageObjectId::ColumnId(column), channel, value);
}

int entriesOnColumn(const std::vector<PoseLibrary::Entry> &entries,
                    int column) {
  int count = 0;
  for (const PoseLibrary::Entry &each : entries)
    if (each.m_objectId == TStageObjectId::ColumnId(column)) ++count;
  return count;
}

void poseEntriesLeaveWithDroppedColumns(const QString &dir) {
  ToonzScene scene;
  TProjectManager::instance()->initializeScene(&scene);
  TXsheet *xsh       = scene.getXsheet();
  TXshLevel *drawing = scene.createNewLevel(PLI_XSHLEVEL, L"Drawing");
  require(drawing, "cannot create a vector level");
  xsh->setCell(0, 0, TXshCell(drawing, TFrameId(1)));
  xsh->insertColumn(1, new TXshLevelColumn());
  require(xsh->getColumnCount() == 2 && xsh->getFirstFreeColumnIndex() == 1,
          "the second column is not an empty trailing column");

  PoseLibrary *library = scene.getPoseLibrary();
  library->setBase({entry(0, "x", 1.0), entry(1, "x", 2.0)});
  PoseLibrary::Pose pose;
  pose.m_name = "Reach";
  pose.m_entries = {entry(0, "y", 3.0), entry(1, "y", 4.0)};
  library->addPose(pose);

  const TFilePath path(QDir(dir).filePath("poses.tnz").toStdWString());
  scene.saveCopy(path);

  ToonzScene reopened;
  reopened.loadTnzFile(path);
  const PoseLibrary &saved = *reopened.getPoseLibrary();
  require(saved.getBase().size() == 1 &&
              entriesOnColumn(saved.getBase(), 1) == 0,
          "the saved base kept an entry on the dropped column");
  require(saved.getPoseCount() == 1 && saved.getPose(0).m_name == "Reach" &&
              saved.getPose(0).m_entries.size() == 1 &&
              entriesOnColumn(saved.getPose(0).m_entries, 1) == 0,
          "the saved pose kept an entry on the dropped column");
  require(library->getBase().size() == 2 &&
              library->getPose(0).m_entries.size() == 2,
          "saving changed the open scene's pose library");
  std::cout << "  poses: entries on dropped columns are not saved"
            << std::endl;
}

// W8-22: the DPI of a level with a custom DPI came back cut to six decimals
void levelDpiKeepsItsDigits(const QString &dir) {
  ToonzScene scene;
  TProjectManager::instance()->initializeScene(&scene);
  TXshLevel *drawing = scene.createNewLevel(PLI_XSHLEVEL, L"Drawing");
  require(drawing && drawing->getSimpleLevel(), "cannot create a vector level");
  scene.getXsheet()->setCell(0, 0, TXshCell(drawing, TFrameId(1)));
  // A level has one DPI for both axes: setDpi takes the x of its argument
  const TPointD dpi(96.12345678901234, 96.12345678901234);
  LevelProperties *properties = drawing->getSimpleLevel()->getProperties();
  properties->setDpiPolicy(LevelProperties::DP_CustomDpi);
  properties->setDpi(dpi);

  const TFilePath path(QDir(dir).filePath("dpi.tnz").toStdWString());
  scene.saveCopy(path);
  ToonzScene reopened;
  reopened.loadTnzFile(path);
  TXshLevel *level = reopened.getLevelSet()->getLevel(L"Drawing");
  require(level && level->getSimpleLevel(), "the reopened scene lost the level");
  const TPointD back = level->getSimpleLevel()->getProperties()->getDpi();
  require(back.x == dpi.x && back.y == dpi.y,
          "the level's DPI came back as (" +
              QString::number(back.x, 'g', 17).toStdString() + ", " +
              QString::number(back.y, 'g', 17).toStdString() +
              ") from a custom DPI with more digits");
  std::cout << "  level: a custom DPI is saved with all its digits"
            << std::endl;
}

// W8-29: the colour space gamma of a level came back cut to six decimals
void levelGammaKeepsItsDigits(const QString &dir) {
  ToonzScene scene;
  TProjectManager::instance()->initializeScene(&scene);
  TXshLevel *drawing = scene.createNewLevel(PLI_XSHLEVEL, L"Photo");
  require(drawing && drawing->getSimpleLevel(), "cannot create a vector level");
  scene.getXsheet()->setCell(0, 0, TXshCell(drawing, TFrameId(1)));
  const double gamma = 1.8123456789012345;
  drawing->getSimpleLevel()->getProperties()->setColorSpaceGamma(gamma);

  const TFilePath path(QDir(dir).filePath("gamma.tnz").toStdWString());
  scene.saveCopy(path);
  ToonzScene reopened;
  reopened.loadTnzFile(path);
  TXshLevel *level = reopened.getLevelSet()->getLevel(L"Photo");
  require(level && level->getSimpleLevel(), "the reopened scene lost the level");
  const double back = level->getSimpleLevel()->getProperties()->colorSpaceGamma();
  require(back == gamma,
          "the level's gamma came back as " + std::to_string(back) +
              " from a gamma with more digits");
  std::cout << "  level: a colour space gamma is saved with all its digits"
            << std::endl;
}

void exrPassesSurviveReload(const QString &dir) {
  ToonzScene scene;
  TProjectManager::instance()->initializeScene(&scene);
  auto *output = scene.getProperties()->getOutputProperties();
  require(output->getExrPasses() == 0, "EXR passes enabled by default");
  const int mask = TOutputProperties::NamedFx | TOutputProperties::Depth3D |
                   TOutputProperties::SelectedColumns;
  output->setExrPasses(mask);
  const TOutputProperties copy(*output);
  require(copy.getExrPasses() == mask, "Output copy lost EXR passes");
  const TFilePath path(QDir(dir).filePath("passes.tnz").toStdWString());
  scene.saveCopy(path);
  ToonzScene reopened;
  reopened.loadTnzFile(path);
  require(
      reopened.getProperties()->getOutputProperties()->getExrPasses() == mask,
      "Scene lost EXR passes");
  require(reopened.getProperties()->getPreviewProperties()->getExrPasses() == 0,
          "Output EXR passes leaked into preview settings");
}

}  // namespace

int main(int argc, char *argv[]) {
  QCoreApplication application(argc, argv);
  try {
    QTemporaryDir storage;
    require(storage.isValid(), "cannot create a temporary directory");
    const QString stuff = QDir(storage.path()).filePath("stuff");
    require(
        QDir().mkpath(QDir(stuff).filePath("profiles/layouts/rooms/Default")),
        "cannot create the stuff directory");
    TEnv::setStuffDir(TFilePath(stuff.toStdWString()));
    Preferences::instance()->setValue(compressSceneFiles, false);
    poseEntriesLeaveWithDroppedColumns(storage.path());
    levelDpiKeepsItsDigits(storage.path());
    levelGammaKeepsItsDigits(storage.path());
    exrPassesSurviveReload(storage.path());
  } catch (const std::exception &error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  } catch (const TException &error) {
    std::cerr << "FAIL: " << ::to_string(error.getMessage()) << std::endl;
    return 1;
  }
  std::cout << "scene_save_content: PASS" << std::endl;
  return 0;
}
