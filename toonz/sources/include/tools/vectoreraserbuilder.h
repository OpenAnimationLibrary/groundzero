#pragma once

#ifndef VECTORERASERBUILDER_H
#define VECTORERASERBUILDER_H

// The vector Eraser without the editor around it: what the tool does to a
// drawing, taking as arguments what the tool reads from the viewer, the
// current style and its options.

#include "tcommon.h"
#include "tgeometry.h"
#include "tvectorimage.h"
#include "tools/artlayer.h"

#include <QString>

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
class VIStroke;

namespace VectorEraser {

//! What the tool read from the application and its options at every erase.
struct Options {
  bool selective = false;  //!< the Selective option: only strokes of styleId
  int styleId    = 0;      //!< the current style
  ArtLayer::Target artTarget = ArtLayer::TARGET_OFF;
};

//! Receives the strokes an erase replaces, for whoever keeps an undo of it.
//! The strokes stay the image's: copy what is kept.
class Record {
public:
  virtual ~Record() {}
  //! \b stroke, at \b index before the erase began, is about to be removed
  //! or split.
  virtual void oldStroke(int index, VIStroke* stroke) = 0;
  //! \b stroke, at \b index after the erase ended, is a piece left by it.
  virtual void newStroke(int index, VIStroke* stroke) {}
};

//! The Normal mode: a round eraser dragged over the drawing.
class DVAPI Gesture {
public:
  enum Result {
    Throttled,  //!< too close to the last sample: nothing was looked at
    Erased,     //!< the sample was applied (it may have met no stroke)
    Refused     //!< a stroke could not be split; nothing was changed
  };

  //! Begins at \b position: the first sample is never throttled.
  //! \b pixelSize is the length of a viewer pixel in drawing units.
  void start(const TVectorImageP& image, const TPointD& position,
             double pixelSize);
  //! Erases a disc of \b radius at \b position once the pointer has gone
  //! four viewer pixels from the last sample applied. \b problem receives
  //! the reason of a refusal.
  Result erase(const TVectorImageP& image, const TPointD& position,
               double radius, double pixelSize, const Options& options,
               Record& record, QString& problem);
  //! Reports the pieces the gesture left.
  void finish(const TVectorImageP& image, Record& record);

private:
  std::vector<int> m_indexes;
  TPointD m_oldPosition;
  double m_distance2 = 0;
};

//! The Rectangular mode: removes the strokes wholly inside \b rect, or with
//! \b invert those not wholly inside.
DVAPI void eraseRect(const TVectorImageP& image, const TRectD& rect,
                     bool invert, const Options& options, Record& record);

//! The Freehand and Polyline modes: removes the strokes wholly inside the
//! regions of the closed \b outline, or with \b invert those inside none.
DVAPI void eraseArea(const TVectorImageP& image, const TStroke& outline,
                     bool invert, const Options& options, Record& record);

}  // namespace VectorEraser

#endif  // VECTORERASERBUILDER_H
