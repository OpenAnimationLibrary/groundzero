#include "tests/mcp_live_session_test.h"

#include <QDir>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaObject>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <stdexcept>
#include <string>
#include <utility>

#include "automation_live.h"
#include "automation_live_core.h"
#include "cellselection.h"
#include "mainwindow.h"
#include "pane.h"
#include "referencepanel.h"
#include "toonz/onionskinmask.h"
#include "toonz/tonionskinmaskhandle.h"
#include "tapp.h"
#include "tundo.h"
#include "toonz/fxdag.h"
#include "toonz/levelset.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/txshcell.h"
#include "toonz/tstageobjectid.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonzqt/tselectionhandle.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tfxhandle.h"
#include "toonz/tobjecthandle.h"
#include "toonz/tstageobjectcmd.h"
#include "toonz/txshlevelhandle.h"

namespace {

using GroundzeroAutomation::Error;
namespace Live = GroundzeroAutomation::Live;

const QString instance = "00000000-0000-4000-8000-0000000000c1";

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

QString operation(int value) {
  return "00000000-0000-4000-8000-" +
         QString::number(value, 16).rightJustified(12, '0');
}

ToonzScene* sceneOf() {
  return TApp::instance()->getCurrentScene()->getScene();
}

TXsheet* sheet() {
  return TApp::instance()->getCurrentScene()->getScene()->getXsheet();
}

// What the document is: history position, generation, dirty flag, digest.
struct Document final {
  int index, count;
  std::uint64_t change;
  bool dirty;
  QString fingerprint;
  bool operator==(const Document& other) const {
    return index == other.index && count == other.count &&
           change == other.change && dirty == other.dirty &&
           fingerprint == other.fingerprint;
  }
};

class Session final {
public:
  Session() : m_state(Live::createSceneState(instance)) {}

  QString epoch() {
    return Live::refreshScene(*m_state).value("scene_epoch").toString();
  }

  QJsonObject get() {
    return Live::sessionGet(*m_state, {{"scene_epoch", epoch()}});
  }

  QJsonObject set(const QString& token, const QJsonObject& fields) {
    QJsonObject params{{"instance_id", instance},
                       {"scene_epoch", epoch()},
                       {"operation_id", operation(++m_operations)},
                       {"expected_session_token", token}};
    for (auto it = fields.begin(); it != fields.end(); ++it)
      params.insert(it.key(), it.value());
    return Live::sessionSet(*m_state, params);
  }

  QString refused(const QString& token, const QJsonObject& fields) {
    const Document before = document();
    try {
      set(token, fields);
    } catch (const Error& error) {
      require(document() == before,
              "A refused session set touched the document");
      return error.code;
    }
    throw std::runtime_error("A session set was not refused");
  }

  Document document() {
    auto* history = TUndoManager::manager();
    epoch();
    return {history->getCurrentHistoryIndex(), history->getHistoryCount(),
            history->changeGeneration(),
            TApp::instance()->getCurrentScene()->getDirtyFlag(),
            Live::documentDigest(*m_state)};
  }

