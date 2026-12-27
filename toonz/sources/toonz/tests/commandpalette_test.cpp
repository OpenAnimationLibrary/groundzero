#include "commandpalette.h"
#include "panelmenupaths.h"

#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QTreeWidget>

#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}

void key(QWidget *widget, int code, const QString &text = QString(),
         Qt::KeyboardModifiers modifiers = Qt::NoModifier,
         bool repeat = false) {
  QKeyEvent press(QEvent::KeyPress, code, modifiers, text, repeat);
  QApplication::sendEvent(widget, &press);
  QKeyEvent release(QEvent::KeyRelease, code, modifiers, text, repeat);
  QApplication::sendEvent(widget, &release);
}

QString currentId(QTreeWidget *tree) {
  return tree->currentItem()
             ? tree->currentItem()->data(0, Qt::UserRole).toString()
             : QString();
}

void activateItem(QTreeWidget *tree) {
  QMetaObject::invokeMethod(tree, "itemActivated", Qt::DirectConnection,
                           Q_ARG(QTreeWidgetItem *, tree->currentItem()),
                           Q_ARG(int, 0));
}

void testPanelMenuPaths() {
  QMenuBar bar;
  auto* windows  = bar.addMenu(QStringLiteral("&Windows"));
  auto* capture  = windows->addMenu(QStringLiteral("Capture && Audio"));
  auto* viewer   = windows->addAction(QStringLiteral("Viewer"));
  auto* recorder = capture->addAction(QStringLiteral("Screen Recorder"));
  auto* hidden   = windows->addMenu(QStringLiteral("Hidden"));
  auto* other    = hidden->addAction(QStringLiteral("Hidden action"));
  hidden->menuAction()->setVisible(false);
  bool opened = false;
  QObject::connect(capture, &QMenu::aboutToShow, [&] { opened = true; });
  auto paths = PanelMenuPaths::collect(&bar);
  require(paths.value(viewer) == QStringLiteral("Windows") &&
              paths.value(recorder) ==
                  QStringLiteral("Windows > Capture & Audio") &&
              !paths.contains(other) && !opened,
          "wrong path, hidden item or menu opened during discovery");
  capture->setTitle(QStringLiteral("&Capture"));
  windows->setTitle(QStringLiteral("Ventanas"));
  require(PanelMenuPaths::collect(&bar).value(recorder) ==
              QStringLiteral("Ventanas > Capture"),
          "room or translation change left a stale path");
  require(PanelMenuPaths::collect(nullptr).isEmpty(),
          "null menu bar produced paths");
}

