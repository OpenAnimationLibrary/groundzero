#include "tools/vectorbrushbuilder.h"

#include "tools/tool.h"
#include "tools/toolutils.h"
#include "tools/toolhandle.h"
#include "tools/artlayer.h"
#include "tools/vectorpaintclip.h"
#include "tinbetween.h"
#include "trailstamp.h"

#include "toonzqt/imageutils.h"
#include "toonzqt/tselectionhandle.h"
#include "toonzqt/selection.h"

#include "toonz/txsheethandle.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/contouroutline.h"
#include "toonz/stage2.h"

#include "tundo.h"
#include "tstroke.h"
#include "tregion.h"
#include "tpalette.h"
#include "tcolorstyles.h"
#include "historytypes.h"

#include <QMutexLocker>
#include <QObject>
#include <QPainterPath>
#include <QSet>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>

using namespace ToolUtils;
using VectorBrush::closeOpenStroke;
using VectorBrush::DrawOrder;
using VectorBrush::OverAll;
using VectorBrush::paintShapeProblem;
using VectorBrush::PaletteOrder;
using VectorBrush::UnderAll;

//-------------------------------------------------------------------
//
// (Da mettere in libreria) : funzioni che spezzano una stroke
// nei suoi punti angolosi. Lo facciamo specialmente per limitare
// i problemi di fill.
//
//-------------------------------------------------------------------

//
// Split a stroke in n+1 parts, according to n parameter values
// Input:
//      stroke            = stroke to split
//      parameterValues[] = vector of parameters where I want to split the
//      stroke
//                          assert: 0<a[0]<a[1]<...<a[n-1]<1
// Output:
//      strokes[]         = the split strokes
//
// note: stroke is unchanged
//

static void split(TStroke* stroke, const std::vector<double>& parameterValues,
                  std::vector<TStroke*>& strokes) {
  TThickPoint p2;
  std::vector<TThickPoint> points;
  TThickPoint lastPoint = stroke->getControlPoint(0);
  int n                 = parameterValues.size();
  int chunk;
  double t;
  int last_chunk = -1, startPoint = 0;
  double lastLocT = 0;

  for (int i = 0; i < n; i++) {
    points.push_back(lastPoint);  // Add first point of the stroke
    double w =
        parameterValues[i];  // Global parameter. along the stroke 0<=w<=1
    stroke->getChunkAndT(w, chunk,
                         t);  // t: local parameter in the chunk-th quadratic

    if (i == 0)
      startPoint = 1;
    else {
      int indexAfterLastT =
          stroke->getControlPointIndexAfterParameter(parameterValues[i - 1]);
      startPoint = indexAfterLastT;
      if ((indexAfterLastT & 1) && lastLocT != 1) startPoint++;
    }
    int endPoint = 2 * chunk + 1;
    if (lastLocT != 1 && i > 0) {
      if (last_chunk != chunk || t == 1)
        points.push_back(p2);  // If the last local t is not an extreme
                               // add the point p2
    }

    for (int j = startPoint; j < endPoint; j++)
      points.push_back(stroke->getControlPoint(j));

    TThickPoint p, A, B, C;
    p       = stroke->getPoint(w);
    C       = stroke->getControlPoint(2 * chunk + 2);
    B       = stroke->getControlPoint(2 * chunk + 1);
    A       = stroke->getControlPoint(2 * chunk);
    p.thick = A.thick;

    if (last_chunk != chunk) {
      TThickPoint p1 = (1 - t) * A + t * B;
      points.push_back(p1);
      p.thick = p1.thick;
    } else {
      if (t != 1) {
        // If the i-th cut point belong to the same chunk of the (i-1)-th cut
        // point.
        double tInters  = lastLocT / t;
        TThickPoint p11 = (1 - t) * A + t * B;
        TThickPoint p1  = (1 - tInters) * p11 + tInters * p;
        points.push_back(p1);
        p.thick = p1.thick;
      }
    }

    points.push_back(p);

    if (t != 1) p2 = (1 - t) * B + t * C;

    assert(points.size() & 1);

    // Add new stroke
    TStroke* strokeAdd = new TStroke(points);
    strokeAdd->setStyle(stroke->getStyle());
    strokeAdd->outlineOptions() = stroke->outlineOptions();
    strokes.push_back(strokeAdd);

    lastPoint  = p;
    last_chunk = chunk;
    lastLocT   = t;
    points.clear();
  }
  // Add end stroke
  points.push_back(lastPoint);

  if (lastLocT != 1) points.push_back(p2);

  startPoint =
      stroke->getControlPointIndexAfterParameter(parameterValues[n - 1]);
  if ((stroke->getControlPointIndexAfterParameter(parameterValues[n - 1]) &
       1) &&
      lastLocT != 1)
    startPoint++;
  for (int j = startPoint; j < stroke->getControlPointCount(); j++)
    points.push_back(stroke->getControlPoint(j));

  assert(points.size() & 1);
  TStroke* strokeAdd = new TStroke(points);
  strokeAdd->setStyle(stroke->getStyle());
  strokeAdd->outlineOptions() = stroke->outlineOptions();
  strokes.push_back(strokeAdd);
  points.clear();
}

// Compute Parametric Curve Curvature
// By Formula:
// k(t)=(|p'(t) x p''(t)|)/Norm2(p')^3
// p(t) is parametric curve
// Input:
//      dp  = First Derivate.
//      ddp = Second Derivate
// Output:
//      return curvature value.
//      Note: if the curve is a single point (that's dp=0) or it is a straight
//      line (that's ddp=0) return 0

static double curvature(TPointD dp, TPointD ddp) {
  if (dp == TPointD(0, 0))
    return 0;
  else
    return fabs(cross(dp, ddp) / pow(norm2(dp), 1.5));
}

