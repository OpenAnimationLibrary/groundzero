#include "tests/mcp_live_sheet_test.h"

#include <QJsonArray>
#include <QJsonObject>
#include <functional>
#include <iostream>
#include <stdexcept>

#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_domains.h"
#include "automation_live_history.h"
#include "automation_live_sheet.h"
#include "cellselection.h"
#include "menubarcommandids.h"
#include "nativeuiintegrationtest.h"
#include "toonzqt/menubarcommand.h"
#include "xshcellviewer.h"
#include "xsheetviewer.h"

#include <QAction>
#include <QApplication>
#include "tapp.h"
#include "tests/mcp_live_sheet_fixture.h"
#include "toonz/preferences.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectcmd.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "tundo.h"
#include "tvectorimage.h"

// Slice S2 of the W4 live sheet contract: the proofs of R-O7 for the five
// live cell tools on the sheet fixture (column 0 = 1,1,2,_,_,3,3,3; column
// 1 = drawing 1 on rows 0 to 5). The retry, modal and shutdown cells are the
// SDK journey's (tools/mcp/fixtures/live-cells.mjs).

namespace {

using GroundzeroAutomation::Error;
using LiveSheetTest::require;
namespace Live = GroundzeroAutomation::Live;

TXshSimpleLevel* art() {
  return LiveSheetTest::rootSheet()->getCell(0, 0).getSimpleLevel();
}

// The fixture level's name: the editor numbers it when an earlier fixture's
// file already holds "SheetArt".
QString artName() { return QString::fromStdWString(art()->getName()); }

// Live handles of the current epoch, by column index and level name.
struct Handles final {
  QString column0, column1, level;
};

Handles handles(LiveSheetTest::Session& session) {
  const QJsonObject snapshot = session.inspect();
  Handles result;
  for (const QJsonValue& column : snapshot.value("columns").toArray()) {
    if (column["index"].toInt() == 0)
      result.column0 = column["column_id"].toString();
    if (column["index"].toInt() == 1)
      result.column1 = column["column_id"].toString();
  }
  for (const QJsonValue& level : snapshot.value("levels").toArray())
    if (level["name"].toString() == artName())
      result.level = level["level_id"].toString();
  require(!result.column0.isEmpty() && !result.level.isEmpty(),
          "The sheet fixture handles are missing");
  return result;
}

QJsonObject drawing(int number) { return {{"number", number}, {"suffix", ""}}; }

// One case: the live input with live handles and the detached input with
// oracle references.
struct Case final {
  QString tool;
  QJsonObject live;
  QJsonObject detached;
  std::function<void()> editor;
};

void editorSelection(int r0, int c0, int r1, int c1,
                     const std::function<void(TCellSelection&)>& command) {
  TCellSelection selection;
  selection.selectCells(r0, c0, r1, c1);
  command(selection);
}

std::vector<Case> cases(const Handles& live) {
  const QJsonObject liveLevel{{"$level", artName()}};
  const auto column = [](int index) { return QJsonObject{{"$column", index}}; };
  const auto setInput = [](const QJsonValue& columnId,
                           const QJsonValue& level) {
    return QJsonObject{
        {"overwrite", false},
        {"columns",
         QJsonArray{QJsonObject{
             {"column_id", columnId},
             {"start_frame", 6},
             {"runs", QJsonArray{QJsonObject{{"level_id", level},
                                             {"drawing_id", drawing(2)},
                                             {"length", 2}}}}}}}};
  };
  const auto interval = [](const QJsonValue& a, const QJsonValue& b, int start,
                           int length) {
    return QJsonObject{{"column_ids", QJsonArray{a, b}},
                       {"start_frame", start},
                       {"length", length}};
  };
  QJsonObject replaceLive = interval(live.column0, live.column1, 0, 6);
  QJsonObject replaceRef  = interval(column(0), column(1), 0, 6);
  const auto pairs        = [](const QJsonValue& level) {
    return QJsonObject{
        {"kind", "drawings"},
        {"pairs", QJsonArray{QJsonObject{
                      {"from", QJsonObject{{"level_id", level},
                                           {"drawing_id", drawing(1)}}},
                      {"to", QJsonObject{{"level_id", level},
                                         {"drawing_id", drawing(4)}}}}}}};
  };
  replaceLive["mapping"]  = pairs(live.level);
  replaceRef["mapping"]   = pairs(liveLevel);
  QJsonObject retimeLive  = interval(live.column0, live.column1, 0, 3);
  QJsonObject retimeRef   = interval(column(0), column(1), 0, 3);
  retimeLive["operation"] = retimeRef["operation"] =
      QJsonObject{{"kind", "reverse"}};
  return {{"cells.set", setInput(live.column1, live.level),
           setInput(column(1), liveLevel),
           []() {
             editorSelection(6, 1, 7, 1, [](TCellSelection& selection) {
               TXshCell cell(art(), TFrameId(2));
               selection.renameCells(cell);
             });
           }},
          {"cells.insert", interval(live.column0, live.column1, 1, 2),
           interval(column(0), column(1), 1, 2),
           []() {
             editorSelection(1, 0, 2, 1, [](TCellSelection& selection) {
               selection.insertCells();
             });
           }},
          {"cells.remove", interval(live.column0, live.column1, 1, 2),
           interval(column(0), column(1), 1, 2),
           []() {
             editorSelection(1, 0, 2, 1, [](TCellSelection& selection) {
               selection.deleteCells(true);
             });
           }},
          {"cells.replace", replaceLive, replaceRef,
           []() {
             // Typing the mapped drawing over each changed run.
             TXshCell cell(art(), TFrameId(4));
             editorSelection(0, 0, 1, 0, [&](TCellSelection& selection) {
               selection.renameCells(cell);
             });
             editorSelection(0, 1, 5, 1, [&](TCellSelection& selection) {
               selection.renameCells(cell);
             });
           }},
          {"cells.retime", retimeLive, retimeRef, []() {
             editorSelection(0, 0, 2, 1, [](TCellSelection& selection) {
               selection.reverseCells();
             });
           }}};
}

// one_entry, notifications_once, same_edit_three_ways and the exact undo:
// the live edit is one owned entry; native undo and redo restore the saved
// scene exactly; the editor's command gives the same saved scene; the
// detached tool's comparison runs in ci-scripts/mcp_live_sheet_oracle.py.
// A session and the case `index` with that session's handles (live
// handles belong to one session's scene state).
struct Fixture final {
  LiveSheetTest::Session session;
  Case edit;
  explicit Fixture(int index) : edit(cases(handles(session)).at(index)) {}
};

void oneEntryAndThreeWays(int index) {
  Fixture fixture(index);
  const Case& edit = fixture.edit;
  LiveSheetTest::oneEntryThreeWays(
      fixture.session, {edit.tool, edit.live, edit.detached, edit.editor});
}

// agent_undo_owned_only: the agent undoes its own head step, and is refused
// once the person's step is on top.
void agentUndoOwnedOnly(int index) {
  Fixture fixture(index);
  LiveSheetTest::Session& session = fixture.session;
  const Case& edit                = fixture.edit;
  const QString before            = LiveSheetTest::savedDigest();
  const QJsonObject result = session.write("live." + edit.tool, edit.live);
  const QString entry      = result["history"]["entry_id"].toString();
  const auto step          = [&](bool redo) {
    return Live::historyStep(
        session.state(),
        {{"instance_id", session.params({}).value("instance_id")},
         {"scene_epoch", session.epoch()},
         {"operation_id", LiveSheetTest::operation(900 + int(redo))},
         {"entry_id", entry},
         {"history_token",
          Live::historyStatus(session.state()).value("token")}},
        redo);
  };
  step(false);
  require(LiveSheetTest::savedDigest() == before,
          "Agent undo of a live cell edit was not exact");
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

// stale_rejected and no-change: a person's cell change since the read makes
// the edit stale; an edit that changes nothing adds nothing.
void staleAndUnchanged(int index) {
  Fixture fixture(index);
  LiveSheetTest::Session& session = fixture.session;
  const Case& edit                = fixture.edit;
  const QJsonObject params        = session.params(edit.live);
  LiveSheetTest::rootSheet()->setCell(9, 0, TXshCell(art(), TFrameId(1)));
  require(session.refused("live." + edit.tool, params) == "stale_target",
          "A live cell edit after the person's change was not stale");
  LiveSheetTest::rootSheet()->clearCells(9, 0, 1);
}

void unchangedEditAddsNothing() {
  LiveSheetTest::Session session;
  const Handles live              = handles(session);
  const LiveSheetTest::History at = LiveSheetTest::history();
  const QJsonObject same{
      {"overwrite", true},
      {"columns",
       QJsonArray{QJsonObject{
           {"column_id", live.column1},
           {"start_frame", 0},
           {"runs", QJsonArray{QJsonObject{{"level_id", live.level},
                                           {"drawing_id", drawing(1)},
                                           {"length", 6}}}}}}}};
  const QJsonObject result = session.write("live.cells.set", same);
  require(!result.value("changed").toBool() &&
              !result.value("undo_entry_added").toBool() &&
              LiveSheetTest::history() == at,
          "A live cell edit that changes nothing added a history entry");
}

// busy: an open cell rename field refuses the tool before any change.
// preference_independent: the editor's link-name and delete preferences do
// not change the live result.
void busyAndPreferences(int index) {
  const QString before = LiveSheetTest::savedDigest();
  {
    Fixture fixture(index);
    QAction* open =
        CommandManager::instance()->getAction(MI_OpenXshView, false);
    require(open, "The Xsheet window command is missing");
    open->trigger();
    XsheetViewer* viewer = nullptr;
    for (QWidget* widget : QApplication::allWidgets())
      if (auto* found = qobject_cast<XsheetViewer*>(widget))
        if (found->isVisible()) viewer = found;
    require(viewer, "No visible Xsheet viewer");
    auto* field = viewer->findChild<XsheetGUI::RenameCellField*>();
    require(field, "The viewer has no cell rename field");
    field->showInRowCol(0, 0);
    const QJsonObject params = fixture.session.params(fixture.edit.live);
    QString refusal;
    try {
      Live::runDomainTool(fixture.session.state(), "live." + fixture.edit.tool,
                          params);
    } catch (const Error& error) {
      refusal = error.code;
    }
    field->hide();
    require(refusal == "gui_busy" && LiveSheetTest::savedDigest() == before,
            "A live cell edit with the cell editor open was not gui_busy");
  }
  Preferences* preferences = Preferences::instance();
  const bool link          = preferences->isLinkColumnNameWithLevelEnabled();
  preferences->setValue(linkColumnNameWithLevel, !link);
  {
    Fixture fixture(index);
    fixture.session.write("live." + fixture.edit.tool, fixture.edit.live);
  }
  const QString flipped = LiveSheetTest::savedDigest();
  TUndoManager::manager()->undo();
  preferences->setValue(linkColumnNameWithLevel, link);
  {
    Fixture fixture(index);
    fixture.session.write("live." + fixture.edit.tool, fixture.edit.live);
  }
  require(LiveSheetTest::savedDigest() == flipped,
          "A live cell edit depended on the link-name preference");
  TUndoManager::manager()->undo();
  require(LiveSheetTest::savedDigest() == before,
          "The preference cases did not undo to the fixture");
}

// scene_switch: an edit read in one scene epoch is refused after the scene
// is replaced; nothing changes in the new scene.
void sceneSwitch(int index) {
  Fixture fixture(index);
  LiveSheetTest::Session& session = fixture.session;
  const Case& edit                = fixture.edit;
  const QJsonObject params        = session.params(edit.live);
  QString error;
  require(resetNativeUiIntegrationScene(&error), error.toUtf8().constData());
  LiveSheetTest::buildSheetScene();
  require(session.refused("live." + edit.tool, params) == "scene_changed",
          "A live cell edit across a scene switch was not scene_changed");
}

// The final behaviour of the core's context helpers (core 853ccae19): the
// person's frame follows the rows cells.insert and cells.remove shift
// (rowsAt, rowsDelta), and their undo and redo.
void contextFollowsRows() {
  LiveSheetTest::Session session;
  const Handles live = handles(session);
  TApp::instance()->getCurrentColumn()->setColumnIndex(0);
  TApp::instance()->getCurrentFrame()->setFrame(5);
  const auto frame = []() {
    return TApp::instance()->getCurrentFrame()->getFrame();
  };
  const QJsonObject rows{{"column_ids", QJsonArray{live.column0}},
                         {"start_frame", 1}};
  QJsonObject insert = rows, remove = rows;
  insert["length"] = 2;
  remove["length"] = 1;
  session.write("live.cells.insert", insert);
  require(frame() == 7, "The frame did not follow a live row insert");
  TUndoManager::manager()->undo();
  require(frame() == 5, "The frame did not follow an insert's undo");
  TUndoManager::manager()->redo();
  require(frame() == 7, "The frame did not follow an insert's redo");
  TUndoManager::manager()->undo();
  session.write("live.cells.remove", remove);
  require(frame() == 4, "The frame did not follow a live row removal");
  TUndoManager::manager()->undo();
  require(frame() == 5, "The frame did not follow a removal's undo");
}

// QLT-05 #4: a step after the native change of a live row insert fails: one
// owned entry, one Undo restores the sheet.
void faultedInsertIsOneUndoableEntry() {
  Fixture fixture(1);
  require(fixture.edit.tool == "cells.insert",
          "The faulted cell case is not the row insert");
  LiveSheetTest::faultedEditIsOneUndoableEntry(
      fixture.session, "cells", fixture.edit.tool, fixture.edit.live);
}

// W7CL-55: a step after the native change of a live row insert fails before
// its entry exists: the sheet is restored and no entry is added.
void faultedInsertIsRestored() {
  Fixture fixture(1);
  require(fixture.edit.tool == "cells.insert",
          "The restored cell case is not the row insert");
  LiveSheetTest::faultedEditIsRestored(fixture.session, "cells",
                                       fixture.edit.tool, fixture.edit.live);
}

}  // namespace

void runNativeLiveCellsTests() {
  for (const char* tool : {"cells.set", "cells.insert", "cells.remove",
                           "cells.replace", "cells.retime"})
    require(Live::isDomainTool(QString("live.") + tool),
            "A live cell tool is missing from the catalog");
  const int tools = 5;
  for (int index = 0; index < tools; ++index) {
    oneEntryAndThreeWays(index);
    agentUndoOwnedOnly(index);
    staleAndUnchanged(index);
    busyAndPreferences(index);
  }
  unchangedEditAddsNothing();
  contextFollowsRows();
  faultedInsertIsOneUndoableEntry();
  faultedInsertIsRestored();
  sceneSwitch(0);
}

namespace {

// The column the SDK journey edits (tools/mcp/fixtures/live-cells.mjs).
int journeyColumn() {
  TXsheet* sheet = LiveSheetTest::rootSheet();
  for (int index = 0; index < sheet->getColumnCount(); ++index) {
    TStageObject* object = sheet->getStageObjectTree()->getStageObject(
        TStageObjectId::ColumnId(index), false);
    if (object && object->getName() == "Cells journey") return index;
  }
  throw std::runtime_error("The cells journey column is missing");
}

void journeyFixture() {
  TXsheet* sheet = LiveSheetTest::rootSheet();
  auto* level    = LiveSheetTest::scene()
                       ->createNewLevel(PLI_XSHLEVEL, L"CellsJourney")
                       ->getSimpleLevel();
  for (int drawing = 1; drawing <= 3; ++drawing)
    level->setFrame(TFrameId(drawing), new TVectorImage());
  const int column = sheet->getFirstFreeColumnIndex();
  for (int row = 0; row < 4; ++row)
    sheet->setCell(row, column, TXshCell(level, TFrameId(1)));
  sheet->getStageObjectTree()
      ->getStageObject(TStageObjectId::ColumnId(column), true)
      ->setName("Cells journey");
  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
}

void journeyPersonEdit() {
  TXsheet* sheet   = LiveSheetTest::rootSheet();
  const int column = journeyColumn();
  sheet->setCell(9, column, sheet->getCell(0, column));
}

}  // namespace

LivePhases liveCellsPhases() {
  return {{"cells-fixture", journeyFixture},
          {"cells-person-edit", journeyPersonEdit}};
}
