#include "tests/mcp_live_intake_test.h"

#include <QAbstractEventDispatcher>
#include <QApplication>
#include <QColor>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPair>
#include <QSaveFile>
#include <QTimer>
#include <QWidget>
#include <functional>
#include <stdexcept>
#include <utility>

#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_history.h"
#include "automation_live_intake.h"
#include "columncommand.h"
#include "iocommand.h"
#include "levelsettingspopup.h"
#include "nativeuiintegrationtest.h"
#include "tapp.h"
#include "tundo.h"
#include "toonz/levelproperties.h"
#include "toonz/levelset.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/txsheet.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txshsimplelevel.h"
#include "toonzqt/checkbox.h"
#include "toonzqt/selection.h"

namespace {

using GroundzeroAutomation::Error;
namespace Live = GroundzeroAutomation::Live;

const QString instance = "00000000-0000-4000-8000-0000000000e1";

void require(bool condition, const QString& message) {
  if (!condition) throw std::runtime_error(message.toStdString());
}

QString operation(int value) {
  return "00000000-0000-4000-8000-" +
         QString::number(value, 16).rightJustified(12, '0');
}

ToonzScene* scene() { return TApp::instance()->getCurrentScene()->getScene(); }

TXsheet* sheet() { return scene()->getXsheet(); }

TUndoManager* history() { return TUndoManager::manager(); }

void writeJson(const QString& path, const QJsonObject& value) {
  QSaveFile file(path);
  require(file.open(QIODevice::WriteOnly) &&
              file.write(QJsonDocument(value).toJson()) >= 0 && file.commit(),
          "Cannot write " + path);
}

// An 8-bit RGBA dotted sequence `prefix`.0001.png ... with a pHYs density.
void writePngs(const QString& folder, const QString& prefix, int count,
               int dpi) {
  require(QDir().mkpath(folder), "Cannot create " + folder);
  for (int number = 1; number <= count; ++number) {
    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(QColor(30 * number, 90, 160, 200));
    image.setDotsPerMeterX(qRound(dpi / 0.0254));
    image.setDotsPerMeterY(qRound(dpi / 0.0254));  // see pngDpi()
    const QString name = QString("%1/%2.%3.png")
                             .arg(folder, prefix)
                             .arg(number, 4, 10, QChar('0'));
    require(image.save(name, "PNG"), "Cannot write " + name);
  }
}

// The density a PNG written with `dpi` carries: pHYs stores whole dots per
// metre, so 120 dpi reads back as 4724 dots/m, 119.9896 dpi.
double pngDpi(int dpi) { return qRound(dpi / 0.0254) * 0.0254; }

TFilePath sequencePath(const QString& folder, const QString& prefix) {
  return TFilePath((folder + "/" + prefix + "..png").toStdWString());
}

// The fixture's own level: loaded and exposed directly, then the history is
// cleared, so the routes under test start from the same scene. An oracle
// case keeps it in the project's +drawings, as the worker's project maps it,
// with a copy of its files in the case's drawings folder.
TXshSimpleLevel* loadArtwork(const QString& folder,
                             bool projectDrawings = false) {
  QString source = folder;
  if (projectDrawings)
    source = scene()->decodeFilePath(TFilePath(L"+drawings")).getQString();
  writePngs(source, "art", 2, 72);
  if (projectDrawings) writePngs(folder, "art", 2, 72);
  TXshLevel* level = scene()->loadLevel(sequencePath(source, "art"));
  require(level && level->getSimpleLevel(), "The artwork fixture did not load");
  // Custom DPI: the worker's editable import turns an image-DPI level into a
  // custom one, which would differ from the editor's routes in every case.
  level->getSimpleLevel()->getProperties()->setDpiPolicy(
      LevelProperties::DP_CustomDpi);
  level->getSimpleLevel()->getProperties()->setDpi(72);
  const int column = sheet()->getColumnCount();
  sheet()->exposeLevel(0, column, level);
  sheet()->getStageObject(TStageObjectId::ColumnId(column));
  history()->reset();
  return level->getSimpleLevel();
}

class Session final {
public:
  explicit Session(const QStringList& roots = {})
      : m_state(Live::createSceneState(instance)) {
    Live::setRoots(*m_state, roots);
  }

