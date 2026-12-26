#include "glbrenderer.h"
#include "glbpose.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace otglb {
namespace {
constexpr double Pi = 3.14159265358979323846;
constexpr std::size_t MemoryLimit = 256ull * 1024 * 1024;
struct Vec { double x, y, z; };
Vec add(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec scaled(Vec a, double factor) { return {a.x * factor, a.y * factor, a.z * factor}; }
Vec vector(const std::array<double, 3> &a) { return {a[0], a[1], a[2]}; }
std::array<double, 3> array(Vec a) { return {{a.x, a.y, a.z}}; }
Vec sub(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec cross(Vec a, Vec b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z,
          a.x * b.y - a.y * b.x};
}
double dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}
Vec normalized(Vec value) {
  const double length = std::hypot(value.x, value.y, value.z);
  require(std::isfinite(length), "Non-finite procedural surface normal.");
  return length > 1e-15 ? scaled(value, 1.0 / length) : Vec{0, 0, 0};
}
void finitePosition(Vec value) {
  for (double coordinate : array(value))
    require(std::isfinite(coordinate) && std::abs(coordinate) <= 1e12,
            "Procedural surface position exceeds the supported coordinate range.");
}
Vec transform(const Matrix &m, Vec p) {
  return {m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12],
          m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
          m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]};
}
Vec transformNormal(const Matrix &m, Vec n) {
  const Vec a{m[0], m[1], m[2]}, b{m[4], m[5], m[6]}, c{m[8], m[9], m[10]};
  const double determinant = dot(a, cross(b, c));
  if (!std::isfinite(determinant) || std::abs(determinant) < 1e-30) return {0, 0, 0};
  return normalized(scaled(add(add(scaled(cross(b, c), n.x),
                                   scaled(cross(c, a), n.y)),
                               scaled(cross(a, b), n.z)), 1.0 / determinant));
}
Vec transform(Vec p, const ModelTransform &t) {
  const double sx = std::sin(t.rotation[0] * Pi / 180.0);
  const double cx = std::cos(t.rotation[0] * Pi / 180.0);
  const double sy = std::sin(t.rotation[1] * Pi / 180.0);
  const double cy = std::cos(t.rotation[1] * Pi / 180.0);
  const double sz = std::sin(t.rotation[2] * Pi / 180.0);
  const double cz = std::cos(t.rotation[2] * Pi / 180.0);
  p               = {p.x * t.scale[0], p.y * t.scale[1], p.z * t.scale[2]};
  p               = {p.x, cx * p.y - sx * p.z, sx * p.y + cx * p.z};
  p               = {cy * p.x + sy * p.z, p.y, -sy * p.x + cy * p.z};
  p               = {cz * p.x - sz * p.y, sz * p.x + cz * p.y, p.z};
  return {p.x + t.position[0], p.y + t.position[1], p.z + t.position[2]};
}
Vec inverseTransform(Vec p, const ModelTransform &t) {
  const double sx = std::sin(t.rotation[0] * Pi / 180.0);
  const double cx = std::cos(t.rotation[0] * Pi / 180.0);
  const double sy = std::sin(t.rotation[1] * Pi / 180.0);
  const double cy = std::cos(t.rotation[1] * Pi / 180.0);
  const double sz = std::sin(t.rotation[2] * Pi / 180.0);
  const double cz = std::cos(t.rotation[2] * Pi / 180.0);
  p = {p.x - t.position[0], p.y - t.position[1], p.z - t.position[2]};
  p = {cz * p.x + sz * p.y, -sz * p.x + cz * p.y, p.z};
  p = {cy * p.x - sy * p.z, p.y, sy * p.x + cy * p.z};
  p = {p.x, cx * p.y + sx * p.z, -sx * p.y + cx * p.z};
  return {p.x / t.scale[0], p.y / t.scale[1], p.z / t.scale[2]};
}
struct Instance {
  const RenderOptions &o;
  double sx, cx, sy, cy, sz, cz;
  explicit Instance(const RenderOptions &options) : o(options) {
    sx = std::sin(o.rotation[0] * Pi / 180); cx = std::cos(o.rotation[0] * Pi / 180);
    sy = std::sin(o.rotation[1] * Pi / 180); cy = std::cos(o.rotation[1] * Pi / 180);
    sz = std::sin(o.rotation[2] * Pi / 180); cz = std::cos(o.rotation[2] * Pi / 180);
  }
  Vec operator()(Vec p) const {
    p = {p.x * o.scale, p.y * o.scale, p.z * o.scale};
    p = {p.x, cx * p.y - sx * p.z, sx * p.y + cx * p.z};
    p = {cy * p.x + sy * p.z, p.y, -sy * p.x + cy * p.z};
    p = {cz * p.x - sz * p.y, sz * p.x + cz * p.y, p.z};
    p = {p.x + o.position[0], p.y + o.position[1], p.z + o.position[2]};
    for (const auto &additional : o.transforms)
      if (!additional.camera) p = transform(p, additional);
    return p;
  }
  Vec worldSpace(Vec p) const {
    for (auto i = o.transforms.rbegin(); i != o.transforms.rend(); ++i)
      if (i->camera) p = transform(p, *i);
    p.z += o.cameraDistance;
    return p;
  }
  Vec cameraSpace(Vec p) const {
    p.z -= o.cameraDistance;
    for (const auto &additional : o.transforms)
      if (additional.camera) p = inverseTransform(p, additional);
    return p;
  }
  Vec cameraNormal(Vec n) const {
    for (const auto &t : o.transforms) {
      if (!t.camera) continue;
      ModelTransform rotation = t;
      rotation.position = {{0, 0, 0}};
      rotation.scale = {{1, 1, 1}};
      n = inverseTransform(n, rotation);
      n = {n.x * t.scale[0], n.y * t.scale[1], n.z * t.scale[2]};
    }
    return normalized(n);
  }
  Vec normal(Vec n) const {
    n = {n.x, cx * n.y - sx * n.z, sx * n.y + cx * n.z};
    n = {cy * n.x + sy * n.z, n.y, -sy * n.x + cy * n.z};
    n = {cz * n.x - sz * n.y, sz * n.x + cz * n.y, n.z};
    for (const auto &additional : o.transforms) {
      if (additional.camera) continue;
      n = {n.x / additional.scale[0], n.y / additional.scale[1],
           n.z / additional.scale[2]};
      ModelTransform rotation = additional;
      rotation.position = {{0, 0, 0}};
      rotation.scale = {{1, 1, 1}};
      n = transform(n, rotation);
    }
    return normalized(n);
  }
};

struct InfluenceSet {
  const Attribute *joints = nullptr;
  const Attribute *weights = nullptr;
};

std::vector<InfluenceSet> influenceSets(const Primitive &primitive) {
  std::vector<InfluenceSet> sets;
  for (const auto &attribute : primitive.attributes) {
    if (attribute.semantic.rfind("JOINTS_", 0) != 0) continue;
    const std::string weightsName = "WEIGHTS_" + attribute.semantic.substr(7);
    const auto weights = std::find_if(primitive.attributes.begin(), primitive.attributes.end(),
        [&](const Attribute &candidate) { return candidate.semantic == weightsName; });
    require(weights != primitive.attributes.end(),
            "GLB skinned primitive has JOINTS without matching WEIGHTS.");
    require(attribute.components == 4 && weights->components == 4 &&
                attribute.values.size() >= primitive.vertexCount * 4 &&
                weights->values.size() >= primitive.vertexCount * 4,
            "GLB skin influence attribute shape is invalid.");
    sets.push_back({&attribute, &*weights});
  }
  return sets;
}

// Sutherland-Hodgman clipping in camera space, before perspective division.
std::vector<Vec> clip(const std::vector<Vec> &polygon, double distance, bool near) {
  std::vector<Vec> out;
  if (polygon.empty()) return out;
  Vec a = polygon.back();
  auto side = [=](Vec p) { return near ? -p.z - distance : distance + p.z; };
  double da = side(a);
  for (Vec b : polygon) {
    const double db = side(b);
    if ((da >= 0) != (db >= 0)) {
      const double t = da / (da - db);
      out.push_back({a.x + t * (b.x - a.x), a.y + t * (b.y - a.y),
                     a.z + t * (b.z - a.z)});
    }
    if (db >= 0) out.push_back(b);
    a = b; da = db;
  }
  return out;
}
double edge(const ProjectedVertex &a, const ProjectedVertex &b, double x, double y) {
  return (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x);
}

SurfaceVertex interpolate(const SurfaceVertex &a, const SurfaceVertex &b, double t) {
  SurfaceVertex result;
  const auto blend = [=](const auto &left, const auto &right, auto &out) {
    for (std::size_t component = 0; component < out.size(); ++component)
      out[component] = left[component] + t * (right[component] - left[component]);
  };
  blend(a.objectPosition, b.objectPosition, result.objectPosition);
  blend(a.worldPosition, b.worldPosition, result.worldPosition);
  blend(a.cameraPosition, b.cameraPosition, result.cameraPosition);
  blend(a.objectNormal, b.objectNormal, result.objectNormal);
  blend(a.worldNormal, b.worldNormal, result.worldNormal);
  blend(a.cameraNormal, b.cameraNormal, result.cameraNormal);
  blend(a.uv, b.uv, result.uv);
  return result;
}

std::vector<SurfaceVertex> clipSurface(const std::vector<SurfaceVertex> &polygon,
                                     double distance, bool near) {
  std::vector<SurfaceVertex> result;
  if (polygon.empty()) return result;
  auto a = polygon.back();
  const auto side = [=](const SurfaceVertex &v) {
    return near ? -v.cameraPosition[2] - distance : distance + v.cameraPosition[2];
  };
  double da = side(a);
  for (const auto &b : polygon) {
    const double db = side(b);
    if ((da >= 0) != (db >= 0)) result.push_back(interpolate(a, b, da / (da - db)));
    if (db >= 0) result.push_back(b);
    a = b;
    da = db;
  }
  return result;
}

SurfaceSample surfaceSample(const SurfaceVertex &vertex,
                            const std::array<double, 4> &base,
                            const SurfaceRequest &request) {
  SurfaceSample sample;
  sample.objectPosition = vertex.objectPosition;
  sample.worldPosition = vertex.worldPosition;
  sample.cameraPosition = vertex.cameraPosition;
  sample.objectNormal = array(normalized(vector(vertex.objectNormal)));
  sample.worldNormal = array(normalized(vector(vertex.worldNormal)));
  sample.cameraNormal = array(normalized(vector(vertex.cameraNormal)));
  sample.uv = vertex.uv;
  sample.baseColor = base;
  sample.frame = request.frame;
  sample.time = request.time;
  return sample;
}

void validateSurface(const std::shared_ptr<const SurfaceRequest> &request) {
  if (!request) return;
  require(!request->identity.empty() && request->identity.size() <= 1048576 &&
              bool(request->createEvaluator) && std::isfinite(request->frame) &&
              std::isfinite(request->time),
          "Procedural surface requires a bounded identity, worker factory and finite time.");
}

