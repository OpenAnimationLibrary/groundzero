// Parameter-space regression tests for the shared vector Segment selector.
#include "../vectorsegment.h"

#include <iostream>

int main() {
  using namespace VectorSegment;
  int failures     = 0;
  const auto check = [&](const char *name, const Ranges &actual,
                         const Ranges &expected) {
    if (actual != expected) {
      std::cerr << "Unexpected vector segment ranges in " << name << '\n';
      ++failures;
    }
  };
  check("open end", touched({.6}, {0.}, false), {{0., .6}});
  check("junction tie", touched({.5}, {.5}, false), {});
  check("X or T with duplicate cuts",
        touched({.7, .3, .7}, {.5, .4, .5}, false), {{.3, .7}});
  check("self crossing", touched({.2, .8}, {.1, .9}, false),
        {{0., .2}, {.8, 1.}});
  check("short unselected arm", touched({.5, .5001}, {.25, .6}, false),
        {{0., .5}, {.5001, 1.}});
  check("ordered union", touched({.1, .6}, {.95, .4, .4}, false), {{.1, 1.}});
  check("loop seam", touched({.2, .8}, {.1}, true), {{0., .2}, {.8, 1.}});
  check("cut at seam", touched({.5, 1.}, {.1}, true), {{0., .5}});
  check("uncut loop", touched({}, {.5}, true), {{0., 1.}});
  check("untouched loop", touched({}, {}, true), {});
  const auto hits = touched({.1, .9}, {.2}, false);
  const Ranges masked{{.25, .4}, {.8, 1.}};
  check("unhide", clip(hits, masked), {{.25, .4}, {.8, .9}});
  const auto visible = clip(hits, complement(masked));
  check("delete preview", visible, {{.1, .25}, {.4, .8}});
  check("retained by splitter", complement(visible),
        {{0., .1}, {.25, .4}, {.8, 1.}});
  check("whole stroke erased", complement({{0., 1.}}), {});
  return failures ? 1 : 0;
}
