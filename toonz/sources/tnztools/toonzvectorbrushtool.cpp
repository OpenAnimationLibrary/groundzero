

#include "toonzvectorbrushtool.h"
#include "trailstamp.h"

// TnzTools includes
#include "tools/toolhandle.h"
#include "tools/toolutils.h"
#include "tools/tooloptions.h"
#include "tools/replicator.h"
#include "tools/artlayer.h"
#include "tools/vectorpaintclip.h"
#include "tools/vectorbrushbuilder.h"
#include "bluredbrush.h"

// TnzQt includes
#include "toonzqt/dvdialog.h"
#include "toonzqt/imageutils.h"
#include "toonzqt/brushpresetbridge.h"
#include "toonzqt/tselectionhandle.h"
#include "toonzqt/selection.h"
#include "toonzqt/styleselection.h"
#include "tundo.h"

// TnzLib includes
#include "toonz/tobjecthandle.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/txsheet.h"
#include "toonz/txshcolumn.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectspline.h"
#include "toonz/rasterstrokegenerator.h"
#include "toonz/ttileset.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/toonzimageutils.h"
#include "toonz/palettecontroller.h"
#include "toonz/stage2.h"
#include "toonz/preferences.h"
#include "toonz/tonionskinmaskhandle.h"
#include "toonz/tscenehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tcamera.h"
#include "toonz/tpalettehandle.h"
#include "toonz/imagestyles.h"
#include "toonz/contouroutline.h"

// TnzCore includes
#include "tstream.h"
#include "tcolorstyles.h"
#include "timage_io.h"
#include "tvectorbrushstyle.h"
#include "tsimplecolorstyles.h"
#include "tvectorimage.h"
#include "tenv.h"
#include "tregion.h"
#include "tinbetween.h"

#include "tgl.h"
#include "trop.h"

// Qt includes
#include <QPainter>
#include <QStringList>
#include <cmath>
#include <exception>
#include <limits>
#include <memory>

using namespace ToolUtils;

TEnv::DoubleVar V_VectorBrushMinSize("InknpaintVectorBrushMinSize", 1);
TEnv::DoubleVar V_VectorBrushMaxSize("InknpaintVectorBrushMaxSize", 5);
TEnv::IntVar V_VectorCapStyle("InknpaintVectorCapStyle", 1);
TEnv::IntVar V_VectorJoinStyle("InknpaintVectorJoinStyle", 1);
TEnv::IntVar V_VectorMiterValue("InknpaintVectorMiterValue", 4);
TEnv::DoubleVar V_BrushAccuracy("InknpaintBrushAccuracy", 100);
TEnv::DoubleVar V_BrushSmooth("InknpaintBrushSmooth", 0.5);
TEnv::IntVar V_BrushDrawOrder("InknpaintVectorDrawOrder", 2);
TEnv::IntVar V_BrushBreakSharpAngles("InknpaintBrushBreakSharpAngles", 0);
TEnv::IntVar V_BrushPressureSensitivity("InknpaintBrushPressureSensitivity", 1);
TEnv::IntVar V_VectorBrushFluidWidth("VectorBrushFluidWidth", 0);
TEnv::StringVar V_VectorBrushPaintMode("VectorBrushPaintMode", "Normal");
TEnv::IntVar V_VectorBrushFrameRange("VectorBrushFrameRange", 0);
TEnv::IntVar V_VectorBrushSnap("VectorBrushSnap", 0);
TEnv::IntVar V_VectorBrushSnapSensitivity("VectorBrushSnapSensitivity", 0);
TEnv::IntVar V_VectorBrushAssistants("VectorBrushAssistants", 1);
TEnv::IntVar V_VectorBrushAutoClose("VectorBrushAutoClose", 0);
TEnv::IntVar V_VectorBrushAutoGroup("VectorBrushAutoGroup", 0);
TEnv::IntVar V_VectorBrushAutoFill("VectorBrushAutoFill", 0);
TEnv::StringVar V_VectorBrushPreset("VectorBrushPreset", "<custom>");

//-------------------------------------------------------------------

#define ROUNDC_WSTR L"round_cap"
#define BUTT_WSTR L"butt_cap"
#define PROJECTING_WSTR L"projecting_cap"
#define ROUNDJ_WSTR L"round_join"
#define BEVEL_WSTR L"bevel_join"
#define MITER_WSTR L"miter_join"
#define CUSTOM_WSTR L"<custom>"

#define LINEAR_WSTR L"Linear"
#define EASEIN_WSTR L"In"
#define EASEOUT_WSTR L"Out"
#define EASEINOUT_WSTR L"In&Out"

#define LOW_WSTR L"Low"
#define MEDIUM_WSTR L"Med"
#define HIGH_WSTR L"High"

const double SNAPPING_LOW    = 5.0;
const double SNAPPING_MEDIUM = 25.0;
const double SNAPPING_HIGH   = 100.0;
namespace {

using VectorBrush::closeOpenStroke;
using VectorBrush::DrawOrder;
using VectorBrush::paintShapeProblem;

// A stroke may generate many frames while holding recursive image locks.
// Report each failure once, after the outer gesture has released its locks.
int paintWarningDepth = 0;
QStringList paintWarnings;
class PaintWarningScope {
public:
  PaintWarningScope() { ++paintWarningDepth; }
  ~PaintWarningScope() {
    if (--paintWarningDepth || paintWarnings.isEmpty()) return;
    const QString message = paintWarnings.join("\n\n");
    paintWarnings.clear();
    DVGui::warning(message);
  }
};
void paintWarning(const QString &message) {
  if (!paintWarnings.contains(message)) paintWarnings.append(message);
}
bool writableDrawing(TTool::Application *app, TXshSimpleLevel *level) {
  if (!app || !level || level->isReadOnly() || level->isSubsequence()) return false;
  if (app->getCurrentFrame()->isEditingScene()) {
    const int index = app->getCurrentColumn()->getColumnIndex();
    if (index < 0) return false;
    auto *column = app->getCurrentXsheet()->getXsheet()->getColumn(
        index);
    if (column && column->isLocked()) return false;
  }
  return true;
}

}  // namespace

static QPainterPath currentSelectionArea(TXshSimpleLevel *level,
    const TVectorImageP &image, bool sameAreaOnAllDrawings) {
  if (sameAreaOnAllDrawings) {
    // An undo or a drawing replacement can keep the cached image alive while
    // removing it from the level. Do not paint using that abandoned snapshot.
    bool found = false;
    std::vector<TFrameId> fids;
    if (level) level->getFids(fids);
    for (const auto &fid : fids)
      if (TVectorImageP(level->getFrame(fid, false)) ==
          VectorPaintClip::selectionMask().image) { found = true; break; }
    if (!found) return {};
  }
  return VectorPaintClip::selectionArea(image, sameAreaOnAllDrawings);
}

//-------------------------------------------------------------------
//
// Gennaro: end
//
//-------------------------------------------------------------------

//===================================================================
//
// Helper functions and classes
//
//-------------------------------------------------------------------

namespace {

//-------------------------------------------------------------------

// Passes on to the editor what an insertion reports.
class EditorInsertSink final : public VectorBrush::InsertSink {
  TTool::Application* m_application;

public:
  explicit EditorInsertSink(TTool::Application* application)
      : m_application(application) {}
  void addUndo(TUndo* undo) override { TUndoManager::manager()->add(undo); }
  void beginUndoBlock() override { TUndoManager::manager()->beginBlock(); }
  void endUndoBlock() override { TUndoManager::manager()->endBlock(); }
  void imageChanged(const TFrameId& fid, TXshSimpleLevel* level) override {
    m_application->getCurrentTool()->getTool()->notifyImageChanged(fid, level);
  }
  void warning(const QString& message) override { paintWarning(message); }
};

// Resolves what an insertion needs from the editor: no stroke is inserted
// while a motion path is edited or in a drawing that cannot be written; the
// level and the drawing default to the current ones.
bool addStrokeToImage(TTool::Application *application, const TVectorImageP &vi,
                      TStroke *stroke, DrawOrder drawOrder,
                      BrushPaintMode::Mode paintMode, bool breakAngles,
                      bool autoGroup, bool autoFill, bool frameCreated,
                      bool levelCreated, TXshSimpleLevel *sLevel = NULL,
                      TFrameId id = TFrameId::NO_FRAME,
                      const QPainterPath *selectionArea = nullptr) {
  if (!vi || !stroke) return false;
  QMutexLocker lock(vi->getMutex());
  const int before = vi->getStrokeCount();
  if (application->getCurrentObject()->isSpline()) {
    application->getCurrentXsheet()->notifyXsheetChanged();
    return false;
  }
  TXshSimpleLevel* sl =
      sLevel ? sLevel : application->getCurrentLevel()->getSimpleLevel();
  if (!writableDrawing(application, sl)) return false;
  const TFrameId fid =
      id != TFrameId::NO_FRAME
          ? id
          : application->getCurrentTool()->getTool()->getCurrentFid();
  VectorBrush::InsertOptions options;
  options.drawOrder     = drawOrder;
  options.paintMode     = paintMode;
  options.breakAngles   = breakAngles;
  options.autoGroup     = autoGroup;
  options.autoFill      = autoFill;
  options.frameCreated  = frameCreated;
  options.levelCreated  = levelCreated;
  options.selectionArea = selectionArea;
  EditorInsertSink sink(application);
  VectorBrush::insertStroke(vi, stroke, options, sl, fid, sink);
  return int(vi->getStrokeCount()) > before;
}

//=========================================================================================================

double computeThickness(double pressure, const TDoublePairProperty &property,
                        bool enablePressure, bool isPath ) {
  // Colour Art strokes, like motion paths, have no thickness
  if (isPath || ArtLayer::target() == ArtLayer::TARGET_COLOUR_ART) return 0.0;
  if (!enablePressure) return property.getValue().second * 0.5;
  double t      = pressure * pressure * pressure;
  double thick0 = property.getValue().first;
  double thick1 = property.getValue().second;
  if (thick1 < 0.0001) thick0 = thick1 = 0.0;
  return (thick0 + (thick1 - thick0) * t) * 0.5;  
}

}  // namespace

//===================================================================
//
// ToonzVectorBrushTool
//
//-----------------------------------------------------------------------------

