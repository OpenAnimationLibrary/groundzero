#pragma once

#ifndef FULLCOLORBRUSHBUILDER_H
#define FULLCOLORBRUSHBUILDER_H

// The raster (full-colour) Brush without the editor around it: what the tool
// does with a pointer gesture, taking as arguments what the tool reads from
// the clock, the current level, the palette and its options.

#include "tcommon.h"
#include "tgeometry.h"
#include "tpixel.h"
#include "trasterimage.h"
#include "tools/inputmanager.h"
#include "tools/modifiers/modifierassistants.h"
#include "toonz/mypaint.h"

#include <QString>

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
class TTileSetFullColor;
class TTool;

namespace FullColorBrush {

//! A brush tip image, stamped in place of the round dab.
typedef std::shared_ptr<const MyPaintTip> Tip;

//! Loads a tip from an image file: its alpha channel if it has transparency,
//! else the inverse of its luminance. Null if the file cannot be read.
DVAPI Tip loadTip(const QString& path);

//! What the tool read to make the brush of a track: the current style and
//! colour and its options.
struct BrushSettings {
  //! The brush of the current style if it is a MyPaint style; null for the
  //! brush made of the tool's own options.
  const mypaint::Brush* styleBrush = nullptr;
  TPixel32 color                   = TPixel32::Black;
  bool modifierLockAlpha           = false;  //!< the Lock Alpha option

  // with a MyPaint style
  double modifierSize    = 0;      //!< the Size option of that style
  double modifierOpacity = 100;    //!< its Opacity option, in percent
  bool modifierEraser    = false;  //!< the Eraser option

  // without one
  int minSize = 1, maxSize = 5;               //!< the Size option
  double minOpacity = 100, maxOpacity = 100;  //!< the Opacity option
  double hardness = 100;                      //!< the Hardness option
  Tip tip;                                    //!< null for the round dab
};

//! Makes \b brush the MyPaint brush the tool paints with for \b settings.
DVAPI void makeBrush(const BrushSettings& settings, mypaint::Brush& brush);

//! What the tool read at every point of a gesture.
struct PointSettings {
  TRasterImageP image;        //!< the drawing painted on; null paints nothing
  bool pressure     = true;   //!< the Pressure option, as of the stroke start
  bool myPaintStyle = false;  //!< the current style is a MyPaint style
};

//! Whoever a gesture belongs to: the editor's Brush, or a caller without an
//! editor.
class GestureOwner {
public:
  virtual ~GestureOwner() {}
  virtual PointSettings gestureSettings() = 0;
  //! Asked when a track starts.
  virtual BrushSettings gestureBrush() = 0;
  //! The drawing the work and backup rasters are refreshed from, asked for
  //! whenever they grow.
  virtual TRasterImageP gestureSourceImage() = 0;
  //! Painting begins (true) or all tracks are finished (false).
  virtual void gestureBusy(bool busy) = 0;
  //! A point was painted at \b position: \b changed is what it changed, in
  //! the coordinates of the positions.
  virtual void gesturePainted(const TRectD& changed, const TPointD& position,
                              bool firstTrack) {}
  virtual void gestureHover(const TPointD& position, const TInputState& state) {
  }
  virtual void gestureInvalidate(const TRectD& bounds) {}
};

//! What the tool read from its options when a stroke was about to start.
struct GestureSetup {
  bool assistants = true;            //!< the Assistants option
  TInputModifier::List replicators;  //!< of the scene, when assistants is on
};

//! A pointer gesture of the raster Brush: the input modifiers the points go
//! through and the MyPaint brush that paints them. Events are given to
//! manager() with their time in timer ticks.
//!
//! The owner answers gestureBusy(true) with begin() and setActive(true), and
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
  void prepareRasters(const TRasterImageP& image);
  void releaseRasters();
  bool hasWorkRaster() const;
  bool hasRasters() const;

  //! Starts saving what the gesture changes in the raster of \b image. The
  //! rasters must have been prepared.
  void begin(const TRasterImageP& image);
  //! Stops saving and hands over what was saved, and in \b affected the
  //! rectangle the gesture painted in. The tiles are the caller's.
  TTileSetFullColor* takeTiles(TRect& affected);
  //! Makes the gesture inactive.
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

}  // namespace FullColorBrush

#endif  // FULLCOLORBRUSHBUILDER_H