template <class Project>
bool appendSurfacePrimitive(RenderScene &out, const Primitive &primitive,
                            const Matrix &nodeWorld, const SkinPose *skinPose,
                            const RenderOptions &options, const Instance &instance,
                            const Project &project, const std::array<float, 3> &base,
                            SurfaceEvaluator &evaluator, const int *canceled) {
  const std::size_t count = primitive.indices.empty() ? primitive.vertexCount : primitive.indices.size();
  const std::size_t triangleCount = count < 3 ? 0 :
      primitive.mode == 4 ? count / 3 : count - 2;
  // Include indices, normal accumulation and old/new projected allocations.
  const std::size_t triangleBytes = sizeof(RenderTriangle) + sizeof(SurfaceTriangle);
  require(primitive.vertexCount <= MemoryLimit / (4 * sizeof(SurfaceVertex)) &&
              triangleCount <= MemoryLimit / (12 * sizeof(std::size_t)) &&
              out.triangles.size() <= MemoryLimit / (3 * triangleBytes),
          "Procedural surface geometry exceeds the 256 MiB render budget.");
  const auto vertexBytes = primitive.vertexCount * sizeof(SurfaceVertex);
  const auto indexBytes = triangleCount * sizeof(std::array<std::size_t, 3>);
  const auto existingBytes = out.triangles.size() * 3 * triangleBytes;
  require(vertexBytes + indexBytes <= MemoryLimit - existingBytes,
          "Procedural surface working geometry exceeds the 256 MiB render budget.");
  if (!triangleCount) return true;

  const auto attribute = [&](const char *name, int components) -> const Attribute * {
    const auto found = std::find_if(primitive.attributes.begin(), primitive.attributes.end(),
        [&](const Attribute &candidate) { return candidate.semantic == name; });
    if (found == primitive.attributes.end()) return nullptr;
    require(found->components == components &&
                found->values.size() >= primitive.vertexCount * std::size_t(components),
            "Procedural surface attribute shape is invalid.");
    return &*found;
  };
  const auto positions = attribute("POSITION", 3);
  const auto normals = attribute("NORMAL", 3);
  const auto uv = attribute("TEXCOORD_0", 2);
  require(positions != nullptr, "Procedural surface geometry has no positions.");
  const auto influences = skinPose ? influenceSets(primitive) : std::vector<InfluenceSet>();
  if (skinPose) require(!influences.empty(), "Procedural surface skin has no joint weights.");
  std::vector<SurfaceVertex> vertices(primitive.vertexCount);
  std::vector<std::array<std::size_t, 3>> triangles;
  triangles.reserve(triangleCount);
  const auto indexAt = [&](std::size_t index) {
    const auto result = primitive.indices.empty() ? index : std::size_t(primitive.indices.at(index));
    require(result < vertices.size(), "Procedural surface triangle index is out of range.");
    return result;
  };
  for (std::size_t i = 2; i < count; i += primitive.mode == 4 ? 3 : 1) {
    if ((triangles.size() & 255) == 0 && canceled && *canceled) return false;
    auto face = std::array<std::size_t, 3>{{indexAt(primitive.mode == 6 ? 0 : i - 2),
                                          indexAt(i - 1), indexAt(i)}};
    if (primitive.mode == 5 && (i & 1)) std::swap(face[0], face[1]);
    triangles.push_back(face);
  }
  const auto updatePosition = [&](SurfaceVertex &vertex) {
    const Vec world = instance(transform(nodeWorld, vector(vertex.objectPosition)));
    const Vec camera = instance.cameraSpace(world);
    finitePosition(camera);
    finitePosition(world);
    vertex.cameraPosition = array(camera);
    vertex.worldPosition = array(world);
  };
  for (std::size_t i = 0; i < vertices.size(); ++i) {
    if ((i & 255) == 0 && canceled && *canceled) return false;
    Vec local{positions->values[i * 3], positions->values[i * 3 + 1], positions->values[i * 3 + 2]};
    if (skinPose) {
      Vec weighted{};
      double total = 0;
      for (const auto &set : influences) for (int component = 0; component < 4; ++component) {
        const std::size_t at = i * 4 + component;
        const double weight = set.weights->values[at];
        require(std::isfinite(weight) && weight >= 0, "Invalid procedural surface skin weight.");
        if (!weight) continue;
        const double rawJoint = set.joints->values[at];
        require(std::isfinite(rawJoint) && rawJoint >= 0 &&
                    rawJoint < double(skinPose->jointMatrices.size()) &&
                    std::abs(rawJoint - std::floor(rawJoint + .5)) < 1e-6,
                "Procedural surface skin references an invalid joint.");
        weighted = add(weighted, scaled(transform(skinPose->jointMatrices[std::size_t(rawJoint + .5)], local), weight));
        total += weight;
      }
      require(std::isfinite(total) && total > 1e-12, "Procedural surface skin has no positive weights.");
      local = scaled(weighted, 1.0 / total);
    }
    finitePosition(local);
    vertices[i].objectPosition = array(local);
    updatePosition(vertices[i]);
    if (uv) {
      vertices[i].uv = {{uv->values[i * 2], uv->values[i * 2 + 1]}};
      for (double value : vertices[i].uv) require(std::isfinite(value), "Non-finite procedural surface UV.");
    }
  }
  const auto recomputeNormals = [&] {
    for (std::size_t i = 0; i < vertices.size(); ++i) {
      if ((i & 255) == 0 && canceled && *canceled) return false;
      vertices[i].objectNormal = vertices[i].worldNormal = {{0, 0, 0}};
    }
    std::size_t ordinal = 0;
    for (const auto &face : triangles) {
      if ((ordinal++ & 255) == 0 && canceled && *canceled) return false;
      const auto &a = vertices[face[0]], &b = vertices[face[1]], &c = vertices[face[2]];
      const Vec object = cross(sub(vector(b.objectPosition), vector(a.objectPosition)),
                               sub(vector(c.objectPosition), vector(a.objectPosition)));
      const Vec world = cross(sub(vector(b.worldPosition), vector(a.worldPosition)),
                              sub(vector(c.worldPosition), vector(a.worldPosition)));
      for (auto index : face) {
        vertices[index].objectNormal = array(add(vector(vertices[index].objectNormal), object));
        vertices[index].worldNormal = array(add(vector(vertices[index].worldNormal), world));
      }
    }
    for (std::size_t i = 0; i < vertices.size(); ++i) {
      if ((i & 255) == 0 && canceled && *canceled) return false;
      auto &vertex = vertices[i];
      vertex.objectNormal = array(normalized(vector(vertex.objectNormal)));
      vertex.worldNormal = array(normalized(vector(vertex.worldNormal)));
      vertex.cameraNormal = array(instance.cameraNormal(vector(vertex.worldNormal)));
    }
    return true;
  };
  if (!recomputeNormals()) return false;
  // Authored smooth normals drive the initial displacement. Once points move,
  // normals are derived from the displaced geometry rather than stale input.
  if (normals) for (std::size_t i = 0; i < vertices.size(); ++i) {
    if ((i & 255) == 0 && canceled && *canceled) return false;
    Vec normal{normals->values[i * 3], normals->values[i * 3 + 1], normals->values[i * 3 + 2]};
    if (skinPose) {
      // Positions use the weighted affine skin transform. Apply the inverse
      // transpose of that same blended linear map, rather than averaging
      // individually normalized joint normals (incorrect for mixed scales).
      Matrix blended{};
      for (const auto &set : influences) for (int component = 0; component < 4; ++component) {
        const auto at = i * 4 + component;
        const double weight = set.weights->values[at];
        if (weight > 0) {
          const auto &joint = skinPose->jointMatrices[std::size_t(set.joints->values[at] + .5)];
          for (int column = 0; column < 3; ++column) for (int row = 0; row < 3; ++row)
            blended[column * 4 + row] += weight * joint[column * 4 + row];
        }
      }
      normal = transformNormal(blended, normal);
    }
    normal = normalized(normal);
    if (dot(normal, normal) > 0) {
      vertices[i].objectNormal = array(normal);
      const auto world = instance.normal(transformNormal(nodeWorld, normal));
      if (dot(world, world) > 0) {
        vertices[i].worldNormal = array(world);
        vertices[i].cameraNormal = array(instance.cameraNormal(world));
      }
    }
  }
  const auto color = options.materialColors ? base : std::array<float, 3>{{.75f, .75f, .75f}};
  const std::array<double, 4> baseColor{{color[0], color[1], color[2], 1}};
  bool displaced = false;
  for (std::size_t i = 0; i < vertices.size(); ++i) {
    if ((i & 63) == 0 && canceled && *canceled) return false;
    auto &vertex = vertices[i];
    if (dot(vector(vertex.objectNormal), vector(vertex.objectNormal)) == 0) continue;
    const double distance = evaluator.displace(surfaceSample(vertex, baseColor, *options.surface));
    require(std::isfinite(distance), "Procedural surface displacement is non-finite.");
    if (!distance) continue;
    const Vec moved = add(vector(vertex.objectPosition), scaled(vector(vertex.objectNormal), distance));
    finitePosition(moved);
    vertex.objectPosition = array(moved);
    updatePosition(vertex);
    displaced = true;
  }
  if (displaced && !recomputeNormals()) return false;
  for (const auto &face : triangles) {
    if (canceled && *canceled) return false;
    const auto polygon = clipSurface(clipSurface({vertices[face[0]], vertices[face[1]], vertices[face[2]]},
                                                 options.nearClip, true), options.farClip, false);
    for (std::size_t j = 1; j + 1 < polygon.size(); ++j) {
      require(out.triangles.size() < (MemoryLimit - vertexBytes - indexBytes) / (3 * triangleBytes),
              "Procedural projected geometry exceeds the 256 MiB render budget.");
      RenderTriangle triangle{{{project(vector(polygon[0].cameraPosition)),
                                 project(vector(polygon[j].cameraPosition)),
                                 project(vector(polygon[j + 1].cameraPosition))}},
                               {{j == 1, true, j + 2 == polygon.size()}}, color};
      if (std::abs(edge(triangle.vertices[0], triangle.vertices[1], triangle.vertices[2].x,
                        triangle.vertices[2].y)) < 1e-12) continue;
      auto payload = std::make_shared<SurfaceTriangle>();
      payload->vertices = {{polygon[0], polygon[j], polygon[j + 1]}};
      payload->baseColor = baseColor;
      triangle.surface = std::move(payload);
      if (out.triangles.empty()) {
        const auto &v = triangle.vertices[0];
        out.bounds = {{v.x, v.y, v.x, v.y}};
      }
      for (const auto &v : triangle.vertices) {
        out.bounds[0] = std::min(out.bounds[0], v.x); out.bounds[1] = std::min(out.bounds[1], v.y);
        out.bounds[2] = std::max(out.bounds[2], v.x); out.bounds[3] = std::max(out.bounds[3], v.y);
      }
      out.triangles.push_back(std::move(triangle));
    }
  }
  return true;
}
}  // namespace

bool RenderOptions::operator==(const RenderOptions &b) const {
  return position == b.position && rotation == b.rotation && scale == b.scale &&
         cameraDistance == b.cameraDistance && fieldOfView == b.fieldOfView &&
         orthoHeight == b.orthoHeight && nearClip == b.nearClip &&
         farClip == b.farClip && perspective == b.perspective &&
         headlight == b.headlight && wireframe == b.wireframe &&
         materialColors == b.materialColors && colors == b.colors &&
         useLightingRig == b.useLightingRig && lighting == b.lighting &&
         transforms == b.transforms && animation == b.animation &&
         sourceSeconds == b.sourceSeconds &&
         ((!surface && !b.surface) || (surface && b.surface && *surface == *b.surface));
}

float linearToSrgbExtended(float v) {
  v = std::max(v, 0.0f);
  return v <= 0.0031308f ? 12.92f * v
                         : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
}
float linearToSrgb(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  return v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
}
float srgbToLinear(float v) {
  return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}

void DiffuseLight::validate() const {
  require(std::isfinite(intensity), "3D light intensity must be finite.");
  for (float v : color)
    require(std::isfinite(v) && v >= 0.0f && v <= 1.0f,
            "3D light color must be finite and in [0,1].");
  if (spot) {
    require(point.has_value(), "Spotlight requires a position.");
    const auto &c = *spot;
    require(std::isfinite(c.inner) && std::isfinite(c.outer) && c.inner >= 0 &&
                c.inner <= c.outer && c.outer < 90,
            "Invalid spotlight cone angles.");
    const double length = std::hypot(c.axis[0], c.axis[1], c.axis[2]);
    require(std::isfinite(length) && length > 1e-9, "Invalid spotlight axis.");
  }
  if (point) {
    for (double v : point->position)
      require(std::isfinite(v), "3D light position must be finite.");
    require(std::isfinite(point->radius) && point->radius > 0.0,
            "3D light radius must be positive and finite.");
  } else {
    const auto [x, y, z] = direction;
    const double length  = std::hypot(x, y, z);
    require(std::isfinite(length) && length > 1e-9,
            "3D directional light requires a finite nonzero direction.");
  }
}

double DiffuseLight::diffuse(const std::array<double, 3> &normal,
                             const std::array<double, 3> &sample) const {
  auto [x, y, z] = direction;
  if (point) {
    x = point->position[0] - sample[0];
    y = point->position[1] - sample[1];
    z = point->position[2] - sample[2];
  }
  const double distance = std::hypot(x, y, z);
  if (!(distance > 0.0 && std::isfinite(distance))) return 0.0;
  double attenuation = 1.0;
  if (point) {
    const double ratio = distance / point->radius;
    // Keep the authored intensity at the rig radius and bound the near field.
    attenuation = 2.0 / (1.0 + ratio * ratio);
  }
  if (spot) {
    const auto &c       = *spot;
    const double length = std::hypot(c.axis[0], c.axis[1], c.axis[2]);
    const double cosine =
        -(x * c.axis[0] + y * c.axis[1] + z * c.axis[2]) / (distance * length);
    const double inner = std::cos(c.inner * Pi / 180);
    const double outer = std::cos(c.outer * Pi / 180);
    if (cosine < outer) return 0;
    if (inner > outer && cosine < inner) {
      const double t = std::clamp((cosine - outer) / (inner - outer), 0.0, 1.0);
      attenuation *= t * t * (3 - 2 * t);
    }
  }
  return std::max(0.0, normal[0] * (x / distance) + normal[1] * (y / distance) +
                           normal[2] * (z / distance)) *
         intensity * attenuation;
}

std::array<float, 3> materialColor(const Asset &asset, std::size_t index) {
  if (index >= asset.materials.size()) return {{1, 1, 1}};
  const auto &c = asset.materials[index].baseColor;
  return {{linearToSrgb(c[0]), linearToSrgb(c[1]), linearToSrgb(c[2])}};
}

ColorPixel shadeSurfaceSample(const LightingSample &s,
                              const std::vector<EnvironmentLayer> &layers) {
  auto view           = s.view;
  const double length = std::hypot(view[0], view[1], view[2]);
  if (length > 0)
    for (auto &v : view) v /= length;
  const auto color =
      shadeEnvironment(s.local, s.normal, view, layers, s.reflectivity, s.blend,
                       s.distanceFalloff, s.diffuse, s.diffuseFalloff);
  return {linearToSrgbExtended(color[0]) * s.alpha,
          linearToSrgbExtended(color[1]) * s.alpha,
          linearToSrgbExtended(color[2]) * s.alpha, s.alpha};
}

void RenderScene::setSurfaceShader(SurfaceShader shader) {
  auto shared   = std::make_shared<const SurfaceShader>(std::move(shader));
  surfaceShader = [shared](std::size_t index,
                           const std::array<double, 3> &bary) {
    return (*shared)(index, bary);
  };
  sampleShader = [shared, layers = environments](
                     std::size_t index, const std::array<double, 3> &bary) {
    return shadeSurfaceSample((*shared)(index, bary), layers);
  };
}

std::vector<SceneSource> depthSources(const RenderScene &root,
                                      const int *canceled) {
  std::vector<SceneSource> result;
  std::function<void(const RenderScene &, SceneSource, unsigned)> visit;
  visit = [&](const RenderScene &scene, SceneSource placement, unsigned depth) {
    if (canceled && *canceled) return;
    require(depth < 64, "3D group nesting exceeds 64");
    require(result.size() < 10000, "3D group exceeds 10000 model sources");
    if (depth) {
      for (int k = 0; k < 3; ++k)
        placement.colorScale[k] =
            1 - (1 - placement.colorScale[k]) * (1 - scene.colorScale[k]);
      placement.colorScale[3] *= scene.colorScale[3];
    }
    if (!scene.triangles.empty()) {
      require(scene.layers.empty(), "3D groups cannot also contain triangles");
      if (!result.empty())
        require(
            result.front().scene->depthSpace == scene.depthSpace,
            "Shared 3D depth requires a common camera/projection. Use native "
            "model columns with the scene camera, or disable Shared Depth.");
      placement.scene = &scene;
      result.push_back(placement);
    }
    for (const auto &layer : scene.layers) {
      if (!layer.scene) continue;
      auto child    = placement;
      const auto &a = placement.affine;
      const auto &b = layer.affine;
      child.affine  = {{a[0] * b[0] + a[1] * b[3], a[0] * b[1] + a[1] * b[4],
                        a[0] * b[2] + a[1] * b[5] + a[2],
                        a[3] * b[0] + a[4] * b[3], a[3] * b[1] + a[4] * b[4],
                        a[3] * b[2] + a[4] * b[5] + a[5]}};
      visit(*layer.scene, child, depth + 1);
    }
  };
  visit(root, {}, 0);
  return result;
}

