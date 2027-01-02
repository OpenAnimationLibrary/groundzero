

// TnzTools includes
#include "tools/toolhandle.h"
#include "tools/toolutils.h"
#include "tools/tool.h"
#include "tools/cursors.h"
#include "tools/artlayer.h"
#include "tools/vectoreraserbuilder.h"
#include "vectorsegment.h"
#include "vectorerasermasks.h"
#include "tools/toolcommandids.h"
#include <memory>

// TnzQt includes
#include "toonzqt/imageutils.h"
#include "toonzqt/dvdialog.h"

// TnzLib includes
#include "toonz/txshlevelhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/txsheethandle.h"
#include "toonz/txsheet.h"
#include "toonz/strokegenerator.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/stage2.h"
#include "toonz/preferences.h"

// TnzBase includes
#include "tenv.h"

// TnzCore includes
#include "tmathutil.h"
#include "tundo.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "ttoonzimage.h"
#include "tproperty.h"
#include "tgl.h"
#include "tinbetween.h"
#include "drawutil.h"

// Qt includes
#include <QCoreApplication>  // For Qt translation support

using namespace ToolUtils;

namespace {
struct VectorDeletePrefs {
  TEnv::DoubleVar size;
  TEnv::StringVar type;
  TEnv::IntVar selective;
  TEnv::IntVar invert;
  TEnv::IntVar range;
};
VectorDeletePrefs erasePrefs{
    {"InknpaintEraseVectorSize", 10},
    {"InknpaintEraseVectorType", "Normal"},
    {"InknpaintEraseVectorSelective", 0},
    {"InknpaintEraseVectorInvert", 0},
    {"InknpaintEraseVectorRange", 0}};
VectorDeletePrefs hidePrefs{
    {"InknpaintHideLineDeleteSize", 10},
    {"InknpaintHideLineDeleteType", "Normal"},
    {"InknpaintHideLineDeleteSelective", 0},
    {"InknpaintHideLineDeleteInvert", 0},
    {"InknpaintHideLineDeleteRange", 0}};
}  // namespace

//=============================================================================
// Eraser Tool
//=============================================================================

namespace {

#define NORMAL_ERASE L"Normal"
#define RECT_ERASE L"Rectangular"
#define FREEHAND_ERASE L"Freehand"
#define POLYLINE_ERASE L"Polyline"
#define SEGMENT_ERASE L"Segment"

#define LINEAR_INTERPOLATION L"Linear"
#define EASE_IN_INTERPOLATION L"Ease In"
#define EASE_OUT_INTERPOLATION L"Ease Out"
#define EASE_IN_OUT_INTERPOLATION L"Ease In/Out"

//-----------------------------------------------------------------------------

void mapToVector(const std::map<int, VIStroke *> &theMap,
                 std::vector<int> &theVect) {
  assert(theMap.size() == theVect.size());
  std::map<int, VIStroke *>::const_iterator it = theMap.begin();
  UINT i                                       = 0;
  for (; it != theMap.end(); ++it) {
    theVect[i++] = it->first;
  }
}

//-----------------------------------------------------------------------------

class UndoEraser final : public ToolUtils::TToolUndo,
                         public VectorEraser::Record {
  std::vector<TFilledRegionInf> m_oldFillInformation, m_newFillInformation;

  int m_row;
  int m_column;

public:
  std::map<int, VIStroke *> m_originalStrokes;
  std::map<int, VIStroke *> m_newStrokes;

  UndoEraser(TXshSimpleLevel *level, const TFrameId &frameId)
      : ToolUtils::TToolUndo(level, frameId) {
    TVectorImageP image = level->getFrame(m_frameId, true);
    if (!image) return;
    TTool::Application *app = TTool::getApplication();
    if (app) {
      m_row    = app->getCurrentFrame()->getFrame();
      m_column = app->getCurrentColumn()->getColumnIndex();
    }
    ImageUtils::getFillingInformationInArea(image, m_oldFillInformation,
                                            image->getBBox());
  }

  void onAdd() override {
    TVectorImageP image = m_level->getFrame(m_frameId, true);
    assert(!!image);
    if (!image) return;
    ImageUtils::getFillingInformationInArea(image, m_newFillInformation,
                                            image->getBBox());
  }

  ~UndoEraser() {
    std::map<int, VIStroke *>::const_iterator it;
    for (it = m_originalStrokes.begin(); it != m_originalStrokes.end(); ++it)
      deleteVIStroke(it->second);
    for (it = m_newStrokes.begin(); it != m_newStrokes.end(); ++it)
      deleteVIStroke(it->second);
  }

  void oldStroke(int index, VIStroke* stroke) override {
    addOldStroke(index, stroke);
  }
  void newStroke(int index, VIStroke* stroke) override {
    addNewStroke(index, stroke);
  }

  void addOldStroke(int index, VIStroke *stroke) {
    VIStroke *s = cloneVIStroke(stroke);
    m_originalStrokes.insert(std::map<int, VIStroke *>::value_type(index, s));
  }

  void addNewStroke(int index, VIStroke *stroke) {
    VIStroke *s = cloneVIStroke(stroke);
    m_newStrokes.insert(std::map<int, VIStroke *>::value_type(index, s));
  }

  void undo() const override {
    TTool::Application *app = TTool::getApplication();
    if (!app) return;

    TFrameId currentFid;
    if (app->getCurrentFrame()->isEditingScene()) {
      app->getCurrentColumn()->setColumnIndex(m_column);
      app->getCurrentFrame()->setFrame(m_row);
      currentFid = TFrameId(m_row + 1);
    } else {
      app->getCurrentFrame()->setFid(m_frameId);
      currentFid = m_frameId;
    }

    TVectorImageP image = m_level->getFrame(m_frameId, true);
    assert(image);
    if (!image) return;
    QMutexLocker lock(image->getMutex());
    std::vector<int> newStrokeIndex(m_newStrokes.size());
    mapToVector(m_newStrokes, newStrokeIndex);

    image->removeStrokes(newStrokeIndex, true, false);

    std::map<int, VIStroke *>::const_iterator it = m_originalStrokes.begin();
    UINT i                                       = 0;
    VIStroke *s;
    for (; it != m_originalStrokes.end(); ++it) {
      s = cloneVIStroke(it->second);
      image->insertStrokeAt(s, it->first);
    }

    if (image->isComputedRegionAlmostOnce())
      image->findRegions();  // TODO: Remove in the future. Needed because
                             // removeStrokes is faster when not calculating
                             // regions, but then everything crashes

    UINT size = m_oldFillInformation.size();
    if (!size) {
      app->getCurrentXsheet()->notifyXsheetChanged();
      notifyImageChanged();
      return;
    }

    TRegion *reg;
    i = 0;
    for (; i < size; i++) {
      reg = image->getRegion(m_oldFillInformation[i].m_regionId);
      assert(reg);
      if (reg) reg->setStyle(m_oldFillInformation[i].m_styleId);
    }
    app->getCurrentXsheet()->notifyXsheetChanged();
    notifyImageChanged();
  }

  void redo() const override {
    TTool::Application *app = TTool::getApplication();
    if (!app) return;

    TFrameId currentFid;
    if (app->getCurrentFrame()->isEditingScene()) {
      app->getCurrentColumn()->setColumnIndex(m_column);
      app->getCurrentFrame()->setFrame(m_row);
      currentFid = TFrameId(m_row + 1);
    } else {
      app->getCurrentFrame()->setFid(m_frameId);
      currentFid = m_frameId;
    }
    TVectorImageP image = m_level->getFrame(m_frameId, true);
    assert(image);
    if (!image) return;

    QMutexLocker lock(image->getMutex());
    std::vector<int> oldStrokeIndex(m_originalStrokes.size());
    mapToVector(m_originalStrokes, oldStrokeIndex);

    image->removeStrokes(oldStrokeIndex, true, false);

    std::map<int, VIStroke *>::const_iterator it = m_newStrokes.begin();
    UINT i                                       = 0;
    VIStroke *s;
    for (; it != m_newStrokes.end(); ++it) {
      s = cloneVIStroke(it->second);
      image->insertStrokeAt(s, it->first);
    }

    if (image->isComputedRegionAlmostOnce())
      image->findRegions();  // TODO: Remove in the future. Needed because
                             // removeStrokes is faster when not calculating
                             // regions, but then everything crashes

    UINT size = m_newFillInformation.size();
    if (!size) {
      app->getCurrentXsheet()->notifyXsheetChanged();
      notifyImageChanged();
      return;
    }

    TRegion *reg;
    i = 0;
    for (; i < size; i++) {
      reg = image->getRegion(m_newFillInformation[i].m_regionId);
      assert(reg);
      if (reg) reg->setStyle(m_newFillInformation[i].m_styleId);
    }
    app->getCurrentXsheet()->notifyXsheetChanged();
    notifyImageChanged();
  }

  int getSize() const override {
    return sizeof(*this) +
           (m_oldFillInformation.capacity() + m_newFillInformation.capacity()) *
               sizeof(TFilledRegionInf) +
           500;
  }

  QString getToolName() override { return QString("Vector Eraser Tool"); }

  int getHistoryType() override { return HistoryType::EraserTool; }
};

}  // namespace