ToonzVectorBrushTool::ToonzVectorBrushTool(std::string name, int targetType)
    : TTool(name)
    , m_thickness("Size", 0, 1000, 1, 5)
    , m_accuracy("Accuracy:", 1, 100, 20)
    , m_smooth("Smooth:", 0, 50, 0)
    , m_drawOrder("Draw Order")
    , m_paintMode("Paint:")
    , m_selectionMask("Selection Mask:")
    , m_preset("Preset:")
    , m_breakAngles("Break", true)
    , m_pressure("Pressure", true)
    , m_fluidWidth("Fluid Width:", 0, 100, 0)
    , m_snap("Snap", false)
    , m_frameRange("Range:")
    , m_snapSensitivity("Sensitivity:")
    , m_capStyle("Cap")
    , m_joinStyle("Join")
    , m_miterJoinLimit("Miter:", 0, 100, 4)
    , m_assistants("Assistants", true)
    , m_autoClose("Auto Close", false)
    , m_autoGroup("Auto Group", false)
    , m_autoFill("Auto Fill", false)
    , m_styleId()
    , m_minThick()
    , m_maxThick()
    , m_col()
    , m_firstFrame()
    , m_veryFirstFrame()
    , m_veryFirstCol()
    , m_targetType(targetType)
    , m_pixelSize()
    , m_minDistance2()
    , m_snapped()
    , m_snappedSelf()
    , m_active()
    , m_firstTime(true)
    , m_isPath()
    , m_presetsLoaded()
    , m_firstFrameRange(true)
    , m_propertyUpdating() {
  bind(targetType);

  m_thickness.setNonLinearSlider();
  m_smooth.setNonLinearSlider();

  m_prop[0].bind(m_thickness);
  m_prop[0].bind(m_accuracy);
  m_prop[0].bind(m_smooth);
  m_prop[0].bind(m_drawOrder);
  m_prop[0].bind(m_paintMode);
  m_prop[0].bind(m_selectionMask);
  m_prop[0].bind(m_breakAngles);
  m_prop[0].bind(m_pressure);
  m_prop[0].bind(m_fluidWidth);

  m_drawOrder.addValue(L"Over All");
  m_drawOrder.addValue(L"Under All");
  m_drawOrder.addValue(L"Palette Order");

  // In the order of BrushPaintMode::Mode
  m_paintMode.addValue(L"Normal");
  m_paintMode.addValue(L"Paint Fills");
  m_paintMode.addValue(L"Paint Behind");
  m_paintMode.addValue(L"Paint Inside");
  m_paintMode.addValue(L"Paint Selection");
  m_selectionMask.addValue(L"Current Drawing");
  m_selectionMask.addValue(L"Same Area on All Drawings");

  m_prop[0].bind(m_frameRange);
  m_frameRange.addValue(L"Off");
  m_frameRange.addValue(LINEAR_WSTR);
  m_frameRange.addValue(EASEIN_WSTR);
  m_frameRange.addValue(EASEOUT_WSTR);
  m_frameRange.addValue(EASEINOUT_WSTR);

  m_prop[0].bind(m_snap);

  m_prop[0].bind(m_snapSensitivity);
  m_snapSensitivity.addValue(LOW_WSTR);
  m_snapSensitivity.addValue(MEDIUM_WSTR);
  m_snapSensitivity.addValue(HIGH_WSTR);

  m_prop[0].bind(m_assistants);
  m_prop[0].bind(m_autoClose);
  m_prop[0].bind(m_autoGroup);
  m_prop[0].bind(m_autoFill);
  ArtLayer::bindProperties(m_prop[0]);

  m_prop[0].bind(m_preset);
  m_preset.addValue(CUSTOM_WSTR);

  m_prop[1].bind(m_capStyle);
  m_capStyle.addValue(BUTT_WSTR, QString::fromStdWString(BUTT_WSTR));
  m_capStyle.addValue(ROUNDC_WSTR, QString::fromStdWString(ROUNDC_WSTR));
  m_capStyle.addValue(PROJECTING_WSTR,
                      QString::fromStdWString(PROJECTING_WSTR));

  m_prop[1].bind(m_joinStyle);
  m_joinStyle.addValue(MITER_WSTR, QString::fromStdWString(MITER_WSTR));
  m_joinStyle.addValue(ROUNDJ_WSTR, QString::fromStdWString(ROUNDJ_WSTR));
  m_joinStyle.addValue(BEVEL_WSTR, QString::fromStdWString(BEVEL_WSTR));

  m_prop[1].bind(m_miterJoinLimit);
  
  m_drawOrder.setId("DrawOrder");
  m_breakAngles.setId("BreakSharpAngles");
  m_frameRange.setId("FrameRange");
  m_snap.setId("Snap");
  m_snapSensitivity.setId("SnapSensitivity");
  m_preset.setId("BrushPreset");
  m_pressure.setId("PressureSensitivity");
  m_capStyle.setId("Cap");
  m_joinStyle.setId("Join");
  m_miterJoinLimit.setId("Miter");
  m_assistants.setId("Assistants");
  m_autoClose.setId("AutoClose");
  m_autoGroup.setId("AutoGroup");
  m_autoFill.setId("Autofill");

  m_inputmanager.setHandler(this);
  m_modifierLine               = new TModifierLine();
  m_modifierTangents           = new TModifierTangents();
  m_modifierAssistants         = new TModifierAssistants();
  m_modifierSegmentation       = new TModifierSegmentation();
  m_modifierSmoothSegmentation = new TModifierSegmentation(TPointD(1, 1), 3);
  for(int i = 0; i < 3; ++i)
    m_modifierSmooth[i]        = new TModifierSmooth();
  m_modifierSimplify           = new TModifierSimplify();
#ifndef NDEBUG
  m_modifierTest = new TModifierTest();
#endif

  m_inputmanager.addModifier(
      TInputModifierP(m_modifierAssistants.getPointer()));
}

//-------------------------------------------------------------------------------------------------------

unsigned int ToonzVectorBrushTool::getToolHints() const {
  unsigned int h = TTool::getToolHints() & ~HintAssistantsAll;
  if (m_assistants.getValue()) {
    h |= HintReplicators;
    h |= HintReplicatorsPoints;
    h |= HintReplicatorsEnabled;
  }
  return h;
}
  
//-------------------------------------------------------------------------------------------------------

ToolOptionsBox *ToonzVectorBrushTool::createOptionsBox() {
  TPaletteHandle *currPalette =
      TTool::getApplication()->getPaletteController()->getCurrentLevelPalette();
  ToolHandle *currTool = TTool::getApplication()->getCurrentTool();
  return new BrushToolOptionsBox(0, this, currPalette, currTool);
}

//-------------------------------------------------------------------------------------------------------

void ToonzVectorBrushTool::updateTranslation() {
  m_thickness.setQStringName(tr("Size"));
  m_accuracy.setQStringName(tr("Accuracy:"));
  m_smooth.setQStringName(tr("Smooth:"));
  m_drawOrder.setQStringName(tr("Draw Order:"));
  m_drawOrder.setItemUIName(L"Over All", tr("Over All"));
  m_drawOrder.setItemUIName(L"Under All", tr("Under All"));
  m_drawOrder.setItemUIName(L"Palette Order", tr("Palette Order"));
  m_paintMode.setQStringName(tr("Paint:"));
  m_paintMode.setItemUIName(L"Normal", tr("Normal"));
  m_paintMode.setItemUIName(L"Paint Fills", tr("Paint Fills"));
  m_paintMode.setItemUIName(L"Paint Behind", tr("Paint Behind"));
  m_paintMode.setItemUIName(L"Paint Inside", tr("Paint Inside"));
  m_paintMode.setItemUIName(L"Paint Selection", tr("Paint Selection"));
  m_selectionMask.setQStringName(tr("Selection Mask:"));
  m_selectionMask.setItemUIName(L"Current Drawing", tr("Current Drawing"));
  m_selectionMask.setItemUIName(L"Same Area on All Drawings", tr("Same Area on All Drawings"));
  m_preset.setQStringName(tr("Preset:"));
  m_preset.setItemUIName(CUSTOM_WSTR, tr("<custom>"));
  m_breakAngles.setQStringName(tr("Break"));
  m_pressure.setQStringName(tr("Pressure"));
  m_fluidWidth.setQStringName(tr("Fluid Width:"));
  m_capStyle.setQStringName(tr("Cap"));
  m_joinStyle.setQStringName(tr("Join"));
  m_miterJoinLimit.setQStringName(tr("Miter:"));
  m_frameRange.setQStringName(tr("Range:"));
  m_snap.setQStringName(tr("Snap"));
  m_snapSensitivity.setQStringName("");
  m_assistants.setQStringName(tr("Assistants"));
  m_autoClose.setQStringName(tr("Auto Close"));
  m_autoGroup.setQStringName(tr("Auto Group"));
  m_autoFill.setQStringName(tr("Auto Fill"));
  m_frameRange.setItemUIName(L"Off", tr("Off"));
  m_frameRange.setItemUIName(LINEAR_WSTR, tr("Linear"));
  m_frameRange.setItemUIName(EASEIN_WSTR, tr("In"));
  m_frameRange.setItemUIName(EASEOUT_WSTR, tr("Out"));
  m_frameRange.setItemUIName(EASEINOUT_WSTR, tr("In&Out"));
  m_snapSensitivity.setItemUIName(LOW_WSTR, tr("Low"));
  m_snapSensitivity.setItemUIName(MEDIUM_WSTR, tr("Med"));
  m_snapSensitivity.setItemUIName(HIGH_WSTR, tr("High"));
  m_capStyle.setItemUIName(BUTT_WSTR, tr("Butt cap"));
  m_capStyle.setItemUIName(ROUNDC_WSTR, tr("Round cap"));
  m_capStyle.setItemUIName(PROJECTING_WSTR, tr("Projecting cap"));
  m_joinStyle.setItemUIName(MITER_WSTR, tr("Miter join"));
  m_joinStyle.setItemUIName(ROUNDJ_WSTR, tr("Round join"));
  m_joinStyle.setItemUIName(BEVEL_WSTR, tr("Bevel join"));
  ArtLayer::updateTranslation();
}

//---------------------------------------------------------------------------------------------------

void ToonzVectorBrushTool::onActivate() {
  ArtLayer::loadSettings();
  if (m_firstTime) {
    m_firstTime = false;

    std::wstring wpreset =
        QString::fromStdString(V_VectorBrushPreset.getValue()).toStdWString();
    if (wpreset != CUSTOM_WSTR) {
      initPresets();
      if (!m_preset.isValue(wpreset)) wpreset = CUSTOM_WSTR;
      m_preset.setValue(wpreset);
      V_VectorBrushPreset = m_preset.getValueAsString();
      loadPreset();
    } else
      loadLastBrush();
  }
  resetFrameRange();
  updateModifiers();
  m_skipStrokeUntilDown = false;
  // TODO:app->editImageOrSpline();
}

//--------------------------------------------------------------------------------------------------

void ToonzVectorBrushTool::onImageChanged() {
  if (m_active) m_skipStrokeUntilDown = true;
  m_inputmanager.reset();
  m_active = false;
  m_tracks.clear();
}

//-----------------------------------------------------------------------------

