#include "liveautomationpanel.h"

#include "automation_live.h"
#include "automation_live_protocol.h"
#include "automation_live_startup.h"
#include "tapp.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

using GroundzeroAutomation::Error;
namespace Live = GroundzeroAutomation::Live;

namespace {

const char rootsKey[] = "LiveAutomation/LastRoots";

Live::LiveUi* liveUi() { return Live::LiveUi::current(); }

QString when(double milliseconds) {
  return QDateTime::fromMSecsSinceEpoch(qint64(milliseconds))
      .toString("HH:mm:ss");
}

QString stateWords(const QString& state) {
  if (state == "in_history") return QObject::tr("In history");
  if (state == "undone") return QObject::tr("Undone");
  if (state == "discarded") return QObject::tr("Replaced by a later edit");
  if (state == "trimmed") return QObject::tr("Trimmed from history");
  if (state == "reset") return QObject::tr("History cleared");
  return state;
}

// The quick start's word rules (tools/mcp/src/doctor.ts): a word made only of
// these characters is written as it is, any other is quoted.
bool plainWord(const QString& word, bool windows) {
  static const QString plain =
      "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
      "_/.,:=@%+-";
  if (word.isEmpty()) return false;
  for (const QChar character : word)
    if (!plain.contains(character) && !(windows && character == '\\'))
      return false;
  return true;
}

// POSIX single quotes, or double quotes on Windows, when a word needs them.
QString shellWord(const QString& word, bool windows) {
  if (plainWord(word, windows)) return word;
  QString quoted = word;
  if (windows) return "\"" + quoted.replace("\"", "\\\"") + "\"";
  return "'" + quoted.replace("'", "'\\''") + "'";
}

// A TOML basic string written as JSON.stringify writes it, DEL escaped.
QString tomlString(const QString& value) {
  QString result = "\"";
  for (const QChar character : value) {
    const ushort code = character.unicode();
    if (character == '"' || character == '\\')
      result += QString("\\") + character;
    else if (code == '\b')
      result += "\\b";
    else if (code == '\f')
      result += "\\f";
    else if (code == '\n')
      result += "\\n";
    else if (code == '\r')
      result += "\\r";
    else if (code == '\t')
      result += "\\t";
    else if (code < 0x20)
      result += QString("\\u%1").arg(code, 4, 16, QChar('0'));
    else if (code == 0x7f)
      result += "\\u007F";
    else
      result += character;
  }
  return result + "\"";
}

// A Node.js on this computer. The desktop's own PATH lacks the usual install
// folders, so they are searched too. Empty when there is none.
QString systemNodePath() {
  QString found = QStandardPaths::findExecutable("node");
  if (found.isEmpty())
    found = QStandardPaths::findExecutable(
        "node", {"/opt/homebrew/bin", "/usr/local/bin"});
  return found;
}

bool isRunnable(const QString& path) {
  const QFileInfo info(path);
  return info.isFile() && info.isExecutable();
}

}  // namespace

LiveAutomationPanel::LiveServer LiveAutomationPanel::findLiveServer(
    const QString& applicationDir, Layout layout, const QString& systemNode) {
  const QDir application(applicationDir);
  const QString mcp     = QDir::cleanPath(application.filePath(
      layout == Layout::MacBundle ? "../Resources/mcp" : "mcp"));
  const QString adapter = mcp + "/dist/cli.js";
  const QString bundledNode =
      mcp +
      (layout == Layout::WindowsFolder ? "/node/node.exe" : "/node/bin/node");
  LiveServer server;
  if (QFileInfo(adapter).isFile()) server.adapter = adapter;
  if (isRunnable(bundledNode))
    server.node = bundledNode;
  else if (!systemNode.isEmpty())
    server.node = systemNode;
  const QString fix = tr("Reinstall GroundZero from its archive.");
  if (server.adapter.isEmpty() && server.node.isEmpty())
    server.problem =
        tr("This copy of GroundZero has no MCP adapter (expected at %1) and "
           "no Node.js (expected at %2, and none is installed on this "
           "computer), so there is no line to copy. %3")
            .arg(QDir::toNativeSeparators(adapter),
                 QDir::toNativeSeparators(bundledNode), fix);
  else if (server.adapter.isEmpty())
    server.problem =
        tr("This copy of GroundZero has no MCP adapter (expected at %1), so "
           "there is no line to copy. %2")
            .arg(QDir::toNativeSeparators(adapter), fix);
  else if (server.node.isEmpty())
    server.problem =
        tr("No Node.js was found: this copy of GroundZero bundles none "
           "(expected at %1) and none is installed on this computer, so "
           "there is no line to copy. %2 Or install Node.js 22 from "
           "nodejs.org.")
            .arg(QDir::toNativeSeparators(bundledNode), fix);
  return server;
}