// Find the max curvature points of a stroke.
// Input:
//      stroke.
//      angoloLim =  Value (radians) of the Corner between two tangent vector.
//                   Up this value the two corner can be considered angular.
//      curvMaxLim = Value of the max curvature.
//                   Up this value the point can be considered a max curvature
//                   point.
// Output:
//      parameterValues = vector of max curvature parameter points

static void findMaxCurvPoints(TStroke* stroke, const float& angoloLim,
                              const float& curvMaxLim,
                              std::vector<double>& parameterValues) {
  TPointD tg1, tg2;  // Tangent vectors

  TPointD dp, ddp;  // First and Second derivate.

  parameterValues.clear();
  int cpn = stroke ? stroke->getControlPointCount() : 0;
  for (int j = 2; j < cpn; j += 2) {
    TPointD p0 = stroke->getControlPoint(j - 2);
    TPointD p1 = stroke->getControlPoint(j - 1);
    TPointD p2 = stroke->getControlPoint(j);

    TPointD q = p1 - (p0 + p2) * 0.5;

    // Search corner point
    if (j > 2) {
      tg2 = -p0 + p2 + 2 * q;  // Tangent vector to this chunk at t=0
      double prod_scal =
          tg2 * tg1;  // Inner product between tangent vectors at t=0.
      assert(tg1 != TPointD(0, 0) || tg2 != TPointD(0, 0));
      // Compute corner between two tangent vectors
      double angolo =
          acos(prod_scal / (pow(norm2(tg2), 0.5) * pow(norm2(tg1), 0.5)));

      // Add corner point
      if (angolo > angoloLim) {
        double w = getWfromChunkAndT(stroke, (UINT)(0.5 * (j - 2)),
                                     0);  //  transform lacal t to global t
        parameterValues.push_back(w);
      }
    }
    tg1 = -p0 + p2 - 2 * q;  // Tangent vector to this chunk at t=1

    // End search corner point

    // Search max curvature point
    // Value of t where the curvature function has got an extreme.
    // (Point where first derivate is null)
    double estremo_int = 0;
    double t           = -1;
    if (q != TPointD(0, 0)) {
      t = 0.25 *
          (2 * q.x * q.x + 2 * q.y * q.y - q.x * p0.x + q.x * p2.x -
           q.y * p0.y + q.y * p2.y) /
          (q.x * q.x + q.y * q.y);

      dp  = -p0 + p2 + 2 * q - 4 * t * q;  // First derivate of the curve
      ddp = -4 * q;                        // Second derivate of the curve
      estremo_int = curvature(dp, ddp);

      double h    = 0.01;
      dp          = -p0 + p2 + 2 * q - 4 * (t + h) * q;
      double c_dx = curvature(dp, ddp);
      dp          = -p0 + p2 + 2 * q - 4 * (t - h) * q;
      double c_sx = curvature(dp, ddp);
      // Check the point is a max and not a minimum
      if (estremo_int < c_dx && estremo_int < c_sx) {
        estremo_int = 0;
      }
    }
    double curv_max = estremo_int;

    // Compute curvature at the extreme of interval [0,1]
    // Compute curvature at t=0 (Left extreme)
    dp                = -p0 + p2 + 2 * q;
    double estremo_sx = curvature(dp, ddp);

    // Compute curvature at t=1 (Right extreme)
    dp                = -p0 + p2 - 2 * q;
    double estremo_dx = curvature(dp, ddp);

    // Compare curvature at the extreme of interval [0,1] with the internal
    // value
    double t_ext;
    if (estremo_sx >= estremo_dx)
      t_ext = 0;
    else
      t_ext = 1;
    double maxEstremi = std::max(estremo_dx, estremo_sx);
    if (maxEstremi > estremo_int) {
      t        = t_ext;
      curv_max = maxEstremi;
    }

    // Add max curvature point
    if (t >= 0 && t <= 1 && curv_max > curvMaxLim) {
      double w = getWfromChunkAndT(stroke, (UINT)(0.5 * (j - 2)),
                                   t);  // transform local t to global t
      parameterValues.push_back(w);
    }
    // End search max curvature point
  }
  // Delete duplicate of parameterValues
  // Because some max cuvature point can coincide with the corner point
  if ((int)parameterValues.size() > 1) {
    std::sort(parameterValues.begin(), parameterValues.end());
    parameterValues.erase(
        std::unique(parameterValues.begin(), parameterValues.end()),
        parameterValues.end());
  }
}

namespace {
void getAboveStyleIdSet(int styleId, TPaletteP palette,
                        QSet<int>& aboveStyles) {
  if (!palette) return;
  for (int p = 0; p < palette->getPageCount(); p++) {
    TPalette::Page* page = palette->getPage(p);
    for (int s = 0; s < page->getStyleCount(); s++) {
      int tmpId = page->getStyleId(s);
      if (tmpId == styleId) return;
      if (tmpId != 0) aboveStyles.insert(tmpId);
    }
  }
}
}  // namespace

// Close with one logical seam, not an extra connector with two attachments.
// OT stores the seam twice internally; its Control Point Editor presents and
// edits those coincident endpoints as one point when the stroke is a self-loop.
// Input smoothing and the Accuracy fit have already processed these points.
void VectorBrush::closeOpenStroke(TStroke* stroke) {
  if (!stroke) return;
  if (stroke->getControlPointCount() < 3) return;
  if (stroke->getLength() == 0.0) {
    stroke->setSelfLoop(true);
    return;
  }
  // The editor exposes one anchor per pair of quadratic segments. Supply at
  // least four anchors by exact subdivision, retaining the fitted shape.
  while (stroke->getChunkCount() < 8) {
    const int oldCount = stroke->getChunkCount();
    int longest        = 0;
    for (int i = 1; i < oldCount; ++i)
      if (stroke->getChunk(i)->getLength() >
          stroke->getChunk(longest)->getLength())
        longest = i;
    const double w0 = stroke->getParameterAtControlPoint(2 * longest);
    const double w1 = stroke->getParameterAtControlPoint(2 * longest + 2);
    stroke->insertControlPoints((w0 + w1) * 0.5);
    if (stroke->getChunkCount() == oldCount) break;
  }
  const int count = stroke->getControlPointCount();
  // Adjacent quadratics share the midpoint of their handles for continuous
  // position and thickness derivatives. Only the common endpoint moves.
  const TThickPoint joint =
      (stroke->getControlPoint(1) + stroke->getControlPoint(count - 2)) * 0.5;
  stroke->setControlPoint(0, joint);
  stroke->setControlPoint(count - 1, joint);
  stroke->setSelfLoop(true);
}

