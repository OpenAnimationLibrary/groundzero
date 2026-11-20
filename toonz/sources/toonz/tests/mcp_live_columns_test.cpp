#include "tests/mcp_live_sheet_test.h"

#include <QJsonArray>
#include <QJsonObject>
#include <functional>
#include <stdexcept>

#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_domains.h"
#include "automation_live_history.h"
#include "columncommand.h"
#include "tapp.h"
#include "tests/mcp_live_sheet_fixture.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectcmd.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "tundo.h"

// Slice S3 of the W4 live sheet contract: the proofs of R-O7 for the live
// column tools built so far (create, move, update) on the sheet fixture
// (column 0 = 1,1,2,_,_,3,3,3; column 1 = drawing 1 on rows 0 to 5).

namespace {

using GroundzeroAutomation::Error;
using LiveSheetTest::require;
namespace Live = GroundzeroAutomation::Live;

TXsheet* sheet() { return LiveSheetTest::rootSheet(); }

QString columnHandle(LiveSheetTest::Session& session, int index) {
  for (const QJsonValue& column : session.inspect().value("columns").toArray())
    if (column["index"].toInt() == index) return column["column_id"].toString();
  throw std::runtime_error("The fixture column is missing");
}

QJsonObject column(int index) { return {{"$column", index}}; }

std::vector<LiveSheetTest::ThreeWayCase> cases(
    LiveSheetTest::Session& session) {
  const QString first  = columnHandle(session, 0);
  const QString second = columnHandle(session, 1);
  const QJsonObject create{{"name", "Live column"}, {"position", 1}};
  const QJsonObject update{{"opacity", 0.5}, {"camstand_visible", false}};
  QJsonObject updateLive = update, updateRef = update;
  updateLive["column_id"] = first;
  updateRef["column_id"]  = column(0);
  return {{"column.create", create, create,
           []() {
             // The editor's insert, then its rename (two steps).
             ColumnCmd::insertEmptyColumn(1);
             TStageObjectCmd::rename(TStageObjectId::ColumnId(1), "Live column",
                                     TApp::instance()->getCurrentXsheet());
           }},
          {"column.move",
           {{"column_ids", QJsonArray{second}}, {"before_position", 0}},
           {{"column_ids", QJsonArray{column(1)}}, {"before_position", 0}},
           []() { sheet()->moveColumn(1, 0); },
           []() { sheet()->moveColumn(1, 0); }},
          {"column.update", updateLive, updateRef,
           []() {
             // The setters the header toggle and the transparency popup call.
             sheet()->getColumn(0)->setOpacity(128);
             sheet()->getColumn(0)->setCamstandVisible(false);
           },
           []() {
             sheet()->getColumn(0)->setOpacity(255);
             sheet()->getColumn(0)->setCamstandVisible(true);
           }}};
}

void threeWays(int index) {
  LiveSheetTest::Session session;
  LiveSheetTest::oneEntryThreeWays(session, cases(session).at(index));
}

// ARC-05 F2, SCN-02 #2, SCN-06 F2: after the person moves a column, an edit
// prepared before is stale, never redirected; a fresh read names the same
// column by its handle.
void moveMakesQueuedEditStale() {
  LiveSheetTest::Session session;
  const QString first = columnHandle(session, 0);
  const QJsonObject params =
      session.params({{"column_id", first}, {"opacity", 0.25}});
  sheet()->moveColumn(0, 1);
  require(session.refused("live.column.update", params) == "stale_target",
          "An edit queued before the person's column move was not stale");
  TXshColumn* moved   = sheet()->getColumn(1);
  const QString again = columnHandle(session, 1);
  session.write("live.column.update",
                {{"column_id", again}, {"opacity", 0.25}});
  require(
      moved->getOpacity() == 64 && sheet()->getColumn(0)->getOpacity() == 255,
      "A fresh edit after the move did not reach the moved column");
  TUndoManager::manager()->undo();
  sheet()->moveColumn(1, 0);
}

// agent_undo_owned_only on a column edit.
void agentUndoOwnedOnly() {
  LiveSheetTest::Session session;
  const QString before     = LiveSheetTest::savedDigest();
  const QJsonObject result = session.write(
      "live.column.update",
      {{"column_id", columnHandle(session, 1)}, {"name", "Agent name"}});
  const QString entry = result["history"]["entry_id"].toString();
  const auto step     = [&](bool redo) {
    return Live::historyStep(
        session.state(),
        {{"instance_id", session.params({}).value("instance_id")},
         {"scene_epoch", session.epoch()},
         {"operation_id", LiveSheetTest::operation(800 + int(redo))},
         {"entry_id", entry},
         {"history_token",
          Live::historyStatus(session.state()).value("token")}},
        redo);
  };
  step(false);
  require(LiveSheetTest::savedDigest() == before,
          "Agent undo of a live column edit was not exact");
  step(true);
  TStageObjectCmd::rename(TStageObjectId::PegbarId(0), "Person peg",
                          TApp::instance()->getCurrentXsheet());
  QString refusal;
  try {
    step(false);
  } catch (const Error& error) {
    refusal = error.code;
  }
  require(refusal == "history_not_owned",
          "Agent undo over the person's step was not history_not_owned");
  TUndoManager::manager()->undo();
  TUndoManager::manager()->undo();
  require(LiveSheetTest::savedDigest() == before,
          "The person's undo did not restore the fixture");
}

// A locked column refuses content changes; a no-change update adds nothing.
void lockedAndUnchanged() {
  LiveSheetTest::Session session;
  const QString first = columnHandle(session, 0);
  sheet()->getColumn(0)->lock(true);
  require(session.refused("live.column.update",
                          session.params({{"column_id", first},
                                          {"opacity", 0.5}})) == "locked",
          "A locked column's opacity was changed");
  sheet()->getColumn(0)->lock(false);
  const LiveSheetTest::History at = LiveSheetTest::history();
  const QJsonObject same          = session.write(
      "live.column.update", {{"column_id", first}, {"opacity", 1.0}});
  require(!same.value("changed").toBool() && LiveSheetTest::history() == at,
          "A no-change column update added a history entry");
}

}  // namespace

void runNativeLiveColumnsTests() {
  for (const char* tool : {"column.create", "column.move", "column.update"})
    require(Live::isDomainTool(QString("live.") + tool),
            "A live column tool is missing from the catalog");
  for (int index = 0; index < 3; ++index) threeWays(index);
  moveMakesQueuedEditStale();
  agentUndoOwnedOnly();
  lockedAndUnchanged();
}

LivePhases liveColumnsPhases() { return {}; }
