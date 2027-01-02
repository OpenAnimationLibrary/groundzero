

#include "menubar.h"
#include "windowsmenu.h"
#include "themeapplication.h"
#include "toonzqt/uitranslations.h"
#include "exrinspector.h"
#include "exrpassexport.h"
#include "customhelplink.h"
#include "workflowpresets.h"
#include "externalapplications.h"

// Tnz6 includes
#include "menubarcommandids.h"
#include "aspectguides.h"
#include "tapp.h"
#include "cellselection.h"
#include "mainwindow.h"
#include "menubarpopup.h"
#include "rigeasecommand.h"
#include "sceneviewercontextmenu.h"

// TnzQt includes
#include "toonzqt/tselectionhandle.h"
#include "toonzqt/dvdialog.h"
#include "toonzqt/menubarcommand.h"
#include "toonzqt/gutil.h"
#include "toonzqt/qtcompat.h"

// TnzLib includes
#include "toonz/toonzscene.h"
#include "toonz/childstack.h"
#include "toonz/tscenehandle.h"
#include "toonz/txsheethandle.h"
#include "toonz/tframehandle.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/toonzfolders.h"

// TnzTools includes
#include "tools/toolcommandids.h"

// TnzBase includes
#include "tenv.h"

// TnzCore includes
#include "tconvert.h"
#include "tsystem.h"

// Qt includes
#include <QCoreApplication>
#include <QIcon>
#include <QPainter>
#include <QMouseEvent>
#include <QHBoxLayout>
#include <QMenuBar>
#include <QShortcut>
#include <QDesktopServices>
#include <QCheckBox>
#include <QtDebug>
#include <QXmlStreamReader>

void UrlOpener::open() { QDesktopServices::openUrl(m_url); }

UrlOpener dvHome(QUrl("http://www.toonz.com/"));
UrlOpener manual(QUrl("file:///C:/gmt/butta/M&C in EU.pdf"));

TEnv::IntVar LockRoomTabToggle("LockRoomTabToggle", 0);

namespace {

QMenu *installWorkflowMenu(QMenuBar *menuBar) {
  QMenu *workflow = menuBar->findChild<QMenu *>(QStringLiteral("WorkflowMenu"),
                                                Qt::FindDirectChildrenOnly);
  if (!workflow) {
    workflow = new QMenu(menuBar);
    workflow->setObjectName("WorkflowMenu");
    UiTranslations::bind(workflow, "title", "StackedMenuBar",
                         QStringLiteral("Workflow"));
    QAction *before = nullptr;
    for (QAction *action : menuBar->actions()) {
      QMenu *menu = menuOfAction(action);
      if (menu && (menu->title() == StackedMenuBar::tr("Windows") ||
                   menu->title() == StackedMenuBar::tr("Help"))) {
        before = action;
        break;
      }
    }
    menuBar->insertMenu(before, workflow);
  }
  for (const auto &preset : WorkflowPresets::presets) {
    QAction *action = CommandManager::instance()->getAction(preset.command);
    if (!action || workflow->actions().contains(action)) continue;
    if (QString::fromLatin1(preset.profile) == "Default" &&
        !workflow->actions().isEmpty())
      workflow->addSeparator();
    workflow->addAction(action);
  }
  workflow->setToolTipsVisible(true);
  bool separatorAdded = false;
  for (auto application :
       {ExternalApplications::Ztoryc, ExternalApplications::OT3D}) {
    QAction *action = CommandManager::instance()->getAction(
        ExternalApplications::command(application));
    if (!action || workflow->actions().contains(action)) continue;
    if (!separatorAdded) {
      workflow->addSeparator();
      separatorAdded = true;
    }
    workflow->addAction(action);
  }
  if (!workflow->property("externalApplicationsConnected").toBool()) {
    workflow->setProperty("externalApplicationsConnected", true);
    QObject::connect(workflow, &QMenu::aboutToShow, workflow, []() {
      // Recheck only the two supplied paths when the menu is opened. No scans,
      // timer or watcher; empty settings never probe the filesystem.
      NativeExternalApplications::instance().refresh();
    });
  }
  return workflow;
}

void installQuickThemeMenu(QMenuBar *menuBar) {
  QMenu *workflow = installWorkflowMenu(menuBar);
  // Private layouts and some legacy rooms have no Workspace. Keep Theme
  // available in the existing Workflow menu without rewriting the layout.
  QMenu *workspace =
      menuBar->findChild<QMenu *>(QString::fromLatin1(WindowsMenu::workspace));
  QMenu *parent = workspace ? workspace : workflow;
  if (parent->findChild<QMenu *>(QStringLiteral("QuickThemeMenu"),
                                 Qt::FindDirectChildrenOnly))
    return;

  QAction *before = nullptr;
  if (workspace) {
    // Keep Reset Room Layout in its own section after the separator.
    for (QAction *action : workspace->actions()) {
      if (action->isSeparator()) {
        before = action;
        break;
      }
    }
  } else if (!workflow->isEmpty()) {
    workflow->addSeparator();
  }
  parent->insertMenu(before,
                     createQuickThemeMenu(NativeTheme::instance(), parent));
}

void ensureQuicklinkAction(QMenu *helpMenu) {
  QAction *quicklink = CommandManager::instance()->getAction(MI_Quicklink);
  if (!quicklink || helpMenu->actions().contains(quicklink)) return;

  const QList<QAction *> actions = helpMenu->actions();
  QAction *whatsNew = CommandManager::instance()->getAction(MI_OpenWhatsNew);
  int whatsNewIndex = actions.indexOf(whatsNew);
  if (whatsNewIndex >= 0) {
    QAction *before = whatsNewIndex + 1 < actions.size()
                          ? actions.at(whatsNewIndex + 1)
                          : nullptr;
    if (before)
      helpMenu->insertAction(before, quicklink);
    else
      helpMenu->addAction(quicklink);
    return;
  }

  QAction *about = CommandManager::instance()->getAction(MI_About);
  if (actions.contains(about))
    helpMenu->insertAction(about, quicklink);
  else
    helpMenu->addAction(quicklink);
}

void enableQuicklinkEditing(QMenu *helpMenu) {
  const char *propertyName = "quicklinkEditingEnabled";
  if (helpMenu->property(propertyName).toBool()) return;
  helpMenu->setProperty(propertyName, true);
  helpMenu->setContextMenuPolicy(Qt::CustomContextMenu);

  QObject::connect(
      helpMenu, &QWidget::customContextMenuRequested, helpMenu,
      [helpMenu](const QPoint &pos) {
        QAction *quicklink =
            CommandManager::instance()->getAction(MI_Quicklink);
        if (helpMenu->actionAt(pos) != quicklink) return;

        QMenu editMenu(helpMenu);
        QAction *editLink = editMenu.addAction(
            QCoreApplication::translate("MainWindow", "Edit Link..."));
        if (editMenu.exec(helpMenu->mapToGlobal(pos)) != editLink) return;

        bool ok      = false;
        QString link = DVGui::getText(
            QCoreApplication::translate("MainWindow", "Edit Quicklink"),
            QCoreApplication::translate("MainWindow", "Link:"),
            CustomHelpLink::current(), &ok);
        if (ok) CustomHelpLink::set(link);
      });
}

void ensureHelpActions(QMenu *helpMenu) {
  ensureQuicklinkAction(helpMenu);
  enableQuicklinkEditing(helpMenu);
}

// Older room layouts can place Export Level in File, Level or a submenu.
// Respect an existing SVG command anywhere in the saved layout.
void ensureExportToSVG(QMenuBar *menuBar) {
  auto *commands = CommandManager::instance();
  auto *svg      = commands->getAction(MI_ExportToSVG);
  if (!svg || menuBar->actions().contains(svg)) return;

  auto *anchor    = commands->getAction(MI_ExportLevel);
  QMenu *target   = nullptr;
  QAction *before = nullptr;
  for (QMenu *menu : menuBar->findChildren<QMenu *>()) {
    const auto actions = menu->actions();
    if (actions.contains(svg)) return;
    const int index = actions.indexOf(anchor);
    if (!target && index >= 0) {
      target = menu;
      before = actions.value(index + 1);
    }
  }
  if (target) target->insertAction(before, svg);
}

// Saved room menus predate new commands. Locate Cells recursively using the
// same Qt 5/6 submenu helper as other dynamically maintained menus.
void ensureShapeTweenMenu(QMenuBar *menuBar) {
  const auto findCells = [](auto &&self, QMenu *menu) -> QMenu * {
    QString title = menu->title();
    title.remove('&');
    if (title == QCoreApplication::translate("StackedMenuBar", "Cells") ||
        title == QStringLiteral("Cells"))
      return menu;
    for (auto *action : menu->actions())
      if (auto *child = menuOfAction(action))
        if (auto *found = self(self, child)) return found;
    return nullptr;
  };
  const auto contains = [](auto &&self, QMenu *menu, QAction *command) -> bool {
    if (menu->actions().contains(command)) return true;
    for (auto *action : menu->actions())
      if (auto *child = menuOfAction(action))
        if (self(self, child, command)) return true;
    return false;
  };
  auto *manager = CommandManager::instance();
  auto *create  = manager->getAction(MI_CreateShapeTween);
  if (!create) return;
  for (auto *action : menuBar->actions()) {
    auto *menu = menuOfAction(action);
    if (!menu) continue;
    auto *cells = findCells(findCells, menu);
    if (!cells || contains(contains, cells, create)) continue;
    auto *tween = cells->addMenu(
        QCoreApplication::translate("StackedMenuBar", "Shape Tween"));
    UiTranslations::bind(tween, "title", "StackedMenuBar",
                         QStringLiteral("Shape Tween"));
    for (const char *id :
         {MI_CreateShapeTween, MI_RemoveShapeTween, MI_SetInbetweenFrame,
          MI_SetHoldFrame, MI_ShapeTweenSettings, MI_ConvertInbetweenToDrawing,
          MI_PasteAsDrawings})
      if (auto *command = manager->getAction(id)) tween->addAction(command);
  }
}

bool ensureAnimatedSvgAction(QMenu *menu) {
  QAction *svgAction =
      CommandManager::instance()->getAction(MI_ExportAnimatedSVG);
  if (!svgAction || menu->actions().contains(svgAction)) return true;

  QAction *ocaAction = CommandManager::instance()->getAction(MI_ExportOCA);
  const QList<QAction *> actions = menu->actions();
  int ocaIndex                   = actions.indexOf(ocaAction);
  if (ocaIndex >= 0) {
    QAction *before =
        ocaIndex + 1 < actions.size() ? actions.at(ocaIndex + 1) : nullptr;
    if (before)
      menu->insertAction(before, svgAction);
    else
      menu->addAction(svgAction);
    return true;
  }

  for (QAction *action : actions) {
    if (QMenu *subMenu = menuOfAction(action))
      if (ensureAnimatedSvgAction(subMenu)) return true;
  }
  return false;
}

// Render > Check Scene, added after users could save their own menus: after
// Output Settings, or at the end.
void ensureCheckSceneAction(QMenu *renderMenu) {
  QAction *check = CommandManager::instance()->getAction(MI_CheckScene);
  if (!check || renderMenu->actions().contains(check)) return;

  const QList<QAction *> actions = renderMenu->actions();
  int outputIndex =
      actions.indexOf(CommandManager::instance()->getAction(MI_OutputSettings));
  if (outputIndex >= 0 && outputIndex + 1 < actions.size())
    renderMenu->insertAction(actions.at(outputIndex + 1), check);
  else
    renderMenu->addAction(check);
}

bool menuContainsAction(QMenu *menu, QAction *target) {
  for (QAction *action : menu->actions()) {
    if (action == target) return true;
    QMenu *subMenu = menuOfAction(action);
    if (subMenu && menuContainsAction(subMenu, target)) return true;
  }
  return false;
}

void ensureParticleCacheActions(QMenu *fileMenu) {
  QAction *media = CommandManager::instance()->getAction(MI_ManageMediaCache);
  if (media && !menuContainsAction(fileMenu, media)) fileMenu->addAction(media);
  QAction *recovery = CommandManager::instance()->getAction(MI_RecoveryStatus);
  if (recovery && !menuContainsAction(fileMenu, recovery)) fileMenu->addAction(recovery);
  QMenu *menu = nullptr;
  const QString title = QCoreApplication::translate("MainWindow", "Particle Caches");
  for (QAction *action : fileMenu->actions()) {
    QMenu *candidate = menuOfAction(action);
    if (candidate && candidate->title() == title) { menu = candidate; break; }
  }
  for (CommandId id : {MI_ImportParticleCache, MI_InspectParticleCache,
                       MI_BakeParticleEffect, MI_ExportParticleCache}) {
    QAction *action = CommandManager::instance()->getAction(id);
    if (!action || menuContainsAction(fileMenu, action)) continue;
    if (!menu) menu = fileMenu->addMenu(title);
    menu->addAction(action);
  }
}

void ensurePanelAction(QMenu *windowsMenu, CommandId id) {
  QAction *panelAction = CommandManager::instance()->getAction(id);
  if (!panelAction || menuContainsAction(windowsMenu, panelAction)) return;

  QAction *customPanels =
      CommandManager::instance()->getAction(MI_OpenCustomPanels);
  if (windowsMenu->actions().contains(customPanels))
    windowsMenu->insertAction(customPanels, panelAction);
  else
    windowsMenu->addAction(panelAction);
}

// Panels added after users could save their own menus.
void ensureNewPanelActions(QMenu *windowsMenu) {
  ensurePanelAction(windowsMenu, MI_OpenAlignmentPanel);
  ensurePanelAction(windowsMenu, MI_OpenSymbols);
  ensurePanelAction(windowsMenu, MI_OpenPosesPanel);
  ensurePanelAction(windowsMenu, MI_OpenReferencePanel);
  ensurePanelAction(windowsMenu, MI_OpenDrawingSubstitutionPanel);
  ensurePanelAction(windowsMenu, MI_OpenSubstitutionSlider);
  ensurePanelAction(windowsMenu, MI_OpenStoryboardPanel);
  ensurePanelAction(windowsMenu, MI_OpenMasterControllers);
  ensurePanelAction(windowsMenu, MI_OpenOffsetLayers);
  ensurePanelAction(windowsMenu, MI_OpenRigLibrary);
  ensurePanelAction(windowsMenu, MI_OpenMotionPresets);
  ensurePanelAction(windowsMenu, MI_OpenArtLayerManager);
  ensurePanelAction(windowsMenu, MI_OpenCommandPalette);
  ensurePanelAction(windowsMenu, MI_OpenSelectionSpaces);
  ensurePanelAction(windowsMenu, MI_OpenVisualLutBrowser);
  ensurePanelAction(windowsMenu, MI_OpenWidgetInspector);
  ensurePanelAction(windowsMenu, MI_OpenSpacingChart);
}

}  // namespace

