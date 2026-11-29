#include "automation_live.h"
#include "automation_build_identity.h"
#include "automation_live_core.h"
#include "automation_live_domains.h"
#include "automation_live_history.h"
#include "automation_live_intake.h"
#include "automation_live_protocol.h"
#include "automation_live_recovery.h"
#include "automation_live_security.h"
#include "automation_live_state.h"
#include "automation_live_transport.h"

#include "texception.h"

#include <QApplication>
#include <QDateTime>
#include <QDebug>
#include <QJsonDocument>
#include <QMetaObject>
#include <QScopedValueRollback>
#include <QThread>
#include <QTimer>

#include <exception>
#include <future>

namespace GroundzeroAutomation {
namespace Live {
namespace {

QJsonArray reasonsArray(const QStringList& reasons) {
  QJsonArray result;
  for (const QString& reason : reasons.mid(0, 16))
    result.append(reason.left(256));
  return result;
}

QJsonObject errorOutcome(const Error& error) {
  return {{"error", liveError(error)}};
}

QJsonObject errorContext(const Ticket& ticket, QJsonObject details) {
  if (!ticket.write) return details;
  details.insert("operation_id", ticket.operationId);
  const QJsonObject params = ticket.request.value("params").toObject();
  for (const char* key :
       {"object_id", "fx_id", "channel", "parameter", "entry_id"})
    if (params.contains(key)) details.insert(key, params.value(key));
  return details;
}

}  // namespace

class Service::Impl final : public QObject {
public:
  Impl(Options options, BusyProbe busyProbe)
      : m_options(std::move(options)), m_busyProbe(std::move(busyProbe)) {}

  void start() {
    requireGuiThread();
    if (m_started)
      throw Error("gui_busy",
                  "A live grant cannot restart. Launch a new editor instance.");
    if (m_options.mode != "inspect" && m_options.mode != "edit")
      throw Error("invalid_params",
                  "Choose the inspect or edit live launch mode.");
    buildIdentity();
    m_started  = true;
    m_security = std::make_shared<SecuritySession>(m_options.sessionPath,
                                                   m_options.mode);
    m_state    = std::make_shared<SharedState>(
        m_security->instanceId(), m_options.mode, !m_options.roots.isEmpty());
    m_scene = createSceneState(m_security->instanceId());
    setRoots(*m_scene, m_options.roots);
    m_state->setRoots(labelRoots(m_options.roots));
    m_transport = new Transport(
        m_state, m_security,
        [this]() {
          QMetaObject::invokeMethod(
              this, [this]() { execute(); }, Qt::QueuedConnection);
        },
        [this]() {
          QMetaObject::invokeMethod(
              this, [this]() { stop(); }, Qt::QueuedConnection);
        });
    m_thread.setObjectName("gz-live-bridge");
    m_transport->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_transport, &QObject::deleteLater);
    m_thread.start();
    startTransport();
    m_running     = true;
    m_since       = QDateTime::currentMSecsSinceEpoch();
    m_statusTimer = new QTimer(this);
    m_statusTimer->setInterval(50);
    connect(m_statusTimer, &QTimer::timeout, this,
            [this]() { refreshStatus(); });
    m_statusTimer->start();
    refreshStatus();
  }

  void stop() noexcept {
    if (m_stopped) return;
    // A drawing write computing on its worker ends first: its finish refuses
    // it (nothing changed) and stops the service (R-O4).
    if (m_active || m_computing) {
      m_stopRequested = true;
      m_running       = false;
      m_state->revoke();
      return;
    }
    m_stopped = true;
    if (m_scene && questionPending(*m_scene)) {
      try {
        answerQuestion("stop");
      } catch (const std::exception& error) {
        qWarning("Live automation could not end its open question: %s",
                 error.what());
      }
    }
    m_running = false;
    if (m_statusTimer) m_statusTimer->stop();
    if (m_state) m_state->revoke();
    bool cleaned = true;
    if (m_thread.isRunning()) {
      QMetaObject::invokeMethod(
          m_transport, [this, &cleaned]() { cleaned = m_transport->stop(); },
          Qt::BlockingQueuedConnection);
      m_thread.quit();
      m_thread.wait();
      m_transport = nullptr;
    } else if (m_security) {
      cleaned = m_security->revoke();
    }
    m_scene.reset();
    m_state.reset();
    m_security.reset();
    if (!cleaned)
      qWarning(
          "Live automation was revoked, but grant cleanup failed. Remove the "
          "inactive grant before restarting.");
  }

