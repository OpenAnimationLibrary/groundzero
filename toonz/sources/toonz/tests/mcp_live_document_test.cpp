#include "tests/mcp_live_document_test.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDialog>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QTimer>
#include <QWidget>
#include <functional>
#include <stdexcept>
#include <string>

#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_files.h"
#include "iocommand.h"
#include "tapp.h"
#include "tdoubleparam.h"
#include "transitionchoices.h"
#include "tundo.h"
#include "toonz/levelset.h"
#include "toonz/preferences.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txshsimplelevel.h"

namespace {

using GroundzeroAutomation::Error;
namespace Live = GroundzeroAutomation::Live;

const QString instance = "00000000-0000-4000-8000-0000000000d1";

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

QString operation(int value) {
  return "00000000-0000-4000-8000-" +
         QString::number(value, 16).rightJustified(12, '0');
}

ToonzScene* scene() { return TApp::instance()->getCurrentScene()->getScene(); }

QString sha256(const QString& path) {
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "A saved scene file is missing");
  return QString::fromLatin1(
      QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256)
          .toHex());
}

// A person's change: makes the scene dirty without a live call.
void touchScene() {
  auto* tree = scene()->getXsheet()->getStageObjectTree();
  auto* x    = tree->getStageObject(tree->getCurrentCameraId(), false)
                   ->getParam(TStageObject::T_X);
  x->setDefaultValue(x->getDefaultValue() + 0.5);
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
}

// Closes and records any modal dialog a save opens; a live save must open
// none (P-LC-5, noPromptUnderExplicitChoices).
class PromptWatch final {
public:
  PromptWatch() {
    m_timer.setInterval(20);
    QObject::connect(&m_timer, &QTimer::timeout, [this]() {
      if (QWidget* modal = QApplication::activeModalWidget()) {
        ++m_prompts;
        if (auto* dialog = qobject_cast<QDialog*>(modal))
          dialog->reject();
        else
          modal->close();
      }
    });
    m_timer.start();
  }
  int prompts() const { return m_prompts; }

private:
  QTimer m_timer;
  int m_prompts = 0;
};

class Session final {
public:
  explicit Session(const QStringList& roots)
      : m_state(Live::createSceneState(instance)) {
    Live::setRoots(*m_state, roots);
  }

  QJsonObject inspect() {
    const QString epoch =
        Live::refreshScene(*m_state).value("scene_epoch").toString();
    return Live::inspectScene(*m_state, {{"scene_epoch", epoch}});
  }

  QJsonObject save(const QString& mode, const QString& fingerprint = {}) {
    const QJsonObject read = inspect();
    return Live::documentSave(
        *m_state, {{"instance_id", instance},
                   {"scene_epoch", read.value("scene_epoch")},
                   {"operation_id", operation(++m_operations)},
                   {"expected_fingerprint",
                    fingerprint.isEmpty() ? read.value("document_fingerprint")
                                          : QJsonValue(fingerprint)},
                   {"mode", mode}});
  }

  QJsonObject open(const QJsonObject& fields) {
    const QJsonObject read = inspect();
    QJsonObject params{
        {"instance_id", instance},
        {"scene_epoch", read.value("scene_epoch")},
        {"operation_id", operation(++m_operations)},
        {"expected_fingerprint", read.value("document_fingerprint")}};
    for (auto it = fields.begin(); it != fields.end(); ++it)
      params.insert(it.key(), it.value());
    return Live::documentOpen(*m_state, params);
  }

  // The refusal code of an open that must change nothing at all.
  QString refusedOpen(const QJsonObject& fields) {
    const Before before = now();
    try {
      open(fields);
    } catch (const Error& error) {
      require(now() == before, "A refused live open changed the editor");
      return error.code;
    }
    throw std::runtime_error("A live open was not refused");
  }

  struct Before final {
    ToonzScene* scene;
    bool dirty;
    int count, index;
    QString epoch;
    bool operator==(const Before& other) const {
      return scene == other.scene && dirty == other.dirty &&
             count == other.count && index == other.index &&
             epoch == other.epoch;
    }
  };

