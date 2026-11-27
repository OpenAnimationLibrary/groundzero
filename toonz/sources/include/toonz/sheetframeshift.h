#pragma once

#ifndef SHEETFRAMESHIFT_H
#define SHEETFRAMESHIFT_H

#include "tcommon.h"

#include <memory>

class TXsheet;

#undef DVAPI
#undef DVVAR
#ifdef TOONZLIB_EXPORTS
#define DVAPI DV_EXPORT_API
#define DVVAR DV_EXPORT_VAR
#else
#define DVAPI DV_IMPORT_API
#define DVVAR DV_IMPORT_VAR
#endif

//! The tracks Insert Frame and Remove Frame move besides the cells, the keys
//! of the unlocked columns and the camera, and the navigation tags, which the
//! command handles itself: the keys of the other stage objects and of the
//! effects, the time remap keys of the level columns, the pinned ranges of the
//! unlocked columns, the notes and the cell marks. A track follows the rows it
//! belongs to; what sits on a removed row is dropped (a note stays on its row
//! and annotates what moved there).
class DVAPI SheetFrameShift {
public:
  //! Records every track of \b xsheet as it is, for restore().
  explicit SheetFrameShift(TXsheet *xsheet);
  ~SheetFrameShift();

  //! Moves what is at \b frame and after it one row down.
  void insertFrame(int frame);
  //! Drops what is on \b frame and moves what is after it one row up.
  void removeFrame(int frame);
  //! Puts every track back as it was when the object was made.
  void restore() const;

private:
  struct Imp;
  std::unique_ptr<Imp> m_imp;

  SheetFrameShift(const SheetFrameShift &)            = delete;
  SheetFrameShift &operator=(const SheetFrameShift &) = delete;
};

#endif  // SHEETFRAMESHIFT_H