//=============================================================================
//  EraserTool class declaration
//-----------------------------------------------------------------------------

class EraserTool final : public TTool {
  Q_DECLARE_TR_FUNCTIONS(EraserTool)

public:
  explicit EraserTool(const std::string &name);
  ~EraserTool();

  ToolType getToolType() const override { return TTool::LevelWriteTool; }

  void draw() override;

  void startErase(TVectorImageP vi, const TPointD &pos);
  void erase(TVectorImageP vi, const TPointD &pos);
  void erase(TVectorImageP vi, TRectD &rect);

  void stopErase(TVectorImageP vi);

  void leftButtonDown(const TPointD &pos, const TMouseEvent &e) override;
  void leftButtonDrag(const TPointD &pos, const TMouseEvent &e) override;
  void leftButtonUp(const TPointD &pos, const TMouseEvent &) override;
  void leftButtonDoubleClick(const TPointD &pos, const TMouseEvent &e) override;
  void mouseMove(const TPointD &pos, const TMouseEvent &e) override;
  bool onPropertyChanged(std::string propertyName) override;
  void onEnter() override;
  void onLeave() override;
  void onActivate() override;

  TPropertyGroup *getProperties(int targetType) override { return &m_prop; }

  int getCursorId() const override {
    return m_masking ? ToolCursor::HideLineCursor : ToolCursor::EraserCursor;
  }
  void onImageChanged() override;

  /*-- When the tool is switched during dragging, perform erase termination --*/
  void onDeactivate() override;

private:
  typedef void (EraserTool::*EraseFunction)(const TVectorImageP vi,
                                            TStroke *stroke);

  TPropertyGroup m_prop;

  TEnumProperty m_eraseMode;
  TEnumProperty m_eraseType;
  TDoubleProperty m_toolSize;
  TBoolProperty m_selective;
  TBoolProperty m_invertOption;
  TEnumProperty m_multi;
  std::unique_ptr<VectorEraserMasks> m_masks;
  bool m_masking = false;

  double m_pointSize;

  TPointD m_mousePos,  //!< Current mouse position.
      m_oldMousePos,   //!< Previous mouse position.
      m_brushPos,      //!< Position where the brush will be painted.
      m_firstPos;      //!< First point inserted either in m_track or m_polyline
                       //! (depending on selected erase mode).
  UndoEraser *m_undo;
  VectorEraser::Gesture m_gesture;
  VectorEraser::Options eraseOptions() const;

  TRectD m_selectingRect, m_firstRect;

  TFrameId m_firstFrameId, m_veryFirstFrameId;

  TXshSimpleLevelP m_level;
  TXsheetP m_segmentSheet;
  int m_firstSegmentRow = -1;
  std::pair<int, int> m_currCell;

  StrokeGenerator m_track;  //!< Freehand selection generator.

  std::vector<TPointD> m_polyline;  //!< Polyline points.

  TStroke *m_stroke;  //!< Stores the stroke generated by m_track.
  TStroke
      *m_firstStroke;  //!< Stores the first stroke in the "frame range" case.
  TImageP m_activeImage = nullptr;  // needed if a frame is changed mid-erase
  double m_thick;

  bool m_firstTime, m_active, m_firstFrameSelected;

private:
  void resetMulti();

  void updateTranslation() override;

  // Methods to draw the line in Freehand mode
  void startFreehand(const TPointD &pos);
  void freehandDrag(const TPointD &pos);
  void closeFreehand(const TPointD &pos);

  // Methods to draw the line in Polyline mode
  void addPointPolyline(const TPointD &pos);
  void closePolyline(const TPointD &pos);

  void eraseRegion(const TVectorImageP vi, TStroke *stroke);

  std::vector<StrokeSegmentRanges> selectedSegments(const TVectorImageP &vi,
                                                    const TStroke *guide) const;
  void eraseSegments(const TVectorImageP vi, TStroke *eraseStroke);
  bool m_segmentChanged = false;
  void eraseSegmentRange(const TXshSimpleLevelP &level, const TFrameId &lastFid,
                         const TVectorImageP &first, const TVectorImageP &last,
                         TInbetween::TweenAlgorithm algorithm);
  bool prepareSegmentSplits(const TVectorImageP &image,
                            std::vector<StrokeSegmentRanges> &targets);
  void applySegmentSplits(const TVectorImageP &image,
                          const std::vector<StrokeSegmentRanges> &splits,
                          TXshSimpleLevel *level, const TFrameId &fid);
  bool m_editRejected = false;

  void multiEraseRect(TFrameId firstFrameId, TFrameId lastFrameId,
                      TRectD firstRect, TRectD lastRect, bool invert);
  void doMultiErase(TFrameId &firstFrameId, TFrameId &lastFrameId,
                    const TStroke *firstStroke, const TStroke *lastStroke,
                    EraseFunction eraseFunction);
  void doErase(double t, const TXshSimpleLevelP &sl, const TFrameId &fid,
               const TVectorImageP &firstImage, const TVectorImageP &lastImage,
               EraseFunction eraseFunction);
  void multiErase(TStroke *stroke, const TMouseEvent &e,
                  EraseFunction eraseFunction);

} eraserTool(T_Eraser), hideLineTool(T_HideLine);

//=============================================================================
//  EraserTool implementation
//-----------------------------------------------------------------------------

