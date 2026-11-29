

#include "fullcolorbrushtool.h"

// TnzTools includes
#include "tools/tool.h"
#include "tools/cursors.h"
#include "tools/toolutils.h"
#include "tools/toolhandle.h"
#include "tools/tooloptions.h"
#include "tools/replicator.h"

#include "mypainttoonzbrush.h"

// TnzQt includes
#include "toonzqt/dvdialog.h"
#include "toonzqt/brushpresetbridge.h"
#include "toonzqt/tselectionhandle.h"
#include "toonzqt/styleselection.h"
#include "tundo.h"

// TnzLib includes
#include "toonz/tpalettehandle.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/tobjecthandle.h"
#include "toonz/tframehandle.h"
#include "toonz/ttileset.h"
#include "toonz/ttilesaver.h"
#include "toonz/strokegenerator.h"
#include "toonz/tstageobject.h"
#include "toonz/palettecontroller.h"
#include "toonz/mypaintbrushstyle.h"
#include "toonz/imagestyles.h"
#include "toonz/preferences.h"
#include "toonz/toonzfolders.h"
#include "toonz/txshsimplelevel.h"

// TnzCore includes
#include "tgl.h"
#include "tproperty.h"
#include "trasterimage.h"
#include "tenv.h"
#include "tpalette.h"
#include "trop.h"
#include "tstream.h"
#include "tstroke.h"
#include "timagecache.h"
#include "tpixelutils.h"
#include "tsystem.h"
#include "tcolorstyles.h"

// Qt includes
#include <QCoreApplication>  // Qt translation support
#include <algorithm>
#include <QDir>
#include <QDirIterator>

//----------------------------------------------------------------------------------

TEnv::IntVar FullcolorBrushMinSize("FullcolorBrushMinSize", 1);
TEnv::IntVar FullcolorBrushMaxSize("FullcolorBrushMaxSize", 5);
TEnv::IntVar FullcolorPressureSensitivity("FullcolorPressureSensitivity", 1);
TEnv::DoubleVar FullcolorBrushHardness("FullcolorBrushHardness", 100);
TEnv::DoubleVar FullcolorMinOpacity("FullcolorMinOpacity", 100);
TEnv::DoubleVar FullcolorMaxOpacity("FullcolorMaxOpacity", 100);
TEnv::DoubleVar FullcolorModifierSize("FullcolorModifierSize", 0);
TEnv::DoubleVar FullcolorModifierOpacity("FullcolorModifierOpacity", 100);
TEnv::IntVar FullcolorModifierEraser("FullcolorModifierEraser", 0);
TEnv::IntVar FullcolorModifierLockAlpha("FullcolorModifierLockAlpha", 0);
TEnv::IntVar FullcolorAssistants("FullcolorAssistants", 1);
TEnv::StringVar FullcolorBrushPreset("FullcolorBrushPreset", "<custom>");
TEnv::StringVar FullcolorBrushTip("FullcolorBrushTip", "<round>");

//----------------------------------------------------------------------------------

#define CUSTOM_WSTR L"<custom>"
#define ROUND_TIP_WSTR L"<round>"

//----------------------------------------------------------------------------------

namespace {

// Images of the brush tips: <library>/brushtips/[<folder>/]<name>.png, the
// folders being made by the import of Photoshop brushes (.abr).
QString brushTipsFolder() {
  return ToonzFolder::getLibraryFolder().getQString() + "/brushtips";
}

const int c_maxTips = 2000;

class FullColorBrushUndo final : public ToolUtils::TFullColorRasterUndo {
  TPoint m_offset;
  QString m_id;
  TINT64 m_rasSize;  // bytes of the cached "after" raster

public:
  FullColorBrushUndo(TTileSetFullColor *tileSet, TXshSimpleLevel *level,
                     const TFrameId &frameId, bool isFrameCreated,
                     const TRasterP &ras, const TPoint &offset)
      : ToolUtils::TFullColorRasterUndo(tileSet, level, frameId, isFrameCreated,
                                        false, 0)
      , m_offset(offset)
      , m_rasSize(getRasterMemorySize(ras.getPointer())) {
    static int counter = 0;

    m_id = QString("FullColorBrushUndo") + QString::number(counter++);
    TImageCache::instance()->add(m_id.toStdString(), TRasterImageP(ras));
  }

  ~FullColorBrushUndo() { TImageCache::instance()->remove(m_id); }

  void redo() const override {
    insertLevelAndFrameIfNeeded();

    TRasterImageP image = getImage();
    TRasterP ras        = image->getRaster();

    TRasterImageP srcImg =
        TImageCache::instance()->get(m_id.toStdString(), false);
    ras->copy(srcImg->getRaster(), m_offset);

    TTool::getApplication()->getCurrentXsheet()->notifyXsheetChanged();
    notifyImageChanged();
  }

  int getSize() const override {
    return clampSize((TINT64)sizeof(*this) + m_rasSize +
                     ToolUtils::TFullColorRasterUndo::getSize());
  }

  QString getToolName() override { return QString("Raster Brush Tool"); }
  int getHistoryType() override { return HistoryType::BrushTool; }
};

}  // namespace

