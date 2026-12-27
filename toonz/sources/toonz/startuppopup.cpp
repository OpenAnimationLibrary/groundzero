

#include "startuppopup.h"
#include "cadmiumsettingswidget.h"

// Tnz6 includes
#include "mainwindow.h"
#include "tapp.h"
#include "iocommand.h"
#include "toutputproperties.h"
#include "toonzqt/flipconsole.h"
#include "menubarcommandids.h"
#include "tenv.h"
#include "toonz/stage.h"

// TnzQt includes
#include "toonzqt/menubarcommand.h"
#include "toonzqt/gutil.h"
#include "toonzqt/doublefield.h"
#include "toonzqt/icongenerator.h"
#include "toonzqt/uitranslations.h"

// TnzLib includes
#include "toonz/toonzscene.h"
#include "toonz/txsheet.h"
#include "toonz/levelproperties.h"
#include "toonz/sceneproperties.h"
#include "toonz/tcamera.h"
#include "toonz/tscenehandle.h"
#include "toonz/txsheethandle.h"
#include "toonz/preferences.h"
#include "toonz/tproject.h"

// TnzCore includes
#include "tsystem.h"
#include "filebrowsermodel.h"

// Qt includes
#include <QHBoxLayout>
#include <QComboBox>
#include <QPushButton>
#include <QMainWindow>
#include <QApplication>
#include <QScreen>
#include <QMessageBox>
#include <QTextStream>
#include <QFrame>
#include <QGroupBox>
#include <QPainter>
#include <QScrollBar>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QRegularExpression>  // Added for QRegularExpression
#include <QRunnable>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QThreadPool>
#include <QTimer>

using namespace DVGui;

namespace {

// The first value in the preset list
const QString custom = QObject::tr("<custom>");

// Showing the current project only needs its name. Resolve the other roots
// before a user action that can open or change the selection.
class StartupProjectCombo final : public QComboBox {
  StartupPopup* m_popup;

public:
  explicit StartupProjectCombo(StartupPopup* popup)
      : QComboBox(popup), m_popup(popup) {}

  void showPopup() override {
    m_popup->updateProjectCB();
    QComboBox::showPopup();
  }

protected:
  bool event(QEvent* event) override {
    if (event->type() == QEvent::FocusIn) {
      // Window activation may give this widget focus automatically.
      const auto reason = static_cast<QFocusEvent*>(event)->reason();
      if (reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason)
        m_popup->updateProjectCB();
    } else if (event->type() == QEvent::KeyPress) {
      if (static_cast<QKeyEvent*>(event)->key() != Qt::Key_Escape)
        m_popup->updateProjectCB();
    } else if (event->type() == QEvent::MouseButtonPress ||
               event->type() == QEvent::Wheel) {
      m_popup->updateProjectCB();
    }
    return QComboBox::event(event);
  }
};

// Layout can query every index. Only painting a visible row needs its image.
class ScenePreviewDelegate final : public QStyledItemDelegate {
  StartupScenesList* m_list;

public:
  explicit ScenePreviewDelegate(StartupScenesList* list)
      : QStyledItemDelegate(list), m_list(list) {}

  void paint(QPainter* painter, const QStyleOptionViewItem& option,
             const QModelIndex& index) const override {
    QStyledItemDelegate::paint(painter, option, index);
    m_list->requestPreview(index.row());
  }
};

void removeAll(QLayout *layout) {
  QLayoutItem *child;
  while (layout->count() != 0) {
    child = layout->takeAt(0);
    if (child->layout() != nullptr) {
      removeAll(child->layout());
    } else if (child->widget() != nullptr) {
      delete child->widget();
    }

    delete child;
  }
}

QString removeZeros(QString srcStr) {
  if (!srcStr.contains('.')) return srcStr;

  for (int i = srcStr.length() - 1; i >= 0; i--) {
    if (srcStr.at(i) == '0')
      srcStr.chop(1);
    else if (srcStr.at(i) == '.') {
      srcStr.chop(1);
      break;
    } else
      break;
  }
  return srcStr;
}
}  // namespace

//=============================================================================
/*! \class StartupPopup
                \brief The StartupPopup class provides a modal dialog to
   bring up recent files or create a new scene.

                Inherits \b Dialog.
*/
//-----------------------------------------------------------------------------

