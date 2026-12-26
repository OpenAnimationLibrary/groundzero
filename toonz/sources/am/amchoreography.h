#pragma once

#include "ammodel.h"

namespace otam {

struct ChoreographyModel {
  std::string name;
  std::string path;    // External .mdl, relative to the .cho when not absolute.
  std::string source;  // Embedded MODELFILE, empty for an external model.
};

struct ChoreographyInstance {
  std::size_t model = 0;
  std::string name;
  Vec3 position{{0, 0, 0}};  // A:M centimeters.
  Vec3 rotation{{0, 0, 0}};  // Euler XYZ degrees.
  Vec3 scale{{1, 1, 1}};
};

struct Choreography {
  std::vector<ChoreographyModel> models;
  std::vector<ChoreographyInstance> instances;
  std::vector<std::string> warnings;
};

// Imports a static starting layout. Unsupported instance transforms are errors;
// animated channels retain their first key and produce a diagnostic.
Choreography parseChoreography(std::string source,
                               const Limits &limits = Limits());

}  // namespace otam
