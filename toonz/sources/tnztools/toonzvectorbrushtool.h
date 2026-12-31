#pragma once

#ifndef TOONZVECTORBRUSHTOOL_H
#define TOONZVECTORBRUSHTOOL_H

#include <tgeometry.h>
#include <tproperty.h>
#include <trasterimage.h>
#include <ttoonzimage.h>
#include <tstroke.h>
#include <tpalette.h>
#include "trailcyclestate.h"
#include <toonz/strokegenerator.h>
#include "toonz/preferences.h"
#include <tools/tool.h>
#include <tools/brushpresetdata.h>
#include <tools/cursors.h>

#include <tools/inputmanager.h>
#include <tools/brushpaintmode.h>
#include <tools/vectorbrushbuilder.h>

#include <QCoreApplication>
#include <QRadialGradient>
#include <vector>
#include <utility>

//--------------------------------------------------------------

//  Forward declarations

class TTileSetCM32;
class TTileSaverCM32;
class RasterStrokeGenerator;
class BluredBrush;

//--------------------------------------------------------------

//************************************************************************
//    Brush Tool declaration
//************************************************************************

class ToonzVectorBrushTool final : public TTool,
                                   public VectorBrush::GestureOwner {
  Q_DECLARE_TR_FUNCTIONS(ToonzVectorBrushTool)

public:
  ToonzVectorBrushTool(std::string name, int targetType);

  ToolType getToolType() const override { return TTool::LevelWriteTool; }
  unsigned int getToolHints() const override;

  ToolOptionsBox *createOptionsBox() override;

  void updateTranslation() override;

  void onActivate() override;
  void onDeactivate() override;
  void onImageChanged() override;

  bool preLeftButtonDown() override;
  void leftButtonDown(const TPointD &pos, const TMouseEvent &e) override;
  void leftButtonDrag(const TPointD &pos, const TMouseEvent &e) override;
  void leftButtonUp(const TPointD &pos, const TMouseEvent &e) override;
  void mouseMove(const TPointD &pos, const TMouseEvent &e) override;
  bool keyDown(QKeyEvent *event) override;

  VectorBrush::PointSettings gestureSettings() const override;
  void gestureBusy(bool busy) override;
  void gesturePainted(const TRectD& changed, const TPointD& position) override;
  void gestureHover(const TPointD& position, const TInputState& state) override;
  void gestureInvalidate(const TRectD& bounds) override { invalidate(bounds); }

  void draw() override;

  void onEnter() override;
  void onLeave() override;

  int getCursorId() const override {
    if (m_viewer && m_viewer->getGuidedStrokePickerMode())
      return m_viewer->getGuidedStrokePickerCursor();
    return Preferences::instance()->isUseStrokeEndCursor()
                 ? ToolCursor::CURSOR_NONE
                 : ToolCursor::PenCursor;
  }

  TPropertyGroup *getProperties(int targetType) override;
  bool onPropertyChanged(std::string propertyName) override;
  void resetFrameRange();

  void initPresets();
  void loadPreset();
  void addPreset(QString name);
  void removePreset();

  void loadLastBrush();

  // return true if the pencil mode is active in the Brush / PaintBrush / Eraser
  // Tools.
  bool isPencilModeActive() override;

  bool doFrameRangeStrokes(
      TFrameId firstFrameId, TStroke *firstStroke, TFrameId lastFrameId,
      TStroke *lastStroke, int interpolationType, bool breakAngles,
      bool autoGroup = false, bool autoFill = false,
      bool drawFirstStroke = true, bool drawLastStroke = true,
      bool withUndo                  = true,
      BrushPaintMode::Mode paintMode = BrushPaintMode::MODE_NORMAL,
      bool validateOnly = false, bool sceneRange = false);
  bool doGuidedAutoInbetween(TFrameId cFid, const TVectorImageP &cvi,
                             TStroke *cStroke, bool breakAngles,
                             bool autoGroup = false, bool autoFill = false,
                             bool drawStroke = true,
                             BrushPaintMode::Mode paintMode = BrushPaintMode::MODE_NORMAL,
                             int correspondenceIndex = -1);

protected:
  typedef std::vector<StrokeGenerator> TrackList;
  typedef std::vector<TStroke *> StrokeList;
  void deleteStrokes(StrokeList &strokes);
  void copyStrokes(StrokeList &dst, const StrokeList &src);

  void snap(const TPointD &pos, bool snapEnabled, bool withSelfSnap = false);

  void updateModifiers();

  enum MouseEventType { ME_DOWN, ME_DRAG, ME_UP, ME_MOVE };
  void handleMouseEvent(MouseEventType type, const TPointD &pos,
                        const TMouseEvent &e);

protected:
  TPropertyGroup m_prop[2];

  TDoublePairProperty m_thickness;
  TDoubleProperty m_accuracy;
  TDoubleProperty m_smooth;
  TEnumProperty m_drawOrder;
  TEnumProperty m_paintMode;
  // Range selection masks are deliberately opt-in, never inferred by stroke
  // order in another drawing. This session setting is not a brush preset.
  TEnumProperty m_selectionMask;
  TEnumProperty m_preset;
  TBoolProperty m_breakAngles;
  TBoolProperty m_pressure;
  TIntProperty m_fluidWidth;
  TBoolProperty m_snap;
  TEnumProperty m_frameRange;
  TEnumProperty m_snapSensitivity;
  TEnumProperty m_capStyle;
  TEnumProperty m_joinStyle;
  TIntProperty m_miterJoinLimit;
  TBoolProperty m_assistants;
  TBoolProperty m_vectorGuides;
  TBoolProperty m_autoClose;
  TBoolProperty m_autoGroup;
  TBoolProperty m_autoFill;

  //! The "Paint:" option (Normal, Paint Fills, Paint Behind).
  BrushPaintMode::Mode currentPaintMode() const {
    return BrushPaintMode::modeFromIndex(m_paintMode.getIndex());
  }

  bool m_bypassAutoClose = false;
  bool autoCloseEnabled() const {
    return m_autoClose.getValue() && !m_bypassAutoClose;
  }

  // The gesture being drawn: input modifiers, stroke generators and fit.
  VectorBrush::Gesture m_gesture;

  TrackList m_rangeTracks;
  StrokeList m_firstStrokes;
  TFrameId m_firstFrameId, m_veryFirstFrameId;
  TPixel32 m_currentColor;
  int m_styleId;
  TrailCycle::State m_trailState;
  TrailCycle::Selection m_trailSelection;
  bool m_trailCanStamp = false;
  TPaletteP m_trailPalette;
  TPaletteP m_trailGesturePalette;
  double m_minThick, m_maxThick;

  // for snapping and framerange
  int m_col, m_firstFrame, m_veryFirstFrame, m_veryFirstCol, m_targetType;
  double m_pixelSize, m_minDistance2;

  bool m_snapped;
  bool m_snappedSelf;
  TPointD m_snapPoint;
  TPointD m_snapPointSelf;

  TPointD m_mousePos;  //!< Current mouse position, in world coordinates.
  TPointD m_brushPos;  //!< World position the brush will be painted at.

  VectorBrushPresetManager
      m_presetsManager;  //!< Manager for presets of this tool instance

  bool m_active, m_firstTime, m_isPath, m_presetsLoaded, m_firstFrameRange;
  bool m_skipStrokeUntilDown = false;

  bool m_propertyUpdating;
  double m_cameraDpi;
};

#endif  // TOONZVECTORBRUSHTOOL_H