EraserTool::EraserTool(const std::string &name)
    : TTool(name)
    , m_eraseMode("EraseMode:")
    , m_eraseType("Type:")              // "W_ToolOptions_Erasetype"
    , m_toolSize("Size:", 1, 1000, 10)  // "W_ToolOptions_EraserToolSize"
    , m_selective("Selective", false)   // "W_ToolOptions_Selective"
    , m_invertOption("Invert", false)   // "W_ToolOptions_Invert"
    , m_multi("Frame Range:")           // "W_ToolOptions_FrameRange"
    , m_pointSize(-1)
    , m_undo(nullptr)
    , m_currCell(-1, -1)
    , m_stroke(nullptr)
    , m_firstStroke(nullptr)
    , m_thick(5)
    , m_active(false)
    , m_firstTime(true) {
  bind(TTool::VectorImage);

  m_prop.bind(m_eraseMode);
  m_eraseMode.setId("EraseMode");
  m_eraseMode.addValue(L"Delete");
  m_eraseMode.addValue(L"Hidden");
  m_eraseMode.addValue(L"Invisible");

  m_toolSize.setNonLinearSlider();

  m_prop.bind(m_toolSize);
  m_prop.bind(m_eraseType);
  m_eraseType.addValue(NORMAL_ERASE);
  m_eraseType.addValue(RECT_ERASE);
  m_eraseType.addValue(FREEHAND_ERASE);
  m_eraseType.addValue(POLYLINE_ERASE);
  m_eraseType.addValue(SEGMENT_ERASE);
  m_prop.bind(m_selective);
  m_prop.bind(m_invertOption);
  m_prop.bind(m_multi);
  m_multi.addValue(L"Off");
  m_multi.addValue(LINEAR_INTERPOLATION);
  m_multi.addValue(EASE_IN_INTERPOLATION);
  m_multi.addValue(EASE_OUT_INTERPOLATION);
  m_multi.addValue(EASE_IN_OUT_INTERPOLATION);
  m_masks = makeVectorEraserMasks(*this, m_prop, m_eraseMode, m_eraseType,
                                  m_toolSize, m_selective, m_multi);
  ArtLayer::bindProperties(m_prop);

  m_selective.setId("Selective");
  m_invertOption.setId("Invert");
  m_multi.setId("FrameRange");
  m_eraseType.setId("Type");
}

//-----------------------------------------------------------------------------

EraserTool::~EraserTool() {
  // Release allocated memory
  if (m_stroke) {
    delete m_stroke;
    m_stroke = nullptr;
  }

  if (m_firstStroke) {
    delete m_firstStroke;
    m_firstStroke = nullptr;
  }

  if (m_undo) {
    delete m_undo;
    m_undo = nullptr;
  }
}

//-----------------------------------------------------------------------------

void EraserTool::updateTranslation() {
  m_masks->updateTranslation();
  m_eraseMode.setItemUIName(
      L"Delete", getName() == T_HideLine ? tr("Delete (destructive)") : tr("Delete"));
  m_eraseMode.setItemToolTip(
      L"Delete", tr("Remove ink. Use Undo to recover it. Unhide cannot restore deleted ink."));
  m_toolSize.setQStringName(tr("Size:"));
  m_selective.setQStringName(tr("Selective"));
  m_invertOption.setQStringName(tr("Invert"));
  m_multi.setQStringName(tr("Frame Range:"));
  m_multi.setItemUIName(L"Off", tr("Off"));
  m_multi.setItemUIName(LINEAR_INTERPOLATION, tr("Linear"));
  m_multi.setItemUIName(EASE_IN_INTERPOLATION, tr("Ease In"));
  m_multi.setItemUIName(EASE_OUT_INTERPOLATION, tr("Ease Out"));
  m_multi.setItemUIName(EASE_IN_OUT_INTERPOLATION, tr("Ease In/Out"));
  m_eraseType.setQStringName(tr("Type:"));
  m_eraseType.setItemUIName(NORMAL_ERASE, tr("Normal"));
  m_eraseType.setItemUIName(RECT_ERASE, tr("Rectangular"));
  m_eraseType.setItemUIName(FREEHAND_ERASE, tr("Freehand"));
  m_eraseType.setItemUIName(POLYLINE_ERASE, tr("Polyline"));
  m_eraseType.setItemUIName(SEGMENT_ERASE, tr("Segment"));
  ArtLayer::updateTranslation();
}

//-----------------------------------------------------------------------------

void EraserTool::draw() {
  if (m_masking) return m_masks->draw();
  if (m_pointSize <= 0) return;

  double pixelSize2 = getPixelSize() * getPixelSize();
  m_thick           = pixelSize2 / 2.0;

  TImageP image(getImage(false));
  TVectorImageP vi = image;
  if (vi) {
    bool blackBg = ToonzCheck::instance()->getChecks() & ToonzCheck::eBlackBg;
    if (m_eraseType.getValue() == RECT_ERASE) {
      TPixel color = blackBg ? TPixel32::White : TPixel32::Red;
      if (m_multi.getIndex() && m_firstFrameSelected)
        drawRect(m_firstRect, color, 0x3F33, true);

      if (m_active || (m_multi.getIndex() && !m_firstFrameSelected))
        drawRect(m_selectingRect, color, 0xFFFF, true);
    }
    if (m_eraseType.getValue() == NORMAL_ERASE) {
      // If toggled off, don't draw brush outline
      if (!Preferences::instance()->isCursorOutlineEnabled()) return;

      tglColor(TPixel32(255, 0, 255));
      tglDrawCircle(m_brushPos, m_pointSize);
    }
    if ((m_eraseType.getValue() == FREEHAND_ERASE ||
         m_eraseType.getValue() == POLYLINE_ERASE ||
         m_eraseType.getValue() == SEGMENT_ERASE) &&
        m_multi.getIndex() && m_firstStroke) {
      TPixel color = blackBg ? TPixel32::White : TPixel32::Red;
      tglColor(color);
      glPushAttrib(GL_ALL_ATTRIB_BITS);
      glEnable(GL_BLEND);
      glBlendFunc(GL_ONE_MINUS_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA);
      if (m_firstFrameSelected) {
        glLineStipple(1, 0x3F33);
        glEnable(GL_LINE_STIPPLE);
      }
      drawStrokeCenterline(*m_firstStroke, 1);
      glPopAttrib();
    }
    if (m_eraseType.getValue() == POLYLINE_ERASE && !m_polyline.empty()) {
      TPixel color = blackBg ? TPixel32::White : TPixel32::Black;
      tglColor(color);
      tglDrawCircle(m_polyline[0], 2);
      glBegin(GL_LINE_STRIP);
      for (UINT i = 0; i < m_polyline.size(); i++) tglVertex(m_polyline[i]);
      tglVertex(m_mousePos);
      glEnd();
    } else if ((m_eraseType.getValue() == FREEHAND_ERASE ||
                m_eraseType.getValue() == SEGMENT_ERASE) &&
               !m_track.isEmpty()) {
      TPixel color = blackBg ? TPixel32::White : TPixel32::Black;
      tglColor(color);
      glPushMatrix();
      m_track.drawAllFragments();
      glPopMatrix();
      if (m_active && m_eraseType.getValue() == SEGMENT_ERASE) {
        std::unique_ptr<TStroke> guide(
            m_track.makeStroke((30.0 / 11) * getPixelSize()));
        glPushAttrib(GL_CURRENT_BIT | GL_LINE_BIT);
        tglColor(TPixel32(255, 64, 96));
        glLineWidth(3.0f);
        for (const auto &target : selectedSegments(vi, guide.get())) {
          for (const auto &span : target.ranges)
            drawStrokeCenterline(*vi->getStroke(target.strokeIndex),
                                 getPixelSize(), span.first, span.second);
        }
        glPopAttrib();
      }
    }
  }
}