//======================================================================// RoomTabWidget
//-----------------------------------------------------------------------------

RoomTabWidget::RoomTabWidget(QWidget *parent)
    : QTabBar(parent)
    , m_clickedTabIndex(-1)
    , m_tabToDeleteIndex(-1)
    , m_renameTabIndex(-1)
    , m_renameTextField(new DVGui::LineEdit(this))
    , m_isLocked(LockRoomTabToggle != 0) {
  m_renameTextField->hide();
  connect(m_renameTextField, SIGNAL(editingFinished()), this,
          SLOT(updateTabName()));
}

//-----------------------------------------------------------------------------

RoomTabWidget::~RoomTabWidget() {}

//-----------------------------------------------------------------------------

void RoomTabWidget::swapIndex(int firstIndex, int secondIndex) {
  QString firstText = tabText(firstIndex);
  removeTab(firstIndex);
  insertTab(secondIndex, firstText);
  emit indexSwapped(firstIndex, secondIndex);

  setCurrentIndex(secondIndex);
}

//-----------------------------------------------------------------------------

void RoomTabWidget::mousePressEvent(QMouseEvent *event) {
  m_renameTextField->hide();
  if (event->button() == Qt::LeftButton) {
    m_clickedTabIndex = tabAt(event->pos());
    if (m_clickedTabIndex < 0) return;
    setCurrentIndex(m_clickedTabIndex);
  }
}

//-----------------------------------------------------------------------------

void RoomTabWidget::mouseMoveEvent(QMouseEvent *event) {
  if (m_isLocked) return;
  if (event->buttons()) {
    int tabIndex = tabAt(event->pos());
    if (tabIndex == m_clickedTabIndex || tabIndex < 0 || tabIndex >= count() ||
        m_clickedTabIndex < 0)
      return;
    swapIndex(m_clickedTabIndex, tabIndex);
    m_clickedTabIndex = tabIndex;
  }
}

//-----------------------------------------------------------------------------

void RoomTabWidget::mouseReleaseEvent(QMouseEvent *event) {
  m_clickedTabIndex = -1;
}

//-----------------------------------------------------------------------------
/*! Set a text field with focus in event position to edit tab name.
 */
void RoomTabWidget::mouseDoubleClickEvent(QMouseEvent *event) {
  if (m_isLocked) return;
  int index = tabAt(event->pos());
  if (index < 0) return;
  m_renameTabIndex     = index;
  DVGui::LineEdit *fld = m_renameTextField;
  fld->setText(tabText(index));
  fld->setGeometry(tabRect(index));
  fld->show();
  fld->selectAll();
  fld->setFocus(Qt::OtherFocusReason);
}

//-----------------------------------------------------------------------------

void RoomTabWidget::contextMenuEvent(QContextMenuEvent *event) {
  if (m_isLocked) return;
  m_tabToDeleteIndex = -1;
  QMenu *menu        = new QMenu(this);
  QAction *newRoom   = menu->addAction(tr("New Room"));
  connect(newRoom, SIGNAL(triggered()), SLOT(addNewTab()));

  int index = tabAt(event->pos());
  if (index >= 0) {
    m_tabToDeleteIndex = index;
    if (index != currentIndex()) {
      QAction *deleteRoom =
          menu->addAction(tr("Delete Room \"%1\"").arg(tabText(index)));
      connect(deleteRoom, SIGNAL(triggered()), SLOT(deleteTab()));
    }
#if defined(_WIN32) || defined(_CYGWIN_)
    /*- customize menubar -*/
    QAction *customizeMenuBar = menu->addAction(
        tr("Customize Menu Bar of Room \"%1\"").arg(tabText(index)));
    connect(customizeMenuBar, SIGNAL(triggered()), SLOT(onCustomizeMenuBar()));
#endif
  }
  menu->exec(event->globalPos());
}

//-----------------------------------------------------------------------------

void RoomTabWidget::updateTabName() {
  int index = m_renameTabIndex;
  if (index < 0) return;
  m_renameTabIndex = -1;
  QString newName  = m_renameTextField->text();
  setTabText(index, newName);
  m_renameTextField->hide();
  emit renameTabRoom(index, newName);
}

//-----------------------------------------------------------------------------

void RoomTabWidget::addNewTab() {
  insertTab(0, tr("Room"));
  emit insertNewTabRoom();
}

//-----------------------------------------------------------------------------

void RoomTabWidget::deleteTab() {
  assert(m_tabToDeleteIndex != -1);

  QString question(tr("Are you sure you want to remove room %1")
                       .arg(tabText(m_tabToDeleteIndex)));
  int ret = DVGui::MsgBox(question, QObject::tr("Yes"), QObject::tr("No"));
  if (ret == 0 || ret == 2) return;

  emit deleteTabRoom(m_tabToDeleteIndex);
  removeTab(m_tabToDeleteIndex);
  m_tabToDeleteIndex = -1;
}

//-----------------------------------------------------------------------------

void RoomTabWidget::setIsLocked(bool lock) {
  m_isLocked        = lock;
  LockRoomTabToggle = (lock) ? 1 : 0;
}

//-----------------------------------------------------------------------------

void RoomTabWidget::onCustomizeMenuBar() {
  /*- use m_tabToDeleteIndex for index of a room of which menubar is to be
   * customized -*/
  assert(m_tabToDeleteIndex != -1);

  emit customizeMenuBar(m_tabToDeleteIndex);
}

//======================================================================// StackedMenuBar
//-----------------------------------------------------------------------------

StackedMenuBar::StackedMenuBar(QWidget *parent) : QStackedWidget(parent) {
  setObjectName("StackedMenuBar");
}

//---------------------------------------------------------------------------------

void StackedMenuBar::clear() {
  while (count()) {
    QWidget *menu = widget(0);
    menu->hide();
    removeWidget(menu);
    delete menu;
  }
}

void StackedMenuBar::createMenuBarByName(const QString &roomName) {
  std::cout << "create " << roomName.toStdString() << std::endl;
#if defined(_WIN32) || defined(_CYGWIN_)
  if (roomName == "Cleanup")
    addWidget(createCleanupMenuBar());
  else if (roomName == "PltEdit")
    addWidget(createPltEditMenuBar());
  else if (roomName == "InknPaint")
    addWidget(createInknPaintMenuBar());
  else if (roomName == "Xsheet" || roomName == "Schematic" ||
           roomName == "QAR" || roomName == "Flip")
    addWidget(createXsheetMenuBar());
  else if (roomName == "Batches")
    addWidget(createBatchesMenuBar());
  else if (roomName == "Browser")
    addWidget(createBrowserMenuBar());
  else /*-- どれにもあてはまらない場合は全てのコマンドの入ったメニューバーを作る
          --*/
    addWidget(createFullMenuBar());
#else
  /* OSX では stacked menu が動いていないのでとりあえず full のみ作成する */
  addWidget(createFullMenuBar());
#endif
  // Legacy room menus also need the panel when no saved menu is available.
  QMenuBar *menuBar = qobject_cast<QMenuBar *>(widget(count() - 1));
  if (menuBar) {
    ensureShapeTweenMenu(menuBar);
    for (QAction *action : menuBar->actions()) {
      QMenu *subMenu = menuOfAction(action);
      if (subMenu && subMenu->title() == tr("Windows"))
        ensureNewPanelActions(subMenu);
      if (subMenu && subMenu->title() == tr("File"))
        ensureParticleCacheActions(subMenu);
    }
  }
}

//---------------------------------------------------------------------------------

void StackedMenuBar::loadAndAddMenubar(const TFilePath &fp) {
#if defined(_WIN32) || defined(_CYGWIN_)
  QMenuBar *menuBar = loadMenuBar(fp);
  if (menuBar)
    addWidget(menuBar);
  else
    addWidget(createFullMenuBar());
#else
  /* OSX では stacked menu が動いていないのでとりあえず full のみ作成する */
  addWidget(createFullMenuBar());
#endif
}

//---------------------------------------------------------------------------------

QMenuBar *StackedMenuBar::loadMenuBar(const TFilePath &fp) {
  QFile file(toQString(fp));
  if (!file.open(QFile::ReadOnly | QFile::Text)) {
    qDebug() << "Cannot read file" << file.errorString();
    return 0;
  }

  QXmlStreamReader reader(&file);
  QMenuBar *menuBar = new QMenuBar(this);

  if (reader.readNextStartElement()) {
    if (reader.name().toString() == "menubar") {
      while (reader.readNextStartElement()) {
        if (reader.name().toString() == "menu") {
          QString title = reader.attributes().value("title").toString();
          /*- Menu title will be translated if the title is registered in
           * translation file -*/
          QMenu *menu = new QMenu(tr(title.toStdString().c_str()), menuBar);
          if (title == QStringLiteral("Workflow"))
            menu->setObjectName("WorkflowMenu");
          else if (title == QLatin1String(WindowsMenu::workspace))
            menu->setObjectName(title);
          UiTranslations::bind(menu, "title", "StackedMenuBar", title);
          menu->setToolTipsVisible(true);
          const bool loaded =
              title == QStringLiteral("Windows")
                  ? loadWindowsMenu(menu, WindowsMenu::readLayout(reader))
                  : readMenuRecursive(reader, menu);
          if (loaded) {
            // Older Windows profiles keep private menu XML files. Add the new
            // built-in command without replacing the user's customized menu.
            if (title == QStringLiteral("File")) {
              auto *commands = CommandManager::instance();
              addExrPassExport(menu);
              auto *reload = commands->getAction(MI_ReloadScene);
              auto actions = menu->actions();
              auto *load   = commands->getAction(MI_LoadScene);
              int index    = actions.indexOf(load);
              if (reload && !actions.contains(reload))
                menu->insertAction(
                    index < 0 ? nullptr : actions.value(index + 1), reload);
            }
            if (title == QStringLiteral("Help")) ensureHelpActions(menu);
            if (title == QStringLiteral("File")) ensureParticleCacheActions(menu);
            if (title == QStringLiteral("File")) ensureAnimatedSvgAction(menu);
            if (title == QStringLiteral("Render")) ensureCheckSceneAction(menu);
            menuBar->addMenu(menu);
          } else {
            reader.raiseError(tr("Failed to load menu %1").arg(title));
            delete menu;
          }
        } else if (reader.name().toString() == "command") {
          // Read the optional 'label' attribute for display
          QString displayLabel = reader.attributes().value("label").toString();
          QString cmdName      = reader.readElementText();

          QAction *action = CommandManager::instance()->getAction(
              cmdName.toStdString().c_str());
          if (action) {
            // Override the QAction text if a custom 'label' attribute is
            // provided
            if (!displayLabel.isEmpty()) {
              UiTranslations::bind(action, "text", "StackedMenuBar", displayLabel);
            }
            menuBar->addAction(action);
          } else {
            reader.raiseError(tr("Failed to add command %1").arg(cmdName));
          }
        } else {
          reader.skipCurrentElement();
        }
      }
    } else {
      reader.raiseError(QObject::tr("Incorrect file"));
    }
  }

  if (reader.hasError()) {
    delete menuBar;
    qDebug() << "XML error:" << reader.errorString();
    return 0;
  }
  ensureExportToSVG(menuBar);
  installQuickThemeMenu(menuBar);
  ensureShapeTweenMenu(menuBar);
  HideLineStrokeGui::ensureViewMenuEntry(menuBar);
  return menuBar;
}

//---------------------------------------------------------------------------------

bool StackedMenuBar::loadWindowsMenu(QMenu* menu, const QByteArray& layout) {
  QXmlStreamReader reader(layout);
  if (!reader.readNextStartElement() || !readMenuRecursive(reader, menu))
    return false;

  const bool standard = layout == WindowsMenu::standard();
  if (standard) {
    ensurePanelAction(menu, MI_OpenSelectionSpaces);
    ensurePanelAction(menu, MI_OpenVisualLutBrowser);
  } else
    ensureNewPanelActions(menu);
  QMenu* fx = WindowsMenu::section(menu, WindowsMenu::rendering);
  addExrInspector(fx ? fx : menu);

  if (standard) {
    WindowsMenu::sortOnShow(menu);
    // The Custom Panels action owns its own menu, including user folders.
    // Only sort the category menus created by readMenuRecursive.
    for (QMenu* group :
         menu->findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly)) {
      if (group->isEmpty())
        group->menuAction()->setVisible(false);
      else
        WindowsMenu::sortOnShow(group);
    }
  }
  return true;
}

//---------------------------------------------------------------------------------