RenderScene prepareRender(const Asset &asset, const RenderOptions &o,
                          const int *canceled) {
  validateSurface(o.surface);
  for (double v : o.position) require(std::isfinite(v), "Non-finite GLB position.");
  for (double v : o.rotation) require(std::isfinite(v), "Non-finite GLB rotation.");
  for (const auto &additional : o.transforms) {
    for (double v : additional.position)
      require(std::isfinite(v), "Non-finite 3D transform position.");
    for (double v : additional.rotation)
      require(std::isfinite(v), "Non-finite 3D transform rotation.");
    for (double v : additional.scale)
      require(std::isfinite(v) && v > 0.0,
              "3D transform scale must be positive and finite.");
  }
  require(std::isfinite(o.scale) && o.scale > 0 &&
              std::isfinite(o.cameraDistance) && o.cameraDistance > 0 &&
              std::isfinite(o.nearClip) && std::isfinite(o.farClip) &&
              o.nearClip > 0 && o.farClip > o.nearClip,
          "GLB camera requires positive distances and Far Clip greater than "
          "Near Clip.");
  require(o.perspective ? (std::isfinite(o.fieldOfView) && o.fieldOfView > 0 &&
                           o.fieldOfView < 180)
                        : (std::isfinite(o.orthoHeight) && o.orthoHeight > 0),
          "Invalid GLB projection height or field of view.");
  require(o.animation == NoIndex || std::isfinite(o.sourceSeconds),
          "GLB animation time must be finite.");

  RenderScene out;
  out.depthSpace = {1, double(o.perspective), o.cameraDistance,
                    o.perspective ? o.fieldOfView : o.orthoHeight};
  for (const auto &t : o.transforms)
    if (t.camera) {
      out.depthSpace.insert(out.depthSpace.end(), t.position.begin(),
                            t.position.end());
      out.depthSpace.insert(out.depthSpace.end(), t.rotation.begin(),
                            t.rotation.end());
      out.depthSpace.insert(out.depthSpace.end(), t.scale.begin(),
                            t.scale.end());
    }
  out.viewerUnitsPerWorldUnit = 100;
  out.unprojectPoint          = [o](const ProjectedVertex &v) {
    const double factor =
        o.perspective
                     ? ProjectionHeight / (2 * std::tan(o.fieldOfView * Pi / 360))
                     : ProjectionHeight / o.orthoHeight;
    const double z = o.perspective ? -1 / v.depth : v.depth;
    const double k = o.perspective ? factor / -z : factor;
    const auto p   = Instance(o).worldSpace({v.x / k, v.y / k, z});
    return std::array<double, 3>{{p.x, p.y, p.z}};
  };
  require(o.colors.empty() || o.colors.size() == asset.materials.size() + 1,
          "GLB material color count does not match the asset.");
  for (const auto &color : o.colors)
    for (float v : color) require(std::isfinite(v) && v >= 0 && v <= 1,
                                 "Invalid GLB material color.");
  const bool hasEnvironment =
      o.useLightingRig && !o.lighting.environments.empty();
  const bool sampleLights =
      o.useLightingRig &&
      std::any_of(o.lighting.lights.begin(), o.lighting.lights.end(),
                  [](const DiffuseLight &l) { return l.point.has_value(); });
  const bool sampleShading = hasEnvironment || sampleLights;
  out.linearSampling = hasEnvironment;
  struct EnvironmentSample {
    std::array<EnvironmentDirection, 3> positions;
    EnvironmentDirection normal;
    EnvironmentColor albedo;
    double defaultEnergy;
  };
  std::vector<EnvironmentSample> environmentSamples;
  bool hasPointLights = false;
  if (o.useLightingRig) {
    require(std::isfinite(o.lighting.ambient) && o.lighting.ambient >= 0.0 &&
                std::isfinite(o.lighting.master) && o.lighting.master >= 0.0,
            "3D lighting requires finite nonnegative Ambient and Master values.");
    for (const auto &light : o.lighting.lights) {
      light.validate();
      hasPointLights |= light.point.has_value() || light.worldDirection;
    }
  }
  out.wireframe = o.wireframe;
  out.surface = o.surface;
  out.perspective = o.perspective;
  out.headlight = o.headlight;
  out.useLightingRig = o.useLightingRig;
  out.lighting = o.lighting;
  if (asset.scenes.empty()) return out;
  if (canceled && *canceled) return {};
  std::unique_ptr<SurfaceEvaluator> surfaceEvaluator;
  if (o.surface) {
    surfaceEvaluator = o.surface->createEvaluator(canceled);
    require(bool(surfaceEvaluator), "Procedural surface worker factory returned no evaluator.");
  }

  PoseResult evaluated;
  const Pose *pose = nullptr;
  if (o.animation != NoIndex) {
    evaluated = evaluatePose(asset, o.animation, o.sourceSeconds);
    if (!evaluated) throw std::runtime_error(evaluated.error);
    pose = &evaluated.pose;
    out.warnings.insert(out.warnings.end(), evaluated.warnings.begin(),
                        evaluated.warnings.end());
  }

  const int scene = asset.defaultScene == NoIndex ? 0 : asset.defaultScene;
  require(scene >= 0 && std::size_t(scene) < asset.scenes.size(), "Invalid GLB scene index.");
  if (asset.defaultScene == NoIndex)
    out.warnings.push_back("No default scene declared; rendering the first scene.");
  const Instance instance(o);
  const double factor = o.perspective ? ProjectionHeight / (2 * std::tan(o.fieldOfView * Pi / 360))
                                      : ProjectionHeight / o.orthoHeight;
  auto project = [&](Vec p) {
    const double k = o.perspective ? factor / -p.z : factor;
    ProjectedVertex v{p.x * k, p.y * k, o.perspective ? 1 / -p.z : p.z};
    require(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.depth) &&
                std::abs(v.x) < 1e12 && std::abs(v.y) < 1e12,
            "GLB projection exceeds the supported coordinate range.");
    return v;
  };
  out.projectTriangle = [o](const RenderScene::WorldTriangle &vertices) {
    const Instance camera(o);
    std::vector<Vec> polygon;
    for (const auto &v : vertices)
      polygon.push_back(camera.cameraSpace({v[0], v[1], v[2]}));
    polygon = clip(clip(polygon, o.nearClip, true), o.farClip, false);
    const double f =
        o.perspective
            ? ProjectionHeight / (2 * std::tan(o.fieldOfView * Pi / 360))
            : ProjectionHeight / o.orthoHeight;
    auto project = [&](Vec p) {
      const double k = o.perspective ? f / -p.z : f;
      return ProjectedVertex{p.x * k, p.y * k, o.perspective ? 1 / -p.z : p.z};
    };
    std::vector<RenderTriangle> result;
    for (std::size_t j = 1; j + 1 < polygon.size(); ++j)
      result.push_back({{{project(polygon[0]), project(polygon[j]),
                          project(polygon[j + 1])}},
                        {{true, true, true}},
                        {{1, 1, 1}}});
    return result;
  };
  out.placeWorldPoint = [o, factor](const std::array<double, 3> &p,
                                    const std::array<double, 6> &a) {
    const Instance camera(o);
    auto v = camera.cameraSpace({p[0], p[1], p[2]});
    if (o.perspective && std::abs(v.z) < 1e-9) return p;
    const double k = o.perspective ? factor / -v.z : factor;
    const double x = v.x * k, y = v.y * k;
    v.x = (a[0] * x + a[1] * y + a[2]) / k;
    v.y = (a[3] * x + a[4] * y + a[5]) / k;
    v   = camera.worldSpace(v);
    return std::array<double, 3>{{v.x, v.y, v.z}};
  };
  std::optional<std::array<double, 6>> worldBounds;
  bool skipped = false;
  std::vector<int> pending = asset.scenes[scene].roots;
  std::size_t visited = 0;
  while (!pending.empty()) {
    if (canceled && *canceled) return {};
    const int index = pending.back(); pending.pop_back();
    require(index >= 0 && std::size_t(index) < asset.nodes.size() &&
                ++visited <= asset.nodes.size(), "Invalid GLB scene hierarchy.");
    const Node &node = asset.nodes[index];
    const Matrix &nodeWorld = pose ? pose->nodes[index].world : node.world;
    pending.insert(pending.end(), node.children.begin(), node.children.end());
    if (node.mesh == NoIndex) continue;
    require(node.mesh >= 0 && std::size_t(node.mesh) < asset.meshes.size(), "Invalid GLB mesh index.");

    const SkinPose *skinPose = nullptr;
    if (pose && node.hasSkin) {
      const auto found = std::find_if(pose->skins.begin(), pose->skins.end(),
          [&](const SkinPose &candidate) { return candidate.node == index; });
      require(found != pose->skins.end(),
              "GLB animated skinned node has no evaluated skin binding.");
      skinPose = &*found;
    }

    for (const Primitive &p : asset.meshes[node.mesh].primitives) {
      require(p.material == NoIndex || (p.material >= 0 &&
                  std::size_t(p.material) < asset.materials.size()),
              "Invalid GLB material index.");
      const std::size_t material = p.material == NoIndex ? asset.materials.size() : p.material;
      const auto base = o.colors.empty() ? materialColor(asset, material) : o.colors[material];
      if (p.mode < 4 || p.mode > 6) { skipped = true; continue; }
      if (surfaceEvaluator) {
        if (!appendSurfacePrimitive(out, p, nodeWorld, skinPose, o, instance, project,
                                     base, *surfaceEvaluator, canceled)) return {};
        continue;
      }
      const auto pos = std::find_if(p.attributes.begin(), p.attributes.end(),
          [](const Attribute &a) { return a.semantic == "POSITION"; });
      require(pos != p.attributes.end() && pos->components == 3,
              "GLB triangle geometry has no positions.");

      const auto influences = skinPose ? influenceSets(p) : std::vector<InfluenceSet>();
      if (skinPose)
        require(!influences.empty(),
                "GLB animated skinned primitive has no joint/weight influences.");

      auto vertex = [&](std::size_t i) {
        if (!p.indices.empty()) i = p.indices.at(i);
        require(i < pos->values.size() / 3, "GLB triangle index is out of range.");
        const Vec basePosition{pos->values[i * 3], pos->values[i * 3 + 1],
                               pos->values[i * 3 + 2]};
        Vec local = basePosition;
        if (skinPose) {
          Vec weighted{0, 0, 0};
          double total = 0.0;
          for (const auto &set : influences) {
            for (int component = 0; component < 4; ++component) {
              const std::size_t at = i * 4 + component;
              const double weight = set.weights->values[at];
              if (!(weight > 0.0)) continue;
              const double jointValue = set.joints->values[at];
              const auto joint = std::size_t(std::llround(jointValue));
              require(std::isfinite(jointValue) && jointValue >= 0.0 &&
                          std::abs(jointValue - double(joint)) < 1e-6 &&
                          joint < skinPose->jointMatrices.size(),
                      "GLB skin influence references an invalid joint.");
              const Vec moved = transform(skinPose->jointMatrices[joint], basePosition);
              weighted.x += weight * moved.x;
              weighted.y += weight * moved.y;
              weighted.z += weight * moved.z;
              total += weight;
            }
          }
          require(total > 1e-12 && std::isfinite(total),
                  "GLB skinned vertex has no positive joint weight.");
          local = {weighted.x / total, weighted.y / total, weighted.z / total};
        }
        return instance(transform(nodeWorld, local));
      };
      const std::size_t count = p.indices.empty() ? p.vertexCount : p.indices.size();
      for (std::size_t i = 2; i < count; i += p.mode == 4 ? 3 : 1) {
        if ((i & 1023) == 0 && canceled && *canceled) return {};
        const Vec worldA = vertex(p.mode == 6 ? 0 : i - 2);
        const Vec worldB = vertex(i - 1), worldC = vertex(i);
        for (const auto &v : {worldA, worldB, worldC}) {
          const double values[] = {v.x, v.y, v.z};
          if (!worldBounds) worldBounds = {{v.x, v.y, v.z, v.x, v.y, v.z}};
          for (int k = 0; k < 3; ++k) {
            (*worldBounds)[k]     = std::min((*worldBounds)[k], values[k]);
            (*worldBounds)[k + 3] = std::max((*worldBounds)[k + 3], values[k]);
          }
        }
        const Vec a         = instance.cameraSpace(worldA);
        const Vec b         = instance.cameraSpace(worldB);
        const Vec c         = instance.cameraSpace(worldC);
        Vec normal = cross(sub(b, a), sub(c, a));
        const double length = std::sqrt(dot(normal, normal));
        if (length < 1e-15) continue;
        const Vec view = o.perspective ? Vec{-(a.x + b.x + c.x), -(a.y + b.y + c.y), -(a.z + b.z + c.z)}
                                       : Vec{0, 0, 1};
        const double viewLength = std::sqrt(dot(view, view));
        const double denominator = length * viewLength;
        const double light = denominator > 0 && std::isfinite(denominator)
            ? std::abs(dot(normal, view)) / denominator : 0;
        const float gray = o.headlight ? float(0.2 + 0.6 * std::clamp(light, 0.0, 1.0)) : 0.75f;
        std::array<float, 3> color{{gray, gray, gray}};
        if (o.materialColors) {
          color = base;
          if (o.headlight)
            for (auto &v : color) v = linearToSrgb(srgbToLinear(v) * gray);
        }

        double defaultEnergy = 0.0;
        if (o.useLightingRig && o.lighting.includeDefaultLighting) {
          // Reproduce the unrigged source color at zero explicit intensity.
          defaultEnergy = 1.0;
          if (o.headlight)
            defaultEnergy = o.materialColors
                                ? gray
                                : srgbToLinear(gray) / srgbToLinear(.75f);
        }
        float lineIllumination = -1;
        if (o.useLightingRig && !o.lighting.preserveDefaultLighting) {
          // The renderer is intentionally two-sided. Orient the face normal
          // toward the camera before evaluating camera-relative diffuse lights.
          const double facing = dot(normal, view) < 0.0 ? -1.0 : 1.0;
          const std::array<double, 3> cameraNormal{
              {facing * normal.x / length, facing * normal.y / length,
               facing * normal.z / length}};
          std::array<double, 3> worldNormal{}, center{};
          if (hasPointLights) {
            const Vec n    = cross(sub(worldB, worldA), sub(worldC, worldA));
            const double l = std::hypot(n.x, n.y, n.z);
            if (l > 0.0 && std::isfinite(l))
              worldNormal = {
                  {facing * n.x / l, facing * n.y / l, facing * n.z / l}};
            center = {{(worldA.x + worldB.x + worldC.x) / 3.0,
                       (worldA.y + worldB.y + worldC.y) / 3.0,
                       (worldA.z + worldB.z + worldC.z) / 3.0}};
          }
          const std::array<float, 3> surface =
              o.materialColors ? base : std::array<float, 3>{{0.75f, 0.75f, 0.75f}};
          const double baseline = o.lighting.ambient + defaultEnergy;
          std::array<double, 3> illumination{{baseline, baseline, baseline}};
          for (const auto &source : o.lighting.lights) {
            const double diffuse = source.diffuse(
                (source.point || source.worldDirection) ? worldNormal
                                                        : cameraNormal,
                center);
            for (int channel = 0; channel < 3; ++channel)
              illumination[channel] += diffuse * srgbToLinear(source.color[channel]);
          }
          for (double &value : illumination) value = std::max(0.0, value);
          if (!o.lighting.lights.empty() || baseline > 0)
            lineIllumination = lightLuminance(illumination[0], illumination[1],
                                              illumination[2]) *
                               o.lighting.master;
          for (int channel = 0; channel < 3; ++channel) {
            const double linear = srgbToLinear(surface[channel]) *
                                  illumination[channel] * o.lighting.master;
            color[channel] = hasEnvironment
                                 ? linearToSrgbExtended(float(linear))
                                 : linearToSrgb(float(linear));
          }
        }

        const auto polygon = clip(clip({a, b, c}, o.nearClip, true), o.farClip, false);
        for (std::size_t j = 1; j + 1 < polygon.size(); ++j) {
          // Include both old and new allocations during vector growth.
          require(out.triangles.size() < MemoryLimit / (3 * sizeof(RenderTriangle)),
                  "GLB projected geometry exceeds the 256 MiB render budget.");
          RenderTriangle triangle{{{project(polygon[0]), project(polygon[j]), project(polygon[j + 1])}},
                                  {{j == 1, true, j + 2 == polygon.size()}}, color};
          if (std::abs(edge(triangle.vertices[0], triangle.vertices[1],
                            triangle.vertices[2].x, triangle.vertices[2].y)) < 1e-12) continue;
          if (out.triangles.empty()) {
            const auto &v = triangle.vertices[0];
            out.bounds = {{v.x, v.y, v.x, v.y}};
          }
          for (const auto &v : triangle.vertices) {
            out.bounds[0] = std::min(out.bounds[0], v.x); out.bounds[1] = std::min(out.bounds[1], v.y);
            out.bounds[2] = std::max(out.bounds[2], v.x);
            out.bounds[3] = std::max(out.bounds[3], v.y);
          }
          triangle.toonSurface  = true;
          triangle.illumination = lineIllumination;
          out.triangles.push_back(triangle);
          if (sampleShading) {
            EnvironmentSample sample;
            sample.defaultEnergy = defaultEnergy;
            for (int k = 0; k < 3; ++k)
              sample.albedo[k] =
                  srgbToLinear(o.materialColors ? base[k] : .75f);
            const Vec corners[] = {polygon[0], polygon[j], polygon[j + 1]};
            for (int k = 0; k < 3; ++k) {
              const auto w        = instance.worldSpace(corners[k]);
              sample.positions[k] = {{w.x, w.y, w.z}};
            }
            const auto n  = cross(sub(worldB, worldA), sub(worldC, worldA));
            const auto l  = std::hypot(n.x, n.y, n.z);
            sample.normal = {{n.x / l, n.y / l, n.z / l}};
            environmentSamples.push_back(sample);
          }
        }
      }
    }
  }
  if (sampleShading) {
    const auto eye   = instance.worldSpace({0, 0, 0});
    const auto ortho = instance.worldSpace({0, 0, 1});
    const auto cameraOrigin = instance.cameraSpace({0, 0, 0});
    const auto axisX = sub(instance.cameraSpace({1, 0, 0}), cameraOrigin);
    const auto axisY = sub(instance.cameraSpace({0, 1, 0}), cameraOrigin);
    const auto axisZ = sub(instance.cameraSpace({0, 0, 1}), cameraOrigin);
    // Cofactor columns transform normals correctly under camera scaling.
    const std::array<Vec, 3> cameraNormals{
        {cross(axisY, axisZ), cross(axisZ, axisX), cross(axisX, axisY)}};
    out.environments       = o.lighting.environments;
    out.surfaceCount       = out.triangles.size();
    out.surfacePerspective = o.perspective;
    out.setSurfaceShader(
        [samples = std::move(environmentSamples), triangles = out.triangles,
         rig = o.lighting, sampleLights, perspective = o.perspective, eye,
         ortho,
         cameraNormals](std::size_t index, const std::array<double, 3> &bary) {
          const auto &s = samples.at(index);
          auto weights  = bary;
          if (perspective) {
            double sum = 0;
            for (int i = 0; i < 3; ++i) {
              weights[i] *= triangles[index].vertices[i].depth;
              sum += weights[i];
            }
            for (auto &w : weights) w /= sum;
          }
          EnvironmentDirection p{}, v{}, n = s.normal;
          for (int k = 0; k < 3; ++k) {
            for (int i = 0; i < 3; ++i) p[k] += weights[i] * s.positions[i][k];
            const double e[] = {eye.x, eye.y, eye.z};
            const double o[] = {ortho.x, ortho.y, ortho.z};
            v[k]             = perspective ? e[k] - p[k] : o[k] - e[k];
          }
          const double l = std::hypot(v[0], v[1], v[2]);
          if (!(l > 0)) {
            LightingSample empty;
            empty.alpha = 0;
            return empty;
          }
          double facing = 0;
          for (int k = 0; k < 3; ++k) {
            v[k] /= l;
            facing += v[k] * n[k];
          }
          if (facing < 0)
            for (auto &c : n) c = -c;
          EnvironmentColor color;
          for (int k = 0; k < 3; ++k)
            color[k] = srgbToLinear(triangles[index].color[k]);
          float lineIllumination = triangles[index].illumination;
          if (sampleLights && !rig.preserveDefaultLighting) {
            // World-space for new individual lights; preserve legacy camera
            // directions by converting the normal back to camera space.
            std::array<double, 3> cn{
                {cameraNormals[0].x * n[0] + cameraNormals[1].x * n[1] +
                     cameraNormals[2].x * n[2],
                 cameraNormals[0].y * n[0] + cameraNormals[1].y * n[1] +
                     cameraNormals[2].y * n[2],
                 cameraNormals[0].z * n[0] + cameraNormals[1].z * n[1] +
                     cameraNormals[2].z * n[2]}};
            const double cnLength = std::hypot(cn[0], cn[1], cn[2]);
            if (cnLength > 0)
              for (auto &value : cn) value /= cnLength;
            const float baseline = float(rig.ambient + s.defaultEnergy);
            EnvironmentColor energy{{baseline, baseline, baseline}};
            for (const auto &light : rig.lights) {
              const double d = light.diffuse(
                  (light.point || light.worldDirection) ? n : cn, p);
              for (int k = 0; k < 3; ++k)
                energy[k] += float(d * srgbToLinear(light.color[k]));
            }
            for (float &value : energy) value = std::max(0.0f, value);
            lineIllumination =
                lightLuminance(energy[0], energy[1], energy[2]) * rig.master;
            for (int k = 0; k < 3; ++k)
              color[k] = float(s.albedo[k] * energy[k] * rig.master);
          }
          LightingSample result;
          result.local  = color;
          result.illumination = lineIllumination;
          result.normal = n;
          result.view   = v;
          for (auto &component : result.view) component *= l;
          result.diffuse = s.albedo;
          return result;
        });
  }
  if (worldBounds) {
    std::array<double, 3> center{};
    for (int k = 0; k < 3; ++k)
      center[k] = ((*worldBounds)[k] + (*worldBounds)[k + 3]) / 2;
    out.worldCenter = center;
  }
  if (skipped)
    out.warnings.push_back(
        "Point/line primitives are not rendered; triangle surfaces only.");
  return out;
}