void ToonzVectorBrushTool::onDeactivate() {
  /*---
   * ドラッグ中にツールが切り替わった場合に備え、onDeactivateにもMouseReleaseと同じ処理を行う
   * ---*/

  // End current stroke.
  m_inputmanager.finishTracks();
  resetFrameRange();
  m_skipStrokeUntilDown = false;
}

//--------------------------------------------------------------------------------------------------

void ToonzVectorBrushTool::inputMouseMove(
  const TPointD &position, const TInputState &state )
{
  struct Locals {
    ToonzVectorBrushTool *m_this;

    void setValue(TDoublePairProperty &prop,
                  const TDoublePairProperty::Value &value) {
      prop.setValue(value);

      m_this->onPropertyChanged(prop.getName());
      TTool::getApplication()->getCurrentTool()->notifyToolChanged();
    }

    void addMinMax(TDoublePairProperty &prop, double min, double max) {
      if (min == 0.0 && max == 0.0) return;
      const TDoublePairProperty::Range &range = prop.getRange();

      TDoublePairProperty::Value value = prop.getValue();
      value.first += min;
      value.second += max;
      if (value.first > value.second) value.first = value.second;
      value.first  = tcrop(value.first, range.first, range.second);
      value.second = tcrop(value.second, range.first, range.second);

      setValue(prop, value);
    }

  } locals = {this};

  const double pixelToStage = Stage::inch / m_cameraDpi;
  TPointD halfThick(m_maxThick * 0.5 * pixelToStage,
                    m_maxThick * 0.5 * pixelToStage);
  TRectD invalidateRect(m_brushPos - halfThick, m_brushPos + halfThick);

  const bool resizeBrush =
      Preferences::instance()->useCtrlAltToResizeBrushEnabled() &&
      state.isKeyPressed(TKey::control) && state.isKeyPressed(TKey::alt) &&
      !state.isKeyPressed(TKey::shift);

  if (resizeBrush) {
    // Resize the brush if CTRL+ALT is pressed and the preference is enabled.
    const TPointD &diff = position - m_mousePos;
    double max          = diff.x / (2.0 * pixelToStage);
    double min          = diff.y / (2.0 * pixelToStage);

    locals.addMinMax(m_thickness, min, max);

    double radius = m_thickness.getValue().second * 0.5 * pixelToStage;
    halfThick = TPointD(radius, radius);
  } else {
    m_brushPos = position;
  }

  m_mousePos = position;

  invalidateRect += TRectD(m_brushPos - halfThick, m_brushPos + halfThick);

  if (m_minThick == 0 && m_maxThick == 0) {
    m_minThick = m_thickness.getValue().first;
    m_maxThick = m_thickness.getValue().second;
  }

  invalidate(invalidateRect.enlarge(10));
}

//--------------------------------------------------------------------------------------------------

void ToonzVectorBrushTool::deleteStrokes(StrokeList &strokes) {
  for(StrokeList::iterator i = strokes.begin(); i != strokes.end(); ++i)
    delete *i;
  strokes.clear();
}

//--------------------------------------------------------------------------------------------------

void ToonzVectorBrushTool::copyStrokes(StrokeList &dst, const StrokeList &src) {
  deleteStrokes(dst);
  dst.reserve(src.size());
  for(StrokeList::const_iterator i = src.begin(); i != src.end(); ++i)
    dst.push_back(new TStroke(**i));
}

//--------------------------------------------------------------------------------------------------

void ToonzVectorBrushTool::inputSetBusy(bool busy) {
  PaintWarningScope warningScope;
  if (m_active == busy) return;
  
  if (busy) {
    
    // begin painting //////////////////////////
    
    m_styleId = 0;
    m_bypassAutoClose = m_inputmanager.state.isKeyPressed(TKey::shift);
    m_tracks.clear();
    m_trailSelection      = TrailCycle::Selection();
    m_trailCanStamp       = false;
    m_trailGesturePalette = TPaletteP();

    TTool::Application *app = TTool::getApplication();
    if (!app)
      return;

    m_isPath = app->getCurrentObject()->isSpline();
    if (m_isPath) {
      m_currentColor = TPixel32::Red;
      m_active = true;
      return;
    }
    
    // todo: gestire autoenable
    if ( app->getCurrentColumn()->getColumnIndex() < 0
      && !app->getCurrentFrame()->isEditingLevel() )
      return;
    if (!getImage(true))// Image is touched in preLeftButtonDown
      return;
    if (!app->getCurrentLevel()->getLevel())
      return;

    // nel caso che il colore corrente sia un cleanup/studiopalette color
    // oppure il colore di un colorfield
    if (TColorStyle *cs = app->getCurrentLevelStyle()) {
      TRasterStyleFx *rfx = cs->getRasterStyleFx();
      if (BrushPaintMode::makesShape(currentPaintMode())
              ? !cs->isRegionStyle()
              : (!cs->isStrokeStyle() && (!rfx || !rfx->isInkStyle())))
        return;
      m_styleId = app->getCurrentLevelStyleIndex();
      m_currentColor = cs->getAverageColor();
      m_currentColor.m = 255;

      int trailFrameCount = 0;
      if (TVectorImagePatternStrokeStyle *trailStyle =
              dynamic_cast<TVectorImagePatternStrokeStyle *>(cs))
        trailFrameCount = trailStyle->getLevelFrameCount();
      else if (TRasterImagePatternStrokeStyle *trailStyle =
                   dynamic_cast<TRasterImagePatternStrokeStyle *>(cs))
        trailFrameCount = trailStyle->getLevelFrameCount();
      m_trailCanStamp          = trailFrameCount > 0;
      TVectorImageP trailImage = getImage(true);
      if (!trailImage || !trailImage->getPalette()) return;
      m_trailGesturePalette = trailImage->getPalette();
      const TrailCycle::StyleKey key{m_trailGesturePalette.getPointer(),
                                     m_styleId, cs->getBrushIdName()};
      const auto mode = m_frameRange.getIndex() ? TrailCycle::Mode::Off
                                                : TrailStyles::getMode(cs);
      const int startOffset =
          m_frameRange.getIndex() ? -1 : TrailStyles::startFrameIndex(cs);
      m_trailSelection =
          m_trailState.begin(mode, key, trailFrameCount, startOffset);
    } else {
      m_styleId      = 1;
      m_currentColor = TPixel32::Black;
    }

    m_active = true;

    return;  // painting has begun
  }

  // end painting //////////////////////////
  
  m_active = false;
  
  // clear tracks automatically when return from this function
  struct Cleanup {
    ToonzVectorBrushTool &owner;
    inline ~Cleanup() {
      owner.m_tracks.clear();
      owner.m_trailSelection      = TrailCycle::Selection();
      owner.m_trailCanStamp       = false;
      owner.m_trailGesturePalette = TPaletteP();
      owner.invalidate();
    }
  } cleanup = {*this};

  // remove empty tracks
  for(TrackList::iterator i = m_tracks.begin(); i != m_tracks.end(); )
    if (i->isEmpty()) i = m_tracks.erase(i); else ++i;
  
  if (m_tracks.empty())
    return;
  
  // make motion path (if need)
    
  if (m_isPath) {
    double error = 20.0 * m_pixelSize;

    m_tracks.resize(1);
    TStroke *stroke = m_tracks.front().makeStroke(error);

    TVectorImageP vi = getImage(true);
    if (!vi) return;

    if (!isJustCreatedSpline(vi.getPointer())) {
      m_currentColor = TPixel32::Green;
      invalidate();
      int ret = DVGui::MsgBox(
        QString("Are you sure you want to replace the motion path?"),
        QObject::tr("Yes"), QObject::tr("No"), 0 );
      if (ret != 1)
        return; // 1 here means "Yes" button
    }

    QMutexLocker lock(vi->getMutex());

    TUndo *undo = new UndoPath(
      getXsheet()->getStageObject(getObjectId())->getSpline() );

    while(vi->getStrokeCount() > 0) vi->deleteStroke(0);
    vi->addStroke(stroke, false);

    notifyImageChanged();
    TUndoManager::manager()->add(undo);

    return; // done with motion path
  }
  
  // paint regular strokes
  
  TVectorImageP vi = getImage(true);
  if (!vi) return;
  QMutexLocker lock(vi->getMutex());
  TTool::Application *app = TTool::getApplication();
  
  // prepare strokes
    
  StrokeList strokes;
  strokes.reserve(m_tracks.size());
  for(TrackList::iterator i = m_tracks.begin(); i != m_tracks.end(); ++i) {
    StrokeGenerator &track = *i;
    
    track.filterPoints();
    double error = 30.0/(1 + 0.5 * m_accuracy.getValue())*m_pixelSize;
    TStroke *stroke = track.makeStroke(error);
    bool isClickStamp = false;

    // Promote only newly drawn point-like Trails, not ordinary brush dots,
    // motion paths, Frame Range endpoints, or any nonzero-length drag.
    if (m_trailCanStamp && !m_frameRange.getIndex() &&
        stroke->getLength() == 0.0) {
      std::vector<TThickPoint> points;
      stroke->getControlPoints(points);
      std::array<TThickPoint, 5> carrier;
      if (TrailStamp::makeClickCarrier(points, carrier)) {
        stroke->reshape(carrier.data(), int(carrier.size()));
        // Snap can flag a stationary click as self-snapped. The carrier must
        // remain open; closing it would remove its directional extent.
        track.setLoop(false);
        isClickStamp = true;
      }
    }

    stroke->setStyle(m_styleId);
    ArtLayer::applyTarget(*stroke);

    TStroke::OutlineOptions &options = stroke->outlineOptions();
    options.m_capStyle   = m_capStyle.getIndex();
    options.m_joinStyle  = m_joinStyle.getIndex();
    options.m_miterUpper = m_miterJoinLimit.getValue();
    if (m_trailSelection.active) {
      options.m_patternFrameOffset = m_trailSelection.offset;
      options.m_patternFrameStep   = m_trailSelection.step;
    }

    if ( stroke->getControlPointCount() == 3
      && stroke->getControlPoint(0) != stroke->getControlPoint(2) )
                                        // gli stroke con solo 1 chunk vengono
                                        // fatti dal tape tool...e devono venir
                                        // riconosciuti come speciali di
                                        // autoclose proprio dal fatto che
                                        // hanno 1 solo chunk.
      stroke->insertControlPoints(0.5);

    // Keep the single-click carrier open even when Auto Close is enabled.
    if (!isClickStamp) {
      if ((!m_frameRange.getIndex() || autoCloseEnabled()) && track.getLoop())
        stroke->setSelfLoop(true);
      if (autoCloseEnabled()) closeOpenStroke(stroke);
    }

    strokes.push_back(stroke);
  }

  // add stroke to image
  
  if (m_frameRange.getIndex()) {
    // frame range stroke
    if (m_firstFrameId == -1) {
      // remember strokes for first srame
      copyStrokes(m_firstStrokes, strokes);
      m_firstFrameId = getFrameId();
      m_rangeTracks  = m_tracks;
      
      if (app) {
        m_col        = app->getCurrentColumn()->getColumnIndex();
        m_firstFrame = app->getCurrentFrame()->getFrame();
      }
      
      if (m_firstFrameRange) {
        m_veryFirstCol     = m_col;
        m_veryFirstFrame   = m_firstFrame;
        m_veryFirstFrameId = m_firstFrameId;
      }
    } else
    if (m_firstFrameId == getFrameId()) {
      // painted of first frame again, so
      // just replace the remembered strokes for first frame
      copyStrokes(m_firstStrokes, strokes);
      m_rangeTracks = m_tracks;
    } else {
      // paint frame range strokes
      TFrameId currentId = getFrameId();
      int curCol   = app ? app->getCurrentColumn()->getColumnIndex() : 0;
      int curFrame = app ? app->getCurrentFrame()->getFrame()        : 0;
      
      if (size_t count = std::min(m_firstStrokes.size(), strokes.size())) {
        bool valid = true;
        for (size_t i = 0; i < count && valid; ++i)
          valid = doFrameRangeStrokes(m_firstFrameId, m_firstStrokes[i], getFrameId(),
              strokes[i], m_frameRange.getIndex(), m_breakAngles.getValue(),
              m_autoGroup.getValue(), m_autoFill.getValue() && !m_bypassAutoClose,
              m_firstFrameRange, true, false, currentPaintMode(), true);
        TUndoManager::manager()->beginBlock();
        for(size_t i = 0; valid && i < count; ++i)
          doFrameRangeStrokes(m_firstFrameId, m_firstStrokes[i], getFrameId(),
                              strokes[i], m_frameRange.getIndex(),
                              m_breakAngles.getValue(), m_autoGroup.getValue(),
                              m_autoFill.getValue() && !m_bypassAutoClose,
                              m_firstFrameRange, true, true,
                              currentPaintMode());
        TUndoManager::manager()->endBlock();
      }
      
      if (m_inputmanager.state.isKeyPressed(TInputState::Key::control)) {
        if (app && m_firstFrameId > currentId) {
          if (app->getCurrentFrame()->isEditingScene()) {
            app->getCurrentColumn()->setColumnIndex(curCol);
            app->getCurrentFrame()->setFrame(curFrame);
          } else {
            app->getCurrentFrame()->setFid(currentId);
          }
        }
        
        resetFrameRange();
        copyStrokes(m_firstStrokes, strokes);
        m_rangeTracks     = m_tracks;
        m_firstFrameId    = currentId;
        m_firstFrameRange = false;
      } else {
        if (app) {
          if (app->getCurrentFrame()->isEditingScene()) {
            app->getCurrentColumn()->setColumnIndex(m_veryFirstCol);
            app->getCurrentFrame()->setFrame(m_veryFirstFrame);
          } else {
            app->getCurrentFrame()->setFid(m_veryFirstFrameId);
          }
        }
        resetFrameRange();
      }
    }
  } else {
    // regular paint strokes
    // Tween centerlines first, then apply the chosen paint operation in every
    // destination drawing. Guided Drawing never silently changes Paint mode.
    const BrushPaintMode::Mode paintMode = currentPaintMode();
    TUndoManager::manager()->beginBlock();
    bool strokeCommitted = false;
    for(StrokeList::iterator i = strokes.begin(); i != strokes.end(); ++i) {
      TStroke *stroke = *i;
      const int previousCount = vi->getStrokeCount();
      const QPainterPath mask = paintMode == BrushPaintMode::MODE_PAINT_SELECTION
          ? currentSelectionArea(app->getCurrentLevel()->getSimpleLevel(), vi,
                                 m_selectionMask.getIndex() == 1) : QPainterPath();
      const bool committed = addStrokeToImage(app, vi, stroke, (DrawOrder)m_drawOrder.getIndex(),
                       paintMode, m_breakAngles.getValue(),
                       m_autoGroup.getValue(),
                       m_autoFill.getValue() && !m_bypassAutoClose,
                       m_isFrameCreated, m_isLevelCreated, nullptr,
                       TFrameId::NO_FRAME,
                       paintMode == BrushPaintMode::MODE_PAINT_SELECTION ? &mask : nullptr);
      strokeCommitted = strokeCommitted || committed;

      if (committed && (Preferences::instance()->getGuidedDrawingType() == 1 ||
          Preferences::instance()->getGuidedDrawingType() == 2) &&
          Preferences::instance()->getGuidedAutoInbetween())
      {
        TFrameId fId = getFrameId();
        doGuidedAutoInbetween(
            fId, vi, stroke, m_breakAngles.getValue(), m_autoGroup.getValue(),
            m_autoFill.getValue() && !m_bypassAutoClose, false, paintMode,
            previousCount);
        if (app->getCurrentFrame()->isEditingScene())
          app->getCurrentFrame()->setFrame( app->getCurrentFrame()->getFrameIndex() );
        else
          app->getCurrentFrame()->setFid(fId);
      }
    }
    TUndoManager::manager()->endBlock();

    if (m_trailSelection.updatesCursor && strokeCommitted) {
      m_trailPalette = m_trailGesturePalette;
      m_trailState.commit(m_trailSelection, true);
    }
  }
  
  deleteStrokes(strokes);
}