  bool running() const { return m_running; }

  QJsonObject panelState() const {
    QJsonObject result{{"running", m_running},
                       {"mode", m_options.mode},
                       {"roots", QJsonArray::fromStringList(m_options.roots)},
                       {"since", double(m_since)}};
    if (!m_running || !m_state) return result;
    result.insert("instance_id", m_security->instanceId());
    result.insert("status", m_state->status());
    result.insert("admission_open", m_state->admissionOpen());
    QJsonArray clients;
    for (const ClientInfo& client : m_state->clients())
      clients.append(QJsonObject{{"client_id", client.clientId},
                                 {"pid", double(client.pid)},
                                 {"chain", client.chain},
                                 {"since", double(client.since)},
                                 {"calls", client.calls},
                                 {"last_call", client.lastCall}});
    result.insert("clients", clients);
    result.insert("applying",
                  m_applyingTool.isEmpty()
                      ? QJsonValue()
                      : QJsonValue(QJsonObject{{"tool", m_applyingTool},
                                               {"client", m_applyingClient}}));
    result.insert("steps", ownedEntries(*m_scene)->recent(50));
    result.insert("question", pendingQuestion(*m_scene));
    return result;
  }

  void revokeClient(const QString& clientId) {
    requireGuiThread();
    if (!m_running || !m_transport) return;
    std::exception_ptr failure;
    QMetaObject::invokeMethod(
        m_transport,
        [this, &clientId, &failure]() {
          try {
            m_transport->revokeClient(clientId);
          } catch (...) {
            failure = std::current_exception();
          }
        },
        Qt::BlockingQueuedConnection);
    if (failure) std::rethrow_exception(failure);
  }

  void allowNewClients() {
    if (m_state) m_state->setAdmissionOpen(true);
  }

  QJsonObject answerFailed(const Error& error) {
    if (!mutationStarted(*m_scene)) return errorOutcome(error);
    m_state->disableWrites();
    return errorOutcome(
        Error("partially_applied", error.message,
              {{"cause_code", error.code.left(128)}, {"outcome", "unknown"}}));
  }

  // D-LC-11: the person's answer completes the open's receipt.
  void answerQuestion(const QString& answer) {
    requireGuiThread();
    if (!m_scene || m_active || m_computing)
      throw Error("gui_busy", "A live commit is running; answer again.");
    const QString operation =
        pendingQuestion(*m_scene).value("operation_id").toString();
    if (operation.isEmpty()) return;
    QScopedValueRollback<bool> active(m_active, true);
    resetMutationStarted(*m_scene);
    QJsonObject outcome;
    try {
      outcome = {
          {"result", Live::answerQuestion(*m_scene, answer).value("result")}};
    } catch (const Error& error) {
      outcome = answerFailed(error);
    } catch (const std::exception& error) {
      outcome = answerFailed(Error("native_error", error.what()));
    } catch (...) {
      outcome = answerFailed(
          Error("native_error", "The answered transition raised an error."));
    }
    m_state->complete(operation, outcome);
    refreshStatus();
  }

  void setApplyingListener(ApplyingListener listener) {
    m_applying = std::move(listener);
  }

private:
  // Tells the panel a commit started or ended; the listener runs on the GUI
  // thread inside the commit interval and must not process events.
  class Applying final {
  public:
    Applying(Impl& owner, const std::shared_ptr<Ticket>& ticket)
        : m_owner(owner) {
      if (!ticket->write) return;
      m_owner.m_applyingTool   = ticket->request.value("method").toString();
      m_owner.m_applyingClient = ticket->clientId;
      if (m_owner.m_applying)
        m_owner.m_applying(m_owner.m_applyingTool, m_owner.m_applyingClient,
                           true);
    }
    ~Applying() {
      if (m_owner.m_applyingTool.isEmpty()) return;
      const QString tool = m_owner.m_applyingTool;
      m_owner.m_applyingTool.clear();
      if (m_owner.m_applying)
        m_owner.m_applying(tool, m_owner.m_applyingClient, false);
    }
    Applying(const Applying&)            = delete;
    Applying& operator=(const Applying&) = delete;

