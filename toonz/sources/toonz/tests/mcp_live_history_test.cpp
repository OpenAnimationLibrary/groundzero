#include "tests/mcp_live_history_test.h"

#include <QCoreApplication>
#include <QDialog>
#include <QEventLoop>
#include <QJsonArray>
#include <QString>
#include <QTimer>
#include <functional>
#include <stdexcept>
#include <string>

#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_history.h"
#include "tapp.h"
#include "toonz/doubleparamcmd.h"
#include "toonz/preferences.h"
#include "toonz/tfxhandle.h"
#include "toonz/childstack.h"
#include "toonz/txsheethandle.h"
#include "tdoubleparam.h"
#include "tfx.h"
#include "tparamcontainer.h"
#include "toonz/fxdag.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "tundo.h"

namespace {

using GroundzeroAutomation::Error;
namespace Live = GroundzeroAutomation::Live;

const QString instance = "00000000-0000-4000-8000-0000000000b1";

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

QString operation(int value) {
  return "00000000-0000-4000-8000-" +
         QString::number(value, 16).rightJustified(12, '0');
}

TXsheet* sheet() {
  return TApp::instance()->getCurrentScene()->getScene()->getTopXsheet();
}

TDoubleParam* cameraX() {
  auto* tree = sheet()->getStageObjectTree();
  return tree->getStageObject(tree->getCurrentCameraId(), false)
      ->getParam(TStageObject::T_X);
}

// The path position: a channel whose cycle the detached tools refuse.
TDoubleParam* cameraPath() {
  auto* tree = sheet()->getStageObjectTree();
  return tree->getStageObject(tree->getCurrentCameraId(), false)
      ->getParam(TStageObject::T_Path);
}

TFx* namedFx(const std::wstring& name) {
  auto* effects = sheet()->getFxDag()->getInternalFxs();
  for (int index = 0; index < effects->getFxCount(); ++index)
    if (effects->getFx(index)->getName() == name) return effects->getFx(index);
  throw std::runtime_error("The live fixture Blur is missing");
}

struct History final {
  int count;
  int index;
  bool operator==(const History& other) const {
    return count == other.count && index == other.index;
  }
};

History history() {
  auto* manager = TUndoManager::manager();
  return {manager->getHistoryCount(), manager->getCurrentHistoryIndex()};
}

const QString clientA = "00000000-0000-4000-8000-0000000000a1";
const QString clientB = "00000000-0000-4000-8000-0000000000a2";

class Session final {
public:
  Session() : m_state(Live::createSceneState(instance)) {
    Live::setCaller(*m_state, clientA);
  }

  Live::SceneState& state() { return *m_state; }
  void as(const QString& client) { Live::setCaller(*m_state, client); }

  QString epoch() {
    return Live::refreshScene(*m_state).value("scene_epoch").toString();
  }

  QJsonObject status() {
    return Live::refreshScene(*m_state).value("history").toObject();
  }

  // live.history.undo or .redo of one entry with the token last read.
  QJsonObject step(const QString& entryId, const QString& token, bool redo) {
    return Live::historyStep(*m_state,
                             {{"instance_id", instance},
                              {"scene_epoch", epoch()},
                              {"operation_id", operation(++m_operations)},
                              {"entry_id", entryId},
                              {"history_token", token}},
                             redo);
  }

  // The refusal code of a step that must change nothing.
  QString refusedStep(const QString& entryId, const QString& token, bool redo) {
    const auto entries = history();
    try {
      step(entryId, token, redo);
    } catch (const Error& error) {
      require(history() == entries,
              "A refused agent undo or redo moved the history");
      return error.code;
    }
    throw std::runtime_error("An agent undo or redo was not refused");
  }

  QJsonObject inspect() {
    const QString epoch =
        Live::refreshScene(*m_state).value("scene_epoch").toString();
    return Live::inspectScene(*m_state, {{"scene_epoch", epoch}});
  }

  QJsonObject target(const QString& field, const QString& id) {
    for (const QJsonValue& item :
         inspect().value("editable_targets").toArray()) {
      const QJsonObject target = item.toObject();
      if (target.value(field) == id &&
          (field != "object_id" || target.value("channel") == "x"))
        return target;
    }
    throw std::runtime_error("The live fixture target is not editable");
  }