//-----------------------------------------------------------------------------

void EraserTool::resetMulti() {
  m_segmentSheet       = nullptr;
  m_firstSegmentRow    = -1;
  m_firstFrameSelected = false;
  m_firstRect.empty();

  m_selectingRect.empty();
  TTool::Application *application = TTool::getApplication();
  if (!application) return;

  m_firstFrameId = m_veryFirstFrameId = getCurrentFid();
  m_level = application->getCurrentLevel()->getLevel()
                ? application->getCurrentLevel()->getLevel()->getSimpleLevel()
                : nullptr;

  if (m_firstStroke) {
    delete m_firstStroke;
    m_firstStroke = nullptr;
  }
}

//-----------------------------------------------------------------------------

VectorEraser::Options EraserTool::eraseOptions() const {
  VectorEraser::Options options;
  options.selective = m_selective.getValue();
  options.styleId   = TTool::getApplication()->getCurrentLevelStyleIndex();
  options.artTarget = ArtLayer::target();
  return options;
}

//-----------------------------------------------------------------------------

void EraserTool::startErase(TVectorImageP vi, const TPointD& pos) {
  if (m_undo) {
    delete m_undo;
    m_undo = nullptr;
  }
  TXshSimpleLevel *level =
      TTool::getApplication()->getCurrentLevel()->getSimpleLevel();
  m_undo = new UndoEraser(level, getCurrentFid());
  m_gesture.start(vi, pos, getPixelSize());
  erase(vi, pos);
}

//-----------------------------------------------------------------------------

void EraserTool::erase(TVectorImageP vi, const TPointD &pos) {
  QString problem;
  switch (m_gesture.erase(vi, pos, m_pointSize, getPixelSize(), eraseOptions(),
                          *m_undo, problem)) {
  case VectorEraser::Gesture::Throttled:
    break;
  case VectorEraser::Gesture::Erased:
    invalidate();
    break;
  case VectorEraser::Gesture::Refused:
    DVGui::warning(problem);
    break;
  }
}

//-----------------------------------------------------------------------------

void EraserTool::erase(TVectorImageP vi, TRectD &rect) {
  if (rect.x0 > rect.x1) std::swap(rect.x1, rect.x0);
  if (rect.y0 > rect.y1) std::swap(rect.y1, rect.y0);

  TXshSimpleLevel *level =
      TTool::getApplication()->getCurrentLevel()->getSimpleLevel();
  // Release the previous undo if it exists
  if (m_undo) {
    delete m_undo;
    m_undo = nullptr;
  }
  m_undo = new UndoEraser(level, getCurrentFid());
  VectorEraser::eraseRect(vi, rect, m_invertOption.getValue(), eraseOptions(),
                          *m_undo);
  TUndoManager::manager()->add(m_undo);
  m_undo = nullptr;
  invalidate();
}

//-----------------------------------------------------------------------------

void EraserTool::stopErase(TVectorImageP vi) {
  assert(m_undo != nullptr);

  if (m_undo->m_originalStrokes.empty()) {
    delete m_undo;
    m_undo = nullptr;
    m_active = false;
    invalidate();
    return;
  }

  m_gesture.finish(vi, *m_undo);
  TUndoManager::manager()->add(m_undo);
  m_undo   = nullptr;
  m_active = false;
  invalidate();
  notifyImageChanged();
}

//-----------------------------------------------------------------------------

void EraserTool::leftButtonDown(const TPointD &pos, const TMouseEvent &e) {
  if (m_masking) return m_masks->leftButtonDown(pos, e);
  m_editRejected = false;
  m_brushPos = m_mousePos = pos;

  m_active = true;

  TImageP image(getImage(true));
  m_activeImage = image;
  if (m_eraseType.getValue() == NORMAL_ERASE) {
    if (TVectorImageP vi = image) startErase(vi, pos);
  } else if (m_eraseType.getValue() == RECT_ERASE) {
    m_selectingRect.x0 = pos.x;
    m_selectingRect.y0 = pos.y;
    m_selectingRect.x1 = pos.x + 1;
    m_selectingRect.y1 = pos.y + 1;
    invalidate();
  } else if (m_eraseType.getValue() == FREEHAND_ERASE ||
             m_eraseType.getValue() == SEGMENT_ERASE) {
    startFreehand(pos);
    if (m_eraseType.getValue() == SEGMENT_ERASE) invalidate();
  } else if (m_eraseType.getValue() == POLYLINE_ERASE) {
    addPointPolyline(pos);
  }
}

//-----------------------------------------------------------------------------

void EraserTool::leftButtonDrag(const TPointD &pos, const TMouseEvent &e) {
  if (m_masking) return m_masks->leftButtonDrag(pos, e);
  m_brushPos = m_mousePos = pos;

  if (!m_active) return;

  TImageP image(getImage(true));
  if (m_eraseType.getValue() == RECT_ERASE) {
    m_selectingRect.x1 = pos.x;
    m_selectingRect.y1 = pos.y;
    invalidate();
    return;
  } else if (m_eraseType.getValue() == NORMAL_ERASE) {
    if (!m_undo) leftButtonDown(pos, e);
    if (TVectorImageP vi = image) erase(vi, pos);
  } else if (m_eraseType.getValue() == FREEHAND_ERASE ||
             m_eraseType.getValue() == SEGMENT_ERASE) {
    freehandDrag(pos);
    // The segment preview can extend well beyond the gesture bounds.
    if (m_eraseType.getValue() == SEGMENT_ERASE) invalidate();
  }
}

//-----------------------------------------------------------------------------

