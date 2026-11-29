#include "tests/mcp_old_scene_test.h"

#include "automation_live_startup.h"
#include "iocommand.h"
#include "tapp.h"
#include "toutputproperties.h"
#include "tproperty.h"
#include "toonz/boardsettings.h"
#include "toonz/movierenderer.h"
#include "toonz/scenefx.h"
#include "toonz/sceneproperties.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectid.h"
#include "toonz/txsheet.h"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMainWindow>
#include <QSaveFile>
#include <QTimer>

#include <atomic>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {

namespace Live = GroundzeroAutomation::Live;

constexpr int kFirstFrame = 0;
constexpr int kLastFrame  = 5;
constexpr int kFrameSize  = 32;

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

QString fixturePath(const QString& name) {
  return QDir::current().filePath("mcp-old-scene/" + name);
}

TFilePath nativePath(const QString& path) {
  return TFilePath(path.toStdWString());
}

QJsonObject readConfiguration() {
  QFile file(fixturePath("config.json"));
  require(file.open(QIODevice::ReadOnly) && file.size() <= 65536,
          "The old-scene fixture configuration is missing");
  const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
  require(document.isObject(),
          "The old-scene fixture configuration is not an object");
  return document.object();
}

void writeEvidence(const QJsonObject& value) {
  QSaveFile file(fixturePath("evidence.json"));
  const QByteArray bytes = QJsonDocument(value).toJson(QJsonDocument::Indented);
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() &&
              file.commit(),
          "Cannot write the old-scene evidence");
}

ToonzScene* currentScene() {
  return TApp::instance()->getCurrentScene()->getScene();
}

// The editor's own load: the scene's project becomes current, then the scene
// loads with its resources, as File > Load Scene does.
void loadNormally(const QString& path) {
  const TFilePath file = nativePath(path);
  auto* manager        = TProjectManager::instance();
  auto project         = manager->loadSceneProject(file);
  require(bool(project), "The old scene has no native project");
  manager->setCurrentProjectPath(project->getProjectPath());
  require(IoCmd::loadScene(file, false, false),
          "The editor's load rejected the old scene");
  require(currentScene()->getScenePath() == file,
          "The editor's load opened another scene than the one asked for");
}

// The same edit compat_regression --resave makes, through the same API.
void nameFirstColumnAndSave() {
  ToonzScene* scene    = currentScene();
  TStageObject* column = scene->getXsheet()->getStageObject(
      TStageObjectId::ColumnId(0));
  require(column != nullptr, "The old scene has no first column");
  column->setName("OldSceneEdited");
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
  require(IoCmd::saveScene(IoCmd::SILENTLY_OVERWRITE),
          "The editor's save of the old scene failed");
  require(!TApp::instance()->getCurrentScene()->getDirtyFlag(),
          "The editor's save left the old scene dirty");
}

// The settings the editor's own render of a corpus frame uses: the scene's
// camera, 32-bit PNG with alpha, no shrink, no fields, one thread.
TRenderSettings renderSettings(ToonzScene* scene, const TFilePath& path) {
  TRenderSettings settings;
  settings.m_bpp              = 32;
  settings.m_linearColorSpace = false;
  settings.m_colorSpaceGamma  = 2.2;
  settings.m_gamma            = 1;
  settings.m_timeStretchFrom = settings.m_timeStretchTo = 1;
  settings.m_shrinkX = settings.m_shrinkY = 1;
  settings.m_fieldPrevalence              = TRenderSettings::NoField;
  settings.m_stereoscopic                 = false;
  settings.m_maxTileSize                  = TOutputProperties::SmallVal;
  auto* output = scene->getProperties()->getOutputProperties();
  output->setRenderSettings(settings);
  output->setRange(kFirstFrame, kLastFrame, 1);
  output->setOffset(0);
  output->setAspectMode(TOutputProperties::NoAspectExport);
  output->setMultimediaRendering(0);
  output->getBoardSettings()->setActive(false);
  output->setPath(path);
  output->formatTemplateFId() = TFrameId(1);
  auto* properties            = output->getFileFormatProperties("png");
  require(properties != nullptr, "The editor's PNG writer is missing");
  auto* alpha =
      dynamic_cast<TBoolProperty*>(properties->getProperty("Alpha Channel"));
  require(alpha != nullptr, "The editor's PNG alpha option is missing");
  alpha->setValue(true);
  return settings;
}

class RenderListener final : public MovieRenderer::Listener {
public:
  QEventLoop loop;
  std::atomic<int> frames{0};
  std::atomic<bool> failed{false};
  bool completed = false;

