#include "tests/mcp_live_fx_test.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMainWindow>
#include <QSaveFile>
#include <QTimer>

#include <algorithm>
#include <iostream>
#include <memory>
#include <set>
#include <stdexcept>

#include "automation.h"
#include "automation_fx.h"
#include "automation_fx_profile.h"
#include "automation_fx_profile_types.h"
#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_domains.h"
#include "automation_live_fx.h"
#include "automation_live_history.h"
#include "nativeuiintegrationtest.h"
#include "tapp.h"
#include "tconst.h"
#include "tdoubleparam.h"
#include "tests/mcp_live_sheet_fixture.h"
#include "tfx.h"
#include "tfxattributes.h"
#include "tparamcontainer.h"
#include "tundo.h"
#include "tzeraryfx.h"
#include "toonz/childstack.h"
#include "toonz/doubleparamcmd.h"
#include "toonz/fxcommand.h"
#include "toonz/fxdag.h"
#include "toonz/preferences.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/tfxhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshzeraryfxcolumn.h"
#include "toonz/tstageobject.h"

// Every case builds the same small graph in a new scene (inspection is
// limited to 256 parameters, so scenes stay small):
//   Card   colorCardFx generator column 0, 8 rows, not terminal
//   Blur   STD_blurFx, Source <- Card, terminal
//   Glow   STD_glowFx, unconnected, not terminal
// plus what a case adds. Each three-route case saves the scene before the
// edit and after the live tool and the editor's own command; the oracle
// script applies the detached tool to the before scene and compares the
// three saved scenes by digest (R-T4).

namespace {

using GroundzeroAutomation::Error;
namespace Live = GroundzeroAutomation::Live;

const QString instance = "00000000-0000-4000-8000-0000000000f1";
const QString caller   = "00000000-0000-4000-8000-0000000000f2";

void require(bool condition, const QString& message) {
  if (!condition) throw std::runtime_error(message.toStdString());
}

QString operation(int value) {
  return "00000000-0000-4000-8000-" +
         QString::number(value, 16).rightJustified(12, '0');
}

QString folder(const QString& relative) {
  return QDir::current().filePath("mcp-live-fx/" + relative);
}

ToonzScene* scene() { return TApp::instance()->getCurrentScene()->getScene(); }

TXsheet* root() { return scene()->getTopXsheet(); }

FxDag* graph() { return root()->getFxDag(); }

struct History final {
  int index = 0, count = 0;
  bool operator==(const History& other) const {
    return index == other.index && count == other.count;
  }
};

History history() {
  auto* manager = TUndoManager::manager();
  return {manager->getCurrentHistoryIndex(), manager->getHistoryCount()};
}

void writeJson(const QString& path, const QJsonObject& value) {
  QSaveFile file(path);
  const QByteArray bytes = QJsonDocument(value).toJson(QJsonDocument::Indented);
  require(file.open(QIODevice::WriteOnly) &&
              file.write(bytes) == bytes.size() && file.commit(),
          "Cannot write live FX evidence: " + path);
}

QString savedDigest() {
  const QString path = folder("digest.tnz");
  scene()->saveCopy(TFilePath(path.toStdWString()));
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "The saved FX scene is missing");
  return QString::fromLatin1(
      QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256)
          .toHex());
}

// --- Fixture ---------------------------------------------------------------

TFx* findFx(const std::wstring& name) {
  std::set<TFx*> members;
  graph()->getInternalFxs()->getFxs(members);
  for (int index = 0; index < graph()->getOutputFxCount(); ++index)
    members.insert(graph()->getOutputFx(index));
  for (int index = 0; index < root()->getColumnCount(); ++index)
    if (root()->getColumn(index) && root()->getColumn(index)->getFx())
      members.insert(root()->getColumn(index)->getFx());
  for (TFx* fx : members) {
    TFx* native = GroundzeroAutomation::automationParameterFx(fx);
    if (native->getName() == name) return fx;
  }
  throw std::runtime_error("The FX fixture node is missing");
}

TFx* addEffect(const QString& type, const std::wstring& name) {
  TFxP fx = GroundzeroAutomation::makeAutomationEffect(type);
  fx->setName(name);
  graph()->assignUniqueId(fx.getPointer());
  graph()->getInternalFxs()->addFx(fx.getPointer());
  return fx.getPointer();
}

TFx* addGenerator(const QString& type, const std::wstring& name, int rows) {
  TFxP fx = GroundzeroAutomation::makeAutomationEffect(type);
  fx->setName(name);
  auto* column = new TXshZeraryFxColumn(rows);
  column->getZeraryColumnFx()->setZeraryFx(fx.getPointer());
  root()->insertColumn(root()->getFirstFreeColumnIndex(), column);
  graph()->assignUniqueId(fx.getPointer());
  root()->updateFrameCount();
  return column->getZeraryColumnFx();
}

void port(TFx* destination, const char* name, TFx* source) {
  TFx* owner = GroundzeroAutomation::automationParameterFx(destination);
  require(owner->getInputPort(name) != nullptr, "A fixture port is missing");
  owner->getInputPort(name)->setFx(source);
}

void settle() {
  TUndoManager::manager()->reset();
  TApp::instance()->getCurrentScene()->setDirtyFlag(false);
}

using Extra = std::function<void()>;

// A new scene with the shared graph, then extra; history reset, clean.
void buildFixture(const Extra& extra = {}) {
  QString error;
  require(resetNativeUiIntegrationScene(&error), error);
  TFx* card = addGenerator("colorCardFx", L"Card", 8);
  TFx* blur = addEffect("STD_blurFx", L"Blur");
  addEffect("STD_glowFx", L"Glow");
  port(blur, "Source", card);
  graph()->removeFromXsheet(card);
  graph()->addToXsheet(blur);
  if (extra) extra();
  settle();
}

void addTwin() {
  TFx* twin = addEffect("STD_blurFx", L"Blur twin");
  twin->linkParams(findFx(L"Blur"));
}