LiveAutomationPanel::LiveServer LiveAutomationPanel::thisLiveServer() {
#if defined(Q_OS_MACOS)
  const Layout layout = Layout::MacBundle;
#elif defined(Q_OS_WIN)
  const Layout layout = Layout::WindowsFolder;
#else
  const Layout layout = Layout::UnixFolder;
#endif
  return findLiveServer(QCoreApplication::applicationDirPath(), layout,
                        systemNodePath());
}

LiveAutomationPanel::SetupLines LiveAutomationPanel::setupLines(
    const QString& name, const QString& node, const QStringList& args,
    bool windows) {
  QStringList words{shellWord(node, windows)};
  QStringList toml;
  for (const QString& arg : args) {
    words.append(shellWord(arg, windows));
    toml.append(tomlString(arg));
  }
  const QString command = words.join(' ');
  return {QString("claude mcp add --scope user %1 -- %2").arg(name, command),
          QString("codex mcp add %1 -- %2").arg(name, command),
          QStringList{QString("[mcp_servers.%1]").arg(name),
                      "command = " + tomlString(node),
                      "args = [" + toml.join(", ") + "]",
                      "startup_timeout_sec = 30", "tool_timeout_sec = 120"}
              .join('\n')};
}

LiveAutomationPanel::SetupLines LiveAutomationPanel::liveSetupLines(
    const LiveServer& server, const QString& executable) {
#ifdef Q_OS_WIN
  const bool windows = true;
#else
  const bool windows = false;
#endif
  return setupLines(
      "groundzero-live", server.node,
      {server.adapter, "--executable", executable, "--live-discover"}, windows);
}

LiveAutomationPanel::LiveAutomationPanel(QWidget* parent) : QWidget(parent) {
  setObjectName("LiveAutomationPanel");
  build();
  const QStringList last = QSettings().value(rootsKey).toStringList();
  setRoots(last);
  m_timer.setInterval(250);
  QObject::connect(&m_timer, &QTimer::timeout, this, [this]() { refresh(); });
  m_timer.start();
  if (liveUi()) listen();
  refresh();
}

LiveAutomationPanel::~LiveAutomationPanel() = default;

