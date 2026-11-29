// SPDX-License-Identifier: BSD-3-Clause

// A mesh level made by the editor's Create Mesh takes the DPI policy of the
// texture level it is made from, usually the image policy. The scene wrote
// only dpiType=image for such a level, so the DPI the level stated was lost
// and the reopened level held 0. The scene now keeps the stated DPI of an
// image-policy mesh level beside the policy. Levels of the other types are
// written as before. A scene written before that change still states no DPI
// for such a level: loading the level takes the DPI its meshes state. This
// test saves a level's scene entry and loads it into a new level, and loads
// an entry written the old way against mesh files on disk.

#include "toonz/levelproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include "tconvert.h"
#include "tenv.h"
#include "texception.h"
#include "tfilepath.h"
#include "tlevel_io.h"
#include "tmeshimage.h"
#include "tnzimage.h"
#include "tstream.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

TFilePath toPath(const QString& path) { return TFilePath(path.toStdWString()); }

const double StatedDpi = 160.0 / 3.0;

TXshSimpleLevelP levelOf(int type, const TFilePath& levelPath,
                         LevelProperties::DpiPolicy policy, double dpi) {
  TXshSimpleLevelP level = new TXshSimpleLevel(L"drawing");
  level->setType(type);
  level->setPath(levelPath, true);
  level->getProperties()->setDpiPolicy(policy);
  level->getProperties()->setDpi(TPointD(dpi, dpi));
  return level;
}

void saveEntry(const TXshSimpleLevelP& level, const QString& path) {
  TOStream os(toPath(path));
  require(os.checkStatus(), "cannot open the file to save the level");
  os.openChild("level");
  level->saveData(os);
  os.closeChild();
}

TXshSimpleLevelP loadEntry(const QString& path) {
  TXshSimpleLevelP loaded = new TXshSimpleLevel();
  TIStream is(toPath(path));
  std::string tag;
  require(is.matchTag(tag) && tag == "level", "no level tag");
  loaded->loadData(is);
  is.matchEndTag();
  return loaded;
}

TXshSimpleLevelP reopened(const TXshSimpleLevelP& level, const QString& path) {
  saveEntry(level, path);
  return loadEntry(path);
}

void checkAnImagePolicyMeshLevelKeepsItsDpi(const QString& directory) {
  const TXshSimpleLevelP mesh =
      levelOf(MESH_XSHLEVEL, TFilePath(L"+drawings/drawing..mesh"),
              LevelProperties::DP_ImageDpi, StatedDpi);
  const TXshSimpleLevelP back =
      reopened(mesh, QDir(directory).filePath("mesh.xml"));
  require(back->getType() == MESH_XSHLEVEL,
          "the level did not reopen as a mesh");
  require(back->getProperties()->getDpiPolicy() == LevelProperties::DP_ImageDpi,
          "the mesh level's image policy changed");
  require(std::abs(back->getProperties()->getDpi().x - StatedDpi) < 1e-5 &&
              std::abs(back->getProperties()->getDpi().y - StatedDpi) < 1e-5,
          "the mesh level reopened with a DPI of " +
              std::to_string(back->getProperties()->getDpi().x) +
              " instead of " + std::to_string(StatedDpi));
  std::cout << "  an image-policy mesh level reopens with its stated DPI"
            << std::endl;
}

void checkACustomPolicyMeshLevelStillKeepsItsDpi(const QString& directory) {
  const TXshSimpleLevelP mesh =
      levelOf(MESH_XSHLEVEL, TFilePath(L"+drawings/drawing..mesh"),
              LevelProperties::DP_CustomDpi, StatedDpi);
  const TXshSimpleLevelP back =
      reopened(mesh, QDir(directory).filePath("custom.xml"));
  require(
      back->getProperties()->getDpiPolicy() == LevelProperties::DP_CustomDpi,
      "the custom policy changed");
  require(std::abs(back->getProperties()->getDpi().x - StatedDpi) < 1e-5,
          "the custom DPI changed");
  std::cout << "  a custom-policy mesh level keeps its DPI" << std::endl;
}

void checkOtherLevelTypesAreWrittenAsBefore(const QString& directory) {
  const TXshSimpleLevelP raster =
      levelOf(OVL_XSHLEVEL, TFilePath(L"+drawings/drawing.png"),
              LevelProperties::DP_ImageDpi, StatedDpi);
  const TXshSimpleLevelP back =
      reopened(raster, QDir(directory).filePath("raster.xml"));
  require(back->getProperties()->getDpiPolicy() == LevelProperties::DP_ImageDpi,
          "the raster level's image policy changed");
  require(back->getProperties()->getDpi().x == 0,
          "an image-policy raster level now saves a DPI of " +
              std::to_string(back->getProperties()->getDpi().x));
  std::cout << "  an image-policy raster level is written as before"
            << std::endl;
}