//************************************************************************
//    FullColor Brush Tool implementation
//************************************************************************

FullColorBrushTool::FullColorBrushTool(std::string name)
    : TTool(name)
    , m_gesture(*this, TToolTimer::ticks())
    , m_thickness("Size", 1, 1000, 1, 5, false)
    , m_pressure("Pressure", true)
    , m_opacity("Opacity", 0, 100, 100, 100, true)
    , m_hardness("Hardness:", 0, 100, 100)
    , m_modifierSize("ModifierSize", -3, 3, 0, true)
    , m_modifierOpacity("ModifierOpacity", 0, 100, 100, true)
    , m_modifierEraser("ModifierEraser", false)
    , m_modifierLockAlpha("Lock Alpha", false)
    , m_assistants("Assistants", true)
    , m_tip("Tip:")
    , m_preset("Preset:")
    , m_enabledPressure(false)
    , m_minCursorThick(0)
    , m_maxCursorThick(0)
    , m_notifier(0)
    , m_presetsLoaded(false)
    , m_tipsLoaded(false)
    , m_firstTime(true)
    , m_strokeFrameId()
    , m_strokeLevel() {
  m_gesture.setAssistantSource(
      std::make_shared<TModifierAssistants::ToolSource>(this));
  bind(TTool::RasterImage | TTool::EmptyTarget);
  m_thickness.setNonLinearSlider();

  m_prop.bind(m_thickness);
  m_prop.bind(m_hardness);
  m_prop.bind(m_opacity);
  m_prop.bind(m_modifierSize);
  m_prop.bind(m_modifierOpacity);
  m_prop.bind(m_modifierEraser);
  m_prop.bind(m_modifierLockAlpha);
  m_prop.bind(m_pressure);
  m_prop.bind(m_assistants);
  m_prop.bind(m_tip);
  m_prop.bind(m_preset);

  m_thickness.setNonLinearSlider();
  m_preset.setId("BrushPreset");
  m_tip.addValue(ROUND_TIP_WSTR);
  m_tip.setItemUIName(ROUND_TIP_WSTR, tr("Round"));
  m_modifierEraser.setId("RasterEraser");
  m_modifierLockAlpha.setId("LockAlpha");
  m_pressure.setId("PressureSensitivity");
}

//-------------------------------------------------------------------------------------------------------

unsigned int FullColorBrushTool::getToolHints() const {
  unsigned int h = TTool::getToolHints() & ~HintAssistantsAll;
  if (m_assistants.getValue()) {
    h |= HintReplicators;
    h |= HintReplicatorsPoints;
    h |= HintReplicatorsEnabled;
  }
  return h;
}

//---------------------------------------------------------------------------------------------------

ToolOptionsBox *FullColorBrushTool::createOptionsBox() {
  TPaletteHandle *currPalette =
      TTool::getApplication()->getPaletteController()->getCurrentLevelPalette();
  ToolHandle *currTool = TTool::getApplication()->getCurrentTool();
  return new BrushToolOptionsBox(0, this, currPalette, currTool);
}

//---------------------------------------------------------------------------------------------------

void FullColorBrushTool::onCanvasSizeChanged() {
  onDeactivate();
  setWorkAndBackupImages();
}

//---------------------------------------------------------------------------------------------------

void FullColorBrushTool::onColorStyleChanged() {
  getApplication()->getCurrentTool()->notifyToolChanged();
}

//---------------------------------------------------------------------------------------------------

void FullColorBrushTool::updateTranslation() {
  m_thickness.setQStringName(tr("Size"));
  m_pressure.setQStringName(tr("Pressure"));
  m_opacity.setQStringName(tr("Opacity"));
  m_hardness.setQStringName(tr("Hardness:"));
  m_preset.setQStringName(tr("Preset:"));
  m_tip.setQStringName(tr("Tip:"));
  m_modifierSize.setQStringName(tr("Size"));
  m_modifierOpacity.setQStringName(tr("Opacity"));
  m_modifierEraser.setQStringName(tr("Eraser"));
  m_modifierLockAlpha.setQStringName(tr("Lock Alpha"));
  m_assistants.setQStringName(tr("Assistants"));
}

//---------------------------------------------------------------------------------------------------

void FullColorBrushTool::onActivate() {
  if (!m_notifier) m_notifier = new FullColorBrushToolNotifier(this);
  m_notifier->onActivate();

  updateCurrentStyle();

  if (m_firstTime) {
    m_firstTime = false;

    std::wstring wpreset =
        QString::fromStdString(FullcolorBrushPreset.getValue()).toStdWString();
    if (wpreset != CUSTOM_WSTR) {
      initPresets();
      if (!m_preset.isValue(wpreset)) wpreset = CUSTOM_WSTR;
      m_preset.setValue(wpreset);
      FullcolorBrushPreset = m_preset.getValueAsString();
      loadPreset();
    } else
      loadLastBrush();
  }

  initTips();  // picks up the tips imported since the last time
  setWorkAndBackupImages();
  onColorStyleChanged();
  updateModifiers();
  m_skipStrokeUntilDown = false;
}

