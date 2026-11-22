#pragma once

// The render facts of a particle node (contract w8-particles sections 2 and 3):
// its Texture1 artwork, the checks that decide whether it can render, and the
// `particles` block a render result carries. The profile row, the replay
// classes and the recipes are in automation_fx_family_particles.cpp.

#include "tgeometry.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

class TDoubleParam;
class TFx;
class TLevelColumnFx;

namespace GroundzeroAutomation {

struct Document;

// The most ticks a job's first frame may replay from the node's starting frame.
constexpr int kParticleMaximumTicks = 2000;
// The most rows of exposure the Texture1 level column may hold.
constexpr int kParticleMaximumArtworkRows = 10000;
// The largest sprite, in pixels, one particle may need.
constexpr int kParticleMaximumSpritePixels = 1024;
// The smallest |determinant| of the node's placement at a rendered frame.
constexpr double kParticleMinimumDeterminant = 1e-6;

// What Texture1 of a particle node names. `reason` is empty when the node has
// usable artwork, `missing_input` when Texture1 is not a visible level column
// that exposes a drawing, and `artwork_unbounded` when the column's exposure
// is not finite (a generator) or holds more than 10,000 rows. `cause` names
// the case: unconnected, not_a_column, hidden, empty, generator, too_many_rows.
struct AutomationParticleArtwork final {
  TLevelColumnFx* column = nullptr;
  QString reason;
  QString cause;
  // The document's handle of the column, which the caller fills in.
  QString columnId;
  int firstRow = 0;
  int rowCount = 0;
};

// The artwork of the particle effect `effect` (the generator's effect, not its
// column node).
AutomationParticleArtwork automationParticleArtwork(TFx* effect);

// The box a level column fills at `row`, in fx units. getBBox on a raster
// level answers in image pixels; the scene builder places the level through an
// affine that makes up for its dpi, which this applies.
TRectD automationDpiPlacedBox(TLevelColumnFx* column, int row,
                              const TRectD& box);

// The ticks a replay of `frame` runs from the node's starting frame:
// floor(frame / step) - (starting_frame - 1), never below 0.
int automationParticleTicks(TFx* effect, int frame);

// The widest side, in fx units, of the box any drawing the artwork exposes
// fills at the identity affine. 0 when a box cannot be measured here or is
// unbounded (the native then sizes the sprite from the output tile).
double automationParticleWidestDrawing(const AutomationParticleArtwork& artwork);

// The sprite, in pixels, a drawing `widest` fx units wide needs at a render
// scale of `pixelsPerUnit` (the largest factor by which the node's placement
// scales any direction) and the node's largest particle scale: ceil((widest +
// 3 on each side) x scale). 0 when `widest` is 0.
int automationParticleSpritePixels(TFx* effect, double widest,
                                   double pixelsPerUnit);

// The largest particle scale of the node, in percent, over every frame.
double automationParticleMaximumScale(TFx* effect);

// The extreme value a curve takes at any frame. A keyed curve lies within its
// key values and, on a speed segment, its handle points; a curve without keys
// holds its default.
double automationParticleCurveExtreme(TDoubleParam* curve, bool maximum);

// One `particles` block of a render result: the integers and classes the
// request makes of the node. `firstFrame` and `lastFrame` are the request's
// frames; the history fields describe a cold replay (a preview, or a
// random_access node); automationParticleResults adjusts them for a job.
QJsonObject automationParticleBlock(TFx* effect, const QString& fxId,
                                    const AutomationParticleArtwork& artwork,
                                    int width, int height, int firstFrame,
                                    int lastFrame, double minimumDeterminant,
                                    double maximumDeterminant);

// The render preflight of one particle node, as a render of the frames start
// to end at width x height would run it, whether or not the node is on the
// current output: the checks of the node's row (Texture1 artwork, ticks,
// sprite size, placement) and its fx_provenance row with the particles block.
//
// Throws:
//   Error: fx_preflight_failed with the reason of the first check it fails.
QJsonObject preflightAutomationParticleNode(Document& document, TFx* node,
                                            int width, int height, int start,
                                            int end);

// Moves the `particles` object of every fx_provenance row of `rows` into the
// returned array, the render result's `particles`. A sequential node's job
// result says its history is warm from the job's first frame; a preview's and
// a random_access node's is cold.
QJsonArray automationParticleResults(QJsonArray& rows, bool preview);

}  // namespace GroundzeroAutomation
