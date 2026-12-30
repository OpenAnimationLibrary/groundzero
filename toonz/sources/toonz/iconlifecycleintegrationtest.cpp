#include "iconlifecycleintegrationtest.h"
#include "filebrowser.h"
#include "browserscenepreview.h"
#include "tests/browserbackuprestore_test.h"
#include "nativeuiintegrationtest.h"
#include "tapp.h"
#include "iocommand.h"

#include "menubarcommandids.h"
#include "toonzqt/menubarcommand.h"
#include "toonz/onionskinmask.h"
#include "toonz/levelset.h"
#include "toonz/levelproperties.h"
#include "toonz/stage.h"
#include "toonz/stage2.h"
#include "toonz/stageplayer.h"
#include "toonz/sceneproperties.h"
#include "toonz/stagevisitor.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txsheet.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshleveltypes.h"
#include "toonzqt/icongenerator.h"
#include "timagecache.h"
#include "trasterimage.h"
#include "tlevel_io.h"
#include "tmeshimage.h"
#include "tstroke.h"
#include "ttoonzimage.h"
#include "tpalette.h"
#include "tvectorimage.h"
#include "texception.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QElapsedTimer>
#include <QEvent>
#include <QDialog>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHelpEvent>
#include <QImage>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QInputDialog>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QThreadStorage>
#include <QTemporaryDir>
#include <QTimer>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
void require(bool value, const char *message) {
  if (!value) throw std::runtime_error(message);
}

class RecordingVisitor final : public Stage::Visitor {
public:
  std::set<int> columns;
  explicit RecordingVisitor(const ImagePainter::VisualSettings &settings)
      : Stage::Visitor(settings) {}
  void onImage(const Stage::Player &player) override {
    columns.insert(player.m_column);
  }
  void onRasterImage(TRasterImage *, const Stage::Player &player) override {
    onImage(player);
  }
  void enableMask() override {}
  void disableMask() override {}
  void beginMask() override {}
  void endMask() override {}
};
}  // namespace

namespace {
void waitUntil(const std::function<bool()> &ready, const char *message,
               int timeoutMs = 10000) {
  QElapsedTimer deadline;
  deadline.start();
  while (!ready() && deadline.elapsed() < timeoutMs)
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 10);
  require(ready(), message);
}

struct TaskGate {
  std::mutex mutex;
  std::condition_variable condition;
  quint64 target = 0;
  bool armed = false, entered = false, released = false, expired = false;
  bool throwOnEntry = false;
  std::set<quint64> enteredTokens;

  void arm(quint64 token) {
    std::lock_guard<std::mutex> lock(mutex);
    target = token;
    armed = true;
    condition.notify_all();
  }
  void release() {
    std::lock_guard<std::mutex> lock(mutex);
    armed = released = true;
    condition.notify_all();
  }
  void run(quint64 token) {
    std::unique_lock<std::mutex> lock(mutex);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    if (!condition.wait_until(lock, deadline, [&]() { return armed; })) {
      expired = true;
      throw std::runtime_error("Icon task test was never armed");
    }
    enteredTokens.insert(token);
    if (!target) target = token;
    if (token != target) return;
    entered = true;
    if (throwOnEntry) throw std::runtime_error("Injected native icon task failure");
    if (!condition.wait_until(lock, deadline, [&]() { return released; })) {
      expired = true;
      throw std::runtime_error("Icon drain did not service the GUI release event");
    }
  }
  bool hasEntered() {
    std::lock_guard<std::mutex> lock(mutex);
    return entered;
  }
  quint64 enteredToken() {
    std::lock_guard<std::mutex> lock(mutex);
    return target;
  }
};

struct ReleaseGate {
  std::shared_ptr<TaskGate> gate;
  ~ReleaseGate() { gate->release(); }
};

struct ThreadLifetime {
  std::atomic<int> created{0}, destroyed{0};
};
struct ThreadSentinel {
  std::shared_ptr<ThreadLifetime> state;
  explicit ThreadSentinel(std::shared_ptr<ThreadLifetime> value) : state(std::move(value)) {
    ++state->created;
  }
  ~ThreadSentinel() { ++state->destroyed; }
};

TThread::RunnableP taskFor(const std::vector<TThread::RunnableP> &before,
                         const std::vector<TThread::RunnableP> &after) {
  for (const auto &task : after)
    if (std::find(before.begin(), before.end(), task) == before.end()) return task;
  throw std::runtime_error("Native icon request did not retain its actual task");
}

void expireSceneRetirements(TSceneHandle *handle) {
  // A timer that already timed out has its DeferredDelete queued at this loop
  // level. Qt withholds such an event from the nested loop below, and a second
  // deleteLater() on the same object is dropped, so deliver it here first.
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  const auto timers = handle->findChildren<QTimer *>(
      "sceneRetirement", Qt::FindDirectChildrenOnly);
  int pending = timers.size();
  if (!pending) return;

  // Let Qt deliver both the timeout and DeferredDelete in an event loop.
  // This also works after the fixture's application event loop has returned.
  QEventLoop loop;
  QTimer deadline;
  deadline.setSingleShot(true);
  QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
  for (auto *timer : timers) {
    QObject::connect(timer, &QObject::destroyed, &loop, [&]() {
      if (--pending == 0) loop.quit();
    });
    timer->start(0);
  }
  deadline.start(10000);
  loop.exec(QEventLoop::ExcludeUserInputEvents);
  require(pending == 0, "Native scene retirement timer did not finish");
}

void sceneRetentionChecks() {
  QPointer<TXshLevel> retiredLevel, currentLevel;
  std::shared_ptr<void> pin;
  ToonzScene *current = nullptr;
  {
    auto handle = std::unique_ptr<TSceneHandle>(new TSceneHandle);
    auto *retired = new ToonzScene;
    retiredLevel = retired->createNewLevel(PLI_XSHLEVEL, L"Retained source");
    handle->setScene(retired);
    pin = handle->retainScene();
    current = new ToonzScene;
    currentLevel = current->createNewLevel(PLI_XSHLEVEL, L"Current source");
    handle->setScene(current);
    expireSceneRetirements(handle.get());
    require(retiredLevel && retired->getLevelSet()->getLevelCount() == 1,
            "Retirement deleted a scene while a reader retained it");
    handle.reset();
    require(retiredLevel && currentLevel,
            "Destroying the handle invalidated retained/current scene ownership");
  }
  pin.reset();
  require(!retiredLevel && currentLevel,
          "Releasing a retained scene after handle destruction lost ownership");
  delete current;
  require(!currentLevel, "Current scene ownership was unexpectedly transferred");

  // A final worker release is queued to the GUI. Reinstating the source before
  // that delivery must find the same authoritative retention record.
  ToonzScene stackScene;
  QPointer<TXshLevel> stackLevel =
      stackScene.createNewLevel(PLI_XSHLEVEL, L"Stack scene remains owned");
  {
    TSceneHandle handle;
    handle.setScene(&stackScene);
    auto workerPin = handle.retainScene();
    auto *other = new ToonzScene;
    QPointer<TXshLevel> otherLevel = other->createNewLevel(PLI_XSHLEVEL, L"Other source");
    handle.setScene(other);
    expireSceneRetirements(&handle);
    std::thread worker([lease = std::move(workerPin)]() mutable { lease.reset(); });
    worker.join();
    handle.setScene(&stackScene);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    expireSceneRetirements(&handle);
    require(stackLevel && !otherLevel && handle.getScene() == &stackScene,
            "Queued reader release or stale retirement deleted a reinstated scene");
  }
  require(stackLevel && stackScene.getLevelSet()->getLevelCount() == 1,
          "Handle destruction deleted its non-owned current stack scene");
  std::cout << "icon-lifecycle-native: scene retention and reinstatement PASS" << std::endl;
}

bool closeThroughNativePrompt(QMainWindow *window, const QString &choice,
                              const char *phase) {
  QObject context;
  QTimer poll, deadline;
  bool queued = false, clicked = false;
  bool dispatched = false, returned = false, closed = false;
  qint64 decisionMs = -1, closeMs = -1;
  QElapsedTimer elapsed;
  std::exception_ptr closeFailure;
  QString failure;
  std::cout << "icon-lifecycle-native: Quit " << phase << " begin" << std::endl;
  QObject::connect(&poll, &QTimer::timeout, &context, [&]() {
    if (queued || clicked || !failure.isEmpty()) return;
    queued = true;
    QTimer::singleShot(0, &context, [&]() {
      queued = false;
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog) return;
      bool scenePrompt = false;
      for (auto *label : dialog->findChildren<QLabel *>())
        scenePrompt |= label->text().contains("the current scene has been modified.");
      if (!scenePrompt) {
        failure = "Unexpected dialog during native Quit: " +
            QString::fromLatin1(dialog->metaObject()->className()).left(100);
        dialog->reject();
        return;
      }
      for (auto *button : dialog->findChildren<QPushButton *>())
        if (button->isVisible() && button->isEnabled() &&
            QString(button->text()).remove('&') == choice) {
          // The decision is delivered: the deadline detects only a missing
          // prompt, not the accepted close's icon drain that follows it
          deadline.stop();
          decisionMs = elapsed.elapsed();
          clicked = true;
          button->click();
          return;
        }
    });
  });
  deadline.setSingleShot(true);
  QObject::connect(&deadline, &QTimer::timeout, &context, [&]() {
    QWidget *modal = QApplication::activeModalWidget();
    failure = QString("Native Quit did not expose the required scene decision "
                      "within 10 s (active modal widget: %1)")
                  .arg(modal ? QString::fromLatin1(modal->metaObject()->className())
                             : QString("none"));
    if (auto *dialog = qobject_cast<QDialog *>(modal)) dialog->reject();
  });
  elapsed.start();
  poll.start(1);
  deadline.start(10000);
  // This fixture runs after the application's original exec() has returned.
  // An accepted real close calls qApp->quit(), setting Qt's thread quit flag.
  // A second QDialog::exec() outside an application exec boundary would then
  // return immediately without servicing its decision button. Exercise every
  // real close inside a fresh public application loop so Qt performs its own
  // entry/exit cleanup; never reset private Qt state or bypass closeEvent().
  QTimer::singleShot(0, &context, [&]() {
    dispatched = true;
    try {
      closed = window->close();
      closeMs = elapsed.elapsed();
      returned = true;
    } catch (...) {
      closeFailure = std::current_exception();
    }
    // Cancel leaves the window open and does not quit. Finish only this test
    // loop after the actual close call returns; accepted Quit has already
    // performed the product's own terminal shutdown and quit request.
    QApplication::exit(0);
  });
  const int loopResult = QApplication::exec();
  poll.stop();
  deadline.stop();
  if (closeFailure) {
    try {
      std::rethrow_exception(closeFailure);
    } catch (const TException &error) {
      const QString detail = QString::fromStdWString(error.getMessage()).left(1024)
                                 .replace('\n', ' ').replace('\r', ' ');
      throw std::runtime_error((QString("Native Quit %1 threw a Toonz exception: %2")
          .arg(QString::fromLatin1(phase), detail)).toStdString());
    } catch (const std::exception &error) {
      const QString detail = QString::fromUtf8(error.what()).left(1024)
                                 .replace('\n', ' ').replace('\r', ' ');
      throw std::runtime_error((QString("Native Quit %1 threw a standard exception: %2")
          .arg(QString::fromLatin1(phase), detail)).toStdString());
    } catch (...) {
      throw std::runtime_error((QString("Native Quit %1 threw an unknown exception")
          .arg(QString::fromLatin1(phase))).toStdString());
    }
  }
  require(loopResult == 0 && dispatched && returned,
          "Native Quit application loop did not dispatch and complete its actual close");
  require(failure.isEmpty(), qPrintable(failure));
  require(clicked, "Native Quit did not deliver its actual decision button");
  std::cout << "icon-lifecycle-native: Quit " << phase
            << " decision returned closed=" << closed << " (decision after "
            << decisionMs << " ms, close returned after " << closeMs << " ms)"
            << std::endl;
  return closed;
}

using Completions = std::map<quint64, std::vector<bool>>;