//--------------------------------------------------------------------------------------------------

void FullColorBrushTool::onDeactivate() {
  if (m_notifier) m_notifier->onDeactivate();

  m_gesture.manager().finishTracks();
  m_gesture.releaseRasters();
  m_skipStrokeUntilDown = false;
}

//--------------------------------------------------------------------------------------------------

void FullColorBrushTool::updateModifiers() {
  FullColorBrush::GestureSetup setup;
  setup.assistants = m_assistants.getValue();
  if (setup.assistants)
    TReplicator::scanReplicators(this, nullptr, &setup.replicators, false, true,
                                 false, false, nullptr);
  m_gesture.setup(setup);
}

//--------------------------------------------------------------------------------------------------

bool FullColorBrushTool::preLeftButtonDown() {
  updateModifiers();
  touchImage();

  if (m_isFrameCreated) {
    setWorkAndBackupImages();
    // When the xsheet frame is selected, whole viewer will be updated from
    // SceneViewer::onXsheetChanged() on adding a new frame.
    // We need to take care of a case when the level frame is selected.
    if (m_application->getCurrentFrame()->isEditingLevel()) invalidate();
  }

  return true;
}

//---------------------------------------------------------------------------------------------------

void FullColorBrushTool::handleMouseEvent(MouseEventType type,
                                          const TPointD &pos,
                                          const TMouseEvent &e) {
  TTimerTicks t = TToolTimer::ticks();
  bool alt      = e.getModifiersMask() & TMouseEvent::ALT_KEY;
  bool shift    = e.getModifiersMask() & TMouseEvent::SHIFT_KEY;
  bool control  = e.getModifiersMask() & TMouseEvent::CTRL_KEY;

  if (shift && type == ME_DOWN && e.button() == Qt::LeftButton &&
      !m_gesture.active()) {
    m_gesture.useStraightLine();
  }
  TInputManager& inputmanager = m_gesture.manager();

  if (alt != inputmanager.state.isKeyPressed(TKey::alt))
    inputmanager.keyEvent(alt, TKey::alt, t, nullptr);
  if (shift != inputmanager.state.isKeyPressed(TKey::shift))
    inputmanager.keyEvent(shift, TKey::shift, t, nullptr);
  if (control != inputmanager.state.isKeyPressed(TKey::control))
    inputmanager.keyEvent(control, TKey::control, t, nullptr);

  if (m_skipStrokeUntilDown) {
    if (type == ME_DOWN)
      m_skipStrokeUntilDown = false;
    else if (type != ME_MOVE)
      return;
  }

  if (type == ME_MOVE) {
    THoverList hovers(1, pos);
    inputmanager.hoverEvent(hovers);
  } else {
    TColorStyle *levelStyle = getApplication()->getCurrentLevelStyle();
    bool isMyPaint          = levelStyle && levelStyle->getTagId() == 4001;
    int    deviceId    = e.isTablet() ? 1 : 0;
    double defPressure = isMyPaint ? 0.5 : 1.0;
    bool   hasPressure = e.isTablet();
    double pressure    = hasPressure ? e.m_pressure : defPressure;
    bool   final       = type == ME_UP;
    inputmanager.trackEvent(deviceId, 0, pos, pressure, TPointD(), hasPressure,
                            false, final, t);
    inputmanager.processTracks();
  }
}

//---------------------------------------------------------------------------------------------------

void FullColorBrushTool::leftButtonDown(const TPointD &pos,
                                        const TMouseEvent &e) {
  handleMouseEvent(ME_DOWN, pos, e);
}
void FullColorBrushTool::leftButtonDrag(const TPointD &pos,
                                        const TMouseEvent &e) {
  handleMouseEvent(ME_DRAG, pos, e);
}
void FullColorBrushTool::leftButtonUp(const TPointD &pos,
                                      const TMouseEvent &e) {
  handleMouseEvent(ME_UP, pos, e);
}
void FullColorBrushTool::mouseMove(const TPointD &pos, const TMouseEvent &e) {
  handleMouseEvent(ME_MOVE, pos, e);
}

//---------------------------------------------------------------------------------------------------------------