  QJsonObject camera() {
    for (const QJsonValue& item : inspect().value("stage_objects").toArray())
      if (item.toObject().value("kind") == "camera")
        return target("object_id",
                      item.toObject().value("object_id").toString());
    throw std::runtime_error("The live fixture camera is missing");
  }

  QJsonObject blur() {
    for (const QJsonValue& item : inspect().value("fx").toArray())
      if (item.toObject().value("name") == "Live default blur")
        return target("fx_id", item.toObject().value("fx_id").toString());
    throw std::runtime_error("The live fixture Blur is not inspected");
  }

  QJsonObject edit(const QJsonObject& target, const QString& fingerprint,
                   double value) {
    QJsonObject params{
        {"instance_id", instance},
        {"scene_epoch",
         Live::refreshScene(*m_state).value("scene_epoch").toString()},
        {"operation_id", operation(++m_operations)},
        {"expected_fingerprint", fingerprint},
        {"value", value},
        {"unit", target.value("unit")}};
    if (target.contains("object_id")) {
      params.insert("object_id", target.value("object_id"));
      params.insert("channel", "x");
      params.insert("frame", 10);
      return Live::editStage(*m_state, params);
    }
    params.insert("fx_id", target.value("fx_id"));
    params.insert("parameter", "value");
    params.insert("location", "default");
    return Live::editFx(*m_state, params);
  }

