#pragma once

#include "automation.h"

#include <functional>
#include <memory>

namespace GroundzeroAutomation {
namespace Live {

struct Options final {
  QString mode;
  QString sessionPath;
  // Canonical folders the person granted for live file tools (R-F1).
  QStringList roots;
};

// A folder the person granted for live file tools, named by a short label.
struct LiveRoot final {
  QString label;
  QString path;
};
// Labels are the folder names, made unique with a numeric suffix.
QList<LiveRoot> labelRoots(const QStringList& roots);

// Called on the GUI thread when a live write or agent undo starts committing
// (active) and when it ends; the panel shows Applying.
using ApplyingListener = std::function<void(
    const QString& tool, const QString& client, bool active)>;

// The GUI supplies current native history, producer, tool, and lifecycle
// guards.
using BusyProbe = std::function<QStringList()>;

// Construction and every method run on the GUI thread. Start only after the
// normal editor has entered its outer event loop; destruction revokes the
// grant.
class Service final {
public:
  Service(Options options, BusyProbe busyProbe);
  ~Service();
  Service(const Service&)            = delete;
  Service& operator=(const Service&) = delete;
  void start();
  void stop() noexcept;
  bool running() const;
  // GUI thread. What the Live Automation panel shows: instance, mode, roots,
  // status, admission, clients, the commit in progress and the last 50 owned
  // history records.
  QJsonObject panelState() const;
  // GUI thread. Close one client, refuse its queued calls, rotate the token
  // and close admission of new clients until allowNewClients().
  void revokeClient(const QString& clientId);
  void allowNewClients();
  // GUI thread. The person's answer to an open live.document.open question:
  // save_all, save_scene, discard or cancel. Completes that call's receipt.
  void answerQuestion(const QString& answer);
  void setApplyingListener(ApplyingListener listener);

private:
  class Impl;
  std::unique_ptr<Impl> m_impl;
};

QJsonObject limits();
// The live catalog; the file tools only when the person granted a folder
// (R-F1).
QJsonArray operations(bool fileTools);

// SceneState is app-owned and GUI-only. Its implementation retains native
// leases and identities without transferring the editor scene to a Document.
class SceneState;
std::shared_ptr<SceneState> createSceneState(const QString& instanceId);
QJsonObject refreshScene(SceneState& state);
QJsonObject inspectScene(SceneState& state, const QJsonObject& params);
QJsonObject editStage(SceneState& state, const QJsonObject& params);
QJsonObject editFx(SceneState& state, const QJsonObject& params);
void resetMutationStarted(SceneState& state);
bool mutationStarted(const SceneState& state);
// The authenticated client on whose behalf the next GUI call runs; owned
// history entries record it (agent undo is per client).
void setCaller(SceneState& state, const QString& clientId);
void setRoots(SceneState& state, const QStringList& roots);
// live.document.save (automation_live_document.cpp).
QJsonObject documentSave(SceneState& state, const QJsonObject& params);
// live.document.open (automation_live_document.cpp), and its question to the
// person (ask_person): what the panel shows, the answer (save_all,
// save_scene, discard, cancel; expire or stop end it unanswered) returning
// {operation_id, result} for the receipt, and whether it outlived 10 minutes.
QJsonObject documentOpen(SceneState& state, const QJsonObject& params);
QJsonObject documentSection(SceneState& state);
QJsonObject pendingQuestion(SceneState& state);
QJsonObject answerQuestion(SceneState& state, const QString& answer);
bool questionExpired(SceneState& state);
// live.session.get and live.session.set (automation_live_session.cpp).
QJsonObject sessionGet(SceneState& state, const QJsonObject& params);
QJsonObject sessionSet(SceneState& state, const QJsonObject& params);

}  // namespace Live
}  // namespace GroundzeroAutomation
