#include "otdevrecorder.h"

#include <QDynamicPropertyChangeEvent>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCursor>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QKeyEvent>
#include <QMainWindow>
#include <QMessageBox>
#include <QMouseEvent>
#include <QOpenGLWidget>
#include <QPainter>
#include <QPushButton>
#include <QRubberBand>
#include <QSettings>
#include <QScreen>
#include <QStorageInfo>
#include <QStyle>
#include <QStyleOptionFocusRect>
#include <QTemporaryFile>
#include <QToolButton>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
const QSize frameSize(1920, 1080);
constexpr int frameRate      = 12;
constexpr int clipFrames     = frameRate * 60 * 10;
constexpr int finishTimeout  = 15000;
constexpr qint64 diskReserve = 1024LL * 1024 * 1024;

// The application adapter supplies existing theme-aware icons. Keep the
// transport itself independent of application classes for the Qt-only tests.
class RecordButton final : public QToolButton {
public:
  explicit RecordButton(QWidget *parent) : QToolButton(parent) {
    setToolButtonStyle(Qt::ToolButtonIconOnly);
    setIconSize(QSize(16, 16));
    setFixedSize(36, 36);
    setFocusPolicy(Qt::StrongFocus);
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto group = isEnabled() ? QPalette::Active : QPalette::Disabled;
    painter.setPen(palette().color(group, QPalette::Mid));
    painter.setBrush(palette().color(group, isDown() ? QPalette::Midlight
                                            : underMouse() && isEnabled()
                                                ? QPalette::Light
                                                : QPalette::Button));
    painter.drawEllipse(QRectF(rect()).adjusted(1, 1, -1, -1));
    const QRect iconRect((width() - iconSize().width()) / 2,
                         (height() - iconSize().height()) / 2,
                         iconSize().width(), iconSize().height());
    icon().paint(&painter, iconRect, Qt::AlignCenter,
                 isEnabled() ? QIcon::Normal : QIcon::Disabled);
    if (hasFocus()) {
      QStyleOptionFocusRect focus;
      focus.initFrom(this);
      focus.rect = rect().adjusted(5, 5, -5, -5);
      style()->drawPrimitive(QStyle::PE_FrameFocusRect, &focus, &painter, this);
    }
  }
};

QIcon recordIcon() {
  QPixmap pixmap(64, 64);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(226, 0, 0));
  painter.drawEllipse(QRectF(8, 8, 48, 48));
  return QIcon(pixmap);
}

bool excluded(QWidget *widget) {
  return widget->property("otdevNoCapture").toBool() ||
         qobject_cast<QFileDialog *>(widget) ||
         widget->windowType() == Qt::SplashScreen;
}

bool ownedBy(QWidget *widget, QWidget *main) {
  for (QWidget *p = widget; p; p = p->parentWidget())
    if (p == main) return true;
  return false;
}

QImage widgetImage(QWidget *widget) {
  // Render only this application's widget backing content. Never use
  // QScreen::grabWindow, PrintWindow, BitBlt or a desktop/window capture
  // device.
  QImage image(widget->size(), QImage::Format_RGB32);
  image.fill(Qt::black);
  widget->render(&image);
  QPainter painter(&image);
  // Qt's QWidget::render does not supply QOpenGLWidget framebuffer contents.
  // Read each visible GL child directly and clip it against sibling widgets.
  for (auto *gl : widget->findChildren<QOpenGLWidget *>()) {
    if (gl->window() != widget || !gl->isVisibleTo(widget)) continue;
    const QPoint offset = gl->mapTo(widget, QPoint());
    painter.save();
    painter.setClipRegion(gl->visibleRegion().translated(offset));
    painter.drawImage(QRect(offset, gl->size()), gl->grabFramebuffer());
    painter.restore();
  }
  return image;
}

#ifdef Q_OS_WIN
void paintCursor(QPainter &painter, const QImage &frame,
                 const QList<QWidget *> &windows) {
  CURSORINFO cursor = {};
  cursor.cbSize     = sizeof(cursor);
  if (!GetCursorInfo(&cursor) || !(cursor.flags & CURSOR_SHOWING)) return;

  // Native hit testing reads only window metadata. A cursor over another
  // application, a native dialog, or a window frame is not part of the video.
  HWND under            = WindowFromPoint(cursor.ptScreenPos);
  auto *widget          = QWidget::find(WId(GetAncestor(under, GA_ROOT)));
  const QPoint position = QCursor::pos();  // Same logical coordinates as Qt UI.
  if (!widget || !windows.contains(widget) ||
      !widget->rect().contains(widget->mapFromGlobal(position)))
    return;

  ICONINFO icon = {};
  if (!GetIconInfo(cursor.hCursor, &icon)) return;
  BITMAP bitmap    = {};
  const bool valid = GetObject(icon.hbmColor ? icon.hbmColor : icon.hbmMask,
                               sizeof(bitmap), &bitmap) != 0;
  // Monochrome cursors store the AND and XOR masks one above the other.
  const int height = icon.hbmColor ? bitmap.bmHeight : bitmap.bmHeight / 2;
  if (icon.hbmColor) DeleteObject(icon.hbmColor);
  if (icon.hbmMask) DeleteObject(icon.hbmMask);
  if (!valid || bitmap.bmWidth <= 0 || height <= 0 || bitmap.bmWidth > 1024 ||
      height > 1024)
    return;

  // Cursor bitmap/hotspot sizes are native pixels. Convert through the hovered
  // window's DPI and the existing UI-to-video transform (including letterbox).
  const QTransform transform = painter.transform();
  const qreal sx             = transform.m11() / widget->devicePixelRatioF();
  const qreal sy             = transform.m22() / widget->devicePixelRatioF();
  const QPoint topLeft       = (transform.map(QPointF(position)) -
                          QPointF(icon.xHotspot * sx, icon.yHotspot * sy))
                             .toPoint();
  const QSize size(qMax(1, qRound(bitmap.bmWidth * sx)),
                   qMax(1, qRound(height * sy)));
  const QRect area = QRect(topLeft, size).intersected(frame.rect());
  if (area.isEmpty()) return;

  // Draw only into a memory bitmap seeded with our own composed frame. This
  // preserves alpha AND/XOR cursor shapes (e.g. I-beams) without screen reads.
  HDC dc = CreateCompatibleDC(nullptr);
  if (!dc) return;
  BITMAPINFO dib              = {};
  dib.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
  dib.bmiHeader.biWidth       = area.width();
  dib.bmiHeader.biHeight      = -area.height();
  dib.bmiHeader.biPlanes      = 1;
  dib.bmiHeader.biBitCount    = 32;
  dib.bmiHeader.biCompression = BI_RGB;
  void *pixels                = nullptr;
  HBITMAP image =
      CreateDIBSection(dc, &dib, DIB_RGB_COLORS, &pixels, nullptr, 0);
  if (image) {
    HGDIOBJ previous = SelectObject(dc, image);
    if (previous && previous != HGDI_ERROR) {
      QImage patch(static_cast<uchar *>(pixels), area.width(), area.height(),
                   QImage::Format_RGB32);
      patch.fill(Qt::black);
      {
        QPainter background(&patch);
        background.drawImage(-area.topLeft(), frame);
      }
      if (DrawIconEx(dc, topLeft.x() - area.x(), topLeft.y() - area.y(),
                     cursor.hCursor, size.width(), size.height(), 0, nullptr,
                     DI_NORMAL)) {
        GdiFlush();
        // GDI may clear alpha bytes; the recorded canvas is always opaque.
        for (int y = 0; y < patch.height(); ++y) {
          auto *row = reinterpret_cast<QRgb *>(patch.scanLine(y));
          for (int x = 0; x < patch.width(); ++x) row[x] |= 0xff000000;
        }
        QRegion clients;
        for (auto *window : windows)
          clients += QRect(window->mapToGlobal(QPoint()), window->size());
        painter.save();
        painter.resetTransform();
        painter.setClipRegion(transform.map(clients), Qt::IntersectClip);
        painter.drawImage(area.topLeft(), patch);
        painter.restore();
      }
      SelectObject(dc, previous);
    }
    DeleteObject(image);
  }
  DeleteDC(dc);
}
#endif
}  // namespace