void LiveAutomationPanel::build() {
  auto* layout = new QVBoxLayout(this);
  m_status     = new QLabel(tr("Off"), this);
  m_status->setObjectName("liveStatus");
  m_message = new QLabel(this);
  m_message->setObjectName("liveMessage");
  m_message->setWordWrap(true);
  layout->addWidget(m_status);
  layout->addWidget(m_message);

  auto* connectBox = new QGroupBox(tr("Connect"), this);
  auto* connectRow = new QVBoxLayout(connectBox);
  m_mode           = new QComboBox(connectBox);
  m_mode->setObjectName("liveMode");
  m_mode->addItem(tr("Inspect only"), "inspect");
  m_mode->addItem(tr("Edit"), "edit");
  connectRow->addWidget(m_mode);
  connectRow->addWidget(
      new QLabel(tr("Folders the agent may open and save:"), connectBox));
  m_roots = new QListWidget(connectBox);
  m_roots->setObjectName("liveRoots");
  connectRow->addWidget(m_roots);
  auto* rootButtons = new QHBoxLayout;
  m_addRoot         = new QPushButton(tr("Add Folder..."), connectBox);
  m_removeRoot      = new QPushButton(tr("Remove"), connectBox);
  rootButtons->addWidget(m_addRoot);
  rootButtons->addWidget(m_removeRoot);
  connectRow->addLayout(rootButtons);
  auto* buttons = new QHBoxLayout;
  m_connect     = new QPushButton(tr("Connect"), connectBox);
  m_connect->setObjectName("liveConnect");
  m_disconnect = new QPushButton(tr("Disconnect"), connectBox);
  m_disconnect->setObjectName("liveDisconnect");
  buttons->addWidget(m_connect);
  buttons->addWidget(m_disconnect);
  connectRow->addLayout(buttons);
  layout->addWidget(connectBox);

  layout->addWidget(new QLabel(tr("Clients"), this));
  m_clients = new QTreeWidget(this);
  m_clients->setObjectName("liveClients");
  m_clients->setHeaderLabels(
      {tr("Client"), tr("Process"), tr("Since"), tr("Calls"), ""});
  m_clients->setRootIsDecorated(false);
  layout->addWidget(m_clients);
  m_allowClients = new QPushButton(tr("Allow New Clients"), this);
  m_allowClients->setObjectName("liveAllowClients");
  layout->addWidget(m_allowClients);

  layout->addWidget(new QLabel(tr("Agent steps"), this));
  m_steps = new QTreeWidget(this);
  m_steps->setObjectName("liveSteps");
  m_steps->setHeaderLabels({tr("Time"), tr("Step"), tr("State")});
  m_steps->setRootIsDecorated(false);
  layout->addWidget(m_steps);

  // D-LC-11: the agent's open asks the person what to do with unsaved work.
  m_question = new QGroupBox(tr("The agent asks"), this);
  m_question->setObjectName("liveQuestion");
  auto* question = new QVBoxLayout(m_question);
  m_questionText = new QLabel(m_question);
  m_questionText->setWordWrap(true);
  question->addWidget(m_questionText);
  auto* answers             = new QHBoxLayout;
  const char* answerNames[] = {"liveAnswerSaveAll", "liveAnswerSaveScene",
                               "liveAnswerDiscard", "liveAnswerCancel"};
  const char* answerKeys[]  = {"save_all", "save_scene", "discard", "cancel"};
  const QString answerLabels[] = {tr("Save All"), tr("Save Scene"),
                                  tr("Discard"), tr("Cancel")};
  for (int index = 0; index < 4; ++index) {
    auto* button = new QPushButton(answerLabels[index], m_question);
    button->setObjectName(answerNames[index]);
    const QString key = answerKeys[index];
    QObject::connect(button, &QPushButton::clicked, this, [this, key]() {
      try {
        if (liveUi() && liveUi()->service())
          liveUi()->service()->answerQuestion(key);
        refresh();
      } catch (const Error& error) {
        m_questionText->setText(error.message);
      }
    });
    answers->addWidget(button);
  }
  question->addLayout(answers);
  m_question->hide();
  layout->addWidget(m_question);

  layout->addWidget(new QLabel(tr("What the agent may do"), this));
  m_catalog = new QListWidget(this);
  m_catalog->setObjectName("liveCatalog");
  layout->addWidget(m_catalog);

  layout->addWidget(new QLabel(tr("Set up a client"), this));
  m_setupMessage = new QLabel(this);
  m_setupMessage->setObjectName("liveSetupMessage");
  m_setupMessage->setWordWrap(true);
  layout->addWidget(m_setupMessage);
  const char* names[]    = {"liveCopyClaude", "liveCopyCodex",
                            "liveCopyCodexConfig"};
  const QString labels[] = {tr("Copy for Claude Code"), tr("Copy for Codex"),
                            tr("Copy Codex config")};
  for (int index = 0; index < 3; ++index) {
    auto* row      = new QHBoxLayout;
    m_lines[index] = new QLineEdit(this);
    m_lines[index]->setReadOnly(true);
    m_copy[index] = new QPushButton(labels[index], this);
    m_copy[index]->setObjectName(names[index]);
    QObject::connect(m_copy[index], &QPushButton::clicked, this,
                     [this, index]() { copyLine(index); });
    row->addWidget(m_lines[index]);
    row->addWidget(m_copy[index]);
    layout->addLayout(row);
  }
  showServer(thisLiveServer());

  QObject::connect(m_connect, &QPushButton::clicked, this,
                   [this]() { connectService(); });
  QObject::connect(m_disconnect, &QPushButton::clicked, this,
                   [this]() { disconnectService(); });
  QObject::connect(m_addRoot, &QPushButton::clicked, this,
                   [this]() { addRoot(); });
  QObject::connect(m_removeRoot, &QPushButton::clicked, this,
                   [this]() { delete m_roots->currentItem(); });
  QObject::connect(m_allowClients, &QPushButton::clicked, this, [this]() {
    if (liveUi() && liveUi()->service()) liveUi()->service()->allowNewClients();
    refresh();
  });
}