void EraserTool::multiEraseRect(TFrameId firstFrameId, TFrameId lastFrameId,
                                TRectD firstRect, TRectD lastRect,
                                bool invert) {
  int r0 = firstFrameId.getNumber();
  int r1 = lastFrameId.getNumber();

  if (r0 > r1) {
    std::swap(r0, r1);
    std::swap(firstFrameId, lastFrameId);
    std::swap(firstRect, lastRect);
  }
  if ((r1 - r0) < 1) return;

  std::vector<TFrameId> allFids;
  m_level->getFids(allFids);
  std::vector<TFrameId>::iterator i0 = allFids.begin();
  while (i0 != allFids.end() && *i0 < firstFrameId) i0++;
  if (i0 == allFids.end()) return;
  std::vector<TFrameId>::iterator i1 = i0;
  while (i1 != allFids.end() && *i1 <= lastFrameId) i1++;
  assert(i0 < i1);
  std::vector<TFrameId> fids(i0, i1);
  int m = fids.size();
  assert(m > 0);

  enum TInbetween::TweenAlgorithm algorithm = TInbetween::LinearInterpolation;
  if (m_multi.getValue() == EASE_IN_INTERPOLATION) {
    algorithm = TInbetween::EaseInInterpolation;
  } else if (m_multi.getValue() == EASE_OUT_INTERPOLATION) {
    algorithm = TInbetween::EaseOutInterpolation;
  } else if (m_multi.getValue() == EASE_IN_OUT_INTERPOLATION) {
    algorithm = TInbetween::EaseInOutInterpolation;
  }

  TUndoManager::manager()->beginBlock();
  for (int i = 0; i < m; ++i) {
    TFrameId fid = fids[i];
    assert(firstFrameId <= fid && fid <= lastFrameId);
    TVectorImageP img = (TVectorImageP)m_level->getFrame(fid, true);
    assert(img);
    double t    = m > 1 ? (double)i / (double)(m - 1) : 0.5;
    t           = TInbetween::interpolation(t, algorithm);
    TRectD rect = interpolateRect(firstRect, lastRect, t);
    // m_level->setFrame(fid, img); // Necessary: if getFrame uncompressed a
    // compressed image, without setFrame the modifications made here would be
    // lost.

    // Set fid as current to notify the image change
    TTool::Application *app = TTool::getApplication();
    if (app) {
      if (app->getCurrentFrame()->isEditingScene())
        app->getCurrentFrame()->setFrame(fid.getNumber() - 1);
      else
        app->getCurrentFrame()->setFid(fid);
    }

    erase(img, rect);

    notifyImageChanged();
  }
  TUndoManager::manager()->endBlock();
}

//-----------------------------------------------------------------------------

void EraserTool::onImageChanged() {
  if (m_masking) return m_masks->onImageChanged();
  if (m_active && m_undo) {
    stopErase(m_activeImage);
  } else if (m_active && m_eraseType.getValue() == SEGMENT_ERASE) {
    m_active = false;
    m_track.clear();
    invalidate();
  }
  if (!m_multi.getIndex()) return;
  TTool::Application *application = TTool::getApplication();
  if (!application) return;
  TXshSimpleLevel *xshl = nullptr;
  if (application->getCurrentLevel()->getLevel())
    xshl = application->getCurrentLevel()->getLevel()->getSimpleLevel();

  if (!xshl || m_level.getPointer() != xshl ||
      (m_eraseType.getValue() == RECT_ERASE && m_selectingRect.isEmpty()) ||
      ((m_eraseType.getValue() == FREEHAND_ERASE ||
        m_eraseType.getValue() == POLYLINE_ERASE ||
        m_eraseType.getValue() == SEGMENT_ERASE) &&
       !m_firstStroke))
    resetMulti();
  else if (m_eraseType.getValue() == SEGMENT_ERASE) {
    const bool scene = application->getCurrentFrame()->isEditingScene();
    if (scene != static_cast<bool>(m_segmentSheet) ||
        (scene && (getXsheet() != m_segmentSheet.getPointer() ||
                   getColumnIndex() != m_currCell.first)))
      resetMulti();
    else
      m_firstFrameSelected = scene ? m_firstSegmentRow != getFrame()
                                   : m_firstFrameId != getCurrentFid();
  } else if (m_firstFrameId == getCurrentFid())
    m_firstFrameSelected = false;  // If I passed to state 1 and return to the
                                   // initial image, return to initial state
  else {                           // Change state.
    m_firstFrameSelected = true;
    if (m_eraseType.getValue() == RECT_ERASE) {
      assert(!m_selectingRect.isEmpty());
      m_firstRect = m_selectingRect;
    }
  }
}

//-----------------------------------------------------------------------------

void EraserTool::leftButtonUp(const TPointD &pos, const TMouseEvent &e) {
  if (m_masking) return m_masks->leftButtonUp(pos, e);
  if (!m_active) return;
  m_active = false;
  TImageP image(getImage(true));
  TVectorImageP vi = image;

  TTool::Application *application = TTool::getApplication();
  if (!vi || !application) return;
  if (m_eraseType.getValue() == NORMAL_ERASE) {
    if (!m_undo) leftButtonDown(pos, e);
    stopErase(vi);
  } else if (m_eraseType.getValue() == RECT_ERASE) {
    if (m_selectingRect.x0 > m_selectingRect.x1)
      std::swap(m_selectingRect.x1, m_selectingRect.x0);
    if (m_selectingRect.y0 > m_selectingRect.y1)
      std::swap(m_selectingRect.y1, m_selectingRect.y0);

    if (m_multi.getIndex()) {
      if (m_firstFrameSelected) {
        multiEraseRect(m_firstFrameId, getCurrentFid(), m_firstRect,
                       m_selectingRect, m_invertOption.getValue());
        if (e.isShiftPressed()) {
          m_firstRect    = m_selectingRect;
          m_firstFrameId = getCurrentFid();
        } else {
          if (application->getCurrentFrame()->isEditingScene()) {
            application->getCurrentColumn()->setColumnIndex(m_currCell.first);
            application->getCurrentFrame()->setFrame(m_currCell.second);
          } else
            application->getCurrentFrame()->setFid(m_veryFirstFrameId);
          resetMulti();
        }
        invalidate();
      } else {
        if (application->getCurrentFrame()->isEditingScene())
          m_currCell = std::pair<int, int>(
              application->getCurrentColumn()->getColumnIndex(),
              application->getCurrentFrame()->getFrame());
      }
      return;
    } else {
      erase(vi, m_selectingRect);
      notifyImageChanged();
      m_selectingRect.empty();
    }
  } else if (m_eraseType.getValue() == FREEHAND_ERASE) {
    closeFreehand(pos);
    if (m_multi.getIndex()) {
      multiErase(m_stroke, e, &EraserTool::eraseRegion);
      invalidate();
    } else {
      eraseRegion(vi, m_stroke);
      invalidate();
      notifyImageChanged();
    }
    m_track.clear();
  } else if (m_eraseType.getValue() == SEGMENT_ERASE) {
    // A fast flick can end beyond the last delivered drag event.
    freehandDrag(pos);
    double error = (30.0 / 11) * sqrt(getPixelSize() * getPixelSize());
    delete m_stroke;
    m_stroke = m_track.isEmpty() ? nullptr : m_track.makeStroke(error);
    if (!m_stroke) return;
    m_stroke->setStyle(1);
    if (m_multi.getIndex()) {
      multiErase(m_stroke, e, &EraserTool::eraseSegments);
      invalidate();
    } else {
      eraseSegments(vi, m_stroke);
      invalidate();
      if (m_segmentChanged) notifyImageChanged();
    }
    m_track.clear();
  }
}

//-----------------------------------------------------------------------------

//! The polyline is closed and erasing begins.
/*! A stroke representing the drawn polyline is created.
  If "frame range" erase method is selected, \b multiEraserRegion is called,
  otherwise \b eraseRegion is called*/