void addOutput() {
  std::unique_ptr<TPersist> created(TPersist::create("Toonz_outputFx"));
  auto* output = dynamic_cast<TOutputFx*>(created.get());
  require(output != nullptr, "The native output factory is unavailable");
  created.release();
  output->setName(L"Second output");
  graph()->assignUniqueId(output);
  graph()->addOutputFx(output);
}

// --- Live session ----------------------------------------------------------

class Session final {
public:
  Session() : m_state(Live::createSceneState(instance)) {
    Live::setCaller(*m_state, caller);
  }
  Live::SceneState& state() { return *m_state; }
  QString epoch() {
    return Live::refreshScene(*m_state).value("scene_epoch").toString();
  }
  QJsonObject inspect() {
    return Live::inspectScene(*m_state, {{"scene_epoch", epoch()}});
  }
  QString fx(const QString& name) {
    for (const QJsonValue& item : inspect().value("fx").toArray())
      if (item.toObject().value("name") == name)
        return item.toObject().value("fx_id").toString();
    throw std::runtime_error("The live FX fixture node is not inspected");
  }
  QJsonObject params(const QJsonObject& fields) {
    QJsonObject result             = fields;
    const QJsonObject snapshot     = inspect();
    result["instance_id"]          = instance;
    result["scene_epoch"]          = snapshot.value("scene_epoch");
    result["operation_id"]         = operation(++m_operations);
    result["expected_fingerprint"] = snapshot.value("document_fingerprint");
    return result;
  }
  // A write through the domain seam the service uses, its receipt bounded.
  QJsonObject run(const QString& method, const QJsonObject& params) {
    const QJsonObject result = Live::runFxTool(*m_state, method, params);
    require(QJsonDocument(result).toJson(QJsonDocument::Compact).size() <= 3800,
            method + " returned a receipt over the 4096-byte bound");
    return result;
  }
  QJsonObject write(const QString& method, const QJsonObject& fields) {
    return run(method, params(fields));
  }
  // The refusal of a write that changes nothing: history, saved scene and
  // dirty flag stay as they were.
  Error refused(const QString& method, const QJsonObject& params) {
    const History before = history();
    const QString digest = savedDigest();
    const bool dirty     = TApp::instance()->getCurrentScene()->getDirtyFlag();
    try {
      Live::runFxTool(*m_state, method, params);
    } catch (const Error& error) {
      require(history() == before && savedDigest() == digest &&
                  TApp::instance()->getCurrentScene()->getDirtyFlag() == dirty,
              method + " was refused but changed the scene or the history");
      return error;
    }
    throw std::runtime_error((method + " was not refused").toStdString());
  }

private:
  std::shared_ptr<Live::SceneState> m_state;
  int m_operations = 0;
};

// Change signals of the editor's own handles (R-C4, P-LF-1).
class Spy final : public QObject {
public:
  Spy() {
    auto* app = TApp::instance();
    count(app->getCurrentXsheet(), &TXsheetHandle::xsheetChanged, "xsheet");
    count(app->getCurrentXsheet(), &TXsheetHandle::xsheetSwitched,
          "xsheet_switched");
    count(app->getCurrentFx(), &TFxHandle::fxChanged, "fx");
    count(app->getCurrentFx(), &TFxHandle::fxSwitched, "fx_switched");
    count(app->getCurrentScene(), &TSceneHandle::sceneChanged, "scene");
  }
  QJsonObject take() {
    const QJsonObject result = m_counts;
    for (const QString& key : m_counts.keys()) m_counts[key] = 0;
    return result;
  }

private:
  template <typename Sender, typename Signal>
  void count(Sender* sender, Signal signal, const QString& name) {
    m_counts[name] = 0;
    connect(sender, signal, this,
            [this, name]() { m_counts[name] = m_counts[name].toInt() + 1; });
  }
  QJsonObject m_counts;
};

// --- Three-route cases (R-T4) ----------------------------------------------

struct Case final {
  QString name;
  Extra extra;
  QString method;
  // The live fields, with handles from the session.
  std::function<QJsonObject(Session&)> fields;
  QString detached;
  QJsonObject input;
  // The editor's own command on the same fixture; null for live only.
  std::function<void()> editor;
};

QJsonObject fxRef(const QString& name) { return {{"$fx", name}}; }

void saveRoute(const QString& folderName, const QString& route) {
  scene()->saveCopy(TFilePath(
      (folder("fx-oracle/" + folderName + "/scenes/" + route + ".tnz"))
          .toStdWString()));
}

void requireOneEntry(const QJsonObject& result, const History& before,
                     const QString& name) {
  const QJsonObject entry = result.value("history").toObject();
  require(result.value("changed") == true &&
              entry.value("entries_added") == 1 &&
              entry.value("index_before") == before.index &&
              entry.value("index_after") == before.index + 1 &&
              history().index == before.index + 1 &&
              history().count == entry.value("count_after").toInt(),
          name + ": the live edit is not exactly one history entry");
}

// Undo restores the saved scene before, Redo the one after; returns the
// signals each fired.
QJsonObject undoRedo(const QString& before, const QString& after, Spy& spy,
                     const QString& name) {
  TUndoManager::manager()->undo();
  const QJsonObject undo = spy.take();
  require(savedDigest() == before, name + ": Undo did not restore the scene");
  TUndoManager::manager()->redo();
  const QJsonObject redo = spy.take();
  require(savedDigest() == after, name + ": Redo did not reapply the edit");
  return {{"undo", undo}, {"redo", redo}};
}

void progress(const QString& name) {
  std::cout << "mcp-live-fx: " << name.toStdString() << std::endl;
}