TXshSimpleLevelP makeTransitionLevel(ToonzScene *scene, const std::wstring &name) {
  TXshSimpleLevelP level = scene->createNewLevel(PLI_XSHLEVEL, name)->getSimpleLevel();
  require(level, "Cannot create native scene-transition vector level");
  for (int frame = 1; frame <= 3; ++frame) {
    TVectorImageP image = new TVectorImage;
    image->setPalette(level->getPalette());
    auto *stroke = new TStroke(std::vector<TThickPoint>{
        TThickPoint(-30, -10, 6), TThickPoint(0, 20, 6), TThickPoint(30, -10, 6)});
    stroke->setStyle(1);
    image->addStroke(stroke);
    level->setFrame(TFrameId(frame), image);
  }
  require(scene->getXsheet()->setCell(0, 0, TXshCell(level.getPointer(), TFrameId(1))),
          "Cannot expose native scene-transition artwork");
  scene->getCurrentCamera()->setRes(TDimension(80, 60));
  scene->getCurrentCamera()->setSize(TDimensionD(2.0, 1.5));
  level->getProperties()->setDirtyFlag(false);
  level->getPalette()->setDirtyFlag(false);
  return level;
}

bool hasInk(const QImage &image) {
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < image.width(); ++x) {
      const QRgb pixel = image.pixel(x, y);
      if (qAlpha(pixel) && qRed(pixel) < 200 && qGreen(pixel) < 200 && qBlue(pixel) < 200)
        return true;
    }
  return false;
}

void successfulIcon(IconGenerator *icons, TXshSimpleLevel *level, Completions &completions) {
  icons->remove(level, TFrameId(1));
  const quint64 token = icons->requestIcon(level, TFrameId(1));
  require(token, "Scene transition did not reopen native icon admission");
  waitUntil([&]() { return completions.count(token) != 0; },
            "Native icon generation did not finish after the scene decision");
  require(completions[token] == std::vector<bool>{true} &&
              hasInk(icons->getIcon(level, TFrameId(1), true, true).toImage()),
          "Scene transition did not resume visible native icon generation exactly once");
}

QByteArray fileBytes(const TFilePath &path) {
  QFile file(QString::fromStdWString(path.getWideString()));
  const bool opened = file.open(QIODevice::ReadOnly);
  require(opened, qPrintable(QString("Cannot read native scene-transition fixture file: %1 (%2)")
      .arg(file.fileName().left(512), file.errorString().left(160))));
  const QByteArray bytes = file.readAll();
  require(file.error() == QFileDevice::NoError,
          qPrintable(QString("Native scene-transition fixture read failed: %1 (%2)")
              .arg(file.fileName().left(512), file.errorString().left(160))));
  return bytes;
}

void sceneDecision(const QString &operation, const QString &choice,
                   const std::function<void()> &run,
                   const std::function<void()> &beforeChoice) {
  QObject context;
  QTimer poll, deadline;
  bool queued = false, clicked = false;
  QString failure;
  QObject::connect(&poll, &QTimer::timeout, &context, [&]() {
    if (queued || clicked || !failure.isEmpty()) return;
    queued = true;
    QTimer::singleShot(0, &context, [&]() {
      queued = false;
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog) return;
      try {
        bool expected = false;
        for (auto *label : dialog->findChildren<QLabel *>())
          expected |= label->text().contains(operation) &&
                      label->text().contains("the current scene has been modified.");
        require(expected, "Unexpected native scene-transition decision dialog");
        for (auto *button : dialog->findChildren<QPushButton *>())
          if (button->isVisible() && button->isEnabled() &&
              QString(button->text()).remove('&') == choice) {
            beforeChoice();
            clicked = true;
            button->click();
            return;
          }
      } catch (const std::exception &error) {
        failure = QString::fromUtf8(error.what());
        dialog->reject();
      } catch (...) {
        failure = "Unexpected native scene-transition decision callback exception";
        dialog->reject();
      }
    });
  });
  deadline.setSingleShot(true);
  QObject::connect(&deadline, &QTimer::timeout, &context, [&]() {
    failure = "Native " + operation + " did not finish its required " + choice + " decision";
    if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) dialog->reject();
  });
  poll.start(1);
  deadline.start(10000);
  run();
  require(failure.isEmpty(), qPrintable(failure));
  require(clicked, "Native scene transition did not deliver the actual decision button");
}

void sceneTransitionChecks() {
  auto *app = TApp::instance();
  auto *icons = IconGenerator::instance();
  const auto project = TProjectManager::instance()->getCurrentProject();
  require(bool(project), "Native scene-transition fixture has no current project");
  const QString scenesFolder = QString::fromStdWString(project->getFolder("scenes", true).getWideString());
  require(!scenesFolder.isEmpty() && QDir().mkpath(scenesFolder),
          "Cannot prepare native scene-transition project folder");
  QTemporaryDir directory(QDir(scenesFolder).filePath("icon-transition-XXXXXX"));
  require(directory.isValid(), "Cannot prepare native scene-transition source directory");
  const TFilePath loadPath(directory.filePath("load-source.tnz").toStdWString());
  const TFilePath drawingPath(directory.filePath("load-source.pli").toStdWString());
  {
    ToonzScene saved;
    saved.setProject(project);
    saved.setScenePath(loadPath);
    auto level = makeTransitionLevel(&saved, L"Loaded icon source");
    level->setPath(drawingPath, true);
    // makeTransitionLevel clears dirty flags for the later modal checks. This
    // newly authored saved input must explicitly enter the native writer;
    // saveSimpleLevel intentionally skips clean drawing/palette data.
    level->getProperties()->setDirtyFlag(true);
    level->getPalette()->setDirtyFlag(true);
    level->save(drawingPath);
    saved.saveCopy(loadPath);

    require(!fileBytes(drawingPath).isEmpty() && !fileBytes(loadPath).isEmpty(),
            "Native scene-transition save did not materialize both input files");
    ToonzScene reopened;
    reopened.setProject(project);
    reopened.load(loadPath);
    auto *reopenedBase = reopened.getLevelSet()->getLevel(L"Loaded icon source");
    auto *reopenedLevel = reopenedBase ? reopenedBase->getSimpleLevel() : nullptr;
    require(reopenedLevel && reopened.getLevelSet()->getLevelCount() == 1 &&
                reopenedLevel->getFrameCount() == 3 &&
                reopened.getXsheet()->getCell(0, 0) == TXshCell(reopenedLevel, TFrameId(1)) &&
                reopened.getCurrentCamera()->getRes() == TDimension(80, 60),
            "Native scene-transition saved scene did not reopen its level/exposure/camera");
    for (int frame = 1; frame <= 3; ++frame) {
      const TVectorImageP original = level->getFrame(TFrameId(frame), false);
      const TVectorImageP image = reopenedLevel->getFrame(TFrameId(frame), false);
      require(original && image && image->getStrokeCount() == 1 &&
                  image->getPalette() == reopenedLevel->getPalette() &&
                  image->getStroke(0)->getStyle() == original->getStroke(0)->getStyle() &&
                  image->getStroke(0)->getControlPointCount() == 3,
              "Native scene-transition PLI did not reopen its authored drawing");
      for (int point = 0; point < 3; ++point)
        require(image->getStroke(0)->getControlPoint(point) ==
                    original->getStroke(0)->getControlPoint(point),
                "Native scene-transition PLI changed authored control points");
    }
  }
  const auto loadProject = TProjectManager::instance()->loadSceneProject(loadPath);
  require(loadProject && loadProject->isCurrent(),
          "Native scene-transition source would require an unrelated project decision");
  const QByteArray savedScene = fileBytes(loadPath), savedDrawing = fileBytes(drawingPath);
  require(!savedScene.isEmpty() && !savedDrawing.isEmpty(),
          "Native scene-transition source files were empty");

  enum Operation { NewScene, CheckedLoad, UncheckedLoad };
  const std::vector<std::pair<Operation, bool>> cases{
      {NewScene, false}, {CheckedLoad, false}, {NewScene, true},
      {CheckedLoad, true}, {UncheckedLoad, true}};
  // QThreadStorage owners must outlive the dedicated workers that use them,
  // including the worker intentionally left running after a canceled decision.
  std::vector<std::shared_ptr<QThreadStorage<ThreadSentinel *>>> retainedStorages;
  std::vector<std::shared_ptr<ThreadLifetime>> retainedLifetimes;
  struct FailureDrain {
    IconGenerator *icons;
    bool complete = false;
    ~FailureDrain() {
      if (!complete) {
        icons->setTaskTestHook({});
        icons->shutdown();
      }
    }
  } failureDrain{icons};
  for (const auto &test : cases) {
    const Operation operation = test.first;
    const bool accepted = test.second;
    const QString name = operation == NewScene ? "New Scene" : "Load Scene";
    std::cout << "icon-lifecycle-native: " << name.toStdString() << ' '
              << (operation == UncheckedLoad ? "unchecked" : accepted ? "accepted" : "Cancel")
              << std::endl;
    icons->setTaskTestHook({});
    icons->clearRequests();
    waitUntil([&]() { return icons->lifecycleTestTasks().empty(); },
              "Earlier icons did not finish before a scene-transition case");
    QString resetError;
    const bool reset = resetNativeUiIntegrationScene(&resetError);
    require(reset, qPrintable(resetError));
    auto *source = app->getCurrentScene()->getScene();
    const auto sourcePin = app->getCurrentScene()->retainScene();
    auto level = makeTransitionLevel(source, L"Active transition source");
    const auto sourceImage = level->getFrame(TFrameId(1), false);
    const TFilePath sourcePath = source->getScenePath();
    const int history = TUndoManager::manager()->getHistoryCount();
    const int historyIndex = TUndoManager::manager()->getCurrentHistoryIndex();
    app->getCurrentScene()->setDirtyFlag(true);
    auto sourceUnchanged = [&]() {
      return app->getCurrentScene()->getScene() == source &&
          source->getScenePath() == sourcePath && source->getLevelSet()->getLevelCount() == 1 &&
          source->getLevelSet()->getLevel(level->getName()) == level.getPointer() &&
          source->getXsheet()->getCell(0, 0) == TXshCell(level.getPointer(), TFrameId(1)) &&
          level->getFrameCount() == 3 && level->getFrame(TFrameId(1), false) == sourceImage &&
          app->getCurrentScene()->getDirtyFlag() &&
          TUndoManager::manager()->getHistoryCount() == history &&
          TUndoManager::manager()->getCurrentHistoryIndex() == historyIndex;
    };
    Completions completions;
    int pausedPublications = 0, resumedRefreshes = 0;
    bool commandReturned = false;
    QObject context;
    QObject::connect(icons, &IconGenerator::iconRequestFinished, &context,
                     [&](quint64 token, bool generated) { completions[token].push_back(generated); });
    QObject::connect(icons, &IconGenerator::iconGenerated, &context, [&]() {
      if (icons->lifecycleTestPaused()) ++pausedPublications;
      else if (commandReturned && !IoCmd::isSceneTransitionInProgress()) ++resumedRefreshes;
    });
    const auto gate = std::make_shared<TaskGate>();
    const auto lifetime = std::make_shared<ThreadLifetime>();
    const auto storage = std::make_shared<QThreadStorage<ThreadSentinel *>>();
    retainedStorages.push_back(storage);
    retainedLifetimes.push_back(lifetime);
    ReleaseGate release{gate};
    gate->arm(0);
    icons->setTaskTestHook([gate, lifetime, storage](quint64 token) {
      if (!storage->hasLocalData()) storage->setLocalData(new ThreadSentinel(lifetime));
      gate->run(token);
    });
    icons->removeXsheetFrameIcons(source->getXsheet());
    icons->getXsheetFrameIcon(source->getXsheet(), 0, TDimension(80, 60), false);
    waitUntil([&]() { return gate->hasEntered(); },
              "Native scene-transition Xsheet renderer did not enter its worker");
    const quint64 active = gate->enteredToken();
    icons->remove(level.getPointer(), TFrameId(2));
    const quint64 queued = icons->requestIcon(level.getPointer(), TFrameId(2));
    require(active && queued && active != queued && icons->lifecycleTestTasks().size() >= 2,
            "Native scene transition did not retain active and queued renderers");
    auto refusedNestedTransitions = [&]() {
      IoCmd::newScene();
      const bool checked = IoCmd::loadScene(loadPath, false, true);
      const bool unchecked = IoCmd::loadScene(loadPath, false, false);
      const bool direct = IoCmd::saveSceneIfNeeded("Queued Change Project");
      QCloseEvent close;
      QApplication::sendEvent(app->getMainWindow(), &close);
      require(IoCmd::isSceneTransitionInProgress() && !checked && !unchecked && !direct &&
                  !close.isAccepted() && sourceUnchanged(),
              "Nested scene operation mutated a source still owned by its outer decision");
    };
    QString callbackFailure;
    bool pauseObserved = false, watchdogExpired = false;
    QTimer paused, watchdog;
    QObject::connect(&paused, &QTimer::timeout, &context, [&]() {
      if (!icons->lifecycleTestPaused() || pauseObserved) return;
      pauseObserved = true;
      try {
        require(accepted && sourceUnchanged() && !icons->isShutdownComplete() &&
                    lifetime->created.load() == 1 && !lifetime->destroyed.load(),
                "Native scene transition paused after clearing its active renderer source");
        refusedNestedTransitions();
        require(!icons->pauseForSceneChange(),
                "Reentrant native pause reported quiescence while its worker was still active");
        require(icons->requestIcon(level.getPointer(), TFrameId(3)) == 0,
                "Paused native scene transition admitted another icon request");
      } catch (const std::exception &error) {
        callbackFailure = QString::fromUtf8(error.what());
      } catch (...) {
        callbackFailure = "Unexpected native scene-transition pause callback exception";
      }
      // Admitted renderers already own their copied hook. The resumed executor
      // may receive a normal GUI refresh before this command returns.
      icons->setTaskTestHook({});
      gate->release();
    });
    watchdog.setSingleShot(true);
    QObject::connect(&watchdog, &QTimer::timeout, &context, [&]() {
      watchdogExpired = true;
      gate->release();
      if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) dialog->reject();
    });
    paused.start(1);
    watchdog.start(10000);
    bool loaded = false;
    auto run = [&]() {
      if (operation == NewScene) IoCmd::newScene();
      else loaded = IoCmd::loadScene(loadPath, false, operation == CheckedLoad);
    };
    if (operation == UncheckedLoad) run();
    else sceneDecision(name, accepted ? "Discard Changes" : "Cancel", run, [&]() {
      require(!icons->lifecycleTestPaused() && !icons->isShutdownComplete() &&
                  sourceUnchanged() && !completions.count(active) &&
                  !completions.count(queued) && !lifetime->destroyed.load(),
              "A pending scene decision prematurely retired its active native worker");
      refusedNestedTransitions();
    });
    commandReturned = true;
    paused.stop();
    watchdog.stop();
    require(callbackFailure.isEmpty(), qPrintable(callbackFailure));
    require(!watchdogExpired && !icons->lifecycleTestPaused() && !icons->isShutdownComplete() &&
                !IoCmd::isSceneTransitionInProgress() && pausedPublications == 0,
            "Native scene transition failed to restore admission or published while paused");
    if (!accepted) {
      require(!pauseObserved && !loaded && sourceUnchanged() &&
                  !completions.count(active) && !completions.count(queued) &&
                  !lifetime->destroyed.load(),
              "Canceling a native scene transition changed its source or retired its worker");
      gate->release();
      waitUntil([&]() { return completions.count(active) && completions.count(queued); },
                "Canceled scene transition did not retain its admitted icon work");
      require(completions[active] == std::vector<bool>{true} &&
                  completions[queued] == std::vector<bool>{true},
              "Canceled scene transition lost or duplicated admitted native results");
      require(hasInk(icons->getXsheetFrameIcon(source->getXsheet(), 0, TDimension(80, 60), true).toImage()),
              "Canceled scene transition's retained Xsheet renderer produced no artwork");
    } else {
      require(pauseObserved && (operation == NewScene || loaded) &&
                  app->getCurrentScene()->getScene() != source &&
                  completions[active] == std::vector<bool>{false} &&
                  completions[queued] == std::vector<bool>{false} &&
                  lifetime->created.load() == 1 && lifetime->destroyed.load() == 1 &&
                  icons->getIcon(level.getPointer(), TFrameId(2), true, true).isNull(),
              "Accepted scene transition did not retire old renderers before replacing their source");
      std::lock_guard<std::mutex> lock(gate->mutex);
      require(!gate->expired && gate->enteredTokens.count(active) == 1 &&
                  !gate->enteredTokens.count(queued),
              "Accepted scene transition ran queued old-source work");
    }
    icons->setTaskTestHook({});
    if (accepted) {
      waitUntil([&]() { return resumedRefreshes != 0; },
                "Accepted scene transition did not repaint after resuming native icon admission");
      require(pausedPublications == 0 && completions[active] == std::vector<bool>{false} &&
                  completions[queued] == std::vector<bool>{false},
              "Post-resume repaint fabricated a completion or published while paused");
    }
    auto *current = app->getCurrentScene()->getScene();
    if (accepted && operation != NewScene) {
      require(current->getScenePath() == loadPath &&
                  current->getLevelSet()->getLevelCount() == 1,
              "Native Load did not reopen the actual saved scene");
      auto *loadedLevel = current->getLevelSet()->getLevel(L"Loaded icon source");
      require(loadedLevel, "Native Load lost its persisted level name");
      level = loadedLevel->getSimpleLevel();
      require(level && level->getFrameCount() == 3 &&
                  current->getXsheet()->getCell(0, 0) == TXshCell(level.getPointer(), TFrameId(1)),
              "Native Load lost its persisted vector exposure");
    } else if (accepted) {
      require(current->getLevelSet()->getLevelCount() == 0,
              "Accepted native New did not create an empty scene");
      level = makeTransitionLevel(current, L"New scene icon source");
    }
    successfulIcon(icons, level.getPointer(), completions);
    require(fileBytes(loadPath) == savedScene && fileBytes(drawingPath) == savedDrawing,
            "Scene-transition acceptance changed its saved source files");
  }
  icons->setTaskTestHook({});
  icons->clearRequests();
  waitUntil([&]() { return icons->lifecycleTestTasks().empty(); },
            "Scene-transition icons did not finish before final fixture reset");
  QString error;
  const bool reset = resetNativeUiIntegrationScene(&error);
  require(reset, qPrintable(error));
  for (const auto &lifetime : retainedLifetimes)
    require(lifetime->created.load() == 1 && lifetime->destroyed.load() == 1,
            "Scene-transition fixture outlived an unretired native thread-storage sentinel");
  failureDrain.complete = true;
  std::cout << "icon-lifecycle-native: canceled/accepted New and checked/unchecked Load PASS" << std::endl;
}