//--------------------------------------------------------------------------------------------------

void ToonzVectorBrushTool::inputPaintTracks(const TTrackList &tracks) {
  if (tracks.empty()) return;
  if (m_inputmanager.state.isKeyPressed(TKey::shift)) m_bypassAutoClose = true;

  TRectD invalidateRect;

  size_t count = m_isPath ? 1 : tracks.size();
  // Fluid Width: the speed history is kept per track, point by point, in step
  // with the stroke generators (a new stroke starts with empty m_tracks).
  const bool fluid = m_fluidActive && !m_isPath;
  if (m_tracks.empty()) m_fluidFilters.clear();
  m_tracks.resize(count);
  if (fluid) m_fluidFilters.resize(count);
  const double fluidUnit = m_pixelSize > 1e-9 ? m_pixelSize : 1.0;
  for(size_t i = 0; i < count; ++i) {
    const TTrack &track = *tracks[i];
    StrokeGenerator &gen = m_tracks[i];
    
    while(track.pointsRemoved) {
      gen.pop();
      if (fluid) m_fluidFilters[i].pop();
      --track.pointsRemoved;
    }
    
    while(track.pointsAdded) {
      const TTrackPoint &p = track.current();
      double t = computeThickness(p.pressure, m_thickness, m_pressure.getValue(), m_isPath);
      // thinner where the pen moves fast; speed is measured in screen pixels
      if (fluid)
        t *=
            m_fluidFilters[i].push(p.time, p.length / fluidUnit, m_fluidParams);
      gen.add(TThickPoint(p.position, t * Stage::inch / m_cameraDpi), 0);
      --track.pointsAdded;
    }
    
    bool loop = m_snappedSelf
            && track.fixedFinished()
            && !track.empty()
            && areAlmostEqual(track.front().position, track.back().position);
    gen.setLoop(loop);
    
    invalidateRect += gen.getLastModifiedRegion();
    if (!i) {
      TPointD halfThick(m_maxThick * 0.5, m_maxThick * 0.5);
      invalidateRect += TRectD(m_brushPos - halfThick, m_brushPos + halfThick);
      m_brushPos = m_mousePos = track.current().position;
      invalidateRect += TRectD(m_brushPos - halfThick, m_brushPos + halfThick);
    }
  }
  
  if (!invalidateRect.isEmpty()) {
    if (m_isPath) {
      if (getViewer()) getViewer()->GLInvalidateRect(invalidateRect);
    } else {
      invalidate(invalidateRect.enlarge(10));
    }
  }
}

//--------------------------------------------------------------------------------------------------

void ToonzVectorBrushTool::updateModifiers() {
  m_pixelSize = getPixelSize();
  m_cameraDpi = getApplication()->getCurrentScene()->getScene()->getCurrentCamera()->getDpi().x;
  int smoothRadius = (int)round(m_smooth.getValue());
  m_modifierAssistants->magnetism = m_assistants.getValue() ? 1 : 0;
  m_fluidParams                   = FluidWidth::Params(m_fluidWidth.getValue());
  m_fluidActive                   = m_fluidWidth.getValue() > 0;
  m_modifierSegmentation->setStep(TPointD(m_pixelSize, m_pixelSize));
  m_modifierSmoothSegmentation->setStep(TPointD(2*m_pixelSize, 2*m_pixelSize));
  m_modifierSimplify->step = 2*m_pixelSize;
  m_inputmanager.drawPreview = false;

  m_modifierReplicate.clear();
  if (m_assistants.getValue())
    TReplicator::scanReplicators(this, nullptr, &m_modifierReplicate, false, true, false, false, nullptr);
  
  m_inputmanager.clearModifiers();
  m_inputmanager.addModifier(TInputModifierP(m_modifierTangents.getPointer()));
  if (smoothRadius > 0) {
    m_inputmanager.addModifier(TInputModifierP(m_modifierSmoothSegmentation.getPointer()));
    for(int i = 0; i < 3; ++i) {
      m_modifierSmooth[i]->radius = smoothRadius;
      m_inputmanager.addModifier(TInputModifierP(m_modifierSmooth[i].getPointer()));
    }
  }
  m_inputmanager.addModifier(TInputModifierP(m_modifierAssistants.getPointer()));
#ifndef NDEBUG
  m_inputmanager.addModifier(TInputModifierP(m_modifierTest.getPointer()));
#endif
  m_inputmanager.addModifiers(m_modifierReplicate);
  m_inputmanager.addModifier(TInputModifierP(m_modifierSegmentation.getPointer()));
  m_inputmanager.addModifier(TInputModifierP(m_modifierSimplify.getPointer()));
}

//--------------------------------------------------------------------------------------------------