QJsonObject runCase(const Case& entry) {
  progress(entry.name);
  buildFixture(entry.extra);
  require(QDir().mkpath(folder("fx-oracle/" + entry.name + "/scenes")),
          "Cannot create an FX oracle case folder");
  saveRoute(entry.name, "before");
  const QString before = savedDigest();
  Session session;
  const QJsonObject params = session.params(entry.fields(session));
  // The person's own context, which no live edit reads or moves (R-X1, R-X2).
  TApp::instance()->getCurrentFx()->setFx(findFx(L"Glow"));
  TApp::instance()->getCurrentFrame()->setFrame(3);
  TFx* current        = TApp::instance()->getCurrentFx()->getFx();
  const History start = history();
  Spy spy;
  const QJsonObject result = session.run(entry.method, params);
  const QJsonObject done   = spy.take();
  const int events         = Live::eventsDuringLastCommit();
  requireOneEntry(result, start, entry.name);
  saveRoute(entry.name, "live");
  const QString after     = savedDigest();
  const QJsonObject steps = undoRedo(before, after, spy, entry.name);
  require(TApp::instance()->getCurrentFx()->getFx() == current &&
              TApp::instance()->getCurrentFrame()->getFrame() == 3,
          entry.name + ": the edit moved the person's current FX or frame");
  TApp::instance()->getCurrentFx()->setFx(nullptr);
  QJsonArray routes{"live"};
  if (entry.editor) {
    buildFixture(entry.extra);
    entry.editor();
    saveRoute(entry.name, "editor");
    routes.append("editor");
  }
  writeJson(
      folder("fx-oracle/" + entry.name + "/case.json"),
      {{"tool", entry.detached}, {"input", entry.input}, {"routes", routes}});
  return {{"case", entry.name},
          {"tool", entry.method},
          {"signals_do", done},
          {"signals_undo", steps.value("undo")},
          {"signals_redo", steps.value("redo")},
          {"events_during_commit", events},
          {"receipt_bytes",
           QJsonDocument(result).toJson(QJsonDocument::Compact).size()},
          {"graph_delta_entries",
           result.value("graph_delta").toObject().value("total_entries")}};
}

TXsheetHandle* personSheet() { return TApp::instance()->getCurrentXsheet(); }
TFxHandle* personFx() { return TApp::instance()->getCurrentFx(); }

int portOf(TFx* fx, const char* name) {
  TFx* owner = GroundzeroAutomation::automationParameterFx(fx);
  for (int index = 0; index < owner->getInputPortCount(); ++index)
    if (owner->getInputPortName(index) == name) return index;
  throw std::runtime_error("A fixture port index is missing");
}

TDoubleParam* blurValue() {
  return dynamic_cast<TDoubleParam*>(
      GroundzeroAutomation::automationParameterFx(findFx(L"Blur"))
          ->getParams()
          ->getParam("value"));
}

void setKeyPreferences(int type, int step) {
  Preferences::instance()->setValue(keyframeType, type);
  Preferences::instance()->setValue(animationStep, step);
}

std::vector<Case> parameterCases() {
  return {
      {"parameter-set",
       {},
       "live.fx.parameter.set",
       [](Session& s) {
         return QJsonObject{
             {"fx_id", s.fx("Blur")}, {"parameter", "value"}, {"value", 5}};
       },
       "fx.parameter.set",
       {{"fx_id", fxRef("Blur")}, {"parameter", "value"}, {"value", 5}},
       []() { blurValue()->setDefaultValue(5); }},
      {"parameter-set-key",
       {},
       "live.fx.parameter.set_key",
       [](Session& s) {
         return QJsonObject{{"fx_id", s.fx("Blur")},
                            {"parameter", "value"},
                            {"value", 10},
                            {"frame", 4}};
       },
       "fx.parameter.set_key",
       {{"fx_id", fxRef("Blur")},
        {"parameter", "value"},
        {"value", 10},
        {"frame", 4}},
       []() {
         setKeyPreferences(2, 1);
         KeyframeSetter::setValue(blurValue(), 4, 10);
       }},
      {"parameter-set-linked",
       addTwin,
       "live.fx.parameter.set",
       [](Session& s) {
         return QJsonObject{{"fx_id", s.fx("Blur twin")},
                            {"parameter", "value"},
                            {"value", 7}};
       },
       "fx.parameter.set",
       {{"fx_id", fxRef("Blur twin")}, {"parameter", "value"}, {"value", 7}},
       []() { blurValue()->setDefaultValue(7); }}};
}

std::vector<Case> wiringCases() {
  return {{"connect-keeps-terminal",
           {},
           "live.fx.connect",
           [](Session& s) {
             return QJsonObject{{"fx_id", s.fx("Glow")},
                                {"port", "Source"},
                                {"source_fx_id", s.fx("Blur")}};
           },
           "fx.connect",
           {{"fx_id", fxRef("Glow")},
            {"port", "Source"},
            {"source_fx_id", fxRef("Blur")}},
           []() {
             TFx* blur = findFx(L"Blur");
             TFxCommand::setParent(blur, findFx(L"Glow"),
                                   portOf(findFx(L"Glow"), "Source"),
                                   personSheet());
             TFxCommand::connectNodesToXsheet({TFxP(blur)}, personSheet());
           }},
          {"connect-plain",
           {},
           "live.fx.connect",
           [](Session& s) {
             return QJsonObject{{"fx_id", s.fx("Glow")},
                                {"port", "Light"},
                                {"source_fx_id", s.fx("Card")}};
           },
           "fx.connect",
           {{"fx_id", fxRef("Glow")},
            {"port", "Light"},
            {"source_fx_id", fxRef("Card")}},
           []() {
             TFxCommand::setParent(findFx(L"Card"), findFx(L"Glow"),
                                   portOf(findFx(L"Glow"), "Light"),
                                   personSheet());
           }},
          {"disconnect",
           {},
           "live.fx.disconnect",
           [](Session& s) {
             return QJsonObject{{"fx_id", s.fx("Blur")}, {"port", "Source"}};
           },
           "fx.disconnect",
           {{"fx_id", fxRef("Blur")}, {"port", "Source"}},
           []() {
             TFxCommand::deleteSelection(
                 {},
                 {TFxCommand::Link(findFx(L"Card"), findFx(L"Blur"),
                                   portOf(findFx(L"Blur"), "Source"))},
                 {}, personSheet(), personFx());
           }},
          {"terminal-on",
           {},
           "live.fx.terminal.set",
           [](Session& s) {
             return QJsonObject{{"fx_id", s.fx("Glow")}, {"enabled", true}};
           },
           "fx.terminal.set",
           {{"fx_id", fxRef("Glow")}, {"enabled", true}},
           []() {
             TFxCommand::connectNodesToXsheet({TFxP(findFx(L"Glow"))},
                                              personSheet());
           }},
          {"terminal-off",
           {},
           "live.fx.terminal.set",
           [](Session& s) {
             return QJsonObject{{"fx_id", s.fx("Blur")}, {"enabled", false}};
           },
           "fx.terminal.set",
           {{"fx_id", fxRef("Blur")}, {"enabled", false}},
           []() {
             TFxCommand::disconnectNodesFromXsheet({TFxP(findFx(L"Blur"))},
                                                   personSheet());
           }}};
}

