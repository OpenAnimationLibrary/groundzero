#include "tests/mcp_live_panel_test.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCryptographicHash>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLocalSocket>
#include <QMainWindow>
#include <QPointer>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QtEndian>

#include <memory>
#include <stdexcept>
#include <vector>

#include "automation_build_identity.h"
#include "automation_live.h"
#include "automation_live_discovery.h"
#include "automation_live_protocol.h"
#include "automation_live_security.h"
#include "automation_live_startup.h"
#include "liveautomationpanel.h"
#include "menubarcommandids.h"
#include "tapp.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/tscenehandle.h"
#include "toonz/txsheethandle.h"
#include "toonzqt/menubarcommand.h"
#include "tundo.h"

#ifndef Q_OS_WIN
#include <sys/stat.h>
#endif

namespace {

namespace Live = GroundzeroAutomation::Live;

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

QString uuid(int value) {
  return "00000000-0000-4000-8000-" +
         QString::number(value, 16).rightJustified(12, '0');
}

// A connector's side of the bridge, on the GUI thread, never blocking on a
// reply that needs the GUI: replies are polled by the step runner.
// The quick start's own cases (tools/mcp/src/doctor.test.ts, "prints the
// client lines"): the panel builds its lines by the same rules.
void requireQuickStartLines() {
  const auto posix = LiveAutomationPanel::setupLines(
      "groundzero", "/usr/local/bin/node",
      {"/opt/gz mcp/dist/cli.js", "--folder", "/Users/ann/Ann's Shot"}, false);
  require(posix.claude ==
              "claude mcp add --scope user groundzero -- /usr/local/bin/node "
              "'/opt/gz mcp/dist/cli.js' --folder '/Users/ann/Ann'\\''s Shot'",
          "The Claude Code line differs from the quick start's");
  require(posix.codex ==
              "codex mcp add groundzero -- /usr/local/bin/node "
              "'/opt/gz mcp/dist/cli.js' --folder '/Users/ann/Ann'\\''s Shot'",
          "The Codex line differs from the quick start's");
  require(posix.codexToml ==
              "[mcp_servers.groundzero]\n"
              "command = \"/usr/local/bin/node\"\n"
              "args = [\"/opt/gz mcp/dist/cli.js\", \"--folder\", "
              "\"/Users/ann/Ann's Shot\"]\n"
              "startup_timeout_sec = 30\n"
              "tool_timeout_sec = 120",
          "The Codex config block differs from the quick start's");
  const auto plain = LiveAutomationPanel::setupLines(
      "groundzero", "/usr/bin/node", {"/opt/gz/cli.js", "--note", "take+2,50%"},
      false);
  require(plain.claude ==
              "claude mcp add --scope user groundzero -- /usr/bin/node "
              "/opt/gz/cli.js --note take+2,50%",
          "A word of the quick start's plain characters (, % +) was quoted");
  const auto windows = LiveAutomationPanel::setupLines(
      "groundzero", "C:\\Program Files\\nodejs\\node.exe",
      {"C:\\GZ\\mcp\\dist\\cli.js", "--folder", "D:\\Art \"B\""}, true);
  require(windows.claude ==
              "claude mcp add --scope user groundzero -- \"C:\\Program "
              "Files\\nodejs\\node.exe\" C:\\GZ\\mcp\\dist\\cli.js --folder "
              "\"D:\\Art \\\"B\\\"\"",
          "The Windows Claude Code line differs from the quick start's");
  require(windows.codexToml.contains(
              "args = [\"C:\\\\GZ\\\\mcp\\\\dist\\\\cli.js\", \"--folder\", "
              "\"D:\\\\Art \\\"B\\\"\"]"),
          "The Windows Codex config block differs from the quick start's");
}

// A folder name with spaces and characters outside ASCII, as a person's
// install folder may have: "Ünï 動画 Apps".
QString awkwardName() {
  return QString() + QChar(0x00dc) + "n" + QChar(0x00ef) + " " + QChar(0x52d5) +
         QChar(0x753b) + " Apps";
}

void writePackageFile(const QString& path, bool executable) {
  require(QDir().mkpath(QFileInfo(path).absolutePath()),
          "Cannot make a folder for a package file");
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write("x") == 1,
          "Cannot write a package file");
  file.close();
  QFileDevice::Permissions permissions =
      QFileDevice::ReadOwner | QFileDevice::WriteOwner;
  if (executable) permissions |= QFileDevice::ExeOwner;
  require(QFile::setPermissions(path, permissions),
          "Cannot set a package file's permissions");
}

