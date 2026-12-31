#pragma once

#ifndef SETSAVEBOXTOOL_INCLUDED
#define SETSAVEBOXTOOL_INCLUDED

#include "ttoonzimage.h"
#include "tools/tool.h"
#include "toonz/txshcell.h"

//=============================================================================
// SetSaveboxTool
//-----------------------------------------------------------------------------

class SetSaveboxTool {
  TTool *m_tool;
  TPointD m_pos;
  TRectD m_modifiedRect;
  TXshCell m_dragCell;

  enum Moviment {
    eNone      = 0x1,
    eMoveRect  = 0x2,
    eMoveLeft  = 0x4,
    eMoveRight = 0x8,
    eMoveUp    = 0x10,
    eMoveDown  = 0x20
  } m_movementType = eNone;

  TToonzImageP getImage() const;
  int getDragType(const TPointD &pos) const;
  void commit(bool fit);

public:
  SetSaveboxTool(TTool *tool);

  int getCursorId(const TPointD &pos) const;
  bool canEdit() const;
  void fitToDrawing();
  void cancel();

  void leftButtonDown(const TPointD &pos);
  void leftButtonDrag(const TPointD &pos);
  void leftButtonUp(const TPointD &pos);

  void draw();
};

#endif  // SETSAVEBOXTOOL_INCLUDED