QStringList OtDevRecorder::encoderArguments(const QSize &size,
                                            const QString &output) {
  // The minimal FFmpeg build disables external x86 assembly. Its default
  // scaler can still select an incompatible MMX filter layout, corrupting
  // chroma. Accurate rounding keeps the conversion consistent.
  return {"-hide_banner",
          "-loglevel",
          "error",
          "-nostdin",
          "-n",
          "-f",
          "rawvideo",
          "-pixel_format",
          "bgra",
          "-video_size",
          QString("%1x%2").arg(size.width()).arg(size.height()),
          "-framerate",
          QString::number(frameRate),
          "-i",
          "pipe:0",
          "-an",
          "-sws_flags",
          "bicubic+accurate_rnd",
          "-c:v",
          "libx264",
          "-preset",
          "ultrafast",
          "-tune",
          "zerolatency",
          "-crf",
          "18",
          "-profile:v",
          "baseline",
          "-level:v",
          "4.0",
          "-maxrate",
          "20M",
          "-bufsize",
          "20M",
          "-threads",
          "2",
          "-pix_fmt",
          "yuv420p",
          "-g",
          "24",
          "-flush_packets",
          "1",
          "-movflags",
          "+hybrid_fragmented+frag_keyframe+empty_moov+default_base_moof",
          output};
}

QImage OtDevRecorder::capture(QMainWindow *window, const QSize &size,
                              bool includeCursor, QWidget *regionWindow,
                              const QRect &region) {
  if (!regionWindow && !region.isNull()) return {};
  if (regionWindow &&
      (!regionWindow->isWindow() || !regionWindow->isVisible() ||
       regionWindow->isMinimized() || excluded(regionWindow) ||
       !ownedBy(regionWindow, window) ||
       region.intersected(regionWindow->rect()).isEmpty()))
    return {};
  QList<QWidget *> windows{window};
  QRect bounds =
      regionWindow
          ? QRect(regionWindow->mapToGlobal(region.topLeft()), region.size())
          : QRect(window->mapToGlobal(QPoint()), window->size());
  QWidget *active = QApplication::activeWindow();
  QWidget *popup  = QApplication::activePopupWidget();
  auto candidates = QApplication::topLevelWidgets();
#ifdef Q_OS_WIN
  // Preserve native top-level stacking order using handles, not screen pixels.
  candidates.clear();
  for (HWND handle = GetTopWindow(nullptr); handle;
       handle      = GetWindow(handle, GW_HWNDNEXT)) {
    QWidget *widget = QWidget::find(WId(handle));
    if (widget && widget->isWindow()) candidates.prepend(widget);
  }
#endif
  // Only Qt-owned windows in the main window's parent chain are composed.
  // Detached windows outside that chain are omitted, never desktop-captured.
  for (auto *widget : candidates) {
    if (widget == window || !widget->isVisible() || widget->isMinimized() ||
        excluded(widget) || !ownedBy(widget, window))
      continue;
    if (widget != active && widget != popup) windows.append(widget);
    if (!regionWindow)
      bounds |= QRect(widget->mapToGlobal(QPoint()), widget->size());
  }
  if (active && active != window && !excluded(active) &&
      ownedBy(active, window) && active->isVisible())
    windows.append(active);
  if (popup && popup != active && !excluded(popup) && ownedBy(popup, window) &&
      popup->isVisible())
    windows.append(popup);
  // Paint directly into a fixed, bounded canvas. Moving/resizing windows or
  // changing DPI cannot change raw-frame byte counts or expose desktop gaps.
  QImage frame(size, QImage::Format_RGB32);
  frame.fill(Qt::black);
  QPainter painter(&frame);
  const QSize fitted = bounds.size().scaled(size, Qt::KeepAspectRatio);
  painter.translate((size.width() - fitted.width()) / 2.0,
                    (size.height() - fitted.height()) / 2.0);
  painter.scale(double(fitted.width()) / bounds.width(),
                double(fitted.height()) / bounds.height());
  painter.translate(-bounds.topLeft());
  painter.setClipRect(bounds);
  if (regionWindow)
    painter.setClipRect(
        QRect(regionWindow->mapToGlobal(QPoint()), regionWindow->size()),
        Qt::IntersectClip);
  for (auto *widget : windows) {
    const QRect client(widget->mapToGlobal(QPoint()), widget->size());
    if (client.intersects(bounds))
      painter.drawImage(client, widgetImage(widget));
  }
#ifdef Q_OS_WIN
  if (includeCursor) paintCursor(painter, frame, windows);
#else
  Q_UNUSED(includeCursor);
#endif
  return frame;
}