static TVectorImageP cloneWithEnteredGroup(const TVectorImageP& image) {
  return image->cloneWithGroupContext();
}

// Snapshot the opt-in operation so split strokes, group membership, fills and
// draw order are restored together. The ordinary brush keeps its existing undo.
class UndoVectorAutoOptions final : public TToolUndo {
  TVectorImageP m_before, m_after;

  void restore(const TVectorImageP& snapshot) const {
    m_level->setFrame(m_frameId, cloneWithEnteredGroup(snapshot));
    TTool::Application* app = TTool::getApplication();
    if (app) {
      TSelection* selection = app->getCurrentSelection()->getSelection();
      if (selection) selection->selectNone();
      app->getCurrentXsheet()->notifyXsheetChanged();
    }
    notifyImageChanged();
  }

public:
  UndoVectorAutoOptions(TXshSimpleLevel* level, const TFrameId& fid,
                        bool createdFrame, bool createdLevel,
                        const TVectorImageP& before, const TVectorImageP& after)
      : TToolUndo(level, fid, createdFrame, createdLevel)
      , m_before(before)
      , m_after(after) {}

  void undo() const override {
    restore(m_before);
    removeLevelAndFrameIfNeeded();
    notifyImageChanged();
  }
  void redo() const override {
    insertLevelAndFrameIfNeeded();
    restore(m_after);
  }
  int getSize() const override {
    size_t size = sizeof(*this);
    for (const TVectorImageP& image : {m_before, m_after}) {
      for (int i = 0; i < image->getStrokeCount(); ++i)
        size += sizeof(TStroke) + image->getStroke(i)->getControlPointCount() *
                                      sizeof(TThickPoint);
      size += image->getRegionCount() * sizeof(TRegion);
    }
    return (int)std::min(size, (size_t)(std::numeric_limits<int>::max)());
  }
  QString getToolName() override { return QString("Vector Brush Tool"); }
  int getHistoryType() override { return HistoryType::BrushTool; }
};

static void addStrokeWithAutoOptions(VectorBrush::InsertSink& sink,
                                     const TVectorImageP& vi, TStroke* stroke,
                                     DrawOrder drawOrder, bool breakAngles,
                                     bool autoFill, bool frameCreated,
                                     bool levelCreated, TXshSimpleLevel* level,
                                     const TFrameId& fid) {
  TVectorImageP before = cloneWithEnteredGroup(vi);

  // Remember the entered-group path using existing strokes. group() can
  // rearrange strokes, so indices are not stable across the operation.
  std::vector<int> enteredGroups;
  while (vi->isInsideGroup() > 0) {
    int index = vi->exitGroup();
    enteredGroups.push_back(vi->getStroke(index)->getId());
  }
  for (auto i = enteredGroups.rbegin(); i != enteredGroups.rend(); ++i)
    vi->enterGroup(vi->getStrokeIndexById(*i));

  std::vector<double> corners;
  std::vector<TStroke*> pieces;
  if (breakAngles) findMaxCurvPoints(stroke, 1, 0.8, corners);
  if (!corners.empty())
    split(stroke, corners, pieces);
  else
    pieces.push_back(new TStroke(*stroke));

  std::vector<int> ids;
  QSet<int> aboveStyles;
  if (drawOrder == PaletteOrder)
    getAboveStyleIdSet(stroke->getStyle(), vi->getPalette(), aboveStyles);
  for (TStroke* piece : pieces) {
    TStroke* added = new TStroke(*piece);
    if (drawOrder == PaletteOrder)
      vi->addStrokeBelow(added, aboveStyles, false);
    else
      vi->addStroke(added, false, drawOrder == UnderAll);
    ids.push_back(added->getId());
    delete piece;
  }

  // Pieces of a single stroke share a style and are inserted contiguously.
  int index = vi->getStrokeCount();
  for (int id : ids) index = std::min(index, vi->getStrokeIndexById(id));
  vi->group(index, (int)ids.size());
  index = vi->getStrokeIndexById(ids.front());
  // Follow the Geometry Tool convention: leave the current group before
  // entering the newly grouped stroke for an isolated fill.
  while (vi->isInsideGroup() > 0) vi->exitGroup();
  if (autoFill && stroke->isSelfLoop() && vi->enterGroup(index)) {
    vi->selectFill(stroke->getBBox().enlarge(1, 1), 0, stroke->getStyle(),
                   false, true, false);
    vi->exitGroup();
  }
  for (auto i = enteredGroups.rbegin(); i != enteredGroups.rend(); ++i)
    vi->enterGroup(vi->getStrokeIndexById(*i));

  vi->findRegions();
  if (sink.recordsUndo())
    sink.addUndo(new UndoVectorAutoOptions(level, fid, frameCreated,
                                           levelCreated, before,
                                           cloneWithEnteredGroup(vi)));
  sink.imageChanged(fid, level);
}

//-------------------------------------------------------------------
//
// Paint Fills and Paint Behind (the "Paint:" option)
//
//-------------------------------------------------------------------

// The largest thickness of the control points of a stroke: 0 for Colour Art.
static double strokeThickness(const TStroke& stroke) {
  double thick = 0.0;
  for (int i = 0; i < stroke.getControlPointCount(); ++i)
    thick = std::max(thick, std::fabs(stroke.getControlPoint(i).thick));
  return thick;
}