  QJsonObject inspect() {
    const QString epoch =
        Live::refreshScene(*m_state).value("scene_epoch").toString();
    return Live::inspectScene(*m_state, {{"scene_epoch", epoch}});
  }

  QJsonObject request(const QJsonObject& read, QJsonObject fields) {
    fields.insert("instance_id", instance);
    fields.insert("scene_epoch", read.value("scene_epoch"));
    fields.insert("operation_id", operation(++m_operations));
    if (!fields.contains("expected_fingerprint"))
      fields.insert("expected_fingerprint", read.value("document_fingerprint"));
    return fields;
  }

  QString levelId(const QJsonObject& read, const QString& name) {
    for (const QJsonValue& level : read.value("levels").toArray())
      if (level.toObject().value("name") == name)
        return level.toObject().value("level_id").toString();
    throw std::runtime_error("The live inspection lacks a fixture level");
  }

  QJsonObject settings(const QString& name, const QJsonObject& settings,
                       const QString& coupling    = {},
                       const QString& fingerprint = {}) {
    const QJsonObject read = inspect();
    QJsonObject fields{{"level_id", levelId(read, name)},
                       {"settings", settings}};
    if (!coupling.isEmpty()) fields.insert("coupling", coupling);
    if (!fingerprint.isEmpty())
      fields.insert("expected_fingerprint", fingerprint);
    return Live::levelSettingsSet(*m_state, request(read, fields));
  }

  QJsonObject import(const QJsonObject& fields) {
    return Live::intakeImport(*m_state, request(inspect(), fields));
  }

  Live::SceneState& state() { return *m_state; }

