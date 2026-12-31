

#include "toonzqt/uitranslations.h"
#include "setsaveboxtool.h"
#include "tgl.h"
#include "tundo.h"
#include "trop.h"
#include "toonz/toonzimageutils.h"
#include "toonz/imagemanager.h"
#include "toonz/tframehandle.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshsimplelevel.h"
#include "tools/toolutils.h"
#include "tools/cursors.h"

using namespace ToolUtils;

//-----------------------------------------------------------------------------
namespace {
//-----------------------------------------------------------------------------

TRectD editableBounds(const TToonzImageP &image) {
  // Empty Savebox means the full raster is available for filling.
  const TRect bounds = image->getSavebox().isEmpty()
                           ? image->getRaster()->getBounds()
                           : image->getSavebox();
  return ToonzImageUtils::convertRasterToWorld(bounds, image);
}

void updateFrameInfo(TXshSimpleLevel *level, const TFrameId &fid,
                     const TToonzImageP &image) {
  level->setDirtyFlag(true);
  if (auto *info = level->getFrameInfo(fid, true))
    ImageBuilder::setImageInfo(*info, image.getPointer());
}

// Only the bounds change. Pixels outside the box and the reversible ink mask
// must survive a resize, including when that resize is redone.
class SetSaveboxUndo final : public TToolUndo {
  TRect m_modifiedSavebox;
  TRect m_originalSavebox;
  bool m_fit;

  void apply(const TRect &savebox) const {
    TToonzImageP image = m_level->getFrame(m_frameId, true);
    if (!image) return;
    image->setSavebox(savebox);
    updateFrameInfo(m_level.getPointer(), m_frameId, image);
    TTool::getApplication()->getCurrentXsheet()->notifyXsheetChanged();
    notifyImageChanged();
  }

public:
  SetSaveboxUndo(const TRect &modifiedSavebox, const TRect &originalSavebox,
                 TXshSimpleLevel *level, const TFrameId &frameId, bool fit)
      : TToolUndo(level, frameId)
      , m_modifiedSavebox(modifiedSavebox)
      , m_originalSavebox(originalSavebox)
      , m_fit(fit) {}

  void redo() const override { apply(m_modifiedSavebox); }
  void undo() const override { apply(m_originalSavebox); }
  int getSize() const override { return sizeof(*this); }

  QString getHistoryString() override {
    if (m_fit) return QObject::tr("Fit Savebox to Drawing");
    return UiTranslations::text(QObject::tr("Set Save Box : (X%1,Y%2,W%3,H%4)->(X%5,Y%6,W%7,H%8)"))
        .arg(QString::number(m_originalSavebox.x0))
        .arg(QString::number(m_originalSavebox.y0))
        .arg(QString::number(m_originalSavebox.getLx()))
        .arg(QString::number(m_originalSavebox.getLy()))
        .arg(QString::number(m_modifiedSavebox.x0))
        .arg(QString::number(m_modifiedSavebox.y0))
        .arg(QString::number(m_modifiedSavebox.getLx()))
        .arg(QString::number(m_modifiedSavebox.getLy()));
  }
};

//-----------------------------------------------------------------------------
}  // namespace
//-----------------------------------------------------------------------------

//=============================================================================
// SetSaveboxTool
//-----------------------------------------------------------------------------

SetSaveboxTool::SetSaveboxTool(TTool *tool)
    : m_tool(tool), m_pos(), m_modifiedRect() {}

//-----------------------------------------------------------------------------

TToonzImageP SetSaveboxTool::getImage() const {
  return TToonzImageP(m_tool->getImage(false, 1));
}

//-----------------------------------------------------------------------------

bool SetSaveboxTool::canEdit() const {
  const TXshCell cell = m_tool->getImageCell();
  auto *level         = cell.getSimpleLevel();
  if (!level || level->getType() != TZP_XSHLEVEL ||
      !level->isFid(cell.getFrameId()) ||
      level->isFrameReadOnly(cell.getFrameId()) || m_tool->isShapeTweenCell())
    return false;
  if (!m_tool->getApplication()->getCurrentFrame()->isEditingLevel() &&
      m_tool->isColumnLocked(m_tool->getColumnIndex()))
    return false;
  m_tool->updateEnabled();
  return m_tool->isEnabled();
}

//-----------------------------------------------------------------------------

int SetSaveboxTool::getDragType(const TPointD &pos) const {
  TToonzImageP image = getImage();
  if (!image) return eNone;
  const TRectD bbox = editableBounds(image);

  int ret = 0;
  int dx  = std::min(fabs(bbox.x0 - pos.x), fabs(bbox.x1 - pos.x));
  int dy  = std::min(fabs(bbox.y0 - pos.y), fabs(bbox.y1 - pos.y));

  double maxDist = 5 * m_tool->getPixelSize();
  if (dx > maxDist && dy > maxDist)
    return (bbox.contains(pos)) ? eMoveRect : eNone;

  if (dx <= maxDist && pos.y >= bbox.y0 - maxDist &&
      pos.y <= bbox.y1 + maxDist) {
    if (areAlmostEqual(dx, fabs(bbox.x0 - pos.x), maxDist))
      ret = eMoveLeft;
    else if (areAlmostEqual(dx, fabs(bbox.x1 - pos.x), maxDist))
      ret = eMoveRight;
  } else if (dy <= maxDist && pos.x >= bbox.x0 - maxDist &&
             pos.x <= bbox.x1 + maxDist) {
    if (areAlmostEqual(dy, fabs(bbox.y0 - pos.y), maxDist))
      return eMoveDown;
    else
      return eMoveUp;
  } else
    return eNone;

  if (dy > maxDist) return ret;

  return (areAlmostEqual(dy, fabs(bbox.y0 - pos.y), maxDist)) ? ret | eMoveDown
                                                              : ret | eMoveUp;
}

