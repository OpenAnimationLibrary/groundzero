// Search-field/results-list interaction adapted from the UI template's
// CommandPalette. Native actions and context are supplied by the adapter.

#include "commandpalette.h"
#include "panelmenupaths.h"

#include <QApplication>
#include <QCheckBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QScrollBar>
#include <QSet>
#include <QShowEvent>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace {
QString resultLabel(QString name, bool panels) {
  if (!panels) return name;
  // Custom panel commands add this prefix for general command searches.
  const auto prefix = QStringLiteral("[Panel] ");
  if (name.startsWith(prefix)) name.remove(0, prefix.size());
  return name;
}

bool usable(const CommandPaletteEntry &entry) {
  return entry.action && entry.available && entry.action->isEnabled() &&
         entry.action->isVisible() && !entry.action->isSeparator() &&
         !entry.action->menu();
}
}  // namespace

CommandPalette::CommandPalette(QWidget* parent)
    : QWidget(parent)
    , m_search(new QLineEdit(this))
    , m_panels(new QCheckBox(this))
    , m_results(new QTreeWidget(this))
    , m_hint(new QLabel(this))
    , m_refreshTimer(new QTimer(this)) {
  setObjectName(QStringLiteral("CommandPalette"));
  m_search->setObjectName(QStringLiteral("commandPaletteSearch"));
  m_panels->setObjectName(QStringLiteral("commandPalettePanels"));
  m_panels->hide();
  m_results->setObjectName(QStringLiteral("commandPaletteResults"));
  m_hint->setObjectName(QStringLiteral("commandPaletteHint"));
  setFocusProxy(m_search);
  m_search->setClearButtonEnabled(true);
  m_results->setColumnCount(3);
  m_results->setRootIsDecorated(false);
  m_results->setAlternatingRowColors(true);
  m_results->setSelectionMode(QAbstractItemView::SingleSelection);
  m_results->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_results->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  m_results->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  m_hint->setWordWrap(true);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(6, 6, 6, 6);
  layout->setSpacing(4);
  auto* searchRow = new QHBoxLayout;
  searchRow->addWidget(m_search, 1);
  searchRow->addWidget(m_panels);
  layout->addLayout(searchRow);
  layout->addWidget(m_results, 1);
  layout->addWidget(m_hint);

  m_search->installEventFilter(this);
  m_panels->installEventFilter(this);
  m_results->installEventFilter(this);
  connect(m_panels, &QCheckBox::toggled, this, [this]() {
    retranslate();
    refreshCommands();
    if (auto* item = m_results->currentItem()) m_results->scrollToItem(item);
    m_search->setFocus(Qt::OtherFocusReason);
  });
  connect(m_search, &QLineEdit::textChanged, this,
          [this]() { rebuildResults(true); });
  connect(m_results, &QTreeWidget::itemActivated, this,
          [this](QTreeWidgetItem *, int) { invokeCurrent(); });
  // A registry can acquire new room/custom-panel commands after construction.
  // Refresh while visible, preserving the query, selection and scroll position.
  m_refreshTimer->setInterval(250);
  connect(m_refreshTimer, &QTimer::timeout, this,
          &CommandPalette::refreshCommands);
  retranslate();
  rebuildResults(false);
}

void CommandPalette::setSource(Source source) {
  m_source = std::move(source);
  if (!m_panels->isChecked()) refreshCommands();
}

void CommandPalette::setPanelSource(Source source) {
  m_panelSource = std::move(source);
  m_panels->setVisible(static_cast<bool>(m_panelSource));
  if (!m_panelSource)
    m_panels->setChecked(false);
  else if (m_panels->isChecked())
    refreshCommands();
}

QVector<CommandPaletteEntry> CommandPalette::currentEntries() const {
  const Source& source = m_panels->isChecked() ? m_panelSource : m_source;
  return source ? source() : QVector<CommandPaletteEntry>();
}

void CommandPalette::setInvoker(Invoker invoker) {
  m_invoker = std::move(invoker);
}

void CommandPalette::beginSearch() {
  refreshCommands();
  m_search->setFocus(Qt::ShortcutFocusReason);
  m_search->selectAll();
}