namespace {
SurfaceVertex interpolateSample(const SurfaceTriangle &triangle, double a, double b, double c) {
  SurfaceVertex result;
  const auto combine = [=](const auto &first, const auto &second, const auto &third, auto &out) {
    for (std::size_t component = 0; component < out.size(); ++component)
      out[component] = a * first[component] + b * second[component] + c * third[component];
  };
  const auto &x = triangle.vertices[0], &y = triangle.vertices[1], &z = triangle.vertices[2];
  combine(x.objectPosition, y.objectPosition, z.objectPosition, result.objectPosition);
  combine(x.worldPosition, y.worldPosition, z.worldPosition, result.worldPosition);
  combine(x.cameraPosition, y.cameraPosition, z.cameraPosition, result.cameraPosition);
  combine(x.objectNormal, y.objectNormal, z.objectNormal, result.objectNormal);
  combine(x.worldNormal, y.worldNormal, z.worldNormal, result.worldNormal);
  combine(x.cameraNormal, y.cameraNormal, z.cameraNormal, result.cameraNormal);
  combine(x.uv, y.uv, z.uv, result.uv);
  return result;
}

bool coverageEdge(double value, ProjectedVertex a, ProjectedVertex b, double sign,
                  double epsilon) {
  value *= sign;
  if (value < -epsilon) return false;
  if (value > epsilon) return true;
  if (sign < 0) std::swap(a, b);
  // Exactly one triangle owns an edge shared with its reversed neighbor. This
  // prevents a translucent surface from blending with itself on mesh seams.
  const double dy = b.y - a.y, dx = b.x - a.x;
  return dy > 0 || (dy == 0 && dx < 0);
}

std::array<double, 3> illuminate(const RenderScene &scene, const SurfaceSample &sample,
                                std::array<double, 3> color) {
  if (!scene.useLightingRig && !scene.headlight) return color;
  Vec normal = normalized(vector(sample.cameraNormal));
  const Vec view = scene.perspective ? scaled(vector(sample.cameraPosition), -1) : Vec{0, 0, 1};
  const Vec direction = normalized(view);
  if (dot(normal, direction) < 0) normal = scaled(normal, -1);
  std::array<double, 3> gain{};
  if (scene.useLightingRig) {
    gain.fill(scene.lighting.ambient);
    for (const auto &light : scene.lighting.lights) {
      const auto toLight = normalized(vector(light.direction));
      const double amount = std::max(0.0, dot(normal, toLight)) * light.intensity;
      for (int channel = 0; channel < 3; ++channel)
        gain[channel] += amount * srgbToLinear(light.color[channel]);
    }
    for (auto &value : gain) value *= scene.lighting.master;
  } else gain.fill(.2 + .6 * std::clamp(std::abs(dot(normal, direction)), 0.0, 1.0));
  for (int channel = 0; channel < 3; ++channel) {
    const double value = srgbToLinear(float(color[channel])) * gain[channel];
    require(std::isfinite(value), "Procedural surface illumination is non-finite.");
    color[channel] = linearToSrgb(float(value));
  }
  return color;
}

std::vector<ColorPixel> renderSurfaceTile(const RenderScene &scene, const RenderTile &tile,
                                         const int *canceled) {
  validateSurface(scene.surface);
  const std::size_t count = std::size_t(tile.width) * std::size_t(tile.height);
  struct Fragment {
    std::size_t sample, triangle;
    double depth;
    std::array<double, 3> opacity;
    ColorPixel color;
    bool painted;
  };
  require(count <= MemoryLimit / (sizeof(ColorPixel) + 4 * sizeof(Fragment)),
          "Procedural surface tile exceeds the 256 MiB render budget; reduce the tile size.");
  std::vector<ColorPixel> output(count);
  if (!count || scene.triangles.empty()) return output;
  if (canceled && *canceled) return {};
  auto evaluator = scene.surface->createEvaluator(canceled);
  require(bool(evaluator), "Procedural surface worker factory returned no evaluator.");
  const auto available = MemoryLimit - count * sizeof(ColorPixel);
  // Account for old and new vector storage during explicit capacity growth.
  const auto maxFragments = available / (2 * sizeof(Fragment));
  std::vector<Fragment> fragments;
  fragments.reserve(std::min(maxFragments, count * 4));
  std::size_t attemptedSamples = 0;
  const auto &m = tile.affine;
  for (std::size_t ordinal = 0; ordinal < scene.triangles.size(); ++ordinal) {
    if (canceled && *canceled) return {};
    const auto &triangle = scene.triangles[ordinal];
    require(bool(triangle.surface), "Procedural surface triangle lost its shading context.");
    auto vertices = triangle.vertices;
    for (auto &p : vertices) {
      const double x = m[0] * p.x + m[1] * p.y + m[2] - tile.x;
      p.y = m[3] * p.x + m[4] * p.y + m[5] - tile.y;
      p.x = x;
      require(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.depth),
              "Procedural surface image affine overflows.");
    }
    const double area = edge(vertices[0], vertices[1], vertices[2].x, vertices[2].y);
    require(std::isfinite(area), "Procedural surface projected area overflows.");
    if (std::abs(area) < 1e-12) continue;
    const double x0 = std::min({vertices[0].x, vertices[1].x, vertices[2].x});
    const double x1 = std::max({vertices[0].x, vertices[1].x, vertices[2].x});
    const double y0 = std::min({vertices[0].y, vertices[1].y, vertices[2].y});
    const double y1 = std::max({vertices[0].y, vertices[1].y, vertices[2].y});
    if (x1 < 0 || y1 < 0 || x0 >= tile.width || y0 >= tile.height) continue;
    const int left = int(std::max(0.0, std::floor(x0)));
    const int bottom = int(std::max(0.0, std::floor(y0)));
    const int right = int(std::min(double(tile.width - 1), std::floor(x1)));
    const int top = int(std::min(double(tile.height - 1), std::floor(y1)));
    const double lengths[] = {std::hypot(vertices[1].x - vertices[0].x, vertices[1].y - vertices[0].y),
                              std::hypot(vertices[2].x - vertices[1].x, vertices[2].y - vertices[1].y),
                              std::hypot(vertices[0].x - vertices[2].x, vertices[0].y - vertices[2].y)};
    const double sign = area > 0 ? 1 : -1;
    const double epsilon = 1e-12 * std::max(1.0, std::abs(area));
    for (int y = bottom; y <= top; ++y) {
      if (canceled && *canceled) return {};
      for (int x = left; x <= right; ++x) for (int s = 0; s < 4; ++s) {
        // Count attempted coverage work too: very thin triangles can span a
        // large bounding rectangle without covering any quarter-pixel sample.
        require(++attemptedSamples <= 64ull * 1024 * 1024,
                "Procedural surface coverage exceeds the sample budget; reduce the tile size.");
        if ((attemptedSamples & 63) == 0 && canceled && *canceled) return {};
        const double px = x + .25 + .5 * (s & 1), py = y + .25 + .5 * (s >> 1);
        const double e0 = edge(vertices[0], vertices[1], px, py);
        const double e1 = edge(vertices[1], vertices[2], px, py);
        const double e2 = edge(vertices[2], vertices[0], px, py);
        if (!coverageEdge(e0, vertices[0], vertices[1], sign, epsilon) ||
            !coverageEdge(e1, vertices[1], vertices[2], sign, epsilon) ||
            !coverageEdge(e2, vertices[2], vertices[0], sign, epsilon)) continue;
        double a = e1 / area, b = e2 / area, c = e0 / area;
        const double depth = a * vertices[0].depth + b * vertices[1].depth + c * vertices[2].depth;
        if (scene.perspective) {
          require(std::isfinite(depth) && depth > 0, "Invalid procedural surface perspective depth.");
          a *= triangle.vertices[0].depth / depth;
          b *= triangle.vertices[1].depth / depth;
          c *= triangle.vertices[2].depth / depth;
        }
        const auto vertex = interpolateSample(*triangle.surface, a, b, c);
        auto base = triangle.surface->baseColor;
        if (triangle.textured) {
          base = {{0, 0, 0, 0}};
          const double u = vertex.uv[0], v = vertex.uv[1];
          if (scene.texture && scene.textureWidth > 0 && scene.textureHeight > 0 &&
              u >= 0 && u <= 1 && v >= 0 && v <= 1) {
            const int tx = std::min(scene.textureWidth - 1, int(u * scene.textureWidth));
            const int ty = std::min(scene.textureHeight - 1, int(v * scene.textureHeight));
            require(scene.texture->size() == std::size_t(scene.textureWidth) * scene.textureHeight,
                    "Procedural surface texture shape is invalid.");
            const auto &pixel = (*scene.texture)[std::size_t(ty) * scene.textureWidth + tx];
            for (double value : {double(pixel.r), double(pixel.g), double(pixel.b), double(pixel.alpha)})
              require(std::isfinite(value), "Non-finite procedural surface input pixel.");
            base[3] = std::clamp(double(pixel.alpha), 0.0, 1.0);
            if (base[3] > 0) base = {{pixel.r / base[3], pixel.g / base[3], pixel.b / base[3], base[3]}};
          }
        }
        const auto sample = surfaceSample(vertex, base, *scene.surface);
        auto shaded = evaluator->shade(sample);
        require(std::isfinite(shaded.opacity), "Procedural surface opacity is non-finite.");
        const double scalarOpacity = std::clamp(shaded.opacity, 0.0, 1.0);
        std::array<double, 3> opacity;
        for (int channel = 0; channel < 3; ++channel) {
          require(std::isfinite(shaded.coloredOpacity[channel]),
                  "Procedural surface RGB opacity is non-finite.");
          opacity[channel] = scalarOpacity *
              std::clamp(shaded.coloredOpacity[channel], 0.0, 1.0);
        }
        for (double value : shaded.color)
          require(std::isfinite(value) && std::abs(value) <= std::numeric_limits<float>::max(),
                  "Procedural surface color is outside the finite output range.");
        if (!opacity[0] && !opacity[1] && !opacity[2]) continue;
        shaded.color = illuminate(scene, sample, shaded.color);
        const bool line = !scene.wireframe ||
            (triangle.edges[0] && std::abs(e0) <= .65 * lengths[0]) ||
            (triangle.edges[1] && std::abs(e1) <= .65 * lengths[1]) ||
            (triangle.edges[2] && std::abs(e2) <= .65 * lengths[2]);
        ColorPixel color;
        if (line) color = {float(shaded.color[0] * opacity[0]), float(shaded.color[1] * opacity[1]),
                           float(shaded.color[2] * opacity[2]),
                           float(std::max({opacity[0], opacity[1], opacity[2]}))};
        require(fragments.size() < maxFragments,
                "Procedural transparent overlap exceeds the 256 MiB budget; reduce the tile size.");
        if (fragments.size() == fragments.capacity())
          fragments.reserve(std::min(maxFragments, std::max(std::size_t(64), fragments.capacity() * 2)));
        fragments.push_back({(std::size_t(y) * tile.width + x) * 4 + s,
                             ordinal, depth, opacity, color, line});
      }
    }
  }
  std::sort(fragments.begin(), fragments.end(), [](const Fragment &a, const Fragment &b) {
    if (a.sample != b.sample) return a.sample < b.sample;
    if (a.depth != b.depth) return a.depth > b.depth;
    return a.triangle < b.triangle;
  });
  for (std::size_t first = 0; first < fragments.size();) {
    if (canceled && *canceled) return {};
    const std::size_t sample = fragments[first].sample;
    double r = 0, g = 0, b = 0, legacyAlpha = 0;
    std::array<double, 3> transmittance{{1, 1, 1}}, paintedCoverage{};
    bool colored = false;
    std::size_t next = first;
    for (; next < fragments.size() && fragments[next].sample == sample; ++next) {
      const auto &fragment = fragments[next];
      r += transmittance[0] * fragment.color.r;
      g += transmittance[1] * fragment.color.g;
      b += transmittance[2] * fragment.color.b;
      // Keep the established scalar path's rounding when all channels agree.
      legacyAlpha += transmittance[0] * fragment.color.alpha;
      colored = colored || fragment.opacity[0] != fragment.opacity[1] ||
                            fragment.opacity[0] != fragment.opacity[2];
      for (int channel = 0; channel < 3; ++channel) {
        if (fragment.painted)
          paintedCoverage[channel] += transmittance[channel] * fragment.opacity[channel];
        transmittance[channel] *= 1.0 - fragment.opacity[channel];
      }
    }
    // Native RGBA has one alpha. Preserve colored transmission inside the 3D
    // stack, then flatten it to maximum coverage. Hidden wireframe fill still
    // occludes farther lines without becoming visible coverage itself.
    const double alpha = !colored ? legacyAlpha : scene.wireframe
        ? std::max({paintedCoverage[0], paintedCoverage[1], paintedCoverage[2]})
        : 1.0 - std::min({transmittance[0], transmittance[1], transmittance[2]});
    for (double value : {r, g, b})
      require(std::isfinite(value) && std::abs(value) <= std::numeric_limits<float>::max(),
              "Procedural surface composition is outside the finite output range.");
    auto &pixel = output[sample / 4];
    pixel.r += float(r * .25); pixel.g += float(g * .25);
    pixel.b += float(b * .25); pixel.alpha += float(alpha * .25);
    first = next;
  }
  return output;
}
}  // namespace