OtDevRecorder::OtDevRecorder(QMainWindow *window,
                             const QString &preferencesPath,
                             const QString &portableRoot,
                             const QString &encoder)
    : QObject(window)
    , m_window(window)
    , m_preferencesPath(preferencesPath)
    , m_portableRoot(portableRoot)
    , m_encoderPath(encoder) {
  m_outputDir = QDir(portableRoot).filePath("recordings");
  m_panel     = new QDockWidget(tr("Screen Recorder"), window);
  m_panel->setObjectName("OtDevRecordingPanel");
  m_panel->setFeatures(QDockWidget::DockWidgetClosable |
                       QDockWidget::DockWidgetMovable |
                       QDockWidget::DockWidgetFloatable);
  qApp->installEventFilter(this);
  auto *body = new QWidget(m_panel);
  body->setObjectName("OtDevSessionRecorder");
  auto *layout = new QHBoxLayout(body);
  layout->setContentsMargins(8, 6, 8, 6);
  layout->setSpacing(8);
  m_start = new QAction(tr("Start Recording"), body);
  m_start->setObjectName("OtDevRecordStart");
  m_pause = new QAction(tr("Pause"), body);
  m_pause->setObjectName("OtDevRecordPause");
  m_stop = new QAction(tr("Stop Recording"), body);
  m_stop->setObjectName("OtDevRecordStop");
  m_selectRegion = new QAction(tr("Select Region..."), body);
  m_selectRegion->setObjectName("OtDevRecordSelectRegion");
  m_clearRegion = new QAction(tr("Clear Region"), body);
  m_clearRegion->setObjectName("OtDevRecordClearRegion");
  m_openFolder = new QAction(tr("Open Recordings Folder"), body);
  m_openFolder->setObjectName("OtDevRecordOpenFolder");
  m_settingsAction = new QAction(tr("Recorder Settings"), body);
  m_settingsAction->setObjectName("OtDevRecordSettings");
  m_settingsAction->setCheckable(true);

  m_recordIcon = recordIcon();
  m_stopIcon   = body->style()->standardIcon(QStyle::SP_MediaStop);
  m_pauseIcon  = body->style()->standardIcon(QStyle::SP_MediaPause);
  m_resumeIcon = body->style()->standardIcon(QStyle::SP_MediaPlay);
  m_settingsIcon =
      body->style()->standardIcon(QStyle::SP_FileDialogDetailedView);
  m_start->setIcon(m_recordIcon);
  m_stop->setIcon(m_stopIcon);
  m_pause->setIcon(m_pauseIcon);
  m_settingsAction->setIcon(m_settingsIcon);

  m_recordButton = new RecordButton(body);
  m_recordButton->setObjectName("OtDevRecordButton");
  layout->addWidget(m_recordButton);
  m_pauseButton = new QToolButton(body);
  m_pauseButton->setObjectName("OtDevRecordPauseButton");
  m_pauseButton->setDefaultAction(m_pause);
  m_pauseButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
  m_pauseButton->setIconSize(QSize(16, 16));
  m_pauseButton->setFixedSize(32, 32);
  m_pauseButton->setFocusPolicy(Qt::StrongFocus);
  layout->addWidget(m_pauseButton);

  auto *readout = new QWidget(body);
  readout->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
  auto *readoutLayout = new QVBoxLayout(readout);
  readoutLayout->setContentsMargins(0, 0, 0, 0);
  readoutLayout->setSpacing(0);
  readoutLayout->setAlignment(Qt::AlignVCenter);
  m_duration = new QLabel("00:00:00", readout);
  m_duration->setObjectName("OtDevRecordDuration");
  m_duration->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  m_duration->setMinimumWidth(
      m_duration->fontMetrics().horizontalAdvance("00:00:00"));
  m_duration->setAccessibleName(tr("Recorded duration"));
  m_duration->setToolTip(
      tr("Duration of captured video. Paused and dropped time is omitted."));
  readoutLayout->addWidget(m_duration);
  m_compactStatus = new QLabel(readout);
  m_compactStatus->setObjectName("OtDevRecordCompactStatus");
  m_compactStatus->setAccessibleName(tr("Recording status"));
  int statusWidth = 0;
  for (const auto &status : {tr("Ready"), tr("Starting..."), tr("Recording"),
                             tr("Paused"), tr("Busy"), tr("Saving..."),
                             tr("Saved"), tr("Error"), tr("Select region...")})
    statusWidth = qMax(
        statusWidth, m_compactStatus->fontMetrics().horizontalAdvance(status));
  m_compactStatus->setMinimumWidth(statusWidth);
  readoutLayout->addWidget(m_compactStatus);
  layout->addWidget(readout);

  m_settingsButton = new QToolButton(body);
  m_settingsButton->setObjectName("OtDevRecordSettingsButton");
  m_settingsButton->setDefaultAction(m_settingsAction);
  m_settingsButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
  m_settingsButton->setIconSize(QSize(16, 16));
  m_settingsButton->setFixedSize(32, 32);
  m_settingsButton->setFocusPolicy(Qt::StrongFocus);
  m_settingsButton->setAutoRaise(true);
  layout->addWidget(m_settingsButton);
  layout->addStretch();
  createSettings();

  connect(m_settingsAction, &QAction::toggled, this, [this](bool visible) {
    m_settingsDialog->setVisible(visible);
    if (visible) {
      m_settingsDialog->raise();
      m_settingsDialog->activateWindow();
    }
    updateControls();
  });
  connect(m_settingsDialog, &QDialog::finished, this,
          [this] { m_settingsAction->setChecked(false); });
  connect(m_openFolder, &QAction::triggered, this, [this] {
    if (!QFileInfo(m_outputDir).isDir()) {
      fail(
          tr("No recordings folder exists yet. Start recording to create it."));
      return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_outputDir));
  });
  connect(m_start, &QAction::triggered, this, &OtDevRecorder::requestRecording);
  connect(m_pause, &QAction::triggered, this, [this] { setPaused(!m_paused); });
  connect(m_stop, &QAction::triggered, this, &OtDevRecorder::stop);
  connect(m_selectRegion, &QAction::triggered, this,
          &OtDevRecorder::selectRegion);
  connect(m_clearRegion, &QAction::triggered, this, [this] {
    if (m_enabled) setPaused(true);
    m_hasRegion = false;
    m_regionWindow.clear();
    m_region = QRect();
    updateStatus(m_enabled ? tr("Recording armed") : tr("Recording off"));
  });
  m_timer.setInterval(1000 / frameRate);
  connect(&m_timer, &QTimer::timeout, this, &OtDevRecorder::tick);
  m_finishTimer.setSingleShot(true);
  connect(&m_finishTimer, &QTimer::timeout, this, [this] {
    m_encoder.kill();
    fail(tr("FFmpeg did not finish in time. The last clip may be incomplete."));
  });
  connect(&m_encoder, &QProcess::readyReadStandardError, this, [this] {
    m_encoderError = (m_encoderError +
                      QString::fromLocal8Bit(m_encoder.readAllStandardError()))
                         .right(4096);
  });
  m_encoder.setStandardOutputFile(QProcess::nullDevice());
  connect(&m_encoder, &QProcess::started, this, [this] {
    if (!m_enabled || qApp->property("productionArchiveBusy").toBool()) {
      finishClip();
      return;
    }
    m_frames = 0;
    m_backpressure.invalidate();
    updateStatus(tr("Recording armed"));
  });
  connect(&m_encoder, &QProcess::errorOccurred, this,
          [this](QProcess::ProcessError) {
            fail(tr("FFmpeg error: %1").arg(m_encoder.errorString()));
          });
  connect(
      &m_encoder, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
      this, [this](int code, QProcess::ExitStatus status) {
        qApp->setProperty("productionArchiveRecorderPending", false);
        m_finishTimer.stop();
        const bool expected = m_finishing;
        m_finishing         = false;
        if (!expected || code != 0 || status != QProcess::NormalExit) {
          fail(tr("Recording stopped unexpectedly. %1\nFile: %2")
                   .arg(m_encoderError, m_outputFile));
          return;
        }
        if (!publishClip()) {
          fail(tr("Unable to finish the recording filename. The video remains "
                  "at: %1")
                   .arg(m_outputFile));
          return;
        }
        updateStatus(m_enabled ? tr("Recording armed") : tr("Recording off"));
      });
  connect(qApp, &QCoreApplication::aboutToQuit, this, &OtDevRecorder::stop);
  connect(qApp, &QCoreApplication::aboutToQuit, this,
          &OtDevRecorder::savePanelState);
  m_panel->setWidget(body);
  QSettings settings(m_preferencesPath, QSettings::IniFormat);
  settings.beginGroup("OtDevRecorder");
  int area =
      settings.value("PanelDockArea", int(Qt::BottomDockWidgetArea)).toInt();
  if (area != Qt::TopDockWidgetArea && area != Qt::BottomDockWidgetArea &&
      area != Qt::LeftDockWidgetArea && area != Qt::RightDockWidgetArea)
    area = Qt::BottomDockWidgetArea;
  window->addDockWidget(Qt::DockWidgetArea(area), m_panel);
  if (settings.value("PanelFloating", false).toBool()) {
    m_panel->setFloating(true);
    m_panel->resize(m_panel->sizeHint());
    m_panel->restoreGeometry(settings.value("PanelGeometry").toByteArray());
    bool onScreen = false;
    for (auto *screen : QGuiApplication::screens())
      if (screen->availableGeometry().intersects(m_panel->frameGeometry()))
        onScreen = true;
    if (!onScreen)
      m_panel->move(window->frameGeometry().topLeft() + QPoint(40, 40));
  }
  m_panelVisible = settings.value("ShowPanel", true).toBool();
  m_panel->setVisible(m_panelVisible);
  createCommands();
  connect(m_panel->toggleViewAction(), &QAction::triggered, this,
          &OtDevRecorder::setPanelVisible);
  connect(m_panel, &QDockWidget::topLevelChanged, this,
          [this] { savePanelState(); });
  connect(m_panel, &QDockWidget::dockLocationChanged, this,
          [this] { savePanelState(); });
  updateStatus(tr("Recording off"));
}

