#include "nativeuiintegrationtest.h"
#include "batchtaskintegrationtest.h"
#include "editorcommandsintegrationtest.h"
#include "workflowlifetimeintegrationtest.h"
#include "rasterpasteintegrationtest.h"
#include "custompanelintegrationtest.h"
#include "uimemoryintegrationtest.h"
#include "renderprogressintegrationtest.h"
#include "drawingcacheintegrationtest.h"
#include "artistworkflowbenchmark.h"
#include "mediacacheintegrationtest.h"
#include "mcphandoffintegrationtest.h"
#include "functionworkflowintegrationtest.h"
#include "animationworkflowintegrationtest.h"
#include "functiontimingintegrationtest.h"
#include "castvectorintegrationtest.h"
#include "combinedfidelityintegrationtest.h"
#include "vectorworkflowintegrationtest.h"
#include "vectorizerhandoffintegrationtest.h"
#include "fillworkflowintegrationtest.h"
#include "contourworkflowintegrationtest.h"
#include "opacityrenderintegrationtest.h"
#include "offlineglworkflowintegrationtest.h"
#include "brushworkflowintegrationtest.h"
#include "strokeopacityeditintegrationtest.h"

#include "columnselection.h"
#include "commandpalette.h"
#include "convertpopup.h"
#include "drawingsubstitutionpane.h"
#include "filmstrip.h"
#include "iocommand.h"
#include "languagemanager.h"
#include "mainwindow.h"
#include "menubar.h"
#include "workflowpresets.h"
#include "externalapplications.h"
#include "menubarcommandids.h"
#include "pane.h"
#include "startuppopup.h"
#include "tapp.h"
#include "tasksviewer.h"
#include "themeapplication.h"
#include "toolbar.h"
#include "viewerpane.h"
#include "widgetinspector.h"
#include "xsheetviewer.h"

#include "tenv.h"
#include "tfarmcontroller.h"
#include "tmsgcore.h"
#include "toutputproperties.h"
#include "tsystem.h"
#include "tundo.h"
#include "tpalette.h"
#include "tvectorimage.h"
#include "toonz/fullcolorpalette.h"
#include "toonz/levelcolors.h"
#include "toonz/levelproperties.h"
#include "toonz/preferences.h"
#include "toonz/levelset.h"
#include "toonz/palettecontroller.h"
#include "toonz/sceneresources.h"
#include "toonz/sceneproperties.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzfolders.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshpalettelevel.h"
#include "toonz/txshsimplelevel.h"
#include "toonzqt/colorfield.h"
#include "toonzqt/flipconsole.h"
#include "toonzqt/menubarcommand.h"
#include "toonzqt/selection.h"
#include "toonzqt/styleeditor.h"
#include "toonzqt/tselectionhandle.h"
#include "toonzqt/uitranslations.h"

#include <QApplication>
#include <QByteArray>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGroupBox>
#include <QImage>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QStringList>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QTranslator>
#include <QVBoxLayout>

#include <exception>
#include <iostream>
#include <memory>
#include <vector>

void runCastWorkflowIntegrationTest(QMainWindow *window);

namespace {
QString testRoot;

void checkpoint(const char *stage) {
  // Fixed labels only: flush each stage even if a native callback terminates
  // the process before the fixture can report its final result.
  std::cerr << "native-ui-integration: checkpoint: " << stage << std::endl;
}

// Declare immediately before a fixture local to report its completed natural
// destruction. Do not explicitly delete or reorder the native owners: these
// checkpoints distinguish a teardown failure without changing its lifetime.
struct DestructionCheckpoint {
  const char *stage;
  ~DestructionCheckpoint() { checkpoint(stage); }
};

// This recently added source is unfinished in the shipped catalogs. Supply one
// distinct test caption for this exact native source so equal-text provenance
// is observable; every other caption still uses the installed real catalogs.
class EmptyCellCaptionTranslator final : public QTranslator {
public:
  bool isEmpty() const override { return false; }
  QString translate(const char *context, const char *source,
                    const char *comment = nullptr, int plural = -1) const override {
    if (qstrcmp(context, "DrawingSubstitutionPane") ||
        qstrcmp(source, "No level in the current cell"))
      return QString();
    const QString value = UiLanguageManager::instance()->currentLanguage() == "English"
                              ? QString::fromUtf8(source)
                              : QStringLiteral("Fixture translated empty cell");
    return UiTranslations::record(context, source, comment, plural, value);
  }
};

struct Failure {
  const char *message;
};

void require(bool condition, const char *message) {
  if (!condition) throw Failure{message};
}

void settle() {
  // Give posted native selection, translation and layout updates a turn. There
  // is no animation playback, external work, waiting for input or polling loop.
  QCoreApplication::sendPostedEvents();
  QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 20);
}

void exerciseStartupSceneList() {
  QTemporaryDir directory(QDir(testRoot).filePath("startup-scenes-XXXXXX"));
  require(directory.isValid(), "startup scene fixture directory unavailable");
  const QDir root(directory.path());
  require(root.mkpath("previous") && root.mkpath("current/sceneIcons"),
          "could not prepare startup scene folders");
  for (const auto* file :
       {"previous/Old.tnz", "current/Target.tnz", "current/Notes.txt"}) {
    QFile scene(root.filePath(file));
    require(scene.open(QIODevice::WriteOnly), "could not create scene fixture");
  }
  const TFilePath path(root.filePath("current/Target.tnz"));
  QImage source(16, 16, QImage::Format_RGB32);
  source.fill(Qt::red);
  require(source.save(ToonzScene::getIconPath(path).getQString()),
          "could not create startup preview");

  StartupScenesList scenes(nullptr, QSize(96, 54));
  scenes.resize(400, 220);
  scenes.setSceneFolder(root.filePath("previous"), {});
  settle();
  require(scenes.count() == 1 && scenes.getPath(0) == ":",
          "hidden startup list did work or lost New Scene");
  scenes.show();
  settle();
  scenes.hide();
  scenes.setSceneFolder(root.filePath("current"), {path.getQString()});
  require(scenes.count() == 1 && scenes.getPath(0) == ":",
          "switching projects retained rows from the old folder");
  scenes.show();

  // Wait for real queued delivery without imposing a performance threshold.
  QEventLoop loop;
  QTimer poll;
  bool loaded = false;
  QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
    if (scenes.count() != 2 || scenes.getPath(0) != path.getQString() ||
        scenes.getPath(1) != ":")
      return;
    const auto image = scenes.item(0)->icon().pixmap(96, 54).toImage();
    if (image.isNull() ||
        image.pixelColor(image.rect().center()) != QColor(Qt::red))
      return;
    loaded = true;
    loop.quit();
  });
  poll.start(20);
  QTimer::singleShot(10000, &loop, &QEventLoop::quit);
  loop.exec(QEventLoop::ExcludeUserInputEvents);
  require(loaded, "startup list failed to deliver the current project preview");
}

bool below(const QString &path, const QString &root) {
  const QString resolved = QFileInfo(path).canonicalFilePath();
  const QString parent = QFileInfo(root).canonicalFilePath();
  if (resolved.isEmpty() || parent.isEmpty()) return false;
  // QDir handles platform path casing and drive roots. Canonical paths also
  // resolve links before checking containment; equality and siblings fail.
  const QString relative = QDir::fromNativeSeparators(
      QDir(parent).relativeFilePath(resolved));
  return !relative.isEmpty() && relative != "." && relative != ".." &&
         !relative.startsWith("../") && !QDir::isAbsolutePath(relative);
}

QAction *nativeAction(const char *id) {
  QAction *action = CommandManager::instance()->getAction(id);
  require(action, "native action registration missing");
  return action;
}

void trigger(const char *id) {
  QAction *action = nativeAction(id);
  require(action->isEnabled(), "required native action is disabled");
  action->trigger();
  settle();
}

CommandPalette *openPalette() {
  trigger(MI_OpenCommandPalette);
  auto *room = TApp::instance()->getCurrentRoom();
  require(room, "native room missing");
  const auto palettes = room->findChildren<CommandPalette *>();
  require(palettes.size() == 1, "palette factory did not reuse one instance");
  CommandPalette *palette = palettes.front();
  require(palette->isVisible(), "registered palette did not become visible");
  return palette;
}

QTreeWidgetItem *search(CommandPalette *palette, const char *id) {
  auto *edit = palette->findChild<QLineEdit *>("commandPaletteSearch");
  auto *results = palette->findChild<QTreeWidget *>("commandPaletteResults");
  require(edit && results, "native palette controls missing");
  edit->setText(QString::fromLatin1(id));
  palette->refreshCommands();
  for (int i = 0; i < results->topLevelItemCount(); ++i) {
    auto *item = results->topLevelItem(i);
    if (item->data(0, Qt::UserRole).toString() == QLatin1String(id)) {
      results->setCurrentItem(item);
      return item;
    }
  }
  return nullptr;
}

bool runnable(CommandPalette *palette, const char *id) {
  auto *item = search(palette, id);
  return item && (item->flags() & Qt::ItemIsEnabled);
}

void sendKey(CommandPalette *palette, int key) {
  auto *edit = palette->findChild<QLineEdit *>("commandPaletteSearch");
  require(edit, "palette search field missing");
  QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
  QApplication::sendEvent(edit, &press);
  settle();
}

QWidget *preferencesPopup() {
  trigger(MI_Preferences);
  for (QWidget *widget : QApplication::allWidgets())
    if (widget->objectName() == QLatin1String("PreferencesPopup") &&
        widget->isVisible())
      return widget;
  throw Failure{"native Preferences popup missing"};
}

QComboBox *comboWithValue(QWidget *parent, const QString &value) {
  QComboBox *found = nullptr;
  for (auto *combo : parent->findChildren<QComboBox *>()) {
    if (combo->findData(value) < 0) continue;
    require(!found, "ambiguous native Preferences control");
    found = combo;
  }
  require(found, "required native Preferences choice missing");
  return found;
}

void choose(QComboBox *combo, const QString &value) {
  const int index = combo->findData(value);
  require(index >= 0, "native Preferences value unavailable");
  combo->setCurrentIndex(index);
  settle();
}