// Index of a stroke that bounds the region, or -1 if there is none (a region
// made only of autoclose edges).
static int regionStrokeIndex(const TVectorImage& vi, const TRegion& region) {
  const int count = (int)vi.getStrokeCount();
  for (UINT i = 0; i < region.getEdgeCount(); ++i) {
    const TEdge* edge = region.getEdge(i);
    if (!edge || !edge->m_s) continue;
    if (edge->m_index >= 0 && edge->m_index < count &&
        vi.getStroke(edge->m_index) == edge->m_s)
      return edge->m_index;
    const int index = vi.getStrokeIndex(edge->m_s);
    if (index >= 0) return index;
  }
  return -1;
}

// Fills with style the regions of the group of the closed outline stroke at
// shapeIndex whose inside lies within that outline; with onlyUnfilled the
// regions that already have a fill keep it. As Convert Brush Strokes to
// Outline Shapes does, each region is tested at one of its internal points
// against a polygon sampled along the outline. The nonzero winding rule
// counts the places where the outline overlaps itself (where the two ends of
// a closed brush stroke meet) as inside.
static void fillShapeRegions(TVectorImage& vi, int shapeIndex, int style,
                             bool onlyUnfilled) {
  if (shapeIndex < 0 || shapeIndex >= (int)vi.getStrokeCount()) return;
  const TStroke& outline = *vi.getStroke(shapeIndex);

  const int samples = std::max(64, 8 * outline.getChunkCount());
  std::vector<TPointD> polygon;
  polygon.reserve(samples);
  for (int i = 0; i < samples; ++i)
    polygon.push_back(outline.getPoint((double)i / samples));

  auto winding = [&polygon](const TPointD& p) {
    int w = 0;
    for (size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
      const TPointD &a = polygon[j], &b = polygon[i];
      // > 0 when p is on the left of the edge a -> b
      const double side = (b.x - a.x) * (p.y - a.y) - (p.x - a.x) * (b.y - a.y);
      if (a.y <= p.y) {
        if (b.y > p.y && side > 0) ++w;
      } else if (b.y <= p.y && side < 0)
        --w;
    }
    return w;
  };

  const TRectD bbox = outline.getBBox();
  std::vector<TRegion*> regions;
  for (UINT i = 0; i < vi.getRegionCount(); ++i)
    regions.push_back(vi.getRegion(i));
  while (!regions.empty()) {
    TRegion* region = regions.back();
    regions.pop_back();
    if (!region || !bbox.overlaps(region->getBBox())) continue;
    for (UINT i = 0; i < region->getSubregionCount(); ++i)
      regions.push_back(region->getSubregion(i));
    if (onlyUnfilled && region->getStyle() != 0) continue;
    // Only the regions of the shape's own group: the others are not touched
    const int strokeIndex = regionStrokeIndex(vi, *region);
    if (strokeIndex < 0 || !vi.sameGroup(strokeIndex, shapeIndex)) continue;
    TPointD p;
    if (region->getInternalPoint(p) && winding(p) != 0) region->setStyle(style);
  }
}

// Adds shape (vi takes it) where the paint mode says, among the strokes of
// the group being edited, or of the whole drawing. Returns its index.
static int placePaintShape(TVectorImage& vi, TStroke* shape,
                           BrushPaintMode::Mode mode) {
  const int count = (int)vi.getStrokeCount();
  int begin = 0, end = count;
  if (vi.isInsideGroup() > 0) {
    begin = end = -1;
    for (int i = 0; i < count; ++i)
      if (vi.isEnteredGroupStroke(i)) {
        if (begin < 0) begin = i;
        end = i + 1;
      }
    if (begin < 0) begin = 0, end = count;
  }

  std::vector<double> thicknesses;
  thicknesses.reserve(end - begin);
  for (int i = begin; i < end; ++i)
    thicknesses.push_back(strokeThickness(*vi.getStroke(i)));
  const int wanted = begin + BrushPaintMode::insertionIndex(thicknesses, mode);

  // Added on top first (of the group being edited, if any) as the Brush does,
  // then moved down as Arrange > Send Back does. A place inside another group
  // is not allowed: the nearest place below it is taken, or the nearest one
  // above if there is none below in the group being edited.
  const int shapeId = shape->getId();
  vi.addStroke(shape, false);
  vi.findRegions();
  const int from = vi.getStrokeIndexById(shapeId);
  if (from < 0) return -1;
  if (wanted >= begin && wanted < from) {
    int target = -1;
    for (int t = wanted; t >= begin && target < 0; --t)
      if (vi.canMoveStrokes(from, 1, t)) target = t;
    for (int t = wanted + 1; t < from && target < 0; ++t)
      if (vi.canMoveStrokes(from, 1, t)) target = t;
    if (target >= 0) vi.moveStrokes(from, 1, target);
  }
  return vi.getStrokeIndexById(shapeId);
}

// Paint Fills and Paint Behind: the stroke is replaced by the closed outline
// shape it draws (the shape of Convert Brush Strokes to Outline Shapes, which
// follows the width of every control point), filled with its style and placed
// below the Line Art or at the bottom of the drawing. One undo step, like the
// Auto Group option.
// Unsupported paint never falls back to an unrestricted Normal stroke.
QString VectorBrush::paintShapeProblem(const TVectorImageP& image,
                                       const TStroke& stroke) {
  if (!(strokeThickness(stroke) > 1e-6))
    return QObject::tr("This Paint mode requires a brush with nonzero width.");
  auto* palette = image ? image->getPalette() : nullptr;
  auto* style   = palette && stroke.getStyle() >= 0 &&
                          stroke.getStyle() < palette->getStyleCount()
                      ? palette->getStyle(stroke.getStyle())
                      : nullptr;
  if (!style || !style->isRegionStyle())
    return QObject::tr(
        "The current style cannot fill a vector paint shape. Select a "
        "fill-capable style.");
  if (stroke.getOpacity() != 1.0 || !stroke.getOpacityProfile().empty())
    return QObject::tr(
        "A paint guide must have full stroke opacity. Its palette color may be "
        "transparent. Choose a guide without a stroke opacity envelope.");
  return {};
}