void pasteNew(const QString& type, const std::wstring& name, int frames) {
  TFxP effect = GroundzeroAutomation::makeAutomationEffect(type);
  effect->setName(name);
  TFxCommand::pasteFxs({effect}, {{effect.getPointer(), frames}}, {},
                       TConst::nowhere, personSheet(), personFx());
}

void deleteByHand(const std::wstring& name) {
  TFx* fx    = findFx(name);
  TFx* owner = GroundzeroAutomation::automationParameterFx(fx);
  std::list<TFxCommand::Link> links;
  for (int index = 0; index < owner->getInputPortCount(); ++index)
    if (TFx* source = owner->getInputPort(index)->getFx())
      links.push_back(TFxCommand::Link(source, fx, index));
  if (!links.empty())
    TFxCommand::deleteSelection({}, links, {}, personSheet(), personFx());
  TFxCommand::deleteSelection({TFxP(fx)}, {}, {}, personSheet(), personFx());
}

std::vector<Case> graphCases() {
  const auto chain = []() { port(findFx(L"Glow"), "Source", findFx(L"Blur")); };
  return {
      {"create-effect",
       {},
       "live.fx.create",
       [](Session&) {
         return QJsonObject{{"type", "STD_glowFx"}, {"name", "Created glow"}};
       },
       "fx.create",
       {{"type", "STD_glowFx"}, {"name", "Created glow"}},
       []() { pasteNew("STD_glowFx", L"Created glow", 1); }},
      {"create-generator",
       {},
       "live.fx.create",
       [](Session&) {
         return QJsonObject{{"type", "colorCardFx"},
                            {"name", "Created card"},
                            {"frame_count", 7}};
       },
       "fx.create",
       {{"type", "colorCardFx"}, {"name", "Created card"}, {"frame_count", 7}},
       []() { pasteNew("colorCardFx", L"Created card", 7); }},
      {"delete-no-bridge",
       chain,
       "live.fx.delete",
       [](Session& s) { return QJsonObject{{"fx_id", s.fx("Blur")}}; },
       "fx.delete",
       {{"fx_id", fxRef("Blur")}},
       []() { deleteByHand(L"Blur"); }},
      {"delete-generator",
       {},
       "live.fx.delete",
       [](Session& s) { return QJsonObject{{"fx_id", s.fx("Card")}}; },
       "fx.delete",
       {{"fx_id", fxRef("Card")}},
       []() { deleteByHand(L"Card"); }},
      {"output-select",
       addOutput,
       "live.fx.output.select",
       [](Session& s) { return QJsonObject{{"fx_id", s.fx("Second output")}}; },
       "fx.output.select",
       {{"fx_id", fxRef("Second output")}},
       []() {
         TFxCommand::makeOutputFxCurrent(findFx(L"Second output"),
                                         personSheet());
       }},
      {"link-remove",
       addTwin,
       "live.fx.link.remove",
       [](Session& s) { return QJsonObject{{"fx_id", s.fx("Blur twin")}}; },
       "fx.link.remove",
       {{"fx_id", fxRef("Blur twin")}},
       []() {
         TFxCommand::unlinkFx(findFx(L"Blur twin"), personFx(), personSheet());
       }}};
}

// createEachAdmittedType: every profile type the table marks live through the
// live tool, compared with fx.create by the oracle (P-LF-6, D-LF-4).
std::vector<Case> profileCases() {
  std::vector<Case> result;
  for (const QString& type : GroundzeroAutomation::automationFxProfileTypes()) {
    if (!GroundzeroAutomation::isAutomationFxTypeAvailable(type) ||
        !GroundzeroAutomation::automationFxTypeLive(type.toStdString()))
      continue;
    const QJsonObject input{{"type", type}, {"frame_count", 5}};
    result.push_back({"create-type-" + type,
                      {},
                      "live.fx.create",
                      [input](Session&) { return input; },
                      "fx.create",
                      input,
                      {}});
  }
  return result;
}

// --- Refusals and lifecycle ------------------------------------------------

QJsonObject connectPlain(Session& session) {
  return session.params({{"fx_id", session.fx("Glow")},
                         {"port", "Light"},
                         {"source_fx_id", session.fx("Card")}});
}

void requireCode(const Error& error, const QString& code, const QString& what) {
  require(error.code == code, what + ": expected " + code + ", got " +
                                  error.code + " (" + error.message + ")");
}

QJsonObject noChange() {
  buildFixture();
  Session session;
  const History before = history();
  const QJsonObject result =
      session.write("live.fx.connect", {{"fx_id", session.fx("Blur")},
                                        {"port", "Source"},
                                        {"source_fx_id", session.fx("Card")}});
  require(result.value("changed") == false && history() == before &&
              result.value("history").toObject().value("entries_added") == 0,
          "A no-change connect added a history entry");
  return {{"case", "no_change"}, {"passed", true}};
}

