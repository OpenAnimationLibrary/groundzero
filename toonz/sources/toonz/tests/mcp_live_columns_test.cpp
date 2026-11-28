#include "tests/mcp_live_sheet_test.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <functional>
#include <iostream>
#include <memory>
#include <random>
#include <set>
#include <stdexcept>
#include <vector>

#include "automation_columns.h"
#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_domains.h"
#include "automation_live_history.h"
#include "automation_live_sheet.h"
#include "columncommand.h"
#include "nativeuiintegrationtest.h"
#include "tapp.h"
#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tfx.h"
#include "tfxattributes.h"
#include "tests/mcp_live_sheet_fixture.h"
#include "toonz/fxdag.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/tobjecthandle.h"
#include "toonz/tfxhandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectcmd.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "tundo.h"
#include "tvectorimage.h"

// Slice S3 of the W4 live sheet contract: probes P-LS3 and P-LS6 and the
// proofs of R-O7 for the five live column tools on the sheet fixture (column
// 0 = 1,1,2,_,_,3,3,3; column 1 = drawing 1 on rows 0 to 5). The retry,
// modal and shutdown cells are the SDK journey's
// (tools/mcp/fixtures/live-columns.mjs). The probes' results are written to
// mcp-live/columns-probes.json.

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

// ------------------------------------------------- delete and duplicate

QJsonObject probes;

void freshFixture() {
  QString error;
  require(resetNativeUiIntegrationScene(&error), error.toUtf8().constData());
  LiveSheetTest::buildSheetScene();
}

TStageObjectTree* tree() { return sheet()->getStageObjectTree(); }

TStageObject* peg() {
  return tree()->getStageObject(TStageObjectId::PegbarId(0), false);
}

TStageObject* columnObject(int index) {
  return tree()->getStageObject(TStageObjectId::ColumnId(index), false);
}

TFx* columnFx(int index) { return sheet()->getColumn(index)->getFx(); }

FxDag* dag() { return sheet()->getFxDag(); }

// A Blur fed only by column `index` that takes its place at the output, as
// inserting an effect after a column does.
TFx* blurAfter(int index) {
  TFx* blur = TFx::create("STD_blurFx");
  require(blur, "The Blur effect cannot be created");
  dag()->assignUniqueId(blur);
  dag()->getInternalFxs()->addFx(blur);
  blur->getInputPort(0)->setFx(columnFx(index));
  dag()->removeFromXsheet(columnFx(index));
  dag()->addToXsheet(blur);
  return blur;
}

// Column 1 grouped twice with the inner group open, its node closed and
// moved, hidden on the camera stand, its FX grouped, feeding a Blur, and the
// pegbar its child: what SCN-06 #5 asks a delete's undo to restore.
TFx* richColumn() {
  TStageObject* object = columnObject(1);
  object->setGroupId(7);
  object->setGroupName(L"Group 7");
  object->setGroupId(8);
  object->setGroupName(L"Group 8");
  object->editGroup();
  object->setIsOpened(false);
  object->setDagNodePos(TPointD(80, -20));
  sheet()->getColumn(1)->setCamstandVisible(false);
  columnFx(1)->getAttributes()->setGroupId(4);
  columnFx(1)->getAttributes()->setGroupName(L"FX group 4");
  TFx* blur = blurAfter(1);
  peg()->setParent(TStageObjectId::ColumnId(1));
  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  TUndoManager::manager()->reset();
  return blur;
}

void expressionOnCamera() {
  TDoubleKeyframe key(0, 0);
  key.m_type           = TDoubleKeyframe::Expression;
  key.m_expressionText = "col2.x";
  tree()
      ->getStageObject(TStageObjectId::CameraId(1), false)
      ->getParam(TStageObject::T_X)
      ->setKeyframe(key);
}