// An icon of a drawing the person is editing. The renderer must work on the
// drawing as it was when the icon was requested: the editor adds strokes to
// the live drawing on this thread while the icon worker is still drawing.
TVectorImageP snapshotDrawing(TPalette *palette, int strokes) {
  TVectorImageP image = new TVectorImage;
  image->setPalette(palette);
  for (int index = 0; index < strokes; ++index) {
    const double x = (index % 40) * 8.0, y = (index / 40) * 8.0;
    auto *stroke = new TStroke(std::vector<TThickPoint>{
        TThickPoint(x, y, 2), TThickPoint(x + 4, y + 6, 2), TThickPoint(x + 8, y, 2)});
    stroke->setStyle(1);
    image->addStroke(stroke);
  }
  return image;
}

// Strokes far from the drawing: they change its bounding box, so the icon of
// the edited drawing cannot equal the icon of the original.
void addFarStrokes(TVectorImage *image, int count) {
  for (int index = 0; index < count; ++index) {
    auto *stroke = new TStroke(std::vector<TThickPoint>{
        TThickPoint(300 + index * 3, 300, 8), TThickPoint(310 + index * 3, 340, 8),
        TThickPoint(320 + index * 3, 300, 8)});
    stroke->setStyle(1);
    image->addStroke(stroke);
  }
}

class SnapshotProbe final {
public:
  SnapshotProbe(IconGenerator *icons, TXshSimpleLevel *level)
      : m_icons(icons), m_level(level) {
    QObject::connect(icons, &IconGenerator::iconRequestFinished, &m_context,
                     [this](quint64 token, bool generated) {
                       m_completions[token].push_back(generated);
                     });
  }
  ~SnapshotProbe() {
    release();
    m_icons->setTaskTestHook({});
    // A failed check leaves its tasks running on a level that dies with the
    // caller's scene: let them finish before that.
    QElapsedTimer deadline;
    deadline.start();
    while (!m_icons->lifecycleTestTasks().empty() && deadline.elapsed() < 10000)
      QApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 10);
  }

  // A new icon whose worker task waits, before it reads anything, until
  // release(). The renderer was built on this thread before the wait.
  quint64 requestParked() {
    release();
    m_gate = std::make_shared<TaskGate>();
    const auto gate = m_gate;
    m_icons->setTaskTestHook([gate](quint64 token) { gate->run(token); });
    m_icons->remove(m_level, TFrameId(1));
    QElapsedTimer clock;
    clock.start();
    const quint64 token = m_icons->requestIcon(m_level, TFrameId(1));
    m_requestNanoseconds = clock.nsecsElapsed();
    require(token != 0, "Native snapshot icon request was not admitted");
    gate->arm(token);
    waitUntil([&]() { return gate->hasEntered(); },
              "Native snapshot icon worker did not reach its task");
    return token;
  }
  void release() {
    if (m_gate) m_gate->release();
    m_gate.reset();
  }
  bool finished(quint64 token) const { return m_completions.count(token) != 0; }
  QImage finish(quint64 token) {
    waitUntil([&]() { return m_completions.count(token) != 0; },
              "Native snapshot icon did not finish");
    require(m_completions[token] == std::vector<bool>{true},
            "Native snapshot icon was not published exactly once");
    return m_icons->getIcon(m_level, TFrameId(1), true, true).toImage();
  }
  QImage render() {
    release();
    m_icons->setTaskTestHook({});
    m_icons->remove(m_level, TFrameId(1));
    const quint64 token = m_icons->requestIcon(m_level, TFrameId(1));
    require(token != 0, "Native snapshot icon request was not admitted");
    return finish(token);
  }

  // What the last parked request cost this thread, where its renderer is built.
  qint64 requestNanoseconds() const { return m_requestNanoseconds; }

private:
  IconGenerator *m_icons;
  TXshSimpleLevel *m_level;
  qint64 m_requestNanoseconds = 0;
  QObject m_context;
  Completions m_completions;
  std::shared_ptr<TaskGate> m_gate;
};

// The drawings whose icons are drawn from a copy: the vector and the mesh
// ones. The edit adds shapes far from the drawing, which changes its icon.
struct DrawingKind {
  const char *label;
  int levelType;
  const wchar_t *levelName;
  const char *file;  // A mesh level is a sequence of files: one per drawing
  TImageP (*drawing)(TPalette *palette);
  size_t (*shapes)(TImage *image);
  void (*addFarShapes)(TImage *image);
};

TMeshImageP meshDrawing(int meshes, double x0) {
  TMeshImageP image(new TMeshImage);
  for (int index = 0; index < meshes; ++index) {
    const double x = x0 + index * 40;
    TTextureMeshP mesh(new TTextureMesh);
    mesh->addVertex(TTextureVertex(RigidPoint(x, 0)));
    mesh->addVertex(TTextureVertex(RigidPoint(x + 30, 0)));
    mesh->addVertex(TTextureVertex(RigidPoint(x + 15, 30)));
    mesh->addFace(0, 1, 2);
    image->meshes().push_back(mesh);
  }
  image->setDpi(120, 120);
  return image;
}

const DrawingKind vectorKind{
    "vector", PLI_XSHLEVEL, L"Icon snapshot vector", "snapshot.pli",
    [](TPalette *palette) { return TImageP(snapshotDrawing(palette, 3).getPointer()); },
    [](TImage *image) { return size_t(static_cast<TVectorImage *>(image)->getStrokeCount()); },
    [](TImage *image) { addFarStrokes(static_cast<TVectorImage *>(image), 40); }};

const DrawingKind meshKind{
    "mesh", MESH_XSHLEVEL, L"Icon snapshot mesh", "snapshot..mesh",
    [](TPalette *) { return TImageP(meshDrawing(3, 0).getPointer()); },
    [](TImage *image) { return static_cast<TMeshImage *>(image)->meshes().size(); },
    [](TImage *image) {
      auto &meshes            = static_cast<TMeshImage *>(image)->meshes();
      const TMeshImageP extra = meshDrawing(40, 300);
      for (const auto &mesh : extra->meshes()) meshes.push_back(mesh);
    }};

// The drawing is in the image cache, so the editor owns the image the icon
// shows. Edits made after the request must not reach the icon.
void cachedDrawingSnapshotCheck(IconGenerator *icons, const DrawingKind &kind) {
  ToonzScene scene;
  TXshSimpleLevel *level =
      scene.createNewLevel(kind.levelType, kind.levelName)->getSimpleLevel();
  require(level, "Cannot create the native icon snapshot level");
  level->setFrame(TFrameId(1), kind.drawing(level->getPalette()));
  SnapshotProbe probe(icons, level);
  const QImage original = probe.render();
  const quint64 token = probe.requestParked();
  TImageP live = level->getFrame(TFrameId(1), true);
  require(live && kind.shapes(live.getPointer()) == 3, "The snapshot level lost its drawing");
  kind.addFarShapes(live.getPointer());
  probe.release();
  const QImage parked = probe.finish(token);
  const QImage edited = probe.render();
  require(original != edited, "Editing the drawing did not change its icon");
  require(parked == original,
          "An icon drew the live drawing that was edited after the request");
  icons->remove(level, TFrameId(1));
  std::cout << "icon-snapshot-native: cached " << kind.label
            << " drawing edited during its icon PASS" << std::endl;
}

