#include "toonz/amlevelrender.h"
#include "toonz/txshleveltypes.h"
#include "hybridsceneviewer.h"
#include "modelviewerbatch.h"

#include "tapp.h"
#include "tools/toolcommandids.h"
#include "tools/toolhandle.h"
#include "liverendercontroller.h"
#include "livegpu.h"
#include "toonz/toonzscene.h"
#include "toonz/sceneproperties.h"
#include "toutputproperties.h"
#include "toonz/scenefx.h"
#include "toonz/fxdag.h"
#include "toonz/tscenehandle.h"
#include "toonz/tfxhandle.h"
#include "toonz/tobjecthandle.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txshlevel.h"
#include "toonz/childstack.h"
#include "toonz/palettecontroller.h"
#include "toonz/tpalettehandle.h"
#include "menubarcommandids.h"
#include <QLabel>
#include <QAction>
#include "texception.h"

#include "../stdfx/t3dsource.h"
#include "toonz/tframehandle.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheethandle.h"
#include "toonz/txsheet.h"
#include "toonz/txshzeraryfxcolumn.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/tcamera.h"
#include "toonz/stage.h"
#include "tundo.h"
#include "amframing.h"

#include <QDebug>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <cstddef>
#include <optional>

#include <algorithm>
#include <exception>
#include <limits>
#include <vector>
#include <set>
#include <functional>
#include <cmath>

namespace {
// Compatibility-profile state is required by the inherited Viewer too. Keep
// the incoming shader program, matrix mode, model-view stack and attributes.
class ModelDrawScope {
  GLint m_matrixMode            = GL_MODELVIEW;
  GLint m_program               = 0;
  QOpenGLFunctions *m_functions = nullptr;

public:
  explicit ModelDrawScope(bool clearDepth = true) {
    glGetIntegerv(GL_MATRIX_MODE, &m_matrixMode);
    glGetIntegerv(GL_CURRENT_PROGRAM, &m_program);
    m_functions = QOpenGLContext::currentContext()->functions();
    m_functions->glUseProgram(0);
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);
    glDisable(GL_CULL_FACE);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_FOG);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthRange(0.0, 1.0);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LEQUAL);
    glClearDepth(1.0);
    // Drawing columns use painter order. Models share a single depth
    // range and buffer across all callbacks in this paint.
    if (clearDepth) glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_BLEND);
    m_functions->glBlendEquation(GL_FUNC_ADD);
    m_functions->glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA,
                                     GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  }
  ~ModelDrawScope() {
    glPopMatrix();
    glMatrixMode(m_matrixMode);
    glPopAttrib();
    m_functions->glUseProgram(m_program);
  }
};

void drawBatch(const ModelViewer::Batch &batch, double depthCenter,
               double depthScale, bool ordered) {
  using Vertex = ModelViewer::Batch::Vertex;
  static_assert(offsetof(Vertex, position) == 4, "GL_C4UB_V3F packing");
  glTranslated(0, 0, (batch.center - depthCenter) * depthScale);
  glScaled(1, 1, depthScale);
  glPolygonMode(GL_FRONT_AND_BACK, batch.wireframe ? GL_LINE : GL_FILL);
  glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT);
  QOpenGLContext::currentContext()->functions()->glBindBuffer(GL_ARRAY_BUFFER,
                                                              0);
  glInterleavedArrays(GL_C4UB_V3F, sizeof(Vertex), batch.vertices.data());
  ::glDrawArrays(GL_TRIANGLES, 0, GLsizei(batch.opaqueVertices));
  // The camera stack must finish this column before a higher drawing can
  // paint over it. Its translucent tail is already sorted in the batch.
  if (ordered && batch.opaqueVertices < batch.vertices.size()) {
    glDepthMask(GL_FALSE);
    ::glDrawArrays(GL_TRIANGLES, GLint(batch.opaqueVertices),
                   GLsizei(batch.vertices.size() - batch.opaqueVertices));
  }
  glPopClientAttrib();
}
}  // namespace