  Live::SceneState& state() { return *m_state; }

  Before now() {
    auto* history = TUndoManager::manager();
    return {scene(), TApp::instance()->getCurrentScene()->getDirtyFlag(),
            history->getHistoryCount(), history->getCurrentHistoryIndex(),
            Live::refreshScene(*m_state).value("scene_epoch").toString()};
  }

  QString refused(const QString& mode, const QString& fingerprint = {}) {
    const auto count = TUndoManager::manager()->getHistoryCount();
    try {
      save(mode, fingerprint);
    } catch (const Error& error) {
      require(TUndoManager::manager()->getHistoryCount() == count,
              "A refused live save changed the history");
      return error.code;
    }
    throw std::runtime_error("A live save was not refused");
  }

private:
  std::shared_ptr<Live::SceneState> m_state;
  int m_operations = 0;
};

// SCN-04 #5 (in-place modes): scene_only writes the scene file the editor
// reads back; the history is untouched and the scene is clean afterwards.
void saveModesManifests(const QString& root, const QString& file) {
  Session session({root});
  touchScene();
  const int history     = TUndoManager::manager()->getHistoryCount();
  const QJsonObject out = session.save("scene_only");
  require(out.value("outcome") == "saved" && out.value("written") == 1 &&
              out.value("dirty_after") == false,
          "live.document.save scene_only did not save the scene");
  const QJsonObject document = out.value("document").toObject();
  require(document.value("root") == QFileInfo(root).fileName() &&
              document.value("path") == QFileInfo(file).fileName() &&
              document.value("sha256") == sha256(file),
          "The saved document is not named inside its root with its digest");
  require(TUndoManager::manager()->getHistoryCount() == history,
          "A live save changed the history");
  auto* levels = scene()->getLevelSet();
  for (int index = 0; index < levels->getLevelCount(); ++index)
    if (TXshSimpleLevel* level = levels->getLevel(index)->getSimpleLevel())
      level->setDirtyFlag(false);
  touchScene();
  const QJsonObject all = session.save("save_all");
  require(all.value("outcome") == "saved" &&
              all.value("manifest_sha256").toString().size() == 64,
          "A save_all live save of a scene without changed levels failed");
}

// R-F1: a save that would write outside the granted folders refuses before
// writing; a stale fingerprint refuses; nothing is written.
void saveOutsideRootRefused(const QString& root, const QString& file) {
  const QDateTime before = QFileInfo(file).lastModified();
  Session elsewhere({QFileInfo(root).absolutePath() + "/elsewhere"});
  QDir().mkpath(QFileInfo(root).absolutePath() + "/elsewhere");
  touchScene();
  require(elsewhere.refused("scene_only") == "permission_denied",
          "live.document.save outside the granted folders was not refused");
  Session session({root});
  require(session.refused("scene_only", QString(64, 'f')) == "stale_target",
          "A live save with a stale fingerprint was not refused");
  if (TXshSimpleLevel* level =
          scene()->getLevelSet()->getLevel(0)
              ? scene()->getLevelSet()->getLevel(0)->getSimpleLevel()
              : nullptr) {
    level->setDirtyFlag(true);
    require(session.refused("save_all") == "permission_denied",
            "save_all wrote a changed level outside the granted folders");
    level->setDirtyFlag(false);
  }
  require(QFileInfo(file).lastModified() == before,
          "A refused live save wrote the scene file");
}

// P-LC-5, R-O6: with Refuse the editor's save opens no dialog and only
// saves: the automatic removal of unused levels (an edit with an undo entry
// and a message) is left to the person's own saves.
void noPromptUnderExplicitChoices(const QString& root) {
  auto* preferences   = Preferences::instance();
  const bool expose   = preferences->getBoolValue(autoExposeEnabled);
  const bool removing = preferences->getBoolValue(autoRemoveUnusedLevels);
  preferences->setValue(autoExposeEnabled, true);
  preferences->setValue(autoRemoveUnusedLevels, true);
  Session session({root});
  touchScene();
  int prompts = 0;
  {
    PromptWatch watch;
    session.save("scene_only");
    prompts = watch.prompts();
  }
  preferences->setValue(autoExposeEnabled, expose);
  preferences->setValue(autoRemoveUnusedLevels, removing);
  require(prompts == 0, "A live save opened a dialog");
}