void CommandPalette::refreshCommands() {
  if (m_invoking) return;
  const bool panels  = m_panels->isChecked();
  const auto entries = currentEntries();
  QSet<QAction *> seenActions;
  QSet<QString> seenIds;
  m_entries.clear();
  for (const CommandPaletteEntry &entry : entries) {
    QAction *action = entry.action.data();
    if (!action || entry.id.isEmpty() || !action->isVisible() ||
        action->isSeparator() || action->menu() ||
        seenActions.contains(action) || seenIds.contains(entry.id))
      continue;
    seenActions.insert(action);
    seenIds.insert(entry.id);
    m_entries.push_back(entry);
  }
  const auto label = [panels](const CommandPaletteEntry& entry) {
    return resultLabel(PanelMenuPaths::label(entry.action->text()), panels);
  };
  std::sort(m_entries.begin(), m_entries.end(),
            [&label](const auto& a, const auto& b) {
              const int order = QString::localeAwareCompare(label(a), label(b));
              return order ? order < 0 : a.id < b.id;
            });

  QStringList signature{QString::number(panels)};
  for (const CommandPaletteEntry &entry : m_entries) {
    QAction *action = entry.action.data();
    signature << entry.id << entry.category << action->text()
              << action->shortcut().toString(QKeySequence::NativeText)
              << QString::number(usable(entry))
              << QString::number(action->isCheckable())
              << QString::number(action->isChecked())
              << QString::number(action->icon().cacheKey());
  }
  // Qt 5's QList equality uses an MSVC iterator extension removed in newer STL.
  if (signature.size() == m_signature.size() &&
      std::equal(signature.cbegin(), signature.cend(), m_signature.cbegin()))
    return;
  m_signature = signature;
  rebuildResults(false);
}

void CommandPalette::rebuildResults(bool resetSelection) {
  const QString selected = !resetSelection && m_results->currentItem()
                               ? m_results->currentItem()->data(0, Qt::UserRole).toString()
                               : QString();
  const int scroll = resetSelection ? 0 : m_results->verticalScrollBar()->value();
  m_results->clear();
  QTreeWidgetItem *preferred = nullptr;
  QTreeWidgetItem *first = nullptr;
  const bool panels          = m_panels->isChecked();
  const QString query = m_search->text().trimmed();
  for (const CommandPaletteEntry &entry : m_entries) {
    QAction *action = entry.action.data();
    if (!action || !action->isVisible()) continue;
    const QString name = PanelMenuPaths::label(action->text());
    if (!query.isEmpty() && !name.contains(query, Qt::CaseInsensitive) &&
        !entry.id.contains(query, Qt::CaseInsensitive) &&
        !(panels && entry.category.contains(query, Qt::CaseInsensitive)))
      continue;
    const QString text = resultLabel(name, panels);
    const bool enabled = usable(entry);
    auto *item = new QTreeWidgetItem(m_results);
    item->setText(0, action->isCheckable()
                         ? (action->isChecked() ? QString::fromUtf8("\xE2\x9C\x93 ")
                                               : QStringLiteral("   ")) + text
                         : text);
    item->setIcon(0, action->icon());
    item->setText(1, action->shortcut().toString(QKeySequence::NativeText));
    item->setText(2, entry.category);
    if (panels) item->setToolTip(2, entry.category);
    item->setData(0, Qt::UserRole, entry.id);
    item->setToolTip(0, enabled ? action->toolTip()
                              : tr("Unavailable in the current context."));
    item->setFlags(Qt::ItemIsSelectable |
                   (enabled ? Qt::ItemIsEnabled : Qt::NoItemFlags));
    if (enabled && !first) first = item;
    if (enabled && selected == entry.id) preferred = item;
  }
  m_results->setCurrentItem(preferred ? preferred : first);
  m_results->verticalScrollBar()->setValue(scroll);
  if (m_results->topLevelItemCount())
    m_hint->setText(
        panels
            ? tr("Enter activates the selected panel. Esc returns to your "
                 "work.")
            : tr("Enter runs the selected command. Esc returns to your work."));
  else
    m_hint->setText(panels ? tr("No matching panels.")
                           : tr("No matching commands."));
}

void CommandPalette::moveCurrent(int direction) {
  const int count = m_results->topLevelItemCount();
  int index = m_results->indexOfTopLevelItem(m_results->currentItem());
  if (index < 0) index = direction > 0 ? -1 : count;
  for (int i = index + direction; i >= 0 && i < count; i += direction) {
    QTreeWidgetItem *item = m_results->topLevelItem(i);
    if (!(item->flags() & Qt::ItemIsEnabled)) continue;
    m_results->setCurrentItem(item);
    m_results->scrollToItem(item);
    break;
  }
}