  // The refusal's code and reason; the history must not move.
  QPair<QString, QString> refused(const std::function<void()>& call) {
    const int count = history()->getHistoryCount();
    const int index = history()->getCurrentHistoryIndex();
    try {
      call();
    } catch (const Error& error) {
      require(history()->getHistoryCount() == count &&
                  history()->getCurrentHistoryIndex() == index,
              "A refused live edit moved the history: " + error.code);
      return {error.code, error.details.value("reason").toString()};
    }
    throw std::runtime_error("A live edit was not refused");
  }

private:
  std::shared_ptr<Live::SceneState> m_state;
  int m_operations = 0;
};

struct Settings final {
  bool premultiply;
  bool white;
  int policy;
  double dpi;
  bool operator==(const Settings& other) const {
    return premultiply == other.premultiply && white == other.white &&
           policy == other.policy && dpi == other.dpi;
  }
};

Settings settingsOf(TXshSimpleLevel* level) {
  const LevelProperties& properties = *level->getProperties();
  return {properties.doPremultiply(), properties.whiteTransp(),
          int(properties.getDpiPolicy()), properties.getDpi().x};
}

// Counts the level-change notifications the editor's panels listen to.
class LevelSignals final {
public:
  LevelSignals() {
    m_connection = QObject::connect(TApp::instance()->getCurrentLevel(),
                                    &TXshLevelHandle::xshLevelChanged,
                                    [this]() { ++m_count; });
  }
  ~LevelSignals() { QObject::disconnect(m_connection); }
  int take() { return std::exchange(m_count, 0); }

private:
  QMetaObject::Connection m_connection;
  int m_count = 0;
};

// SCN-05 #8, P-LI-6: coupling, Undo and Redo of the one entry, a no-change
// edit keeps the redo branch, stale and dirty-level refusals.
QJsonObject levelSettingsUndoRedo(const QString& folder) {
  TXshSimpleLevel* level = loadArtwork(folder + "/settings-art");
  Session session;
  LevelSignals notices;
  const Settings initial = settingsOf(level);
  const QString before =
      session.inspect().value("document_fingerprint").toString();
  TApp::instance()->getCurrentScene()->setDirtyFlag(false);
  QJsonObject out = session.settings("art", {{"white_transparent", true}});
  require(out.value("history").toObject().value("entries_added") == 1 &&
              history()->getHistoryCount() == 1 &&
              level->getProperties()->whiteTransp(),
          "White transparency was not one live history entry");
  QJsonObject facts{{"white_dirties_scene",
                     TApp::instance()->getCurrentScene()->getDirtyFlag()},
                    {"signals_on_do", notices.take()}};
  require(session.refused([&]() {
                   session.settings("art", {{"premultiply", true}});
                 })
                  .second == "coupling_required",
          "Premultiply over white transparency did not require coupling");
  out = session.settings("art", {{"premultiply", true}}, "clear_other");
  require(out.value("coupled_cleared") == "white_transparent" &&
              history()->getHistoryCount() == 2,
          "The coupled change was not one entry with its clear");
  const Settings coupled = settingsOf(level);
  require(coupled.premultiply && !coupled.white,
          "Clear other did not turn white transparency off");
  notices.take();
  require(history()->undo() && !settingsOf(level).premultiply &&
              settingsOf(level).white,
          "Undo of the coupled change did not restore both fields");
  facts.insert("signals_on_undo", notices.take());
  require(history()->redo() && settingsOf(level) == coupled,
          "Redo of the coupled change differs from the change");
  facts.insert("signals_on_redo", notices.take());
  require(history()->undo(), "Undo before the no-change edit failed");
  const int index = history()->getCurrentHistoryIndex();
  out             = session.settings("art", {{"white_transparent", true}});
  require(out.value("changed") == false &&
              history()->getCurrentHistoryIndex() == index &&
              history()->getHistoryCount() == 2,
          "A no-change live edit discarded the redo branch");
  require(session.refused([&]() {
                   session.settings("art", {{"dpi", 90}}, {}, before);
                 })
                  .first == "stale_target",
          "An old fingerprint was not refused");
  level->getProperties()->setDirtyFlag(true);
  require(
      session.refused([&]() { session.settings("art", {{"subsampling", 2}}); })
              .second == "unsaved_level",
      "Subsampling on a level with unsaved drawings was not refused");
  level->getProperties()->setDirtyFlag(false);
  out = session.settings("art", {{"dpi", 96}});
  require(
      level->getProperties()->getDpiPolicy() == LevelProperties::DP_CustomDpi &&
          level->getProperties()->getDpi().x == 96,
      "The live DPI is not custom 96");
  require(history()->undo() && settingsOf(level).dpi == initial.dpi &&
              settingsOf(level).policy == initial.policy,
          "Undo of the DPI change did not restore policy and value");
  return facts;
}

// The person's route: the real Level Settings popup on the current level,
// its Premultiply box clicked.
void clickPopupPremultiply(TXshSimpleLevel* level) {
  if (TSelection* current = TSelection::getCurrent()) current->makeNotCurrent();
  TApp::instance()->getCurrentLevel()->setLevel(level);
  auto popup = std::make_unique<LevelSettingsPopup>();
  popup->show();
  DVGui::CheckBox* box = nullptr;
  for (auto* candidate : popup->findChildren<DVGui::CheckBox*>())
    if (candidate->text() == LevelSettingsPopup::tr("Premultiply"))
      box = candidate;
  require(box && box->isEnabled(), "The popup's Premultiply box is missing");
  box->click();
  popup->hide();
  TApp::instance()->getCurrentLevel()->setLevel(nullptr);
}

class OracleCase final {
public:
  OracleCase(const QString& folder, const QString& name)
      : m_folder(folder + "/sheet-oracle/" + name) {
    require(QDir().mkpath(m_folder + "/scenes"),
            "Cannot create the intake oracle case folder");
  }
  const QString& folder() const { return m_folder; }
  void save(const QString& route) {
    scene()->saveCopy(
        TFilePath((m_folder + "/scenes/" + route + ".tnz").toStdWString()));
    if (route != "before") m_routes.append(route);
  }
  void finish(const QString& tool, const QJsonObject& input,
              const QString& expect = "equal") {
    writeJson(m_folder + "/case.json", {{"tool", tool},
                                        {"input", input},
                                        {"routes", m_routes},
                                        {"expect", expect}});
  }

private:
  QString m_folder;
  QJsonArray m_routes;
};

// R-T4: premultiply over white transparency, by the live tool and by the
// popup; the oracle adds level.settings.set on the before scene.
void levelSettingsThreeRoutes(const QString& folder) {
  OracleCase oracle(folder, "level-settings");
  TXshSimpleLevel* level = loadArtwork(oracle.folder() + "/drawings", true);
  level->getProperties()->setWhiteTransp(true);
  oracle.save("before");
  const Settings start = settingsOf(level);
  Session session;
  session.settings("art", {{"premultiply", true}}, "clear_other");
  const Settings live = settingsOf(level);
  oracle.save("live");
  require(history()->undo() && settingsOf(level) == start,
          "Undo of the live route did not restore the fixture");
  clickPopupPremultiply(level);
  require(settingsOf(level) == live,
          "The popup's premultiply differs from the live tool's");
  oracle.save("editor");
  require(history()->undo() && settingsOf(level) == start,
          "Undo of the popup route did not restore the fixture");
  oracle.finish("level.settings.set",
                {{"level_id", QJsonObject{{"$level", "art"}}},
                 {"settings", QJsonObject{{"premultiply", true}}},
                 {"coupling", "clear_other"}});
}

// Counts event-dispatcher wake-ups and closes any modal dialog that opens:
// the explicit load path must open none (R-C2, P-LI-1).
class ModalSpy final {
public:
  ModalSpy() {
    m_timer.setInterval(20);
    QObject::connect(&m_timer, &QTimer::timeout, [this]() {
      if (QWidget* modal = QApplication::activeModalWidget()) {
        ++m_dialogs;
        if (auto* dialog = qobject_cast<QDialog*>(modal))
          dialog->reject();
        else
          modal->close();
      }
    });
    m_timer.start();
    if (auto* dispatcher = QAbstractEventDispatcher::instance())
      m_awake = QObject::connect(dispatcher, &QAbstractEventDispatcher::awake,
                                 [this]() { ++m_events; });
  }
  ~ModalSpy() { QObject::disconnect(m_awake); }
  int dialogs() const { return m_dialogs; }
  int events() const { return m_events; }

private:
  QTimer m_timer;
  QMetaObject::Connection m_awake;
  int m_dialogs = 0;
  int m_events  = 0;
};

// The person's Load of `seq` from `folder`, with every policy explicit:
// the arguments live.intake.import gives the editor's own load path.
int loadByHand(const QString& folder, double dpi, bool insertColumn) {
  IoCmd::LoadResourceArguments args;
  IoCmd::LoadResourceArguments::ResourceData data(sequencePath(folder, "seq"));
  LevelOptions options;
  options.m_dpiPolicy = LevelOptions::DP_CustomDpi;
  options.m_dpi       = dpi;
  data.m_options      = options;
  for (int number = 1; number <= 3; ++number)
    data.m_frameIdSet.push_back(TFrameId(number));
  args.resourceDatas = {data};
  args.importPolicy  = IoCmd::LoadResourceArguments::LOAD;
  args.renamePolicy  = IoCmd::LoadResourceArguments::RenamePolicy::NEVER;
  args.convertPolicy = IoCmd::LoadResourceArguments::ConvertPolicy::NEVER;
  args.row0          = 0;
  args.col0          = sheet()->getColumnCount();
  if (insertColumn) ColumnCmd::insertEmptyColumn(args.col0);
  args.expose        = true;
  args.levelName     = L"seq";
  return IoCmd::loadResources(args, false);
}

// P-LI-1 and P-LI-3: IoCmd::loadResources with every policy explicit, one
// resource, a link to a dotted PNG sequence exposed in a new column at frame
// 0. Records what the path does; the oracle compares the saved scene with
// intake.import's (link, new_column) and reports the difference (D-LI-7).
QJsonObject probeLoadPath(const QString& folder) {
  OracleCase oracle(folder, "load-probe");
  loadArtwork(oracle.folder() + "/drawings", true);
  writePngs(oracle.folder() + "/src", "seq", 3, 120);
  oracle.save("before");
  TApp::instance()->getCurrentFrame()->setFrame(7);
  TApp::instance()->getCurrentColumn()->setColumnIndex(0);
  const int columns = sheet()->getColumnCount();
  const int levels  = scene()->getLevelSet()->getLevelCount();
  int loaded        = 0;
  QJsonObject facts;
  {
    ModalSpy spy;
    loaded = loadByHand(oracle.folder() + "/src", pngDpi(120), false);
    facts.insert("dialogs", spy.dialogs());
    facts.insert("dispatcher_wakeups", spy.events());
  }
  TXshLevel* level = scene()->getLevelSet()->getLevel(L"seq");
  facts.insert("loaded", loaded);
  facts.insert("entries_added", history()->getHistoryCount());
  facts.insert("modal_after", QApplication::activeModalWidget() != nullptr);
  facts.insert("current_frame_after",
               TApp::instance()->getCurrentFrame()->getFrame());
  facts.insert("current_column_after",
               TApp::instance()->getCurrentColumn()->getColumnIndex());
  facts.insert("columns_added", sheet()->getColumnCount() - columns);
  facts.insert("level_named", level != nullptr);
  facts.insert("cast_folder",
               level ? scene()->getLevelSet()->getFolder(level).getQString()
                     : QString());
  facts.insert("column_name",
               QString::fromStdString(
                   sheet()
                       ->getStageObject(TStageObjectId::ColumnId(columns))
                       ->getName()));
  oracle.save("editor");
  require(history()->undo(), "Undo of the probe load failed");
  facts.insert("undo_level_in_cast",
               scene()->getLevelSet()->getLevelCount() != levels);
  facts.insert("undo_columns", sheet()->getColumnCount() - columns);
  require(history()->redo(), "Redo of the probe load failed");
  facts.insert("redo_level_in_cast",
               scene()->getLevelSet()->getLevelCount() != levels);
  facts.insert("redo_columns", sheet()->getColumnCount() - columns);
  oracle.finish("intake.import",
                {{"source_directory", QJsonObject{{"$path", "src"}}},
                 {"sequence_prefix", "seq"},
                 {"sequence_extension", "png"},
                 {"name", "seq"},
                 {"storage", "link"},
                 {"on_existing", "refuse"},
                 {"dpi_policy", "source"},
                 {"on_gap", "refuse"},
                 {"exposure", "new_column"},
                 {"start_frame", 0}},
                "report");
  return facts;
}

// ------------------------------------------------------------ LI2 import

// intake.import's input for a sequence `seq` under `src`, as the live tool
// takes it (root label and relative folder) and as the oracle gives it to
// the detached tool.
QJsonObject importFields(const QString& root, const QString& storage,
                         const QString& name = "seq") {
  return {{"root", root},
          {"source_directory", "src"},
          {"sequence_prefix", "seq"},
          {"sequence_extension", "png"},
          {"name", name},
          {"storage", storage},
          {"on_existing", "refuse"},
          {"dpi_policy", "source"},
          {"on_gap", "refuse"},
          {"exposure", "new_column"},
          {"start_frame", 0}};
}

QJsonObject detachedInput(QJsonObject fields) {
  fields.remove("root");
  fields.insert("source_directory", QJsonObject{{"$path", "src"}});
  return fields;
}

QString extrasFolder() {
  return scene()
      ->decodeFilePath(scene()->getImportedLevelPath(TFilePath(L"seq..png")))
      .getParentDir()
      .getQString();
}

// A case folder granted as a root, with its sources, and the scene's import
// folder granted as a second root for copies.
QStringList importRoots(const QString& caseFolder) {
  require(QDir().mkpath(extrasFolder()), "Cannot create the import folder");
  return {QFileInfo(caseFolder).canonicalFilePath(),
          QFileInfo(extrasFolder()).canonicalFilePath()};
}

QString rootLabel(const QString& caseFolder) {
  return QFileInfo(caseFolder).fileName();
}

void removeCopies() {
  QDir extras(extrasFolder());
  for (const QString& name : extras.entryList({"seq.*.png"}, QDir::Files))
    extras.remove(name);
}

// R-T4, P-LI-3: link and copy, each by the live tool; link also by the
// editor's own Load with the same explicit arguments; the oracle adds
// intake.import on the before scene.
void importMatchesDetached(const QString& folder, const QString& storage) {
  OracleCase oracle(folder, "import-" + storage);
  loadArtwork(oracle.folder() + "/drawings", true);
  writePngs(oracle.folder() + "/src", "seq", 3, 120);
  oracle.save("before");
  Session session(importRoots(oracle.folder()));
  const QJsonObject fields = importFields(rootLabel(oracle.folder()), storage);
  const QJsonObject out    = session.import(fields);
  require(out.value("history").toObject().value("entries_added") == 1 &&
              history()->getHistoryCount() == 1,
          "A live import was not one history entry");
  oracle.save("live");
  require(history()->undo(), "Undo of the live import failed");
  if (storage == "link") {
    loadByHand(oracle.folder() + "/src", pngDpi(120), true);
    oracle.save("editor");
    require(history()->undo() && history()->undo(),
            "Undo of the editor's insert and load failed");
  } else {
    removeCopies();
  }
  oracle.finish("intake.import", detachedInput(fields));
}

// P-LI-1: no dialog, no event processed, one entry; the person's frame is
// kept (R-X2; fails until the core's context keeper lands).
QJsonObject importNoDialog(const QString& folder, QJsonObject& probes) {
  const QString caseFolder = folder + "/import-dialogs";
  loadArtwork(caseFolder + "/drawings");
  writePngs(caseFolder + "/src", "seq", 32, 120);
  Session session(importRoots(caseFolder));
  TApp::instance()->getCurrentFrame()->setFrame(7);
  QJsonObject out;
  int dialogs = 0;
  {
    ModalSpy spy;
    out     = session.import(importFields(rootLabel(caseFolder), "copy"));
    dialogs = spy.dialogs();
  }
  const int receipt = QJsonDocument(out).toJson(QJsonDocument::Compact).size();
  QJsonObject facts{
      {"dialogs", dialogs},
      {"events_during_commit", Live::eventsDuringLastCommit()},
      {"receipt_bytes_32_frames", receipt},
      {"frame_after", TApp::instance()->getCurrentFrame()->getFrame()}};
  probes.insert("import_dialogs", facts);
  writeJson(folder + "/intake-probes.json", probes);
  require(dialogs == 0 && Live::eventsDuringLastCommit() == 0 &&
              QApplication::activeModalWidget() == nullptr,
          "The live import opened a dialog or processed events");
  require(receipt <= 3840,
          "The 32-frame import receipt leaves no room for the live fields");
  require(history()->undo(), "Undo of the 32-frame import failed");
  removeCopies();
  probes.insert("import_dialogs", facts);
  writeJson(folder + "/intake-probes.json", probes);
  require(TApp::instance()->getCurrentFrame()->getFrame() == 7,
          "The live import moved the person's frame (R-X2: waits for the "
          "core's context keeper)");
  return facts;
}

// The import's result names the level and column by the handles the next
// inspection lists, with that inspection's document fingerprint.
void requireResultCurrent(Session& session, const QJsonObject& out) {
  const QJsonObject read = session.inspect();
  const auto listed      = [&](const char* section, const char* key,
                               const QJsonValue& handle) {
    for (const QJsonValue& item : read.value(section).toArray())
      if (item.toObject().value(key) == handle) return handle.isString();
    return false;
  };
  require(listed("levels", "level_id", out.value("level_id")) &&
              listed("columns", "column_id",
                     out.value("exposure").toObject().value("column_id")),
          "The import's handles are not in the next inspection");
  require(out.value("after_fingerprint") == read.value("document_fingerprint"),
          "The import's after_fingerprint is not the document's");
}

// SCN-05 #1 (undo half), P-LI-4: undo removes the level from the cast and
// its cells; redo brings back the same level and cells.
QJsonObject importUndoRemovesLevel(const QString& folder) {
  const QString caseFolder = folder + "/import-undo";
  loadArtwork(caseFolder + "/drawings");
  writePngs(caseFolder + "/src", "seq", 3, 120);
  Session session(importRoots(caseFolder));
  const int columns = sheet()->getColumnCount();
  requireResultCurrent(
      session, session.import(importFields(rootLabel(caseFolder), "link")));
  TXshLevel* level = scene()->getLevelSet()->getLevel(L"seq");
  require(level && sheet()->getCell(2, columns).m_level.getPointer() == level,
          "The live import did not expose the level");
  require(history()->undo() && !scene()->getLevelSet()->getLevel(L"seq") &&
              sheet()->getCell(0, columns).isEmpty(),
          "Undo of the live import kept the level or its cells");
  const QJsonObject facts{
      {"columns_after_undo", sheet()->getColumnCount() - columns}};
  require(sheet()->getColumnCount() == columns,
          "Undo of the live import left its column");
  require(history()->redo() &&
              scene()->getLevelSet()->getLevel(L"seq") == level &&
              sheet()->getCell(2, columns).m_level.getPointer() == level,
          "Redo of the live import did not restore the same level");
  require(history()->undo(), "Final undo of the live import failed");
  return facts;
}

// M25: on a sheet with no column the import adds exactly one column (the
// editor's Insert Column no longer adds an empty one beside it, E30), and one
// Undo leaves the sheet as it was: the Load's undo (E29) and the column
// insert's undo both go, so no empty column stays. Redo brings back the same
// level in the same single column.
void importOnEmptySheetUndoesExactly(const QString& folder) {
  const QString caseFolder = folder + "/import-empty";
  writePngs(caseFolder + "/src", "seq", 3, 120);
  Session session(importRoots(caseFolder));
  require(sheet()->getColumnCount() == 0 && sheet()->getFrameCount() == 0 &&
              scene()->getLevelSet()->getLevelCount() == 0,
          "The empty-sheet fixture is not empty");
  const QJsonObject before = session.inspect();
  requireResultCurrent(
      session, session.import(importFields(rootLabel(caseFolder), "link")));
  TXshLevel* level = scene()->getLevelSet()->getLevel(L"seq");
  require(level && sheet()->getColumnCount() == 1 &&
              sheet()->getCell(2, 0).m_level.getPointer() == level &&
              session.inspect().value("columns").toArray().size() == 1,
          "The import on an empty sheet left a column besides its own");
  require(history()->undo() && !scene()->getLevelSet()->getLevel(L"seq"),
          "Undo of the import on an empty sheet kept the level");
  const QJsonObject undone = session.inspect();
  for (const char* section : {"columns", "levels", "stage_objects"})
    require(undone.value(section).toArray().size() ==
                before.value(section).toArray().size(),
            QString("Undo of the import on an empty sheet changed the %1")
                .arg(section));
  require(sheet()->getColumnCount() == 0 && sheet()->getFrameCount() == 0,
          "Undo of the import on an empty sheet left an empty column");
  require(history()->redo() &&
              scene()->getLevelSet()->getLevel(L"seq") == level &&
              sheet()->getColumnCount() == 1 &&
              sheet()->getCell(2, 0).m_level.getPointer() == level,
          "Redo of the import on an empty sheet did not restore its level");
  require(history()->undo() && sheet()->getColumnCount() == 0,
          "Final undo of the import on an empty sheet left a column");
}

// PRD-06 F5 and the refusals that need no change: a level of that name
// (dirty), a folder outside the roots, a stale fingerprint, a 16-bit PNG.
void importRefusals(const QString& folder) {
  const QString caseFolder = folder + "/import-refusals";
  TXshSimpleLevel* art     = loadArtwork(caseFolder + "/drawings");
  writePngs(caseFolder + "/src", "seq", 2, 120);
  Session session(importRoots(caseFolder));
  const QString root = rootLabel(caseFolder);
  art->getProperties()->setDirtyFlag(true);
  QPair<QString, QString> refusal = session.refused(
      [&]() { session.import(importFields(root, "link", "art")); });
  require(refusal.first == "name_conflict",
          "A dirty level of the same name was not refused");
  art->getProperties()->setDirtyFlag(false);
  QJsonObject outside = importFields(root, "link");
  outside.insert("source_directory", "../..");
  require(session.refused([&]() { session.import(outside); }).first ==
              "path_denied",
          "A folder outside the granted root was not refused");
  require(session.refused([&]() {
                   QJsonObject stale = importFields(root, "link");
                   stale.insert("expected_fingerprint", QString(64, 'a'));
                   session.import(stale);
                 })
                  .first == "stale_target",
          "A stale live import was not refused");
  QImage deep(4, 4, QImage::Format_RGBA64);
  deep.fill(Qt::red);
  require(QDir().mkpath(caseFolder + "/deep") &&
              deep.save(caseFolder + "/deep/seq.0001.png", "PNG"),
          "Cannot write the 16-bit fixture");
  QJsonObject wide = importFields(root, "link");
  wide.insert("source_directory", "deep");
  require(
      session.refused([&]() { session.import(wide); }).second == "live_format",
      "A 16-bit PNG was not refused for live import");
  require(scene()->getLevelSet()->getLevel(L"seq") == nullptr,
          "A refused import added a level");
}

// QLT-05 #4: a step after the native change of a live import (the column
// insert and the load are two native steps) fails: the result is native_error
// with one owned entry and the mutation marked started, nothing is rolled
// back, and one Undo removes the level and the column.
void faultedImportIsOneUndoableEntry(const QString& folder) {
  const QString caseFolder = folder + "/import-fault";
  loadArtwork(caseFolder + "/drawings");
  writePngs(caseFolder + "/src", "seq", 3, 120);
  Session session(importRoots(caseFolder));
  const int columns = sheet()->getColumnCount();
  const int index   = history()->getCurrentHistoryIndex();
  Live::resetMutationStarted(session.state());
  Live::setLiveCommitFault("intake");
  QString code;
  QJsonObject details;
  try {
    session.import(importFields(rootLabel(caseFolder), "link"));
  } catch (const Error& error) {
    code    = error.code;
    details = error.details;
  }
  Live::setLiveCommitFault({});
  const QJsonObject added = details.value("history").toObject();
  require(code == "native_error" && added.value("entries_added") == 1 &&
              !added.value("entry_id").toString().isEmpty() &&
              Live::mutationStarted(session.state()),
          "A failure after the import's native steps was not reported as one "
          "started, owned entry");
  TXshLevel* level = scene()->getLevelSet()->getLevel(L"seq");
  require(level && sheet()->getColumnCount() == columns + 1 &&
              history()->getCurrentHistoryIndex() == index + 1 &&
              history()->getHistoryCount() == index + 1,
          "A failure after the import's native steps hid the level and column "
          "it left, or left more than one history entry");
  require(history()->undo() && !scene()->getLevelSet()->getLevel(L"seq") &&
              sheet()->getColumnCount() == columns &&
              history()->getCurrentHistoryIndex() == index,
          "One Undo did not remove the failed import's level and column");
  require(history()->redo() &&
              scene()->getLevelSet()->getLevel(L"seq") == level &&
              sheet()->getColumnCount() == columns + 1,
          "Redo of the failed import did not bring back its level and column");
  require(history()->undo(), "Final undo of the failed import failed");
}

void reset() {
  QString error;
  require(resetNativeUiIntegrationScene(&error), error);
}

}  // namespace

void runNativeLiveIntakeTests(const QString& folder) {
  QJsonObject probes;
  reset();
  probes.insert("level_settings", levelSettingsUndoRedo(folder));
  reset();
  levelSettingsThreeRoutes(folder);
  reset();
  probes.insert("load_path", probeLoadPath(folder));
  reset();
  importMatchesDetached(folder, "link");
  reset();
  importMatchesDetached(folder, "copy");
  reset();
  probes.insert("import_undo", importUndoRemovesLevel(folder));
  reset();
  importOnEmptySheetUndoesExactly(folder);
  reset();
  importRefusals(folder);
  reset();
  faultedImportIsOneUndoableEntry(folder);
  reset();
  writeJson(folder + "/intake-probes.json", probes);
  probes.insert("import_dialogs", importNoDialog(folder, probes));
  writeJson(folder + "/intake-probes.json", probes);
}