// The folders of a Windows install and of a Unix install.
void requireInstallFolderLookup(const QString& root) {
  using Layout = LiveAutomationPanel::Layout;
  LiveAutomationPanel::LiveServer server;
  const QString windowsFolder = root + "/GroundZero";
  writePackageFile(windowsFolder + "/mcp/dist/cli.js", false);
  writePackageFile(windowsFolder + "/mcp/node/node.exe", true);
  server = LiveAutomationPanel::findLiveServer(
      windowsFolder, Layout::WindowsFolder, QString());
  require(server.problem.isEmpty() &&
              server.adapter == windowsFolder + "/mcp/dist/cli.js" &&
              server.node == windowsFolder + "/mcp/node/node.exe",
          "A Windows install folder did not find its adapter and Node.js");
  const QString unixFolder = root + "/groundzero";
  writePackageFile(unixFolder + "/mcp/dist/cli.js", false);
  writePackageFile(unixFolder + "/mcp/node/bin/node", true);
  server = LiveAutomationPanel::findLiveServer(unixFolder, Layout::UnixFolder,
                                               QString());
  require(server.problem.isEmpty() &&
              server.node == unixFolder + "/mcp/node/bin/node",
          "A Unix install folder did not find its Node.js");
}

// Where the panel looks for the adapter and the Node.js that runs it, in an
// installed macOS bundle, with and without each of them.
void requireLiveServerLookup() {
  using Layout = LiveAutomationPanel::Layout;
  QTemporaryDir temporary;
  require(temporary.isValid(), "Cannot make a temporary folder");
  const QString root = temporary.path() + "/" + awkwardName();

  const QString contents = root + "/GroundZero.app/Contents";
  const QString mcp      = contents + "/Resources/mcp";
  writePackageFile(contents + "/MacOS/OpenToonz", true);
  writePackageFile(mcp + "/dist/cli.js", false);
  writePackageFile(mcp + "/node/bin/node", true);
  const QString system = "/usr/local/bin/node";
  auto server = LiveAutomationPanel::findLiveServer(contents + "/MacOS",
                                                    Layout::MacBundle, system);
  require(server.problem.isEmpty() && server.adapter == mcp + "/dist/cli.js" &&
              server.node == mcp + "/node/bin/node",
          "A macOS bundle did not find its adapter and its bundled Node.js "
          "before the Node.js of this computer");

  // The lines a path with a space and non-ASCII characters needs quoted.
#ifdef Q_OS_WIN
  const QString quote = "\"";
#else
  const QString quote = "'";
#endif
  const QString executable = contents + "/MacOS/OpenToonz";
  const auto lines    = LiveAutomationPanel::liveSetupLines(server, executable);
  const QString words = quote + server.node + quote + " " + quote +
                        server.adapter + quote + " --executable " + quote +
                        executable + quote + " --live-discover";
  require(lines.claude ==
                  "claude mcp add --scope user groundzero-live -- " + words &&
              lines.codex == "codex mcp add groundzero-live -- " + words,
          "The lines for a bundled path with a space and non-ASCII "
          "characters are not quoted as one word each");
  require(lines.codexToml.contains("command = \"" + server.node + "\"") &&
              lines.codexToml.contains("args = [\"" + server.adapter +
                                       "\", \"--executable\", \"" + executable +
                                       "\", \"--live-discover\"]"),
          "The Codex config block changed a bundled path with a space and "
          "non-ASCII characters");

  // Without a bundled Node.js, the one on this computer; without either, no
  // line, and the message names what is missing.
  require(QFile::remove(mcp + "/node/bin/node"), "Cannot remove a file");
  server = LiveAutomationPanel::findLiveServer(contents + "/MacOS",
                                               Layout::MacBundle, system);
  require(server.problem.isEmpty() && server.node == system,
          "A missing bundled Node.js did not fall back to this computer's");
  server = LiveAutomationPanel::findLiveServer(contents + "/MacOS",
                                               Layout::MacBundle, QString());
  require(server.node.isEmpty() && server.adapter == mcp + "/dist/cli.js" &&
              server.problem.contains("Node.js") &&
              server.problem.contains(
                  QDir::toNativeSeparators(mcp + "/node/bin/node")),
          "A missing Node.js was not named in the panel's message");
#ifndef Q_OS_WIN
  writePackageFile(mcp + "/node/bin/node", false);
  server = LiveAutomationPanel::findLiveServer(contents + "/MacOS",
                                               Layout::MacBundle, QString());
  require(server.node.isEmpty() && !server.problem.isEmpty(),
          "A bundled Node.js that cannot run was offered");
#endif
  writePackageFile(mcp + "/node/bin/node", true);
  require(QFile::remove(mcp + "/dist/cli.js"), "Cannot remove a file");
  server = LiveAutomationPanel::findLiveServer(contents + "/MacOS",
                                               Layout::MacBundle, system);
  require(server.adapter.isEmpty() && server.problem.contains("adapter") &&
              server.problem.contains(
                  QDir::toNativeSeparators(mcp + "/dist/cli.js")),
          "A missing adapter was not named in the panel's message");
  server = LiveAutomationPanel::findLiveServer(root + "/Nothing/Contents/MacOS",
                                               Layout::MacBundle, QString());
  require(server.adapter.isEmpty() && server.node.isEmpty() &&
              server.problem.contains("adapter") &&
              server.problem.contains("Node.js"),
          "An application with neither adapter nor Node.js was not refused");
  requireInstallFolderLookup(root);
}