bool StackedMenuBar::readMenuRecursive(QXmlStreamReader &reader, QMenu *menu) {
  while (reader.readNextStartElement()) {
    if (reader.name().toString() == "menu") {
      QString title  = reader.attributes().value("title").toString();
      QMenu *subMenu = new QMenu(tr(title.toStdString().c_str()), menu);
      if (title == QLatin1String(WindowsMenu::capture) ||
          title == QLatin1String(WindowsMenu::rendering) ||
          title == QLatin1String(WindowsMenu::workspace))
        subMenu->setObjectName(title);
      UiTranslations::bind(subMenu, "title", "StackedMenuBar", title);

      if (readMenuRecursive(reader, subMenu)) {
        // Existing rooms can have a private copy of the Import menu.
        if (title == QStringLiteral("Import")) {
          auto *project =
              CommandManager::instance()->getAction(MI_ImportAMProject);
          if (project && !subMenu->actions().contains(project))
            subMenu->addAction(project);
        }
        menu->addMenu(subMenu);
      } else {
        reader.raiseError(tr("Failed to load menu %1").arg(title));
        delete subMenu;
        return false;
      }
    } else if (reader.name().toString() == "command") {
      QString displayLabel = reader.attributes().value("label").toString();
      QString cmdName      = reader.readElementText();
      QAction *action =
          CommandManager::instance()->getAction(cmdName.toStdString().c_str());
      if (action) {
        if (!displayLabel.isEmpty()) {
          UiTranslations::bind(action, "text", "StackedMenuBar", displayLabel);
        }
        menu->addAction(action);
      }
    } else if (reader.name().toString() == "command_debug") {
#ifndef NDEBUG
      QString displayLabel = reader.attributes().value("label").toString();
      QString cmdName      = reader.readElementText();
      QAction *action =
          CommandManager::instance()->getAction(cmdName.toStdString().c_str());
      if (action) {
        if (!displayLabel.isEmpty()) {
          UiTranslations::bind(action, "text", "StackedMenuBar", displayLabel);
        }
        menu->addAction(action);
      }
#else
      reader.skipCurrentElement();
#endif
    } else if (reader.name().toString() == "separator") {
      menu->addSeparator();
      reader.skipCurrentElement();
    } else {
      reader.skipCurrentElement();
    }
  }

  QAction *safeArea  = CommandManager::instance()->getAction(MI_SafeArea);
  QAction *guide     = CommandManager::instance()->getAction(MI_CenterCutGuide);
  const auto actions = menu->actions();
  QAction *redo   = CommandManager::instance()->getAction(MI_Redo);
  QAction *repeat = CommandManager::instance()->getAction(MI_Repeat);
  const int redoIndex = actions.indexOf(redo);
  if (repeat && redoIndex >= 0 && !actions.contains(repeat))
    menu->insertAction(actions.value(redoIndex + 1), repeat);

  // Saved layouts can put Render in the File menu or a custom submenu.
  auto *commands        = CommandManager::instance();
  auto *renderTask      = commands->getAction(MI_RenderInTasks);
  auto *archive         = commands->getAction(MI_ExportProductionArchive);
  const int exportIndex =
      actions.indexOf(commands->getAction(MI_ExportCurrentScene));
  if (archive && exportIndex >= 0 && !actions.contains(archive))
    menu->insertAction(actions.value(exportIndex + 1), archive);
  const int renderIndex = actions.indexOf(commands->getAction(MI_Render));
  if (renderTask && renderIndex >= 0 && !actions.contains(renderTask))
    menu->insertAction(actions.value(renderIndex + 1), renderTask);

  const int index    = actions.indexOf(safeArea);
  if (guide && index >= 0 && !actions.contains(guide))
    menu->insertMenu(
        index + 1 < actions.size() ? actions.at(index + 1) : nullptr,
        AspectGuides::createMenu(menu));

  return !reader.hasError();
}

//---------------------------------------------------------------------------------

QMenuBar *StackedMenuBar::createCleanupMenuBar() {
  QMenuBar *cleanupMenuBar = new QMenuBar(this);
  //----Files Menu
  QMenu *filesMenu = addMenu(tr("Files"), cleanupMenuBar);
  UiTranslations::bind(filesMenu, "title", "StackedMenuBar",
                       QStringLiteral("Files"));
  addMenuItem(filesMenu, MI_LoadLevel);
  addMenuItem(filesMenu, MI_LoadFolder);
  addMenuItem(filesMenu, MI_SaveLevel);
  addMenuItem(filesMenu, MI_SaveLevelAs);
  addMenuItem(filesMenu, MI_ExportLevel);
  addMenuItem(filesMenu, MI_ExportToSVG);
  addMenuItem(filesMenu, MI_OpenRecentLevel);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_LoadScene);
  addMenuItem(filesMenu, MI_ReloadScene);
  addExrPassExport(filesMenu);
  addMenuItem(filesMenu, MI_SaveAll);
  addMenuItem(filesMenu, MI_RecoveryStatus);
  addMenuItem(filesMenu, MI_OpenRecentScene);
  addMenuItem(filesMenu, MI_SaveScene);
  addMenuItem(filesMenu, MI_SaveSceneAs);
  addMenuItem(filesMenu, MI_RevertScene);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_ConvertFileWithInput);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_NewScene);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_Quit);

  //----Scan Menu
  QMenu *scanMenu = addMenu(tr("Scan"), cleanupMenuBar);
  UiTranslations::bind(scanMenu, "title", "StackedMenuBar",
                       QStringLiteral("Scan"));
  addMenuItem(scanMenu, MI_DefineScanner);
  addMenuItem(scanMenu, MI_ScanSettings);
  addMenuItem(scanMenu, MI_Scan);
  addMenuItem(scanMenu, MI_SetScanCropbox);
  addMenuItem(scanMenu, MI_ResetScanCropbox);

  //----Settings Menu
  QMenu *settingsMenu = addMenu(tr("Settings"), cleanupMenuBar);
  UiTranslations::bind(settingsMenu, "title", "StackedMenuBar",
                       QStringLiteral("Settings"));
  addMenuItem(settingsMenu, MI_CleanupSettings);
  settingsMenu->addSeparator();
  addMenuItem(settingsMenu, MI_OutputSettings);
  addMenuItem(settingsMenu, MI_LevelSettings);

  //----Processing Menu
  QMenu *processingMenu = addMenu(tr("Processing"), cleanupMenuBar);
  UiTranslations::bind(processingMenu, "title", "StackedMenuBar",
                       QStringLiteral("Processing"));
  addMenuItem(processingMenu, MI_CameraTest);
  addMenuItem(processingMenu, MI_OpacityCheck);
  addMenuItem(processingMenu, MI_CleanupPreview);
  addMenuItem(processingMenu, MI_Cleanup);

  //---Edit Menu
  QMenu *editMenu = addMenu(tr("Edit"), cleanupMenuBar);
  UiTranslations::bind(editMenu, "title", "StackedMenuBar",
                       QStringLiteral("Edit"));
  addMenuItem(editMenu, MI_Undo);
  addMenuItem(editMenu, MI_Redo);
  addMenuItem(editMenu, MI_Repeat);
  editMenu->addSeparator();
  addMenuItem(editMenu, MI_NextFrame);
  addMenuItem(editMenu, MI_PrevFrame);
  addMenuItem(editMenu, MI_FirstFrame);
  addMenuItem(editMenu, MI_LastFrame);
  addMenuItem(editMenu, MI_TestAnimation);
  editMenu->addSeparator();
  addMenuItem(editMenu, MI_Copy);
  addMenuItem(editMenu, MI_Cut);
  addMenuItem(editMenu, MI_Paste);
  addMenuItem(editMenu, MI_PasteAbove);
  addMenuItem(editMenu, MI_PasteInto);
  editMenu->addSeparator();
  addMenuItem(editMenu, MI_Clear);
  addMenuItem(editMenu, MI_ClearViewerContent);
  addMenuItem(editMenu, MI_Insert);
  addMenuItem(editMenu, MI_InsertAbove);
  addMenuItem(editMenu, MI_SelectAll);
  addMenuItem(editMenu, MI_InvertSelection);

  //----Windows Menu
  QMenu *windowsMenu = addMenu(tr("Windows"), cleanupMenuBar);
  UiTranslations::bind(windowsMenu, "title", "StackedMenuBar",
                       QStringLiteral("Windows"));
  addMenuItem(windowsMenu, MI_OpenFileBrowser);
  addExrInspector(windowsMenu);
  addMenuItem(windowsMenu, MI_OpenPreproductionBoard);
  addMenuItem(windowsMenu, MI_OpenStyleControl);
  addMenuItem(windowsMenu, MI_OpenComboViewer);
  addMenuItem(windowsMenu, MI_OpenXshView);
  addMenuItem(windowsMenu, MI_OpenTimelineView);
  windowsMenu->addSeparator();
  QMenu *otherWindowsMenu = windowsMenu->addMenu(tr("Other Windows"));
  UiTranslations::bind(otherWindowsMenu, "title", "StackedMenuBar",
                       QStringLiteral("Other Windows"));
  {
    addMenuItem(otherWindowsMenu, MI_OpenBatchServers);
    addMenuItem(otherWindowsMenu, MI_OpenTasks);
    addMenuItem(otherWindowsMenu, MI_OpenColorModel);
    addMenuItem(otherWindowsMenu, MI_OpenFileViewer);
    addMenuItem(otherWindowsMenu, MI_OpenFunctionEditor);
    addMenuItem(otherWindowsMenu, MI_OpenFilmStrip);
    addMenuItem(otherWindowsMenu, MI_OpenPalette);
    addMenuItem(otherWindowsMenu, MI_OpenFileBrowser2);
    addMenuItem(otherWindowsMenu, MI_OpenSchematic);
    addMenuItem(otherWindowsMenu, MI_OpenStudioPalette);
    addMenuItem(otherWindowsMenu, MI_OpenToolbar);
    addMenuItem(otherWindowsMenu, MI_OpenToolOptionBar);
    addMenuItem(otherWindowsMenu, MI_OpenHistoryPanel);
    addMenuItem(otherWindowsMenu, MI_OpenPrimitiveLibrary);
    addMenuItem(otherWindowsMenu, MI_OpenBrushPresetPanel);
    addMenuItem(otherWindowsMenu, MI_OpenToolPropertiesPanel);
    addMenuItem(otherWindowsMenu, MI_OpenTMessage);
  }

  //----Customize Menu
  QMenu *customizeMenu = addMenu(tr("Customize"), cleanupMenuBar);
  UiTranslations::bind(customizeMenu, "title", "StackedMenuBar",
                       QStringLiteral("Customize"));
  addMenuItem(customizeMenu, MI_Preferences);
  addMenuItem(customizeMenu, MI_ShortcutPopup);
  addMenuItem(customizeMenu, MI_SceneSettings);
  customizeMenu->addSeparator();
  QMenu *viewPartsMenu = customizeMenu->addMenu(tr("View"));
  UiTranslations::bind(viewPartsMenu, "title", "StackedMenuBar",
                       QStringLiteral("View"));
  {
    addMenuItem(viewPartsMenu, MI_ViewCamera);
    addMenuItem(viewPartsMenu, MI_ViewTable);
    addMenuItem(viewPartsMenu, MI_FieldGuide);
    addMenuItem(viewPartsMenu, MI_PegbarGuide);
    addMenuItem(viewPartsMenu, MI_MotionArcs);
    addMenuItem(viewPartsMenu, MI_SafeArea);
    viewPartsMenu->addMenu(AspectGuides::createMenu(viewPartsMenu));
    addMenuItem(viewPartsMenu, MI_ViewBBox);
    addMenuItem(viewPartsMenu, MI_ViewColorcard);
  }
  customizeMenu->addSeparator();
  addMenuItem(customizeMenu, MI_DockingCheck);
  customizeMenu->addSeparator();
  addMenuItem(customizeMenu, "MI_RunScript");
  addMenuItem(customizeMenu, "MI_OpenScriptConsole");
#ifndef NDEBUG
  addMenuItem(customizeMenu, "MI_ReloadStyle");
#endif

  //----Help Menu
  QMenu *helpMenu = addMenu(tr("Help"), cleanupMenuBar);
  UiTranslations::bind(helpMenu, "title", "StackedMenuBar",
                       QStringLiteral("Help"));
  addMenuItem(helpMenu, MI_About);
#ifdef ENABLE_CRASH_REPORTER_TEST
  addMenuItem(helpMenu, MI_TestCrashReporter);
#endif
  ensureHelpActions(helpMenu);

  installQuickThemeMenu(cleanupMenuBar);
  return cleanupMenuBar;
}

//---------------------------------------------------------------------------------