StartupPopup::StartupPopup()
    : Dialog(TApp::instance()->getMainWindow(), true, true, "StartupPopup") {
  setWindowTitle(tr("OpenToonz Startup"));

  m_projectBox = new QGroupBox(tr("Current Project"), this);
  m_scenesTab  = new QTabWidget();
  m_recentBox  = new QGroupBox(tr("Recent Scenes [Project]"), this);
  m_projectBox->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  m_nameFld                 = new LineEdit(this);
  m_pathFld                 = new FileField(this);
  m_sceneNameLabel          = new QLabel(tr("Scene Name:"));
  m_widthLabel              = new QLabel(tr("Width:"), this);
  m_widthFld                = new MeasuredDoubleLineEdit(this);
  m_heightLabel             = new QLabel(tr("Height:"), this);
  m_heightFld               = new MeasuredDoubleLineEdit(this);
  m_dpiLabel                = new QLabel(tr("DPI:"), this);
  m_dpiFld                  = new DoubleLineEdit(this, 120);
  m_resXLabel               = new QLabel(tr("X"), this);
  m_resXFld                 = new DoubleLineEdit(this);
  m_resYFld                 = new DoubleLineEdit(this);
  m_resTextLabel            = new QLabel(tr("Resolution:"), this);
  m_fpsLabel                = new QLabel(tr("Frame Rate:"), this);
  m_fpsFld                  = new DoubleLineEdit(this, 24.0);
  m_cameraSettingsWidget    = new CameraSettingsWidget(false);
  m_presetCombo             = new QComboBox(this);
  m_unitsCB                 = new QComboBox(this);
  m_addPresetBtn            = new QPushButton(tr("Add"), this);
  m_removePresetBtn         = new QPushButton(tr("Remove"), this);
  m_showAtStartCB           = new QCheckBox(tr("Show this at startup"), this);
  m_autoSaveOnCB            = new QCheckBox(tr("Automatically Save Every "));
  m_autoSaveTimeFld         = new IntLineEdit(this, 10);
  QPushButton *createButton = new QPushButton(tr("Create Scene"), this);
  QPushButton *newProjectButton = new QPushButton(tr("New Project..."), this);
  QPushButton *loadOtherSceneButton =
      new QPushButton(tr("Open Another Scene..."), this);

  m_projectsCB = new StartupProjectCombo(this);
  QStringList type;
  type << tr("pixel") << tr("cm") << tr("mm") << tr("inch") << tr("field");
  m_unitsCB->addItems(type);
  UiTranslations::watchCombo(m_unitsCB);

  QPushButton *openProjectButton = new QPushButton(tr("Open Project..."), this);
  QPushButton *exploreProjectButton =
      new QPushButton(tr("Explore Folder"), this);

  m_existingList = new StartupScenesList(this, QSize(96, 54));

  // Exclude all characters which cannot fit in a filepath (Windows).
  // Dots are also prohibited since they are internally managed by Toonz.
  // Migration to QRegularExpression
  QRegularExpression rx("[^\\\\/:?*.\"<>|]+");
  m_nameFld->setValidator(new QRegularExpressionValidator(rx, this));

  m_widthFld->setMeasure("camera.lx");
  m_heightFld->setMeasure("camera.ly");

  m_widthFld->setRange(0.1, (std::numeric_limits<double>::max)());
  m_heightFld->setRange(0.1, (std::numeric_limits<double>::max)());
  m_fpsFld->setRange(1.0, (std::numeric_limits<double>::max)());
  m_dpiFld->setRange(1.0, (std::numeric_limits<double>::max)());
  m_resXFld->setRange(0.1, (std::numeric_limits<double>::max)());
  m_resYFld->setRange(0.1, (std::numeric_limits<double>::max)());
  m_autoSaveTimeFld->setRange(1, (std::numeric_limits<int>::max)());
  m_autoSaveOnCB->setChecked(Preferences::instance()->isAutosaveEnabled());
  m_autoSaveOnCB->setStyleSheet("QCheckBox{ background-color: none; }");
  m_autoSaveTimeFld->setEnabled(m_autoSaveOnCB->isChecked());
  m_autoSaveTimeFld->setValue(Preferences::instance()->getAutosavePeriod());
  m_showAtStartCB->setChecked(Preferences::instance()->isStartupPopupEnabled());
  m_showAtStartCB->setStyleSheet("QCheckBox{ background-color: none; }");
  m_addPresetBtn->setStyleSheet(
      "QPushButton { padding-left: 4px; padding-right: 4px;}");
  m_removePresetBtn->setStyleSheet(
      "QPushButton { padding-left: 4px; padding-right: 4px;}");
  QLabel *label = new QLabel();
  label->setPixmap(createQIcon("opentoonz_logo")
                       .pixmap(QSize(315, 77), QIcon::Normal, QIcon::Off));
  m_projectBox->setObjectName("SolidLineFrame");
  m_scenesTab->setObjectName("SolidLineFrame");
  m_recentBox->setObjectName("SolidLineFrame");
  m_projectBox->setContentsMargins(10, 10, 10, 10);
  m_scenesTab->setContentsMargins(10, 10, 10, 10);
  m_recentBox->setContentsMargins(10, 10, 10, 10);
  m_recentBox->setFixedWidth(200);
  m_scenesTab->setMinimumWidth(480);
  m_projectBox->setMinimumWidth(480);
  m_buttonFrame->setFixedHeight(34);

  //--- layout
  m_topLayout->setContentsMargins(0, 0, 0, 0);
  m_topLayout->setSpacing(0);
  {
    QGridLayout *guiLay      = new QGridLayout();
    QGridLayout *projectLay  = new QGridLayout();
    QGridLayout *newSceneLay = new QGridLayout();
    QWidget *newSceneWidget  = new QWidget();
    m_recentSceneLay         = new QVBoxLayout();
    guiLay->setContentsMargins(10, 10, 10, 10);
    guiLay->setVerticalSpacing(10);
    guiLay->setHorizontalSpacing(10);

    guiLay->addWidget(label, 0, 0, 1, 2, Qt::AlignCenter);

    //--- Project
    projectLay->setSpacing(8);
    projectLay->setContentsMargins(8, 8, 8, 8);
    {
      projectLay->addWidget(m_projectsCB, 0, 0, 1, 3);
      projectLay->addWidget(newProjectButton, 1, 0);
      projectLay->addWidget(openProjectButton, 1, 1);
      projectLay->addWidget(exploreProjectButton, 1, 2);
    }
    m_projectBox->setLayout(projectLay);
    guiLay->addWidget(m_projectBox, 1, 0, 1, 1, Qt::AlignCenter);

    //--- Existing scenes
    m_scenesTab->addTab(m_existingList, tr("Open Existing Scene"));

    //--- New scene
    newSceneLay->setContentsMargins(8, 8, 8, 8);
    newSceneLay->setVerticalSpacing(8);
    newSceneLay->setHorizontalSpacing(8);
    {
      // Scene Name
      newSceneLay->addWidget(m_sceneNameLabel, 0, 0,
                             Qt::AlignRight | Qt::AlignVCenter);
      newSceneLay->addWidget(m_nameFld, 0, 1, 1, 3);

      // Save In
      newSceneLay->addWidget(new QLabel(tr("Save In:")), 1, 0,
                             Qt::AlignRight | Qt::AlignVCenter);
      newSceneLay->addWidget(m_pathFld, 1, 1, 1, 3);
      newSceneLay->addWidget(new QLabel(tr("Camera Size:")), 2, 0,
                             Qt::AlignRight | Qt::AlignVCenter);
      QHBoxLayout *resListLay = new QHBoxLayout();
      resListLay->setSpacing(3);
      resListLay->setContentsMargins(1, 1, 1, 1);
      {
        resListLay->addWidget(m_presetCombo, 1);
        resListLay->addWidget(m_addPresetBtn, 0);
        resListLay->addWidget(m_removePresetBtn, 0);
      }
      newSceneLay->addLayout(resListLay, 2, 1, 1, 3, Qt::AlignLeft);

      // Width - Height
      newSceneLay->addWidget(m_widthLabel, 3, 0,
                             Qt::AlignRight | Qt::AlignVCenter);
      newSceneLay->addWidget(m_widthFld, 3, 1);
      newSceneLay->addWidget(m_heightLabel, 3, 2,
                             Qt::AlignRight | Qt::AlignVCenter);
      newSceneLay->addWidget(m_heightFld, 3, 3);

      newSceneLay->addWidget(m_resTextLabel, 4, 0, 1, 1, Qt::AlignRight);
      newSceneLay->addWidget(m_resXFld, 4, 1);
      newSceneLay->addWidget(m_resXLabel, 4, 2, 1, 1, Qt::AlignCenter);
      newSceneLay->addWidget(m_resYFld, 4, 3);
      newSceneLay->addWidget(new QLabel(tr("Units:")), 5, 0,
                             Qt::AlignRight | Qt::AlignVCenter);
      newSceneLay->addWidget(m_unitsCB, 5, 1, 1, 1);
      newSceneLay->addWidget(m_dpiLabel, 5, 2,
                             Qt::AlignRight | Qt::AlignVCenter);
      newSceneLay->addWidget(m_dpiFld, 5, 3, 1, 1);
      newSceneLay->addWidget(m_fpsLabel, 6, 0,
                             Qt::AlignRight | Qt::AlignVCenter);
      newSceneLay->addWidget(m_fpsFld, 6, 1, 1, 1);
      newSceneLay->addWidget(createButton, 7, 1, 1, 3, Qt::AlignLeft);
    }
    newSceneWidget->setLayout(newSceneLay);
    m_scenesTab->addTab(newSceneWidget, tr("Create a New Scene"));

    guiLay->addWidget(m_scenesTab, 2, 0, 4, 1, Qt::AlignTop);

    //--- Recent scenes
    m_recentSceneLay->setContentsMargins(5, 5, 5, 5);
    m_recentSceneLay->setSpacing(2);
    {
      // Recent Scene List
      m_recentBox->setLayout(m_recentSceneLay);
      guiLay->addWidget(m_recentBox, 1, 1, 4, 1,
                        Qt::AlignTop | Qt::AlignHCenter);
      guiLay->addWidget(loadOtherSceneButton, 5, 1, 1, 1, Qt::AlignRight);
    }
    m_topLayout->addLayout(guiLay, 0);
  }

  auto *cadmiumBox = new QGroupBox(tr("Cadmium Assisted Paint"), this);
  auto *cadmiumLayout = new QVBoxLayout(cadmiumBox);
  cadmiumLayout->addWidget(new CadmiumSettingsWidget(cadmiumBox, true));
  m_topLayout->addWidget(cadmiumBox);

  m_buttonLayout->setContentsMargins(0, 0, 0, 0);
  m_buttonLayout->setSpacing(10);
  {
    m_buttonLayout->addWidget(m_showAtStartCB, Qt::AlignLeft);
    m_buttonLayout->addStretch();
    m_buttonLayout->addWidget(m_autoSaveOnCB);
    m_buttonLayout->addWidget(m_autoSaveTimeFld);
    QLabel *minutesLabel = new QLabel(tr("Minutes"), this);
    minutesLabel->setStyleSheet("QLabel{ background-color: none; }");
    m_buttonLayout->addWidget(minutesLabel);
  }

  TApp *app                 = TApp::instance();
  TSceneHandle *sceneHandle = app->getCurrentScene();

  //---- signal-slot connections
  // Using modern Qt connection syntax
  connect(sceneHandle, &TSceneHandle::sceneChanged, this,
          &StartupPopup::onSceneChanged);
  connect(sceneHandle, &TSceneHandle::sceneSwitched, this,
          &StartupPopup::onSceneChanged);
  connect(newProjectButton, &QPushButton::clicked, this,
          &StartupPopup::onNewProjectButtonPressed);
  connect(openProjectButton, &QPushButton::clicked, this,
          &StartupPopup::onOpenProjectButtonPressed);
  connect(exploreProjectButton, &QPushButton::clicked, this,
          &StartupPopup::onExploreProjectButtonPressed);
  connect(loadOtherSceneButton, &QPushButton::clicked, this,
          &StartupPopup::onLoadSceneButtonPressed);
  connect(m_projectsCB, QOverload<int>::of(&QComboBox::currentIndexChanged),
          this, &StartupPopup::onProjectChanged);
  connect(createButton, &QPushButton::clicked, this,
          &StartupPopup::onCreateButton);
  connect(m_showAtStartCB, &QCheckBox::stateChanged, this,
          &StartupPopup::onShowAtStartChanged);
  connect(m_widthFld, &MeasuredDoubleLineEdit::valueChanged, this,
          &StartupPopup::updateResolution);
  connect(m_heightFld, &MeasuredDoubleLineEdit::valueChanged, this,
          &StartupPopup::updateResolution);
  connect(m_resXFld, &DoubleLineEdit::valueChanged, this,
          &StartupPopup::updateSize);
  connect(m_resYFld, &DoubleLineEdit::valueChanged, this,
          &StartupPopup::updateSize);
  connect(m_dpiFld, &DoubleLineEdit::editingFinished, this,
          &StartupPopup::onDpiChanged);
  connect(m_presetCombo, QOverload<int>::of(&QComboBox::activated), this,
          [this](int index) {
            if (index < 0) return;
            onPresetSelected(m_presetCombo->itemText(index));
          });
  connect(m_addPresetBtn, &QPushButton::clicked, this,
          &StartupPopup::addPreset);
  connect(m_unitsCB, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          &StartupPopup::onCameraUnitChanged);
  connect(m_removePresetBtn, &QPushButton::clicked, this,
          &StartupPopup::removePreset);
  connect(m_nameFld, &LineEdit::returnPressedNow, this,
          [createButton]() { createButton->animateClick(); });
  connect(m_autoSaveOnCB, &QCheckBox::stateChanged, this,
          &StartupPopup::onAutoSaveOnChanged);
  connect(m_autoSaveTimeFld, &IntLineEdit::editingFinished, this,
          &StartupPopup::onAutoSaveTimeChanged);
  connect(m_existingList, &StartupScenesList::itemClicked, this,
          &StartupPopup::onExistingSceneClicked);
  UiTranslations::onLanguageChanged(this, [this]() {
    QSignalBlocker tabsBlocker(m_scenesTab);
    m_scenesTab->setTabText(0, tr("Open Existing Scene"));
    m_scenesTab->setTabText(1, tr("Create a New Scene"));
    QSignalBlocker listBlocker(m_existingList);
    const int horizontal = m_existingList->horizontalScrollBar()->value();
    const int vertical   = m_existingList->verticalScrollBar()->value();
    for (int row = 0; row < m_existingList->count(); ++row) {
      QListWidgetItem *item = m_existingList->item(row);
      if (item->data(Qt::UserRole).toString() == ":") {
        item->setText(tr("New Scene"));
        item->setToolTip(tr("New Scene"));
      }
    }
    m_existingList->doItemsLayout();
    m_existingList->horizontalScrollBar()->setValue(horizontal);
    m_existingList->verticalScrollBar()->setValue(vertical);
  });
}

