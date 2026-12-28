#pragma once

#include "toonz/amlevelrender.h"
#include "glbviewer.h"
#include <QVector3D>
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace ModelViewer {
inline float surfaceOpacity(const otam::Triangle &t) { return t.opacity; }
inline float surfaceOpacity(const otglb::ViewerTriangle &) { return 1.f; }

template <class Mesh>
std::shared_ptr<otglb::ViewerGeometry> viewerBounds(const Mesh &mesh,
                                                    double units = 1) {
  auto result                    = std::make_shared<otglb::ViewerGeometry>();
  result->stageUnitsPerModelUnit = units;
  result->wireframe              = true;
  if (mesh.triangles.empty()) return result;
  std::array<double, 6> b;
  const auto &first = mesh.triangles.front().vertices[0];
  b = {{first[0], first[1], first[2], first[0], first[1], first[2]}};
  for (const auto &t : mesh.triangles)
    for (const auto &p : t.vertices)
      for (int k = 0; k < 3; ++k) {
        b[k]     = std::min(b[k], p[k]);
        b[k + 3] = std::max(b[k + 3], p[k]);
      }
  const otam::Vec3 corners[] = {{{b[0], b[1], b[2]}}, {{b[3], b[1], b[2]}},
                                {{b[3], b[4], b[2]}}, {{b[0], b[4], b[2]}},
                                {{b[0], b[1], b[5]}}, {{b[3], b[1], b[5]}},
                                {{b[3], b[4], b[5]}}, {{b[0], b[4], b[5]}}};
  const int faces[][3]       = {{0, 1, 2}, {0, 2, 3}, {4, 5, 6}, {4, 6, 7},
                                {0, 1, 5}, {0, 5, 4}, {2, 3, 7}, {2, 7, 6},
                                {0, 3, 7}, {0, 7, 4}, {1, 2, 6}, {1, 6, 5}};
  for (const auto &f : faces)
    result->triangles.push_back(
        {{{corners[f[0]], corners[f[1]], corners[f[2]]}},
         mesh.triangles[0].color});
  return result;
}

// A compact CPU vertex array can be replayed after a brush event or a pan,
// including after a Viewer is re-docked into a different GL context.
struct Batch {
  struct Vertex {
    std::array<unsigned char, 4> rgba;
    std::array<float, 3> position;
  };
  std::vector<Vertex> vertices;
  // Opaque surfaces are first. The remaining triples blend against their
  // depth buffer, in camera order or re-sorted for the current orbit.
  std::size_t opaqueVertices = 0;
  std::weak_ptr<const otam::Mesh> am;
  std::weak_ptr<const otglb::ViewerGeometry> glb;
  otam::Matrix placement;
  std::optional<AMModelCamera> camera;
  unsigned char opacity;
  bool wireframe;
  bool boundsOnly           = false;
  std::size_t triangleCount = 0;
  double farDepth           = std::numeric_limits<double>::infinity();
  double nearDepth          = -std::numeric_limits<double>::infinity();
  double center             = 0;

  bool matches(const NativeModelSource &source,
               const std::optional<AMModelCamera> &projection,
               unsigned char alpha, bool lines, std::size_t budget) const {
    return (source.am || source.glb) &&
           (source.am ? am.lock() == source.am : glb.lock() == source.glb) &&
           source.placement == placement && opacity == alpha &&
           camera.has_value() == projection.has_value() &&
           (!camera || (camera->pose == projection->pose &&
                        camera->imageToStage == projection->imageToStage)) &&
           wireframe == (lines || triangleCount > budget) &&
           (triangleCount > budget) == boundsOnly;
  }

  Batch(const NativeModelSource &source,
        const std::optional<AMModelCamera> &projection, unsigned char alpha,
        bool lines, std::size_t budget)
      : am(source.am)
      , glb(source.glb)
      , placement(source.placement)
      , camera(projection)
      , opacity(alpha)
      , wireframe(lines) {
    // Only the placed surface matters here. Leave spline cages, patch tables,
    // smooth normals and material evaluation to the editing and render paths.
    if (!source.am && !source.glb) return;
    otam::Mesh mesh;
    auto place = [&](const auto &triangles) {
      mesh.triangles.reserve(triangles.size());
      for (const auto &t : triangles) {
        otam::Triangle face{t.vertices, t.color};
        face.opacity = surfaceOpacity(t);
        if (face.opacity <= 0) continue;
        for (auto &p : face.vertices) p = otam::transform(placement, p);
        if (!lines) {
          // A soft two-sided key light, constant per face. Compute before
          // projection, where the third coordinate is still world Z.
          const auto &v   = face.vertices;
          const auto edge = [&](int i) {
            return QVector3D(float(v[i][0] - v[0][0]), float(v[i][1] - v[0][1]),
                             float(v[i][2] - v[0][2]));
          };
          const auto normal =
              QVector3D::crossProduct(edge(1), edge(2)).normalized();
          const float diffuse = std::abs(
              QVector3D::dotProduct(normal, QVector3D(-0.36f, 0.48f, 0.8f)));
          for (float &channel : face.color) channel *= 0.6f + 0.4f * diffuse;
        }
        mesh.triangles.push_back(face);
      }
    };
    if (source.am)
      place(source.am->triangles);
    else
      place(source.glb->triangles);
    if (camera)
      mesh = otam::projected(mesh, camera->pose, camera->imageToStage);
    triangleCount = mesh.triangles.size();
    if (!triangleCount) return;
    boundsOnly = triangleCount > budget;
    wireframe |= boundsOnly;
    auto pack = [&](const auto &triangles) {
      for (const auto &t : triangles)
        for (const auto &p : t.vertices) {
          farDepth  = std::min(farDepth, p[2]);
          nearDepth = std::max(nearDepth, p[2]);
        }
      // Subtract the common offset in double precision before packing small
      // reciprocal-depth differences into floats.
      center = (nearDepth + farDepth) * 0.5;
      vertices.reserve(triangles.size() * 3);
      const auto append = [&](const auto &t) {
        const auto coverage = static_cast<unsigned char>(
            alpha * std::clamp(surfaceOpacity(t), 0.f, 1.f) + .5f);
        std::array<unsigned char, 4> color{{0, 0, 0, coverage}};
        for (int k = 0; k < 3; ++k)
          color[k] = static_cast<unsigned char>(
              std::clamp(t.color[k], 0.f, 1.f) * 255.f + 0.5f);
        for (const auto &p : t.vertices)
          vertices.push_back(
              {color, {{float(p[0]), float(p[1]), float(p[2] - center)}}});
      };
      std::vector<std::size_t> translucent;
      for (std::size_t i = 0; i < triangles.size(); ++i) {
        if (surfaceOpacity(triangles[i]) < 1)
          translucent.push_back(i);
        else
          append(triangles[i]);
      }
      opaqueVertices = vertices.size();
      if (camera) {
        // Reciprocal depth grows towards the camera. Cache the sorted
        // stream so drawing over the model does not sort again per stroke.
        const auto depth = [&](std::size_t i) {
          const auto &v = triangles[i].vertices;
          return v[0][2] + v[1][2] + v[2][2];
        };
        std::stable_sort(
            translucent.begin(), translucent.end(),
            [&](std::size_t a, std::size_t b) { return depth(a) < depth(b); });
      }
      for (auto i : translucent) append(triangles[i]);
    };
    if (boundsOnly) {
      // Bounds are always lines, independent of the Viewer's wireframe toggle.
      auto box          = viewerBounds(mesh);
      const auto &color = source.am ? source.am->triangles.front().color
                                    : source.glb->triangles.front().color;
      for (auto &face : box->triangles) face.color = color;
      pack(box->triangles);
    } else {
      pack(mesh.triangles);
    }
  }
};
}  // namespace ModelViewer
