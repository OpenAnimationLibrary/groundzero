// Regression test of the bilinear inverse of tdistort.h (BilinearDistorter
// and BilinearDistorterBase): the preimages it returns are the convex
// coordinates of the point, never an infinite or NaN coordinate, also where
// the quadratic it solves has a root that is no preimage. Corner Pin's bounds
// are drawn from them, and one NaN there lost the texture of a Corner Pin
// whose single corner was moved along an edge.

#include "toonz/tdistort.h"

#include "tgeometry.h"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

bool finite(const TPointD& p) {
  return std::isfinite(p.x) && std::isfinite(p.y);
}

struct Quad {
  const char* name;
  TPointD p00, p10, p01, p11;

  TPointD map(double u, double v) const {
    return (1 - v) * (1 - u) * p00 + (1 - v) * u * p10 + (1 - u) * v * p01 +
           u * v * p11;
  }
};

// Quads of 800 units like the Corner Pin default, with one corner moved along
// an edge (the bilinear term is then parallel to that edge), turned a quarter
// (an edge along the y axis), skewed, and pulled out along a diagonal.
std::vector<Quad> quads() {
  return {
      {"square", TPointD(-400, -400), TPointD(400, -400), TPointD(-400, 400),
       TPointD(400, 400)},
      {"bottom right along x", TPointD(-400, -400), TPointD(500, -400),
       TPointD(-400, 400), TPointD(400, 400)},
      {"top left along x", TPointD(-400, -400), TPointD(400, -400),
       TPointD(-500, 400), TPointD(400, 400)},
      {"quarter turn", TPointD(-400, -400), TPointD(-400, 400),
       TPointD(400, -400), TPointD(400, 400)},
      {"skew", TPointD(-400, -380), TPointD(430, -420), TPointD(-390, 410),
       TPointD(520, 500)},
      {"top right pulled out", TPointD(-400, -400), TPointD(400, -400),
       TPointD(-400, 400), TPointD(800, 800)},
  };
}

// The preimages through the distorter's own class. Both are final, so the
// call is a direct one and needs the inverse and the map to be exported from
// the library (BUGS W8-3: BilinearDistorter's inverse of a point and
// BilinearDistorterBase's map were inline in the source file, which no other
// module could link to).
template <typename Distorter>
int preimagesOf(const Distorter& distorter, const TPointD& p,
                TPointD* results) {
  return distorter.invMap(p, results);
}

// The unit square as the source makes a preimage the convex coordinates.
BilinearDistorter distorterOf(const Quad& quad) {
  return BilinearDistorter(TPointD(0, 0), TPointD(1, 0), TPointD(0, 1),
                           TPointD(1, 1), quad.p00, quad.p10, quad.p01,
                           quad.p11);
}

void testPreimagesAreTheConvexCoordinates() {
  for (const Quad& quad : quads()) {
    const BilinearDistorter distorter = distorterOf(quad);
    for (const double u : {0.1, 0.25, 0.5, 0.75, 0.9})
      for (const double v : {0.1, 0.25, 0.5, 0.75, 0.9}) {
        TPointD preimages[2];
        const int count = preimagesOf(distorter, quad.map(u, v), preimages);
        require(count >= 1 && count <= distorter.maxInvCount(), quad.name);
        bool found = false;
        for (int i = 0; i < count; ++i) {
          require(finite(preimages[i]), "a preimage is not finite");
          found = found || norm(preimages[i] - TPointD(u, v)) < 1e-6;
        }
        require(found, "the convex coordinates are not among the preimages");
      }
  }
}

// The same through BilinearDistorterBase, whose source is the rectangle it is
// given.
void testBaseDistorterAgrees() {
  for (const Quad& quad : quads()) {
    const BilinearDistorterBase distorter(
        TPointD(0, 0), TPointD(1, 0), TPointD(0, 1), TPointD(1, 1), quad.p00,
        quad.p10, quad.p01, quad.p11);
    TPointD preimages[2];
    const int count = preimagesOf(distorter, quad.map(0.3, 0.6), preimages);
    require(count >= 1, quad.name);
    bool found = false;
    for (int i = 0; i < count; ++i) {
      require(finite(preimages[i]), "a base preimage is not finite");
      found = found || norm(preimages[i] - TPointD(0.3, 0.6)) < 1e-6;
    }
    require(found, "the base distorter lost the convex coordinates");
    require(norm(distorter.map(TPointD(0.3, 0.6)) - quad.map(0.3, 0.6)) < 1e-6,
            "the base distorter maps the source rectangle wrongly");
  }
}

// A rectangle of the destination the size of a small camera, at the centre
// of the quad, is bounded by a finite rectangle that holds the source point
// of its centre.
void testRectBoundIsFinite() {
  for (const Quad& quad : quads()) {
    const BilinearDistorter distorter   = distorterOf(quad);
    const TQuadDistorter& quadDistorter = distorter;
    const TRectD bound = quadDistorter.invMap(TRectD(-16, -16, 16, 16));
    require(std::isfinite(bound.x0) && std::isfinite(bound.y0) &&
                std::isfinite(bound.x1) && std::isfinite(bound.y1),
            "the bound of a rectangle is not finite");
    TPointD preimages[2];
    const int count = preimagesOf(distorter, TPointD(0, 0), preimages);
    bool held       = false;
    for (int i = 0; i < count; ++i)
      held =
          held || (bound.x0 <= preimages[i].x && preimages[i].x <= bound.x1 &&
                   bound.y0 <= preimages[i].y && preimages[i].y <= bound.y1);
    require(held, "the bound of a rectangle does not hold its centre");
  }
}

// A quad collapsed to a point has no inverse: no preimage is returned, and
// none is NaN.
void testCollapsedQuadHasNoPreimage() {
  const TPointD corner(10, 10);
  const BilinearDistorter distorter(TPointD(0, 0), TPointD(1, 0), TPointD(0, 1),
                                    TPointD(1, 1), corner, corner, corner,
                                    corner);
  TPointD preimages[2];
  require(preimagesOf(distorter, TPointD(0, 0), preimages) == 0,
          "a collapsed quad has a preimage");
}

}  // namespace

int main() {
  try {
    testPreimagesAreTheConvexCoordinates();
    testBaseDistorterAgrees();
    testRectBoundIsFinite();
    testCollapsedQuadHasNoPreimage();
  } catch (const std::exception& e) {
    std::cerr << "tdistort_test failed: " << e.what() << std::endl;
    return 1;
  }

  std::cout << "tdistort_test passed" << std::endl;
  return 0;
}
