#include "glbrenderer.h"
#include "glbfixture.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>

using namespace otglb;
namespace {
void check(bool value, const char *message) {
  if (!value) throw std::runtime_error(message);
}
void near(double a, double b) { check(std::abs(a - b) < 1e-5, "Numeric mismatch"); }
Matrix identity() {
  Matrix m{};
  m[0] = m[5] = m[10] = m[15] = 1;
  return m;
}
Asset triangle() {
  Asset a;
  Primitive p;
  p.vertexCount = 3; p.triangleCount = 1;
  p.attributes.push_back({"POSITION", 3, {-1, -1, 0, 1, -1, 0, 0, 1, 0}});
  a.meshes.push_back({"triangle", {p}, {}});
  Node n; n.mesh = 0;
  n.world = n.local = identity();
  a.nodes.push_back(n);
  a.scenes.push_back({"scene", {0}, {}}); a.defaultScene = 0;
  return a;
}
Animation movement(int node, float distance = 2.0f) {
  Animation animation;
  AnimationSampler sampler;
  sampler.times = {0, 1};
  sampler.values = {0, 0, 0, distance, 0, 0};
  sampler.outputComponents = 3;
  animation.samplers.push_back(sampler);
  AnimationChannel channel;
  channel.sampler = 0; channel.node = node;
  channel.path = AnimationPath::Translation; channel.components = 3;
  animation.channels.push_back(channel);
  animation.lastKeyTime = 1;
  return animation;
}
RenderTile tile(int size = 80) {
  RenderTile t; t.width = t.height = size;
  t.affine = {{0.2, 0, double(size) / 2, 0, 0.2, double(size) / 2}};
  return t;
}
double coverage(const std::vector<ColorPixel> &pixels) {
  double sum = 0;
  for (const auto &p : pixels) {
    check(std::isfinite(p.r) && p.r >= 0 && p.r <= p.alpha &&
              p.alpha <= 1, "Invalid premultiplied output");
    sum += p.alpha;
  }
  return sum;
}
void equal(const std::vector<ColorPixel> &a, const std::vector<ColorPixel> &b) {
  check(a.size() == b.size(), "Image size differs");
  for (std::size_t i = 0; i < a.size(); ++i) {
    near(a[i].r, b[i].r); near(a[i].g, b[i].g); near(a[i].b, b[i].b); near(a[i].alpha, b[i].alpha);
  }
}
template <class F> void rejects(F f) {
  bool rejected = false;
  try { f(); } catch (const std::runtime_error &) { rejected = true; }
  check(rejected, "Expected an explicit failure");
}
}  // namespace