OtDevRecorder::~OtDevRecorder() {
  if (qApp->property("OtDevRecordingPanelAction").value<QAction *>() ==
      m_togglePanel)
    qApp->setProperty("OtDevRecordingPanelAction", QVariant());
  // The main window may already have destroyed the panel during shutdown.
  if (m_selecting) finishSelection(false, false);
  m_timer.stop();
  m_finishTimer.stop();
  m_encoder.disconnect(this);
  const bool pending = m_finishing || m_encoder.state() != QProcess::NotRunning;
  m_encoder.closeWriteChannel();
  // aboutToQuit stops capture, but the event loop may already have ended.
  // Let EOF finalize the MP4 before destroying QProcess, then publish it here
  // if the asynchronous finished handler did not run.
  if (m_encoder.state() != QProcess::NotRunning &&
      !m_encoder.waitForFinished(finishTimeout)) {
    m_encoder.kill();
    m_encoder.waitForFinished(1000);
  }
  if (pending && m_encoder.state() == QProcess::NotRunning &&
      m_encoder.exitStatus() == QProcess::NormalExit &&
      m_encoder.exitCode() == 0)
    publishClip();
}

bool OtDevRecorder::publishClip() {
  // Only successfully finalized files receive the normal playback filename.
  // Preserve interrupted/failed working files for recovery; never overwrite.
  if (!m_outputFile.endsWith(".recording.mp4")) return true;
  const QString completed =
      m_outputFile.left(m_outputFile.size() -
                        QString(".recording.mp4").size()) +
      ".mp4";
  if (!QFile::rename(m_outputFile, completed)) return false;
  m_outputFile = completed;
  return true;
}

