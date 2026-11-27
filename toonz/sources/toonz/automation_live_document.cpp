// Live document lifecycle (W4 live core, item 14): saving the live scene in
// place (D1) and opening or reverting a scene (D2). A save is a transition, not
// an edit: it adds no undo entry and keeps the history (R-O6). Every file it
// writes must lie inside a folder the person granted (R-F1), and the editor
// never asks a question: its save runs under IoCmd::TransitionChoices with
// Refuse, so a question it would ask stops the save with a reason instead.

#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_history.h"
#include "automation_live_files.h"

#include "iocommand.h"
#include "tapp.h"
#include "transitionchoices.h"
#include "tsystem.h"
#include "toonz/txshsoundlevel.h"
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

#include <algorithm>
#include <map>

namespace GroundzeroAutomation {
namespace Live {
namespace {

constexpr int maximumListed = 8;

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

// Where the work reads the file anyway (open's preflight, save), its digest
// joins the cache live.inspect reports from (AM-LC-1-4).
QString fileSha256(const QString& path) { return computeSha256(path); }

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

// One save in place under the authority rule, shared by live.document.save
// and the unsaved-work policies of live.document.open.
QJsonObject saveInPlace(SceneState& state, const QList<LiveRoot>& roots,
                        ToonzScene* scene, const QString& mode) {
  const Plan plan = planSave(scene, mode == "save_all");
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
          {"dirty_after", TApp::instance()->getCurrentScene()->getDirtyFlag()}};
}

// D-LC-16 save_as: a new scene file inside a root, never replacing one; the
// editor's document becomes that file and keeps referencing its assets where
// they are. The scene stays the same in memory, so the epoch does not change.
QJsonObject saveAs(SceneState& state, const QList<LiveRoot>& roots,
                   const QString& label, const QString& relative) {
  const LiveRoot* root = nullptr;
  for (const LiveRoot& candidate : roots)
    if (candidate.label == label) root = &candidate;
  if (!root)
    throw Error("invalid_params", "No granted folder has that root label.",
                {{"root", label}});
  if (QDir::isAbsolutePath(relative) || relative.contains('\\') ||
      QFileInfo(relative).suffix() != "tnz")
    throw Error("invalid_params",
                "save_as takes a .tnz path relative to its root.");
  const QFileInfo target(root->path + "/" + relative);
  const QString folder = QFileInfo(target.absolutePath()).canonicalFilePath();
  if (folder.isEmpty() ||
      (folder != root->path && !folder.startsWith(root->path + "/")))
    throw Error("permission_denied",
                "The new scene file must lie in an existing folder inside the "
                "granted folder.",
                {{"root", label}, {"path", relative}});
  const QString file = folder + "/" + target.fileName();
  if (QFileInfo::exists(file))
    throw Error("already_exists", "save_as never replaces a file.",
                {{"root", label}, {"path", relative}});
  ToonzScene* scene = sceneOf(state);
  if (scene != TApp::instance()->getCurrentScene()->getScene())
    throw Error("scene_changed", "The editor scene changed; inspect again.");
  const QJsonObject history = unchangedHistory(state);
  IoCmd::TransitionChoices choices;
  choices.warnings  = IoCmd::TransitionChoices::Refuse;
  choices.overwrite = IoCmd::TransitionChoices::Refuse;
  IoCmd::ScopedTransitionChoices scope(choices);
  const bool saved = IoCmd::saveScene(TFilePath(file.toStdWString()), 0);
  if (unchangedHistory(state).value("count_after") !=
      history.value("count_after"))
    throw Error("native_error", "Saving changed the editor history.");
  Plan plan;
  plan.written.append(file);
  QJsonArray failures;
  if (!saved)
    failures.append(QJsonObject{
        {"path", "<scene>"},
        {"kind", "save"},
        {"reason", scope.stopReason().isEmpty() ? QString("save_failed")
                                                : scope.stopReason()}});
  return {{"outcome", saved ? "saved" : "not_saved"},
          {"written", saved ? 1 : 0},
          {"unchanged", 0},
          {"failed", saved ? 0 : 1},
          {"failures", failures},
          {"manifest_sha256", manifestSha256(roots, "save_as", plan)},
          {"document", documentJson(roots, scene)},
          {"dirty_after", TApp::instance()->getCurrentScene()->getDirtyFlag()}};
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

// R-F1: the scene file a root label and a relative path name, canonical and
// inside that root, else permission_denied naming why.
QString grantedScene(const QList<LiveRoot>& roots, const QString& label,
                     const QString& relative) {
  const LiveRoot* root = nullptr;
  for (const LiveRoot& candidate : roots)
    if (candidate.label == label) root = &candidate;
  if (!root)
    throw Error("invalid_params", "No granted folder has that root label.",
                {{"root", label}});
  if (QDir::isAbsolutePath(relative) || relative.contains('\\'))
    throw Error("invalid_params",
                "The path must be relative to its root, with '/' separators.");
  const QFileInfo info(root->path + "/" + relative);
  const QString canonical = info.canonicalFilePath();
  if (canonical.isEmpty() || !info.isFile())
    throw Error("permission_denied", "The scene file does not exist.",
                {{"root", label}, {"path", relative}});
  if (!canonical.startsWith(root->path + "/") || info.isSymLink())
    throw Error("permission_denied",
                "The scene file lies outside the granted folder.",
                {{"root", label}, {"path", relative}});
  if (info.suffix() != "tnz")
    throw Error("invalid_params", "Live open takes a .tnz scene file.");
  return canonical;
}

// A draft's private files never become the person's document (D-LC-14).
bool draftPrivate(const QString& path) {
  return path.contains("/+untitled/") || path.contains("/runtime_");
}

struct Resources final {
  int count = 0;
  QJsonArray files;  // {kind, root, path, sha256}, sorted by root and path
  QJsonArray refused;
  int missing  = 0;
  int outside  = 0;
  int privates = 0;
};

QString resourceKind(TXshLevel* level) {
  if (level->getSoundLevel()) return "sound";
  if (level->getPaletteLevel()) return "palette";
  return "level";
}

// D-LC-14: every resource of the scene at `file` exists and lies inside a
// granted root, read from a private scene without loading any artwork.
Resources preflight(const QList<LiveRoot>& roots, const QString& file) {
  ToonzScene scene;
  try {
    scene.loadNoResources(TFilePath(file.toStdWString()));
  } catch (...) {
    throw Error("handoff_unqualified", "The scene file cannot be read.",
                {{"reason", "unreadable"}});
  }
  Resources result;
  TLevelSet* levels = scene.getLevelSet();
  if (levels->getLevelCount() > 256)
    throw Error("resource_limit", "The scene has more than 256 levels.");
  QList<QJsonObject> files;
  for (int index = 0; index < levels->getLevelCount(); ++index) {
    TXshLevel* level = levels->getLevel(index);
    if (level->getPath().isEmpty()) continue;
    const QString path    = nativePath(&scene, level->getPath());
    const Located located = locate(roots, path);
    ++result.count;
    QString problem;
    if (draftPrivate(path)) {
      problem = "draft_private";
      ++result.privates;
    } else if (!TSystem::doesExistFileOrLevel(TFilePath(path.toStdWString()))) {
      problem = "missing";
      ++result.missing;
    } else if (located.root.isEmpty()) {
      problem = "outside_roots";
      ++result.outside;
    }
    if (!problem.isEmpty()) {
      if (result.refused.size() < maximumListed)
        result.refused.append(QJsonObject{
            {"problem", problem},
            {"path", located.root.isEmpty() ? QString("<outside roots>")
                                            : located.path}});
      continue;
    }
    files.append({{"kind", resourceKind(level)},
                  {"root", located.root},
                  {"path", located.path},
                  {"sha256", fileSha256(path)}});
  }
  std::sort(
      files.begin(), files.end(),
      [](const QJsonObject& a, const QJsonObject& b) {
        return a.value("root").toString() + "/" + a.value("path").toString() <
               b.value("root").toString() + "/" + b.value("path").toString();
      });
  for (const QJsonObject& entry : files) result.files.append(entry);
  return result;
}

void requireQualified(const Resources& resources) {
  if (!resources.refused.isEmpty())
    throw Error("handoff_unqualified",
                "The scene uses files that are missing, private to a draft or "
                "outside the granted folders; nothing was changed.",
                {{"missing", resources.missing},
                 {"outside_roots", resources.outside},
                 {"draft_private", resources.privates},
                 {"paths", resources.refused}});
}

QJsonObject resourcesJson(const Resources& resources) {
  return {
      {"count", resources.count},
      {"missing", 0},
      {"outside_roots", 0},
      {"manifest_sha256",
       QString::fromLatin1(
           QCryptographicHash::hash(
               QJsonDocument(resources.files).toJson(QJsonDocument::Compact),
               QCryptographicHash::Sha256)
               .toHex())}};
}

struct OpenRequest final {
  bool revert;
  QString file;    // canonical scene file
  QString policy;  // unsaved_policy
  bool switchProject;
};

OpenRequest openRequest(SceneState& state, const QList<LiveRoot>& roots,
                        const QJsonObject& params) {
  const QString source  = requiredString(params, "source");
  const QString policy  = requiredString(params, "unsaved_policy");
  const QString project = params.contains("project_policy")
                              ? requiredString(params, "project_policy")
                              : QString("refuse");
  if (project != "refuse" && project != "switch")
    throw Error("invalid_params", "project_policy must be refuse or switch.");
  if (policy != "save_scene" && policy != "save_all" &&
      policy != "cancel_if_dirty" && policy != "ask_person")
    throw Error("invalid_params",
                "unsaved_policy must be save_scene, save_all, cancel_if_dirty "
                "or ask_person.");
  const bool located = params.contains("root") || params.contains("path") ||
                       params.contains("expected_sha256");
  if (source == "revert") {
    if (located)
      throw Error("invalid_params",
                  "A revert takes no root, path or expected_sha256.");
    if (policy != "cancel_if_dirty" && policy != "ask_person")
      throw Error("invalid_params",
                  "A revert discards nothing on its own: use cancel_if_dirty "
                  "or ask_person.");
    ToonzScene* scene = sceneOf(state);
    if (!scene || scene->isUntitled())
      throw Error("unsupported_target",
                  "An untitled scene has no file to revert to.");
    const QString file = nativePath(scene, scene->getScenePath());
    if (locate(roots, file).root.isEmpty())
      throw Error("permission_denied",
                  "The scene file lies outside the granted folders.");
    return {true, QFileInfo(file).canonicalFilePath(), policy, false};
  }
  if (source != "path")
    throw Error("invalid_params", "source must be path or revert.");
  const QString file = grantedScene(roots, requiredString(params, "root"),
                                    requiredString(params, "path"));
  if (fileSha256(file) != requiredString(params, "expected_sha256"))
    throw Error(
        "handoff_unqualified",
        "The scene file is not the one expected; read its digest again.",
        {{"reason", "sha256_mismatch"}});
  return {false, file, policy, project == "switch"};
}

// The project a scene file belongs to, found the way the editor's load finds it.
QString sceneProjectName(const QString& file) {
  const auto project = TProjectManager::instance()->loadSceneProject(
      TFilePath(file.toStdWString()));
  return project ? QString::fromStdWString(project->getName().getWideName())
                       .left(256)
                 : QString();
}

QJsonObject cancelled(SceneState& state, const QString& reason,
                      const QJsonObject& saved) {
  return {{"outcome", "cancelled"},
          {"reason", reason},
          {"previous_epoch", QString::number(epochOf(state))},
          {"history_reset", false},
          {"saved", saved},
          {"history", historyStatus(state)}};
}

QJsonObject savedCounts(const QJsonObject& save) {
  return {{"written", save.value("written")},
          {"unchanged", save.value("unchanged")},
          {"failed", save.value("failed")}};
}

const QJsonObject nothingSaved{{"written", 0}, {"unchanged", 0}, {"failed", 0}};

// D-LC-11: the open waiting for the person's answer, one per live service.
struct Question final {
  QString operationId;
  OpenRequest request;
  Resources resources;
  QList<LiveRoot> roots;
  quint64 epoch;
  qint64 expires;  // ms since epoch
};

constexpr qint64 questionLifetime = 10 * 60 * 1000;

std::map<const SceneState*, Question>& questions() {
  static std::map<const SceneState*, Question> pending;
  return pending;
}

// Load the scene after the unsaved work was settled; the load asks nothing.
QJsonObject transition(SceneState& state, const OpenRequest& request,
                       const Resources& resources, const QList<LiveRoot>& roots,
                       const QJsonObject& saved) {
  const quint64 previous = epochOf(state);
  IoCmd::TransitionChoices choices;
  choices.warnings  = IoCmd::TransitionChoices::Refuse;
  choices.overwrite = IoCmd::TransitionChoices::Refuse;
  choices.project   = request.switchProject ? IoCmd::TransitionChoices::Accept
                                            : IoCmd::TransitionChoices::Refuse;
  IoCmd::ScopedTransitionChoices scope(choices);
  markMutationStarted(state);
  const bool loaded =
      IoCmd::loadScene(TFilePath(request.file.toStdWString()), false, false);
  if (!loaded) {
    if (scope.stopReason() == "other_project") {
      QJsonObject result = cancelled(state, "other_project", saved);
      result.insert("project", sceneProjectName(request.file));
      return result;
    }
    throw Error(
        "partially_applied",
        "The editor did not load the scene; inspect the editor.",
        {{"reason", scope.stopReason().isEmpty() ? QString("load_failed")
                                                 : scope.stopReason()}});
  }
  const QJsonObject refreshed = refreshScene(state);
  return {{"outcome", request.revert ? "reverted" : "opened"},
          {"scene_epoch", refreshed.value("scene_epoch")},
          {"previous_epoch", QString::number(previous)},
          {"history_reset", true},
          {"saved", saved},
          {"document", documentJson(roots, sceneOf(state))},
          {"resources", resourcesJson(resources)},
          {"history", historyStatus(state)}};
}

// The person's answer, or why the question ended without one.
QJsonObject settle(SceneState& state, const Question& question,
                   const QString& answer) {
  refreshScene(state);
  if (epochOf(state) != question.epoch)
    return cancelled(state, "scene_changed", nothingSaved);
  if (answer == "cancel")
    return cancelled(state, "person_cancelled", nothingSaved);
  if (answer != "save_all" && answer != "save_scene" && answer != "discard")
    return cancelled(state, "question_expired", nothingSaved);
  QJsonObject saved = nothingSaved;
  if (answer != "discard" &&
      TApp::instance()->getCurrentScene()->getDirtyFlag()) {
    const QJsonObject save =
        saveInPlace(state, question.roots, savableScene(state),
                    answer == "save_all" ? "save_all" : "scene_only");
    saved = savedCounts(save);
    if (save.value("outcome") != "saved")
      return cancelled(state, "save_failed", saved);
  }
  // Discard is the person's own choice, as the editor's Revert asks it.
  return transition(state, question.request, question.resources, question.roots,
                    saved);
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
  if (mode != "scene_only" && mode != "save_all" && mode != "save_as")
    throw Error("invalid_params",
                "Save mode must be scene_only, save_all or save_as.");
  const bool located = params.contains("root") || params.contains("path");
  if (located != (mode == "save_as"))
    throw Error("invalid_params", "root and path go with save_as only.");
  requireDocumentFresh(state, params);
  QJsonObject result =
      mode == "save_as" ? saveAs(state, roots, requiredString(params, "root"),
                                 requiredString(params, "path"))
                        : saveInPlace(state, roots, savableScene(state), mode);
  result.insert("history", historyStatus(state));
  return result;
}

/// Open a scene inside a granted folder, or revert the current one, without
/// discarding the person's unsaved work (R-O6, D-LC-10, D-LC-14).
/// Args:
///   state: The service's GUI-thread registry.
///   params: Instance, epoch, operation, expected document fingerprint,
///     source (path or revert), unsaved_policy, and with path: root, path and
///     expected_sha256; project_policy (refuse or switch).
/// Returns:
///   opened or reverted with the new epoch, document and resource manifest,
///   or cancelled with the reason; nothing changes before a cancel.
QJsonObject documentOpen(SceneState& state, const QJsonObject& params) {
  requireWritable(state, params);
  const QList<LiveRoot> roots = liveRoots(state);
  if (roots.isEmpty())
    throw Error("permission_denied",
                "No folder is granted for live file tools.");
  requireDocumentFresh(state, params);
  const OpenRequest request = openRequest(state, roots, params);
  const Resources resources = preflight(roots, request.file);
  requireQualified(resources);
  QJsonObject saved = nothingSaved;
  if (TApp::instance()->getCurrentScene()->getDirtyFlag()) {
    if (request.policy == "cancel_if_dirty")
      return cancelled(state, "unsaved_changes", saved);
    if (request.policy == "ask_person") {
      questions()[&state] = {
          requiredString(params, "operation_id"),
          request,
          resources,
          roots,
          epochOf(state),
          QDateTime::currentMSecsSinceEpoch() + questionLifetime};
      QJsonObject result = cancelled(state, "", saved);
      result.remove("reason");
      result.insert("outcome", "awaiting_person");
      result.insert("state", "pending");
      return result;
    }
    const QJsonObject save =
        saveInPlace(state, roots, savableScene(state),
                    request.policy == "save_all" ? "save_all" : "scene_only");
    saved = savedCounts(save);
    if (save.value("outcome") != "saved")
      return cancelled(state, "save_failed", saved);
  }
  return transition(state, request, resources, roots, saved);
}

bool questionPending(const SceneState& state) {
  return questions().count(&state) > 0;
}

/// The open waiting for the person's answer, for the Live Automation panel.
/// Returns:
///   {operation_id, target, revert, expires} or an empty object.
QJsonObject pendingQuestion(SceneState& state) {
  const auto found = questions().find(&state);
  if (found == questions().end()) return {};
  const Question& question = found->second;
  return {{"operation_id", question.operationId},
          {"target", QFileInfo(question.request.file).fileName()},
          {"revert", question.request.revert},
          {"expires", double(question.expires)}};
}

/// End the open question with the person's answer (save_all, save_scene,
/// discard, cancel) or a reason (expire, stop); a changed scene cancels it.
/// Returns:
///   {operation_id, result}: the open's terminal result for its receipt, or
///   an empty object when no question is open.
QJsonObject answerQuestion(SceneState& state, const QString& answer) {
  const auto found = questions().find(&state);
  if (found == questions().end()) return {};
  const Question question = found->second;
  questions().erase(found);
  QJsonObject result = settle(state, question, answer);
  result.insert("state", "completed");
  return {{"operation_id", question.operationId}, {"result", result}};
}

/// Whether the open question outlived its 10 minutes.
bool questionExpired(SceneState& state) {
  const auto found = questions().find(&state);
  return found != questions().end() &&
         QDateTime::currentMSecsSinceEpoch() >= found->second.expires;
}

namespace {

// One file's entry: where it is, its size and time, and a digest only when
// one already computed is valid for them; inspect never reads the file.
QJsonObject fileEntry(const QList<LiveRoot>& roots, const QString& path) {
  const Located located = locate(roots, path);
  const FileStamp stamp = fileStamp(path);
  const QString digest  = stamp.exists ? cachedSha256(path) : QString();
  return {
      {"root", located.root.isEmpty() ? QJsonValue() : located.root},
      {"path", located.root.isEmpty() ? QJsonValue("<outside roots>")
                                      : QJsonValue(located.path)},
      {"inside_root", !located.root.isEmpty()},
      {"exists", stamp.exists || TSystem::doesExistFileOrLevel(
                                     TFilePath(path.toStdWString()))},
      {"size", stamp.exists ? QJsonValue(double(stamp.size)) : QJsonValue()},
      {"modified",
       stamp.exists ? QJsonValue(double(stamp.modified)) : QJsonValue()},
      {"content_sha256", digest.isEmpty() ? QJsonValue() : QJsonValue(digest)},
      {"hash_state", !stamp.exists      ? "not_a_file"
                     : digest.isEmpty() ? "not_computed"
                                        : "cached"}};
}

}  // namespace

/// The document section of live.inspect (AM-LC-1-4): the scene file and each
/// file it uses, with digests only from the cache.
/// Args:
///   state: The service's GUI-thread registry.
/// Returns:
///   name, dirty, file (null when untitled), resources (at most 256) and
///   resource_count.
QJsonObject documentSection(SceneState& state) {
  ToonzScene* scene           = sceneOf(state);
  const QList<LiveRoot> roots = liveRoots(state);
  QJsonObject result{
      {"name", QString::fromStdWString(scene->getSceneName()).left(256)},
      {"dirty", TApp::instance()->getCurrentScene()->getDirtyFlag()},
      {"file", scene->isUntitled()
                   ? QJsonValue()
                   : QJsonValue(fileEntry(
                         roots, nativePath(scene, scene->getScenePath())))}};
  TLevelSet* levels = scene->getLevelSet();
  QJsonArray resources;
  int count = 0;
  for (int index = 0; index < levels->getLevelCount(); ++index) {
    TXshLevel* level = levels->getLevel(index);
    if (level->getPath().isEmpty()) continue;
    ++count;
    if (resources.size() >= 256) continue;
    QJsonObject entry = fileEntry(roots, nativePath(scene, level->getPath()));
    entry.insert("kind", resourceKind(level));
    resources.append(entry);
  }
  result.insert("resources", resources);
  result.insert("resource_count", count);
  return result;
}

}  // namespace Live
}  // namespace GroundzeroAutomation