bool ToonzVectorBrushTool::preLeftButtonDown() {
  PaintWarningScope warningScope;
  if (getViewer() && getViewer()->getGuidedStrokePickerMode()) return false;
  auto *app = getApplication();
  auto *level = app ? app->getCurrentLevel()->getSimpleLevel() : nullptr;
  if (level && !writableDrawing(app, level)) return false;
  const auto mode = currentPaintMode();
  if (BrushPaintMode::makesShape(mode)) {
    auto *style = app ? app->getCurrentLevelStyle() : nullptr;
    if (!style || !style->isRegionStyle()) {
      paintWarning(tr("This Paint mode requires a fill-capable palette style."));
      return false;
    }
    if (m_thickness.getValue().second <= 0 ||
        ArtLayer::target() == ArtLayer::TARGET_COLOUR_ART) {
      paintWarning(tr("This Paint mode requires a brush with nonzero width. Choose a Line Art brush target."));
      return false;
    }
  }
  if (mode == BrushPaintMode::MODE_PAINT_INSIDE ||
      mode == BrushPaintMode::MODE_PAINT_SELECTION) {
    TVectorImageP image = getImage(false);
    if (!image || (mode == BrushPaintMode::MODE_PAINT_SELECTION &&
        currentSelectionArea(level, image, m_selectionMask.getIndex() == 1).isEmpty())) {
      paintWarning(tr("Choose an existing drawing and an editable filled region or a current Selection-tool mask before painting. No drawing was created."));
      return false;
    }
  }
  updateModifiers();
  touchImage();
  if (m_isFrameCreated) {
    // When the xsheet frame is selected, whole viewer will be updated from
    // SceneViewer::onXsheetChanged() on adding a new frame.
    // We need to take care of a case when the level frame is selected.
    if (m_application->getCurrentFrame()->isEditingLevel()) invalidate();
  }
  return true;
}

//--------------------------------------------------------------------------------------------------

void ToonzVectorBrushTool::handleMouseEvent(MouseEventType type,
                                          const TPointD &pos,
                                          const TMouseEvent &e)
{
  TTimerTicks t = TToolTimer::ticks();
  bool alt      = e.getModifiersMask() & TMouseEvent::ALT_KEY;
  bool shift    = e.getModifiersMask() & TMouseEvent::SHIFT_KEY;
  bool control  = e.getModifiersMask() & TMouseEvent::CTRL_KEY;

  // Latch the override for the whole stroke, including Shift at pen-up.
  if (m_active && shift) m_bypassAutoClose = true;

  if (shift && !m_autoClose.getValue() && type == ME_DOWN &&
      e.button() == Qt::LeftButton && !m_active) {
    m_modifierAssistants->magnetism = 0;
    // A straight line has only its two end points, so it keeps one width.
    m_fluidActive = false;
    m_inputmanager.clearModifiers();
    m_inputmanager.addModifier(TInputModifierP(m_modifierLine.getPointer()));
    m_inputmanager.addModifier(TInputModifierP(m_modifierAssistants.getPointer()));
    m_inputmanager.addModifiers(m_modifierReplicate);
    m_inputmanager.addModifier(TInputModifierP(m_modifierSegmentation.getPointer()));
    m_inputmanager.addModifier(TInputModifierP(m_modifierSimplify.getPointer()));
    m_inputmanager.drawPreview = true;
  }

  if (alt != m_inputmanager.state.isKeyPressed(TKey::alt))
    m_inputmanager.keyEvent(alt, TKey::alt, t, nullptr);
  if (shift != m_inputmanager.state.isKeyPressed(TKey::shift))
    m_inputmanager.keyEvent(shift, TKey::shift, t, nullptr);
  if (control != m_inputmanager.state.isKeyPressed(TKey::control))
    m_inputmanager.keyEvent(control, TKey::control, t, nullptr);

  if (m_skipStrokeUntilDown) {
    if (type == ME_DOWN)
      m_skipStrokeUntilDown = false;
    else if (type != ME_MOVE)
      return;
  }

  TPointD snappedPos = pos;
  bool pickerMode = getViewer() && getViewer()->getGuidedStrokePickerMode();
  bool snapInvert = alt && (!control || type == ME_MOVE || type == ME_DOWN);
  bool snapEnabled = !pickerMode && (snapInvert != m_snap.getValue());
  snap(pos, snapEnabled, m_active);
  if (m_snapped)
    snappedPos = m_snapPoint;
  if (m_snappedSelf && type == ME_UP)
    snappedPos = m_snapPointSelf;
  
  if (type == ME_MOVE) {
    qApp->processEvents(QEventLoop::ExcludeUserInputEvents);
    THoverList hovers(1, snappedPos);
    m_inputmanager.hoverEvent(hovers);
  } else
  if (pickerMode) {
    if (type == ME_DOWN) getViewer()->doPickGuideStroke(pos);
  } else {
    int    deviceId    = e.isTablet() ? 1 : 0;
    bool   hasPressure = e.isTablet();
    double pressure    = hasPressure ? e.m_pressure : 1.0;
    bool   final       = type == ME_UP;
    m_inputmanager.trackEvent(
      deviceId, 0, snappedPos, pressure, TPointD(), hasPressure, false, final, t);
    m_inputmanager.processTracks();
  }
}

//--------------------------------------------------------------------------------------------------

void ToonzVectorBrushTool::leftButtonDown(const TPointD &pos,
                                        const TMouseEvent &e) {
  handleMouseEvent(ME_DOWN, pos, e);
}
void ToonzVectorBrushTool::leftButtonDrag(const TPointD &pos,
                                        const TMouseEvent &e) {
  handleMouseEvent(ME_DRAG, pos, e);
}
void ToonzVectorBrushTool::leftButtonUp(const TPointD &pos,
                                      const TMouseEvent &e) {
  handleMouseEvent(ME_UP, pos, e);
}
void ToonzVectorBrushTool::mouseMove(const TPointD &pos, const TMouseEvent &e) {
  handleMouseEvent(ME_MOVE, pos, e);
}

//--------------------------------------------------------------------------------------------------

bool ToonzVectorBrushTool::keyDown(QKeyEvent *event) {
  if (m_active && event->key() == Qt::Key_Shift) m_bypassAutoClose = true;
  if (event->key() == Qt::Key_Escape) resetFrameRange();
  return false;
}

//--------------------------------------------------------------------------------------------------

bool ToonzVectorBrushTool::doFrameRangeStrokes(
    TFrameId firstFrameId, TStroke *firstStroke, TFrameId lastFrameId,
    TStroke *lastStroke, int interpolationType, bool breakAngles,
    bool autoGroup, bool autoFill, bool drawFirstStroke, bool drawLastStroke,
    bool withUndo, BrushPaintMode::Mode paintMode, bool validateOnly) {
  PaintWarningScope warningScope;
  auto *app = getApplication();
  auto *sl = app ? app->getCurrentLevel()->getSimpleLevel() : nullptr;
  if (!writableDrawing(app, sl) || !firstStroke || !lastStroke) return false;
  if (firstFrameId.isNoFrame() || lastFrameId.isNoFrame() ||
      firstFrameId.isEmptyFrame() || lastFrameId.isEmptyFrame()) return false;
  if (firstFrameId > lastFrameId) {
    std::swap(firstFrameId, lastFrameId);
    std::swap(firstStroke, lastStroke);
    std::swap(drawFirstStroke, drawLastStroke);
  }
  TVectorImageP firstImage = new TVectorImage, lastImage = new TVectorImage;
  firstImage->addStroke(new TStroke(*firstStroke), false);
  lastImage->addStroke(new TStroke(*lastStroke), false);
  if (autoCloseEnabled()) {
    closeOpenStroke(firstImage->getStroke(0));
    closeOpenStroke(lastImage->getStroke(0));
  }
  std::vector<TFrameId> allFids;
  sl->getFids(allFids);
  auto begin = std::lower_bound(allFids.begin(), allFids.end(), firstFrameId);
  auto end = std::upper_bound(begin, allFids.end(), lastFrameId);
  if (begin == end || *begin != firstFrameId || *(end - 1) != lastFrameId)
    return false;
  const int count = int(end - begin);
  struct PlannedStroke {
    TFrameId fid;
    TVectorImageP image;
    std::shared_ptr<TStroke> stroke;
    QPainterPath constraint;
  };
  std::vector<PlannedStroke> plan;
  // Resolve every destination before editing any of them. No scene frame
  // switching is needed: explicit level/frame IDs also keep undo correct
  // when an exposure row differs from its drawing number.
  try {
    for (int i = 0; i < count; ++i) {
      const auto fid = *(begin + i);
      if ((fid == firstFrameId && !drawFirstStroke) ||
          (fid == lastFrameId && !drawLastStroke)) continue;
      const double t = count > 1 ? double(i) / (count - 1) : 0.;
      double amount = t;
      switch (interpolationType) {
      case 2: amount = t * (2 - t); break;
      case 3: amount = t * t; break;
      case 4: amount = t * t * (3 - 2 * t); break;
      }
      TVectorImageP tween = t == 0 ? firstImage : t == 1 ? lastImage
                                    : TInbetween(firstImage, lastImage).tween(amount);
      TVectorImageP image = sl->getFrame(fid, true);
      if (!image || !tween || tween->getStrokeCount() != 1) return false;
      PlannedStroke entry{fid, image,
          std::shared_ptr<TStroke>(new TStroke(*tween->getStroke(0))), {}};
      if (autoCloseEnabled()) closeOpenStroke(entry.stroke.get());
      if (BrushPaintMode::makesShape(paintMode)) {
        const QString problem = paintShapeProblem(image, *entry.stroke);
        if (!problem.isEmpty()) { paintWarning(problem); return false; }
      }
      if (paintMode == BrushPaintMode::MODE_PAINT_INSIDE) {
        entry.constraint = VectorPaintClip::inside(image,
                                                   entry.stroke->getPoint(0));
        if (entry.constraint.isEmpty()) {
          paintWarning(tr("Paint Inside range canceled: every generated stroke must start in an editable filled region. No range drawings were changed."));
          return false;
        }
      } else if (paintMode == BrushPaintMode::MODE_PAINT_SELECTION) {
        entry.constraint = currentSelectionArea(sl, image, m_selectionMask.getIndex() == 1);
        if (entry.constraint.isEmpty()) {
          paintWarning(tr("Paint Selection range canceled: a destination has no current selection mask. Select Same Area on All Drawings to deliberately reuse the selected area in drawing coordinates. No range drawings were changed."));
          return false;
        }
      }
      plan.push_back(std::move(entry));
    }
  } catch (const std::exception &error) {
    paintWarning(tr("The range could not be generated: %1. No range drawings were changed.")
                     .arg(QString::fromUtf8(error.what())));
    return false;
  }
  if (validateOnly) return true;
  if (withUndo) TUndoManager::manager()->beginBlock();
  bool changed = false;
  const TFrameId currentFid = getCurrentFid();
  for (const auto &entry : plan) {
    const bool constrained = paintMode == BrushPaintMode::MODE_PAINT_INSIDE ||
                             paintMode == BrushPaintMode::MODE_PAINT_SELECTION;
    changed = addStrokeToImage(app, entry.image, entry.stroke.get(),
        (DrawOrder)m_drawOrder.getIndex(), paintMode, breakAngles, autoGroup,
        autoFill, withUndo && entry.fid == currentFid && m_isFrameCreated,
        withUndo && entry.fid == currentFid && m_isLevelCreated, sl, entry.fid,
        constrained ? &entry.constraint : nullptr) || changed;
  }
  if (withUndo) TUndoManager::manager()->endBlock();
  return changed;
}