QMenuBar *StackedMenuBar::createPltEditMenuBar() {
  QMenuBar *pltEditMenuBar = new QMenuBar(this);

  //---Files Menu
  QMenu *filesMenu = addMenu(tr("Files"), pltEditMenuBar);
  UiTranslations::bind(filesMenu, "title", "StackedMenuBar",
                       QStringLiteral("Files"));
  addMenuItem(filesMenu, MI_LoadLevel);
  addMenuItem(filesMenu, MI_LoadFolder);
  addMenuItem(filesMenu, MI_SaveLevel);
  addMenuItem(filesMenu, MI_SaveLevelAs);
  addMenuItem(filesMenu, MI_ExportLevel);
  addMenuItem(filesMenu, MI_ExportToSVG);
  addMenuItem(filesMenu, MI_OpenRecentLevel);
  addMenuItem(filesMenu, MI_LevelSettings);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_NewLevel);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_OverwritePalette);
  addMenuItem(filesMenu, MI_SavePaletteAs);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_LoadScene);
  addMenuItem(filesMenu, MI_ReloadScene);
  addExrPassExport(filesMenu);
  addMenuItem(filesMenu, MI_SaveAll);
  addMenuItem(filesMenu, MI_RecoveryStatus);
  addMenuItem(filesMenu, MI_OpenRecentScene);
  addMenuItem(filesMenu, MI_SaveScene);
  addMenuItem(filesMenu, MI_SaveSceneAs);
  addMenuItem(filesMenu, MI_RevertScene);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_ConvertFileWithInput);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_NewScene);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_Quit);

  //---Tools Menu
  QMenu *toolsMenu = addMenu(tr("Tools"), pltEditMenuBar);
  UiTranslations::bind(toolsMenu, "title", "StackedMenuBar",
                       QStringLiteral("Tools"));
  addMenuItem(toolsMenu, T_StylePicker);
  addMenuItem(toolsMenu, T_RGBPicker);
  addMenuItem(toolsMenu, T_Tape);
  toolsMenu->addSeparator();
  addMenuItem(toolsMenu, T_Fill);
  addMenuItem(toolsMenu, T_Brush);
  addMenuItem(toolsMenu, T_PaintBrush);
  addMenuItem(toolsMenu, T_Geometric);
  addMenuItem(toolsMenu, T_Type);
  toolsMenu->addSeparator();
  addMenuItem(toolsMenu, T_Eraser);
  addMenuItem(toolsMenu, T_HideLine);
  QMenu *moreToolsMenu = toolsMenu->addMenu(tr("More Tools"));
  UiTranslations::bind(moreToolsMenu, "title", "StackedMenuBar",
                       QStringLiteral("More Tools"));
  {
    addMenuItem(moreToolsMenu, T_Edit);
    addMenuItem(moreToolsMenu, T_Selection);
    moreToolsMenu->addSeparator();
    addMenuItem(moreToolsMenu, T_ControlPointEditor);
    addMenuItem(moreToolsMenu, T_Pinch);
    addMenuItem(moreToolsMenu, T_Pump);
    addMenuItem(moreToolsMenu, T_Magnet);
    addMenuItem(moreToolsMenu, T_Bender);
    addMenuItem(moreToolsMenu, T_Iron);
    addMenuItem(moreToolsMenu, T_Cutter);
    addMenuItem(moreToolsMenu, T_LassoCutter);
    addMenuItem(moreToolsMenu, T_GradientTransform);
    addMenuItem(moreToolsMenu, MI_MakeUniqueStyle);
    moreToolsMenu->addSeparator();
    addMenuItem(moreToolsMenu, T_Skeleton);
    addMenuItem(moreToolsMenu, T_Tracker);
    addMenuItem(moreToolsMenu, T_Hook);
    addMenuItem(moreToolsMenu, T_Plastic);
    addMenuItem(moreToolsMenu, T_AMBones);
    moreToolsMenu->addSeparator();
    addMenuItem(moreToolsMenu, T_Zoom);
    addMenuItem(moreToolsMenu, T_Rotate);
    addMenuItem(moreToolsMenu, T_Hand);
  }

  //---Edit Menu
  QMenu *editMenu = addMenu(tr("Edit"), pltEditMenuBar);
  UiTranslations::bind(editMenu, "title", "StackedMenuBar",
                       QStringLiteral("Edit"));
  addMenuItem(editMenu, MI_Undo);
  addMenuItem(editMenu, MI_Redo);
  addMenuItem(editMenu, MI_Repeat);
  editMenu->addSeparator();
  addMenuItem(editMenu, MI_NextFrame);
  addMenuItem(editMenu, MI_PrevFrame);
  addMenuItem(editMenu, MI_FirstFrame);
  addMenuItem(editMenu, MI_LastFrame);
  addMenuItem(editMenu, MI_TestAnimation);
  editMenu->addSeparator();
  addMenuItem(editMenu, MI_Copy);
  addMenuItem(editMenu, MI_Cut);
  addMenuItem(editMenu, MI_Paste);
  addMenuItem(editMenu, MI_PasteAbove);
  addMenuItem(editMenu, MI_PasteInto);
  editMenu->addSeparator();
  addMenuItem(editMenu, MI_Clear);
  addMenuItem(editMenu, MI_ClearViewerContent);
  addMenuItem(editMenu, MI_Insert);
  addMenuItem(editMenu, MI_InsertAbove);
  addMenuItem(editMenu, MI_SelectAll);
  addMenuItem(editMenu, MI_InvertSelection);

  //---Checks Menu
  QMenu *checksMenu = addMenu(tr("Checks"), pltEditMenuBar);
  UiTranslations::bind(checksMenu, "title", "StackedMenuBar",
                       QStringLiteral("Checks"));
  addMenuItem(checksMenu, MI_TCheck);
  addMenuItem(checksMenu, MI_BCheck);
  addMenuItem(checksMenu, MI_ICheck);
  addMenuItem(checksMenu, MI_Ink1Check);
  addMenuItem(checksMenu, MI_PCheck);

  //---Render Menu
  QMenu *renderMenu = addMenu(tr("Render"), pltEditMenuBar);
  UiTranslations::bind(renderMenu, "title", "StackedMenuBar",
                       QStringLiteral("Render"));
  addMenuItem(renderMenu, MI_PreviewSettings);
  addMenuItem(renderMenu, MI_Preview);
  addMenuItem(renderMenu, MI_LiveRender);
  addMenuItem(renderMenu, MI_SavePreviewedFrames);
  renderMenu->addSeparator();
  addMenuItem(renderMenu, MI_OutputSettings);
  addMenuItem(renderMenu, MI_CheckScene);
  addMenuItem(renderMenu, MI_Render);
  addMenuItem(renderMenu, MI_RenderInTasks);

  //---Windows Menu
  QMenu *windowsMenu = addMenu(tr("Windows"), pltEditMenuBar);
  UiTranslations::bind(windowsMenu, "title", "StackedMenuBar",
                       QStringLiteral("Windows"));
  addMenuItem(windowsMenu, MI_OpenFileBrowser);
  addExrInspector(windowsMenu);
  addMenuItem(windowsMenu, MI_OpenPreproductionBoard);
  addMenuItem(windowsMenu, MI_OpenFileViewer);
  addMenuItem(windowsMenu, MI_OpenFilmStrip);
  addMenuItem(windowsMenu, MI_OpenPalette);
  addMenuItem(windowsMenu, MI_OpenStudioPalette);
  addMenuItem(windowsMenu, MI_OpenStyleControl);
  addMenuItem(windowsMenu, MI_OpenLevelView);
  addMenuItem(windowsMenu, MI_OpenComboViewer);
  addMenuItem(windowsMenu, MI_OpenXshView);
  addMenuItem(windowsMenu, MI_OpenTimelineView);
  windowsMenu->addSeparator();
  QMenu *otherWindowsMenu = windowsMenu->addMenu(tr("Other Windows"));
  UiTranslations::bind(otherWindowsMenu, "title", "StackedMenuBar",
                       QStringLiteral("Other Windows"));
  {
    addMenuItem(otherWindowsMenu, MI_OpenBatchServers);
    addMenuItem(otherWindowsMenu, MI_OpenColorModel);
    addMenuItem(otherWindowsMenu, MI_OpenFunctionEditor);
    addMenuItem(otherWindowsMenu, MI_OpenFileBrowser2);
    addMenuItem(otherWindowsMenu, MI_OpenSchematic);
    addMenuItem(otherWindowsMenu, MI_OpenTasks);
    addMenuItem(otherWindowsMenu, MI_OpenToolbar);
    addMenuItem(otherWindowsMenu, MI_OpenToolOptionBar);
    addMenuItem(otherWindowsMenu, MI_OpenHistoryPanel);
    addMenuItem(otherWindowsMenu, MI_OpenPrimitiveLibrary);
    addMenuItem(otherWindowsMenu, MI_OpenBrushPresetPanel);
    addMenuItem(otherWindowsMenu, MI_OpenToolPropertiesPanel);
    addMenuItem(otherWindowsMenu, MI_OpenTMessage);
  }

  //---Customize Menu
  QMenu *customizeMenu = addMenu(tr("Customize"), pltEditMenuBar);
  UiTranslations::bind(customizeMenu, "title", "StackedMenuBar",
                       QStringLiteral("Customize"));
  addMenuItem(customizeMenu, MI_Preferences);
  addMenuItem(customizeMenu, MI_ShortcutPopup);
  addMenuItem(customizeMenu, MI_SceneSettings);
  customizeMenu->addSeparator();
  QMenu *viewPartsMenu = customizeMenu->addMenu(tr("View"));
  UiTranslations::bind(viewPartsMenu, "title", "StackedMenuBar",
                       QStringLiteral("View"));
  {
    addMenuItem(viewPartsMenu, MI_ViewCamera);
    addMenuItem(viewPartsMenu, MI_ViewTable);
    addMenuItem(viewPartsMenu, MI_FieldGuide);
    addMenuItem(viewPartsMenu, MI_PegbarGuide);
    addMenuItem(viewPartsMenu, MI_MotionArcs);
    addMenuItem(viewPartsMenu, MI_SafeArea);
    viewPartsMenu->addMenu(AspectGuides::createMenu(viewPartsMenu));
    addMenuItem(viewPartsMenu, MI_ViewColorcard);
  }
  customizeMenu->addSeparator();
  addMenuItem(customizeMenu, MI_DockingCheck);
  customizeMenu->addSeparator();
  addMenuItem(customizeMenu, "MI_RunScript");
  addMenuItem(customizeMenu, "MI_OpenScriptConsole");
#ifndef NDEBUG
  addMenuItem(customizeMenu, "MI_ReloadStyle");
#endif

  //---Help Menu
  QMenu *helpMenu = addMenu(tr("Help"), pltEditMenuBar);
  UiTranslations::bind(helpMenu, "title", "StackedMenuBar",
                       QStringLiteral("Help"));
  addMenuItem(helpMenu, MI_About);
#ifdef ENABLE_CRASH_REPORTER_TEST
  addMenuItem(helpMenu, MI_TestCrashReporter);
#endif
  ensureHelpActions(helpMenu);

  installQuickThemeMenu(pltEditMenuBar);
  return pltEditMenuBar;
}

//---------------------------------------------------------------------------------

QMenuBar *StackedMenuBar::createInknPaintMenuBar() {
  QMenuBar *inknPaintMenuBar = new QMenuBar(this);

  //---Files Menu
  QMenu *filesMenu = addMenu(tr("Files"), inknPaintMenuBar);
  UiTranslations::bind(filesMenu, "title", "StackedMenuBar",
                       QStringLiteral("Files"));
  addMenuItem(filesMenu, MI_LoadLevel);
  addMenuItem(filesMenu, MI_LoadFolder);
  addMenuItem(filesMenu, MI_SaveLevel);
  addMenuItem(filesMenu, MI_SaveLevelAs);
  addMenuItem(filesMenu, MI_OpenRecentLevel);
  addMenuItem(filesMenu, MI_ExportLevel);
  addMenuItem(filesMenu, MI_ExportToSVG);
  addMenuItem(filesMenu, MI_LevelSettings);
  addMenuItem(filesMenu, MI_CanvasSize);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_NewLevel);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_OverwritePalette);
  addMenuItem(filesMenu, MI_SavePaletteAs);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_LoadColorModel);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_ApplyMatchLines);
  addMenuItem(filesMenu, MI_DeleteMatchLines);
  addMenuItem(filesMenu, MI_DeleteInk);
  addMenuItem(filesMenu, MI_MergeCmapped);
  addMenuItem(filesMenu, MI_MergeColumns);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_LoadScene);
  addMenuItem(filesMenu, MI_ReloadScene);
  addExrPassExport(filesMenu);
  addMenuItem(filesMenu, MI_SaveAll);
  addMenuItem(filesMenu, MI_RecoveryStatus);
  addMenuItem(filesMenu, MI_OpenRecentScene);
  addMenuItem(filesMenu, MI_SaveScene);
  addMenuItem(filesMenu, MI_SaveSceneAs);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_NewScene);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_Quit);

  //---Tools Menu
  QMenu *toolsMenu = addMenu(tr("Tools"), inknPaintMenuBar);
  UiTranslations::bind(toolsMenu, "title", "StackedMenuBar",
                       QStringLiteral("Tools"));
  addMenuItem(toolsMenu, T_StylePicker);
  addMenuItem(toolsMenu, T_RGBPicker);
  addMenuItem(toolsMenu, T_Tape);
  toolsMenu->addSeparator();
  addMenuItem(toolsMenu, T_Fill);
  addMenuItem(toolsMenu, T_Brush);
  addMenuItem(toolsMenu, T_PaintBrush);
  addMenuItem(toolsMenu, T_Geometric);
  addMenuItem(toolsMenu, T_Type);
  toolsMenu->addSeparator();
  addMenuItem(toolsMenu, T_Eraser);
  addMenuItem(toolsMenu, T_HideLine);
  toolsMenu->addSeparator();
  QMenu *moreToolsMenu = toolsMenu->addMenu(tr("More Tools"));
  UiTranslations::bind(moreToolsMenu, "title", "StackedMenuBar",
                       QStringLiteral("More Tools"));
  {
    addMenuItem(moreToolsMenu, T_Edit);
    addMenuItem(moreToolsMenu, T_Selection);
    moreToolsMenu->addSeparator();
    addMenuItem(moreToolsMenu, T_ControlPointEditor);
    addMenuItem(moreToolsMenu, T_Pinch);
    addMenuItem(moreToolsMenu, T_Pump);
    addMenuItem(moreToolsMenu, T_Magnet);
    addMenuItem(moreToolsMenu, T_Bender);
    addMenuItem(moreToolsMenu, T_Iron);
    addMenuItem(moreToolsMenu, T_Cutter);
    addMenuItem(moreToolsMenu, T_LassoCutter);
    addMenuItem(moreToolsMenu, T_GradientTransform);
    addMenuItem(moreToolsMenu, MI_MakeUniqueStyle);
    moreToolsMenu->addSeparator();
    addMenuItem(moreToolsMenu, T_Skeleton);
    addMenuItem(moreToolsMenu, T_Tracker);
    addMenuItem(moreToolsMenu, T_Hook);
    addMenuItem(moreToolsMenu, T_Plastic);
    addMenuItem(moreToolsMenu, T_AMBones);
    moreToolsMenu->addSeparator();
    addMenuItem(moreToolsMenu, T_Zoom);
    addMenuItem(moreToolsMenu, T_Rotate);
    addMenuItem(moreToolsMenu, T_Hand);
  }

  //---Draw Menu
  QMenu *drawMenu = addMenu(tr("Draw"), inknPaintMenuBar);
  UiTranslations::bind(drawMenu, "title", "StackedMenuBar",
                       QStringLiteral("Draw"));
  addMenuItem(drawMenu, MI_ShiftTrace);
  addMenuItem(drawMenu, MI_EditShift);
  addMenuItem(drawMenu, MI_NoShift);
  addMenuItem(drawMenu, MI_ResetShift);
  drawMenu->addSeparator();
  addMenuItem(drawMenu, MI_RasterizePli);

  //---Edit Menu
  QMenu *editMenu = addMenu(tr("Edit"), inknPaintMenuBar);
  UiTranslations::bind(editMenu, "title", "StackedMenuBar",
                       QStringLiteral("Edit"));
  addMenuItem(editMenu, MI_Undo);
  addMenuItem(editMenu, MI_Redo);
  addMenuItem(editMenu, MI_Repeat);
  editMenu->addSeparator();
  addMenuItem(editMenu, MI_NextFrame);
  addMenuItem(editMenu, MI_PrevFrame);
  addMenuItem(editMenu, MI_FirstFrame);
  addMenuItem(editMenu, MI_LastFrame);
  addMenuItem(editMenu, MI_TestAnimation);
  editMenu->addSeparator();
  addMenuItem(editMenu, MI_Copy);
  addMenuItem(editMenu, MI_Cut);
  addMenuItem(editMenu, MI_Paste);
  addMenuItem(editMenu, MI_PasteAbove);
  addMenuItem(editMenu, MI_PasteInto);
  editMenu->addSeparator();
  addMenuItem(editMenu, MI_Clear);
  addMenuItem(editMenu, MI_ClearViewerContent);
  addMenuItem(editMenu, MI_Insert);
  addMenuItem(editMenu, MI_InsertAbove);
  addMenuItem(editMenu, MI_SelectAll);
  addMenuItem(editMenu, MI_InvertSelection);

  //---Checks Menu
  QMenu *checksMenu = addMenu(tr("Checks"), inknPaintMenuBar);
  UiTranslations::bind(checksMenu, "title", "StackedMenuBar",
                       QStringLiteral("Checks"));
  addMenuItem(checksMenu, MI_TCheck);
  addMenuItem(checksMenu, MI_BCheck);
  addMenuItem(checksMenu, MI_ICheck);
  addMenuItem(checksMenu, MI_Ink1Check);
  addMenuItem(checksMenu, MI_PCheck);
  addMenuItem(checksMenu, MI_GCheck);
  addMenuItem(checksMenu, MI_ACheck);
  addMenuItem(checksMenu, MI_IOnly);

  //---Windows Menu
  QMenu *windowsMenu = addMenu(tr("Windows"), inknPaintMenuBar);
  UiTranslations::bind(windowsMenu, "title", "StackedMenuBar",
                       QStringLiteral("Windows"));
  addMenuItem(windowsMenu, MI_OpenStyleControl);
  addMenuItem(windowsMenu, MI_OpenPltGizmo);
  addMenuItem(windowsMenu, MI_OpenPalette);
  addMenuItem(windowsMenu, MI_OpenStudioPalette);
  addMenuItem(windowsMenu, MI_OpenComboViewer);
  addMenuItem(windowsMenu, MI_OpenXshView);
  addMenuItem(windowsMenu, MI_OpenTimelineView);
  addMenuItem(windowsMenu, MI_OpenColorModel);
  addMenuItem(windowsMenu, MI_OpenFileBrowser);
  addExrInspector(windowsMenu);
  addMenuItem(windowsMenu, MI_OpenPreproductionBoard);
  addMenuItem(windowsMenu, MI_OpenFilmStrip);
  addMenuItem(windowsMenu, MI_OpenToolbar);
  addMenuItem(windowsMenu, MI_OpenToolOptionBar);
  windowsMenu->addSeparator();
  QMenu *otherWindowsMenu = windowsMenu->addMenu(tr("Other Windows"));
  UiTranslations::bind(otherWindowsMenu, "title", "StackedMenuBar",
                       QStringLiteral("Other Windows"));
  {
    addMenuItem(otherWindowsMenu, MI_OpenBatchServers);
    addMenuItem(otherWindowsMenu, MI_OpenFileViewer);
    addMenuItem(otherWindowsMenu, MI_OpenFunctionEditor);
    addMenuItem(otherWindowsMenu, MI_OpenFileBrowser2);
    addMenuItem(otherWindowsMenu, MI_OpenSchematic);
    addMenuItem(otherWindowsMenu, MI_OpenTasks);
    addMenuItem(otherWindowsMenu, MI_OpenHistoryPanel);
    addMenuItem(otherWindowsMenu, MI_OpenPrimitiveLibrary);
    addMenuItem(otherWindowsMenu, MI_OpenBrushPresetPanel);
    addMenuItem(otherWindowsMenu, MI_OpenToolPropertiesPanel);
    addMenuItem(otherWindowsMenu, MI_OpenTMessage);
  }

  //---Customize Menu
  QMenu *customizeMenu = addMenu(tr("Customize"), inknPaintMenuBar);
  UiTranslations::bind(customizeMenu, "title", "StackedMenuBar",
                       QStringLiteral("Customize"));
  addMenuItem(customizeMenu, MI_Preferences);
  addMenuItem(customizeMenu, MI_ShortcutPopup);
  addMenuItem(customizeMenu, MI_SceneSettings);
  customizeMenu->addSeparator();
  QMenu *viewPartsMenu = customizeMenu->addMenu(tr("View"));
  UiTranslations::bind(viewPartsMenu, "title", "StackedMenuBar",
                       QStringLiteral("View"));
  {
    addMenuItem(viewPartsMenu, MI_ViewCamera);
    addMenuItem(viewPartsMenu, MI_ViewTable);
    addMenuItem(viewPartsMenu, MI_FieldGuide);
    addMenuItem(viewPartsMenu, MI_PegbarGuide);
    addMenuItem(viewPartsMenu, MI_MotionArcs);
    addMenuItem(viewPartsMenu, MI_SafeArea);
    viewPartsMenu->addMenu(AspectGuides::createMenu(viewPartsMenu));
    addMenuItem(viewPartsMenu, MI_ViewColorcard);
  }
  customizeMenu->addSeparator();
  addMenuItem(customizeMenu, MI_DockingCheck);
  customizeMenu->addSeparator();
  addMenuItem(customizeMenu, "MI_RunScript");
  addMenuItem(customizeMenu, "MI_OpenScriptConsole");
