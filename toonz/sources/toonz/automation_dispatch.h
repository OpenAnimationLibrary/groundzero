#pragma once

#include "automation.h"

#include <QMap>
#include <QSet>
#include <QStringList>

#include <deque>
#include <functional>
#include <map>
#include <memory>

namespace GroundzeroAutomation {

// Every tool's input schema is a plain object at its root: type "object" and no
// oneOf, anyOf, allOf, not or $ref there. Several clients and model APIs accept
// nothing else, so a native operation that breaks this cannot be registered.
void requirePlainInputSchema(const QJsonObject& descriptor);

class Journal;
struct JournalOperation;

class Dispatcher final {
public:
  explicit Dispatcher(Context& context);
  // The response to one request line; empty when the request is a deferred
  // write (DeferredWrite), which the responder answers when its work has
  // ended.
  QJsonObject dispatch(const QJsonObject& request);
  // Where the answers of deferred writes go: called on the application
  // thread, between requests.
  void setResponder(std::function<void(const QJsonObject&)> responder);
  // Asks every deferred write's work to stop at its next step; any thread.
  void cancelDeferred();
  // Stops every deferred write's work, waits for it and removes what it made.
  // The writes get no answer and no journal outcome, as when a worker ends
  // mid-write: a later worker reconciles them. Application thread, at
  // teardown.
  void abandonDeferred();
  // Appends the terminal record of every job of this worker that ended since
  // its last record. Runs on the application thread: before each request, on
  // a one-second timer, and at teardown.
  void recordJobOutcomes();
  // Between requests, once a second: job outcomes, then one bounded step of
  // journal retention.
  void idle();

private:
#ifdef BUILD_UI_PORT_TESTS
  friend void runAutomationDispatcherTests(Context& context);
  friend struct DispatcherProbe;
#endif
  using Handler = QJsonValue (*)(Context&, const QString&, const QJsonObject&);
  struct Entry {
    QJsonObject descriptor;
    Handler handler;
  };
  // fingerprint is the SHA-256 (hex) of the request and the launch
  // authority; request is that of {method, params} alone.
  struct Receipt {
    QByteArray fingerprint;
    QByteArray request;
    QJsonObject response;
    // The workspace journal holds this outcome, so an exact retry can be
    // answered from it once the in-memory copy is dropped.
    bool durable = false;
  };
  // One write across its steps: the identity its journal outcome and receipt
  // are recorded under, and what its result needs.
  struct Write {
    QString operationId;
    QString method;
    QJsonObject params;
    QJsonObject descriptor;
    Receipt key;
    QString writeClass;
    QString controlJob;
    quint64 revision = 0;
    bool mutatesDocument = false;
  };
  // A deferred write between its handler and its answer.
  struct Pending {
    Write write;
    QJsonValue requestId;
    std::unique_ptr<DeferredWrite> work;
    bool mutationStarted = false;
    bool failureRecorded = false;
  };
  Receipt receiptKey(const QString& method, const QJsonObject& params) const;
  void add(const QJsonArray& operations, Handler handler,
           const QString& toolset);
  void addWorkerOperation(QJsonObject descriptor);
  QJsonArray toolsetCatalog() const;
  QJsonObject capabilities(const QJsonObject& params) const;
  void checkReceiptCapacity(bool control);
  bool receiptsFit() const;
  void dropDurableReceipts();
  void rememberReceipt(const QString& operationId, const Receipt& receipt,
                       const QString& controlJob);
  void forgetJob(const QString& id);
  QJsonObject replayReceipt(const Receipt& receipt, const Receipt& key) const;
  quint64 checkRevision(const QJsonObject& params) const;
  QJsonValue execute(const QString& method, const QJsonObject& params);
  QJsonValue invoke(const Entry& entry, const QString& method,
                    const QJsonObject& params);
  // A write's dry run (effects.dry_run plan_only and dry_run true): checked
  // like the write, never admitted to the journal, never recorded as a
  // receipt, and the revision stays.
  QJsonObject executeDryRun(const Entry& entry, const QString& method,
                            const QJsonObject& params);
  // The refusal of a request for an operation_id this worker is still
  // answering.
  [[noreturn]] void refuseParked(const Pending& pending,
                                 const Receipt& key) const;
  // Undefined when the write was deferred.
  QJsonValue executeWrite(const Entry& entry, const QString& method,
                          const QJsonObject& params);
  // Runs `produce` and records the write's outcome and receipt; Undefined
  // when `produce` deferred the write (the context holds its work).
  QJsonValue conclude(Write& write,
                      const std::function<QJsonValue()>& produce);
  // Undefined when the handler deferred its write.
  QJsonValue applyWrite(const Entry& entry, const Write& write);
  QJsonObject completeResult(QJsonObject result, const Write& write);
  [[noreturn]] void failAfterMutation(const Error& error, const Write& write);
  // Park the write the handler deferred and start its work.
  void park(Write& write);
  void completeDeferred(const QString& operationId);
  void awaitDeferred(const QString& operationId);
  QJsonObject answerDeferred(Pending& pending);
  bool admit(Journal& journal, const QString& method, const QJsonObject& params,
             const Receipt& key, const QString& writeClass);
  bool recordOutcome(Journal* journal, const QString& operationId,
                     const QJsonObject& response);
  void recordJobStart(Journal* journal, const QString& operationId,
                      const QJsonObject& result);
  void recordJobEnd(Journal& journal, const QString& id,
                    const QJsonObject& record);
  QJsonObject replayJournal(Journal& journal, const JournalOperation& operation,
                            const Receipt& key);
  QJsonObject recordedResponse(Journal& journal,
                               const JournalOperation& operation);
  void finishRevision(QJsonObject& result, const QString& documentId,
                      quint64 revision);
  Context& m_context;
  QString m_authorityDigest;
  QString m_instance;
  QHash<QString, Entry> m_entries;
  QHash<QString, Receipt> m_receipts;
  QSet<QString> m_controlJobs;
  // Ordinary receipts the journal holds, oldest first: the ones that may be
  // dropped from memory to make room.
  std::deque<QString> m_droppable;
  // Jobs whose terminal record is in the journal.
  QSet<QString> m_journaledJobs;
  qint64 m_receiptBytes = 0;
  // Deferred writes by operation_id, and where their answers go.
  std::map<QString, std::unique_ptr<Pending>> m_pending;
  std::function<void(const QJsonObject&)> m_responder;
  // The id of the request being dispatched, which a deferred write answers.
  QJsonValue m_requestId;
  // Queued completions check it before they touch the dispatcher.
  std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
  QJsonArray m_catalog;
  QMap<QString, QStringList> m_toolsets;
  bool m_busy = false;
};

// The toolsets of this binary, sorted by name.
QStringList toolsetNames();
QJsonObject errorObject(const Error& error);
// Throw invalid_result when a result, without its image, is outside the
// success shape of the tool's outputSchema. Test builds check every result.
void checkResult(const QJsonObject& descriptor, const QJsonValue& result);
#ifdef BUILD_UI_PORT_TESTS
void runAutomationDispatcherTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
