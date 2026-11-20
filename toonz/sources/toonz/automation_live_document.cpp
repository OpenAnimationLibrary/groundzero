// Live document lifecycle (W4 live core, item 14), slice D1: saving the live
// scene in place. A save is a transition, not an edit: it adds no undo entry
// and keeps the history (R-O6). Every file it writes must lie inside a folder
// the person granted (R-F1), and the editor never asks a question: its save
// runs under IoCmd::TransitionChoices with Refuse, so a question it would ask
// stops the save with a reason instead.

#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_history.h"

#include "iocommand.h"
#include "tapp.h"
#include "transitionchoices.h"
#include "tsystem.h"
#include "toonz/levelset.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/tscenehandle.h"
#include "toonz/txshlevel.h"
#include "toonz/txshpalettelevel.h"
#include "toonz/txshsimplelevel.h"
#include "tpalette.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>

namespace GroundzeroAutomation {
namespace Live {
namespace {

constexpr int maximumListed    = 8;
constexpr qint64 maximumHashed = 64 * 1024 * 1024;

struct Located final {
  QString root;  // label, empty when outside every root
  QString path;  // relative to the root, or the absolute path when outside
};

// R-F1: a file is inside a root when its canonical folder lies in it.
Located locate(const QList<LiveRoot>& roots, const QString& file) {
  const QFileInfo info(file);
  const QString folder = QFileInfo(info.absolutePath()).canonicalFilePath();
  const QString full =
      folder.isEmpty() ? QString() : folder + "/" + info.fileName();
  for (const LiveRoot& root : roots)
    if (!full.isEmpty() && full.startsWith(root.path + "/"))
      return {root.label, full.mid(root.path.size() + 1)};
  return {{}, file};
}

QString fileSha256(const QString& path) {
  QFile file(path);
  if (file.size() > maximumHashed || !file.open(QIODevice::ReadOnly)) return {};
  QCryptographicHash hash(QCryptographicHash::Sha256);
  hash.addData(&file);
  return QString::fromLatin1(hash.result().toHex());
}

QString nativePath(ToonzScene* scene, const TFilePath& path) {
  return scene->decodeFilePath(path).getQString();
}

// The files the save writes: the scene, and with save_all every dirty level
// and palette (what IoCmd::saveNonSceneFiles writes).
struct Plan final {
  QStringList written;
  int unchanged = 0;
};

Plan planSave(ToonzScene* scene, bool saveAll) {
  Plan plan;
  plan.written.append(nativePath(scene, scene->getScenePath()));
  TLevelSet* levels = scene->getLevelSet();
  for (int index = 0; index < levels->getLevelCount(); ++index) {
    TXshLevel* level = levels->getLevel(index);
    bool dirty       = false;
    if (TXshSimpleLevel* simple = level->getSimpleLevel())
      dirty = simple->getProperties()->getDirtyFlag() ||
              (simple->getPalette() && simple->getPalette()->getDirtyFlag());
    else if (TXshPaletteLevel* palette = level->getPaletteLevel())
      dirty = palette->getPalette() && palette->getPalette()->getDirtyFlag();
    if (dirty && saveAll)
      plan.written.append(nativePath(scene, level->getPath()));
    else
      ++plan.unchanged;
  }
  return plan;
}

void requireInsideRoots(const QList<LiveRoot>& roots, const Plan& plan) {
  QJsonArray outside;
  int count = 0;
  for (const QString& file : plan.written) {
    if (!locate(roots, file).root.isEmpty()) continue;
    if (outside.size() < maximumListed) outside.append("<outside roots>");
    ++count;
  }
  if (count)
    throw Error("permission_denied",
                "The save would write files outside the folders the person "
                "granted. Ask them to add the folder in the Live Automation "
                "panel.",
                {{"outside", count}, {"paths", outside}});
}

QJsonObject documentJson(const QList<LiveRoot>& roots, ToonzScene* scene) {
  const QString file    = nativePath(scene, scene->getScenePath());
  const Located located = locate(roots, file);
  return {{"root", located.root.isEmpty() ? QJsonValue() : located.root},
          {"path", located.root.isEmpty() ? QJsonValue() : located.path},
          {"sha256", fileSha256(file)},
          {"name", QString::fromStdWString(scene->getSceneName()).left(256)},
          {"project", scene->getProject()
                          ? QString::fromStdWString(
                                scene->getProject()->getName().getWideName())
                                .left(256)
                          : QString()}};
}

QString manifestSha256(const QList<LiveRoot>& roots, const QString& mode,
                       const Plan& plan) {
  QJsonArray files;
  for (const QString& file : plan.written) {
    const Located located = locate(roots, file);
    files.append(QJsonObject{{"root", located.root},
                             {"path", located.path},
                             {"sha256", fileSha256(file)}});
  }
  return QString::fromLatin1(
      QCryptographicHash::hash(
          QJsonDocument(QJsonObject{{"mode", mode}, {"files", files}})
              .toJson(QJsonDocument::Compact),
          QCryptographicHash::Sha256)
          .toHex());
}

ToonzScene* savableScene(SceneState& state) {
  ToonzScene* scene = sceneOf(state);
  if (scene != TApp::instance()->getCurrentScene()->getScene())
    throw Error("scene_changed", "The editor scene changed; inspect again.");
  if (scene->isUntitled())
    throw Error("unsupported_target",
                "The scene has never been saved; the person saves it first.");
  return scene;
}

}  // namespace

/// Save the live scene in place without asking the person anything.
/// Args:
///   state: The service's GUI-thread registry.
///   params: Instance, epoch, operation, expected document fingerprint and
///     mode (scene_only or save_all).
/// Returns:
///   The outcome, what was written, the manifest digest, the document and the
///   dirty flag after; the history is unchanged.
QJsonObject documentSave(SceneState& state, const QJsonObject& params) {
  requireWritable(state, params);
  const QList<LiveRoot> roots = liveRoots(state);
  if (roots.isEmpty())
    throw Error("permission_denied",
                "No folder is granted for live file tools.");
  const QString mode = requiredString(params, "mode");
  if (mode != "scene_only" && mode != "save_all")
    throw Error("invalid_params", "Save mode must be scene_only or save_all.");
  requireDocumentFresh(state, params);
  ToonzScene* scene = savableScene(state);
  const Plan plan   = planSave(scene, mode == "save_all");
  requireInsideRoots(roots, plan);
  const QJsonObject history = unchangedHistory(state);
  IoCmd::TransitionChoices choices;
  choices.warnings  = IoCmd::TransitionChoices::Refuse;
  choices.overwrite = IoCmd::TransitionChoices::Refuse;
  IoCmd::ScopedTransitionChoices scope(choices);
  const QString sceneFile = plan.written.first();
  const QDateTime before  = QFileInfo(sceneFile).lastModified();
  const bool saved =
      mode == "save_all"
          ? IoCmd::saveAll()
          : IoCmd::saveScene(scene->getScenePath(), IoCmd::SILENTLY_OVERWRITE);
  const bool sceneWritten = QFileInfo(sceneFile).lastModified() != before;
  QJsonArray failures;
  if (!saved)
    failures.append(QJsonObject{
        {"path", "<scene>"},
        {"kind", "save"},
        {"reason", scope.stopReason().isEmpty() ? QString("save_failed")
                                                : scope.stopReason()}});
  const QJsonObject after = unchangedHistory(state);
  if (after.value("count_after") != history.value("count_after") ||
      after.value("index_after") != history.value("index_after"))
    throw Error("native_error", "Saving changed the editor history.");
  const QString outcome = saved          ? "saved"
                          : sceneWritten ? "partially_saved"
                                         : "not_saved";
  return {{"outcome", outcome},
          {"written", saved          ? plan.written.size()
                      : sceneWritten ? 1
                                     : 0},
          {"unchanged", plan.unchanged},
          {"failed", saved ? 0 : 1},
          {"failures", failures},
          {"manifest_sha256", manifestSha256(roots, mode, plan)},
          {"document", documentJson(roots, scene)},
          {"dirty_after", TApp::instance()->getCurrentScene()->getDirtyFlag()},
          {"history", historyStatus(state)}};
}

}  // namespace Live
}  // namespace GroundzeroAutomation
