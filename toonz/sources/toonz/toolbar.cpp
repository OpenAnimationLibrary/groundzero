

#include "toolbar.h"
#include "toonz/toonzfolders.h"
#include <QApplication>
#include <QFileDialog>
#include <QMenu>
#include <QMessageBox>
#include <QSaveFile>
#include <QSet>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include "tapp.h"
#include "pane.h"
#include "floatingpanelcommand.h"
#include "tools/toolhandle.h"
#include "tools/tool.h"
#include "tools/toolcommandids.h"
#include "toonzqt/menubarcommand.h"
#include "menubarcommandids.h"

#include "toonz/txshleveltypes.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshcell.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/preferences.h"
#include "toonz/tscenehandle.h"

// TnzBase includes
#include "tenv.h"

#include <QPainter>
#include <QAction>
#include <QToolButton>
#include <QVBoxLayout>
#include <QObject>

TEnv::IntVar ShowAllToolsToggle("ShowAllToolsToggle", 1);

namespace {
const struct {
  const char *toolName;
  bool collapsible;
} buttonLayout[] = {{T_Edit, false},
                    {T_Selection, false},
                    {"Separator_1", false},
                    {T_Brush, false},
                    {T_Geometric, false},
                    {T_Type, true},
                    {T_Fill, false},
                    {T_PaintBrush, false},
                    {"Separator_2", false},
                    {T_Eraser, false},
                    {T_HideLine, false},
                    {T_Tape, false},
                    {T_Finger, false},
                    {T_GradientTransform, true},
                    {"Separator_3", false},
                    {T_StylePicker, false},
                    {T_RGBPicker, false},
                    {T_Ruler, false},
                    {T_EditAssistants, false},
                    {"Separator_4", false},
                    {T_ControlPointEditor, false},
                    {T_Pinch, true},
                    {T_Pump, true},
                    {T_Magnet, true},
                    {T_Bender, true},
                    {T_Iron, true},
                    {T_Cutter, true},
                    {T_LassoCutter, true},
                    {"Separator_5", true},
                    {T_Skeleton, true},
                    {T_Tracker, true},
                    {T_Hook, true},
                    {T_Plastic, true},
                    {"Separator_6", false},
                    {T_Zoom, false},
                    {T_Rotate, true},
                    {T_Hand, false},
                    {0, false}};

// A leading '+' marks an expanded-only row. An empty id is a separator.
QStringList factoryRows() {
  QStringList rows;
  for (const auto &entry : buttonLayout) {
    if (!entry.toolName) break;
    QString id = QString::fromLatin1(entry.toolName);
    if (id.startsWith("Separator")) id.clear();
    rows << (entry.collapsible ? "+" + id : id);
  }
  return rows;
}

QString rowId(const QString &row) {
  return row.startsWith('+') ? row.mid(1) : row;
}

QMap<QString, QAction *> availableTools() {
  QMap<QString, QAction *> tools;
  auto manager = CommandManager::instance();
  std::vector<QAction *> actions;
  manager->getActions(ToolCommandType, actions);
  for (auto action : actions) {
    QString id = QString::fromStdString(manager->getIdFromAction(action));
    if (action->isVisible() && id.startsWith("T_") &&
        id != T_ZoomView && id != T_HandView && id != T_RotateView)
      tools.insert(id, action);
  }
  return tools;
}

QStringList readRows(const QString &path, QStringList &missing) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024) return {};
  QXmlStreamReader xml(&file);
  if (!xml.readNextStartElement() || xml.name().toString() != "toolset" ||
      xml.attributes().value("version").toString() != "1") return {};
  const auto known = availableTools();
  QStringList rows;
  QSet<QString> seen;
  while (xml.readNextStartElement()) {
    if (rows.size() >= 512) return {};
    QString id;
    if (xml.name().toString() == "tool") {
      id = xml.attributes().value("id").toString();
      if (id.isEmpty()) return {};
    } else if (xml.name().toString() != "separator") return {};
    QString flag = xml.attributes().value("collapsible").toString();
    if (!flag.isEmpty() && flag != "true" && flag != "false") return {};
    if (!xml.readElementText().trimmed().isEmpty()) return {};
    if (!id.isEmpty()) {
      if (!known.contains(id)) {
        missing << id;
        continue;
      }
      if (seen.contains(id)) continue;
      seen.insert(id);
    }
    rows << (flag == "true" ? "+" + id : id);
  }
  while (!xml.atEnd()) xml.readNext();
  if (xml.hasError() || seen.isEmpty()) return {};
  return rows;
}