void LiveAutomationPanel::listen() {
  if (m_listening || !liveUi()) return;
  m_listening = true;
  QPointer<LiveAutomationPanel> self(this);
  liveUi()->onChanged([self]() {
    if (self) self->refresh();
  });
  liveUi()->onApplying(
      [self](const QString& tool, const QString&, bool active) {
        if (self) self->applying(tool, active);
      });
}

void LiveAutomationPanel::setRoots(const QStringList& roots) {
  m_roots->clear();
  for (const QString& root : roots)
    if (QFileInfo(root).isDir()) m_roots->addItem(root);
}

void LiveAutomationPanel::addRoot() {
  const QString folder =
      QFileDialog::getExistingDirectory(this, tr("Folder the agent may use"));
  if (folder.isEmpty()) return;
  const QString canonical = QFileInfo(folder).canonicalFilePath();
  if (m_roots->findItems(canonical, Qt::MatchExactly).isEmpty())
    m_roots->addItem(canonical);
}

void LiveAutomationPanel::connectService() {
  QStringList roots;
  for (int index = 0; index < m_roots->count(); ++index)
    roots.append(m_roots->item(index)->text());
  Live::Options options{m_mode->currentData().toString(), QString(), roots};
  auto* window = TApp::instance()->getMainWindow();
  try {
    Live::LiveUi::forWindow(*qApp, *window);
    listen();
    liveUi()->connect(options);
    QSettings().setValue(rootsKey, roots);
    m_message->clear();
  } catch (const Error& error) {
    m_message->setText(error.message);
  } catch (const std::exception&) {
    m_message->setText(tr("Live automation could not start."));
  }
  refresh();
}

void LiveAutomationPanel::disconnectService() {
  if (liveUi()) liveUi()->stop();
  refresh();
}

void LiveAutomationPanel::revoke(const QString& clientId) {
  try {
    if (liveUi() && liveUi()->service())
      liveUi()->service()->revokeClient(clientId);
  } catch (const Error& error) {
    m_message->setText(error.message);
  }
  refresh();
}

void LiveAutomationPanel::showServer(const LiveServer& server) {
  const bool found = server.problem.isEmpty();
  const SetupLines setup =
      found ? liveSetupLines(server, QCoreApplication::applicationFilePath())
            : SetupLines();
  const QString lines[] = {setup.claude, setup.codex, setup.codexToml};
  m_setupMessage->setText(server.problem);
  m_setupMessage->setVisible(!found);
  for (int index = 0; index < 3; ++index) {
    m_lines[index]->setText(lines[index]);
    m_lines[index]->setVisible(found);
    m_copy[index]->setVisible(found);
  }
}

void LiveAutomationPanel::copyLine(int index) {
  QApplication::clipboard()->setText(m_lines[index]->text());
  m_message->setText(tr("Copied. Paste it in a terminal."));
}

void LiveAutomationPanel::applying(const QString& tool, bool active) {
  m_applyingTool = active ? tool : QString();
  showStatus();
}

void LiveAutomationPanel::showStatus() {
  const bool running = liveUi() && liveUi()->running();
  m_connect->setEnabled(!running);
  m_disconnect->setEnabled(running);
  m_mode->setEnabled(!running);
  m_addRoot->setEnabled(!running);
  m_removeRoot->setEnabled(!running);
  if (!running) {
    m_status->setText(tr("Off"));
    return;
  }
  const QJsonObject state = liveUi()->service()->panelState();
  const int clients       = state.value("clients").toArray().size();
  if (!m_applyingTool.isEmpty())
    m_status->setText(tr("Applying: %1").arg(m_applyingTool));
  else if (clients)
    m_status->setText(tr("%n client(s)", "", clients));
  else
    m_status->setText(tr("Listening"));
}

