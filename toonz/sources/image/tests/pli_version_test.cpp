// SPDX-License-Identifier: BSD-3-Clause

// A PLI whose format version the reader does not read must fail with a typed
// error that names the version. A file older than 5.5 opens as an empty level
// without any error, as upstream, and the editor keeps that (W8-87); a caller
// that asks to refuse older versions, as the automation worker's reader
// pre-check does, gets the typed error (W8-58). A file newer than the reader
// knows always fails, and its message names the version. The version sits in
// the two bytes after the "PLIM" magic, so the test saves a drawing and
// rewrites them. A second read of the same reader after a refusal fails the
// same way, where it handed back an empty level (W8-70).

#include "tconvert.h"
#include "tenv.h"
#include "texception.h"
#include "timage_io.h"
#include "tlevel_io.h"
#include "tnzimage.h"
#include "tpalette.h"
#include "tstroke.h"
#include "tthread.h"
#include "tvectorimage.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

QString savePli(const QString& directory, const QString& name) {
  TPaletteP palette = new TPalette;
  TVectorImageP image = new TVectorImage;
  image->setPalette(palette.getPointer());
  TStroke* stroke =
      new TStroke(std::vector<TThickPoint>{{0, 0, 2}, {5, 10, 2}, {10, 0, 2}});
  stroke->setStyle(1);
  image->addStroke(stroke);

  const QString path = QDir(directory).filePath(name);
  TLevelWriterP writer{TFilePath(path.toStdWString())};
  writer->getFrameWriter(TFrameId(1))->save(TImageP(image));
  return path;
}

void setVersion(const QString& path, int major, int minor) {
  QFile file(path);
  require(file.open(QIODevice::ReadWrite), "cannot open " + path.toStdString());
  require(file.read(4) == "PLIM", "the saved level is not a PLI file");
  const char version[2] = {char(major), char(minor)};
  require(file.write(version, 2) == 2, "cannot write the version");
}

struct Outcome {
  bool versionError = false;
  int frames        = -1;
  bool older        = false;
  int major         = -1;
  int minor         = -1;
  std::string message;
};

// What opening the level's information says: as the editor asks, or as the
// worker's pre-check asks with the older versions refused
Outcome openLevel(const QString& path, bool refuseOlder) {
  Outcome outcome;
  try {
    TLevelReaderP reader{TFilePath(path.toStdWString())};
    reader->refuseOlderVersions(refuseOlder);
    outcome.frames = reader->loadInfo()->getFrameCount();
  } catch (const TImageVersionException& error) {
    outcome.versionError = true;
    outcome.older        = error.isOlder();
    outcome.major        = error.getMajor();
    outcome.minor        = error.getMinor();
    outcome.message      = ::to_string(error.getMessage());
  }
  return outcome;
}

void requireVersionError(const Outcome& outcome, bool older, int major,
                         int minor, const std::string& named) {
  const std::string what = std::to_string(major) + "." + std::to_string(minor);
  require(outcome.versionError, what + ": the level opened without an error");
  require(outcome.older == older, what + ": the error is for the wrong side");
  require(outcome.major == major && outcome.minor == minor,
          what + ": the error carries version " +
              std::to_string(outcome.major) + "." +
              std::to_string(outcome.minor));
  require(outcome.message.find(named) != std::string::npos,
          what + ": the message does not name " + named + ": " +
              outcome.message);
  std::cout << "  " << what << ": " << outcome.message << std::endl;
}

void olderThanTheReaderReadsFails(const QString& directory) {
  // A file of a major version below 5 is parsed whole as the old format when
  // it is opened, so the two bytes alone make a test file only from 5.0.
  const std::pair<int, int> versions[] = {{5, 4}, {5, 0}};
  for (const auto& version : versions) {
    const QString path = savePli(directory, "older.pli");
    setVersion(path, version.first, version.second);
    requireVersionError(openLevel(path, true), true, version.first,
                        version.second,
                        std::to_string(version.first) + "." +
                            std::to_string(version.second));
  }
}

void olderThanTheReaderReadsIsEmptyForTheEditor(const QString& directory) {
  const std::pair<int, int> versions[] = {{5, 4}, {5, 0}};
  for (const auto& version : versions) {
    const QString path = savePli(directory, "older_editor.pli");
    setVersion(path, version.first, version.second);
    const Outcome outcome = openLevel(path, false);
    require(!outcome.versionError,
            "the editor's open of an older file was refused: " +
                outcome.message);
    require(outcome.frames == 0,
            "the older file did not open as an empty level");
  }
  std::cout << "  an older file opens as an empty level for the editor"
            << std::endl;
}

void newerThanTheReaderReadsNamesTheVersion(const QString& directory) {
  const QString path = savePli(directory, "newer.pli");
  setVersion(path, 151, 0);
  for (const bool refuseOlder : {false, true})
    requireVersionError(openLevel(path, refuseOlder), false, 151, 0, "151.0");
}

// The second loadInfo of one reader, after the first one failed
void aRefusalIsNotForgotten(const QString& directory) {
  const std::pair<int, int> versions[] = {{5, 4}, {151, 0}};
  for (const auto& version : versions) {
    const QString path = savePli(directory, "twice.pli");
    setVersion(path, version.first, version.second);
    TLevelReaderP reader{TFilePath(path.toStdWString())};
    reader->refuseOlderVersions(true);
    for (int attempt = 1; attempt <= 2; attempt++) {
      bool refused = false;
      try {
        reader->loadInfo();
      } catch (const TImageVersionException&) {
        refused = true;
      }
      require(refused, "the file of version " + std::to_string(version.first) +
                           "." + std::to_string(version.second) +
                           " was read on attempt " + std::to_string(attempt));
    }
  }
  std::cout << "  a second read after a refusal is refused again" << std::endl;
}

void theVersionTheReaderWritesOpens(const QString& directory) {
  const QString path = savePli(directory, "current.pli");
  const Outcome outcome = openLevel(path, true);
  require(!outcome.versionError, "a level of the current version was refused: " +
                                     outcome.message);
  require(outcome.frames == 1, "the current version did not give its frame");
  std::cout << "  the current version opens" << std::endl;
}

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  try {
    QTemporaryDir directory;
    require(directory.isValid(), "no temporary directory");
    const QString stuff = QDir(directory.path()).filePath("stuff");
    require(QDir().mkpath(stuff + "/profiles/layouts/rooms/Default"),
            "no stuff folder");
    TEnv::setStuffDir(TFilePath(stuff.toStdWString()));
    TEnv::setApplicationFullName("pli_version_test");
    TThread::init();
    initImageIo();
    olderThanTheReaderReadsFails(directory.path());
    olderThanTheReaderReadsIsEmptyForTheEditor(directory.path());
    newerThanTheReaderReadsNamesTheVersion(directory.path());
    aRefusalIsNotForgotten(directory.path());
    theVersionTheReaderWritesOpens(directory.path());
  } catch (const TException& error) {
    std::cerr << QString::fromStdWString(error.getMessage()).toStdString()
              << std::endl;
    return 1;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "pli_version: PASS" << std::endl;
  return 0;
}