// The drawing is not loaded when the icon is requested, so the worker builds
// it from the file. A person who opens it and edits it meanwhile puts the
// editor's image in the cache; the worker must not draw that one.
void unloadedDrawingSnapshotCheck(IconGenerator *icons, const DrawingKind &kind) {
  QTemporaryDir folder;
  require(folder.isValid(), "Cannot create the native icon snapshot folder");
  const QString file = folder.path() + "/" + kind.file;
  {
    TPaletteP palette = new TPalette;
    TLevelWriterP writer{TFilePath(file)};
    writer->getFrameWriter(TFrameId(1))->save(kind.drawing(palette.getPointer()));
  }
  ToonzScene scene;
  scene.setScenePath(TFilePath(folder.path() + "/scene.tnz"));
  TXshSimpleLevel *level =
      scene.createNewLevel(kind.levelType, kind.levelName)->getSimpleLevel();
  require(level, "Cannot create the native icon file level");
  level->setPath(TFilePath(file));
  level->load();
  SnapshotProbe probe(icons, level);
  const QImage original = probe.render();
  require(!TImageCache::instance()->isCached(level->getImageId(TFrameId(1))),
          "The file's drawing was cached by its own icon");
  const quint64 token = probe.requestParked();
  TImageP live = level->getFrame(TFrameId(1), true);
  require(live && kind.shapes(live.getPointer()) == 3, "The file's drawing did not load");
  kind.addFarShapes(live.getPointer());
  probe.release();
  const QImage parked = probe.finish(token);
  const QImage edited = probe.render();
  require(original != edited, "Editing the loaded drawing did not change its icon");
  require(parked == original,
          "An icon drew the image the editor loaded and edited after the request");
  icons->remove(level, TFrameId(1));
  std::cout << "icon-snapshot-native: " << kind.label
            << " drawing loaded and edited during its icon PASS" << std::endl;
}

// The editor reshapes and adds strokes without pause until the icon of the
// drawing is published. The drawing has just under a power of two strokes, so
// the first strokes added reallocate its stroke list.
void editUntilPublished(SnapshotProbe &probe, quint64 token, TVectorImage *drawing) {
  // A limit in time, not in edits: how many edits fit in one icon render
  // depends on the machine, and a slow renderer is not a stuck one.
  QElapsedTimer waited;
  waited.start();
  for (int tick = 0; !probe.finished(token); ++tick) {
    require(waited.elapsed() < 60000, "A native snapshot icon never finished");
    TStroke *stroke = drawing->getStroke(tick % drawing->getStrokeCount());
    const double shift = (tick % 7) * 0.25;
    const TThickPoint points[3] = {TThickPoint(shift, 0, 2), TThickPoint(4 + shift, 6, 2),
                                   TThickPoint(8 + shift, 0, 2)};
    stroke->reshape(points, 3);
    if (tick % 8 == 0 && drawing->getStrokeCount() < 2300) addFarStrokes(drawing, 1);
    if (tick % 64 == 63) QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
  }
}

void concurrentEditsCheck(IconGenerator *icons) {
  ToonzScene scene;
  TXshSimpleLevel *level =
      scene.createNewLevel(PLI_XSHLEVEL, L"Icon snapshot edits")->getSimpleLevel();
  require(level, "Cannot create the native icon edit level");
  SnapshotProbe probe(icons, level);
  qint64 slowestRequest = 0;
  for (int round = 0; round < 12; ++round) {
    TVectorImageP drawing = snapshotDrawing(level->getPalette(), 1023);
    level->setFrame(TFrameId(1), drawing);
    const quint64 token = probe.requestParked();
    slowestRequest = std::max(slowestRequest, probe.requestNanoseconds());
    probe.release();
    editUntilPublished(probe, token, drawing.getPointer());
    require(probe.finish(token).width() > 0, "A concurrent icon rendered nothing");
  }
  icons->remove(level, TFrameId(1));
  std::cout << "icon-snapshot-native: drawing edited until its icon renders PASS (slowest "
            << "request of a 1023-stroke drawing " << slowestRequest / 1000 << " us)"
            << std::endl;
}

// A Toonz raster drawing's icon is made of the drawing's own pixels and the
// level's palette: the renderer never needs a palette of its own.
void toonzRasterIconCheck(IconGenerator *icons) {
  ToonzScene scene;
  TXshSimpleLevel *level =
      scene.createNewLevel(TZP_XSHLEVEL, L"Icon toonz raster")->getSimpleLevel();
  require(level, "Cannot create the native Toonz raster icon level");
  TRasterCM32P raster(40, 30);
  raster->fill(TPixelCM32());
  for (int y = 10; y < 20; ++y)
    for (int x = 10; x < 30; ++x) raster->pixels(y)[x] = TPixelCM32(1, 0, 0);
  TToonzImageP image(new TToonzImage(raster, raster->getBounds()));
  image->setPalette(level->getPalette());
  level->setFrame(TFrameId(1), image);
  SnapshotProbe probe(icons, level);
  require(hasInk(probe.render()), "A Toonz raster drawing's icon shows no ink");
  icons->remove(level, TFrameId(1));

  // A wide Cast cover must fit inside the popup without stretching, even
  // when the level's first drawing has the same shape as the popup.
  TRasterCM32P wide(640, 360);
  wide->fill(TPixelCM32(1, 0, 0));
  TToonzImageP cover(new TToonzImage(wide, wide->getBounds()));
  cover->setPalette(level->getPalette());
  level->setFrame(TFrameId(2), cover);
  level->setCastCover(TFrameId(2));
  QImage preview;
  bool finished = false;
  QObject owner;
  icons->requestLevelPreview(&owner, TFilePath(), level, TDimension(384, 288),
                             [&](const QPixmap &pixmap) {
                               preview  = pixmap.toImage();
                               finished = true;
                             });
  waitUntil([&] { return finished; }, "Cast hover did not finish");
  require(preview.size() == QSize(384, 216) && hasInk(preview),
          "Cast hover did not preserve the selected Toonz raster cover");
  std::cout << "icon-snapshot-native: Toonz raster icon PASS" << std::endl;
}

// The icon of a frame of a scene, which the worker renders from the whole
// xsheet. The worker waits, as in SnapshotProbe, after its renderer was built.
class SceneIconProbe final {
public:
  SceneIconProbe(IconGenerator *icons, TXsheet *xsheet)
      : m_icons(icons), m_xsheet(xsheet) {
    QObject::connect(icons, &IconGenerator::iconRequestFinished, &m_context,
                     [this](quint64 token, bool generated) {
                       m_completions[token].push_back(generated);
                     });
  }
  ~SceneIconProbe() {
    release();
    m_icons->setTaskTestHook({});
    QElapsedTimer deadline;
    deadline.start();
    while (!m_icons->lifecycleTestTasks().empty() && deadline.elapsed() < 10000)
      QApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 10);
  }

  quint64 requestParked() {
    release();
    m_gate = std::make_shared<TaskGate>();
    const auto gate = m_gate;
    gate->arm(0);
    m_icons->setTaskTestHook([gate](quint64 token) { gate->run(token); });
    m_icons->removeXsheetFrameIcons(m_xsheet);
    m_icons->getXsheetFrameIcon(m_xsheet, 0, TDimension(80, 60), false);
    waitUntil([&]() { return gate->hasEntered(); },
              "Native scene icon worker did not reach its task");
    return gate->enteredToken();
  }
  void release() {
    if (m_gate) m_gate->release();
    m_gate.reset();
  }
  QImage finish(quint64 token) {
    waitUntil([&]() { return m_completions.count(token) != 0; },
              "Native scene icon did not finish");
    require(m_completions[token] == std::vector<bool>{true},
            "Native scene icon was not published exactly once");
    return m_icons->getXsheetFrameIcon(m_xsheet, 0, TDimension(80, 60), true).toImage();
  }
  QImage render() {
    const quint64 token = requestParked();
    release();
    return finish(token);
  }

private:
  IconGenerator *m_icons;
  TXsheet *m_xsheet;
  QObject m_context;
  Completions m_completions;
  std::shared_ptr<TaskGate> m_gate;
};

// Strokes across the view of the scene camera, which change its icon.
void addViewStrokes(TVectorImage *image, int count) {
  for (int index = 0; index < count; ++index) {
    auto *stroke = new TStroke(std::vector<TThickPoint>{
        TThickPoint(-45, -30 + index * 12, 8), TThickPoint(0, 0, 8),
        TThickPoint(45, 30 - index * 12, 8)});
    stroke->setStyle(1);
    image->addStroke(stroke);
  }
}

void exposeInSceneCamera(ToonzScene &scene, TXshSimpleLevel *level) {
  scene.getCurrentCamera()->setRes(TDimension(80, 60));
  scene.getCurrentCamera()->setSize(TDimensionD(2.0, 1.5));
  require(scene.getXsheet()->setCell(0, 0, TXshCell(level, TFrameId(1))),
          "Cannot expose the native scene icon drawing");
}

// The scene's drawing is in the image cache: edits after the request must not
// reach the icon its worker renders.
void cachedSceneSnapshotCheck(IconGenerator *icons) {
  ToonzScene scene;
  TXshSimpleLevel *level =
      scene.createNewLevel(PLI_XSHLEVEL, L"Scene icon cached")->getSimpleLevel();
  require(level, "Cannot create the native scene icon level");
  level->setFrame(TFrameId(1), snapshotDrawing(level->getPalette(), 3));
  exposeInSceneCamera(scene, level);
  SceneIconProbe probe(icons, scene.getXsheet());
  const QImage original = probe.render();
  const quint64 token = probe.requestParked();
  TVectorImageP live = level->getFrame(TFrameId(1), true);
  require(live && live->getStrokeCount() == 3, "The scene icon level lost its drawing");
  addViewStrokes(live.getPointer(), 4);
  probe.release();
  const QImage parked = probe.finish(token);
  const QImage edited = probe.render();
  require(original != edited, "Editing the drawing did not change the scene icon");
  require(parked == original, "A scene icon drew the live drawing edited after the request");
  icons->removeXsheetFrameIcons(scene.getXsheet());
  std::cout << "icon-snapshot-native: cached drawing in a scene icon PASS" << std::endl;
}

// The scene's drawing is not loaded when its icon is requested.
void unloadedSceneSnapshotCheck(IconGenerator *icons) {
  QTemporaryDir folder;
  require(folder.isValid(), "Cannot create the native scene icon folder");
  const QString file = folder.path() + "/scene.pli";
  {
    TPaletteP palette = new TPalette;
    TLevelWriterP writer{TFilePath(file)};
    writer->getFrameWriter(TFrameId(1))->save(snapshotDrawing(palette.getPointer(), 3));
  }
  ToonzScene scene;
  scene.setScenePath(TFilePath(folder.path() + "/scene.tnz"));
  TXshSimpleLevel *level =
      scene.createNewLevel(PLI_XSHLEVEL, L"Scene icon file")->getSimpleLevel();
  require(level, "Cannot create the native scene icon file level");
  level->setPath(TFilePath(file));
  level->load();
  exposeInSceneCamera(scene, level);
  SceneIconProbe probe(icons, scene.getXsheet());
  const QImage original = probe.render();
  require(!TImageCache::instance()->isCached(level->getImageId(TFrameId(1))),
          "The scene icon cached the file's drawing");
  const quint64 token = probe.requestParked();
  TVectorImageP live = level->getFrame(TFrameId(1), true);
  require(live && live->getStrokeCount() == 3, "The scene icon file's drawing did not load");
  addViewStrokes(live.getPointer(), 4);
  probe.release();
  const QImage parked = probe.finish(token);
  const QImage edited = probe.render();
  require(original != edited, "Editing the loaded drawing did not change the scene icon");
  require(parked == original,
          "A scene icon drew the image the editor loaded and edited after the request");
  icons->removeXsheetFrameIcons(scene.getXsheet());
  std::cout << "icon-snapshot-native: drawing loaded and edited during a scene icon PASS"
            << std::endl;
}

