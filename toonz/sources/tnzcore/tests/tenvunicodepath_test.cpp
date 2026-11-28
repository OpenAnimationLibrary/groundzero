#include "tenv.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QString>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>

namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

// "Ünïcødé 動画": Latin-1 letters, a space and two characters outside Latin-1.
QString unicodeFolderName() {
  QString name;
  name += QChar(0x00DC);
  name += QStringLiteral("n");
  name += QChar(0x00EF);
  name += QStringLiteral("c");
  name += QChar(0x00F8);
  name += QStringLiteral("d");
  name += QChar(0x00E9);
  name += QStringLiteral(" ");
  name += QChar(0x52D5);
  name += QChar(0x753B);
  return name;
}

// The editor looks for portablestuff in the working directory. A working
// directory with a non-ASCII name must still find it.
void portableStuffUnderUnicodeFolder() {
  QTemporaryDir temporary;
  require(temporary.isValid(), "cannot create the fixture folder");
  const QString folder = QDir(temporary.path()).filePath(unicodeFolderName());
  const QString stuff  = QDir(folder).filePath("portablestuff");
  require(QDir().mkpath(stuff), "cannot create the Unicode portable folder");
  require(QDir::setCurrent(folder), "cannot enter the Unicode folder");

  TEnv::setApplicationFileName("OpenToonz");

  require(TEnv::getIsPortable(),
          "portablestuff under a non-ASCII folder was not found");
  require(QFileInfo(TEnv::getStuffDir().getQString()).canonicalFilePath() ==
              QFileInfo(stuff).canonicalFilePath(),
          "the stuff folder is not the portablestuff of the Unicode folder");
  std::cout << "tenv-unicode-path: portablestuff found under a non-ASCII folder"
            << " PASS" << std::endl;
}

}  // namespace

int main(int argc, char** argv) {
  // TFileStatus reports nothing as existing until a core application exists
  // (tsystem.cpp), as it does in the editor, which creates its application
  // before it names the stuff folder.
  QCoreApplication application(argc, argv);
  const QString start = QDir::currentPath();
  try {
    portableStuffUnderUnicodeFolder();
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    QDir::setCurrent(start);
    return 1;
  }
  QDir::setCurrent(start);
  return 0;
}
