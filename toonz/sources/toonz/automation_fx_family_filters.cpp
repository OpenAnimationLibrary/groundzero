#include "automation.h"
#include "automation_fx_profile_types.h"

#include "tdoubleparam.h"
#include "tfx.h"
#include "tgeometry.h"
#include "tparamcontainer.h"
#include "tparamset.h"

#include <QJsonArray>

#include <algorithm>
#include <array>
#include <set>
#include <utility>
#include <vector>

// The remaining filters family (w8-fx-families S9b): 35 of the 37 types of the
// contract. STD_lightShadingFx is not admitted: its running-sum blur needs the
// two-tiling probe P-W8-1 (records/w7-probes/filters.md). STD_autoPatchFx is
// not admitted: no input was shown to change its output (the W7 close,
// records/w7-probes/filters.md). Neither gates the W8 exit (D-FF-9). None is
// live (rule 16 of the W7 file map).

namespace GroundzeroAutomation {
namespace {

using Float    = AutomationFxFloat;
using Platform = AutomationFxCrossPlatform;
using Row      = AutomationFxTypeProfile;

const char* const kDistortQuad = "distort_quad";

// The corners of a distortion's two quads in cyclic order: bottom left, bottom
// right, top right, top left. "_b" is the source quad, "_a" the destination.
constexpr int kCorners = 4;
const char* const kSourceCorners[kCorners] = {
    "bottom_left_b", "bottom_right_b", "top_right_b", "top_left_b"};
const char* const kDestinationCorners[kCorners] = {
    "bottom_left_a", "bottom_right_a", "top_right_a", "top_left_a"};
// The input is rendered at the largest ratio of a destination edge to its
// source edge (stdfx/freedistortfx.cpp, cornerpinfx.cpp): a ratio past 4
// would render it at four times the camera's detail.
constexpr double kMaximumEdgeRatio = 4;
constexpr double kMinimumEdge      = 1;

using Corners = std::array<TPointD, kCorners>;

TPointParam* cornerParameter(TFx* fx, const char* name) {
  auto* result = dynamic_cast<TPointParam*>(fx->getParams()->getParam(name));
  if (!result)
    throw Error("NATIVE_FAILURE", "A distortion corner is missing.",
                {{"parameter", name}});
  return result;
}

// The quad at frame. Cast shadow mirrors its destination vertically
// (freedistortfx.cpp swaps bottom and top), so the native pairs its edges
// that way.
Corners quadAt(TFx* fx, const char* const (&names)[kCorners], bool mirrored,
               double frame) {
  Corners corners;
  for (int index = 0; index < kCorners; ++index)
    corners[index] = cornerParameter(fx, names[index])->getValue(frame);
  if (mirrored) {
    std::swap(corners[0], corners[3]);
    std::swap(corners[1], corners[2]);
  }
  return corners;
}

double dotProduct(const TPointD& left, const TPointD& right) {
  return left.x * right.x + left.y * right.y;
}

double crossProduct(const TPointD& left, const TPointD& right) {
  return left.x * right.y - left.y * right.x;
}

// A vector that moves linearly over one segment: start + t * change, t in
// [0, 1]. Keys of a distortion's corners are linear (the constraint keeps
// them so), so every vector built from two corners is of this form.
struct Moving final {
  TPointD start;
  TPointD change;
};

Moving between(const Corners& from, const Corners& to, int first, int second) {
  const TPointD start = from[second] - from[first];
  const TPointD end   = to[second] - to[first];
  return {start, end - start};
}

struct Extremes final {
  double low;
  double high;
};

// The extremes of c0 + c1 t + c2 t^2 over [0, 1].
Extremes quadraticExtremes(double c0, double c1, double c2) {
  const double end = c0 + c1 + c2;
  Extremes result{std::min(c0, end), std::max(c0, end)};
  if (c2 == 0) return result;
  const double vertex = -c1 / (2 * c2);
  if (vertex <= 0 || vertex >= 1) return result;
  const double value = c0 + vertex * (c1 + vertex * c2);
  result.low         = std::min(result.low, value);
  result.high        = std::max(result.high, value);
  return result;
}

Extremes squaredLength(const Moving& edge) {
  return quadraticExtremes(dotProduct(edge.start, edge.start),
                           2 * dotProduct(edge.start, edge.change),
                           dotProduct(edge.change, edge.change));
}

// |destination|^2 - ratio^2 |source|^2, which stays at or below 0 while the
// destination edge is at most ratio times the source edge.
Extremes ratioMargin(const Moving& destination, const Moving& source,
                     double ratio) {
  const double squared = ratio * ratio;
  return quadraticExtremes(
      dotProduct(destination.start, destination.start) -
          squared * dotProduct(source.start, source.start),
      2 * dotProduct(destination.start, destination.change) -
          2 * squared * dotProduct(source.start, source.change),
      dotProduct(destination.change, destination.change) -
          squared * dotProduct(source.change, source.change));
}

std::vector<const char*> distortParameters() {
  std::vector<const char*> names(std::begin(kSourceCorners),
                                 std::end(kSourceCorners));
  names.insert(names.end(), std::begin(kDestinationCorners),
               std::end(kDestinationCorners));
  return names;
}

QJsonArray cornerNames() {
  QJsonArray names;
  for (const char* name : kSourceCorners) names.append(name);
  for (const char* name : kDestinationCorners) names.append(name);
  return names;
}

[[noreturn]] void refuseQuad(const char* message, const char* which,
                             double frame) {
  throw Error("PARAMETER_CONSTRAINT", message,
              {{"constraint", kDistortQuad},
               {"parameters", cornerNames()},
               {"quad", which},
               {"frame", frame}});
}

// One quad over one segment: every edge at least kMinimumEdge long and no
// three consecutive corners collinear (a corner's cross product keeps one
// sign and at least 1 in size), which keeps the homography invertible.
void requireNondegenerate(const Corners& from, const Corners& to,
                          const char* which, double frame) {
  for (int index = 0; index < kCorners; ++index) {
    const int next      = (index + 1) % kCorners;
    const int last      = (index + kCorners - 1) % kCorners;
    const Moving ahead  = between(from, to, index, next);
    const Moving behind = between(from, to, index, last);
    if (squaredLength(ahead).low < kMinimumEdge * kMinimumEdge)
      refuseQuad("A distortion quad edge must be at least 1 unit long.", which,
                 frame);
    const Extremes turn = quadraticExtremes(
        crossProduct(ahead.start, behind.start),
        crossProduct(ahead.start, behind.change) +
            crossProduct(ahead.change, behind.start),
        crossProduct(ahead.change, behind.change));
    if (turn.low < 1 && turn.high > -1)
      refuseQuad("A distortion quad must not have collinear corners.", which,
                 frame);
  }
}

void requireQuadSegment(TFx* fx, double from, double to) {
  const bool mirrored = fx->getFxType() == "STD_castShadowFx";
  const Corners sourceFrom = quadAt(fx, kSourceCorners, false, from);
  const Corners sourceTo   = quadAt(fx, kSourceCorners, false, to);
  const Corners destinationFrom =
      quadAt(fx, kDestinationCorners, mirrored, from);
  const Corners destinationTo = quadAt(fx, kDestinationCorners, mirrored, to);
  requireNondegenerate(sourceFrom, sourceTo, "source", from);
  requireNondegenerate(destinationFrom, destinationTo, "destination", from);
  for (int index = 0; index < kCorners; ++index) {
    const int next = (index + 1) % kCorners;
    const Moving destination =
        between(destinationFrom, destinationTo, index, next);
    const Moving source = between(sourceFrom, sourceTo, index, next);
    if (ratioMargin(destination, source, kMaximumEdgeRatio).high > 0)
      refuseQuad("A destination edge may be at most 4 times its source edge.",
                 "destination", from);
  }
}

// Cast shadow and corner pin render their input through a quad-to-quad
// distortion that divides by the source edges (freedistortfx.cpp,
// cornerpinfx.cpp). The corners keep linear keys, so the rule holds at every
// frame when it holds over each segment between the key frames of any corner.
void requireDistortQuad(TFx* fx) {
  std::set<double> frames{0};
  for (const char* name : distortParameters()) {
    TPointParam* corner = cornerParameter(fx, name);
    corner->getX()->getKeyframes(frames);
    corner->getY()->getKeyframes(frames);
  }
  const std::vector<double> list(frames.begin(), frames.end());
  if (list.size() == 1) {
    requireQuadSegment(fx, list[0], list[0]);
    return;
  }
  for (size_t index = 0; index + 1 < list.size(); ++index)
    requireQuadSegment(fx, list[index], list[index + 1]);
}

// The two quad-to-quad distortions: their corners are bounded to the native
// +-1000 (points are editable only with a profile bound) and held to the
// distort_quad rule.
Row distortion(Row row) {
  row.constraint(kDistortQuad);
  for (const char* name : kSourceCorners) row.bound(name, -1000, 1000);
  for (const char* name : kDestinationCorners) row.bound(name, -1000, 1000);
  return row;
}

// Effects that act on the palette data of the Toonz level they read: with no
// Toonz raster or vector level column at the head of their first input they
// pass the image through (toonz_level_source diagnostic).
Row palette(Row row) {
  return row.dependsOn("palette").dependsOn("toonz_level_source");
}

// The ino blur renders its Reference with the edge row of the margin
// (stdfx/igs_gaussian_blur.cpp), so a Reference input is not admitted: a link
// to it is refused, and a render of a scene that already links it.
Row blur(Row row) {
  return row.extent("radius", 0, 50, 1, 1024)
      .refusedPort("Reference")
      .preflightCheck("reference_port_open");
}

// Auto matte fills over, and tile repeats, the whole box of its Source: a
// render whose Source box passes 4 megapixels is refused.
Row wholeSourceBox(Row row) {
  return row.preflightCheck("source_box_pixels")
      .dependsOn("whole_source_domain");
}

// The fifteen ino filters. The matrix script reads the rows from the first
// "rows()" down, so each group is a namespace with its own rows().
namespace ino {

std::vector<Row> rows() {
  return {
      blur(Row("STD_inoBlurFx", 1, Float::Float, Platform::Libm)),
      Row("STD_inoChannelSelectorFx", 1, Float::Float, Platform::Arith)
          .bound("red_source", 1, 4)
          .bound("green_source", 1, 4)
          .bound("blue_source", 1, 4)
          .bound("alpha_source", 1, 4),
      Row("STD_inoDensityFx", 1, Float::Float, Platform::Arith),
      Row("STD_inoLevelMasterFx", 1, Float::Float, Platform::Libm),
      Row("STD_inoLevelrgbaFx", 1, Float::Float, Platform::Libm),
      // The degree feeds shape lookups that fail past about 180
      // (igs_maxmin_lens_matrix.cpp).
      Row("STD_inoMaxMinFx", 1, Float::Float, Platform::Libm)
          .extent("radius", 0, 15, 1, 1024)
          .bound("degree", 0, 180),
      // Both sort about pi r^2 samples per pixel (igs_median_filter.cpp) at a
      // radius in pixels that the render scale does not change. Probe P-W8-5
      // at the close: a 2048 x 2048 frame takes 10.8 s at radius 8 for the
      // filter and 53 s at radius 2 for the median (over 800 s at radius 4).
      Row("STD_inoMedianFilterFx", 1, Float::Effect, Platform::Arith)
          .bound("radius", 0, 8),
      Row("STD_inoMedianFx", 1, Float::Effect, Platform::Arith)
          .bound("radius", 0, 2),
      // Unbounded doubles feed an int margin (ino_motion_blur.cpp); the
      // Motion mode reads the stage object's speed.
      Row("STD_inoMotionBlurFx", 1, Float::Effect, Platform::Libm)
          .bound("x1", -200, 200)
          .bound("y1", -200, 200)
          .bound("x2", -200, 200)
          .bound("y2", -200, 200)
          .bound("scale", 0, 2)
          .bound("zanzo_length", 0, 200)
          .dependsOn("time"),
      Row("STD_inoNegateFx", 1, Float::Effect, Platform::Arith),
      // Hori and Vert are optional: either alone warps one axis.
      Row("STD_inoWarphvFx", 1, Float::Float, Platform::Arith)
          .extent("h_maxlen", 0, 50, 1, 1024)
          .extent("v_maxlen", 0, 50, 1, 1024),
      Row("STD_inohlsAddFx", 1, Float::Float, Platform::Arith),
      // The hue loop of the adjusts never ends for an infinite shift
      // (igs_hls_adjust.cpp, igs_hsv_adjust.cpp).
      Row("STD_inohlsAdjustFx", 1, Float::Float, Platform::Arith)
          .bound("scale_hue", 0, 10)
          .bound("scale_lightness", 0, 10)
          .bound("scale_saturation", 0, 10)
          .bound("shift_hue", -360, 360)
          .bound("shift_lightness", -1, 1)
          .bound("shift_saturation", -1, 1),
      Row("STD_inohsvAddFx", 1, Float::Float, Platform::Arith),
      Row("STD_inohsvAdjustFx", 1, Float::Float, Platform::Arith)
          .bound("scale_hue", 0, 10)
          .bound("scale_saturation", 0, 10)
          .bound("scale_value", 0, 10)
          .bound("shift_hue", -360, 360)
          .bound("shift_saturation", -1, 1)
          .bound("shift_value", -1, 1)};
}

}  // namespace ino

namespace others {

std::vector<Row> rows() {
  return {
      wholeSourceBox(Row("STD_autoMatteFx", 1, Float::Float, Platform::Arith)),
      distortion(Row("STD_castShadowFx", 1, Float::Effect, Platform::Arith))
          .extent("up_blur", 0, 50, 1, 1024)
          .extent("down_blur", 0, 50, 1, 1024),
      Row("STD_colorEmbossFx", 1, Float::Effect, Platform::Libm)
          .bound("radius", 0.1, 10),
      // The style name prefix is text of at most 64 units, empty by default.
      palette(Row("STD_colourScriptFx", 1, Float::Float, Platform::Arith))
          .kind("keepPrefix", "text")
          .bound("keepPrefix", 0, 64),
      palette(distortion(
                  Row("STD_cornerPinFx", 1, Float::Effect, Platform::Arith)))
          .kind("indexes", "style_index_list"),
      Row("STD_edgeExtendFx", 1, Float::Float, Platform::Arith)
          .extent("radius", 0, 64, 1, 1024),
      // 64-bpp rounding depends on the tile area (common/trop/trgbmscale.cpp):
      // no equality across sizes (w8-fx-families section 2, rule 3).
      Row("STD_fadeFx", 1, Float::Float, Platform::Arith),
      Row("STD_hsvKeyFx", 1, Float::Float, Platform::Arith),
      Row("STD_iwa_DirectionalBlurFx", 1, Float::Float, Platform::Libm)
          .bound("angle", -3600, 3600)
          .extent("intensity", 0, 32, 1, 1024),
      // A generator; radius 0 gives infinity (iwa_rainbowfx.cpp).
      Row("STD_iwa_RainbowFx", 2, Float::Wrapper, Platform::Arith)
          .bound("center", -1e5, 1e5)
          .bound("radius", 1, 10000),
      Row("STD_iwa_SpectrumFx", 2, Float::Float, Platform::Libm),
      Row("STD_localTransparencyFx", 1, Float::Float, Platform::Libm),
      Row("STD_multiToneFx", 1, Float::Effect, Platform::Arith),
      Row("STD_nothingFx", 1, Float::Float, Platform::Arith),
      Row("STD_rgbKeyFx", 1, Float::Float, Platform::Arith),
      Row("STD_rgbmCutFx", 1, Float::Effect, Platform::Arith),
      Row("STD_rgbmFadeFx", 1, Float::Float, Platform::Arith),
      // The channels scale by percent with no native upper bound; rounding
      // at 64 bpp depends on the tile area, as for fade.
      Row("STD_rgbmScaleFx", 1, Float::Effect, Platform::Arith)
          .bound("red", 0, 1000)
          .bound("green", 0, 1000)
          .bound("blue", 0, 1000)
          .bound("matte", 0, 1000),
      // The mirror parity comes from the absolute offset, so it does not
      // depend on the tile (tilefx.cpp); the margin has no native range.
      wholeSourceBox(Row("STD_tileFx", 1, Float::Float, Platform::Arith))
          .bound("margin", -100, 100),
      Row("STD_toneHighlightFx", 1, Float::Effect, Platform::Arith)
          .extent("softness", 0, 50, 1, 1024)};
}

}  // namespace others

std::vector<Row> rows() {
  std::vector<Row> result = ino::rows();
  for (Row& row : others::rows()) result.push_back(std::move(row));
  return result;
}

}  // namespace

const AutomationFxFamily& automationFxFamilyFilters() {
  static const AutomationFxFamily family{
      "filters",
      rows(),
      {{kDistortQuad,
        "Each quad has edges of at least 1 unit and no collinear corners, and "
        "no destination edge is more than 4 times its source edge, at every "
        "frame.",
        distortParameters(),
        distortParameters(),
        requireDistortQuad}},
      {},
      {},
      {}};
  return family;
}

}  // namespace GroundzeroAutomation
