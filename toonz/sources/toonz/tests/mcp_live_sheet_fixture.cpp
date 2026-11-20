#include "tests/mcp_live_sheet_fixture.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <utility>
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
#include "toonz/txsheethandle.h"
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

// Counts TXsheetHandle::xsheetChanged while it lives.
class XsheetSignals final {
public:
  XsheetSignals() {
    m_connection = QObject::connect(TApp::instance()->getCurrentXsheet(),
                                    &TXsheetHandle::xsheetChanged,
                                    [this]() { ++m_count; });
  }
  ~XsheetSignals() { QObject::disconnect(m_connection); }
  int take() { return std::exchange(m_count, 0); }

private:
  QMetaObject::Connection m_connection;
  int m_count = 0;
};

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
  // Every column gets its stage object now; otherwise the editor creates it
  // lazily on the first xsheetChanged, inside whichever test sends that.
  for (int column = 0; column < sheet->getColumnCount(); ++column)
    sheet->getStageObject(TStageObjectId::ColumnId(column));
  sheet->updateFrameCount();
  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  QCoreApplication::processEvents();
  TUndoManager::manager()->reset();
  TApp::instance()->getCurrentScene()->setDirtyFlag(false);
  return level;
}

History history() {
  auto* manager = TUndoManager::manager();
  return {manager->getCurrentHistoryIndex(), manager->getHistoryCount()};
}

// The FX sets the writer saves in address order (TFxSet), as sorted lists.
QString sortedFxSets(QString text) {
  const auto dot = QRegularExpression::DotMatchesEverythingOption;
  for (const char* set : {"terminal", "internal"}) {
    const QRegularExpression block(
        QString("<%1>(.*?)</%1>").arg(set), dot);
    const QRegularExpression node("<fxnode>.*?</fxnode>", dot);
    QString result;
    int at = 0;
    auto blocks = block.globalMatch(text);
    while (blocks.hasNext()) {
      const auto match = blocks.next();
      QStringList nodes;
      auto found = node.globalMatch(match.captured(1));
      while (found.hasNext()) nodes.append(found.next().captured(0).simplified());
      nodes.sort();
      result += text.mid(at, match.capturedStart() - at) +
                QString("<%1>%2</%1>").arg(set, nodes.join(""));
      at = match.capturedEnd();
    }
    text = result + text.mid(at);
  }
  return text;
}

// The saved scene without its <history> element, save metadata that records
// when the scene changed, and with FX sets sorted
// (ci-scripts/mcp_live_sheet_oracle.py compares the same way).
QString savedDigest() {
  QString text = QString::fromUtf8(savedScene());
  text.remove(QRegularExpression("<history>.*</history>",
                                 QRegularExpression::DotMatchesEverythingOption));
  text = sortedFxSets(text);
  return QString::fromLatin1(
      QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256)
          .toHex());
}

void keepScene(const QString& name) {
  scene()->saveCopy(
      TFilePath(fixtureFolder(name + ".tnz").toStdWString()));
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

void oneEntryThreeWays(Session& session, const ThreeWayCase& edit) {
  OracleCase oracle(edit.name.isEmpty() ? edit.tool : edit.name);
  oracle.saveBefore();
  const QString before = savedDigest();
  const History at     = history();
  XsheetSignals signals_;
  const QJsonObject result = session.write("live." + edit.tool, edit.live);
  const QJsonObject added  = result.value("history").toObject();
  if (!(result.value("changed").toBool() &&
        result.value("undo_entry_added").toBool() &&
        added.value("entries_added").toInt() == 1 &&
        !added.value("entry_id").isNull() && history().index == at.index + 1))
    throw std::runtime_error(
        (edit.tool + ": a live sheet edit was not exactly one owned history "
                     "entry: count " +
         QString::number(at.count) + " -> " + QString::number(history().count) +
         ", history " +
         QString::fromUtf8(QJsonDocument(added).toJson(QJsonDocument::Compact)))
            .toStdString());
  require(signals_.take() == 1, "A live sheet edit did not notify once");
  require(
      result.value("before_fingerprint") != result.value("after_fingerprint"),
      "A live sheet edit kept its fingerprint");
  const QString after = savedDigest();
  require(after != before, "A live sheet edit changed nothing");
  oracle.saveRoute("live");
  TUndoManager::manager()->undo();
  require(savedDigest() == before && signals_.take() == 1,
          "Undo of a live sheet edit was not exact or did not notify once");
  TUndoManager::manager()->redo();
  require(savedDigest() == after && signals_.take() == 1,
          "Redo of a live sheet edit was not exact or did not notify once");
  TUndoManager::manager()->undo();
  edit.editor();
  // The editor's route may take one command per run (typing), or none.
  const int steps = history().index - at.index;
  require(steps >= 1 || edit.restore,
          "The editor's route added no history entry and cannot restore");
  const QString editor = savedDigest();
  oracle.saveRoute("editor");
  for (int step = 0; step < steps; ++step) TUndoManager::manager()->undo();
  if (steps == 0) edit.restore();
  require(savedDigest() == before,
          "The editor's route did not return to the fixture");
  require(editor == after,
          "The editor's route and the live tool saved different scenes");
  oracle.finish(edit.tool, edit.detached);
}

}  // namespace LiveSheetTest