HybridSceneViewer::HybridSceneViewer(ImageUtils::FullScreenWidget *parent)
    : SceneViewer(parent) {
  setProperty("ot3dHybridViewer", true);
  m_liveStatus = new QLabel(this);
  m_liveStatus->setAttribute(Qt::WA_TransparentForMouseEvents);
  m_liveStatus->setStyleSheet(
      "QLabel { background: rgba(25,25,25,200); color: #eee; padding: 4px; }");
  m_liveStatus->move(8, 8);
  m_liveStatus->hide();
  m_liveGpu.reset(new otglb::LiveGpu);
  m_liveController.reset(new LiveRenderController(this));
  m_liveController->completed =
      [this](std::shared_ptr<const otglb::LiveFrame> frame,
             const QString &error) {
        if (!m_liveRender) return;
        if (frame) {
          for (const auto &warning : frame->warnings)
            reportDiagnostic(QString::fromStdString(warning));
          m_liveFrame  = std::move(frame);
          m_liveFailed = false;
        }
        if (!error.isEmpty()) {
          m_liveFailed = true;
          reportDiagnostic(error);
        }
        if (!error.isEmpty()) setLiveStatus(error);
        update();
      };
  auto *app  = TApp::instance();
  auto dirty = [this] { invalidateLive(); };
  connect(app->getCurrentScene(), &TSceneHandle::sceneChanged, this, dirty);
  connect(app->getCurrentScene(), &TSceneHandle::sceneSwitched, this, [this] {
    m_modelBatches.clear();
    m_liveFrame.reset();
    invalidateLive();
  });
  connect(app->getCurrentFrame(), &TFrameHandle::frameSwitched, this, dirty);
  connect(app->getCurrentFx(), &TFxHandle::fxChanged, this, dirty);
  connect(app->getCurrentFx(), &TFxHandle::fxSwitched, this, dirty);
  connect(app->getCurrentObject(), &TObjectHandle::objectChanged, this,
          [this](bool dragging) {
            // Show intermediate transforms during a drag. Superseding every
            // in-flight snapshot can leave the displayed model stationary.
            invalidateLive(!dragging);
          });
  connect(app->getCurrentXsheet(), &TXsheetHandle::xsheetChanged, this, dirty);
  connect(app->getCurrentXsheet(), &TXsheetHandle::xsheetSwitched, this,
          [this] {
            m_modelBatches.clear();
            m_liveFrame.reset();
            invalidateLive();
          });
  connect(app->getCurrentLevel(), &TXshLevelHandle::xshLevelChanged, this,
          dirty);
  connect(app->getPaletteController()->getCurrentLevelPalette(),
          &TPaletteHandle::colorStyleChanged, this, dirty);
  connect(app->getPaletteController()->getCurrentLevelPalette(),
          &TPaletteHandle::paletteChanged, this, dirty);
}
void HybridSceneViewer::initializeGL() {
  SceneViewer::initializeGL();
  disconnect(m_liveContextConnection);
  m_liveContextConnection = connect(
      context(), &QOpenGLContext::aboutToBeDestroyed, this,
      [this] { releaseLiveGpu(); }, Qt::DirectConnection);
}
HybridSceneViewer::~HybridSceneViewer() {
  auto *app = TApp::instance();
  if (app->getActiveViewer() == this) app->setActiveViewer(nullptr);
  disconnect(m_liveContextConnection);
  releaseLiveGpu();
}
void HybridSceneViewer::releaseLiveGpu() {
  if (!context()) return;
  makeCurrent();
  m_liveGpu->release();
  doneCurrent();
}
void HybridSceneViewer::invalidateLive(bool cancelPreparation) {
  m_editGeometry.reset();
  m_editRoot   = nullptr;
  m_liveDirty  = true;
  m_liveFailed = false;
  if (cancelPreparation) m_liveController->invalidate();
  update();
}
void HybridSceneViewer::setLiveStatus(const QString &message) {
  if (m_liveStatus->text() == message) return;
  m_liveStatus->setText(message);
  m_liveStatus->adjustSize();
}
void HybridSceneViewer::setLiveRenderEnabled(bool enabled) {
  if (m_liveRender == enabled) return;
  m_liveRender = enabled;
  if (!enabled) m_liveStatus->hide();
  if (!enabled) {
    m_liveController->invalidate();
    m_liveFrame.reset();
  } else {
    enablePreview(NO_PREVIEW);
    invalidateLive();
  }
  emit liveRenderToggled(enabled);
  update();
}
bool HybridSceneViewer::drawLive() {
  m_liveStatus->show();
  auto *app = TApp::instance();
  if (isPreviewEnabled() || is3DView() || m_drawEditingLevel ||
      m_drawCameraTest ||
      app->getCurrentScene()->getScene()->getChildStack()->getAncestorCount() >
          0) {
    if (!m_livePaused) {
      m_livePaused = true;
      invalidateLive();
    }
    setLiveStatus(isPreviewEnabled()
                      ? tr("Live Render paused — Preview is on")
                      : tr("Live Render paused — return to scene camera view"));
    return false;
  }
  m_livePaused = false;
  if (m_liveDirty || m_liveController->busy())
    setLiveStatus(tr("Live Render — updating"));
  if (m_liveDirty && !m_liveController->busy()) {
    m_liveDirty = false;
    try {
      auto *scene     = app->getCurrentScene()->getScene();
      auto *xsheet    = app->getCurrentXsheet()->getXsheet();
      const int frame = app->getCurrentFrame()->getFrame();
      auto *output    = xsheet->getFxDag()->getOutputFx(0);
      TFxP root       = output && output->getInputPortCount()
                            ? output->getInputPort(0)->getFx()
                            : nullptr;
      if (!root) root = xsheet->getFxDag()->getXsheetFx();
      // Stage-image coordinates match the ordinary camera-view transform.
      auto snapshot =
          buildSceneFx(scene, frame, xsheet, root, BSFX_COLUMN_TR, false);
      TRenderSettings settings =
          scene->getProperties()->getPreviewProperties()->getRenderSettings();
      settings.m_bpp              = 128;
      settings.m_linearColorSpace = true;
      m_liveController->prepare(snapshot ? snapshot->clone(true) : TFxP(),
                                frame, settings);
    } catch (const TException &e) {
      m_liveFailed = true;
      setLiveStatus(QString::fromStdWString(e.getMessage()));
    } catch (const std::exception &e) {
      m_liveFailed = true;
      setLiveStatus(QString::fromUtf8(e.what()));
    }
  }
  if (!m_liveFrame || m_liveFailed) return false;
  QMatrix4x4 matrix;
  const auto a = getViewMatrix();
  matrix(0, 0) = float(2 * a.a11 / width());
  matrix(0, 1) = float(2 * a.a12 / width());
  matrix(0, 3) = float(2 * a.a13 / width());
  matrix(1, 0) = float(2 * a.a21 / height());
  matrix(1, 1) = float(2 * a.a22 / height());
  matrix(1, 3) = float(2 * a.a23 / height());
  QString error;
  ModelDrawScope scope;
  if (m_liveGpu->draw(m_liveFrame, matrix, width(), height(), error)) {
    if (!m_liveDirty && !m_liveController->busy())
      setLiveStatus(tr("Live Render — GPU"));
    return true;
  }
  m_liveFailed = true;
  setLiveStatus(error);
  reportDiagnostic(error);
  return false;
}