struct NodeState final {
  QStack<int> groups;
  int editing;
  bool opened, locked, camstand;
  TPointD position;
  QStack<int> fxGroups;
  QStack<std::wstring> groupNames;
  bool operator==(const NodeState& other) const {
    return groups == other.groups && editing == other.editing &&
           opened == other.opened && locked == other.locked &&
           camstand == other.camstand && position == other.position &&
           fxGroups == other.fxGroups && groupNames == other.groupNames;
  }
};

NodeState nodeState(int index) {
  TStageObject* object = columnObject(index);
  return {object->getGroupIdStack(),
          object->getEditingGroupId(),
          object->isOpened(),
          object->isLocked(),
          sheet()->getColumn(index)->isCamstandVisible(),
          object->getDagNodePos(),
          columnFx(index)->getAttributes()->getGroupIdStack(),
          object->getGroupNameStack()};
}

// P-LS3, first half: what the editor's own column delete restores on undo
// (DeleteColumnsUndo, columncommand.cpp:574), with the lock and an
// expression that names the column added (the live tool refuses both).
void probeDeleteUndo() {
  freshFixture();
  TFx* blur = richColumn();
  columnObject(1)->lock(true);
  expressionOnCamera();
  TUndoManager::manager()->reset();
  const NodeState state = nodeState(1);
  const QString before  = LiveSheetTest::savedDigest();
  std::set<int> indices{1};
  ColumnCmd::deleteColumns(indices, false, false);
  const bool blurRemoved = !dag()->getInternalFxs()->containsFx(blur);
  TUndoManager::manager()->undo();
  const NodeState after = nodeState(1);
  TDoubleParam* x = tree()
                        ->getStageObject(TStageObjectId::CameraId(1), false)
                        ->getParam(TStageObject::T_X);
  probes["P-LS3_delete_undo"] = QJsonObject{
      {"blur_removed_by_delete", blurRemoved},
      {"saved_scene_restored", LiveSheetTest::savedDigest() == before},
      {"groups_restored", after.groups == state.groups},
      {"open_group_restored", after.editing == state.editing},
      {"node_open_state_restored", after.opened == state.opened},
      {"node_position_restored", after.position == state.position},
      {"lock_restored", after.locked == state.locked},
      {"camstand_visibility_restored", after.camstand == state.camstand},
      {"fx_groups_restored", after.fxGroups == state.fxGroups},
      {"blur_restored_and_linked",
       dag()->getInternalFxs()->containsFx(blur) &&
           blur->getInputPort(0)->getFx() == columnFx(1)},
      {"terminal_links_restored",
       dag()->getTerminalFxs()->containsFx(blur) &&
           !dag()->getTerminalFxs()->containsFx(columnFx(1))},
      {"child_restored", peg()->getParent() == TStageObjectId::ColumnId(1)},
      {"expression_restored",
       x->getKeyframeCount() == 1 &&
           x->getKeyframe(0).m_expressionText == "col2.x"}};
  LiveSheetTest::keepScene("columns-probe-delete-undone");
  // M17: the undo restores the groups, open group, node, position and lock.
  require(after == state && LiveSheetTest::savedDigest() == before,
          "The editor's column delete undo did not restore the column's "
          "groups, open group, node, position and lock");
}

