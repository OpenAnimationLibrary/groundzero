#include "toonz/castcompatibility.h"
#include "toonz/levelproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "tenv.h"
#include "tvectorimage.h"

#include <QCoreApplication>
#include <QDir>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>

// The consolidation compatibility rule moved from the editor's Cast commands
// (toonz/castassetops.cpp) into toonzlib, where the MCP worker uses it too.
namespace {
void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

TXshSimpleLevel* vectorLevel(ToonzScene& scene, const std::wstring& name,
                             int drawings) {
  auto* level = scene.createNewLevel(PLI_XSHLEVEL, name)->getSimpleLevel();
  for (int number = 1; number <= drawings; ++number)
    level->setFrame(TFrameId(number), new TVectorImage());
  return level;
}

void rule() {
  ToonzScene scene;
  TProjectManager::instance()->initializeScene(&scene);
  TXshSimpleLevel* a = vectorLevel(scene, L"A", 2);
  TXshSimpleLevel* b = vectorLevel(scene, L"B", 2);
  a->setCastTags({"Hero"});
  require(a->getCastId() != b->getCastId(), "levels share an identity");
  require(CastCompatibility::nativeMetadata(a) ==
              CastCompatibility::nativeMetadata(b),
          "identity, name or tags reached the metadata comparison");
  require(CastCompatibility::compatible(a, b),
          "two equal vector levels are not compatible");
  TXshSimpleLevel* fewer = vectorLevel(scene, L"C", 1);
  require(!CastCompatibility::compatible(a, fewer),
          "levels with other drawing ids are compatible");
  TXshSimpleLevel* raster =
      scene.createNewLevel(OVL_XSHLEVEL, L"R")->getSimpleLevel();
  require(!CastCompatibility::compatible(a, raster),
          "levels of another type are compatible");
  TXshSimpleLevel* options = vectorLevel(scene, L"D", 2);
  options->getProperties()->setSubsampling(3);
  require(!CastCompatibility::compatible(a, options),
          "levels with other options are compatible");
}
}  // namespace

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  try {
    QTemporaryDir dir;
    require(dir.isValid(), "no temporary directory");
    const QString stuff = QDir(dir.path()).filePath("stuff");
    QDir().mkpath(QDir(stuff).filePath("profiles/layouts/rooms/Default"));
    TEnv::setStuffDir(TFilePath(stuff));
    rule();
    std::cout << "PASS: Cast consolidation compatibility rule\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
  }
  return 1;
}
