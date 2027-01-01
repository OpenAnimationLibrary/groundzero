#include "visuallutgrid.h"

#include "floatingpanelcommand.h"
#include "menubarcommandids.h"
#include "pane.h"
#include "tapp.h"
#include "tdoubleparam.h"
#include <QDir>
#include "toutputproperties.h"
#include "tparamcontainer.h"
#include "traster.h"
#include "trenderer.h"
#include "trenderscale.h"
#include "toonz/fxdag.h"
#include "toonz/scenefx.h"
#include "toonz/sceneproperties.h"
#include "toonz/sceneresources.h"
#include "toonz/tcamera.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/tframehandle.h"
#include "toonz/tfxhandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelhandle.h"
#include "toonzqt/paramfield.h"
#include "toonzqt/uitranslations.h"

#include <QFileDialog>
#include <QPointer>
#include <QThread>
#include <QTimer>

#include <memory>

namespace {

TFx *selectedBake() {
  auto *app   = TApp::instance();
  auto *sheet = app->getCurrentXsheet()->getXsheet();
  auto *fx    = app->getCurrentFx()->getFx();
  if (!sheet || !fx || !sheet->getFxDag()->getInternalFxs()->containsFx(fx) ||
      fx->getFxType() != "STD_lut3DBakeFx")
    return nullptr;
  return fx;
}

// One render port per capture. Keep the scene and sheet alive even if the
// panel is closed or the scene changes before the renderer retires its graph.
class InputCapture final : public QObject, public TRenderPort {
  std::shared_ptr<void> m_scene;
  TXsheetP m_sheet;
  TRenderer m_renderer{1};
  QImage m_image;

public:
  std::function<void(const QImage &)> ready;

  InputCapture(TSceneHandle *scene, TXsheet *sheet)
      : m_scene(scene->retainScene()), m_sheet(sheet) {
    m_renderer.enablePrecomputing(false);
    m_renderer.addPort(this);
  }

  ~InputCapture() override { m_renderer.removePort(this); }

  bool start(ToonzScene *scene, int frame, TFx *source) {
    auto *camera = m_sheet->getStageObjectTree()->getCurrentPreviewCamera();
    if (!camera || frame < 0) return false;
    const auto res = camera->getRes();
    if (res.lx <= 0 || res.ly <= 0) return false;
    const double shrink = qMax(1.0, qMax(res.lx, res.ly) / 384.0);
    setRenderArea(TRectD(TPointD(-0.5 * res.lx, -0.5 * res.ly),
                         TDimensionD(TRenderScale::length(res.lx, shrink),
                                     TRenderScale::length(res.ly, shrink))));
    TRenderSettings settings =
        scene->getProperties()->getPreviewProperties()->getRenderSettings();
    settings.m_bpp              = 32;
    settings.m_linearColorSpace = false;
    settings.m_stereoscopic     = false;
    settings.m_fieldPrevalence  = TRenderSettings::NoField;
    settings.m_shrinkX = settings.m_shrinkY = shrink;
    TFxPair root;
    root.m_frameA =
        buildSceneFx(scene, frame, m_sheet.getPointer(), TFxP(source),
                     BSFX_DEFAULT_TR, true, -1, shrink);
    if (!root.m_frameA) return false;
    return m_renderer.startRendering(frame, settings, root) !=
           static_cast<unsigned long>(-1);
  }

  void onRenderRasterCompleted(const RenderData &data) override {
    TRaster32P raster = data.m_rasA;
    if (!raster) return;
    // The renderer reuses its rasters. Copy before returning from the callback.
    QImage image(raster->getLx(), raster->getLy(),
                 QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) return;
    raster->lock();
    for (int y = 0; y < image.height(); ++y) {
      const auto *pixel = raster->pixels(y);
      auto *row =
          reinterpret_cast<QRgb *>(image.scanLine(image.height() - y - 1));
      for (int x = 0; x < image.width(); ++x, ++pixel)
        row[x] = qRgba(pixel->r, pixel->g, pixel->b, pixel->m);
    }
    raster->unlock();
    m_image = image;
  }

  void onRenderFinished(bool canceled) override {
    // Let TRenderer finish its main-thread callbacks before releasing the port.
    QTimer::singleShot(0, this, [this, canceled] {
      ready(canceled ? QImage() : m_image);
      deleteLater();
    });
  }
};

class VisualLutBrowser final : public QWidget {
  VisualLutGrid *m_grid;
  QLabel *m_status;
  QTimer m_timer;
  QImage m_source;
  QPointer<QThread> m_worker;
  bool m_busy        = false;
  bool m_pending     = false;
  bool m_sourceDirty = true;
  TFx *m_target = nullptr;  // Identity only. Always recheck the live selection.

