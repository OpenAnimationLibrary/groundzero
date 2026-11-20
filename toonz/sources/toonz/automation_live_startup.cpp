#include "automation_live_startup.h"

#include "automation_build_identity.h"
#include "automation_live_discovery.h"

#include "iocommand.h"
#include "tapp.h"
#include "tools/tool.h"
#include "tools/toolhandle.h"
#include "tundo.h"

#include <QAction>
#include <QDir>
#include <QFileInfo>
#include <QEvent>
#include <QLabel>
#include <QMainWindow>
#include <QPointer>
#include <QScopedValueRollback>
#include <QStatusBar>
#include <QThread>
#include <QTimer>
#include <QToolButton>

#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

namespace GroundzeroAutomation {
namespace Live {
namespace {

thread_local int eventDepth = 0;

bool hasLiveLaunchOptions(int argc, char* argv[]) {
  for (int index = 1; index < argc; ++index) {
    const QString argument = QString::fromLocal8Bit(argv[index]);
    if (argument == "--automation-live" ||
        argument == "--automation-live-session" ||
        argument == "--automation-live-root")
      return true;
  }
  return false;
}

QStringList launchArguments(int argc, char* argv[]) {
  QStringList arguments;
#ifdef _WIN32
  Q_UNUSED(argv);
  int count = 0;
  std::unique_ptr<wchar_t*, decltype(&LocalFree)> native(
      CommandLineToArgvW(GetCommandLineW(), &count), &LocalFree);
  if (!native || count != argc)
    throw Error("invalid_argument",
                "Could not read the native GUI command line.");
  for (int index = 0; index < count; ++index)
    arguments.append(QString::fromWCharArray(native.get()[index]));
#else
  for (int index = 0; index < argc; ++index)
    arguments.append(QString::fromLocal8Bit(argv[index]));
#endif
  return arguments;
}

QString optionValue(const QStringList& arguments, int& index) {
  if (++index >= arguments.size())
    throw Error("invalid_argument", "Live automation options require a value.");
  const QString value = arguments[index];
  if (value.isEmpty())
    throw Error("invalid_argument",
                "Live automation option values cannot be empty.");
  return value;
}

bool unsupportedLaunchArgument(const QString& argument) {
  return argument.startsWith("--test-") ||
         argument.startsWith("--automation-") ||
         argument.endsWith(".toonzscript", Qt::CaseInsensitive);
}

// Without --automation-live-session the session file goes into the per-user
// discovery directory, where the adapter's --live-discover finds it.
void validateSessionPath(const QString& path) {
  if (!path.isEmpty() && !QDir::isAbsolutePath(path))
    throw Error(
        "invalid_argument",
        "--automation-live-session requires an absolute new session path.");
}

// R-F1: a granted root is an existing folder, named by its canonical path.
QString canonicalRoot(const QString& path) {
  const QFileInfo info(path);
  const QString canonical = info.canonicalFilePath();
  if (!info.isAbsolute() || canonical.isEmpty() ||
      !QFileInfo(canonical).isDir())
    throw Error("invalid_argument",
                "--automation-live-root requires an existing absolute folder.");
  return canonical;
}

void validateLaunch(const Options& options, const QStringList& remaining) {
  if (options.mode.isEmpty() && options.sessionPath.isEmpty() &&
      options.roots.isEmpty())
    return;
  if (options.mode != "inspect" && options.mode != "edit")
    throw Error("invalid_argument",
                "--automation-live requires inspect or edit.");
  validateSessionPath(options.sessionPath);
  for (const QString& argument : remaining) {
    if (unsupportedLaunchArgument(argument))
      throw Error(
          "invalid_argument",
          "Live automation cannot run with scripts, workers, or test modes.");
  }
}

void appendNativeBusyReasons(QStringList& reasons) {
  TApp* app = TApp::instance();
  if (app->isApplicationStarting()) reasons.append("starting");
  if (app->isSaveInProgress()) reasons.append("saving");
  if (IoCmd::isSceneTransitionInProgress()) reasons.append("scene_transition");
  if (app->getCurrentTool()->isToolBusy()) reasons.append("interactive_tool");
  const TTool* tool = app->getCurrentTool()->getTool();
  if (tool && !tool->isUndoable()) reasons.append("tool_not_undoable");
  if (TUndoManager::manager()->isBusy()) reasons.append("native_history");
}

QStringList currentBusyReasons() {
  QStringList reasons;
  appendNativeBusyReasons(reasons);
  if (QCoreApplication::closingDown()) reasons.append("shutting_down");
  if (QApplication::activeModalWidget() || QApplication::activePopupWidget())
    reasons.append("modal_or_popup");
  if (QThread::currentThread()->loopLevel() != 1 || eventDepth > 1)
    reasons.append("nested_event_dispatch");
  return reasons;
}

}  // namespace

bool Application::notify(QObject* receiver, QEvent* event) {
  QScopedValueRollback<int> dispatch(eventDepth, eventDepth + 1);
  return QApplication::notify(receiver, event);
}

Options parseLiveOptions(int& argc, char* argv[]) {
  if (!hasLiveLaunchOptions(argc, argv)) return {};
  Options options;
  const QStringList arguments = launchArguments(argc, argv);
  QStringList remaining;
  int kept = 1;
  for (int index = 1; index < argc; ++index) {
    const QString argument = arguments[index];
    if (argument == "--automation-live") {
      if (!options.mode.isEmpty())
        throw Error("invalid_argument", "--automation-live must appear once.");
      options.mode = optionValue(arguments, index);
    } else if (argument == "--automation-live-root") {
      const QString root = canonicalRoot(optionValue(arguments, index));
      if (!options.roots.contains(root)) options.roots.append(root);
    } else if (argument == "--automation-live-session") {
      if (!options.sessionPath.isEmpty())
        throw Error("invalid_argument",
                    "--automation-live-session must appear once.");
      options.sessionPath = optionValue(arguments, index);
    } else {
      remaining.append(argument);
      argv[kept++] = argv[index];
    }
  }
  validateLaunch(options, remaining);
  argc       = kept;
  argv[argc] = nullptr;
  return options;
}

class LiveUi::Impl final {
public:
  Impl(QApplication& application, QMainWindow& window, Options options)
      : app(application), owner(window), options(std::move(options)) {
    prefetchBuildIdentity();
    quitting = QObject::connect(&application, &QCoreApplication::aboutToQuit,
                                &window, [this]() { stop(); });
  }

