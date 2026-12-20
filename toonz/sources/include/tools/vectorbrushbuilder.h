#pragma once

#ifndef VECTORBRUSHBUILDER_H
#define VECTORBRUSHBUILDER_H

// The vector Brush without the editor around it: what the tool does with a
// pointer gesture, taking as arguments what the tool reads from the viewer,
// the clock, the preferences and the application.

#include "tcommon.h"
#include "tfilepath.h"
#include "tvectorimage.h"
#include "tools/brushpaintmode.h"
#include "tools/artlayer.h"
#include "tools/fluidwidth.h"
#include "tools/inputmanager.h"
#include "tools/modifiers/modifierline.h"
#include "tools/modifiers/modifiertangents.h"
#include "tools/modifiers/modifierassistants.h"
#include "tools/modifiers/modifiersegmentation.h"
#include "tools/modifiers/modifiersimplify.h"
#include "tools/modifiers/modifiersmooth.h"
#ifndef NDEBUG
#include "tools/modifiers/modifiertest.h"
#endif
#include "toonz/strokegenerator.h"

#include <QPainterPath>
#include <QString>

#include <functional>
#include <memory>
#include <vector>

#undef DVAPI
#undef DVVAR
#ifdef TNZTOOLS_EXPORTS
#define DVAPI DV_EXPORT_API
#define DVVAR DV_EXPORT_VAR
#else
#define DVAPI DV_IMPORT_API
#define DVVAR DV_IMPORT_VAR
#endif

class QPainterPath;
class TStroke;
class TTool;
class TUndo;
class TXshSimpleLevel;