void OtDevRecorder::createSettings() {
  m_settingsDialog = new QDialog(m_window, Qt::Tool);
  m_settingsDialog->setObjectName("OtDevRecorderSettings");
  m_settingsDialog->setWindowTitle(tr("Recorder Settings"));
  m_settingsDialog->setModal(false);
  auto *layout        = new QVBoxLayout(m_settingsDialog);
  auto *capture       = new QGroupBox(tr("Capture"), m_settingsDialog);
  auto *captureLayout = new QVBoxLayout(capture);
  m_regionStatus      = new QLabel(capture);
  m_regionStatus->setObjectName("OtDevRecordRegionStatus");
  m_regionStatus->setWordWrap(true);
  captureLayout->addWidget(m_regionStatus);
  auto *regionControls = new QHBoxLayout;
  auto button          = [](QAction *action, QWidget *parent) {
    auto *control = new QToolButton(parent);
    control->setDefaultAction(action);
    control->setToolButtonStyle(Qt::ToolButtonTextOnly);
    return control;
  };
  regionControls->addWidget(button(m_selectRegion, capture));
  regionControls->addWidget(button(m_clearRegion, capture));
  regionControls->addStretch();
  captureLayout->addLayout(regionControls);
  layout->addWidget(capture);

  auto *output       = new QGroupBox(tr("Recordings"), m_settingsDialog);
  auto *outputLayout = new QVBoxLayout(output);
  auto *location = new QLabel(QDir::toNativeSeparators(m_outputDir), output);
  location->setWordWrap(true);
  location->setTextFormat(Qt::PlainText);
  location->setTextInteractionFlags(Qt::TextSelectableByMouse);
  location->setAccessibleName(tr("Recording location"));
  outputLayout->addWidget(location);
  outputLayout->addWidget(button(m_openFolder, output), 0, Qt::AlignLeft);
  layout->addWidget(output);

  m_status = new QLabel(tr("Recording off"), m_settingsDialog);
  m_status->setObjectName("OtDevRecordStatus");
  m_status->setWordWrap(true);
  layout->addWidget(m_status);
  auto *close = new QDialogButtonBox(QDialogButtonBox::Close, m_settingsDialog);
  connect(close, &QDialogButtonBox::rejected, m_settingsDialog,
          &QDialog::reject);
  layout->addWidget(close);
  m_settingsDialog->resize(380, m_settingsDialog->sizeHint().height());
}

void OtDevRecorder::updateControls() {
  QAction *recordAction = m_enabled || m_finishing ? m_stop : m_start;
  if (m_recordButton->defaultAction() != recordAction)
    m_recordButton->setDefaultAction(recordAction);
  m_recordButton->setIcon(m_enabled || m_finishing ? m_stopIcon : m_recordIcon);
  m_pauseButton->setIcon(m_paused ? m_resumeIcon : m_pauseIcon);
  m_settingsButton->setIcon(m_settingsIcon);

  auto describe = [this](QToolButton *button, QAction *action) {
    QStringList description{action->text()};
    if (action->toolTip() != action->text())
      description.append(action->toolTip());
    for (auto *command : m_commands) {
      const bool target =
          command->property("recorderTarget").value<QAction *>() == action;
      const bool pause =
          action == m_pause &&
          command->objectName() == (m_paused ? "MI_ResumeSessionRecording"
                                             : "MI_PauseSessionRecording");
      if (!target && !pause) continue;
      for (const auto &shortcut : command->shortcuts())
        if (!shortcut.isEmpty())
          description.append(shortcut.toString(QKeySequence::NativeText));
    }
    description.removeDuplicates();
    button->setAccessibleName(action->text());
    button->setToolTip(description.join('\n'));
  };
  describe(m_recordButton, recordAction);
  describe(m_pauseButton, m_pause);
  describe(m_settingsButton, m_settingsAction);
}

void OtDevRecorder::updateStatus(const QString &text,
                                 CaptureStatus captureStatus) {
  QString status = text;
  QString compact;
  if (m_errorReported) {
    status  = tr("Recording off - error");
    compact = tr("Error");
  } else if (m_selecting) {
    status = tr("Drag a region in an OpenToonz window; Esc cancels");
    compact = tr("Select region...");
  } else if (m_finishing) {
    compact = tr("Saving...");
  } else if (m_enabled) {
    if (m_paused) {
      status = tr("Recording paused");
      captureStatus = CaptureStatus::Paused;
    } else if (!regionAvailable()) {
      status = tr("Recording paused (selected window unavailable)");
      captureStatus = CaptureStatus::Paused;
    }
    switch (captureStatus) {
    case CaptureStatus::Starting:
      compact = tr("Starting...");
      break;
    case CaptureStatus::Recording:
      compact = tr("Recording");
      break;
    case CaptureStatus::Paused:
      compact = tr("Paused");
      break;
    case CaptureStatus::Busy:
      compact = tr("Busy");
      break;
    }
  } else {
    const bool saved = m_recordedFrames > 0 && m_outputFile.endsWith(".mp4") &&
                       !m_outputFile.endsWith(".recording.mp4");
    compact = saved ? tr("Saved") : tr("Ready");
  }
  m_status->setText(status);
  m_status->setToolTip(m_outputFile.isEmpty() ? m_outputDir : m_outputFile);
  m_compactStatus->setText(compact);
  const qint64 seconds = m_recordedFrames / frameRate;
  m_duration->setText(QString("%1:%2:%3")
                          .arg(seconds / 3600, 2, 10, QChar('0'))
                          .arg((seconds / 60) % 60, 2, 10, QChar('0'))
                          .arg(seconds % 60, 2, 10, QChar('0')));
  m_start->setEnabled(!m_enabled && !m_finishing && !m_prompting &&
                      !m_selecting);
  m_pause->setEnabled(m_enabled && !m_prompting && !m_selecting);
  m_pause->setText(m_paused ? tr("Resume") : tr("Pause"));
  const QIcon pauseIcon = m_paused ? m_resumeIcon : m_pauseIcon;
  if (m_pause->icon().cacheKey() != pauseIcon.cacheKey())
    m_pause->setIcon(pauseIcon);
  m_pause->setToolTip(
      m_paused ? tr("Continue the current recording.")
               : tr("Pause capture without ending the current clip."));
  m_stop->setEnabled(m_enabled);
  m_settingsAction->setEnabled(!m_prompting && !m_selecting);
  m_selectRegion->setEnabled(!m_prompting);
  m_selectRegion->setText(m_selecting ? tr("Cancel Selection")
                                      : tr("Select Region..."));
  m_clearRegion->setEnabled(m_hasRegion && !m_selecting && !m_prompting);
  for (auto *command : m_commands) {
    if (auto *target = command->property("recorderTarget").value<QAction *>())
      command->setEnabled(target->isEnabled());
    else if (command->objectName() == "MI_PauseSessionRecording")
      command->setEnabled(m_enabled && !m_paused && !m_selecting);
    else if (command->objectName() == "MI_ResumeSessionRecording")
      command->setEnabled(m_enabled && m_paused && !m_selecting);
    else if (command->objectName() == "MI_CancelRecordingRegion")
      command->setEnabled(m_selecting);
  }
  m_regionStatus->setText(
      m_hasRegion
          ? tr("Region: %1 x %2").arg(m_region.width()).arg(m_region.height())
          : tr("All OpenToonz Windows"));
  m_regionStatus->setToolTip(
      m_hasRegion ? (m_regionWindow ? m_regionWindow->windowTitle()
                                    : tr("Selected window is unavailable. "
                                         "Select another region or clear it."))
                  : tr("Capture all eligible OpenToonz windows."));
  m_compactStatus->setToolTip(status + "\n" + m_regionStatus->text() + "\n" +
                              m_status->toolTip());
  updateControls();
}