bool writeRows(const QString &path, const QStringList &rows) {
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly)) return false;
  QXmlStreamWriter xml(&file);
  xml.setAutoFormatting(true);
  xml.writeStartDocument();
  xml.writeStartElement("toolset");
  xml.writeAttribute("version", "1");
  for (const auto &row : rows) {
    QString id = rowId(row);
    xml.writeEmptyElement(id.isEmpty() ? "separator" : "tool");
    if (!id.isEmpty()) xml.writeAttribute("id", id);
    if (row.startsWith('+')) xml.writeAttribute("collapsible", "true");
  }
  xml.writeEndElement();
  xml.writeEndDocument();
  return !xml.hasError() && file.commit();
}

QString personalPath() {
  return QString::fromStdWString(
      (ToonzFolder::getMyModuleDir() + TFilePath("toolbar.xml")).getWideString());
}

QStringList &primaryRows() {
  static QStringList rows = [] {
    QStringList missing;
    auto saved = readRows(personalPath(), missing);
    return saved.isEmpty() ? factoryRows() : saved;
  }();
  return rows;
}

QStringList currentRows(Toolbar *) { return primaryRows(); }

void applyRows(Toolbar *bar, const QStringList &rows, bool reset = false) {
  QString path = personalPath();
  if (reset ? (QFile::exists(path) && !QFile::remove(path))
            : !writeRows(path, rows)) {
    QMessageBox::warning(bar, Toolbar::tr("Toolbar"),
                         Toolbar::tr("Cannot update %1").arg(path));
    return;
  }
  primaryRows() = rows;
  for (auto widget : QApplication::allWidgets())
    if (auto toolbar = qobject_cast<Toolbar *>(widget))
      QMetaObject::invokeMethod(toolbar, "updateToolbar");
}

QStringList importRows(QWidget *parent, QString &path) {
  QString file = QFileDialog::getOpenFileName(
      parent, Toolbar::tr("Load Toolset"), {}, Toolbar::tr("Toolsets (*.toolset)"));
  if (file.isEmpty()) return {};
  QStringList missing;
  auto rows = readRows(file, missing);
  if (rows.isEmpty())
    QMessageBox::warning(parent, Toolbar::tr("Load Toolset"),
                         Toolbar::tr("Invalid or unsupported toolset."));
  else {
    path = file;
    if (!missing.isEmpty())
      QMessageBox::warning(parent, Toolbar::tr("Unavailable tools skipped"),
                           missing.join(", "));
  }
  return rows;
}

void exportRows(QWidget *parent, const QStringList &rows, QString &path,
                bool saveAs) {
  QString file = path;
  if (saveAs || file.isEmpty()) {
    file = QFileDialog::getSaveFileName(parent, Toolbar::tr("Save Toolset As"),
                                        file, Toolbar::tr("Toolsets (*.toolset)"));
    if (file.isEmpty()) return;
    if (!file.endsWith(".toolset", Qt::CaseInsensitive)) {
      file += ".toolset";
      if (QFile::exists(file) &&
          QMessageBox::question(parent, Toolbar::tr("Save Toolset"),
              Toolbar::tr("Replace %1?").arg(file)) != QMessageBox::Yes) return;
    }
  }
  if (writeRows(file, rows)) path = file;
  else QMessageBox::warning(parent, Toolbar::tr("Save Toolset"),
                            Toolbar::tr("Cannot write %1").arg(file));
}

QString &activeFile(Toolbar *) {
  static QString path;
  return path;
}

void toolbarMenu(Toolbar *bar, QPoint pos) {
  QMenu menu(bar);
  auto &path = activeFile(bar);
  menu.addAction(Toolbar::tr("Load Toolset..."), [bar, &path] {
    auto rows = importRows(bar, path);
    if (!rows.isEmpty()) applyRows(bar, rows);
  });
  for (bool saveAs : {false, true})
    menu.addAction(saveAs ? Toolbar::tr("Save Toolset As...")
                          : Toolbar::tr("Save Toolset"), [bar, &path, saveAs] {
      exportRows(bar, currentRows(bar), path, saveAs);
    });
  menu.addAction(Toolbar::tr("Reset to Default"), [bar, &path] {
    path.clear();
    applyRows(bar, factoryRows(), true);
  });
  menu.exec(bar->mapToGlobal(pos));
}
}  // namespace
//=============================================================================
// Toolbar
//-----------------------------------------------------------------------------