  void schedule(bool newSource) {
    if (newSource) {
      m_sourceDirty = true;
      m_source      = QImage();
      m_target      = nullptr;
      m_grid->setActive(QString());
    }
    if (m_worker) m_worker->requestInterruption();
    m_pending = true;
    m_grid->display({});
    if (!isVisible()) return;
    m_status->setText(tr("Updating previews…"));
    m_timer.start();
  }

  void refresh() {
    if (m_busy || !m_pending || !isVisible()) return;
    m_pending   = false;
    auto *app   = TApp::instance();
    auto *scene = app->getCurrentScene()->getScene();
    auto *fx    = selectedBake();
    if (!scene || !fx || !fx->getInputPort(0)->getFx()) {
      m_status->setText(tr("Select a 3D LUT Bake FX with a connected Source."));
      return;
    }
    TFilePathParamP file = TParamP(fx->getParams()->getParam("lutFile"));
    m_grid->setActive(
        file && !file->getValue().empty()
            ? decodedFxPath(scene, TFilePath(file->getValue())).getQString()
            : QString());
    if (m_grid->paths().isEmpty()) {
      m_status->setText(
          tr("Choose multiple LUTs with Ctrl or Shift, or add a folder."));
      return;
    }
    if (!m_source.isNull() && fx == m_target) {
      grade();
      return;
    }

    m_sourceDirty = false;
    m_target      = fx;
    m_status->setText(tr("Rendering FX input…"));
    auto capture = std::make_unique<InputCapture>(
        app->getCurrentScene(), app->getCurrentXsheet()->getXsheet());
    capture->ready =
        [self = QPointer<VisualLutBrowser>(this)](const QImage &image) {
          if (!self) return;
          self->m_busy = false;
          if (!self->m_sourceDirty) self->m_source = image;
          if (self->m_pending)
            self->m_timer.start();
          else if (image.isNull())
            self->m_status->setText(
                tr("Could not render the FX input. Try Refresh."));
          else
            self->grade();
        };
    m_busy = true;
    try {
      if (capture->start(scene, app->getCurrentFrame()->getFrame(),
                         fx->getInputPort(0)->getFx())) {
        capture.release();  // Retires itself on render completion.
        return;
      }
    } catch (...) {
      // Graph construction can fail before a port receives any callbacks.
    }
    m_busy = false;
    m_status->setText(tr("Could not build the FX input. Try Refresh."));
  }

  void grade() {
    m_busy = true;
    m_status->setText(tr("Comparing LUTs…"));
    const int frame = TApp::instance()->getCurrentFrame()->getFrame();
    double strength = 1.0;
    if (m_grid->matchIntensity->isChecked()) {
      auto *fx = selectedBake();
      if (!fx || fx != m_target) {
        m_busy = false;
        schedule(true);
        return;
      }
      TDoubleParamP intensity =
          TParamP(fx->getParams()->getParam("globalIntensity"));
      if (intensity) strength = qBound(0.0, intensity->getValue(frame), 1.0);
    }
    using Results = QVector<LutComparison::Result>;
    auto results  = std::make_shared<Results>();
    // At most one batch per panel, with one pending refresh. The worker owns
    // only immutable input pixels and filenames, never the scene or widgets.
    auto *thread = QThread::create(
        [source = m_source, paths = m_grid->paths(), results, strength] {
          try {
            *results = LutComparison::compare(source, paths, strength);
          } catch (...) {
            results->clear();
          }
        });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    connect(thread, &QThread::finished, this, [this, results, strength, frame] {
      m_busy = false;
      if (m_pending) {
        m_timer.start();
        return;
      }
      m_grid->display(*results, m_source);
      if (results->isEmpty())
        m_status->setText(tr("Could not prepare previews. Try Refresh."));
      else
        m_status->setText((m_grid->matchIntensity->isChecked()
                               ? tr("Frame %1 · FX intensity %2%")
                               : tr("Frame %1 · Preview %2%"))
                              .arg(frame + 1)
                              .arg(strength * 100, 0, 'g', 4));
    });
    m_worker = thread;
    thread->start(QThread::LowPriority);
  }

  void apply(LutComparison::Result result) {
    auto *app   = TApp::instance();
    auto *scene = app->getCurrentScene()->getScene();
    auto *fx    = selectedBake();
    if (!scene || !fx || fx != m_target || m_busy || m_pending) return;
    if (!result.unchanged()) {
      schedule(false);
      return;
    }
    TFilePathParamP param = TParamP(fx->getParams()->getParam("lutFile"));
    if (!param) return;
    const TFilePath path(result.path);
    if (decodedFxPath(scene, TFilePath(param->getValue())) == path) {
      m_status->setText(tr("This LUT is already assigned."));
      return;
    }
    auto coded = scene->codeFilePath(path);
    if (coded.isAbsolute()) scene->codeFilePathWithSceneFolder(coded);
    FilePathParamField::commitPath(
        param, tr("LUT File"), app->getCurrentFx(),
        (decodedFxPath(scene, coded) == path ? coded : path).getQString());
    app->getCurrentScene()->setDirtyFlag(true);
    schedule(false);
  }

