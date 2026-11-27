// SPDX-License-Identifier: BSD-3-Clause

// A mesh level made by the editor's Create Mesh takes the DPI policy of the
// texture level it is made from, usually the image policy. The scene wrote
// only dpiType=image for such a level, so the DPI the level stated was lost
// and the reopened level held 0 (W6D-5). The scene now keeps the stated DPI
// of an image-policy mesh level beside the policy. Levels of the other types
// are written as before. This test saves a level's scene entry and loads it
// into a new level.

#include "toonz/levelproperties.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include "tconvert.h"
#include "texception.h"
#include "tfilepath.h"
#include "tstream.h"

#include <QCoreApplication>
#include <QDir>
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

TXshSimpleLevelP levelOf(int type, const wchar_t* levelPath,
                         LevelProperties::DpiPolicy policy, double dpi) {
  TXshSimpleLevelP level = new TXshSimpleLevel(L"drawing");
  level->setType(type);
  level->setPath(TFilePath(levelPath), true);
  level->getProperties()->setDpiPolicy(policy);
  level->getProperties()->setDpi(TPointD(dpi, dpi));
  return level;
}

TXshSimpleLevelP reopened(const TXshSimpleLevelP& level, const QString& path) {
  {
    TOStream os(toPath(path));
    require(os.checkStatus(), "cannot open the file to save the level");
    os.openChild("level");
    level->saveData(os);
    os.closeChild();
  }
  TXshSimpleLevelP loaded = new TXshSimpleLevel();
  TIStream is(toPath(path));
  std::string tag;
  require(is.matchTag(tag) && tag == "level", "no level tag");
  loaded->loadData(is);
  is.matchEndTag();
  return loaded;
}

void checkAnImagePolicyMeshLevelKeepsItsDpi(const QString& directory) {
  const TXshSimpleLevelP mesh =
      levelOf(MESH_XSHLEVEL, L"+drawings/drawing..mesh",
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
      levelOf(MESH_XSHLEVEL, L"+drawings/drawing..mesh",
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
      levelOf(OVL_XSHLEVEL, L"+drawings/drawing.png",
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

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  try {
    QTemporaryDir directory;
    require(directory.isValid(), "no temporary directory");
    checkAnImagePolicyMeshLevelKeepsItsDpi(directory.path());
    checkACustomPolicyMeshLevelStillKeepsItsDpi(directory.path());
    checkOtherLevelTypesAreWrittenAsBefore(directory.path());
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