// The worker's render must not change what the editor reads: the image cache
// stays on, and the viewer's "Visualize Vector As Raster" stays as it is set.
void sceneRenderKeepsGlobalSettingsCheck(IconGenerator *icons) {
  ToonzScene scene;
  TXshSimpleLevel *level =
      scene.createNewLevel(PLI_XSHLEVEL, L"Scene icon settings")->getSimpleLevel();
  require(level, "Cannot create the native scene icon settings level");
  level->setFrame(TFrameId(1), snapshotDrawing(level->getPalette(), 3));
  exposeInSceneCamera(scene, level);
  struct RestoreRasterize {
    bool value = TXshSimpleLevel::m_rasterizePli;
    ~RestoreRasterize() { TXshSimpleLevel::m_rasterizePli = value; }
  } restore;
  TXshSimpleLevel::m_rasterizePli = true;

  SceneIconProbe probe(icons, scene.getXsheet());
  std::atomic<bool> stop{false}, cacheOff{false}, rasterizeOff{false};
  std::thread sampler([&]() {
    while (!stop) {
      if (!TImageCache::instance()->isEnabled()) cacheOff = true;
      if (!TXshSimpleLevel::m_rasterizePli) rasterizeOff = true;
    }
  });
  try {
    for (int round = 0; round < 12; ++round) probe.render();
  } catch (...) {
    stop = true;
    sampler.join();
    throw;
  }
  stop = true;
  sampler.join();
  require(!cacheOff, "A scene icon render turned the image cache off for every thread");
  require(!rasterizeOff,
          "A scene icon render turned Visualize Vector As Raster off for every thread");
  icons->removeXsheetFrameIcons(scene.getXsheet());
  std::cout << "icon-snapshot-native: scene icon renders leave the global settings PASS"
            << std::endl;
}

// The icon of a frame of a sub-xsheet, which the worker renders at that frame's
// row. Waits for the icon of the id the generator keeps for it.
QImage subXsheetIcon(IconGenerator *icons, TXshChildLevel *child, int frame) {
  icons->remove(child, TFrameId(frame));
  icons->getIcon(child, TFrameId(frame), false);
  QPixmap icon;
  waitUntil(
      [&]() {
        icon = icons->getIcon(child, TFrameId(frame), false, true);
        return !icon.isNull();
      },
      "Native sub-xsheet icon did not finish");
  return icon.toImage();
}

QImage xsheetRowIcon(IconGenerator *icons, TXsheet *xsheet, int row) {
  icons->removeXsheetFrameIcons(xsheet);
  icons->getXsheetFrameIcon(xsheet, row, TDimension(80, 60), false);
  QPixmap icon;
  waitUntil(
      [&]() {
        icon = icons->getXsheetFrameIcon(xsheet, row, TDimension(80, 60), true);
        return !icon.isNull();
      },
      "Native xsheet row icon did not finish");
  return icon.toImage();
}

// A sub-xsheet whose camera sees 2 x 1.5 inches, and a drawing level for its cells.
struct SubXsheet {
  TXshChildLevel *child;
  TXshSimpleLevel *level;
};

SubXsheet makeSubXsheet(ToonzScene &scene) {
  SubXsheet made{
      scene.createNewLevel(CHILD_XSHLEVEL, L"Icon sub-xsheet")->getChildLevel(),
      scene.createNewLevel(PLI_XSHLEVEL, L"Sub-xsheet icon drawings")->getSimpleLevel()};
  require(made.child && made.level, "Cannot create the native sub-xsheet icon levels");
  TCamera *camera = made.child->getXsheet()->getStageObjectTree()->getCurrentCamera();
  camera->setRes(TDimension(80, 60));
  camera->setSize(TDimensionD(2.0, 1.5));
  return made;
}

// Frame n of a sub-xsheet shows row n - 1 of its xsheet, not always the first.
void subXsheetFrameIconCheck(IconGenerator *icons) {
  ToonzScene scene;
  const SubXsheet sub = makeSubXsheet(scene);
  TXshChildLevel *child = sub.child;
  TXshSimpleLevel *level = sub.level;
  TXsheet *inner = child->getXsheet();
  level->setFrame(TFrameId(1), snapshotDrawing(level->getPalette(), 3));
  TVectorImageP second = snapshotDrawing(level->getPalette(), 3);
  addViewStrokes(second.getPointer(), 4);
  level->setFrame(TFrameId(2), second);
  require(inner->setCell(0, 0, TXshCell(level, TFrameId(1))) &&
              inner->setCell(1, 0, TXshCell(level, TFrameId(2))),
          "Cannot expose the native sub-xsheet icon drawings");

  const QImage firstRow = xsheetRowIcon(icons, inner, 0);
  const QImage secondRow = xsheetRowIcon(icons, inner, 1);
  require(firstRow != secondRow, "The two rows of the sub-xsheet draw the same icon");
  const QImage firstFrame = subXsheetIcon(icons, child, 1);
  const QImage secondFrame = subXsheetIcon(icons, child, 2);
  require(firstFrame != secondFrame, "Two frames of a sub-xsheet have the same icon");
  require(firstFrame == firstRow, "Frame 1 of a sub-xsheet did not show its first row");
  require(secondFrame == secondRow, "Frame 2 of a sub-xsheet did not show its second row");

  icons->remove(child, TFrameId(1));
  icons->remove(child, TFrameId(2));
  icons->removeXsheetFrameIcons(inner);
  waitUntil([&]() { return icons->lifecycleTestTasks().empty(); },
            "Native sub-xsheet icon tasks did not finish");
  std::cout << "icon-snapshot-native: sub-xsheet frame icons show their row PASS" << std::endl;
}

// Frame 1 of a sub-xsheet at a size, as the generator gives it once the worker is done.
QImage sizedSubXsheetIcon(IconGenerator *icons, TXshChildLevel *child, const TDimension &size) {
  QPixmap icon;
  waitUntil(
      [&]() {
        icon = icons->getSizedIcon(child, TFrameId(1), "", size);
        return !icon.isNull();
      },
      "Native sized sub-xsheet icon did not finish");
  return icon.toImage();
}

// Each size asked of a sub-xsheet frame is its own icon: the first size asked does not win.
void subXsheetSizedIconCheck(IconGenerator *icons) {
  ToonzScene scene;
  const SubXsheet sub = makeSubXsheet(scene);
  sub.level->setFrame(TFrameId(1), snapshotDrawing(sub.level->getPalette(), 3));
  require(sub.child->getXsheet()->setCell(0, 0, TXshCell(sub.level, TFrameId(1))),
          "Cannot expose the native sized sub-xsheet icon drawing");

  const TDimension smallSize(60, 45), large(100, 75);
  require(
      sizedSubXsheetIcon(icons, sub.child, smallSize).size() == QSize(60, 45),
      "The small icon of a sub-xsheet frame is not of the size asked");
  require(sizedSubXsheetIcon(icons, sub.child, large).size() == QSize(100, 75),
          "The large icon of a sub-xsheet frame got the icon of the size asked first");
  require(
      sizedSubXsheetIcon(icons, sub.child, smallSize).size() == QSize(60, 45),
      "Asking for the large icon of a sub-xsheet frame replaced its small "
      "icon");

  icons->remove(sub.child, TFrameId(1));
  require(
      icons->getSizedIcon(sub.child, TFrameId(1), "", smallSize).isNull(),
      "Removing a sub-xsheet frame's icon kept the icon of one of its sizes");
  icons->remove(sub.child, TFrameId(1));
  waitUntil([&]() { return icons->lifecycleTestTasks().empty(); },
            "Native sized sub-xsheet icon tasks did not finish");
  std::cout << "icon-snapshot-native: sub-xsheet icons of two sizes PASS" << std::endl;
}

// Invalidating the icon of an edited sub-xsheet frame regenerates it: nothing asks for
// the icon again, as the check only looks at what the generator holds.
void subXsheetInvalidateCheck(IconGenerator *icons) {
  ToonzScene scene;
  const SubXsheet sub = makeSubXsheet(scene);
  sub.level->setFrame(TFrameId(1), snapshotDrawing(sub.level->getPalette(), 3));
  require(sub.child->getXsheet()->setCell(0, 0, TXshCell(sub.level, TFrameId(1))),
          "Cannot expose the native invalidated sub-xsheet icon drawing");
  const QImage original = subXsheetIcon(icons, sub.child, 1);

  TVectorImageP live = sub.level->getFrame(TFrameId(1), true);
  require(live && live->getStrokeCount() == 3, "The sub-xsheet icon level lost its drawing");
  addViewStrokes(live.getPointer(), 4);
  icons->invalidate(sub.child, TFrameId(1));
  QPixmap regenerated;
  waitUntil(
      [&]() {
        regenerated = icons->getIcon(sub.child, TFrameId(1), false, true);
        return !regenerated.isNull();
      },
      "Invalidating a sub-xsheet frame did not regenerate its icon");
  require(regenerated.toImage() != original,
          "The regenerated sub-xsheet frame icon does not show the edit");

  icons->remove(sub.child, TFrameId(1));
  waitUntil([&]() { return icons->lifecycleTestTasks().empty(); },
            "Native invalidated sub-xsheet icon tasks did not finish");
  std::cout << "icon-snapshot-native: invalidated sub-xsheet icon regenerates PASS" << std::endl;
}

bool sameExtent(const Stage::OnionSkinExtent &a, const Stage::OnionSkinExtent &b) {
  return a.m_frontSize == b.m_frontSize && a.m_backSize == b.m_backSize &&
         a.m_firstFront == b.m_firstFront && a.m_firstBack == b.m_firstBack &&
         a.m_lastBackVisible == b.m_lastBackVisible &&
         a.m_shiftAndTrace == b.m_shiftAndTrace;
}

bool hasOnionSkins(const Stage::OnionSkinExtent &extent) {
  return extent.m_frontSize != 0 || extent.m_backSize != 0;
}

// The onion skins that a visit finds are kept by the visitor of that visit.
// The visits that the icon worker makes for a scene frame, and any other on
// another thread, leave the ones another visitor holds as they were.
void visitorKeepsOnionSkinExtentCheck(IconGenerator *icons) {
  ToonzScene scene;
  TXshSimpleLevel *level =
      scene.createNewLevel(PLI_XSHLEVEL, L"Onion skin extent")->getSimpleLevel();
  require(level, "Cannot create the native onion skin level");
  for (int frame = 1; frame <= 4; ++frame) {
    level->setFrame(TFrameId(frame), snapshotDrawing(level->getPalette(), frame));
    require(scene.getXsheet()->setCell(frame - 1, 0, TXshCell(level, TFrameId(frame))),
            "Cannot expose the native onion skin drawing");
  }
  scene.getCurrentCamera()->setRes(TDimension(80, 60));
  scene.getCurrentCamera()->setSize(TDimensionD(2.0, 1.5));

  OnionSkinMask ghosts, tracing;
  ghosts.enable(true);
  ghosts.setMos(-1, true);
  ghosts.setMos(1, true);
  ghosts.setMos(2, true);
  tracing.setShiftTraceStatus(OnionSkinMask::ENABLED);

  const ImagePainter::VisualSettings settings;
  auto visit = [&](RecordingVisitor &visitor, const OnionSkinMask &mask) {
    Stage::VisitArgs args;
    args.m_scene = &scene;
    args.m_xsh   = scene.getXsheet();
    args.m_row   = 1;
    args.m_col   = 0;
    args.m_osm   = &mask;
    Stage::visit(visitor, args);
  };
  RecordingVisitor onionSkin(settings), shiftAndTrace(settings);
  visit(onionSkin, ghosts);
  visit(shiftAndTrace, tracing);
  const Stage::OnionSkinExtent shown = onionSkin.m_onionSkin;
  require(hasOnionSkins(shown) && !shown.m_shiftAndTrace,
          "A visit with onion skin found none");
  require(shiftAndTrace.m_onionSkin.m_shiftAndTrace,
          "A visit with Shift and Trace did not find it enabled");

  Stage::OnionSkinExtent plain;
  std::exception_ptr failure;
  std::thread worker([&]() {
    try {
      RecordingVisitor visitor(settings);
      visit(visitor, OnionSkinMask());
      plain = visitor.m_onionSkin;
    } catch (...) {
      failure = std::current_exception();
    }
  });
  worker.join();
  if (failure) std::rethrow_exception(failure);
  SceneIconProbe probe(icons, scene.getXsheet());
  probe.render();
  icons->removeXsheetFrameIcons(scene.getXsheet());

  require(!hasOnionSkins(plain) && !plain.m_shiftAndTrace,
          "A visit without onion skin found some from another visit");
  require(sameExtent(onionSkin.m_onionSkin, shown),
          "Visits on another thread changed the onion skins of a visitor");
  require(shiftAndTrace.m_onionSkin.m_shiftAndTrace && !onionSkin.m_onionSkin.m_shiftAndTrace,
          "Visits on another thread changed Shift and Trace of a visitor");
  std::cout << "icon-snapshot-native: onion skins of a visit stay with its visitor PASS"
            << std::endl;
}

