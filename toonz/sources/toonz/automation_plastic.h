#pragma once

#include <QString>

class ToonzScene;

namespace GroundzeroAutomation {
class Context;

// Render a fixed Plastic rig in memory through the render jobs' path
// (MovieRenderer started on the application thread): a 32 by 32 raster bar,
// its mesh and a two-vertex skeleton whose child vertex turns 60 degrees at
// frame 1. Contract w6-deformers PA-2, the in-worker form of probe P11.
//
// Args:
//   context: Worker whose scratch directory receives the two frames.
// Returns:
//   Empty when frame 0 shows the bar where it rests and frame 1 shows it
//   bent; else the reason: render_failed, cleared_tile (no pixels, as the
//   native code leaves a tile without a surface) or undeformed.
QString runPlasticRenderCheck(Context& context);

// Whether a row of `scene`'s sheets reaches a PlasticDeformerFx: a level
// column whose parent is a mesh column with a Plastic deformation, a mesh
// cell at the row and a parent handle that is not a hook (scenefx.cpp). Rows
// of the top sheet are checked one by one; a nested sheet holding such a rig
// counts at every row, since its rows depend on the instance's cells.
//
// Args:
//   scene: The scene a render plan names.
//   start: First top-sheet row.
//   end: Last top-sheet row (inclusive).
bool automationRowsUsePlastic(ToonzScene& scene, int start, int end);

}  // namespace GroundzeroAutomation
