// SPDX-License-Identifier: BSD-3-Clause

// The editor deletes a camera without renumbering the ones after it, so a
// scene can hold Camera1 and Camera3. The scene properties save the cameras as
// a list without ids, which skips the gap, and loading gave the i-th saved
// camera to CameraId(i): the saved pair went to Camera1 and a new Camera2,
// and the scene reopened with three cameras, one of them a copy of the third
// (E23). TSceneProperties::cloneCamerasTo now gives the i-th saved camera to
// the i-th camera the tree holds. This test saves the cameras of a sheet
// whose middle camera was deleted and loads them into a sheet that holds the
// cameras the scene file names, then into sheets with no gap and with no
// camera objects at all.

#include "toonz/sceneproperties.h"
#include "toonz/tcamera.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectid.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

TStageObjectTree* treeOf(const TXsheetP& sheet) {
  return sheet->getStageObjectTree();
}

// The camera with this index, made when the tree has none
TCamera* cameraAt(const TXsheetP& sheet, int index) {
  return treeOf(sheet)
      ->getStageObject(TStageObjectId::CameraId(index))
      ->getCamera();
}

bool hasCamera(const TXsheetP& sheet, int index) {
  return treeOf(sheet)->getStageObject(TStageObjectId::CameraId(index),
                                       false) != nullptr;
}

// A sheet whose cameras at these indexes are 100, 200, 300 ... pixels wide by
// their place in the list, or one pixel wide when `blank`: the scene file
// names the camera objects, the saved list gives their settings.
TXsheetP sheetWith(const std::vector<int>& indexes, bool blank) {
  TXsheetP sheet = new TXsheet();
  int place      = 0;
  for (int index : indexes)
    cameraAt(sheet, index)
        ->setRes(TDimension(blank ? 1 : 100 * ++place, 50));
  return sheet;
}

int widthAt(const TXsheetP& sheet, int index) {
  return cameraAt(sheet, index)->getRes().lx;
}

void requireWidth(const TXsheetP& sheet, int index, int width,
                  const std::string& what) {
  require(hasCamera(sheet, index), what + ": Camera" +
                                       std::to_string(index + 1) +
                                       " is missing");
  require(widthAt(sheet, index) == width,
          what + ": Camera" + std::to_string(index + 1) + " is " +
              std::to_string(widthAt(sheet, index)) + " pixels wide, not " +
              std::to_string(width));
}

void checkADeletedMiddleCameraDoesNotReopenAsAThirdCamera() {
  TXsheetP saved = sheetWith({0, 1, 2}, false);
  treeOf(saved)->removeStageObject(TStageObjectId::CameraId(1));
  require(treeOf(saved)->getCameraCount() == 2,
          "deleting a camera leaves two cameras");
  TSceneProperties properties;
  properties.cloneCamerasFrom(treeOf(saved));

  TXsheetP reopened = sheetWith({0, 2}, true);
  properties.cloneCamerasTo(treeOf(reopened));
  require(treeOf(reopened)->getCameraCount() == 2,
          "the reopened sheet has " +
              std::to_string(treeOf(reopened)->getCameraCount()) +
              " cameras, not two");
  require(!hasCamera(reopened, 1), "a camera was made for the deleted Camera2");
  requireWidth(reopened, 0, 100, "first camera");
  requireWidth(reopened, 2, 300, "third camera");
  std::cout << "  a deleted middle camera is not made again on load"
            << std::endl;
}

void checkCamerasWithoutAGapKeepTheirOwnSettings() {
  TXsheetP saved = sheetWith({0, 1, 2}, false);
  TSceneProperties properties;
  properties.cloneCamerasFrom(treeOf(saved));

  TXsheetP reopened = sheetWith({0, 1, 2}, true);
  properties.cloneCamerasTo(treeOf(reopened));
  require(treeOf(reopened)->getCameraCount() == 3, "three cameras reopen");
  for (int index = 0; index < 3; ++index)
    requireWidth(reopened, index, 100 * (index + 1), "no gap");
  std::cout << "  cameras without a gap keep their own settings" << std::endl;
}

void checkCamerasOnlyInTheListAreMade() {
  TXsheetP saved = sheetWith({0, 1, 2}, false);
  TSceneProperties properties;
  properties.cloneCamerasFrom(treeOf(saved));

  TXsheetP reopened = new TXsheet();
  properties.cloneCamerasTo(treeOf(reopened));
  require(treeOf(reopened)->getCameraCount() == 3,
          "three cameras are made from the list");
  for (int index = 0; index < 3; ++index)
    requireWidth(reopened, index, 100 * (index + 1), "list only");
  std::cout << "  cameras that exist only in the list are made in order"
            << std::endl;
}

}  // namespace

int main() {
  try {
    checkADeletedMiddleCameraDoesNotReopenAsAThirdCamera();
    checkCamerasWithoutAGapKeepTheirOwnSettings();
    checkCamerasOnlyInTheListAreMade();
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "cameraids: PASS" << std::endl;
  return 0;
}
