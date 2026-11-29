#pragma once

// Shared test base of the live sheet domain (W4 live sheet contract, S1),
// used by every sheet slice's native tests inside the live GUI fixture.

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <functional>
#include <memory>
#include <vector>

class TFx;
class TXsheet;
class TXshSimpleLevel;
class ToonzScene;

namespace GroundzeroAutomation {
namespace Live {
class SceneState;
}
}  // namespace GroundzeroAutomation

namespace LiveSheetTest {

void require(bool condition, const char* message);
QString operation(int value);
ToonzScene* scene();
TXsheet* rootSheet();

// The sheet fixture in the editor's current scene: level "SheetArt" (PLI,
// drawings 1 to 4, saved to its file), column 0 = 1,1,2,_,_,3,3,3 (rows 0 to
// 7), column 1 = drawing 1 on rows 0 to 5, a pegbar "Sheet peg" parented to
// the table and a second camera "Sheet camera 2". History is reset and the
// scene is clean.
TXshSimpleLevel* buildSheetScene();

// Where the native history stands.
struct History final {
  int index = 0, count = 0;
  bool operator==(const History& other) const {
    return index == other.index && count == other.count;
  }
};
History history();

// SHA-256 of the root scene as ToonzScene::saveCopy writes it; equal digests
// mean the saved scenes are byte-equal.
QString savedDigest();
// Saves the root scene as <fixture>/<name>.tnz for the evidence.
void keepScene(const QString& name);

// One live client of the sheet domain on the editor's current scene.
class Session final {
public:
  Session();
  GroundzeroAutomation::Live::SceneState& state() { return *m_state; }
  QString epoch();
  QJsonObject inspect();
  // The write envelope (R-T2) with a fresh document fingerprint.
  QJsonObject params(const QJsonObject& fields);
  // Run one sheet tool through the domain seam the service uses.
  QJsonObject write(const QString& method, const QJsonObject& fields);
  // The refusal code of a write that must change nothing (history, saved
  // scene and dirty flag stay as they were).
  QString refused(const QString& method, const QJsonObject& params);

private:
  std::shared_ptr<GroundzeroAutomation::Live::SceneState> m_state;
  int m_operations = 0;
};

// One three-way case for ci-scripts/mcp_live_sheet_oracle.py: the root scene
// before the edit, the scene after each GUI route, the level files and the
// detached tool's input (handles as {"$column": index}, {"$level": name},
// {"$object": name}), under <fixture>/sheet-oracle/<name>/.
class OracleCase final {
public:
  explicit OracleCase(const QString& name);
  void saveBefore();
  void saveRoute(const QString& route);
  void finish(const QString& detachedTool, const QJsonObject& input);

private:
  QString m_folder;
  QJsonArray m_routes;
};

// One edit made three ways: the live input (live handles), the detached
// input (oracle references) and the editor's route. A route made of setters
// with no undo (D-LS-9) gives `restore`, which puts the fixture back. The
// oracle case is named `name`, or the tool when it is empty.
struct ThreeWayCase final {
  QString tool;
  QJsonObject live;
  QJsonObject detached;
  std::function<void()> editor;
  std::function<void()> restore = nullptr;
  QString name                  = {};
};

// one_entry, notifications_once and same_edit_three_ways of R-O7: the live
// edit is one owned history entry that notifies the xsheet once; native undo
// and redo restore the saved scene exactly and notify once each; the
// editor's route saves the same scene; the case is written for
// ci-scripts/mcp_live_sheet_oracle.py, which adds the detached route.
void oneEntryThreeWays(Session& session, const ThreeWayCase& edit);

// QLT-05 #4: one live tool of `domain` (the commit's CommitLabel domain) run
// with the commit fault armed, so a step after the native change fails. The
// failure is the contract's partial outcome, not a rollback: native_error
// with one owned history entry, the mutation marked started and the change
// in the scene; one Undo gives back the saved scene and the history position
// exactly, Redo gives the change again, and the fingerprint read before the
// edit is stale (a retry never applies it twice). `fields` are the tool's
// own, as for session.write(); `tool` is without the "live." prefix.
void faultedEditIsOneUndoableEntry(Session& session, const QString& domain,
                                   const QString& tool,
                                   const QJsonObject& fields);

// W7CL-55: one live tool of `domain` run with the commit fault armed before
// the history entry exists, so a step after the native change fails with no
// entry to undo it by. The edit is all or nothing: native_error with
// details.restored and no history entry, the saved scene and the history
// position exactly as they were, and the mutation not marked started (the
// service answers an ordinary failure, not partially_applied); the same edit
// with the fault gone then adds one entry and one Undo gives the scene back.
// `fields` and `tool` are as for faultedEditIsOneUndoableEntry.
void faultedEditIsRestored(Session& session, const QString& domain,
                           const QString& tool, const QJsonObject& fields);
// The same with `fields` built for each attempt. An edit that makes and then
// takes back a column, camera or other member moves the scene's membership,
// which retires every handle the session issued (R-S4), so a retry must name
// its targets by the handles issued after the restore.
void faultedEditIsRestored(Session& session, const QString& domain,
                           const QString& tool,
                           const std::function<QJsonObject()>& fields);

// A gesture the person holds in the editor's own widgets. press() opens the
// widget on the current scene, presses on what shows `fx` and returns the
// release; `reason` is the busy reason the live FX contract names for it.
struct FxGesture final {
  QString name;
  QString reason;
  std::function<std::function<void()>(TFx* fx)> press;
};

// The gestures of R-O3 and D-LF-16: an FX Schematic node drag and link drag,
// an FX Settings slider press and a function spreadsheet press.
std::vector<FxGesture> fxGestures();
// Closes the floating panels the gestures opened.
void closeFxGesturePanels();
// Opens the FX Schematic on the FX graph without notifying the sheet: it
// places the nodes it has no position for only when a notification reaches it.
void showFxSchematic();

}  // namespace LiveSheetTest