// P-LS3, second half: the editor's FX sweep (canRemoveFx through
// ColumnCmd::deleteColumns) against the detached exclusive branch on 200
// generated graphs of Blur (one port) and Over (two ports) effects.
void probeSweep() {
  freshFixture();
  std::mt19937 random(20261119);
  TFxSet* internal = dag()->getInternalFxs();
  int equal        = 0;
  QJsonArray differing;
  for (int graph = 0; graph < 200; ++graph) {
    std::vector<TFx*> sources{columnFx(0), columnFx(1)};
    std::vector<TFxP> made;
    const int count = 1 + int(random() % 6);
    for (int node = 0; node < count; ++node) {
      TFx* fx = TFx::create(random() % 2 ? "overFx" : "STD_blurFx");
      dag()->assignUniqueId(fx);
      internal->addFx(fx);
      for (int port = 0; port < fx->getInputPortCount(); ++port)
        if (random() % 4 != 0)
          fx->getInputPort(port)->setFx(sources[random() % sources.size()]);
      sources.push_back(fx);
      made.push_back(fx);
    }
    const std::vector<TFx*> branch =
        GroundzeroAutomation::automationExclusiveBranch(*sheet(), columnFx(0));
    const std::set<TFx*> expected(branch.begin(), branch.end());
    std::set<int> indices{0};
    ColumnCmd::deleteColumns(indices, false, false);
    std::set<TFx*> swept;
    for (const TFxP& fx : made)
      if (!internal->containsFx(fx.getPointer())) swept.insert(fx.getPointer());
    if (swept == expected)
      ++equal;
    else if (differing.size() < 8)
      differing.append(graph);
    TUndoManager::manager()->undo();
    for (const TFxP& fx : made) {
      while (fx->getOutputConnectionCount() > 0)
        fx->getOutputConnection(0)->setFx(nullptr);
      fx->disconnectAll();
      dag()->removeFromXsheet(fx.getPointer());
      internal->removeFx(fx.getPointer());
    }
    TUndoManager::manager()->reset();
  }
  probes["P-LS3_sweep"] =
      QJsonObject{{"graphs", 200}, {"equal", equal}, {"differing", differing}};
  require(equal == 200,
          "The editor's FX sweep differs from the detached exclusive branch");
}

// Groups an object twice with the inner group open, closes its node, moves
// it and locks it.
void giveNodeState(TStageObject* object, int groupId, const TPointD& position) {
  object->setGroupId(groupId);
  object->setGroupName(L"Outer " + std::to_wstring(groupId));
  object->setGroupId(groupId + 1);
  object->setGroupName(L"Inner " + std::to_wstring(groupId));
  object->editGroup();
  object->setIsOpened(false);
  object->setDagNodePos(position);
  object->lock(true);
}

bool sameSchematicState(const TStageObject::SchematicState& a,
                        const TStageObject::SchematicState& b) {
  return a.m_groupIds == b.m_groupIds && a.m_groupNames == b.m_groupNames &&
         a.m_groupSelector == b.m_groupSelector &&
         a.m_isOpened == b.m_isOpened && a.m_dagNodePos == b.m_dagNodePos &&
         a.m_locked == b.m_locked;
}

void deleteInSchematic(const TStageObjectId& id) {
  TApp* app = TApp::instance();
  TStageObjectCmd::deleteSelection({id}, {}, {}, app->getCurrentXsheet(),
                                   app->getCurrentObject(),
                                   app->getCurrentFx(), true);
}

// E26: the schematic's delete of a pegbar or a column recreates the object
// from its params on undo, which carry none of its groups, open group, node
// state and position, or lock.
void schematicDeleteUndoRestoresNodeState() {
  for (const TStageObjectId& id :
       {TStageObjectId::PegbarId(0), TStageObjectId::ColumnId(1)}) {
    freshFixture();
    TStageObject* object = tree()->getStageObject(id, false);
    giveNodeState(object, 20, TPointD(-40, 15));
    TUndoManager::manager()->reset();
    const TStageObject::SchematicState before = object->getSchematicState();
    const int columns                          = sheet()->getColumnCount();

    deleteInSchematic(id);
    require(id.isColumn() ? sheet()->getColumnCount() == columns - 1
                          : !tree()->getStageObject(id, false),
            "The schematic delete did not remove the object");
    TUndoManager::manager()->undo();

    TStageObject* restored = tree()->getStageObject(id, false);
    require(restored &&
                sameSchematicState(restored->getSchematicState(), before),
            id.isColumn()
                ? "The schematic delete's undo did not restore a column's "
                  "groups, open group, node, position and lock"
                : "The schematic delete's undo did not restore a pegbar's "
                  "groups, open group, node, position and lock");
  }
}