class RawClient final {
public:
  void connect(const QString& endpoint, const QString& instance,
               const QString& token, int id) {
    m_socket = std::make_unique<QLocalSocket>();
    m_socket->connectToServer(endpoint);
    require(m_socket->waitForConnected(3000), "Cannot reach the live endpoint");
    send({{"protocol", Live::liveProtocol},
          {"build", GroundzeroAutomation::buildIdentity()},
          {"instance_id", instance},
          {"client_id", uuid(id)},
          {"token", token}});
  }
  void send(const QJsonObject& message) {
    const QByteArray frame =
        Live::frameMessage(message, Live::maximumRequestBytes);
    require(m_socket->write(frame) == frame.size(), "Cannot write a frame");
    m_socket->flush();
  }
  void request(const QString& id, const QString& method,
               const QJsonObject& params) {
    send({{"id", id}, {"method", method}, {"params", params}});
  }
  // The next complete frame, or an empty object while none has arrived.
  QJsonObject frame() {
    m_input += m_socket->readAll();
    if (m_input.size() < 4) return {};
    const quint32 size = qFromBigEndian<quint32>(
        reinterpret_cast<const uchar*>(m_input.constData()));
    if (m_input.size() < int(size) + 4) return {};
    const QByteArray body = m_input.mid(4, int(size));
    m_input.remove(0, int(size) + 4);
    return Live::parseMessage(body, Live::maximumResponseBytes);
  }
  bool connected() const {
    return m_socket && m_socket->state() == QLocalSocket::ConnectedState;
  }

private:
  std::unique_ptr<QLocalSocket> m_socket;
  QByteArray m_input;
};

class PanelRun final : public QObject {
public:
  PanelRun(QMainWindow* window, QString root,
           std::function<void(const QString&)> done)
      : QObject(window)
      , m_window(window)
      , m_root(std::move(root))
      , m_done(std::move(done)) {
    m_timer.setInterval(10);
    QObject::connect(&m_timer, &QTimer::timeout, this, [this]() { tick(); });
  }

  void start() {
    plan();
    m_clock.start();
    m_timer.start();
  }

private:
  struct Step {
    const char* name;
    std::function<bool()> poll;
  };