void OtDevRecorder::requestRecording() {
  if (m_prompting || m_enabled || m_finishing || m_selecting) return;
  setPanelVisible(true);
  m_errorReported = false;
  if (m_consented) {
    begin();
    return;
  }
  const QString root = QFileInfo(m_portableRoot).canonicalFilePath() + "/";
  if (!QFileInfo(m_portableRoot).isDir() ||
      !QFileInfo(m_preferencesPath)
           .canonicalFilePath()
           .startsWith(root, Qt::CaseInsensitive)) {
    fail(
        tr("Recording requires preferences.ini inside this build's "
           "the recording data folder."));
    return;
  }
  m_prompting = true;
  QMessageBox dialog(m_window);
  dialog.setProperty("otdevNoCapture", true);
  dialog.setWindowTitle(tr("Groundzero Session Recording"));
  dialog.setIcon(QMessageBox::Information);
  dialog.setText(tr("Record this Groundzero session?"));
  dialog.setInformativeText(
      tr("This experimental build records the Groundzero main UI and its owned "
         "Qt "
         "panels and dialogs. Visible artwork, names and paths in that UI can "
         "appear "
         "in the video. Native file dialogs pause capture.\n\n"
         "No desktop, other applications, microphone or system audio is "
         "recorded. "
         "Nothing is uploaded.\n\nRecordings are saved to:\n%1\n\n"
         "Use the recording panel to pause, resume or stop at any time.")
          .arg(QDir::toNativeSeparators(m_outputDir)));
  auto *yes = dialog.addButton(tr("Start Recording"), QMessageBox::AcceptRole);
  auto *no  = dialog.addButton(tr("Do Not Record"), QMessageBox::RejectRole);
  dialog.setDefaultButton(yes);
  dialog.setEscapeButton(no);
  dialog.exec();
  const bool enabled = dialog.clickedButton() == yes;
  m_prompting        = false;
  if (enabled) {
    m_consented = true;
    begin();
  } else
    stop();
}

void OtDevRecorder::begin() {
  m_errorReported = false;
  if (!QFileInfo(m_portableRoot).isDir()) {
    fail(tr("Recording data folder not found: %1").arg(m_portableRoot));
    return;
  }
  const QString root  = QFileInfo(m_portableRoot).canonicalFilePath() + "/";
  const QString prefs = QFileInfo(m_preferencesPath).canonicalFilePath();
  if (!prefs.startsWith(root, Qt::CaseInsensitive)) {
    fail(
        tr("Recording requires preferences.ini inside this build's "
           "the recording data folder."));
    return;
  }
  if (!QFileInfo(m_encoderPath).isFile()) {
    fail(tr("Recorder FFmpeg not found: %1").arg(m_encoderPath));
    return;
  }
  if (!QDir().mkpath(m_outputDir)) {
    fail(tr("Cannot create recordings folder: %1").arg(m_outputDir));
    return;
  }
  if (!QFileInfo(m_outputDir)
           .canonicalFilePath()
           .startsWith(root, Qt::CaseInsensitive)) {
    fail(tr("Recordings folder must stay inside the recording data folder."));
    return;
  }
  QTemporaryFile probe(QDir(m_outputDir).filePath("write-test-XXXXXX"));
  if (!probe.open()) {
    fail(tr("Recordings folder is not writable: %1").arg(m_outputDir));
    return;
  }
  m_enabled = true;
  m_paused  = false;
  m_recordedFrames = 0;
  m_diskCheck.invalidate();
  m_timer.start();
  updateStatus(tr("Recording armed"));
}

void OtDevRecorder::createCommands() {
  m_togglePanel = new QAction(tr("Toggle Session Recording Panel"), m_window);
  m_togglePanel->setObjectName("MI_ToggleSessionRecordingPanel");
  m_togglePanel->setCheckable(true);
  m_togglePanel->setChecked(m_panelVisible);
  connect(m_togglePanel, &QAction::triggered, this,
          [this] { setPanelVisible(!m_panelVisible); });
  m_commands.append(m_togglePanel);
  qApp->setProperty("OtDevRecordingPanelAction",
                    QVariant::fromValue(m_togglePanel));

  auto proxy = [this](const char *id, const QString &text, QAction *target) {
    auto *command = new QAction(text, m_window);
    command->setObjectName(id);
    if (target) {
      command->setProperty("recorderTarget", QVariant::fromValue(target));
      connect(command, &QAction::triggered, target, &QAction::trigger);
    }
    m_commands.append(command);
    return command;
  };
  proxy("MI_StartSessionRecording", tr("Start Session Recording"), m_start);
  proxy("MI_StopSessionRecording", tr("Stop Session Recording"), m_stop);
  proxy("MI_ToggleSessionRecordingPause",
        tr("Pause / Resume Session Recording"), m_pause);
  connect(
      proxy("MI_PauseSessionRecording", tr("Pause Session Recording"), nullptr),
      &QAction::triggered, this, [this] { setPaused(true); });
  connect(proxy("MI_ResumeSessionRecording", tr("Resume Session Recording"),
                nullptr),
          &QAction::triggered, this, [this] { setPaused(false); });
  proxy("MI_SelectRecordingRegion", tr("Select Recording Region"),
        m_selectRegion);
  proxy("MI_ClearRecordingRegion", tr("Clear Recording Region"), m_clearRegion);
  connect(proxy("MI_CancelRecordingRegion",
                tr("Cancel Recording Region Selection"), nullptr),
          &QAction::triggered, this, [this] { finishSelection(false); });
  proxy("MI_OpenSessionRecordingsFolder", tr("Open Session Recordings Folder"),
        m_openFolder);
  auto *settings = proxy("MI_SessionRecordingSettings", tr("Recorder Settings"),
                         m_settingsAction);
  settings->setCheckable(true);
  connect(m_settingsAction, &QAction::toggled, settings, &QAction::setChecked);
  // Root association keeps shortcuts active when the panel is hidden/floating.
  for (auto *command : m_commands) {
    command->setShortcutContext(Qt::ApplicationShortcut);
    m_window->addAction(command);
    connect(command, &QAction::changed, this, &OtDevRecorder::updateControls);
  }
}