void testPanelsFilter() {
  CommandPalette palette;
  auto* search  = palette.findChild<QLineEdit*>("commandPaletteSearch");
  auto* results = palette.findChild<QTreeWidget*>("commandPaletteResults");
  auto* panels  = palette.findChild<QCheckBox*>("commandPalettePanels");
  require(search && results && panels && panels->isHidden(),
          "panel filter should need an explicit source");

  QAction command(QStringLiteral("Reset Rooms"), &palette);
  QAction viewer(QStringLiteral("&Viewer"), &palette);
  QAction custom(QStringLiteral("[Panel] Zebra"), &palette);
  QAction replacement(QStringLiteral("Replacement"), &palette);
  const auto viewerId = QStringLiteral("MI_OpenLevelView");
  const auto customId = QStringLiteral("MI_CustomPanel_Ink__Zebra");
  const auto windows  = QStringLiteral("Windows");
  const auto folder   = QStringLiteral("Windows > Custom Panels > Ink");
  QVector<CommandPaletteEntry> entries = {{customId, folder, &custom},
                                          {viewerId, windows, &viewer}};
  int allCalls = 0, panelCalls = 0;
  palette.setSource([&]() {
    ++allCalls;
    return QVector<CommandPaletteEntry>{
        {QStringLiteral("MI_ResetRoomLayout"), windows, &command},
        {viewerId, windows, &viewer},
        {customId, windows, &custom}};
  });
  palette.setPanelSource([&]() {
    ++panelCalls;
    return entries;
  });
  palette.show();
  palette.beginSearch();
  require(panels->isVisible() && !panels->isChecked() && panelCalls == 0 &&
              results->topLevelItemCount() == 3,
          "general search queried the panel source or filtered commands");
  const int initialCalls = allCalls;
  search->setText(QStringLiteral("custom panels > INK"));
  require(!results->topLevelItemCount(),
          "menu paths leaked into general search");
  key(panels, Qt::Key_Space, QStringLiteral(" "));
  require(panels->isChecked() && panelCalls == 1 &&
              search->text() == QStringLiteral("custom panels > INK") &&
              currentId(results) == customId &&
              results->currentItem()->text(2) == folder,
          "keyboard filter lost the query or failed to search the menu path");
  search->clear();
  require(results->topLevelItemCount() == 2 &&
              results->topLevelItem(0)->text(0) == QStringLiteral("Viewer") &&
              results->topLevelItem(1)->text(0) == QStringLiteral("Zebra"),
          "empty panel search did not sort by visible panel names");
  search->setText(QStringLiteral("[panel] zebra"));
  require(currentId(results) == customId,
          "original panel label was not searchable");
  search->setText(QStringLiteral("mi_openlevelview"));
  require(currentId(results) == viewerId && panelCalls == 1,
          "typing rebuilt the panel source or lost command ID matching");
  entries[1].category = QStringLiteral("Ventanas");
  QEvent language(QEvent::LanguageChange);
  QApplication::sendEvent(&palette, &language);
  require(currentId(results) == viewerId &&
              results->currentItem()->text(2) == entries[1].category,
          "language refresh lost the selected panel or kept the old path");

  int activated = 0;
  QObject::connect(&viewer, &QAction::triggered, [&]() { ++activated; });
  QObject::connect(&replacement, &QAction::triggered, [&]() { ++activated; });
  entries[1].action = &replacement;
  key(search, Qt::Key_Return);
  require(!activated, "a replacement panel executed from a stale result");
  entries[1].action = &viewer;
  palette.refreshCommands();
  entries.removeLast();
  key(search, Qt::Key_Return);
  require(!activated && !results->topLevelItemCount(),
          "a removed panel fell through to the general command source");
  entries.push_back({viewerId, windows, &viewer});
  palette.refreshCommands();
  key(search, Qt::Key_Return);
  require(
      activated == 1 && search->text().isEmpty() && allCalls == initialCalls,
      "panel activation bypassed the selected source or ran twice");
  search->setText(QStringLiteral("zebra"));
  panels->click();
  require(!panels->isChecked() && currentId(results) == customId &&
              results->currentItem()->text(0) == custom.text(),
          "disabling the filter failed to restore ordinary command labels");
  int customActivations = 0;
  QObject::connect(&custom, &QAction::triggered, [&] { ++customActivations; });
  panels->setFocus();
  key(panels, Qt::Key_Return);
  require(panels->isChecked() && !customActivations &&
              search->text() == QStringLiteral("zebra"),
          "Enter on the checkbox dispatched the selected command");
}
}  // namespace

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
  QApplication app(argc, argv);
  try {
    testPanelMenuPaths();
    testPanelsFilter();
    CommandPalette palette;
    palette.resize(700, 420);
    auto *search = palette.findChild<QLineEdit *>("commandPaletteSearch");
    auto *results = palette.findChild<QTreeWidget *>("commandPaletteResults");
    require(search && results, "palette controls missing");

    QAction library(QStringLiteral("&Library"), &palette);
    QAction edit(QStringLiteral("Convert Selection to Symbol..."), &palette);
    QAction disabled(QStringLiteral("Unavailable Edit"), &palette);
    QAction hidden(QStringLiteral("Hidden Command"), &palette);
    QAction ampersand(QStringLiteral("Save && Export"), &palette);
    QAction duplicateLabel(QStringLiteral("&Library"), &palette);
    QAction toggle(QStringLiteral("Toggle View"), &palette);
    QAction menuAction(QStringLiteral("Submenu"), &palette);
    QMenu menu;
    menuAction.setMenu(&menu);
    QAction separator(&palette);
    separator.setSeparator(true);
    disabled.setEnabled(false);
    hidden.setVisible(false);
    toggle.setCheckable(true);
    toggle.setChecked(true);
    library.setShortcut(QKeySequence(QStringLiteral("Ctrl+L")));
    bool editable = true;
    QVector<CommandPaletteEntry> entries = {
        {QStringLiteral("MI_OpenRigLibrary"), QStringLiteral("Windows"), &library},
        {QStringLiteral("MI_LibraryAlias"), QStringLiteral("Windows"), &library},
        {QStringLiteral("MI_OtherLibrary"), QStringLiteral("Other"), &duplicateLabel},
        {QStringLiteral("MI_ConvertSelectionToSymbol"), QStringLiteral("Edit"), &edit},
        {QStringLiteral("MI_Disabled"), QStringLiteral("Edit"), &disabled},
        {QStringLiteral("MI_Hidden"), QStringLiteral("Other"), &hidden},
        {QStringLiteral("MI_Ampersand"), QStringLiteral("File"), &ampersand},
        {QStringLiteral("MI_Toggle"), QStringLiteral("View"), &toggle},
        {QStringLiteral("MI_Submenu"), QStringLiteral("Other"), &menuAction},
        {QStringLiteral("MI_Separator"), QStringLiteral("Other"), &separator}};
    palette.setSource([&]() {
      QVector<CommandPaletteEntry> current = entries;
      for (CommandPaletteEntry &entry : current)
        if (entry.action == &edit) entry.available = editable;
      return current;
    });
    palette.show();
    palette.beginSearch();
    app.processEvents();
    require(results->topLevelItemCount() == 6,
            "hidden, duplicate, submenu or separator leaked into results");

    search->setText(QStringLiteral("library"));
    require(results->topLevelItemCount() == 2,
            "same labels from different actions were incorrectly deduplicated");
    require(results->topLevelItem(0)->text(0) == QStringLiteral("Library"),
            "menu mnemonic was displayed as command text");
    search->setText(QStringLiteral("MI_OpenRigLibrary"));
    require(results->topLevelItemCount() == 1 &&
                currentId(results) == QStringLiteral("MI_OpenRigLibrary"),
            "native renamed command lost its stable identity");
    require(results->currentItem()->text(1) == library.shortcut().toString(QKeySequence::NativeText),
            "current shortcut was not displayed");
    library.setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+L")));
    palette.refreshCommands();
    require(results->currentItem()->text(1) == library.shortcut().toString(QKeySequence::NativeText),
            "changed shortcut was not reflected");

    search->setText(QStringLiteral("save & export"));
    require(results->topLevelItemCount() == 1 &&
                results->currentItem()->text(0) == QStringLiteral("Save & Export"),
            "escaped ampersand was lost during filtering");
    search->setText(QStringLiteral("not a real command"));
    require(results->topLevelItemCount() == 0, "no-match query retained results");

    int edits = 0;
    QObject::connect(&edit, &QAction::triggered, [&]() { ++edits; });
    search->setText(QStringLiteral("convert selection"));
    editable = false;  // Target changed, without changing QAction::enabled.
    key(search, Qt::Key_Return);
    require(edits == 0, "stale target eligibility permitted execution");
    editable = true;
    palette.refreshCommands();
    edit.setEnabled(false);  // QAction changed after a result was selected.
    key(search, Qt::Key_Return);
    require(edits == 0, "disabled action executed from a stale result");
    edit.setEnabled(true);
    palette.refreshCommands();
    key(search, Qt::Key_Return);
    require(edits == 1, "Enter did not activate exactly once");
    require(search->text().isEmpty(), "successful activation did not clear query");

    search->setText(QStringLiteral("convert selection"));
    key(search, Qt::Key_Return, QString(), Qt::NoModifier, true);
    require(edits == 1, "auto-repeat executed an edit again");
    activateItem(results);
    require(edits == 2, "item activation did not dispatch once");

    search->setText(QStringLiteral("toggle view"));
    key(search, Qt::Key_Return);
    require(!toggle.isChecked(), "checkable action could not toggle off");
    search->setText(QStringLiteral("toggle view"));
    key(search, Qt::Key_Return);
    require(toggle.isChecked(), "checkable action could not toggle on");

    QActionGroup tools(&palette);
    tools.setExclusive(true);
    QAction first(QStringLiteral("First Tool"), &tools);
    QAction second(QStringLiteral("Second Tool"), &tools);
    first.setCheckable(true);
    second.setCheckable(true);
    first.setChecked(true);
    entries.push_back({QStringLiteral("T_First"), QStringLiteral("Tools"), &first});
    entries.push_back({QStringLiteral("T_Second"), QStringLiteral("Tools"), &second});
    palette.refreshCommands();
    search->setText(QStringLiteral("second tool"));
    key(search, Qt::Key_Return);
    require(second.isChecked() && !first.isChecked(),
            "native exclusive action group was bypassed");

    auto *transient = new QAction(QStringLiteral("Transient Command"), &palette);
    entries.push_back({QStringLiteral("MI_Transient"), QStringLiteral("Other"), transient});
    palette.refreshCommands();
    search->setText(QStringLiteral("transient"));
    require(results->topLevelItemCount() == 1, "new action was not discovered");
    delete transient;
    key(search, Qt::Key_Return);
    require(results->topLevelItemCount() == 0, "destroyed action remained executable");

    library.setText(QString::fromUtf8("Biblioth\xC3\xA8que"));
    palette.refreshCommands();
    search->setText(QStringLiteral("biblioth"));
    require(currentId(results) == QStringLiteral("MI_OpenRigLibrary"),
            "translated label lost the native action");

    search->clear();
    palette.beginSearch();
    QKeyEvent overrideEvent(QEvent::ShortcutOverride, Qt::Key_B, Qt::NoModifier,
                           QStringLiteral("b"));
    overrideEvent.ignore();
    QApplication::sendEvent(search, &overrideEvent);
    require(overrideEvent.isAccepted(), "search did not reserve a drawing shortcut");
    key(search, Qt::Key_B, QStringLiteral("b"));
    require(search->text() == QStringLiteral("b"), "typing did not edit the search field");
    key(search, Qt::Key_A, QStringLiteral("a"), Qt::ControlModifier);
    key(search, Qt::Key_X, QStringLiteral("x"));
    require(search->text() == QStringLiteral("x"), "text selection shortcut was intercepted");

    search->clear();
    const QString initial = currentId(results);
    key(search, Qt::Key_Down);
    require(!currentId(results).isEmpty() && currentId(results) != initial,
            "keyboard navigation did not move between results");
    int cancelled = 0;
    QObject::connect(&palette, &CommandPalette::cancelled, [&]() { ++cancelled; });
    key(search, Qt::Key_Escape);
    require(cancelled == 1 && search->text().isEmpty(), "Escape did not cancel cleanly");

    // Dispatch can synchronously reenter the UI through a native modal dialog.
    palette.setInvoker([&](const CommandPaletteEntry &entry) {
      activateItem(results);
      entry.action->trigger();
      return true;
    });
    search->setText(QStringLiteral("convert selection"));
    key(search, Qt::Key_Return);
    require(edits == 3, "reentrant activation executed a command twice");

    // Room/panel commands may destroy the calling widget during dispatch.
    auto *closing = new CommandPalette;
    QPointer<CommandPalette> closingGuard(closing);
    QAction closeAction(QStringLiteral("Close Owner"), &app);
    closing->setSource([&]() {
      return QVector<CommandPaletteEntry>{{QStringLiteral("MI_CloseOwner"),
                                           QStringLiteral("Windows"), &closeAction}};
    });
    QObject::connect(&closeAction, &QAction::triggered, [&]() { delete closing; });
    auto *closingSearch = closing->findChild<QLineEdit *>("commandPaletteSearch");
    QKeyEvent closePress(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(closingSearch, &closePress);
    require(!closingGuard, "owner destruction during command was not handled");

    std::cout << "Command palette behavior passed\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
