#pragma once
#include "ammodel.h"
#include "amcage.h"
#include "ammaterial.h"
#include "amink.h"
#include "glbrenderer.h"
#include "tpixel.h"
#include "trasterfx.h"
#include "toonz/tstageobjectid.h"
#include <memory>

#undef DVAPI
#ifdef TOONZLIB_EXPORTS
#define DVAPI DV_EXPORT_API
#else
#define DVAPI DV_IMPORT_API
#endif
class TXsheet;

// Model-space editor and rasterizer share the column and camera transforms.
struct AMModelCamera {
  otam::Matrix pose         = otam::translation(0, 0, 1000);
  otam::Matrix imageToStage = otam::identity();
};
DVAPI AMModelCamera amModelCamera(TXsheet *xsheet, double frame,
                                  bool preview = false);
DVAPI otam::Matrix amModelPlacement(TXsheet *xsheet, int column, double frame);
// Plastic joints use stage units in the model's local XY plane.
DVAPI otam::Matrix amPlasticPlacement(TXsheet *xsheet, int column,
                                      double frame);

// Convert a zero-based scene frame to signed seconds relative to the action's
// start. A negative sample uses the unanimated model.
DVAPI double amActionTime(TXsheet *xsheet, int startRow, double frame);
DVAPI std::shared_ptr<const otam::Model> amModelAt(TXsheet *xsheet, int column,
                                                   double frame);

// Shared by the interactive Viewer and the final-render tree. A snapshot owns
// all geometry and can safely outlive a source reload or scene changes.
DVAPI std::shared_ptr<const otam::Mesh> prepareAMLevelGeometry(
    TXsheet *xsheet, int column, double frame, bool projectToCamera,
    bool previewCamera = false);
DVAPI TRasterFx *makeAMLevelRenderFx(
    std::shared_ptr<const otam::Mesh> geometry);

// Sample pose and palette before placing the model. The Viewer can reuse
// projected triangles while the immutable source and transforms are unchanged.
namespace otglb {
struct ViewerGeometry;
}
struct NativeModelSource {
  std::shared_ptr<const otam::Mesh> am;
  std::shared_ptr<const otglb::ViewerGeometry> glb;
  otam::Matrix placement{};
};
DVAPI NativeModelSource nativeModelSource(TXsheet *xsheet, int column,
                                          double frame, bool applyPlastic,
                                          bool applyNativeBones);

// Interactive columns and immutable render-tree snapshots share this contract.
DVAPI bool isAMModelColumn(TFx *fx);
DVAPI bool isNativeModelColumn(TFx *fx);
DVAPI std::shared_ptr<const otam::Mesh> prepareNativeModelGeometry(
    TXsheet *xsheet, int column, double frame, bool projectToCamera,
    bool applyPlastic = true, bool applyNativeBones = true);
// Convert a camera-image point to a new model's position in table space.
DVAPI otam::Vec3 nativeModelDropPosition(TXsheet *xsheet, int frame,
                                         const TPointD &imagePoint, bool snap,
                                         double halfExtent);
DVAPI TRasterFx *makeNativeModelRenderFx(TXsheet *xsheet, int column,
                                         double frame, bool previewCamera);
DVAPI TRasterFx *makeAMLevelRenderFx(TXsheet *xsheet, int column, double frame,
                                     bool previewCamera = false);
DVAPI TRasterFx *makeSpatialDrawingFx(TRasterFx *input,
                                      const otam::Matrix &placement,
                                      const AMModelCamera &camera);
DVAPI bool setAMLevelColorFilter(TRasterFx *fx, const TPixel32 &color);
// Passed upstream with the existing native 3D scene request.
class DVAPI TAMCageRenderData final : public TRasterFxRenderData {
  otam::DistortionCage m_cage;
  double m_frame, m_strength;
  std::string m_alias;

public:
  TAMCageRenderData(const std::string &source, double frame, double strength);
  ~TAMCageRenderData() override;
  bool apply(const otam::Model &rest, otam::Model &pose) const;
  bool operator==(const TRasterFxRenderData &other) const override;
  std::string toString() const override { return m_alias; }
  float typeIndex() const override { return 5.f; }
};

// The FX settings can query the live column for its stable native bone paths.
DVAPI std::shared_ptr<const otam::Model> amCageSourceModel(TFx *fx, int row);

class TLevelColumnFx;
DVAPI std::shared_ptr<const otglb::RenderScene>
prepareNativeModelColumnRenderScene(
    TLevelColumnFx *column, double frame, const int *canceled,
    const otglb::LightingRig *lighting                   = nullptr,
    const std::vector<otglb::ModelTransform> *transforms = nullptr,
    const TRenderSettings *settings                      = nullptr,
    const otam::MaterialBindings *materials              = nullptr,
    const otam::InkBindings *ink                         = nullptr,
    const otam::NormalSmoothingStack *smoothing          = nullptr);