static bool addPaintModeShape(VectorBrush::InsertSink& sink,
                              const TVectorImageP& vi, const TStroke& stroke,
                              BrushPaintMode::Mode mode, bool frameCreated,
                              bool levelCreated, TXshSimpleLevel* level,
                              const TFrameId& fid,
                              const QPainterPath* selectionArea = nullptr) {
  if (!BrushPaintMode::makesShape(mode)) return false;
  const QString problem = paintShapeProblem(vi, stroke);
  if (!problem.isEmpty()) {
    sink.warning(problem);
    return true;
  }

  if (mode == BrushPaintMode::MODE_PAINT_INSIDE ||
      mode == BrushPaintMode::MODE_PAINT_SELECTION) {
    const QPainterPath mask =
        selectionArea ? *selectionArea
        : mode == BrushPaintMode::MODE_PAINT_INSIDE
            ? VectorPaintClip::inside(vi, stroke.getPoint(0))
            : QPainterPath();
    if (mask.isEmpty()) {
      sink.warning(
          mode == BrushPaintMode::MODE_PAINT_INSIDE
              ? QObject::tr("Start Paint Inside in an editable filled region.")
              : QObject::tr(
                    "Select strokes or closed shapes with the Selection tool, "
                    "then return to Brush to use Paint Selection."));
      return true;  // an empty constraint never paints freely
    }
    const QPainterPath clipped =
        VectorPaintClip::outline(stroke).intersected(mask);
    if (clipped.isEmpty()) return true;
    const auto polygons = clipped.toSubpathPolygons();
    // Build an independent paint object before inserting it. Grouping newly
    // added strokes in the live image wraps their inherited ancestors in a
    // new outer group, moving them out of the group the artist is editing.
    TVectorImageP paint = new TVectorImage;
    paint->setPalette(vi->getPalette());
    int firstIndex = -1, count = 0;
    for (const QPolygonF& polygon : polygons) {
      if (polygon.size() < 3) continue;
      std::vector<TThickPoint> points;
      for (const QPointF& point : polygon) {
        TThickPoint p(point.x(), point.y(), 0);
        if (!points.empty()) points.push_back((points.back() + p) * .5);
        points.push_back(p);
      }
      if (points.back() != points.front()) {
        points.push_back((points.back() + points.front()) * .5);
        points.push_back(points.front());
      }
      auto* contour = new TStroke(points);
      contour->setStyle(stroke.getStyle());
      contour->setSelfLoop(true);
      const int id = contour->getId();
      paint->addStroke(contour, false);
      if (firstIndex < 0) firstIndex = paint->getStrokeIndexById(id);
      ++count;
    }
    if (!count) return true;
    // All clipping contours form one independent paint object, so holes do
    // not fill and intersections do not recolor pre-existing regions.
    paint->group(firstIndex, count);
    paint->findRegions();
    std::vector<TRegion*> regions;
    for (UINT i = 0; i < paint->getRegionCount(); ++i)
      regions.push_back(paint->getRegion(i));
    while (!regions.empty()) {
      auto* region = regions.back();
      regions.pop_back();
      for (UINT i = 0; i < region->getSubregionCount(); ++i)
        regions.push_back(region->getSubregion(i));
      const int index = regionStrokeIndex(*paint, *region);
      if (index < 0 || !paint->sameGroup(index, firstIndex)) continue;
      TPointD point;
      region->setStyle(region->getInternalPoint(point) &&
                               clipped.contains(QPointF(point.x, point.y))
                           ? stroke.getStyle()
                           : 0);
    }
    TVectorImageP before = cloneWithEnteredGroup(vi);
    // This overload uses the entered group itself, even when its last object
    // is a more deeply nested sibling. It retains the prepared region fills
    // and inserts above that group's artwork without crossing outer layers.
    vi->mergeImage(std::vector<const TVectorImage*>{paint.getPointer()});
    if (sink.recordsUndo())
      sink.addUndo(new UndoVectorAutoOptions(level, fid, frameCreated,
                                             levelCreated, before,
                                             cloneWithEnteredGroup(vi)));
    sink.imageChanged(fid, level);
    return true;
  }

  std::unique_ptr<TStroke> shape;
  if (stroke.getLength() > 0.0) {
    // A closed stroke (Snap or Auto Close) paints its ring: the outline of the
    // same stroke left open, whose two ends meet.
    TStroke openStroke(stroke);
    openStroke.setSelfLoop(false);
    shape.reset(ContourOutline::makeOutlineStroke(openStroke));
    if (shape) {
      const TRectD box = shape->getBBox();
      if (!(box.getLx() > 0.0 && box.getLy() > 0.0)) shape.reset();
    }
  }
  // Nothing to paint, and nothing to undo unless the frame was just created
  if (!shape && !frameCreated && !levelCreated) return true;

  TVectorImageP before = cloneWithEnteredGroup(vi);
  if (shape) {
    const int index = placePaintShape(*vi, shape.release(), mode);
    vi->findRegions();
    fillShapeRegions(*vi, index, stroke.getStyle(),
                     mode == BrushPaintMode::MODE_PAINT_BEHIND);
  }
  if (sink.recordsUndo())
    sink.addUndo(new UndoVectorAutoOptions(level, fid, frameCreated,
                                           levelCreated, before,
                                           cloneWithEnteredGroup(vi)));
  sink.imageChanged(fid, level);
  return true;
}