  void tick() {
    try {
      if (m_index >= m_steps.size()) return finish({});
      if (!m_steps[m_index].poll()) {
        if (m_clock.elapsed() > 8000)
          throw std::runtime_error(std::string("Panel step timed out: ") +
                                   m_steps[m_index].name);
        return;
      }
      ++m_index;
      m_clock.restart();
    } catch (const std::exception& error) {
      finish(QString::fromUtf8(error.what()));
    }
  }

  void finish(const QString& error) {
    m_timer.stop();
    QObject::disconnect(m_applyingSpy);
    m_clients.clear();
    if (!error.isEmpty() && Live::LiveUi::current())
      Live::LiveUi::current()->stop();
    auto done = m_done;
    deleteLater();
    done(error);
  }

  template <typename T>
  T* child(const char* name) {
    T* found = m_panel ? m_panel->findChild<T*>(name) : nullptr;
    require(found, "A Live Automation panel control is missing");
    return found;
  }

  QString status() { return child<QLabel>("liveStatus")->text(); }

  Live::Service& service() {
    require(Live::LiveUi::current() && Live::LiveUi::current()->service(),
            "The panel did not create a live service");
    return *Live::LiveUi::current()->service();
  }

  QString sessionPath() {
    const QString instance =
        service().panelState().value("instance_id").toString();
    for (const auto& found : Live::discoverInstances())
      if (found.instanceId == instance) return found.sessionPath;
    return {};
  }

  void attach(RawClient& client, int id) {
    const auto session = Live::SecuritySession::read(sessionPath());
    client.connect(session->endpoint(), session->instanceId(),
                   QString::fromLatin1(session->token()), id);
  }

  QJsonObject reply(RawClient& client) {
    const QJsonObject frame = client.frame();
    return frame;
  }

  QTreeWidgetItem* stepRow() {
    auto* steps = child<QTreeWidget>("liveSteps");
    return steps->topLevelItemCount() ? steps->topLevelItem(0) : nullptr;
  }

  QToolButton* revokeButton() {
    for (auto* button : child<QTreeWidget>("liveClients")
                            ->findChildren<QToolButton*>("liveRevoke"))
      if (button->property("client_id") == uuid(0xa1)) return button;
    return nullptr;
  }