//-----------------------------------------------------------------------------

int SetSaveboxTool::getCursorId(const TPointD &pos) const {
  int dragType = getDragType(pos);
  switch (dragType) {
  case eMoveRect:
    return ToolCursor::MoveCursor;
  case eMoveLeft:
  case eMoveRight:
    return ToolCursor::ScaleHCursor;
  case eMoveDown:
  case eMoveUp:
    return ToolCursor::ScaleVCursor;
  case eMoveLeft | eMoveUp:
  case eMoveRight | eMoveDown:
    return ToolCursor::ScaleInvCursor;
  case eMoveLeft | eMoveDown:
  case eMoveRight | eMoveUp:
    return ToolCursor::ScaleCursor;
  default:
    return ToolCursor::StrokeSelectCursor;
  }
  return ToolCursor::StrokeSelectCursor;
}

//-----------------------------------------------------------------------------

void SetSaveboxTool::cancel() {
  m_modifiedRect = TRectD();
  m_movementType = eNone;
  m_dragCell     = TXshCell();
}

//-----------------------------------------------------------------------------

void SetSaveboxTool::leftButtonDown(const TPointD &pos) {
  cancel();
  if (!canEdit()) return;
  TToonzImageP image = getImage();
  if (!image) return;
  m_movementType = static_cast<Moviment>(getDragType(pos));
  if (m_movementType == eNone) return;
  m_modifiedRect = editableBounds(image);
  m_dragCell     = m_tool->getImageCell();
  m_pos          = pos;
}

//-----------------------------------------------------------------------------

void SetSaveboxTool::leftButtonDrag(const TPointD &pos) {
  if (m_movementType == eNone) return;
  if (m_movementType == eMoveRect)
    m_modifiedRect = m_modifiedRect + (pos - m_pos);
  else {
    if (m_movementType & eMoveLeft) m_modifiedRect.x0 += pos.x - m_pos.x;
    if (m_movementType & eMoveRight) m_modifiedRect.x1 += pos.x - m_pos.x;
    if (m_movementType & eMoveDown) m_modifiedRect.y0 += pos.y - m_pos.y;
    if (m_movementType & eMoveUp) m_modifiedRect.y1 += pos.y - m_pos.y;
  }
  m_pos = pos;
}

//-----------------------------------------------------------------------------

void SetSaveboxTool::leftButtonUp(const TPointD &pos) {
  if (m_movementType != eNone && m_dragCell == m_tool->getImageCell())
    commit(false);
  cancel();
}

//-----------------------------------------------------------------------------

void SetSaveboxTool::fitToDrawing() {
  cancel();
  commit(true);
}

//-----------------------------------------------------------------------------

void SetSaveboxTool::commit(bool fit) {
  if (!canEdit()) return;
  TToonzImageP image = getImage();
  if (!image || !image->getRaster()) return;
  const TRect original = image->getSavebox();
  TRect requested;
  if (fit) {
    TRop::computeBBox(image->getRaster(), requested);
  } else {
    if (m_modifiedRect == editableBounds(image)) return;
    requested = ToonzImageUtils::convertWorldToRaster(m_modifiedRect, image) *
                image->getRaster()->getBounds();
    if (requested.isEmpty()) return;
  }
  if (requested == original) return;

  const TXshCell cell = m_tool->getImageCell();
  image               = cell.getImage(true);
  if (!image) return;
  image->setSavebox(requested);
  // setSavebox also includes active Hidden and Invisible ink samples.
  const TRect actual = image->getSavebox();
  if (actual == original) return;

  auto *level = cell.getSimpleLevel();
  updateFrameInfo(level, cell.getFrameId(), image);
  TUndoManager::manager()->add(
      new SetSaveboxUndo(actual, original, level, cell.getFrameId(), fit));
  m_tool->notifyImageChanged();
  m_tool->invalidate();
}

//-----------------------------------------------------------------------------

void SetSaveboxTool::draw() {
  TToonzImageP image = getImage();
  if (!image) return;

  TRectD bbox = m_movementType == eNone || m_dragCell != m_tool->getImageCell()
                    ? editableBounds(image)
                    : m_modifiedRect;

  bbox *= image->getSubsampling();
  drawRect(bbox, TPixel32(210, 210, 210), 0xF0F0, true);

  double pixelSize = m_tool->getPixelSize();
  TPointD p00      = bbox.getP00();
  TPointD p11      = bbox.getP11();
  TPointD p01      = bbox.getP01();
  TPointD p10      = bbox.getP10();
  TPointD p11_01   = (bbox.getP11() + bbox.getP01()) * 0.5;
  TPointD p11_10   = (bbox.getP11() + bbox.getP10()) * 0.5;
  TPointD p00_01   = (bbox.getP00() + bbox.getP01()) * 0.5;
  TPointD p00_10   = (bbox.getP00() + bbox.getP10()) * 0.5;
  TPixel32 frameColor(210, 210, 210);
  TPixel32 shadowColor(0, 0, 0);
  auto drawHandle = [&](const TPointD &point) {
    drawSquare(point + TPointD(-pixelSize, pixelSize), pixelSize * 4,
               frameColor);
    drawSquare(point, pixelSize * 4, shadowColor);
  };

  drawHandle(p00);
  drawHandle(p11);
  drawHandle(p01);
  drawHandle(p10);
  drawHandle(p11_01);
  drawHandle(p11_10);
  drawHandle(p00_01);
  drawHandle(p00_10);
}