//-----------------------------------------------------------------------------

void StartupPopup::showEvent(QShowEvent *) {
  loadPresetList();
  resetProjectCB();
  m_nameFld->setFocus();
  TDimensionD cameraSize = TApp::instance()
                               ->getCurrentScene()
                               ->getScene()
                               ->getCurrentCamera()
                               ->getSize();
  TDimension cameraRes = TApp::instance()
                             ->getCurrentScene()
                             ->getScene()
                             ->getCurrentCamera()
                             ->getRes();
  double fps = TApp::instance()
                   ->getCurrentScene()
                   ->getScene()
                   ->getProperties()
                   ->getOutputProperties()
                   ->getFrameRate();
  m_widthFld->setValue(cameraSize.lx);
  m_heightFld->setValue(cameraSize.ly);
  if (Preferences::instance()->getCameraUnits() == "pixel") {
    m_widthFld->setDecimals(0);
    m_heightFld->setDecimals(0);
    m_resTextLabel->hide();
    m_resXFld->hide();
    m_resYFld->hide();
    m_resXLabel->hide();
    m_dpiFld->hide();
    m_dpiLabel->hide();
  } else {
    m_widthFld->setDecimals(4);
    m_heightFld->setDecimals(4);
    m_resXFld->show();
    m_resYFld->show();
    m_resXLabel->show();
    m_resTextLabel->show();
    m_dpiFld->show();
    m_dpiLabel->show();
  }

  m_fpsFld->setValue(fps);
  m_unitsCB->setCurrentText(Preferences::instance()->getCameraUnits());
  m_dpi  = cameraRes.lx / cameraSize.lx;
  m_xRes = cameraRes.lx;
  m_yRes = cameraRes.ly;
  m_resXFld->setValue(m_xRes);
  m_resYFld->setValue(m_yRes);
  m_resXFld->setDecimals(0);
  m_resYFld->setDecimals(0);
  m_dpiFld->setValue(m_dpi);

  int boxWidth  = m_scenesTab->width();
  int boxHeight = m_scenesTab->height();
  m_scenesTab->setFixedWidth(boxWidth);
  m_projectBox->setFixedWidth(boxWidth);
  m_recentBox->setMinimumHeight(boxHeight);
  m_autoSaveOnCB->setChecked(Preferences::instance()->isAutosaveEnabled());
  m_autoSaveTimeFld->setEnabled(m_autoSaveOnCB->isChecked());
  m_autoSaveTimeFld->setValue(Preferences::instance()->getAutosavePeriod());
  // Update recent scenes
  // Clear items if they exist first
  refreshRecentScenes();
  refreshExistingScenes();
  // Center window
  QScreen *screen =
      QGuiApplication::screenAt(TApp::instance()->getMainWindow()->pos());
  if (!screen) {
    screen = QGuiApplication::primaryScreen();
  }
  QPoint activeMonitorCenter     = screen->availableGeometry().center();
  QPoint thisPopupCenter         = this->rect().center();
  QPoint centeredOnActiveMonitor = activeMonitorCenter - thisPopupCenter;
  this->move(centeredOnActiveMonitor);
}