void VectorBrush::insertStroke(const TVectorImageP& vi, TStroke* stroke,
                               const InsertOptions& options,
                               TXshSimpleLevel* sl, const TFrameId& id,
                               InsertSink& sink) {
  QMutexLocker lock(vi->getMutex());
  const DrawOrder drawOrder            = options.drawOrder;
  const BrushPaintMode::Mode paintMode = options.paintMode;
  const bool breakAngles               = options.breakAngles;
  const bool autoGroup                 = options.autoGroup;
  const bool autoFill                  = options.autoFill;
  const bool frameCreated              = options.frameCreated;
  const bool levelCreated              = options.levelCreated;
  const QPainterPath* selectionArea    = options.selectionArea;

  std::vector<double> corners;
  std::vector<TStroke*> strokes;

  const float angoloLim =
      1;  // Value (radians) of the Corner between two tangent vector.
          // Up this value the two corner can be considered angular.
  const float curvMaxLim = 0.8;  // Value of the max curvature.
  // Up this value the point can be considered a max curvature point.

  findMaxCurvPoints(stroke, angoloLim, curvMaxLim, corners);
  // Paint Fills and Paint Behind replace the stroke with its filled shape,
  // whatever the Draw Order, Break, Auto Group and Auto Fill options say
  if (BrushPaintMode::makesShape(paintMode) &&
      addPaintModeShape(sink, vi, *stroke, paintMode, frameCreated,
                        levelCreated, sl, id, selectionArea))
    return;
  if (autoGroup) {
    addStrokeWithAutoOptions(sink, vi, stroke, drawOrder, breakAngles, autoFill,
                             frameCreated, levelCreated, sl, id);
    return;
  }
  if (!corners.empty()) {
    if (breakAngles)
      split(stroke, corners, strokes);
    else
      strokes.push_back(new TStroke(*stroke));

    int n = strokes.size();

    sink.beginUndoBlock();
    for (int i = 0; i < n; i++) {
      std::vector<TFilledRegionInf>* fillInformation =
          new std::vector<TFilledRegionInf>;
      ImageUtils::getFillingInformationOverlappingArea(vi, *fillInformation,
                                                       stroke->getBBox());
      TStroke* str = new TStroke(*strokes[i]);
      switch (drawOrder) {
      default:
      case OverAll:
        vi->addStroke(str, true, false);
        break;
      case UnderAll:
        vi->addStroke(str, true, false);
        break;
      case PaletteOrder:
        QSet<int> aboveStyles;
        getAboveStyleIdSet(str->getStyle(), vi->getPalette(), aboveStyles);
        vi->addStrokeBelow(str, aboveStyles);
        break;
      }
      // Undo removes later splits before retiring the drawing; redo creates it
      // first.
      if (sink.recordsUndo())
        sink.addUndo(
            new UndoPencil(str, fillInformation, sl, id, i == 0 && frameCreated,
                           i == 0 && levelCreated, autoGroup, autoFill));
      else
        delete fillInformation;
    }
    sink.endUndoBlock();
  } else {
    std::vector<TFilledRegionInf>* fillInformation =
        new std::vector<TFilledRegionInf>;
    ImageUtils::getFillingInformationOverlappingArea(vi, *fillInformation,
                                                     stroke->getBBox());
    TStroke* str = new TStroke(*stroke);
    switch (drawOrder) {
    default:
    case OverAll:
      vi->addStroke(str, true, false);
      break;
    case UnderAll:
      vi->addStroke(str, true, true);
      break;
    case PaletteOrder:
      QSet<int> aboveStyles;
      getAboveStyleIdSet(str->getStyle(), vi->getPalette(), aboveStyles);
      vi->addStrokeBelow(str, aboveStyles);
      break;
    }

    if (sink.recordsUndo())
      sink.addUndo(new UndoPencil(str, fillInformation, sl, id, frameCreated,
                                  levelCreated, autoGroup, autoFill));
    else
      delete fillInformation;
  }

  if (autoGroup && stroke->isSelfLoop()) {
    int index = vi->getStrokeCount() - 1;
    vi->group(index, 1);
    if (autoFill) {
      // to avoid filling other strokes, I enter into the new stroke group
      int currentGroup = vi->exitGroup();
      vi->enterGroup(index);
      vi->selectFill(stroke->getBBox().enlarge(1, 1), 0, stroke->getStyle(),
                     false, true, false);
      if (currentGroup != -1)
        vi->enterGroup(currentGroup);
      else
        vi->exitGroup();
    }
  }

  // Update regions. It will call roundStroke() in
  // TVectorImage::Imp::findIntersections().
  // roundStroke() will slightly modify all the stroke positions.
  // It is needed to update information for Fill Check.
  vi->findRegions();

  for (int k = 0; k < (int)strokes.size(); k++) delete strokes[k];
  strokes.clear();

  sink.imageChanged(id, sl);
}

//=============================================================================
//
// Gesture
//
//-----------------------------------------------------------------------------

namespace {

double computeThickness(double pressure,
                        const VectorBrush::PointSettings& settings) {
  // Colour Art strokes, like motion paths, have no thickness
  if (settings.motionPath || settings.artTarget == ArtLayer::TARGET_COLOUR_ART)
    return 0.0;
  if (!settings.pressure) return settings.maxSize * 0.5;
  double t      = pressure * pressure * pressure;
  double thick0 = settings.minSize;
  double thick1 = settings.maxSize;
  if (thick1 < 0.0001) thick0 = thick1 = 0.0;
  return (thick0 + (thick1 - thick0) * t) * 0.5;
}

}  // namespace

VectorBrush::Gesture::Gesture(GestureOwner& owner, TTimerTicks firstTicks)
    : m_owner(owner), m_manager(firstTicks) {
  m_manager.setHandler(this);
  m_modifierLine               = new TModifierLine();
  m_modifierTangents           = new TModifierTangents();
  m_modifierAssistants         = new TModifierAssistants();
  m_modifierSegmentation       = new TModifierSegmentation();
  m_modifierSmoothSegmentation = new TModifierSegmentation(TPointD(1, 1), 3);
  for (int i = 0; i < 3; ++i) m_modifierSmooth[i] = new TModifierSmooth();
  m_modifierSimplify = new TModifierSimplify();
#ifndef NDEBUG
  m_modifierTest = new TModifierTest();
#endif

  m_manager.addModifier(TInputModifierP(m_modifierAssistants.getPointer()));
}

