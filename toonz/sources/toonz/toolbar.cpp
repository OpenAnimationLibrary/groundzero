

#include "toolbar.h"
#include "mainwindow.h"
#include "saveloadqsettings.h"
#include "toonzqt/uitranslations.h"
#include <QInputDialog>
#include "toonz/toonzfolders.h"
#include <functional>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTimer>
#include <QApplication>
#include <QFileDialog>
#include <QMenu>
#include <QMessageBox>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QFileInfo>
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


class ToolsetPanel final : public QWidget, public SaveLoadQSettings {
public:
  TPanel *panel;
  QStringList rows;
  QString path;
  Toolbar *bar;

  explicit ToolsetPanel(TPanel *owner)
      : QWidget(owner), panel(owner), rows(primaryRows()), bar(new Toolbar(this)) {
    auto box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    box->addWidget(bar);
    bar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  }

  void configure(const QString &name, bool horizontal) {
    UiTranslations::setLiteral(panel, "windowTitle", name);
    bar->setOrientation(horizontal ? Qt::Horizontal : Qt::Vertical);
    QMetaObject::invokeMethod(bar, "updateToolbar");
  }

  void save(QSettings &settings) const override {
    // popups.ini is shared by type. Only room panes own a named layout.
    if (!settings.group().startsWith("room/")) return;
    settings.setValue("toolsetName", panel->windowTitle());
    settings.setValue("toolsetRows", rows);
    settings.setValue("horizontal", bar->orientation() == Qt::Horizontal);
    auto button = bar->findChild<QToolButton *>("expandButton");
    if (button) settings.setValue("expanded", button->isChecked());
  }

  void load(QSettings &settings) override {
    if (!settings.contains("toolsetName")) return;
    QStringList restored;
    const auto known = availableTools();
    QSet<QString> seen;
    const auto saved = settings.value("toolsetRows").toStringList();
    for (const auto &row : saved) {
      auto id = rowId(row);
      if (!id.isEmpty()) {
        if (!known.contains(id) || seen.contains(id)) continue;
        seen.insert(id);
      }
      restored << row;
    }
    if (!seen.isEmpty() && restored.size() <= 512) rows = restored;
    configure(settings.value("toolsetName").toString(),
              settings.value("horizontal").toBool());
    auto button = bar->findChild<QToolButton *>("expandButton");
    if (button) button->setChecked(settings.value("expanded", true).toBool());
  }
};

class ToolsetFactory final : public TPanelFactory {
public:
  ToolsetFactory() : TPanelFactory("NamedToolBar") {}
  void initialize(TPanel *panel) override {
    panel->setWidget(new ToolsetPanel(panel));
    panel->setIsMaximizable(false);
    panel->allowMultipleInstances(true);
  }
} toolsetFactory;

ToolsetPanel *namedPanel(Toolbar *bar) {
  return dynamic_cast<ToolsetPanel *>(bar->parentWidget());
}

QStringList currentRows(Toolbar *bar) {
  auto preview = bar->property("previewRows").toStringList();
  if (!preview.isEmpty()) return preview;
  if (auto named = namedPanel(bar)) return named->rows;
  return primaryRows();
}