void exerciseColorPreferences(QWidget* preferences) {
  checkpoint("checking the Level Colors disclosure");
  auto* categories =
      preferences->findChild<QListWidget*>("preferencesCategories");
  require(categories, "Preferences categories missing");
  const int originalRow = categories->currentRow();
  const auto colors =
      categories->findItems(QStringLiteral("Colors"), Qt::MatchExactly);
  require(colors.size() == 1, "Colors category missing or ambiguous");
  categories->setCurrentItem(colors.front());
  settle();

  auto* toggle = preferences->findChild<QToolButton*>("levelColorsToggle");
  auto* body   = preferences->findChild<QGroupBox*>("levelColorsBody");
  require(toggle && toggle->isVisible() && !toggle->isChecked() &&
              toggle->arrowType() == Qt::RightArrow && body && body->isHidden(),
          "Level Colors should start collapsed");
  const auto groups = toggle->parentWidget()->findChildren<QGroupBox*>(
      QString(), Qt::FindDirectChildrenOnly);
  require(groups.size() >= 5, "Colors page is missing a group");
  for (auto* group : groups) {
    if (group == body) continue;
    require(group->isVisible() && group->geometry().bottom() < toggle->y(),
            "common color groups must precede Level Colors");
  }

  const auto settings = [] {
    auto* prefs = Preferences::instance();
    QVariantList values{prefs->getItem(useThemeLevelColors).value};
    for (const auto& entry : LevelColors::entries)
      values.append(prefs->getItem(entry.id).value);
    return values;
  };
  const auto before = settings();
  toggle->click();
  settle();
  auto* theme       = body->findChild<QCheckBox*>();
  const auto fields = body->findChildren<DVGui::ColorField*>();
  const auto actions =
      body->findChildren<QPushButton*>(QString(), Qt::FindDirectChildrenOnly);
  require(body->isVisible() && toggle->arrowType() == Qt::DownArrow && theme &&
              theme->isVisible() && fields.size() == before.size() - 1 &&
              actions.size() == 3,
          "expanded Level Colors lost its theme, color or scheme controls");
  for (auto* field : fields)
    require(field->isVisible(), "level color field stayed hidden");
  for (auto* action : actions)
    require(action->isVisible(), "level color action stayed hidden");
  toggle->click();
  settle();
  require(body->isHidden() && !toggle->isChecked() && settings() == before,
          "collapsing Level Colors changed the palette or theme setting");
  categories->setCurrentRow(originalRow);
  settle();
}