void FullColorBrushTool::gestureHover(const TPointD& position,
                                      const TInputState& state) {
  struct Locals {
    FullColorBrushTool *m_this;

    void notify(TProperty &prop) {
      m_this->onPropertyChanged(prop.getName());
      TTool::getApplication()->getCurrentTool()->notifyToolChanged();
    }

    void addMinMax(TIntPairProperty &prop, double add) {
      const TIntPairProperty::Range &range = prop.getRange();

      TIntPairProperty::Value value = prop.getValue();
      value.second =
          tcrop<double>(value.second + add, range.first, range.second);
      value.first = tcrop<double>(value.first + add, range.first, range.second);
      prop.setValue(value);

      notify(prop);
    }

    void addMinMaxSeparate(TIntPairProperty &prop, double min, double max) {
      if (min == 0.0 && max == 0.0) return;
      const TIntPairProperty::Range &range = prop.getRange();

      TIntPairProperty::Value value = prop.getValue();
      value.first += min;
      value.second += max;
      if (value.first > value.second) value.first = value.second;
      value.first = tcrop<double>(value.first, range.first, range.second);

      value.second = tcrop<double>(value.second, range.first, range.second);
      prop.setValue(value);

      notify(prop);
    }

    void add(TDoubleProperty &prop, double x) {
      if (x == 0.0) return;

      const TDoubleProperty::Range &range = prop.getRange();
      double value =
          tcrop<double>(prop.getValue() + x, range.first, range.second);
      prop.setValue(value);

      notify(prop);
    }
  } locals = {this};

  const bool resizeBrush =
      Preferences::instance()->useCtrlAltToResizeBrushEnabled() &&
      state.isKeyPressed(TKey::control) && state.isKeyPressed(TKey::alt) &&
      !state.isKeyPressed(TKey::shift);

  if (resizeBrush) {
    const TPointD &diff = position - m_mousePos;
    if (getBrushStyle()) {
      locals.add(m_modifierSize, 0.01 * diff.x);
    } else {
      locals.addMinMaxSeparate(m_thickness, int(diff.x / 2), int(diff.y / 2));
    }
  } else {
    m_brushPos = position;
  }

  m_mousePos = position;
  invalidate();
}

//-------------------------------------------------------------------------------------------------------------

void FullColorBrushTool::gestureBusy(bool busy) {
  if (m_skipStrokeUntilDown && busy) return;
  if (m_gesture.active() == busy) return;
  if (busy) {
    // begin paint
    TRasterImageP ri = (TRasterImageP)getImage(true);
    if (!ri) return;// ri = (TRasterImageP)touchImage(); touch in preLeftButtonDown
    TRasterP ras = ri->getRaster();
    if (!ras) return;

    if (!m_gesture.hasRasters()) setWorkAndBackupImages();
    if (!m_gesture.hasWorkRaster()) return;
    m_gesture.begin(ri);
    m_strokeFrameId = getCurrentFid();
    m_strokeLevel   = TXshSimpleLevelP();
    if (TTool::Application *app = TTool::getApplication()) {
      if (TXshLevelHandle *lh = app->getCurrentLevel()) {
        if (TXshLevel *xl = lh->getLevel())
          m_strokeLevel = xl->getSimpleLevel();
      }
    }

    // update color here since the current style might be switched
    // with numpad shortcut keys
    updateCurrentStyle();
  } else {
    commitStroke();
  }
  m_gesture.setActive(busy);
}

//-------------------------------------------------------------------------------------------------------------

FullColorBrush::PointSettings FullColorBrushTool::gestureSettings() {
  FullColorBrush::PointSettings settings;
  // nothing is painted without a viewer
  if (!getViewer()) return settings;
  settings.image          = (TRasterImageP)getImage(true);
  TColorStyle *levelStyle = getApplication()->getCurrentLevelStyle();
  settings.myPaintStyle   = levelStyle && levelStyle->getTagId() == 4001;
  settings.pressure       = m_enabledPressure;
  return settings;
}

//-------------------------------------------------------------------------------------------------------------

FullColorBrush::BrushSettings FullColorBrushTool::gestureBrush() {
  FullColorBrush::BrushSettings settings;
  if (TMyPaintBrushStyle* mypaintStyle = getBrushStyle())
    settings.styleBrush = &mypaintStyle->getBrush();
  settings.color             = m_currentColor;
  settings.modifierLockAlpha = m_modifierLockAlpha.getValue();
  settings.modifierSize      = m_modifierSize.getValue();
  settings.modifierOpacity   = m_modifierOpacity.getValue();
  settings.modifierEraser    = m_modifierEraser.getValue();
  settings.minSize           = m_thickness.getValue().first;
  settings.maxSize           = m_thickness.getValue().second;
  settings.minOpacity        = m_opacity.getValue().first;
  settings.maxOpacity        = m_opacity.getValue().second;
  settings.hardness          = m_hardness.getValue();
  settings.tip               = m_tipImage;
  return settings;
}

//-------------------------------------------------------------------------------------------------------------

TRasterImageP FullColorBrushTool::gestureSourceImage() {
  return TRasterImageP(TImageP(getImage(false, 1)));
}

//-------------------------------------------------------------------------------------------------------------

void FullColorBrushTool::gesturePainted(const TRectD& changed,
                                        const TPointD& position,
                                        bool firstTrack) {
  TRectD invalidateRect = changed;
  if (firstTrack) {
    TPointD thickOffset(m_maxCursorThick * 0.5, m_maxCursorThick * 0.5);
    invalidateRect +=
        TRectD(m_brushPos - thickOffset, m_brushPos + thickOffset);
    invalidateRect += TRectD(position - thickOffset, position + thickOffset);
    m_brushPos = m_mousePos = position;
  }
  invalidate(invalidateRect.enlarge(2.0));
}

//-------------------------------------------------------------------------------------------------------------

void FullColorBrushTool::gestureInvalidate(const TRectD& bounds) {
  invalidate(bounds);
}

//-------------------------------------------------------------------------------------------------------------