void CommandPalette::invokeCurrent() {
  if (m_invoking || !m_results->currentItem()) return;
  const QString id = m_results->currentItem()->data(0, Qt::UserRole).toString();
  // Requery the provider: target eligibility can change without QAction state
  // changing (for example a picked region or the originating panel).
  const auto entries = currentEntries();
  for (const CommandPaletteEntry &entry : entries) {
    if (entry.id != id || !usable(entry)) continue;
    // A custom panel may have been replaced under the same command ID.
    if (m_panels->isChecked() &&
        std::none_of(m_entries.cbegin(), m_entries.cend(),
                     [&](const CommandPaletteEntry& listed) {
                       return listed.id == id &&
                              listed.action.data() == entry.action.data();
                     }))
      continue;
    m_invoking = true;
    const QPointer<CommandPalette> guard(this);
    const bool invoked = m_invoker ? m_invoker(entry)
                                  : (entry.action->trigger(), true);
    // Quit, room changes and panel commands may destroy the palette.
    if (!guard) return;
    m_invoking = false;
    if (invoked) {
      m_search->clear();
      emit commandInvoked(id);
    }
    if (guard) refreshCommands();
    return;
  }
  refreshCommands();
}

void CommandPalette::cancelSearch() {
  m_search->clear();
  emit cancelled();
}

bool CommandPalette::eventFilter(QObject *object, QEvent *event) {
  if (object == m_search || object == m_results || object == m_panels) {
    if (event->type() == QEvent::ShortcutOverride) {
      // Commands use ApplicationShortcut, including single-letter tool keys.
      // While searching, let the input/list handle these keys locally.
      event->accept();
      return true;
    }
    if (event->type() == QEvent::KeyPress) {
      auto *key = static_cast<QKeyEvent *>(event);
      if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
        if (key->isAutoRepeat()) return true;
        if (object == m_panels)
          m_panels->click();
        else
          invokeCurrent();
        return true;
      }
      if (key->key() == Qt::Key_Escape) {
        cancelSearch();
        return true;
      }
      if (key->key() == Qt::Key_Down || key->key() == Qt::Key_Up) {
        moveCurrent(key->key() == Qt::Key_Down ? 1 : -1);
        return true;
      }
      if (object == m_results && !key->text().isEmpty() &&
          !(key->modifiers() & (Qt::ControlModifier | Qt::AltModifier |
                               Qt::MetaModifier))) {
        m_search->setFocus(Qt::OtherFocusReason);
        QApplication::sendEvent(m_search, event);
        return true;
      }
    }
  }
  return QWidget::eventFilter(object, event);
}

void CommandPalette::showEvent(QShowEvent *event) {
  QWidget::showEvent(event);
  refreshCommands();
  m_refreshTimer->start();
}

void CommandPalette::hideEvent(QHideEvent *event) {
  m_refreshTimer->stop();
  QWidget::hideEvent(event);
}

void CommandPalette::changeEvent(QEvent *event) {
  QWidget::changeEvent(event);
  if (event->type() == QEvent::LanguageChange) {
    retranslate();
    m_signature.clear();
    refreshCommands();
  }
}

void CommandPalette::retranslate() {
  const bool panels = m_panels->isChecked();
  m_panels->setText(tr("Panels"));
  m_panels->setAccessibleName(tr("Panels only"));
  m_panels->setToolTip(tr("Show only panels and search their menu paths."));
  m_search->setPlaceholderText(panels ? tr("Search panels or menu paths...")
                                      : tr("Search commands..."));
  m_search->setAccessibleName(panels ? tr("Search panels or menu paths")
                                     : tr("Search commands"));
  m_results->setHeaderLabels({panels ? tr("Panel") : tr("Command"),
                              tr("Shortcut"),
                              panels ? tr("Menu path") : tr("Category")});
  // Share space with long custom menu paths in narrow docked palettes.
  m_results->header()->setStretchLastSection(!panels);
  m_results->header()->setSectionResizeMode(
      2, panels ? QHeaderView::Stretch : QHeaderView::ResizeToContents);
  m_results->setAccessibleName(panels ? tr("Matching panels")
                                      : tr("Matching commands"));
}