void applyRows(Toolbar *bar, const QStringList &rows, bool reset = false) {
  if (auto named = namedPanel(bar)) {
    named->rows = rows;
    QMetaObject::invokeMethod(bar, "updateToolbar");
    return;
  }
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

QString recentPath() { return personalPath() + ".recent.ini"; }

void rememberFile(const QString &path) {
  QSettings prefs(recentPath(), QSettings::IniFormat);
  auto files = prefs.value("recent").toStringList();
  files.removeAll(path);
  files.prepend(path);
  while (files.size() > 10) files.removeLast();
  prefs.setValue("recent", files);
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
    rememberFile(file);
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
  if (writeRows(file, rows)) {
    path = file;
    rememberFile(file);
  }
  else QMessageBox::warning(parent, Toolbar::tr("Save Toolset"),
                            Toolbar::tr("Cannot write %1").arg(file));
}

QString &activeFile(Toolbar *bar) {
  if (auto named = namedPanel(bar)) return named->path;
  static QString path;
  return path;
}


void editToolbar(Toolbar *bar) {
  QDialog dialog(bar);
  dialog.setWindowTitle(Toolbar::tr("Customize Toolbar"));
  dialog.resize(620, 520);
  QVBoxLayout layout(&dialog);
  QLineEdit search;
  search.setPlaceholderText(Toolbar::tr("Search available tools"));
  layout.addWidget(&search);
  QHBoxLayout lists;
  layout.addLayout(&lists, 1);
  QListWidget source, target;
  lists.addWidget(&source);
  QVBoxLayout controls;
  lists.addLayout(&controls);
  lists.addWidget(&target);
  source.setDragDropMode(QAbstractItemView::DragOnly);
  source.setDefaultDropAction(Qt::CopyAction);
  target.setDragDropMode(QAbstractItemView::DragDrop);
  target.setDefaultDropAction(Qt::MoveAction);
  target.setDragDropOverwriteMode(false);
  target.setEditTriggers(QAbstractItemView::NoEditTriggers);
  layout.addWidget(new QLabel(Toolbar::tr("Checked items appear only when expanded.")));
  const auto tools = availableTools();
  auto append = [&](QListWidget &list, const QString &row) {
    auto id = rowId(row);
    auto action = tools.value(id);
    auto item = new QListWidgetItem(
        action ? action->icon() : QIcon(),
        action ? action->text().remove('&') : Toolbar::tr("Separator"), &list);
    item->setData(Qt::UserRole, id);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled |
                   Qt::ItemIsUserCheckable);
    if (&list == &target)
      item->setCheckState(row.startsWith('+') ? Qt::Checked : Qt::Unchecked);
  };
  for (auto it = tools.begin(); it != tools.end(); ++it) append(source, it.key());
  source.sortItems();
  append(source, QString());
  QObject::connect(&search, &QLineEdit::textChanged, &dialog, [&](QString text) {
    for (int i = 0; i < source.count(); ++i)
      source.item(i)->setHidden(!source.item(i)->text().contains(text, Qt::CaseInsensitive));
  });
  auto populate = [&](const QStringList &rows) {
    target.clear();
    for (const auto &row : rows) append(target, row);
  };
  populate(currentRows(bar));
  auto collect = [&] {
    QStringList rows;
    QSet<QString> seen;
    for (int i = 0; i < target.count(); ++i) {
      auto item = target.item(i);
      auto id = item->data(Qt::UserRole).toString();
      if (!id.isEmpty() && (!tools.contains(id) || seen.contains(id))) continue;
      if (!id.isEmpty()) seen.insert(id);
      rows << (item->checkState() == Qt::Checked ? "+" + id : id);
    }
    if (seen.isEmpty() || rows.size() > 512) rows.clear();
    return rows;
  };
  auto button = [&](QBoxLayout &box, QString label, std::function<void()> fn) {
    auto b = new QPushButton(label);
    b->setAutoDefault(false);
    box.addWidget(b);
    QObject::connect(b, &QPushButton::clicked, &dialog, fn);
  };
  auto add = [&] {
    if (auto item = source.currentItem()) {
      auto id = item->data(Qt::UserRole).toString();
      if (!id.isEmpty() && collect().contains(id)) return;
      append(target, id);
      target.setCurrentRow(target.count() - 1);
    }
  };
  auto remove = [&] { delete target.takeItem(target.currentRow()); };
  controls.addStretch();
  button(controls, Toolbar::tr("Add"), add);
  button(controls, Toolbar::tr("Remove"), remove);
  for (int delta : {-1, 1})
    button(controls, delta < 0 ? Toolbar::tr("Up") : Toolbar::tr("Down"), [&, delta] {
      int index = target.currentRow(), next = index + delta;
      if (index < 0 || next < 0 || next >= target.count()) return;
      target.insertItem(next, target.takeItem(index));
      target.setCurrentRow(next);
    });
  controls.addStretch();
  QObject::connect(&source, &QListWidget::itemDoubleClicked, &dialog, add);
  QObject::connect(&target, &QListWidget::itemDoubleClicked, &dialog, remove);
  QString path = activeFile(bar);
  QHBoxLayout footer;
  layout.addLayout(&footer);
  button(footer, Toolbar::tr("Reset"), [&] { path.clear(); populate(factoryRows()); });
  button(footer, Toolbar::tr("Load..."), [&] {
    auto rows = importRows(&dialog, path);
    if (!rows.isEmpty()) populate(rows);
  });
  auto valid = [&] {
    if (!collect().isEmpty()) return true;
    QMessageBox::warning(&dialog, dialog.windowTitle(),
                         Toolbar::tr("Include a tool and at most 512 rows."));
    return false;
  };
  for (bool as : {false, true})
    button(footer, as ? Toolbar::tr("Save As...") : Toolbar::tr("Save"), [&, as] {
      if (valid()) exportRows(&dialog, collect(), path, as);
    });
  footer.addStretch();
  button(footer, Toolbar::tr("Apply"), [&] {
    if (valid()) {
      populate(collect());
      bar->setProperty("previewRows", collect());
      QMetaObject::invokeMethod(bar, "updateToolbar");
    }
  });
  button(footer, Toolbar::tr("OK"), [&] { if (valid()) dialog.accept(); });
  button(footer, Toolbar::tr("Cancel"), [&] { dialog.reject(); });
  auto preview = [&] {
    auto rows = collect();
    for (int i = 0; i < target.count(); ++i) {
      auto item = target.item(i);
      if (!item->data(Qt::CheckStateRole).isValid()) item->setCheckState(Qt::Unchecked);
    }
    if (rows.isEmpty()) return;
    bar->setProperty("previewRows", rows);
    QMetaObject::invokeMethod(bar, "updateToolbar");
  };
  QTimer timer;
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &dialog, preview);
  auto changed = [&] { timer.start(0); };
  auto model = target.model();
  QObject::connect(model, &QAbstractItemModel::rowsInserted, &timer, changed);
  QObject::connect(model, &QAbstractItemModel::rowsMoved, &timer, changed);
  QObject::connect(model, &QAbstractItemModel::rowsRemoved, &timer, changed);
  QObject::connect(model, &QAbstractItemModel::dataChanged, &timer, changed);
  bool accepted = dialog.exec() == QDialog::Accepted;
  timer.stop();
  bar->setProperty("previewRows", QVariant());
  if (accepted) {
    activeFile(bar) = path;
    applyRows(bar, collect(), collect() == factoryRows());
  }
  QMetaObject::invokeMethod(bar, "updateToolbar");
}

