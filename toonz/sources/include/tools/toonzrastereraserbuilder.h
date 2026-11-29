#pragma once

#ifndef TOONZRASTERERASERBUILDER_H
#define TOONZRASTERERASERBUILDER_H

// The Toonz raster Eraser without the editor around it: what the tool does
// to a drawing, taking as arguments what the tool reads from the current
// level, the current style and its options.

#include "tcommon.h"
#include "tgeometry.h"
#include "traster.h"
#include "trastercm.h"
#include "ttoonzimage.h"
#include "toonz/rasterstrokegenerator.h"

#include <QRadialGradient>

#include <memory>
#include <string>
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
class TTileSetCM32;

namespace ToonzRasterEraser {

//! The "Mode" option: what is erased.
enum Target { Lines, Areas, LinesAndAreas };

//! The value of the tool's "Mode" option that stands for \b target.
DVAPI const std::wstring& modeName(Target target);

//! What the tool read from the application and its options at the press.
struct Settings {
  int size        = 10;     //!< the Size option, in pixels
  double hardness = 100;    //!< the Hardness option
  bool pencil     = false;  //!< the Pencil option
  Target target   = Lines;
  bool selective  = false;   //!< the Selective option: only styleId
  int styleId     = 0;       //!< the current style
  QRadialGradient brushPad;  //!< for a Hardness below 100: of Size, Hardness
};

//! The Normal mode: a round eraser dragged over the drawing. Positions are
//! those of the pointer once the tool has centred them on a pixel. The engine
//! (hard at Hardness 100, with Pencil and for Areas, soft otherwise) and every
//! option are taken once, at start(), and kept for the whole gesture: options
//! changed while the pointer is down apply to the next gesture. Events that
//! arrive without a start() (the tool switched its Type in mid-drag) do
//! nothing.
class DVAPI Gesture {
public:
  Gesture();
  ~Gesture();

  //! Starts saving what is erased in \b raster and erases at \b position.
  void start(const TRasterCM32P& raster, const TPointD& position,
             const Settings& settings);
  //! Erases up to \b position. Returns false if the soft engine found the
  //! pointer too close to its last point, or no gesture is active, and did
  //! nothing; else \b changed is what the piece covers, in raster coordinates.
  bool drag(const TRasterCM32P& raster, const TPointD& position,
            TRectD& changed);

  //! The options start() took; what an undo has to replay the gesture with.
  const Settings& settings() const;
  bool hardActive() const;
  bool softActive() const;

  //! Ends the hard engine and returns its points, as its undo replays them.
  std::vector<TThickPoint> finishHard(ColorType& colorType, bool& selective);
  //! The last piece of the soft engine, at the release. Returns false if the
  //! gesture was a single point; else \b changed is what the piece covers.
  bool releaseSoft(const TRasterCM32P& raster, const TPointD& position,
                   TRectD& changed);
  //! Ends the soft engine and returns its points, as its undo replays them.
  std::vector<TThickPoint> finishSoft();

  //! What was saved of the raster since start(). The tiles are the caller's.
  TTileSetCM32* tiles() const;
  bool savingTiles() const;
  //! Stops saving.
  void closeTiles();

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
DVAPI bool makeArea(const TToonzImageP& image, TStroke* outline, bool invert,
                    bool pencil, Area& area);
//! Erases \b area, or with \b invert everything else.
DVAPI void eraseArea(const TToonzImageP& image, const Area& area, bool invert,
                     Target target, bool selective, int styleId);

}  // namespace ToonzRasterEraser

#endif  // TOONZRASTERERASERBUILDER_H