//-----------------------------------------------------------------------------

void StartupPopup::refreshRecentScenes() {
  removeAll(m_recentSceneLay);

  m_sceneNames.clear();
  m_sceneNames = RecentFiles::instance()->getFilesNameList(RecentFiles::Scene);
  m_recentNamesLabels.clear();
  m_recentNamesLabels = QVector<StartupLabel *>(m_sceneNames.count());

  if (m_sceneNames.count() <= 0) {
    m_recentSceneLay->addWidget(new QLabel(tr("No Recent Scenes"), this), 1,
                                Qt::AlignTop);
  } else {
    int i = 0;
    for (QString name : m_sceneNames) {
      if (i > 9) break;  // Box can hold 10 scenes
      QString fileName =
          name.remove(0, name.indexOf(" ") + 1);  // Remove "#. " prefix
      QString projectName = RecentFiles::instance()->getFileProject(fileName);
      QString justName = QString::fromStdString(TFilePath(fileName).getName()) +
                         (projectName != "-" ? " [" + projectName + "]" : "");
      m_recentNamesLabels[i] = new StartupLabel(justName, this, i);
      m_recentNamesLabels[i]->setToolTip(fileName);
      m_recentSceneLay->addWidget(m_recentNamesLabels[i], 0, Qt::AlignTop);
      i++;
    }
  }
  for (int i = 0;
       i < m_recentNamesLabels.count() && i < RECENT_SCENES_MAX_COUNT; i++) {
    connect(m_recentNamesLabels[i], &StartupLabel::wasClicked, this,
            &StartupPopup::onRecentSceneClicked);
  }
  m_recentSceneLay->addStretch(1);
}

//-----------------------------------------------------------------------------

void StartupPopup::refreshExistingScenes() {
  const auto project = TProjectManager::instance()->getCurrentProject();
  m_existingList->setSceneFolder(project->getScenesPath().getQString(),
                                 RecentFiles::instance()->m_recentScenes);
}

//-----------------------------------------------------------------------------

void StartupPopup::onExistingSceneClicked(int index) {
  QString path = m_existingList->getPath(index);
  if (path == ":") {
    m_scenesTab->setCurrentIndex(1);
    m_nameFld->setFocus();
  } else {
    IoCmd::loadScene(TFilePath(path.toStdWString()), true, true);
    hide();
  }
}

//-----------------------------------------------------------------------------

void StartupPopup::onCreateButton() {
  if (m_nameFld->text().trimmed() == "") {
    DVGui::warning(tr("The name cannot be empty."));
    m_nameFld->setFocus();
    return;
  }
  if (m_widthFld->getValue() <= 0) {
    DVGui::warning(tr("The width must be greater than zero."));
    m_widthFld->setFocus();
    return;
  }
  if (m_heightFld->getValue() <= 0) {
    DVGui::warning(tr("The height must be greater than zero."));
    m_heightFld->setFocus();
    return;
  }
  if (m_fpsFld->getValue() < 1) {
    DVGui::warning(tr("The frame rate must be 1 or more."));
    m_fpsFld->setFocus();
    return;
  }

  TFilePath scenePath =
      TFilePath(m_pathFld->getPath()) +
      TFilePath(m_nameFld->text().trimmed().toStdWString() + L".tnz");

  if (!TSystem::doesExistFileOrLevel(TFilePath(m_pathFld->getPath()))) {
    QString question;
    question = QObject::tr(
        "The chosen folder path does not exist."
        "\nDo you want to create it?");
    int ret = DVGui::MsgBox(question, QObject::tr("Create"),
                            QObject::tr("Cancel"), 0);
    if (ret == 0 || ret == 2) {
      m_pathFld->setFocus();
      return;
    }
    if (!TSystem::touchParentDir(scenePath)) {
      DVGui::warning(tr("Failed to create the folder."));
      m_pathFld->setFocus();
      return;
    }
  } else if (TSystem::doesExistFileOrLevel(scenePath)) {
    QString question;
    question = QObject::tr(
        "The file name already exists."
        "\nDo you want to overwrite it?");
    int ret = DVGui::MsgBox(question, QObject::tr("Yes"), QObject::tr("No"), 0);
    if (ret == 0 || ret == 2) {
      // No (or closed message box window)
      return;
    }
  }
  CommandManager::instance()->execute(MI_NewScene);
  TApp::instance()->getCurrentScene()->getScene()->setScenePath(scenePath);
  TDimensionD size =
      TDimensionD(m_widthFld->getValue(), m_heightFld->getValue());
  TDimension res = TDimension(m_xRes, m_yRes);
  double fps     = m_fpsFld->getValue();
  TApp::instance()
      ->getCurrentScene()
      ->getScene()
      ->getProperties()
      ->getOutputProperties()
      ->setFrameRate(fps);
  TApp::instance()->getCurrentScene()->getScene()->getCurrentCamera()->setSize(
      size);
  TApp::instance()->getCurrentScene()->getScene()->getCurrentCamera()->setRes(
      res);
  // Save the scene right away
  IoCmd::saveScene();
  // This makes sure the scene viewers update to the right fps
  TApp::instance()->getCurrentScene()->notifySceneSwitched();
  TApp::instance()->getCurrentScene()->notifyNameSceneChange();

  hide();
}

//-----------------------------------------------------------------------------

void StartupPopup::resetProjectCB() {
  const QSignalBlocker block(m_projectsCB);
  const auto project = TProjectManager::instance()->getCurrentProject();
  m_projectsLoaded   = false;
  m_projectPaths     = {project->getProjectPath()};
  m_projectsCB->clear();
  m_projectsCB->addItem(QString::fromStdString(project->getName().getName()));
  m_projectsCB->setToolTip(project->getProjectFolder().getQString());
  m_pathFld->setPath(TApp::instance()
                         ->getCurrentScene()
                         ->getScene()
                         ->getProject()
                         ->getScenesPath()
                         .getQString());
}