void HybridSceneViewer::reportDiagnostic(const QString &message) {
  if (m_reportedDiagnostics.contains(message)) return;
  if (m_reportedDiagnostics.size() < 64) {
    m_reportedDiagnostics.insert(message);
    qWarning().noquote() << "OT3D Viewer:" << message;
  }
  setToolTip(message);
}

void HybridSceneViewer::drawScene() {
  auto *app       = TApp::instance();
  TXsheet *xsheet = app->getCurrentXsheet()->getXsheet();
  const int frame = app->getCurrentFrame()->getFrame();

  const bool view3D = is3DView();
  const bool skipModels = !xsheet || m_drawEditingLevel || m_drawCameraTest ||
                          isPreviewEnabled() || isScenePicking();
  // Only the regular camera view has a single top-level column stack.
  const bool inStack =
      !skipModels && !m_liveRender && !view3D &&
      app->getCurrentScene()->getScene()->getChildStack()->getAncestorCount() ==
          0;
  if (!inStack) SceneViewer::drawScene();
  if (m_liveRender && !isScenePicking() && drawLive()) return;
  if (isPreviewEnabled() && !m_liveRender) m_liveStatus->hide();
  if (skipModels) return;

  const auto &plastic = visualSettings().m_plasticVisualSettings;
  const auto *tool    = app->getCurrentTool()->getTool();
  // The control point editor authors model and Action coordinates before
  // rigging. Display the same coordinates while that tool owns the column.
  const int editingPoints =
      tool && tool->isEnabled() && tool->getName() == T_ControlPointEditor
          ? app->getCurrentColumn()->getColumnIndex()
          : -1;

  struct Item {
    std::shared_ptr<const otglb::ViewerGeometry> geometry;
    TAffine placement;
    double z       = 0;
    double opacity = 1;
    const otglb::RenderScene *source = nullptr;
    std::array<float, 4> colorScale{{0, 0, 0, 1}};
    std::size_t sourceStride = 1;
    int column               = -1;
    std::shared_ptr<const ModelViewer::Batch> batch;
  };
  std::vector<Item> items;
  // Retain only this paint's visible batches. Changes to a drawing level
  // need not evict the sampled geometry on another column.
  decltype(m_modelBatches) previous;
  previous.swap(m_modelBatches);
  std::size_t triangles = 0;
  double farDepth       = std::numeric_limits<double>::infinity();
  double nearDepth      = -farDepth;
  bool hasUnprojectedFx = false;
  // Selecting a merge (or its downstream 3D controller) displays the FX
  // group's geometry, replacing its original columns rather than overdrawing
  // their base poses. Geometry queries never evaluate raster inputs.
  std::set<int> groupedColumns;
  if (editingPoints >= 0 && !m_liveRender) m_liveStatus->hide();
  if (editingPoints < 0) {
    auto *root = app->getCurrentFx()->getFx();
    std::set<TFx *> visited;
    bool hasGroup                      = false;
    std::function<void(TFx *)> inspect = [&](TFx *fx) {
      if (!fx || !visited.insert(fx).second) return;
      if (visited.size() > 10000)
        throw std::runtime_error("3D group exceeds 10000 FX nodes");
      hasGroup |= dynamic_cast<T3DRenderGroup *>(fx) != nullptr;
      if (auto *level = dynamic_cast<TLevelColumnFx *>(fx))
        if (level->getColumn())
          groupedColumns.insert(level->getColumn()->getIndex());
      const int inputs = dynamic_cast<T3DRenderGroup *>(fx)
                             ? fx->getInputPortCount()
                         : dynamic_cast<T3DRenderSource *>(fx)
                             ? std::min(1, fx->getInputPortCount())
                             : fx->getInputPortCount();
      for (int i = 0; i < inputs; ++i) inspect(fx->getInputPort(i)->getFx());
    };
    try {
      inspect(root);
      if (hasGroup && dynamic_cast<T3DRenderSource *>(root)) {
        if (m_editRoot != root || !m_editGeometry) {
          auto tree = buildSceneFx(app->getCurrentScene()->getScene(), frame,
                                   xsheet, TFxP(root), BSFX_NO_TR);
          const auto *source =
              dynamic_cast<T3DRenderSource *>(tree.getPointer());
          m_editGeometry =
              source ? source->get3DRenderGeometry(frame, nullptr) : nullptr;
          m_editRoot = root;
        }
        if (m_editGeometry) {
          const auto sources = otglb::depthSources(*m_editGeometry);
          std::size_t count  = 0;
          for (const auto &source : sources)
            count += source.scene->triangles.size();
          const bool boxes = count > 1000000;
          for (const auto &view : sources) {
            const auto &source    = *view.scene;
            const auto &placement = view.affine;
            const double determinant =
                placement[0] * placement[4] - placement[1] * placement[3];
            if (!std::isfinite(determinant))
              throw std::runtime_error("Invalid 3D group placement");
            if (std::abs(determinant) < 1e-12) continue;
            if (view3D && !source.unprojectPoint)
              throw std::runtime_error(
                  "This 3D source cannot provide editing geometry");
            auto filter = view.colorScale;
            for (int k = 0; k < 3; ++k)
              filter[k] =
                  1 - (1 - filter[k]) * (1 - m_editGeometry->colorScale[k]);
            filter[3] *= m_editGeometry->colorScale[3];
            if (boxes && source.worldBounds && source.projectTriangle) {
              // Large scenes keep every model visible as a placed bounding box.
              // Full geometry remains available to Preview/final rendering.
              auto geometry = std::make_shared<otglb::ViewerGeometry>();
              geometry->stageUnitsPerModelUnit = 1;
              geometry->wireframe              = true;
              const auto &b                    = *source.worldBounds;
              const otam::Vec3 corners[]       = {
                        {{b[0], b[1], b[2]}}, {{b[3], b[1], b[2]}},
                        {{b[3], b[4], b[2]}}, {{b[0], b[4], b[2]}},
                        {{b[0], b[1], b[5]}}, {{b[3], b[1], b[5]}},
                        {{b[3], b[4], b[5]}}, {{b[0], b[4], b[5]}}};
              const int faces[][3] = {{0, 1, 2}, {0, 2, 3}, {4, 5, 6},
                                      {4, 6, 7}, {0, 1, 5}, {0, 5, 4},
                                      {2, 3, 7}, {2, 7, 6}, {0, 3, 7},
                                      {0, 7, 4}, {1, 2, 6}, {1, 6, 5}};
              for (const auto &f : faces) {
                otglb::RenderScene::WorldTriangle triangle{
                    {corners[f[0]], corners[f[1]], corners[f[2]]}};
                if (view3D) {
                  for (auto &p : triangle)
                    if (source.placeWorldPoint)
                      p = source.placeWorldPoint(p, view.affine);
                  geometry->triangles.push_back(
                      {triangle, source.triangles.front().color});
                } else {
                  for (const auto &projected : source.projectTriangle(triangle))
                    geometry->triangles.push_back(
                        {{{{{projected.vertices[0].x, projected.vertices[0].y,
                             projected.vertices[0].depth}},
                           {{projected.vertices[1].x, projected.vertices[1].y,
                             projected.vertices[1].depth}},
                           {{projected.vertices[2].x, projected.vertices[2].y,
                             projected.vertices[2].depth}}}},
                         source.triangles.front().color});
                }
              }
              const auto &a = view.affine;
              items.push_back(
                  {geometry,
                   view3D ? TAffine()
                          : TAffine(a[0], a[1], a[2], a[3], a[4], a[5]),
                   0, filter[3]});
            } else {
              Item item;
              item.source     = &source;
              item.opacity    = filter[3];
              item.colorScale = filter;
              item.sourceStride =
                  boxes ? (source.triangles.size() + 9999) / 10000 : 1;
              const auto &a  = view.affine;
              item.placement = TAffine(a[0], a[1], a[2], a[3], a[4], a[5]);
              items.push_back(std::move(item));
            }
            if (!view3D) {
              if (boxes && items.back().geometry) {
                for (const auto &t : items.back().geometry->triangles)
                  for (const auto &p : t.vertices) {
                    farDepth  = std::min(farDepth, p[2]);
                    nearDepth = std::max(nearDepth, p[2]);
                  }
              } else
                for (const auto &t : source.triangles)
                  for (const auto &p : t.vertices) {
                    farDepth  = std::min(farDepth, p.depth);
                    nearDepth = std::max(nearDepth, p.depth);
                  }
            }
          }
          if (!m_liveRender) {
            setLiveStatus(
                tr("3D group: %1 models%2")
                    .arg(sources.size())
                    .arg(boxes ? tr(" — bounding boxes") : QString()));
            m_liveStatus->show();
          }
        } else
          groupedColumns.clear();
      } else {
        groupedColumns.clear();
        if (!m_liveRender) m_liveStatus->hide();
      }
    } catch (const std::exception &error) {
      groupedColumns.clear();
      items.clear();
      reportDiagnostic(QString::fromUtf8(error.what()));
    }
  }
  std::optional<AMModelCamera> projection;
  for (int i = 0; i < xsheet->getColumnCount(); ++i) {
    if (groupedColumns.count(i)) continue;
    auto *column = xsheet->getColumn(i);
    if (!column || !column->isCamstandVisible() ||
        xsheet->getCell(frame, i).isEmpty() || column->getOpacity() == 0)
      continue;
    const auto cell = xsheet->getCell(frame, i);
    if (isNativeModelLevel(cell.m_level->getType())) {
      try {
        const bool applyPlastic = plastic.m_applyPlasticDeformation &&
                                  plastic.m_showOriginalColumn != column &&
                                  i != editingPoints;
        const bool applyNativeBones =
            i != editingPoints && plastic.m_showOriginalColumn != column;
        const auto source =
            nativeModelSource(xsheet, i, frame, applyPlastic, applyNativeBones);
        if (!source.am && !source.glb) continue;
        if (!view3D && !projection) projection = amModelCamera(xsheet, frame);
        const std::size_t budget =
            triangles < 1000000 ? 1000000 - triangles : 0;
        const auto alpha = column->getOpacity();
        auto old         = previous.find(i);
        auto batch = old == previous.end() ? nullptr : std::move(old->second);
        if (!batch || !batch->matches(source, projection, alpha,
                                      m_modelWireframe, budget)) {
          batch = std::make_shared<ModelViewer::Batch>(
              source, projection, alpha, m_modelWireframe, budget);
          for (const auto &warning :
               source.am ? source.am->warnings : source.glb->warnings)
            reportDiagnostic(QString::fromStdString(warning));
          if (batch->boundsOnly)
            reportDiagnostic(
                tr("Large 3D scene: extra models use wireframe bounds."));
        }
        m_modelBatches.emplace(i, batch);
        if (batch->vertices.empty()) continue;
        if (!view3D) {
          farDepth  = std::min(farDepth, batch->farDepth);
          nearDepth = std::max(nearDepth, batch->nearDepth);
        }
        triangles += batch->vertices.size() / 3;
        Item item;
        item.column = i;
        item.batch  = std::move(batch);
        items.push_back(std::move(item));
      } catch (const std::exception &error) {
        reportDiagnostic(QString::fromUtf8(error.what()));
      }
      continue;
    }
    auto *zerary = column->getZeraryFxColumn();
    if (!zerary) continue;
    auto *source = dynamic_cast<T3DViewerSource *>(
        zerary->getZeraryColumnFx()->getZeraryFx());
    if (!source) continue;
    try {
      auto geometry = source->get3DViewerGeometry(frame);
      if (!geometry) continue;
      for (const auto &warning : geometry->warnings)
        reportDiagnostic(QString::fromStdString(warning));
      if (geometry->triangles.empty()) continue;
      if (triangles >= 1000000 ||
          geometry->triangles.size() > 1000000 - triangles) {
        geometry = ModelViewer::viewerBounds(*geometry,
                                             geometry->stageUnitsPerModelUnit);
        reportDiagnostic(
            tr("Large 3D scene: extra models use wireframe bounds."));
      }
      auto *object      = xsheet->getStageObject(TStageObjectId::ColumnId(i));
      TAffine placement = object->getPlacement(frame);
      if (!view3D) {
        auto *camera = xsheet->getStageObject(
            xsheet->getStageObjectTree()->getCurrentCameraId());
        if (!TStageObject::perspective(
                placement, camera->getPlacement(frame), camera->getZ(frame),
                object->getPlacement(frame), object->getZ(frame),
                object->getGlobalNoScaleZ()))
          continue;
      }
      triangles += geometry->triangles.size();
      hasUnprojectedFx = true;
      items.push_back({geometry, placement, object->getZ(frame),
                       column->getOpacity() / 255.0});
      items.back().column = i;
    } catch (const std::exception &error) {
      reportDiagnostic(QString::fromUtf8(error.what()));
    }
  }
  // A selected 3D group is a single FX result without an Xsheet column.
  const bool ordered =
      inStack && !items.empty() &&
      std::all_of(items.begin(), items.end(),
                  [](const Item &item) { return item.column >= 0; });
  if (inStack && !ordered) SceneViewer::drawScene();
  if (items.empty()) return;

  // Camera-projected native meshes store reciprocal depth, which can span
  // a tiny fraction of the Viewer depth buffer. Spread those values out with
  // one affine map so thin layers keep their order and interpolate correctly.
  const double depthSpan   = nearDepth - farDepth;
  const bool spreadDepth   = !view3D && !hasUnprojectedFx && depthSpan > 0;
  const double depthCenter = spreadDepth ? (farDepth + nearDepth) * 0.5 : 0;
  const double depthScale =
      spreadDepth ? 2000.0 / std::max(depthSpan, 1e-6) : 1;

  const auto drawItem = [&](const Item &item) {
    glPushMatrix();
    if (!view3D) tglMultMatrix(getViewMatrix());
    if (view3D) glTranslated(0, 0, item.z);
    tglMultMatrix(item.placement);
    if (item.batch) {
      drawBatch(*item.batch, depthCenter, depthScale, ordered);
      glPopMatrix();
      return;
    }
    if (item.source) {
      const auto &source = *item.source;
      // Group placement is a screen affine; apply it at the original depth
      // before drawing unprojected geometry in the orbiting 3D Viewer.
      if (view3D) {
        // The common draw setup already multiplied the screen affine; undo it.
        tglMultMatrix(item.placement.inv());
      }
      glPolygonMode(GL_FRONT_AND_BACK,
                    (m_modelWireframe || source.wireframe) ? GL_LINE : GL_FILL);
      glBegin(GL_TRIANGLES);
      for (std::size_t i = 0; i < source.triangles.size();
           i += item.sourceStride) {
        const auto &triangle = source.triangles[i];
        const auto &f        = item.colorScale;
        glColor4f((1 - f[0]) * triangle.color[0] + f[0],
                  (1 - f[1]) * triangle.color[1] + f[1],
                  (1 - f[2]) * triangle.color[2] + f[2], float(item.opacity));
        for (const auto &v : triangle.vertices) {
          if (view3D) {
            auto point    = source.unprojectPoint(v);
            const auto &a = item.placement;
            if (source.placeWorldPoint)
              point = source.placeWorldPoint(
                  point, {{a.a11, a.a12, a.a13, a.a21, a.a22, a.a23}});
            glVertex3d(point[0] * source.viewerUnitsPerWorldUnit,
                       point[1] * source.viewerUnitsPerWorldUnit,
                       point[2] * source.viewerUnitsPerWorldUnit);
          } else
            glVertex3d(
                v.x, v.y,
                spreadDepth ? (v.depth - depthCenter) * depthScale : v.depth);
        }
      }
      glEnd();
      glPopMatrix();
      return;
    }
    const double units = item.geometry->stageUnitsPerModelUnit;
    glScaled(units, units, units);
    glPolygonMode(
        GL_FRONT_AND_BACK,
        (m_modelWireframe || item.geometry->wireframe) ? GL_LINE : GL_FILL);
    glBegin(GL_TRIANGLES);
    for (const auto &triangle : item.geometry->triangles) {
      glColor4f(triangle.color[0], triangle.color[1], triangle.color[2],
                float(item.opacity));
      for (const auto &p : triangle.vertices) {
        if (spreadDepth)
          glVertex3d(p[0], p[1], (p[2] - depthCenter) * depthScale);
        else
          glVertex3dv(p.data());
      }
    }
    glEnd();
    glPopMatrix();
  };
  if (ordered) {
    ColumnDrawers drawers;
    bool first = true;
    for (const auto &item : items) {
      drawers.emplace(item.column, [&, current = &item] {
        ModelDrawScope scope(first);
        first = false;
        drawItem(*current);
      });
    }
    drawSceneWithColumns(drawers);
  } else {
    ModelDrawScope scope;
    for (const auto &item : items) drawItem(item);
    // The orbiting Viewer and unstacked geometry share one depth pass.
    // Restore each batch's local Z origin before comparing eye-space depths.
    struct Translucent {
      const ModelViewer::Batch::Vertex *vertices;
      double center, depth;
    };
    std::vector<Translucent> translucent;
    GLdouble view[16]{};
    for (const auto &item : items) {
      if (!item.batch) continue;
      const auto &batch = *item.batch;
      if (batch.opaqueVertices == batch.vertices.size()) continue;
      if (translucent.empty()) glGetDoublev(GL_MODELVIEW_MATRIX, view);
      for (auto i = batch.opaqueVertices; i < batch.vertices.size(); i += 3) {
        const auto *vertices = &batch.vertices[i];
        double depth         = 0;
        for (int j = 0; j < 3; ++j) {
          const auto &p = vertices[j].position;
          depth += view[2] * p[0] + view[6] * p[1] +
                   view[10] * (p[2] + batch.center);
        }
        translucent.push_back({vertices, batch.center, depth});
      }
    }
    if (translucent.empty()) return;
    std::stable_sort(translucent.begin(), translucent.end(),
                     [](const Translucent &a, const Translucent &b) {
                       return a.depth < b.depth;
                     });
    if (!view3D) tglMultMatrix(getViewMatrix());
    glDepthMask(GL_FALSE);
    glPolygonMode(GL_FRONT_AND_BACK, m_modelWireframe ? GL_LINE : GL_FILL);
    glBegin(GL_TRIANGLES);
    for (const auto &entry : translucent) {
      glColor4ubv(entry.vertices->rgba.data());
      const double offset = (entry.center - depthCenter) * depthScale;
      for (int j = 0; j < 3; ++j) {
        const auto &p = entry.vertices[j].position;
        glVertex3d(p[0], p[1], p[2] * depthScale + offset);
      }
    }
    glEnd();
  }
}