void VectorBrush::Gesture::setup(const GestureSetup& setup) {
  m_pixelSize                     = setup.pixelSize;
  m_cameraDpi                     = setup.cameraDpi;
  const int smoothRadius          = setup.smoothRadius;
  m_modifierAssistants->magnetism = setup.assistants ? 1 : 0;
  m_fluidParams                   = FluidWidth::Params(setup.fluidWidth);
  m_fluidActive                   = setup.fluidWidth > 0;
  m_modifierSegmentation->setStep(TPointD(m_pixelSize, m_pixelSize));
  m_modifierSmoothSegmentation->setStep(
      TPointD(2 * m_pixelSize, 2 * m_pixelSize));
  m_modifierSimplify->step = 2 * m_pixelSize;
  m_manager.drawPreview    = false;

  m_modifierReplicate = setup.replicators;

  m_manager.clearModifiers();
  m_manager.addModifier(TInputModifierP(m_modifierTangents.getPointer()));
  if (smoothRadius > 0) {
    m_manager.addModifier(
        TInputModifierP(m_modifierSmoothSegmentation.getPointer()));
    for (int i = 0; i < 3; ++i) {
      m_modifierSmooth[i]->radius = smoothRadius;
      m_manager.addModifier(TInputModifierP(m_modifierSmooth[i].getPointer()));
    }
  }
  m_manager.addModifier(TInputModifierP(m_modifierAssistants.getPointer()));
#ifndef NDEBUG
  m_manager.addModifier(TInputModifierP(m_modifierTest.getPointer()));
#endif
  m_manager.addModifiers(m_modifierReplicate);
  m_manager.addModifier(TInputModifierP(m_modifierSegmentation.getPointer()));
  m_manager.addModifier(TInputModifierP(m_modifierSimplify.getPointer()));
}

void VectorBrush::Gesture::useStraightLine() {
  m_modifierAssistants->magnetism = 0;
  // A straight line has only its two end points, so it keeps one width.
  m_fluidActive = false;
  m_manager.clearModifiers();
  m_manager.addModifier(TInputModifierP(m_modifierLine.getPointer()));
  m_manager.addModifier(TInputModifierP(m_modifierAssistants.getPointer()));
  m_manager.addModifiers(m_modifierReplicate);
  m_manager.addModifier(TInputModifierP(m_modifierSegmentation.getPointer()));
  m_manager.addModifier(TInputModifierP(m_modifierSimplify.getPointer()));
  m_manager.drawPreview = true;
}

void VectorBrush::Gesture::inputMouseMove(const TPointD& position,
                                          const TInputState& state) {
  m_owner.gestureHover(position, state);
}

void VectorBrush::Gesture::inputSetBusy(bool busy) {
  m_owner.gestureBusy(busy);
}

void VectorBrush::Gesture::inputInvalidateRect(const TRectD& bounds) {
  m_owner.gestureInvalidate(bounds);
}

void VectorBrush::Gesture::setAssistantSource(
    const std::shared_ptr<const TModifierAssistants::Source>& source) {
  m_modifierAssistants->source = source;
}

void VectorBrush::Gesture::inputPaintTracks(const TTrackList& tracks) {
  if (tracks.empty()) return;
  const PointSettings settings = m_owner.gestureSettings();

  TRectD changed;

  size_t count = settings.motionPath ? 1 : tracks.size();
  // Fluid Width: the speed history is kept per track, point by point, in step
  // with the stroke generators (a new stroke starts with empty m_tracks).
  const bool fluid = m_fluidActive && !settings.motionPath;
  if (m_tracks.empty()) m_fluidFilters.clear();
  m_tracks.resize(count);
  if (fluid) m_fluidFilters.resize(count);
  const double fluidUnit = m_pixelSize > 1e-9 ? m_pixelSize : 1.0;
  for (size_t i = 0; i < count; ++i) {
    const TTrack& track  = *tracks[i];
    StrokeGenerator& gen = m_tracks[i];

    while (track.pointsRemoved) {
      gen.pop();
      if (fluid) m_fluidFilters[i].pop();
      --track.pointsRemoved;
    }

    while (track.pointsAdded) {
      const TTrackPoint& p = track.current();
      double t             = computeThickness(p.pressure, settings);
      // thinner where the pen moves fast; speed is measured in screen pixels
      if (fluid)
        t *=
            m_fluidFilters[i].push(p.time, p.length / fluidUnit, m_fluidParams);
      gen.add(TThickPoint(p.position, t * Stage::inch / m_cameraDpi), 0);
      --track.pointsAdded;
    }

    bool loop = settings.selfSnapped && track.fixedFinished() &&
                !track.empty() &&
                areAlmostEqual(track.front().position, track.back().position);
    gen.setLoop(loop);

    changed += gen.getLastModifiedRegion();
  }

  m_owner.gesturePainted(changed, tracks.front()->current().position);
}

void VectorBrush::Gesture::removeEmptyTracks() {
  for (std::vector<StrokeGenerator>::iterator i = m_tracks.begin();
       i != m_tracks.end();)
    if (i->isEmpty())
      i = m_tracks.erase(i);
    else
      ++i;
}