  // Requires a stale_target refusal that changes no value and no history.
  QJsonObject stale(const QJsonObject& target, const QString& fingerprint,
                    const std::function<double()>& observe) {
    const double before   = observe();
    const History entries = history();
    try {
      edit(target, fingerprint, before + 7);
    } catch (const Error& error) {
      require(error.code == "stale_target",
              "A stale live edit was refused with another code");
      require(observe() == before && history() == entries,
              "A refused stale live edit changed the scene or history");
      return error.details;
    }
    throw std::runtime_error("A stale live edit was applied");
  }

private:
  std::shared_ptr<Live::SceneState> m_state;
  int m_operations = 0;
};

void requireReason(const QJsonObject& details, const QString& reason,
                   const QString& current) {
  require(details.value("reason") == reason,
          "A stale live edit reported the wrong reason");
  require(details.keys() == QStringList({"current_fingerprint", "reason"}) &&
              details.value("current_fingerprint") == current,
          "A stale live edit did not report the current fingerprint");
}

double cameraValue() { return cameraX()->getValue(10); }

// An edit prepared before an undo or redo is refused; the reason says whether
// the content differs or only the history moved, and the current fingerprint
// lets the caller retry after re-checking the value.
void undoAndRedo() {
  Session session;
  const QJsonObject original = session.camera();
  const QString beforeEdit  = original.value("expected_fingerprint").toString();
  const QJsonObject applied = session.edit(original, beforeEdit, 3);
  const QString afterEdit   = applied.value("after_fingerprint").toString();
  require(applied.value("changed") == true && cameraValue() == 3,
          "The live history fixture edit was not applied");
  TUndoManager::manager()->undo();
  require(cameraValue() == 1, "Native undo did not restore the camera key");
  const QString undone =
      session.camera().value("expected_fingerprint").toString();
  require(undone != beforeEdit,
          "Undo restored a fingerprint the history had already passed");
  requireReason(session.stale(original, beforeEdit, cameraValue),
                "history_changed", undone);
  requireReason(session.stale(original, afterEdit, cameraValue),
                "content_changed", undone);
  TUndoManager::manager()->redo();
  require(cameraValue() == 3, "Native redo did not reapply the camera key");
  const QString redone =
      session.camera().value("expected_fingerprint").toString();
  require(redone != afterEdit,
          "Redo restored a fingerprint the history had already passed");
  requireReason(session.stale(original, afterEdit, cameraValue),
                "history_changed", redone);
  const QJsonObject refused = session.stale(original, undone, cameraValue);
  requireReason(refused, "content_changed", redone);
  const QJsonObject retried = session.edit(
      original, refused.value("current_fingerprint").toString(), 5);
  require(retried.value("changed") == true && cameraValue() == 5,
          "A retry with the reported current fingerprint was refused");
}

void unknownFingerprint() {
  Session session;
  const QJsonObject target = session.camera();
  const QString current    = target.value("expected_fingerprint").toString();
  requireReason(session.stale(target, QString(64, 'f'), cameraValue),
                "content_changed", current);
}

void replacedTarget() {
  Session session;
  TFx* effect          = namedFx(L"Live default blur");
  const auto blurValue = [effect]() {
    return dynamic_cast<TDoubleParam*>(effect->getParams()->getParam("value"))
        ->getDefaultValue();
  };
  const QJsonObject target = session.blur();
  const QString before     = target.value("expected_fingerprint").toString();
  effect->getParams()->unlink();
  const QString current =
      session.blur().value("expected_fingerprint").toString();
  requireReason(session.stale(target, before, blurValue), "target_replaced",
                current);
}

// A person's ordinary edit through the editor's own key command.
void personEdit(double delta) {
  auto* curve = cameraX();
  KeyframeSetter edit(curve, curve->getClosestKeyframe(10));
  edit.setValue(curve->getValue(10) + delta);
}

TDoubleParam* pegX() {
  auto* tree = sheet()->getStageObjectTree();
  return tree->getStageObject(TStageObjectId::PegbarId(0), false)
      ->getParam(TStageObject::T_X);
}

QJsonObject agentEdit(Session& session, double value) {
  const QJsonObject target = session.camera();
  return session.edit(target, target.value("expected_fingerprint").toString(),
                      value);
}

QString entryOf(const QJsonObject& result) {
  const QString id =
      result.value("history").toObject().value("entry_id").toString();
  require(!id.isEmpty(), "A changing live edit reported no owned entry");
  return id;
}

const Live::OwnedRecord* record(Session& session, const QString& entryId) {
  return Live::ownedEntries(session.state())->find(entryId);
}

QString recordState(Session& session, const QString& entryId) {
  const auto* found = record(session, entryId);
  require(found, "An owned record disappeared from the table");
  return found->state;
}

// P-LC-1 and R-U3: a record is alive exactly while its entry is in history.
void ownedEntryLifecycle() {
  Session session;
  TUndoManager::manager()->reset();
  const QString first = entryOf(agentEdit(session, 11));
  require(record(session, first)->alive &&
              recordState(session, first) == "in_history",
          "A committed live entry is not recorded as owned");
  require(session.status().value("head_entry_id") == first,
          "live.status does not name the agent's head entry");
  TUndoManager::manager()->undo();
  require(recordState(session, first) == "undone",
          "A person's Undo did not mark the agent entry undone");
  require(session.status().value("redo_entry_id") == first,
          "live.status does not name the agent's redo entry");
  personEdit(0.5);
  require(!record(session, first)->alive &&
              recordState(session, first) == "discarded",
          "A redo discard did not end the owned record");
  const QString second = entryOf(agentEdit(session, 12));
  TUndoManager::manager()->setUndoMemorySize(0);
  personEdit(0.25);
  Preferences::instance()->setUndoMemorySize();
  require(recordState(session, second) == "trimmed",
          "A history trim did not end the owned record");
  const QString third = entryOf(agentEdit(session, 13));
  TUndoManager::manager()->reset();
  require(recordState(session, third) == "reset",
          "A history reset did not end the owned record");
  personEdit(0.125);
  const auto* head = TUndoManager::manager()->getUndoItem(
      TUndoManager::manager()->getCurrentHistoryIndex());
  require(!Live::ownedEntries(session.state())->findAlive(head),
          "A person's entry was read as owned after pointer reuse");
}

QJsonObject blockCommit(Session& session, const std::function<void()>& run) {
  session.epoch();
  return Live::commitBlock(session.state(),
                           {"test", operation(900), "Synthetic Route"}, run);
}

void personPegEdit(double delta) {
  auto* curve = pegX();
  KeyframeSetter edit(curve, curve->getClosestKeyframe(10));
  edit.setValue(curve->getValue(10) + delta);
}

// D-LC-2: the marker is added only when the block received a native entry;
// an empty block leaves no entry but still reports the redo it discarded.
void markerOnlyWithNativeEntries() {
  Session session;
  TUndoManager::manager()->reset();
  personEdit(0.5);
  TUndoManager::manager()->undo();
  const History before    = history();
  const QJsonObject empty = blockCommit(session, []() {});
  require(empty.value("entries_added") == 0 &&
              empty.value("entry_id").isNull() &&
              empty.value("redo_discarded") == 1,
          "An empty route block did not report its redo discard");
  require(history().count == before.count - 1,
          "An empty route block left an entry in history");
  const QJsonObject added = blockCommit(session, []() { personPegEdit(1); });
  require(added.value("entries_added") == 1 &&
              added.value("count_after") == history().count,
          "A route with a native entry was not one block entry");
  const QString entry = added.value("entry_id").toString();
  require(record(session, entry) && record(session, entry)->alive,
          "A block entry with its marker is not owned");
  TUndo* head = TUndoManager::manager()->getUndoItem(
      TUndoManager::manager()->getCurrentHistoryIndex());
  require(head->getHistoryString().startsWith(
              QObject::tr("Live Automation: %1").arg("Synthetic Route")),
          "The block entry is not labelled by its marker");
}

// R-U4: a same-value edit opens no block and keeps the person's redo branch.
void noBlockForNoChange() {
  Session session;
  TUndoManager::manager()->reset();
  personEdit(0.5);
  TUndoManager::manager()->undo();
  const History before   = history();
  const QJsonObject edit = agentEdit(session, cameraValue());
  const QJsonObject h    = edit.value("history").toObject();
  require(edit.value("changed") == false && h.value("redo_discarded") == 0 &&
              h.value("entries_added") == 0 && history() == before,
          "A no-change live edit touched the person's redo branch");
}

// ARC-08 F2: a compound edit that fails after its first native change closes
// the block with its marker and reports the partial entry.
void compoundPartialClosesWithMarker() {
  Session session;
  TUndoManager::manager()->reset();
  const History before = history();
  Live::resetMutationStarted(session.state());
  try {
    blockCommit(session, []() {
      personPegEdit(1);
      throw Error("native_error", "The second native step failed.");
    });
  } catch (const Error& error) {
    const QJsonObject h = error.details.value("history").toObject();
    require(error.code == "native_error" && h.value("entries_added") == 1 &&
                !h.value("entry_id").isNull(),
            "A partial compound edit did not report its entry");
    require(history().count == before.count + 1,
            "A partial compound edit left more or less than one entry");
    require(Live::mutationStarted(session.state()),
            "A partial compound edit was not marked as started");
    require(record(session, h.value("entry_id").toString())->alive,
            "The partial entry is not owned");
    return;
  }
  throw std::runtime_error("A failing compound edit reported success");
}

// SCN-18 F1: an edit after the person's Undo says it dropped their redo step.
void historyFieldsAfterPersonUndo() {
  Session session;
  TUndoManager::manager()->reset();
  personEdit(0.5);
  TUndoManager::manager()->undo();
  const QJsonObject h =
      agentEdit(session, cameraValue() + 2).value("history").toObject();
  require(h.value("redo_discarded") == 1 && h.value("entries_added") == 1 &&
              h.value("trimmed") == 0 &&
              h.value("index_after") == h.value("index_before").toInt() + 1 &&
              h.value("count_after") == h.value("count_before"),
          "The history fields do not report the discarded redo step");
}

// P-LC-3 and R-C2: processEvents, a nested loop and a modal dialog are seen
// during a commit; a synchronous signal is not. A route that spins events
// before changing anything is refused and leaves nothing.
void eventLoopDuringCommit() {
  Session session;
  TUndoManager::manager()->reset();
  const History before                = history();
  const std::function<void()> spins[] = {
      []() { QCoreApplication::processEvents(); },
      []() {
        QEventLoop loop;
        QTimer::singleShot(0, &loop, &QEventLoop::quit);
        loop.exec();
      },
      []() {
        QDialog dialog;
        QTimer::singleShot(0, &dialog, &QDialog::accept);
        dialog.exec();
      }};
  for (const auto& spin : spins) {
    try {
      blockCommit(session, spin);
      throw std::runtime_error("A route that spun events was admitted");
    } catch (const Error& error) {
      require(error.code == "gui_busy" &&
                  error.details.value("reasons").toArray().contains(
                      "event_loop_during_commit"),
              "A route that spun events was not refused as gui_busy");
    }
    require(history() == before, "A refused spinning route left an entry");
  }
  blockCommit(session, []() {
    TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  });
  require(Live::eventsDuringLastCommit() == 0,
          "A synchronous signal was counted as event processing");
}

// ARC-08 #5 and R-U6: the agent undoes and redoes its own head step.
void agentUndoOwnHead() {
  Session session;
  TUndoManager::manager()->reset();
  const double original = cameraValue();
  const QString entry   = entryOf(agentEdit(session, original + 4));
  const QJsonObject undone =
      session.step(entry, session.status().value("token").toString(), false);
  const QJsonObject h = undone.value("history").toObject();
  require(cameraValue() == original &&
              h.value("index_after") == h.value("index_before").toInt() - 1 &&
              undone.value("reversed_operation_id").toString().size() == 36 &&
              undone.value("domain") == "stage",
          "Agent undo did not reverse exactly its own step");
  require(recordState(session, entry) == "undone",
          "Agent undo did not mark its record undone");
  session.step(entry, session.status().value("token").toString(), true);
  require(cameraValue() == original + 4 &&
              recordState(session, entry) == "in_history",
          "Agent redo did not reapply its own step");
}

// ARC-08 #5, F4: a person's step on top is never undone by the agent.
void personEditBlocksAgentUndo() {
  Session session;
  TUndoManager::manager()->reset();
  const QString entry = entryOf(agentEdit(session, cameraValue() + 3));
  personPegEdit(0.5);
  const double peg = pegX()->getValue(10);
  require(session.refusedStep(entry, session.status().value("token").toString(),
                              false) == "history_not_owned",
          "Agent undo with a person's step on top was not history_not_owned");
  require(pegX()->getValue(10) == peg,
          "A refused agent undo changed the person's work");
}

// The person undid their step and the agent's after it: the next redo step
// is the person's, so the agent may not redo; once the person redoes their
// own step the agent's is next and the agent may redo it.
void personUndoThenAgentRedo() {
  Session session;
  TUndoManager::manager()->reset();
  personPegEdit(0.5);
  const QString entry = entryOf(agentEdit(session, cameraValue() + 3));
  TUndoManager::manager()->undo();
  TUndoManager::manager()->undo();
  require(session.refusedStep(entry, session.status().value("token").toString(),
                              true) == "history_not_owned",
          "Agent redo with the person's undone step first was not refused");
  TUndoManager::manager()->redo();
  session.step(entry, session.status().value("token").toString(), true);
  require(recordState(session, entry) == "in_history",
          "Agent redo after the person's redo did not reapply its step");
}

// FXR-05 F4: a discarded or trimmed entry is refused history_trimmed.
void trimmedAndDiscardedRefused() {
  Session session;
  TUndoManager::manager()->reset();
  const QString discarded = entryOf(agentEdit(session, cameraValue() + 1));
  TUndoManager::manager()->undo();
  personPegEdit(0.5);
  require(
      session.refusedStep(discarded, session.status().value("token").toString(),
                          true) == "history_trimmed",
      "A discarded agent entry was not history_trimmed");
  const QString trimmed = entryOf(agentEdit(session, cameraValue() + 1));
  TUndoManager::manager()->setUndoMemorySize(0);
  personPegEdit(0.25);
  Preferences::instance()->setUndoMemorySize();
  require(
      session.refusedStep(trimmed, session.status().value("token").toString(),
                          false) == "history_trimmed",
      "A trimmed agent entry was not history_trimmed");
}

// D-LC-7: client A cannot undo client B's head, and a stale token refuses.
void otherClientAndStaleToken() {
  Session session;
  TUndoManager::manager()->reset();
  session.as(clientB);
  const QString entry = entryOf(agentEdit(session, cameraValue() + 2));
  session.as(clientA);
  require(session.refusedStep(entry, session.status().value("token").toString(),
                              false) == "history_changed",
          "Client A undid client B's step");
  session.as(clientB);
  const QString token = session.status().value("token").toString();
  personPegEdit(0.5);
  TUndoManager::manager()->undo();
  require(session.refusedStep(entry, token, false) == "history_changed",
          "Agent undo with a stale history token was not history_changed");
}

struct Notifications final {
  int xsheet = 0, scene = 0;
  QMetaObject::Connection a, b;
  Notifications() {
    a = QObject::connect(TApp::instance()->getCurrentXsheet(),
                         &TXsheetHandle::xsheetChanged, [this]() { ++xsheet; });
    b = QObject::connect(TApp::instance()->getCurrentScene(),
                         &TSceneHandle::sceneChanged, [this]() { ++scene; });
  }
  ~Notifications() {
    QObject::disconnect(a);
    QObject::disconnect(b);
  }
};

// ARC-08 #3 (part): the edit, its agent undo and its agent redo each notify
// the editor's xsheet and scene once.
void notificationRoundTrip() {
  Session session;
  TUndoManager::manager()->reset();
  QString entry;
  {
    Notifications seen;
    entry = entryOf(agentEdit(session, cameraValue() + 2));
    require(seen.xsheet == 1 && seen.scene == 1,
            "A live edit did not notify xsheet and scene once");
  }
  for (const bool redo : {false, true}) {
    Notifications seen;
    session.step(entry, session.status().value("token").toString(), redo);
    require(seen.xsheet == 1 && seen.scene == 1,
            "An agent undo or redo did not notify xsheet and scene once");
  }
}

// R-O8: while the person is inside a sub-xsheet the live service stays bound
// to the root sheet and every write and agent undo is gui_busy.
void subXsheetRefusesWrites() {
  Session session;
  TUndoManager::manager()->reset();
  const QString entry = entryOf(agentEdit(session, cameraValue() + 1));
  ToonzScene* scene   = TApp::instance()->getCurrentScene()->getScene();
  ChildStack* stack   = scene->getChildStack();
  const int column    = sheet()->getFirstFreeColumnIndex();
  require(stack->createChild(0, column), "The fixture sub-xsheet was not made");
  const QString epoch = session.epoch();
  require(stack->openChild(0, column), "The fixture sub-xsheet did not open");
  TApp::instance()->getCurrentXsheet()->setXsheet(scene->getXsheet());
  const auto close = [&]() {
    int row = 0, col = 0;
    stack->closeChild(row, col);
    TApp::instance()->getCurrentXsheet()->setXsheet(scene->getXsheet());
  };
  const auto refused = [](const std::function<void()>& write) {
    try {
      write();
    } catch (const Error& error) {
      return error.code == "gui_busy" &&
             error.details.value("reasons").toArray().contains(
                 "sub_xsheet_open");
    }
    return false;
  };
  try {
    require(session.epoch() == epoch,
            "Opening a sub-xsheet rebound the live service to it");
    require(refused([&]() {
              Live::requireWritable(session.state(),
                                    {{"instance_id", instance},
                                     {"scene_epoch", session.epoch()}});
            }),
            "The shared write admission passed inside a sub-xsheet");
    require(refused([&]() {
              session.step(entry, session.status().value("token").toString(),
                           false);
            }),
            "An agent undo ran inside a sub-xsheet");
  } catch (...) {
    close();
    throw;
  }
  close();
}

// R-S4: structural edits retire every handle; the handle budget counts live
// handles only, so an epoch survives many more re-inspections than the
// budget would allow if retired handles counted.
void retiredHandlesFreeTheBudget() {
  Session session;
  TUndoManager::manager()->reset();
  for (int round = 0; round < 80; ++round) {
    sheet()->insertColumn(0);
    session.inspect();
    sheet()->removeColumn(0);
    session.inspect();
  }
}

// R-S2 with qualification: the document fingerprint check refuses a scene
// that has constructs the live snapshot does not qualify.
void documentFreshRefusesUnsupported() {
  Session session;
  TUndoManager::manager()->reset();
  const QJsonObject read = session.inspect();
  cameraPath()->enableCycle(true);
  try {
    Live::requireDocumentFresh(
        session.state(), {{"expected_fingerprint",
                           session.inspect().value("document_fingerprint")}});
    cameraPath()->enableCycle(false);
  } catch (const Error& error) {
    cameraPath()->enableCycle(false);
    require(error.code == "unsupported_target" &&
                !error.details.value("reasons").toArray().isEmpty(),
            "An unqualified scene was refused with another code");
    return;
  }
  Q_UNUSED(read);
  throw std::runtime_error("An unqualified scene passed the document check");
}

// R-U, compound rule: a shape (a) apply that throws after its native change
// is reported as started, with the history it left.
void throwAfterChangeIsPartial() {
  Session session;
  TUndoManager::manager()->reset();
  session.epoch();
  Live::resetMutationStarted(session.state());
  const double before = cameraX()->getDefaultValue();
  try {
    Live::commitUndo(
        session.state(), {"test", operation(901), "Throwing"},
        []() -> std::unique_ptr<Live::LiveUndo> {
          cameraX()->setDefaultValue(cameraX()->getDefaultValue() + 1);
          throw Error("native_error", "The step failed.");
        });
  } catch (const Error& error) {
    cameraX()->setDefaultValue(before);
    require(Live::mutationStarted(session.state()) &&
                error.details.contains("history"),
            "A throw after a native change was not reported as started");
    return;
  }
  throw std::runtime_error("A throwing apply reported success");
}

// R-U6: the person's Undo works on an agent entry after the service is gone.
void undoAfterServiceStillWorks() {
  TUndoManager::manager()->reset();
  double before = 0;
  {
    Session session;
    before = cameraValue();
    agentEdit(session, before + 6);
  }
  TUndoManager::manager()->undo();
  require(cameraValue() == before,
          "The person's Undo of an agent step failed after the service ended");
}

}  // namespace