void FullColorBrushTool::draw() {
  if (TRasterImageP ri = TRasterImageP(getImage(false))) {
    // If toggled off, don't draw brush outline
    if (!Preferences::instance()->isCursorOutlineEnabled()) return;

    TRasterP ras = ri->getRaster();
    if (!ras) return;

    double alpha       = 1.0;
    double alphaRadius = 3.0;
    double pixelSize   = sqrt(tglGetPixelSize2());

    // circles with lesser radius looks more bold
    // to avoid these effect we'll reduce alpha for small radiuses
    double minX     = m_minCursorThick / (alphaRadius * pixelSize);
    double maxX     = m_maxCursorThick / (alphaRadius * pixelSize);
    double minAlpha = alpha * (1.0 - 1.0 / (1.0 + minX));
    double maxAlpha = alpha * (1.0 - 1.0 / (1.0 + maxX));

    glPushAttrib(GL_ALL_ATTRIB_BITS);
    tglEnableBlending();
    tglEnableLineSmooth(true, 0.5);

    if (m_minCursorThick < m_maxCursorThick - pixelSize) {
      glColor4d(1.0, 1.0, 1.0, minAlpha);
      tglDrawCircle(m_brushPos, (m_minCursorThick + 1) * 0.5 - pixelSize);
      glColor4d(0.0, 0.0, 0.0, minAlpha);
      tglDrawCircle(m_brushPos, (m_minCursorThick + 1) * 0.5);
    }

    glColor4d(1.0, 1.0, 1.0, maxAlpha);
    tglDrawCircle(m_brushPos, (m_maxCursorThick + 1) * 0.5 - pixelSize);
    glColor4d(0.0, 0.0, 0.0, maxAlpha);
    tglDrawCircle(m_brushPos, (m_maxCursorThick + 1) * 0.5);

    glPopAttrib();
  }
  m_gesture.manager().draw();
}

//--------------------------------------------------------------------------------------------------------------

void FullColorBrushTool::onEnter() { updateCurrentStyle(); }

//----------------------------------------------------------------------------------------------------------

void FullColorBrushTool::onLeave() {
  m_minCursorThick = 0;
  m_maxCursorThick = 0;
}

//----------------------------------------------------------------------------------------------------------

TPropertyGroup *FullColorBrushTool::getProperties(int targetType) {
  if (!m_presetsLoaded) initPresets();
  if (!m_tipsLoaded) initTips();
  return &m_prop;
}

//----------------------------------------------------------------------------------------------------------

void FullColorBrushTool::commitStroke() {
  if (!m_gesture.active()) return;

  TFrameId frameId =
      m_strokeFrameId.isEmptyFrame() ? getCurrentFid() : m_strokeFrameId;
  TXshSimpleLevel *sl = m_strokeLevel.getPointer();

  TRasterImageP ri =
      sl ? TRasterImageP(sl->getFrame(frameId, true)) : TRasterImageP();
  TRasterP ras = ri ? ri->getRaster() : TRasterP();

  TRect strokeRect;
  TTileSetFullColor* tileSet = m_gesture.takeTiles(strokeRect);

  if (ras && sl && tileSet && tileSet->getTileCount() > 0) {
    TRasterP subras = ras->extract(strokeRect)->clone();
    TUndoManager::manager()->add(new FullColorBrushUndo(
        tileSet, sl, frameId, m_isFrameCreated, subras, strokeRect.getP00()));
  } else {
    delete tileSet;
  }

  m_gesture.end();
  m_strokeFrameId = TFrameId();
  m_strokeLevel   = TXshSimpleLevelP();
  if (ras && sl) notifyImageChanged(frameId, sl);
}

//----------------------------------------------------------------------------------------------------------

void FullColorBrushTool::onImageChanged() {
  m_gesture.manager().reset();
  if (m_gesture.active()) {
    commitStroke();
    m_skipStrokeUntilDown = true;
  }
  setWorkAndBackupImages();
}

//----------------------------------------------------------------------------------------------------------

void FullColorBrushTool::setWorkAndBackupImages() {
  m_gesture.prepareRasters((TRasterImageP)getImage(false, 1));
}

//------------------------------------------------------------------