namespace VectorBrush {

//! The "Draw Order" option, in the order of its values.
enum DrawOrder { OverAll = 0, UnderAll, PaletteOrder };

//! What an insertion hands back to its caller instead of reaching for the
//! undo manager, the current tool and the warning dialog. The editor's Brush
//! passes them on; a caller without an editor decides what to do with them.
class InsertSink {
public:
  virtual ~InsertSink() {}
  //! Whether the insertion makes undo objects. They are the editor's: they
  //! read the application's current column and frame when they are made. A
  //! caller without an editor returns false and gets none.
  virtual bool recordsUndo() const { return true; }
  //! \b undo is owned by the sink from here on.
  virtual void addUndo(TUndo* undo)                                      = 0;
  virtual void beginUndoBlock()                                          = 0;
  virtual void endUndoBlock()                                            = 0;
  virtual void imageChanged(const TFrameId& fid, TXshSimpleLevel* level) = 0;
  //! A paint mode could not paint; nothing was changed for that reason.
  virtual void warning(const QString& message) = 0;
};

//! The Brush options that decide where and as what a stroke is inserted.
struct InsertOptions {
  DrawOrder drawOrder            = OverAll;
  BrushPaintMode::Mode paintMode = BrushPaintMode::MODE_NORMAL;
  bool breakAngles               = false;
  bool autoGroup                 = false;
  bool autoFill                  = false;
  //! The drawing, or its level, was created for this stroke: undoing the
  //! stroke removes it again.
  bool frameCreated = false;
  bool levelCreated = false;
  //! The area Paint Inside and Paint Selection are limited to. Paint Inside
  //! takes the region under the start of the stroke when it is null; Paint
  //! Selection paints nothing without it.
  const QPainterPath* selectionArea = nullptr;
};

//! Inserts a fitted stroke in \b image, the drawing \b fid of \b level, as
//! the vector Brush does: split at sharp corners, placed by draw order, or
//! turned into a filled shape by a paint mode, grouped and filled by the Auto
//! options. \b stroke stays the caller's.
DVAPI void insertStroke(const TVectorImageP& image, TStroke* stroke,
                        const InsertOptions& options, TXshSimpleLevel* level,
                        const TFrameId& fid, InsertSink& sink);

//! Closes a stroke as the Auto Close option does.
DVAPI void closeOpenStroke(TStroke* stroke);

//! Why a paint mode cannot turn \b stroke into a shape in \b image; empty if
//! it can.
DVAPI QString paintShapeProblem(const TVectorImageP& image,
                                const TStroke& stroke);

//-----------------------------------------------------------------------------

//! What turns a point of a gesture into a point of a stroke. The gesture asks
//! its owner for it at every point, as the tool read its options at every
//! point.
struct PointSettings {
  double minSize = 1, maxSize = 5;    //!< the Size option, in camera pixels
  bool pressure              = true;  //!< the Pressure option
  ArtLayer::Target artTarget = ArtLayer::TARGET_OFF;
  bool motionPath  = false;  //!< a motion path is drawn: one track, no width
  bool selfSnapped = false;  //!< the pointer is snapped to the first point
};

//! Whoever a gesture belongs to: the editor's Brush, or a caller without an
//! editor.
class GestureOwner {
public:
  virtual ~GestureOwner() {}
  virtual PointSettings gestureSettings() const = 0;
  //! Painting begins (true) or all tracks are finished (false).
  virtual void gestureBusy(bool busy) = 0;
  //! Points were added: \b changed is what the stroke generators changed,
  //! \b position the last point of the first track.
  virtual void gesturePainted(const TRectD& changed,
                              const TPointD& position) = 0;
  virtual void gestureHover(const TPointD& position, const TInputState& state) {
  }
  virtual void gestureInvalidate(const TRectD& bounds) {}
};

//! What the tool read from the viewer, the scene and its options when a
//! stroke was about to start.
struct GestureSetup {
  double pixelSize = 1;     //!< length of a viewer pixel in drawing units
  double cameraDpi = 1;     //!< of the scene camera: sizes are in its pixels
  int smoothRadius = 0;     //!< the rounded Smooth option
  bool assistants  = true;  //!< the Assistants option
  int fluidWidth   = 0;     //!< the Fluid Width option
  TInputModifier::List replicators;  //!< of the scene, when assistants is on
};

//! What the tool read when it turned the tracks of a gesture into strokes.
struct FitOptions {
  double accuracy            = 20;  //!< the Accuracy option
  int styleId                = 1;
  ArtLayer::Target artTarget = ArtLayer::TARGET_OFF;
  int capStyle = 1, joinStyle = 1, miterLimit = 4;
  //! A stroke without length becomes the carrier of one Trail stamp.
  bool trailClickStamp = false;
  bool trailActive     = false;  //!< set the Trail pattern offset and step
  int trailOffset = 0, trailStep = 0;
  bool loopWhenSnapped = true;   //!< a self-snapped track makes a closed stroke
  bool autoClose       = false;  //!< the Auto Close option, unless bypassed
};

//! A pointer gesture of the vector Brush: the input modifiers the points go
//! through, the stroke generators they feed and the fit that makes strokes of
//! them. Events are given to manager() with their time in timer ticks.
class DVAPI Gesture final : public TInputHandler {
public:
  //! \b firstTicks is the time before the first event.
  Gesture(GestureOwner& owner, TTimerTicks firstTicks);

  TInputManager& manager() { return m_manager; }
  const TInputManager& manager() const { return m_manager; }

  //! Builds the modifier chain of a freehand stroke.
  void setup(const GestureSetup& setup);
  //! Replaces the chain by the one of a straight line (Shift at the press).
  void useStraightLine();
  //! Where the Assistants option finds its guidelines: the scene of a tool
  //! (TModifierAssistants::ToolSource) or drawings given by the caller
  //! (FixedSource). Without one no guideline is found.
  void setAssistantSource(
      const std::shared_ptr<const TModifierAssistants::Source>& source);

  //! The viewer pixel size the fit and Fluid Width use. setup() sets it; the
  //! tool also follows the viewer whenever it draws.
  void setPixelSize(double pixelSize) { m_pixelSize = pixelSize; }
  double pixelSize() const { return m_pixelSize; }
  double cameraDpi() const { return m_cameraDpi; }