// A person's edit, then their Undo, then the agent's edit read before both:
// stale_target, nothing changed, and the person's Redo is kept.
QJsonObject staleAfterPersonEdit() {
  buildFixture();
  Session session;
  const QJsonObject params = connectPlain(session);
  TFxCommand::renameFx(findFx(L"Glow"), L"Renamed glow", personSheet());
  TUndoManager::manager()->undo();
  const Error error = session.refused("live.fx.connect", params);
  requireCode(error, "stale_target", "stale connect");
  require(TUndoManager::manager()->redo() && findFx(L"Renamed glow") != nullptr,
          "A refused stale edit discarded the person's Redo");
  return {{"case", "stale"}, {"reason", error.details.value("reason")}};
}

QJsonObject lockedCurve() {
  buildFixture();
  Session session;
  blurValue()->setEditorLocked(true);
  const Error error = session.refused(
      "live.fx.parameter.set", session.params({{"fx_id", session.fx("Blur")},
                                               {"parameter", "value"},
                                               {"value", 3}}));
  blurValue()->setEditorLocked(false);
  requireCode(error, "locked", "locked curve");
  require(error.details.value("reason") == "curve_locked",
          "A locked curve was refused without reason curve_locked");
  return {{"case", "curve_locked"}, {"passed", true}};
}

QJsonObject lockedColumn() {
  buildFixture();
  Session session;
  auto* card = dynamic_cast<TColumnFx*>(findFx(L"Card"));
  card->getXshColumn()->lock(true);
  const Error error =
      session.refused("live.fx.parameter.set",
                      session.params({{"fx_id", session.fx("Card")},
                                      {"parameter", "color"},
                                      {"value", QJsonArray{255, 0, 0, 255}}}));
  card->getXshColumn()->lock(false);
  requireCode(error, "locked", "locked column");
  return {{"case", "column_locked"}, {"passed", true}};
}

// An empty column with its own object, name and key, after the graph's
// columns: where fx.create keeps a column a caller made (W6L-1). Returns its
// index.
int addKeptColumn() {
  const int kept = root()->getColumnCount();
  root()->insertColumn(kept, new TXshLevelColumn());
  TStageObject* object = root()->getStageObject(TStageObjectId::ColumnId(kept));
  object->setName("Kept");
  object->getParam(TStageObject::T_X)->setValue(0, 3);
  return kept;
}

// W8-13: a step after the native change of a live generator create or output
// select fails before its entry exists: the sheet is restored, no entry is
// added, the mutation is not marked started, and the same edit then adds one
// entry that one Undo takes back.
QJsonObject faultedEditIsRestored(const QString& name,
                                  const Extra& fixture = {}) {
  const std::vector<Case> all = graphCases();
  const auto found =
      std::find_if(all.begin(), all.end(),
                   [&](const Case& item) { return item.name == name; });
  require(found != all.end(), "The restored FX case is missing: " + name);
  buildFixture(fixture ? fixture : found->extra);
  Session session;
  const QString before     = savedDigest();
  const History at         = history();
  const QJsonObject params = session.params(found->fields(session));
  Live::resetMutationStarted(session.state());
  Live::setLiveCommitFault("fx", Live::LiveFaultStage::BeforeEntry);
  QString code;
  QJsonObject details;
  try {
    session.run(found->method, params);
  } catch (const Error& error) {
    code    = error.code;
    details = error.details;
  }
  Live::setLiveCommitFault({});
  require(code == "native_error" && details.value("restored").toBool() &&
              details.value("history").toObject().value("entries_added") == 0 &&
              !Live::mutationStarted(session.state()),
          name + ": a failure before the entry was not a restored edit");
  require(savedDigest() == before && history() == at,
          name +
              ": a failure before the entry left the change or moved the "
              "history");
  session.write(found->method, found->fields(session));
  require(history().index == at.index + 1 && savedDigest() != before,
          name + ": the edit did not add one entry once the fault was gone");
  TUndoManager::manager()->undo();
  require(savedDigest() == before,
          name + ": one Undo did not give back the sheet");
  return {{"case", "restored_" + name}, {"passed", true}};
}

// Only a generator that goes one slot on, after an empty column the agent
// made (W6L-1), is placed by a live-owned undo that changeOrRestore can run
// back; a generator at the paste's own slot goes through the editor's paste
// as one block, which has no entry-less window to restore from. So the
// restored generator create starts from a sheet with that empty column.
QJsonObject faultedGeneratorIsRestored() {
  return faultedEditIsRestored("create-generator", []() { addKeptColumn(); });
}

QJsonObject faultedOutputIsRestored() {
  return faultedEditIsRestored("output-select");
}

// D-LF-17: a route that adds nothing is a refusal, never a success.
QJsonObject silentRefusal() {
  buildFixture();
  Session session;
  const QJsonObject params = connectPlain(session);
  Live::setLiveFxFault("fx-route-noop");
  const Error error = session.refused("live.fx.connect", params);
  Live::setLiveFxFault({});
  requireCode(error, "native_error", "silent refusal");
  require(error.details.value("reason") == "silent_refusal" &&
              error.details.value("changed") == false &&
              !Live::mutationStarted(session.state()),
          "A silent native refusal was not reported as one");
  return {{"case", "silent_refusal"}, {"passed", true}};
}

// R-U6 compound rule: a composed edit failing after its first route keeps
// the block, reports its history and marks the mutation started.
QJsonObject secondRouteThrows() {
  buildFixture();
  const QString before = savedDigest();
  Session session;
  const QJsonObject params =
      session.params({{"fx_id", session.fx("Glow")},
                      {"port", "Source"},
                      {"source_fx_id", session.fx("Blur")}});
  Live::setLiveFxFault("fx-second-route-throws");
  QJsonObject details;
  try {
    session.run("live.fx.connect", params);
  } catch (const Error& error) {
    details = error.details;
  }
  Live::setLiveFxFault({});
  require(details.value("history").toObject().value("entries_added") == 1 &&
              Live::mutationStarted(session.state()),
          "A composed edit that failed after its first route hid the change");
  TUndoManager::manager()->undo();
  require(savedDigest() == before, "Undo of a partial composed edit failed");
  return {{"case", "second_route_throws"}, {"passed", true}};
}