  private:
    Impl& m_owner;
  };

  void requireGuiThread() const {
    if (!qApp || QThread::currentThread() != qApp->thread())
      throw Error(
          "gui_busy",
          "The live service must run on the editor application thread.");
  }

  void startTransport() {
    std::exception_ptr failure;
    QMetaObject::invokeMethod(
        m_transport,
        [this, &failure]() {
          try {
            m_transport->start();
          } catch (...) {
            failure = std::current_exception();
          }
        },
        Qt::BlockingQueuedConnection);
    if (!failure) return;
    stop();
    std::rethrow_exception(failure);
  }

  QStringList busyReasons() const {
    QStringList reasons =
        m_busyProbe ? m_busyProbe() : QStringList{"missing_native_guards"};
    if (!m_running || m_stopped) reasons.append("inactive");
    if (m_active) reasons.append("live_commit");
    if (QThread::currentThread()->loopLevel() > 1)
      reasons.append("nested_event_loop");
    if (QApplication::activeModalWidget()) reasons.append("modal_widget");
    if (QApplication::activePopupWidget()) reasons.append("popup_widget");
    return reasons;
  }

  void refreshStatus() {
    if (!m_running) return;
    if (!m_active && questionExpired(*m_scene)) answerQuestion("expire");
    try {
      const QStringList busy = busyReasons();
      if (busy.isEmpty()) m_cachedDomain = refreshScene(*m_scene);
      QJsonObject status = m_cachedDomain;
      status.insert("busy", !busy.isEmpty());
      if (!busy.isEmpty()) {
        status.insert("write_admission", false);
        status.insert("reasons", reasonsArray(busy));
      }
      m_state->updateStatus(status);
    } catch (...) {
      QJsonObject status = m_cachedDomain;
      status.insert("busy", true);
      status.insert("write_admission", false);
      status.insert("reasons", QJsonArray{"native_status_unavailable"});
      m_state->updateStatus(status);
    }
  }

  void requireEditable(const QJsonObject& params) const {
    if (m_state->writesDisabled())
      throw Error("unsupported_target",
                  "Live writes are disabled after a partial edit. Inspect and "
                  "restart.");
    if (params.value("instance_id") != m_security->instanceId())
      throw Error("scene_changed",
                  "The edit belongs to another live instance. Reconnect and "
                  "reinspect.");
  }

  QJsonObject receipt(QJsonObject result, const QJsonObject& params) const {
    result.insert("instance_id", m_security->instanceId());
    // A transition that bound a new scene names its new epoch (contract 7.2);
    // every other receipt repeats the request's.
    if (!result.contains("scene_epoch"))
      result.insert("scene_epoch", params.value("scene_epoch"));
    result.insert("operation_id", params.value("operation_id"));
    if (!result.contains("state")) result.insert("state", "completed");
    return result;
  }

  QJsonObject edit(const QString& method, const QJsonObject& params) {
    requireEditable(params);
    // An open waiting for the person stays pending (D-LC-11).
    return receipt(dispatchWrite(method, params), params);
  }

  QJsonObject dispatchWrite(const QString& method, const QJsonObject& params) {
    if (method == "live.history.undo")
      return historyStep(*m_scene, params, false);
    if (method == "live.history.redo")
      return historyStep(*m_scene, params, true);
    if (method == "live.session.set") return sessionSet(*m_scene, params);
    if (method == "live.document.save") return documentSave(*m_scene, params);
    if (method == "live.document.open") return documentOpen(*m_scene, params);
    if (isDomainTool(method)) return runDomainTool(*m_scene, method, params);
    throw Error("invalid_params", "The live write is not in the catalog.");
  }