void EraserTool::leftButtonDoubleClick(const TPointD &pos,
                                       const TMouseEvent &e) {
  if (m_masking) return;
  TVectorImageP vi = getImage(true);
  if (m_eraseType.getValue() == POLYLINE_ERASE) {
    closePolyline(pos);

    std::vector<TThickPoint> strokePoints;
    for (UINT i = 0; i < m_polyline.size() - 1; i++) {
      strokePoints.push_back(TThickPoint(m_polyline[i], 1));
      strokePoints.push_back(
          TThickPoint(0.5 * (m_polyline[i] + m_polyline[i + 1]), 1));
    }
    strokePoints.push_back(TThickPoint(m_polyline.back(), 1));
    m_polyline.clear();

    std::unique_ptr<TStroke> stroke(new TStroke(strokePoints));
    assert(stroke->getPoint(0) == stroke->getPoint(1));

    if (m_multi.getIndex()) {
      multiErase(stroke.get(), e, &EraserTool::eraseRegion);
    } else {
      eraseRegion(vi, stroke.get());
      m_active = false;
      notifyImageChanged();
    }
    // The unique_ptr will be automatically released when it goes out of scope
    invalidate();
  }
}

//-----------------------------------------------------------------------------

void EraserTool::mouseMove(const TPointD &pos, const TMouseEvent &e) {
  if (m_masking) return m_masks->mouseMove(pos, e);
  struct Locals {
    EraserTool *m_this;

    void setValue(TDoubleProperty &prop, double value) {
      prop.setValue(value);

      m_this->onPropertyChanged(prop.getName());
      TTool::getApplication()->getCurrentTool()->notifyToolChanged();
    }

    void addValue(TDoubleProperty &prop, double add) {
      const TDoubleProperty::Range &range = prop.getRange();
      setValue(prop, tcrop(prop.getValue() + add, range.first, range.second));
    }

  } locals = {this};

  switch (e.getModifiersMask()) {
  case TMouseEvent::ALT_KEY: {
    // User wants to alter the maximum brush size
    const TPointD &diff = pos - m_mousePos;
    double add          = (fabs(diff.x) > fabs(diff.y)) ? diff.x : diff.y;

    locals.addValue(m_toolSize, add);
    break;
  }

  default:
    m_brushPos = pos;
    break;
  }

  m_oldMousePos = m_mousePos = pos;
  invalidate();
}

//----------------------------------------------------------------------

bool EraserTool::onPropertyChanged(std::string propertyName) {
  auto &prefs = getName() == T_HideLine ? hidePrefs : erasePrefs;
  if (propertyName == m_eraseMode.getName()) {
    const bool masking = m_eraseMode.getValue() != L"Delete";
    if (masking != m_masking) {
      const bool segment = m_eraseType.getValue() == SEGMENT_ERASE;
      // Finish a live brush stroke in its original mode. Never reinterpret
      // unfinished guides, polyline points or a release in the other mode.
      onDeactivate();
      m_active = false;
      m_track.clear();
      m_polyline.clear();
      resetMulti();
      m_masking = masking;
      if (m_masking)
        m_masks->onActivate();
      else {
        m_firstTime = true;
        onEnter();
      }
      // Changing the result must not turn a segment gesture into a brush.
      if (segment) m_eraseType.setValue(SEGMENT_ERASE);
    } else if (m_masking)
      m_masks->onPropertyChanged(propertyName);
    getApplication()->getCurrentTool()->notifyToolCursorTypeChanged();
    invalidate();
    return true;
  }

  if (!m_masking &&
      (propertyName == m_eraseType.getName() ||
       (propertyName == m_multi.getName() && !m_multi.getIndex()))) {
    onDeactivate();
    m_polyline.clear();
    resetMulti();
  }
  if (ArtLayer::onPropertyChanged(propertyName)) {
    if (m_masking) m_masks->onPropertyChanged(propertyName);
    invalidate();  // "Show Art:" changes what the viewer shows
    return true;
  }
  if (m_masking) return m_masks->onPropertyChanged(propertyName);
  prefs.type          = ::to_string(m_eraseType.getValue());
  prefs.size          = m_toolSize.getValue();
  prefs.selective     = m_selective.getValue();
  prefs.invert        = m_invertOption.getValue();
  prefs.range         = m_multi.getIndex();

  double x = m_toolSize.getValue();

  double minRange = 1;
  double maxRange = 100;

  double minSize = 2;
  double maxSize = 100;

  m_pointSize =
      ((x - minRange) / (maxRange - minRange) * (maxSize - minSize) + minSize) *
      0.5;
  invalidate();

  return true;
}

//-----------------------------------------------------------------------------

void EraserTool::onEnter() {
  auto &prefs = getName() == T_HideLine ? hidePrefs : erasePrefs;
  if (m_masking) return;
  if (m_firstTime) {
    m_toolSize.setValue(prefs.size);
    m_eraseType.setValue(::to_wstring(prefs.type.getValue()));
    m_selective.setValue(prefs.selective ? 1 : 0);
    m_invertOption.setValue(prefs.invert ? 1 : 0);
    m_multi.setIndex(prefs.range);
    m_firstTime = false;
  }

  double x = m_toolSize.getValue();

  double minRange = 1;
  double maxRange = 100;

  double minSize = 2;
  double maxSize = 100;

  m_pointSize =
      ((x - minRange) / (maxRange - minRange) * (maxSize - minSize) + minSize) *
      0.5;

  //  getApplication()->editImage();
}

//-----------------------------------------------------------------------------

void EraserTool::onLeave() {
  if (m_masking) {
    invalidate();
    return;
  }
  draw();
  m_pointSize = -1;
}

//-----------------------------------------------------------------------------

void EraserTool::onActivate() {
  ArtLayer::loadSettings();
  resetMulti();
  m_polyline.clear();
  if (m_masking)
    m_masks->onActivate();
  else
    onEnter();
}

//-----------------------------------------------------------------------------

//! \b pos is added to \b m_track and the first piece of the freehand is drawn.
//! \b m_firstPos is initialized
void EraserTool::startFreehand(const TPointD &pos) {
  m_track.clear();
  m_firstPos = pos;
  m_track.add(TThickPoint(pos, m_thick), getPixelSize() * getPixelSize());
}

//-----------------------------------------------------------------------------

//! \b pos is added to \b m_track and another piece of the freehand is drawn.
void EraserTool::freehandDrag(const TPointD &pos) {
#if defined(MACOSX)
//  m_viewer->enableRedraw(false);
#endif
  m_track.add(TThickPoint(pos, m_thick), getPixelSize() * getPixelSize());
  invalidate(m_track.getModifiedRegion());
}

//-----------------------------------------------------------------------------

//! The freehand is closed (last point added to m_track) and a stroke
//! representing the freehand is created.
void EraserTool::closeFreehand(const TPointD &pos) {
#if defined(MACOSX)
//  m_viewer->enableRedraw(true);
#endif
  if (m_track.isEmpty()) return;
  m_track.add(TThickPoint(m_firstPos, m_thick),
              getPixelSize() * getPixelSize());
  m_track.filterPoints();
  double error = (30.0 / 11) * sqrt(getPixelSize() * getPixelSize());

  // Release the previous stroke if it exists
  if (m_stroke) {
    delete m_stroke;
  }
  m_stroke = m_track.makeStroke(error);
  m_stroke->setStyle(1);
}

//-----------------------------------------------------------------------------

//! A point is added to the m_polyline vector.
void EraserTool::addPointPolyline(const TPointD &pos) {
  m_firstPos = pos;
  m_polyline.push_back(pos);
}

//-----------------------------------------------------------------------------

