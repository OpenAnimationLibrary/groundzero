#include "amproject.h"
#include "amfixture.h"
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <cmath>

namespace {
void check(bool value, const char *reason) {
  if (!value) throw std::runtime_error(reason);
}
std::string block(std::string s) {
  const auto start = s.find("<MODEL>");
  return s.substr(start, s.find("</MODEL>") + 8 - start);
}
}  // namespace
int main(int argc, char **argv) {
  try {
    if (argc == 2) {
      std::ifstream file(argv[1], std::ios::binary);
      auto p = otam::parseProject(
          std::string(std::istreambuf_iterator<char>(file), {}), 24, 5);
      check(p.models.size() == 3 && p.actions.size() == 1 && p.warnings.empty(),
            "TipWalk assets");
      auto &rig = p.models.at(2);
      check(rig.name == "Tip-Rigged" && rig.frames == 25 &&
                rig.animation.tracks.size() == 18,
            "walk timing and tracks");
      for (auto &m : p.models) {
        auto doc = otam::parse(m.source);
        check(!otam::previewMesh(doc).triangles.empty(), "preview");
        if (&m != &rig) {
          check(m.animation.tracks.empty(), "static model");
          continue;
        }
        auto &model   = doc.models.at(0);
        bool backpack = false;
        for (auto &b : model.bones) {
          const auto &keys = rig.animation.tracks.at(b.path);
          if (b.name == "Backpack")
            backpack = keys.at(5).rotation != keys.at(10).rotation;
          check(keys.at(5) == keys.at(29), "loop");
        }
        check(backpack && otam::applyBoneAnimation(model, rig.animation, 10),
              "moving backpack");
        check(otam::readBoneAnimation(otam::writeBoneAnimation(rig.animation))
                      .tracks.size() == 18,
              "persistence");
      }
      return 0;
    }
    auto rig = block(amtest::rigidBoneSource());
    rig.replace(rig.find("Regression"), 10, "Rig");
    auto source = "<PROJECT>\nProductVersion=19.5\n<OBJECTS>" +
                  block(amtest::source) + rig +
                  R"AM(</OBJECTS><ACTIONS><ACTION>
Name=Walk
DefaultModel=Regression
<OBJECTSHORTCUT>
MatchName=Bones
<OBJECTSHORTCUT>
MatchName=main
<EMPTYDRIVER>
MatchName=Transform
<EMPTYDRIVER>
MatchName=Translate
<TRANSLATECHANNELDRIVER>
MatchName=X
<SPLINE>
1 0 0
1 1:0 10
</SPLINE></TRANSLATECHANNELDRIVER></EMPTYDRIVER></EMPTYDRIVER>
</OBJECTSHORTCUT></OBJECTSHORTCUT></ACTION></ACTIONS>
<CHOREOGRAPHIES><CHOR><MODEL>Name=Ignore</MODEL></CHOR></CHOREOGRAPHIES>
<WINDOWPLACEMENTS><ACTIONWINDOW>
Name=Walk
ModelName=Rig
</ACTIONWINDOW></WINDOWPLACEMENTS></PROJECT>)AM";
    auto p = otam::parseProject(source, 24, 7);
    check(p.models.size() == 2 && p.actions.size() == 1 && p.warnings.empty(),
          "direct assets");
    check(p.models.front().animation.tracks.empty(), "wrong rig");
    auto &tracks = p.models.back().animation.tracks;
    check(
        tracks.size() == 1 && tracks.begin()->second.at(19).translation[0] == 5,
        "sampled translation");
    source.replace(source.find("MatchName=main"), 14, "MatchName=absent");
    p = otam::parseProject(source, 30, 0);
    check(p.actions.size() == 1 && p.warnings.size() == 1 &&
              p.models.back().animation.tracks.empty(),
          "unmatched Action retained");
    try {
      otam::parseProject("<PROJECT><OBJECTS></PROJECT>", 24, 0);
    } catch (const std::runtime_error &) {
      return 0;
    }
    throw std::runtime_error("malformed source accepted");
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