#ifndef NDEBUG
  addMenuItem(customizeMenu, "MI_ReloadStyle");
#endif

  //---Help Menu
  QMenu *helpMenu = addMenu(tr("Help"), inknPaintMenuBar);
  UiTranslations::bind(helpMenu, "title", "StackedMenuBar",
                       QStringLiteral("Help"));
  addMenuItem(helpMenu, MI_About);
#ifdef ENABLE_CRASH_REPORTER_TEST
  addMenuItem(helpMenu, MI_TestCrashReporter);
#endif
  ensureHelpActions(helpMenu);

  installQuickThemeMenu(inknPaintMenuBar);
  return inknPaintMenuBar;
}

//---------------------------------------------------------------------------------

QMenuBar *StackedMenuBar::createXsheetMenuBar() {
  QMenuBar *xsheetMenuBar = new QMenuBar(this);
  //----Xsheet Menu
  QMenu *xsheetMenu = addMenu(tr("Xsheet"), xsheetMenuBar);
  UiTranslations::bind(xsheetMenu, "title", "StackedMenuBar",
                       QStringLiteral("Xsheet"));
  addMenuItem(xsheetMenu, MI_LoadScene);
  addMenuItem(xsheetMenu, MI_SaveAll);
  addMenuItem(xsheetMenu, MI_RecoveryStatus);
  addMenuItem(xsheetMenu, MI_OpenRecentScene);
  addMenuItem(xsheetMenu, MI_SaveScene);
  addMenuItem(xsheetMenu, MI_SaveSceneAs);
  addMenuItem(xsheetMenu, MI_RevertScene);
  xsheetMenu->addSeparator();
  addMenuItem(xsheetMenu, MI_NewScene);
  xsheetMenu->addSeparator();
  addMenuItem(xsheetMenu, MI_PrintXsheet);
  addMenuItem(xsheetMenu, MI_Export);
  xsheetMenu->addSeparator();
  addMenuItem(xsheetMenu, MI_Quit);

  //----Subxsheet Menu
  QMenu *subxsheetMenu = addMenu(tr("Subxsheet"), xsheetMenuBar);
  UiTranslations::bind(subxsheetMenu, "title", "StackedMenuBar",
                       QStringLiteral("Subxsheet"));
  addMenuItem(subxsheetMenu, MI_OpenChild);
  addMenuItem(subxsheetMenu, MI_CloseChild);
  addMenuItem(subxsheetMenu, MI_Collapse);
  addMenuItem(subxsheetMenu, MI_ToggleEditInPlace);
  addMenuItem(subxsheetMenu, MI_Resequence);
  addMenuItem(subxsheetMenu, MI_SaveSubxsheetAs);
  addMenuItem(subxsheetMenu, MI_SaveAsTemplate);
  addMenuItem(subxsheetMenu, MI_LoadSubSceneFile);
  addMenuItem(subxsheetMenu, MI_CloneChild);
  addMenuItem(subxsheetMenu, MI_ConvertToSymbol);
  addMenuItem(subxsheetMenu, MI_SaveSymbolToLibrary);
  addMenuItem(subxsheetMenu, MI_ExplodeChild);

  //----Levels Menu
  QMenu *levelsMenu = addMenu(tr("Levels"), xsheetMenuBar);
  UiTranslations::bind(levelsMenu, "title", "StackedMenuBar",
                       QStringLiteral("Levels"));
  addMenuItem(levelsMenu, MI_LoadLevel);
  addMenuItem(levelsMenu, MI_LoadFolder);
  addMenuItem(levelsMenu, MI_SaveLevel);
  addMenuItem(levelsMenu, MI_SaveLevelAs);
  addMenuItem(levelsMenu, MI_ExportLevel);
  addMenuItem(levelsMenu, MI_ExportToSVG);
  addMenuItem(levelsMenu, MI_OpenRecentLevel);
  addMenuItem(levelsMenu, MI_LevelSettings);
  addMenuItem(levelsMenu, MI_CanvasSize);
  levelsMenu->addSeparator();
  addMenuItem(levelsMenu, MI_NewLevel);
  levelsMenu->addSeparator();
  addMenuItem(levelsMenu, MI_ViewFile);
  addMenuItem(levelsMenu, MI_FileInfo);
  levelsMenu->addSeparator();
  addMenuItem(levelsMenu, MI_CloneLevel);
  addMenuItem(levelsMenu, MI_ReplaceLevel);
  levelsMenu->addSeparator();
  addMenuItem(levelsMenu, MI_AddFrames);
  addMenuItem(levelsMenu, MI_Renumber);
  addMenuItem(levelsMenu, MI_RevertToCleanedUp);
  addMenuItem(levelsMenu, MI_ConvertToVectors);
  addMenuItem(levelsMenu, MI_ConvertToToonzRaster);
  addMenuItem(levelsMenu, MI_ConvertFileWithInput);
  addMenuItem(levelsMenu, MI_Tracking);
  addMenuItem(levelsMenu, MI_ExposeResource);
  addMenuItem(levelsMenu, MI_EditLevel);
  addMenuItem(levelsMenu, MI_RemoveUnused);

  //----Cells Menu
  QMenu *cellsMenu = addMenu(tr("Cells"), xsheetMenuBar);
  UiTranslations::bind(cellsMenu, "title", "StackedMenuBar",
                       QStringLiteral("Cells"));
  addMenuItem(cellsMenu, MI_Dup);
  addMenuItem(cellsMenu, MI_Reverse);
  addMenuItem(cellsMenu, MI_Rollup);
  addMenuItem(cellsMenu, MI_Rolldown);
  addMenuItem(cellsMenu, MI_Swing);
  addMenuItem(cellsMenu, MI_Random);
  addMenuItem(cellsMenu, MI_TimeStretch);
  cellsMenu->addSeparator();
  QMenu *reframeSubMenu = cellsMenu->addMenu(tr("Reframe"));
  UiTranslations::bind(reframeSubMenu, "title", "StackedMenuBar",
                       QStringLiteral("Reframe"));
  {
    addMenuItem(reframeSubMenu, MI_Reframe1);
    addMenuItem(reframeSubMenu, MI_Reframe2);
    addMenuItem(reframeSubMenu, MI_Reframe3);
    addMenuItem(reframeSubMenu, MI_Reframe4);
  }
  QMenu *stepMenu = cellsMenu->addMenu(tr("Step"));
  UiTranslations::bind(stepMenu, "title", "StackedMenuBar",
                       QStringLiteral("Step"));
  {
    addMenuItem(stepMenu, MI_Step2);
    addMenuItem(stepMenu, MI_Step3);
    addMenuItem(stepMenu, MI_Step4);
  }
  QMenu *eachMenu = cellsMenu->addMenu(tr("Each"));
  UiTranslations::bind(eachMenu, "title", "StackedMenuBar",
                       QStringLiteral("Each"));
  {
    addMenuItem(eachMenu, MI_Each2);
    addMenuItem(eachMenu, MI_Each3);
    addMenuItem(eachMenu, MI_Each4);
  }
  cellsMenu->addSeparator();
  QMenu *rigBreakdownMenu = cellsMenu->addMenu(tr("Rig Breakdown"));
  UiTranslations::bind(rigBreakdownMenu, "title", "StackedMenuBar",
                       QStringLiteral("Rig Breakdown"));
  {
    for (int i = 0; i < cRigBreakdownPresetCount; i++)
      addMenuItem(rigBreakdownMenu, cRigBreakdownPresets[i].id);
    rigBreakdownMenu->addSeparator();
    addMenuItem(rigBreakdownMenu, MI_RigBreakdownCustom);
  }
  QMenu *rigEaseMenu = cellsMenu->addMenu(tr("Rig Ease"));
  UiTranslations::bind(rigEaseMenu, "title", "StackedMenuBar",
                       QStringLiteral("Rig Ease"));
  {
    for (int i = 0; i < cRigEasePresetCount; i++)
      addMenuItem(rigEaseMenu, cRigEasePresets[i].id);
    rigEaseMenu->addSeparator();
    addMenuItem(rigEaseMenu, MI_RigEaseCustom);
  }
  addMenuItem(cellsMenu, MI_RigIncludeChildren);
  addMenuItem(cellsMenu, MI_RigMapping);
  QMenu *shapeTweenMenu = cellsMenu->addMenu(tr("Shape Tween"));
  UiTranslations::bind(shapeTweenMenu, "title", "StackedMenuBar",
                       QStringLiteral("Shape Tween"));
  {
    addMenuItem(shapeTweenMenu, MI_CreateShapeTween);
    addMenuItem(shapeTweenMenu, MI_RemoveShapeTween);
    shapeTweenMenu->addSeparator();
    addMenuItem(shapeTweenMenu, MI_SetInbetweenFrame);
    addMenuItem(shapeTweenMenu, MI_SetHoldFrame);
    shapeTweenMenu->addSeparator();
    addMenuItem(shapeTweenMenu, MI_ShapeTweenSettings);
    addMenuItem(shapeTweenMenu, MI_ConvertInbetweenToDrawing);
    addMenuItem(shapeTweenMenu, MI_PasteAsDrawings);
  }

  //----Edit Menu
  QMenu *editMenu = addMenu(tr("Edit"), xsheetMenuBar);
  UiTranslations::bind(editMenu, "title", "StackedMenuBar",
                       QStringLiteral("Edit"));
  addMenuItem(editMenu, MI_Undo);
  addMenuItem(editMenu, MI_Redo);
  addMenuItem(editMenu, MI_Repeat);
  editMenu->addSeparator();
  addMenuItem(editMenu, MI_Copy);
  addMenuItem(editMenu, MI_Cut);
  addMenuItem(editMenu, MI_Paste);
  addMenuItem(editMenu, MI_PasteAbove);
  addMenuItem(editMenu, MI_PasteInto);
  editMenu->addSeparator();
  addMenuItem(editMenu, MI_Clear);
  addMenuItem(editMenu, MI_ClearViewerContent);
  addMenuItem(editMenu, MI_Insert);
  addMenuItem(editMenu, MI_InsertAbove);
  addMenuItem(editMenu, MI_SelectAll);
  addMenuItem(editMenu, MI_InvertSelection);
  editMenu->addSeparator();
  addMenuItem(editMenu, MI_InsertSceneFrame);
  addMenuItem(editMenu, MI_RemoveSceneFrame);
  addMenuItem(editMenu, MI_InsertGlobalKeyframe);
  addMenuItem(editMenu, MI_RemoveGlobalKeyframe);

  //---Render Menu
  QMenu *renderMenu = addMenu(tr("Render"), xsheetMenuBar);
  UiTranslations::bind(renderMenu, "title", "StackedMenuBar",
                       QStringLiteral("Render"));
  addMenuItem(renderMenu, MI_PreviewSettings);
  addMenuItem(renderMenu, MI_Preview);
  addMenuItem(renderMenu, MI_LiveRender);
  addMenuItem(renderMenu, MI_SavePreviewedFrames);
  renderMenu->addSeparator();
  addMenuItem(renderMenu, MI_OutputSettings);
  addMenuItem(renderMenu, MI_CheckScene);
  addMenuItem(renderMenu, MI_Render);
  addMenuItem(renderMenu, MI_RenderInTasks);
  renderMenu->addSeparator();
  addMenuItem(renderMenu, MI_Link);

  //----Windows Menu
  QMenu *windowsMenu = addMenu(tr("Windows"), xsheetMenuBar);
  UiTranslations::bind(windowsMenu, "title", "StackedMenuBar",
                       QStringLiteral("Windows"));
  addMenuItem(windowsMenu, MI_OpenSchematic);
  addMenuItem(windowsMenu, MI_OpenComboViewer);
  addMenuItem(windowsMenu, MI_OpenFileBrowser);
  addExrInspector(windowsMenu);
  addMenuItem(windowsMenu, MI_OpenPreproductionBoard);
  addMenuItem(windowsMenu, MI_OpenFunctionEditor);
  addMenuItem(windowsMenu, MI_OpenFileViewer);
  addMenuItem(windowsMenu, MI_OpenFilmStrip);
  addMenuItem(windowsMenu, MI_OpenLevelView);
  addMenuItem(windowsMenu, MI_OpenXshView);
  addMenuItem(windowsMenu, MI_OpenTimelineView);
  windowsMenu->addSeparator();
  QMenu *otherWindowsMenu = windowsMenu->addMenu(tr("Other Windows"));
  UiTranslations::bind(otherWindowsMenu, "title", "StackedMenuBar",
                       QStringLiteral("Other Windows"));
  {
    addMenuItem(otherWindowsMenu, MI_OpenBatchServers);
    addMenuItem(otherWindowsMenu, MI_OpenColorModel);
    addMenuItem(otherWindowsMenu, MI_OpenPalette);
    addMenuItem(otherWindowsMenu, MI_OpenFileBrowser2);
    addMenuItem(otherWindowsMenu, MI_OpenStudioPalette);
    addMenuItem(otherWindowsMenu, MI_OpenStyleControl);
    addMenuItem(otherWindowsMenu, MI_OpenTasks);
    addMenuItem(otherWindowsMenu, MI_OpenToolbar);
    addMenuItem(otherWindowsMenu, MI_OpenToolOptionBar);
    addMenuItem(otherWindowsMenu, MI_OpenHistoryPanel);
    addMenuItem(otherWindowsMenu, MI_OpenPrimitiveLibrary);
    addMenuItem(otherWindowsMenu, MI_OpenBrushPresetPanel);
    addMenuItem(otherWindowsMenu, MI_OpenToolPropertiesPanel);
    addMenuItem(otherWindowsMenu, MI_OpenTMessage);
  }

  //---Customize Menu
  QMenu *customizeMenu = addMenu(tr("Customize"), xsheetMenuBar);
  UiTranslations::bind(customizeMenu, "title", "StackedMenuBar",
                       QStringLiteral("Customize"));
  addMenuItem(customizeMenu, MI_Preferences);
  addMenuItem(customizeMenu, MI_ShortcutPopup);
  addMenuItem(customizeMenu, MI_SceneSettings);
  customizeMenu->addSeparator();
  QMenu *viewPartsMenu = customizeMenu->addMenu(tr("View"));
  UiTranslations::bind(viewPartsMenu, "title", "StackedMenuBar",
                       QStringLiteral("View"));
  {
    addMenuItem(viewPartsMenu, MI_ViewCamera);
    addMenuItem(viewPartsMenu, MI_ViewTable);
    addMenuItem(viewPartsMenu, MI_FieldGuide);
    addMenuItem(viewPartsMenu, MI_PegbarGuide);
    addMenuItem(viewPartsMenu, MI_MotionArcs);
    addMenuItem(viewPartsMenu, MI_SafeArea);
    viewPartsMenu->addMenu(AspectGuides::createMenu(viewPartsMenu));
    addMenuItem(viewPartsMenu, MI_ViewBBox);
    addMenuItem(viewPartsMenu, MI_ViewColorcard);
  }
  customizeMenu->addSeparator();
  addMenuItem(customizeMenu, MI_DockingCheck);
  customizeMenu->addSeparator();
  addMenuItem(customizeMenu, "MI_RunScript");
  addMenuItem(customizeMenu, "MI_OpenScriptConsole");
#ifndef NDEBUG
  addMenuItem(customizeMenu, "MI_ReloadStyle");
#endif

  //---Help Menu
  QMenu *helpMenu = addMenu(tr("Help"), xsheetMenuBar);
  UiTranslations::bind(helpMenu, "title", "StackedMenuBar",
                       QStringLiteral("Help"));
  addMenuItem(helpMenu, MI_About);
#ifdef ENABLE_CRASH_REPORTER_TEST
  addMenuItem(helpMenu, MI_TestCrashReporter);
#endif
  ensureHelpActions(helpMenu);

  installQuickThemeMenu(xsheetMenuBar);
  return xsheetMenuBar;
}

