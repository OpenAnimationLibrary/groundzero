// Standalone test of split planning, index shifts and undo recording.
// Compile as C++17 with the tnztools directory on the include path.
#include <cassert>
#include <stdexcept>
#include "vectorsegment.h"

struct Target {
  int strokeIndex;
  VectorSegment::Ranges ranges;
};
struct Drawing {
  std::vector<int> ids{0, 1, 2, 3};
  int getStrokeCount() const { return int(ids.size()); }
  int getVIStroke(int i) const { return ids.at(i); }
  void validateStrokeSplit(int i, const VectorSegment::Ranges &) {
    if (i == 2) throw std::invalid_argument("bad split");
  }
  void deleteStroke(int i) { ids.erase(ids.begin() + i); }
  void splitStroke(int i, const VectorSegment::Ranges &ranges) {
    int id = ids.at(i);
    deleteStroke(i);
    // Stroke 3 is a loop with the seam inside a retained segment.
    ids.insert(ids.begin() + i, ranges.size() - (id == 3), id);
  }
};
struct Recorder {
  std::vector<int> before, after;
  void oldStroke(int i, int id) {
    assert(i == id);
    before.push_back(i);
  }
  void newStroke(int i, int id) {
    assert(id == (i == 3 ? 3 : 0));
    after.push_back(i);
  }
};

#include "vectorsegmentdeletion.h"
int main() {
  Drawing drawing;
  Recorder undo;
  std::vector<Target> plan{{0, {{.4, .6}, {.2, .5}}},
                           {1, {{0, 1}}}, {3, {{.1, .2}}}};
  VectorSegment::prepare(&drawing, plan);
  assert((plan[0].ranges == VectorSegment::Ranges{{0, .2}, {.6, 1}}));
  Drawing preview = drawing;
  VectorSegment::apply(&preview, plan, static_cast<Recorder *>(nullptr));
  VectorSegment::apply(&drawing, plan, &undo);
  assert(preview.ids == drawing.ids);
  assert((drawing.ids == std::vector<int>{0, 0, 2, 3}));
  assert((undo.before == std::vector<int>{3, 1, 0}));
  assert((undo.after == std::vector<int>{0, 1, 3}));
  std::vector<Target> invalid{{0, {{0, 1}}}, {2, {{.3, .7}}}};
  try {
    VectorSegment::prepare(&drawing, invalid);
    assert(false);
  } catch (const std::invalid_argument &) {
    assert(drawing.ids == preview.ids);
  }
}