namespace {

QStringList failures;

// Runs one case and records a failure by name, so one run names every case
// that failed; the runner throws once at the end.
void named(const char* name, void (*test)()) {
  try {
    test();
  } catch (const std::exception& error) {
    failures.append(QString("%1: %2").arg(name, error.what()));
    TUndoManager::manager()->reset();
  }
}

}  // namespace

void runNativeLiveHistoryTests() {
  named("undoAndRedo", undoAndRedo);
  named("unknownFingerprint", unknownFingerprint);
  named("replacedTarget", replacedTarget);
  named("ownedEntryLifecycle", ownedEntryLifecycle);
  named("markerOnlyWithNativeEntries", markerOnlyWithNativeEntries);
  named("noBlockForNoChange", noBlockForNoChange);
  named("compoundPartialClosesWithMarker", compoundPartialClosesWithMarker);
  named("historyFieldsAfterPersonUndo", historyFieldsAfterPersonUndo);
  named("eventLoopDuringCommit", eventLoopDuringCommit);
  named("agentUndoOwnHead", agentUndoOwnHead);
  named("personEditBlocksAgentUndo", personEditBlocksAgentUndo);
  named("personUndoThenAgentRedo", personUndoThenAgentRedo);
  named("trimmedAndDiscardedRefused", trimmedAndDiscardedRefused);
  named("otherClientAndStaleToken", otherClientAndStaleToken);
  named("notificationRoundTrip", notificationRoundTrip);
  named("undoAfterServiceStillWorks", undoAfterServiceStillWorks);
  named("subXsheetRefusesWrites", subXsheetRefusesWrites);
  named("documentFreshRefusesUnsupported", documentFreshRefusesUnsupported);
  named("throwAfterChangeIsPartial", throwAfterChangeIsPartial);
  named("retiredHandlesFreeTheBudget", retiredHandlesFreeTheBudget);
  TUndoManager::manager()->reset();
  if (!failures.isEmpty())
    throw std::runtime_error(failures.join("; ").toStdString());
}