void exercisePanelTitleBarOwners() {
  checkpoint("checking native title bar owner lifetimes");
  // Declared before the temporary host: its native window is destroyed first,
  // then the still-live application window regains activation.
  struct RestoreActiveWindow {
    QPointer<QWidget> previous;
    ~RestoreActiveWindow() {
      if (!previous || !previous->isVisible()) return;
      previous->raise();
      if (previous) previous->activateWindow();
      if (previous) QApplication::setActiveWindow(previous.data());
    }
  } restoreActiveWindow{QApplication::activeWindow()};
  int invalidCloses = 0;
  QObject observations;
  auto invalidEvents = [&](TPanelTitleBar *bar, bool includeMouse) {
    // An ownerless title bar must not start panel-specific painting. Deliver
    // real events; this also works during QWidget's destroyed notification,
    // before its still-live child widgets are deleted.
    QPaintEvent paint(bar->rect());
    QApplication::sendEvent(bar, &paint);
    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(bar, &leave);
    if (includeMouse) {
      const QPointF closePoint(bar->width() - 10, 8);
      QMouseEvent move(QEvent::MouseMove, closePoint, Qt::NoButton,
                       Qt::NoButton, Qt::NoModifier);
      QApplication::sendEvent(bar, &move);
      QMouseEvent press(QEvent::MouseButtonPress, closePoint, Qt::LeftButton,
                        Qt::LeftButton, Qt::NoModifier);
      QApplication::sendEvent(bar, &press);
    }
  };

  {
    TPanelTitleBar orphan;
    orphan.resize(220, 24);
    QObject::connect(&orphan, &TPanelTitleBar::closeButtonPressed,
                     &observations, [&]() { ++invalidCloses; });
    invalidEvents(&orphan, true);
    require(!orphan.parentWidget() && invalidCloses == 0,
            "orphan title bar acted on an absent panel");
  }
  {
    QWidget plainOwner;
    TPanelTitleBar bar(&plainOwner);
    bar.resize(220, 24);
    QObject::connect(&bar, &TPanelTitleBar::closeButtonPressed,
                     &observations, [&]() { ++invalidCloses; });
    invalidEvents(&bar, true);
    require(bar.parentWidget() == &plainOwner && invalidCloses == 0,
            "title bar acted on a non-panel parent");
  }

  // Use a separate native docking host; the working room's panels and layout
  // remain untouched. Test the real dock/float routes and title-bar events.
  TMainWindow host;
  host.setAttribute(Qt::WA_DeleteOnClose, false);
  host.setAttribute(Qt::WA_QuitOnClose, false);
  host.resize(360, 110);
  host.show();
  std::unique_ptr<TPanel> panel(new TPanel(&host));
  panel->setPanelType("NativeTitleBarOwnerFixture");
  panel->setWindowTitle(QStringLiteral("Native title bar owner"));
  panel->resize(300, 70);
  panel->show();
  QPointer<TPanelTitleBar> bar = panel->getTitleBar();
  bar->setCloseOverColor(QColor(231, 64, 57));
  int closes = 0, doubleClicks = 0;
  QObject::connect(bar.data(), &TPanelTitleBar::closeButtonPressed,
                   &observations, [&]() { ++closes; });
  QObject::connect(bar.data(), &TPanelTitleBar::doubleClick, &observations,
                   [&](QMouseEvent *) { ++doubleClicks; });
  const QColor dockedColor(181, 42, 57), floatingColor(33, 151, 79);
  QPixmap dockedBorder(16, 16), floatingBorder(16, 16);
  dockedBorder.fill(dockedColor);
  floatingBorder.fill(floatingColor);
  auto renderTitle = [&](const QColor &expected) {
    bar->setBorderPixmap(dockedBorder);
    bar->setActiveBorderPixmap(dockedBorder);
    bar->setFloatBorderPixmap(floatingBorder);
    bar->setFloatActiveBorderPixmap(floatingBorder);
    require(bar->width() > 50 && bar->height() > 13,
            "native title bar layout did not expose its painting area");
    QImage image(bar->size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    bar->render(&image);
    require(image.pixelColor(30, 1) == expected,
            "native title bar lost its docked or floating border painting");
    return image;
  };
  auto mouse = [&](QEvent::Type type) {
    const QPointF closePoint(bar->width() - 10, 8);
    const QPointF globalPoint = bar->mapToGlobal(closePoint.toPoint());
    QMouseEvent event(type, closePoint, globalPoint,
                     type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                     type == QEvent::MouseMove || type == QEvent::MouseButtonRelease
                         ? Qt::NoButton : Qt::LeftButton,
                     Qt::NoModifier);
    QApplication::sendEvent(bar, &event);
  };
  settle();
  require(panel->isFloating(), "native title bar fixture did not start floating");
  const QImage floating = renderTitle(floatingColor);
  mouse(QEvent::MouseMove);
  require(renderTitle(floatingColor) != floating,
          "native floating title bar did not show its close-button hover");
  QEvent leave(QEvent::Leave);
  QApplication::sendEvent(bar, &leave);
  require(renderTitle(floatingColor) == floating,
          "native floating title bar did not restore its appearance after Leave");
  mouse(QEvent::MouseButtonDblClick);
  mouse(QEvent::MouseButtonRelease);
  require(doubleClicks == 1 && closes == 0 && panel->isVisible(),
          "native floating title bar changed its double-click behavior");

  require(host.dockLayout()->dockItem(panel.get()),
          "native title bar fixture did not dock");
  host.dockLayout()->redistribute();
  settle();
  require(!panel->isFloating(), "native title bar fixture remained floating");
  renderTitle(dockedColor);
  mouse(QEvent::MouseMove);
  mouse(QEvent::MouseButtonPress);
  mouse(QEvent::MouseButtonRelease);
  mouse(QEvent::MouseButtonDblClick);
  mouse(QEvent::MouseButtonRelease);
  require(closes == 0 && doubleClicks == 2 && panel->isVisible() &&
              panel->isMaximized(),
          "native docked title bar closed or lost its double-click behavior");
  mouse(QEvent::MouseButtonDblClick);
  mouse(QEvent::MouseButtonRelease);
  require(doubleClicks == 3 && !panel->isMaximized(),
          "native docked title bar did not restore from maximized state");

  panel->setFloating(true);
  panel->show();
  settle();
  renderTitle(floatingColor);
  mouse(QEvent::MouseButtonPress);
  require(closes == 1 && !panel->isVisible(),
          "native floating title bar did not close through its real button");

  bool teardownObserved = false, baseOwnerObserved = false;
  std::exception_ptr teardownFailure;
  QObject::connect(panel.get(), &QObject::destroyed, &observations,
                   [&](QObject *owner) {
    teardownObserved = true;
    baseOwnerObserved = bar && bar->parentWidget() == owner &&
                        !qobject_cast<TPanel *>(owner);
    if (baseOwnerObserved) {
      try {
        invalidEvents(bar, false);
      } catch (...) {
        teardownFailure = std::current_exception();
      }
    }
  });
  panel.reset();
  if (teardownFailure) std::rethrow_exception(teardownFailure);
  require(teardownObserved && baseOwnerObserved && !bar && closes == 1,
          "native title bar did not survive its owner's QWidget teardown interval");
  require(host.dockLayout()->count() == 0,
          "native title bar left a stale item in its docking host");
  checkpoint("native title bar owner lifetimes passed");
}

void exerciseTaskRemoval(QMainWindow* window) {
  auto* controller        = BatchesController::instance();
  const bool dirty        = controller->getDirtyFlag();
  const int count         = controller->getTaskCount();
  const QString id        = "workflow-removal-task";
  const QString chunkId   = id + ".chunk";
  const QString missingId = "workflow-missing-dependency";
  require(!controller->getTask(id) && !controller->getTask(chunkId) &&
              !controller->getTask(missingId),
          "task removal fixture IDs already exist");
  auto* group = new TFarmTaskGroup(
      id, "Workflow removal", QString(), QString(), 1, 50,
      TFilePath(testRoot + "/workflow-removal.cln"), Overwrite_Off, false);
  auto* chunk       = new TFarmTask(*group);
  chunk->m_id       = chunkId;
  chunk->m_parentId = id;
  group->addTask(chunk);
  group->m_dependencies->add(missingId);
  controller->addTask(id, group, false);

  auto panel = std::make_unique<TasksViewer>(window);
  auto other = std::make_unique<TasksViewer>(window);
  other->setSelected(chunk);
  panel->setSelected(group);
  QListWidgetItem* missing = nullptr;
  for (auto* list : panel->m_taskSheet->findChildren<QListWidget*>())
    for (int row = 0; row < list->count(); ++row)
      if (list->item(row)->text().contains(missingId))
        missing = list->item(row);
  require(missing, "missing batch dependency was not displayed");
  require(QMetaObject::invokeMethod(
              panel->m_taskSheet, "onRemovedItemDoubleClicked",
              Qt::DirectConnection, Q_ARG(QListWidgetItem*, missing)),
          "missing batch dependency could not be removed");
  require(group->m_dependencies->getTaskCount() == 0,
          "removing a missing dependency did not update the task");

  auto* model = qobject_cast<TaskTreeModel*>(panel->m_treeView->model());
  require(model, "task removal fixture has no model");
  const QModelIndex list = model->index(0, 0);
  QModelIndex groupIndex;
  for (int row = 0; row < model->rowCount(list); ++row) {
    const QModelIndex index = model->index(row, 0, list);
    if (index.data().toString() == group->m_name) groupIndex = index;
  }
  const QModelIndex chunkIndex = model->index(0, 0, groupIndex);
  require(groupIndex.isValid() && chunkIndex.isValid(),
          "task removal fixture has no group or chunk row");
  auto* selection = panel->m_treeView->selectionModel();
  selection->select(groupIndex, QItemSelectionModel::Select);
  selection->select(chunkIndex, QItemSelectionModel::Select);
  model->remove(false);
  require(!controller->getTask(id) && !controller->getTask(chunkId) &&
              controller->getTaskCount() == count,
          "removing a selected group and chunk did not retire both tasks");
  require(!other->m_taskSheet->getCurrentTask(),
          "another Tasks panel retained its removed chunk selection");
  auto* orphan       = new TFarmTask();
  orphan->m_id       = chunkId;
  orphan->m_parentId = missingId;
  controller->addTask(chunkId, orphan, false);
  controller->removeTask(chunkId);
  require(!controller->getTask(chunkId),
          "a task with a missing parent could not be removed");
  controller->setDirtyFlag(dirty);
  checkpoint("workflow task removal and missing dependencies passed");
}

class RemovalFarmController final : public TFarmController {
  TFarmController* m_previous;
  std::vector<QString> m_children;

public:
  int submissions = 0;
  int restarts    = 0;
  QStringList queriedIds;

  RemovalFarmController()
      : m_previous(BatchesController::instance()->getController()) {
    BatchesController::instance()->setController(this);
  }
  ~RemovalFarmController() override {
    BatchesController::instance()->setController(m_previous);
  }

  QString addTask(const TFarmTask& task, bool) override {
    const QString id = QString::number(++submissions);
    m_children.clear();
    for (int i = 0; i < task.getTaskCount(); ++i)
      m_children.push_back(id + "." + QString::number(i));
    return id;
  }
  void queryTaskInfo(const QString& id, TFarmTask& task) override {
    queriedIds.push_back(id);
    task.m_status = Suspended;
  }
  void getTasks(const QString&, std::vector<QString>& tasks) override {
    tasks = m_children;
  }
  void restartTask(const QString&) override { ++restarts; }
  void removeTask(const QString&) override {}
  void suspendTask(const QString&) override {}
  void activateTask(const QString&) override {}
  void getTasks(std::vector<QString>&) override {}
  void getTasks(const QString&, std::vector<TaskShortInfo>&) override {}
  void queryTaskShortInfo(const QString&, QString&, QString&,
                          TaskState&) override {}
  void attachServer(const QString&, const QString&, int) override {}
  void detachServer(const QString&, const QString&, int) override {}
  void taskSubmissionError(const QString&, int) override {}
  void taskProgress(const QString&, int, int, int, FrameState) override {}
  void taskCompleted(const QString&, int) override {}
  void getServers(std::vector<ServerIdentity>&) override {}
  ServerState queryServerState2(const QString&) override { return Ready; }
  void queryServerInfo(const QString&, ServerInfo&) override {}
  void activateServer(const QString&) override {}
  void deactivateServer(const QString&, bool) override {}
};

void exerciseFarmTaskRemoval() {
  auto* controller      = BatchesController::instance();
  const bool dirty      = controller->getDirtyFlag();
  const int count       = controller->getTaskCount();
  const QString id      = "workflow-farm-removal-task";
  const QString chunkId = id + ".chunk";
  require(!controller->getTask(id) && !controller->getTask(chunkId),
          "farm removal fixture IDs already exist");
  RemovalFarmController farm;
  struct RestoreTaskList {
    BatchesController* controller;
    QString id;
    bool dirty;
    bool finished = false;
    void finish() {
      if (finished) return;
      if (TFarmTask* task = controller->getTask(id)) {
        task->m_status = Suspended;
        for (int i = 0; i < task->getTaskCount(); ++i)
          task->getTask(i)->m_status = Suspended;
        controller->removeTask(id);
      }
      controller->setDirtyFlag(dirty);
      controller->notify();
      finished = true;
    }
    ~RestoreTaskList() noexcept {
      try {
        finish();
      } catch (...) {
        std::cerr
            << "native-ui-integration: FAIL: farm task fixture cleanup failed"
            << std::endl;
      }
    }
  } restore{controller, id, dirty};
  controller->setDirtyFlag(false);
  auto* group = new TFarmTaskGroup(
      id, "Workflow farm removal", QString(), QString(), 1, 50,
      TFilePath(testRoot + "/workflow-farm-removal.cln"), Overwrite_Off, false);
  auto* chunk       = new TFarmTask(*group);
  chunk->m_id       = chunkId;
  chunk->m_parentId = id;
  group->addTask(chunk);
  controller->addTask(id, group, false);
  controller->start(id);
  controller->update();
  require(farm.submissions == 1 && farm.queriedIds == QStringList({"1", "1.0"}),
          "farm fixture did not poll its group and chunk");
  farm.queriedIds.clear();
  controller->removeTask(chunkId);
  require(!controller->getTask(chunkId) && group->getTaskCount() == 0,
          "removed chunk remained in its controller or group");
  require(farm.queriedIds == QStringList({"1"}),
          "removal notification did not poll only the remaining group");
  controller->update();
  require(farm.queriedIds == QStringList({"1", "1"}),
          "removed chunk remained in farm polling");
  controller->setDirtyFlag(false);
  farm.queriedIds.clear();
  controller->removeTask(id);
  controller->update();
  require(farm.queriedIds.isEmpty() && !controller->getTask(id) &&
              controller->getTaskCount() == count,
          "removed group remained in farm polling");

  for (int submission = 2; submission <= 3; ++submission) {
    group = new TFarmTaskGroup(
        id, "Workflow farm resubmission", QString(), QString(), 1, 50,
        TFilePath(testRoot + "/workflow-farm-removal.cln"), Overwrite_Off,
        false);
    chunk             = new TFarmTask(*group);
    chunk->m_id       = chunkId;
    chunk->m_parentId = id;
    group->addTask(chunk);
    controller->addTask(id, group, false);
    controller->start(id);
    require(farm.submissions == submission && farm.restarts == 0,
            "a replacement task restarted the removed farm task");
    farm.queriedIds.clear();
    controller->update();
    const QString farmId = QString::number(submission);
    require(farm.queriedIds.size() == 2 && farm.queriedIds.contains(farmId) &&
                farm.queriedIds.contains(farmId + ".0"),
            "replacement tasks polled retired farm task IDs");
    farm.queriedIds.clear();
    controller->removeTask(id);
    controller->update();
    require(farm.queriedIds.isEmpty() && !controller->getTask(id) &&
                !controller->getTask(chunkId) &&
                controller->getTaskCount() == count,
            "group removal left farm polling entries for its children");
  }
  restore.finish();
  checkpoint("workflow farm task removal passed");
}

void exerciseActiveChildRemoval() {
  auto* controller      = BatchesController::instance();
  const bool dirty      = controller->getDirtyFlag();
  const QString id      = "workflow-active-child-task";
  const QString chunkId = id + ".chunk";
  require(!controller->getTask(id) && !controller->getTask(chunkId),
          "active child fixture IDs already exist");
  auto* group = new TFarmTaskGroup(
      id, "Workflow active group", QString(), QString(), 1, 50,
      TFilePath(testRoot + "/workflow-active-child.cln"), Overwrite_Off, false);
  auto* chunk       = new TFarmTask(*group);
  chunk->m_id       = chunkId;
  chunk->m_name     = "Workflow active child";
  chunk->m_parentId = id;
  group->addTask(chunk);
  controller->addTask(id, group, false);

  for (TaskState state : {Waiting, Running}) {
    chunk->m_status     = state;
    bool warned         = false;
    bool matchingDialog = true;
    QObject callbacks;
    QObject::connect(TMsgCore::instance(), &TMsgCore::sendMessage, &callbacks,
                     [&](int, const QString& message) {
                       warned |= message.contains("Workflow active child");
                     });
    QTimer::singleShot(0, &callbacks, [&]() {
      auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
      if (!dialog) return;
      matchingDialog = false;
      for (auto* label : dialog->findChildren<QLabel*>())
        matchingDialog |= label->text().contains("Workflow active child");
      dialog->reject();
    });
    controller->removeTask(id);
    require(warned && matchingDialog && controller->getTask(id) == group &&
                controller->getTask(chunkId) == chunk,
            "removing a suspended group did not protect its active child");
  }
  chunk->m_status = Suspended;
  controller->removeTask(id);
  controller->setDirtyFlag(dirty);
  controller->update();
  require(!controller->getTask(id) && !controller->getTask(chunkId),
          "an inactive group could not be removed after its child stopped");
  checkpoint("workflow active batch child protection passed");
}

void exerciseMovieBatchSetup() {
  auto* controller  = BatchesController::instance();
  const bool dirty  = controller->getDirtyFlag();
  const int count   = controller->getTaskCount();
  auto* preferences = Preferences::instance();
  QTemporaryDir directory(QDir(testRoot).filePath("movie-batch-XXXXXX"));
  require(directory.isValid(), "movie batch fixture directory is unavailable");
  const TFilePath scenePath(directory.filePath("movie-batch.tnz"));
  const TFilePath batchScenePath = TSystem::toUNC(scenePath);
  struct RestoreFixture {
    BatchesController* controller;
    TFilePath scenePath;
    bool dirty;
    int chunkSize;
    bool finished = false;
    void finish() {
      if (finished) return;
      QStringList ids;
      for (int i = 0; i < controller->getTaskCount(); ++i) {
        auto* group = dynamic_cast<TFarmTaskGroup*>(controller->getTask(i));
        if (group && group->m_taskFilePath == scenePath)
          ids.push_back(group->m_id);
      }
      for (const QString& id : ids) controller->removeTask(id);
      controller->setDirtyFlag(dirty);
      controller->notify();
      Preferences::instance()->setValue(taskchunksize, chunkSize, false);
      finished = true;
    }
    ~RestoreFixture() noexcept {
      try {
        finish();
      } catch (...) {
        std::cerr
            << "native-ui-integration: FAIL: movie batch fixture cleanup failed"
            << std::endl;
      }
    }
  } restore{controller, batchScenePath, dirty,
            preferences->getDefaultTaskChunkSize()};
  preferences->setValue(taskchunksize, 2, false);
  ToonzScene scene;
  scene.setProject(
      TApp::instance()->getCurrentScene()->getScene()->getProject());
  scene.setScenePath(scenePath);
  auto* level =
      scene.createNewLevel(PLI_XSHLEVEL, L"MovieBatch")->getSimpleLevel();
  require(level, "movie batch fixture level could not be created");
  level->setPath(TFilePath(directory.filePath("movie-batch.pli")));
  level->setFrame(TFrameId(1), TVectorImageP(new TVectorImage));
  require(scene.getXsheet()->setCell(4, 0, TXshCell(level, TFrameId(1))),
          "movie batch fixture exposure could not be created");
  auto* output = scene.getProperties()->getOutputProperties();
  output->setRange(0, 4, 1);
  for (const char *extension : {"mov", "avi", "3gp", "mp4", "webm", "apng",
                                "gif", "spritesheet", "png"}) {
    const TFilePath outputPath(
        directory.filePath(QString("output.%1").arg(extension)));
    output->setPath(outputPath);
    scene.saveCopy(scenePath);
    TFilePath expectedOutput = outputPath;
#ifndef _WIN32
    if (QString::fromLatin1(extension) == "avi")
      expectedOutput = outputPath.withType("tif");
#endif
    ToonzScene loaded;
    loaded.loadNoResources(batchScenePath);
    const TFilePath effectiveOutput = loaded.decodeFilePath(
        loaded.getProperties()->getOutputProperties()->getPath());
    require(effectiveOutput == expectedOutput,
            "saved movie batch output changed its platform compatibility path");
    require(controller->addComposerTask(scenePath),
            "could not add a saved scene to the batch list");
    TFarmTaskGroup* group = nullptr;
    for (int i = 0; i < controller->getTaskCount(); ++i) {
      auto* candidate = dynamic_cast<TFarmTaskGroup*>(controller->getTask(i));
      if (candidate && candidate->m_taskFilePath == batchScenePath)
        group = candidate;
    }
    require(group && group->m_status == Suspended && group->m_stepCount == 5 &&
                group->m_from == 1 && group->m_to == 5,
            "movie batch fixture did not load its saved frame range");
    const bool imageSequence = effectiveOutput.getType() == "png" ||
                               effectiveOutput.getType() == "tif";
    require(group->m_outputPath == effectiveOutput &&
                group->m_chunkSize == (imageSequence ? 2 : 5) &&
                group->getTaskCount() == (imageSequence ? 3 : 0),
            "movie batch was split into overlapping output jobs or image "
            "chunks changed");
    const QString id = group->m_id;
    controller->removeTask(id);
    require(controller->getTaskCount() == count,
            "movie batch fixture did not retire its tasks");
  }
  restore.finish();
  checkpoint("workflow movie batch setup passed");
}

void exerciseWorkflowSwitching(QMainWindow *window) {
  checkpoint("checking workflow menus and panel lifetimes");
  auto *main = qobject_cast<MainWindow *>(window);
  require(main, "workflow fixture has no main window");
  auto *menus = main->findChild<StackedMenuBar *>();
  auto *tabs  = main->findChild<RoomTabWidget *>();
  require(menus && tabs, "workflow room navigation is missing");
  auto *preferences             = Preferences::instance();
  const QString originalProfile = preferences->getCurrentRoomChoice();
  const int originalRoomIndex    = tabs->currentIndex();
  const QString originalRoomName = main->getCurrentRoom()->getName();
  const bool originalLazy       = preferences->isLazyLoadRoomsEnabled();
  QPointer<QWidget> settings    = preferencesPopup();
  QComboBox *roomSet            = comboWithValue(settings, "Tradigital");
  checkpoint("workflow Preferences opened");
  require(settings->findChild<QLineEdit *>("ztorycApplicationPath") &&
              settings->findChild<QLineEdit *>("ot3dApplicationPath"),
          "Addons is missing related application paths");
  for (auto application :
       {ExternalApplications::Ztoryc, ExternalApplications::OT3D})
    require(
        !nativeAction(ExternalApplications::command(application))->isEnabled(),
        "unconfigured related application is enabled");
  TApp *app                     = TApp::instance();
  ToonzScene *scene             = app->getCurrentScene()->getScene();
  TXsheet *xsheet               = app->getCurrentXsheet()->getXsheet();
  const int frame               = app->getCurrentFrame()->getFrame();
  const int column              = app->getCurrentColumn()->getColumnIndex();
  const bool dirty              = app->getCurrentScene()->getDirtyFlag();
  const int historyCount        = TUndoManager::manager()->getHistoryCount();
  const int historyIndex = TUndoManager::manager()->getCurrentHistoryIndex();

  auto check = [&]() {
    require(settings &&
                roomSet->currentData().toString() == main->currentRoomSet() &&
                preferences->getCurrentRoomChoice() == main->currentRoomSet(),
            "Preferences and Workflow menu selected different room sets");
    require(main->getRoomCount() > 0 && tabs->count() == main->getRoomCount() &&
                menus->count() == main->getRoomCount(),
            "workflow tabs, rooms and menus diverged");
    require(tabs->currentIndex() == menus->currentIndex(),
            "workflow selected the wrong room menu");
    for (int i = 0; i < menus->count(); ++i) {
      auto *bar = qobject_cast<QMenuBar *>(menus->widget(i));
      require(bar, "workflow menu bar is missing");
      const auto workflowMenus = bar->findChildren<QMenu *>(
          "WorkflowMenu", Qt::FindDirectChildrenOnly);
      require(workflowMenus.size() == 1,
              "workflow menu is missing or duplicated in a room");
      QMenu *workflow = workflowMenus.front();
      const auto themes =
          bar->findChildren<QMenu *>(QStringLiteral("QuickThemeMenu"));
      require(themes.size() == 1, "room lost or duplicated its Theme menu");
      auto *workspace = bar->findChild<QMenu *>(QStringLiteral("Workspace"));
      auto *host      = workspace ? workspace : workflow;
      auto *theme     = themes.front()->menuAction();
      require(
          host->actions().contains(theme) && !bar->actions().contains(theme),
          "Theme is not nested in Workspace or its Workflow fallback");
      for (auto application :
           {ExternalApplications::Ztoryc, ExternalApplications::OT3D})
        require(workflow->actions().count(nativeAction(
                    ExternalApplications::command(application))) == 1,
                "room menu lost or duplicated an external launcher");
      for (const auto &preset : WorkflowPresets::presets) {
        QAction *action = nativeAction(preset.command);
        require(workflow->actions().count(action) == 1,
                "workflow command is missing or duplicated");
        require(action->isChecked() ==
                    (preferences->getCurrentRoomChoice() == preset.profile),
                "workflow checkmark does not match the active profile");
      }
    }
    require(
        app->getCurrentScene()->getScene() == scene &&
            app->getCurrentXsheet()->getXsheet() == xsheet &&
            app->getCurrentFrame()->getFrame() == frame &&
            app->getCurrentColumn()->getColumnIndex() == column &&
            app->getCurrentScene()->getDirtyFlag() == dirty &&
            TUndoManager::manager()->getHistoryCount() == historyCount &&
            TUndoManager::manager()->getCurrentHistoryIndex() == historyIndex,
        "workspace switching changed scene, navigation or undo history");
  };
  check();
  // A rejected Preferences request must neither change the live set nor queue
  // a different saved choice for the next startup.
  {
    IoCmd::SceneTransitionGuard transition;
    choose(roomSet, "Cutout");
    require(main->currentRoomSet() == originalProfile,
            "Preferences switched room sets during a scene transition");
    check();
  }
  checkpoint("workflow rejected-request checks passed");
  // Each native toolbar owns its separator actions. Creating a second toolbar
  // must not borrow separators that die with the first one.
  {
    auto first  = std::make_unique<Toolbar>(window);
    auto second = std::make_unique<Toolbar>(window);
    QPointer<QAction> firstSeparator, secondSeparator;
    for (QAction *action : first->actions())
      if (action->isSeparator()) {
        firstSeparator = action;
        break;
      }
    for (QAction *action : second->actions())
      if (action->isSeparator()) {
        secondSeparator = action;
        break;
      }
    require(
        firstSeparator && secondSeparator && firstSeparator != secondSeparator,
        "native toolbars share a separator action");
    first.reset();
    require(firstSeparator.isNull() && secondSeparator,
            "destroying one toolbar retired another toolbar's separator");
    require(QMetaObject::invokeMethod(second.get(), "updateToolbar",
                                      Qt::DirectConnection),
            "remaining native toolbar could not refresh");
  }

  checkpoint("workflow independent-toolbar checks passed");
  // QWidgetAction::releaseWidget reparents custom controls. This must happen
  // before the playback toolbar loses its QToolBar type during destruction.
  {
    bool releasedFromToolbar = false;
    int releases             = 0;
    class ReleaseProbe final : public QWidget {
      QPointer<QWidget> m_toolbar;
      bool &m_releasedFromToolbar;
      int &m_releases;

    public:
      bool armed = false;
      ReleaseProbe(QToolBar *toolbar, bool &releasedFromToolbar, int &releases)
          : m_toolbar(toolbar)
          , m_releasedFromToolbar(releasedFromToolbar)
          , m_releases(releases) {}

    protected:
      bool event(QEvent *event) override {
        if (armed && event->type() == QEvent::ParentChange) {
          ++m_releases;
          m_releasedFromToolbar =
              qobject_cast<QToolBar *>(m_toolbar.data()) != nullptr;
        }
        return QWidget::event(event);
      }
    };
    auto viewer   = std::make_unique<SceneViewerPanel>(window);
    auto *toolbar = viewer->findChild<QToolBar *>("FlipConsolePlayToolBar");
    require(toolbar, "viewer has no playback toolbar");
    QPointer<ReleaseProbe> probe =
        new ReleaseProbe(toolbar, releasedFromToolbar, releases);
    toolbar->addWidget(probe);
    viewer->ensurePolished();
    probe->ensurePolished();
    probe->armed = true;
    viewer.reset();
    require(releases == 1 && releasedFromToolbar && probe.isNull(),
            "playback toolbar released its controls after QToolBar teardown");
  }
  checkpoint("workflow playback-toolbar retirement passed");
  // Batch data must survive panel retirement, while each view keeps its own
  // selection/model and unregisters both model and observer before destruction.
  {
    auto *controller = BatchesController::instance();
    const bool taskListDirty = controller->getDirtyFlag();
    const QString id = "workflow-panel-lifetime-task";
    require(!controller->getTask(id),
            "batch lifetime fixture task already exists");
    auto *task = new TFarmTaskGroup(
        id, "Workflow panel lifetime", QString(), QString(), 1, 50,
        TFilePath(testRoot + "/workflow-lifetime.cln"), Overwrite_Off, false);
    controller->addTask(id, task, false);
    auto first  = std::make_unique<TasksViewer>(window);
    auto second = std::make_unique<TasksViewer>(window);
    auto model  = [](TasksViewer *panel) {
      auto *tree = panel->findChild<TaskTreeView *>();
      require(tree, "Tasks panel has no task tree");
      return qobject_cast<TaskTreeModel *>(tree->model());
    };
    QPointer<TaskTreeModel> firstModel  = model(first.get());
    QPointer<TaskTreeModel> secondModel = model(second.get());
    require(firstModel && secondModel && firstModel != secondModel,
            "Tasks panels share a view-dependent model");
    controller->update();
    second->setSelected(task);
    first.reset();
    require(!firstModel && secondModel,
            "Tasks panel retirement affected a surviving model");
    controller->update();
    second.reset();
    require(!secondModel, "retired Tasks model stayed alive");
    controller->update();
    auto replacement = std::make_unique<TasksViewer>(window);
    controller->update();
    auto *replacementModel = model(replacement.get());
    const QModelIndex list = replacementModel->index(0, 0);
    bool retained          = false;
    for (int row = 0; row < replacementModel->rowCount(list); ++row)
      retained |= replacementModel->index(row, 0, list).data().toString() ==
                  task->m_name;
    require(controller->getTask(id) == task && retained,
            "recreated Tasks panel lost the controller's batch data");
    replacement->setSelected(task);
    controller->removeTask(id);
    controller->setDirtyFlag(taskListDirty);
    controller->update();
  }
  checkpoint("workflow independent-task-panel checks passed");
  exerciseTaskRemoval(window);
  exerciseFarmTaskRemoval();
  exerciseActiveChildRemoval();
  exerciseMovieBatchSetup();
  // A style refresh must finish before unrelated queued room teardown runs.
  // ColorParameterSelector::clear used to process that teardown reentrantly,
  // allowing onStyleSwitched to continue through a destroyed editor.
  {
    PaletteController controller;
    QObject callbacks;
    auto host                    = std::make_unique<QWidget>();
    QPointer<StyleEditor> editor = new StyleEditor(&controller, host.get());
    editor->setLevelHandle(app->getCurrentLevel());
    host->show();
    editor->show();
    // This is an internal toonzqt widget; its staticMetaObject is not exported
    // from the Windows DLL. Inspect runtime metadata through QWidget instead.
    QWidget *selector = nullptr;
    for (auto *child : editor->findChildren<QWidget *>())
      if (child->inherits("StyleEditorGUI::ColorParameterSelector")) {
        selector = child;
        break;
      }
    require(selector, "Style Editor has no color parameter selector");
    selector->show();
    bool retired = false;
    QTimer::singleShot(0, &callbacks, [&]() {
      retired = true;
      host.reset();
    });
    require(QMetaObject::invokeMethod(editor, "onStyleSwitched",
                                      Qt::DirectConnection),
            "Style Editor could not refresh its empty palette");
    require(!retired && editor,
            "style refresh dispatched queued panel destruction reentrantly");
    settle();
    require(retired && !editor,
            "queued Style Editor retirement did not complete after refresh");
  }
  checkpoint("workflow Style Editor callback lifetime passed");
  // Replacing a tree model must keep destroyed listeners installed by Qt's
  // stylesheet engine and other observers, even after repeated replacement.
  {
    class FixtureTree final : public TreeView {
    public:
      FixtureTree() : TreeView(nullptr) {}
      using TreeView::setModel;
    };
    QObject callbacks;
    bool destroyed = false;
    auto tree      = std::make_unique<FixtureTree>();
    tree->ensurePolished();
    QObject::connect(tree.get(), &QObject::destroyed, &callbacks,
                     [&]() { destroyed = true; });
    tree->setModel(new TreeModel(tree.get()));
    tree->setModel(new TreeModel(tree.get()));
    tree.reset();
    require(destroyed, "tree model replacement removed a destroyed listener");
  }
  checkpoint("workflow tree destruction listeners passed");
  // A console deleted while active never gets its owner's hideEvent, so it
  // must leave the static console registries on its own. A stale entry is
  // dereferenced by the next console that disables one of its buttons.
  {
    auto host     = std::make_unique<QWidget>();
    auto *layout  = new QVBoxLayout(host.get());
    auto *console = new FlipConsole(layout, {}, false, nullptr,
                                    "NativeUiRegistryConsole", nullptr);
    layout->addWidget(console);
    host->show();
    console->setActive(true);
    require(FlipConsole::m_visibleConsoles.contains(console) &&
                FlipConsole::m_currentConsole == console,
            "an active console did not register itself");
    const auto address = reinterpret_cast<quintptr>(console);
    host.reset();
    for (const FlipConsole *registered : FlipConsole::m_visibleConsoles)
      require(reinterpret_cast<quintptr>(registered) != address,
              "a destroyed console stayed in the visible console list");
    require(reinterpret_cast<quintptr>(FlipConsole::m_currentConsole) != address,
            "a destroyed console stayed the current console");
  }
  checkpoint("workflow console registry release passed");
  // Exercise real lazy/eager panels, including Function Editor and pooled
  // floating Flipbooks, rather than testing a mock layout switch.
  for (bool lazy : {true, false}) {
    preferences->setValue(lazyLoadRooms, lazy);
    for (const auto &preset : WorkflowPresets::presets) {
#if !defined(x64)
      if (QString::fromLatin1(preset.profile) == "StopMotion") continue;
#endif
      if (preferences->getCurrentRoomChoice() == preset.profile) continue;
      std::cerr << "workflow-switch: loading " << preset.profile
                << " lazy=" << lazy << std::endl;
      trigger(MI_OpenFileViewer);
      QPointer<Room> outgoing = main->getCurrentRoom();
      std::vector<QPointer<QWidget>> retired;
      for (int i = 0; i < main->getRoomCount(); ++i) {
        Room *room = main->getRoom(i);
        retired.emplace_back(room);
        for (auto *panel : room->findChildren<TPanel *>())
          retired.emplace_back(panel);
        auto *bar = qobject_cast<QMenuBar *>(menus->widget(i));
        retired.emplace_back(bar);
        for (auto *menu : bar->findChildren<QMenu *>())
          retired.emplace_back(menu);
      }
      if (lazy)
        nativeAction(preset.command)->trigger();
      else
        roomSet->setCurrentIndex(roomSet->findData(preset.profile));
      require(outgoing && main->getCurrentRoom() == outgoing.data(),
              "workflow destroyed its caller during QAction dispatch");
      settle();
      require(preferences->getCurrentRoomChoice() == preset.profile,
              "workflow command did not select its profile");
      for (const auto &retiredWidget : retired)
        require(retiredWidget.isNull(),
                "workflow retained an outgoing room, panel or menu");
      {
        const QWidgetList live = QApplication::allWidgets();
        for (FlipConsole *registered : FlipConsole::m_visibleConsoles)
          require(live.contains(registered),
                  "workflow retained a destroyed console in the console list");
        require(!FlipConsole::m_currentConsole ||
                    live.contains(FlipConsole::m_currentConsole),
                "workflow retained a destroyed current console");
      }
      check();
      // Reopening a pooled Flipbook after teardown must not reuse a dead
      // widget.
      trigger(MI_OpenFileViewer);
      for (int i = 0; i < main->getRoomCount(); ++i) {
        std::cerr << "workflow-switch: activating room " << i << std::endl;
        tabs->setCurrentIndex(i);
        settle();
        Room *room = main->getCurrentRoom();
        require(room == main->getRoom(i) && !room->notInitialized(),
                "workflow room did not initialize on tab activation");
        for (auto *panel : room->findChildren<TPanel *>())
          require(panel->widget(),
                  "workflow template references an unavailable panel");
        check();
      }
      std::cerr << "workflow-switch: room visits complete for "
                << preset.profile << std::endl;
      // Selecting the active workflow is a no-op, including panel identities.
      QPointer<Room> same = main->getCurrentRoom();
      trigger(preset.command);
      std::cerr << "workflow-switch: active-set selection complete for "
                << preset.profile << std::endl;
      require(same && main->getCurrentRoom() == same.data(),
              "selecting the active workflow rebuilt its panels");
    }
  }
  // Requests arriving before dispatch are coalesced into one final selection.
  nativeAction("MI_WorkflowCutout")->trigger();
  nativeAction("MI_Workflow2D")->trigger();
  settle();
  require(preferences->getCurrentRoomChoice() == "Tradigital",
          "queued workflow requests did not select the final choice");
  check();
  for (const auto &preset : WorkflowPresets::presets)
    if (originalProfile == preset.profile) trigger(preset.command);
  preferences->setValue(lazyLoadRooms, originalLazy);
  // Visiting every tab changes the per-profile saved active room. Restore the
  // caller's room as well as its set before subsequent drawing/UI fixtures.
  require(originalRoomIndex >= 0 && originalRoomIndex < main->getRoomCount(),
          "workflow fixture lost its original room");
  tabs->setCurrentIndex(originalRoomIndex);
  settle();
  require(main->getCurrentRoom()->getName() == originalRoomName,
          "workflow fixture did not restore its original active room");
  check();
  settings->hide();
  checkpoint("workflow menus and panel lifetimes passed");
}

void exerciseNativeUi(QMainWindow *window) {
  checkpoint("checking initialized application isolation");
  require(window && window->isVisible(), "application window is not visible");
  require(TEnv::getIsPortable(), "test application is not portable");
  require(QFileInfo(TEnv::getStuffDir().getQString()).canonicalFilePath() ==
              testRoot + "/portablestuff",
          "native stuff root escaped isolation");
  require(below(ToonzFolder::getMyModuleDir().getQString(), testRoot),
          "native preferences escaped isolation");
  require(below(TEnv::getConfigDir().getQString(), testRoot),
          "native configuration escaped isolation");
  require(below(ToonzFolder::getCacheRootFolder().getQString(), testRoot),
          "native cache escaped isolation");
  require(below(ToonzFolder::getCrashReportFolder().getQString(), testRoot),
          "native crash reports escaped isolation");
  require(!QApplication::activeModalWidget(), "unexpected startup modal dialog");

  TApp *app = TApp::instance();
  ToonzScene *scene = app->getCurrentScene()->getScene();
  TXsheet *xsheet = app->getCurrentXsheet()->getXsheet();
  require(scene && xsheet, "native startup did not create a disposable scene");
  require(xsheet->getFrameCount() == 0, "test scene is not empty");
  {
    QPointer<Room> currentRoom = qobject_cast<Room *>(app->getCurrentRoom());
    require(currentRoom, "title bar fixture has no current native room");
    DockLayout *layout = currentRoom->dockLayout();
    const QString roomName = currentRoom->getName();
    std::vector<QPointer<QWidget>> panels;
    for (int i = 0; i < layout->count(); ++i)
      panels.emplace_back(layout->itemAt(i)->widget());
    const int frame = app->getCurrentFrame()->getFrame();
    const int column = app->getCurrentColumn()->getColumnIndex();
    const bool dirty = app->getCurrentScene()->getDirtyFlag();
    TUndoManager *history = TUndoManager::manager();
    const int count = history->getHistoryCount();
    const int index = history->getCurrentHistoryIndex();
    exercisePanelTitleBarOwners();
    require(app->getCurrentScene()->getScene() == scene &&
                app->getCurrentXsheet()->getXsheet() == xsheet &&
                xsheet->getFrameCount() == 0 &&
                app->getCurrentFrame()->getFrame() == frame &&
                app->getCurrentColumn()->getColumnIndex() == column &&
                app->getCurrentScene()->getDirtyFlag() == dirty &&
                history->getHistoryCount() == count &&
                history->getCurrentHistoryIndex() == index,
            "title bar fixture changed the source scene, navigation or undo history");
    require(currentRoom && app->getCurrentRoom() == currentRoom.data() &&
                currentRoom->getName() == roomName &&
                currentRoom->dockLayout() == layout &&
                layout->count() == int(panels.size()),
            "title bar fixture replaced the working room or its layout");
    for (int i = 0; i < layout->count(); ++i)
      require(panels[i] && layout->itemAt(i)->widget() == panels[i].data(),
              "title bar fixture replaced or reordered a working-room panel");
  }

  // Test the real action registry and factory, including current Animate IDs.
  checkpoint("opening and searching native command palette");
  auto *palette = openPalette();
  require(!runnable(palette, MI_ToggleColumnOutline),
          "outline command was runnable without a drawing target");
  require(!runnable(palette, MI_MakeUniqueStyle),
          "unique style command was runnable without a picked gradient");
  require(search(palette, MI_OpenRigLibrary), "native Library action missing");
  require(search(palette, MI_OpenMotionPresets),
          "native Motion Presets action missing");
  require(search(palette, "T_Pump"), "native Width/Pump action missing");
  auto* panelsOnly = palette->findChild<QCheckBox*>("commandPalettePanels");
  require(panelsOnly && panelsOnly->isVisible() && !panelsOnly->isChecked(),
          "native panel filter was missing or active by default");
  panelsOnly->click();
  require(!search(palette, "T_Pump") && !search(palette, MI_ResetRoomLayout) &&
              !search(palette, MI_OpenCommandPalette),
          "non-panel command appeared in the panel directory");
  require(
      search(palette, MI_OpenRigLibrary) && search(palette, MI_FxParamEditor),
      "native floating panel registration missing");
  auto* primitive = search(palette, MI_OpenPrimitiveLibrary);
  require(primitive && primitive->text(2).contains(StackedMenuBar::tr("3D")),
          "primitive library missing its active room menu path");
  panelsOnly->click();
  require(search(palette, "T_Pump"),
          "leaving Panels did not restore tool search");
  require(openPalette() == palette, "reopening replaced the native palette");
  sendKey(palette, Qt::Key_Escape);

  // Use the Xsheet's own selection, not a stand-in QObject or fake handler.
  checkpoint("creating disposable native scene and selection");
  trigger(MI_OpenXshView);
  XsheetViewer *viewer = nullptr;
  for (auto *candidate : app->getCurrentRoom()->findChildren<XsheetViewer *>())
    if (candidate->isVisible()) {
      viewer = candidate;
      break;
    }
  require(viewer, "native Xsheet viewer is missing");
  viewer->setFocus(Qt::OtherFocusReason);
  settle();
  scene->setSceneName(L"NativeUiFixtureScene");
  auto *level = scene->createNewLevel(PLI_XSHLEVEL, L"NativeUiFixture")
                    ->getSimpleLevel();
  require(level, "disposable vector level was not created");
  level->setFrame(TFrameId(1), TVectorImageP(new TVectorImage));
  const TXshCell cell(level, TFrameId(1));
  for (int col = 0; col < 3; ++col)
    require(xsheet->setCell(0, col, cell), "disposable cell was not inserted");
  app->getCurrentXsheet()->notifyXsheetChanged();
  app->getCurrentColumn()->setColumnIndex(1);
  app->getCurrentFrame()->setFrame(0);

  DestructionCheckpoint translatorDestroyed{
      "fixture empty-cell translator destroyed"};
  EmptyCellCaptionTranslator emptyCellCaptionTranslator;
  checkpoint("checking native Drawing Substitution captions");
  require(QCoreApplication::installTranslator(&emptyCellCaptionTranslator),
          "empty-cell fixture translator could not be installed");
  trigger(MI_OpenDrawingSubstitutionPanel);
  const auto substitutionPanes =
      app->getCurrentRoom()->findChildren<DrawingSubstitutionPane *>();
  require(!substitutionPanes.isEmpty(), "native Drawing Substitution pane missing");
  DrawingSubstitutionPane *substitutionPane = nullptr;
  for (auto *candidate : substitutionPanes)
    if (candidate->isVisible()) {
      substitutionPane = candidate;
      break;
    }
  require(substitutionPane, "native Drawing Substitution pane is not visible");
  QLabel *substitutionName = substitutionPane->findChild<QLabel *>(
      "drawingSubstitutionLevelName");
  require(substitutionName && substitutionName->text() == "NativeUiFixture",
          "native Drawing Substitution did not show the fixture level");
  app->getCurrentFrame()->setFrame(1);
  settle();
  const QString literalLevelName = substitutionName->text();
  require(literalLevelName == "No level in the current cell",
          "native empty-cell fixture did not acquire its source caption");
  UiTranslations::captureAll();
  require(scene->getLevelSet()->renameLevel(level, literalLevelName.toStdWString()),
          "native equal-caption level rename failed");
  app->getCurrentFrame()->setFrame(0);
  settle();
  require(substitutionName->text() == literalLevelName,
          "native pane did not display the equal-text literal level name");

  TColumnSelection *selection = viewer->getColumnSelection();
  checkpoint("checking palette context preservation");
  selection->selectNone();
  selection->selectColumn(0);
  selection->selectColumn(2);
  selection->makeCurrent();
  const auto selectedColumns = selection->getIndices();
  const int currentFrame = app->getCurrentFrame()->getFrame();
  TUndoManager *undo = TUndoManager::manager();
  undo->reset();
  app->getCurrentScene()->setDirtyFlag(false);

  const auto selectionUnchanged = [&]() {
    require(app->getCurrentSelection()->getSelection() == selection &&
                selection->getIndices() == selectedColumns &&
                app->getCurrentColumn()->getColumnIndex() == 1 &&
                app->getCurrentFrame()->getFrame() == currentFrame &&
                app->getCurrentScene()->getScene() == scene &&
                app->getCurrentXsheet()->getXsheet() == xsheet &&
                substitutionName->text() == literalLevelName &&
                QString::fromStdWString(level->getName()) == literalLevelName,
            "palette or appearance change altered native selection context");
  };
  palette = openPalette();
  selectionUnchanged();
  sendKey(palette, Qt::Key_Escape);
  selectionUnchanged();
  require(undo->getHistoryCount() == 0 &&
              !app->getCurrentScene()->getDirtyFlag(),
          "opening and cancelling a palette modified the document");

  checkpoint("executing native outline command and undo");
  palette = openPalette();
  require(runnable(palette, MI_ToggleColumnOutline),
          "valid native outline selection was not runnable");
  int invocations = 0;
  DestructionCheckpoint outlineObserverDestroyed{
      "fixture outline observer destroyed"};
  QObject observer;
  QObject::connect(nativeAction(MI_ToggleColumnOutline), &QAction::triggered,
                   &observer, [&]() { ++invocations; });
  sendKey(palette, Qt::Key_Return);
  selectionUnchanged();
  require(invocations == 1 && undo->getHistoryCount() == 1,
          "palette did not execute exactly one native undoable command");
  require(xsheet->getColumn(0)->isOutlineView() &&
              !xsheet->getColumn(1)->isOutlineView() &&
              xsheet->getColumn(2)->isOutlineView(),
          "outline action used focus/current column instead of selected columns");
  undo->undo();
  require(!xsheet->getColumn(0)->isOutlineView() &&
              !xsheet->getColumn(2)->isOutlineView(),
          "native outline undo failed");
  undo->redo();
  require(xsheet->getColumn(0)->isOutlineView() &&
              xsheet->getColumn(2)->isOutlineView(),
          "native outline redo failed");

  // Run the actual Preferences controls and persistence adapter. Packaged
  // Japanese catalogs are required: a missing catalog is a failure, not a skip.
  checkpoint("opening native Preferences");
  const QString originalLanguage = UiLanguageManager::instance()->currentLanguage();
  const QString originalTheme = NativeTheme::instance().currentTheme();
  QWidget *preferences = preferencesPopup();
  const QString japanese = QString::fromUtf8("日本語");
  auto *language = comboWithValue(preferences, japanese);
  auto *theme = comboWithValue(preferences, QStringLiteral("Synthwave"));
  choose(language, "English");
  exerciseColorPreferences(preferences);

  // Exercise the real owners of translated choices. Keep these dialogs hidden:
  // no inbetween command or conversion is requested.
  checkpoint("initializing native interpolation dialog");
  DestructionCheckpoint interpolationDestroyed{
      "fixture interpolation dialog destroyed"};
  InbetweenDialog interpolation(window);
  interpolation.setValue("Ease Out");
  interpolation.setEase(23, 71);
  interpolation.setAutoMatch(true);
  QComboBox *interpolationMode = comboWithValue(&interpolation, "Ease Out");
  const int interpolationIndex = interpolation.getIndex("Ease Out");
  const QString englishInterpolation = interpolationMode->currentText();
  require(interpolationIndex == 2 && interpolation.getValue() == "Ease Out",
          "native interpolation fixture did not select Ease Out");

  // TLV is an input-dependent choice: native callers setFiles() before
  // setFormat(). Supply a real, disposable full-color image so the owner can
  // classify it and read its metadata through the normal initialization path.
  checkpoint("initializing idle native conversion dialog");
  DestructionCheckpoint conversionInputsDestroyed{
      "fixture conversion input directory destroyed"};
  QTemporaryDir conversionInputs(QDir(testRoot).filePath("conversion-input-XXXXXX"));
  require(conversionInputs.isValid(), "conversion input fixture directory failed");
  const QString conversionInput = conversionInputs.filePath("fixture.png");
  QImage conversionImage(2, 2, QImage::Format_ARGB32);
  conversionImage.fill(Qt::white);
  require(conversionImage.save(conversionInput, "PNG"),
          "conversion input fixture image could not be written");
  DestructionCheckpoint conversionDestroyed{
      "fixture conversion dialog destroyed"};
  ConvertPopup conversion(false);
  conversion.setFiles({TFilePath(conversionInput.toStdWString())});
  conversion.setFormat("tlv");
  const QString conversionToken = conversion.TlvMode_PaintedFromTwoImages;
  QComboBox *conversionMode = comboWithValue(&conversion, conversionToken);
  choose(conversionMode, conversionToken);
  const int conversionIndex = conversionMode->currentIndex();
  const QString englishConversion = conversionMode->currentText();
  require(conversion.getDestinationType() == "tlv",
          "native conversion fixture did not enable TLV for its raster input");
  require(conversion.getTlvMode() == conversionToken,
          "native conversion fixture did not select the two-image painting mode");
  require(!conversion.isConverting(),
          "native conversion fixture unexpectedly started conversion");

  int modeChanges = 0;
  DestructionCheckpoint modeObserverDestroyed{
      "fixture mode observer destroyed"};
  QObject modeObserver;
  for (QComboBox *combo : {interpolationMode, conversionMode}) {
    QObject::connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged),
                     &modeObserver, [&](int) { ++modeChanges; });
    QObject::connect(combo, &QComboBox::currentTextChanged, &modeObserver,
                     [&](const QString &) { ++modeChanges; });
  }
  const auto checkNativeModes = [&](bool isJapanese) {
    const QString emptyCellCaption = QCoreApplication::translate(
        "DrawingSubstitutionPane", "No level in the current cell");
    require((emptyCellCaption != literalLevelName) == isJapanese,
            "equal-text fixture did not provide a distinct translated caption");
    require(interpolation.getValue() == "Ease Out" &&
                interpolation.getIndex("Ease Out") == interpolationIndex &&
                interpolationMode->currentIndex() == interpolationIndex &&
                interpolation.slowStart() == 23 && interpolation.slowEnd() == 71 &&
                interpolation.autoMatch(),
            "language refresh changed native interpolation semantics or options");
    require(conversion.getTlvMode() == conversionToken &&
                conversion.TlvMode_PaintedFromTwoImages == conversionToken &&
                conversionMode->currentIndex() == conversionIndex &&
                conversion.getDestinationType() == "tlv" &&
                !conversion.isConverting(),
            "language refresh changed native conversion semantics or started work");
    require((interpolationMode->currentText() != englishInterpolation) == isJapanese &&
                (conversionMode->currentText() != englishConversion) == isJapanese,
            "native interpolation or conversion captions did not follow language");
    require(modeChanges == 0,
            "native caption refresh emitted an editing signal for a mode choice");
    selectionUnchanged();
  };

  QPointer<QAction> preferencesAction = nativeAction(MI_Preferences);
  const QString englishText = preferencesAction->text();
  viewer->changeWindowTitle();
  const QString englishXsheetTitle = viewer->parentWidget()->windowTitle();
  require(englishXsheetTitle.contains("NativeUiFixtureScene"),
          "native Xsheet title did not include the document name");
  auto *room = dynamic_cast<Room *>(app->getCurrentRoom());
  require(room, "native room type is missing");
  const QString roomName = room->getName();
  DestructionCheckpoint customTitlePanelDestroyed{
      "fixture custom title panel destroyed"};
  std::unique_ptr<TPanel> customTitlePanel(new TPanel(room));
  // Deliberately matches an existing translated caption but has no UI source
  // identity: a custom caption must never be translated by its spelling.
  customTitlePanel->setWindowTitle(QString::fromUtf8("Schematic"));
  const QKeySequence shortcut = preferencesAction->shortcut();
  const int historyCount = undo->getHistoryCount();
  const int historyIndex = undo->getCurrentHistoryIndex();
  const bool dirty = app->getCurrentScene()->getDirtyFlag();
  checkpoint("switching native UI to Japanese");
  choose(language, japanese);
  checkNativeModes(true);
  require(UiLanguageManager::instance()->currentLanguage() == japanese &&
              Preferences::instance()->getCurrentLanguage() == japanese,
          "Preferences language choice did not update native persisted state");
  DestructionCheckpoint savedPreferencesDestroyed{
      "fixture saved preferences destroyed"};
  QSettings savedPreferences(
      (ToonzFolder::getMyModuleDir() + TFilePath("preferences.ini")).getQString(),
      QSettings::IniFormat);
  savedPreferences.sync();
  require(savedPreferences.status() == QSettings::NoError &&
              savedPreferences.value("CurrentLanguageName").toString() == japanese,
          "native language preference was not saved in the isolated profile");
  require(preferencesAction &&
              nativeAction(MI_Preferences) == preferencesAction.data() &&
              preferencesAction->text() != englishText &&
              preferencesAction->shortcut() == shortcut,
          "live native action translation failed or replaced its identity");
  require(viewer->parentWidget()->windowTitle() != englishXsheetTitle &&
              viewer->parentWidget()->windowTitle().contains("NativeUiFixtureScene") &&
              scene->getSceneName() == L"NativeUiFixtureScene" &&
              room->getName() == roomName &&
              customTitlePanel->windowTitle() == "Schematic",
          "live native panel title failed or changed a document, room or custom name");
  selectionUnchanged();
  checkpoint("applying native Synthwave theme");
  choose(theme, "Synthwave");
  require(NativeTheme::instance().currentTheme() == "Synthwave" &&
              !qApp->styleSheet().isEmpty(),
          "Preferences did not apply the packaged native Synthwave theme");
  savedPreferences.sync();
  require(savedPreferences.status() == QSettings::NoError &&
              savedPreferences.value("CurrentStyleSheetName").toString() == "Synthwave",
          "native theme preference was not saved in the isolated profile");
  selectionUnchanged();
  checkpoint("repeating native language switches");
  for (const QString &nextLanguage : {QString("English"), japanese,
                                      QString("English")}) {
    choose(language, nextLanguage);
    checkNativeModes(nextLanguage == japanese);
  }
  checkpoint("restoring native appearance preferences");
  choose(language, originalLanguage);
  choose(theme, originalTheme);
  preferences->hide();
  require(undo->getHistoryCount() == historyCount &&
              undo->getCurrentHistoryIndex() == historyIndex &&
              app->getCurrentScene()->getDirtyFlag() == dirty,
          "appearance changes modified the document or its undo history");

  checkpoint("checking native widget inspector");
  palette = openPalette();
  auto *edit = palette->findChild<QLineEdit *>("commandPaletteSearch");
  trigger(MI_OpenWidgetInspector);
  auto inspectors = app->getCurrentRoom()->findChildren<WidgetInspector *>();
  require(inspectors.size() == 1 && inspectors.front()->isVisible(),
          "registered native inspector factory failed");
  WidgetInspector *inspector = inspectors.front();
  inspector->inspectWidget(edit);
  require(inspector->inspectedWidget() == edit,
          "native inspector did not inspect a real palette control");
  inspector->beginPicking();
  require(inspector->isPicking(), "native inspector did not start its picker");
  inspector->cancelPicking();
  require(!inspector->isPicking(), "native inspector left a picker active");
  selectionUnchanged();
  require(undo->getHistoryCount() == historyCount,
          "native inspector changed document undo history");
  inspector->clearInspection();
  // No close/save prompts; the temporary input is removed on return.
  checkpoint("clearing native fixture selection and history");
  selection->makeNotCurrent();
  app->getCurrentScene()->setDirtyFlag(false);
  undo->reset();
  checkpoint("destroying native fixture dialogs");
  checkpoint("checking native vector editing workflows");
  runVectorWorkflowNativeChecks();
  runVectorFillNativeChecks();
  runContourOutlineNativeChecks();
  runBrushWorkflowNativeChecks();
  runVectorMorphNativeChecks();
  runVectorOpacityProfileNativeChecks();
  runOpacityRenderNativeChecks();
  runOfflineGLWorkflowNativeChecks();
  runStrokeOpacityEditNativeChecks();
  std::cout << "vector-workflows: PASS (18 vector workflows; production renderer and native edits)" << std::endl;
}
}  // namespace