//--------------------------------------------------------------------------------------------------
bool ToonzVectorBrushTool::doGuidedAutoInbetween(
    TFrameId cFid, const TVectorImageP &cvi, TStroke *cStroke, bool breakAngles,
    bool autoGroup, bool autoFill, bool drawStroke,
    BrushPaintMode::Mode paintMode, int correspondenceIndex) {
  PaintWarningScope warningScope;
  auto *app = getApplication();
  auto *sl = app ? app->getCurrentLevel()->getSimpleLevel() : nullptr;
  if (!writableDrawing(app, sl) || !getViewer() || !cvi || !cStroke ||
      cFid.isEmptyFrame() || cFid.isNoFrame()) return false;
  int backRow = -1, frontRow = -1;
  getViewer()->getGuidedFrameIdx(&backRow, &frontRow);
  const bool painted = BrushPaintMode::makesShape(paintMode);
  const int fallback = correspondenceIndex >= 0 ? correspondenceIndex
      : int(cvi->getStrokeCount()) - (drawStroke ? 0 : 1);
  struct Guide {
    TFrameId fid = TFrameId::NO_FRAME;
    TVectorImageP image;
    TStroke *stroke = nullptr;
  } back, front;
  auto resolve = [&](int row, int picked, Guide &guide) {
    if (row < 0) return true;
    if (painted && picked < 0) {
      paintWarning(tr("Guided painting requires explicitly picked brush centerlines with nonzero width in each guide drawing. No inbetweens were generated."));
      return false;
    }
    if (app->getCurrentFrame()->isEditingScene()) {
      const int column = app->getCurrentColumn()->getColumnIndex();
      const auto cell = app->getCurrentXsheet()->getXsheet()->getCell(row, column);
      if (cell.isEmpty() || cell.getSimpleLevel() != sl) {
        if (painted) paintWarning(tr("A painted guide must belong to the current vector level. No inbetweens were generated."));
        return !painted;
      }
      guide.fid = cell.getFrameId();
    } else {
      if (row >= sl->getFrameCount()) return !painted;
      guide.fid = sl->getFrameId(row);
    }
    if (guide.fid == cFid) return true;
    guide.image = sl->getFrame(guide.fid, false);
    const int index = picked >= 0 ? picked : fallback;
    if (!guide.image || index < 0 || index >= int(guide.image->getStrokeCount())) {
      if (painted) paintWarning(tr("The picked guide stroke is no longer available. Pick the guide again. No inbetweens were generated."));
      return !painted;
    }
    guide.stroke = guide.image->getStroke(index);
    if (painted) {
      const QString problem = paintShapeProblem(guide.image, *guide.stroke);
      if (!problem.isEmpty()) { paintWarning(problem); return false; }
    }
    return true;
  };
  if (!resolve(backRow, getViewer()->getGuidedBackStroke(), back) ||
      !resolve(frontRow, getViewer()->getGuidedFrontStroke(), front)) return false;
  const int interpolation = Preferences::instance()->getGuidedInterpolation();
  // Validate both directions together, so a bad front mask cannot leave a
  // completed back half. Guide endpoints themselves are never repainted.
  if (back.stroke && !doFrameRangeStrokes(back.fid, back.stroke, cFid, cStroke,
          interpolation, breakAngles, autoGroup, autoFill, false, drawStroke,
          false, paintMode, true)) return false;
  if (front.stroke && !doFrameRangeStrokes(cFid, cStroke, front.fid, front.stroke,
          interpolation, breakAngles, autoGroup, autoFill, drawStroke && !back.stroke,
          false, false, paintMode, true)) return false;
  TUndoManager::manager()->beginBlock();
  bool changed = false;
  if (back.stroke)
    changed = doFrameRangeStrokes(back.fid, back.stroke, cFid, cStroke,
        interpolation, breakAngles, autoGroup, autoFill, false, drawStroke,
        false, paintMode) || changed;
  if (front.stroke)
    changed = doFrameRangeStrokes(cFid, cStroke, front.fid, front.stroke,
        interpolation, breakAngles, autoGroup, autoFill, drawStroke && !back.stroke,
        false, false, paintMode) || changed;
  TUndoManager::manager()->endBlock();
  return changed;
}

//--------------------------------------------------------------------------------------------------

void ToonzVectorBrushTool::snap(const TPointD &pos, bool snapEnabled, bool withSelfSnap) {
  bool oldSnapped      = m_snapped;
  bool oldSnappedSelf  = m_snappedSelf;
  TPointD oldPoint     = m_snapPoint;
  TPointD oldPointSelf = m_snapPointSelf;
  
  m_snapped = m_snappedSelf = false;
  
  if (snapEnabled) { // snapping is active
    double minDistance2 = m_minDistance2;
    
    // 0 - strokes, 1 - guides, 2 - all
    int target = Preferences::instance()->getVectorSnappingTarget();

    // snap to guides
    if (target != 0) {
      if (TToolViewer *viewer = getViewer()) {
        // find nearest vertical guide
        int cnt = viewer->getVGuideCount();
        for(int i = 0; i < cnt; ++i) {
          double guide = viewer->getVGuide(i);
          double d2 = guide - pos.y;
          d2 *= d2; // we work with square of the distance
          if (d2 < minDistance2) {
            m_snapped = true;
            m_snapPoint.x = pos.x;
            m_snapPoint.y = guide;
            minDistance2 = d2;
          }
        }

        // find nearest horizontal guide
        cnt = viewer->getHGuideCount();
        for(int i = 0; i < cnt; ++i) {
          double guide = viewer->getHGuide(i);
          double d2 = guide - pos.x;
          d2 *= d2; // we work with square of the distance
          if (d2 < minDistance2) {
            m_snapped = true;
            m_snapPoint.x = guide;
            m_snapPoint.y = pos.y;
            minDistance2 = d2;
          }
        }
      }
    }

    // snap to strokes
    if (target != 1) {
      if (TVectorImageP vi = getImage(false)) {
        int count = vi->getStrokeCount();
        for(int i = 0; i < count; ++i) {
          double w, d2;
          TStroke *stroke = vi->getStroke(i);
          if (!stroke->getNearestW(pos, w, d2) || d2 >= minDistance2)
            continue;
          minDistance2 = d2;
          w = w > 0.001 ? (w < 0.999 ? w : 1.0) : 0.0;
          m_snapped = true;
          m_snapPoint = stroke->getPoint(w);
        }
      }
    
      // finally snap to first point of track (self snap)
      if (withSelfSnap && !m_tracks.empty() && !m_tracks.front().isEmpty()) {
        TPointD p = m_tracks.front().getFirstPoint();
        double d2 = tdistance2(pos, p);
        if (d2 < minDistance2) {
          m_snappedSelf = true;
          m_snapPointSelf = p;
        }
      }
    }
  } // snapping is active
  
  // invalidate rect
  TRectD invalidateRect;
  double radius = 8.0*m_pixelSize;
  TPointD halfSize(radius, radius);

  if ( oldSnapped != m_snapped
    || !areAlmostEqual(oldPoint, m_snapPoint) )
  {
    if (oldSnapped) invalidateRect += TRectD(oldPoint - halfSize, oldPoint + halfSize);
    if (m_snapped)  invalidateRect += TRectD(m_snapPoint - halfSize, m_snapPoint + halfSize);
  }
  
  if ( oldSnappedSelf != m_snappedSelf
    || !areAlmostEqual(oldPointSelf, m_snapPointSelf) )
  {
    if (oldSnappedSelf) invalidateRect += TRectD(oldPointSelf - halfSize, oldPointSelf + halfSize);
    if (m_snappedSelf)  invalidateRect += TRectD(m_snapPointSelf - halfSize, m_snapPointSelf + halfSize);
  }
  
  if (!invalidateRect.isEmpty())
    invalidate(invalidateRect);
}

//-------------------------------------------------------------------------------------------------------------

void ToonzVectorBrushTool::draw() {
  m_pixelSize = getPixelSize();
  m_inputmanager.draw();

  for (TrackList::iterator i = m_rangeTracks.begin(); i != m_rangeTracks.end();
       ++i) {
    if (i->isEmpty()) continue;
    TPointD offset1 = TPointD(5, 5);
    TPointD offset2 = TPointD(-offset1.x, offset1.y);
    TPointD point   = i->getFirstPoint();
    glColor3d(1.0, 0.0, 0.0);
    i->drawAllFragments();
    glColor3d(0.0, 0.6, 0.0);
    tglDrawSegment(point - offset1, point + offset1);
    tglDrawSegment(point - offset2, point + offset2);
  }

  /*--ショートカットでのツール切り替え時に赤点が描かれるのを防止する--*/
  if (m_minThick == 0 && m_maxThick == 0 &&
      !Preferences::instance()->getShow0ThickLines())
    return;

  // draw track
  tglColor(m_currentColor);
  for(TrackList::iterator i = m_tracks.begin(); i != m_tracks.end(); ++i)
    i->drawAllFragments();
  
  // draw snapping
  double snapMarkRadius = 6.0 * m_pixelSize;
  if (m_snapped) {
    tglColor(TPixelD(0.1, 0.9, 0.1));
    tglDrawCircle(m_snapPoint, snapMarkRadius);
  }
  if (m_snappedSelf) {
    tglColor(TPixelD(0.9, 0.9, 0.1));
    tglDrawCircle(m_snapPointSelf, snapMarkRadius);
  }

  if (getApplication()->getCurrentObject()->isSpline()) return;

  if (Preferences::instance()->isUseStrokeEndCursor())
    ToolUtils::drawCursor(m_viewer ,this, m_brushPos, ToolCursor::PenCursor);

  // If toggled off, don't draw brush outline
  if (!Preferences::instance()->isCursorOutlineEnabled())
      return;

  // Don't draw brush outline if picking guiding stroke
  if (getViewer()->getGuidedStrokePickerMode()) return;

  // Draw the brush outline - change color when the Ink / Paint check is
  // activated
  if ((ToonzCheck::instance()->getChecks() & ToonzCheck::eInk) ||
      (ToonzCheck::instance()->getChecks() & ToonzCheck::ePaint) ||
      (ToonzCheck::instance()->getChecks() & ToonzCheck::eInk1))
    glColor3d(0.5, 0.8, 0.8);
  // normally draw in red
  else
    glColor3d(1.0, 0.0, 0.0);

  tglDrawCircle(m_brushPos, 0.5 * m_minThick * Stage::inch / m_cameraDpi);
  tglDrawCircle(m_brushPos, 0.5 * m_maxThick * Stage::inch / m_cameraDpi);
}

//--------------------------------------------------------------------------------------------------------------

void ToonzVectorBrushTool::onEnter() {
  m_minThick = m_thickness.getValue().first;
  m_maxThick = m_thickness.getValue().second;
}

//----------------------------------------------------------------------------------------------------------

