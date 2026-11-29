// The tracker objects of a level are numbered by position in id order, and
// their ids need not be consecutive: deleting object 0 leaves 1 and 2. The
// index lookups read the map by key, so a gap made getObjectFromIndex return
// a null object that the Tracker popup then dereferenced (W6TK-1).

#include "toonz/hook.h"

#include "tfilepath.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const std::string &message) {
  if (!condition) throw std::runtime_error(message);
}

void hookWithObject(HookSet &hooks, int objectId) {
  Hook *hook = hooks.addHook();
  require(hook != nullptr, "no hook could be added");
  hook->setTrackerObjectId(objectId);
  hook->setAPos(TFrameId(1), TPointD(objectId, 0));
}

void idsWithAGapAreNumberedByPosition() {
  HookSet hooks;
  hookWithObject(hooks, 1);
  hookWithObject(hooks, 2);
  TrackerObjectsSet *objects = hooks.getTrackerObjectsSet();
  require(objects->getTrackerObjectsCount() == 2,
          "the two tracker objects were not found");
  TrackerObject *first  = objects->getObjectFromIndex(0);
  TrackerObject *second = objects->getObjectFromIndex(1);
  require(first && second, "an index inside the count gave no object");
  require(first->getId() == 1 && second->getId() == 2,
          "objects are not numbered by position in id order");
  require(objects->getTrackerObjectsCount() == 2,
          "looking an object up by index added an empty one");
  require(objects->getIdFromIndex(0) == 1 && objects->getIdFromIndex(1) == 2,
          "the id of an index is wrong");
  require(objects->getIndexFromId(1) == 0 && objects->getIndexFromId(2) == 1,
          "the index of an id is wrong");
  require(objects->getIndexFromId(0) == -1,
          "the index of a missing id is not -1");
}

void denseIdsKeepTheirNumbers() {
  HookSet hooks;
  for (int id = 0; id < 3; ++id) hookWithObject(hooks, id);
  TrackerObjectsSet *objects = hooks.getTrackerObjectsSet();
  for (int index = 0; index < 3; ++index) {
    TrackerObject *object = objects->getObjectFromIndex(index);
    require(object && object->getId() == index &&
                objects->getIndexFromId(index) == index,
            "dense ids are no longer numbered by their value");
  }
}

}  // namespace

int main() {
  try {
    idsWithAGapAreNumberedByPosition();
    denseIdsKeepTheirNumbers();
  } catch (const std::exception &failure) {
    std::cerr << "FAIL: " << failure.what() << std::endl;
    return 1;
  }
  std::cout << "trackerobjects: PASS" << std::endl;
  return 0;
}
