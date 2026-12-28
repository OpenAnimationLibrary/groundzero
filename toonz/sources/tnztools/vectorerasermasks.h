#pragma once

#include "tools/tool.h"
#include "tproperty.h"
#include <memory>

// The vector Eraser owns the viewer, command and shared controls. Its mask
// gesture retains the Hide Line guide pairs, previews and mask-only undo.
class VectorEraserMasks {
public:
  virtual ~VectorEraserMasks()                                      = default;
  virtual void draw()                                               = 0;
  virtual void mouseMove(const TPointD &, const TMouseEvent &)      = 0;
  virtual void leftButtonDown(const TPointD &, const TMouseEvent &) = 0;
  virtual void leftButtonDrag(const TPointD &, const TMouseEvent &) = 0;
  virtual void leftButtonUp(const TPointD &, const TMouseEvent &)   = 0;
  virtual void onActivate()                                         = 0;
  virtual void onDeactivate()                                       = 0;
  virtual void onImageChanged()                                     = 0;
  virtual bool onPropertyChanged(std::string name)                  = 0;
  virtual void updateTranslation()                                  = 0;
};

std::unique_ptr<VectorEraserMasks> makeVectorEraserMasks(
    TTool &owner, TPropertyGroup &properties, TEnumProperty &mode,
    TEnumProperty &type, TDoubleProperty &size, TBoolProperty &selective,
    TEnumProperty &frameRange);
