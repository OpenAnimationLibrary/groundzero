// The Geometric tool's rectangle and polygon builders in drawutil give the
// strokes the tool built before they moved there, point for point.

// drawutil.h includes tgl.h, whose inline helpers call the OpenGL API that
// macOS marks deprecated; nothing here draws.
#define GL_SILENCE_DEPRECATION

#include "drawutil.h"
#include "tstroke.h"

#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

// The vector branch of RectanglePrimitive::makeStroke as the tool had it,
// followed by the tool's own setSelfLoop.
std::vector<TThickPoint> toolRectangle(double thick, const TRectD& selArea) {
  std::vector<TThickPoint> points(17);

  points[0] = TThickPoint(selArea.x1, selArea.y1, thick);
  points[1] = TThickPoint(selArea.x1, selArea.y1, thick) + TPointD(-0.01, 0);

  points[3] = TThickPoint(selArea.x0, selArea.y1, thick) + TPointD(0.01, 0);
  points[4] = TThickPoint(selArea.x0, selArea.y1, thick);
  points[5] = TThickPoint(selArea.x0, selArea.y1, thick) + TPointD(0, -0.01);

  points[7] = TThickPoint(selArea.x0, selArea.y0, thick) + TPointD(0, 0.01);
  points[8] = TThickPoint(selArea.x0, selArea.y0, thick);
  points[9] = TThickPoint(selArea.x0, selArea.y0, thick) + TPointD(0.01, 0);

  points[11] = TThickPoint(selArea.x1, selArea.y0, thick) + TPointD(-0.01, 0);
  points[12] = TThickPoint(selArea.x1, selArea.y0, thick);
  points[13] = TThickPoint(selArea.x1, selArea.y0, thick) + TPointD(0, 0.01);

  points[15] = points[0] + TPointD(0, -0.01);
  points[16] = points[0];

  points[2]  = 0.5 * (points[1] + points[3]);
  points[6]  = 0.5 * (points[5] + points[7]);
  points[10] = 0.5 * (points[9] + points[11]);
  points[14] = 0.5 * (points[13] + points[15]);

  TStroke stroke(points);
  stroke.setSelfLoop();
  std::vector<TThickPoint> result;
  for (int i = 0; i < stroke.getControlPointCount(); ++i)
    result.push_back(stroke.getControlPoint(i));
  return result;
}

TPointD computeSpeed(TPointD p0, TPointD p1, double factor) {
  TPointD d = p1 - p0;
  return (d == TPointD()) ? TPointD() : d * (factor / norm(d));
}

// The vector branch of PolygonPrimitive::makeStroke as the tool had it,
// followed by the tool's own setSelfLoop.
std::vector<TThickPoint> toolPolygon(double thick, TPointD m_centre,
                                     double m_radius, int edgeCount) {
  double angleDiff = M_2PI / (double)edgeCount;
  double angle     = (3 * M_PI + angleDiff) * 0.5;

  std::vector<TThickPoint> points(4 * edgeCount + 1);
  int i;
  for (i = 0; i <= (int)points.size(); i += 4) {
    points[i] = TThickPoint(
        m_centre + TPointD(cos(angle) * m_radius, sin(angle) * m_radius),
        thick);
    angle += angleDiff;
  }
  for (i = 0; i < (int)points.size() - 1; i += 4) {
    TPointD vertex           = convert(points[i]);
    TPointD nextVertex       = convert(points[i + 4]);
    TPointD speed            = computeSpeed(vertex, nextVertex, 0.01);
    TPointD speedOutPoint    = vertex + speed;
    TPointD speedInNextPoint = nextVertex - speed;
    TPointD middlePoint      = 0.5 * (speedOutPoint + speedInNextPoint);
    points[i + 1]            = TThickPoint(speedOutPoint, thick);
    points[i + 2]            = TThickPoint(middlePoint, thick);
    points[i + 3]            = TThickPoint(speedInNextPoint, thick);
  }
  TStroke stroke(points);
  stroke.setSelfLoop();
  std::vector<TThickPoint> result;
  for (i = 0; i < stroke.getControlPointCount(); ++i)
    result.push_back(stroke.getControlPoint(i));
  return result;
}