// The film strip icon and the small icon of a frame, both made
void makeBothIcons(IconGenerator *icons, TXshSimpleLevel *level) {
  icons->remove(level, TFrameId(1));
  icons->getIcon(level, TFrameId(1), true);
  icons->getIcon(level, TFrameId(1), false);
  waitUntil(
      [&]() {
        return !icons->getIcon(level, TFrameId(1), true, true).isNull() &&
               !icons->getIcon(level, TFrameId(1), false, true).isNull();
      },
      "Native film strip and small icons did not finish");
}

// Asks for the icons of the frame again, with the first worker task parked
// until the caller releases it. Returns how long the request took this thread.
class InvalidateProbe final {
public:
  InvalidateProbe(IconGenerator *icons, TXshSimpleLevel *level)
      : m_icons(icons), m_level(level), m_gate(std::make_shared<TaskGate>()) {
    const auto gate = m_gate;
    gate->arm(0);
    icons->setTaskTestHook([gate](quint64 token) { gate->run(token); });
  }
  ~InvalidateProbe() {
    m_gate->release();
    m_icons->setTaskTestHook({});
    QElapsedTimer deadline;
    deadline.start();
    while (!m_icons->lifecycleTestTasks().empty() && deadline.elapsed() < 10000)
      QApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 10);
  }

  qint64 invalidate(bool onlyFilmStrip) {
    QElapsedTimer clock;
    clock.start();
    m_icons->invalidate(m_level, TFrameId(1), onlyFilmStrip);
    const qint64 nanoseconds = clock.nsecsElapsed();
    waitUntil([&]() { return m_gate->hasEntered(); },
              "Native invalidated icon worker did not reach its task");
    return nanoseconds;
  }
  void finish() {
    m_gate->release();
    waitUntil([&]() { return m_icons->lifecycleTestTasks().empty(); },
              "Native invalidated icons did not finish");
  }

private:
  IconGenerator *m_icons;
  TXshSimpleLevel *m_level;
  std::shared_ptr<TaskGate> m_gate;
};

QImage iconOf(IconGenerator *icons, TXshSimpleLevel *level, bool filmStrip) {
  return icons->getIcon(level, TFrameId(1), filmStrip, true).toImage();
}

// A drawing that has icons in the film strip and in the small size has both
// asked for again when it changes. They draw one copy of the drawing, made when
// they are asked for: an edit after that reaches neither.
void invalidateSharedCopyCheck(IconGenerator *icons, const DrawingKind &kind) {
  ToonzScene scene;
  TXshSimpleLevel *level =
      scene.createNewLevel(kind.levelType, kind.levelName)->getSimpleLevel();
  require(level, "Cannot create the native invalidated icon level");
  level->setFrame(TFrameId(1), kind.drawing(level->getPalette()));
  makeBothIcons(icons, level);
  const QImage strip     = iconOf(icons, level, true),
               smallIcon = iconOf(icons, level, false);

  {
    InvalidateProbe probe(icons, level);
    probe.invalidate(false);
    TImageP live = level->getFrame(TFrameId(1), true);
    require(live && kind.shapes(live.getPointer()) == 3,
            "The invalidated icon level lost its drawing");
    kind.addFarShapes(live.getPointer());
    probe.finish();
  }
  require(iconOf(icons, level, true) == strip,
          "The film strip icon drew the drawing edited after it was asked for again");
  require(
      iconOf(icons, level, false) == smallIcon,
      "The small icon drew the drawing edited after it was asked for again");

  {
    InvalidateProbe probe(icons, level);
    probe.invalidate(false);
    probe.finish();
  }
  require(iconOf(icons, level, true) != strip &&
              iconOf(icons, level, false) != smallIcon,
          "Asking for the icons again did not show the edited drawing");
  icons->remove(level, TFrameId(1));
  std::cout << "icon-snapshot-native: " << kind.label
            << " icons asked for again draw one copy PASS" << std::endl;
}

// What the copy costs the GUI thread: a changed drawing with both icons has its
// icons asked for again, which copies it for the renderers. Reports the best of
// five requests for the film strip icon alone and for both icons.
void invalidateCostReport(IconGenerator *icons) {
  ToonzScene scene;
  TXshSimpleLevel *level =
      scene.createNewLevel(PLI_XSHLEVEL, L"Icon invalidate cost")->getSimpleLevel();
  require(level, "Cannot create the native invalidate cost level");
  level->setFrame(TFrameId(1), snapshotDrawing(level->getPalette(), 1023));
  makeBothIcons(icons, level);
  qint64 filmStripOnly = std::numeric_limits<qint64>::max(), both = filmStripOnly;
  for (int round = 0; round < 5; ++round)
    for (const bool onlyFilmStrip : {true, false}) {
      InvalidateProbe probe(icons, level);
      qint64 &best = onlyFilmStrip ? filmStripOnly : both;
      best = std::min(best, probe.invalidate(onlyFilmStrip));
      probe.finish();
    }
  icons->remove(level, TFrameId(1));
  std::cout << "icon-snapshot-native: asking for the icons of a 1023-stroke drawing again took "
            << filmStripOnly / 1000 << " us for the film strip icon, " << both / 1000
            << " us for both icons" << std::endl;
}

void browserScenePreviewCheck() {
  QTemporaryDir dir;
  require(dir.isValid(), "Cannot prepare scene hover fixture");
  const TFilePath scenePath(dir.filePath("hover.tnz"));
  const TFilePath drawingPath(dir.filePath("hover.pli"));
  auto *current = TApp::instance()->getCurrentScene()->getScene();
  {
    ToonzScene saved;
    saved.setProject(TProjectManager::instance()->getCurrentProject());
    saved.setScenePath(scenePath);
    auto level = makeTransitionLevel(&saved, L"Hover drawing");
    saved.getCurrentCamera()->setRes(TDimension(640, 480));
    saved.getProperties()->setBgColor(TPixel32::White);
    level->setPath(drawingPath, true);
    level->getProperties()->setDirtyFlag(true);
    level->getPalette()->setDirtyFlag(true);
    level->save(drawingPath);
    saved.saveCopy(scenePath);
  }

  // No sceneIcons PNG exists. Only loading the TNZ and its PLI can yield ink.
  require(!QFileInfo::exists(ToonzScene::getIconPath(scenePath).getQString()),
          "Scene hover fixture unexpectedly has a thumbnail");
  const auto checkPreview = [&](const QString &path) {
    bool finished = false;
    QImage preview;
    QObject owner;
    BrowserScenePreview::request(&owner, path, 384, [&](const QImage &image) {
      preview  = image;
      finished = true;
    });
    waitUntil([&] { return finished; }, "Scene hover renderer did not finish",
              ShellThumbnail::TimeoutMs + 5000);
    require(preview.size() == QSize(384, 288) && hasInk(preview) &&
                TApp::instance()->getCurrentScene()->getScene() == current,
            "Scene hover did not render the saved drawing independently");
  };
  checkPreview(scenePath.getQString());
  const QString backup = scenePath.getQString() + ".bak";
  require(QFile::rename(scenePath.getQString(), backup),
          "Cannot prepare the scene backup hover fixture");
  checkPreview(backup);
}

void browserBackupIconCheck(IconGenerator *icons) {
  QTemporaryDir dir;
  require(dir.isValid(), "Cannot create backup preview fixture");
  const QString name   = "drawing.v2.png";
  const QString backup = name + ".BAK";
  const QString frame  = "other.0002.png.bak";
  const auto save      = [&](const QString &leaf, Qt::GlobalColor color) {
    QImage image(leaf == backup ? QSize(384, 288) : QSize(80, 60),
                 QImage::Format_ARGB32);
    image.fill(color);
    require(image.save(dir.filePath(leaf), "PNG"),
                 "Cannot write backup fixture");
  };
  save(name, Qt::red);
  save(backup, Qt::blue);
  save(frame, Qt::green);
  save(name + ".bak1", Qt::yellow);

  FileBrowser browser(nullptr, Qt::WindowFlags(), false, true,
                      FileBrowser::Mode::BrowserPanel);
  auto *viewer = browser.findChild<DvItemViewer *>();
  require(viewer, "File Browser has no item viewer");
  auto *panel         = viewer->getPanel();
  const bool advanced = panel->isAdvancedDisplay();
  panel->setAdvancedDisplay(false);
  auto *toggle = browser.findChild<QCheckBox *>("ShowBackups");
  require(toggle, "Missing Browser backup option");
  const bool previous = toggle->isChecked();
  toggle->setChecked(false);
  browser.setFolder(TFilePath(dir.path()));
  const auto row = [&](const QString &leaf) {
    int found = -1;
    for (int i = 0; i < browser.getItemCount(); ++i) {
      if (browser.getItemData(i, FileBrowser::Name).toString() == leaf) {
        require(found < 0, "Duplicate Browser entry");
        found = i;
      }
    }
    return found;
  };
  require(row(name) >= 0 && row(backup) < 0 && row(frame) < 0,
          "Hidden backups leaked into the Browser");
  toggle->setChecked(true);
  const int index = row(backup);
  require(index >= 0 && row(frame) >= 0 && row(name + ".bak1") < 0 &&
              browser.getItemData(index, FileBrowser::FileType).toString() ==
                  "PNG" &&
              browser.getItemData(index, FileBrowser::FullPath).toString() ==
                  TFilePath(dir.filePath(backup)).getQString(),
          "Backup type, name, or path is wrong");

  const auto preview = [&](const QString &leaf) {
    const TFilePath path(dir.filePath(leaf));
    waitUntil([&]() { return !icons->getIcon(path).isNull(); },
              "Browser backup preview did not finish");
    return browser.getItemData(row(leaf), FileBrowser::Thumbnail)
        .value<QPixmap>()
        .toImage();
  };
  const QImage original = preview(name);
  const QImage saved    = preview(backup);
  const QImage orphan   = preview(frame);
  require(original.pixelColor(40, 30) == QColor(Qt::red),
          "Browser preview lost the original's dotted file name");
  require(saved.pixelColor(40, 30) == QColor(Qt::blue),
          "Browser preview did not read the selected backup's bytes");
  require(orphan.pixelColor(40, 30) == QColor(Qt::green),
          "Browser preview failed for a backup without its original");
  require(original.pixelColor(2, 50) == QColor(Qt::red) &&
              saved.pixelColor(2, 50) != QColor(Qt::blue) &&
              icons->getIcon(TFilePath(dir.filePath(backup)))
                      .toImage()
                      .pixelColor(2, 50) == QColor(Qt::blue),
          "Backup overlay missing or applied to cached imagery");

  panel->setAdvancedDisplay(true);
  auto *slider = browser.findChild<QSlider *>("browserThumbSizeSlider");
  require(slider && slider->minimum() == 40 && slider->maximum() == 400,
          "Browser thumbnail size slider missing or out of range");
  const int priorWidth = slider->value();
  slider->setValue(192);
  const QSize size(192, 144);
  require(panel->getIconSize() == size, "Slider did not resize Browser cells");
  waitUntil([&]() { return panel->getRenderIconSize() == size; },
            "Browser did not commit its new thumbnail resolution");

  // Ask through the Browser, then inspect the cache without queuing work.
  const TFilePath path(dir.filePath(backup));
  const QSize pixels = size * panel->devicePixelRatioF();
  const TDimension dim(pixels.width(), pixels.height());
  browser.getItemData(index, FileBrowser::Thumbnail);
  waitUntil([&]() { return !icons->peekSizedIcon(path, dim).isNull(); },
            "Browser did not request a full-size backup preview");
  const QImage large = browser.getItemData(index, FileBrowser::Thumbnail)
                           .value<QPixmap>()
                           .toImage();
  const QImage cached = icons->peekSizedIcon(path, dim).toImage();
  const QPoint band(2,
                    pixels.height() - qRound(8 * panel->devicePixelRatioF()));
  require(large.size() == pixels && cached.width() > 80 &&
              large.pixelColor(large.rect().center()) == QColor(Qt::blue) &&
              large.pixelColor(band) != QColor(Qt::blue) &&
              cached.pixelColor(band) == QColor(Qt::blue),
          "Large backup preview lost its content or marked the cached image");
  icons->remove(path);
  require(icons->peekSizedIcon(path, dim).isNull() &&
              icons->peekSizedIcon(path, TDimension(80, 60)).isNull(),
          "Removing a backup did not invalidate all preview sizes");
  slider->setValue(priorWidth);
  panel->setAdvancedDisplay(false);
  require(panel->getIconSize() == QSize(80, 60),
          "Disabling Advanced Display did not restore standard thumbnails");

  const bool hover = panel->previewOnHover();
  panel->setPreviewOnHover(true);
  viewer->updateContentSize();
  const auto selected = panel->getSelectedIndices();
  const QRect cell    = panel->index2pos(index);
  QHelpEvent help(QEvent::ToolTip, cell.center(),
                  panel->mapToGlobal(cell.center()));
  QApplication::sendEvent(panel, &help);
  QPointer<QFrame> popup;
  waitUntil(
      [&]() {
        popup = panel->findChild<QFrame *>("BrowserHoverPreview");
        if (!popup || popup->isHidden()) return false;
        auto *image = popup->findChild<QLabel *>("BrowserHoverImage");
        if (!image) return false;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        const QImage shown = image->pixmap().toImage();
#else
        const QImage shown = image->pixmap(Qt::ReturnByValue).toImage();
#endif
        return shown.width() > 80 &&
               shown.pixelColor(shown.rect().center()) == QColor(Qt::blue);
      },
      "Hover did not load a large preview of the backup");
  auto *caption = popup->findChild<QLabel *>("BrowserHoverCaption");
  require(caption && caption->text().startsWith("BACKUP") &&
              caption->text().contains(backup),
          "Hover preview did not identify the backup");
  require(panel->getSelectedIndices() == selected &&
              panel->index2pos(index) == cell &&
              panel->getIconSize() == QSize(80, 60) &&
              !panel->isAdvancedDisplay(),
          "Hover changed the Browser selection or thumbnail layout");
  QEvent leave(QEvent::Leave);
  QApplication::sendEvent(panel, &leave);
  require(!popup || popup->isHidden(),
          "Leaving the Browser kept its preview open");
  panel->setPreviewOnHover(hover);
  panel->setAdvancedDisplay(advanced);

  auto *selection = panel->getSelection();
  std::unique_ptr<QMenu> menu;
  const auto restoreAction = [&](int clicked) {
    menu.reset(browser.getContextMenu(&browser, clicked));
    return menu ? menu->findChild<QAction *>("RestoreBackup") : nullptr;
  };
  selection->select(row(name));
  require(!restoreAction(row(name)), "Restore appeared for an original");
  selection->select(index);
  require(!restoreAction(index), "Restore appeared for a mixed selection");
  selection->select(row(name), false);
  QAction *action = restoreAction(index);
  require(action, "Restore missing from a backup's context menu");

  // Accept the proposed name, then cancel at the actual overwrite warning.
  bool prefilled = false;
  bool warned    = false;
  QTimer poll;
  QObject::connect(&poll, &QTimer::timeout, &browser, [&]() {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog) return;
    if (auto *input = qobject_cast<QInputDialog *>(dialog)) {
      if (!prefilled && input->textValue() == name) {
        prefilled = true;
        input->accept();
        return;
      }
    } else if (auto *warning = qobject_cast<QMessageBox *>(dialog)) {
      warned = warning->icon() == QMessageBox::Warning &&
               warning->text().contains(name) &&
               warning->defaultButton() == warning->button(QMessageBox::Cancel);
    }
    dialog->reject();
  });
  poll.start(10);
  action->trigger();
  poll.stop();
  require(prefilled && warned && QFile::exists(dir.filePath(backup)) &&
              QImage(dir.filePath(name)).pixelColor(40, 30) == QColor(Qt::red),
          "Canceling the overwrite warning failed to protect both files");

  selection->selectNone();
  selection->select(row(frame));
  action = restoreAction(row(frame));
  require(action, "Restore missing for a backup without its original");
  poll.start(10);  // Dismiss an unexpected error instead of blocking the runner.
  action->trigger();
  poll.stop();
  require(!QFile::exists(dir.filePath(frame)) &&
              QImage(dir.filePath("other.0002.png")).pixelColor(40, 30) ==
                  QColor(Qt::green),
          "Restore failed to move only the selected backup frame");

  toggle->setChecked(false);
  require(row(backup) < 0 && row(frame) < 0 && row(name) >= 0,
          "Browser did not hide backups on toggle");
  toggle->setChecked(previous);
  for (const QString &leaf : {name, backup, frame})
    icons->remove(TFilePath(dir.filePath(leaf)));
}