void ToonzVectorBrushTool::onLeave() {
  m_minThick = 0;
  m_maxThick = 0;
}

//----------------------------------------------------------------------------------------------------------

TPropertyGroup *ToonzVectorBrushTool::getProperties(int idx) {
  if (!m_presetsLoaded) initPresets();
  return &m_prop[idx];
}

//------------------------------------------------------------------

void ToonzVectorBrushTool::resetFrameRange() {
  m_rangeTracks.clear();
  m_firstFrameId = -1;
  deleteStrokes(m_firstStrokes);
  m_firstFrameRange = true;
}

//------------------------------------------------------------------

bool ToonzVectorBrushTool::onPropertyChanged(std::string propertyName) {
  if (m_propertyUpdating) return true;
  if (ArtLayer::onPropertyChanged(propertyName)) {
    invalidate();  // "Show Art:" changes what the viewer shows
    return true;
  }

  // Set the following to true whenever a different piece of interface must
  // be refreshed - done once at the end.
  bool notifyTool = false;

  if (propertyName == m_preset.getName()) {
    if (m_preset.getValue() != CUSTOM_WSTR)
      loadPreset();
    else  // Chose <custom>, go back to last saved brush settings
      loadLastBrush();

    V_VectorBrushPreset = m_preset.getValueAsString();
    m_propertyUpdating  = true;
    getApplication()->getCurrentTool()->notifyToolChanged();
    m_propertyUpdating = false;
    return true;
  }

  // Switch to <custom> only if it's a preset property change
  if (m_preset.getValue() != CUSTOM_WSTR &&
      (propertyName == m_thickness.getName() ||
       propertyName == m_accuracy.getName() ||
       propertyName == m_smooth.getName() ||
       propertyName == m_drawOrder.getName() ||
       propertyName == m_paintMode.getName() ||
       propertyName == m_breakAngles.getName() ||
       propertyName == m_pressure.getName() ||
       propertyName == m_fluidWidth.getName() ||
       propertyName == m_capStyle.getName() ||
       propertyName == m_joinStyle.getName() ||
       propertyName == m_miterJoinLimit.getName())) {
    m_preset.setValue(CUSTOM_WSTR);
    V_VectorBrushPreset = m_preset.getValueAsString();
    notifyTool          = true;
  }

  // Properties tracked with preset. Update only on <custom>
  if (m_preset.getValue() == CUSTOM_WSTR) {
    V_VectorBrushMinSize       = m_thickness.getValue().first;
    V_VectorBrushMaxSize       = m_thickness.getValue().second;
    V_BrushAccuracy            = m_accuracy.getValue();
    V_BrushSmooth              = m_smooth.getValue();
    V_BrushDrawOrder           = m_drawOrder.getIndex();
    V_VectorBrushPaintMode =
        std::string(BrushPaintMode::toString(currentPaintMode()));
    V_BrushBreakSharpAngles    = m_breakAngles.getValue();
    V_BrushPressureSensitivity = m_pressure.getValue();
    V_VectorBrushFluidWidth    = m_fluidWidth.getValue();
    V_VectorCapStyle           = m_capStyle.getIndex();
    V_VectorJoinStyle          = m_joinStyle.getIndex();
    V_VectorMiterValue         = m_miterJoinLimit.getValue();
  }

  // Properties not tracked with preset
  int frameIndex               = m_frameRange.getIndex();
  V_VectorBrushFrameRange      = frameIndex;
  V_VectorBrushSnap            = m_snap.getValue();
  int snapSensitivityIndex     = m_snapSensitivity.getIndex();
  V_VectorBrushSnapSensitivity = snapSensitivityIndex;
  V_VectorBrushAssistants      = m_assistants.getValue();
  if ((propertyName == m_autoClose.getName() && !m_autoClose.getValue()) ||
      (propertyName == m_autoGroup.getName() && !m_autoGroup.getValue())) {
    m_autoFill.setValue(false);
    notifyTool = true;
  } else if (propertyName == m_autoFill.getName() && m_autoFill.getValue()) {
    m_autoClose.setValue(true);
    m_autoGroup.setValue(true);
    notifyTool = true;
  }
  V_VectorBrushAutoClose = m_autoClose.getValue();
  V_VectorBrushAutoGroup = m_autoGroup.getValue();
  V_VectorBrushAutoFill  = m_autoFill.getValue();

  // Recalculate/reset based on changed settings
  m_minThick = m_thickness.getValue().first;
  m_maxThick = m_thickness.getValue().second;

  if (frameIndex == 0) resetFrameRange();

  switch (snapSensitivityIndex) {
  case 0:
    m_minDistance2 = SNAPPING_LOW;
    break;
  case 1:
    m_minDistance2 = SNAPPING_MEDIUM;
    break;
  case 2:
    m_minDistance2 = SNAPPING_HIGH;
    break;
  }

  if (propertyName == m_joinStyle.getName()) notifyTool = true;

  if (notifyTool) {
    m_propertyUpdating = true;
    getApplication()->getCurrentTool()->notifyToolChanged();
    m_propertyUpdating = false;
  }

  return true;
}

//------------------------------------------------------------------

void ToonzVectorBrushTool::initPresets() {
  if (!m_presetsLoaded) {
    // If necessary, load the presets from file
    m_presetsLoaded = true;
    m_presetsManager.load(TEnv::getConfigDir() + "brush_vector.txt");
  }

  // Rebuild the presets property entries
  const std::set<VectorBrushData> &presets = m_presetsManager.presets();

  m_preset.deleteAllValues();
  m_preset.addValue(CUSTOM_WSTR);
  m_preset.setItemUIName(CUSTOM_WSTR, tr("<custom>"));

  std::set<VectorBrushData>::const_iterator it, end = presets.end();
  for (it = presets.begin(); it != end; ++it) m_preset.addValue(it->m_name);
}

//----------------------------------------------------------------------------------------------------------

void ToonzVectorBrushTool::loadPreset() {
  const std::set<VectorBrushData> &presets = m_presetsManager.presets();
  std::set<VectorBrushData>::const_iterator it;

  it = presets.find(VectorBrushData(m_preset.getValue()));
  if (it == presets.end()) return;

  const VectorBrushData &preset = *it;

  try  // Don't bother with RangeErrors
  {
    m_thickness.setValue(
        TDoublePairProperty::Value(preset.m_min, preset.m_max));
    m_accuracy.setValue(preset.m_acc, true);
    m_smooth.setValue(preset.m_smooth, true);
    m_drawOrder.setIndex(preset.m_drawOrder);
    m_paintMode.setIndex(BrushPaintMode::modeFromIndex(preset.m_paintMode));
    m_breakAngles.setValue(preset.m_breakAngles);
    m_pressure.setValue(preset.m_pressure);
    m_fluidWidth.setValue(preset.m_fluidWidth, true);
    m_capStyle.setIndex(preset.m_cap);
    m_joinStyle.setIndex(preset.m_join);
    m_miterJoinLimit.setValue(preset.m_miter);

    // Recalculate based on updated presets
    m_minThick = m_thickness.getValue().first;
    m_maxThick = m_thickness.getValue().second;
    
    // Style snapshot restoration.
    // When Selective Preset mode is ON, this entire block is skipped: only the
    // tool parameters above are injected. The user's current style acts as a
    // "base" that receives dynamic brush settings from any chosen preset.
    if (preset.m_styleInfoVersion >= 1 &&
        !BrushPresetBridge::isSelectivePresetMode()) {
      TApplication *app = getApplication();
      if (app && app->getCurrentPalette()) {
        TPalette *palette = app->getCurrentPalette()->getPalette();
        int styleIndex = app->getCurrentLevelStyleIndex();
        // Style 0 is the transparent/eraser style and must never be
        // overwritten, matching the Level Palette protection rules.
        if (palette && styleIndex >= 1) {
          TColorStyle *currentStyle = palette->getStyle(styleIndex);
          TPixel32 currentColor = TPixel32::Black;
          if (currentStyle) {
            if (dynamic_cast<TTextureStyle *>(currentStyle) &&
                currentStyle->getColorParamCount() > 0)
              currentColor = currentStyle->getColorParamValue(0);
            else
              currentColor = currentStyle->getMainColor();
          }
          
          auto commitStyle = [&](TColorStyle *newStyle) {
            if (BrushPresetBridge::isNonDestructiveMode()) {
              if (TSelection *sel =
                      app->getCurrentSelection()->getSelection())
                if (TStyleSelection *ss =
                        dynamic_cast<TStyleSelection *>(sel))
                  ss->selectNone();

              int matchIdx =
                  BrushPresetBridge::findMatchingStyleInPalette(palette, newStyle);
              if (matchIdx >= 0) {
                delete newStyle;
                app->setCurrentLevelStyleIndex(matchIdx, true);
              } else {
                int newId = palette->addStyle(newStyle);
                if (newId >= 0) {
                  for (int p = 0; p < palette->getPageCount(); ++p) {
                    TPalette::Page *pg = palette->getPage(p);
                    if (!pg) continue;
                    for (int s = 0; s < pg->getStyleCount(); ++s) {
                      if (pg->getStyleId(s) == styleIndex) {
                        pg->addStyle(newId);
                        p = palette->getPageCount();
                        break;
                      }
                    }
                  }
                  palette->setDirtyFlag(true);
                  app->setCurrentLevelStyleIndex(newId, true);
                  app->getPaletteController()
                      ->getCurrentLevelPalette()
                      ->notifyPaletteChanged();
                }
              }
            } else {
              TColorStyle *oldStyle = palette->getStyle(styleIndex);
              TUndo *undo = BrushPresetBridge::createStyleOverwriteUndo(
                  palette, styleIndex, oldStyle, newStyle,
                  app->getPaletteController()->getCurrentLevelPalette());
              palette->setStyle(styleIndex, newStyle);
              app->getCurrentPalette()->notifyColorStyleChanged(false);
              TUndoManager::manager()->add(undo);
            }
          };
          
          if (preset.m_hasStyleSnapshot && preset.m_styleInfoVersion >= 2) {
            TColorStyle *newStyle = nullptr;
            
            if (preset.m_snapshotStyleTagId == 3000) {
              std::string brushName = preset.m_snapshotBrushIdName;
              std::string prefix = "VectorBrushStyle:";
              if (brushName.find(prefix) == 0)
                brushName = brushName.substr(prefix.length());
              newStyle = new TVectorBrushStyle(brushName);
            } else if (preset.m_snapshotStyleTagId == 2001) {
              TFilePath texRelPath(preset.m_snapshotFilePath);
              TFilePath fullTexPath = TEnv::getStuffDir() + "library" + "textures" + texRelPath;
              TRaster32P textureRas;
              try {
                TImageReaderP reader = TImageReaderP(fullTexPath);
                if (reader) {
                  TImageP img = reader->load();
                  if (TRasterImageP ri = img) textureRas = ri->getRaster();
                }
              } catch (...) {}
              if (!textureRas) textureRas = TRaster32P(1, 1);
              newStyle = new TTextureStyle(textureRas, texRelPath);
            } else {
              newStyle = TColorStyle::create(preset.m_snapshotBrushIdName);
            }
            
            if (newStyle) {
              for (const auto &param : preset.m_snapshotParams) {
                int idx = param.first;
                double val = param.second;
                if (idx >= newStyle->getParamCount()) continue;
                TColorStyle::ParamType ptype = newStyle->getParamType(idx);
                switch (ptype) {
                  case TColorStyle::BOOL:
                    newStyle->setParamValue(idx, (bool)(val != 0));
                    break;
                  case TColorStyle::INT:
                  case TColorStyle::ENUM:
                    newStyle->setParamValue(idx, (int)val);
                    break;
                  case TColorStyle::DOUBLE:
                    newStyle->setParamValue(idx, val);
                    break;
                  default:
                    break;
                }
              }
              newStyle->setMainColor(currentColor);
              commitStyle(newStyle);
            }
          } else if (preset.m_hasVectorStyle) {
            if (preset.m_vectorStyleTagId == 3000) {
              std::string brushName = preset.m_vectorStyleName;
              std::string prefix = "VectorBrushStyle:";
              if (brushName.find(prefix) == 0)
                brushName = brushName.substr(prefix.length());
              TVectorBrushStyle *newStyle = new TVectorBrushStyle(brushName);
              newStyle->setMainColor(currentColor);
              commitStyle(newStyle);
            } else {
              TColorStyle *newStyle = TColorStyle::create(preset.m_vectorStyleName);
              if (newStyle) {
                newStyle->setMainColor(currentColor);
                commitStyle(newStyle);
              }
            }
          } else if (preset.m_hasTexture) {
            TFilePath texRelPath(preset.m_texturePath);
            TFilePath fullTexPath = TEnv::getStuffDir() + "library" + "textures" + texRelPath;
            TRaster32P textureRas;
            try {
              TImageReaderP reader = TImageReaderP(fullTexPath);
              if (reader) {
                TImageP img = reader->load();
                if (TRasterImageP ri = img) textureRas = ri->getRaster();
              }
            } catch (...) {}
            if (!textureRas) textureRas = TRaster32P(1, 1);
            TTextureStyle *newStyle = new TTextureStyle(textureRas, texRelPath);
            newStyle->setParamValue(2, preset.m_textureScale);
            newStyle->setParamValue(3, preset.m_textureRotation);
            newStyle->setParamValue(4, preset.m_textureDispX);
            newStyle->setParamValue(5, preset.m_textureDispY);
            newStyle->setParamValue(6, preset.m_textureContrast);
            newStyle->setParamValue(1, preset.m_textureType);
            newStyle->setParamValue(0, preset.m_textureIsPattern);
            newStyle->setMainColor(currentColor);
            commitStyle(newStyle);
          } else if (!preset.m_hasVectorStyle && !preset.m_hasTexture && !preset.m_hasStyleSnapshot) {
            if (!dynamic_cast<TSolidColorStyle*>(currentStyle)) {
              TSolidColorStyle *newStyle = new TSolidColorStyle(currentColor);
              commitStyle(newStyle);
            }
          }
        }
      }
    }
  } catch (...) {
  }
}

