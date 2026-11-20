#include "tests/mcp_live_sheet_fixture.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <stdexcept>

#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_domains.h"
#include "tapp.h"
#include "tundo.h"
#include "tvectorimage.h"
#include "toonz/levelset.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

namespace LiveSheetTest {
namespace {

using GroundzeroAutomation::Error;
namespace Live = GroundzeroAutomation::Live;

const QString instance       = "00000000-0000-4000-8000-0000000000d1";
const std::wstring levelName = L"SheetArt";

QString fixtureFolder(const QString& relative) {
  return QDir::current().filePath("mcp-live/" + relative);
}

QByteArray savedScene() {
  const QString path = fixtureFolder("sheet-digest.tnz");
  scene()->saveCopy(TFilePath(path.toStdWString()));
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "The saved sheet scene is missing");
  return file.readAll();
}

void expose(TXsheet* sheet, int column, int row, TXshSimpleLevel* level,
            int drawing) {
  require(sheet->setCell(row, column, TXshCell(level, TFrameId(drawing))),
          "The sheet fixture cell was refused");
}

void writeJson(const QString& path, const QJsonObject& value) {
  QSaveFile file(path);
  const QByteArray bytes = QJsonDocument(value).toJson(QJsonDocument::Indented);
  require(file.open(QIODevice::WriteOnly) &&
              file.write(bytes) == bytes.size() && file.commit(),
          "Cannot write the sheet oracle case");
}

}  // namespace

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

QString operation(int value) {
  return "00000000-0000-4000-8000-" +
         QString::number(value, 16).rightJustified(12, '0');
}

ToonzScene* scene() { return TApp::instance()->getCurrentScene()->getScene(); }

TXsheet* rootSheet() { return scene()->getTopXsheet(); }

TXshSimpleLevel* buildSheetScene() {
  TXsheet* sheet = rootSheet();
  auto* level =
      scene()->createNewLevel(PLI_XSHLEVEL, levelName)->getSimpleLevel();
  require(level, "The sheet fixture level was not created");
  for (int drawing = 1; drawing <= 4; ++drawing)
    level->setFrame(TFrameId(drawing), new TVectorImage());
  level->setDirtyFlag(true);
  level->save();
  for (int row : {0, 1}) expose(sheet, 0, row, level, 1);
  expose(sheet, 0, 2, level, 2);
  for (int row : {5, 6, 7}) expose(sheet, 0, row, level, 3);
  for (int row = 0; row <= 5; ++row) expose(sheet, 1, row, level, 1);
  auto* tree = sheet->getStageObjectTree();
  tree->getStageObject(TStageObjectId::PegbarId(0), true)->setName("Sheet peg");
  tree->getStageObject(TStageObjectId::CameraId(1), true)
      ->setName("Sheet camera 2");
  sheet->updateFrameCount();
  TUndoManager::manager()->reset();
  TApp::instance()->getCurrentScene()->setDirtyFlag(false);
  return level;
}

History history() {
  auto* manager = TUndoManager::manager();
  return {manager->getCurrentHistoryIndex(), manager->getHistoryCount()};
}

QString savedDigest() {
  return QString::fromLatin1(
      QCryptographicHash::hash(savedScene(), QCryptographicHash::Sha256)
          .toHex());
}

Session::Session() : m_state(Live::createSceneState(instance)) {
  Live::setCaller(*m_state, "00000000-0000-4000-8000-0000000000d2");
}

QString Session::epoch() {
  return Live::refreshScene(*m_state).value("scene_epoch").toString();
}

QJsonObject Session::inspect() {
  return Live::inspectScene(*m_state, {{"scene_epoch", epoch()}});
}

QJsonObject Session::params(const QJsonObject& fields) {
  QJsonObject result             = fields;
  const QJsonObject snapshot     = inspect();
  result["instance_id"]          = instance;
  result["scene_epoch"]          = snapshot.value("scene_epoch");
  result["operation_id"]         = operation(++m_operations);
  result["expected_fingerprint"] = snapshot.value("document_fingerprint");
  return result;
}

QJsonObject Session::write(const QString& method, const QJsonObject& fields) {
  return Live::runDomainTool(*m_state, method, params(fields));
}

QString Session::refused(const QString& method, const QJsonObject& params) {
  const History before = history();
  const QString digest = savedDigest();
  const bool dirty     = TApp::instance()->getCurrentScene()->getDirtyFlag();
  try {
    Live::runDomainTool(*m_state, method, params);
  } catch (const Error& error) {
    require(history() == before && savedDigest() == digest &&
                TApp::instance()->getCurrentScene()->getDirtyFlag() == dirty,
            "A refused live sheet write changed the scene or the history");
    return error.code;
  }
  throw std::runtime_error("A live sheet write was not refused");
}

OracleCase::OracleCase(const QString& name)
    : m_folder(fixtureFolder("sheet-oracle/" + name)) {
  require(QDir().mkpath(m_folder + "/scenes") &&
              QDir().mkpath(m_folder + "/drawings"),
          "Cannot create the sheet oracle case folder");
}

void OracleCase::saveBefore() {
  scene()->saveCopy(
      TFilePath((m_folder + "/scenes/before.tnz").toStdWString()));
  std::vector<TXshLevel*> levels;
  scene()->getLevelSet()->listLevels(levels);
  for (TXshLevel* level : levels) {
    auto* simple = level->getSimpleLevel();
    if (!simple) continue;
    const TFilePath path = scene()->decodeFilePath(simple->getPath());
    const QString target =
        m_folder + "/drawings/" +
        QString::fromStdWString(path.withoutParentDir().getWideString());
    QFile::remove(target);
    require(QFile::copy(path.getQString(), target),
            "Cannot copy a level file into the sheet oracle case");
  }
}

void OracleCase::saveRoute(const QString& route) {
  scene()->saveCopy(
      TFilePath((m_folder + "/scenes/" + route + ".tnz").toStdWString()));
  m_routes.append(route);
}

void OracleCase::finish(const QString& detachedTool, const QJsonObject& input) {
  writeJson(m_folder + "/case.json",
            {{"tool",
              detachedTool.isEmpty() ? QJsonValue() : QJsonValue(detachedTool)},
             {"input", input},
             {"routes", m_routes}});
}

}  // namespace LiveSheetTest