// R-U6: the agent's own undo and redo of an FX entry.
QJsonObject agentUndo() {
  buildFixture();
  const QString before = savedDigest();
  Session session;
  const QJsonObject result =
      session.run("live.fx.connect", connectPlain(session));
  const QString after = savedDigest();
  const QString entry =
      result.value("history").toObject().value("entry_id").toString();
  for (const bool redo : {false, true}) {
    const QString token = Live::refreshScene(session.state())
                              .value("history")
                              .toObject()
                              .value("token")
                              .toString();
    Live::historyStep(session.state(),
                      {{"instance_id", instance},
                       {"scene_epoch", session.epoch()},
                       {"operation_id", operation(900 + redo)},
                       {"entry_id", entry},
                       {"history_token", token}},
                      redo);
    require(savedDigest() == (redo ? after : before),
            "The agent's undo or redo of an FX entry did not apply it");
  }
  return {{"case", "agent_undo"}, {"passed", true}};
}

QJsonObject sceneSwitch() {
  buildFixture();
  Session session;
  const QJsonObject params = connectPlain(session);
  QString error;
  require(resetNativeUiIntegrationScene(&error), error);
  try {
    session.run("live.fx.connect", params);
  } catch (const Error& refusal) {
    requireCode(refusal, "scene_changed", "scene switch");
    return {{"case", "scene_switch"}, {"passed", true}};
  }
  throw std::runtime_error("An FX edit after a scene switch was applied");
}

QJsonObject targetDeleted() {
  buildFixture();
  Session session;
  const QJsonObject params = connectPlain(session);
  graph()->getInternalFxs()->removeFx(findFx(L"Glow"));
  try {
    session.run("live.fx.connect", params);
  } catch (const Error& refusal) {
    requireCode(refusal, "target_deleted", "removed effect");
    return {{"case", "target_deleted"}, {"passed", true}};
  }
  throw std::runtime_error("An FX edit of a removed effect was applied");
}

QJsonObject outputRefusals() {
  buildFixture(addOutput);
  Session session;
  requireCode(
      session.refused("live.fx.create", session.params({{"type", "output"}})),
      "unsupported_target", "output creation");
  QString id;
  for (const QJsonValue& item : session.inspect().value("fx").toArray())
    if (item.toObject().value("current_output") == true)
      id = item.toObject().value("fx_id").toString();
  const Error error =
      session.refused("live.fx.delete", session.params({{"fx_id", id}}));
  requireCode(error, "unsupported_target", "current output deletion");
  require(error.details.value("reason") == "current_output",
          "The current output deletion was refused without its reason");
  return {{"case", "output_refusals"}, {"passed", true}};
}

// The first admitted seeded type the table does not mark live, or null.
const GroundzeroAutomation::AutomationFxTypeProfile* seededNotLive() {
  for (const auto* row : GroundzeroAutomation::automationFxTypeProfiles())
    if (!row->live && !row->seeds.empty()) return row;
  return nullptr;
}

void requireNotLive(const Error& error, const QString& type,
                    const QString& what) {
  requireCode(error, "unsupported_target", what);
  require(error.details.value("reason") == "type_not_live" &&
              error.details.value("type") == type,
          what + " was refused without its reason");
}

// Every admitted type the table does not mark live is refused by name, and
// the refusal changes nothing (rule 16 of the W7 file map): creation of
// each, and a parameter write and key on a node of one placed natively.
QJsonObject typesNotLive() {
  const auto* seeded = seededNotLive();
  buildFixture([seeded]() {
    if (!seeded) return;
    TFxP probe = GroundzeroAutomation::makeAutomationEffect(seeded->type);
    if (dynamic_cast<TZeraryFx*>(probe.getPointer()))
      addGenerator(seeded->type, L"Not live", 8);
    else
      addEffect(seeded->type, L"Not live");
  });
  Session session;
  QJsonArray refused;
  for (const QString& type : GroundzeroAutomation::automationFxProfileTypes()) {
    if (GroundzeroAutomation::automationFxTypeLive(type.toStdString()))
      continue;
    const History before = history();
    requireNotLive(
        session.refused("live.fx.create", session.params({{"type", type}})),
        type, "creation of " + type);
    require(history() == before, "A refused live creation changed the history");
    refused.append(type);
  }
  if (seeded) {
    const History before = history();
    const QJsonObject edit{{"fx_id", session.fx("Not live")},
                           {"parameter", seeded->seeds.front()},
                           {"value", 2}};
    requireNotLive(
        session.refused("live.fx.parameter.set", session.params(edit)),
        seeded->type, "a parameter write");
    QJsonObject key = edit;
    key["frame"]    = 3;
    requireNotLive(
        session.refused("live.fx.parameter.set_key", session.params(key)),
        seeded->type, "a parameter key");
    require(history() == before, "A refused live parameter write changed it");
  }
  return {
      {"case", "types_not_live"},
      {"refused", refused},
      {"parameter_refused", seeded ? QJsonValue(seeded->type) : QJsonValue()}};
}

QJsonObject generatorUnlink() {
  buildFixture([]() {
    TFx* other = addGenerator("colorCardFx", L"Card twin", 8);
    GroundzeroAutomation::automationParameterFx(other)->linkParams(
        GroundzeroAutomation::automationParameterFx(findFx(L"Card")));
  });
  Session session;
  const Error error =
      session.refused("live.fx.link.remove",
                      session.params({{"fx_id", session.fx("Card twin")}}));
  requireCode(error, "unsupported_target", "generator unlink");
  return {{"case", "generator_unlink"},
          {"reason", error.details.value("reason")}};
}