void StartupPopup::updateProjectCB() {
  if (m_projectsLoaded) return;
  auto* pm = TProjectManager::instance();
  std::vector<TFilePath> prjRoots;
  TFilePath sandboxFl;
  try {
    // getProjectRoots may try to create a missing folder on an offline drive.
    pm->getProjectRoots(prjRoots);
    sandboxFl = pm->getSandboxProjectFolder();
  } catch (const TSystemException&) {
    // Keep the current selection. A later interaction can retry discovery.
    return;
  }
  const QSignalBlocker block(m_projectsCB);
  m_projectPaths.clear();
  m_projectsCB->clear();

  TFilePath sandboxFp = sandboxFl + "sandbox_otprj.xml";
  m_projectPaths.push_back(sandboxFp);
  m_projectsCB->addItem("sandbox");

  int idx = 0;
  m_projectsCB->setItemData(idx++, sandboxFl.getQString(), Qt::ToolTipRole);

  for (const auto& root : prjRoots) {
    TFilePathSet fps;
    try {
      TSystem::readDirectory_Dir_ReadExe(fps, root);
    } catch (const TSystemException&) {
      continue;
    }

    TFilePathSet::iterator it;
    for (it = fps.begin(); it != fps.end(); ++it) {
      // Project lookup can search a directory for several legacy suffixes.
      // Reuse the same result for the existence check, path and display name.
      const TFilePath path = pm->projectFolderToProjectPath(*it);
      if (!TFileStatus(path).doesExist()) continue;
      m_projectPaths.push_back(path);
      const TFilePath name = pm->projectPathToProjectName(path);
      m_projectsCB->addItem(QString::fromStdString(name.getName()));
      m_projectsCB->setItemData(idx++, it->getQString(), Qt::ToolTipRole);
    }
  }
  // Add in project of current project if outside known Project root folders
  auto currentProject        = pm->getCurrentProject();
  TFilePath currentProjectFP = currentProject->getProjectPath();
  if (m_projectPaths.indexOf(currentProjectFP) == -1) {
    m_projectPaths.push_back(currentProjectFP);
    m_projectsCB->addItem(
        QString::fromStdString(currentProject->getName().getName()));
  }
  const int index = m_projectPaths.indexOf(pm->getCurrentProjectPath());
  if (index >= 0) m_projectsCB->setCurrentIndex(index);

  m_projectsLoaded = true;
}

//-----------------------------------------------------------------------------

void StartupPopup::onProjectChanged(int index) {
  if (index < 0 || index >= m_projectPaths.size()) return;
  TFilePath projectFp = m_projectPaths[index];

  TProjectManager *pm = TProjectManager::instance();
  pm->setCurrentProjectPath(projectFp);

  auto currentProject = pm->getCurrentProject();

  // In case the project file was upgraded to current version, save it now
  if (currentProject->getProjectPath() != projectFp) {
    m_projectPaths[index] = currentProject->getProjectPath();
    currentProject->save();
  }

  setupProjectChange();
}

//-----------------------------------------------------------------------------

void StartupPopup::setupProjectChange() {
  auto currentProject = TProjectManager::instance()->getCurrentProject();

  IoCmd::newScene();
  m_pathFld->setPath(TApp::instance()
                         ->getCurrentScene()
                         ->getScene()
                         ->getProject()
                         ->getScenesPath()
                         .getQString());
  m_fpsFld->setValue(TApp::instance()
                         ->getCurrentScene()
                         ->getScene()
                         ->getProperties()
                         ->getOutputProperties()
                         ->getFrameRate());
  TDimension res = TApp::instance()
                       ->getCurrentScene()
                       ->getScene()
                       ->getCurrentCamera()
                       ->getRes();
  m_xRes = res.lx;
  m_yRes = res.ly;
  m_resXFld->setValue(m_xRes);
  m_resYFld->setValue(m_yRes);
  TDimensionD size = TApp::instance()
                         ->getCurrentScene()
                         ->getScene()
                         ->getCurrentCamera()
                         ->getSize();
  m_widthFld->setValue(size.lx);
  m_heightFld->setValue(size.ly);
  m_dpi = m_xRes / size.lx;
  m_dpiFld->setValue(m_dpi);
}

//-----------------------------------------------------------------------------

void StartupPopup::loadPresetList() {
  m_presetCombo->clear();
  m_presetCombo->addItem("...");
  m_presetListFile = ToonzFolder::getReslistPath(false).getQString();
  QFile file(m_presetListFile);
  if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    QTextStream in(&file);
    while (!in.atEnd()) {
      QString line = in.readLine().trimmed();
      if (line != "") m_presetCombo->addItem(line);
    }
  }
  m_presetCombo->setCurrentIndex(0);
}

//-----------------------------------------------------------------------------

void StartupPopup::savePresetList() {
  QFile file(m_presetListFile);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return;
  QTextStream out(&file);
  int n = m_presetCombo->count();
  for (int i = 1; i < n; i++) out << m_presetCombo->itemText(i) << "\n";
}

//-----------------------------------------------------------------------------

void StartupPopup::addPreset() {
  int xRes  = (int)(m_widthFld->getValue() * m_dpi);
  int yRes  = (int)(m_heightFld->getValue() * m_dpi);
  double lx = m_widthFld->getValue();
  double ly = m_heightFld->getValue();
  double ar = m_widthFld->getValue() / m_heightFld->getValue();

  QString presetString;
  presetString = QString::number(xRes) + "x" + QString::number(yRes) + ", " +
                 removeZeros(QString::number(lx)) + "x" +
                 removeZeros(QString::number(ly)) + ", " +
                 aspectRatioValueToString(ar);

  bool ok;
  QString qs;
  while (1) {
    qs = DVGui::getText(tr("Preset name"),
                        tr("Enter the name for %1").arg(presetString), "", &ok);

    if (!ok) return;

    if (qs.indexOf(",") != -1)
      QMessageBox::warning(this, tr("Error : Preset Name is Invalid"),
                           tr("The preset name must not use ','(comma)."));
    else
      break;
  }

  int oldn = m_presetCombo->count();
  m_presetCombo->addItem(qs + "," + presetString);
  int newn = m_presetCombo->count();
  m_presetCombo->blockSignals(true);
  m_presetCombo->setCurrentIndex(m_presetCombo->count() - 1);
  m_presetCombo->blockSignals(false);

  savePresetList();
}

//-----------------------------------------------------------------------------

void StartupPopup::removePreset() {
  int index = m_presetCombo->currentIndex();
  if (index <= 0) return;

  // Confirmation dialog
  int ret = DVGui::MsgBox(QObject::tr("Deleting \"%1\".\nAre you sure?")
                              .arg(m_presetCombo->currentText()),
                          QObject::tr("Delete"), QObject::tr("Cancel"));
  if (ret == 0 || ret == 2) return;

  m_presetCombo->removeItem(index);
  m_presetCombo->setCurrentIndex(0);
  savePresetList();
}

//-----------------------------------------------------------------------------

