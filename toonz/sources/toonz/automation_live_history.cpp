#include "automation_live_history.h"

#include "automation_live_core.h"

#include <QAbstractEventDispatcher>
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QUuid>

#include <utility>

namespace GroundzeroAutomation {
namespace Live {
namespace {

int lastCommitEvents = 0;

#ifdef BUILD_UI_PORT_TESTS
QString commitFaultDomain;
LiveFaultStage commitFaultStage = LiveFaultStage::AfterEntry;
#endif

// Whether the armed test fault fires at this stage of a commit: in test
// builds only, once, for the armed domain (QLT-05 #4).
bool commitFaultFires(const QString& domain, LiveFaultStage stage) {
#ifdef BUILD_UI_PORT_TESTS
  if (commitFaultDomain.isEmpty() || commitFaultDomain != domain ||
      commitFaultStage != stage)
    return false;
  commitFaultDomain.clear();
  return true;
#else
  Q_UNUSED(domain);
  Q_UNUSED(stage);
  return false;
#endif
}

Error commitFaultError(const QJsonObject& details = {}) {
  return Error("native_error",
               "Test fault: a step after the native change failed.", details);
}

QString newEntryId() {
  return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

// Where the native cursor stands, and how long the history is.
struct Position final {
  int index            = 0;
  int count            = 0;
  std::uint64_t change = 0;
  std::uint64_t reset  = 0;
};

Position position() {
  auto* manager = TUndoManager::manager();
  return {manager->getCurrentHistoryIndex(), manager->getHistoryCount(),
          manager->changeGeneration(), manager->resetGeneration()};
}

// R-C2: counts the event dispatcher waking up (processEvents, a nested event
// loop, a modal dialog) while a commit runs. A synchronous signal does not.
class Isolation final {
public:
  Isolation() {
    auto* dispatcher = QAbstractEventDispatcher::instance();
    if (!dispatcher) return;
    m_awake = QObject::connect(dispatcher, &QAbstractEventDispatcher::awake,
                               [this]() { ++m_events; });
    m_block =
        QObject::connect(dispatcher, &QAbstractEventDispatcher::aboutToBlock,
                         [this]() { ++m_events; });
  }
  ~Isolation() {
    QObject::disconnect(m_awake);
    QObject::disconnect(m_block);
    lastCommitEvents = m_events;
  }
  Isolation(const Isolation&)            = delete;
  Isolation& operator=(const Isolation&) = delete;
  int events() const { return m_events; }

private:
  QMetaObject::Connection m_awake, m_block;
  int m_events = 0;
};

QJsonObject eventLoopError(const QJsonObject& history) {
  QJsonObject details{{"reasons", QJsonArray{"event_loop_during_commit"}}};
  if (!history.isEmpty()) details.insert("history", history);
  return details;
}

QJsonObject resultHistory(SceneState& state, const Position& before,
                          const Position& after, int added,
                          const QString& entryId) {
  const int redo      = before.count - before.index;
  const int discarded = added || after.change != before.change ? redo : 0;
  return {{"index_before", before.index},
          {"index_after", after.index},
          {"count_before", before.count},
          {"count_after", after.count},
          {"entries_added", added},
          {"entry_id", entryId.isEmpty() ? QJsonValue() : QJsonValue(entryId)},
          {"redo_discarded", discarded},
          {"trimmed", before.count - discarded + added - after.count},
          {"token", historyToken(state)}};
}

// Records the head entry the commit just added; verifies it is the entry the
// core expected, else the history moved under the commit.
QString recordHead(SceneState& state, const CommitLabel& label, LiveUndo* owner,
                   const TUndo* expected) {
  auto* manager     = TUndoManager::manager();
  const TUndo* head = manager->getUndoItem(manager->getCurrentHistoryIndex());
  if (!head || (expected && head != expected))
    throw Error("native_error",
                "The live entry is not the newest history step after commit.");
  OwnedRecord record;
  record.operationId = label.operationId;
  record.domain      = label.domain;
  record.clientId    = callerOf(state);
  record.label       = label.label;
  return ownedEntries(state)->add(head, owner, std::move(record));
}

void requireIdle() {
  if (TUndoManager::manager()->isBusy())
    throw Error("gui_busy",
                "Native undo history is executing or has an open block.",
                {{"reasons", QJsonArray{"native_history"}}});
}

// Closes the block opened by commitBlock on every path, adding the marker as
// its last child when the block received a native entry.
class OpenBlock final {
public:
  OpenBlock(const CommitLabel& label, std::shared_ptr<void> lease)
      : m_label(label), m_lease(std::move(lease)) {
    TUndoManager::manager()->beginBlock();
    m_opened = TUndoManager::manager()->changeGeneration();
  }
  ~OpenBlock() {
    if (!m_closed) close();
  }
  OpenBlock(const OpenBlock&)            = delete;
  OpenBlock& operator=(const OpenBlock&) = delete;
  bool changed() const {
    return TUndoManager::manager()->changeGeneration() != m_opened;
  }
  // Returns the marker added, or null when the block stayed empty.
  LiveMark* close() {
    m_closed       = true;
    LiveMark* mark = nullptr;
    if (changed()) {
      mark = new LiveMark(m_label.domain, m_label.label, m_lease);
      TUndoManager::manager()->add(mark);
    }
    TUndoManager::manager()->endBlock();
    return mark;
  }

private:
  CommitLabel m_label;
  std::shared_ptr<void> m_lease;
  std::uint64_t m_opened = 0;
  bool m_closed          = false;
};

QJsonObject failedBlock(SceneState& state, const CommitLabel& label,
                        OpenBlock& block, const Position& before) {
  LiveMark* mark = block.close();
  QString entryId;
  if (mark) {
    markMutationStarted(state);
    try {
      entryId = recordHead(state, label, mark, nullptr);
    } catch (const Error&) {
    }
  }
  return resultHistory(state, before, position(), mark ? 1 : 0, entryId);
}

QJsonObject historyDetails(SceneState& state, const QString& entryId) {
  const Position now = position();
  auto* manager      = TUndoManager::manager();
  auto owned         = ownedEntries(state);
  const auto* head   = owned->findAlive(manager->getUndoItem(now.index));
  return {{"entry_id", entryId},
          {"head_entry_id", head ? QJsonValue(head->entryId) : QJsonValue()},
          {"index", now.index},
          {"count", now.count},
          {"token", historyToken(state)}};
}

const TUndo* stepTarget(int index, bool redo) {
  return TUndoManager::manager()->getUndoItem(redo ? index + 1 : index);
}

// Checks 2 to 4 of the contract (§6.2) before any change.
const OwnedRecord& ownedStep(SceneState& state, const QJsonObject& params,
                             bool redo) {
  const QString entryId = requiredString(params, "entry_id");
  auto owned            = ownedEntries(state);
  owned->observe();
  const OwnedRecord* record = owned->find(entryId);
  if (!record || !record->alive)
    throw Error("history_trimmed",
                "The live step is no longer in the editor history.",
                {{"entry_id", entryId},
                 {"state", record ? record->state : QString("unknown")}});
  const Position now  = position();
  const TUndo* target = stepTarget(now.index, redo);
  if (target != record->pointer) {
    const bool person = !target || !owned->findAlive(target);
    throw Error(person && target ? "history_not_owned" : "history_changed",
                person && target
                    ? "A step the person made is in the way; the agent never "
                      "undoes it."
                    : "The history moved since it was read; read live.status "
                      "again.",
                historyDetails(state, entryId));
  }
  if (record->clientId != callerOf(state))
    throw Error("history_changed", "The step belongs to another live client.",
                historyDetails(state, entryId));
  if (requiredString(params, "history_token") != historyToken(state))
    throw Error("history_changed",
                "The history moved since it was read; read live.status again.",
                historyDetails(state, entryId));
  return *record;
}

}  // namespace

LiveUndo::LiveUndo(QString domain, QString label, std::shared_ptr<void> lease)
    : m_domain(std::move(domain))
    , m_label(std::move(label))
    , m_lease(std::move(lease)) {}

LiveUndo::~LiveUndo() {
  if (m_entryId.isEmpty()) return;
  if (auto owner = m_owner.lock()) owner->released(m_entryId);
}

QString LiveUndo::getHistoryString() {
  return QObject::tr("Live Automation: %1").arg(m_label);
}

void LiveUndo::attach(std::weak_ptr<OwnedEntries> owner, QString entryId) {
  m_owner   = std::move(owner);
  m_entryId = std::move(entryId);
}

OwnedEntries::OwnedEntries() {
  QObject::connect(TUndoManager::manager(), &TUndoManager::historyChanged, this,
                   [this]() { observe(); });
}

QString OwnedEntries::add(const TUndo* head, LiveUndo* owner,
                          OwnedRecord record) {
  while (int(m_records.size()) >= maximumRecords) m_records.pop_front();
  record.entryId         = newEntryId();
  record.pointer         = head;
  record.alive           = true;
  record.state           = "in_history";
  record.createdAt       = QDateTime::currentMSecsSinceEpoch();
  record.resetGeneration = TUndoManager::manager()->resetGeneration();
  m_records.push_back(record);
  ++m_version;
  owner->attach(weak_from_this(), record.entryId);
  return record.entryId;
}

// Runs from the entry's destructor, inside the native history operation that
// removes it: a reset, a redo discard (the entry was undone) or a trim.
void OwnedEntries::released(const QString& entryId) {
  for (auto& record : m_records) {
    if (record.entryId != entryId || !record.alive) continue;
    record.alive   = false;
    record.pointer = nullptr;
    if (TUndoManager::manager()->resetGeneration() != record.resetGeneration)
      record.state = "reset";
    else
      record.state = record.state == "undone" ? "discarded" : "trimmed";
    ++m_version;
    return;
  }
}

void OwnedEntries::observe() {
  auto* manager   = TUndoManager::manager();
  const int index = manager->getCurrentHistoryIndex();
  const int count = manager->getHistoryCount();
  for (auto& record : m_records) {
    if (!record.alive) continue;
    QString state = "unknown";
    for (int item = 1; item <= count; ++item) {
      if (manager->getUndoItem(item) != record.pointer) continue;
      state = item <= index ? "in_history" : "undone";
      break;
    }
    if (state == record.state) continue;
    record.state = state;
    ++m_version;
  }
}

const OwnedRecord* OwnedEntries::find(const QString& entryId) const {
  for (const auto& record : m_records)
    if (record.entryId == entryId) return &record;
  return nullptr;
}

const OwnedRecord* OwnedEntries::findAlive(const TUndo* pointer) const {
  if (!pointer) return nullptr;
  for (const auto& record : m_records)
    if (record.alive && record.pointer == pointer) return &record;
  return nullptr;
}

QJsonArray OwnedEntries::recent(int count) const {
  QJsonArray result;
  for (auto it = m_records.rbegin(); it != m_records.rend(); ++it) {
    if (result.size() >= count) break;
    result.append(QJsonObject{{"entry_id", it->entryId},
                              {"operation_id", it->operationId},
                              {"domain", it->domain},
                              {"client_id", it->clientId},
                              {"label", it->label},
                              {"created_at", double(it->createdAt)},
                              {"state", it->state}});
  }
  return result;
}

namespace {

// Runs the undo's own inverse after a failed change; false when it threw too.
bool restoreAfterFailure(const LiveUndo& undo) {
  try {
    undo.undo();
    return true;
  } catch (...) {
    return false;
  }
}

// Whether the undo's inverse put the scene back; the edit then made no change
// the service must report as started.
bool restored(SceneState& state, const LiveUndo& undo) {
  const bool done = restoreAfterFailure(undo);
  if (done) resetMutationStarted(state);
  return done;
}

}  // namespace

namespace {

// Runs `change`; a throw from it, or the test fault after it, restores the
// scene with the inverse of the undo `current` names at that moment, when
// there is one.
void runRestoring(SceneState& state,
                  const std::function<const LiveUndo*()>& current,
                  const std::function<void()>& change) {
  try {
    change();
    const LiveUndo* undo = current();
    if (undo && commitFaultFires(undo->domain(), LiveFaultStage::BeforeEntry))
      throw commitFaultError();
  } catch (const Error& error) {
    const LiveUndo* undo = current();
    QJsonObject details  = error.details;
    details.insert("restored", undo && restored(state, *undo));
    throw Error(error.code, error.message, details);
  } catch (...) {
    const LiveUndo* undo = current();
    throw Error("native_error", "A native step of the live edit failed.",
                {{"restored", undo && restored(state, *undo)}});
  }
}

}  // namespace

void changeOrRestore(SceneState& state, const LiveUndo& undo,
                     const std::function<void()>& change) {
  runRestoring(
      state, [&undo]() { return &undo; }, change);
}

void changeOrRestoreCreated(SceneState& state,
                            const std::unique_ptr<LiveUndo>& undo,
                            const std::function<void()>& change) {
  runRestoring(
      state, [&undo]() { return undo.get(); }, change);
}

QJsonObject commitUndo(
    SceneState& state, const CommitLabel& label,
    const std::function<std::unique_ptr<LiveUndo>()>& apply) {
  requireIdle();
  const Position before = position();
  Isolation isolation;
  // `apply` makes the change: every throw from it comes after the decision to
  // change, so it is reported as partially applied with the history it left.
  markMutationStarted(state);
  std::unique_ptr<LiveUndo> undo;
  try {
    undo = apply();
  } catch (const Error& error) {
    QJsonObject details = error.details;
    details.insert("history", resultHistory(state, before, position(), 0, {}));
    throw Error(error.code, error.message, details);
  }
  if (!undo) return unchangedHistory(state);
  LiveUndo* entry = undo.get();
  TUndoManager::manager()->add(undo.release());
  const Position after      = position();
  const QString entryId     = recordHead(state, label, entry, entry);
  const QJsonObject history = resultHistory(state, before, after, 1, entryId);
  if (commitFaultFires(label.domain, LiveFaultStage::AfterEntry))
    throw commitFaultError({{"history", history}});
  if (isolation.events())
    throw Error("gui_busy", "Events were processed during the live commit.",
                eventLoopError(history));
  if (after.change - before.change != 1)
    throw Error("native_error",
                "The native history changed more than once during the commit.",
                {{"history", history}});
  return history;
}

QJsonObject commitBlock(SceneState& state, const CommitLabel& label,
                        const std::function<void()>& run) {
  requireIdle();
  const Position before = position();
  Isolation isolation;
  OpenBlock block(label, sceneLease(state));
  try {
    run();
    if (block.changed() &&
        commitFaultFires(label.domain, LiveFaultStage::AfterEntry))
      throw commitFaultError();
  } catch (const Error& error) {
    QJsonObject details = error.details;
    details.insert("history", failedBlock(state, label, block, before));
    throw Error(error.code, error.message, details);
  } catch (...) {
    const QJsonObject history = failedBlock(state, label, block, before);
    throw Error("native_error", "A native step of the live edit failed.",
                {{"history", history}});
  }
  if (isolation.events() && block.changed()) {
    const QJsonObject history = failedBlock(state, label, block, before);
    throw Error("gui_busy", "Events were processed during the live commit.",
                eventLoopError(history));
  }
  if (isolation.events()) {
    block.close();
    throw Error("gui_busy", "Events were processed during the live commit.",
                eventLoopError({}));
  }
  LiveMark* mark = block.close();
  if (!mark) return resultHistory(state, before, position(), 0, {});
  markMutationStarted(state);
  const QString entryId = recordHead(state, label, mark, nullptr);
  return resultHistory(state, before, position(), 1, entryId);
}

QJsonObject unchangedHistory(SceneState& state) {
  const Position now = position();
  return resultHistory(state, now, now, 0, {});
}

QString historyToken(SceneState& state) {
  const Position now    = position();
  const QByteArray text = QString("groundzero-live-history-v1\n%1\n%2\n%3\n%4")
                              .arg(instanceOf(state))
                              .arg(qulonglong(epochOf(state)))
                              .arg(qulonglong(now.reset))
                              .arg(qulonglong(now.change))
                              .toUtf8();
  return QString::fromLatin1(
      QCryptographicHash::hash(text, QCryptographicHash::Sha256).toHex());
}

QJsonObject historyStatus(SceneState& state) {
  const Position now = position();
  auto* manager      = TUndoManager::manager();
  auto owned         = ownedEntries(state);
  const auto* head   = owned->findAlive(manager->getUndoItem(now.index));
  const auto* redo   = owned->findAlive(manager->getUndoItem(now.index + 1));
  return {{"token", historyToken(state)},
          {"index", now.index},
          {"count", now.count},
          {"head_entry_id", head ? QJsonValue(head->entryId) : QJsonValue()},
          {"redo_entry_id", redo ? QJsonValue(redo->entryId) : QJsonValue()}};
}

QJsonObject historyStep(SceneState& state, const QJsonObject& params,
                        bool redo) {
  requireWritable(state, params);
  const OwnedRecord& record = ownedStep(state, params, redo);
  const QString entryId     = record.entryId;
  const TUndo* pointer      = record.pointer;
  QJsonObject result{{"entry_id", entryId},
                     {"reversed_operation_id", record.operationId},
                     {"domain", record.domain},
                     {"label", record.label}};
  const Position before = position();
  {
    Isolation isolation;
    markMutationStarted(state);
    const bool moved     = redo ? TUndoManager::manager()->redo()
                                : TUndoManager::manager()->undo();
    const Position after = position();
    QJsonObject history{
        {"index_before", before.index}, {"index_after", after.index},
        {"count_before", before.count}, {"count_after", after.count},
        {"entries_added", 0},           {"entry_id", entryId},
        {"redo_discarded", 0},          {"trimmed", 0},
        {"token", historyToken(state)}};
    const int expected = before.index + (redo ? 1 : -1);
    const TUndo* crossed =
        TUndoManager::manager()->getUndoItem(redo ? after.index : before.index);
    if (!moved || after.index != expected || after.count != before.count ||
        crossed != pointer)
      throw Error("native_error",
                  "The native history did not move by exactly this step.",
                  {{"history", history}});
    if (isolation.events())
      throw Error("gui_busy", "Events were processed during the live commit.",
                  eventLoopError(history));
    result.insert("history", history);
  }
  ownedEntries(state)->observe();
  result.insert("after_fingerprint", documentFingerprint(state));
  return result;
}

int eventsDuringLastCommit() { return lastCommitEvents; }

#ifdef BUILD_UI_PORT_TESTS
void setLiveCommitFault(const QString& domain, LiveFaultStage stage) {
  commitFaultDomain = domain;
  commitFaultStage  = stage;
}
#endif

}  // namespace Live
}  // namespace GroundzeroAutomation
