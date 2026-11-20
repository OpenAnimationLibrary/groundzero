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

#include <QString>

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

}  // namespace VectorBrush

#endif  // VECTORBRUSHBUILDER_H