  Live::SceneState& state() { return *m_state; }

private:
  std::shared_ptr<Live::SceneState> m_state;
  int m_operations = 0;
};

TXshLevel* fixtureLevel() {
  auto* levels = TApp::instance()->getCurrentScene()->getScene()->getLevelSet();
  require(levels->getLevelCount() > 0, "The live fixture has no level");
  return levels->getLevel(0);
}

// Two exposed columns, so cells and columns can be selected. Their stage
// objects are left for the editor to create lazily, as a scene can have them
// (P-LC-7: setting the frame or selection must still not move the document).
void addColumns() {
  TXshLevel* level = fixtureLevel();
  for (int column = 0; column < 2; ++column)
    sheet()->setCell(0, column, TXshCell(level, TFrameId(1)));
}

QString columnId(Session& session, int index) {
  session.epoch();
  return Live::columnHandle(session.state(), sheet()->getColumn(index));
}

// DRW-02 #4 (session half), P-LC-7: a read changes nothing.
void readLeavesEverything() {
  Session session;
  const Document before  = session.document();
  const int frame        = TApp::instance()->getCurrentFrame()->getFrame();
  const QJsonObject read = session.get();
  require(read.value("session_token").toString().size() == 64 &&
              read.value("frame") == frame &&
              read.value("frame_type") == "scene",
          "live.session.get did not report the frame and token");
  require(session.document() == before &&
              TApp::instance()->getCurrentFrame()->getFrame() == frame,
          "live.session.get changed the document or the frame");
}

// COV-05 #3 and P-LC-7: frame and selection change; the document does not.
void setFrameAndSelection() {
  Session session;
  const Document before = session.document();
  QJsonObject result    = session.set(
      session.get().value("session_token").toString(), {{"frame", 7}});
  require(TApp::instance()->getCurrentFrame()->getFrame() == 7 &&
              result.value("applied") == QJsonArray{"frame"} &&
              result.value("history_unchanged") == true,
          "live.session.set did not set the frame");
  // A selection is shown in an Xsheet; open one the way the person would.
  session.set(session.get().value("session_token").toString(),
              {{"panels", QJsonObject{{"open", QJsonArray{"Xsheet"}}}}});
  const QJsonObject cells{
      {"kind", "cells"},
      {"column_ids", QJsonArray{columnId(session, 0), columnId(session, 1)}},
      {"rows", QJsonObject{{"first", 0}, {"last", 3}}}};
  session.set(session.get().value("session_token").toString(),
              {{"selection", cells}});
  const QJsonObject read = session.get().value("selection").toObject();
  require(read.value("kind") == "cells" &&
              read.value("column_ids") == cells.value("column_ids") &&
              read.value("rows") == cells.value("rows"),
          "The cell selection set is not the one read back");
  const QJsonObject columns{{"kind", "columns"},
                            {"column_ids", QJsonArray{columnId(session, 1)}}};
  session.set(session.get().value("session_token").toString(),
              {{"selection", columns}});
  require(session.get().value("selection").toObject().value("column_ids") ==
              columns.value("column_ids"),
          "The column selection set is not the one read back");
  session.set(session.get().value("session_token").toString(),
              {{"selection", QJsonObject{{"kind", "none"}}}});
  require(session.get().value("selection").toObject().value("kind") == "none",
          "Clearing the selection left one");
  require(session.document() == before,
          "A session set changed the document, history or dirty flag");
}

// COV-05 F5: a person's newer choice is never overwritten.
void staleSessionToken() {
  Session session;
  const QString token = session.get().value("session_token").toString();
  TApp::instance()->getCurrentFrame()->setFrame(3);
  require(session.refused(token, {{"frame", 9}}) == "session_changed" &&
              TApp::instance()->getCurrentFrame()->getFrame() == 3,
          "A stale session token overwrote the person's frame");
}

// COV-05 F3: a deleted member is reported gone and is never actionable.
void deletedMemberNotActionable() {
  Session session;
  const QString removed = columnId(session, 1);
  sheet()->removeColumn(1);
  const QString token = session.get().value("session_token").toString();
  const QJsonObject columns{{"kind", "columns"},
                            {"column_ids", QJsonArray{removed}}};
  require(session.refused(token, {{"selection", columns}}) == "target_deleted",
          "A deleted column was accepted as a selection member");
  require(session.refused(session.get().value("session_token").toString(),
                          {{"selection", QJsonObject{{"kind", "fx"}}}}) ==
              "unsupported_target",
          "An unsupported selection kind was not refused before any change");
}

// COV-05 #4: a route that needs a selection gets a private one; the person's
// is restored, and a route that touches the person's is refused.
struct ClearSelection final {
  ~ClearSelection() {
    TApp::instance()->getCurrentSelection()->setSelection(nullptr);
  }
};

void temporaryContextRestored() {
  Session session;
  TCellSelection person;
  const ClearSelection clear;
  person.selectCells(0, 0, 2, 0);
  person.makeCurrent();
  const QJsonObject before = session.get().value("selection").toObject();
  TCellSelection temporary;
  bool sawTemporary = false;
  Live::withTemporarySelection(session.state(), &temporary, [&]() {
    sawTemporary =
        TApp::instance()->getCurrentSelection()->getSelection() == &temporary;
  });
  require(sawTemporary, "The route did not run with the private selection");
  require(TApp::instance()->getCurrentSelection()->getSelection() == &person &&
              session.get().value("selection").toObject() == before,
          "The person's selection was not restored after the route");
  try {
    Live::withTemporarySelection(session.state(), &temporary,
                                 [&]() { person.selectCells(0, 0, 0, 0); });
  } catch (const Error& error) {
    require(error.code == "native_error",
            "A changed person selection was refused with another code");
    return;
  }
  throw std::runtime_error(
      "A route that changed the person's selection passed");
}

struct Counter final {
  int count = 0;
  void operator()() { ++count; }
};

// R-X2, R-X5, R-C4: the core's context helpers. A route gets the editor's
// handles and the person's context is put back, followed to where its
// targets are now; a deleted target keeps the editor's fallback and is
// reported; renumbering follows; the notifiers fire once for the current
// scene only.
void editorContextHelpers() {
  Session session;
  session.epoch();
  auto* app          = TApp::instance();
  auto* tree         = sheet()->getStageObjectTree();
  const auto pegId   = TStageObjectId::PegbarId(7);
  TStageObject* peg  = tree->getStageObject(pegId, true);
  TXshColumn* column = sheet()->getColumn(0);
  TFx* fx            = column->getFx();
  // In the order the core restores them: switching the column switches the
  // current object, switching the frame resets the current level.
  app->getCurrentColumn()->setColumnIndex(0);
  app->getCurrentFrame()->setFrame(4);
  app->getCurrentLevel()->setLevel(fixtureLevel());
  app->getCurrentFx()->setFx(fx, false);
  app->getCurrentObject()->setObjectId(pegId);
  auto& state = session.state();
  require(Live::isCurrentObject(state, peg) &&
              !Live::isCurrentObject(
                  state, tree->getStageObject(TStageObjectId::TableId, false)),
          "isCurrentObject does not name the person's object");
  require(Live::isCurrentColumn(state, column),
          "isCurrentColumn does not name the person's column");
  require(Live::isCurrentLevel(state, fixtureLevel()),
          "isCurrentLevel does not name the person's level");
  require(Live::isCurrentFx(state, fx),
          "isCurrentFx does not name the person's FX");
  require(Live::isCurrentFrame(state, 4) && !Live::isCurrentFrame(state, 5),
          "isCurrentFrame does not name the person's frame");
  const QJsonObject kept =
      Live::withEditorContext(state, [](const Live::EditorContext& editor) {
        editor.object->setObjectId(TStageObjectId::TableId);
        editor.column->setColumnIndex(1);
        editor.frame->setFrame(9);
        editor.level->setLevel(nullptr);
        editor.fx->setFx(nullptr, false);
        return Live::ContextRemap{};
      });
  require(kept.isEmpty() && app->getCurrentObject()->getObjectId() == pegId &&
              app->getCurrentColumn()->getColumnIndex() == 0 &&
              app->getCurrentFrame()->getFrame() == 4 &&
              app->getCurrentLevel()->getLevel() == fixtureLevel() &&
              app->getCurrentFx()->getFx() == fx,
          "withEditorContext did not put the person's context back");
  const QJsonObject shifted =
      Live::withEditorContext(state, [](const Live::EditorContext&) {
        Live::ContextRemap remap;
        remap.rowsAt    = 2;
        remap.rowsDelta = 3;
        return remap;
      });
  require(shifted.isEmpty() && app->getCurrentFrame()->getFrame() == 7,
          "The person's frame did not follow inserted rows");
  Live::ContextRemap renumber;
  renumber.objects[pegId] = TStageObjectId::PegbarId(8);
  Live::followContext(sceneOf(), renumber);
  require(app->getCurrentObject()->getObjectId() == TStageObjectId::PegbarId(8),
          "followContext did not follow a renumbered object");
  Live::followContext(nullptr, renumber);
  app->getCurrentObject()->setObjectId(pegId);
  const QString pegHandle = Live::objectHandle(state, peg);
  const QJsonObject reset =
      Live::withEditorContext(state, [&](const Live::EditorContext& editor) {
        TStageObjectCmd::deleteSelection({pegId}, {}, {}, editor.xsheet,
                                         editor.object, editor.fx, true);
        return Live::ContextRemap{};
      });
  const QJsonObject object = reset.value("object_id").toObject();
  require(object.value("before") == pegHandle &&
              object.value("reason") == "editor_fallback" &&
              app->getCurrentObject()->getObjectId() == TStageObjectId::TableId,
          "A deleted current object was not reported as the editor's fallback");
  TUndoManager::manager()->undo();
  Counter objectChanged, objectSwitched, columnSwitched, levelChanged,
      fxChanged;
  const QMetaObject::Connection connections[] = {
      QObject::connect(app->getCurrentObject(), &TObjectHandle::objectChanged,
                       [&](bool) { objectChanged(); }),
      QObject::connect(app->getCurrentObject(), &TObjectHandle::objectSwitched,
                       [&]() { objectSwitched(); }),
      QObject::connect(app->getCurrentColumn(),
                       &TColumnHandle::columnIndexSwitched,
                       [&]() { columnSwitched(); }),
      QObject::connect(app->getCurrentLevel(),
                       &TXshLevelHandle::xshLevelChanged,
                       [&]() { levelChanged(); }),
      QObject::connect(app->getCurrentFx(), &TFxHandle::fxChanged,
                       [&]() { fxChanged(); })};
  // Each notifier fires its own signal once (the editor's own slots may
  // switch other parts of the context in turn), and none for another scene.
  const std::pair<void (*)(const ToonzScene*), Counter*> notifiers[] = {
      {Live::notifyObjectChanged, &objectChanged},
      {Live::notifyObjectSwitched, &objectSwitched},
      {Live::notifyColumnSwitched, &columnSwitched},
      {Live::notifyLevelChanged, &levelChanged},
      {Live::notifyFxChanged, &fxChanged}};
  bool once = true, silent = true;
  for (const auto& notifier : notifiers) {
    const int before = notifier.second->count;
    notifier.first(nullptr);
    silent &= notifier.second->count == before;
    notifier.first(sceneOf());
    once &= notifier.second->count == before + 1;
  }
  for (const auto& connection : connections) QObject::disconnect(connection);
  require(once && silent,
          "A context notifier did not fire once for the current scene only");
}

bool panelVisible(const QString& type) {
  for (TPanel* panel :
       TApp::instance()->getMainWindow()->findChildren<TPanel*>())
    if (panel->isVisible() &&
        QString::fromStdString(panel->getPanelType()) == type)
      return true;
  return false;
}

// The native members, to name what a room switch created or removed.
QString members() {
  auto* tree = sheet()->getStageObjectTree();
  QStringList objects;
  for (int index = 0; index < tree->getStageObjectCount(); ++index)
    objects.append(QString::fromStdString(
        tree->getStageObject(index)->getId().toString()));
  auto* graph = sheet()->getFxDag();
  return QString(
             "objects [%1] columns %2 fx %3 terminal %4 outputs %5 levels %6")
      .arg(objects.join(' '))
      .arg(sheet()->getColumnCount())
      .arg(graph->getInternalFxs()->getFxCount())
      .arg(graph->getTerminalFxs()->getFxCount())
      .arg(graph->getOutputFxCount())
      .arg(TApp::instance()
               ->getCurrentScene()
               ->getScene()
               ->getLevelSet()
               ->getLevelCount());
}

QString token(Session& session) {
  return session.get().value("session_token").toString();
}

// COV-05 #2, F4 and P-LC-7: onion skin, panels, viewer fit and switching rooms
// change what the person sees, never the document, its history or its dirty
// flag.
void presentationAndRoomsKeepDocument() {
  Session session;
  const Document before   = session.document();
  const QJsonObject parts = Live::documentParts(session.state());
  const QString nativeBefore = members();
  auto* onion             = TApp::instance()->getCurrentOnionSkin();
  for (const bool enabled : {true, false}) {
    session.set(token(session),
                {{"onion_skin", QJsonObject{{"enabled", enabled}}}});
    require(onion->getOnionSkinMask().isEnabled() == enabled &&
                session.get().value("onion_skin").toObject().value("enabled") ==
                    enabled,
            "live.session.set did not set the onion skin");
  }
  session.set(token(session),
              {{"panels", QJsonObject{{"open", QJsonArray{"HistoryPanel"}},
                                      {"raise", "HistoryPanel"}}}});
  require(panelVisible("HistoryPanel") &&
              session.get().value("panels").toArray().contains("HistoryPanel"),
          "live.session.set did not open the History panel");
  require(session.refused(
              token(session),
              {{"panels", QJsonObject{{"open", QJsonArray{"NoSuchPanel"}}}}}) ==
              "invalid_params",
          "An unknown panel type was not refused");
  if (TApp::instance()->getActiveViewer())
    session.set(token(session), {{"viewer_fit", true}});
  else
    require(session.refused(token(session), {{"viewer_fit", true}}) ==
                "unsupported_target",
            "A viewer fit without a viewer was not refused");
  auto* window = dynamic_cast<MainWindow*>(TApp::instance()->getMainWindow());
  if (window && window->getRoomCount() > 1) {
    int current = 0;
    while (current < window->getRoomCount() &&
           window->getRoom(current) != window->getCurrentRoom())
      ++current;
    const int other = current == 0 ? 1 : 0;
    for (const int room : {other, current})
      QMetaObject::invokeMethod(window, "onRoomTabChanged",
                                Qt::DirectConnection, Q_ARG(int, room));
  }
  const Document after = session.document();
  if (!(after == before))
    throw std::runtime_error(
        QString("A room switch or presentation change touched the document: "
                "history %1, dirty %2, sections %3; before: %4; after: %5")
            .arg(after.change != before.change ? "moved" : "kept",
                 after.dirty != before.dirty ? "changed" : "kept",
                 Live::documentDifferences(session.state(), parts).join(","),
                 nativeBefore, members())
            .toStdString());
}

ReferencePanel* referencePanel() {
  for (TPanel* panel :
       TApp::instance()->getMainWindow()->findChildren<TPanel*>())
    if (panel->getPanelType() == "ReferencePanel")
      if (auto* reference = dynamic_cast<ReferencePanel*>(panel->widget()))
        return reference;
  return nullptr;
}

QJsonObject referenceSession(Session& session) {
  return session.get().value("reference_panel").toObject();
}

// The Reference panel's pan, zoom, rotation and flip are session state, lifting
// D-SS-11 for live sessions: read with the image the panel shows, set only
// after every field is checked, kept with the image, and never the document.
void referencePanelView() {
  Session session;
  const Document before = session.document();
  session.set(token(session),
              {{"panels", QJsonObject{{"open", QJsonArray{"ReferencePanel"}}}}});
  ReferencePanel* panel = referencePanel();
  require(panel && referenceSession(session).value("open").toBool(),
          "live.session.set did not open the Reference panel");
  while (panel->hasImage())
    QMetaObject::invokeMethod(panel, "onRemoveImage", Qt::DirectConnection);
  require(referenceSession(session).value("image").isNull() &&
              referenceSession(session).value("view").isNull(),
          "an empty Reference panel reported an image");
  require(session.refused(token(session),
                          {{"reference_panel", QJsonObject{{"zoom", 2}}}}) ==
              "unsupported_target",
          "A view set on a panel without an image was not refused");
  QTemporaryDir folder;
  require(folder.isValid(), "no temporary folder");
  const QString path = QDir(folder.path()).filePath("reference.png");
  QImage image(40, 30, QImage::Format_ARGB32);
  image.fill(Qt::red);
  require(image.save(path, "PNG") && panel->loadImage(path),
          "the Reference panel did not load an image");
  QJsonObject shown = referenceSession(session);
  require(shown.value("image").toObject().value("name") == "reference.png" &&
              shown.value("image").toObject().value("layer_id") == 0 &&
              shown.value("view").toObject().value("fit").toBool(),
          "the Reference panel's image or fit state was not read");
  session.set(token(session),
              {{"reference_panel",
                QJsonObject{{"zoom", 2.5},
                            {"pan", QJsonObject{{"x", 10}, {"y", -4}}},
                            {"rotation_degrees", 90},
                            {"flip_horizontal", true}}}});
  const QJsonObject view = referenceSession(session).value("view").toObject();
  const QJsonObject pan  = view.value("pan").toObject();
  require(!view.value("fit").toBool() && view.value("zoom") == 2.5 &&
              pan.value("x") == 10 && pan.value("y") == -4 &&
              view.value("rotation_degrees") == 90 &&
              view.value("flip_horizontal").toBool() &&
              !view.value("flip_vertical").toBool(),
          "the Reference panel did not take the view");
  const ReferenceViewState state = panel->viewState();
  require(state.zoom == 2.5 && state.rotation == 1 && state.flipH &&
              !state.autoFit && state.pan == QPointF(10, -4),
          "the panel's own state differs from what was read");
  session.set(token(session),
              {{"reference_panel", QJsonObject{{"flip_horizontal", false}}}});
  require(!panel->viewState().flipH && panel->viewState().zoom == 2.5,
          "a flip alone changed more than the flip");
  for (const QJsonObject& request :
       {QJsonObject{{"zoom", 100}}, QJsonObject{{"zoom", 0}},
        QJsonObject{{"rotation_degrees", 45}},
        QJsonObject{{"pan", QJsonObject{{"x", 1}}}},
        QJsonObject{{"flip_vertical", "yes"}}, QJsonObject{{"depth", 3}},
        QJsonObject{{"fit", true}, {"zoom", 1}}, QJsonObject()})
    require(session.refused(token(session), {{"reference_panel", request}}) ==
                "invalid_params",
            "a bad Reference panel request was not refused");
  require(panel->viewState().zoom == 2.5 && panel->viewState().rotation == 1,
          "a refused request changed the view");
  const QString stale = token(session);
  ReferenceViewState moved = panel->viewState();
  moved.pan                = QPointF(1, 1);
  require(panel->setViewState(moved), "the panel did not take a pan");
  require(session.refused(stale,
                          {{"reference_panel", QJsonObject{{"zoom", 3}}}}) ==
              "session_changed",
          "a pan the person made after the read was not detected");
  session.set(token(session),
              {{"reference_panel", QJsonObject{{"fit", true}}}});
  require(panel->viewState().autoFit &&
              referenceSession(session).value("view").toObject().value("fit")
                  .toBool(),
          "fit did not refit the image");
  while (panel->hasImage())
    QMetaObject::invokeMethod(panel, "onRemoveImage", Qt::DirectConnection);
  require(session.document() == before,
          "a Reference panel view change touched the document");
}

}  // namespace

namespace {

// Runs one case and names it in a failure, so the fixture says which failed.
void named(const char* name, void (*test)()) {
  try {
    test();
  } catch (const Error& error) {
    throw std::runtime_error(std::string(name) + ": " +
                             error.message.toStdString() + " " +
                             QJsonDocument(error.details)
                                 .toJson(QJsonDocument::Compact)
                                 .toStdString());
  } catch (const std::exception& error) {
    throw std::runtime_error(std::string(name) + ": " + error.what());
  }
}

}  // namespace

void runNativeLiveSessionTests() {
  named("addColumns", addColumns);
  TUndoManager::manager()->reset();
  named("readLeavesEverything", readLeavesEverything);
  named("setFrameAndSelection", setFrameAndSelection);
  named("staleSessionToken", staleSessionToken);
  named("temporaryContextRestored", temporaryContextRestored);
  named("editorContextHelpers", editorContextHelpers);
  named("deletedMemberNotActionable", deletedMemberNotActionable);
  named("presentationAndRoomsKeepDocument", presentationAndRoomsKeepDocument);
  named("referencePanelView", referencePanelView);
  TApp::instance()->getCurrentSelection()->setSelection(nullptr);
  TApp::instance()->getCurrentFrame()->setFrame(0);
}