void StartupPopup::onPresetSelected(const QString &str) {
  if (str == custom || str.isEmpty()) return;
  QString name, arStr;
  int xres = 0, yres = 0;
  double fx = -1.0, fy = -1.0;
  QString xoffset = "", yoffset = "";
  double ar;

  if (parsePresetString(str, name, xres, yres, fx, fy, xoffset, yoffset, ar,
                        false)) {
    m_xRes = xres;
    m_yRes = yres;
    // The current solution is to preserve the DPI so that scenes are less
    // likely to become incompatible with pixels only mode in the future
    // Commented below is the default behavior of the camera settings widget
    // m_widthFld->setValue(m_heightFld->getValue() * ar);
    // m_dpiFld->setValue(m_xRes / m_widthFld->getValue());

    // Here is the system that preserves dpi
    m_widthFld->setValue((double)xres / (double)m_dpi);
    m_heightFld->setValue((double)yres / (double)m_dpi);
    if (Preferences::instance()->getPixelsOnly()) {
      m_widthFld->setValue((double)xres / Stage::standardDpi);
      m_heightFld->setValue((double)yres / Stage::standardDpi);
      m_dpiFld->setValue(Stage::standardDpi);
    }
    m_resXFld->setValue(m_xRes);
    m_resYFld->setValue(m_yRes);
  } else {
    QMessageBox::warning(
        this, tr("Bad camera preset"),
        tr("'%1' doesn't seem to be a well formed camera preset. \n"
           "Possibly the preset file has been corrupted")
            .arg(str));
  }
}

//--------------------------------------------------------------------------

bool StartupPopup::parsePresetString(const QString &str, QString &name,
                                     int &xres, int &yres, double &fx,
                                     double &fy, QString &xoffset,
                                     QString &yoffset, double &ar,
                                     bool forCleanup) {
  /*
  Parsing preset string with QString::split().
  !NOTE! fx/fy (camera size in inch) and xoffset/yoffset (camera offset used in
  cleanup camera) are optional,
  in order to keep compatibility with default (Harlequin's) reslist.txt
  */

  // Migration to Qt::SkipEmptyParts (no change needed for Qt 5.15)
  QStringList tokens = str.split(",", Qt::SkipEmptyParts);

  if (!(tokens.count() == 3 ||
        (!forCleanup && tokens.count() == 4) || /*- with "fx x fy" token -*/
        (forCleanup &&
         tokens.count() ==
             6))) /*- with "fx x fy", xoffset and yoffset tokens -*/
    return false;
  /*- name -*/
  name = tokens[0];

  /*- xres, yres  (like:  1024x768) -*/
  QStringList values = tokens[1].split("x");
  if (values.count() != 2) return false;
  bool ok;
  xres = values[0].toInt(&ok);
  if (!ok) return false;
  yres = values[1].toInt(&ok);
  if (!ok) return false;

  if (tokens.count() >= 4) {
    /*- fx, fy -*/
    values = tokens[2].split("x");
    if (values.count() != 2) return false;
    fx = values[0].toDouble(&ok);
    if (!ok) return false;
    fy = values[1].toDouble(&ok);
    if (!ok) return false;

    /*- xoffset, yoffset -*/
    if (forCleanup) {
      xoffset = tokens[3];
      yoffset = tokens[4];
      /*- remove single space -*/
      if (xoffset.startsWith(' ')) xoffset.remove(0, 1);
      if (yoffset.startsWith(' ')) yoffset.remove(0, 1);
    }
  }

  /*- AR -*/
  ar = aspectRatioStringToValue(tokens.last());

  return true;
}

//-----------------------------------------------------------------------------

double StartupPopup::aspectRatioStringToValue(const QString &s) {
  if (s == "") {
    return 1;
  }
  int i = s.indexOf("/");
  if (i <= 0 || i + 1 >= s.length()) return s.toDouble();
  int num = s.left(i).toInt();
  int den = s.mid(i + 1).toInt();
  if (den <= 0) den = 1;
  return (double)num / (double)den;
}

//-----------------------------------------------------------------------------

// A/R : value => string (e.g. '4/3' or '1.23')
QString StartupPopup::aspectRatioValueToString(double value, int width,
                                               int height) {
  double v = value;

  if (width != 0 && height != 0) {
    if (areAlmostEqual(value, (double)width / (double)height, 1e-3))
      return QString("%1/%2").arg(width).arg(height);
  }

  double iv = tround(v);
  if (fabs(iv - v) > 0.01) {
    for (int d = 2; d < 20; d++) {
      int n = tround(v * d);
      if (fabs(n - v * d) <= 0.01)
        return QString::number(n) + "/" + QString::number(d);
    }
    return QString::number(value, 'f', 5);
  } else {
    return QString::number((int)iv);
  }
}

//-----------------------------------------------------------------------------

void StartupPopup::onNewProjectButtonPressed() {
  CommandManager::instance()->execute(MI_NewProject);
}

//-----------------------------------------------------------------------------

void StartupPopup::onOpenProjectButtonPressed() {
  TProjectManager *pm = TProjectManager::instance();

  FileField::BrowserPopupController *bpc =
      FileField::getBrowserPopupController();
  if (!bpc) return;

  QString directory;
  TFilePath cfp = pm->getCurrentProject()->getProjectFolder();
  bpc->openPopup(QStringList(), true, cfp.getQString(), this);
  if (bpc->isExecute()) directory = bpc->getPath(false);

  if (!directory.isEmpty()) {
    TFilePath fp(directory);
    TFilePath pfp = pm->projectFolderToProjectPath(fp);

    if (TSystem::doesExistFileOrLevel(pfp))
      pm->setCurrentProjectPath(pfp);
    else
      pm->setCurrentProjectPath(fp);

    setupProjectChange();
    resetProjectCB();
    refreshExistingScenes();
  }
}

//-----------------------------------------------------------------------------

void StartupPopup::onExploreProjectButtonPressed() {
  TProjectManager *pm = TProjectManager::instance();
  TFilePath cfp       = pm->getCurrentProject()->getProjectFolder();

  QDesktopServices::openUrl(QUrl("file:///" + cfp.getQString()));
}

//-----------------------------------------------------------------------------

void StartupPopup::onSceneChanged() {
  // The dialog is reused. Its next showEvent will pick up any changes.
  if (!isVisible()) return;
  // Close the box if a recent scene has been selected
  if (!TApp::instance()->getCurrentScene()->getScene()->isUntitled()) {
    hide();
  } else {
    resetProjectCB();
    refreshExistingScenes();
  }
}

//-----------------------------------------------------------------------------

void StartupPopup::onDpiChanged() {
  if (Preferences::instance()->getPixelsOnly()) {
    m_dpi = Stage::standardDpi;
    m_dpiFld->setValue(Stage::standardDpi);
    updateResolution();
  } else {
    m_dpi = m_dpiFld->getValue();
    updateResolution();
  }
}

//-----------------------------------------------------------------------------

void StartupPopup::onLoadSceneButtonPressed() {
  CommandManager::instance()->execute(MI_LoadScene);
}

//-----------------------------------------------------------------------------