bool prepareNativeUiIntegrationTest(QString *error) {
  checkpoint("validating disposable fixture directory");
  const auto reject = [error](const char *reason) {
    if (error) *error = QString::fromLatin1(reason);
    return false;
  };
  const QString root = QFileInfo(QDir::currentPath()).canonicalFilePath();
  const QString temporary = QFileInfo(QDir::tempPath()).canonicalFilePath();
  if (!below(root, temporary))
    return reject("native UI test requires a disposable temporary directory");
  const QFileInfo marker(QDir(root).filePath(".groundzero-native-ui-test"));
  QFile markerFile(marker.filePath());
  if (marker.isSymLink() || !markerFile.open(QIODevice::ReadOnly) ||
      markerFile.readAll() != QByteArray("groundzero-native-ui-test\n"))
    return reject("native UI test isolation marker is missing or invalid");
  const QString stuff = QDir(root).filePath("portablestuff");
  if (!QFileInfo(stuff).isDir() || QFileInfo(stuff).isSymLink())
    return reject("native UI test needs a copied portable stuff directory");
  QDirIterator entries(stuff, QDir::AllEntries | QDir::Hidden |
                                 QDir::System | QDir::NoDotAndDotDot,
                       QDirIterator::Subdirectories);
  while (entries.hasNext()) {
    entries.next();
    if (entries.fileInfo().isSymLink())
      return reject("native UI test portable data cannot contain symlinks");
  }
  for (const QString &part : {QString("config"), QString("profiles"),
                             QString("projects")})
    if (!QFileInfo(QDir(stuff).filePath(part)).isDir())
      return reject("native UI test portable data is incomplete");
  const QString settings = QDir(root).filePath("qt-settings");
  if (!QDir().mkpath(settings))
    return reject("native UI test cannot create isolated settings");
  QSettings::setDefaultFormat(QSettings::IniFormat);
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings);
  QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings);
  ToonzFolder::setTestStorageRoot(TFilePath(root));
  testRoot = root;
  if (error) error->clear();
  checkpoint("disposable storage isolation prepared");
  return true;
}