QJsonObject pathOpen(const QString& root, const QString& file,
                     const QString& policy) {
  return {{"source", "path"},
          {"root", QFileInfo(root).fileName()},
          {"path", QFileInfo(file).fileName()},
          {"expected_sha256", sha256(file)},
          {"unsaved_policy", policy}};
}

// A scene with no levels, saved into the root by a private scene.
QString cleanScene(const QString& root) {
  const QString file = root + "/clean.tnz";
  ToonzScene clean;
  TProjectManager::instance()->initializeScene(&clean);
  clean.save(TFilePath(file.toStdWString()));
  require(QFileInfo(file).isFile(), "The clean fixture scene was not saved");
  return file;
}

// SCN-03 #2, F5, F6, COV-05 #7: an open that cannot qualify, or that would
// discard the person's unsaved work, refuses or cancels and changes nothing.
void openRefusalsKeepEverything(const QString& root, const QString& clean,
                                const QString& withArtwork) {
  Session session({root});
  touchScene();
  const Session::Before before = session.now();
  const QJsonObject cancel =
      session.open(pathOpen(root, clean, "cancel_if_dirty"));
  require(cancel.value("outcome") == "cancelled" &&
              cancel.value("reason") == "unsaved_changes" &&
              session.now() == before,
          "cancel_if_dirty did not cancel and keep the person's work");
  QJsonObject wrong        = pathOpen(root, clean, "save_scene");
  wrong["expected_sha256"] = QString(64, '0');
  require(session.refusedOpen(wrong) == "handoff_unqualified",
          "An open with another file's digest was not refused");
  require(session.refusedOpen(pathOpen(root, withArtwork, "save_scene")) ==
              "handoff_unqualified",
          "A scene with a missing level was not refused before the open");
  QJsonObject outside = pathOpen(root, clean, "save_scene");
  outside["path"]     = "../clean.tnz";
  require(session.refusedOpen(outside) == "permission_denied",
          "A scene path that leaves its root was not refused");
  require(session.refusedOpen(
              {{"source", "revert"}, {"unsaved_policy", "save_scene"}}) ==
              "invalid_params",
          "A revert with a save policy was not refused");
}

// SCN-03 #4, #6, COV-05 F1: open saves the person's work first under
// save_scene, starts a new epoch and refuses everything from the old one; a
// revert reloads the file; reopening the same name is a new epoch again.
void openAndRevertAdvanceEpoch(const QString& root, const QString& clean,
                               const QString& withArtwork) {
  Session session({root});
  touchScene();
  const QString before = sha256(withArtwork);
  PromptWatch watch;
  const QJsonObject opened = session.open(pathOpen(root, clean, "save_scene"));
  require(opened.value("outcome") == "opened" &&
              opened.value("history_reset") == true &&
              opened.value("saved").toObject().value("written") == 1 &&
              opened.value("document").toObject().value("path") == "clean.tnz",
          "live.document.open did not save the work and open the scene");
  require(sha256(withArtwork) != before,
          "save_scene did not save the person's scene before the open");
  require(opened.value("scene_epoch") != opened.value("previous_epoch") &&
              TUndoManager::manager()->getHistoryCount() == 0 &&
              !TApp::instance()->getCurrentScene()->getDirtyFlag(),
          "The open did not start a clean epoch");
  auto* tree         = scene()->getXsheet()->getStageObjectTree();
  auto* x            = tree->getStageObject(tree->getCurrentCameraId(), false)
                           ->getParam(TStageObject::T_X);
  const double saved = x->getDefaultValue();
  x->setDefaultValue(saved + 3);
  const QJsonObject reverted = session.open(
      {{"source", "revert"}, {"unsaved_policy", "cancel_if_dirty"}});
  auto* revertedTree = scene()->getXsheet()->getStageObjectTree();
  require(
      reverted.value("outcome") == "reverted" &&
          reverted.value("scene_epoch") != opened.value("scene_epoch") &&
          revertedTree
                  ->getStageObject(revertedTree->getCurrentCameraId(), false)
                  ->getParam(TStageObject::T_X)
                  ->getDefaultValue() == saved,
      "A revert did not reload the scene file in a new epoch");
  const QJsonObject again =
      session.open(pathOpen(root, clean, "cancel_if_dirty"));
  require(again.value("outcome") == "opened" &&
              again.value("scene_epoch") != reverted.value("scene_epoch"),
          "Reopening the same scene name did not start a new epoch");
  require(watch.prompts() == 0, "A live open opened a dialog");
}