void StartupPopup::onRecentSceneClicked(int index) {
  if (index < 0) return;
  QString path =
      RecentFiles::instance()->getFilePath(index, RecentFiles::Scene);
  if (!TSystem::doesExistFileOrLevel(TFilePath(path.toStdWString()))) {
    RecentFiles::instance()->removeFilePath(index, RecentFiles::Scene);
    RecentFiles::instance()->refreshRecentFilesMenu(RecentFiles::Scene);
    for (int i = 0;
         i < m_recentNamesLabels.count() && i < RECENT_SCENES_MAX_COUNT; i++) {
      disconnect(m_recentNamesLabels[i], nullptr, nullptr, nullptr);
    }
    QString msg = QObject::tr("The selected scene could not be found.");
    DVGui::warning(msg);
    refreshRecentScenes();
  } else {
    if (RecentFiles::instance()->getFileProject(index) != "-") {
      QString projectName = RecentFiles::instance()->getFileProject(index);
      if (projectName != m_projectsCB->currentText()) updateProjectCB();
      int projectIndex = m_projectsCB->findText(projectName);
      if (projectIndex >= 0) {
        TFilePath projectFp = m_projectPaths[projectIndex];
        TProjectManager::instance()->setCurrentProjectPath(projectFp);
      }
    }
    IoCmd::loadScene(TFilePath(path.toStdWString()), false, true);
    QString origProjectName = RecentFiles::instance()->getFileProject(index);
    QString projectName     = QString::fromStdString(TApp::instance()
                                                         ->getCurrentScene()
                                                         ->getScene()
                                                         ->getProject()
                                                         ->getName()
                                                         .getName());
    if (origProjectName == "-" || origProjectName != projectName) {
      QString fileName =
          RecentFiles::instance()->getFilePath(index, RecentFiles::Scene);
      RecentFiles::instance()->removeFilePath(index, RecentFiles::Scene);
      RecentFiles::instance()->addFilePath(fileName, RecentFiles::Scene,
                                           projectName);
    } else
      RecentFiles::instance()->moveFilePath(index, 0, RecentFiles::Scene);
    RecentFiles::instance()->refreshRecentFilesMenu(RecentFiles::Scene);
    hide();
  }
}

//-----------------------------------------------------------------------------

void StartupPopup::onCameraUnitChanged(int index) {
  Preferences *pref = Preferences::instance();
  QStringList type;
  // Preference value should not be translated
  type << "pixel" << "cm" << "mm" << "inch" << "field";

  double width  = m_widthFld->getValue();
  double height = m_heightFld->getValue();
  if (index != 0) {
    pref->setValue(pixelsOnly, false);
    pref->setValue(cameraUnits, type[index]);
    m_widthFld->setDecimals(4);
    m_heightFld->setDecimals(4);
    m_resTextLabel->show();
    m_resXFld->show();
    m_resYFld->show();
    m_resXLabel->show();
    m_dpiFld->show();
    m_dpiLabel->show();
    m_widthFld->setMeasure("camera.lx");
    m_heightFld->setMeasure("camera.ly");
    m_widthFld->setValue(width);
    m_heightFld->setValue(height);
  } else {
    pref->setValue(pixelsOnly, true);
    pref->setValue(linearUnits, "pixel");
    pref->setValue(cameraUnits, "pixel");
    m_widthFld->setDecimals(0);
    m_heightFld->setDecimals(0);
    m_resTextLabel->hide();
    m_resXFld->hide();
    m_resYFld->hide();
    m_resXLabel->hide();
    m_dpiFld->hide();
    m_dpiLabel->hide();
    m_dpiFld->setValue(Stage::standardDpi);
    m_widthFld->setMeasure("camera.lx");
    m_heightFld->setMeasure("camera.ly");
    m_widthFld->setValue(m_xRes / Stage::standardDpi);
    m_heightFld->setValue(m_yRes / Stage::standardDpi);
  }
}

//-----------------------------------------------------------------------------

void StartupPopup::onShowAtStartChanged(int index) {
  Preferences::instance()->setValue(startupPopupEnabled, index == Qt::Checked);
}

//-----------------------------------------------------------------------------

void StartupPopup::onAutoSaveOnChanged(int index) {
  Preferences::instance()->setValue(autosaveEnabled, index == Qt::Checked);
  m_autoSaveTimeFld->setEnabled(index);
}

//-----------------------------------------------------------------------------

void StartupPopup::onAutoSaveTimeChanged() {
  Preferences::instance()->setValue(autosavePeriod,
                                    m_autoSaveTimeFld->getValue());
}

//-----------------------------------------------------------------------------

void StartupPopup::updateResolution() {
  if (Preferences::instance()->getPixelsOnly()) {
    if (m_dpiFld->getValue() != Stage::standardDpi) {
      m_dpiFld->setValue(Stage::standardDpi);
    }
    m_xRes = m_widthFld->getValue() * Stage::standardDpi;
    m_yRes = m_heightFld->getValue() * Stage::standardDpi;
    m_resXFld->setValue(m_xRes);
    m_resYFld->setValue(m_yRes);
  } else {
    m_xRes = m_widthFld->getValue() * m_dpi;
    m_yRes = m_heightFld->getValue() * m_dpi;
    m_resXFld->setValue(m_xRes);
    m_resYFld->setValue(m_yRes);
  }
  m_presetCombo->setCurrentIndex(0);
}

//-----------------------------------------------------------------------------

void StartupPopup::updateSize() {
  m_xRes = m_resXFld->getValue();
  m_yRes = m_resYFld->getValue();
  if (Preferences::instance()->getPixelsOnly()) {
    if (m_dpiFld->getValue() != Stage::standardDpi) {
      m_dpiFld->setValue(Stage::standardDpi);
    }
    m_widthFld->setValue((double)m_xRes / Stage::standardDpi);
    m_heightFld->setValue((double)m_yRes / Stage::standardDpi);
  } else {
    m_widthFld->setValue((double)m_xRes / m_dpi);
    m_heightFld->setValue((double)m_yRes / m_dpi);
  }
  m_presetCombo->setCurrentIndex(0);
}

//-----------------------------------------------------------------------------

StartupLabel::StartupLabel(const QString &text, QWidget *parent, int index)
    : QLabel(parent), m_index(index) {
  setText(text);
  setObjectName("StartupLabel");
}

StartupLabel::~StartupLabel() {}

void StartupLabel::mousePressEvent(QMouseEvent *event) {
  m_text              = text();
  std::string strText = m_text.toStdString();
  emit wasClicked(m_index);
}

//-----------------------------------------------------------------------------

StartupScenesList::StartupScenesList(QWidget *parent, const QSize &iconSize)
    : QListWidget(parent), m_iconSize(iconSize) {
  setObjectName("StartupScenesList");

  setMovement(QListWidget::Static);
  setFlow(QListView::Flow::LeftToRight);
  setViewMode(QListWidget::IconMode);
  setIconSize(m_iconSize);
  setUniformItemSizes(true);
  setItemDelegate(new ScenePreviewDelegate(this));
  QPixmap placeholder(m_iconSize);
  placeholder.fill(Qt::white);
  m_placeholder = QIcon(placeholder);
  setMouseTracking(true);
  horizontalScrollBar()->setCursor(Qt::ArrowCursor);
  verticalScrollBar()->setCursor(Qt::ArrowCursor);

  // Modern Qt connection
  connect(this, &QListWidget::itemClicked, this,
          &StartupScenesList::onItemClicked);

  clear();
}

