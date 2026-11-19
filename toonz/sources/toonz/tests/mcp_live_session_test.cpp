#include "tests/mcp_live_session_test.h"

#include <QJsonArray>
#include <QString>
#include <stdexcept>

#include "automation_live.h"
#include "automation_live_core.h"
#include "cellselection.h"
#include "tapp.h"
#include "tundo.h"
#include "toonz/levelset.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonzqt/tselectionhandle.h"

namespace {

using GroundzeroAutomation::Error;
namespace Live = GroundzeroAutomation::Live;

const QString instance = "00000000-0000-4000-8000-0000000000c1";

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

QString operation(int value) {
  return "00000000-0000-4000-8000-" +
         QString::number(value, 16).rightJustified(12, '0');
}

TXsheet* sheet() {
  return TApp::instance()->getCurrentScene()->getScene()->getXsheet();
}

// What the document is: history position, generation, dirty flag, digest.
struct Document final {
  int index, count;
  std::uint64_t change;
  bool dirty;
  QString fingerprint;
  bool operator==(const Document& other) const {
    return index == other.index && count == other.count &&
           change == other.change && dirty == other.dirty &&
           fingerprint == other.fingerprint;
  }
};

class Session final {
public:
  Session() : m_state(Live::createSceneState(instance)) {}

  QString epoch() {
    return Live::refreshScene(*m_state).value("scene_epoch").toString();
  }

  QJsonObject get() {
    return Live::sessionGet(*m_state, {{"scene_epoch", epoch()}});
  }

  QJsonObject set(const QString& token, const QJsonObject& fields) {
    QJsonObject params{{"instance_id", instance},
                       {"scene_epoch", epoch()},
                       {"operation_id", operation(++m_operations)},
                       {"expected_session_token", token}};
    for (auto it = fields.begin(); it != fields.end(); ++it)
      params.insert(it.key(), it.value());
    return Live::sessionSet(*m_state, params);
  }

  QString refused(const QString& token, const QJsonObject& fields) {
    const Document before = document();
    try {
      set(token, fields);
    } catch (const Error& error) {
      require(document() == before,
              "A refused session set touched the document");
      return error.code;
    }
    throw std::runtime_error("A session set was not refused");
  }

  Document document() {
    auto* history = TUndoManager::manager();
    epoch();
    return {history->getCurrentHistoryIndex(), history->getHistoryCount(),
            history->changeGeneration(),
            TApp::instance()->getCurrentScene()->getDirtyFlag(),
            Live::documentDigest(*m_state)};
  }