int main() {
  int passed = 0;
  auto run = [&](const char *name, auto test) {
    test(); ++passed; std::cout << "PASS " << name << '\n';
  };
  run("shared depth merges 49 models without source-order stacking or geometry "
      "copies",
      [] {
        auto model = std::make_shared<RenderScene>(
            prepareRender(triangle(), RenderOptions{}));
        RenderScene group;
        group.sharedDepth = true;
        std::vector<std::shared_ptr<RenderScene>> owners;
        for (int i = 0; i < 49; ++i) {
          auto source                = std::make_shared<RenderScene>(*model);
          source->sampleShader       = {};
          source->triangles[0].color = {{float(i) / 48, 0, 1 - float(i) / 48}};
          for (auto &v : source->triangles[0].vertices) v.depth = i;
          owners.push_back(source);
          group.layers.push_back({source});
        }
        const auto views = depthSources(group);
        check(views.size() == 49 && views[0].scene == owners[0].get(),
              "shared immutable sources lost");
        auto pixels       = renderTile(group, tile());
        const auto center = pixels[40 * 80 + 40];
        near(center.r, 1);
        near(center.b, 0);
        std::reverse(group.layers.begin(), group.layers.end());
        equal(pixels, renderTile(group, tile()));
        group.sharedDepth  = false;
        const auto layered = renderTile(group, tile());
        check(layered[40 * 80 + 40].b > 0.9,
              "legacy layer composition changed");
        int canceled      = 1;
        group.sharedDepth = true;
        check(renderTile(group, tile(), &canceled).empty(),
              "merge cancellation ignored");
      });
  run("shared depth resolves intersecting geometry and nested placement", [] {
    auto red = std::make_shared<RenderScene>(
        prepareRender(triangle(), RenderOptions{}));
    auto blue                           = std::make_shared<RenderScene>(*red);
    red->triangles[0].color             = {{1, 0, 0}};
    blue->triangles[0].color            = {{0, 0, 1}};
    red->triangles[0].vertices[0].depth = -2;
    red->triangles[0].vertices[1].depth = 2;
    red->triangles[0].vertices[2].depth = 0;
    for (auto &v : blue->triangles[0].vertices) v.depth = 0;
    RenderScene reference = *red;
    reference.triangles.push_back(blue->triangles[0]);
    auto nested = std::make_shared<RenderScene>();
    nested->layers.push_back({blue, {{1, 0, 13, 0, 1, -7}}});
    RenderScene group;
    group.sharedDepth = true;
    group.layers.push_back({red});
    group.layers.push_back({nested, {{1, 0, -13, 0, 1, 7}}});
    equal(renderTile(reference, tile()), renderTile(group, tile()));
    auto clone           = group;
    auto mismatch        = std::make_shared<RenderScene>(*blue);
    mismatch->depthSpace = {99};
    clone.layers.push_back({mismatch});
    rejects([&] { renderTile(clone, tile()); });
  });
  run("shared depth retains source material alpha, filters and downstream "
      "contours",
      [] {
        auto nearModel = std::make_shared<RenderScene>(
            prepareRender(triangle(), RenderOptions{}));
        auto farModel = std::make_shared<RenderScene>(*nearModel);
        for (auto &v : nearModel->triangles[0].vertices) v.depth = 2;
        for (auto &v : farModel->triangles[0].vertices) v.depth = 1;
        nearModel->sampleShader = [](std::size_t,
                                     const std::array<double, 3> &) {
          return ColorPixel{0.5, 0, 0, 0.5};
        };
        farModel->triangles[0].color = {{0, 0, 1}};
        RenderScene group;
        group.sharedDepth = true;
        group.layers      = {{nearModel}, {farModel}};
        const auto pixels = renderTile(group, tile());
        const auto center = pixels[40 * 80 + 40];
        near(center.alpha, 1);
        near(center.r, linearToSrgb(0.5));
        near(center.b, linearToSrgb(0.5));
        nearModel->colorScale[3] = 0;
        const auto hidden        = renderTile(group, tile());
        near(hidden[40 * 80 + 40].b, 1);
        near(hidden[40 * 80 + 40].r, 0);
        nearModel->colorScale[3]            = 1;
        nearModel->triangles[0].toonSurface = true;
        farModel->triangles[0].toonSurface  = true;
        group.toonLine                      = ToonLineStyle{};
        check(coverage(renderTile(group, tile())) > 0,
              "shared contour lost its source triangle");
      });
  run("shared depth retains separate source textures and cutouts", [] {
    auto red =
        std::make_shared<std::vector<ColorPixel>>(4, ColorPixel{1, 0, 0, 1});
    (*red)[1] = {};
    auto blue =
        std::make_shared<std::vector<ColorPixel>>(4, ColorPixel{0, 0, 1, 1});
    ModelTransform front;
    front.position[2] = 1;
    auto nearPlane =
        std::make_shared<RenderScene>(prepareImagePlane(2, 2, red, {front}));
    auto farPlane =
        std::make_shared<RenderScene>(prepareImagePlane(2, 2, blue, {}));
    RenderScene group;
    group.sharedDepth = true;
    group.layers      = {{nearPlane}, {farPlane}};
    RenderTile request;
    request.width = request.height = 2;
    request.x = request.y = -1;
    const auto pixels     = renderTile(group, request);
    near(pixels[0].r, 1);
    near(pixels[0].b, 0);
    near(pixels[1].b, 1);
    near(pixels[1].r, 0);
  });
  run("image plane preserves cutout alpha through 3D rotation", [] {
    auto pixels = std::make_shared<std::vector<ColorPixel>>(4);
    (*pixels)[0] = {1, 0, 0, 1};
    (*pixels)[1] = {0, 0, 0, 0};
    (*pixels)[2] = {0, 0, 0, 0};
    (*pixels)[3] = {0, 0, 1, 1};
    ModelTransform rotation;
    rotation.rotation = {{0, 45, 0}};
    const auto plane = prepareImagePlane(2, 2, pixels, {rotation});
    check(plane.triangles.size() == 2, "Plane geometry is missing");
    RenderTile request;
    request.width = request.height = 8;
    request.x = request.y = -4;
    const auto output = renderTile(plane, request);
    check(coverage(output) > 0, "Plane is invisible after rotation");
    // The same plane with every texel opaque: the two transparent texels must
    // remove about half of its coverage (a fixed bound could not fail, as the
    // rotated plane covers less than 3 pixels)
    auto opaquePixels =
        std::make_shared<std::vector<ColorPixel>>(4, ColorPixel{0, 0, 1, 1});
    const auto opaque =
        renderTile(prepareImagePlane(2, 2, opaquePixels, {rotation}), request);
    check(coverage(output) < 0.75 * coverage(opaque),
          "Transparent pixels became opaque");
    for (const auto &p : output)
      check(p.g == 0, "Unexpected color from a transparent texel");
  });
  try {
    run("GLB load to visible antialiased grayscale pixels", [] {
      const auto path = std::filesystem::temp_directory_path() /
          ("otglb-render-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".glb");
      struct Cleanup { std::filesystem::path p; ~Cleanup() { std::error_code e; std::filesystem::remove(p, e); } } cleanup{path};
      const auto bytes = triangleGlb();
      { std::ofstream f(path, std::ios::binary); f.write(reinterpret_cast<const char *>(bytes.data()), bytes.size()); }
      const auto loaded = load(path); check(bool(loaded), "Fixture failed to load");
      const auto scene = prepareRender(*loaded.asset, {});
      check(scene.triangles.size() == 1, "Triangle count changed");
      near(scene.bounds[0], -100); near(scene.bounds[3], 100);
      const auto image = renderTile(scene, tile());
      near(coverage(image), 800);
      near(image[40 * 80 + 40].r, .75); near(image[0].alpha, 0);
      check(std::any_of(image.begin(), image.end(), [](ColorPixel p) { return p.alpha > 0 && p.alpha < 1; }), "No edge antialiasing");
      std::ifstream f(path, std::ios::binary);
      const std::vector<unsigned char> after((std::istreambuf_iterator<char>(f)), {});
      check(bytes == after, "Source model changed");
    });
    run("orthographic, perspective and instance transforms", [] {
      auto a = triangle(); RenderOptions o;
      o.position = {{2, 3, 0}}; o.scale = 2; o.rotation[2] = 90;
      auto s = prepareRender(a, o);
      near(s.bounds[0], 0); near(s.bounds[2], 400); near(s.bounds[1], 100); near(s.bounds[3], 500);
      o = {}; o.perspective = true; o.fieldOfView = 90;
      s = prepareRender(a, o); near(s.bounds[0], -50);
      o.cameraDistance = 20; s = prepareRender(a, o); near(s.bounds[0], -25);
      o = {}; o.rotation[0] = 60;
      s = prepareRender(a, o); near(s.bounds[1], -50); near(s.bounds[3], 50);
      o = {}; o.rotation[1] = 60;
      s = prepareRender(a, o); near(s.bounds[0], -50); near(s.bounds[2], 50);
    });
    run("ordered downstream nonuniform model transforms", [] {
      auto a = triangle();
      RenderOptions o;
      ModelTransform first;
      first.position[0] = 1;
      ModelTransform second;
      second.scale = {{2, .5, 1}};
      o.transforms = {first, second};
      auto s       = prepareRender(a, o);
      near(s.bounds[0], 0);
      near(s.bounds[2], 400);
      near(s.bounds[1], -50);
      near(s.bounds[3], 50);
      auto reversed = o;
      std::reverse(reversed.transforms.begin(), reversed.transforms.end());
      s = prepareRender(a, reversed);
      near(s.bounds[0], -100);
      near(s.bounds[2], 300);
      check(!(o == reversed), "Transform order missing from cache identity");
      reversed.transforms[0].scale[0] = 0;
      rejects([&] { prepareRender(a, reversed); });
    });
    run("near and far clipping including camera crossings", [] {
      auto a = triangle(); RenderOptions o;
      o.nearClip = 11; check(prepareRender(a, o).triangles.empty(), "Near clip ignored");
      o = {}; o.farClip = 9; check(prepareRender(a, o).triangles.empty(), "Far clip ignored");
      o = {}; o.perspective = true; o.cameraDistance = 1; o.nearClip = .5;
      a.meshes[0].primitives[0].attributes[0].values[2] = 2;
      const auto s = prepareRender(a, o);
      check(s.triangles.size() == 2, "Crossing triangle was not clipped to a quad");
      for (auto &t : s.triangles) for (auto &v : t.vertices)
        check(v.depth <= 2.000001 && v.depth > 0, "Invalid clipped depth");
      check(coverage(renderTile(s, tile())) > 0, "Clipped geometry disappeared");
    });
    run("depth ordering independent of draw order and headlight", [] {
      auto a = triangle(); auto s = prepareRender(a, {});
      auto front = s.triangles[0]; front.color = {{.3f, .3f, .3f}};
      for (auto &v : front.vertices) v.depth = -5;
      s.triangles.push_back(front); const auto first = renderTile(s, tile());
      std::reverse(s.triangles.begin(), s.triangles.end());
      equal(first, renderTile(s, tile())); near(first[40 * 80 + 40].r, .3);
      auto depthTile      = tile();
      depthTile.depthPass = true;
      near(renderTile(s, depthTile)[40 * 80 + 40].r, .5);
      depthTile.depthWhite = depthTile.depthBlack;
      rejects([&] { renderTile(s, depthTile); });
      RenderOptions o; o.headlight = true;
      near(prepareRender(a, o).triangles[0].color[0], .8);
      o.rotation[0] = 60; near(prepareRender(a, o).triangles[0].color[0], .5);
    });
    run("material fragments composite in depth order and linear light", [] {
      auto scene  = prepareRender(triangle(), {});
      auto front  = scene.triangles.front();
      front.color = {{1, 0, 0}};
      for (auto &v : front.vertices) v.depth += 1;
      scene.triangles[0].color = {{0, 0, 1}};
      scene.triangles.push_back(front);
      const auto shade = [](RenderScene &s) {
        const auto triangles = s.triangles;
        s.sampleShader       = [triangles](std::size_t i,
                                     const std::array<double, 3> &) {
          const auto &c     = triangles[i].color;
          const float alpha = c[0] > 0 ? .5f : 1.f;
          return ColorPixel{c[0] * alpha, c[1] * alpha, c[2] * alpha, alpha};
        };
      };
      shade(scene);
      const auto full = renderTile(scene, tile());
      const auto p    = full[40 * 80 + 40];
      near(p.r, linearToSrgb(.5f));
      near(p.b, linearToSrgb(.5f));
      near(p.alpha, 1);
      std::reverse(scene.triangles.begin(), scene.triangles.end());
      shade(scene);
      equal(full, renderTile(scene, tile()));
      auto cover  = scene.triangles.front();
      cover.color = {{0, 1, 0}};
      for (auto &v : cover.vertices) v.depth += 10;
      scene.triangles.push_back(cover);
      shade(scene);
      const auto hidden = renderTile(scene, tile())[40 * 80 + 40];
      near(hidden.g, 1);
      near(hidden.r, 0);
      near(hidden.b, 0);
      near(hidden.alpha, 1);
      scene.triangles.pop_back();
      shade(scene);
      // Coincident tessellation edges must not double the surface's opacity.
      scene.triangles.resize(1);
      scene.triangles.push_back(scene.triangles[0]);
      shade(scene);
      near(renderTile(scene, tile())[40 * 80 + 40].alpha, .5);
      auto left = tile(), right = tile();
      left.width       = 37;
      right.width      = 43;
      right.x          = 37;
      const auto image = renderTile(scene, tile()), l = renderTile(scene, left),
                 r = renderTile(scene, right);
      for (int y = 0; y < 80; ++y)
        for (int x = 0; x < 80; ++x) {
          const auto q = x < 37 ? l[y * 37 + x] : r[y * 43 + x - 37];
          near(q.r, image[y * 80 + x].r);
          near(q.alpha, image[y * 80 + x].alpha);
        }
      int canceled = 1;
      check(renderTile(scene, tile(), &canceled).empty(),
            "material cancellation ignored");
    });
    run("opaque material overdraw does not exhaust transparency budget", [] {
      RenderScene scene;
      RenderTriangle t;
      t.vertices = {{{-1, -1, 0}, {2048, -1, 0}, {-1, 256, 0}}};
      t.edges    = {{true, true, true}};
      t.color    = {{.2f, .3f, .4f}};
      for (int i = 0; i < 12; ++i) {
        for (auto &v : t.vertices) v.depth = i;
        scene.triangles.push_back(t);
      }
      scene.sampleShader = [](std::size_t, const std::array<double, 3> &) {
        return ColorPixel{.2f, .3f, .4f, 1};
      };
      RenderTile request;
      request.width    = 1024;
      request.height   = 128;
      const auto image = renderTile(scene, request);
      near(image[32 * 1024 + 32].alpha, 1);
      near(image[32 * 1024 + 32].r, .2);
    });
    run("wireframe keeps interiors transparent and hides occluded edges", [] {
      auto s = prepareRender(triangle(), {}); const auto solid = renderTile(s, tile());
      s.wireframe = true; const auto wire = renderTile(s, tile());
      check(coverage(wire) > 0 && coverage(wire) < coverage(solid) / 4, "Wireframe filled faces");
      near(wire[40 * 80 + 40].alpha, 0);
      auto back = s.triangles[0];
      for (auto &v : back.vertices) { v.x *= .3; v.y *= .3; v.depth -= 2; }
      s.triangles.push_back(back); equal(wire, renderTile(s, tile()));
    });
    run("3D source layers preserve order, opacity, affine and nesting", [] {
      auto back  = std::make_shared<RenderScene>(prepareRender(triangle(), {}));
      auto front = std::make_shared<RenderScene>(*back);
      back->triangles[0].color  = {{0, 0, 1}};
      front->triangles[0].color = {{1, 0, 0}};
      front->colorScale[3]      = .5;
      // Separate sources can have different projection depth conventions.
      for (auto &v : front->triangles[0].vertices) v.depth = -10000;
      RenderScene group;
      group.layers     = {{back}, {front}};
      const auto image = renderTile(group, tile());
      const auto p     = image[40 * 80 + 40];
      near(p.r, .5);
      near(p.b, .5);
      near(p.alpha, 1);
      RenderScene nested;
      nested.layers = {{std::make_shared<RenderScene>(group)}};
      equal(image, renderTile(nested, tile()));
      group.layers[1].affine[2] = 10000;
      near(renderTile(group, tile())[40 * 80 + 40].r, 0);
      group.layers[1].affine[2] = 0;
      front->wireframe          = true;
      near(renderTile(group, tile())[40 * 80 + 40].b, 1);
      auto texture = std::make_shared<const std::vector<ColorPixel>>(
          80 * 80, ColorPixel{0, .5f, 0, .5f});
      auto plane =
          std::make_shared<RenderScene>(prepareImagePlane(80, 80, texture, {}));
      group.layers[1].scene = plane;
      const auto textured   = renderTile(group, tile())[40 * 80 + 40];
      near(textured.g, .5);
      near(textured.b, .5);
      near(textured.alpha, 1);
      int canceled = 1;
      check(renderTile(group, tile(), &canceled).empty(),
            "group cancellation ignored");
    });
    run("tile seams, affine rotation/shear/reflection and concurrent tiles", [] {
      auto s = prepareRender(triangle(), {}); auto t = tile();
      t.affine = {{-.19, .04, 40.125, .07, .22, 39.75}};
      const auto full = renderTile(s, t);
      auto left = t, right = t; left.width = 37; right.width = 43; right.x = 37;
      std::vector<ColorPixel> l, r;
      std::thread worker([&] { l = renderTile(s, left); }); r = renderTile(s, right); worker.join();
      for (int y = 0; y < 80; ++y) for (int x = 0; x < 80; ++x) {
        const auto p = x < 37 ? l[y * 37 + x] : r[y * 43 + x - 37];
        near(p.r, full[y * 80 + x].r); near(p.alpha, full[y * 80 + x].alpha);
      }
    });
    run("default scene, shared instances and triangle topology", [] {
      auto a = triangle(); auto n = a.nodes[0]; n.world[12] = 4; a.nodes.push_back(n);
      a.scenes.push_back({"second", {1}, {}}); a.defaultScene = 1;
      auto s = prepareRender(a, {}); near(s.bounds[0], 300);
      a.defaultScene = NoIndex; s = prepareRender(a, {}); near(s.bounds[0], -100);
      check(!s.warnings.empty(), "Missing default scene was not reported");
      a.scenes[0].roots.push_back(1); check(prepareRender(a, {}).triangles.size() == 2, "Instance omitted");
      a = triangle(); auto &p = a.meshes[0].primitives[0];
      p.attributes[0].values = {-1,-1,0, 1,-1,0, -1,1,0, 1,1,0}; p.vertexCount = 4; p.mode = 5;
      check(prepareRender(a, {}).triangles.size() == 2, "Strip omitted");
      p.mode = 6; p.indices = {0, 1, 3, 2};
      check(prepareRender(a, {}).triangles.size() == 2, "Indexed fan omitted");
      p.mode = 1; s = prepareRender(a, {});
      check(s.triangles.empty() && !s.warnings.empty(), "Unsupported topology not reported");
    });
    run("material RGB, linear factors, overrides and grayscale compatibility", [] {
      auto a = triangle();
      a.materials.resize(2);
      a.materials[0].baseColor = {{1, 0, 0, .2f}};
      a.materials[1].baseColor = {{0, .21404114f, 0, 1}};
      a.meshes[0].primitives[0].material = 0;
      RenderOptions o; o.materialColors = true;
      auto image = renderTile(prepareRender(a, o), tile());
      const int center = 40 * 80 + 40;
      near(image[center].r, 1); near(image[center].g, 0);
      near(image[center].b, 0); near(image[center].alpha, 1);
      a.meshes[0].primitives[0].material = 1;
      image = renderTile(prepareRender(a, o), tile());
      near(image[center].r, 0); near(image[center].g, .5);
      for (const auto &p : image) {
        near(p.r, 0); near(p.b, 0); near(p.g, .5 * p.alpha);
      }
      o.colors = {{{1, 0, 0}}, {{.25f, .5f, 1}}, {{1, 1, 1}}};
      image = renderTile(prepareRender(a, o), tile());
      near(image[center].r, .25); near(image[center].g, .5); near(image[center].b, 1);
      auto other = o; other.colors[1][0] = .3f;
      check(!(o == other), "Color override missing from cache identity");
      o.headlight = true;
      image = renderTile(prepareRender(a, o), tile());
      near(image[center].g, linearToSrgb(srgbToLinear(.5f) * .8f));
      o.materialColors = false;
      RenderOptions gray; gray.headlight = true;
      equal(renderTile(prepareRender(a, o), tile()),
            renderTile(prepareRender(a, gray), tile()));
      o = {}; o.materialColors = true;
      a.meshes[0].primitives[0].material = NoIndex;
      image = renderTile(prepareRender(a, o), tile());
      near(image[center].r, 1); near(image[center].g, 1); near(image[center].b, 1);
      o.colors.resize(1); rejects([&] { prepareRender(a, o); });
    });
    run("rigid embedded node animation changes projected geometry", [] {
      auto a = triangle();
      a.animations.push_back(movement(0)); a.animationCount = 1;
      RenderOptions staticOptions;
      near(prepareRender(a, staticOptions).bounds[0], -100);
      RenderOptions animated; animated.animation = 0; animated.sourceSeconds = .5;
      auto s = prepareRender(a, animated);
      near(s.bounds[0], 0); near(s.bounds[2], 200);
      auto later = animated; later.sourceSeconds = .75;
      check(!(animated == later), "Animation time missing from render cache identity");
    });
    run("skeletal animation deforms all retained influence sets", [] {
      auto a = triangle();
      auto &primitive = a.meshes[0].primitives[0];
      primitive.attributes.push_back({"JOINTS_0", 4,
          {0,0,0,0, 0,0,0,0, 0,0,0,0}});
      primitive.attributes.push_back({"WEIGHTS_0", 4,
          {.75f,0,0,0, .75f,0,0,0, .75f,0,0,0}});
      primitive.attributes.push_back({"JOINTS_1", 4,
          {0,0,0,0, 0,0,0,0, 0,0,0,0}});
      primitive.attributes.push_back({"WEIGHTS_1", 4,
          {.25f,0,0,0, .25f,0,0,0, .25f,0,0,0}});
      a.nodes[0].hasSkin = true; a.nodes[0].skin = 0;
      Node joint; joint.local = joint.world = identity();
      a.nodes.push_back(joint); a.scenes[0].roots.push_back(1);
      Skin skin; skin.joints = {1}; skin.inverseBindMatrices = {identity()};
      a.skins.push_back(skin); a.skinCount = 1;
      a.animations.push_back(movement(1, 1)); a.animationCount = 1;
      RenderOptions animated; animated.animation = 0; animated.sourceSeconds = .5;
      auto s = prepareRender(a, animated);
      near(s.bounds[0], -50); near(s.bounds[2], 150);
      RenderOptions rest;
      near(prepareRender(a, rest).bounds[0], -100);
    });
    run("animation errors are explicit and static compatibility is unchanged", [] {
      auto a = triangle(); RenderOptions o;
      o.animation = 4; rejects([&] { prepareRender(a, o); });
      o.animation = 0; o.sourceSeconds = std::numeric_limits<double>::quiet_NaN();
      rejects([&] { prepareRender(a, o); });
      o = {}; auto staticScene = prepareRender(a, o);
      near(staticScene.bounds[0], -100); near(staticScene.bounds[2], 100);
    });
    run("invalid controls, tile budget, empty geometry and cancellation", [] {
      auto a = triangle(); RenderOptions o; o.farClip = o.nearClip;
      rejects([&] { prepareRender(a, o); }); o = {}; o.scale = std::numeric_limits<double>::quiet_NaN();
      rejects([&] { prepareRender(a, o); });
      auto s = prepareRender(a, {}); auto t = tile(); t.width = t.height = 100000;
      rejects([&] { renderTile(s, t); });
      int canceled = 1; check(prepareRender(a, {}, &canceled).triangles.empty(), "Prepare cancellation ignored");
      check(renderTile(s, tile(), &canceled).empty(), "Render cancellation ignored");
      a.scenes.clear(); check(prepareRender(a, {}).triangles.empty(), "Mesh-only asset invented instances");
    });
    run("camera target uses inverse pose and does not transform the model", [] {
      const auto a = triangle();
      ModelTransform camera;
      camera.camera   = true;
      camera.position = {{2, 0, 0}};
      RenderOptions o;
      o.transforms       = {camera};
      const auto shifted = prepareRender(a, o);
      near(shifted.bounds[0], -300);
      near(shifted.bounds[2], -100);
      RenderOptions geometry        = o;
      geometry.transforms[0].camera = false;
      check(!(o == geometry),
            "camera target omitted from render cache identity");
      near(prepareRender(a, geometry).bounds[0], 100);
      ModelTransform move;
      move.position = {{2, 0, 0}};
      o.transforms  = {move, camera};
      equal(renderTile(prepareRender(a, o), tile()),
            renderTile(prepareRender(a, {}), tile()));
      camera.position = {{0, 0, 0}};
      camera.rotation = {{0, 180, 0}};
      o.transforms    = {camera};
      check(prepareRender(a, o).triangles.empty(),
            "camera did not clip geometry behind it");
      camera.rotation = {{13, 21, 32}};
      camera.scale    = {{2, 3, 4}};
      o.transforms    = {camera};
      o.farClip       = 10000;
      auto scene      = prepareRender(a, o);
      check(!scene.triangles.empty(),
            "rotated camera lost all visible geometry");
      // Undo camera Z/Y/X rotation, then scale. Independent numeric oracle.
      double x = -1, y = -1, z = -10;
      const double rad = 3.14159265358979323846 / 180;
      auto rotate      = [&](double &u, double &v, double angle) {
        double first = u;
        u            = std::cos(angle) * u + std::sin(angle) * v;
        v            = -std::sin(angle) * first + std::cos(angle) * v;
      };
      rotate(x, y, 32 * rad);
      rotate(z, x, 21 * rad);
      rotate(y, z, 13 * rad);
      near(scene.triangles[0].vertices[0].x, x / 2 * 100);
      near(scene.triangles[0].vertices[0].y, y / 3 * 100);
      near(scene.triangles[0].vertices[0].depth, z / 4);
      camera.scale[1] = 0;
      o.transforms    = {camera};
      rejects([&] { prepareRender(a, o); });
    });
    run("camera target affects image plane view while preserving texture", [] {
      auto pixels =
          std::make_shared<std::vector<ColorPixel>>(4, ColorPixel{1, 0, 0, 1});
      ModelTransform camera;
      camera.camera      = true;
      camera.position[0] = 1;
      const auto plane   = prepareImagePlane(2, 2, pixels, {camera});
      check(plane.texture == pixels && plane.triangles.size() == 2,
            "camera discarded texture");
      near(plane.bounds[0], -101);
      near(plane.bounds[2], -99);
      camera.position[0] = 0;
      camera.rotation[1] = 180;
      check(prepareImagePlane(2, 2, pixels, {camera}).triangles.empty(),
            "plane behind camera survived");
    });
    run("spatial drawing texture follows depth rotation", [] {
      const std::array<double, 16> film{
          {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
      const double sine = std::sqrt(3.0) / 2;
      auto camera       = film;
      camera[0]         = .5;
      camera[2]         = sine;
      camera[8]         = -sine;
      camera[10]        = .5;
      camera[11]        = -1000;
      auto scene = projectImagePlane3D({{-100, -100, 100, 100}}, camera, film);
      check(scene.triangles.size() == 2 && scene.texturePerspective,
            "spatial plane missing");
      auto pixels = std::make_shared<std::vector<ColorPixel>>(200 * 200);
      for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 200; ++x)
          (*pixels)[y * 200 + x] = {x / 199.f, 0, 0, 1};
      scene.texture      = pixels;
      scene.textureWidth = scene.textureHeight = 200;
      RenderTile tile;
      tile.width = tile.height = 1;
      tile.x                   = 24;
      tile.y                   = 0;
      auto result              = renderTile(scene, tile);
      double expected          = 0;
      for (double x : {24.25, 24.75}) {
        const double source = 1000 * x / (500 - sine * x);
        expected += std::floor(source + 100) / 199 / 2;
      }
      near(result[0].r, expected);
      near(result[0].alpha, 1);
      // A Shared Depth group must retain each source's perspective sampling.
      // This exercises the renderer shared by drawing projection and 3D Merge.
      RenderScene group;
      group.sharedDepth = true;
      group.layers.push_back({std::make_shared<RenderScene>(scene)});
      equal(result, renderTile(group, tile));
      // Cropping/expanding artwork bounds does not recenter the input plane.
      const auto offset = projectImagePlane3D(
          {{10, 20, 30, 40}},
          {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, -1000, 0, 0, 0, 1}}, film);
      near(offset.bounds[0], 10);
      near(offset.bounds[1], 20);
      camera[11] = -25;
      const auto clipped =
          projectImagePlane3D({{-100, -100, 100, 100}}, camera, film);
      check(!clipped.empty(), "near-plane crossing disappeared");
      for (const auto &triangle : clipped.triangles)
        for (const auto &v : triangle.vertices)
          check(std::isfinite(v.x) && std::isfinite(v.y) && v.depth > 0 &&
                    v.depth <= 1000.00001,
                "bad clipped drawing vertex");
      camera[11] = 1000;
      check(projectImagePlane3D({{-100, -100, 100, 100}}, camera, film).empty(),
            "drawing behind camera survived");
    });
    std::cout << passed << " renderer groups passed\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "FAIL: " << e.what() << '\n'; return 1;
  }
}