std::optional<std::array<double, 3>> targetCenter(
    const RenderScene &scene, const std::array<double, 6> &affine) {
  if (scene.worldCenter) {
    return scene.placeWorldPoint
               ? scene.placeWorldPoint(*scene.worldCenter, affine)
               : scene.worldCenter;
  }
  std::array<double, 3> sum{};
  int count = 0;
  for (const auto &layer : scene.layers) {
    if (!layer.scene) continue;
    const auto &a = affine;
    const auto &b = layer.affine;
    const std::array<double, 6> combined{
        {a[0] * b[0] + a[1] * b[3], a[0] * b[1] + a[1] * b[4],
         a[0] * b[2] + a[1] * b[5] + a[2], a[3] * b[0] + a[4] * b[3],
         a[3] * b[1] + a[4] * b[4], a[3] * b[2] + a[4] * b[5] + a[5]}};
    if (auto center = targetCenter(*layer.scene, combined)) {
      for (int k = 0; k < 3; ++k) sum[k] += (*center)[k];
      ++count;
    }
  }
  if (!count) return {};
  for (auto &v : sum) v /= count;
  return sum;
}

void appendVisibleLight(RenderScene &scene,
                        const std::array<double, 3> &position, double radius,
                        const std::array<float, 3> &radiance,
                        const int *canceled) {
  if (canceled && *canceled) return;
  require(std::isfinite(radius) && radius > 0, "Invalid visible light size.");
  for (double v : position)
    require(std::isfinite(v), "Invalid visible light position.");
  for (float v : radiance)
    require(std::isfinite(v) && v >= 0, "Invalid light radiance.");
  for (auto &layer : scene.layers) {
    if (!layer.scene) continue;
    auto copy = std::make_shared<RenderScene>(*layer.scene);
    appendVisibleLight(*copy, position, radius, radiance, canceled);
    if (canceled && *canceled) return;
    layer.scene   = copy;
    const auto &a = layer.affine;
    const auto &b = copy->bounds;
    for (int i = 0; i < 4; ++i) {
      const double x = b[(i & 1) ? 2 : 0], y = b[(i & 2) ? 3 : 1];
      const double px = a[0] * x + a[1] * y + a[2],
                   py = a[3] * x + a[4] * y + a[5];
      scene.bounds[0] = std::min(scene.bounds[0], px);
      scene.bounds[1] = std::min(scene.bounds[1], py);
      scene.bounds[2] = std::max(scene.bounds[2], px);
      scene.bounds[3] = std::max(scene.bounds[3], py);
    }
  }
  if (!scene.projectTriangle) return;
  const std::size_t first = scene.triangles.size();
  // A small tessellated sphere is emissive geometry, not a raster overlay.
  auto vertex = [&](int row, int col) {
    const double latitude  = -Pi / 2 + Pi * row / 12,
                 longitude = 2 * Pi * col / 24;
    return std::array<double, 3>{
        {position[0] + radius * std::cos(latitude) * std::cos(longitude),
         position[1] + radius * std::sin(latitude),
         position[2] + radius * std::cos(latitude) * std::sin(longitude)}};
  };
  std::vector<RenderTriangle> emitter;
  for (int row = 0; row < 12; ++row) {
    if (canceled && *canceled) return;
    for (int col = 0; col < 24; ++col) {
      const auto a = vertex(row, col), b = vertex(row, col + 1),
                 c = vertex(row + 1, col + 1), d = vertex(row + 1, col);
      for (const auto &world : {RenderScene::WorldTriangle{{a, b, c}},
                                RenderScene::WorldTriangle{{a, c, d}}})
        for (auto triangle : scene.projectTriangle(world)) {
          triangle.color = radiance;
          for (const auto &v : triangle.vertices)
            require(std::isfinite(v.x) && std::isfinite(v.y) &&
                        std::isfinite(v.depth),
                    "Invalid light projection.");
          emitter.push_back(triangle);
        }
    }
  }
  if (emitter.empty()) return;
  if (scene.triangles.empty()) {
    const auto &v = emitter.front().vertices.front();
    scene.bounds  = {{v.x, v.y, v.x, v.y}};
  }
  for (const auto &triangle : emitter)
    for (const auto &v : triangle.vertices) {
      scene.bounds[0] = std::min(scene.bounds[0], v.x);
      scene.bounds[1] = std::min(scene.bounds[1], v.y);
      scene.bounds[2] = std::max(scene.bounds[2], v.x);
      scene.bounds[3] = std::max(scene.bounds[3], v.y);
    }
  scene.triangles.insert(scene.triangles.end(), emitter.begin(), emitter.end());
  auto shader = std::move(scene.sampleShader);
  std::vector<std::array<float, 3>> colors;
  if (!shader) {
    colors.reserve(first);
    for (std::size_t i = 0; i < first; ++i)
      colors.push_back(scene.triangles[i].color);
  }
  scene.sampleShader = [shader = std::move(shader), first,
                        colors = std::move(colors), radiance](
                           std::size_t i, const std::array<double, 3> &bary) {
    if (i >= first) return ColorPixel{radiance[0], radiance[1], radiance[2], 1};
    if (shader) return shader(i, bary);
    const auto &c = colors[i];
    return ColorPixel{c[0], c[1], c[2], 1};
  };
}