bool resetNativeUiIntegrationScene(QString *error) {
  const auto reject = [error](const QString &message) {
    if (error) *error = message;
    std::cerr << "native-ui-integration: fixture reset: "
              << message.toStdString() << std::endl;
    return false;
  };
  if (error) error->clear();
  // This intentionally destructive cleanup is available only in a prepared
  // native test process, whose application data and current directory are the
  // disposable root validated before TApp initialization.
  if (testRoot.isEmpty() || !TEnv::getIsPortable() ||
      QFileInfo(QDir::currentPath()).canonicalFilePath() != testRoot ||
      QFileInfo(TEnv::getStuffDir().getQString()).canonicalFilePath() !=
          testRoot + "/portablestuff")
    return reject("Refusing to reset an unprepared or non-disposable scene");
  if (auto *modal = QApplication::activeModalWidget())
    return reject(QString("Unexpected modal before fixture reset: %1 (%2)")
                      .arg(modal->objectName(), modal->windowTitle()));
  auto *app = TApp::instance();
  auto *scene = app->getCurrentScene()->getScene();
  if (!scene) return reject("Disposable application scene is missing");
  checkpoint("discarding disposable fixture resources");
  if (auto *selection = TSelection::getCurrent()) selection->makeNotCurrent();
  TUndoManager::manager()->reset();
  std::vector<TXshLevel *> levels;
  scene->getLevelSet()->listLevels(levels);
  for (auto *level : levels) {
    if (auto *simple = level->getSimpleLevel()) {
      simple->getProperties()->setDirtyFlag(false);
      if (simple->getPalette()) simple->getPalette()->setDirtyFlag(false);
    } else if (auto *palette = level->getPaletteLevel()) {
      if (palette->getPalette()) palette->getPalette()->setDirtyFlag(false);
    }
  }
  if (FullColorPalette::instance()->getDirtyFlag())
    FullColorPalette::instance()->getPalette(scene)->setDirtyFlag(false);
  QStringList dirty;
  {
    SceneResources resources(scene, nullptr);
    resources.getDirtyResources(dirty);
  }
  if (!dirty.empty() || FullColorPalette::instance()->getDirtyFlag())
    return reject("Disposable resource inventory is still dirty before New Scene");
  app->getCurrentScene()->setDirtyFlag(false);

  // A save or error prompt here is a fixture failure, never a dialog to accept
  // automatically. Report the exact modal before the runner's outer timeout.
  QTimer deadline;
  deadline.setSingleShot(true);
  QObject::connect(&deadline, &QTimer::timeout, &deadline, []() {
    if (auto *modal = QApplication::activeModalWidget())
      std::cerr << "native-ui-integration: unexpected reset modal: "
                << modal->objectName().toStdString() << " ("
                << modal->windowTitle().toStdString() << ")" << std::endl;
    qFatal("native-ui-integration: disposable New Scene exceeded its 15-second deadline");
  });
  checkpoint("starting clean native New Scene");
  deadline.start(15000);
  IoCmd::newScene();
  deadline.stop();
  checkpoint("clean native New Scene returned");
  auto *fresh = app->getCurrentScene()->getScene();
  auto *sheet = app->getCurrentXsheet()->getXsheet();
  if (!fresh || !sheet || sheet != fresh->getXsheet() ||
      sheet->getFrameCount() != 0 || fresh->getLevelSet()->getLevelCount() != 0 ||
      app->getCurrentScene()->getDirtyFlag() || TSelection::getCurrent() ||
      TUndoManager::manager()->getHistoryCount() != 0)
    return reject("Native New Scene did not produce an empty clean fixture");
  return true;
}