namespace {
class Frame3DCameraUndo final : public TUndo {
  std::array<TDoubleParamP, 3> m_params, m_before, m_after;
  void restore(const std::array<TDoubleParamP, 3> &values) const {
    for (int k = 0; k < 3; ++k) m_params[k]->copy(values[k].getPointer());
    auto *app = TApp::instance();
    app->getCurrentObject()->notifyObjectIdChanged(false);
    app->getCurrentXsheet()->notifyXsheetChanged();
    app->getCurrentScene()->setDirtyFlag(true);
  }

public:
  Frame3DCameraUndo(TStageObject *camera, double frame,
                    const otam::Vec3 &delta) {
    const TStageObject::Channel channels[] = {
        TStageObject::T_X, TStageObject::T_Y, TStageObject::T_Z};
    for (int k = 0; k < 3; ++k) {
      m_params[k] = camera->getParam(channels[k]);
      m_before[k] = static_cast<TDoubleParam *>(m_params[k]->clone());
      m_after[k]  = static_cast<TDoubleParam *>(m_params[k]->clone());
      m_after[k]->setValue(frame, m_params[k]->getValue(frame) + delta[k]);
    }
  }
  void undo() const override { restore(m_before); }
  void redo() const override { restore(m_after); }
  int getSize() const override { return sizeof(*this); }
  QString getHistoryString() override {
    return QObject::tr("Frame 3D Group with Camera");
  }
};
}  // namespace

