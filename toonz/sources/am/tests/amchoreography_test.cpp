#include "amchoreography.h"
#include "amfixture.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>

namespace {
void expect(bool value, const char *message) {
  if (!value) throw std::runtime_error(message);
}
template <typename F>
void rejects(F operation) {
  try {
    operation();
  } catch (const std::runtime_error &) {
    return;
  }
  throw std::runtime_error("expected rejection");
}
std::string source(const std::string &instances,
                   const std::string &objects = "") {
  return "<CHORFILE>\nProductVersion=19.5\n<OBJECTS>\n" + objects +
         "\n</OBJECTS><CHOREOGRAPHIES><CHOR>\n" + instances +
         "\n</CHOR></CHOREOGRAPHIES></CHORFILE>";
}
std::string channel(const std::string &axis, const std::string &keys) {
  return "<CHANNELDRIVER>\nMatchName=" + axis + "\n<SPLINE>\n" + keys +
         "\n</SPLINE></CHANNELDRIVER>";
}
std::string instance(const std::string &name, const std::string &reference,
                     const std::string &transform = "") {
  return "<MODELSHORTCUT>\nName=" + name + "\nCache=..|..|..|Objects|" +
         reference +
         "\n<ACTIONCONTAINER><CHORACTION><MODELBONEFOLDER>"
         "<EMPTYDRIVER>\nMatchName=Transform\n" +
         transform +
         "</EMPTYDRIVER></MODELBONEFOLDER></CHORACTION></ACTIONCONTAINER>"
         "</MODELSHORTCUT>";
}
std::string read(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) throw std::runtime_error("cannot read " + path.string());
  return std::string(std::istreambuf_iterator<char>(in), {});
}
}  // namespace

int main(int argc, char **argv) {
  try {
    // Optional private asset smoke test: no user assets are copied into tests.
    if (argc == 2) {
      const std::filesystem::path path(argv[1]);
      const auto c = otam::parseChoreography(read(path));
      std::set<std::size_t> used;
      std::size_t points = 0, splines = 0, patches = 0, triangles = 0;
      for (const auto &i : c.instances) used.insert(i.model);
      std::cout << "instances=" << c.instances.size()
                << " unique_models=" << used.size() << '\n';
      for (const auto id : used) {
        const auto &item = c.models.at(id);
        const auto d     = otam::parse(item.source.empty()
                                           ? read(path.parent_path() / item.path)
                                           : item.source);
        expect(d.models.size() == 1, "one model per source");
        const auto mesh = otam::previewMesh(d);
        const auto &m   = d.models.front();
        points += m.points.size();
        splines += m.splines.size();
        patches += m.patches.size();
        triangles += mesh.triangles.size();
        std::cout << item.name << ": cps=" << m.points.size()
                  << " splines=" << m.splines.size()
                  << " patches=" << m.patches.size()
                  << " triangles=" << mesh.triangles.size() << '\n';
      }
      std::cout << "total cps=" << points << " splines=" << splines
                << " patches=" << patches << " triangles=" << triangles << '\n';
      return 0;
    }
    const auto translate = "<EMPTYDRIVER>\nMatchName=Translate\n" +
                           channel("X", "7 0 254") + channel("Z", "7 0 -12.5") +
                           "</EMPTYDRIVER>";
    const auto scale = "<EMPTYDRIVER>\nMatchName=Scale\n" +
                       channel("Y", "7 0 250") + "</EMPTYDRIVER>";
    const auto rotate =
        "<EULERROTATEDRIVER>\nMatchName=Rotate\nParentToBone=0 0 0 1\n" +
        channel("Y", "7 0 90") + "</EULERROTATEDRIVER>";
    auto c = otam::parseChoreography(source(
        instance("First", "\"models/cube.mdl\"", translate + scale + rotate) +
        instance("Second", "\"models/cube.mdl\"")));
    expect(c.models.size() == 1 && c.instances.size() == 2,
           "instances share model source");
    expect(c.instances[0].position == otam::Vec3{{254, 0, -12.5}},
           "centimeter placement");
    expect(c.instances[0].rotation == otam::Vec3{{0, 90, 0}}, "Euler rotation");
    expect(c.instances[0].scale == otam::Vec3{{1, 2.5, 1}}, "percentage scale");
    expect(c.instances[1].name == "Second" &&
               c.instances[1].scale == otam::Vec3{{1, 1, 1}},
           "independent instances");
    const auto quat = "<QUATERNIONROTATEDRIVER>\nMatchName=Rotate\n" +
                      channel("Z", "1 0 0.7071067811865475") +
                      channel("W", "1 0 0.7071067811865475") +
                      "</QUATERNIONROTATEDRIVER>";
    c = otam::parseChoreography(
        source(instance("Quaternion", "\"cube.mdl\"", quat)));
    expect(std::abs(c.instances[0].rotation[2] - 90) < 1e-8,
           "quaternion rotation");
    const auto model = amtest::source.substr(
        amtest::source.find("<MODEL>"),
        amtest::source.find("</MODEL>") + 8 - amtest::source.find("<MODEL>"));
    c = otam::parseChoreography(
        source(instance("Embedded", "Regression"), model));
    const auto d = otam::parse(c.models[0].source);
    expect(d.models[0].points.size() == 8, "embedded geometry remains native");
    c = otam::parseChoreography(source(
        instance("Animated", "\"cube.mdl\"",
                 "<EMPTYDRIVER>\nMatchName=Translate\n" +
                     channel("X", "7 0 4\n7 1:0 8") + "</EMPTYDRIVER>")));
    expect(c.instances[0].position[0] == 4 && !c.warnings.empty(),
           "animation diagnostic");
    rejects([&] {
      otam::parseChoreography(source(instance("Missing", "Unknown")));
    });
    rejects([&] {
      otam::parseChoreography(
          source(instance("Duplicate", "\"cube.mdl\"", translate + translate)));
    });
    rejects([&] {
      otam::parseChoreography(
          source(instance("Invalid", "\"cube.mdl\"",
                          "<EMPTYDRIVER>\nMatchName=Translate\n" +
                              channel("X", "7 0 nan") + "</EMPTYDRIVER>")));
    });
    rejects([&] { otam::parseChoreography(source("")); });
    rejects([&] {
      otam::parseChoreography(source(instance("Bounded", "\"cube.mdl\"")),
                              otam::Limits{16, 1000, 1000, 64});
    });

    // Ten thousand independent native patches used to exceed the default
    // preview budget at six subdivisions. Every patch and spline must survive.
    otam::Model dense;
    const auto &base = d.models[0];
    for (int i = 0; i < 10000; ++i) {
      const auto offset = dense.points.size();
      for (auto point : base.points) {
        point.id += offset;
        if (point.attachedTo >= 0) point.attachedTo += offset;
        point.head += offset;
        point.position[0] += i * 3;
        dense.points.push_back(std::move(point));
      }
      for (auto spline : base.splines) {
        for (auto &point : spline.points) point += offset;
        dense.splines.push_back(std::move(spline));
      }
      for (auto patch : base.patches) {
        for (auto &point : patch.points) point += offset;
        dense.patches.push_back(std::move(patch));
      }
    }
    const auto mesh = otam::previewMesh(dense, {});
    expect(mesh.triangles.size() == 500000 &&
               mesh.splines.size() == dense.splines.size(),
           "adaptive dense preview");
    std::set<std::size_t> owners;
    for (const auto &triangle : mesh.triangles) owners.insert(triangle.patch);
    expect(owners.size() == dense.patches.size(), "no patches omitted");
    std::cout << "A:M choreography tests passed\n";
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
