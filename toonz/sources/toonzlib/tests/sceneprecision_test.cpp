// SPDX-License-Identifier: BSD-3-Clause

// The scene writer printed numbers with the six significant digits of the
// stream's default, so ruler guides (stage units), the field guide's aspect
// ratio and the export aspect ratios (fractions such as 1/3 or 16/9) reopened
// as a different number. TSceneProperties::saveData now writes them, and the
// frame rates (24000/1001 and 30000/1001 are not representable in six digits),
// at full precision. This test saves a scene's properties with such values,
// loads them into new properties and checks every one comes back to within
// 1e-12, where six digits are off by 1e-7 or more; frame rates must come back
// bit for bit.

#include "toonz/sceneproperties.h"
#include "tconvert.h"
#include "tenv.h"
#include "texception.h"
#include "tfilepath.h"
#include "toutputproperties.h"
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

const double Third     = 1.0 / 3.0;
const double Wide      = 16.0 / 9.0;
const double Tolerance = 1e-12;

void requireNear(double value, double expected, const std::string& what) {
  require(std::abs(value - expected) <= Tolerance,
          what + " reopened as " + std::to_string(value) + " instead of " +
              std::to_string(expected) + " (a difference of " +
              std::to_string(std::abs(value - expected)) + ")");
}

void save(const TSceneProperties& properties, const QString& path) {
  TOStream os(toPath(path));
  require(os.checkStatus(), "cannot open the file to save the properties");
  os.openChild("properties");
  properties.saveData(os);
  os.closeChild();
}

void load(TSceneProperties& properties, const QString& path) {
  TIStream is(toPath(path));
  std::string tag;
  require(is.matchTag(tag) && tag == "properties", "no properties tag");
  properties.loadData(is, false);
}

void testValuesReopenUnchanged(const QString& directory) {
  TSceneProperties saved;
  saved.getHGuides().push_back(Third);
  saved.getHGuides().push_back(-2.0 / 7.0);
  saved.getVGuides().push_back(2 * Third);
  saved.getVGuides().push_back(0.5);
  saved.setFieldGuideSize(12);
  saved.setFieldGuideAspectRatio(Wide);
  TOutputProperties* output = saved.getOutputProperties();
  output->setAspectMode(TOutputProperties::AspectCrop);
  output->setAspectRatio(1 + Third);
  TOutputProperties* preview = saved.getPreviewProperties();
  preview->setAspectMode(TOutputProperties::AspectLetterbox);
  preview->setAspectRatio(Wide);

  const QString path = QDir(directory).filePath("properties.xml");
  save(saved, path);
  TSceneProperties loaded;
  load(loaded, path);

  require(loaded.getHGuides().size() == 2 && loaded.getVGuides().size() == 2,
          "the guides did not reload");
  requireNear(loaded.getHGuides()[0], Third, "a horizontal guide");
  requireNear(loaded.getHGuides()[1], -2.0 / 7.0, "a negative guide");
  requireNear(loaded.getVGuides()[0], 2 * Third, "a vertical guide");
  requireNear(loaded.getVGuides()[1], 0.5, "an exact guide");
  require(loaded.getFieldGuideSize() == 12, "the field guide size changed");
  requireNear(loaded.getFieldGuideAspectRatio(), Wide,
              "the field guide aspect ratio");
  require(loaded.getOutputProperties()->getAspectMode() ==
              TOutputProperties::AspectCrop,
          "the output aspect mode changed");
  requireNear(loaded.getOutputProperties()->getAspectRatio(), 1 + Third,
              "the output aspect export ratio");
  require(loaded.getPreviewProperties()->getAspectMode() ==
              TOutputProperties::AspectLetterbox,
          "the preview aspect mode changed");
  requireNear(loaded.getPreviewProperties()->getAspectRatio(), Wide,
              "the preview aspect export ratio");
}

void testFrameRatesReopenExactly(const QString& directory) {
  const double rates[] = {24000.0 / 1001.0, 30000.0 / 1001.0, 60000.0 / 1001.0,
                          23.976,           12.5,             24};
  for (const double rate : rates) {
    TSceneProperties saved;
    saved.getOutputProperties()->setFrameRate(rate);
    saved.getPreviewProperties()->setFrameRate(rate);
    const QString path = QDir(directory).filePath("rates.xml");
    save(saved, path);
    TSceneProperties loaded;
    load(loaded, path);
    require(loaded.getOutputProperties()->getFrameRate() == rate,
            "the output frame rate " + std::to_string(rate) +
                " reopened as " +
                std::to_string(loaded.getOutputProperties()->getFrameRate()));
    require(loaded.getPreviewProperties()->getFrameRate() == rate,
            "the preview frame rate " + std::to_string(rate) +
                " reopened as " +
                std::to_string(loaded.getPreviewProperties()->getFrameRate()));
  }
}

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  try {
    QTemporaryDir directory;
    require(directory.isValid(), "no temporary directory");
    // The properties need a stuff folder: an empty one gives the defaults
    const QString stuff = QDir(directory.path()).filePath("stuff");
    QDir().mkpath(QDir(stuff).filePath("profiles/layouts/rooms/Default"));
    TEnv::setStuffDir(TFilePath(stuff.toStdWString()));

    testValuesReopenUnchanged(directory.path());
    testFrameRatesReopenExactly(directory.path());
  } catch (const TException& error) {
    std::cerr << "FAIL: " << ::to_string(error.getMessage()) << '\n';
    return 1;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
  std::cout << "sceneprecision: PASS\n";
  return 0;
}