  ~Impl() {
    QObject::disconnect(quitting);
    stop();
    delete button;
    delete label;
    delete action;
  }

  // The status bar widgets exist only once the person or a launcher connects
  // (D-LC-24).
  void ensureWidgets() {
    if (label) return;
    label = new QLabel(&owner);
    label->setObjectName("automationLiveStatus");
    label->setAccessibleName(QObject::tr("Live automation status"));
    action = new QAction(QObject::tr("Stop Live Automation"), &owner);
    action->setObjectName("automationLiveStop");
    action->setEnabled(false);
    button = new QToolButton(&owner);
    button->setDefaultAction(action);
    button->setToolButtonStyle(Qt::ToolButtonTextOnly);
    button->setFocusPolicy(Qt::StrongFocus);
    owner.statusBar()->addPermanentWidget(label);
    owner.statusBar()->addPermanentWidget(button);
    owner.statusBar()->show();
    QObject::connect(action, &QAction::triggered, label, [this]() { stop(); });
    observer = new QTimer(label);
    observer->setObjectName("automationLiveObserver");
    observer->setInterval(250);
    QObject::connect(observer, &QTimer::timeout, label, [this]() {
      if (service && service->running()) return;
      observer->stop();
      showStopped();
      changed();
    });
  }

  void showStopped() {
    if (label) label->setText(QObject::tr("Live automation: Off"));
    if (action) action->setEnabled(false);
  }

  void showRunning() {
    if (!label) return;
    label->setText(options.mode == "edit"
                       ? QObject::tr("Live automation: Edit")
                       : QObject::tr("Live automation: Inspect"));
    action->setEnabled(true);
  }

  void changed() {
    for (const auto& listener : listeners) listener();
  }

  // A new service instance per connect keeps "a grant cannot restart" true
  // per instance (D-LC-21, D-LC-25).
  void connect(Options next) {
    // Before any widget is made: widgets off the application thread abort.
    if (!qApp || QThread::currentThread() != qApp->thread())
      throw Error("gui_busy",
                  "The live service must run on the editor application "
                  "thread.");
    if (service && service->running()) service->stop();
    if (service && service->running())
      throw Error("gui_busy",
                  "Live automation is finishing a commit. Try again.");
    service.reset();
    options = std::move(next);
    if (options.sessionPath.isEmpty())
      options.sessionPath = newDiscoverySessionPath();
    ensureWidgets();
    service = std::make_unique<Service>(options, currentBusyReasons);
    service->setApplyingListener(
        [this](const QString& tool, const QString& client, bool active) {
          for (const auto& listener : applying) listener(tool, client, active);
        });
    try {
      service->start();
    } catch (...) {
      showStopped();
      changed();
      throw;
    }
    showRunning();
    observer->start();
    changed();
  }

  void stop() {
    if (service) service->stop();
    if (observer) observer->stop();
    showStopped();
    changed();
  }

  QApplication& app;
  QMainWindow& owner;
  Options options;
  std::unique_ptr<Service> service;
  QPointer<QLabel> label;
  QPointer<QToolButton> button;
  QPointer<QAction> action;
  QPointer<QTimer> observer;
  std::vector<std::function<void()>> listeners;
  std::vector<ApplyingListener> applying;
  QMetaObject::Connection quitting;
};

namespace {
LiveUi* currentLiveUi = nullptr;
std::unique_ptr<LiveUi> panelLiveUi;
}  // namespace

LiveUi::LiveUi(QApplication& application, QMainWindow& window, Options options)
    : m_impl(std::make_unique<Impl>(application, window, std::move(options))) {
  currentLiveUi = this;
}

LiveUi::~LiveUi() {
  if (currentLiveUi == this) currentLiveUi = nullptr;
}

LiveUi* LiveUi::current() { return currentLiveUi; }

LiveUi& LiveUi::forWindow(QApplication& application, QMainWindow& window) {
  if (currentLiveUi) return *currentLiveUi;
  panelLiveUi = std::make_unique<LiveUi>(application, window, Options{});
  QObject::connect(&application, &QCoreApplication::aboutToQuit, &window,
                   []() { panelLiveUi.reset(); });
  return *panelLiveUi;
}

void LiveUi::start() { m_impl->connect(m_impl->options); }

void LiveUi::connect(Options options) { m_impl->connect(std::move(options)); }

void LiveUi::stop() { m_impl->stop(); }

bool LiveUi::running() const {
  return m_impl->service && m_impl->service->running();
}

Service* LiveUi::service() const { return m_impl->service.get(); }

void LiveUi::onChanged(std::function<void()> listener) {
  m_impl->listeners.push_back(std::move(listener));
}

void LiveUi::onApplying(ApplyingListener listener) {
  m_impl->applying.push_back(std::move(listener));
}

}  // namespace Live
}  // namespace GroundzeroAutomation
