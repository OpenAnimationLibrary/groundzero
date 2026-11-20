#pragma once

#ifndef FULLCOLORBRUSHTOOL_H
#define FULLCOLORBRUSHTOOL_H

#include <ctime>

#include <tools/inputmanager.h>
#include <tools/fullcolorbrushbuilder.h>

#include "toonzrasterbrushtool.h"
#include "mypainttoonzbrush.h"
#include "toonz/mypaintbrushstyle.h"
#include <QElapsedTimer>
#include <QStringList>

#include <memory>

//==============================================================

//  Forward declarations

class TTileSetFullColor;
class TTileSaverFullColor;
class MyPaintToonzBrush;
class FullColorBrushToolNotifier;
namespace mypaint {
class Brush;
}

//==============================================================

//************************************************************************
//    FullColor Brush Tool declaration
//************************************************************************

class FullColorBrushTool final : public TTool,
                                 public FullColorBrush::GestureOwner {
  Q_DECLARE_TR_FUNCTIONS(FullColorBrushTool)

private:
  void updateCurrentStyle();

public:
  FullColorBrushTool(std::string name);

  ToolType getToolType() const override
    { return TTool::LevelWriteTool; }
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

  FullColorBrush::PointSettings gestureSettings() override;
  FullColorBrush::BrushSettings gestureBrush() override;
  TRasterImageP gestureSourceImage() override;
  void gestureBusy(bool busy) override;
  void gesturePainted(const TRectD& changed, const TPointD& position,
                      bool firstTrack) override;
  void gestureHover(const TPointD& position, const TInputState& state) override;
  void gestureInvalidate(const TRectD& bounds) override;
  TTool* gestureTool() override { return this; }

  void draw() override;

  void onEnter() override;
  void onLeave() override;

  int getCursorId() const override { return ToolCursor::PenCursor; }

  TPropertyGroup *getProperties(int targetType) override;
  bool onPropertyChanged(std::string propertyName) override;

  void onImageChanged() override;
  void setWorkAndBackupImages();

  void initPresets();
  void initTips();
  void updateTip();
  void loadPreset();
  void addPreset(QString name);
  void removePreset();

  void loadLastBrush();

  void onCanvasSizeChanged();
  void onColorStyleChanged();

  TMyPaintBrushStyle *getBrushStyle();

private:
  void updateModifiers();
  void commitStroke();

  enum MouseEventType { ME_DOWN, ME_DRAG, ME_UP, ME_MOVE };
  void handleMouseEvent(MouseEventType type, const TPointD &pos,
                        const TMouseEvent &e);

protected:
  // The gesture being drawn: input modifiers, brush, saved tiles.
  FullColorBrush::Gesture m_gesture;

  TPropertyGroup m_prop;

  TIntPairProperty m_thickness;
  TBoolProperty m_pressure;
  TDoublePairProperty m_opacity;
  TDoubleProperty m_hardness;
  TDoubleProperty m_modifierSize;
  TDoubleProperty m_modifierOpacity;
  TBoolProperty m_modifierEraser;
  TBoolProperty m_modifierLockAlpha;
  TBoolProperty m_assistants;
  TEnumProperty m_tip;  //!< Brush tip: round dab or an image of the library
  TEnumProperty m_preset;

  TPixel32 m_currentColor;
  bool m_enabledPressure;
  int m_minCursorThick, m_maxCursorThick;

  TPointD m_mousePos,  //!< Current mouse position, in world coordinates.
      m_brushPos;      //!< World position the brush will be painted at.

  BrushPresetManager
      m_presetsManager;  //!< Manager for presets of this tool instance
  FullColorBrushToolNotifier *m_notifier;

  bool m_presetsLoaded;
  bool m_tipsLoaded;
  QStringList m_tipFiles;  //!< Tip images found in the library, relative paths
  std::shared_ptr<const MyPaintTip> m_tipImage;  //!< 0 for the round dab
  bool m_firstTime;

  TFrameId m_strokeFrameId;
  TXshSimpleLevelP m_strokeLevel;

  bool m_propertyUpdating    = false;
  bool m_skipStrokeUntilDown = false;
};

//------------------------------------------------------------

class FullColorBrushToolNotifier final : public QObject {
  Q_OBJECT

  FullColorBrushTool *m_tool;

public:
  FullColorBrushToolNotifier(FullColorBrushTool *tool);
  void onActivate();
  void onDeactivate();

protected slots:
  void onCanvasSizeChanged() { m_tool->onCanvasSizeChanged(); }
  void onColorStyleChanged() { m_tool->onColorStyleChanged(); }
};

#endif  // FULLCOLORBRUSHTOOL_H