Toolbar::Toolbar(QWidget *parent, bool isVertical)
    : QToolBar(parent), m_isExpanded(ShowAllToolsToggle != 0) {
  // Fondamentale per lo style sheet
  setObjectName("toolBar");

  setContextMenuPolicy(Qt::CustomContextMenu);
  connect(this, &QWidget::customContextMenuRequested, this,
          [this](QPoint pos) { toolbarMenu(this, pos); });
  setMovable(false);
  if (isVertical)
    setOrientation(Qt::Vertical);
  else
    setOrientation(Qt::Horizontal);

  setIconSize(QSize(20, 20));
  setToolButtonStyle(Qt::ToolButtonIconOnly);

  m_expandButton = new QToolButton(this);
  m_expandButton->setObjectName("expandButton");
  m_expandButton->setCheckable(true);
  m_expandButton->setChecked(m_isExpanded);
  m_expandButton->setArrowType((isVertical) ? Qt::DownArrow : Qt::RightArrow);

  m_expandAction = addWidget(m_expandButton);

  connect(m_expandButton, SIGNAL(toggled(bool)), this,
          SLOT(setIsExpanded(bool)));

  updateToolbar();
}

//-----------------------------------------------------------------------------
/*! Layout the tool buttons according to the state of the expandButton
 */
void Toolbar::updateToolbar() {
  TApp *app                 = TApp::instance();
  TFrameHandle *frameHandle = app->getCurrentFrame();

  if (frameHandle->isPlaying()) return;

  TXshLevelHandle *currlevel = app->getCurrentLevel();
  TXshLevel *level           = currlevel ? currlevel->getLevel() : 0;
  int levelType              = level ? level->getType() : NO_XSHLEVEL;

  TColumnHandle *colHandle = app->getCurrentColumn();
  int colIndex             = colHandle->getColumnIndex();

  int rowIndex = frameHandle->getFrameIndex();

  if (Preferences::instance()->isAutoCreateEnabled() &&
      Preferences::instance()->isAnimationSheetEnabled()) {
    // If in an empty cell, find most recent level
    if (levelType == NO_XSHLEVEL) {
      TXsheetHandle *xshHandle = app->getCurrentXsheet();
      TXsheet *xsh             = xshHandle->getXsheet();

      if (colIndex >= 0 && !xsh->isColumnEmpty(colIndex)) {
        int r0, r1;
        xsh->getCellRange(colIndex, r0, r1);
        if (0 <= r0 && r0 <= r1) {
          // level type depends on previous occupied cell
          for (int r = std::min(r1, rowIndex); r >= r0; r--) {
            TXshCell cell = xsh->getCell(r, colIndex);
            if (cell.isEmpty()) continue;
            levelType = cell.m_level->getType();
            rowIndex  = r;
            break;
          }

          if (levelType == NO_XSHLEVEL) {
            TXshCell cell = xsh->getCell(r0, colIndex);
            levelType     = cell.m_level->getType();
            rowIndex      = r0;
          }
        }
      }
    }
  }

  m_toolbarLevel = levelType;

  TTool::ToolTargetType targetType = TTool::NoTarget;

  switch (m_toolbarLevel) {
  case SVG_XSHLEVEL:
  case OVL_XSHLEVEL:
    targetType = TTool::RasterImage;
    break;
  case TZP_XSHLEVEL:
    targetType = TTool::ToonzImage;
    break;
  case PLI_XSHLEVEL:
  default:
    targetType = TTool::VectorImage;
    break;
  case AM_XSHLEVEL:
    targetType = TTool::AMModel;
    break;
  case MESH_XSHLEVEL:
    targetType = TTool::MeshImage;
    break;
  }

  for (auto action : actions()) removeAction(action);

  int levelBasedDisplay = Preferences::instance()->getLevelBasedToolsDisplay();

  bool actionEnabled     = false;
  ToolHandle *toolHandle = TApp::instance()->getCurrentTool();

  int separator = 0;
  for (const auto &row : currentRows(this)) {
    bool isCollapsed = row.startsWith('+') && !m_isExpanded;
    const auto id = rowId(row).toStdString();
    bool isSeparator = id.empty();
    TTool *tool = isSeparator ? nullptr : TTool::getTool(id.c_str(), targetType);
    if (tool) tool->updateEnabled(rowIndex, colIndex);
    bool enable =
        !levelBasedDisplay ? true : (!tool ? actionEnabled : tool->isEnabled());

    // Plastic tool should always be available so you can create a mesh
    if (!enable && id == T_Plastic &&
        (m_toolbarLevel & LEVELCOLUMN_XSHLEVEL))
      enable = true;

    if (isCollapsed) continue;

    // addSeparator() creates an action owned by this toolbar. Sharing that
    // pointer across rooms left a dangling action when a workflow retired it.
    QAction *&action = m_toolbarList[isSeparator ? "Separator_" + std::to_string(++separator) : id];
    if (!action) {
      if (isSeparator)
        action = addSeparator();
      else
        action =
            CommandManager::instance()->getAction(id.c_str());
    }

    if (!action) continue;
    if (levelBasedDisplay != 2)
      action->setEnabled(enable);
    else if (!enable)
      continue;

    actionEnabled = addAction(action) || actionEnabled;

    if (isSeparator) actionEnabled = false;
  }

  addAction(m_expandAction);

  if (m_isExpanded) {
    m_expandButton->setArrowType(
        (orientation() == Qt::Vertical) ? Qt::UpArrow : Qt::LeftArrow);
    m_expandButton->setToolTip(tr("Collapse toolbar"));
  } else {
    m_expandButton->setArrowType(
        (orientation() == Qt::Vertical) ? Qt::DownArrow : Qt::RightArrow);
    m_expandButton->setToolTip(tr("Expand toolbar"));
  }

  update();
}