//---------------------------------------------------------------------------------

QMenuBar *StackedMenuBar::createBatchesMenuBar() {
  QMenuBar *batchesMenuBar = new QMenuBar(this);

  //---Files Menu
  QMenu *filesMenu = addMenu(tr("Files"), batchesMenuBar);
  UiTranslations::bind(filesMenu, "title", "StackedMenuBar",
                       QStringLiteral("Files"));
  addMenuItem(filesMenu, MI_Quit);

  //----Windows Menu
  QMenu *windowsMenu = addMenu(tr("Windows"), batchesMenuBar);
  UiTranslations::bind(windowsMenu, "title", "StackedMenuBar",
                       QStringLiteral("Windows"));
  addMenuItem(windowsMenu, MI_OpenFileBrowser);
  addExrInspector(windowsMenu);
  addMenuItem(windowsMenu, MI_OpenPreproductionBoard);
  addMenuItem(windowsMenu, MI_OpenBatchServers);
  addMenuItem(windowsMenu, MI_OpenTasks);

  //---Customize Menu
  QMenu *customizeMenu = addMenu(tr("Customize"), batchesMenuBar);
  UiTranslations::bind(customizeMenu, "title", "StackedMenuBar",
                       QStringLiteral("Customize"));
  addMenuItem(customizeMenu, MI_Preferences);
  addMenuItem(customizeMenu, MI_ShortcutPopup);
  customizeMenu->addSeparator();
  addMenuItem(customizeMenu, MI_DockingCheck);
  customizeMenu->addSeparator();
  addMenuItem(customizeMenu, "MI_RunScript");
  addMenuItem(customizeMenu, "MI_OpenScriptConsole");
#ifndef NDEBUG
  addMenuItem(customizeMenu, "MI_ReloadStyle");
#endif

  //---Help Menu
  QMenu *helpMenu = addMenu(tr("Help"), batchesMenuBar);
  UiTranslations::bind(helpMenu, "title", "StackedMenuBar",
                       QStringLiteral("Help"));
  addMenuItem(helpMenu, MI_About);
#ifdef ENABLE_CRASH_REPORTER_TEST
  addMenuItem(helpMenu, MI_TestCrashReporter);
#endif
  ensureHelpActions(helpMenu);

  installQuickThemeMenu(batchesMenuBar);
  return batchesMenuBar;
}

//---------------------------------------------------------------------------------

QMenuBar *StackedMenuBar::createBrowserMenuBar() {
  QMenuBar *browserMenuBar = new QMenuBar(this);

  //---Files Menu
  QMenu *filesMenu = addMenu(tr("Files"), browserMenuBar);
  UiTranslations::bind(filesMenu, "title", "StackedMenuBar",
                       QStringLiteral("Files"));
  addMenuItem(filesMenu, MI_NewProject);
  addMenuItem(filesMenu, MI_ProjectSettings);
  addMenuItem(filesMenu, MI_SaveDefaultSettings);
  filesMenu->addSeparator();
  addMenuItem(filesMenu, MI_Quit);

  //---Customize Menu
  QMenu *customizeMenu = addMenu(tr("Customize"), browserMenuBar);
  UiTranslations::bind(customizeMenu, "title", "StackedMenuBar",
                       QStringLiteral("Customize"));
  addMenuItem(customizeMenu, MI_Preferences);
  addMenuItem(customizeMenu, MI_ShortcutPopup);
  customizeMenu->addSeparator();
  addMenuItem(customizeMenu, MI_DockingCheck);
  customizeMenu->addSeparator();
  addMenuItem(customizeMenu, "MI_RunScript");
  addMenuItem(customizeMenu, "MI_OpenScriptConsole");
#ifndef NDEBUG
  addMenuItem(customizeMenu, "MI_ReloadStyle");
#endif

  // iwsw commented out temporarily
  // customizeMenu->addSeparator();
  // addMenuItem(customizeMenu, "MI_ToonShadedImageToTLVByFolder");

  //---Help Menu
  QMenu *helpMenu = addMenu(tr("Help"), browserMenuBar);
  UiTranslations::bind(helpMenu, "title", "StackedMenuBar",
                       QStringLiteral("Help"));
  addMenuItem(helpMenu, MI_About);
#ifdef ENABLE_CRASH_REPORTER_TEST
  addMenuItem(helpMenu, MI_TestCrashReporter);
#endif
  ensureHelpActions(helpMenu);

  installQuickThemeMenu(browserMenuBar);
  return browserMenuBar;
}

//---------------------------------------------------------------------------------

