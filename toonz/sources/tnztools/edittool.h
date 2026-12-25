#pragma once

#ifndef EDITTOOL_INCLUDED
#define EDITTOOL_INCLUDED

#include "tool.h"
#include "tproperty.h"
#include "edittoolgadgets.h"
#include "weightpainter.h"

// For Qt translation support
#include <QCoreApplication>

using EditToolGadgets::DragTool;

class TFrameHandle;
class TStageObjectValues;

//=============================================================================
// EditTool
//-----------------------------------------------------------------------------

class EditTool final : public QObject, public TTool {
  Q_OBJECT

  DragTool* m_dragTool;

  bool m_firstTime;

  enum {
    None        = -1,
    Translation = 1,
    Rotation,
    Scale,
    ScaleX,
    ScaleY,
    ScaleXY,
    Center,
    ZTranslation,
    Shear,
    SpatialRotateX,
    SpatialRotateY,
    SpatialRotateZ,
    SpatialRotateFree,
  };

  // DragInfo m_dragInfo;

  TPointD m_lastPos;
  TPointD m_curPos;
  TPointD m_firstPos;
  TPointD m_curCenter;

  bool m_active;
  bool m_keyFrameAdded;
  int m_what;
  int m_highlightedDevice;

  double m_oldValues[2];

  double m_currentScaleFactor;
  FxGadgetController* m_fxGadgetController;

  bool m_isAltPressed;

  TEnumProperty m_scaleConstraint;
  TEnumProperty m_autoSelect;
  TBoolProperty m_globalKeyframes;

  TBoolProperty m_lockCenterX;
  TBoolProperty m_lockCenterY;
  TBoolProperty m_lockPositionX;
  TBoolProperty m_lockPositionY;
  TBoolProperty m_lockRotation;
  TBoolProperty m_lockShearH;
  TBoolProperty m_lockShearV;
  TBoolProperty m_lockScaleH;
  TBoolProperty m_lockScaleV;
  TBoolProperty m_lockGlobalScale;

  TBoolProperty m_showEWNSposition;
  TBoolProperty m_showZposition;
  TBoolProperty m_showSOposition;
  TBoolProperty m_showRotation;
  TBoolProperty m_showGlobalScale;
  TBoolProperty m_showHVscale;
  TBoolProperty m_showShear;
  TBoolProperty m_showCenterPosition;

  TBoolProperty m_showTrajectory;
  TBoolProperty m_skipGlueOnce;
  TBoolProperty m_showBubbles;

  TEnumProperty m_activeAxis;

  // Paint Weights: paints the layer weights of the current Deformer Stack FX
  // (see WeightPainter) instead of moving objects
  TBoolProperty m_paintWeights;
  TEnumProperty m_weightLayer;
  TDoubleProperty m_weightBrush;  //!< Brush radius, in screen pixels
  TBoolProperty m_eraseWeights;
  WeightPainter m_weightPainter;
  TPointD m_weightCursor;  //!< In the FX's space

  TPropertyGroup m_prop;

  // Trajectory ("Show Trajectory" option): frames of the hovered and of the
  // dragged keyframe markers (-1 if none)
  int m_trajectoryKeyHighlighted;
  int m_trajectoryKeyDragged;
  // maps tool-space mouse positions into the parent space of the object at
  // the dragged keyframe (linear part only)
  TAffine m_trajectoryDragAff;
  // private frame handle used to make the position drag tool edit the dragged
  // keyframe instead of the current frame
  TFrameHandle* m_trajectoryFrameHandle;

  TPointD m_spatialRotationCenter;

  bool hasSpatialRotationHandle() const;
  void drawSpatialRotationHandle();
  void drawMainHandle();
  void onEditAllLeftButtonDown(TPointD& pos, const TMouseEvent& e);

  bool getTrajectoryRange(int& r0, int& r1);
  TPointD getTrajectoryPos(int frame, const TAffine& parentAffInv);
  void drawTrajectory();
  bool canDragTrajectoryKeys();
  int pickTrajectoryKey(const TPointD& pos);
  bool startTrajectoryKeyDrag(int keyFrame, const TPointD& pos,
                              const TMouseEvent& e);

  TFx* weightPaintFx() const;
  bool weightPaintEnabled() const;
  double weightBrushRadius() const;
  TPointD toWeightSpace(const TPointD& pos) const;
  void drawWeights();

public:
  EditTool();
  ~EditTool();

  ToolType getToolType() const override { return TTool::ColumnTool; }

  bool doesApply() const;  // ritorna vero se posso deformare l'oggetto corrente
  void saveOldValues();
  bool transformEnabled() const;
  bool canRepeatTransform() const;
  bool repeatChannelEnabled(int channel) const;
  bool repeatCenterEnabled(int axis) const;
  static void recordTransformRepeat(const TStageObjectValues& before,
                                    const TStageObjectValues& after,
                                    bool globalKeyframes, bool absolute = false,
                                    int editedChannels = 0);
  static void recordCenterRepeat(const TPointD& before, const TPointD& after,
                                 int axes = 3, bool absolute = false);

  const TStroke* getSpline() const;

  void rotate();
  void move();
  void moveCenter();
  void scale();
  void isoScale();
  void squeeze();
  void shear(const TPointD& pos, bool single);

  void updateTranslation() override;

  void leftButtonDown(const TPointD& pos, const TMouseEvent&) override;
  void leftButtonDrag(const TPointD& pos, const TMouseEvent&) override;
  void leftButtonUp(const TPointD& pos, const TMouseEvent&) override;
  bool keyDown(QKeyEvent* event) override;

  void mouseMove(const TPointD&, const TMouseEvent& e) override;

  void draw() override;

  void transform(const TAffine& aff);

  void onActivate() override;
  void onDeactivate() override;
  bool onPropertyChanged(std::string propertyName) override;

  void computeBBox();

  int getCursorId() const override;

  TPropertyGroup* getProperties(int targetType) override { return &m_prop; }

  void updateMatrix() override {
    setMatrix(
        getCurrentObjectParentMatrix2());  // getCurrentObjectParentMatrix());
  }

  void drawText(const TPointD& p, double unit, std::string text);

  QString updateEnabled(int rowIndex, int columnIndex) override;

signals:
  void clickFlipHorizontal();
  void clickFlipVertical();
  void clickRotateLeft();
  void clickRotateRight();
};

#endif  // EDITTOOL_INCLUDED