// W6L-1: a generator goes after an empty column the agent made, where
// fx.create puts it (automationGeneratorColumnIndex), instead of in its place
// as the editor's paste would: the column keeps its object, name and keys,
// the generator is off the Xsheet, and Undo and Redo step it exactly. (No
// saved-scene oracle route: a scene file drops a trailing empty column, so
// the detached tool cannot start from the same scene; both tools place by
// the same function.)
QJsonObject generatorKeepsEmptyColumn() {
  int kept = -1;
  buildFixture([&kept]() { kept = addKeptColumn(); });
  TXshColumn* column    = root()->getColumn(kept);
  const auto keptIntact = [&]() {
    TStageObject* object =
        root()->getStageObject(TStageObjectId::ColumnId(kept));
    return root()->getColumn(kept) == column && object->getName() == "Kept" &&
           object->getParam(TStageObject::T_X)->getValue(0) == 3;
  };
  const QString before = savedDigest();
  const History start  = history();
  Session session;
  const QJsonObject result = session.write(
      "live.fx.create",
      {{"type", "colorCardFx"}, {"name", "After kept"}, {"frame_count", 4}});
  requireOneEntry(result, start, "generator after an empty column");
  TXshColumn* generator = root()->getColumn(kept + 1);
  require(keptIntact() && generator && generator->getZeraryFxColumn() &&
              GroundzeroAutomation::automationParameterFx(generator->getFx())
                      ->getName() == L"After kept" &&
              !graph()->getTerminalFxs()->containsFx(generator->getFx()),
          "The live generator did not go after the empty column");
  const QString after = savedDigest();
  TUndoManager::manager()->undo();
  require(keptIntact() && root()->getColumnCount() == kept + 1 &&
              savedDigest() == before,
          "Undo of the live generator did not restore the sheet");
  TUndoManager::manager()->redo();
  require(keptIntact() && root()->getColumn(kept + 1) == generator &&
              savedDigest() == after,
          "Redo of the live generator did not place it again");
  return {{"case", "generator_keeps_empty_column"},
          {"generator_column", kept + 1}};
}

// setKeyIgnoresPreferences: the key is linear with step 1 whatever the
// editor's keyframe type and step preferences are.
QJsonObject keyIgnoresPreferences() {
  QStringList digests;
  // One fixture for both writes: the native writer orders effects by
  // address, so the saved bytes of two fixtures may differ by that alone.
  buildFixture();
  Session session;
  for (const auto& preference : {std::pair<int, int>{2, 1}, {1, 3}}) {
    setKeyPreferences(preference.first, preference.second);
    session.write("live.fx.parameter.set_key", {{"fx_id", session.fx("Blur")},
                                                {"parameter", "value"},
                                                {"value", 10},
                                                {"frame", 4}});
    digests.append(savedDigest());
    TUndoManager::manager()->undo();
  }
  setKeyPreferences(2, 1);
  require(digests[0] == digests[1],
          "A live key changed with the editor's key preferences");
  return {{"case", "key_ignores_preferences"}, {"passed", true}};
}

// --- Probes ----------------------------------------------------------------

// One oracle case of every advertised live FX write.
std::vector<Case> onePerTool() {
  std::vector<Case> result;
  std::set<QString> seen;
  for (const auto& cases :
       {parameterCases(), wiringCases(), graphCases(), profileCases()})
    for (const Case& entry : cases)
      if (seen.insert(entry.method).second) result.push_back(entry);
  for (const QJsonValue& tool : Live::domainCatalog()) {
    const QString name = tool.toObject().value("name").toString();
    require(!name.startsWith("live.fx.") || seen.count(name),
            name + " has no busy case");
  }
  return result;
}

// The reasons of the refusal of entry's write while the gesture is held;
// the same write passes once it is released.
QJsonValue refusedWhileHeld(const LiveSheetTest::FxGesture& gesture,
                            const Case& entry) {
  // The open FX Schematic places the new nodes when the sheet notifies.
  buildFixture([&entry]() {
    if (entry.extra) entry.extra();
    TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
    QApplication::processEvents();
  });
  Session session;
  const QJsonObject params            = session.params(entry.fields(session));
  const std::function<void()> release = gesture.press(findFx(L"Blur"));
  QString failure;
  QJsonValue reasons;
  try {
    const Error error = session.refused(entry.method, params);
    reasons           = error.details.value("reasons");
    if (error.code != "gui_busy") failure = error.code + ": " + error.message;
  } catch (const std::exception& error) {
    failure = QString::fromUtf8(error.what());
  }
  release();
  const QString what = entry.method + " during " + gesture.name;
  require(failure.isEmpty(), what + " was not gui_busy: " + failure);
  require(reasons == QJsonArray{gesture.reason},
          what + " did not name " + gesture.reason);
  session.run(entry.method, session.params(entry.fields(session)));
  return reasons;
}

// M29: with the FX Schematic shown, an effect that has no schematic position
// yet is placed by the schematic when the edit's own notification reaches it,
// inside the commit. Every live FX write still succeeds beside such a node,
// as one history entry: the placement is not a change outside the edit.
QJsonObject schematicPlacementIsNotOutsideChange() {
  QJsonObject tools;
  LiveSheetTest::showFxSchematic();
  for (const Case& entry : onePerTool()) {
    progress("unplaced " + entry.method);
    buildFixture(entry.extra);
    const TPointD placed = findFx(L"Blur")->getAttributes()->getDagNodePos();
    require(placed == TConst::nowhere,
            entry.method + ": the fixture's Blur is placed before the edit");
    Session session;
    const QJsonObject params = session.params(entry.fields(session));
    const History start      = history();
    const QJsonObject result = session.run(entry.method, params);
    requireOneEntry(result, start, entry.method + " beside unplaced nodes");
    tools[entry.method] =
        result.value("history").toObject().value("entries_added");
  }
  LiveSheetTest::closeFxGesturePanels();
  TApp::instance()->getCurrentFx()->setFx(nullptr);
  return {{"case", "schematic_placement"}, {"tools", tools}};
}

// R-O3, D-LF-16: every live FX write waits for a schematic node or link
// drag, an FX Settings slider and a function spreadsheet press, changing
// nothing while the person holds one.
QJsonObject busyGestures() {
  QJsonObject seen;
  for (const LiveSheetTest::FxGesture& gesture : LiveSheetTest::fxGestures()) {
    progress("busy " + gesture.name);
    QJsonObject tools;
    for (const Case& entry : onePerTool())
      tools[entry.method] = refusedWhileHeld(gesture, entry);
    seen[gesture.name] = tools;
  }
  LiveSheetTest::closeFxGesturePanels();
  TApp::instance()->getCurrentFx()->setFx(nullptr);
  return {{"case", "busy_gestures"}, {"refused", seen}};
}

