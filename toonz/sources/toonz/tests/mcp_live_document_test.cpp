#include "tests/mcp_live_document_test.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QTimer>
#include <QWidget>
#include <stdexcept>

#include "automation_live.h"
#include "automation_live_core.h"
#include "iocommand.h"
#include "tapp.h"
#include "tdoubleparam.h"
#include "transitionchoices.h"
#include "tundo.h"
#include "toonz/levelset.h"
#include "toonz/preferences.h"
#include "toonz/toonzscene.h"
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

// P-LC-5: with Refuse the editor's save opens no dialog; the question it
// would ask (removed unused levels) is skipped.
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
  saveModesManifests(canonical, file);
  saveOutsideRootRefused(canonical, file);
  noPromptUnderExplicitChoices(canonical);
}
