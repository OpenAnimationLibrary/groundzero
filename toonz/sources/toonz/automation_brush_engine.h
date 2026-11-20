#pragma once

#include "automation.h"
#include "tgeometry.h"
#include "tpixel.h"
#include "trasterimage.h"
#include "tstroke.h"
#include "ttoonzimage.h"
#include "tvectorimage.h"
#include "tools/inputmanager.h"
#include "tools/modifiers/modifierassistants.h"

#include <QElapsedTimer>
#include <QPainterPath>
#include <QString>
#include <QStringList>

#include <memory>
#include <vector>

namespace GroundzeroAutomation {

/// The native brush engines as the brushes toolset runs them: the exported
/// tnztools builders (drawing-tools D-DT-11), fed with an explicit gesture and
/// explicit settings, never a viewer, a preference or the current tool.
/// Every function here works on the image it is given, which the caller has
/// cloned from the document.
namespace BrushEngine {

constexpr int kMaxSamples         = 8192;
constexpr int kMaxGeneratedPoints = 262144;
constexpr int kMaxStrokesAdded    = 256;
constexpr int kMaxMultiplier      = 32;
constexpr qint64 kDeadlineMs      = 10000;

struct Sample final {
  TPointD position;
  double tMs      = 0.0;
  double pressure = 1.0;
};

/// One pointer gesture: positions in the engine's coordinates, elapsed
/// milliseconds that never decrease, and pressure when it was given.
struct Gesture final {
  std::vector<Sample> samples;
  bool hasPressure = false;
};

/// The 10 s compute deadline of one request (D-DT-6).
class Deadline final {
public:
  Deadline() { m_timer.start(); }
  /// Throws: Error deadline_exceeded once the deadline has passed.
  void check() const;

private:
  QElapsedTimer m_timer;
};

/// The frozen inline assistance of a stroke (slice B4), ready for the
/// builders. Without assistance `source` is null and `replicators` empty.
struct Assistance final {
  TInputModifier::List replicators;
  std::shared_ptr<TModifierAssistants::FixedSource> source;
  int multiplier = 1;
};

/// Counts the points the modifier chain hands to the engine and refuses a
/// gesture past kMaxGeneratedPoints.
class PointBudget final {
public:
  /// Throws: Error resource_limit past the budget.
  void observe(const TInputManager& manager);
  int count() const { return m_count; }

private:
  int m_count = 0;
};

/// Feed every sample to the input manager as the tools do: a tablet
/// (device 1, pressure) when the gesture has pressure, otherwise a mouse
/// (device 0) with `defaultPressure`; ticks in nanoseconds after a fixed
/// origin, so equal times advance by one native tick.
void feed(TInputManager& manager, const Gesture& gesture,
          double defaultPressure, const Deadline& deadline,
          PointBudget& budget);

/// The vector Brush options of one request, in the tool's units.
struct VectorSettings final {
  int styleId      = 1;
  double minSize   = 0.0;
  double maxSize   = 0.0;
  double accuracy  = 20.0;
  int smoothRadius = 0;
  bool pressure    = false;
  bool breakAngles = false;
  int fluidWidth   = 0;
  int capStyle     = 1;
  int joinStyle    = 1;
  int miterLimit   = 4;
  int paintMode    = 0;  // BrushPaintMode::Mode
  int drawOrder    = 0;  // VectorBrush::DrawOrder
  bool autoClose   = false;
  bool autoFill    = false;
  bool autoGroup   = false;
  int artTarget    = 0;  // ArtLayer::Target
  double pixelSize = 1.0;
  double cameraDpi = 1.0;
  QPainterPath selectionArea;  // paint_selection only
};

struct VectorOutcome final {
  /// Native ids of the strokes the gesture added, in stacking order.
  std::vector<int> addedIds;
  /// The fit error the stroke generator was given, in drawing units.
  double fitError     = 0.0;
  int generatedPoints = 0;
};

/// The strokes the vector Brush fits to one gesture, before any insertion.
struct FittedStrokes final {
  std::vector<std::unique_ptr<TStroke>> strokes;
  double fitError     = 0.0;
  int generatedPoints = 0;
};
/// Fit one gesture as the vector Brush does; `loopWhenSnapped` is the tool's
/// (false for a Frame Range stroke without Auto Close).
FittedStrokes fitVector(const Gesture& gesture, const VectorSettings& settings,
                        const Assistance& assistance, bool loopWhenSnapped,
                        const Deadline& deadline);
/// Insert one fitted stroke as the vector Brush does, limited to
/// `constraint` for Paint Inside and Paint Selection (null: Paint Inside
/// takes the region under the stroke's start). Returns the ids it added.
///
/// Throws:
///   Error: unsupported_geometry when the paint mode cannot paint.
std::vector<int> insertVector(const TVectorImageP& image, TStroke& stroke,
                              const VectorSettings& settings,
                              const QPainterPath* constraint);

/// Paint one gesture into `image` with the vector Brush builder.
///
/// Throws:
///   Error: unsupported_geometry when a paint mode cannot paint (nothing is
///   changed for that reason natively); resource_limit, deadline_exceeded.
VectorOutcome paintVector(const TVectorImageP& image, const Gesture& gesture,
                          const VectorSettings& settings,
                          const Assistance& assistance,
                          const Deadline& deadline);

/// The Toonz raster Brush options of one request, in the tool's units.
struct ToonzRasterSettings final {
  int styleId      = 1;
  double minSize   = 1.0;
  double maxSize   = 1.0;
  double hardness  = 100.0;
  int smoothRadius = 0;
  bool pencil      = false;
  bool pressure    = false;
  int drawOrder    = 0;  // ToonzRasterBrush::DrawOrder
  bool lockAlpha   = false;
};

/// The raster (full-colour) Brush options, without a MyPaint style or tip.
struct FullColorSettings final {
  TPixel32 color    = TPixel32::Black;
  int minSize       = 1;
  int maxSize       = 1;
  double hardness   = 100.0;
  double minOpacity = 100.0;
  double maxOpacity = 100.0;
  bool pressure     = false;
  bool lockAlpha    = false;
};

/// Paint one gesture, its samples in raster pixels from the lower-left
/// corner, into a Toonz raster or RGBA8 drawing. The Toonz raster savebox is
/// then the bounding box of what is drawn, as the tool leaves it with the
/// default preference. Returns the generated point count.
int paintToonzRaster(const TToonzImageP& image, const Gesture& gesture,
                     const ToonzRasterSettings& settings,
                     const Assistance& assistance, const Deadline& deadline);
int paintFullColor(const TRasterImageP& image, const Gesture& gesture,
                   const FullColorSettings& settings,
                   const Assistance& assistance, const Deadline& deadline);

/// The vector Eraser's Normal mode: a disc of `radius` dragged along the
/// samples, throttled by `pixelSize` as the tool throttles by the viewer's.
struct VectorEraseCounts final {
  int removed = 0;  //!< strokes the eraser took out, whole or cut
  int pieces  = 0;  //!< pieces of cut strokes it left
};
VectorEraseCounts eraseVector(const TVectorImageP& image,
                              const Gesture& gesture, double radius,
                              double pixelSize, int selectiveStyle,
                              const Deadline& deadline);
/// The vector Eraser's Polyline mode: the strokes inside the closed polygon,
/// or with `invert` those outside it.
VectorEraseCounts eraseVectorArea(const TVectorImageP& image,
                                  const std::vector<TPointD>& polygon,
                                  bool invert, int selectiveStyle);

/// Selective erasing names its style; 0 erases every style.
struct ToonzEraserSettings final {
  int size           = 10;
  double hardness    = 100.0;
  bool pencil        = false;
  int target         = 0;  // ToonzRasterEraser::Target
  int selectiveStyle = 0;
};
struct FullColorEraserSettings final {
  int size        = 10;
  double hardness = 100.0;
  double opacity  = 100.0;
};
void eraseToonzRaster(const TToonzImageP& image, const Gesture& gesture,
                      const ToonzEraserSettings& settings,
                      const Deadline& deadline);
void eraseFullColor(const TRasterImageP& image, const Gesture& gesture,
                    const FullColorEraserSettings& settings,
                    const Deadline& deadline);

struct ToonzAreaSettings final {
  bool invert        = false;
  bool pencil        = false;
  int target         = 0;
  int selectiveStyle = 0;
};
/// The raster erasers' Polyline mode, the polygon in raster pixels from the
/// lower-left corner.
void eraseToonzRasterArea(const TToonzImageP& image,
                          const std::vector<TPointD>& polygon,
                          const ToonzAreaSettings& settings);
void eraseFullColorArea(const TRasterImageP& image,
                        const std::vector<TPointD>& polygon, bool invert);

/// The closed outline the erasers' Polyline mode makes of a polygon.
TStroke areaOutline(const std::vector<TPointD>& polygon);

}  // namespace BrushEngine
}  // namespace GroundzeroAutomation