bool FullColorBrushTool::onPropertyChanged(std::string propertyName) {
  if (m_propertyUpdating) return true;

  updateCurrentStyle();

  if (propertyName == "Tip:") {
    // the tip is not a part of the presets
    FullcolorBrushTip = QString::fromStdWString(m_tip.getValue()).toStdString();
    updateTip();
    return true;
  }

  if (propertyName == "Preset:") {
    if (m_preset.getValue() != CUSTOM_WSTR)
      loadPreset();
    else  // Chose <custom>, go back to last saved brush settings
      loadLastBrush();

    FullcolorBrushPreset = m_preset.getValueAsString();
    m_propertyUpdating   = true;
    getApplication()->getCurrentTool()->notifyToolChanged();
    m_propertyUpdating = false;
    return true;
  }

  FullcolorBrushMinSize        = m_thickness.getValue().first;
  FullcolorBrushMaxSize        = m_thickness.getValue().second;
  FullcolorPressureSensitivity = m_pressure.getValue();
  FullcolorBrushHardness       = m_hardness.getValue();
  FullcolorMinOpacity          = m_opacity.getValue().first;
  FullcolorMaxOpacity          = m_opacity.getValue().second;
  FullcolorModifierSize        = m_modifierSize.getValue();
  FullcolorModifierOpacity     = m_modifierOpacity.getValue();
  FullcolorModifierEraser      = m_modifierEraser.getValue() ? 1 : 0;
  FullcolorModifierLockAlpha   = m_modifierLockAlpha.getValue() ? 1 : 0;
  FullcolorAssistants          = m_assistants.getValue() ? 1 : 0;

  if (m_preset.getValue() != CUSTOM_WSTR) {
    m_preset.setValue(CUSTOM_WSTR);
    FullcolorBrushPreset = m_preset.getValueAsString();
    m_propertyUpdating   = true;
    getApplication()->getCurrentTool()->notifyToolChanged();
    m_propertyUpdating = false;
  }

  return true;
}

//------------------------------------------------------------------

void FullColorBrushTool::initPresets() {
  if (!m_presetsLoaded) {
    // If necessary, load the presets from file
    m_presetsLoaded = true;
    m_presetsManager.load(TEnv::getConfigDir() + "brush_raster.txt");
  }

  // Rebuild the presets property entries
  const std::set<BrushData> &presets = m_presetsManager.presets();

  m_preset.deleteAllValues();
  m_preset.addValue(CUSTOM_WSTR);
  m_preset.setItemUIName(CUSTOM_WSTR, tr("<custom>"));

  std::set<BrushData>::const_iterator it, end = presets.end();
  for (it = presets.begin(); it != end; ++it) m_preset.addValue(it->m_name);
}

//----------------------------------------------------------------------------------------------------------

// Lists the tip images of the library into the "Tip:" property. The tip of
// the last session is selected the first time.
void FullColorBrushTool::initTips() {
  QString folder = brushTipsFolder();
  QStringList files;
  QDirIterator it(folder, QStringList() << "*.png", QDir::Files,
                  QDirIterator::Subdirectories);
  while (it.hasNext() && files.size() < c_maxTips) {
    it.next();
    files << QDir(folder).relativeFilePath(it.filePath());
  }
  files.sort(Qt::CaseInsensitive);

  bool first   = !m_tipsLoaded;
  m_tipsLoaded = true;
  // Compared item by item: QList::operator== of Qt 5.15 uses
  // stdext::make_checked_array_iterator on MSVC, which recent MSVC removed
  if (!first && files.size() == m_tipFiles.size() &&
      std::equal(files.begin(), files.end(), m_tipFiles.begin()))
    return;
  m_tipFiles = files;

  std::wstring current =
      first
          ? QString::fromStdString(FullcolorBrushTip.getValue()).toStdWString()
          : m_tip.getValue();

  m_tip.deleteAllValues();
  m_tip.addValue(ROUND_TIP_WSTR);
  m_tip.setItemUIName(ROUND_TIP_WSTR, tr("Round"));
  for (const QString &file : files) {
    QString name = file;
    if (name.endsWith(".png", Qt::CaseInsensitive)) name.chop(4);
    m_tip.addValueWithUIName(file.toStdWString(), name);
  }
  if (!m_tip.isValue(current)) current = ROUND_TIP_WSTR;
  m_tip.setValue(current);
  updateTip();

  if (!first && getApplication() && getApplication()->getCurrentTool())
    getApplication()->getCurrentTool()->notifyToolComboBoxListChanged("Tip:");
}

//----------------------------------------------------------------------------------------------------------

// Loads the image of the selected tip (none for the round dab).
void FullColorBrushTool::updateTip() {
  m_tipImage.reset();
  std::wstring id = m_tip.getValue();
  if (id.empty() || id == ROUND_TIP_WSTR) return;
  m_tipImage =
      MyPaintTip::load(brushTipsFolder() + "/" + QString::fromStdWString(id));
}

//----------------------------------------------------------------------------------------------------------

