#pragma once

#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <QWidget>

class QComboBox;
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

  // The two setup lines the copy buttons put on the clipboard, in one place:
  // Claude Code first, Codex second. Both start the same server command.
  static QStringList setupLines();

private:
  void build();
  void listen();
  void showStatus();
  void showClients(const QJsonObject& state);
  void showSteps(const QJsonObject& state);
  void showCatalog(const QString& mode);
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
  QLineEdit* m_lines[2]       = {nullptr, nullptr};
  QTimer m_timer;
  QString m_catalogMode;
  QString m_shownClients;
  QString m_shownSteps;
  QString m_applyingTool;
  bool m_listening = false;
};