//! Adds the last pos to \b m_polyline and closes the polyline (adds
//! \b m_polyline.front() to the end of the vector)
void EraserTool::closePolyline(const TPointD &pos) {
  if (m_polyline.size() <= 1) return;
  if (m_polyline.back() != pos) m_polyline.push_back(pos);
  if (m_polyline.back() != m_polyline.front())
    m_polyline.push_back(m_polyline.front());
  invalidate();
}

//-----------------------------------------------------------------------------

std::vector<StrokeSegmentRanges> EraserTool::selectedSegments(
    const TVectorImageP &vi, const TStroke *guide) const {
  return computeSegmentTouchRanges(
      vi, guide, m_selective.getValue(),
      TTool::getApplication()->getCurrentLevelStyleIndex(), getPixelSize(),
      SegmentScope::Visible);
}

void EraserTool::eraseSegments(const TVectorImageP vi, TStroke *eraseStroke) {
  m_segmentChanged = false;
  auto targets     = selectedSegments(vi, eraseStroke);
  if (targets.empty() || !prepareSegmentSplits(vi, targets)) return;
  applySegmentSplits(vi, targets,
                     getApplication()->getCurrentLevel()->getSimpleLevel(),
                     getCurrentFid());
  m_segmentChanged = true;
}

// Convert the union of touched intervals to retained intervals exactly once.
// Validate against the original geometry before altering any drawing.
bool EraserTool::prepareSegmentSplits(
    const TVectorImageP &image, std::vector<StrokeSegmentRanges> &targets) {
  try {
    for (auto &target : targets) {
      std::sort(target.ranges.begin(), target.ranges.end());
      target.ranges = VectorSegment::complement(target.ranges);
      if (!target.ranges.empty())
        image->validateStrokeSplit(target.strokeIndex, target.ranges);
    }
  } catch (const std::exception &error) {
    m_editRejected = true;
    DVGui::warning(QString::fromUtf8(error.what()));
    return false;
  }
  return true;
}

void EraserTool::applySegmentSplits(
    const TVectorImageP &image, const std::vector<StrokeSegmentRanges> &splits,
    TXshSimpleLevel *level, const TFrameId &fid) {
  auto *undo = new UndoEraser(level, fid);
  // Split from the right so pending indices stay valid. Record the actual
  // piece counts, including any joined seam on a self-loop.
  std::vector<int> counts(splits.size(), 0);
  for (int i = static_cast<int>(splits.size()) - 1; i >= 0; --i) {
    const int index = splits[i].strokeIndex;
    undo->addOldStroke(index, image->getVIStroke(index));
    if (splits[i].ranges.empty()) {
      image->deleteStroke(index);
    } else {
      const int before = image->getStrokeCount();
      image->splitStroke(index, splits[i].ranges);
      counts[i] = static_cast<int>(image->getStrokeCount()) - before + 1;
    }
  }
  int offset = 0;
  for (size_t i = 0; i < splits.size(); ++i) {
    const int start = splits[i].strokeIndex + offset;
    for (int j = 0; j < counts[i]; ++j)
      undo->addNewStroke(start + j, image->getVIStroke(start + j));
    offset += counts[i] - 1;
  }
  TUndoManager::manager()->add(undo);
}

void EraserTool::eraseSegmentRange(const TXshSimpleLevelP &level,
                                   const TFrameId &lastFid,
                                   const TVectorImageP &first,
                                   const TVectorImageP &last,
                                   TInbetween::TweenAlgorithm algorithm) {
  const auto samples = vectorEraserSamples(
      level.getPointer(), m_segmentSheet.getPointer(), m_currCell.first,
      m_firstSegmentRow, getFrame(), m_firstFrameId, lastFid, algorithm);
  struct Drawing {
    TFrameId fid;
    TVectorImageP image;
    std::vector<StrokeSegmentRanges> splits;
  };
  std::vector<Drawing> drawings;
  for (const auto &entry : samples) {
    TVectorImageP image = level->getFrame(entry.first, false);
    if (!image) {
      m_editRejected = true;
      DVGui::warning(
          tr("A drawing in the erase range could not be loaded. The erase was "
             "canceled."));
      return;
    }

    // All exposures of a drawing must be hit-tested before the first cut.
    std::map<int, std::vector<DoublePair>> byStroke;
    for (double t : entry.second) {
      std::unique_ptr<TStroke> tap;
      TVectorImageP tween;
      const TStroke *guide = nullptr;
      if (t <= 0.)
        guide = first->getStroke(0);
      else if (t >= 1.)
        guide = last->getStroke(0);
      else {
        tap = tweenSegmentTap(*first->getStroke(0), *last->getStroke(0), t);
        if (tap)
          guide = tap.get();
        else {
          tween = TInbetween(first, last).tween(t);
          if (tween && tween->getStrokeCount()) guide = tween->getStroke(0);
        }
      }
      if (!guide) continue;
      for (const auto &hit : selectedSegments(image, guide)) {
        auto &spans = byStroke[hit.strokeIndex];
        spans.insert(spans.end(), hit.ranges.begin(), hit.ranges.end());
      }
    }
    if (byStroke.empty()) continue;
    Drawing drawing{entry.first, image, {}};
    for (auto &target : byStroke)
      drawing.splits.push_back({target.first, std::move(target.second)});
    if (!prepareSegmentSplits(image, drawing.splits)) return;
    drawings.push_back(std::move(drawing));
  }
  if (drawings.empty()) return;

  for (auto &drawing : drawings) {
    drawing.image = level->getFrame(drawing.fid, true);
    if (!drawing.image) {
      m_editRejected = true;
      DVGui::warning(
          tr("A drawing in the erase range could not be loaded. The erase was "
             "canceled."));
      return;
    }
  }
  TUndoManager::manager()->beginBlock();
  for (const auto &drawing : drawings) {
    applySegmentSplits(drawing.image, drawing.splits, level.getPointer(),
                       drawing.fid);
    level->touchFrame(drawing.fid);
    notifyImageChanged(drawing.fid, level.getPointer());
  }
  TUndoManager::manager()->endBlock();
}

//-----------------------------------------------------------------------------

//! Erases strokes present in \b vi and contained in the region delimited by \b
//! stroke.
/*!Strokes to be erased are searched with the necessary checks on parameters \b
   m_invertOption and \b m_selective.
        If a stroke should be erased, it is inserted in \b eraseStrokes.
        All strokes are erased at the end.*/
void EraserTool::eraseRegion(const TVectorImageP vi, TStroke *stroke) {
  if (!vi || !stroke) return;

  TXshSimpleLevel *level =
      TTool::getApplication()->getCurrentLevel()->getSimpleLevel();
  // Release the previous stroke if it exists
  if (m_undo) {
    delete m_undo;
    m_undo = nullptr;
  }
  m_undo = new UndoEraser(level, getCurrentFid());
  VectorEraser::eraseArea(vi, *stroke, m_invertOption.getValue(),
                          eraseOptions(), *m_undo);
  TUndoManager::manager()->add(m_undo);
  m_undo = nullptr;
}

//-----------------------------------------------------------------------------

//! doErase is called on frames between \b firstFrameId and \b lastFrameId.
/*!Vector \b fids is loaded with TFrameIds of images on which to perform
 * erasure.*/
