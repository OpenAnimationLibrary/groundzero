// SPDX-License-Identifier: BSD-3-Clause

// Rig state of a stage object: the pins of an IK chain, the offset layers and
// the published channels (BUGS W6R-2, W6R-3 and W6R-4). Each check builds the
// state in memory, drives the editor's own code and reads the result back.

#include "toonz/tpinnedrangeset.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectcmd.h"
#include "toonz/tstageobjectid.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"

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

void requireNear(double value, double expected, double tolerance,
                 const std::string& what) {
  require(std::abs(value - expected) <= tolerance,
          what + " is " + std::to_string(value) + " instead of " +
              std::to_string(expected) + " (a difference of " +
              std::to_string(std::abs(value - expected)) + ")");
}

// W6R-2: the placement an IK foot is pinned at is saved with every digit.
// Six significant digits moved a reopened foot by up to about 1e-5 inch.
void checkAPinnedPlacementReopensExactly(const QString& directory) {
  const TAffine placement(1.0 / 3.0, 2.0 / 7.0, -1.0 / 9.0, -5.0 / 11.0,
                          10.0 / 13.0, 1234.5678901234567);
  TPinnedRangeSet saved;
  saved.setRange(2, 9);
  saved.setPlacement(placement);

  const QString path = QDir(directory).filePath("pinned.xml");
  {
    TOStream os(toPath(path));
    require(os.checkStatus(), "cannot open the file to save the pins");
    os.openChild("pins");
    saved.saveData(os);
    os.closeChild();
  }

  TPinnedRangeSet loaded;
  TIStream is(toPath(path));
  std::string tag;
  require(is.matchTag(tag) && tag == "pins", "no pins tag");
  require(is.matchTag(tag) && tag == "pinnedStatus", "no pinnedStatus tag");
  loaded.loadData(is);
  is.matchEndTag();

  require(loaded.getRangeCount() == 1 && loaded.isPinned(2) &&
              loaded.isPinned(9) && !loaded.isPinned(10),
          "the pinned range did not reopen");
  const TAffine& back      = loaded.getPlacement();
  const double expected[6] = {placement.a11, placement.a12, placement.a13,
                              placement.a21, placement.a22, placement.a23};
  const double actual[6]   = {back.a11, back.a12, back.a13,
                              back.a21, back.a22, back.a23};
  const char* names[6]     = {"a11", "a12", "a13", "a21", "a22", "a23"};
  for (int i = 0; i < 6; ++i)
    requireNear(actual[i], expected[i], 1e-12,
                std::string("the reopened placement ") + names[i]);
  std::cout << "  a pinned placement reopens to the last digit" << std::endl;
}

// W6R-3: evaluating an IK root at a frame where none of its bones is pinned
// turned the root into an XY object for good, which also changed what it
// returned at the frames that are pinned. Two identical chains: one is read
// at the pinned frame only, the other first at a frame that is not pinned.
struct Chain final {
  TXsheetP sheet = new TXsheet();
  TStageObject* root;
  TStageObject* foot;

  Chain() {
    TStageObjectTree* tree = sheet->getStageObjectTree();
    root = tree->getStageObject(TStageObjectId::PegbarId(1), true);
    foot = tree->getStageObject(TStageObjectId::PegbarId(2), true);
    foot->setParent(root->getId());
    root->getParam(TStageObject::T_X)->setDefaultValue(2);
    foot->getParam(TStageObject::T_Y)->setDefaultValue(-1);
    foot->getPinnedRangeSet()->setRange(5, 9);
    root->setStatus(TStageObject::IK);
  }
};

void checkAnIkRootStaysIkAtAFrameWithoutAPin() {
  Chain onlyPinned;
  const TAffine expected = onlyPinned.root->getPlacement(5);
  require(onlyPinned.root->getStatus() == TStageObject::IK,
          "reading the pinned frame changed the root's status");

  Chain uncoveredFirst;
  uncoveredFirst.root->getPlacement(0);
  require(uncoveredFirst.root->getStatus() == TStageObject::IK,
          "an IK root became status " +
              std::to_string(uncoveredFirst.root->getStatus()) +
              " after a frame where no bone is pinned");
  const TAffine placement = uncoveredFirst.root->getPlacement(5);
  requireNear(placement.a13, expected.a13, 1e-9, "the root's x at frame 5");
  requireNear(placement.a23, expected.a23, 1e-9, "the root's y at frame 5");
  std::cout << "  an IK root stays IK after a frame with no pinned bone"
            << std::endl;
}

