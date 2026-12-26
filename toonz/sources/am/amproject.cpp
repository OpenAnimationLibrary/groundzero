#include "amproject.h"
#include <algorithm>
#include <cmath>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <limits>

namespace otam {
namespace {
using Node = SourceNode;
std::string text(const Document &d, const Node &n) {
  std::string result;
  auto pos = n.contentBegin;
  for (auto i : n.children) {
    result.append(d.source, pos, d.nodes[i].begin - pos);
    result += '\n';
    pos = d.nodes[i].end;
  }
  return result.append(d.source, pos, n.contentEnd - pos);
}
std::string field(const Document &d, const Node &n, std::string key) {
  std::istringstream in(text(d, n));
  key += '=';
  for (std::string line; std::getline(in, line);) {
    line.erase(0, line.find_first_not_of(" \t"));
    if (line.compare(0, key.size(), key) == 0) {
      line.erase(line.find_last_not_of(" \r\t") + 1);
      return line.substr(key.size());
    }
  }
  return {};
}
std::vector<const Node *> children(const Document &d, const Node &n,
                                   const char *tag) {
  std::vector<const Node *> v;
  for (auto i : n.children)
    if (d.nodes[i].name == tag) v.push_back(&d.nodes[i]);
  return v;
}
using Rig = std::map<std::string, NativeBone>;
void bindBoneAction(const Document &d, const Node &action, const Rig &rig,
                    ProjectModel &model, double fps, int first,
                    size_t &budget) {
  if (!model.animation.tracks.empty())
    throw std::runtime_error("additional Action saved separately");
  BoneAnimation keys;
  int last = 0;
  // A:M timecodes use 30 ticks per second, irrespective of display FPS.
  for (auto group : children(d, action, "OBJECTSHORTCUT")) {
    if (field(d, *group, "MatchName") != "Bones") continue;
    for (auto target : children(d, *group, "OBJECTSHORTCUT")) {
      auto name = field(d, *target, "MatchName");
      auto b    = rig.find(name);
      if (b == rig.end() || b->second.path.empty())
        throw std::runtime_error("missing or ambiguous bone " + name);
      const auto &bone = b->second;
      if (keys.tracks.count(bone.path))
        throw std::runtime_error("duplicate bone");
      auto &track = keys.tracks[bone.path];
      std::map<int, unsigned> masks;
      for (auto transform : children(d, *target, "EMPTYDRIVER")) {
        if (field(d, *transform, "MatchName") != "Transform") continue;
        for (auto i : transform->children) {
          auto &driver = d.nodes[i];
          bool rot     = driver.name == "QUATERNIONROTATEDRIVER";
          if (!rot && (driver.name != "EMPTYDRIVER" ||
                       field(d, driver, "MatchName") != "Translate"))
            throw std::runtime_error("unsupported transform");
          for (auto channel :
               children(d, driver,
                        rot ? "CHANNELDRIVER" : "TRANSLATECHANNELDRIVER")) {
            auto axis    = field(d, *channel, "MatchName");
            auto k       = std::string(rot ? "XYZW" : "XYZ").find(axis);
            auto splines = children(d, *channel, "SPLINE");
            if (axis.size() != 1 || k == std::string::npos ||
                splines.size() != 1)
              throw std::runtime_error("invalid channel");
            std::istringstream lines(text(d, *splines.front()));
            for (std::string line; std::getline(lines, line);) {
              if (line.find_first_not_of(" \t\r") == std::string::npos)
                continue;
              std::istringstream in(line);
              in.imbue(std::locale::classic());
              int flag, t;
              double value;
              if (!(in >> flag >> t) || t < 0 || t > 30000)
                throw std::runtime_error("invalid key");
              if (in.peek() == ':') {
                in.get();
                int sub;
                if (!(in >> sub) || sub < 0 || sub >= 30)
                  throw std::runtime_error("invalid timecode");
                t = 30 * t + sub;
              }
              if (t > 30000 || (in.peek() != ' ' && in.peek() != '\t') ||
                  !(in >> value) || !std::isfinite(value) ||
                  std::abs(value) > 1e6)
                throw std::runtime_error("invalid key value");
              unsigned bit = 1u << (k + (rot ? 0 : 4));
              if (masks[t] & bit) throw std::runtime_error("duplicate key");
              masks[t] |= bit;
              if (rot)
                track[t].rotation[k] = value / 100;
              else
                track[t].translation[k] = value;
              last = std::max(t, last);
            }
          }
        }
      }
      if (track.empty()) throw std::runtime_error("no supported keys");
      for (auto &[t, key] : track) {
        if (masks[t] != masks.begin()->second ||
            ((masks[t] & 15) != 0 && (masks[t] & 15) != 15))
          throw std::runtime_error("requires synchronized quaternion keys");
        double norm = 0;
        for (double v : key.rotation) norm += v * v;
        if (norm < 1e-10) throw std::runtime_error("zero quaternion");
        for (double &v : key.rotation) v /= std::sqrt(norm);
        // A:M translations use parent axes. OT3D applies them after restLocal.
        const auto v  = key.translation;
        const auto &m = bone.restLocal;
        for (int j = 0; j < 3; ++j)
          key.translation[j] = m[j] * v[0] + m[4 + j] * v[1] + m[8 + j] * v[2];
      }
    }
  }
  if (keys.tracks.empty()) throw std::runtime_error("no supported bone tracks");
  int end = int(std::round(last * fps / 30));
  if (end > 100000 || keys.tracks.size() > budget / (end + 1) ||
      first > std::numeric_limits<int>::max() - end - 1)
    throw std::runtime_error("Action exceeds key budget");
  budget -= keys.tracks.size() * (end + 1);
  model.frames = end + 1;
  for (auto &entry : keys.tracks) {
    auto &dest = model.animation.tracks[entry.first];
    for (int i = 0; i <= end; ++i)
      dest.emplace(first + i, sampleBone(keys, entry.first,
                                         i == end ? last : i * 30 / fps));
  }
}
}  // namespace
Project parseProject(std::string source, double fps, int first) {
  if (!std::isfinite(fps) || fps <= 0 || fps > 1000 || first < 0)
    throw std::runtime_error("Invalid scene timing");
  auto d           = parseSource(std::move(source), "PROJECT");
  const auto &root = d.nodes.front();
  if (d.version.size() > 64)
    throw std::runtime_error("Invalid project version");
  Project result;
  std::map<std::string, size_t> index;
  std::vector<Rig> rigs;
  std::map<std::string, std::string> hints;
  for (auto windows : children(d, root, "WINDOWPLACEMENTS"))
    for (auto w : children(d, *windows, "ACTIONWINDOW"))
      hints[field(d, *w, "Name")] = field(d, *w, "ModelName");
  for (auto objects : children(d, root, "OBJECTS"))
    for (auto n : children(d, *objects, "MODEL")) {
      if (result.models.size() >= 256)
        throw std::runtime_error("Too many project models");
      auto name = field(d, *n, "Name");
      if (name.empty() || name.size() > 256 ||
          !index.emplace(name, result.models.size()).second)
        throw std::runtime_error("Invalid or duplicate model name");
      auto src = "<MODELFILE>\nProductVersion=" + d.version + "\n" +
                 d.source.substr(n->begin, n->end - n->begin) +
                 "\n</MODELFILE>\n";
      auto doc = parse(src);
      if (doc.models.size() != 1)
        throw std::runtime_error("Expected one embedded model");
      rigs.emplace_back();
      for (auto &b : doc.models.front().bones)
        if (!rigs.back().emplace(b.name, b).second)
          rigs.back()[b.name].path.clear();
      result.models.push_back({name, std::move(src), {}});
    }
  if (result.models.empty())
    throw std::runtime_error("No embedded A:M models found");
  size_t budget = 500000;  // Bound expanded keys across the entire project.
  for (auto actions : children(d, root, "ACTIONS"))
    for (auto n : children(d, *actions, "ACTION")) {
      if (result.actions.size() >= 256)
        throw std::runtime_error("Too many project Actions");
      auto name = field(d, *n, "Name");
      result.actions.push_back("<ACTIONFILE>\nProductVersion=" + d.version +
                               "\n<ACTIONS>\n" +
                               d.source.substr(n->begin, n->end - n->begin) +
                               "\n</ACTIONS>\n</ACTIONFILE>\n");
      auto target = index.find(hints[name]);
      if (target == index.end())
        target = index.find(field(d, *n, "DefaultModel"));
      try {
        if (target == index.end())
          throw std::runtime_error("no matching model");
        auto i = target->second;
        bindBoneAction(d, *n, rigs[i], result.models[i], fps, first, budget);
      } catch (const std::runtime_error &e) {
        result.warnings.push_back(name + ": " + e.what());
      }
    }
  return result;
}
}  // namespace otam