// M18: the schematic's delete of a column removes the effects fed by it and
// keeps the effects that have no connected input.
void schematicColumnDeleteKeepsUnrelatedEffects() {
  freshFixture();
  const TFxP dependent = blurAfter(1);
  TFxP unrelated       = TFx::create("STD_blurFx");
  require(unrelated.getPointer() != nullptr,
          "The Blur effect cannot be created");
  dag()->assignUniqueId(unrelated.getPointer());
  dag()->getInternalFxs()->addFx(unrelated.getPointer());
  TUndoManager::manager()->reset();

  deleteInSchematic(TStageObjectId::ColumnId(1));
  require(!dag()->getInternalFxs()->containsFx(dependent.getPointer()),
          "The effect fed by the deleted column was kept");
  require(dag()->getInternalFxs()->containsFx(unrelated.getPointer()),
          "An effect with no connected input was removed with the column");
  TUndoManager::manager()->undo();
  require(dag()->getInternalFxs()->containsFx(dependent.getPointer()) &&
              dag()->getInternalFxs()->containsFx(unrelated.getPointer()),
          "The undo did not bring back both effects");
}

QJsonObject duplicateInput(const QJsonValue& column, const QString& policy) {
  return {{"column_id", column},
          {"name", "Dup source"},
          {"position", 2},
          {"parent_policy", "same_parent"},
          {"fx_policy", policy}};
}

// P-LS6: ColumnCmd::copyColumn (the editor's copy and paste of one column)
// against the live duplicate, without and with the exclusive branch.
// Returns whether the column-only copies save the same scene.
bool probeDuplicate() {
  QJsonObject result;
  for (const QString policy : {"column_only", "exclusive_branch"}) {
    freshFixture();
    columnObject(1)->setName("Dup source");
    if (policy == "exclusive_branch") blurAfter(1);
    TUndoManager::manager()->reset();
    LiveSheetTest::Session session;
    session.write("live.column.duplicate",
                  duplicateInput(columnHandle(session, 1), policy));
    const QString live = LiveSheetTest::savedDigest();
    LiveSheetTest::keepScene("columns-probe-duplicate-live-" + policy);
    TUndoManager::manager()->undo();
    ColumnCmd::copyColumn(2, 1);
    const QString editor = LiveSheetTest::savedDigest();
    LiveSheetTest::keepScene("columns-probe-duplicate-editor-" + policy);
    TUndoManager::manager()->undo();
    result[policy] = live == editor;
  }
  probes["P-LS6"] = result;
  return result.value("column_only").toBool();
}

// same_edit_three_ways and one_entry for delete: column 1 feeding a Blur,
// deleted with the branch; the editor's route is the column header's Delete.
void deleteThreeWays() {
  freshFixture();
  blurAfter(1);
  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  TUndoManager::manager()->reset();
  LiveSheetTest::Session session;
  const QJsonObject policies{{"fx_policy", "delete_exclusive"},
                             {"children_policy", "reattach_to_parent"}};
  QJsonObject live = policies, detached = policies;
  live["column_id"]     = columnHandle(session, 1);
  detached["column_id"] = column(1);
  LiveSheetTest::oneEntryThreeWays(
      session, {"column.delete", live, detached, []() {
                  std::set<int> indices{1};
                  ColumnCmd::deleteColumns(indices, false, false);
                }});
}

// The by-hand route of D-LS-9 when P-LS6 finds copyColumn different: the
// editor's own setters in the detached tool's order.
void duplicateBySetters() {
  TStageObject* source = columnObject(1);
  sheet()->insertColumn(2, sheet()->getColumn(1)->clone());
  std::unique_ptr<TStageObjectParams> params(source->getParams());
  TStageObject* copy = columnObject(2);
  copy->assignParams(params.get());
  copy->setName("Dup source");
  copy->setParent(source->getParent());
  copy->setParentHandle(source->getParentHandle());
}

