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
#include "automation_live_intake.h"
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
    image.setDotsPerMeterY(qRound(dpi / 0.0254));
    const QString name = QString("%1/%2.%3.png")
                             .arg(folder, prefix)
                             .arg(number, 4, 10, QChar('0'));
    require(image.save(name, "PNG"), "Cannot write " + name);
  }
}

TFilePath sequencePath(const QString& folder, const QString& prefix) {
  return TFilePath((folder + "/" + prefix + "..png").toStdWString());
}

// The fixture's own level: loaded and exposed directly, then the history is
// cleared, so the routes under test start from the same scene.
TXshSimpleLevel* loadArtwork(const QString& folder) {
  writePngs(folder, "art", 2, 72);
  TXshLevel* level = scene()->loadLevel(sequencePath(folder, "art"));
  require(level && level->getSimpleLevel(), "The artwork fixture did not load");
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
      : m_folder(folder + "/intake-oracle/" + name) {
    require(QDir().mkpath(m_folder + "/scenes"),
            "Cannot create the intake oracle case");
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
  TXshSimpleLevel* level = loadArtwork(oracle.folder() + "/drawings");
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

// P-LI-1 and P-LI-3: IoCmd::loadResources with every policy explicit, one
// resource, a link to a dotted PNG sequence exposed in a new column at frame
// 0. Records what the path does; the oracle compares the saved scene with
// intake.import's (link, new_column) and reports the difference (D-LI-7).
QJsonObject probeLoadPath(const QString& folder) {
  OracleCase oracle(folder, "load-probe");
  loadArtwork(oracle.folder() + "/drawings");
  writePngs(oracle.folder() + "/src", "seq", 3, 120);
  oracle.save("before");
  TApp::instance()->getCurrentFrame()->setFrame(7);
  TApp::instance()->getCurrentColumn()->setColumnIndex(0);
  const int columns = sheet()->getColumnCount();
  const int levels  = scene()->getLevelSet()->getLevelCount();
  IoCmd::LoadResourceArguments args;
  IoCmd::LoadResourceArguments::ResourceData data(
      sequencePath(oracle.folder() + "/src", "seq"));
  LevelOptions options;
  options.m_dpiPolicy = LevelOptions::DP_CustomDpi;
  options.m_dpi       = 120;
  data.m_options      = options;
  for (int number = 1; number <= 3; ++number)
    data.m_frameIdSet.push_back(TFrameId(number));
  args.resourceDatas = {data};
  args.importPolicy  = IoCmd::LoadResourceArguments::LOAD;
  args.renamePolicy  = IoCmd::LoadResourceArguments::RenamePolicy::NEVER;
  args.convertPolicy = IoCmd::LoadResourceArguments::ConvertPolicy::NEVER;
  args.row0          = 0;
  args.col0          = columns;
  args.expose        = true;
  args.levelName     = L"seq";
  int loaded         = 0;
  QJsonObject facts;
  {
    ModalSpy spy;
    loaded = IoCmd::loadResources(args, false);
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
  writeJson(folder + "/intake-probes.json", probes);
}