void addToolsets(QMenu &menu, Toolbar *bar) {
  auto presets = menu.addMenu(Toolbar::tr("Toolsets"));
  auto tools = availableTools();
  auto add = [=](QString name, QStringList ids) {
    QStringList rows;
    for (const auto &id : ids)
      if (tools.contains(id)) rows << id;
    if (rows.isEmpty()) return;
    presets->addAction(name, [bar, rows] {
      activeFile(bar).clear();
      applyRows(bar, rows);
    });
  };
  presets->addAction(Toolbar::tr("Default"), [bar] {
    activeFile(bar).clear();
    applyRows(bar, factoryRows(), true);
  });
  add(Toolbar::tr("Minimal"), {T_Selection, T_Brush, T_Eraser, T_Hand, T_Zoom});
  add(Toolbar::tr("Sketching"), {T_Selection, T_Brush, T_Eraser, T_Geometric,
                                T_RGBPicker, T_Rotate, T_Hand, T_Zoom});
  add(Toolbar::tr("Inking"), {T_Selection, T_Brush, T_Geometric, T_Eraser,
                             T_HideLine, T_Tape, T_Cutter, T_Rotate, T_Hand, T_Zoom});
  add(Toolbar::tr("Painting"), {T_Selection, T_Fill, T_PaintBrush, T_Brush,
                               T_StylePicker, T_RGBPicker, T_Tape, T_Hand, T_Zoom});
  add(Toolbar::tr("Vector"), {T_Selection, T_Brush, T_Geometric, T_ControlPointEditor,
                             T_Pinch, T_Pump, T_Magnet, T_Bender, T_Iron, T_Cutter,
                             T_LassoCutter, T_Tape, T_Hand, T_Zoom});
  add(Toolbar::tr("Animation"), {T_Edit, T_Selection, T_Skeleton, T_Tracker,
                                T_Hook, T_Plastic, T_Hand, T_Zoom});
  add(Toolbar::tr("3D"), {T_Edit, T_Selection, T_AMBones, T_Hand, T_Rotate, T_Zoom});
  add(Toolbar::tr("All Tools"), tools.keys());
  QSettings prefs(recentPath(), QSettings::IniFormat);
  auto recent = prefs.value("recent").toStringList();
  if (!recent.isEmpty()) presets->addSeparator();
  for (const auto &file : recent) {
    auto action = presets->addAction(QFileInfo(file).completeBaseName(), [bar, file] {
      QStringList missing;
      auto rows = readRows(file, missing);
      if (rows.isEmpty()) {
        QMessageBox::warning(bar, Toolbar::tr("Cannot load toolset"), file);
        return;
      }
      if (!missing.isEmpty())
        QMessageBox::warning(bar, Toolbar::tr("Unavailable tools skipped"),
                             missing.join(", "));
      activeFile(bar) = file;
      rememberFile(file);
      applyRows(bar, rows);
    });
    action->setStatusTip(file);
  }
}