// A stage object written to and read from a scene file, as the scene does
void saveObject(TStageObject& object, const QString& path) {
  TOStream os(toPath(path));
  require(os.checkStatus(), "cannot open the file to save the object");
  os.openChild("object");
  object.saveData(os);
  os.closeChild();
}

void loadObject(TStageObject& object, const QString& path) {
  TIStream is(toPath(path));
  std::string tag;
  require(is.matchTag(tag) && tag == "object", "no object tag");
  object.loadData(is);
  is.matchEndTag();
}

TStageObject* objectOf(const TXsheetP& sheet, const TStageObjectId& id) {
  return sheet->getStageObjectTree()->getStageObject(id, true);
}

TStageObject::PublishedChannel portOf(const std::wstring& name,
                                      TStageObject::Channel channel) {
  TStageObject::PublishedChannel port;
  port.m_name    = name;
  port.m_channel = channel;
  return port;
}

// W6R-4 (NF-R-3): a port on the focus or the aperture of a camera was saved
// without its channel and reopened as a port on X.
void checkCameraPortsKeepTheirChannel(const QString& directory) {
  TXsheetP saved       = new TXsheet();
  TStageObject* camera = objectOf(saved, TStageObjectId::CameraId(0));
  camera->insertPublishedChannel(-1, portOf(L"Focus", TStageObject::T_FocusZ));
  camera->insertPublishedChannel(-1, portOf(L"Blur", TStageObject::T_Aperture));
  camera->insertPublishedChannel(-1, portOf(L"Slide", TStageObject::T_X));
  const QString path = QDir(directory).filePath("camera.xml");
  saveObject(*camera, path);

  TXsheetP reopened  = new TXsheet();
  TStageObject* back = objectOf(reopened, TStageObjectId::CameraId(0));
  loadObject(*back, path);
  require(back->getPublishedChannelCount() == 3,
          "the camera ports did not reopen");
  const TStageObject::Channel expected[3] = {
      TStageObject::T_FocusZ, TStageObject::T_Aperture, TStageObject::T_X};
  for (int i = 0; i < 3; ++i)
    require(back->getPublishedChannel(i).m_channel == expected[i],
            "port " + std::to_string(i) + " reopened on channel " +
                std::to_string(back->getPublishedChannel(i).m_channel) +
                " instead of " + std::to_string(expected[i]));
  std::cout << "  camera focus and aperture ports keep their channel"
            << std::endl;
}

// W6R-4 (NF-R-4): the editor keeps layer and port names unique, because the
// weights and the ports find their layer by name. A scene file with two layers
// or two ports of one name was loaded, and the second one then answered to
// the first one's curve. It is refused.
bool loadIsRefused(const QString& path, const std::string& expectedWord) {
  TXsheetP sheet = new TXsheet();
  try {
    loadObject(*objectOf(sheet, TStageObjectId::PegbarId(1)), path);
  } catch (const TException& error) {
    const std::string message = ::to_string(error.getMessage());
    require(message.find(expectedWord) != std::string::npos,
            "the refusal does not name the duplicate: " + message);
    return true;
  }
  return false;
}

void checkDuplicateNamesAreRefusedOnLoad(const QString& directory) {
  TXsheetP sheet       = new TXsheet();
  TStageObject* object = objectOf(sheet, TStageObjectId::PegbarId(1));
  object->insertOffsetLayer(-1, object->createOffsetLayer(L"Arm"));
  object->insertOffsetLayer(-1, object->createOffsetLayer(L"Leg"));
  object->insertPublishedChannel(-1, portOf(L"Slide", TStageObject::T_X));
  object->insertPublishedChannel(-1, portOf(L"Lift", TStageObject::T_Y));
  const QString distinct = QDir(directory).filePath("distinct.xml");
  saveObject(*object, distinct);
  require(!loadIsRefused(distinct, "Arm"),
          "an object with distinct layer and port names was refused");

  object->insertOffsetLayer(-1, object->createOffsetLayer(L"Arm"));
  const QString layers = QDir(directory).filePath("layers.xml");
  saveObject(*object, layers);
  require(loadIsRefused(layers, "Arm"),
          "two offset layers named Arm were loaded");
  object->removeOffsetLayer(2);

  object->insertPublishedChannel(-1, portOf(L"Slide", TStageObject::T_Z));
  const QString ports = QDir(directory).filePath("ports.xml");
  saveObject(*object, ports);
  require(loadIsRefused(ports, "Slide"), "two ports named Slide were loaded");
  std::cout << "  duplicate layer and port names are refused on load"
            << std::endl;
}