  QJsonObject invoke(const std::shared_ptr<Ticket>& ticket) {
    const QStringList busy = busyReasons();
    if (!busy.isEmpty())
      throw Error(
          "gui_busy",
          "The editor is busy. Reinspect after the native operation finishes.",
          {{"reasons", reasonsArray(busy)}});
    QScopedValueRollback<bool> active(m_active, true);
    refreshStatus();
    setCaller(*m_scene, ticket->clientId);
    const Applying applying(*this, ticket);
    const QString method     = ticket->request.value("method").toString();
    const QJsonObject params = ticket->request.value("params").toObject();
    QJsonObject result       = ticket->write ? edit(method, params)
                               : method == "live.session.get"
                                   ? sessionGet(*m_scene, params)
                               : method == "live.recovery.status"
                                   ? recoveryStatus(*m_scene, params)
                                   : inspectScene(*m_scene, params);
    if (!ticket->write) result.insert("instance_id", m_security->instanceId());
    return {{"result", result}};
  }

  QJsonObject failed(const std::shared_ptr<Ticket>& ticket,
                     const Error& cause) {
    QJsonObject details = errorContext(*ticket, cause.details);
    if (!ticket->write || !mutationStarted(*m_scene))
      return errorOutcome(Error(cause.code, cause.message, details));
    m_state->disableWrites();
    details.insert("cause_code", cause.code.left(128));
    details.insert("outcome", "unknown");
    return errorOutcome(Error("partially_applied",
                              "The native edit failed after mutation began. "
                              "Inspect editor state and restart.",
                              details));
  }

  QJsonObject executeNative(const std::shared_ptr<Ticket>& ticket) {
    try {
      return invoke(ticket);
    } catch (const Error& error) {
      return failed(ticket, error);
    } catch (const TException& error) {
      return failed(ticket, Error("unsupported_target",
                                  QString::fromStdWString(error.getMessage())));
    } catch (const std::exception& error) {
      return failed(
          ticket, Error("unsupported_target", QString::fromUtf8(error.what())));
    } catch (...) {
      return failed(ticket,
                    Error("unsupported_target",
                          "The native operation raised an unknown error."));
    }
  }

  QJsonObject bounded(const std::shared_ptr<Ticket>& ticket,
                      const QJsonObject& outcome) {
    const int maximum =
        ticket->write ? maximumReceiptBytes : maximumResponseBytes - 1024;
    if (QJsonDocument(outcome).toJson(QJsonDocument::Compact).size() <= maximum)
      return outcome;
    return failed(ticket, Error("resource_limit",
                                "The native live result exceeded its fixed "
                                "bound. Narrow the scene."));
  }

  // AM-LD-1-6, step 1 of a three-step write on the GUI thread: the same
  // admission as invoke(), the private copy, then compute() on a worker
  // thread; the queue waits until finishDeferred() ends the call.
  void beginDeferred(const std::shared_ptr<Ticket>& ticket) {
    const QString method     = ticket->request.value("method").toString();
    const QJsonObject params = ticket->request.value("params").toObject();
    std::shared_ptr<DomainJob> job;
    try {
      const QStringList busy = busyReasons();
      if (!busy.isEmpty())
        throw Error("gui_busy",
                    "The editor is busy. Reinspect after the native operation "
                    "finishes.",
                    {{"reasons", reasonsArray(busy)}});
      QScopedValueRollback<bool> active(m_active, true);
      refreshStatus();
      setCaller(*m_scene, ticket->clientId);
      requireEditable(params);
      job = beginDomainJob(*m_scene, method, params);
    } catch (const Error& error) {
      m_state->finish(ticket, failed(ticket, error));
    } catch (const std::exception& error) {
      m_state->finish(ticket,
                      failed(ticket, Error("unsupported_target",
                                           QString::fromUtf8(error.what()))));
    }
    if (!job) {
      QTimer::singleShot(0, this, [this]() { execute(); });
      return;
    }
    m_computing = true;
    // The worker hands the job on and keeps no reference: the job, and with
    // it the private copy and the scratch context's claim, ends on the GUI
    // thread, after finishDeferred() (or with this service).
    m_compute = std::async(std::launch::async, [this, job, ticket]() mutable {
      job->compute();
      QMetaObject::invokeMethod(
          this,
          [this, job = std::move(job), ticket = std::move(ticket)]() {
            finishDeferred(ticket, job);
          },
          Qt::QueuedConnection);
    });
  }