  bool onFrameCompleted(int frame) override {
    if (frame < kFirstFrame || frame > kLastFrame) failed = true;
    ++frames;
    return true;
  }
  bool onFrameFailed(int, TException&) override {
    failed = true;
    return false;
  }
  void onSequenceCompleted(const TFilePath&) override {}
  void onSequenceFinished(const TFilePath&,
                          MovieRenderer::CompletionStatus status,
                          const std::wstring&) override {
    QTimer::singleShot(0, &loop, [this, status]() {
      completed = status == MovieRenderer::CompletionStatus::Completed;
      loop.quit();
    });
  }
};

// Frames 0 to 5 of the loaded scene through the editor's movie renderer, to
// <directory>/frame.0001.png to frame.0006.png.
void renderFrames(const QString& directory) {
  require(QDir().mkpath(directory), "Cannot create the render folder");
  const TFilePath path = nativePath(QDir(directory).filePath("frame..png"));
  ToonzScene* scene    = currentScene();
  const auto settings  = renderSettings(scene, path);
  RenderListener listener;
  MovieRenderer renderer(scene, path, 1, false);
  renderer.setRenderSettings(settings);
  const TPointD dpi = scene->getCurrentCamera()->getDpi();
  renderer.setDpi(dpi.x, dpi.y);
  renderer.enablePrecomputing(false);
  renderer.addListener(&listener);
  for (int frame = kFirstFrame; frame <= kLastFrame; ++frame) {
    TFxPair pair;
    pair.m_frameA =
        buildSceneFx(scene, frame, 1, false, &settings.m_activeChecks);
    require(bool(pair.m_frameA), "The old scene has no render graph");
    renderer.addFrame(frame, pair);
  }
  QTimer cancel;
  bool expired = false;
  QObject::connect(&cancel, &QTimer::timeout, &listener.loop, [&]() {
    expired = true;
    renderer.onCanceled();
    cancel.start(10);
  });
  cancel.start(120000);
  renderer.start();
  listener.loop.exec();
  cancel.stop();
  require(!expired, "The render exceeded its deadline and was canceled");
  require(listener.completed && !listener.failed &&
              listener.frames == kLastFrame - kFirstFrame + 1,
          "The render did not close every frame");
  for (int frame = kFirstFrame; frame <= kLastFrame; ++frame) {
    const QImage image(
        QDir(directory).filePath(QString("frame.%1.png").arg(frame + 1, 4, 10,
                                                              QChar('0'))));
    require(image.size() == QSize(kFrameSize, kFrameSize),
            "A rendered frame is missing or has the wrong size");
  }
}

QJsonObject workOnScene(const QJsonObject& entry, const QString& output) {
  const QString name = entry.value("name").toString();
  const QString path = entry.value("scene").toString();
  require(!name.isEmpty() && QDir::isAbsolutePath(path),
          "An old-scene entry has no name or no absolute scene path");
  loadNormally(path);
  const TFilePath scenePath = currentScene()->getScenePath();
  nameFirstColumnAndSave();
  renderFrames(QDir(output).filePath(name));
  return {{"name", name},
          {"saved", QString::fromStdWString(scenePath.getWideString())},
          {"frames", kLastFrame - kFirstFrame + 1}};
}

void run(QMainWindow* window) {
  const QJsonObject configuration = readConfiguration();
  const QString output            = configuration.value("output").toString();
  require(QDir::isAbsolutePath(output) && QDir().mkpath(output),
          "The old-scene output folder is missing");
  const bool live = configuration.value("live").toBool();
  QJsonObject evidence{{"status", "failed"}, {"live", live}};
  writeEvidence(evidence);
  std::unique_ptr<Live::LiveUi> ui;
  if (live) {
    const QString grants = configuration.value("grants").toString();
    require(QDir::isAbsolutePath(grants) && QDir(grants).exists(),
            "The live grant directory is missing");
    ui = std::make_unique<Live::LiveUi>(
        *qApp, *window,
        Live::Options{configuration.value("mode").toString("edit"),
                      grants + "/old-scene.json"});
    ui->start();
    require(ui->running(), "Live Automation did not start");
  }
  QJsonArray scenes;
  for (const QJsonValue& entry : configuration.value("scenes").toArray())
    scenes.append(workOnScene(entry.toObject(), output));
  if (ui) {
    require(ui->running(), "Live Automation stopped during the run");
    ui->stop();
  }
  evidence.insert("scenes", scenes);
  evidence.insert("status", "passed");
  writeEvidence(evidence);
}

}  // namespace

void startMcpOldSceneTest(QMainWindow* window,
                          std::function<void(int)> completed) {
  QTimer::singleShot(0, window, [window, completed]() {
    int result = 1;
    try {
      run(window);
      result = 0;
    } catch (const std::exception& error) {
      std::cerr << "mcp-old-scene: " << error.what() << std::endl;
    }
    std::cout << "mcp-old-scene: " << (result ? "FAIL" : "PASS") << std::endl;
    completed(result);
  });
}