void HybridSceneViewer::frame3DGroupWithCamera() {
  auto *app   = TApp::instance();
  auto *sheet = app->getCurrentXsheet()->getXsheet();
  if (!sheet || app->getCurrentFrame()->isEditingLevel()) return;
  try {
    const int frame = app->getCurrentFrame()->getFrame();
    std::optional<std::array<double, 6>> bounds;
    auto *root = app->getCurrentFx()->getFx();
    if (m_editRoot == root && m_editGeometry)
      bounds = m_editGeometry->worldBounds;
    if (!bounds && root && dynamic_cast<T3DRenderSource *>(root)) {
      auto tree = buildSceneFx(app->getCurrentScene()->getScene(), frame, sheet,
                               TFxP(root), BSFX_NO_TR);
      const auto *source = dynamic_cast<T3DRenderSource *>(tree.getPointer());
      const auto scene =
          source ? source->get3DRenderGeometry(frame, nullptr) : nullptr;
      if (scene) bounds = scene->worldBounds;
    }
    if (!bounds) {
      for (int i = 0; i < sheet->getColumnCount(); ++i) {
        auto *column    = sheet->getColumn(i);
        const auto cell = sheet->getCell(frame, i);
        if (!column || !column->isCamstandVisible() || cell.isEmpty() ||
            !isNativeModelLevel(cell.m_level->getType()))
          continue;
        const auto mesh = prepareNativeModelGeometry(sheet, i, frame, false);
        if (!mesh) continue;
        for (const auto &triangle : mesh->triangles)
          for (const auto &p : triangle.vertices) {
            if (!bounds) bounds = {{p[0], p[1], p[2], p[0], p[1], p[2]}};
            for (int k = 0; k < 3; ++k) {
              (*bounds)[k]     = std::min((*bounds)[k], p[k]);
              (*bounds)[k + 3] = std::max((*bounds)[k + 3], p[k]);
            }
          }
      }
    }
    if (!bounds) throw std::runtime_error("No native 3D model bounds to frame");
    auto *tree        = sheet->getStageObjectTree();
    auto *camera      = sheet->getStageObject(tree->getCurrentCameraId());
    const auto size   = tree->getCurrentCamera()->getSize();
    const auto pose   = amModelCamera(sheet, frame).pose;
    const auto offset = otam::cameraFrameOffset(
        *bounds, pose, size.lx * Stage::inch, size.ly * Stage::inch);
    const auto next = otam::transform(pose, offset);
    const otam::Vec3 current{{pose[3], pose[7], pose[11]}};
    const auto parentId = camera->getParent();
    const auto parent =
        parentId == TStageObjectId::NoneId
            ? otam::identity()
            : sheet->getStageObject(parentId)->getAMPlacement(frame);
    const auto inverse = otam::inverse(parent);
    const auto a       = otam::transform(inverse, next),
               b       = otam::transform(inverse, current);
    const otam::Vec3 delta{{(a[0] - b[0]) / Stage::inch,
                            (a[1] - b[1]) / Stage::inch, a[2] - b[2]}};
    if (1000 + camera->getZ(frame) + delta[2] <= 0)
      throw std::runtime_error(
          "This camera rig cannot frame the group while remaining in front of "
          "the table plane");
    auto undo = std::make_unique<Frame3DCameraUndo>(camera, frame, delta);
    undo->redo();
    TUndoManager::manager()->add(undo.release());
    fitToCamera();
  } catch (const TException &e) {
    reportDiagnostic(QString::fromStdWString(e.getMessage()));
  } catch (const std::exception &e) {
    reportDiagnostic(QString::fromUtf8(e.what()));
  }
}

