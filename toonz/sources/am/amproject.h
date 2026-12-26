#pragma once
#include "ambones.h"

namespace otam {
struct ProjectModel {
  std::string name, source;
  BoneAnimation animation;
  int frames = 1;
};
struct Project {
  std::vector<ProjectModel> models;
  std::vector<std::string> actions, warnings;
};

// Read embedded assets only. Never resolve project-supplied paths.
Project parseProject(std::string source, double sceneFps, int firstRow);
}  // namespace otam
