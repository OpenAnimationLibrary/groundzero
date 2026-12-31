#pragma once

#ifndef TOONZRASTERBRUSHTOOL_H
#define TOONZRASTERBRUSHTOOL_H

#include <tgeometry.h>
#include <tproperty.h>
#include <trasterimage.h>
#include <ttoonzimage.h>
#include <tstroke.h>
#include <toonz/strokegenerator.h>
#include <toonz/rasterstrokegenerator.h>
#include "toonz/preferences.h"
#include "toonz/txshsimplelevel.h"
#include <tools/tool.h>
#include <tools/brushpresetdata.h>
#include <tools/cursors.h>

#include <tools/inputmanager.h>
#include <tools/toonzrasterbrushbuilder.h>
#ifndef NDEBUG
#include <tools/modifiers/modifiertest.h>
#endif

#include "bluredbrush.h"
#include "mypainttoonzbrush.h"

#include <QCoreApplication>
#include <QRadialGradient>
#include <QElapsedTimer>
#include <vector>
#include <QStringList>
#include <utility>

//--------------------------------------------------------------

//  Forward declarations

class TTileSetCM32;
class TTileSaverCM32;
class RasterStrokeGenerator;
class BluredBrush;
class ToonzRasterBrushToolNotifier;

//--------------------------------------------------------------

//************************************************************************
//   Toonz Raster Brush Tool declaration
//************************************************************************

class ToonzRasterBrushTool final : public TTool,
                                   public ToonzRasterBrush::GestureOwner {
  Q_DECLARE_TR_FUNCTIONS(ToonzRasterBrushTool)

  void updateCurrentStyle();
  double restartBrushTimer();

public:
  ToonzRasterBrushTool(std::string name, int targetType);

  ToolType getToolType() const override { return TTool::LevelWriteTool; }
  unsigned int getToolHints() const override;

  ToolOptionsBox *createOptionsBox() override;

  void updateTranslation() override;

  void onActivate() override;
  void onDeactivate() override;

  bool preLeftButtonDown() override;
  void leftButtonDown(const TPointD &pos, const TMouseEvent &e) override;
  void leftButtonDrag(const TPointD &pos, const TMouseEvent &e) override;
  void leftButtonUp(const TPointD &pos, const TMouseEvent &e) override;
  void mouseMove(const TPointD &pos, const TMouseEvent &e) override;

  ToonzRasterBrush::PointSettings gestureSettings() override;
  TToonzImageP gestureSourceImage() override;
  void gestureBusy(bool busy) override;
  void gesturePainted(const TRectD& changed, const TPointD& paintedAt,
                      const TPointD& position, bool firstTrack) override;
  void gestureHover(const TPointD& position, const TInputState& state) override;
  void gestureInvalidate(const TRectD& bounds) override { invalidate(bounds); }

  void draw() override;

  void onEnter() override;
  void onLeave() override;

  int getCursorId() const override {
      return Preferences::instance()->isUseStrokeEndCursor()
          ? ToolCursor::CURSOR_NONE
          : ToolCursor::PenCursor;
  }

  TPropertyGroup *getProperties(int targetType) override;
  bool onPropertyChanged(std::string propertyName) override;
  void onImageChanged() override;
  void setWorkAndBackupImages();

  void initPresets();
  void loadPreset();
  void addPreset(QString name);
  void removePreset();

  void loadLastBrush();

  // return true if the pencil mode is active in the Brush / PaintBrush / Eraser
  // Tools.
  bool isPencilModeActive() override;

  void onColorStyleChanged();
  bool isMyPaintStyleSelected() { return m_isMyPaintStyleSelected; }

private:
  void updateModifiers();
  void commitPainting();

  enum MouseEventType { ME_DOWN, ME_DRAG, ME_UP, ME_MOVE };
  void handleMouseEvent(MouseEventType type, const TPointD &pos,
                        const TMouseEvent &e);

protected:
  // The gesture being drawn: input modifiers, engine, saved tiles.
  ToonzRasterBrush::Gesture m_gesture;

  struct Painting {
    // 作業中のFrameIdをクリック時に保存し、マウスリリース時（Undoの登録時）に別のフレームに
    // 移動していたときの不具合を修正する。
    TFrameId frameId;
    TXshSimpleLevelP level;
  } m_painting;

  TPropertyGroup m_prop[2];

  TDoublePairProperty m_rasThickness;
  TIntProperty m_smooth;
  TDoubleProperty m_hardness;
  void initTips();
  void updateTip();
  bool m_tipsLoaded = false;
  QStringList m_tipFiles;
  std::shared_ptr<const MyPaintTip> m_tipImage;
  TEnumProperty m_tip;
  TEnumProperty m_preset;
  TEnumProperty m_drawOrder;
  TBoolProperty m_pencil;
  TBoolProperty m_pressure;
  TDoubleProperty m_modifierSize;
  TBoolProperty m_modifierEraser;
  TEnumProperty m_eraserMode;
  TBoolProperty m_modifierLockAlpha;
  TBoolProperty m_assistants;
  TBoolProperty m_vectorGuides;

  double m_minThick, m_maxThick;

  int m_targetType;
  TPointD m_dpiScale,
      m_mousePos,  //!< Current mouse position, in world coordinates.
      m_brushPos;  //!< World position the brush will be painted at.

  QRadialGradient m_brushPad;

  BrushPresetManager
      m_presetsManager;  //!< Manager for presets of this tool instance

  bool m_enabled,
      m_isPrompting,  //!< Whether the tool is prompting for spline
                      //! substitution.
      m_firstTime, m_presetsLoaded;

  ToonzRasterBrushToolNotifier *m_notifier;
  bool m_isMyPaintStyleSelected = false;
  QElapsedTimer m_brushTimer;
  int m_minCursorThick, m_maxCursorThick;

  bool m_propertyUpdating    = false;
  bool m_skipStrokeUntilDown = false;

protected:
  static void drawLine(const TPointD &point, const TPointD &centre,
                       bool horizontal, bool isDecimal);
  static void drawEmptyCircle(TPointD point, int thick, bool isLxEven,
                              bool isLyEven, bool isPencil);

  TPointD getCenteredCursorPos(const TPointD &originalCursorPos);
};

//------------------------------------------------------------

class ToonzRasterBrushToolNotifier final : public QObject {
  Q_OBJECT

  ToonzRasterBrushTool *m_tool;

public:
  ToonzRasterBrushToolNotifier(ToonzRasterBrushTool *tool);

protected slots:
  // void onCanvasSizeChanged() { m_tool->onCanvasSizeChanged(); }
  void onColorStyleChanged() { m_tool->onColorStyleChanged(); }
};

#endif  // TOONZRASTERBRUSHTOOL_H