struct SubSheet final {
  int column        = 0;
  ChildStack* stack = nullptr;
  void open() {
    stack  = scene()->getChildStack();
    column = root()->getFirstFreeColumnIndex();
    require(stack->createChild(0, column) != nullptr,
            "The probe sub-xsheet was not made");
    require(stack->openChild(0, column), "The probe sub-xsheet did not open");
    personSheet()->setXsheet(scene()->getXsheet());
  }
  void close() {
    int row = 0, col = 0;
    stack->closeChild(row, col);
    personSheet()->setXsheet(scene()->getXsheet());
  }
};

// Whether Glow is linked to the root sheet's Xsheet node: a terminal link
// lives in a sheet's own graph, so an undo on the wrong sheet misses it.
bool glowTerminal() {
  return graph()->getTerminalFxs()->containsFx(findFx(L"Glow"));
}

QJsonObject glowTerminalOn(Session& session) {
  return session.params({{"fx_id", session.fx("Glow")}, {"enabled", true}});
}

// P-LF-2 (D-LF-6): Undo of an agent entry while the person is inside a
// sub-xsheet, after the live state is gone, and after a scene replacement;
// and the same Undo of the editor's command made with the person's handles.
QJsonObject probeRootHandles() {
  buildFixture();
  Session* session = new Session;
  session->run("live.fx.terminal.set", glowTerminalOn(*session));
  const QJsonObject root{{"terminal_after_edit", glowTerminal()}};
  SubSheet sub;
  sub.open();
  TUndoManager::manager()->undo();
  const bool undone = !glowTerminal();
  TUndoManager::manager()->redo();
  const bool redone = glowTerminal();
  sub.close();
  delete session;
  TUndoManager::manager()->undo();
  const bool afterStop = !glowTerminal();
  TUndoManager::manager()->redo();
  buildFixture();
  TFxCommand::connectNodesToXsheet({TFxP(findFx(L"Glow"))}, personSheet());
  sub.open();
  TUndoManager::manager()->undo();
  const bool personUndone = !glowTerminal();
  sub.close();
  QString error;
  require(resetNativeUiIntegrationScene(&error), error);
  // D-LF-6 (a), adopted after P-LF-2 passed in the real editor.
  require(undone && redone && afterStop,
          "P-LF-2: an agent FX entry did not undo on the root sheet");
  return {{"probe", "P-LF-2"},
          {"sub_xsheet_undo_on_root", undone},
          {"sub_xsheet_redo_on_root", redone},
          {"undo_after_live_state_destroyed", afterStop},
          {"person_handle_undo_on_root", personUndone},
          {"scene_replacement_after_entries", true},
          {"edit", root}};
}

// P-LF-3 (D-LF-11): undoing the deletion of the current output.
QJsonObject probeOutputDeletion() {
  buildFixture(addOutput);
  TFx* second = findFx(L"Second output");
  TFxCommand::makeOutputFxCurrent(second, personSheet());
  TFxCommand::deleteSelection({TFxP(second)}, {}, {}, personSheet(),
                              personFx());
  const bool otherCurrent = graph()->getCurrentOutputFx() != second;
  TUndoManager::manager()->undo();
  const bool restored = graph()->getCurrentOutputFx() == second;
  TUndoManager::manager()->redo();
  TUndoManager::manager()->undo();
  return {{"probe", "P-LF-3"},
          {"another_output_current_after_delete", otherCurrent},
          {"undo_restores_current_output", restored},
          {"decision", restored ? "admit" : "refuse current_output"}};
}

QJsonObject run() {
  require(QDir().mkpath(folder("fx-oracle")), "Cannot create the FX folder");
  QJsonArray routes;
  for (const auto& cases :
       {parameterCases(), wiringCases(), graphCases(), profileCases()})
    for (const Case& entry : cases) routes.append(runCase(entry));
  QJsonArray proofs;
  int index = 0;
  for (const auto& proof :
       {noChange, staleAfterPersonEdit, lockedCurve, lockedColumn,
        silentRefusal, secondRouteThrows, faultedGeneratorIsRestored,
        faultedOutputIsRestored, agentUndo, sceneSwitch, targetDeleted,
        outputRefusals, typesNotLive, generatorUnlink,
        generatorKeepsEmptyColumn, keyIgnoresPreferences,
        schematicPlacementIsNotOutsideChange, busyGestures}) {
    progress(QString("proof %1").arg(++index));
    proofs.append(proof());
  }
  progress("probes");
  const QJsonArray probes{probeRootHandles(), probeOutputDeletion()};
  return {{"routes", routes}, {"proofs", proofs}, {"probes", probes}};
}

}  // namespace

void startMcpLiveFxTest(QMainWindow* window,
                        std::function<void(int)> completed) {
  QTimer::singleShot(0, window, [completed]() {
    QJsonObject evidence{{"status", "failed"}};
    int result = 1;
    try {
      const QJsonObject observed = run();
      for (auto it = observed.begin(); it != observed.end(); ++it)
        evidence.insert(it.key(), it.value());
      evidence["status"] = "passed";
      result             = 0;
    } catch (const std::exception& error) {
      evidence["error"] = QString::fromUtf8(error.what());
      std::cerr << "mcp-live-fx: " << error.what() << std::endl;
    }
    Live::setLiveFxFault({});
    TUndoManager::manager()->reset();
    try {
      writeJson(folder("evidence.json"), evidence);
    } catch (const std::exception& error) {
      std::cerr << "mcp-live-fx: " << error.what() << std::endl;
      result = 1;
    }
    std::cout << "mcp-live-fx: " << (result ? "FAIL" : "PASS") << std::endl;
    completed(result);
  });
}
