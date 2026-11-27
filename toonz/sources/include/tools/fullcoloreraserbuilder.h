#pragma once

#ifndef FULLCOLORERASERBUILDER_H
#define FULLCOLORERASERBUILDER_H

// The raster (full-colour) Eraser without the editor around it: what the
// tool does to a drawing, taking its options as arguments.

#include "tcommon.h"
#include "tgeometry.h"
#include "traster.h"
#include "trasterimage.h"

#include <QRadialGradient>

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

class TStroke;
class TTileSetFullColor;

namespace FullColorEraser {

//! What the tool read from its options at the press.
struct Settings {
  int size        = 5;       //!< the Size option, in pixels
  double hardness = 100;     //!< the Hardness option, in percent
  double opacity  = 100;     //!< the Opacity option, in percent
  QRadialGradient brushPad;  //!< made of Size and Hardness
};

//! The Normal mode: a round eraser dragged over the drawing. Every option is
//! taken once, at start(), and kept for the whole gesture: options changed
//! while the pointer is down apply to the next gesture.
class DVAPI Gesture {
public:
  Gesture();
  ~Gesture();

  //! Starts saving what is erased in \b raster and erases at \b position.
  void start(const TRasterP& raster, const TPointD& position,
             const Settings& settings);
  //! Erases up to \b position. Returns false if the pointer is too close to
  //! the last point and nothing was done; else \b changed is what the piece
  //! covers, in raster coordinates.
  bool drag(const TRasterP& raster, const TPointD& position, TRectD& changed);
  //! The last piece, at the release. Returns false if the gesture was a
  //! single point; else \b changed is what the piece covers.
  bool release(const TRasterP& raster, const TPointD& position,
               TRectD& changed);
  //! The options start() took; what an undo has to replay the gesture with.
  const Settings& settings() const;
  //! Whether start() ran and finish() has not. Events that arrive without a
  //! start() (the tool switched its Type in mid-drag) do nothing.
  bool active() const;
  //! Ends the gesture, stops saving and returns the points, as the undo
  //! replays them. Returns no points if no gesture is active.
  std::vector<TThickPoint> finish();

  //! What was saved of the raster since start(). The tiles are the caller's.
  TTileSetFullColor* tiles() const;

private:
  struct State;
  std::unique_ptr<State> m_state;

  Gesture(const Gesture&)            = delete;
  Gesture& operator=(const Gesture&) = delete;
};

//! The Freehand and Polyline modes: the pixels a closed outline covers.
struct Area {
  TRaster32P mask;  //!< the outline filled
  TPoint position;  //!< of the mask in the raster
  TRect saved;      //!< the rectangle an undo has to save before eraseArea()
};

//! Fills \b outline for the raster of \b image. Returns false if it covers
//! nothing of it.
DVAPI bool makeArea(const TRasterImageP& image, TStroke* outline, bool invert,
                    Area& area);
//! Erases what \b mask covers at \b position, or with \b invert everything
//! else.
DVAPI void eraseMask(const TRasterImageP& image, const TRaster32P& mask,
                     const TPoint& position, bool invert);

}  // namespace FullColorEraser

#endif  // FULLCOLORERASERBUILDER_H