void runIconSnapshotNativeChecks(IconGenerator *icons) {
  browserBackupIconCheck(icons);
  browserScenePreviewCheck();
  runBrowserBackupRestoreTest();
  for (const DrawingKind *kind : {&vectorKind, &meshKind}) {
    cachedDrawingSnapshotCheck(icons, *kind);
    unloadedDrawingSnapshotCheck(icons, *kind);
  }
  concurrentEditsCheck(icons);
  toonzRasterIconCheck(icons);
  cachedSceneSnapshotCheck(icons);
  unloadedSceneSnapshotCheck(icons);
  sceneRenderKeepsGlobalSettingsCheck(icons);
  subXsheetFrameIconCheck(icons);
  subXsheetSizedIconCheck(icons);
  subXsheetInvalidateCheck(icons);
  visitorKeepsOnionSkinExtentCheck(icons);
  for (const DrawingKind *kind : {&vectorKind, &meshKind})
    invalidateSharedCopyCheck(icons, *kind);
  invalidateCostReport(icons);
}
}  // namespace

void runIconLifecycleNativeChecks(NativeIconQuitScenario scenario) {
  const bool preserveReplacement = scenario == NativeIconQuitScenario::PreserveReplacement;
  auto *icons = IconGenerator::instance();
  require(!icons->isShutdownComplete(),
          "Native icon lifecycle checks began after terminal shutdown");
  auto *app = TApp::instance();
  try {
    sceneRetentionChecks();
    sceneTransitionChecks();
    waitUntil([&]() { return icons->lifecycleTestTasks().empty(); },
              "Earlier native icon requests did not finish before lifecycle checks");
    QString resetError;
    const bool reset = resetNativeUiIntegrationScene(&resetError);
    require(reset, qPrintable(resetError));
    ToonzScene *source = app->getCurrentScene()->getScene();
    QPointer<QMainWindow> window = app->getMainWindow();
    require(source && window && window->isVisible(),
            "Native Quit lifecycle fixture has no visible application window");
    TXshSimpleLevelP level = source->createNewLevel(PLI_XSHLEVEL, L"Icon lifecycle fixture")
                                ->getSimpleLevel();
    require(level, "Cannot create native icon lifecycle vector level");
    for (int frame = 1; frame <= 5; ++frame) {
      TVectorImageP image = new TVectorImage;
      image->setPalette(level->getPalette());
      auto *stroke = new TStroke(std::vector<TThickPoint>{
          TThickPoint(-30, -10, 6), TThickPoint(0, 20, 6), TThickPoint(30, -10, 6)});
      stroke->setStyle(1);
      image->addStroke(stroke);
      level->setFrame(TFrameId(frame), image);
    }
    level->getProperties()->setDirtyFlag(false);
    level->getPalette()->setDirtyFlag(false);
    app->getCurrentScene()->setDirtyFlag(true);
    const int levelCount = source->getLevelSet()->getLevelCount();
    require(!closeThroughNativePrompt(window, "Cancel", "Cancel") && window && window->isVisible() &&
                !icons->isShutdownComplete() && app->getCurrentScene()->getScene() == source &&
                source->getLevelSet()->getLevelCount() == levelCount &&
                source->getLevelSet()->getLevel(level->getName()) == level.getPointer() &&
                app->getCurrentScene()->getDirtyFlag(),
            "Canceling actual Quit stopped icons or cleared the scene");
    icons->clearRequests();
    waitUntil([&]() { return icons->lifecycleTestTasks().empty(); },
              "Canceled Quit left earlier icon requests unsettled");
    std::map<quint64, std::vector<bool>> completions;
    int publications = 0;
    QObject connectionContext;
    QObject::connect(icons, &IconGenerator::iconRequestFinished, &connectionContext,
                     [&](quint64 token, bool generated) { completions[token].push_back(generated); });
    QObject::connect(icons, &IconGenerator::iconGenerated, &connectionContext,
                     [&]() { ++publications; });

    // A real successful renderer establishes that this fixture is capable of
    // producing a visible native vector icon before publication is disabled.
    icons->remove(level.getPointer(), TFrameId(1));
    const auto beforeNormal = icons->lifecycleTestTasks();
    const quint64 normal = icons->requestIcon(level.getPointer(), TFrameId(1));
    require(normal != 0, "Native lifecycle success request was not admitted");
    const auto normalTask = taskFor(beforeNormal, icons->lifecycleTestTasks());
    waitUntil([&]() { return completions.count(normal) != 0; },
              "Native lifecycle success request did not finish");
    require(completions[normal] == std::vector<bool>{true},
            "Native lifecycle success request did not publish exactly once");
    const QImage visible = icons->getIcon(level.getPointer(), TFrameId(1), true, true).toImage();
    bool ink = false;
    for (int y = 0; y < visible.height() && !ink; ++y)
      for (int x = 0; x < visible.width(); ++x) {
        const QRgb pixel = visible.pixel(x, y);
        if (qAlpha(pixel) && qRed(pixel) < 200 && qGreen(pixel) < 200 && qBlue(pixel) < 200) {
          ink = true;
          break;
        }
      }
    require(!visible.isNull() && ink,
            "Native lifecycle fixture rendered no visible vector artwork");
    icons->onTerminated(normalTask);  // Deliberately late, already completed.

    const auto failureGate = std::make_shared<TaskGate>();
    failureGate->throwOnEntry = true;
    ReleaseGate releaseFailure{failureGate};
    icons->setTaskTestHook([failureGate](quint64 token) { failureGate->run(token); });
    const auto beforeFailure = icons->lifecycleTestTasks();
    const quint64 failed = icons->requestIcon(level.getPointer(), TFrameId(2));
    failureGate->arm(failed);
    require(failed != 0, "Native lifecycle failure request was not admitted");
    const auto failedTask = taskFor(beforeFailure, icons->lifecycleTestTasks());
    waitUntil([&]() { return completions.count(failed) != 0; },
              "Native lifecycle exception did not resolve its request");
    require(completions[failed] == std::vector<bool>{false} &&
                icons->getIcon(level.getPointer(), TFrameId(2), true, true).isNull(),
            "Failed native icon request published a result or completed twice");
    icons->onTerminated(failedTask);

    // An admitted Xsheet renderer can belong to a scene replaced BEFORE Quit.
    // Expire its real retirement timer while the worker is still held; only
    // the renderer's admission lease may keep this source alive.
    {
      ToonzScene replacementScene;
      TSceneHandle handle;
      auto *oldScene = new ToonzScene;
      oldScene->getCurrentCamera()->setRes(TDimension(80, 60));
      QPointer<TXshSimpleLevel> oldLevel = oldScene->createNewLevel(
          PLI_XSHLEVEL, L"Older admitted Xsheet source")->getSimpleLevel();
      TVectorImageP image = new TVectorImage;
      image->setPalette(oldLevel->getPalette());
      auto *stroke = new TStroke(std::vector<TThickPoint>{
          TThickPoint(-10, 0, 3), TThickPoint(0, 5, 3), TThickPoint(10, 0, 3)});
      stroke->setStyle(1);
      image->addStroke(stroke);
      oldLevel->setFrame(TFrameId(1), image);
      require(oldScene->getXsheet()->setCell(0, 0, TXshCell(oldLevel.data(), TFrameId(1))),
              "Cannot expose older admitted Xsheet source");
      handle.setScene(oldScene);
      const auto oldGate = std::make_shared<TaskGate>();
      ReleaseGate releaseOld{oldGate};
      oldGate->arm(0);
      icons->setTaskTestHook([oldGate](quint64 token) { oldGate->run(token); });
      icons->getXsheetFrameIcon(oldScene->getXsheet(), 0, TDimension(80, 60), false);
      waitUntil([&]() { return oldGate->hasEntered(); },
                "Older native Xsheet renderer did not enter its real worker");
      const quint64 oldRequest = oldGate->enteredToken();
      handle.setScene(&replacementScene);
      expireSceneRetirements(&handle);
      require(oldLevel && oldScene->getXsheet()->getCell(0, 0).m_level.getPointer() == oldLevel.data(),
              "Retirement invalidated an already-admitted Xsheet renderer");
      oldGate->release();
      waitUntil([&]() { return completions.count(oldRequest) != 0; },
                "Older admitted Xsheet renderer did not complete");
      require(completions[oldRequest] == std::vector<bool>{true},
              "Retained older Xsheet source failed native rendering");
      waitUntil([&]() {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        return oldLevel.isNull();
      }, "Completed Xsheet renderer did not release its retired source");
      icons->setTaskTestHook({});
    }
    std::cout << "icon-lifecycle-native: already-retired Xsheet reader PASS" << std::endl;
    runIconSnapshotNativeChecks(icons);
    // Rendering/settings probes need the live application. No scene or worker
    // is restarted after the terminal MainWindow close below.
    runIconWorkerSettingsNativeChecks();

    QTemporaryDir loadDirectory;
    require(loadDirectory.isValid(), "Cannot prepare native shutdown load source");
    const TFilePath loadPath((loadDirectory.path() + "/queued-load.tnz").toStdWString());
    {
      ToonzScene loadSource;
      loadSource.saveCopy(loadPath);
    }
    require(QFileInfo(QString::fromStdWString(loadPath.getWideString())).isFile(),
            "Native queued Load fixture did not save its real scene");
    const TFilePath originalPath = source->getScenePath();
    const int originalHistory = TUndoManager::manager()->getHistoryCount();
    const int originalHistoryIndex = TUndoManager::manager()->getCurrentHistoryIndex();

    std::unique_ptr<ToonzScene> preparedReplacement;
    QPointer<TXshLevel> replacementLevel;
    if (preserveReplacement) {
      preparedReplacement.reset(new ToonzScene);
      TProjectManager::instance()->initializeScene(preparedReplacement.get());
      replacementLevel = preparedReplacement->createNewLevel(
          PLI_XSHLEVEL, L"Unreviewed shutdown replacement");
      require(replacementLevel && !preparedReplacement->getScenePath().isEmpty() &&
                  preparedReplacement->getProject()->isCurrent(),
              "Native Quit replacement lacks a valid initialized scene/project");
    }

    const auto gate = std::make_shared<TaskGate>();
    const auto threadLifetime = std::make_shared<ThreadLifetime>();
    const auto threadStorage = std::make_shared<QThreadStorage<ThreadSentinel *>>();
    ReleaseGate releaseActive{gate};
    icons->setTaskTestHook([gate, threadLifetime, threadStorage](quint64 token) {
      if (!threadStorage->hasLocalData())
        threadStorage->setLocalData(new ThreadSentinel(threadLifetime));
      gate->run(token);
    });
    const quint64 active = icons->requestIcon(level.getPointer(), TFrameId(3));
    gate->arm(active);
    require(active != 0, "Native lifecycle active request was not admitted");
    waitUntil([&]() { return gate->hasEntered(); },
              "Native icon worker did not reach its real execution boundary");
    icons->remove(level.getPointer(), TFrameId(3));
    const quint64 replacement = icons->requestIcon(level.getPointer(), TFrameId(3));
    const quint64 queued = icons->requestIcon(level.getPointer(), TFrameId(4));
    require(replacement && queued && active != replacement && replacement != queued,
            "Native lifecycle fixture did not queue distinct superseded generations");
    const auto outstanding = icons->lifecycleTestTasks();
    require(outstanding.size() >= 3,
            "Native lifecycle tracking omitted a superseded active task");
    publications = 0;
    bool releaseDelivered = false, refusedDuringDrain = false, watchdogExpired = false;
    bool nestedDrainComplete = false, sourceAliveDuringDrain = false;
    bool commandsRefused = false, replacementRetained = false;
    QString queuedFailure;
    ToonzScene *replacementDuringDrain = nullptr;
    QTimer watchdog;
    watchdog.setSingleShot(true);
    QObject::connect(&watchdog, &QTimer::timeout, &connectionContext, [&]() {
      watchdogExpired = true;
      gate->release();  // Failure remains safe: never leave a paused worker.
    });
    watchdog.start(10000);
    QTimer releaseWhenStopping;
    QObject::connect(&releaseWhenStopping, &QTimer::timeout, &connectionContext, [&]() {
      // The real Quit prompt also pumps events. Do not release the worker until
      // the accepted-close path has actually closed icon request admission.
      if (!icons->lifecycleTestStopping() || releaseDelivered) return;
      releaseDelivered = true;
      try {
      IoCmd::newScene();
      const bool checkedLoad = IoCmd::loadScene(loadPath, false, true);
      const bool uncheckedLoad = IoCmd::loadScene(loadPath, false, false);
      const bool directClear = IoCmd::saveSceneIfNeeded("Queued Change Project");
      QCloseEvent nestedClose;
      QApplication::sendEvent(window, &nestedClose);
      commandsRefused = IoCmd::isSceneTransitionInProgress() && !checkedLoad &&
          !uncheckedLoad && !directClear && !nestedClose.isAccepted() && window->isVisible() &&
          app->getCurrentScene()->getScene() == source &&
          source->getScenePath() == originalPath && app->getCurrentScene()->getDirtyFlag() &&
          TUndoManager::manager()->getHistoryCount() == originalHistory &&
          TUndoManager::manager()->getCurrentHistoryIndex() == originalHistoryIndex;

      // A low-level replacement can bypass command entrypoints. Its old scene
      // timer must not invalidate the blocked source reader or clear this new,
      // unreviewed scene when the accepted Quit resumes.
      if (preserveReplacement) {
        replacementDuringDrain = preparedReplacement.release();
        app->getCurrentScene()->setScene(replacementDuringDrain);
        app->getCurrentScene()->setDirtyFlag(true);
        expireSceneRetirements(app->getCurrentScene());
        replacementRetained = app->getCurrentScene()->getScene() == replacementDuringDrain &&
            replacementDuringDrain->getLevelSet()->getLevelCount() == 1;
      }
      sourceAliveDuringDrain = source->getLevelSet()->getLevelCount() == levelCount &&
          source->getLevelSet()->getLevel(level->getName()) == level.getPointer() &&
          level->getFrameCount() == 5;
      refusedDuringDrain = !icons->isShutdownComplete() &&
          icons->requestIcon(level.getPointer(), TFrameId(5)) == 0;
      gate->release();
      // A queued close/quit callback can reenter the drain while its outer
      // event loop is servicing GUI work. Neither call may return early.
      icons->shutdown();
      nestedDrainComplete = icons->isShutdownComplete() &&
          threadLifetime->created.load() == 1 && threadLifetime->destroyed.load() == 1;
      } catch (const TException &error) {
        queuedFailure = "Queued native Quit Toonz exception: " +
            QString::fromStdWString(error.getMessage()).left(1024)
                .replace('\n', ' ').replace('\r', ' ');
        gate->release();
      } catch (const std::exception &error) {
        queuedFailure = QString::fromUtf8(error.what());
        gate->release();
      } catch (...) {
        queuedFailure = "Unexpected queued shutdown fixture exception";
        gate->release();
      }
    });
    releaseWhenStopping.start(1);
    const bool closed = closeThroughNativePrompt(window, "Discard Changes",
        preserveReplacement ? "Discard with replacement" : "Discard reviewed scene");
    releaseWhenStopping.stop();
    watchdog.stop();
    icons->setTaskTestHook({});
    require(queuedFailure.isEmpty(), qPrintable(queuedFailure));
    require(closed && window && !window->isVisible() && sourceAliveDuringDrain && commandsRefused,
            "Accepted Quit lost its real close, retained source or reentry protection");
    if (preserveReplacement)
      require(replacementRetained && replacementLevel &&
                  app->getCurrentScene()->getScene() == replacementDuringDrain &&
                  replacementDuringDrain->getLevelSet()->getLevelCount() == 1 &&
                  app->getCurrentScene()->getDirtyFlag(),
              "Accepted Quit cleared an unreviewed replacement");
    else
      require(app->getCurrentScene()->getScene() == source &&
                  source->getLevelSet()->getLevelCount() == 0 &&
                  !app->getCurrentScene()->getDirtyFlag(),
              "Explicitly reviewed scene did not clear after native worker retirement");
    require(releaseDelivered && refusedDuringDrain && nestedDrainComplete && !watchdogExpired,
            "Native icon drain did not close admission and service its GUI release");
    require(icons->isShutdownComplete() && icons->lifecycleTestTasks().empty(),
            "Native icon shutdown returned before all tasks and workers retired");
    require(threadLifetime->created.load() == 1 && threadLifetime->destroyed.load() == 1,
            "Native icon shutdown returned before actual worker TLS cleanup");
    {
      std::lock_guard<std::mutex> lock(gate->mutex);
      require(!gate->expired && gate->enteredTokens.count(active) == 1 &&
                  !gate->enteredTokens.count(replacement) && !gate->enteredTokens.count(queued),
              "Native icon drain ran queued work or lost the active worker");
    }
    for (const quint64 token : {active, replacement, queued})
      require(completions[token] == std::vector<bool>{false},
              "Native icon drain lost or duplicated an accepted request completion");
    require(publications == 0 &&
                icons->getIcon(level.getPointer(), TFrameId(3), true, true).isNull() &&
                icons->getIcon(level.getPointer(), TFrameId(4), true, true).isNull() &&
                icons->requestIcon(level.getPointer(), TFrameId(5)) == 0,
            "Retired native icons published late data or admitted new work");
    for (const auto &task : outstanding) icons->onTerminated(task);
    icons->shutdown();
    require(icons->isShutdownComplete() && icons->lifecycleTestTasks().empty() &&
                publications == 0,
            "Repeated native shutdown or late termination revived icon work");
    std::cout << (preserveReplacement
        ? "icon-lifecycle-native: terminal replacement PASS"
        : "icon-lifecycle-native: terminal reviewed-clear PASS") << std::endl;
    std::cout << "icon-lifecycle-native: PASS (real success/error, active and superseded tasks, queued cancellation, no late publication, worker retirement)"
              << std::endl;
  } catch (...) {
    icons->setTaskTestHook({});
    icons->shutdown();
    throw;
  }
}