void toolbarMenu(Toolbar *bar, QPoint pos) {
  QMenu menu(bar);
  menu.addAction(Toolbar::tr("New Toolbar..."), [bar] {
    auto name = QInputDialog::getText(bar, Toolbar::tr("New Toolbar"),
                                      Toolbar::tr("Name")).trimmed();
    auto room = TApp::instance()->getCurrentRoom();
    if (name.isEmpty() || !room) return;
    auto panel = TPanelFactory::createPanel(room, "NamedToolBar");
    auto named = dynamic_cast<ToolsetPanel *>(panel->widget());
    if (!named) {
      panel->deleteLater();
      return;
    }
    named->rows = currentRows(bar);
    named->configure(name, bar->orientation() == Qt::Horizontal);
    panel->setFloating(true);
    panel->resize(bar->orientation() == Qt::Horizontal ? QSize(480, 70)
                                                      : QSize(110, 480));
    panel->show();
    panel->raise();
  });
  if (auto named = namedPanel(bar)) {
    menu.addAction(Toolbar::tr("Rename Toolbar..."), [named] {
      auto name = QInputDialog::getText(named, Toolbar::tr("Rename Toolbar"),
          Toolbar::tr("Name"), QLineEdit::Normal, named->panel->windowTitle()).trimmed();
      if (!name.isEmpty())
        named->configure(name, named->bar->orientation() == Qt::Horizontal);
    });
    auto horizontal = menu.addAction(Toolbar::tr("Horizontal"));
    horizontal->setCheckable(true);
    horizontal->setChecked(bar->orientation() == Qt::Horizontal);
    QObject::connect(horizontal, &QAction::triggered, named, [named](bool on) {
      named->configure(named->panel->windowTitle(), on);
      if (named->panel->isFloating())
        named->panel->resize(named->panel->size().transposed());
    });
    menu.addAction(Toolbar::tr("Remove Toolbar"), [named] {
      named->panel->dismissFloatingPanel();
    });
  }
  menu.addSeparator();
  addToolsets(menu, bar);
  menu.addAction(Toolbar::tr("Customize Toolbar..."), [bar] { editToolbar(bar); });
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
  if (!namedPanel(this)) ShowAllToolsToggle = (expand) ? 1 : 0;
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