  void plan() {
    // Open the panel by its command; before Connect nothing listens.
    m_steps.push_back(
        {"open", [this]() {
           require(!Live::LiveUi::current(),
                   "A live owner exists before the person pressed Connect");
           QAction* open = CommandManager::instance()->getAction(
               MI_OpenLiveAutomationPanel, false);
           require(open, "Windows > Live Automation is not registered");
           open->trigger();
           for (QWidget* widget : QApplication::allWidgets())
             if (auto* panel = dynamic_cast<LiveAutomationPanel*>(widget))
               m_panel = panel;
           require(m_panel && status() == QObject::tr("Off"),
                   "The Live Automation panel did not open Off");
           require(!m_window->findChild<QLabel*>("automationLiveStatus"),
                   "The status bar indicator exists before Connect");
           return true;
         }});
    m_steps.push_back(
        {"connect", [this]() {
           m_panel->setRoots({m_root});
           auto* mode = child<QComboBox>("liveMode");
           mode->setCurrentIndex(mode->findData("edit"));
           child<QAbstractButton>("liveConnect")->click();
           require(
               Live::LiveUi::current() && Live::LiveUi::current()->running(),
               "Connect did not start the live service");
           const QByteArray path = QFile::encodeName(sessionPath());
           require(!path.isEmpty(), "Connect did not publish a session file");
#ifndef Q_OS_WIN
           struct stat info{};
           require(::stat(path.constData(), &info) == 0 &&
                       (info.st_mode & 0777) == 0600,
                   "Connect did not publish a private session file");
#endif
           require(status() == QObject::tr("Listening"),
                   "The panel does not say Listening after Connect");
           require(service().panelState().value("roots") == QJsonArray{m_root},
                   "Connect did not grant the chosen folder");
           m_oldToken = QString::fromLatin1(
               Live::SecuritySession::read(sessionPath())->token());
           return true;
         }});
    m_steps.push_back({"attach", [this]() {
                         m_clients.resize(4);
                         attach(m_clients[0], 0xa1);
                         return true;
                       }});
    m_steps.push_back(
        {"hello", [this]() {
           const QJsonObject hello = reply(m_clients[0]);
           if (hello.isEmpty()) return false;
           require(hello.value("client_id") == uuid(0xa1),
                   "The panel's service did not authenticate the client");
           m_panel->refresh();
           return child<QTreeWidget>("liveClients")->topLevelItemCount() == 1;
         }});
    m_steps.push_back({"inspect", [this]() {
                         m_clients[0].request("status", "live.status", {});
                         return true;
                       }});
    m_steps.push_back({"epoch", [this]() {
                         const QJsonObject status = reply(m_clients[0]);
                         if (status.isEmpty()) return false;
                         m_epoch = status.value("result")
                                       .toObject()
                                       .value("scene_epoch")
                                       .toString();
                         m_clients[0].request("inspect", "live.inspect",
                                              {{"scene_epoch", m_epoch}});
                         return true;
                       }});
    m_steps.push_back(
        {"edit", [this]() {
           const QJsonObject inspected = reply(m_clients[0]);
           if (inspected.isEmpty()) return false;
           const QJsonObject result = inspected.value("result").toObject();
           // live.animation.set_keys on the camera x key at frame 10.
           for (const QJsonValue& item :
                result.value("stage_objects").toArray()) {
             if (item.toObject().value("kind") != "camera") continue;
             m_edit = {
                 {"instance_id", result.value("instance_id")},
                 {"scene_epoch", m_epoch},
                 {"operation_id", uuid(0xe1)},
                 {"expected_fingerprint", result.value("document_fingerprint")},
                 {"object_id", item.toObject().value("object_id")},
                 {"channel", "x"},
                 {"unit", "inch"},
                 {"keys",
                  QJsonArray{QJsonObject{{"frame", 10},
                                         {"value", 7},
                                         {"interpolation", "linear"}}}}};
             break;
           }
           require(!m_edit.isEmpty(), "The panel run found no camera");
           m_applyingSpy =
               QObject::connect(TApp::instance()->getCurrentXsheet(),
                                &TXsheetHandle::xsheetChanged, this,
                                [this]() { m_applyingSeen = status(); });
           m_clients[0].request("write", "live.animation.set_keys", m_edit);
           return true;
         }});
    m_steps.push_back(
        {"applied", [this]() {
           const QJsonObject written = reply(m_clients[0]);
           if (written.isEmpty()) return false;
           require(written.contains("result"), "The panel run's edit failed");
           QObject::disconnect(m_applyingSpy);
           require(
               m_applyingSeen ==
                   QObject::tr("Applying: %1").arg("live.animation.set_keys"),
               "The panel did not show Applying during the commit");
           m_panel->refresh();
           return stepRow() &&
                  stepRow()->data(2, Qt::UserRole).toString() == "in_history";
         }});
    m_steps.push_back({"undo", [this]() {
                         QAction* undo = CommandManager::instance()->getAction(
                             MI_Undo, false);
                         require(undo, "The editor's Undo is unavailable");
                         undo->trigger();
                         m_panel->refresh();
                         return stepRow() &&
                                stepRow()->data(2, Qt::UserRole) == "undone";
                       }});
    // D-LC-11 through the panel: an ask_person open waits, the panel shows
    // the question, and the person's Cancel button completes the receipt.
    m_steps.push_back(
        {"ask-inspect", [this]() {
           m_cleanScene = m_root + "/panel-clean.tnz";
           ToonzScene clean;
           TProjectManager::instance()->initializeScene(&clean);
           clean.save(TFilePath(m_cleanScene.toStdWString()));
           require(QFileInfo(m_cleanScene).isFile(),
                   "The panel run could not save its scene to open");
           TApp::instance()->getCurrentScene()->setDirtyFlag(true);
           m_clients[0].request("ask-read", "live.inspect",
                                {{"scene_epoch", m_epoch}});
           return true;
         }});
    m_steps.push_back(
        {"ask", [this]() {
           const QJsonObject inspected = reply(m_clients[0]);
           if (inspected.isEmpty()) return false;
           const QJsonObject result = inspected.value("result").toObject();
           QFile file(m_cleanScene);
           require(file.open(QIODevice::ReadOnly),
                   "The panel run's scene cannot be read");
           m_clients[0].request(
               "ask-open", "live.document.open",
               {{"instance_id", result.value("instance_id")},
                {"scene_epoch", m_epoch},
                {"operation_id", uuid(0xe5)},
                {"expected_fingerprint", result.value("document_fingerprint")},
                {"source", "path"},
                {"root", QFileInfo(m_root).fileName()},
                {"path", QFileInfo(m_cleanScene).fileName()},
                {"expected_sha256",
                 QString::fromLatin1(
                     QCryptographicHash::hash(file.readAll(),
                                              QCryptographicHash::Sha256)
                         .toHex())},
                {"unsaved_policy", "ask_person"}});
           return true;
         }});
    m_steps.push_back(
        {"asked", [this]() {
           const QJsonObject asked = reply(m_clients[0]);
           if (asked.isEmpty()) return false;
           const QJsonObject result = asked.value("result").toObject();
           require(result.value("outcome") == "awaiting_person" &&
                       result.value("state") == "pending",
                   "ask_person did not wait for the person");
           m_panel->refresh();
           require(child<QWidget>("liveQuestion")->isVisible(),
                   "The panel does not show the agent's question");
           child<QAbstractButton>("liveAnswerCancel")->click();
           require(!child<QWidget>("liveQuestion")->isVisible(),
                   "The answered question is still shown");
           m_clients[0].request("ask-receipt", "live.receipt",
                                {{"operation_id", uuid(0xe5)}});
           return true;
         }});
    m_steps.push_back(
        {"answered", [this]() {
           const QJsonObject receipt = reply(m_clients[0]);
           if (receipt.isEmpty()) return false;
           const QJsonObject result = receipt.value("result").toObject();
           const QJsonObject open   = result.value("result").toObject();
           require(result.value("state") == "completed" &&
                       open.value("outcome") == "cancelled" &&
                       open.value("reason") == "person_cancelled",
                   "The panel's Cancel did not complete the open's receipt");
           TApp::instance()->getCurrentScene()->setDirtyFlag(false);
           return true;
         }});
    m_steps.push_back(
        {"revoke", [this]() {
           // A write queued but not yet run when the person revokes is refused.
           QJsonObject queued = m_edit;
           queued.insert("operation_id", uuid(0xe2));
           m_clients[0].request("queued", "live.animation.set_keys", queued);
           QElapsedTimer wait;
           wait.start();
           while (wait.elapsed() < 200) m_clients[0].frame();
           QToolButton* revoke = revokeButton();
           require(revoke, "The client row has no Revoke button");
           revoke->click();
           require(!service().panelState().value("admission_open").toBool(),
                   "Revoke did not close admission of new clients");
           return true;
         }});
    m_steps.push_back(
        {"revoked", [this]() {
           m_clients[0].frame();
           if (m_clients[0].connected()) return false;
           const auto session = Live::SecuritySession::read(sessionPath());
           m_newToken         = QString::fromLatin1(session->token());
           require(m_newToken != m_oldToken, "Revoke did not rotate the token");
           m_clients[1].connect(session->endpoint(), session->instanceId(),
                                m_newToken, 0xa2);
           return true;
         }});
    m_steps.push_back(
        {"closed", [this]() {
           const QJsonObject refused = reply(m_clients[1]);
           if (refused.isEmpty()) return false;
           require(refused.value("error").toObject().value("code") ==
                       "admission_closed",
                   "A new client was admitted while admission was closed");
           m_panel->refresh();
           child<QAbstractButton>("liveAllowClients")->click();
           const auto session = Live::SecuritySession::read(sessionPath());
           m_clients[2].connect(session->endpoint(), session->instanceId(),
                                m_oldToken, 0xa3);
           m_clients[3].connect(session->endpoint(), session->instanceId(),
                                m_newToken, 0xa4);
           return true;
         }});
    m_steps.push_back({"allowed", [this]() {
                         const QJsonObject hello = reply(m_clients[3]);
                         m_clients[2].frame();
                         if (hello.isEmpty() || m_clients[2].connected())
                           return false;
                         require(
                             hello.value("client_id") == uuid(0xa4),
                             "Allow New Clients did not admit the new token");
                         m_clients[3].request("receipt", "live.receipt",
                                              {{"operation_id", uuid(0xe2)}});
                         return true;
                       }});
    m_steps.push_back(
        {"queued-refused", [this]() {
           const QJsonObject receipt = reply(m_clients[3]);
           if (receipt.isEmpty()) return false;
           const QString state =
               receipt.value("result").toObject().value("state").toString();
           require(state == "rejected" || state == "unknown",
                   "A call queued by a revoked client was applied");
           return true;
         }});
    m_steps.push_back(
        {"copy", [this]() {
           requireQuickStartLines();
           requireLiveServerLookup();
           // The panel offers its lines exactly when it found its server.
           const auto own = LiveAutomationPanel::thisLiveServer();
           auto* message  = child<QLabel>("liveSetupMessage");
           require(
               message->isHidden() == own.problem.isEmpty() &&
                   (own.problem.isEmpty() || message->text() == own.problem),
               "The panel does not show what its own server lookup found");
           const auto server = LiveAutomationPanel::LiveServer{
               "/opt/node dir/bin/node", "/opt/gz dir/mcp/dist/cli.js", {}};
           m_panel->showServer(server);
           const auto setup = LiveAutomationPanel::liveSetupLines(
               server, QCoreApplication::applicationFilePath());
           const QString lines[] = {setup.claude, setup.codex, setup.codexToml};
           const char* buttons[] = {"liveCopyClaude", "liveCopyCodex",
                                    "liveCopyCodexConfig"};
           require(message->isHidden(),
                   "The panel shows a problem for a server that was found");
           for (int index = 0; index < 3; ++index) {
             child<QAbstractButton>(buttons[index])->click();
             const QString copied = QApplication::clipboard()->text();
             require(
                 copied == lines[index] && copied.contains("--live-discover") &&
                     copied.contains(QCoreApplication::applicationFilePath()),
                 "A copy button did not put its setup line on the clipboard");
           }
           require(
               setup.claude.startsWith(
                   "claude mcp add --scope user groundzero-live -- ") &&
                   setup.codex.startsWith("codex mcp add groundzero-live -- "),
               "The setup lines are not the Claude Code and Codex commands");
           // A server that was not found offers no line, only what is missing.
           LiveAutomationPanel::LiveServer missing;
           missing.problem = "Node.js is missing.";
           m_panel->showServer(missing);
           require(!message->isHidden() && message->text() == missing.problem,
                   "The panel did not say what is missing");
           for (const char* button : buttons)
             require(child<QAbstractButton>(button)->isHidden(),
                     "A copy button is offered for a line that cannot work");
           m_panel->showServer(own);
           return true;
         }});
    m_steps.push_back({"disconnect", [this]() {
                         m_sessionPath = sessionPath();
                         child<QAbstractButton>("liveDisconnect")->click();
                         require(!Live::LiveUi::current()->running() &&
                                     status() == QObject::tr("Off"),
                                 "Disconnect left the service running");
                         require(!QFileInfo::exists(m_sessionPath),
                                 "Disconnect left the session file");
                         return true;
                       }});
    m_steps.push_back({"cut", [this]() {
                         m_clients[3].frame();
                         return !m_clients[3].connected();
                       }});
  }

  QMainWindow* m_window;
  QString m_root;
  std::function<void(const QString&)> m_done;
  QPointer<LiveAutomationPanel> m_panel;
  std::vector<Step> m_steps;
  std::vector<RawClient> m_clients;
  size_t m_index = 0;
  QTimer m_timer;
  QElapsedTimer m_clock;
  QString m_epoch, m_oldToken, m_newToken, m_applyingSeen, m_sessionPath;
  QJsonObject m_edit;
  QString m_cleanScene;
  QMetaObject::Connection m_applyingSpy;
};

}  // namespace

void runNativeLivePanelTests(QMainWindow* window, const QString& root,
                             std::function<void(const QString&)> done) {
  auto* run = new PanelRun(window, root, std::move(done));
  run->start();
}