  // Step 3 on the GUI thread: the freshness check again and the commit, as
  // one more native call of the ticket.
  void finishDeferred(const std::shared_ptr<Ticket>& ticket,
                      const std::shared_ptr<DomainJob>& job) {
    m_computing = false;
    if (m_stopRequested || m_stopped || !m_state) {
      if (m_state)
        m_state->finish(
            ticket, errorOutcome(Error("gui_busy",
                                       "Live automation stopped before the "
                                       "drawing write committed; nothing "
                                       "changed.",
                                       {{"reasons", QJsonArray{"inactive"}}})));
      if (m_stopRequested) stop();
      return;
    }
    resetMutationStarted(*m_scene);
    QJsonObject outcome;
    try {
      const QStringList busy = busyReasons();
      if (!busy.isEmpty())
        throw Error("gui_busy",
                    "The editor became busy while the drawing write computed; "
                    "nothing changed.",
                    {{"reasons", reasonsArray(busy)}});
      QScopedValueRollback<bool> active(m_active, true);
      setCaller(*m_scene, ticket->clientId);
      const Applying applying(*this, ticket);
      const QJsonObject params = ticket->request.value("params").toObject();
      outcome = {{"result", receipt(job->finish(*m_scene), params)}};
    } catch (const Error& error) {
      outcome = failed(ticket, error);
    } catch (const std::exception& error) {
      outcome = failed(
          ticket, Error("unsupported_target", QString::fromUtf8(error.what())));
    }
    m_state->finish(ticket, bounded(ticket, outcome));
    if (m_stopRequested) {
      stop();
      return;
    }
    refreshStatus();
    QTimer::singleShot(0, this, [this]() { execute(); });
  }

  void execute() {
    if (m_stopped || !m_state || m_computing) return;
    const auto ticket = m_state->takeNext();
    if (!ticket) return;
    if (m_active) {
      m_state->finish(
          ticket, errorOutcome(Error("gui_busy",
                                     "Another live operation is committing. "
                                     "Reinspect before retrying.",
                                     {{"operation_id", ticket->operationId}})));
      return;
    }
    resetMutationStarted(*m_scene);
    if (ticket->write &&
        isDeferredDomainTool(ticket->request.value("method").toString())) {
      beginDeferred(ticket);
      return;
    }
    m_state->finish(ticket, bounded(ticket, executeNative(ticket)));
    if (m_stopRequested) {
      stop();
      return;
    }
    refreshStatus();
    QTimer::singleShot(0, this, [this]() { execute(); });
  }

  Options m_options;
  BusyProbe m_busyProbe;
  std::shared_ptr<SecuritySession> m_security;
  std::shared_ptr<SharedState> m_state;
  std::shared_ptr<SceneState> m_scene;
  QJsonObject m_cachedDomain{{"scene_epoch", QJsonValue()},
                             {"observation_serial", "0"}};
  QThread m_thread;
  Transport* m_transport = nullptr;
  QTimer* m_statusTimer  = nullptr;
  bool m_started         = false;
  bool m_stopped         = false;
  bool m_running         = false;
  bool m_active          = false;
  bool m_computing       = false;
  bool m_stopRequested   = false;
  qint64 m_since         = 0;
  ApplyingListener m_applying;
  QString m_applyingTool;
  QString m_applyingClient;
  // The worker of a three-step write; destroying it waits for the worker,
  // so the service is never destroyed under a running worker.
  std::future<void> m_compute;
};

Service::Service(Options options, BusyProbe busyProbe)
    : m_impl(new Impl(std::move(options), std::move(busyProbe))) {}

Service::~Service() { stop(); }

void Service::start() { m_impl->start(); }

void Service::stop() noexcept { m_impl->stop(); }

bool Service::running() const { return m_impl->running(); }

QJsonObject Service::panelState() const { return m_impl->panelState(); }

void Service::revokeClient(const QString& clientId) {
  m_impl->revokeClient(clientId);
}

void Service::allowNewClients() { m_impl->allowNewClients(); }

void Service::answerQuestion(const QString& answer) {
  m_impl->answerQuestion(answer);
}

void Service::setApplyingListener(ApplyingListener listener) {
  m_impl->setApplyingListener(std::move(listener));
}

}  // namespace Live
}  // namespace GroundzeroAutomation