void duplicateThreeWays(bool copyColumnEqual) {
  freshFixture();
  columnObject(1)->setName("Dup source");
  TUndoManager::manager()->reset();
  LiveSheetTest::Session session;
  LiveSheetTest::ThreeWayCase edit{
      "column.duplicate",
      duplicateInput(columnHandle(session, 1), "column_only"),
      duplicateInput(column(1), "column_only"),
      []() { ColumnCmd::copyColumn(2, 1); }};
  if (!copyColumnEqual) {
    edit.editor  = duplicateBySetters;
    edit.restore = []() { sheet()->removeColumn(2); };
  }
  LiveSheetTest::oneEntryThreeWays(session, edit);
}

// SCN-06 #5: undo of a live delete restores the column with its groups,
// open group, node state and position, camera-stand visibility, FX groups,
// its FX links and terminal state, and its child; redo deletes it again.
void deleteUndoRestoresLinksGroupsVisibility() {
  freshFixture();
  TFx* blur             = richColumn();
  const NodeState state = nodeState(1);
  const QString before  = LiveSheetTest::savedDigest();
  LiveSheetTest::Session session;
  const QJsonObject result = session.write(
      "live.column.delete", {{"column_id", columnHandle(session, 1)},
                             {"fx_policy", "delete_exclusive"},
                             {"children_policy", "reattach_to_parent"}});
  require(result["history"]["entries_added"].toInt() == 1 &&
              sheet()->getColumnCount() == 1 &&
              !dag()->getInternalFxs()->containsFx(blur) &&
              result["fx_removed"].toArray().size() == 1 &&
              result["children_reattached"].toArray().size() == 1 &&
              peg()->getParent() == TStageObjectId::TableId,
          "The live delete did not remove the column, its branch and keep "
          "its child as one entry");
  const QString after = LiveSheetTest::savedDigest();
  TUndoManager::manager()->undo();
  require(nodeState(1) == state,
          "Undo of a live delete lost the column's groups, node or visibility");
  require(LiveSheetTest::savedDigest() == before,
          "Undo of a live delete did not restore the exact saved scene");
  TUndoManager::manager()->redo();
  require(LiveSheetTest::savedDigest() == after,
          "Redo of a live delete did not delete the column again");
  TUndoManager::manager()->undo();
}

QString refusalReason(LiveSheetTest::Session& session,
                      const QJsonObject& fields) {
  try {
    Live::runDomainTool(session.state(), "live.column.delete",
                        session.params(fields));
  } catch (const Error& error) {
    return error.code + ":" + error.details.value("reason").toString();
  }
  return "admitted";
}

// The detached preflight, live: a column feeding an effect needs fx_policy,
// one with a child needs children_policy, a locked one refuses, and a scene
// with an expression (here naming the column) is outside the profile, so
// the editor's reference dialog is never reached. Nothing changes.
void deleteRefusals() {
  freshFixture();
  richColumn();
  LiveSheetTest::Session session;
  const QString target = columnHandle(session, 1);
  const QString fx     = refusalReason(session, {{"column_id", target}});
  const QString refuse =
      refusalReason(session, {{"column_id", target}, {"fx_policy", "refuse"}});
  const QString children = refusalReason(
      session, {{"column_id", target}, {"fx_policy", "disconnect"}});
  columnObject(1)->lock(true);
  const QString locked =
      refusalReason(session, {{"column_id", target},
                              {"fx_policy", "disconnect"},
                              {"children_policy", "reattach_to_parent"}});
  columnObject(1)->lock(false);
  expressionOnCamera();
  const QString expression =
      refusalReason(session, {{"column_id", target},
                              {"fx_policy", "disconnect"},
                              {"children_policy", "reattach_to_parent"}});
  probes["delete_refusals"] = QJsonObject{{"no_fx_policy", fx},
                                          {"fx_policy_refuse", refuse},
                                          {"no_children", children},
                                          {"locked", locked},
                                          {"expression", expression}};
  require(fx == "has_dependents:fx_consumers" &&
              refuse == "has_dependents:fx_consumers" &&
              children == "has_dependents:children" &&
              locked.startsWith("locked") &&
              expression.startsWith("unsupported_target"),
          "A live delete was not refused as the detached preflight refuses");
  require(LiveSheetTest::history().count == 0,
          "A refused live delete added a history entry");
}