void EraserTool::doMultiErase(TFrameId &firstFrameId, TFrameId &lastFrameId,
                              const TStroke *firstStroke,
                              const TStroke *lastStroke,
                              EraserTool::EraseFunction eraseFunction) {
  TXshSimpleLevelP sl =
      TTool::getApplication()->getCurrentLevel()->getLevel()->getSimpleLevel();

  std::unique_ptr<TStroke> first(new TStroke());
  std::unique_ptr<TStroke> last(new TStroke());
  *first = *firstStroke;
  *last  = *lastStroke;

  TVectorImageP firstImage = new TVectorImage();
  TVectorImageP lastImage  = new TVectorImage();
  firstImage->addStroke(first.release());  // Transfere posse para a imagem
  lastImage->addStroke(last.release());    // Transfere posse para a imagem

  enum TInbetween::TweenAlgorithm algorithm = TInbetween::LinearInterpolation;
  if (m_multi.getValue() == EASE_IN_INTERPOLATION) {
    algorithm = TInbetween::EaseInInterpolation;
  } else if (m_multi.getValue() == EASE_OUT_INTERPOLATION) {
    algorithm = TInbetween::EaseOutInterpolation;
  } else if (m_multi.getValue() == EASE_IN_OUT_INTERPOLATION) {
    algorithm = TInbetween::EaseInOutInterpolation;
  }

  if (eraseFunction == &EraserTool::eraseSegments)
    return eraseSegmentRange(sl, lastFrameId, firstImage, lastImage, algorithm);

  bool backward = false;
  if (firstFrameId > lastFrameId) {
    std::swap(firstFrameId, lastFrameId);
    backward = true;
  }
  assert(firstFrameId <= lastFrameId);

  std::vector<TFrameId> allFids;
  sl->getFids(allFids);
  std::vector<TFrameId>::iterator i0 = allFids.begin();
  while (i0 != allFids.end() && *i0 < firstFrameId) i0++;
  if (i0 == allFids.end()) return;
  std::vector<TFrameId>::iterator i1 = i0;
  while (i1 != allFids.end() && *i1 <= lastFrameId) i1++;
  assert(i0 < i1);
  std::vector<TFrameId> fids(i0, i1);
  int m = fids.size();
  assert(m > 0);

  // Find the starting frame for the current level in the XSheet.
  TTool::Application *app = TTool::getApplication();
  int startRowInXSheet = 0, endRowInXSheet = 0;
  if (app && app->getCurrentFrame()->isEditingScene()) {
    int currentRow     = getFrame();
    TXsheet *xSheet    = getXsheet();
    TXshColumn *column = xSheet->getColumn(getColumnIndex());
    column->getLevelRange(currentRow, startRowInXSheet, endRowInXSheet);
  }

  TUndoManager::manager()->beginBlock();
  for (int i = 0; i < m; ++i) {
    TFrameId fid = fids[i];
    assert(firstFrameId <= fid && fid <= lastFrameId);
    double t = m > 1 ? (double)i / (double)(m - 1) : 0.5;
    t        = TInbetween::interpolation(t, algorithm);
    // Set the fid as current to notify the image change
    if (app) {
      if (app->getCurrentFrame()->isEditingScene())
        app->getCurrentFrame()->setFrame(startRowInXSheet + fid.getNumber() -
                                         1);
      else
        app->getCurrentFrame()->setFid(fid);
    }
    doErase(backward ? 1 - t : t, sl, fid, firstImage, lastImage,
            eraseFunction);
    notifyImageChanged();
  }
  TUndoManager::manager()->endBlock();
}

//-----------------------------------------------------------------------------

//! \b eraseRegion is called for the correct frame in "Frame Range" mode.
/*!In cases where \b t is different from zero and one, a new \b TVectorImageP is
   generated by calling \b TInbetween.
        The new image contains the stroke to give to eraseRegion. \b fid is the
   TFrameId of the image on which
        erasure should be performed.*/
void EraserTool::doErase(double t, const TXshSimpleLevelP &sl,
                         const TFrameId &fid, const TVectorImageP &firstImage,
                         const TVectorImageP &lastImage,
                         EraserTool::EraseFunction eraseFunction) {
  TVectorImageP img = sl->getFrame(fid, true);
  if (!img) {
    m_editRejected = true;
    DVGui::warning(tr("A drawing in the erase range could not be loaded. The erase was canceled."));
    return;
  }
  if (t == 0)
    (this->*eraseFunction)(img, firstImage->getStroke(0));
  else if (t == 1)
    (this->*eraseFunction)(img, lastImage->getStroke(0));
  else {
    assert(firstImage->getStrokeCount() == 1);
    assert(lastImage->getStrokeCount() == 1);
    TVectorImageP vi = TInbetween(firstImage, lastImage).tween(t);
    assert(vi->getStrokeCount() == 1);
    (this->*eraseFunction)(img, vi->getStroke(0));
  }
}

//-----------------------------------------------------------------------------

//! Performs erasure in "Frame range" mode.
/*! If the first frame has already been selected, call \b doMultiErase;
 otherwise \b m_firstStroke is initialized.*/
void EraserTool::multiErase(TStroke *stroke, const TMouseEvent &e,
                            EraserTool::EraseFunction eraseFunction) {
  TTool::Application *application = TTool::getApplication();
  if (!application) return;

  if (m_firstFrameSelected) {
    if (m_firstStroke && stroke) {
      TFrameId tmpFrameId = getCurrentFid();
      doMultiErase(m_firstFrameId, tmpFrameId, m_firstStroke, stroke,
                   eraseFunction);
      if (m_editRejected) return;
    }
    if (e.isShiftPressed()) {
      // Release the previous stroke if it exists
      if (m_firstStroke) {
        delete m_firstStroke;
      }
      m_firstStroke  = new TStroke(*stroke);
      if (m_segmentSheet) m_firstSegmentRow = getFrame();
      m_firstFrameId = getCurrentFid();
    } else {
      if (application->getCurrentFrame()->isEditingScene()) {
        application->getCurrentColumn()->setColumnIndex(m_currCell.first);
        application->getCurrentFrame()->setFrame(m_currCell.second);
      } else
        application->getCurrentFrame()->setFid(m_veryFirstFrameId);
      resetMulti();
    }
  } else {
    // Release the previous stroke if it exists
    if (m_firstStroke) {
      delete m_firstStroke;
    }
    if (eraseFunction == &EraserTool::eraseSegments) {
      m_firstFrameId = m_veryFirstFrameId = getCurrentFid();
      m_level = application->getCurrentLevel()->getSimpleLevel();
      if (application->getCurrentFrame()->isEditingScene()) {
        m_segmentSheet    = getXsheet();
        m_firstSegmentRow = getFrame();
      }
    }
    m_firstStroke = new TStroke(*stroke);
    if (application->getCurrentFrame()->isEditingScene())
      m_currCell =
          std::pair<int, int>(application->getCurrentColumn()->getColumnIndex(),
                              application->getCurrentFrame()->getFrame());
  }
}

//-----------------------------------------------------------------------------
/*! When the tool is switched during dragging, Erase end processing is performed
 */
void EraserTool::onDeactivate() {
  if (m_masking) return m_masks->onDeactivate();
  if (m_firstStroke) resetMulti();
  if (!m_active) return;
  m_active = false;
  if (m_undo && m_activeImage) stopErase(m_activeImage);
  m_track.clear();
}

// TTool *getEraserTool() {return &eraserTool;}