//----------------------------------------------------------------------------

void Toolbar::setIsExpanded(bool expand) {
  m_isExpanded       = expand;
  ShowAllToolsToggle = (expand) ? 1 : 0;
  updateToolbar();
}

//-----------------------------------------------------------------------------

Toolbar::~Toolbar() {}

//-----------------------------------------------------------------------------

bool Toolbar::addAction(QAction *act) {
  if (!act) return false;
  QToolBar::addAction(act);
  return true;
}

//-----------------------------------------------------------------------------

void Toolbar::showEvent(QShowEvent *e) {
  updateToolbar();
  TColumnHandle *columnHandle = TApp::instance()->getCurrentColumn();
  connect(columnHandle, SIGNAL(columnIndexSwitched()), this,
          SLOT(updateToolbar()));

  TFrameHandle *frameHandle = TApp::instance()->getCurrentFrame();
  connect(frameHandle, SIGNAL(frameSwitched()), this, SLOT(updateToolbar()));
  connect(frameHandle, SIGNAL(frameTypeChanged()), this, SLOT(updateToolbar()));

  TXsheetHandle *xsheetHandle = TApp::instance()->getCurrentXsheet();
  connect(xsheetHandle, SIGNAL(xsheetChanged()), this, SLOT(updateToolbar()));

  connect(TApp::instance()->getCurrentTool(), SIGNAL(toolSwitched()),
          SLOT(onToolChanged()));

  TXshLevelHandle *levelHandle = TApp::instance()->getCurrentLevel();
  connect(levelHandle, SIGNAL(xshLevelSwitched(TXshLevel *)), this,
          SLOT(updateToolbar()));

  connect(TApp::instance()->getCurrentScene(),
          SIGNAL(preferenceChanged(const QString &)), this,
          SLOT(onPreferenceChanged(const QString &)));
}

//-----------------------------------------------------------------------------

void Toolbar::hideEvent(QHideEvent *e) {
  disconnect(TApp::instance()->getCurrentLevel(), 0, this, 0);
  disconnect(TApp::instance()->getCurrentTool(), SIGNAL(toolSwitched()), this,
             SLOT(onToolChanged()));

  disconnect(TApp::instance()->getCurrentColumn(),
             SIGNAL(columnIndexSwitched()), this, SLOT(updateToolbar()));

  disconnect(TApp::instance()->getCurrentFrame(), SIGNAL(frameSwitched()), this,
             SLOT(updateToolbar()));
  disconnect(TApp::instance()->getCurrentFrame(), SIGNAL(frameTypeChanged()),
             this, SLOT(updateToolbar()));

  disconnect(TApp::instance()->getCurrentXsheet(), SIGNAL(xsheetChanged()),
             this, SLOT(updateToolbar()));

  disconnect(TApp::instance()->getCurrentScene(),
             SIGNAL(preferenceChanged(const QString &)), this,
             SLOT(onPreferenceChanged(const QString &)));
}

//-----------------------------------------------------------------------------

void Toolbar::onToolChanged() {
  ToolHandle *toolHandle = TApp::instance()->getCurrentTool();
  std::string toolName   = toolHandle->getRequestedToolName().toStdString();
  QAction *act = CommandManager::instance()->getAction(toolName.c_str());
  if (!act || act->isChecked()) return;
  act->setChecked(true);
}

//-----------------------------------------------------------------------------

void Toolbar::onPreferenceChanged(const QString &prefName) {
  if (prefName == "ToolbarDisplay" || prefName.isEmpty()) updateToolbar();
}

//=============================================================================

OpenFloatingPanel openToolbarPane(MI_OpenToolbar, "ToolBar", "");