  Live::SceneState& state() { return *m_state; }

private:
  std::shared_ptr<Live::SceneState> m_state;
  int m_operations = 0;
};

TXshLevel* fixtureLevel() {
  auto* levels = TApp::instance()->getCurrentScene()->getScene()->getLevelSet();
  require(levels->getLevelCount() > 0, "The live fixture has no level");
  return levels->getLevel(0);
}

// Two exposed columns, so cells and columns can be selected.
void addColumns() {
  TXshLevel* level = fixtureLevel();
  for (int column = 0; column < 2; ++column)
    sheet()->setCell(0, column, TXshCell(level, TFrameId(1)));
}

QString columnId(Session& session, int index) {
  session.epoch();
  return Live::columnHandle(session.state(), sheet()->getColumn(index));
}

// DRW-02 #4 (session half), P-LC-7: a read changes nothing.
void readLeavesEverything() {
  Session session;
  const Document before  = session.document();
  const int frame        = TApp::instance()->getCurrentFrame()->getFrame();
  const QJsonObject read = session.get();
  require(read.value("session_token").toString().size() == 64 &&
              read.value("frame") == frame &&
              read.value("frame_type") == "scene",
          "live.session.get did not report the frame and token");
  require(session.document() == before &&
              TApp::instance()->getCurrentFrame()->getFrame() == frame,
          "live.session.get changed the document or the frame");
}

// COV-05 #3 and P-LC-7: frame and selection change; the document does not.
void setFrameAndSelection() {
  Session session;
  const Document before = session.document();
  QJsonObject result    = session.set(
      session.get().value("session_token").toString(), {{"frame", 7}});
  require(TApp::instance()->getCurrentFrame()->getFrame() == 7 &&
              result.value("applied") == QJsonArray{"frame"} &&
              result.value("history_unchanged") == true,
          "live.session.set did not set the frame");
  const QJsonObject cells{
      {"kind", "cells"},
      {"column_ids", QJsonArray{columnId(session, 0), columnId(session, 1)}},
      {"rows", QJsonObject{{"first", 0}, {"last", 3}}}};
  session.set(session.get().value("session_token").toString(),
              {{"selection", cells}});
  const QJsonObject read = session.get().value("selection").toObject();
  require(read.value("kind") == "cells" &&
              read.value("column_ids") == cells.value("column_ids") &&
              read.value("rows") == cells.value("rows"),
          "The cell selection set is not the one read back");
  const QJsonObject columns{{"kind", "columns"},
                            {"column_ids", QJsonArray{columnId(session, 1)}}};
  session.set(session.get().value("session_token").toString(),
              {{"selection", columns}});
  require(session.get().value("selection").toObject().value("column_ids") ==
              columns.value("column_ids"),
          "The column selection set is not the one read back");
  session.set(session.get().value("session_token").toString(),
              {{"selection", QJsonObject{{"kind", "none"}}}});
  require(session.get().value("selection").toObject().value("kind") == "none",
          "Clearing the selection left one");
  require(session.document() == before,
          "A session set changed the document, history or dirty flag");
}

// COV-05 F5: a person's newer choice is never overwritten.
void staleSessionToken() {
  Session session;
  const QString token = session.get().value("session_token").toString();
  TApp::instance()->getCurrentFrame()->setFrame(3);
  require(session.refused(token, {{"frame", 9}}) == "session_changed" &&
              TApp::instance()->getCurrentFrame()->getFrame() == 3,
          "A stale session token overwrote the person's frame");
}

// COV-05 F3: a deleted member is reported gone and is never actionable.
void deletedMemberNotActionable() {
  Session session;
  const QString removed = columnId(session, 1);
  sheet()->removeColumn(1);
  const QString token = session.get().value("session_token").toString();
  const QJsonObject columns{{"kind", "columns"},
                            {"column_ids", QJsonArray{removed}}};
  require(session.refused(token, {{"selection", columns}}) == "target_deleted",
          "A deleted column was accepted as a selection member");
  require(session.refused(session.get().value("session_token").toString(),
                          {{"selection", QJsonObject{{"kind", "fx"}}}}) ==
              "unsupported_target",
          "An unsupported selection kind was not refused before any change");
}

// COV-05 #4: a route that needs a selection gets a private one; the person's
// is restored, and a route that touches the person's is refused.
struct ClearSelection final {
  ~ClearSelection() {
    TApp::instance()->getCurrentSelection()->setSelection(nullptr);
  }
};

void temporaryContextRestored() {
  Session session;
  TCellSelection person;
  const ClearSelection clear;
  person.selectCells(0, 0, 2, 0);
  person.makeCurrent();
  const QJsonObject before = session.get().value("selection").toObject();
  TCellSelection temporary;
  bool sawTemporary = false;
  Live::withTemporarySelection(session.state(), &temporary, [&]() {
    sawTemporary =
        TApp::instance()->getCurrentSelection()->getSelection() == &temporary;
  });
  require(sawTemporary, "The route did not run with the private selection");
  require(TApp::instance()->getCurrentSelection()->getSelection() == &person &&
              session.get().value("selection").toObject() == before,
          "The person's selection was not restored after the route");
  try {
    Live::withTemporarySelection(session.state(), &temporary,
                                 [&]() { person.selectCells(0, 0, 0, 0); });
  } catch (const Error& error) {
    require(error.code == "native_error",
            "A changed person selection was refused with another code");
    return;
  }
  throw std::runtime_error(
      "A route that changed the person's selection passed");
}

}  // namespace

void runNativeLiveSessionTests() {
  addColumns();
  TUndoManager::manager()->reset();
  readLeavesEverything();
  setFrameAndSelection();
  staleSessionToken();
  temporaryContextRestored();
  deletedMemberNotActionable();
  TApp::instance()->getCurrentSelection()->setSelection(nullptr);
  TApp::instance()->getCurrentFrame()->setFrame(0);
}