int runNativeUiIntegrationTest(QMainWindow *window) {
  checkpoint("entered native fixture callback");
  try {
    require(!testRoot.isEmpty(), "native UI test was not prepared before startup");
    // Diagnostic selectors are interpreted only after the normal test-only
    // startup has validated a disposable profile. They never qualify the
    // mandatory all-workflows pass or emit its completion marker.
    const QByteArray diagnosticSuite = qgetenv("GROUNDZERO_NATIVE_UI_SUITE");
    if (!diagnosticSuite.isEmpty()) {
      require(!qEnvironmentVariableIsSet("GROUNDZERO_ARTIST_BENCHMARK"),
              "Native diagnostic suites cannot select the artist benchmark");
      if (diagnosticSuite == "function-workflow") {
        QString error;
        if (!runFunctionWorkflowIntegrationTest(window, &error)) {
          std::cerr << "native-ui-integration: FAIL: function-workflow: "
                    << error.toStdString() << std::endl;
          return 1;
        }
      } else if (diagnosticSuite == "mcp-handoff") {
        runMcpHandoffIntegrationTest();
      } else if (diagnosticSuite == "cast-workflow") {
        runCastWorkflowIntegrationTest(window);
      } else if (diagnosticSuite == "combined-timing") {
        QString error;
        if (!runFunctionTimingIntegrationTest(window, &error)) {
          std::cerr << "native-ui-integration: FAIL: combined-timing: "
                    << error.toStdString() << std::endl;
          return 1;
        }
      } else if (diagnosticSuite == "combined-cast-vector") {
        runCastVectorIntegrationTest(window);
      } else if (diagnosticSuite == "combined-fidelity") {
        runCombinedFidelityIntegrationTest(window);
      } else if (diagnosticSuite == "workflow-switch") {
        exerciseWorkflowSwitching(window);
        std::cout << "workflow-switch-native: PASS" << std::endl;
      } else if (diagnosticSuite == "workflow-ui") {
        exerciseWorkflowSwitching(window);
        exerciseNativeUi(window);
        std::cout << "workflow-ui-native: PASS" << std::endl;
      } else if (diagnosticSuite == "vector-renderer") {
        runOpacityRenderNativeChecks();
        runOfflineGLWorkflowNativeChecks();
        std::cout << "vector-renderer-native: PASS" << std::endl;
      } else {
        require(false, "Unknown native UI diagnostic suite selector");
      }
      std::cout << "native-ui-diagnostic: PASS " << diagnosticSuite.constData()
                << std::endl;
      return 0;
    }
    if (qEnvironmentVariableIsSet("GROUNDZERO_ARTIST_BENCHMARK"))
      return runArtistWorkflowBenchmark(window);
    QString cacheError;
    if (!runMediaCacheIntegrationTest(window, &cacheError)) {
      std::cerr << "native-ui-integration: FAIL: " << cacheError.toStdString() << std::endl;
      return 1;
    }
    QString animationError;
    if (!runAnimationWorkflowIntegrationTest(window, &animationError)) {
      std::cerr << "native-ui-integration: FAIL: animation workflow: "
                << animationError.toStdString() << std::endl;
      return 1;
    }
    exerciseBatchTaskLifetime(testRoot);
    exerciseStartupSceneList();
    exerciseCustomPanelLoading();
    exerciseUiMemoryOwnership(window);
    QString rasterPasteError;
    if (!runRasterPasteIntegrationTest(&rasterPasteError)) {
      std::cerr << "native-ui-integration: FAIL: raster paste: "
                << rasterPasteError.toStdString() << std::endl;
      return 1;
    }
    runFillSaveboxNativeChecks();
    QString vectorizerHandoffError;
    if (!runVectorizerHandoffIntegrationTest(&vectorizerHandoffError)) {
      std::cerr << "native-ui-integration: FAIL: vectorizer hand-off: "
                << vectorizerHandoffError.toStdString() << std::endl;
      return 1;
    }
    QString drawingCacheError;
    if (!runDrawingCacheIntegrationTest(&drawingCacheError)) {
      std::cerr << "native-ui-integration: FAIL: drawing cache: "
                << drawingCacheError.toStdString() << std::endl;
      return 1;
    }
    runRenderProgressNativeChecks();
    runEditorCommandNativeChecks();
    exerciseWorkflowRoomLifetime(window);
    exerciseWorkflowSwitching(window);
    exerciseNativeUi(window);
    checkpoint("native fixture dialogs destroyed; starting Function Editor workflow");
    QString functionError;
    if (!runFunctionWorkflowIntegrationTest(window, &functionError)) {
      std::cerr << "native-ui-integration: FAIL: " << functionError.toStdString() << std::endl;
      return 1;
    }
    runCastWorkflowIntegrationTest(window);
    QString timingError;
    if (!runFunctionTimingIntegrationTest(window, &timingError)) {
      std::cerr << "native-ui-integration: FAIL: function timing: "
                << timingError.toStdString() << std::endl;
      return 1;
    }
    runCastVectorIntegrationTest(window);
    runCombinedFidelityIntegrationTest(window);
    std::cout << "native-ui-integration: PASS" << std::endl;
    return 0;
  } catch (const Failure &failure) {
    std::cerr << "native-ui-integration: FAIL: " << failure.message << std::endl;
  } catch (const std::exception &failure) {
    std::cerr << "native-ui-integration: FAIL: " << failure.what() << std::endl;
  } catch (...) {
    std::cerr << "native-ui-integration: FAIL: unexpected native exception"
              << std::endl;
  }
  return 1;
}
