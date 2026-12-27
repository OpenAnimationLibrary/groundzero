#include "otdevrecorder.h"
#include "../windowsmenu.h"

#include "toonzqt/gutil.h"
#include "toonzqt/menubarcommand.h"
#include "toonzqt/qtcompat.h"

#include <QCoreApplication>
#include <QEvent>
#include <QMenu>
#include <QMenuBar>

namespace {
bool containsAction(QMenu *menu, QAction *target) {
  for (QAction *action : menu->actions()) {
    if (action == target) return true;
    if (QMenu *child = menuOfAction(action))
      if (containsAction(child, target)) return true;
  }
  return false;
}

// Menus already exist when the recorder registers its commands.
// Populate on show so saved menus and later room/menu changes work too.
class RecorderPanelMenu final : public QObject {
  QPointer<QAction> m_action;

 public:
  explicit RecorderPanelMenu(QAction *action) : QObject(action), m_action(action) {}

 protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    if (event->type() != QEvent::Show || !m_action) return false;
    auto *menu = qobject_cast<QMenu *>(watched);
    if (!menu || !qobject_cast<QMenuBar *>(menu->parentWidget())) return false;

    const QString windowsTitle =
        QCoreApplication::translate("StackedMenuBar", "Windows");
    if (QString(menu->title()).remove('&') != QString(windowsTitle).remove('&'))
      return false;

    if (!containsAction(menu, m_action.data())) {
      auto* capture = WindowsMenu::section(menu, WindowsMenu::capture);
      (capture ? capture : menu)->addAction(m_action.data());
    }
    return false;
  }
};

class RecordingCommand final : public CommandHandlerInterface {
  QPointer<QAction> m_action;

 public:
  explicit RecordingCommand(QAction *action) : m_action(action) {}
  void execute() override {
    if (m_action && m_action->isEnabled()) m_action->trigger();
  }
};
}  // namespace

void OtDevRecorder::registerCommands() {
  auto useIcon = [](QIcon &icon, const QString &name) {
    const QIcon themed = createQIcon(name);
    if (!themed.isNull()) icon = themed;
  };
  useIcon(m_recordIcon, "record");
  useIcon(m_stopIcon, "stop");
  useIcon(m_pauseIcon, "pause");
  useIcon(m_resumeIcon, "play");
  useIcon(m_settingsIcon, "gear");
  m_start->setIcon(m_recordIcon);
  m_stop->setIcon(m_stopIcon);
  m_settingsAction->setIcon(m_settingsIcon);
  auto *manager = CommandManager::instance();
  for (auto *action : m_commands) {
    const QByteArray id = action->objectName().toUtf8();
    const CommandType type =
        action == m_togglePanel ? MenuWindowsCommandType : MiscCommandType;
    manager->define(id.constData(), type, "", action);
    manager->setHandler(id.constData(), new RecordingCommand(action));
  }
  // Reuse the checkable visibility command; opening the panel never records.
  m_togglePanel->setText(tr("Screen Recorder"));
  QCoreApplication::instance()->installEventFilter(
      new RecorderPanelMenu(m_togglePanel));
  // MainWindow loads shortcuts before the recorder is constructed.
  manager->loadShortcuts();
  updateStatus(tr("Recording off"));
}