namespace {
void applyColorScale(const RenderScene &scene,
                     std::vector<ColorPixel> &output) {
  if (scene.colorScale != std::array<float, 4>{{0, 0, 0, 1}}) {
    const auto &f = scene.colorScale;
    for (auto &p : output) {
      p.r = ((1 - f[0]) * p.r + f[0] * p.alpha) * f[3];
      p.g = ((1 - f[1]) * p.g + f[1] * p.alpha) * f[3];
      p.b = ((1 - f[2]) * p.b + f[2] * p.alpha) * f[3];
      p.alpha *= f[3];
    }
  }
}

struct ContourSample {
  double depth = -std::numeric_limits<double>::infinity();
  double dx = 0, dy = 0;
  std::size_t triangle = 0;
  float a = 0, b = 0, alpha = 0;
  const RenderScene *source = nullptr;
};

float contourIllumination(const RenderScene &scene, const ContourSample &sample,
                          bool imageBasedLighting) {
  const auto &source   = sample.source ? *sample.source : scene;
  const auto &triangle = source.triangles[sample.triangle];
  float illumination   = triangle.illumination;
  if (source.surfaceShader && sample.triangle < source.surfaceCount) {
    const auto surface = source.surfaceShader(
        sample.triangle, {{sample.a, sample.b, 1.0 - sample.a - sample.b}});
    if (surface.illumination >= 0) illumination = surface.illumination;
    if (imageBasedLighting) {
      illumination = std::max(0.f, illumination);
      for (const auto &layer : source.environments) {
        if (!layer.map || !layer.diffuseLighting) continue;
        const auto energy = layer.map->irradiance(
            layer.direction(surface.normal), surface.diffuseFalloff);
        illumination +=
            lightLuminance(energy[0] * layer.gain[0], energy[1] * layer.gain[1],
                           energy[2] * layer.gain[2]);
      }
    }
  }
  return illumination;
}

// Limit the halo and the work per edge sample at extreme preview zoom.
constexpr double MaxContourRadius = 48;
// Contour centers use a quarter-pixel grid between the raster's sample sites.
constexpr int MinContourSpan = 8;

struct ToonLineRaster {
  const ToonLineStyle &style;
  double scaleX, scaleY, sampleScale;
  std::array<double, 4> inverse;

  double radius(double requested) const {
    return std::min(requested, MaxContourRadius / std::max(scaleX, scaleY));
  }