//------------------------------------------------------------------

void ToonzVectorBrushTool::addPreset(QString name) {
  // Build the preset
  VectorBrushData preset(name.toStdWString());

  preset.m_min = m_thickness.getValue().first;
  preset.m_max = m_thickness.getValue().second;

  preset.m_acc         = m_accuracy.getValue();
  preset.m_smooth      = m_smooth.getValue();
  preset.m_drawOrder   = m_drawOrder.getIndex();
  preset.m_paintMode   = currentPaintMode();
  preset.m_breakAngles = m_breakAngles.getValue();
  preset.m_pressure    = m_pressure.getValue();
  preset.m_fluidWidth  = m_fluidWidth.getValue();
  preset.m_cap         = m_capStyle.getIndex();
  preset.m_join        = m_joinStyle.getIndex();
  preset.m_miter       = m_miterJoinLimit.getValue();
  
  // Capture complete style snapshot using the GENERIC approach
  preset.m_styleInfoVersion = 2;
  preset.m_hasVectorStyle = false;
  preset.m_hasTexture = false;
  preset.m_hasStyleSnapshot = false;
  
  TApplication *app = getApplication();
  if (app) {
    TColorStyle *style = app->getCurrentLevelStyle();
    
    if (style && !dynamic_cast<TSolidColorStyle*>(style)) {
      preset.m_hasStyleSnapshot = true;
      preset.m_snapshotStyleTagId = style->getTagId();
      preset.m_snapshotBrushIdName = style->getBrushIdName();
      
      // Extract primary file path and populate legacy fields
      if (TVectorBrushStyle *vbStyle = dynamic_cast<TVectorBrushStyle*>(style)) {
        preset.m_snapshotFilePath = "";
        // Legacy compatibility
        preset.m_hasVectorStyle = true;
        preset.m_vectorStyleTagId = vbStyle->getTagId();
        preset.m_vectorStyleName = vbStyle->getBrushIdName();
      } else if (TTextureStyle *texStyle = dynamic_cast<TTextureStyle*>(style)) {
        TFilePath texPath = texStyle->getParamValue(TColorStyle::TFilePath_tag(), 0);
        std::wstring wpath = texPath.getWideString();
        preset.m_snapshotFilePath = std::string(wpath.begin(), wpath.end());
        // Legacy compatibility
        preset.m_hasTexture = true;
        preset.m_texturePath = preset.m_snapshotFilePath;
        preset.m_textureScale = texStyle->getParamValue(TColorStyle::double_tag(), 2);
        preset.m_textureRotation = texStyle->getParamValue(TColorStyle::double_tag(), 3);
        preset.m_textureDispX = texStyle->getParamValue(TColorStyle::double_tag(), 4);
        preset.m_textureDispY = texStyle->getParamValue(TColorStyle::double_tag(), 5);
        preset.m_textureContrast = texStyle->getParamValue(TColorStyle::double_tag(), 6);
        preset.m_textureType = texStyle->getParamValue(TColorStyle::int_tag(), 1);
        preset.m_textureIsPattern = texStyle->getParamValue(TColorStyle::bool_tag(), 0);
      } else {
        // Generated or Trail styles
        preset.m_snapshotFilePath = "";
        // Legacy compatibility
        preset.m_hasVectorStyle = true;
        preset.m_vectorStyleTagId = style->getTagId();
        preset.m_vectorStyleName = style->getBrushIdName();
      }
      
      // GENERIC: Capture ALL numeric parameters of the style
      int paramCount = style->getParamCount();
      for (int i = 0; i < paramCount; ++i) {
        TColorStyle::ParamType ptype = style->getParamType(i);
        double numValue = 0.0;
        switch (ptype) {
          case TColorStyle::BOOL:
            numValue = style->getParamValue(TColorStyle::bool_tag(), i) ? 1.0 : 0.0;
            break;
          case TColorStyle::INT:
          case TColorStyle::ENUM:
            numValue = (double)style->getParamValue(TColorStyle::int_tag(), i);
            break;
          case TColorStyle::DOUBLE:
            numValue = style->getParamValue(TColorStyle::double_tag(), i);
            break;
          case TColorStyle::FILEPATH:
            continue; // Handled via m_snapshotFilePath
          default:
            continue;
        }
        preset.m_snapshotParams.push_back({i, numValue});
      }
    }
  }

  // Pass the preset to the manager
  m_presetsManager.addPreset(preset);

  // Reinitialize the associated preset enum
  initPresets();

  // Set the value to the specified one
  m_preset.setValue(preset.m_name);
  V_VectorBrushPreset = m_preset.getValueAsString();
}

//------------------------------------------------------------------

void ToonzVectorBrushTool::removePreset() {
  std::wstring name(m_preset.getValue());
  if (name == CUSTOM_WSTR) return;

  m_presetsManager.removePreset(name);
  initPresets();

  // No parameter change, and set the preset value to custom
  m_preset.setValue(CUSTOM_WSTR);
  V_VectorBrushPreset = m_preset.getValueAsString();
}

//------------------------------------------------------------------

void ToonzVectorBrushTool::loadLastBrush() {
  // Properties tracked with preset
  m_thickness.setValue(
      TDoublePairProperty::Value(V_VectorBrushMinSize, V_VectorBrushMaxSize));
  m_capStyle.setIndex(V_VectorCapStyle);
  m_joinStyle.setIndex(V_VectorJoinStyle);
  m_miterJoinLimit.setValue(V_VectorMiterValue);
  m_breakAngles.setValue(V_BrushBreakSharpAngles ? 1 : 0);
  m_accuracy.setValue(V_BrushAccuracy);
  m_pressure.setValue(V_BrushPressureSensitivity ? 1 : 0);
  m_fluidWidth.setValue(V_VectorBrushFluidWidth, true);
  m_smooth.setValue(V_BrushSmooth);
  m_drawOrder.setIndex(V_BrushDrawOrder);
  m_paintMode.setIndex(
      BrushPaintMode::fromString(V_VectorBrushPaintMode.getValue()));

  // Properties not tracked with preset
  m_frameRange.setIndex(V_VectorBrushFrameRange);
  m_snap.setValue(V_VectorBrushSnap ? 1 : 0);
  m_snapSensitivity.setIndex(V_VectorBrushSnapSensitivity);
  m_assistants.setValue(V_VectorBrushAssistants ? 1 : 0);
  m_autoFill.setValue(V_VectorBrushAutoFill != 0);
  m_autoClose.setValue(V_VectorBrushAutoClose != 0 || m_autoFill.getValue());
  m_autoGroup.setValue(V_VectorBrushAutoGroup != 0 || m_autoFill.getValue());

  // Recalculate based on prior values
  m_minThick = m_thickness.getValue().first;
  m_maxThick = m_thickness.getValue().second;

  switch (V_VectorBrushSnapSensitivity) {
  case 0:
    m_minDistance2 = SNAPPING_LOW;
    break;
  case 1:
    m_minDistance2 = SNAPPING_MEDIUM;
    break;
  case 2:
    m_minDistance2 = SNAPPING_HIGH;
    break;
  }
}

//------------------------------------------------------------------
/*!	Brush、PaintBrush、EraserToolがPencilModeのときにTrueを返す
 */
bool ToonzVectorBrushTool::isPencilModeActive() { return false; }

//==========================================================================================================

// Tools instantiation

ToonzVectorBrushTool vectorPencil("T_Brush",
                                  TTool::Vectors | TTool::EmptyTarget);