// disconnect: the Blur stays with an empty port; agent undo of the delete is
// exact and refused once the person's step is on top.
void deleteDisconnectAndAgentUndo() {
  freshFixture();
  TFx* blur            = blurAfter(1);
  const QString before = LiveSheetTest::savedDigest();
  LiveSheetTest::Session session;
  const QJsonObject result = session.write(
      "live.column.delete",
      {{"column_id", columnHandle(session, 1)}, {"fx_policy", "disconnect"}});
  require(dag()->getInternalFxs()->containsFx(blur) &&
              !blur->getInputPort(0)->getFx() &&
              result["fx_disconnected"].toArray().size() == 1,
          "A disconnecting live delete did not leave the Blur unfed");
  const QString entry = result["history"]["entry_id"].toString();
  const auto step     = [&](bool redo) {
    return Live::historyStep(
        session.state(),
        {{"instance_id", session.params({}).value("instance_id")},
         {"scene_epoch", session.epoch()},
         {"operation_id", LiveSheetTest::operation(820 + int(redo))},
         {"entry_id", entry},
         {"history_token",
          Live::historyStatus(session.state()).value("token")}},
        redo);
  };
  step(false);
  require(LiveSheetTest::savedDigest() == before,
          "Agent undo of a live column delete was not exact");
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

// exclusive_branch: the Blur is copied onto the copy, the copy's FX is not
// terminal as the source's is not, and undo and redo are exact.
void duplicateBranch() {
  freshFixture();
  TFx* blur            = blurAfter(1);
  const QString before = LiveSheetTest::savedDigest();
  LiveSheetTest::Session session;
  const QJsonObject result = session.write(
      "live.column.duplicate",
      duplicateInput(columnHandle(session, 1), "exclusive_branch"));
  const QJsonArray map = result["fx_map"].toArray();
  TFx* clone           = nullptr;
  for (int index = 0; index < dag()->getInternalFxs()->getFxCount(); ++index)
    if (dag()->getInternalFxs()->getFx(index) != blur)
      clone = dag()->getInternalFxs()->getFx(index);
  require(map.size() == 1 && clone &&
              clone->getInputPort(0)->getFx() == columnFx(2) &&
              dag()->getTerminalFxs()->containsFx(clone) &&
              !dag()->getTerminalFxs()->containsFx(columnFx(2)) &&
              result["shared_levels"].toArray().size() == 1,
          "The live duplicate did not copy the exclusive branch");
  const QString after = LiveSheetTest::savedDigest();
  TUndoManager::manager()->undo();
  require(LiveSheetTest::savedDigest() == before,
          "Undo of a live duplicate with its branch was not exact");
  TUndoManager::manager()->redo();
  require(LiveSheetTest::savedDigest() == after &&
              clone->getInputPort(0)->getFx() == columnFx(2),
          "Redo of a live duplicate with its branch was not exact");
  TUndoManager::manager()->undo();
}

// ------------------------------------------------ the person's context

// The final behaviour of the core's context helpers (withEditorContext,
// followContext; core 853ccae19): the person's current column, object,
// frame and FX follow a live column edit and its undo and redo. Set in the
// order the core restores them (column, frame, level, FX, object last).
struct Context final {
  int column, frame;
  TFx* fx;
  TStageObjectId object;
};

Context context() {
  TApp* app = TApp::instance();
  return {app->getCurrentColumn()->getColumnIndex(),
          app->getCurrentFrame()->getFrame(), app->getCurrentFx()->getFx(),
          app->getCurrentObject()->getObjectId()};
}

void setContext(int column, int frame, TFx* fx, TStageObjectId object) {
  TApp* app = TApp::instance();
  app->getCurrentColumn()->setColumnIndex(column);
  app->getCurrentFrame()->setFrame(frame);
  app->getCurrentFx()->setFx(fx);
  app->getCurrentObject()->setObjectId(object);
}

void requireColumn(int column, const char* message) {
  const Context now = context();
  require(
      now.column == column && now.object == TStageObjectId::ColumnId(column),
      message);
}

void contextFollowsColumnEdits() {
  freshFixture();
  setContext(1, 3, columnFx(1), TStageObjectId::ColumnId(1));
  LiveSheetTest::Session session;
  session.write("live.column.create", {{"name", "Before"}, {"position", 0}});
  requireColumn(2, "The current column did not follow a live create");
  TUndoManager::manager()->undo();
  requireColumn(1, "The current column did not follow a create's undo");
  TUndoManager::manager()->redo();
  requireColumn(2, "The current column did not follow a create's redo");
  TUndoManager::manager()->undo();
  session.write("live.column.move",
                {{"column_ids", QJsonArray{columnHandle(session, 1)}},
                 {"before_position", 0}});
  requireColumn(0, "The current column did not follow a live move");
  TUndoManager::manager()->undo();
  requireColumn(1, "The current column did not follow a move's undo");
  session.write("live.column.duplicate",
                {{"column_id", columnHandle(session, 0)},
                 {"name", "Copy"},
                 {"position", 0},
                 {"parent_policy", "table"},
                 {"fx_policy", "column_only"}});
  requireColumn(2, "The current column did not follow a live duplicate");
  TUndoManager::manager()->undo();
  const QJsonObject removed = session.write(
      "live.column.delete", {{"column_id", columnHandle(session, 0)}});
  const Context now = context();
  require(now.column == 0 && now.object == TStageObjectId::ColumnId(0) &&
              now.fx == columnFx(0) && now.frame == 3 &&
              !removed.contains("context_reset"),
          "The person's column, FX or frame did not follow a live delete");
  TUndoManager::manager()->undo();
  requireColumn(1, "The current column did not follow a delete's undo");
  TUndoManager::manager()->redo();
  requireColumn(0, "The current column did not follow a delete's redo");
  TUndoManager::manager()->undo();
  const QJsonObject current = session.write(
      "live.column.delete", {{"column_id", columnHandle(session, 1)}});
  require(current["context_reset"].toObject().contains("column_id"),
          "Deleting the current column did not report context_reset");
  TUndoManager::manager()->undo();
}

// QLT-05 #4: a step after the native change of a live delete of a column
// with its effect branch fails: one owned entry, one Undo restores the sheet.
void faultedDeleteIsOneUndoableEntry() {
  freshFixture();
  blurAfter(1);
  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  TUndoManager::manager()->reset();
  LiveSheetTest::Session session;
  LiveSheetTest::faultedEditIsOneUndoableEntry(
      session, "columns", "column.delete",
      {{"column_id", columnHandle(session, 1)},
       {"fx_policy", "delete_exclusive"},
       {"children_policy", "reattach_to_parent"}});
}

// W7CL-55: a step after the native change of a live column update fails
// before its entry exists: the column is restored and no entry is added.
void faultedUpdateIsRestored() {
  freshFixture();
  LiveSheetTest::Session session;
  const LiveSheetTest::ThreeWayCase edit = cases(session).at(2);
  require(edit.tool == "column.update",
          "The restored column case is not the update");
  LiveSheetTest::faultedEditIsRestored(session, "columns", edit.tool,
                                       edit.live);
}

// W8-13: a step after the native change of a live column create, move or
// duplicate fails before its entry exists: the sheet is restored by the
// edit's own inverse and no entry is added.
void faultedCreateMoveDuplicateAreRestored() {
  for (int index = 0; index < 2; ++index) {
    freshFixture();
    LiveSheetTest::Session session;
    const auto edit = [&]() { return cases(session).at(index); };
    require(edit().tool == (index == 0 ? "column.create" : "column.move"),
            "The restored column case is not the create or the move");
    LiveSheetTest::faultedEditIsRestored(session, "columns", edit().tool,
                                         [&]() { return edit().live; });
  }
  freshFixture();
  columnObject(1)->setName("Dup source");
  TUndoManager::manager()->reset();
  LiveSheetTest::Session session;
  LiveSheetTest::faultedEditIsRestored(
      session, "columns", "column.duplicate", [&]() {
        return duplicateInput(columnHandle(session, 1), "column_only");
      });
}

void writeProbes() {
  QSaveFile file(QDir::current().filePath("mcp-live/columns-probes.json"));
  const QByteArray bytes =
      QJsonDocument(probes).toJson(QJsonDocument::Indented);
  require(file.open(QIODevice::WriteOnly) &&
              file.write(bytes) == bytes.size() && file.commit(),
          "Cannot write the column probe evidence");
}

}  // namespace