static QString shown(const QJsonValue& value) {
  return QString::fromUtf8(
      QJsonDocument(QJsonObject{{"v", value}}).toJson(QJsonDocument::Compact));
}

// Rebuilt only when the clients change, so a Revoke button is never replaced
// under the person's click.
void LiveAutomationPanel::showClients(const QJsonObject& state) {
  m_allowClients->setVisible(state.contains("admission_open") &&
                             !state.value("admission_open").toBool());
  const QString key = shown(state.value("clients"));
  if (key == m_shownClients) return;
  m_shownClients = key;
  m_clients->clear();
  for (const QJsonValue& value : state.value("clients").toArray()) {
    const QJsonObject client = value.toObject();
    const QString id         = client.value("client_id").toString();
    const QString chain      = client.value("chain").toString();
    auto* item               = new QTreeWidgetItem(
        m_clients, {chain.isEmpty() ? tr("Client") : chain,
                    QString::number(qint64(client.value("pid").toDouble())),
                    when(client.value("since").toDouble()),
                    QString::number(client.value("calls").toInt()), ""});
    item->setData(0, Qt::UserRole, id);
    auto* revoke = new QToolButton(m_clients);
    revoke->setText(tr("Revoke"));
    revoke->setObjectName("liveRevoke");
    revoke->setProperty("client_id", id);
    QObject::connect(revoke, &QToolButton::clicked, this,
                     [this, id]() { this->revoke(id); });
    m_clients->setItemWidget(item, 4, revoke);
  }
}

void LiveAutomationPanel::showSteps(const QJsonObject& state) {
  const QString key = shown(state.value("steps"));
  if (key == m_shownSteps) return;
  m_shownSteps = key;
  m_steps->clear();
  for (const QJsonValue& value : state.value("steps").toArray()) {
    const QJsonObject step = value.toObject();
    auto* item             = new QTreeWidgetItem(
        m_steps, {when(step.value("created_at").toDouble()),
                  step.value("label").toString(),
                  stateWords(step.value("state").toString())});
    item->setData(0, Qt::UserRole, step.value("entry_id").toString());
    item->setData(2, Qt::UserRole, step.value("state").toString());
    item->setToolTip(
        1, tr("Operation %1").arg(step.value("operation_id").toString()));
  }
}

void LiveAutomationPanel::showCatalog(const QString& mode) {
  if (mode == m_catalogMode) return;
  m_catalogMode = mode;
  m_catalog->clear();
  const QJsonArray tools =
      Live::capabilities(mode, m_roots->count() > 0).value("tools").toArray();
  for (const QJsonValue& value : tools) {
    const QJsonObject tool = value.toObject();
    const bool write =
        !tool.value("annotations").toObject().value("readOnlyHint").toBool();
    QString text = tool.value("description").toString();
    if (write && mode != "edit") text = tr("Needs Edit: %1").arg(text);
    m_catalog->addItem(text);
  }
}

void LiveAutomationPanel::showQuestion(const QJsonObject& question) {
  m_question->setVisible(!question.isEmpty());
  if (question.isEmpty()) return;
  m_questionText->setText(
      (question.value("revert").toBool()
           ? tr("The agent wants to revert to %1.")
           : tr("The agent wants to open %1."))
          .arg(question.value("target").toString()) +
      " " +
      tr("The current scene has unsaved changes. Save them first, discard "
         "them, or cancel."));
}

void LiveAutomationPanel::refresh() {
  showStatus();
  const bool running = liveUi() && liveUi()->running();
  const QJsonObject state =
      running ? liveUi()->service()->panelState() : QJsonObject();
  showClients(state);
  if (running) showSteps(state);
  showQuestion(state.value("question").toObject());
  showCatalog(running ? state.value("mode").toString()
                      : m_mode->currentData().toString());
}