void runIconWorkerSettingsNativeChecks() {
  // These are detached native scene objects. The current application scene,
  // its selection and undo history remain available for ordinary teardown.
  ToonzScene source;
  auto *sheet = source.getXsheet();
  require(sheet, "Icon worker settings fixture has no native sheet");
  for (int column = 0; column < 2; ++column) {
    auto *level = source.createNewLevel(
        PLI_XSHLEVEL, column ? L"Worker right" : L"Worker left")->getSimpleLevel();
    require(level, "Icon worker settings fixture has no vector level");
    TVectorImageP image = new TVectorImage;
    image->setPalette(level->getPalette());
    const std::vector<TThickPoint> points{
        TThickPoint(-20, column * 20, 3),
        TThickPoint(0, column * 20, 3),
        TThickPoint(20, column * 20, 3)};
    auto *stroke = new TStroke(points);
    stroke->setStyle(1);
    image->addStroke(stroke);
    level->setFrame(TFrameId(1), image);
    require(sheet->setCell(0, column, TXshCell(level, TFrameId(1))),
            "Icon worker settings fixture cannot expose its drawing");
  }

  QPointer<QAction> cameraTest =
      CommandManager::instance()->getAction(MI_CameraTest);
  require(cameraTest && cameraTest->isCheckable(),
          "Native Camera Test action is unavailable");
  const bool original = cameraTest->isChecked();
  const QSignalBlocker blocked(cameraTest);
  struct RestoreAction {
    QPointer<QAction> action;
    bool checked;
    ~RestoreAction() { if (action) action->setChecked(checked); }
  } restore{cameraTest, original};
  cameraTest->setChecked(true);
  require(CameraTestCheck::instance()->isEnabled(),
          "Worker settings oracle did not enable the real GUI Camera Test");

  std::set<int> defaults, explicitOff, explicitOn;
  std::exception_ptr failure;
  std::thread worker([&]() {
    try {
      ImagePainter::VisualSettings settings;
      RecordingVisitor ordinary(settings);
      // This is the exact convenience path used by ToonzScene::renderFrame.
      // Historically it read the live GUI QAction inside StageBuilder.
      Stage::visit(ordinary, &source, sheet, 0);
      defaults = ordinary.columns;

      OnionSkinMask onion;
      Stage::VisitArgs args;
      args.m_scene = &source;
      args.m_xsh = sheet;
      args.m_osm = &onion;
      args.m_col = 1;
      RecordingVisitor off(settings);
      Stage::visit(off, args);
      explicitOff = off.columns;

      args.m_cameraTest = true;
      RecordingVisitor on(settings);
      Stage::visit(on, args);
      explicitOn = on.columns;
    } catch (...) {
      failure = std::current_exception();
    }
  });
  worker.join();
  if (failure) std::rethrow_exception(failure);
  require(defaults == std::set<int>({0, 1}) && explicitOff == defaults,
          "Background Stage visit inherited a GUI Camera Test setting");
  require(explicitOn == std::set<int>({1}),
          "Explicit Camera Test snapshot lost its selected-column behavior");
  std::cout << "icon-lifecycle-native: worker Stage settings PASS"
            << std::endl;
}