void runNativeLiveColumnsTests() {
  for (const char* tool : {"column.create", "column.move", "column.update",
                           "column.delete", "column.duplicate"})
    require(Live::isDomainTool(QString("live.") + tool),
            "A live column tool is missing from the catalog");
  probes = {};
  for (int index = 0; index < 3; ++index) threeWays(index);
  moveMakesQueuedEditStale();
  agentUndoOwnedOnly();
  lockedAndUnchanged();
  // Each probe and test below builds its own fixture; the probes' evidence
  // is written before the first test that can fail on what they found.
  probeDeleteUndo();
  const bool copyColumnEqual = probeDuplicate();
  writeProbes();
  probeSweep();
  writeProbes();
  schematicDeleteUndoRestoresNodeState();
  schematicColumnDeleteKeepsUnrelatedEffects();
  deleteThreeWays();
  duplicateThreeWays(copyColumnEqual);
  deleteUndoRestoresLinksGroupsVisibility();
  deleteRefusals();
  writeProbes();
  deleteDisconnectAndAgentUndo();
  duplicateBranch();
  contextFollowsColumnEdits();
  faultedDeleteIsOneUndoableEntry();
  faultedUpdateIsRestored();
  faultedCreateMoveDuplicateAreRestored();
}

// ---------------------------------------------------- SDK journey phases

namespace {

// The column the SDK journey edits (tools/mcp/fixtures/live-columns.mjs).
int journeyColumn() {
  for (int index = 0; index < sheet()->getColumnCount(); ++index) {
    TStageObject* object = columnObject(index);
    if (object && object->getName() == "Columns journey") return index;
  }
  throw std::runtime_error("The columns journey column is missing");
}

void journeyFixture() {
  auto* level = LiveSheetTest::scene()
                    ->createNewLevel(PLI_XSHLEVEL, L"ColumnsJourney")
                    ->getSimpleLevel();
  level->setFrame(TFrameId(1), new TVectorImage());
  const int column = sheet()->getFirstFreeColumnIndex();
  for (int row = 0; row < 3; ++row)
    sheet()->setCell(row, column, TXshCell(level, TFrameId(1)));
  tree()
      ->getStageObject(TStageObjectId::ColumnId(column), true)
      ->setName("Columns journey");
  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
}

// The person moves the journey column to the front.
void journeyPersonMove() {
  sheet()->moveColumn(journeyColumn(), 0);
  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
}

}  // namespace

LivePhases liveColumnsPhases() {
  return {{"columns-fixture", journeyFixture},
          {"columns-person-move", journeyPersonMove}};
}
