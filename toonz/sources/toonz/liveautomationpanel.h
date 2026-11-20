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

// Window > Live Automation: lets the person connect an MCP client to this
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
  // This application's live server, as the copy buttons give it.
  static SetupLines liveSetupLines();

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
  QLineEdit* m_lines[3]       = {nullptr, nullptr, nullptr};
  QTimer m_timer;
  QString m_catalogMode;
  QString m_shownClients;
  QString m_shownSteps;
  QString m_applyingTool;
  bool m_listening = false;
};