StartupScenesList::~StartupScenesList() {}

void StartupScenesList::setSceneFolder(const QString& folder,
                                       const QList<QString>& recent) {
  stopLoading();
  m_folder      = folder;
  m_recentPaths = recent;
  m_scanned     = false;
  m_paths.clear();
  clear();
  // Keep scene creation available even while a network folder is responding.
  addScene(StartupPopup::tr("New Scene"), ":");
  if (isVisible())
    QTimer::singleShot(0, this, &StartupScenesList::startLoading);
}

void StartupScenesList::showEvent(QShowEvent* event) {
  QListWidget::showEvent(event);
  QTimer::singleShot(0, this, &StartupScenesList::startLoading);
}

void StartupScenesList::hideEvent(QHideEvent* event) {
  stopLoading();
  QListWidget::hideEvent(event);
}

void StartupScenesList::stopLoading() {
  m_loader.clear();
  m_previewRows.clear();
  m_loadingPreview = false;
}

void StartupScenesList::startLoading() {
  if (!isVisible() || m_loader || m_folder.isEmpty()) return;

  // A new result channel per folder/show invalidates even queued replies from
  // a previous visit. Pool tasks only hold a weak reference during file I/O.
  m_loader         = QSharedPointer<StartupSceneLoader>(new StartupSceneLoader,
                                                        &QObject::deleteLater);
  const auto token = m_loader.toWeakRef();
  connect(
      m_loader.data(), &StartupSceneLoader::previewReady, this,
      [this, token](int row, const QImage& image) {
        if (!m_loader || token.toStrongRef() != m_loader) return;
        auto* scene = item(row);
        if (!scene || m_previewRows.isEmpty() || m_previewRows.first() != row)
          return;
        scene->setData(Qt::UserRole + 1, true);
        if (!image.isNull()) scene->setIcon(QIcon(createScenePreview(image)));
        m_previewRows.removeFirst();
        m_loadingPreview = false;
        loadNextPreview();
      },
      Qt::QueuedConnection);

  if (m_scanned) {
    if (!m_paths.isEmpty()) appendScenes();
    viewport()->update();
    return;
  }
  connect(
      m_loader.data(), &StartupSceneLoader::scenesReady, this,
      [this, token](const QStringList& paths) {
        if (!m_loader || token.toStrongRef() != m_loader) return;
        m_paths   = paths;
        m_scanned = true;
        appendScenes();
      },
      Qt::QueuedConnection);

  const QString folder = m_folder;
  auto* scan           = QRunnable::create([token, folder] {
    if (token.isNull()) return;
    const QFileInfo info(folder);
    const QString target = info.isSymLink() ? info.symLinkTarget() : folder;
    QStringList paths;
    if (!target.isEmpty()) {
      const QDir dir(target);
      paths = dir.entryList({"*.tnz"}, QDir::Files | QDir::Readable,
                            QDir::Name | QDir::IgnoreCase);
      for (auto& name : paths) {
        if (token.isNull()) return;
        name = QDir::toNativeSeparators(dir.filePath(name));
      }
    }
    if (auto loader = token.toStrongRef()) emit loader->scenesReady(paths);
  });
  QThreadPool::globalInstance()->start(scan, -1);
}

void StartupScenesList::requestPreview(int row) {
  if (!m_loader || !m_scanned || row < 0 || row >= count() ||
      getPath(row) == ":" || item(row)->data(Qt::UserRole + 1).toBool() ||
      m_previewRows.contains(row))
    return;
  m_previewRows.append(row);
  loadNextPreview();
}

void StartupScenesList::loadNextPreview() {
  // Keep only one read in flight. Skip rows scrolled out of view while waiting.
  if (m_loadingPreview || !m_loader) return;
  while (!m_previewRows.isEmpty()) {
    const int row = m_previewRows.first();
    if (!visualItemRect(item(row)).intersects(viewport()->rect())) {
      m_previewRows.removeFirst();
      continue;
    }
    m_loadingPreview     = true;
    const auto token     = m_loader.toWeakRef();
    const TFilePath icon = ToonzScene::getIconPath(TFilePath(getPath(row)));
    const QString path   = icon.getQString();
    const QSize size     = m_iconSize;
    auto* read           = QRunnable::create([token, path, size, row] {
      if (token.isNull()) return;
      QImage image(path);
      if (!image.isNull()) image = image.scaled(size, Qt::KeepAspectRatio);
      if (auto loader = token.toStrongRef())
        emit loader->previewReady(row, image);
    });
    QThreadPool::globalInstance()->start(read, -1);
    return;
  }
}

QPixmap StartupScenesList::createScenePreview(const QImage& image) {
  QPixmap pixmap(m_iconSize);
  pixmap.fill(Qt::white);
  QPainter painter(&pixmap);
  QRect rect = image.rect();
  rect.moveCenter(pixmap.rect().center());
  painter.drawImage(rect.topLeft(), image);
  QPen pen(palette().text().color());
  pen.setStyle(Qt::DotLine);
  painter.setPen(pen);
  painter.drawRect(rect.adjusted(0, 0, -1, -1));
  return pixmap;
}

void StartupScenesList::addScene(const QString &name, const QString &path) {
  QIcon icon = m_placeholder;
  if (path == ":")
    icon = QIcon(createQIcon("new_scene", false)
                     .pixmap(m_iconSize, QIcon::Normal, QIcon::Off));

  QListWidgetItem *lw = new QListWidgetItem(name);
  lw->setData(Qt::UserRole, path);
  lw->setToolTip(name);

  lw->setIcon(icon);
  // Keep the New Scene shortcut last while the scene rows arrive.
  if (path == ":")
    addItem(lw);
  else
    insertItem(count() - 1, lw);
}

void StartupScenesList::appendScenes() {
  // Yield to input between batches on projects with thousands of scenes.
  int row = count() - 1;
  for (int i = 0; i < 64 && row < m_paths.size(); ++i, ++row) {
    const TFilePath fp(m_paths.at(row));
    addScene(QString::fromStdWString(fp.getWideName()), fp.getQString());
  }
  if (row < m_paths.size()) {
    const auto token = m_loader.toWeakRef();
    QTimer::singleShot(0, this, [this, token] {
      if (m_loader && token.toStrongRef() == m_loader) appendScenes();
    });
    return;
  }

  int sceneIndex = 0;
  for (const auto& path : m_recentPaths) {
    const int index = m_paths.indexOf(path);
    if (index < 0) continue;
    sceneIndex = index;
    break;
  }
  m_paths.clear();
  setCurrentItem(item(sceneIndex));
  clearSelection();
}

void StartupScenesList::mouseMoveEvent(QMouseEvent *event) {
  QListWidgetItem *it = itemAt(event->pos());
  if (it)
    setCursor(Qt::PointingHandCursor);
  else
    unsetCursor();
  setCurrentItem(it);
}

void StartupScenesList::leaveEvent(QEvent *event) {
  unsetCursor();
  clearSelection();
}

void StartupScenesList::onItemClicked(QListWidgetItem *item) {
  emit itemClicked(row(item));
}

OpenPopupCommandHandler<StartupPopup> openStartupPopup(MI_StartupPopup);
