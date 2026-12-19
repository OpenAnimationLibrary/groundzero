#pragma once

#ifndef TOONZRASTERBRUSHBUILDER_H
#define TOONZRASTERBRUSHBUILDER_H

// The Toonz raster Brush without the editor around it: what the tool does
// with a pointer gesture, taking as arguments what the tool reads from the
// clock, the current level, the palette and its options.

#include "tcommon.h"
#include "tgeometry.h"
#include "tpalette.h"
#include "ttoonzimage.h"
#include "tools/inputmanager.h"
#include "tools/modifiers/modifierassistants.h"
#include "toonz/mypaint.h"

#include <QRadialGradient>
#include <QSet>

#include <memory>

#undef DVAPI
#undef DVVAR
#ifdef TNZTOOLS_EXPORTS
#define DVAPI DV_EXPORT_API
#define DVVAR DV_EXPORT_VAR
#else
#define DVAPI DV_IMPORT_API
#define DVVAR DV_IMPORT_VAR
#endif

class MyPaintTip;
class TTileSetCM32;
class TTool;

namespace ToonzRasterBrush {

//! The three ways the Brush paints a Toonz raster drawing.
enum Engine {
  MyPaintEngine,  //!< a MyPaint style or a sampled tip
  PencilEngine,   //!< the Pencil option, or Hardness 100
  BlurredEngine   //!< any other Hardness
};

//! The "Draw Order" option, in the order of its values.
enum DrawOrder { OverAll = 0, UnderAll, PaletteOrder };

//! What a MyPaint brush set to erase removes, in the order of the option.
enum EraserMode { EraseLines = 0, EraseAreas, EraseLinesAndAreas };

//! The styles that come before \b styleId in the pages of \b palette: what
//! Palette Order keeps a stroke below.
DVAPI void aboveStyleIds(int styleId, const TPaletteP& palette,
                         QSet<int>& aboveStyles);

//! What the tool read when painting began.
struct Start {
  TToonzImageP image;  //!< the drawing: its raster is saved for the undo
  int styleId   = 1;
  Engine engine = BlurredEngine;
  //! MyPaintEngine: the brush of the style, or null for the default brush.
  const mypaint::Brush* styleBrush = nullptr;
  double modifierSize              = 0;      //!< the Size option of that style
  bool modifierEraser              = false;  //!< the Eraser option
  EraserMode eraserMode            = EraseLines;
  //! PencilEngine: the Pencil option is on (off: Hardness 100, antialiased).
  bool realPencil = false;
  // A gesture owns its mask even when the tool selection changes.
  std::shared_ptr<const MyPaintTip> tip;
  double tipMinSize = 1, tipMaxSize = 5, tipHardness = 100;
};

//! What the tool read at every point of a gesture.
struct PointSettings {
  TToonzImageP image;  //!< the drawing painted on
  //! Added to the position: the tool moves it half a pixel where the drawing
  //! has an even size, so that the cursor stays centred on a pixel.
  TPointD offset;
  double minSize = 1, maxSize = 5;  //!< the Size option, in pixels
  bool pressure       = true;       //!< the Pressure option
  DrawOrder drawOrder = OverAll;
  bool lockAlpha      = false;
  QRadialGradient brushPad;  //!< BlurredEngine: made of Size and Hardness
};

//! Whoever a gesture belongs to: the editor's Brush, or a caller without an
//! editor.
class GestureOwner {
public:
  virtual ~GestureOwner() {}
  virtual PointSettings gestureSettings() = 0;
  //! The drawing the work and backup rasters are refreshed from, asked for
  //! whenever they grow.
  virtual TToonzImageP gestureSourceImage() = 0;
  //! Painting begins (true) or all tracks are finished (false).
  virtual void gestureBusy(bool busy) = 0;
  //! A point was painted at \b paintedAt (\b position with the offset):
  //! \b changed is what it changed, in the coordinates of the positions.
  virtual void gesturePainted(const TRectD& changed, const TPointD& paintedAt,
                              const TPointD& position, bool firstTrack) {}
  virtual void gestureHover(const TPointD& position, const TInputState& state) {
  }
  virtual void gestureInvalidate(const TRectD& bounds) {}
};

//! What the tool read from its options when a stroke was about to start.
struct GestureSetup {
  int smoothRadius = 0;              //!< the Smooth option
  bool assistants  = true;           //!< the Assistants option
  TInputModifier::List replicators;  //!< of the scene, when assistants is on
};

//! A pointer gesture of the Toonz raster Brush: the input modifiers the
//! points go through and the engine that paints them. Events are given to
//! manager() with their time in timer ticks.
//!
//! The owner answers gestureBusy(true) with setActive(true) and begin(), and
//! gestureBusy(false) with takeTiles() and end().
class DVAPI Gesture final : public TInputHandler {
public:
  //! \b firstTicks is the time before the first event.
  Gesture(GestureOwner& owner, TTimerTicks firstTicks);
  ~Gesture();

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

  //! Points are painted only while the gesture is active.
  bool active() const;
  void setActive(bool active);

  //! Makes the work and backup rasters fit the raster of \b image. They are
  //! kept from one gesture to the next.
  void prepareRasters(const TToonzImageP& image);
  void releaseRasters();

  //! Starts saving what the gesture changes and sets up the engine. The
  //! rasters must have been prepared.
  void begin(const Start& start);
  //! Stops saving and hands over what was saved, and in \b affected the
  //! rectangle the gesture painted in. The tiles are the caller's.
  TTileSetCM32* takeTiles(TRect& affected);
  //! Forgets the engine and makes the gesture inactive.
  void end();

  void inputMouseMove(const TPointD& position,
                      const TInputState& state) override;
  void inputSetBusy(bool busy) override;
  void inputPaintTrackPoint(const TTrackPoint& point, const TTrack& track,
                            bool firstTrack, bool preview) override;
  void inputInvalidateRect(const TRectD& bounds) override;

private:
  struct State;
  std::unique_ptr<State> m_state;
  TInputManager m_manager;

  Gesture(const Gesture&)            = delete;
  Gesture& operator=(const Gesture&) = delete;
};

}  // namespace ToonzRasterBrush

#endif  // TOONZRASTERBRUSHBUILDER_H