  void chooseFiles(bool append) {
    const auto paths = QFileDialog::getOpenFileNames(
        this, append ? tr("Add LUTs") : tr("Choose LUTs to Compare"), QString(),
        tr("3D LUT files (*.cube *.3dl *.CUBE *.3DL)"));
    if (paths.isEmpty()) return;
    if (append)
      m_grid->addFiles(paths);
    else
      m_grid->setFiles(paths);
  }

  void addFolder() {
    const auto folder =
        QFileDialog::getExistingDirectory(this, tr("Add LUT Folder"));
    if (folder.isEmpty()) return;
    QDir dir(folder);
    QStringList paths;
    for (const auto &name : dir.entryList(QStringList{"*.cube", "*.3dl"},
                                          QDir::Files | QDir::Readable,
                                          QDir::Name | QDir::IgnoreCase))
      paths.append(dir.absoluteFilePath(name));
    if (paths.isEmpty()) {
      m_status->setText(tr("No readable LUT files in this folder."));
      return;
    }
    m_grid->addFiles(paths);
  }

protected:
  void showEvent(QShowEvent *event) override {
    QWidget::showEvent(event);
    schedule(true);
  }

  void hideEvent(QHideEvent *event) override {
    QWidget::hideEvent(event);
    m_timer.stop();
    schedule(true);
  }

public:
  explicit VisualLutBrowser(QWidget *parent) : QWidget(parent) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(3, 3, 3, 3);
    layout->setSpacing(1);
    m_grid       = new VisualLutGrid(this);
    auto *choose = new QToolButton(this);
    choose->setText(tr("LUTs"));
    choose->setPopupMode(QToolButton::InstantPopup);
    auto *files = new QMenu(choose);
    choose->setMenu(files);
    connect(files->addAction(tr("Choose LUTs… (replace list)")),
            &QAction::triggered, this, [this] { chooseFiles(false); });
    connect(files->addAction(tr("Add LUTs…")), &QAction::triggered, this,
            [this] { chooseFiles(true); });
    connect(files->addAction(tr("Add Folder…")), &QAction::triggered, this,
            &VisualLutBrowser::addFolder);
    auto *reload = new QToolButton(this);
    reload->setText(tr("Refresh"));
    m_grid->toolbar->insertWidget(0, choose);
    m_grid->toolbar->addWidget(reload);
    layout->addWidget(m_grid, 1);
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    layout->addWidget(m_status);
    m_grid->changed   = [this] { schedule(false); };
    m_grid->applyLook = [this](const LutComparison::Result &result) {
      apply(result);
    };

    m_timer.setSingleShot(true);
    m_timer.setInterval(90);
    connect(&m_timer, &QTimer::timeout, this, &VisualLutBrowser::refresh);
    const auto dirty = [this] { schedule(true); };
    auto *app        = TApp::instance();
    connect(reload, &QToolButton::clicked, this, dirty);
    connect(app->getCurrentFrame(), &TFrameHandle::frameSwitched, this, dirty);
    connect(app->getCurrentFx(), &TFxHandle::fxSwitched, this, dirty);
    connect(app->getCurrentFx(), &TFxHandle::fxChanged, this, dirty);
    connect(app->getCurrentScene(), &TSceneHandle::sceneSwitched, this, dirty);
    connect(app->getCurrentScene(), &TSceneHandle::sceneChanged, this, dirty);
    connect(app->getCurrentXsheet(), &TXsheetHandle::xsheetSwitched, this,
            dirty);
    connect(app->getCurrentXsheet(), &TXsheetHandle::xsheetChanged, this,
            dirty);
    connect(app->getCurrentLevel(), &TXshLevelHandle::xshLevelChanged, this,
            dirty);
  }

  QSize sizeHint() const override { return QSize(680, 600); }
};

class VisualLutBrowserFactory final : public TPanelFactory {
public:
  VisualLutBrowserFactory() : TPanelFactory("VisualLutBrowser") {}
  void initialize(TPanel *panel) override {
    panel->setWidget(new VisualLutBrowser(panel));
    UiTranslations::setCaption(panel, "windowTitle",
                               QObject::tr("Visual LUT Browser"));
  }
} visualLutBrowserFactory;

OpenFloatingPanel openVisualLutBrowser(MI_OpenVisualLutBrowser,
                                       "VisualLutBrowser",
                                       QObject::tr("Visual LUT Browser"));
}  // namespace
