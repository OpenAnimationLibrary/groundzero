#pragma once

// Shared test base of the live sheet domain (W4 live sheet contract, S1),
// used by every sheet slice's native tests inside the live GUI fixture.

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <memory>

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

}  // namespace LiveSheetTest