  int smoothingPasses() const {
    return style.lightingInfluence > 0 || style.bottomWeight > 0
               ? int(std::ceil(
                     std::min(32.0, style.width * std::max(scaleX, scaleY))))
               : 0;
  }
};

bool drawContours(const RenderScene &scene, const ToonLineRaster &toon,
                  const std::vector<ContourSample> &hits,
                  const RenderTile &tile, const int *canceled,
                  std::vector<float> &coverage) {
  // The rasterizer already evaluates four sample sites. Detect edges on that
  // grid and spread each edge's coverage before downsampling the result.
  const int width = tile.width * 2, height = tile.height * 2;
  const auto index = [width](int x, int y) {
    return (std::size_t(y / 2) * (width / 2) + x / 2) * 4 + ((y & 1) * 2) +
           (x & 1);
  };
  const bool ibl = std::any_of(
      scene.environments.begin(), scene.environments.end(),
      [](const auto &layer) { return layer.map && layer.diffuseLighting; });
  const auto isContour = [&](int x, int y, int offsetX, int offsetY) {
    const auto &a = hits[index(x, y)];
    const auto &b = hits[index(x + offsetX, y + offsetY)];
    if (a.alpha == 0 && b.alpha == 0) return false;
    const auto &front = a.depth >= b.depth ? a : b;
    if (!front.source || !front.source->triangles[front.triangle].toonSurface)
      return false;
    if (a.alpha > 0 && b.alpha > 0) {
      if (a.source == b.source && a.triangle == b.triangle) return false;
      // Compare both projected depth planes at the midpoint. A sloping face
      // or a continuous tessellation edge must not create a contour.
      const double stepA = (offsetX * a.dx + offsetY * a.dy) * 0.25;
      const double stepB = (offsetX * b.dx + offsetY * b.dy) * 0.25;
      const double gap   = std::abs((a.depth + stepA) - (b.depth - stepB));
      const double tolerance =
          std::abs(stepA - stepB) +
          1e-6 * std::max(std::abs(a.depth), std::abs(b.depth)) + 1e-10;
      if (gap <= tolerance) return false;
    }
    return true;
  };
  const auto underside = [&](int x, int y, const ContourSample &front) {
    // Estimate the outward contour normal from neighboring coverage/depth.
    // Surface depth slopes are removed so continuous faces stay together.
    double inwardX = 0, inwardY = 0;
    for (int dy = -1; dy <= 1; ++dy)
      for (int dx = -1; dx <= 1; ++dx) {
        const int sx = x + dx, sy = y + dy;
        if (sx < 0 || sy < 0 || sx >= width || sy >= height) continue;
        const auto &neighbor = hits[index(sx, sy)];
        if (neighbor.alpha == 0) continue;
        const double gap = front.depth + 0.5 * (dx * front.dx + dy * front.dy) -
                           neighbor.depth;
        const double tolerance =
            0.5 * std::abs(dx * (front.dx - neighbor.dx) +
                           dy * (front.dy - neighbor.dy)) +
            1e-6 * std::max(std::abs(front.depth), std::abs(neighbor.depth)) +
            1e-10;
        if (gap > tolerance) continue;
        inwardX += dx * (dy == 0 ? 2 : 1);
        inwardY += dy * (dx == 0 ? 2 : 1);
      }
    const double length = std::hypot(inwardX, inwardY);
    return length > 0 ? std::max(0.0, inwardY / length) : 0.0;
  };
  const auto contourRadius = [&](const ContourSample &front, int frontX,
                                 int frontY) {
    double weight = 1;
    if (toon.style.bottomWeight > 0)
      weight += toon.style.bottomWeight * underside(frontX, frontY, front);
    if (toon.style.lightingInfluence > 0) {
      const bool sourceIbl =
          front.source &&
          std::any_of(front.source->environments.begin(),
                      front.source->environments.end(), [](const auto &layer) {
                        return layer.map && layer.diffuseLighting;
                      });
      const float illumination =
          contourIllumination(scene, front, ibl || sourceIbl);
      if (illumination >= 0)
        weight +=
            toon.style.lightingInfluence * (1 - std::min(illumination, 1.f));
    }
    return toon.radius(toon.style.width * weight / 2);
  };
  const auto draw = [&](int x, int y, const ContourSample &front,
                        double radius) {
    const double centerX = x * 0.5, centerY = y * 0.5;
    const double reachX = radius * 2 * toon.scaleX + 0.5;
    const double reachY = radius * 2 * toon.scaleY + 0.5;
    const int x0        = std::max(0, int(std::ceil(centerX - reachX)));
    const int x1 = std::min(width - 1, int(std::floor(centerX + reachX)));
    const int y0 = std::max(0, int(std::ceil(centerY - reachY)));
    const int y1 = std::min(height - 1, int(std::floor(centerY + reachY)));
    for (int sy = y0; sy <= y1; ++sy)
      for (int sx = x0; sx <= x1; ++sx) {
        const double dx = (sx - centerX) / 2, dy = (sy - centerY) / 2;
        const auto &m         = toon.inverse;
        const double ux       = m[0] * dx + m[1] * dy;
        const double uy       = m[2] * dx + m[3] * dy;
        const double distance = std::sqrt(ux * ux + uy * uy);
        const float opacity =
            float(std::clamp(0.5 + (radius - distance) * toon.sampleScale, 0.0,
                             1.0)) *
            front.alpha;
        auto &value = coverage[index(sx, sy)];
        value       = std::max(value, opacity);
      }
  };
  const int gridWidth = 2 * width, gridHeight = 2 * height;
  enum Edge : unsigned char { Absent, Pending, Visited };
  std::vector<Edge> edges(std::size_t(gridWidth) * gridHeight, Absent);
  for (int y = 0; y < height; ++y) {
    if (canceled && *canceled) return false;
    for (int x = 0; x < width; ++x) {
      const int cell = 2 * y * gridWidth + 2 * x;
      if (x + 1 < width && isContour(x, y, 1, 0)) edges[cell + 1] = Pending;
      if (y + 1 < height && isContour(x, y, 0, 1))
        edges[cell + gridWidth] = Pending;
    }
  }

  // Remove compact depth-edge islands and the rings around coverage pinholes
  // before applying stroke width. Keep a small exterior silhouette if its
  // transparent neighbor lies outside the component's contour bounds.
  std::vector<int> component;
  std::vector<float> radii(std::size_t(gridWidth) * gridHeight, -1);
  std::vector<float> smoothed;
  const auto neighbors = [&](int cell, const auto &action) {
    const int x = cell % gridWidth, y = cell / gridWidth;
    const auto at = [&](int nx, int ny) {
      if (nx >= 0 && ny >= 0 && nx < gridWidth && ny < gridHeight)
        action(ny * gridWidth + nx);
    };
    const int dx = x & 1, dy = y & 1;
    at(x + 2 * dy, y + 2 * dx);
    at(x - 2 * dy, y - 2 * dx);
    for (int turnX : {-1, 1})
      for (int turnY : {-1, 1}) at(x + turnX, y + turnY);
  };
  const auto visit = [&](int x, int y) {
    if (x < 0 || y < 0 || x >= gridWidth || y >= gridHeight) return;
    const int cell = y * gridWidth + x;
    if (edges[cell] != Pending) return;
    edges[cell] = Visited;
    component.push_back(cell);
  };
  for (int y = 0; y < gridHeight; ++y) {
    if (canceled && *canceled) return false;
    for (int x = 0; x < gridWidth; ++x) {
      if (edges[y * gridWidth + x] != Pending) continue;
      component.clear();
      visit(x, y);
      int left = x, right = x, bottom = y, top = y;
      int emptyLeft = gridWidth, emptyRight = -1;
      int emptyBottom = gridHeight, emptyTop = -1;
      for (std::size_t i = 0; i < component.size(); ++i) {
        if ((i & 255) == 0 && canceled && *canceled) return false;
        const int cx = component[i] % gridWidth, cy = component[i] / gridWidth;
        left   = std::min(left, cx);
        right  = std::max(right, cx);
        bottom = std::min(bottom, cy);
        top    = std::max(top, cy);
        // Candidate segments are connected wherever they share an endpoint
        // on the grid between the raster's four coverage samples.
        neighbors(component[i],
                  [&](int cell) { visit(cell % gridWidth, cell / gridWidth); });
        const int dx = cx & 1, dy = cy & 1;
        for (int side : {-1, 1}) {
          const int sx = cx + side * dx, sy = cy + side * dy;
          if (hits[index(sx / 2, sy / 2)].alpha != 0) continue;
          emptyLeft   = std::min(emptyLeft, sx);
          emptyRight  = std::max(emptyRight, sx);
          emptyBottom = std::min(emptyBottom, sy);
          emptyTop    = std::max(emptyTop, sy);
        }
      }
      const bool exterior = emptyLeft < left || emptyRight > right ||
                            emptyBottom < bottom || emptyTop > top;
      const double scale    = std::max(toon.scaleX, toon.scaleY);
      const int minimumSpan = std::max(
          MinContourSpan,
          int(std::ceil(4 * toon.radius(toon.style.width / 2) * scale)));
      if (!exterior && std::max(right - left, top - bottom) < minimumSpan)
        continue;
      const auto front = [&](int cell) -> const ContourSample & {
        const int cx = cell % gridWidth, cy = cell / gridWidth;
        const int sx = cx / 2, sy = cy / 2;
        const auto &a = hits[index(sx, sy)];
        const auto &b = hits[index(sx + (cx & 1), sy + (cy & 1))];
        return a.depth >= b.depth ? a : b;
      };
      for (const auto cell : component) {
        const int cx = cell % gridWidth, cy = cell / gridWidth;
        const auto &sample = front(cell);
        const bool first   = &sample == &hits[index(cx / 2, cy / 2)];
        radii[cell] =
            float(contourRadius(sample, cx / 2 + (first ? 0 : (cx & 1)),
                                cy / 2 + (first ? 0 : (cy & 1))));
      }
      // Smooth only the width along an existing connected contour. This
      // removes per-triangle spikes while preserving its sampled centerline.
      const int passes = toon.smoothingPasses();
      smoothed.resize(component.size());
      for (int pass = 0; pass < passes; ++pass) {
        if (canceled && *canceled) return false;
        for (std::size_t i = 0; i < component.size(); ++i) {
          const int cell = component[i];
          float sum      = 0;
          int count      = 0;
          neighbors(cell, [&](int neighbor) {
            if (radii[neighbor] < 0) return;
            sum += radii[neighbor];
            ++count;
          });
          smoothed[i] =
              count ? 0.5f * (radii[cell] + sum / count) : radii[cell];
        }
        for (std::size_t i = 0; i < component.size(); ++i)
          radii[component[i]] = smoothed[i];
      }
      for (std::size_t i = 0; i < component.size(); ++i) {
        if ((i & 255) == 0 && canceled && *canceled) return false;
        const int cell = component[i];
        draw(cell % gridWidth, cell / gridWidth, front(cell), radii[cell]);
      }
    }
  }
  return true;
}

std::vector<ColorPixel> renderLayeredTile(
    const RenderScene &scene, const RenderTile &tile, const int *canceled,
    int nesting, const ToonLineRaster *inherited = nullptr,
    bool padded = false);

std::vector<ColorPixel> renderToonTile(const RenderScene &scene,
                                       const RenderTile &tile,
                                       const int *canceled, int nesting,
                                       const ToonLineRaster &toon) {
  const double scale = std::max(toon.scaleX, toon.scaleY);
  // Each width-smoothing pass can reach another half pixel along the contour.
  // Include that support so independently rendered tiles agree at their edges.
  const int margin =
      int(std::ceil(toon.radius(toon.style.maximumRadius()) * scale)) + 2 +
      MinContourSpan / 4 + (toon.smoothingPasses() + 1) / 2;
  std::vector<ColorPixel> result(std::size_t(tile.width) * tile.height);
  // Bound scratch space for the depth, coverage and transparency buffers, even
  // when a caller supplies a full frame or a wide film-resolution tile.
  for (int y = 0; y < tile.height; y += 128) {
    const int rows = std::min(128, tile.height - y);
    for (int x = 0; x < tile.width; x += 512) {
      const int columns = std::min(512, tile.width - x);
      auto request      = tile;
      request.x += x - margin;
      request.y += y - margin;
      request.width  = columns + 2 * margin;
      request.height = rows + 2 * margin;
      const auto pixels =
          renderLayeredTile(scene, request, canceled, nesting, &toon, true);
      if (pixels.empty()) return {};
      for (int row = 0; row < rows; ++row)
        std::copy_n(
            pixels.begin() + std::size_t(row + margin) * request.width + margin,
            columns, result.begin() + std::size_t(y + row) * tile.width + x);
    }
  }
  return result;
}

std::vector<ColorPixel> renderLayeredTile(const RenderScene &scene,
                                          const RenderTile &tile,
                                          const int *canceled, int nesting,
                                          const ToonLineRaster *inherited,
                                          bool padded) {
  require(tile.width >= 0 && tile.height >= 0, "Invalid GLB tile dimensions.");
  if (canceled && *canceled) return {};
  const std::size_t count = std::size_t(tile.width) * std::size_t(tile.height);
  struct Sample { double depth = -std::numeric_limits<double>::infinity(); ColorPixel color; };
  require(
      count <= MemoryLimit / (std::size_t(nesting + 2) * sizeof(ColorPixel) +
                              4 * sizeof(Sample)),
      "GLB tile exceeds the 256 MiB render budget; reduce the render tile "
      "size.");
  for (double value : tile.affine)
    require(std::isfinite(value), "Invalid GLB image affine.");
  require(std::isfinite(tile.x) && std::isfinite(tile.y),
          "Invalid GLB tile origin.");
  if (!count || scene.empty()) return std::vector<ColorPixel>(count);
  require(nesting < 64, "3D Merge nesting exceeds the render limit.");
  const bool grouped = !scene.layers.empty() && !scene.sharedDepth;
  if (tile.depthPass) {
    require(!grouped, "Use Shared Depth before extracting a depth pass.");
    require(std::isfinite(tile.depthBlack) && std::isfinite(tile.depthWhite) &&
                tile.depthBlack != tile.depthWhite,
            "Choose distinct finite depth endpoints.");
  }
  const auto &matrix = tile.affine;
  std::optional<ToonLineRaster> local;
  if (!tile.depthPass && !inherited && scene.toonLine) {
    const double x           = std::hypot(matrix[0], matrix[1]);
    const double y           = std::hypot(matrix[3], matrix[4]);
    const double determinant = matrix[0] * matrix[4] - matrix[1] * matrix[3];
    if (std::isfinite(determinant) && std::abs(determinant) > 1e-12) {
      // Measure the stroke in the FX's image plane, including when the
      // camera affine stretches or shears that plane.
      local.emplace(ToonLineRaster{
          *scene.toonLine,
          x,
          y,
          2 * std::min(x, y),
          {{matrix[4] / determinant, -matrix[1] / determinant,
            -matrix[3] / determinant, matrix[0] / determinant}}});
    }
  }
  const auto *toon = inherited ? inherited : (local ? &*local : nullptr);
  if (toon && !grouped && !scene.sharedDepth &&
      (scene.wireframe ||
       !std::any_of(scene.triangles.begin(), scene.triangles.end(),
                    [](const auto &t) { return t.toonSurface; })))
    toon = nullptr;
  if (toon && !grouped && !padded)
    return renderToonTile(scene, tile, canceled, nesting, *toon);

  // Four hits per pixel, a quarter-pixel edge grid, component indices and
  // radius-smoothing buffers (including vector growth).
  const std::size_t contourMemory =
      toon && !grouped
          ? 4 * (sizeof(ContourSample) + sizeof(float)) +
                16 * (sizeof(unsigned char) + sizeof(int) + 2 * sizeof(float))
          : 0;
  const std::size_t bytesPerPixel =
      std::size_t(nesting + 2) * sizeof(ColorPixel) + 4 * sizeof(Sample) +
      contourMemory;
  require(count <= MemoryLimit / bytesPerPixel,
          "Toon Line tile exceeds the render budget.");
  std::vector<ColorPixel> output(count);
  bool linearSampling = scene.linearSampling;
  for (const auto &layer : scene.layers)
    linearSampling |= layer.scene && layer.scene->linearSampling;
  if (grouped) {
    require(scene.triangles.empty(),
            "3D groups cannot also contain triangles.");
    for (const auto &layer : scene.layers) {
      if (canceled && *canceled) return {};
      if (!layer.scene) continue;
      auto request   = tile;
      const auto &a  = tile.affine;
      const auto &b  = layer.affine;
      request.affine = {{a[0] * b[0] + a[1] * b[3], a[0] * b[1] + a[1] * b[4],
                         a[0] * b[2] + a[1] * b[5] + a[2],
                         a[3] * b[0] + a[4] * b[3], a[3] * b[1] + a[4] * b[4],
                         a[3] * b[2] + a[4] * b[5] + a[5]}};
      const auto pixels =
          renderLayeredTile(*layer.scene, request, canceled, nesting + 1, toon);
      if (pixels.empty()) return {};
      for (std::size_t i = 0; i < count; ++i) {
        const auto p          = outputPixel(pixels[i], linearSampling);
        auto &out             = output[i];
        const float remaining = 1 - p.alpha;
        out = {p.r + out.r * remaining, p.g + out.g * remaining,
               p.b + out.b * remaining, p.alpha + out.alpha * remaining};
      }
    }
    if (linearSampling)
      for (auto &p : output) p = displayPixel(p);
    applyColorScale(scene, output);
    return output;
  }
  std::vector<Sample> samples(count * 4);
  std::vector<ContourSample> contourHits(toon ? count * 4 : 0);
  struct Fragment {
    std::size_t sample;
    double depth;
    ColorPixel color;
  };
  std::vector<Fragment> fragments;
  const std::size_t baseMemory = count * bytesPerPixel;
  // Account for vector growth as well as the already allocated tile buffers.
  const std::size_t fragmentLimit =
      (MemoryLimit - baseMemory) / (4 * sizeof(Fragment));
  const auto sources = scene.sharedDepth ? depthSources(scene, canceled)
                                         : std::vector<SceneSource>{{&scene}};
  for (const auto &view : sources) {
    const auto &source = *view.scene;
    require(!source.toonLine || toon || !scene.sharedDepth,
            "Place Toon Line after a Shared Depth merge for a common contour");
    const auto &a = tile.affine;
    const auto &b = view.affine;
    const std::array<double, 6> m{
        {a[0] * b[0] + a[1] * b[3], a[0] * b[1] + a[1] * b[4],
         a[0] * b[2] + a[1] * b[5] + a[2], a[3] * b[0] + a[4] * b[3],
         a[3] * b[1] + a[4] * b[4], a[3] * b[2] + a[4] * b[5] + a[5]}};
    std::size_t triangleIndex = 0;
    for (const auto &triangle : source.triangles) {
      const auto shaderIndex = triangleIndex++;
      if (canceled && *canceled) return {};
      auto v = triangle.vertices;
      for (auto &p : v) {
        const double x = m[0] * p.x + m[1] * p.y + m[2] - tile.x;
        p.y            = m[3] * p.x + m[4] * p.y + m[5] - tile.y;
        p.x            = x;
        require(std::isfinite(p.x) && std::isfinite(p.y),
                "GLB image affine overflows.");
      }
      const double area = edge(v[0], v[1], v[2].x, v[2].y);
      if (std::abs(area) < 1e-12) continue;
      double x0 = std::min({v[0].x, v[1].x, v[2].x}),
             x1 = std::max({v[0].x, v[1].x, v[2].x});
      double y0 = std::min({v[0].y, v[1].y, v[2].y}),
             y1 = std::max({v[0].y, v[1].y, v[2].y});
      if (x1 < 0 || y1 < 0 || x0 >= tile.width || y0 >= tile.height) continue;
      const int left   = int(std::max(0.0, std::floor(x0))),
                bottom = int(std::max(0.0, std::floor(y0)));
      const int right  = int(std::min(double(tile.width - 1), std::floor(x1)));
      const int top    = int(std::min(double(tile.height - 1), std::floor(y1)));
      const double lengths[] = {std::hypot(v[1].x - v[0].x, v[1].y - v[0].y),
                                std::hypot(v[2].x - v[1].x, v[2].y - v[1].y),
                                std::hypot(v[0].x - v[2].x, v[0].y - v[2].y)};
      double depthX = 0, depthY = 0;
      if (toon) {
        const double db = v[1].depth - v[0].depth, dc = v[2].depth - v[0].depth;
        depthX = ((v[2].y - v[0].y) * db - (v[1].y - v[0].y) * dc) / area;
        depthY = ((v[1].x - v[0].x) * dc - (v[2].x - v[0].x) * db) / area;
      }
      for (int y = bottom; y <= top; ++y) {
        if (canceled && *canceled) return {};
        for (int x = left; x <= right; ++x)
          for (int s = 0; s < 4; ++s) {
            const double px = x + 0.25 + 0.5 * (s & 1),
                         py = y + 0.25 + 0.5 * (s >> 1);
            const double e0 = edge(v[0], v[1], px, py),
                         e1 = edge(v[1], v[2], px, py),
                         e2 = edge(v[2], v[0], px, py);
            const double a = e1 / area, b = e2 / area, c = e0 / area;
            if (a < -1e-12 || b < -1e-12 || c < -1e-12) continue;
            const double depth =
                a * v[0].depth + b * v[1].depth + c * v[2].depth;
            const auto site = (std::size_t(y) * tile.width + x) * 4 + s;
            Sample &sample  = samples[site];
            const bool line =
                !source.wireframe ||
                (triangle.edges[0] && std::abs(e0) <= 0.65 * lengths[0]) ||
                (triangle.edges[1] && std::abs(e1) <= 0.65 * lengths[1]) ||
                (triangle.edges[2] && std::abs(e2) <= 0.65 * lengths[2]);
            const double epsilon = 1e-10 * std::max(1.0, std::abs(depth));
            if (scene.sharedDepth || source.sampleShader ||
                depth > sample.depth + epsilon) {
              ColorPixel color{triangle.color[0], triangle.color[1],
                               triangle.color[2], 1};
              if (triangle.textured) {
                color = {};
                if (source.texture && source.textureWidth > 0 &&
                    source.textureHeight > 0) {
                  {
                    std::array<double, 3> weights{{a, b, c}};
                    if (source.texturePerspective) {
                      double total = 0;
                      for (int i = 0; i < 3; ++i) {
                        weights[i] *= triangle.vertices[i].depth;
                        total += weights[i];
                      }
                      if (!(total > 0)) continue;
                      for (auto &w : weights) w /= total;
                    }
                    const double u = weights[0] * triangle.uv[0][0] +
                                     weights[1] * triangle.uv[1][0] +
                                     weights[2] * triangle.uv[2][0];
                    const double v = weights[0] * triangle.uv[0][1] +
                                     weights[1] * triangle.uv[1][1] +
                                     weights[2] * triangle.uv[2][1];
                    if (u >= 0 && u <= 1 && v >= 0 && v <= 1) {
                      const int tx = std::min(source.textureWidth - 1,
                                              int(u * source.textureWidth));
                      const int ty = std::min(source.textureHeight - 1,
                                              int(v * source.textureHeight));
                      color        = (*source.texture)[std::size_t(ty) *
                                                    source.textureWidth +
                                                tx];
                    }
                  }
                }
              }
              if (source.sampleShader) {
                color = source.sampleShader(shaderIndex, {{a, b, c}});
                require(std::isfinite(color.alpha) && color.alpha >= 0 &&
                            color.alpha <= 1 && std::isfinite(color.r) &&
                            std::isfinite(color.g) && std::isfinite(color.b),
                        "Invalid material sample.");
              }
              if (scene.sharedDepth) {
                const auto &filter = view.colorScale;
                color.r =
                    ((1 - filter[0]) * color.r + filter[0] * color.alpha) *
                    filter[3];
                color.g =
                    ((1 - filter[1]) * color.g + filter[1] * color.alpha) *
                    filter[3];
                color.b =
                    ((1 - filter[2]) * color.b + filter[2] * color.alpha) *
                    filter[3];
                color.alpha *= filter[3];
              }
              if (toon && color.alpha > 0 &&
                  depth > contourHits[site].depth + epsilon)
                contourHits[site] = {depth,       depthX,   depthY,
                                     shaderIndex, float(a), float(b),
                                     color.alpha, &source};
              if (scene.sharedDepth || source.sampleShader) {
                if (color.alpha == 1) {
                  // Opaque material hits only need the closest depth, exactly
                  // as ordinary opaque geometry. Avoid allocating transparency
                  // hits for every back face of a shiny closed model.
                  if (depth > sample.depth + epsilon)
                    sample = {depth, line ? color : ColorPixel{}};
                  else if (source.wireframe && line &&
                           std::abs(depth - sample.depth) <= epsilon)
                    sample.color = color;
                } else if (line && color.alpha > 0 &&
                           depth > sample.depth + epsilon) {
                  require(
                      fragments.size() < fragmentLimit,
                      "Material transparency exceeds the 256 MiB tile budget; "
                      "reduce tile size.");
                  fragments.push_back(
                      {(std::size_t(y) * tile.width + x) * 4 + s, depth,
                       color});
                }
                continue;
              }
              // Transparent texels do not occlude other geometry.
              if (color.alpha > 0)
                sample = {depth, line ? color : ColorPixel{}};
            } else if (source.wireframe && line &&
                       std::abs(depth - sample.depth) <= epsilon) {
              sample.color = {triangle.color[0], triangle.color[1],
                              triangle.color[2], 1};
            }
          }
      }
    }
  }
  if (scene.sharedDepth || scene.sampleShader) {
    std::stable_sort(fragments.begin(), fragments.end(),
                     [](const Fragment &a, const Fragment &b) {
                       return a.sample < b.sample ||
                              (a.sample == b.sample && a.depth > b.depth);
                     });
    std::size_t i = 0;
    while (i < fragments.size()) {
      if (canceled && *canceled) return {};
      const auto sample = fragments[i].sample;
      double nearest    = samples[sample].depth;
      double previous   = std::numeric_limits<double>::infinity();
      ColorPixel linear;
      while (i < fragments.size() && fragments[i].sample == sample) {
        const auto &f = fragments[i++];
        // The nearest opaque surface blocks every transparent hit behind it,
        // irrespective of the order triangles reached the rasterizer.
        if (f.depth <=
            samples[sample].depth + 1e-10 * std::max(1.0, std::abs(f.depth)))
          continue;
        // Shared tessellation edges and near-clipped diagonals must not apply
        // the same surface opacity twice at coincident sample positions.
        if (std::abs(f.depth - previous) <=
            1e-10 * std::max(1.0, std::abs(f.depth)))
          continue;
        nearest               = std::max(nearest, f.depth);
        previous              = f.depth;
        const float remaining = 1 - linear.alpha;
        const auto &p         = f.color;
        linear.r += srgbToLinear(p.r / p.alpha) * p.alpha * remaining;
        linear.g += srgbToLinear(p.g / p.alpha) * p.alpha * remaining;
        linear.b += srgbToLinear(p.b / p.alpha) * p.alpha * remaining;
        linear.alpha += p.alpha * remaining;
      }
      if (tile.depthPass) samples[sample].depth = nearest;
      const auto &opaque = samples[sample].color;
      if (opaque.alpha > 0) {
        const float remaining = 1 - linear.alpha;
        linear.r +=
            srgbToLinear(opaque.r / opaque.alpha) * opaque.alpha * remaining;
        linear.g +=
            srgbToLinear(opaque.g / opaque.alpha) * opaque.alpha * remaining;
        linear.b +=
            srgbToLinear(opaque.b / opaque.alpha) * opaque.alpha * remaining;
        linear.alpha += opaque.alpha * remaining;
      }
      if (linear.alpha > 0)
        samples[sample].color = {
            linearToSrgbExtended(linear.r / linear.alpha) * linear.alpha,
            linearToSrgbExtended(linear.g / linear.alpha) * linear.alpha,
            linearToSrgbExtended(linear.b / linear.alpha) * linear.alpha,
            linear.alpha};
    }
  }
  if (tile.depthPass) {
    // Map the nearest visible projected depth per subsample. Keep raw
    // data out of the lighting, display transfer and contour paths.
    for (std::size_t i = 0; i < count; ++i) {
      float value = 0, alpha = 0;
      for (int s = 0; s < 4; ++s) {
        const auto &hit = samples[i * 4 + s];
        if (!std::isfinite(hit.depth) || hit.color.alpha <= 0) continue;
        const float weight = 0.25f * hit.color.alpha;
        alpha += weight;
        value +=
            weight * float(std::clamp((hit.depth - tile.depthBlack) /
                                          (tile.depthWhite - tile.depthBlack),
                                      0.0, 1.0));
      }
      output[i] = {value, value, value, alpha};
    }
    return output;
  }
  std::vector<float> coverage;
  ColorPixel stroke;
  if (toon) {
    coverage.resize(count * 4);
    if (!drawContours(scene, *toon, contourHits, tile, canceled, coverage))
      return {};
    const auto &color = toon->style.color;
    stroke            = outputPixel({color[0] * color[3], color[1] * color[3],
                                     color[2] * color[3], color[3]},
                                    linearSampling);
  }
  for (std::size_t i = 0; i < count; ++i)
    for (int s = 0; s < 4; ++s) {
      const auto site = i * 4 + s;
      auto c          = outputPixel(samples[site].color, linearSampling);
      if (toon) {
        const float ink = coverage[site], remaining = 1 - ink * stroke.alpha;
        c = {ink * stroke.r + c.r * remaining, ink * stroke.g + c.g * remaining,
             ink * stroke.b + c.b * remaining,
             ink * stroke.alpha + c.alpha * remaining};
      }
      output[i].r += c.r * 0.25f;
      output[i].g += c.g * 0.25f;
      output[i].b += c.b * 0.25f;
      output[i].alpha += c.alpha * 0.25f;
    }
  if (linearSampling)
    for (auto &p : output) p = displayPixel(p);
  applyColorScale(scene, output);
  return output;
}
}  // namespace