QMenuBar *StackedMenuBar::createFullMenuBar() {
  QMenuBar *fullMenuBar = new QMenuBar(this);
  // Menu' FILE
  QMenu *fileMenu = addMenu(tr("File"), fullMenuBar);
  UiTranslations::bind(fileMenu, "title", "StackedMenuBar",
                       QStringLiteral("File"));
  addMenuItem(fileMenu, MI_NewScene);
  addMenuItem(fileMenu, MI_LoadScene);
  addMenuItem(fileMenu, MI_ReloadScene);
  addExrPassExport(fileMenu);
  addMenuItem(fileMenu, MI_SaveAll);
  addMenuItem(fileMenu, MI_RecoveryStatus);
  addMenuItem(fileMenu, MI_OpenRecentScene);
  addMenuItem(fileMenu, MI_SaveScene);
  addMenuItem(fileMenu, MI_SaveSceneAs);
  addMenuItem(fileMenu, MI_RevertScene);
  fileMenu->addSeparator();
  addMenuItem(fileMenu, MI_LoadFolder);
  addMenuItem(fileMenu, MI_LoadSubSceneFile);
  fileMenu->addSeparator();
  addMenuItem(fileMenu, MI_ConvertFileWithInput);
  fileMenu->addSeparator();
  addMenuItem(fileMenu, MI_LoadColorModel);
  fileMenu->addSeparator();
  QMenu *projectManagementMenu = fileMenu->addMenu(tr("Project Management"));
  UiTranslations::bind(projectManagementMenu, "title", "StackedMenuBar",
                       QStringLiteral("Project Management"));
  {
    addMenuItem(projectManagementMenu, MI_NewProject);
    addMenuItem(projectManagementMenu, MI_ProjectSettings);
    projectManagementMenu->addSeparator();
    addMenuItem(projectManagementMenu, MI_SaveDefaultSettings);
  }
  fileMenu->addSeparator();
  QMenu *importMenu = fileMenu->addMenu(tr("Import"));
  UiTranslations::bind(importMenu, "title", "StackedMenuBar",
                       QStringLiteral("Import"));
  {
    addMenuItem(importMenu, MI_ImportMagpieFile);
    addMenuItem(importMenu, MI_ImportOCA);
    addMenuItem(importMenu, MI_ImportAbr);
    addMenuItem(importMenu, MI_ImportAMProject);
    addMenuItem(importMenu, MI_ImportAMChoreography);
  }
  QMenu *exportMenu = fileMenu->addMenu(tr("Export"));
  UiTranslations::bind(exportMenu, "title", "StackedMenuBar",
                       QStringLiteral("Export"));
  {
    addMenuItem(exportMenu, MI_ExportPDF);
    addMenuItem(exportMenu, MI_ExportCurrentScene);
    addMenuItem(exportMenu, MI_ExportProductionArchive);
    addMenuItem(exportMenu, MI_SoundTrack);
    addMenuItem(exportMenu, MI_ExportXDTS);
    addMenuItem(exportMenu, MI_ExportSXF);
    addMenuItem(exportMenu, MI_ExportOCA);
    addMenuItem(exportMenu, MI_ExportAnimatedSVG);
    addMenuItem(exportMenu, MI_ExportLottie);
    addMenuItem(exportMenu, MI_ExportXsheetPDF);
#if defined(x64)
    addMenuItem(exportMenu, MI_StopMotionExportImageSequence);
#endif
    addMenuItem(exportMenu, MI_ExportTvpJson);
    addMenuItem(exportMenu, MI_ExportCameraTrack);
    addMenuItem(exportMenu, MI_ExportSpine);
    addMenuItem(exportMenu, MI_ExportTextureAtlas);
    addMenuItem(exportMenu, MI_ExportLayeredPSD);
  }
  fileMenu->addSeparator();
  addMenuItem(fileMenu, MI_PrintXsheet);
  addMenuItem(fileMenu, MI_Print);
  addMenuItem(fileMenu, MI_Export);
  fileMenu->addSeparator();
  QMenu *scriptMenu = fileMenu->addMenu(tr("Script"));
  UiTranslations::bind(scriptMenu, "title", "StackedMenuBar",
                       QStringLiteral("Script"));
  {
    addMenuItem(scriptMenu, "MI_RunScript");
    addMenuItem(scriptMenu, "MI_OpenScriptConsole");
#ifdef WITH_PYTHON
    scriptMenu->addSeparator();
    addMenuItem(scriptMenu, "MI_RunPythonScript");
    addMenuItem(scriptMenu, "MI_OpenPythonConsole");
#endif
  }
  fileMenu->addSeparator();
  addMenuItem(fileMenu, MI_Preferences);
  ensureParticleCacheActions(fileMenu);
  addMenuItem(fileMenu, MI_ShortcutPopup);
  fileMenu->addSeparator();
  addMenuItem(fileMenu, MI_ClearCacheFolder);
  addMenuItem(fileMenu, MI_ManageMediaCache);
  fileMenu->addSeparator();
  addMenuItem(fileMenu, MI_Quit);

  // Menu' EDIT
  QMenu *editMenu = addMenu(tr("Edit"), fullMenuBar);
  UiTranslations::bind(editMenu, "title", "StackedMenuBar",
                       QStringLiteral("Edit"));
  addMenuItem(editMenu, MI_Undo);
  addMenuItem(editMenu, MI_Redo);
  addMenuItem(editMenu, MI_Repeat);
  editMenu->addSeparator();
  addMenuItem(editMenu, MI_Cut);
  addMenuItem(editMenu, MI_Copy);
  addMenuItem(editMenu, MI_Paste);
  addMenuItem(editMenu, MI_PasteAbove);
  // addMenuItem(editMenu, MI_PasteNew);
  addMenuItem(editMenu, MI_PasteInto);
  addMenuItem(editMenu, MI_PasteDuplicate);
  addMenuItem(editMenu, MI_Insert);
  addMenuItem(editMenu, MI_InsertAbove);
  addMenuItem(editMenu, MI_Clear);
  addMenuItem(editMenu, MI_ClearViewerContent);
  editMenu->addSeparator();
  addMenuItem(editMenu, MI_SelectAll);
  addMenuItem(editMenu, MI_InvertSelection);
  editMenu->addSeparator();
  QMenu *groupMenu = editMenu->addMenu(tr("Group"));
  UiTranslations::bind(groupMenu, "title", "StackedMenuBar",
                       QStringLiteral("Group"));
  {
    addMenuItem(groupMenu, MI_Group);
    addMenuItem(groupMenu, MI_Ungroup);
    addMenuItem(groupMenu, MI_UngroupAllSelected);
    groupMenu->addSeparator();
    addMenuItem(groupMenu, MI_UngroupAll);
    groupMenu->addSeparator();
    addMenuItem(groupMenu, MI_EnterGroup);
    addMenuItem(groupMenu, MI_ExitGroup);
  }
  editMenu->addSeparator();
  QMenu *arrangeMenu = editMenu->addMenu(tr("Arrange"));
  UiTranslations::bind(arrangeMenu, "title", "StackedMenuBar",
                       QStringLiteral("Arrange"));
  {
    addMenuItem(arrangeMenu, MI_BringToFront);
    addMenuItem(arrangeMenu, MI_BringForward);
    addMenuItem(arrangeMenu, MI_SendBackward);
    addMenuItem(arrangeMenu, MI_SendBack);
  }
  editMenu->addSeparator();
  addMenuItem(editMenu, MI_DistributeToLayers);
  addMenuItem(editMenu, MI_DistributeToFrames);
  addMenuItem(editMenu, MI_ConvertSelectionToSymbol);

  // Menu' SCAN CLEANUP
  QMenu *scanCleanupMenu = addMenu(tr("Scan && Cleanup"), fullMenuBar);
  UiTranslations::bind(scanCleanupMenu, "title", "StackedMenuBar",
                       QStringLiteral("Scan && Cleanup"));
  addMenuItem(scanCleanupMenu, MI_DefineScanner);
  addMenuItem(scanCleanupMenu, MI_ScanSettings);
  addMenuItem(scanCleanupMenu, MI_Scan);
  addMenuItem(scanCleanupMenu, MI_SetScanCropbox);
  addMenuItem(scanCleanupMenu, MI_ResetScanCropbox);
  scanCleanupMenu->addSeparator();
  addMenuItem(scanCleanupMenu, MI_CleanupSettings);
  addMenuItem(scanCleanupMenu, MI_CleanupPreview);
  addMenuItem(scanCleanupMenu, MI_CameraTest);
  addMenuItem(scanCleanupMenu, MI_Cleanup);
  scanCleanupMenu->addSeparator();
  addMenuItem(scanCleanupMenu, MI_PencilTest);
#ifdef LINETEST
  scanCleanupMenu->addSeparator();
  addMenuItem(scanCleanupMenu, MI_Autocenter);
#endif

  // Menu' LEVEL
  QMenu *levelMenu = addMenu(tr("Level"), fullMenuBar);
  UiTranslations::bind(levelMenu, "title", "StackedMenuBar",
                       QStringLiteral("Level"));
  QMenu *newMenu   = levelMenu->addMenu(tr("New"));
  UiTranslations::bind(newMenu, "title", "StackedMenuBar",
                       QStringLiteral("New"));
  {
    addMenuItem(newMenu, MI_NewLevel);
    newMenu->addSeparator();
    addMenuItem(newMenu, MI_NewToonzRasterLevel);
    addMenuItem(newMenu, MI_NewVectorLevel);
    addMenuItem(newMenu, MI_NewRasterLevel);
    addMenuItem(newMenu, MI_NewMetaLevel);
    addMenuItem(newMenu, MI_NewNoteLevel);
  }
  addMenuItem(levelMenu, MI_LoadLevel);
  addMenuItem(levelMenu, MI_SaveLevel);
  addMenuItem(levelMenu, MI_SaveLevelAs);
  addMenuItem(levelMenu, MI_SaveAllLevels);
  addMenuItem(levelMenu, MI_OpenRecentLevel);
  addMenuItem(levelMenu, MI_ExportLevel);
  addMenuItem(levelMenu, MI_ExportToSVG);
  addMenuItem(levelMenu, MI_ExportAllLevels);
  levelMenu->addSeparator();
  addMenuItem(levelMenu, MI_AddFrames);
  addMenuItem(levelMenu, MI_Renumber);
  addMenuItem(levelMenu, MI_ReplaceLevel);
  addMenuItem(levelMenu, MI_RevertToCleanedUp);
  addMenuItem(levelMenu, MI_RevertToLastSaved);
  addMenuItem(levelMenu, MI_Tracking);
  levelMenu->addSeparator();
  QMenu *adjustMenu = levelMenu->addMenu(tr("Adjust"));
  UiTranslations::bind(adjustMenu, "title", "StackedMenuBar",
                       QStringLiteral("Adjust"));
  {
    addMenuItem(adjustMenu, MI_BrightnessAndContrast);
    addMenuItem(adjustMenu, MI_AdjustLevels);
    addMenuItem(adjustMenu, MI_AdjustThickness);
    addMenuItem(adjustMenu, MI_BakeDeformers);
    addMenuItem(adjustMenu, MI_Antialias);
    addMenuItem(adjustMenu, MI_Binarize);
    addMenuItem(adjustMenu, MI_LinesFade);
  }
  addMenuItem(levelMenu, MI_DeleteHiddenSegments);
  addMenuItem(levelMenu, MI_EditStrokeOpacityProfile);
  QMenu *widthProfileMenu = levelMenu->addMenu(tr("Width Profile"));
  UiTranslations::bind(widthProfileMenu, "title", "StackedMenuBar",
                       QStringLiteral("Width Profile"));
  {
    addMenuItem(widthProfileMenu, MI_WidthProfileUniform);
    addMenuItem(widthProfileMenu, MI_WidthProfileTaperStart);
    addMenuItem(widthProfileMenu, MI_WidthProfileTaperEnd);
    addMenuItem(widthProfileMenu, MI_WidthProfileTaperBoth);
    addMenuItem(widthProfileMenu, MI_WidthProfilePulse);
    widthProfileMenu->addSeparator();
    addMenuItem(widthProfileMenu, MI_ApplySavedWidthProfile);
    addMenuItem(widthProfileMenu, MI_SaveWidthProfile);
  }
  QMenu *optimizeMenu = levelMenu->addMenu(tr("Optimize"));
  UiTranslations::bind(optimizeMenu, "title", "StackedMenuBar",
                       QStringLiteral("Optimize"));
  {
    addMenuItem(optimizeMenu, MI_RemoveEndpoints);
    addMenuItem(optimizeMenu, MI_ConvertToOutlineShapes);
    addMenuItem(optimizeMenu, MI_ConvertVectorToVector);
    addMenuItem(optimizeMenu, MI_FillHoles);
  }
  QMenu *convertMenu = levelMenu->addMenu(tr("Convert"));
  UiTranslations::bind(convertMenu, "title", "StackedMenuBar",
                       QStringLiteral("Convert"));
  {
    addMenuItem(convertMenu, MI_ConvertToVectors);
    addMenuItem(convertMenu, MI_ConvertToToonzRaster);
  }
  addMenuItem(levelMenu, MI_CreateColourArt);
  levelMenu->addSeparator();
  addMenuItem(levelMenu, MI_ExposeResource);
  addMenuItem(levelMenu, MI_EditLevel);
  levelMenu->addSeparator();
  addMenuItem(levelMenu, MI_CanvasSize);
  addMenuItem(levelMenu, MI_LevelSettings);
  addMenuItem(levelMenu, MI_FileInfo);
  addMenuItem(levelMenu, MI_ReplaceParentDirectory);
  levelMenu->addSeparator();
  addMenuItem(levelMenu, MI_RemoveUnused);

  // Menu' XSHEET
  QMenu *xsheetMenu = addMenu(tr("Xsheet"), fullMenuBar);
  UiTranslations::bind(xsheetMenu, "title", "StackedMenuBar",
                       QStringLiteral("Xsheet"));
  addMenuItem(xsheetMenu, MI_SceneSettings);
  addMenuItem(xsheetMenu, MI_CameraSettings);
  xsheetMenu->addSeparator();
  addMenuItem(xsheetMenu, MI_OpenChild);
  addMenuItem(xsheetMenu, MI_CloseChild);
  addMenuItem(xsheetMenu, MI_SaveSubxsheetAs);
  addMenuItem(xsheetMenu, MI_SaveAsTemplate);
  addMenuItem(xsheetMenu, MI_Collapse);
  addMenuItem(xsheetMenu, MI_Resequence);
  addMenuItem(xsheetMenu, MI_CloneChild);
  addMenuItem(xsheetMenu, MI_ConvertToSymbol);
  addMenuItem(xsheetMenu, MI_SaveSymbolToLibrary);
  addMenuItem(xsheetMenu, MI_ExplodeChild);
  addMenuItem(xsheetMenu, MI_ToggleEditInPlace);
  xsheetMenu->addSeparator();
  addMenuItem(xsheetMenu, MI_ApplyMatchLines);
  addMenuItem(xsheetMenu, MI_MergeCmapped);
  xsheetMenu->addSeparator();
  addMenuItem(xsheetMenu, MI_MergeColumns);
  addMenuItem(xsheetMenu, MI_DeleteMatchLines);
  addMenuItem(xsheetMenu, MI_DeleteInk);
  xsheetMenu->addSeparator();
  addMenuItem(xsheetMenu, MI_InsertFx);
  addMenuItem(xsheetMenu, MI_NewOutputFx);
  addMenuItem(xsheetMenu, MI_ToneHighlightSetup);
  xsheetMenu->addSeparator();
  addMenuItem(xsheetMenu, MI_CreateShapeTween);
  xsheetMenu->addSeparator();
  addMenuItem(xsheetMenu, MI_InsertSceneFrame);
  addMenuItem(xsheetMenu, MI_RemoveSceneFrame);
  addMenuItem(xsheetMenu, MI_InsertGlobalKeyframe);
  addMenuItem(xsheetMenu, MI_RemoveGlobalKeyframe);
  addMenuItem(xsheetMenu, MI_SaveMotionPreset);
  xsheetMenu->addSeparator();
  addMenuItem(xsheetMenu, MI_LipSyncPopup);
  addMenuItem(xsheetMenu, MI_NewAnnotationColumn);
  xsheetMenu->addSeparator();
  addMenuItem(xsheetMenu, MI_RemoveEmptyColumns);

  // Menu' CELLS
  QMenu *cellsMenu = addMenu(tr("Cells"), fullMenuBar);
  UiTranslations::bind(cellsMenu, "title", "StackedMenuBar",
                       QStringLiteral("Cells"));
  addMenuItem(cellsMenu, MI_Reverse);
  addMenuItem(cellsMenu, MI_Swing);
  addMenuItem(cellsMenu, MI_Random);
  addMenuItem(cellsMenu, MI_Increment);
  addMenuItem(cellsMenu, MI_Dup);
  cellsMenu->addSeparator();
  QMenu *reframeMenu = cellsMenu->addMenu(tr("Reframe"));
  UiTranslations::bind(reframeMenu, "title", "StackedMenuBar",
                       QStringLiteral("Reframe"));
  {
    addMenuItem(reframeMenu, MI_Reframe1);
    addMenuItem(reframeMenu, MI_Reframe2);
    addMenuItem(reframeMenu, MI_Reframe3);
    addMenuItem(reframeMenu, MI_Reframe4);
    addMenuItem(reframeMenu, MI_ReframeWithEmptyInbetweens);
  }
  QMenu *timeRemapMenu = cellsMenu->addMenu(tr("Time Remap"));
  UiTranslations::bind(timeRemapMenu, "title", "StackedMenuBar",
                       QStringLiteral("Time Remap"));
  {
    addMenuItem(timeRemapMenu, MI_ColumnHold);
    addMenuItem(timeRemapMenu, MI_ColumnLoop);
    addMenuItem(timeRemapMenu, MI_ColumnReverse);
    addMenuItem(timeRemapMenu, MI_ColumnTimeRemapClear);
  }
  QMenu *stepMenu = cellsMenu->addMenu(tr("Step"));
  UiTranslations::bind(stepMenu, "title", "StackedMenuBar",
                       QStringLiteral("Step"));
  {
    addMenuItem(stepMenu, MI_IncreaseStep);
    addMenuItem(stepMenu, MI_DecreaseStep);
    addMenuItem(stepMenu, MI_ResetStep);
    addMenuItem(stepMenu, MI_Step2);
    addMenuItem(stepMenu, MI_Step3);
    addMenuItem(stepMenu, MI_Step4);
  }
  QMenu *eachMenu = cellsMenu->addMenu(tr("Each"));
  UiTranslations::bind(eachMenu, "title", "StackedMenuBar",
                       QStringLiteral("Each"));
  {
    addMenuItem(eachMenu, MI_Each2);
    addMenuItem(eachMenu, MI_Each3);
    addMenuItem(eachMenu, MI_Each4);
  }
  addMenuItem(cellsMenu, MI_Rollup);
  addMenuItem(cellsMenu, MI_Rolldown);
  addMenuItem(cellsMenu, MI_TimeStretch);
  addMenuItem(cellsMenu, MI_AutoInputCellNumber);
  cellsMenu->addSeparator();
  QMenu *tweenMenu = cellsMenu->addMenu(tr("Shape Tween"));
  UiTranslations::bind(tweenMenu, "title", "StackedMenuBar",
                       QStringLiteral("Shape Tween"));
  {
    addMenuItem(tweenMenu, MI_CreateShapeTween);
    addMenuItem(tweenMenu, MI_RemoveShapeTween);
    tweenMenu->addSeparator();
    addMenuItem(tweenMenu, MI_SetInbetweenFrame);
    addMenuItem(tweenMenu, MI_SetHoldFrame);
    tweenMenu->addSeparator();
    addMenuItem(tweenMenu, MI_ShapeTweenSettings);
    addMenuItem(tweenMenu, MI_ConvertInbetweenToDrawing);
    addMenuItem(tweenMenu, MI_PasteAsDrawings);
  }
  cellsMenu->addSeparator();
  QMenu *drawingSubMenu = cellsMenu->addMenu(tr("Drawing Substitution"));
  UiTranslations::bind(drawingSubMenu, "title", "StackedMenuBar",
                       QStringLiteral("Drawing Substitution"));
  {
    addMenuItem(drawingSubMenu, MI_DrawingSubForward);
    addMenuItem(drawingSubMenu, MI_DrawingSubBackward);
    addMenuItem(drawingSubMenu, MI_DrawingSubGroupForward);
    addMenuItem(drawingSubMenu, MI_DrawingSubGroupBackward);
  }
  cellsMenu->addSeparator();
  addMenuItem(cellsMenu, MI_Autorenumber);
  addMenuItem(cellsMenu, MI_CreateBlankDrawing);
  addMenuItem(cellsMenu, MI_InsertBlankDrawing);
  addMenuItem(cellsMenu, MI_Duplicate);
  addMenuItem(cellsMenu, MI_MergeFrames);
  addMenuItem(cellsMenu, MI_CloneLevel);
  cellsMenu->addSeparator();
  addMenuItem(cellsMenu, MI_FillEmptyCell);
  addMenuItem(cellsMenu, MI_SymbolTiming);
  cellsMenu->addSeparator();
  QMenu *rigBreakdownMenu = cellsMenu->addMenu(tr("Rig Breakdown"));
  UiTranslations::bind(rigBreakdownMenu, "title", "StackedMenuBar",
                       QStringLiteral("Rig Breakdown"));
  {
    for (int i = 0; i < cRigBreakdownPresetCount; i++)
      addMenuItem(rigBreakdownMenu, cRigBreakdownPresets[i].id);
    rigBreakdownMenu->addSeparator();
    addMenuItem(rigBreakdownMenu, MI_RigBreakdownCustom);
  }
  QMenu *rigEaseMenu = cellsMenu->addMenu(tr("Rig Ease"));
  UiTranslations::bind(rigEaseMenu, "title", "StackedMenuBar",
                       QStringLiteral("Rig Ease"));
  {
    for (int i = 0; i < cRigEasePresetCount; i++)
      addMenuItem(rigEaseMenu, cRigEasePresets[i].id);
    rigEaseMenu->addSeparator();
    addMenuItem(rigEaseMenu, MI_RigEaseCustom);
  }
  addMenuItem(cellsMenu, MI_RigIncludeChildren);
  addMenuItem(cellsMenu, MI_RigMapping);

  // Menu' PLAY
  QMenu *playMenu = addMenu(tr("Play"), fullMenuBar);
  UiTranslations::bind(playMenu, "title", "StackedMenuBar",
                       QStringLiteral("Play"));
  addMenuItem(playMenu, MI_Play);
  addMenuItem(playMenu, MI_Pause);
  addMenuItem(playMenu, MI_Loop);
  playMenu->addSeparator();
  addMenuItem(playMenu, MI_FirstFrame);
  addMenuItem(playMenu, MI_LastFrame);
  addMenuItem(playMenu, MI_PrevFrame);
  addMenuItem(playMenu, MI_NextFrame);
  addMenuItem(playMenu, MI_PrevFramePastEnd);
  addMenuItem(playMenu, MI_NextFramePastEnd);
  addMenuItem(playMenu, MI_PrevStep);
  addMenuItem(playMenu, MI_NextStep);
  playMenu->addSeparator();
  addMenuItem(playMenu, MI_PrevDrawing);
  addMenuItem(playMenu, MI_NextDrawing);
  addMenuItem(playMenu, MI_PrevKeyframe);
  addMenuItem(playMenu, MI_NextKeyframe);
  playMenu->addSeparator();
  addMenuItem(playMenu, MI_Link);

  // Menu' RENDER
  QMenu *renderMenu = addMenu(tr("Render"), fullMenuBar);
  UiTranslations::bind(renderMenu, "title", "StackedMenuBar",
                       QStringLiteral("Render"));
  addMenuItem(renderMenu, MI_PreviewSettings);
  addMenuItem(renderMenu, MI_Preview);
  addMenuItem(renderMenu, MI_LiveRender);
  // addMenuItem(renderMenu, MI_SavePreview);
  addMenuItem(renderMenu, MI_SavePreviewedFrames);
  renderMenu->addSeparator();
  addMenuItem(renderMenu, MI_OutputSettings);
  addMenuItem(renderMenu, MI_CheckScene);
  addMenuItem(renderMenu, MI_Render);
  addMenuItem(renderMenu, MI_RenderInTasks);
  renderMenu->addSeparator();
  addMenuItem(renderMenu, MI_FastRender);

  // Menu' VIEW
  QMenu *viewMenu = addMenu(tr("View"), fullMenuBar);
  UiTranslations::bind(viewMenu, "title", "StackedMenuBar",
                       QStringLiteral("View"));
  addMenuItem(viewMenu, MI_ViewTable);
  addMenuItem(viewMenu, MI_ViewCamera);
  addMenuItem(viewMenu, MI_3DWireframe);
  addMenuItem(viewMenu, MI_Frame3DGroupCamera);
  addMenuItem(viewMenu, MI_ViewColorcard);
  addMenuItem(viewMenu, MI_ViewBBox);
  addMenuItem(viewMenu, MI_LightTable);
  viewMenu->addSeparator();
  addMenuItem(viewMenu, MI_SafeArea);
  viewMenu->addMenu(AspectGuides::createMenu(viewMenu));
  addMenuItem(viewMenu, MI_FieldGuide);
  addMenuItem(viewMenu, MI_PegbarGuide);
  addMenuItem(viewMenu, MI_PegbarGuideSettings);
  addMenuItem(viewMenu, MI_MotionArcs);
  addMenuItem(viewMenu, MI_MotionArcsSettings);
  addMenuItem(viewMenu, MI_ViewRuler);
  addMenuItem(viewMenu, MI_ViewGuide);
  viewMenu->addSeparator();
  addMenuItem(viewMenu, MI_TCheck);
  addMenuItem(viewMenu, MI_ICheck);
  addMenuItem(viewMenu, MI_Ink1Check);
  addMenuItem(viewMenu, MI_PCheck);
  addMenuItem(viewMenu, MI_IOnly);
  addMenuItem(viewMenu, MI_BCheck);
  addMenuItem(viewMenu, MI_GCheck);
  addMenuItem(viewMenu, MI_ACheck);
  viewMenu->addSeparator();
  addMenuItem(viewMenu, MI_ShiftTrace);
  addMenuItem(viewMenu, MI_ShowShiftOrigin);
  addMenuItem(viewMenu, MI_EditShift);
  addMenuItem(viewMenu, MI_NoShift);
  addMenuItem(viewMenu, MI_ResetShift);
  viewMenu->addSeparator();
  addMenuItem(viewMenu, MI_VectorGuidedDrawing);
  addMenuItem(viewMenu, MI_ShowHideLineStrokes);
  connect(viewMenu, &QMenu::aboutToShow,
          []() { HideLineStrokeGui::syncCommandActionLabel(); });
  viewMenu->addSeparator();
  addMenuItem(viewMenu, MI_RasterizePli);

  // Menu' WINDOWS
  QMenu *windowsMenu   = addMenu(tr("Windows"), fullMenuBar);
  UiTranslations::bind(windowsMenu, "title", "StackedMenuBar",
                       QStringLiteral("Windows"));
  loadWindowsMenu(windowsMenu, WindowsMenu::standard());

  // Menu' HELP
  QMenu *helpMenu = addMenu(tr("Help"), fullMenuBar);
  UiTranslations::bind(helpMenu, "title", "StackedMenuBar",
                       QStringLiteral("Help"));
  addMenuItem(helpMenu, MI_OpenOnlineManual);
  addMenuItem(helpMenu, MI_OpenWhatsNew);
  addMenuItem(helpMenu, MI_Quicklink);
  addMenuItem(helpMenu, MI_OpenCommunityForum);
  helpMenu->addSeparator();
  addMenuItem(helpMenu, MI_OpenReportABug);
  helpMenu->addSeparator();
  addMenuItem(helpMenu, MI_About);
#ifdef ENABLE_CRASH_REPORTER_TEST
  addMenuItem(helpMenu, MI_TestCrashReporter);
#endif
  enableQuicklinkEditing(helpMenu);

// addMenuItem(fileMenu, MI_TestAnimation);
// fileMenu->addSeparator();
#ifndef NDEBUG
  addMenuItem(fileMenu, "MI_ReloadStyle");
#endif

  installQuickThemeMenu(fullMenuBar);
  return fullMenuBar;
}

