#include "amchoreography.h"

#include <algorithm>
#include <cmath>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>

namespace otam {
namespace {
[[noreturn]] void fail(const std::string &message) {
  throw std::runtime_error("A:M Choreography: " + message);
}

std::string trim(const std::string &s) {
  const auto first = s.find_first_not_of(" \t\r\n");
  return first == std::string::npos
             ? std::string()
             : s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
}

// Read only direct text: a nested driver's MatchName must never replace its
// parent's MatchName, or a bone's transform the model's root transform.
std::string text(const Document &d, const SourceNode &n) {
  std::string result;
  auto begin = n.contentBegin;
  for (const auto child : n.children) {
    result.append(d.source, begin, d.nodes[child].begin - begin);
    result += '\n';
    begin = d.nodes[child].end;
  }
  result.append(d.source, begin, n.contentEnd - begin);
  return result;
}

std::string property(const Document &d, const SourceNode &n,
                     const std::string &key) {
  std::istringstream in(text(d, n));
  std::string line, result;
  bool found = false;
  while (std::getline(in, line)) {
    const auto eq = line.find('=');
    if (eq == std::string::npos || trim(line.substr(0, eq)) != key) continue;
    if (found) fail("duplicate " + key);
    found  = true;
    result = trim(line.substr(eq + 1));
  }
  return result;
}

void warn(Choreography &c, const std::string &s) {
  if (std::find(c.warnings.begin(), c.warnings.end(), s) == c.warnings.end())
    c.warnings.push_back(s);
}

std::string unquote(std::string s) {
  if (s.size() >= 2 && s.front() == '"' && s.back() == '"')
    s = s.substr(1, s.size() - 2);
  return s;
}

template <std::size_t N>
void channels(const Document &d, const SourceNode &n,
              std::array<double, N> &values, Choreography &c,
              double divisor = 1) {
  bool seen[N] = {};
  for (auto id : n.children) {
    const auto &channel = d.nodes[id];
    if (channel.name != "CHANNELDRIVER" &&
        channel.name != "TRANSLATECHANNELDRIVER")
      fail("unsupported transform channel " + channel.name);
    const auto axis        = property(d, channel, "MatchName");
    const std::string axes = N == 4 ? "XYZW" : "XYZ";
    if (axis.size() != 1 || axes.find(axis) == std::string::npos)
      fail("unsupported transform axis " + axis);
    const auto component = axes.find(axis);
    if (seen[component]) fail("duplicate transform axis");
    seen[component] = true;
    if (channel.children.size() != 1 ||
        d.nodes[channel.children[0]].name != "SPLINE")
      fail("expected transform SPLINE");
    const auto &spline = d.nodes[channel.children[0]];
    if (!spline.children.empty()) fail("nested transform spline");
    std::istringstream rows(text(d, spline));
    std::string line;
    int count = 0;
    while (std::getline(rows, line)) {
      if (trim(line).empty()) continue;
      std::istringstream row(line);
      row.imbue(std::locale::classic());
      unsigned flags;
      std::string time;
      double value;
      if (!(row >> flags >> time >> value) || !std::isfinite(value) ||
          std::abs(value) > 2e9)
        fail("invalid transform key");
      if (++count == 1) values[component] = value / divisor;
    }
    if (!count) fail("empty transform spline");
    if (count > 1)
      warn(c,
           "Animated transforms use their first key; animation is not "
           "imported.");
  }
}

void transform(const Document &d, const SourceNode &n,
               ChoreographyInstance &instance, Choreography &c) {
  bool translate = false, rotate = false, scale = false;
  for (auto id : n.children) {
    const auto &driver = d.nodes[id];
    const auto match   = property(d, driver, "MatchName");
    if (match == "Translate" && driver.name == "EMPTYDRIVER" && !translate) {
      channels(d, driver, instance.position, c);
      translate = true;
    } else if (match == "Scale" && driver.name == "EMPTYDRIVER" && !scale) {
      channels(d, driver, instance.scale, c, 100);
      scale = true;
    } else if (match == "Rotate" &&
               (driver.name == "EULERROTATEDRIVER" ||
                driver.name == "QUATERNIONROTATEDRIVER") &&
               !rotate) {
      const auto parent = property(d, driver, "ParentToBone");
      if (!parent.empty() && parent != "0 0 0 1")
        fail("nonidentity ParentToBone rotation is not supported");
      if (driver.name == "EULERROTATEDRIVER") {
        channels(d, driver, instance.rotation, c);
      } else {
        Quaternion q{{0, 0, 0, 1}};
        channels(d, driver, q, c);
        const auto matrix = rotation(q);
        const double y    = std::asin(std::clamp(-matrix[8], -1.0, 1.0));
        const double x    = std::abs(std::cos(y)) > 1e-8
                                ? std::atan2(matrix[9], matrix[10])
                                : std::atan2(-matrix[6], matrix[5]);
        const double z =
            std::abs(std::cos(y)) > 1e-8 ? std::atan2(matrix[4], matrix[0]) : 0;
        const double degrees = 180.0 / std::acos(-1.0);
        instance.rotation    = {{x * degrees, y * degrees, z * degrees}};
      }
      rotate = true;
    } else {
      fail("unsupported or duplicate model transform: " + driver.name + " " +
           match);
    }
  }
}

// Only descend through the model's action wrappers. Never descend into named
// bones, constraints, or another model shortcut to find a root Transform.
void rootTransform(const Document &d, const SourceNode &n,
                   ChoreographyInstance &instance, Choreography &c,
                   bool &found) {
  for (auto id : n.children) {
    const auto &child = d.nodes[id];
    if (child.name == "EMPTYDRIVER" &&
        property(d, child, "MatchName") == "Transform") {
      if (found) fail("multiple model transforms/actions are not supported");
      found = true;
      transform(d, child, instance, c);
    } else if (child.name == "ACTIONCONTAINER" || child.name == "CHORACTION" ||
               child.name == "MODELBONEFOLDER") {
      rootTransform(d, child, instance, c, found);
    } else if (child.name != "FileInfo") {
      warn(c,
           "Model actions, bones, constraints and other instance properties "
           "are not imported.");
    }
  }
}
}  // namespace

Choreography parseChoreography(std::string source, const Limits &limits) {
  const auto d = parseSource(std::move(source), "CHORFILE", limits);
  Choreography result;
  std::map<std::string, std::size_t> byName, byPath;
  const SourceNode *chor = nullptr;
  const auto &root       = d.nodes[0];
  for (auto id : root.children) {
    const auto &section = d.nodes[id];
    if (section.name == "OBJECTS") {
      for (auto childId : section.children) {
        const auto &model = d.nodes[childId];
        if (model.name != "MODEL") continue;
        const auto name = property(d, model, "Name");
        if (name.empty() || byName.count(name))
          fail("missing or duplicate model name");
        ChoreographyModel item;
        item.name   = name;
        item.source = "<MODELFILE>\nProductVersion=" + d.version + "\n" +
                      d.source.substr(model.begin, model.end - model.begin) +
                      "\n</MODELFILE>\n";
        byName.emplace(name, result.models.size());
        result.models.push_back(std::move(item));
      }
    } else if (section.name == "CHOREOGRAPHIES") {
      for (auto childId : section.children) {
        if (d.nodes[childId].name != "CHOR") continue;
        if (chor) fail("expected one choreography");
        chor = &d.nodes[childId];
      }
    }
  }
  if (!chor) fail("no choreography found");
  for (auto id : chor->children) {
    const auto &node = d.nodes[id];
    if (node.name != "MODELSHORTCUT") {
      if (node.name != "FileInfo")
        warn(result,
             "Cameras, lights and choreography settings are not imported.");
      continue;
    }
    auto cache           = property(d, node, "Cache");
    const auto separator = cache.find_last_of('|');
    if (separator == std::string::npos ||
        cache.substr(0, separator).find("Objects") == std::string::npos)
      fail("unsupported model reference: " + cache);
    cache = cache.substr(separator + 1);
    ChoreographyInstance instance;
    if (cache.size() >= 2 && cache.front() == '"' && cache.back() == '"') {
      const auto path = unquote(cache);
      if (path.empty()) fail("empty model path");
      auto entry = byPath.find(path);
      if (entry == byPath.end()) {
        entry = byPath.emplace(path, result.models.size()).first;
        result.models.push_back({path, path, {}});
      }
      instance.model = entry->second;
    } else {
      const auto entry = byName.find(cache);
      if (entry == byName.end()) fail("unresolved embedded model: " + cache);
      instance.model = entry->second;
    }
    instance.name = property(d, node, "Name");
    if (instance.name.empty())
      instance.name = result.models[instance.model].name;
    bool found = false;
    rootTransform(d, node, instance, result, found);
    result.instances.push_back(std::move(instance));
  }
  if (result.instances.empty()) fail("no model instances found");
  return result;
}
}  // namespace otam