void FullColorBrushTool::loadPreset() {
  const std::set<BrushData> &presets = m_presetsManager.presets();
  std::set<BrushData>::const_iterator it;

  it = presets.find(BrushData(m_preset.getValue()));
  if (it == presets.end()) return;

  const BrushData &preset = *it;

  try  // Don't bother with RangeErrors
  {
    m_thickness.setValue(TIntPairProperty::Value(std::max((int)preset.m_min, 1),
                                                 (int)preset.m_max));
    m_hardness.setValue(preset.m_hardness, true);
    m_opacity.setValue(
        TDoublePairProperty::Value(preset.m_opacityMin, preset.m_opacityMax));
    m_pressure.setValue(preset.m_pressure);
    m_modifierSize.setValue(preset.m_modifierSize);
    m_modifierOpacity.setValue(preset.m_modifierOpacity);
    m_modifierEraser.setValue(preset.m_modifierEraser);
    m_modifierLockAlpha.setValue(preset.m_modifierLockAlpha);
    m_assistants.setValue(preset.m_assistants);
    
    // Style snapshot restoration.
    // When Selective Preset mode is ON, this entire block is skipped: only the
    // tool parameters above are injected. The user's current style acts as a
    // "base" that receives dynamic brush settings from any chosen preset.
    if (preset.m_styleInfoVersion >= 1 &&
        !BrushPresetBridge::isSelectivePresetMode()) {
      if (TTool::Application *app = getApplication()) {
        TPaletteHandle *paletteHandle =
            app->getPaletteController()->getCurrentLevelPalette();
        TPalette *palette = paletteHandle ? paletteHandle->getPalette() : nullptr;
        int styleIndex = app ? app->getCurrentLevelStyleIndex() : 0;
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
                    paletteHandle->notifyPaletteChanged();
                  }
                }
              } else {
                TColorStyle *oldStyle = palette->getStyle(styleIndex);
                TUndo *undo = BrushPresetBridge::createStyleOverwriteUndo(
                    palette, styleIndex, oldStyle, newStyle, paletteHandle);
                palette->setStyle(styleIndex, newStyle);
                paletteHandle->notifyColorStyleChanged(false);
                TUndoManager::manager()->add(undo);
              }
            };
            
            if (preset.m_hasStyleSnapshot && preset.m_styleInfoVersion >= 3) {
              TColorStyle *newStyle = nullptr;
              
              if (preset.m_snapshotStyleTagId == 4001) {
                TFilePath mpPath(preset.m_snapshotFilePath);
                newStyle = new TMyPaintBrushStyle(mpPath);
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
            } else if (preset.m_hasMyPaint) {
              TFilePath myPaintPath(preset.m_myPaintPath);
              TMyPaintBrushStyle *newStyle = new TMyPaintBrushStyle(myPaintPath);
              newStyle->setMainColor(currentColor);
              commitStyle(newStyle);
            } else if (!preset.m_hasMyPaint && !preset.m_hasTexture && !preset.m_hasStyleSnapshot) {
              if (BrushPresetBridge::isNonDestructiveMode() ||
                  dynamic_cast<TMyPaintBrushStyle*>(currentStyle) ||
                  dynamic_cast<TTextureStyle*>(currentStyle)) {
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

void FullColorBrushTool::addPreset(QString name) {
  // Build the preset
  BrushData preset(name.toStdWString());

  preset.m_min               = m_thickness.getValue().first;
  preset.m_max               = m_thickness.getValue().second;
  preset.m_hardness          = m_hardness.getValue();
  preset.m_opacityMin        = m_opacity.getValue().first;
  preset.m_opacityMax        = m_opacity.getValue().second;
  preset.m_pressure          = m_pressure.getValue();
  preset.m_modifierSize      = m_modifierSize.getValue();
  preset.m_modifierOpacity   = m_modifierOpacity.getValue();
  preset.m_modifierEraser    = m_modifierEraser.getValue();
  preset.m_modifierLockAlpha = m_modifierLockAlpha.getValue();
  preset.m_assistants        = m_assistants.getValue();
  
  // Capture complete style snapshot using the GENERIC approach.
  // This captures ALL parameters (including MyPaint's 56 params) generically.
  preset.m_styleInfoVersion = 3;
  preset.m_hasMyPaint = false;
  preset.m_hasTexture = false;
  preset.m_hasStyleSnapshot = false;
  
  if (TTool::Application *app = getApplication()) {
    TColorStyle *style = app->getCurrentLevelStyle();
    
    if (style && !dynamic_cast<TSolidColorStyle*>(style)) {
      preset.m_hasStyleSnapshot = true;
      preset.m_snapshotStyleTagId = style->getTagId();
      preset.m_snapshotBrushIdName = style->getBrushIdName();
      
      // Extract primary file path
      if (TMyPaintBrushStyle *mpStyle = dynamic_cast<TMyPaintBrushStyle*>(style)) {
        // A preset names its files with forward slashes on every platform
        std::wstring wpath = mpStyle->getPath().getWideString();
        std::replace(wpath.begin(), wpath.end(), L'\\', L'/');
        preset.m_snapshotFilePath = std::string(wpath.begin(), wpath.end());
        // Legacy compatibility
        preset.m_hasMyPaint = true;
        preset.m_myPaintPath = preset.m_snapshotFilePath;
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
  FullcolorBrushPreset = m_preset.getValueAsString();
}

//------------------------------------------------------------------

void FullColorBrushTool::removePreset() {
  std::wstring name(m_preset.getValue());
  if (name == CUSTOM_WSTR) return;

  m_presetsManager.removePreset(name);
  initPresets();

  // No parameter change, and set the preset value to custom
  m_preset.setValue(CUSTOM_WSTR);
  FullcolorBrushPreset = m_preset.getValueAsString();
}

//------------------------------------------------------------------

void FullColorBrushTool::loadLastBrush() {
  m_thickness.setValue(
      TIntPairProperty::Value(FullcolorBrushMinSize, FullcolorBrushMaxSize));
  m_pressure.setValue(FullcolorPressureSensitivity ? 1 : 0);
  m_opacity.setValue(
      TDoublePairProperty::Value(FullcolorMinOpacity, FullcolorMaxOpacity));
  m_hardness.setValue(FullcolorBrushHardness);
  m_modifierSize.setValue(FullcolorModifierSize);
  m_modifierOpacity.setValue(FullcolorModifierOpacity);
  m_modifierEraser.setValue(FullcolorModifierEraser ? true : false);
  m_modifierLockAlpha.setValue(FullcolorModifierLockAlpha ? true : false);
  m_assistants.setValue(FullcolorAssistants ? true : false);
}

//------------------------------------------------------------------

void FullColorBrushTool::updateCurrentStyle() {
  m_currentColor = TPixel32::Black;
  if (TTool::Application *app = getApplication()) {
    if (app->getCurrentObject()->isSpline()) {
      m_currentColor = TPixel32::Red;
    } else if (TPalette *plt = app->getCurrentPalette()->getPalette()) {
      int style               = app->getCurrentLevelStyleIndex();
      TColorStyle *colorStyle = plt->getStyle(style);
      m_currentColor          = colorStyle->getMainColor();
    }
  }

  int prevMinCursorThick = m_minCursorThick;
  int prevMaxCursorThick = m_maxCursorThick;

  m_enabledPressure = m_pressure.getValue();
  if (TMyPaintBrushStyle *brushStyle = getBrushStyle()) {
    double radiusLog = brushStyle->getBrush().getBaseValue(
                           MYPAINT_BRUSH_SETTING_RADIUS_LOGARITHMIC) +
                       m_modifierSize.getValue() * log(2.0);
    double radius    = exp(radiusLog);
    m_minCursorThick = m_maxCursorThick = (int)round(2.0 * radius);
  } else {
    m_minCursorThick = std::max(m_thickness.getValue().first, 1);
    m_maxCursorThick =
        std::max(m_thickness.getValue().second, m_minCursorThick);
    if (!m_enabledPressure) m_minCursorThick = m_maxCursorThick;
  }

  // if this function is called from onEnter(), the clipping rect will not be
  // set in order to update whole viewer.
  if (prevMinCursorThick == 0 && prevMaxCursorThick == 0) return;

  if (m_minCursorThick != prevMinCursorThick ||
      m_maxCursorThick != prevMaxCursorThick) {
    TRectD rect(
        m_brushPos - TPointD(m_maxCursorThick + 2, m_maxCursorThick + 2),
        m_brushPos + TPointD(m_maxCursorThick + 2, m_maxCursorThick + 2));
    invalidate(rect);
  }
}

//------------------------------------------------------------------

TMyPaintBrushStyle *FullColorBrushTool::getBrushStyle() {
  if (TTool::Application *app = getApplication())
    return dynamic_cast<TMyPaintBrushStyle *>(app->getCurrentLevelStyle());
  return 0;
}

//------------------------------------------------------------------

//==========================================================================================================

FullColorBrushToolNotifier::FullColorBrushToolNotifier(FullColorBrushTool *tool)
    : m_tool(tool) {}

//------------------------------------------------------------

void FullColorBrushToolNotifier::onActivate() {
  if (TTool::Application *app = m_tool->getApplication()) {
    if (TXshLevelHandle *levelHandle = app->getCurrentLevel()) {
      bool ret = connect(levelHandle, SIGNAL(xshCanvasSizeChanged()), this,
                         SLOT(onCanvasSizeChanged()));
      assert(ret);
    }
    if (TPaletteHandle *paletteHandle = app->getCurrentPalette()) {
      bool ret = connect(paletteHandle, SIGNAL(colorStyleChanged(bool)), this,
                         SLOT(onColorStyleChanged()));
      ret = ret && connect(paletteHandle, SIGNAL(colorStyleSwitched()), this,
                           SLOT(onColorStyleChanged()));
      ret = ret && connect(paletteHandle, SIGNAL(paletteSwitched()), this,
                           SLOT(onColorStyleChanged()));
      assert(ret);
    }
  }
}

//------------------------------------------------------------

void FullColorBrushToolNotifier::onDeactivate() {
  if (TTool::Application *app = m_tool->getApplication()) {
    if (TXshLevelHandle *levelHandle = app->getCurrentLevel()) {
      bool ret = disconnect(levelHandle, SIGNAL(xshCanvasSizeChanged()), this,
                            SLOT(onCanvasSizeChanged()));
      assert(ret);
    }
    if (TPaletteHandle *paletteHandle = app->getCurrentPalette()) {
      bool ret = disconnect(paletteHandle, SIGNAL(colorStyleChanged(bool)),
                            this, SLOT(onColorStyleChanged()));
      ret = ret && disconnect(paletteHandle, SIGNAL(colorStyleSwitched()), this,
                              SLOT(onColorStyleChanged()));
      ret = ret && disconnect(paletteHandle, SIGNAL(paletteSwitched()), this,
                              SLOT(onColorStyleChanged()));
      assert(ret);
    }
  }
}

//==========================================================================================================

FullColorBrushTool fullColorPencil("T_Brush");
