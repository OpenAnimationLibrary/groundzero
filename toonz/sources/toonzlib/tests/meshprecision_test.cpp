// SPDX-License-Identifier: BSD-3-Clause

// The mesh level writer and the Plastic skeleton writer saved their doubles
// at the stream's default six significant digits, so a reopened mesh had
// moved vertices and a DPI of 53.3333 for 53.33333333, and a skeleton's rest
// pose moved with them (W6D-4). Both now write every digit. Each check saves
// values that six digits cannot hold, reads them back and compares them to
// 1e-12.

#include "ext/plasticskeleton.h"

#include "tconvert.h"
#include "texception.h"
#include "tfilepath.h"
#include "timage_io.h"
#include "tlevel_io.h"
#include "tmeshimage.h"
#include "tnzimage.h"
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

void requireNear(double value, double expected, const std::string& what) {
  require(std::abs(value - expected) <= 1e-12,
          what + " reopened as " + std::to_string(value) + " instead of " +
              std::to_string(expected));
}

const double Third   = 1.0 / 3.0;
const double Seventh = 1.0 / 7.0;

void checkAMeshReopensWithEveryDigit(const QString& directory) {
  TTextureMeshP mesh = new TTextureMesh;
  const int a = mesh->addVertex(TTextureVertex(RigidPoint(Third, 2 * Seventh)));
  const int b =
      mesh->addVertex(TTextureVertex(RigidPoint(-5 * Seventh, 10.0 / 13.0)));
  const int c = mesh->addVertex(
      TTextureVertex(RigidPoint(12.3456789012345, -Third, Third)));
  mesh->addFace(a, b, c);

  TMeshImageP image = new TMeshImage;
  image->setDpi(160 * Third, 160 * Third);
  image->meshes().push_back(mesh);

  const TFilePath path = toPath(QDir(directory).filePath("shape..mesh"));
  {
    TLevelWriterP writer{path};
    writer->getFrameWriter(TFrameId(1))->save(TImageP(image));
  }
  TLevelReaderP reader{path};
  TMeshImageP loaded = reader->getFrameReader(TFrameId(1))->load();
  require(loaded && loaded->meshes().size() == 1, "the mesh did not reopen");

  double dpiX = 0, dpiY = 0;
  loaded->getDpi(dpiX, dpiY);
  requireNear(dpiX, 160 * Third, "the mesh DPI x");
  requireNear(dpiY, 160 * Third, "the mesh DPI y");

  const TTextureMesh& back = *loaded->meshes()[0];
  require(back.verticesCount() == 3 && back.facesCount() == 1,
          "the mesh topology changed");
  requireNear(back.vertex(0).P().x, Third, "vertex 0 x");
  requireNear(back.vertex(0).P().y, 2 * Seventh, "vertex 0 y");
  requireNear(back.vertex(1).P().x, -5 * Seventh, "vertex 1 x");
  requireNear(back.vertex(1).P().y, 10.0 / 13.0, "vertex 1 y");
  requireNear(back.vertex(2).P().x, 12.3456789012345, "vertex 2 x");
  requireNear(back.vertex(2).P().y, -Third, "vertex 2 y");
  requireNear(back.vertex(2).P().rigidity, Third, "vertex 2 rigidity");
  std::cout << "  a mesh level keeps its vertices, rigidities and DPI"
            << std::endl;
}

void checkASkeletonReopensWithEveryDigit(const QString& directory) {
  PlasticSkeleton skeleton;
  PlasticSkeletonVertex root(TPointD(Third, 2 * Seventh));
  const int rootIndex = skeleton.addVertex(root, -1);
  PlasticSkeletonVertex child(TPointD(-5 * Seventh, 10.0 / 13.0));
  child.m_minAngle = -100 * Third;
  child.m_maxAngle = 100 * Seventh;
  skeleton.addVertex(child, rootIndex);

  const QString path = QDir(directory).filePath("skeleton.xml");
  {
    TOStream os(toPath(path));
    require(os.checkStatus(), "cannot open the file to save the skeleton");
    os.child("Skeleton") << skeleton;
  }

  PlasticSkeleton loaded;
  TIStream is(toPath(path));
  std::string tag;
  require(is.openChild(tag) && tag == "Skeleton", "no Skeleton tag");
  is >> loaded;
  is.matchEndTag();

  require(loaded.verticesCount() == 2, "the skeleton did not reopen");
  requireNear(loaded.vertex(0).P().x, Third, "root x");
  requireNear(loaded.vertex(0).P().y, 2 * Seventh, "root y");
  requireNear(loaded.vertex(1).P().x, -5 * Seventh, "child x");
  requireNear(loaded.vertex(1).P().y, 10.0 / 13.0, "child y");
  requireNear(loaded.vertex(1).m_minAngle, -100 * Third, "child minimum angle");
  requireNear(loaded.vertex(1).m_maxAngle, 100 * Seventh,
              "child maximum angle");
  std::cout << "  a Plastic skeleton keeps its rest pose" << std::endl;
}

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  try {
    initImageIo();
    QTemporaryDir directory;
    require(directory.isValid(), "no temporary directory");
    checkAMeshReopensWithEveryDigit(directory.path());
    checkASkeletonReopensWithEveryDigit(directory.path());
  } catch (const TException& error) {
    std::cerr << "FAIL: " << ::to_string(error.getMessage()) << std::endl;
    return 1;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "meshprecision: PASS" << std::endl;
  return 0;
}