namespace {
class Frame3DGroupCommand final : public MenuItemHandler {
public:
  Frame3DGroupCommand() : MenuItemHandler(MI_Frame3DGroupCamera) {}
  void execute() override {
    if (auto *viewer = dynamic_cast<HybridSceneViewer *>(
            TApp::instance()->getActiveViewer()))
      viewer->frame3DGroupWithCamera();
  }
} frame3DGroupCommand;
class Wireframe3DCommand final : public MenuItemHandler {
public:
  Wireframe3DCommand() : MenuItemHandler(MI_3DWireframe) {}
  void execute() override {
    if (auto *viewer = dynamic_cast<HybridSceneViewer *>(
            TApp::instance()->getActiveViewer()))
      viewer->set3DWireframeEnabled(!viewer->is3DWireframeEnabled());
  }
} wireframe3DCommand;
class LiveRenderCommand final : public MenuItemHandler {
public:
  LiveRenderCommand() : MenuItemHandler(MI_LiveRender) {}
  void execute() override {
    auto *viewer =
        dynamic_cast<HybridSceneViewer *>(TApp::instance()->getActiveViewer());
    if (viewer) viewer->setLiveRenderEnabled(!viewer->isLiveRenderEnabled());
  }
} liveRenderCommand;
}  // namespace