  //! The stroke generator of each track of the gesture.
  std::vector<StrokeGenerator>& tracks() { return m_tracks; }
  void removeEmptyTracks();
  //! Fits a stroke to each track. The strokes are the caller's.
  std::vector<TStroke*> makeStrokes(const FitOptions& options);

  void inputMouseMove(const TPointD& position,
                      const TInputState& state) override;
  void inputSetBusy(bool busy) override;
  void inputPaintTracks(const TTrackList& tracks) override;
  void inputInvalidateRect(const TRectD& bounds) override;

private:
  GestureOwner& m_owner;
  TInputManager m_manager;
  TSmartPointerT<TModifierLine> m_modifierLine;
  TSmartPointerT<TModifierTangents> m_modifierTangents;
  TSmartPointerT<TModifierAssistants> m_modifierAssistants;
  TSmartPointerT<TModifierSegmentation> m_modifierSegmentation;
  TSmartPointerT<TModifierSegmentation> m_modifierSmoothSegmentation;
  TSmartPointerT<TModifierSmooth> m_modifierSmooth[3];
  TSmartPointerT<TModifierSimplify> m_modifierSimplify;
#ifndef NDEBUG
  TSmartPointerT<TModifierTest> m_modifierTest;
#endif
  TInputModifier::List m_modifierReplicate;

  // Fluid Width: speed sensitive thickness. The filters keep the speed
  // history of each track, in step with m_tracks.
  FluidWidth::Params m_fluidParams;
  bool m_fluidActive = false;
  std::vector<FluidWidth::Filter> m_fluidFilters;

  std::vector<StrokeGenerator> m_tracks;
  double m_pixelSize = 0;
  double m_cameraDpi = 0;
};

//-----------------------------------------------------------------------------

//! One drawing of a Frame Range stroke: the stroke to insert in it and, for
//! Paint Inside and Paint Selection, the area it is limited to.
struct RangeStroke {
  TFrameId fid;
  TVectorImageP image;
  std::shared_ptr<TStroke> stroke;
  QPainterPath constraint;
};

//! What the tool reads to plan a Frame Range stroke.
struct RangeRequest {
  TFrameId firstFid, lastFid;
  const TStroke* firstStroke = nullptr;
  const TStroke* lastStroke  = nullptr;
  bool drawFirst = true, drawLast = true;
  //! Level order, or the selected scene exposures in gesture order.
  std::vector<TFrameId> levelFids;
  //! The Range option: 1 linear, 2 ease in, 3 ease out, 4 ease in/out.
  int interpolation = 1;
  bool autoClose    = false;  //!< the Auto Close option, unless bypassed
  BrushPaintMode::Mode paintMode = BrushPaintMode::MODE_NORMAL;
  //! The drawing \b fid, for editing.
  std::function<TVectorImageP(const TFrameId& fid)> image;
  //! Paint Selection's mask in a destination drawing.
  std::function<QPainterPath(const TVectorImageP& image)> selectionArea;
  bool exposureOrder = false;
};

//! Why a Frame Range stroke was not planned.
struct RangeProblem {
  enum Kind {
    None,            //!< planned
    Unplannable,     //!< a drawing or an interpolated stroke is missing
    PaintShape,      //!< detail: paintShapeProblem()
    PaintInside,     //!< a stroke does not start in an editable filled region
    PaintSelection,  //!< a destination has no selection mask
    Generation       //!< detail: what the interpolation threw
  };
  Kind kind = None;
  QString detail;
};

//! Plans every destination of a Frame Range stroke, from the first drawing
//! to the last in level order, before any of them is changed: the stroke
//! interpolated for it with the Range curve, closed by Auto Close, and the
//! area a constrained paint mode is limited to. \b plan is empty unless the
//! returned problem is None.
DVAPI RangeProblem planFrameRange(const RangeRequest& request,
                                  std::vector<RangeStroke>& plan);

}  // namespace VectorBrush

#endif  // VECTORBRUSHBUILDER_H