// D3, SCN-04 #5 (linked copy): save_as writes a new scene file inside a root
// that becomes the editor's document, in the same epoch; it never replaces a
// file; outside a root it is refused.
void saveAsLinkedCopy(const QString& root) {
  Session session({root});
  touchScene();
  const QString epoch = session.now().epoch;
  const auto saveAs   = [&](const QString& path) {
    const QJsonObject read = session.inspect();
    return Live::documentSave(
        session.state(),
        {{"instance_id", instance},
         {"scene_epoch", read.value("scene_epoch")},
         {"operation_id", operation(900 + path.size())},
         {"expected_fingerprint", read.value("document_fingerprint")},
         {"mode", "save_as"},
         {"root", QFileInfo(root).fileName()},
         {"path", path}});
  };
  const QString copy = root + "/linked-copy.tnz";
  QFile::remove(copy);
  const QJsonObject saved = saveAs("linked-copy.tnz");
  require(saved.value("outcome") == "saved" && QFileInfo(copy).isFile() &&
              saved.value("document").toObject().value("path") ==
                  "linked-copy.tnz" &&
              session.now().epoch == epoch,
          "save_as did not make the new file the document in the same epoch");
  const QDateTime written = QFileInfo(copy).lastModified();
  bool refused            = false;
  try {
    saveAs("linked-copy.tnz");
  } catch (const Error& error) {
    refused = error.code == "already_exists";
  }
  require(refused && QFileInfo(copy).lastModified() == written,
          "save_as replaced an existing file");
  refused = false;
  try {
    saveAs("../outside.tnz");
  } catch (const Error& error) {
    refused = error.code == "permission_denied";
  }
  require(refused, "save_as outside the granted folder was not refused");
}

// AM-LC-1-4: inspect reports the document's files with their size and time,
// a digest only from the cache (filled by open's preflight and save), and
// live.document.hash computes digests for named files.
void documentSectionAndHashes(const QString& root) {
  Session session({root});
  const QJsonObject document = session.inspect().value("document").toObject();
  const QJsonObject file     = document.value("file").toObject();
  require(file.value("root") == QFileInfo(root).fileName() &&
              file.value("exists") == true && file.value("size").toDouble() > 0,
          "The inspect document section does not name the scene file");
  require(file.value("hash_state") == "cached" &&
              file.value("content_sha256").toString().size() == 64,
          "The scene file opened by the live tool has no cached digest");
  const QString extra = root + "/hash-me.txt";
  QFile out(extra);
  require(out.open(QIODevice::WriteOnly) && out.write("live") == 4,
          "The hash fixture file could not be written");
  out.close();
  const QJsonArray hashed =
      Live::hashFiles(
          {{QFileInfo(root).fileName(), root}},
          {{"files",
            QJsonArray{QJsonObject{{"root", QFileInfo(root).fileName()},
                                   {"path", "hash-me.txt"}},
                       QJsonObject{{"root", QFileInfo(root).fileName()},
                                   {"path", "../outside.txt"}}}}})
          .value("files")
          .toArray();
  require(hashed.at(0).toObject().value("content_sha256") == sha256(extra) &&
              hashed.at(0).toObject().value("hash_state") == "computed" &&
              hashed.at(1).toObject().value("hash_state") == "denied",
          "live.document.hash did not hash a granted file or refuse another");
  require(Live::cachedSha256(extra) == sha256(extra),
          "A computed digest did not join the cache");
}