void OtDevRecorder::addInterfacePreference(QGridLayout *layout) {
  auto *action = qApp->property("OtDevRecordingPanelAction").value<QAction *>();
  if (!action) return;
  auto *check = new QCheckBox(tr("Show Session Recording Panel"));
  check->setObjectName("OtDevShowRecordingPanel");
  check->setToolTip(
      tr("Show the movable recording controls. Hiding the panel "
         "pauses an active recording."));
  check->setChecked(action->isChecked());
  layout->addWidget(check, layout->rowCount(), 1, 1, 2);
  connect(action, &QAction::toggled, check, &QCheckBox::setChecked);
  connect(check, &QCheckBox::clicked, action, [action](bool checked) {
    if (action->isChecked() != checked) action->trigger();
  });
}

void OtDevRecorder::setPanelVisible(bool visible) {
  if (!m_panel) return;
  if (!visible) {
    if (m_selecting) finishSelection(false);
    if (m_enabled) setPaused(true);
    m_settingsAction->setChecked(false);
  }
  const bool changed = m_panelVisible != visible;
  m_panelVisible     = visible;
  m_panel->setVisible(visible);
  m_togglePanel->setChecked(visible);
  if (visible) m_panel->raise();
  if (changed) savePanelState();
}

void OtDevRecorder::savePanelState() {
  if (!m_panel || !m_window) return;
  QSettings settings(m_preferencesPath, QSettings::IniFormat);
  settings.beginGroup("OtDevRecorder");
  settings.setValue("ShowPanel", m_panelVisible);
  settings.setValue("PanelFloating", m_panel->isFloating());
  settings.setValue("PanelDockArea", int(m_window->dockWidgetArea(m_panel)));
  settings.setValue("PanelGeometry", m_panel->saveGeometry());
  settings.sync();
}

void OtDevRecorder::setPaused(bool paused) {
  if (!m_enabled || m_selecting) return;
  if (!paused) setPanelVisible(true);
  m_paused = paused;
  m_backpressure.invalidate();
  updateStatus(m_finishing ? tr("Preparing recording for playback...")
                           : tr("Recording armed"));
}

bool OtDevRecorder::regionAvailable() const {
  return !m_hasRegion ||
         (m_regionWindow && m_regionWindow->isVisible() &&
          !m_regionWindow->isMinimized() && !excluded(m_regionWindow) &&
          ownedBy(m_regionWindow, m_window) &&
          !m_region.intersected(m_regionWindow->rect()).isEmpty());
}

void OtDevRecorder::selectRegion() {
  if (m_selecting) {
    finishSelection(false);
    return;
  }
  if (m_prompting) return;
  setPanelVisible(true);
  m_settingsAction->setChecked(false);
  if (m_enabled) setPaused(true);
  m_selecting = true;
  QApplication::setOverrideCursor(Qt::CrossCursor);
  updateStatus(QString());
}

void OtDevRecorder::finishSelection(bool accept, bool updateControls) {
  if (!m_selecting) return;
  // Keep the previous region on cancellation or a click without a useful drag.
  if (accept && m_selectionWindow && m_selectionBand) {
    const QRect region =
        m_selectionBand->geometry().intersected(m_selectionWindow->rect());
    if (region.width() >= 8 && region.height() >= 8) {
      m_region       = region;
      m_regionWindow = m_selectionWindow;
      m_hasRegion    = true;
    }
  }
  m_selecting = false;
  QApplication::restoreOverrideCursor();
  if (m_selectionWindow && QWidget::mouseGrabber() == m_selectionWindow)
    m_selectionWindow->releaseMouse();
  delete m_selectionBand.data();
  m_selectionBand.clear();
  m_selectionWindow.clear();
  if (updateControls)
    updateStatus(m_finishing ? tr("Preparing recording for playback...")
                 : m_enabled ? tr("Recording armed")
                             : tr("Recording off"));
}

bool OtDevRecorder::eventFilter(QObject *watched, QEvent *event) {
  if (watched == qApp && event->type() == QEvent::DynamicPropertyChange &&
      static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName() ==
          "productionArchiveBusy" &&
      qApp->property("productionArchiveBusy").toBool()) {
    qApp->setProperty("productionArchiveRecorderPending",
                      m_encoder.state() != QProcess::NotRunning);
    finishClip();
  }
  if (watched == m_panel && event->type() == QEvent::Close) {
    setPanelVisible(false);
    return false;
  }
  if (!m_selecting) return QObject::eventFilter(watched, event);
  if (event->type() == QEvent::ApplicationDeactivate ||
      (watched == m_selectionWindow &&
       (event->type() == QEvent::Hide || event->type() == QEvent::Close))) {
    finishSelection(false);
    return false;
  }
  // Leave assigned recording shortcuts usable during selection; other
  // application shortcuts are consumed at the Shortcut event below.
  if (event->type() == QEvent::Shortcut) {
    auto *action = qobject_cast<QAction *>(watched);
    return !action || !m_commands.contains(action);
  }
  if (event->type() == QEvent::ShortcutOverride) {
    auto *key = static_cast<QKeyEvent *>(event);
    const QKeySequence sequence(int(key->modifiers()) | key->key());
    for (auto *command : m_commands)
      if (command->isEnabled() && !command->shortcut().isEmpty() &&
          command->shortcut().matches(sequence) != QKeySequence::NoMatch)
        return false;
    event->accept();
    return true;
  }
  if (event->type() == QEvent::KeyPress) {
    if (static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape)
      finishSelection(false);
    return true;
  }
  if (event->type() == QEvent::KeyRelease || event->type() == QEvent::Wheel)
    return true;
  if (event->type() != QEvent::MouseButtonPress &&
      event->type() != QEvent::MouseButtonRelease &&
      event->type() != QEvent::MouseMove &&
      event->type() != QEvent::MouseButtonDblClick)
    return QObject::eventFilter(watched, event);

  auto *widget = qobject_cast<QWidget *>(watched);
  if (!widget || ownedBy(widget, m_panel)) return false;
  auto *mouse = static_cast<QMouseEvent *>(event);
  if (event->type() == QEvent::MouseButtonPress) {
    if (mouse->button() == Qt::RightButton) {
      finishSelection(false);
      return true;
    }
    auto *window = widget->window();
    if (mouse->button() != Qt::LeftButton || excluded(window) ||
        !ownedBy(window, m_window))
      return true;
    m_selectionWindow = window;
    m_selectionOrigin = window->mapFromGlobal(mouse->globalPos());
    if (!window->rect().contains(m_selectionOrigin)) return true;
    // This child is never recorded: tick() remains paused until selection
    // finishes and the band has been removed. No desktop overlay is needed.
    m_selectionBand = new QRubberBand(QRubberBand::Rectangle, window);
    m_selectionBand->setGeometry(QRect(m_selectionOrigin, QSize()));
    m_selectionBand->show();
    window->grabMouse();
  } else if (m_selectionWindow && m_selectionBand) {
    const QRect region =
        QRect(m_selectionOrigin,
              m_selectionWindow->mapFromGlobal(mouse->globalPos()))
            .normalized()
            .intersected(m_selectionWindow->rect());
    m_selectionBand->setGeometry(region);
    if (event->type() == QEvent::MouseButtonRelease &&
        mouse->button() == Qt::LeftButton)
      finishSelection(true);
  }
  return true;
}

