#pragma once

#include "sceneviewer.h"
#include <QSet>
#include <QString>
#include <memory>

class LiveRenderController;
class QLabel;
namespace ModelViewer {
struct Batch;
}  // namespace ModelViewer
namespace otglb {
class LiveGpu;
struct LiveFrame;
struct RenderScene;
}  // namespace otglb

// Replacement behind the existing SceneViewer panel identifier. Inherited
// tablet input, 2D drawing, playback, rulers and Preview remain in SceneViewer.
class HybridSceneViewer final : public SceneViewer {
  Q_OBJECT

  QSet<QString> m_reportedDiagnostics;

  bool m_liveRender = false, m_liveDirty = true, m_liveFailed = false;
  bool m_livePaused = false;
  bool m_modelWireframe = false;
  std::map<int, std::shared_ptr<const ModelViewer::Batch>> m_modelBatches;
  std::unique_ptr<LiveRenderController> m_liveController;
  std::unique_ptr<otglb::LiveGpu> m_liveGpu;
  std::shared_ptr<const otglb::LiveFrame> m_liveFrame;
  std::shared_ptr<const otglb::RenderScene> m_editGeometry;
  TFx *m_editRoot = nullptr;
  QLabel *m_liveStatus;
  QMetaObject::Connection m_liveContextConnection;
  void invalidateLive(bool cancelPreparation = true);
  void setLiveStatus(const QString &message);
  bool drawLive();
  void releaseLiveGpu();
  void reportDiagnostic(const QString &message);

protected:
  void drawScene() override;
  void initializeGL() override;

public:
  explicit HybridSceneViewer(ImageUtils::FullScreenWidget *parent);
  ~HybridSceneViewer() override;
  bool isLiveRenderEnabled() const { return m_liveRender; }
  void setLiveRenderEnabled(bool enabled);
  bool is3DWireframeEnabled() const { return m_modelWireframe; }
  void set3DWireframeEnabled(bool enabled) {
    m_modelWireframe = enabled;
    update();
  }
  void frame3DGroupWithCamera();

signals:
  void liveRenderToggled(bool enabled);
};