// D-LC-11, SCN-03 #2: ask_person replies pending and changes nothing; every
// live write waits; the person's answer runs the transition (Discard, Save
// Scene) or cancels it (Cancel, expiry, a scene change meanwhile).
void askPersonQuestion(const QString& root, const QString& clean) {
  Session session({root});
  touchScene();
  const Session::Before before = session.now();
  const QJsonObject asked = session.open(pathOpen(root, clean, "ask_person"));
  require(
      asked.value("outcome") == "awaiting_person" &&
          asked.value("state") == "pending" && session.now() == before &&
          Live::pendingQuestion(session.state()).value("target") == "clean.tnz",
      "ask_person did not wait for the person and keep everything");
  require(session.refused("scene_only") == "gui_busy",
          "A live write ran while the person's question was open");
  const auto answer = [&](const QString& choice) {
    return Live::answerQuestion(session.state(), choice)
        .value("result")
        .toObject();
  };
  const QJsonObject cancel = answer("cancel");
  require(cancel.value("outcome") == "cancelled" &&
              cancel.value("reason") == "person_cancelled" &&
              session.now() == before,
          "The person's Cancel changed the editor");
  session.open(pathOpen(root, clean, "ask_person"));
  TUndoManager::manager()->reset();
  require(answer("discard").value("reason") == "scene_changed",
          "A question outlived a change of the person's scene");
  touchScene();
  session.open(pathOpen(root, clean, "ask_person"));
  require(answer("expire").value("reason") == "question_expired",
          "An expired question did not cancel");
  session.open(pathOpen(root, clean, "ask_person"));
  const QJsonObject saved = answer("save_scene");
  require(saved.value("outcome") == "opened" &&
              saved.value("saved").toObject().value("written") == 1,
          "Save Scene did not save the work and open the scene");
  touchScene();
  session.open(pathOpen(root, clean, "ask_person"));
  const QJsonObject discarded = answer("discard");
  require(discarded.value("outcome") == "opened" &&
              !TApp::instance()->getCurrentScene()->getDirtyFlag() &&
              !Live::questionPending(session.state()),
          "Discard did not open the scene without saving");
}

// A second project under the root with one empty scene in its scenes folder.
struct OtherProject final {
  TFilePath projectPath;
  QString name, scene;
};

OtherProject otherProject(const QString& root) {
  auto* manager        = TProjectManager::instance();
  const QString folder = root + "/other-project";
  require(QDir().mkpath(folder), "Cannot create the second project folder");
  auto project = manager->createStandardProject();
  const TFilePath folderPath(folder.toStdWString());
  const TFilePath projectPath = manager->projectFolderToProjectPath(folderPath);
  require(project->save(projectPath), "The second project was not saved");
  const QString file = folder + "/scenes/other.tnz";
  ToonzScene other;
  manager->initializeScene(&other);
  other.setProject(project);
  other.save(TFilePath(file.toStdWString()));
  auto found = manager->loadSceneProject(TFilePath(file.toStdWString()));
  require(QFileInfo(file).isFile() && found && !found->isCurrent(),
          "The second project's scene does not belong to another project");
  return {projectPath, QString::fromStdWString(found->getName().getWideName()),
          file};
}