// W6R-4 (NF-R-1): baking a layer added its curve to the base at the keys, and
// where the base key was an expression or a file the sum could not be written
// (TDoubleParam::setValue refuses it), but the layer was cleared all the same:
// its animation was lost. A layer that can't be baked is refused as it is.
void setKey(TDoubleParam* curve, double frame, double value,
            TDoubleKeyframe::Type type = TDoubleKeyframe::Linear) {
  TDoubleKeyframe key(frame, value);
  key.m_type = type;
  if (type == TDoubleKeyframe::Expression) key.m_expressionText = "7";
  curve->setKeyframe(key);
}

// An object whose X is keyed 0 -> 5 over ten frames, with a layer "Sway" that
// adds 1 -> 3 at weight 1
TStageObject* objectWithALayer(const TXsheetP& sheet,
                               TDoubleKeyframe::Type baseType) {
  TStageObject* object = objectOf(sheet, TStageObjectId::PegbarId(1));
  setKey(object->getParam(TStageObject::T_X), 0, 0, baseType);
  setKey(object->getParam(TStageObject::T_X), 10, 5);
  TStageObject::OffsetLayer layer = object->createOffsetLayer(L"Sway");
  setKey(layer.m_channels[TStageObject::T_X].getPointer(), 0, 1);
  setKey(layer.m_channels[TStageObject::T_X].getPointer(), 10, 3);
  object->insertOffsetLayer(-1, layer);
  return object;
}

void checkBakeRefusesALayerItCannotWrite() {
  TXsheetP sheet = new TXsheet();
  TXsheetHandle handle;
  handle.setXsheet(sheet.getPointer());
  TStageObject* object = objectWithALayer(sheet, TDoubleKeyframe::Expression);
  const TStageObjectId id = object->getId();
  TDoubleParam* base      = object->getParam(TStageObject::T_X);
  TDoubleParam* curve     = object->getOffsetParam(0, TStageObject::T_X);

  require(TStageObjectCmd::hasUnbakeableOffsetSegment(id, 0, &handle),
          "a base with an expression key is not reported as unbakeable");
  require(!TStageObjectCmd::bakeOffsetLayer(id, 0, &handle),
          "a layer over an expression key was baked");
  require(curve->getKeyframeCount() == 2,
          "the refused bake changed the layer's keys: " +
              std::to_string(curve->getKeyframeCount()) + " left of 2");
  require(base->getKeyframeCount() == 2 &&
              base->getKeyframe(0).m_type == TDoubleKeyframe::Expression,
          "the refused bake changed the base channel");
  std::cout << "  a bake over an expression key is refused and changes nothing"
            << std::endl;
}

void checkBakeStillWritesTheSumOverKeys() {
  TXsheetP sheet = new TXsheet();
  TXsheetHandle handle;
  handle.setXsheet(sheet.getPointer());
  TStageObject* object    = objectWithALayer(sheet, TDoubleKeyframe::Linear);
  const TStageObjectId id = object->getId();
  TDoubleParam* base      = object->getParam(TStageObject::T_X);
  TDoubleParam* curve     = object->getOffsetParam(0, TStageObject::T_X);

  require(!TStageObjectCmd::hasUnbakeableOffsetSegment(id, 0, &handle),
          "a base with linear keys is reported as unbakeable");
  require(TStageObjectCmd::bakeOffsetLayer(id, 0, &handle),
          "a layer over linear keys was not baked");
  requireNear(base->getValue(0), 1, 1e-9, "the baked base at frame 0");
  requireNear(base->getValue(10), 8, 1e-9, "the baked base at frame 10");
  require(curve->getKeyframeCount() == 0, "the baked layer keeps its keys");
  std::cout << "  a bake over linear keys adds the layer to the base"
            << std::endl;
}

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  try {
    QTemporaryDir directory;
    require(directory.isValid(), "no temporary directory");
    checkAPinnedPlacementReopensExactly(directory.path());
    checkAnIkRootStaysIkAtAFrameWithoutAPin();
    checkCameraPortsKeepTheirChannel(directory.path());
    checkDuplicateNamesAreRefusedOnLoad(directory.path());
    checkBakeRefusesALayerItCannotWrite();
    checkBakeStillWritesTheSumOverKeys();
  } catch (const TException& error) {
    std::cerr << "FAIL: " << ::to_string(error.getMessage()) << std::endl;
    return 1;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "stageobjectrig: PASS" << std::endl;
  return 0;
}