// The tool calls setSelfLoop once more on what the builder returns.
void requireToolStroke(TStroke* built, const std::vector<TThickPoint>& expected,
                       const char* message) {
  std::unique_ptr<TStroke> stroke(built);
  require(stroke && stroke->isSelfLoop(), message);
  stroke->setSelfLoop();
  require(stroke->getControlPointCount() == int(expected.size()), message);
  for (int i = 0; i < stroke->getControlPointCount(); ++i) {
    const TThickPoint point = stroke->getControlPoint(i);
    require(point.x == expected[i].x && point.y == expected[i].y &&
                point.thick == expected[i].thick,
            message);
  }
}

void rectangles() {
  const std::vector<TRectD> areas{{0, 0, 10, 5},
                                  {-3.25, -7.5, 4.125, 2},
                                  {-32768, -32768, 32768, 32768},
                                  {0.001, 0.002, 0.003, 0.0041},
                                  {1e-9, -1e-9, 2e-9, 1e-9},
                                  {17.3333333, 1.0 / 3, 99.9, 40.07}};
  for (const TRectD& area : areas)
    for (double thick : {0.0, 0.05, 1.37, 255.0})
      requireToolStroke(makeRectangularStroke(thick, area),
                        toolRectangle(thick, area),
                        "The rectangle differs from the Geometric tool's");
  std::unique_ptr<TStroke> pinned(makeRectangularStroke(2, {0, 0, 10, 5}));
  require(pinned->getControlPoint(0) == TThickPoint(10, 5, 2) &&
              pinned->getControlPoint(1) == TThickPoint(9.99, 5, 2) &&
              pinned->getControlPoint(4) == TThickPoint(0, 5, 2) &&
              pinned->getControlPoint(8) == TThickPoint(0, 0, 2) &&
              pinned->getControlPoint(12) == TThickPoint(10, 0, 2) &&
              pinned->getControlPoint(16) == TThickPoint(10, 5, 2),
          "The rectangle's corners moved");
}

void polygons() {
  const std::vector<TPointD> centres{
      {0, 0}, {-12.5, 40.25}, {32000, -32000}, {1.0 / 3, 2.0 / 7}};
  for (int edges = 1; edges <= 64; ++edges)
    for (const TPointD& centre : centres)
      for (double radius : {0.0, 0.01, 1.0, 100.0 / 3, 500.0})
        requireToolStroke(makePolygonalStroke(1.5, centre, radius, edges),
                          toolPolygon(1.5, centre, radius, edges),
                          "The polygon differs from the Geometric tool's");
  std::unique_ptr<TStroke> square(makePolygonalStroke(0, {0, 0}, 10, 4));
  require(square->getControlPointCount() == 17,
          "A square polygon has 17 control points");
  // The first corner is at 315 degrees, the next at 45 degrees.
  const TThickPoint first = square->getControlPoint(0);
  require(std::abs(first.x - 10 / std::sqrt(2.0)) < 1e-9 &&
              std::abs(first.y + 10 / std::sqrt(2.0)) < 1e-9,
          "The polygon's first corner moved");
  const TThickPoint second = square->getControlPoint(4);
  require(std::abs(second.x - 10 / std::sqrt(2.0)) < 1e-9 &&
              std::abs(second.y - 10 / std::sqrt(2.0)) < 1e-9,
          "The polygon no longer turns counterclockwise");
}

}  // namespace

int main() {
  try {
    rectangles();
    polygons();
  } catch (const std::exception& error) {
    std::cerr << "drawutil: " << error.what() << '\n';
    return 1;
  }
  std::cout << "drawutil: rectangle and polygon builders PASS\n";
  return 0;
}
