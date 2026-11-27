#pragma once

#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <QWidget>

class QComboBox;
class QGroupBox;
class QJsonObject;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTreeWidget;

// Windows > Live Automation: lets the person connect an MCP client to this
// editor, see who is attached and what the agent changed, and revoke a client.
// Off at every launch; nothing listens until Connect is pressed (D-LC-21).
class LiveAutomationPanel final : public QWidget {
public:
  explicit LiveAutomationPanel(QWidget* parent = nullptr);
  ~LiveAutomationPanel() override;

  // The folders offered at Connect. The Add Folder button asks for one.
  void setRoots(const QStringList& roots);
  void connectService();
  void disconnectService();
  void refresh();

  // What adds a server to each client, by the quick start's rules
  // (contracts/quickstart D-QS-8, tools/mcp/src/doctor.ts setupLines): the
  // Claude Code line, the Codex line and the equivalent Codex config block.
  struct SetupLines {
    QString claude;
    QString codex;
    QString codexToml;
  };
  static SetupLines setupLines(const QString& name, const QString& node,
                               const QStringList& args, bool windows);

  // The adapter this application ships and the Node.js that runs it. Both
  // are absolute paths of files that exist, or empty; when either is empty,
  // problem says in plain words what is missing and what to do about it.
  struct LiveServer {
    QString node;
    QString adapter;
    QString problem;
  };
  // Where an installed application keeps its adapter, relative to the folder
  // of its executable: a macOS bundle (Contents/MacOS next to
  // Contents/Resources/mcp), or an install folder with mcp beside the
  // executable.
  enum class Layout { MacBundle, WindowsFolder, UnixFolder };
  // Find the adapter and a Node.js for an application whose executable is in
  // applicationDir: the Node.js the installation bundles first, then
  // systemNode, which the caller found on this computer (empty when none).
  static LiveServer findLiveServer(const QString& applicationDir, Layout layout,
                                   const QString& systemNode);
  // This running application's live server.
  static LiveServer thisLiveServer();
  // The lines that add a found server, with the application it drives, to
  // each client.
  static SetupLines liveSetupLines(const LiveServer& server,
                                   const QString& executable);
  // Offer the copy lines for a found server, or say what is missing.
  void showServer(const LiveServer& server);

private:
  void build();
  void listen();
  void showStatus();
  void showClients(const QJsonObject& state);
  void showSteps(const QJsonObject& state);
  void showCatalog(const QString& mode);
  void showQuestion(const QJsonObject& question);
  void revoke(const QString& clientId);
  void addRoot();
  void copyLine(int index);
  void applying(const QString& tool, bool active);

  QComboBox* m_mode           = nullptr;
  QListWidget* m_roots        = nullptr;
  QPushButton* m_addRoot      = nullptr;
  QPushButton* m_removeRoot   = nullptr;
  QPushButton* m_connect      = nullptr;
  QPushButton* m_disconnect   = nullptr;
  QPushButton* m_allowClients = nullptr;
  QLabel* m_status            = nullptr;
  QLabel* m_message           = nullptr;
  QTreeWidget* m_clients      = nullptr;
  QTreeWidget* m_steps        = nullptr;
  QListWidget* m_catalog      = nullptr;
  QGroupBox* m_question       = nullptr;
  QLabel* m_questionText      = nullptr;
  QLabel* m_setupMessage      = nullptr;
  QLineEdit* m_lines[3]       = {nullptr, nullptr, nullptr};
  QPushButton* m_copy[3]      = {nullptr, nullptr, nullptr};
  QTimer m_timer;
  QString m_catalogMode;
  QString m_shownClients;
  QString m_shownSteps;
  QString m_applyingTool;
  bool m_listening = false;
};