std::vector<ColorPixel> renderTile(const RenderScene &scene,
                                   const RenderTile &tile,
                                   const int *canceled) {
  if (scene.surface) {
    require(tile.width >= 0 && tile.height >= 0, "Invalid GLB tile dimensions.");
    for (double v : tile.affine) require(std::isfinite(v), "Invalid GLB image affine.");
    require(std::isfinite(tile.x) && std::isfinite(tile.y), "Invalid GLB tile origin.");
    return renderSurfaceTile(scene, tile, canceled);
  }
  return renderLayeredTile(scene, tile, canceled, 0);
}

RenderScene projectImagePlane3D(const std::array<double, 4> &box,
                                const std::array<double, 16> &camera,
                                const std::array<double, 16> &film) {
  for (double v : box)
    require(std::isfinite(v), "Non-finite drawing plane bounds");
  for (double v : camera)
    require(std::isfinite(v), "Non-finite drawing plane transform");
  for (double v : film)
    require(std::isfinite(v), "Non-finite drawing camera transform");
  RenderScene scene;
  scene.texturePerspective = true;
  if (box[2] <= box[0] || box[3] <= box[1]) return scene;
  struct Vertex {
    std::array<double, 3> p;
    std::array<double, 2> uv;
  };
  const std::array<std::array<double, 2>, 4> positions{{{{box[0], box[1]}},
                                                        {{box[2], box[1]}},
                                                        {{box[2], box[3]}},
                                                        {{box[0], box[3]}}}};
  const std::array<std::array<double, 2>, 4> uvs{
      {{{0, 0}}, {{1, 0}}, {{1, 1}}, {{0, 1}}}};
  std::vector<Vertex> polygon;
  for (int i = 0; i < 4; ++i) {
    Vertex v;
    v.uv = uvs[i];
    for (int k = 0; k < 3; ++k)
      v.p[k] = camera[4 * k] * positions[i][0] +
               camera[4 * k + 1] * positions[i][1] + camera[4 * k + 3];
    polygon.push_back(v);
  }
  std::vector<Vertex> clipped;
  for (std::size_t i = 0; i < polygon.size(); ++i) {
    const auto &a = polygon[i], &b = polygon[(i + 1) % polygon.size()];
    const bool insideA = a.p[2] <= -1, insideB = b.p[2] <= -1;
    if (insideA) clipped.push_back(a);
    if (insideA != insideB) {
      const double t = (-1 - a.p[2]) / (b.p[2] - a.p[2]);
      Vertex v;
      for (int k = 0; k < 3; ++k) v.p[k] = a.p[k] + t * (b.p[k] - a.p[k]);
      for (int k = 0; k < 2; ++k) v.uv[k] = a.uv[k] + t * (b.uv[k] - a.uv[k]);
      clipped.push_back(v);
    }
  }
  for (std::size_t i = 1; i + 1 < clipped.size(); ++i) {
    const Vertex vertices[]{clipped[0], clipped[i], clipped[i + 1]};
    RenderTriangle triangle;
    triangle.textured = true;
    triangle.color    = {{1, 1, 1}};
    triangle.edges    = {{true, true, true}};
    for (int j = 0; j < 3; ++j) {
      const auto &v      = vertices[j];
      const double depth = 1000 / -v.p[2], x = v.p[0] * depth,
                   y  = v.p[1] * depth;
      const double px = film[0] * x + film[1] * y + film[3],
                   py = film[4] * x + film[5] * y + film[7];
      require(std::isfinite(px) && std::isfinite(py) && std::abs(px) < 1e12 &&
                  std::abs(py) < 1e12,
              "Drawing plane projection overflows");
      triangle.vertices[j] = {px, py, depth};
      triangle.uv[j]       = v.uv;
      if (scene.triangles.empty() && j == 0) scene.bounds = {{px, py, px, py}};
      scene.bounds[0] = std::min(scene.bounds[0], px);
      scene.bounds[1] = std::min(scene.bounds[1], py);
      scene.bounds[2] = std::max(scene.bounds[2], px);
      scene.bounds[3] = std::max(scene.bounds[3], py);
    }
    scene.triangles.push_back(triangle);
  }
  return scene;
}

RenderScene prepareImagePlane(
    int width, int height,
    std::shared_ptr<const std::vector<ColorPixel>> pixels,
    const std::vector<ModelTransform> &transforms,
    std::shared_ptr<const SurfaceRequest> surface, const int *canceled) {
  require(width > 0 && height > 0 && width <= 8192 && height <= 8192 &&
              (!pixels || pixels->size() == std::size_t(width) * height),
          "Invalid image plane texture dimensions.");
  for (const auto &t : transforms) {
    for (double v : t.position) require(std::isfinite(v), "Invalid image plane position.");
    for (double v : t.rotation) require(std::isfinite(v), "Invalid image plane rotation.");
    for (double v : t.scale)
      require(std::isfinite(v) && v > 0, "Invalid image plane scale.");
  }
  validateSurface(surface);
  if (canceled && *canceled) return {};
  if (surface) {
    // Reuse the same preprojection displacement/clipping path. The geometry
    // query supplies no raster and never invokes the per-sample shade callback.
    Asset asset;
    Primitive primitive;
    primitive.vertexCount = 4;
    primitive.triangleCount = 2;
    const float x = float(width / 200.0), y = float(height / 200.0);
    primitive.attributes.push_back({"POSITION", 3, {-x, -y, 0, x, -y, 0, x, y, 0, -x, y, 0}});
    primitive.attributes.push_back({"TEXCOORD_0", 2, {0, 0, 1, 0, 1, 1, 0, 1}});
    primitive.indices = {0, 1, 2, 0, 2, 3};
    asset.meshes.push_back({"", {std::move(primitive)}, {}});
    Node node;
    node.mesh = 0;
    node.local[0] = node.local[5] = node.local[10] = node.local[15] = 1;
    node.world = node.local;
    asset.nodes.push_back(std::move(node));
    asset.scenes.push_back({"", {0}, {}});
    asset.defaultScene = 0;
    RenderOptions options;
    options.materialColors = true;
    options.transforms = transforms;
    options.surface = std::move(surface);
    auto result = prepareRender(asset, options, canceled);
    result.textureWidth = width;
    result.textureHeight = height;
    result.texture = std::move(pixels);
    for (auto &triangle : result.triangles) triangle.textured = true;
    return result;
  }
  RenderScene scene;
  scene.depthSpace = {1, 0, 10, 10};
  for (const auto &t : transforms)
    if (t.camera) {
      scene.depthSpace.insert(scene.depthSpace.end(), t.position.begin(),
                              t.position.end());
      scene.depthSpace.insert(scene.depthSpace.end(), t.rotation.begin(),
                              t.rotation.end());
      scene.depthSpace.insert(scene.depthSpace.end(), t.scale.begin(),
                              t.scale.end());
    }
  scene.viewerUnitsPerWorldUnit = 100;
  scene.unprojectPoint          = [transforms](const ProjectedVertex &v) {
    Vec p{v.x / 100, v.y / 100, v.depth};
    for (auto i = transforms.rbegin(); i != transforms.rend(); ++i)
      if (i->camera) p = transform(p, *i);
    p.z += 10;
    return std::array<double, 3>{{p.x, p.y, p.z}};
  };
  scene.textureWidth  = width;
  scene.textureHeight = height;
  scene.texture = std::move(pixels);
  std::array<Vec, 4> corners{{{-width / 200.0, -height / 200.0, 0},
                              {width / 200.0, -height / 200.0, 0},
                              {width / 200.0, height / 200.0, 0},
                              {-width / 200.0, height / 200.0, 0}}};
  std::array<ProjectedVertex, 4> projected;
  for (int i = 0; i < 4; ++i) {
    Vec p = corners[i];
    for (const auto &t : transforms)
      if (!t.camera) p = transform(p, t);
    p.z -= 10.0;
    for (const auto &t : transforms)
      if (t.camera) p = inverseTransform(p, t);
    // Keep geometry behind or crossing the camera out of the rasterizer.
    if (p.z >= -0.1) return scene;
    projected[i] = {p.x * 100.0, p.y * 100.0, p.z};
  }
  const std::array<std::array<double, 2>, 4> uv{{{{0, 0}}, {{1, 0}},
                                                  {{1, 1}}, {{0, 1}}}};
  for (const auto indices : {std::array<int, 3>{{0, 1, 2}},
                              std::array<int, 3>{{0, 2, 3}}}) {
    RenderTriangle triangle;
    triangle.vertices = {{projected[indices[0]], projected[indices[1]],
                          projected[indices[2]]}};
    triangle.edges = {{true, true, true}};
    triangle.color = {{1, 1, 1}};
    triangle.uv = {{uv[indices[0]], uv[indices[1]], uv[indices[2]]}};
    triangle.textured = true;
    scene.triangles.push_back(triangle);
  }
  scene.bounds = {{projected[0].x, projected[0].y,
                   projected[0].x, projected[0].y}};
  for (const auto &v : projected) {
    scene.bounds[0] = std::min(scene.bounds[0], v.x);
    scene.bounds[1] = std::min(scene.bounds[1], v.y);
    scene.bounds[2] = std::max(scene.bounds[2], v.x);
    scene.bounds[3] = std::max(scene.bounds[3], v.y);
  }
  return scene;
}

RenderScene projectImagePlane(
    int width, int height,
    const std::vector<ModelTransform> &transforms,
    std::shared_ptr<const SurfaceRequest> surface, const int *canceled) {
  return prepareImagePlane(width, height, {}, transforms, std::move(surface), canceled);
}
}  // namespace otglb