bool OtDevRecorder::captureAllowed() const {
  if (!m_window || !m_window->isVisible() || m_window->isMinimized() ||
      QApplication::applicationState() != Qt::ApplicationActive)
    return false;
  for (auto *widget : QApplication::topLevelWidgets())
    if (widget->isVisible() && qobject_cast<QFileDialog *>(widget))
      return false;
#ifdef Q_OS_WIN
  // Native modal dialogs disable their owner and may not have a QWidget at all.
  // Fail closed when the foreground native window cannot be matched to Qt.
  HWND foreground = GetForegroundWindow();
  DWORD processId = 0;
  GetWindowThreadProcessId(foreground, &processId);
  if (processId != GetCurrentProcessId()) return false;
  QWidget *foregroundWidget = QWidget::find(WId(foreground));
  if (!foregroundWidget || excluded(foregroundWidget) ||
      !ownedBy(foregroundWidget, m_window))
    return false;
#endif
  return true;
}

void OtDevRecorder::tick() {
  if (qApp->property("productionArchiveBusy").toBool()) return;
  if (!m_enabled || m_finishing || m_paused || m_selecting) return;
  if (!regionAvailable()) {
    updateStatus(tr("Recording paused (selected window unavailable)"),
                 CaptureStatus::Paused);
    return;
  }
  if (!captureAllowed()) {
    updateStatus(tr("Recording paused (inactive or native dialog)"),
                 CaptureStatus::Paused);
    return;
  }
  if (!m_diskCheck.isValid() || m_diskCheck.elapsed() > 2000) {
    QStorageInfo storage(m_outputDir);
    if (!storage.isValid() || !storage.isReady() ||
        storage.bytesAvailable() < diskReserve) {
      fail(
          tr("Recording stopped: keep at least 1 GiB free on the recordings "
             "drive."));
      return;
    }
    m_diskCheck.start();
  }
  if (m_encoder.state() == QProcess::Starting) return;
  if (m_encoder.state() == QProcess::NotRunning) {
    m_outputFile =
        QDir(m_outputDir)
            .filePath("otdev-" +
                      QDateTime::currentDateTimeUtc().toString(
                          "yyyyMMdd-hhmmss-zzz") +
                      "-" + QUuid::createUuid().toString(QUuid::WithoutBraces) +
                      ".recording.mp4");
    m_encoderError.clear();
    m_encoder.start(m_encoderPath, encoderArguments(frameSize, m_outputFile));
    return;
  }
  const qint64 frameBytes = qint64(frameSize.width()) * frameSize.height() * 4;
  if (m_encoder.bytesToWrite() > frameBytes) {
    if (!m_backpressure.isValid()) m_backpressure.start();
    if (m_backpressure.elapsed() > 5000)
      fail(tr("Recording stopped: FFmpeg cannot keep up with capture."));
    else
      updateStatus(tr("Recording busy (dropping frames)"), CaptureStatus::Busy);
    return;
  }
  m_backpressure.invalidate();
  const QImage frame =
      capture(m_window, frameSize, true,
              m_hasRegion ? m_regionWindow.data() : nullptr, m_region);
  if (frame.isNull()) {
    fail(tr("Unable to allocate a recording frame."));
    return;
  }
  if (m_encoder.write(reinterpret_cast<const char *>(frame.constBits()),
                      frameBytes) != frameBytes) {
    fail(tr("Unable to send video frame to FFmpeg."));
    return;
  }
  ++m_recordedFrames;
  updateStatus(tr("RECORDING"), CaptureStatus::Recording);
  if (++m_frames >= clipFrames) finishClip();
}

void OtDevRecorder::finishClip() {
  if (m_encoder.state() == QProcess::NotRunning || m_finishing) return;
  m_finishing = true;
  m_encoder.closeWriteChannel();
  m_finishTimer.start(finishTimeout);
  updateStatus(tr("Preparing recording for playback..."));
}

void OtDevRecorder::stop() {
  if (m_selecting) finishSelection(false);
  m_enabled = false;
  m_paused  = false;
  m_timer.stop();
  finishClip();
  if (!m_finishing) updateStatus(tr("Recording off"));
}

void OtDevRecorder::fail(const QString &message) {
  const bool reported = m_errorReported;
  m_errorReported     = true;
  stop();
  updateStatus(tr("Recording off - error"));
  if (reported) return;
  // Non-blocking error window, excluded from subsequent capture.
  auto *dialog =
      new QMessageBox(QMessageBox::Warning, tr("Groundzero Session Recording"),
                      message, QMessageBox::Ok, m_window);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setProperty("otdevNoCapture", true);
  dialog->open();
}
