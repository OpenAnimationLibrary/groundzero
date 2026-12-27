// SPDX-License-Identifier: BSD-3-Clause
// Exercise native Xsheet placement, camera-space rendering and EXR readback.
#include "../../toonz/deepexrrender.h"
#include "../../exr/exrdocument.h"
#include "toonz/levelproperties.h"
#include "toonz/tproject.h"
#include "tconvert.h"
#include "tfiletype.h"
#include "tdoubleparam.h"
#include "tenv.h"
#include "tthread.h"

#include <QDir>
#include <QGuiApplication>
#include <QTemporaryDir>

#include <iostream>

DV_IMPORT_API void initStdFx();

namespace {
void require(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}

const otexr::DeepChannel &channel(const otexr::DeepImage &image,
                                  const std::string &name) {
  for (const auto &ch : image.channels)
    if (ch.name == name) return ch;
  throw std::runtime_error("missing channel " + name);
}

void checkSameImage(const otexr::DeepImage &expected,
                    const otexr::DeepImage &actual) {
  auto sameWindow = [](otexr::Window a, otexr::Window b) {
    return a.minX == b.minX && a.minY == b.minY && a.maxX == b.maxX &&
           a.maxY == b.maxY;
  };
  require(sameWindow(expected.displayWindow, actual.displayWindow) &&
              sameWindow(expected.dataWindow, actual.dataWindow),
          "Deep level changed image windows");
  require(expected.sampleCounts == actual.sampleCounts &&
              expected.channels.size() == actual.channels.size(),
          "Deep level lost samples on re-export");
  for (const auto &ch : expected.channels) {
    const auto &result = channel(actual, ch.name);
    require(ch.type == result.type && ch.samples == result.samples,
            "Deep level changed a channel on re-export");
  }
}

void checkFrame(const QDir &dir) {
  TFileType::declare("exr", TFileType::RASTER_IMAGE);
  ToonzScene scene;
  TProjectManager::instance()->initializeScene(&scene);
  scene.setScenePath(TFilePath(dir.filePath("planes.tnz")));
  const TDimension size(16, 16);
  scene.getCurrentCamera()->setRes(size);
  scene.getCurrentCamera()->setSize(TDimensionD(16.0 / 72.0, 16.0 / 72.0));
  TXsheet *xsh = scene.getXsheet();
  xsh->getStageObject(xsh->getStageObjectTree()->getCurrentCameraId())
      ->getParam(TStageObject::T_Z)
      ->setDefaultValue(70);

  // A partially transparent rectangle in the upper half tests scanline
  // orientation, alpha association, empty pixels and overlapping samples.
  auto *level = scene.createNewLevel(OVL_XSHLEVEL, L"Red")->getSimpleLevel();
  level->setPath(TFilePath(dir.filePath("red..png")), true);
  level->getProperties()->setImageRes(size);
  level->getProperties()->setDoPremultiply(false);
  level->getProperties()->setDpiPolicy(LevelProperties::DP_CustomDpi);
  level->getProperties()->setDpi(TPointD(72, 72));
  TRaster32P source(size);
  source->clear();
  source->lock();
  for (int y = 8; y < 16; ++y)
    for (int x = 2; x < 14; ++x)
      source->pixels(y)[x] = TPixel32(128, 0, 0, 128);
  source->unlock();
  TRasterImageP drawing(source);
  drawing->setDpi(72, 72);
  level->setFrame(TFrameId(1), drawing);
  const double depths[] = {70, 70, 70, 10, 1070, 100};
  const double orders[] = {2, 2, -1, 99, 0, 0};
  for (int i = 0; i < 6; ++i) {
    xsh->setCell(0, i, TXshCell(level, TFrameId(1)));
    auto *object = xsh->getStageObject(TStageObjectId::ColumnId(i));
    object->getParam(TStageObject::T_Z)->setDefaultValue(depths[i]);
    object->getParam(TStageObject::T_SO)->setDefaultValue(orders[i]);
  }
  xsh->getColumn(5)->setPreviewVisible(false);
  // A column with no exposure on this row must also be omitted.
  xsh->setCell(1, 6, TXshCell(level, TFrameId(1)));

  const auto path =
      std::filesystem::u8path(dir.filePath("out.exr").toUtf8().constData());
  const auto limits = otexr::frameLimits();
  otexr::writeDeepScanlines(path, DeepExrExport::renderFrame(&scene, 0, limits),
                            limits);
  const auto image  = otexr::readDeepScanlines(path, 0, limits);
  const auto layout = otexr::validateDeepImage(image, limits);
  require(layout.width == 16 && layout.height == 16, "wrong camera dimensions");
  constexpr int pixel = 4 * 16 + 8;
  require(
      image.sampleCounts[pixel] == 4 && image.sampleCounts[12 * 16 + 8] == 0,
      "hidden, clipped, empty or vertically flipped samples");
  const auto start = layout.offsets[pixel];

  const auto &ids = std::get<std::vector<std::uint32_t>>(
      channel(image, "ColumnIndex").samples);
  const std::uint32_t expected[] = {1, 0, 2, 3};
  for (int i = 0; i < 4; ++i) {
    auto sample = [&](const char *name) {
      const auto &values = channel(image, name).samples;
      return std::get<std::vector<float>>(values)[start + i];
    };
    const auto col = expected[i];
    require(ids[start + i] == col, "wrong tie or depth order");
    require(sample("Z") == 1070 - depths[col] &&
                sample("ColumnZ") == depths[col] && sample("SO") == orders[col],
            "camera depth or SO changed");
    require(std::abs(sample("A") - 128.0 / 255.0) < 0.01 &&
                std::abs(sample("R") - sample("A")) < 0.01,
            "premultiplied red or alpha changed");
  }
  require(otexr::flattenPointSamples(image)[pixel][3] > 0.93f,
          "occluded samples were lost");

  // Import the file through the primary Load Level path. Expose only the
  // retained level, re-export it, then add a fifth sample from a drawing.
  auto *deep = dynamic_cast<TXshDeepExrLevel *>(
      scene.loadLevel(TFilePath(dir.filePath("out.exr"))));
  require(deep && deep->getFrameCount() == 1,
          "Deep render reopened as a flat level");
  for (int i = 0; i < 7; ++i) xsh->getColumn(i)->setPreviewVisible(false);
  xsh->getStageObject(xsh->getStageObjectTree()->getCurrentCameraId())
      ->getParam(TStageObject::T_Z)
      ->setDefaultValue(0);
  xsh->setCell(0, 7, TXshCell(deep, deep->getFrameId(0)));
  const auto second = path.parent_path() / "again.exr";
  otexr::writeDeepScanlines(
      second, DeepExrExport::renderFrame(&scene, 0, limits), limits);
  const auto roundTrip = otexr::readDeepScanlines(second, 0, limits);
  checkSameImage(image, roundTrip);

  // The new point has the same camera distance as the first three retained
  // points. Its SO places it after columns 1 and 0 and before column 2.
  xsh->setCell(0, 6, TXshCell(level, TFrameId(1)));
  xsh->getColumn(6)->setPreviewVisible(true);
  xsh->getStageObject(TStageObjectId::ColumnId(6))
      ->getParam(TStageObject::T_SO)
      ->setDefaultValue(1);
  const auto combined = DeepExrExport::renderFrame(&scene, 0, limits);
  const auto empty    = DeepExrExport::renderFrame(&scene, 2, limits);
  require(combined.sampleCounts[pixel] == 5,
          "Deep input was flattened before merge");
  require(otexr::validateDeepImage(empty).offsets.back() == 0,
          "Blank sequence frame retained samples");

  // Reopen both frames as one level, including a frame with no samples.
  otexr::writeDeepScanlines(path.parent_path() / "mix.0001.exr", combined,
                            limits);
  otexr::writeDeepScanlines(path.parent_path() / "mix.0002.exr", empty, limits);
  auto *sequence = dynamic_cast<TXshDeepExrLevel *>(
      scene.loadLevel(TFilePath(dir.filePath("mix..exr"))));
  require(sequence && sequence->getFrameCount() == 2,
          "Deep sequence did not reopen as two drawings");
  xsh->getColumn(6)->setPreviewVisible(false);
  xsh->getColumn(7)->setPreviewVisible(false);
  for (int row = 0; row < 2; ++row)
    xsh->setCell(row, 8, TXshCell(sequence, sequence->getFrameId(row)));
  const auto mixed = DeepExrExport::renderFrame(&scene, 0, limits);
  checkSameImage(combined, mixed);
  checkSameImage(empty, DeepExrExport::renderFrame(&scene, 1, limits));

  const auto first    = otexr::validateDeepImage(mixed, limits).offsets[pixel];
  const auto &columns = std::get<std::vector<std::uint32_t>>(
      channel(mixed, "ColumnIndex").samples);
  const std::uint32_t order[] = {1, 0, 6, 2, 3};
  for (int i = 0; i < 5; ++i)
    require(columns[first + i] == order[i], "Merged depth or SO order changed");
  auto added = [&](const char *name) {
    const auto &values = channel(mixed, name).samples;
    return std::get<std::vector<float>>(values)[first + 2];
  };
  require(added("Z") == 1000 && added("ColumnZ") == 0 && added("SO") == 1,
          "New column lost camera distance, stage depth or stacking order");
}
}  // namespace

int main(int argc, char **argv) {
  QGuiApplication application(argc, argv);
  QObject mainScope(&application);
  mainScope.setObjectName("mainScope");
  try {
    TThread::init();
    QTemporaryDir directory;
    require(directory.isValid(), "cannot create test directory");
    const QDir dir(directory.path());
    dir.mkpath("stuff/profiles/layouts/rooms/Default");
    TEnv::setStuffDir(TFilePath(dir.filePath("stuff")));
    initStdFx();
    checkFrame(dir);
    return 0;
  } catch (const TException &error) {
    std::cerr << ::to_string(error.getMessage()) << std::endl;
  } catch (const std::exception &error) {
    std::cerr << error.what() << std::endl;
  }
  return 1;
}
