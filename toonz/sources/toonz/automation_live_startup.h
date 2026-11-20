#pragma once

#include "automation_live.h"

#include <QApplication>

class QMainWindow;

namespace GroundzeroAutomation {
namespace Live {

class Application final : public QApplication {
public:
  using QApplication::QApplication;
  bool notify(QObject* receiver, QEvent* event) override;
};

// Compact argv without changing ordinary GUI arguments; disabled mode is empty.
// Throws Error for conflicting launch modes before creating any native
// resources.
Options parseLiveOptions(int& argc, char* argv[]);

class LiveUi final {
public:
  // The window and application must outlive this GUI-thread owner.
  LiveUi(QApplication& application, QMainWindow& window, Options options);
  ~LiveUi();
  LiveUi(const LiveUi&)            = delete;
  LiveUi& operator=(const LiveUi&) = delete;
  // The owner the launcher or the panel made, if any.
  static LiveUi* current();
  // The current owner, or a new one the Live Automation panel uses; it is
  // released when the application quits.
  static LiveUi& forWindow(QApplication& application, QMainWindow& window);
  // Start with the launch options.
  void start();
  // Start a new service instance with these options (the panel's Connect);
  // an empty session path means the per-user discovery directory.
  void connect(Options options);
  void stop();
  bool running() const;
  // The current or last service instance; null before the first connect.
  Service* service() const;
  void onChanged(std::function<void()> listener);
  void onApplying(ApplyingListener listener);

private:
  class Impl;
  std::unique_ptr<Impl> m_impl;
};

}  // namespace Live
}  // namespace GroundzeroAutomation