//-----------------------------------------------------------------------------

QMenu *StackedMenuBar::addMenu(const QString &menuName, QMenuBar *menuBar) {
  QMenu *menu = new QMenu(menuName, menuBar);
  menuBar->addMenu(menu);
  return menu;
}

//-----------------------------------------------------------------------------

void StackedMenuBar::addMenuItem(QMenu *menu, const char *cmdId) {
  QAction *action = CommandManager::instance()->getAction(cmdId);
  if (!action) return;
  assert(action);  // check MainWindow::defineActions() if assert fails
  menu->addAction(action);
}

//-----------------------------------------------------------------------------

void StackedMenuBar::onIndexSwapped(int firstIndex, int secondIndex) {
  assert(firstIndex >= 0 && secondIndex >= 0);
  QWidget *menuBar = widget(firstIndex);
  removeWidget(menuBar);
  insertWidget(secondIndex, menuBar);
}

//-----------------------------------------------------------------------------

void StackedMenuBar::insertNewMenuBar() {
  insertWidget(0, createFullMenuBar());
}

//-----------------------------------------------------------------------------

void StackedMenuBar::deleteMenuBar(int index) {
  QWidget *menuBar = widget(index);
  removeWidget(menuBar);
  delete menuBar;
}

//-----------------------------------------------------------------------------

void StackedMenuBar::doCustomizeMenuBar(int index) {
  MainWindow *mainWin =
      dynamic_cast<MainWindow *>(TApp::instance()->getMainWindow());
  assert(mainWin);
  Room *room = mainWin->getRoom(index);
  if (!room) return;

  MenuBarPopup mbPopup(room);

  if (mbPopup.exec()) {
    /*- OKが押され、roomname_menubar.xmlが更新された状態 -*/
    /*- xmlファイルからメニューバーを作り直して格納 -*/
    std::string mbFileName = room->getPath().getName() + "_menubar.xml";
    TFilePath mbPath       = ToonzFolder::getMyRoomsDir() + mbFileName;
    if (!TFileStatus(mbPath).isReadable()) {
      DVGui::warning(tr("Cannot open menubar settings file %1")
                         .arg(QString::fromStdString(mbFileName)));
      return;
    }
    QMenuBar *newMenu = loadMenuBar(mbPath);
    if (!newMenu) {
      DVGui::warning(tr("Failed to create menubar"));
      return;
    }

    QWidget *oldMenu = widget(index);
    removeWidget(oldMenu);
    insertWidget(index, newMenu);
    delete oldMenu;

    setCurrentIndex(index);
  }
}

//======================================================================// DvTopBar
//-----------------------------------------------------------------------------

TopBar::TopBar(QWidget *parent) : QToolBar(parent) {
  setAllowedAreas(Qt::TopToolBarArea);
  setMovable(false);
  setFloatable(false);
  setObjectName("TopBar");

  m_containerFrame = new QFrame(this);
  m_roomTabBar     = new RoomTabWidget(this);
  m_stackedMenuBar = new StackedMenuBar(this);
  m_lockRoomCB     = new QCheckBox(this);

  m_containerFrame->setObjectName("TopBarTabContainer");
  m_roomTabBar->setObjectName("TopBarTab");
  m_roomTabBar->setDrawBase(false);
  m_lockRoomCB->setObjectName("EditToolLockButton");
  m_lockRoomCB->setToolTip(tr("Lock Rooms Tab"));
  m_lockRoomCB->setChecked(m_roomTabBar->isLocked());

  QHBoxLayout *mainLayout = new QHBoxLayout();
  mainLayout->setSpacing(0);
  mainLayout->setContentsMargins(0, 0, 0, 0);
  {
    QVBoxLayout *menuLayout = new QVBoxLayout();
    menuLayout->setSpacing(0);
    menuLayout->setContentsMargins(0, 0, 0, 0);
    {
      menuLayout->addStretch(1);
      menuLayout->addWidget(m_stackedMenuBar, 0);
      menuLayout->addStretch(1);
    }
    mainLayout->addLayout(menuLayout);
    mainLayout->addStretch(1);
    mainLayout->addWidget(m_roomTabBar, 0);
    mainLayout->addSpacing(2);
    mainLayout->addWidget(m_lockRoomCB, 0);
  }
  m_containerFrame->setLayout(mainLayout);
  addWidget(m_containerFrame);

  bool ret = true;
  ret      = ret && connect(m_roomTabBar, SIGNAL(currentChanged(int)),
                            m_stackedMenuBar, SLOT(setCurrentIndex(int)));

  ret = ret && connect(m_roomTabBar, SIGNAL(indexSwapped(int, int)),
                       m_stackedMenuBar, SLOT(onIndexSwapped(int, int)));
  ret = ret && connect(m_roomTabBar, SIGNAL(insertNewTabRoom()),
                       m_stackedMenuBar, SLOT(insertNewMenuBar()));
  ret = ret && connect(m_roomTabBar, SIGNAL(deleteTabRoom(int)),
                       m_stackedMenuBar, SLOT(deleteMenuBar(int)));
  ret = ret && connect(m_roomTabBar, SIGNAL(customizeMenuBar(int)),
                       m_stackedMenuBar, SLOT(doCustomizeMenuBar(int)));
  ret = ret && connect(m_lockRoomCB, SIGNAL(toggled(bool)), m_roomTabBar,
                       SLOT(setIsLocked(bool)));
  assert(ret);
}