std::vector<TStroke*> VectorBrush::Gesture::makeStrokes(const FitOptions& fit) {
  std::vector<TStroke*> strokes;
  strokes.reserve(m_tracks.size());
  for (std::vector<StrokeGenerator>::iterator i = m_tracks.begin();
       i != m_tracks.end(); ++i) {
    StrokeGenerator& track = *i;

    track.filterPoints();
    double error      = 30.0 / (1 + 0.5 * fit.accuracy) * m_pixelSize;
    TStroke* stroke   = track.makeStroke(error);
    bool isClickStamp = false;

    // Promote only newly drawn point-like Trails, not ordinary brush dots,
    // motion paths, Frame Range endpoints, or any nonzero-length drag.
    if (fit.trailClickStamp && stroke->getLength() == 0.0) {
      std::vector<TThickPoint> points;
      stroke->getControlPoints(points);
      std::array<TThickPoint, 5> carrier;
      if (TrailStamp::makeClickCarrier(points, carrier)) {
        stroke->reshape(carrier.data(), int(carrier.size()));
        // Snap can flag a stationary click as self-snapped. The carrier must
        // remain open; closing it would remove its directional extent.
        track.setLoop(false);
        isClickStamp = true;
      }
    }

    stroke->setStyle(fit.styleId);
    ArtLayer::applyTarget(fit.artTarget, *stroke);

    TStroke::OutlineOptions& options = stroke->outlineOptions();
    options.m_capStyle               = fit.capStyle;
    options.m_joinStyle              = fit.joinStyle;
    options.m_miterUpper             = fit.miterLimit;
    if (fit.trailActive) {
      options.m_patternFrameOffset = fit.trailOffset;
      options.m_patternFrameStep   = fit.trailStep;
    }

    // A stroke of one chunk is what the Tape tool makes, and autoclose
    // recognizes it by that: give the Brush's stroke a second chunk.
    if (stroke->getControlPointCount() == 3 &&
        stroke->getControlPoint(0) != stroke->getControlPoint(2))
      stroke->insertControlPoints(0.5);

    // Keep the single-click carrier open even when Auto Close is enabled.
    if (!isClickStamp) {
      if (fit.loopWhenSnapped && track.getLoop()) stroke->setSelfLoop(true);
      if (fit.autoClose) closeOpenStroke(stroke);
    }

    strokes.push_back(stroke);
  }
  return strokes;
}

//=============================================================================
//
// Frame Range
//
//-----------------------------------------------------------------------------

VectorBrush::RangeProblem VectorBrush::planFrameRange(
    const RangeRequest& request, std::vector<RangeStroke>& plan) {
  plan.clear();
  RangeProblem problem;
  TFrameId firstFrameId = request.firstFid, lastFrameId = request.lastFid;
  const TStroke *firstStroke = request.firstStroke,
                *lastStroke  = request.lastStroke;
  bool drawFirstStroke = request.drawFirst, drawLastStroke = request.drawLast;
  if (firstFrameId > lastFrameId) {
    std::swap(firstFrameId, lastFrameId);
    std::swap(firstStroke, lastStroke);
    std::swap(drawFirstStroke, drawLastStroke);
  }
  TVectorImageP firstImage = new TVectorImage, lastImage = new TVectorImage;
  firstImage->addStroke(new TStroke(*firstStroke), false);
  lastImage->addStroke(new TStroke(*lastStroke), false);
  if (request.autoClose) {
    closeOpenStroke(firstImage->getStroke(0));
    closeOpenStroke(lastImage->getStroke(0));
  }
  const std::vector<TFrameId>& allFids = request.levelFids;
  auto begin = std::lower_bound(allFids.begin(), allFids.end(), firstFrameId);
  auto end   = std::upper_bound(begin, allFids.end(), lastFrameId);
  if (begin == end || *begin != firstFrameId || *(end - 1) != lastFrameId) {
    problem.kind = RangeProblem::Unplannable;
    return problem;
  }
  const int count                      = int(end - begin);
  const BrushPaintMode::Mode paintMode = request.paintMode;
  std::vector<RangeStroke> planned;
  // Resolve every destination before editing any of them. No scene frame
  // switching is needed: explicit level/frame IDs also keep undo correct
  // when an exposure row differs from its drawing number.
  try {
    for (int i = 0; i < count; ++i) {
      const auto fid = *(begin + i);
      if ((fid == firstFrameId && !drawFirstStroke) ||
          (fid == lastFrameId && !drawLastStroke))
        continue;
      const double t = count > 1 ? double(i) / (count - 1) : 0.;
      double amount  = t;
      switch (request.interpolation) {
      case 2:
        amount = t * (2 - t);
        break;
      case 3:
        amount = t * t;
        break;
      case 4:
        amount = t * t * (3 - 2 * t);
        break;
      }
      TVectorImageP tween =
          t == 0   ? firstImage
          : t == 1 ? lastImage
                   : TInbetween(firstImage, lastImage).tween(amount);
      TVectorImageP image = request.image(fid);
      if (!image || !tween || tween->getStrokeCount() != 1) {
        problem.kind = RangeProblem::Unplannable;
        return problem;
      }
      RangeStroke entry{
          fid,
          image,
          std::shared_ptr<TStroke>(new TStroke(*tween->getStroke(0))),
          {}};
      if (request.autoClose) closeOpenStroke(entry.stroke.get());
      if (BrushPaintMode::makesShape(paintMode)) {
        const QString shape = paintShapeProblem(image, *entry.stroke);
        if (!shape.isEmpty()) {
          problem.kind   = RangeProblem::PaintShape;
          problem.detail = shape;
          return problem;
        }
      }
      if (paintMode == BrushPaintMode::MODE_PAINT_INSIDE) {
        entry.constraint =
            VectorPaintClip::inside(image, entry.stroke->getPoint(0));
        if (entry.constraint.isEmpty()) {
          problem.kind = RangeProblem::PaintInside;
          return problem;
        }
      } else if (paintMode == BrushPaintMode::MODE_PAINT_SELECTION) {
        entry.constraint = request.selectionArea(image);
        if (entry.constraint.isEmpty()) {
          problem.kind = RangeProblem::PaintSelection;
          return problem;
        }
      }
      planned.push_back(std::move(entry));
    }
  } catch (const std::exception& error) {
    problem.kind   = RangeProblem::Generation;
    problem.detail = QString::fromUtf8(error.what());
    return problem;
  }
  plan.swap(planned);
  return problem;
}