// D3, D-LC-17, PRD-02 #3, F4, SCN-01 #4: a scene of a project that is not the
// current one is refused under project_policy refuse with nothing changed;
// under switch the editor's project changes and the scene opens in it.
void projectSwitchPolicies(const QString& root, const QString& clean) {
  auto* manager            = TProjectManager::instance();
  const TFilePath original = manager->getCurrentProjectPath();
  const OtherProject other = otherProject(root);
  Session session({root});
  QJsonObject fields = pathOpen(root, other.scene, "cancel_if_dirty");
  fields["path"]     = "other-project/scenes/other.tnz";
  PromptWatch watch;
  const Session::Before before = session.now();
  const QJsonObject implied    = session.open(fields);
  fields["project_policy"]     = "refuse";
  const QJsonObject refused    = session.open(fields);
  for (const QJsonObject& out : {implied, refused})
    require(out.value("outcome") == "cancelled" &&
                out.value("reason") == "other_project" &&
                out.value("history_reset") == false,
            "A scene of another project was not cancelled as other_project");
  for (const QJsonObject& out : {implied, refused})
    require(!other.name.isEmpty() && out.value("project") == other.name,
            "The other_project cancellation does not name the project");
  require(
      session.now() == before && manager->getCurrentProjectPath() == original,
      "A refused project switch changed the scene or the project");
  fields["project_policy"]   = "switch";
  const QJsonObject switched = session.open(fields);
  const bool current = manager->getCurrentProjectPath() == other.projectPath;
  manager->setCurrentProjectPath(original);
  const QJsonObject document = switched.value("document").toObject();
  require(switched.value("outcome") == "opened" && current &&
              switched.value("scene_epoch") != before.epoch,
          "project_policy switch did not open the scene in its project");
  require(!other.name.isEmpty() && document.value("project") == other.name &&
              document.value("path") == "other-project/scenes/other.tnz",
          "The opened document does not name the project it belongs to");
  const QJsonObject back =
      session.open(pathOpen(root, clean, "cancel_if_dirty"));
  require(back.value("outcome") == "opened" &&
              manager->getCurrentProjectPath() == original &&
              watch.prompts() == 0,
          "The original project's scene did not open again without a prompt");
}

}  // namespace

void runNativeLiveDocumentTests(const QString& folder) {
  const QString root = folder + "/doc-root";
  require(QDir().mkpath(root), "Cannot create the live document root");
  const QString canonical = QFileInfo(root).canonicalFilePath();
  const QString file      = canonical + "/live-document.tnz";
  {
    IoCmd::TransitionChoices refuse;
    refuse.warnings = IoCmd::TransitionChoices::Refuse;
    IoCmd::ScopedTransitionChoices scope(refuse);
    require(IoCmd::saveScene(TFilePath(file.toStdWString()),
                             IoCmd::SILENTLY_OVERWRITE),
            "The fixture scene could not be saved into the root");
  }
  require(!scene()->isUntitled(), "The fixture scene stayed untitled");
  TUndoManager::manager()->reset();
  const auto named = [](const char* name, const std::function<void()>& test) {
    try {
      test();
    } catch (const Error& error) {
      throw std::runtime_error(std::string(name) + ": " +
                               error.message.toStdString());
    } catch (const std::exception& error) {
      throw std::runtime_error(std::string(name) + ": " + error.what());
    }
  };
  named("saveModesManifests", [&] { saveModesManifests(canonical, file); });
  named("saveOutsideRootRefused",
        [&] { saveOutsideRootRefused(canonical, file); });
  named("noPromptUnderExplicitChoices",
        [&] { noPromptUnderExplicitChoices(canonical); });
  const QString clean = cleanScene(canonical);
  named("openRefusalsKeepEverything",
        [&] { openRefusalsKeepEverything(canonical, clean, file); });
  named("openAndRevertAdvanceEpoch",
        [&] { openAndRevertAdvanceEpoch(canonical, clean, file); });
  named("askPersonQuestion", [&] { askPersonQuestion(canonical, clean); });
  named("saveAsLinkedCopy", [&] { saveAsLinkedCopy(canonical); });
  named("documentSectionAndHashes",
        [&] { documentSectionAndHashes(canonical); });
  named("projectSwitchPolicies",
        [&] { projectSwitchPolicies(canonical, clean); });
}