void writeMeshFrames(const TFilePath& path, double dpi) {
  TLevelWriterP writer{path};
  for (int frame = 1; frame <= 2; ++frame) {
    TTextureMeshP mesh = new TTextureMesh;
    const int a        = mesh->addVertex(TTextureVertex(RigidPoint(0, 0)));
    const int b        = mesh->addVertex(TTextureVertex(RigidPoint(10, 0)));
    const int c        = mesh->addVertex(TTextureVertex(RigidPoint(0, 10)));
    mesh->addFace(a, b, c);
    TMeshImageP image = new TMeshImage;
    image->setDpi(dpi, dpi);
    image->meshes().push_back(mesh);
    writer->getFrameWriter(TFrameId(frame))->save(TImageP(image));
  }
}

QString textOf(const QString& path) {
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "cannot read " + path.toStdString());
  return QString::fromUtf8(file.readAll());
}

void requireStatedDpi(const TXshSimpleLevelP& level, double expected,
                      const std::string& what) {
  const TPointD dpi = level->getProperties()->getDpi();
  require(std::abs(dpi.x - expected) < 1e-5 &&
              std::abs(dpi.y - expected) < 1e-5,
          what + " reopened with a stated DPI of " + std::to_string(dpi.x) +
              " instead of " + std::to_string(expected));
}

// An entry written before the stated DPI was kept: dpiType=image and no
// dpix/dpiy, which is what a level that states no DPI still saves.
QString writeOldEntry(const QString& directory, const TFilePath& meshPath) {
  const QString path = QDir(directory).filePath("old_scene.xml");
  saveEntry(levelOf(MESH_XSHLEVEL, meshPath, LevelProperties::DP_ImageDpi, 0),
            path);
  const QString text = textOf(path);
  require(text.contains("dpiType") && !text.contains("dpix") &&
              !text.contains("dpiy"),
          "the old-scene fixture is not an image-policy entry without a DPI: " +
              text.toStdString());
  return path;
}

void checkAnOldSceneMeshLevelTakesTheDpiOfItsMeshes(const QString& directory,
                                                    ToonzScene& scene) {
  const TFilePath meshPath =
      toPath(QDir(directory).filePath("old_drawing..mesh"));
  writeMeshFrames(meshPath, StatedDpi);
  const QString entry = writeOldEntry(directory, meshPath);

  TXshSimpleLevelP whole = loadEntry(entry);
  requireStatedDpi(whole, 0, "the old entry before the level is loaded");
  whole->setScene(&scene);
  whole->load();
  require(whole->getFrameCount() == 2, "the mesh frames did not load");
  require(
      whole->getProperties()->getDpiPolicy() == LevelProperties::DP_ImageDpi,
      "loading changed the image policy of the old mesh level");
  requireStatedDpi(whole, StatedDpi, "the old mesh level");
  std::cout << "  an old-scene image-policy mesh level takes the DPI of its "
               "meshes"
            << std::endl;

  TXshSimpleLevelP listed = loadEntry(entry);
  listed->setScene(&scene);
  listed->load(std::vector<TFrameId>());
  require(listed->getFrameCount() == 2, "the mesh frames did not load");
  requireStatedDpi(listed, StatedDpi, "the old mesh level loaded by frames");
  std::cout << "  the same when the level is loaded by frame list"
            << std::endl;
}

void checkAMeshLevelThatStatesItsDpiKeepsIt(const QString& directory,
                                            ToonzScene& scene) {
  const double stated = 72.0;
  const TFilePath meshPath =
      toPath(QDir(directory).filePath("new_drawing..mesh"));
  writeMeshFrames(meshPath, StatedDpi);
  const QString path = QDir(directory).filePath("new_scene.xml");
  saveEntry(
      levelOf(MESH_XSHLEVEL, meshPath, LevelProperties::DP_ImageDpi, stated),
      path);
  TXshSimpleLevelP level = loadEntry(path);
  level->setScene(&scene);
  level->load();
  requireStatedDpi(level, stated, "a mesh level that states its DPI");
  std::cout << "  a mesh level that states a DPI keeps it" << std::endl;
}

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  try {
    QTemporaryDir directory;
    require(directory.isValid(), "no temporary directory");
    const QString stuff = QDir(directory.path()).filePath("stuff");
    require(
        QDir().mkpath(QDir(stuff).filePath("profiles/layouts/rooms/Default")),
        "cannot create the stuff directory");
    TEnv::setStuffDir(toPath(stuff));
    initImageIo();
    ToonzScene scene;
    TProjectManager::instance()->initializeScene(&scene);
    checkAnImagePolicyMeshLevelKeepsItsDpi(directory.path());
    checkACustomPolicyMeshLevelStillKeepsItsDpi(directory.path());
    checkOtherLevelTypesAreWrittenAsBefore(directory.path());
    checkAnOldSceneMeshLevelTakesTheDpiOfItsMeshes(directory.path(), scene);
    checkAMeshLevelThatStatesItsDpiKeepsIt(directory.path(), scene);
  } catch (const TException& error) {
    std::cerr << "FAIL: " << ::to_string(error.getMessage()) << std::endl;
    return 1;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "meshleveldpi: PASS" << std::endl;
  return 0;
}
