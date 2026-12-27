#include "animationworkflowintegrationtest.h"
#include "autosaverecovery.h"
#include "exportfidelity.h"
#include "filebrowserpopup.h"
#include "filebrowsermodel.h"
#include "dvdirtreeview.h"
#include "menubarcommandids.h"
#include "toonzqt/menubarcommand.h"
#include "iocommand.h"
#include "librarycommand.h"
#include "poselibrarycommand.h"
#include "posespane.h"
#include "scenecheckpane.h"
#include "storyboardpane.h"
#include "storyboardtiming.h"
#include "storyboardtimingcore.h"
#include "tapp.h"
#include "tools/toolhandle.h"
#include "viewerpane.h"
#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "texpression.h"
#include "tunit.h"
#include "tfx.h"
#include "tmacrofx.h"
#include "tparamcontainer.h"
#include "tparamset.h"
#include "ext/plasticskeleton.h"
#include "ext/plasticskeletondeformation.h"
#include "tpalette.h"
#include "tstroke.h"
#include "tstream.h"
#include "tsound_io.h"
#include "tundo.h"
#include "tvectorimage.h"
#include "toonz/levelproperties.h"
#include "toonz/childstack.h"
#include "toonz/levelset.h"
#include "toonz/fxdag.h"
#include "toonz/navigationtags.h"
#include "toonz/preferences.h"
#include "toonz/scenechecker.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/tcamera.h"
#include "toonz/tframehandle.h"
#include "toonz/tobjecthandle.h"
#include "toonz/toonzscene.h"
#include "toonz/toonzfolders.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/tstageobjectid.h"
#include "toonz/tpinnedrangeset.h"
#include "toonz/tscenehandle.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshsoundcolumn.h"
#include "toonz/txshsoundlevel.h"
#include <QApplication>
#include <QDialog>
#include <QEvent>
#include <QEventLoop>
#include <QFileDialog>
#include <QCheckBox>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QXmlStreamReader>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QPersistentModelIndex>
#include <QItemSelectionModel>
#include <QPushButton>
#include <QPointer>
#include <QSignalBlocker>
#include <QSlider>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QTimer>
#include <cmath>
#include <functional>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool value, const char *message) {
  if (!value) throw std::runtime_error(message);
}
void requireNear(double actual, double expected, const char *message) {
  require(std::abs(actual - expected) < 1e-8, message);
}
bool sameKey(const TDoubleKeyframe &a, const TDoubleKeyframe &b) {
  return a.m_frame == b.m_frame && a.m_value == b.m_value && a.m_type == b.m_type &&
         a.m_prevType == b.m_prevType && a.m_isKeyframe == b.m_isKeyframe &&
         a.m_step == b.m_step && a.m_speedIn == b.m_speedIn && a.m_speedOut == b.m_speedOut &&
         a.m_linkedHandles == b.m_linkedHandles && a.m_expressionText == b.m_expressionText &&
         a.m_fileParams.m_path == b.m_fileParams.m_path &&
         a.m_fileParams.m_fieldIndex == b.m_fileParams.m_fieldIndex &&
         a.m_unitName == b.m_unitName && a.m_similarShapeOffset == b.m_similarShapeOffset;
}
QString modalDescription(QDialog *dialog) {
  if (!dialog) return "no active modal";
  auto bounded = [](QString text, int limit) {
    return text.replace('\n', ' ').replace('\r', ' ').left(limit);
  };
  QString result = QString("class=%1 object=%2 title=%3")
      .arg(QString::fromLatin1(dialog->metaObject()->className()).left(80))
      .arg(bounded(dialog->objectName(), 100))
      .arg(bounded(dialog->windowTitle(), 120));
  const auto buttons = dialog->findChildren<QPushButton *>();
  result += QString(" buttons=%1").arg(buttons.size());
  for (int i = 0; i < buttons.size() && i < 8; ++i)
    result += QString(" [%1 object=%2 visible=%3 enabled=%4]")
        .arg(bounded(buttons[i]->text(), 100))
        .arg(bounded(buttons[i]->objectName(), 100))
        .arg(buttons[i]->isVisible()).arg(buttons[i]->isEnabled());
  return result;
}
// Drive actual native modal controls. Preserve the exact requested choices.
void dialogs(const QStringList &choices, const std::function<void()> &operation,
             const char *phase = "native workflow") {
  int handled = 0;
  bool matched = true;
  QString observed = "no modal observed";
  std::cerr << "animation-workflow: modal phase=" << phase
            << " expected=" << choices.join(" | ").left(240).toStdString() << std::endl;
  QTimer timer;
  QObject::connect(&timer, &QTimer::timeout, [&]() {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog) return;
    observed = modalDescription(dialog);
    if (handled >= choices.size()) { matched = false; dialog->reject(); return; }
    const QString choice = choices[handled++];
    for (auto *button : dialog->findChildren<QPushButton *>())
      if (button->isVisible() && (choice == "*" || button->objectName() == choice ||
                                 button->text().remove('&') == choice)) {
        button->click();
        return;
      }
    matched = false;
    dialog->reject();
  });
  timer.start(0);
  operation();
  timer.stop();
  if (!matched || handled != choices.size())
    std::cerr << "animation-workflow: modal mismatch phase=" << phase
              << " handled=" << handled << '/' << choices.size()
              << " matched=" << matched << ' ' << observed.toStdString() << std::endl;
  require(matched && handled == choices.size(), "native modal choices did not match fixture");
}

QPushButton *visiblePoseButton(PosesPane &pane, const QString &name) {
  QPointer<PosesPane> target(&pane);
  QPointer<QPushButton> found;
  auto inspect = [&]() {
    if (!target) return;
    for (auto *button : target->findChildren<QPushButton *>())
      if (button->isVisible() && button->isEnabled() &&
          (button->objectName() == name || button->text() == name)) {
        found = button;
        return;
      }
  };
  inspect();
  if (!found) {
    // showEvent()/refresh() add real rows to an already visible layout. Qt
    // queues their _q_showIfNotHidden delivery; clicking before that delivery
    // correctly hits the production stale-row guard. Wait for the actual
    // visible control instead of forcing a row visible or bypassing the click.
    QEventLoop ready;
    QTimer poll, deadline;
    QObject::connect(&poll, &QTimer::timeout, &ready, [&]() {
      inspect();
      if (found || !target) ready.quit();
    });
    QObject::connect(&deadline, &QTimer::timeout, &ready, &QEventLoop::quit);
    deadline.setSingleShot(true);
    poll.start(1);
    deadline.start(10000);
    ready.exec();
  }
  if (!found)
    std::cerr << "animation-workflow: pose control not ready name="
              << name.left(100).toStdString() << " pane-visible="
              << (target && target->isVisible()) << std::endl;
  require(found, "visible enabled native pose control missing");
  return found;
}
void writePoses(const TFilePath &file, const PoseLibrary &library) {
  TOStream stream(file);
  stream.openChild("poseSet", {{"version", "1"}});
  library.saveData(stream);
  stream.closeChild();
  require(stream.checkStatus(), "pose import fixture could not be written");
}

// Queue the real affirmative button, then invalidate the target before its
// delivery. Each callback has a QObject lifetime and exceptions stay outside Qt.
void interruptPoseDialog(const QString &objectName, const QString &choice,
                         bool mustClose, const std::function<void()> &change,
                         const std::function<void()> &operation,
                         const std::function<void(QDialog *)> &prepare = {}) {
  QTimer inspect, deadline;
  bool observed = false, changed = false, closed = false, accepted = false;
  QString failure;
  QObject::connect(&inspect, &QTimer::timeout, &inspect, [&]() {
    if (observed) return;
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog) return;
    observed = true;
    if (prepare) {
      try { prepare(dialog); }
      catch (const std::exception &error) {
        failure = QString::fromUtf8(error.what()); dialog->reject(); return;
      }
    }
    QPointer<QDialog> guarded(dialog);
    QPointer<QPushButton> accept;
    for (auto *button : dialog->findChildren<QPushButton *>())
      if (button->isVisible() && button->isEnabled() &&
          button->text().remove('&') == choice) { accept = button; break; }
    if (dialog->objectName() != objectName || !accept) {
      failure = QString("Unexpected pose modal %1 / choice %2")
                    .arg(dialog->objectName(), choice);
      dialog->reject();
      return;
    }
    QTimer::singleShot(0, &inspect, [&, guarded, accept]() {
      try {
        require(guarded && accept, "pose modal disappeared before interruption");
        require(QMetaObject::invokeMethod(accept, "click", Qt::QueuedConnection),
                "could not queue actual pose confirmation");
        change();
        changed = true;
        closed = !guarded || !guarded->isVisible();
        // Reject alone is not a latch. Force delivery in this same modal turn,
        // while the real button still exists, so a late Accepted result must
        // still be rejected by the operation's context validation.
        QCoreApplication::sendPostedEvents(accept, QEvent::MetaCall);
        accepted = guarded && guarded->result() == QDialog::Accepted;
      } catch (const std::exception &error) {
        failure = QString::fromUtf8(error.what());
        if (guarded) guarded->reject();
      }
    });
  });
  deadline.setSingleShot(true);
  QObject::connect(&deadline, &QTimer::timeout, &deadline, [&]() {
    failure = "Pose context dialog exceeded its 15-second deadlock deadline";
    if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
      dialog->reject();
  });
  inspect.start(0);
  deadline.start(15000);
  operation();
  inspect.stop();
  deadline.stop();
  QApplication::processEvents();  // Deliver or discard the queued button click.
  if (!failure.isEmpty()) throw std::runtime_error(failure.toStdString());
  if (!observed || !changed || !accepted || (mustClose && !closed))
    throw std::runtime_error(QString(
        "Pose interruption %1: observed=%2 changed=%3 accepted=%4 closed=%5")
        .arg(objectName).arg(int(observed)).arg(int(changed)).arg(int(accepted))
        .arg(int(closed)).toStdString());
}
void exerciseDirectoryRefresh(ToonzScene *scene, const QString &folder) {
  const QString rootPath = QDir(folder).filePath("browser-refresh");
  QDir filesystem;
  require(filesystem.mkpath(rootPath + "/b_keep/nested") &&
          filesystem.mkpath(rootPath + "/c_remove/deep") &&
          filesystem.mkpath(rootPath + "/d_tail"), "directory refresh fixture setup");
  DvDirModel *model = DvDirModel::instance();
  QPersistentModelIndex root(model->getIndexByPath(TFilePath(rootPath)));
  require(root.isValid(), "native browser did not find fixture directory");
  QPersistentModelIndex keep(model->childByName(root, L"b_keep"));
  QPersistentModelIndex keepChild(model->childByName(keep, L"nested"));
  QPersistentModelIndex removed(model->childByName(root, L"c_remove"));
  QPersistentModelIndex removedChild(model->childByName(removed, L"deep"));
  require(keep.isValid() && keepChild.isValid() && removed.isValid() && removedChild.isValid(),
          "native browser child fixtures missing");
  DvDirModelNode *keptNode = model->getNode(keep);
  DvDirTreeView first, second;
  first.setRootIndex(root); second.setRootIndex(root);
  first.expand(keep); second.expand(removed);
  first.setCurrentIndex(keepChild); second.setCurrentIndex(removedChild);
  first.show(); second.show();
  QCoreApplication::processEvents();
  auto directoryChanged = [&] {
    // Exercise the real watcher signal and every attached native browser. OS
    // watcher delivery remains enabled; repeated notifications are intentional.
    MyFileSystemWatcher::instance()->directoryChanged(rootPath);
    QCoreApplication::processEvents();
  };
  require(QDir(rootPath + "/c_remove").removeRecursively() &&
          filesystem.mkpath(rootPath + "/a_new"), "directory refresh fixture mutation");
  directoryChanged();
  require(!removed.isValid() && !removedChild.isValid(),
          "directory refresh kept persistent indexes to deleted nodes");
  require(keep.isValid() && keepChild.isValid() && model->getNode(keep) == keptNode &&
          keep.row() == 1 && first.currentIndex() == keepChild && first.isExpanded(keep),
          "directory refresh lost surviving selection, expansion or reordered row");
  require(model->parent(keepChild) == keep, "directory refresh left an invalid parent index");
  // The reported crash occurred at the next layoutAboutToBeChanged, when Qt
  // consulted the stale indexes left behind by the previous refresh.
  directoryChanged();
  require(filesystem.mkpath(rootPath + "/c_remove/deep"), "recreate directory fixture");
  directoryChanged();
  require(!removed.isValid() && !removedChild.isValid(), "deleted directory indexes revived on recreation");

  auto *handle = TApp::instance()->getCurrentScene();
  const TFilePath originalPath = scene->getScenePath();
  const bool wasUntitled = scene->isUntitled();
  Preferences *preferences = Preferences::instance();
  const int originalPriority = int(preferences->getPathAliasPriority());
  struct RestoreSceneLocation {
    ToonzScene *scene;
    TSceneHandle *handle;
    Preferences *preferences;
    TFilePath path;
    bool untitled;
    int priority;
    ~RestoreSceneLocation() {
      if (untitled) scene->setUntitled();
      scene->setScenePath(path, !untitled);
      preferences->setValue(pathAliasPriority, priority);
      handle->notifySceneSwitched();
      handle->notifyPreferenceChanged("PathAliasPriority");
    }
  } restore{scene, handle, preferences, originalPath, wasUntitled, originalPriority};
  const QString sceneA = QDir(folder).filePath("scene-location-a");
  const QString sceneB = QDir(folder).filePath("scene-location-b");
  require(filesystem.mkpath(sceneA + "/shared/old") &&
          filesystem.mkpath(sceneB + "/shared/new"), "scene location fixture setup");
  preferences->setValue(pathAliasPriority, int(Preferences::SceneFolderAlias));
  handle->notifyPreferenceChanged("PathAliasPriority");
  scene->setScenePath(TFilePath(sceneA + "/scene.tnz"));
  handle->notifySceneSwitched();
  auto sceneFolderIndex = [&]() {
    for (int row = 0; row < model->rowCount(); ++row) {
      const auto index = model->index(row, 0, QModelIndex());
      if (dynamic_cast<DvDirModelSceneFolderNode *>(model->getNode(index))) return index;
    }
    return QModelIndex();
  };
  QPersistentModelIndex alias(sceneFolderIndex());
  QPersistentModelIndex aliasChild(model->childByName(alias, L"shared"));
  QPersistentModelIndex aliasGrandchild(model->childByName(aliasChild, L"old"));
  require(alias.isValid() && aliasChild.isValid() && aliasGrandchild.isValid(),
          "scene alias fixture indexes missing");
  second.setRootIndex(alias); second.expand(aliasChild); second.setCurrentIndex(aliasGrandchild);
  scene->setScenePath(TFilePath(sceneB + "/scene.tnz"));
  handle->notifySceneSwitched();
  require(!alias.isValid() && !aliasChild.isValid() && !aliasGrandchild.isValid(),
          "scene location change retained indexes into the old directory");
  const auto newAlias = sceneFolderIndex();
  const auto newShared = model->childByName(newAlias, L"shared");
  auto *newFolder = dynamic_cast<DvDirModelFileFolderNode *>(model->getNode(newShared));
  require(newFolder && newFolder->getPath() == TFilePath(sceneB + "/shared") &&
          model->childByName(newShared, L"new").isValid(),
          "scene location reused a same-named child from the previous directory");
  directoryChanged();
  require(keep.isValid() && keepChild.isValid() && first.currentIndex() == keepChild,
          "scene location update reset unrelated browser selection");

  // Closing the active browser must release its selection and command target;
  // closing another browser must leave that active selection alone. Repeat to
  // exercise a fresh browser after the previous selection has been destroyed.
  for (int reopen = 0; reopen != 2; ++reopen) {
    {
      DvDirTreeView active;
      active.setRootIndex(root);
      active.setCurrentIndex(keep);
      active.setCurrentIndex(keepChild);
      require(TSelection::getCurrent() == &active,
              "native browser navigation did not activate global selection");
      {
        DvDirTreeView inactive;
        require(TSelection::getCurrent() == &active,
                "constructing inactive browser replaced global selection");
      }
      require(TSelection::getCurrent() == &active,
              "closing inactive browser cleared another browser selection");
    }
    require(TSelection::getCurrent() == nullptr,
            "closing active browser retained a destroyed global selection");
  }
}
void exercisePoses(ToonzScene *scene, const QString &folder) {
  // The scene has no columns, and a save leaves out the pose entries on the
  // columns it drops. These entries name the camera, which every scene keeps,
  // so the library persistence below stays what the case measures.
  const TStageObjectId owner = TStageObjectId::CameraId(0);
  PoseLibrary first;
  first.setBase({{owner, "x", 3.0}});
  first.addPose({"Turn", {{owner, "x", 2.0}}});
  const TFilePath file(QDir(folder).filePath("poses.tposes"));
  writePoses(file, first);
  require(LibraryCmd::loadPoseSet(file), "native pose import failed");
  require(scene->getPoseLibrary()->getPoseCount() == 1, "pose import missing");
  requireNear(scene->getPoseLibrary()->getBase().front().m_value, 3.0, "imported base missing");
  require(TUndoManager::manager()->undo(), "pose import undo missing");
  require(scene->getPoseLibrary()->isEmpty(), "import undo did not restore empty base/library");
  require(TUndoManager::manager()->redo(), "pose import redo missing");

  PoseLibrary replacement;
  replacement.setBase({{owner, "x", 99.0}});
  replacement.addPose({"Turn", {{owner, "x", 8.0}}});
  writePoses(file, replacement);
  const int history = TUndoManager::manager()->getHistoryCount();
  dialogs({QObject::tr("Cancel")}, [&]() { require(!LibraryCmd::loadPoseSet(file), "cancelled pose import succeeded"); }, "pose import Cancel");
  require(TUndoManager::manager()->getHistoryCount() == history, "cancelled pose import changed undo history");
  dialogs({QObject::tr("Keep the Scene Poses")}, [&]() {
    require(LibraryCmd::loadPoseSet(file), "keeping existing pose conflict failed");
  }, "pose import Keep");
  require(TUndoManager::manager()->getHistoryCount() == history &&
              scene->getPoseLibrary()->getPose(0).m_entries.front().m_value == 2.0 &&
              scene->getPoseLibrary()->getBase().front().m_value == 3.0,
          "keeping existing poses changed their authored values/base/history");
  dialogs({QObject::tr("Replace")}, [&]() { require(LibraryCmd::loadPoseSet(file), "pose replace failed"); }, "pose import Replace");
  requireNear(scene->getPoseLibrary()->getPose(0).m_entries.front().m_value, 8.0, "pose replace value missing");
  requireNear(scene->getPoseLibrary()->getBase().front().m_value, 3.0, "replace changed existing base");
  require(TUndoManager::manager()->undo(), "replace undo missing");
  requireNear(scene->getPoseLibrary()->getPose(0).m_entries.front().m_value, 2.0, "replace undo did not restore pose");
  require(TUndoManager::manager()->redo(), "replace redo missing");

  PosesPane pane;
  pane.show();
  auto *remove = visiblePoseButton(pane, "deletePose0");
  require(remove, "native pose delete control missing");
  dialogs({PosesPane::tr("Delete")}, [&]() { remove->click(); }, "pose Delete");
  require(scene->getPoseLibrary()->getPoseCount() == 0, "native delete left pose");
  require(TUndoManager::manager()->undo(), "pose deletion undo missing");
  require(scene->getPoseLibrary()->getPoseCount() == 1, "pose deletion undo lost pose");
  pane.hide();

  const TFilePath sceneFile(QDir(folder).filePath("pose-scene.tnz"));
  scene->saveCopy(sceneFile);
  ToonzScene loaded;
  loaded.setProject(scene->getProject());
  loaded.load(sceneFile);
  require(loaded.getPoseLibrary()->getPoseCount() == 1, "pose library did not persist");
  require(!loaded.getPoseLibrary()->getBase().empty(), "pose base did not persist");
  requireNear(loaded.getPoseLibrary()->getBase().front().m_value, 3.0, "base did not persist");

  // Exercise the pane's authoring controls independently of Library import.
  // Native serialization compares the whole ordered base/library on undo and
  // reload, including channels other than the two changed below.
  const TFilePath stateFile(QDir(folder).filePath("pose-state.tposes"));
  auto serialized = [&](const PoseLibrary &library) {
    writePoses(stateFile, library);
    QFile input(stateFile.getQString());
    require(input.open(QIODevice::ReadOnly), "cannot read native pose state");
    return input.readAll();
  };
  auto *app = TApp::instance();
  auto *undo = TUndoManager::manager();
  const auto previousObject = app->getCurrentObject()->getObjectId();
  const auto target = TStageObjectId::CameraId(0);
  auto *object = scene->getXsheet()->getStageObject(target);
  auto *x = object->getParam(TStageObject::T_X);
  auto *y = object->getParam(TStageObject::T_Y);
  require(x->getKeyframeCount() == 0 && y->getKeyframeCount() == 0,
          "pose authoring fixture requires unkeyed camera channels");
  const double originalX = x->getDefaultValue(), originalY = y->getDefaultValue();
  struct RestorePoseTarget {
    TObjectHandle *handle;
    TStageObjectId id;
    TDoubleParam *x, *y;
    double originalX, originalY;
    ~RestorePoseTarget() {
      x->setDefaultValue(originalX); y->setDefaultValue(originalY);
      handle->setObjectId(id);
    }
  } restore{app->getCurrentObject(), previousObject, x, y, originalX, originalY};
  TSelection::setCurrent(nullptr);
  app->getCurrentObject()->setObjectId(target);
  x->setDefaultValue(10.0); y->setDefaultValue(-4.0);
  pane.show();
  auto button = [&](const QString &caption) {
    for (auto *candidate : pane.findChildren<QPushButton *>())
      if (candidate->isVisible() && candidate->text() == caption) return candidate;
    return static_cast<QPushButton *>(nullptr);
  };
  auto *setBase = button(PosesPane::tr("Set Base"));
  auto *add = button(PosesPane::tr("Add Pose..."));
  require(setBase && add, "native Set Base/Add Pose controls missing");
  const QByteArray beforeBase = serialized(*scene->getPoseLibrary());
  const int beforeBaseIndex = undo->getCurrentHistoryIndex();
  setBase->click();
  require(undo->getCurrentHistoryIndex() == beforeBaseIndex + 1,
          "Set Base was not one undo operation");
  auto entryValue = [&](const std::vector<PoseLibrary::Entry> &entries,
                        const std::string &channel) {
    for (const auto &entry : entries)
      if (entry.m_objectId == target && entry.m_channel == channel) return entry.m_value;
    throw std::runtime_error("authored pose channel is missing");
  };
  requireNear(entryValue(scene->getPoseLibrary()->getBase(), "x"), 10.0, "Set Base lost X");
  requireNear(entryValue(scene->getPoseLibrary()->getBase(), "y"), -4.0, "Set Base lost Y");
  require(scene->getPoseLibrary()->getPoseCount() == 1 &&
              scene->getPoseLibrary()->getPose(0).m_name == "Turn",
          "Set Base replaced existing ordered poses");
  const QByteArray capturedBase = serialized(*scene->getPoseLibrary());
  require(undo->undo() && serialized(*scene->getPoseLibrary()) == beforeBase,
          "Set Base undo lost the previous full library/base");
  require(undo->redo() && serialized(*scene->getPoseLibrary()) == capturedBase,
          "Set Base redo changed captured channels");
  const int baseHistory = undo->getHistoryCount();
  setBase->click();
  require(undo->getHistoryCount() == baseHistory &&
              serialized(*scene->getPoseLibrary()) == capturedBase,
          "repeated identical Set Base changed history or state");
  x->setDefaultValue(15.0); y->setDefaultValue(-2.0);
  dialogs({QObject::tr("Cancel")}, [&]() { add->click(); }, "pose Add Cancel");
  require(undo->getHistoryCount() == baseHistory &&
              serialized(*scene->getPoseLibrary()) == capturedBase,
          "canceled Add Pose changed history or state");
  const int beforeAddIndex = undo->getCurrentHistoryIndex();
  dialogs({QObject::tr("OK")}, [&]() { add->click(); }, "pose Add accept");
  require(undo->getCurrentHistoryIndex() == beforeAddIndex + 1 &&
              scene->getPoseLibrary()->getPoseCount() == 2,
          "Add Pose was not one undo operation");
  const auto &added = scene->getPoseLibrary()->getPose(1);
  require(added.m_name == PosesPane::tr("Pose %1").arg(2) && added.m_entries.size() == 2,
          "Add Pose did not preserve order/name or omitted unchanged channels");
  requireNear(entryValue(added.m_entries, "x"), 5.0, "Add Pose stored absolute X instead of offset");
  requireNear(entryValue(added.m_entries, "y"), 2.0, "Add Pose stored absolute Y instead of offset");
  const QByteArray authored = serialized(*scene->getPoseLibrary());
  require(undo->undo() && serialized(*scene->getPoseLibrary()) == capturedBase,
          "Add Pose undo changed the base or existing poses");
  require(undo->redo() && serialized(*scene->getPoseLibrary()) == authored,
          "Add Pose redo did not restore the full authored state");
  const int identicalHistory = undo->getHistoryCount();
  const int identicalIndex = undo->getCurrentHistoryIndex();
  app->getCurrentScene()->setDirtyFlag(false);
  dialogs({QObject::tr("Replace")}, [&]() {
    require(LibraryCmd::loadPoseSet(stateFile), "identical pose import failed");
  }, "pose identical import");
  require(undo->getHistoryCount() == identicalHistory &&
              undo->getCurrentHistoryIndex() == identicalIndex &&
              !app->getCurrentScene()->getDirtyFlag() &&
              serialized(*scene->getPoseLibrary()) == authored,
          "identical import changed native library/history/dirty state");
  scene->saveCopy(sceneFile);
  ToonzScene authoredReload;
  authoredReload.setProject(scene->getProject());
  authoredReload.load(sceneFile);
  require(serialized(*authoredReload.getPoseLibrary()) == authored,
          "directly authored base and poses did not survive scene reload");

  // The visible weight control previews the requested amount without writing
  // keys; Apply commits that amount once and its native undo restores curves.
  QSlider *weight = nullptr;
  QPushButton *apply = nullptr;
  auto *cancelDelete = visiblePoseButton(pane, "deletePose1");
  for (auto *candidate : pane.findChildren<QSlider *>("poseWeight1"))
    if (candidate->isVisible()) weight = candidate;
  for (auto *candidate : pane.findChildren<QPushButton *>("applyPose1"))
    if (candidate->isVisible()) apply = candidate;
  require(weight && apply && cancelDelete, "native authored pose controls missing");
  const int applyIndex = undo->getCurrentHistoryIndex();
  const int applyHistory = undo->getHistoryCount();
  dialogs({QObject::tr("Cancel")}, [&]() { cancelDelete->click(); }, "pose Delete Cancel");
  require(!app->getCurrentScene()->getDirtyFlag() &&
              undo->getCurrentHistoryIndex() == applyIndex &&
              undo->getHistoryCount() == applyHistory &&
              serialized(*scene->getPoseLibrary()) == authored,
          "cancelled native pose deletion changed ordered library/history/dirty state");
  weight->setValue(50);
  require(x->getKeyframeCount() == 0 && y->getKeyframeCount() == 0 &&
              undo->getCurrentHistoryIndex() == applyIndex &&
              serialized(*scene->getPoseLibrary()) == authored,
          "pose weight control mutated keys or library before Apply");
  apply->click();
  require(undo->getCurrentHistoryIndex() == applyIndex + 1 &&
              x->getKeyframeCount() == 1 && y->getKeyframeCount() == 1,
          "native pose Apply did not create one undoable key operation");
  requireNear(x->getValue(app->getCurrentFrame()->getFrame()), 17.5,
              "weighted native pose Apply lost X offset");
  requireNear(y->getValue(app->getCurrentFrame()->getFrame()), -1.0,
              "weighted native pose Apply lost Y offset");
  const auto appliedX = x->getKeyframe(0), appliedY = y->getKeyframe(0);
  require(undo->undo() && x->getKeyframeCount() == 0 && y->getKeyframeCount() == 0 &&
              serialized(*scene->getPoseLibrary()) == authored,
          "pose Apply undo did not restore untouched authoring state");
  require(undo->redo() && sameKey(x->getKeyframe(0), appliedX) &&
              sameKey(y->getKeyframe(0), appliedY) && undo->undo(),
          "pose Apply repeated history changed exact authored keys");
  pane.hide();
}

void exercisePoseDialogContexts(const QString &folder) {
  auto *app = TApp::instance();
  auto *handle = app->getCurrentScene();
  auto *undo = TUndoManager::manager();
  const auto target = TStageObjectId::CameraId(0);
  PoseLibrary original;
  original.setBase({{target, "x", 1.0}, {target, "y", -2.0}});
  original.addPose({"First", {{target, "x", 2.0}, {target, "y", 3.0}}});
  original.addPose({"Second", {{target, "x", -4.0}}});
  PoseLibrary edited;
  edited.setBase({{target, "y", 17.0}, {target, "x", -9.0}});
  edited.addPose(original.getPose(1));  // Deliberately invalidate the old index.
  edited.addPose({"Earlier edit", {{target, "y", 7.0}}});
  const TFilePath importPath(QDir(folder).filePath("pose-context-import.tposes"));
  writePoses(importPath, original);
  const TFilePath statePath(QDir(folder).filePath("pose-context-state.tposes"));
  auto serialized = [&](const PoseLibrary &library) {
    writePoses(statePath, library);
    QFile input(statePath.getQString());
    require(input.open(QIODevice::ReadOnly), "pose context state read failed");
    return input.readAll();
  };
  const QByteArray originalBytes = serialized(original), editedBytes = serialized(edited);
  auto initialize = [&]() {
    auto *scene = handle->getScene();
    require(scene && scene->getLevelSet()->getLevelCount() == 0,
            "pose context fixture needs an empty scene");
    *scene->getPoseLibrary() = original;
    scene->getTopXsheet()->getStageObject(target)->getParam(TStageObject::T_X)
        ->setDefaultValue(8.0);
    app->getCurrentObject()->setObjectId(target);
    TSelection::setCurrent(nullptr);
    PoseLibraryNotifier::instance()->notifyChanged();
    undo->reset();
    handle->setDirtyFlag(false);
    return scene;
  };

  // All three editing dialogs must preserve concurrent changes. Exercise
  // the native notifier, final snapshot guard for silent remaps, and a notified
  // edit/undo returning to identical bytes before the queued acceptance.
  for (int mutation = 0; mutation < 3; ++mutation) for (int command = 0; command < 3; ++command) {
    const bool notify = mutation != 0, restored = mutation == 2;
    const QByteArray &expectedBytes = restored ? originalBytes : editedBytes;
    auto *scene = initialize();
    PosesPane pane;
    pane.show();
    const QString objectName = command == 0 ? "poseNameDialog" :
        command == 1 ? "deletePoseDialog" : "importPoseConflictDialog";
    const QString choice = command == 0 ? QObject::tr("OK") :
        command == 1 ? PosesPane::tr("Delete") : QObject::tr("Replace");
    bool imported = false;
    const int index = undo->getCurrentHistoryIndex(), count = undo->getHistoryCount();
    QPointer<QPushButton> staleApply(visiblePoseButton(pane, "applyPose0"));
    QPointer<QPushButton> staleDelete(visiblePoseButton(pane, "deletePose0"));
    interruptPoseDialog(objectName, choice, notify, [&]() {
      if (notify) {
        require(replacePoseLibrary(scene, edited, "Concurrent pose edit"),
                "native concurrent pose edit failed");
        require(staleApply && staleDelete &&
                    QMetaObject::invokeMethod(staleApply, "click", Qt::QueuedConnection) &&
                    QMetaObject::invokeMethod(staleDelete, "click", Qt::QueuedConnection),
                "could not queue actions on the replaced native pose rows");
        if (restored)
          require(undo->undo() && serialized(*scene->getPoseLibrary()) == originalBytes,
                  "concurrent pose edit could not restore its exact initial state");
      } else
        *scene->getPoseLibrary() = edited;
    }, [&]() {
      if (command == 2) imported = LibraryCmd::loadPoseSet(importPath);
      else visiblePoseButton(pane, command == 0 ? PosesPane::tr("Add Pose...") :
                                           QString("deletePose0"))->click();
    });
    require(!imported && serialized(*scene->getPoseLibrary()) == expectedBytes &&
                undo->getCurrentHistoryIndex() == index + int(notify && !restored) &&
                undo->getHistoryCount() == count + int(notify) &&
                handle->getDirtyFlag() == notify,
            "stale pose confirmation overwrote concurrent library/history/dirty state");
    auto *camera = scene->getTopXsheet()->getStageObject(target);
    require(camera->getParam(TStageObject::T_X)->getKeyframeCount() == 0 &&
                camera->getParam(TStageObject::T_Y)->getKeyframeCount() == 0,
            "queued action from a replaced pose row applied stale keys");
    if (notify) {
      const bool firstStep = restored ? undo->redo() : undo->undo();
      require(firstStep && serialized(*scene->getPoseLibrary()) ==
                  (restored ? editedBytes : originalBytes),
              "rejected pose operation contaminated concurrent edit first history step");
      const bool secondStep = restored ? undo->undo() : undo->redo();
      require(secondStep && serialized(*scene->getPoseLibrary()) == expectedBytes,
              "rejected pose operation contaminated concurrent edit undo/redo");
    }
    const TFilePath saved(QDir(folder).filePath("pose-context-edited.tnz"));
    scene->saveCopy(saved);
    ToonzScene reload;
    reload.setProject(scene->getProject());
    reload.load(saved);
    require(serialized(*reload.getPoseLibrary()) == expectedBytes,
            "concurrent ordered pose/base state failed native reload");
    pane.hide();
  }

  // A real New Scene destroys the old scene later. The pending acceptance
  // must already be invalidated, and cannot append, remove or import into the
  // new scene even when its library uses exactly the same pose names.
  const bool nativeDialogs = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
  struct RestoreDialogs {
    bool value;
    ~RestoreDialogs() { QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, value); }
  } restoreDialogs{nativeDialogs};
  QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
  for (int command = 0; command < 5; ++command) {
    auto *oldScene = initialize();
    PosesPane pane;
    pane.show();
    const QString objectName = command == 0 ? "poseNameDialog" :
        command == 1 ? "deletePoseDialog" : command == 2 ? "importPoseConflictDialog" :
        command == 3 ? "poseSetFileDialog" : "";
    const QString choice = command == 1 ? PosesPane::tr("Delete") :
        command == 2 ? QObject::tr("Replace") : command == 3 ?
        QFileDialog::tr("Open") : QObject::tr("OK");
    bool importedOrSaved = false;
    int replacementHistory = -1;
    const QDir posesFolder(LibraryCmd::getPosesFolder().getQString());
    const QStringList filesBefore = posesFolder.entryList(QDir::Files);
    interruptPoseDialog(objectName, choice, command != 4, [&]() {
      IoCmd::newScene();
      require(handle->getScene() != oldScene, "native pose context New Scene did not switch");
      require(replacePoseLibrary(handle->getScene(), edited, "New scene pose library"),
              "replacement scene pose initialization failed");
      replacementHistory = undo->getCurrentHistoryIndex();
      handle->setDirtyFlag(false);
    }, [&]() {
      if (command == 2) importedOrSaved = LibraryCmd::loadPoseSet(importPath);
      else if (command == 4) importedOrSaved = LibraryCmd::savePoseSet();
      else visiblePoseButton(pane, command == 0 ? PosesPane::tr("Add Pose...") :
          command == 1 ? QString("deletePose0") : PosesPane::tr("Load Pose Set..."))->click();
    }, [&](QDialog *dialog) {
      if (command == 4) {
        auto *name = dialog->findChild<QLineEdit *>();
        require(name, "pose Save name input missing");
        const QString uniqueName = QFileInfo(folder).fileName() + "-canceled-pose-save";
        require(!QFileInfo(posesFolder.filePath(uniqueName + ".tposes")).exists(),
                "pose Save interruption destination already exists");
        name->setText(uniqueName);
        return;
      }
      if (command != 3) return;
      auto *file = qobject_cast<QFileDialog *>(dialog);
      auto *name = file ? file->findChild<QLineEdit *>("fileNameEdit") : nullptr;
      require(name, "pose file chooser filename input missing");
      name->setText(importPath.getQString());
      require(file->selectedFiles().size() == 1 &&
                  QFileInfo(file->selectedFiles().front()).canonicalFilePath() ==
                  QFileInfo(importPath.getQString()).canonicalFilePath(),
              "pose file chooser did not select the exact fixture");
    });
    require(!importedOrSaved && serialized(*handle->getScene()->getPoseLibrary()) == editedBytes &&
                undo->getCurrentHistoryIndex() == replacementHistory &&
                !handle->getDirtyFlag() && posesFolder.entryList(QDir::Files) == filesBefore,
            "queued stale pose choice modified the replacement scene or saved an obsolete file");
    require(undo->undo() && handle->getScene()->getPoseLibrary()->isEmpty() &&
                undo->redo() && serialized(*handle->getScene()->getPoseLibrary()) == editedBytes,
            "stale pose choice contaminated replacement scene undo/redo");
    handle->setDirtyFlag(false);
    pane.hide();
  }
}

void exerciseRecovery(ToonzScene *scene) {
  auto *preferences = Preferences::instance();
  const bool oldEnabled = preferences->isAutosaveEnabled();
  const bool oldRecovery = preferences->isAutosaveToRecoveryFolderEnabled();
  struct Restore {
    Preferences *preferences; bool enabled, recovery;
    ~Restore() {
      preferences->setValue(autosaveEnabled, enabled);
      preferences->setValue(autosaveToRecoveryFolder, recovery);
    }
  } restore{preferences, oldEnabled, oldRecovery};
  preferences->setValue(autosaveEnabled, false);
  require(AutosaveRecovery::status().state == AutosaveRecovery::State::Disabled, "disabled recovery status wrong");
  require(!AutosaveRecovery::retryRecoveryCopy(), "retry wrote while recovery disabled");
  bool inspected = false;
  QObject disabledContext;
  QTimer::singleShot(0, &disabledContext, [&]() {
    auto *dialog = QApplication::activeModalWidget();
    if (dialog) {
      auto *retry = dialog->findChild<QPushButton *>("retryRecovery");
      auto *details = dialog->findChild<QLabel *>("recoveryStatusDetails");
      inspected = retry && !retry->isEnabled() && details && !details->text().isEmpty();
      dialog->close();
    }
  });
  AutosaveRecovery::showStatusDialog();
  require(inspected, "native recovery status controls missing or disabled state wrong");
  preferences->setValue(autosaveToRecoveryFolder, true);
  preferences->setValue(autosaveEnabled, true);
  auto statusText = [](AutosaveRecovery::State state) {
    if (state == AutosaveRecovery::State::Complete)
      return QObject::tr("Complete: the scene and unsaved supported assets were copied. Unchanged assets still use their original files.");
    if (state == AutosaveRecovery::State::Partial)
      return QObject::tr("Incomplete: the scene was copied, but resources below are missing. Automatic recovery will retry even without new edits.");
    return QObject::tr("Recovery failed. Your current scene remains open.");
  };
  auto retryInDialog = [&](AutosaveRecovery::State before,
                           const std::function<void()> &repair,
                           AutosaveRecovery::State after) {
    QString failure;
    bool clicked = false;
    QObject retryContext;
    QTimer::singleShot(0, &retryContext, [&]() {
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      try {
        require(dialog && dialog->objectName() == "recoveryStatusDialog",
                "native recovery status dialog did not open");
        auto *retry = dialog->findChild<QPushButton *>("retryRecovery");
        auto *details = dialog->findChild<QLabel *>("recoveryStatusDetails");
        const auto previous = AutosaveRecovery::status();
        require(previous.state == before && retry && retry->isEnabled() && details &&
                    details->text().contains(statusText(before)),
                "native recovery state text or enabled Retry is missing");
        for (const auto &resource : previous.missingResources)
          require(details->text().contains(resource), "recovery dialog omitted a missing resource");
        if (!previous.error.isEmpty())
          require(details->text().contains(previous.error), "recovery dialog omitted the failure reason");
        repair();
        retry->click();
        clicked = true;
        const auto next = AutosaveRecovery::status();
        require(next.state == after && retry->isEnabled() &&
                    details->text().contains(statusText(after)),
                "native Retry did not refresh the resulting recovery state");
        require(next.attemptedAt.isValid() && next.savedAt.isValid() &&
                    next.folder != previous.folder &&
                    QFileInfo::exists(QDir(next.folder).filePath("recovery.ini")),
                "native Retry did not publish a distinct recovery version");
        if (after == AutosaveRecovery::State::Complete)
          require(next.error.isEmpty() && next.missingResources.isEmpty(),
                  "successful Retry retained stale errors or missing resources");
      } catch (const std::exception &error) {
        failure = QString::fromUtf8(error.what());
      }
      if (dialog) dialog->close();
    });
    AutosaveRecovery::showStatusDialog();
    if (!failure.isEmpty()) throw std::runtime_error(failure.toStdString());
    require(clicked, "native enabled Retry was not clicked");
  };
  require(AutosaveRecovery::retryRecoveryCopy(), "empty scene recovery failed");
  auto complete = AutosaveRecovery::status();
  require(complete.state == AutosaveRecovery::State::Complete &&
          QFileInfo::exists(QDir(complete.folder).filePath("recovery.ini")), "complete recovery manifest/status missing");
  auto *sound = new TXshSoundLevel(L"MissingRecoveryAudio");
  sound->setType(SND_XSHLEVEL);
  sound->setScene(scene);
  scene->getLevelSet()->insertLevel(sound);
  require(!AutosaveRecovery::retryRecoveryCopy(), "missing recovery resource claimed complete");
  auto partial = AutosaveRecovery::status();
  require(partial.state == AutosaveRecovery::State::Partial && !partial.missingResources.isEmpty(), "partial recovery details missing");
  const TFilePath originalScenePath = scene->getScenePath();
  const int originalHistory = TUndoManager::manager()->getHistoryCount();
  const bool originalDirty = TApp::instance()->getCurrentScene()->getDirtyFlag();
  retryInDialog(AutosaveRecovery::State::Partial, []() {}, AutosaveRecovery::State::Partial);
  require(scene->getLevelSet()->getLevel(sound->getName()) == sound && sound->getPath().isEmpty(),
          "partial Retry removed or relocated the unsaved resource");
  retryInDialog(AutosaveRecovery::State::Partial,
                [&]() { scene->getLevelSet()->removeLevel(sound); },
                AutosaveRecovery::State::Complete);
  require(AutosaveRecovery::status().folder != complete.folder, "repeated recovery overwrote its previous version");

  // A file occupying the recovery root is a portable filesystem failure; it
  // does not rely on permissions that an elevated CI process could bypass.
  AutosaveRecovery::endSession();
  const QString root = (ToonzFolder::getMyModuleDir() + "recovery").getQString();
  const QString held = root + ".native-workflow-held";
  require(!QFileInfo::exists(held) && QDir().rename(root, held),
          "cannot stage the disposable recovery root failure");
  struct RestoreRecoveryRoot {
    QString root, held;
    bool pending = true;
    bool restore() {
      if (!pending) return true;
      if (QFileInfo::exists(root) && !QFile::remove(root)) return false;
      if (!QDir().rename(held, root)) return false;
      pending = false;
      return true;
    }
    ~RestoreRecoveryRoot() { restore(); }
  } restoreRoot{root, held};
  QFile obstruction(root);
  require(obstruction.open(QIODevice::WriteOnly) && obstruction.write("fixture") == 7,
          "cannot obstruct the disposable recovery root");
  obstruction.close();
  const auto previousComplete = AutosaveRecovery::status();
  require(!AutosaveRecovery::retryRecoveryCopy(), "obstructed recovery root claimed success");
  const auto failed = AutosaveRecovery::status();
  require(failed.state == AutosaveRecovery::State::Failed && !failed.error.isEmpty() &&
              failed.folder == previousComplete.folder && failed.savedAt == previousComplete.savedAt,
          "failed recovery lost the last complete-copy status or error");
  retryInDialog(AutosaveRecovery::State::Failed, [&]() {
    require(restoreRoot.restore(), "cannot restore the disposable recovery root");
  }, AutosaveRecovery::State::Complete);
  require(TApp::instance()->getCurrentScene()->getScene() == scene &&
              scene->getScenePath() == originalScenePath &&
              TApp::instance()->getCurrentScene()->getDirtyFlag() == originalDirty &&
              TUndoManager::manager()->getHistoryCount() == originalHistory,
          "recovery Retry changed the open scene, source path, dirty state or undo history");
}

void exerciseStoryboardPreviews(ToonzScene* scene) {
  // Empty first frames use numbered placeholders, so this exercises the same
  // viewport queue without depending on the renderer or a warm icon cache.
  constexpr int count = 128;
  auto* tags          = scene->getXsheet()->getNavigationTags();
  require(tags->getCount() == 0,
          "storyboard preview fixture needs an empty sheet");
  for (int i = 0; i < count; ++i) tags->addTag(i);

  StoryboardPane pane;
  auto* cards  = pane.findChild<QListWidget*>();
  auto* camera = pane.findChild<QCheckBox*>();
  require(cards && camera, "storyboard preview controls missing");
  const QSignalBlocker keepPreference(camera);
  camera->setChecked(false);
  pane.resize(640, 350);
  pane.show();
  require(cards->count() == 0, "storyboard built cards synchronously on show");

  auto* tool = TApp::instance()->getCurrentTool();
  tool->setToolBusy(true);
  const bool tick   = QMetaObject::invokeMethod(&pane, "advanceThumbnails",
                                                Qt::DirectConnection);
  const bool paused = cards->count() == 0;
  tool->setToolBusy(false);
  require(tick && paused, "storyboard advanced during a stroke");

  auto waitForCard = [&](int row) {
    QEventLoop ready;
    QTimer poll;
    auto loaded = [&] {
      return cards->count() == count && !cards->item(row)->icon().isNull();
    };
    QObject::connect(&poll, &QTimer::timeout, &ready, [&] {
      if (loaded()) ready.quit();
    });
    poll.start(20);
    QTimer::singleShot(10000, &ready, &QEventLoop::quit);
    ready.exec(QEventLoop::ExcludeUserInputEvents);
    require(loaded(), "storyboard did not resume visible previews");
  };
  waitForCard(0);
  require(cards->item(count - 1)->icon().isNull(),
          "storyboard requested offscreen previews on show");
  cards->scrollToBottom();
  waitForCard(count - 1);
  require(cards->item(count / 2)->icon().isNull(),
          "storyboard requested skipped previews on scroll");
  // A row-header edit can precede a frame switch without a sheet signal.
  tags->setTagLabel(0, QStringLiteral("Updated tag"));
  tool->setToolBusy(true);
  const bool frame =
      QMetaObject::invokeMethod(&pane, "onFrameSwitched", Qt::DirectConnection);
  tool->setToolBusy(false);
  const bool resumed = QMetaObject::invokeMethod(&pane, "advanceThumbnails",
                                                 Qt::DirectConnection);
  require(frame && resumed && cards->item(0) &&
              cards->item(0)->text().contains(QStringLiteral("Updated tag")),
          "storyboard missed a tag change during input");
  pane.hide();
  require(cards->count() == 0, "hidden storyboard retained its cards");
  tags->clearTags();
}

void exerciseTiming(ToonzScene *scene, QMainWindow *window, const QString &folder) {
  auto *app = TApp::instance();
  TXsheet *sheet = scene->getXsheet();
  auto *level = scene->createNewLevel(PLI_XSHLEVEL, L"StoryboardFixture")->getSimpleLevel();
  for (int row = 0; row < 6; ++row) {
    level->setFrame(TFrameId(row + 1), TVectorImageP(new TVectorImage));
    require(sheet->setCell(row, 0, TXshCell(level, TFrameId(row + 1))), "storyboard exposure fixture failed");
  }
  sheet->getNavigationTags()->addTag(0, "First");
  sheet->getNavigationTags()->addTag(2, "Second");
  auto *camera = sheet->getStageObject(TStageObjectId::CameraId(0));
  auto *curve = camera->getParam(TStageObject::T_X);
  TDoubleKeyframe start(0, 0), end(5, 50);
  start.m_type = end.m_type = TDoubleKeyframe::Linear;
  curve->setKeyframe(start); curve->setKeyframe(end);
  auto *rigObject = sheet->getStageObject(TStageObjectId::ColumnId(0));
  rigObject->getPinnedRangeSet()->setRange(0, 1);
  auto *rig = rigObject->getParam(TStageObject::T_Angle);
  TDoubleKeyframe hold(0, 20), last(5, 40);
  hold.m_type = last.m_type = TDoubleKeyframe::Constant;
  rig->setKeyframe(hold); rig->setKeyframe(last);
  auto *sound = new TXshSoundLevel(L"StoryboardAudio");
  sound->setType(SND_XSHLEVEL);
  sound->setScene(scene);
  sound->setFrameRate(24.0);
  const TFilePath audioPath(QDir(folder).filePath("storyboard.wav"));
  require(TSoundTrackWriter::save(audioPath,
      TSoundTrack::create(24000, 16, 1, 6000, TSound::INT)), "audio fixture file write failed");
  sound->setPath(audioPath);
  sound->loadSoundTrack(audioPath);
  require(sound->getFrameCount() == 6, "audio fixture duration wrong");
  scene->getLevelSet()->insertLevel(sound);
  for (int row = 0; row < 6; ++row)
    require(sheet->setCell(row, 1, TXshCell(sound, TFrameId(row))), "storyboard audio fixture failed");
  app->getCurrentColumn()->setColumnIndex(0);
  app->getCurrentFrame()->setFrame(3);
  QString error;
  require(moveStoryboardTiming(sheet, 0, 1, 6, &error), "native storyboard move failed");
  require(curve->getKeyframe(0).m_frame == 0, "frame-zero move introduced negative keys");
  const int source[] = {2, 3, 4, 5, 0, 1};
  for (int row = 0; row < 6; ++row) {
    require(sheet->getCell(row, 0).getFrameId().getNumber() == source[row] + 1, "storyboard picture permutation wrong");
    require(sheet->getCell(row, 1).getFrameId().getNumber() == source[row], "storyboard sound source offset wrong");
    requireNear(curve->getValue(row), source[row] * 10.0, "storyboard camera timing wrong");
    requireNear(rig->getValue(row), source[row] == 5 ? 40 : 20, "storyboard rig hold wrong");
  }
  require(rigObject->getPinnedRangeSet()->isPinned(4) &&
          !rigObject->getPinnedRangeSet()->isPinned(0), "rig pin ranges did not follow storyboard timing");
  requireNear(curve->getValue(0.5), 25, "native interpolation was lost inside panel");
  requireNear(curve->getValue(3.5), 50, "panel boundary must hold final frame");
  require(app->getCurrentFrame()->getFrame() == 3 && app->getCurrentColumn()->getColumnIndex() == 0,
          "storyboard move changed active selection");
  require(sheet->getNavigationTags()->getTagLabel(4) == "First", "storyboard tag timing wrong");
  require(TUndoManager::manager()->undo(), "storyboard undo missing");
  require(rigObject->getPinnedRangeSet()->isPinned(0) &&
          !rigObject->getPinnedRangeSet()->isPinned(4), "rig pin undo failed");
  require(curve->getKeyframeCount() == 2 && curve->getKeyframe(0).m_type == TDoubleKeyframe::Linear,
          "storyboard undo did not restore original curve");
  for (int row = 0; row < 6; ++row)
    require(sheet->getCell(row, 1).getFrameId().getNumber() == row, "storyboard undo did not restore audio clip");
  require(TUndoManager::manager()->redo() && TUndoManager::manager()->undo(), "repeated storyboard undo/redo failed");
  sheet->getColumn(0)->lock(true);
  const int history = TUndoManager::manager()->getCurrentHistoryIndex();
  require(!moveStoryboardTiming(sheet, 0, 1, 6, &error) && !error.isEmpty(), "locked storyboard move was not blocked");
  require(TUndoManager::manager()->getCurrentHistoryIndex() == history, "failed move changed history");
  sheet->getColumn(0)->lock(false);

  // Invalid driven samples must fail before the undo transaction, even when
  // the interactive preview returned a finite fallback or earlier rows were
  // already sampled successfully. Preserve picture/audio cells and authored
  // curve fields, pin/tag state, dirty flag, selection and the full history.
  const TDoubleParamP numericBefore = new TDoubleParam(*curve);
  auto setDriven = [&](const std::string &text) {
    curve->copy(numericBefore.getPointer());
    auto driven = curve->getKeyframe(0);
    driven.m_type = TDoubleKeyframe::Expression;
    driven.m_expressionText = text;
    curve->setKeyframe(0, driven);
  };
  for (const auto &text : {std::string("sin("),
           TExpression::makeSeExprText("unknown_function(frame)"),
           std::string("1/(f-4)"), TExpression::makeSeExprText("1/(frame-4)")}) {
    setDriven(text);
    const TDoubleParamP before = new TDoubleParam(*curve);
    const TDoubleParamP rigBefore = new TDoubleParam(*rig);
    const int beforeIndex = TUndoManager::manager()->getCurrentHistoryIndex();
    const int beforeCount = TUndoManager::manager()->getHistoryCount();
    app->getCurrentScene()->setDirtyFlag(false);
    for (int repeat = 0; repeat < 2; ++repeat) {
      require(!moveStoryboardTiming(sheet, 0, 1, 6, &error, true) && !error.isEmpty(),
              "invalid expression fallback was baked into storyboard timing");
      require(TUndoManager::manager()->getCurrentHistoryIndex() == beforeIndex &&
                  TUndoManager::manager()->getHistoryCount() == beforeCount &&
                  !app->getCurrentScene()->getDirtyFlag(),
              "rejected storyboard bake changed history or dirty state");
      require(curve->getKeyframeCount() == before->getKeyframeCount() &&
                  rig->getKeyframeCount() == rigBefore->getKeyframeCount(),
              "rejected storyboard bake changed source key count");
      for (int key = 0; key < curve->getKeyframeCount(); ++key)
        require(sameKey(curve->getKeyframe(key), before->getKeyframe(key)),
                "rejected storyboard bake changed expression source or metadata");
      for (int key = 0; key < rig->getKeyframeCount(); ++key)
        require(sameKey(rig->getKeyframe(key), rigBefore->getKeyframe(key)),
                "rejected storyboard bake changed another animation track");
      for (int row = 0; row < 6; ++row) {
        require(sheet->getCell(row, 0) == TXshCell(level, TFrameId(row + 1)),
                "rejected storyboard bake moved an exposure");
        require(sheet->getCell(row, 1) == TXshCell(sound, TFrameId(row)),
                "rejected storyboard bake moved an audio slice");
      }
      require(rigObject->getPinnedRangeSet()->isPinned(0) &&
                  !rigObject->getPinnedRangeSet()->isPinned(4) &&
                  sheet->getNavigationTags()->getTagLabel(0) == "First" &&
                  sheet->getNavigationTags()->getTagLabel(2) == "Second" &&
                  app->getCurrentFrame()->getFrame() == 3 &&
                  app->getCurrentColumn()->getColumnIndex() == 0,
              "rejected storyboard bake changed pins, tags or editing context");
    }
  }
  for (const auto &text : {std::string("f*2"), TExpression::makeSeExprText("frame*2")}) {
    setDriven(text);
    // Native undo notifications redraw the camera and may resolve its display
    // unit. Establish that ordinary valid preview state before the snapshot.
    (void)curve->getValue(0);
    const TDoubleParamP before = new TDoubleParam(*curve);
    const int beforeIndex = TUndoManager::manager()->getCurrentHistoryIndex();
    require(moveStoryboardTiming(sheet, 0, 1, 6, &error, true),
            "valid driven storyboard bake failed");
    require(TUndoManager::manager()->getCurrentHistoryIndex() == beforeIndex + 1,
            "driven storyboard bake was not one undo transaction");
    const TUnit *unit = curve->getMeasure() ? curve->getMeasure()->getCurrentUnit() : nullptr;
    for (int row = 0; row < 6; ++row) {
      const double expressionValue = (source[row] + 1) * 2.0;
      requireNear(curve->getValue(row), unit ? unit->convertFrom(expressionValue) : expressionValue,
                  "valid storyboard expression bake changed sampled output");
      require(sheet->getCell(row, 0) == TXshCell(level, TFrameId(source[row] + 1)) &&
                  sheet->getCell(row, 1) == TXshCell(sound, TFrameId(source[row])),
              "valid driven bake lost picture/audio correspondence");
    }
    require(TUndoManager::manager()->undo() && TUndoManager::manager()->redo() &&
                TUndoManager::manager()->undo(), "driven storyboard repeated undo/redo failed");
    require(curve->getKeyframeCount() == before->getKeyframeCount(),
            "driven storyboard undo lost source keys");
    for (int key = 0; key < curve->getKeyframeCount(); ++key)
      require(sameKey(curve->getKeyframe(key), before->getKeyframe(key)),
              "driven storyboard undo lost original expression metadata");
  }
  curve->copy(numericBefore.getPointer());

  auto *column = sheet->getColumn(0)->getLevelColumn();
  auto *remapCurve = column->getTimeRemapParam();
  auto *tree = sheet->getStageObjectTree();
  int referenceIndex = 0;
  while (tree->getStageObject(TStageObjectId::PegbarId(referenceIndex), false)) ++referenceIndex;
  const auto referenceId = TStageObjectId::PegbarId(referenceIndex);
  auto *referenceOwner = tree->getStageObject(referenceId, true);
  auto *referenceSource = referenceOwner->getParam(TStageObject::T_X);
  const std::string referenceMeasure = referenceSource->getMeasureName();
  auto setReference = [&](const std::string &text) {
    referenceSource->clearKeyframes();
    referenceSource->setMeasureName("");
    TDoubleKeyframe first(0, 0), last(5, 0);
    first.m_type = TDoubleKeyframe::Expression;
    first.m_expressionText = text;
    referenceSource->setKeyframe(first);
    referenceSource->setKeyframe(last);
    referenceSource->setMeasureName(referenceMeasure);
  };
  // An unused pegbar and selected sound column isolate this batch-only cold
  // unit check from interactive camera placement and remap-label reads during
  // successful undo notifications. No active column is parented to the pegbar.
  app->getCurrentColumn()->setColumnIndex(1);
  setReference("f");
  TDoubleKeyframe remapReference(0, 0), remapEnd(5, 0);
  remapReference.m_type = TDoubleKeyframe::Expression;
  remapReference.m_expressionText = "peg" + std::to_string(referenceIndex + 1) + ".x";
  remapCurve->setKeyframe(remapReference);
  remapCurve->setKeyframe(remapEnd);
  column->setTimeRemapEnabled(true);
  const TDoubleParamP remapBefore = new TDoubleParam(*remapCurve);
  const TDoubleParamP referenceBefore = new TDoubleParam(*referenceSource);
  require(referenceSource->getKeyframe(0).m_unitName.empty(), "remap reference fixture unit was already authored");
  require(moveStoryboardTiming(sheet, 0, 1, 6, &error, true), "valid referenced remap bake failed");
  for (int row = 0; row < 6; ++row)
    require(column->getRemappedCell(row) == TXshCell(level, TFrameId(source[row] + 1)),
            "checked remap sample lost original drawing correspondence");
  require(TUndoManager::manager()->undo(), "referenced remap undo missing");
  require(referenceSource->getKeyframeCount() == referenceBefore->getKeyframeCount() &&
              remapCurve->getKeyframeCount() == remapBefore->getKeyframeCount(),
          "referenced remap undo lost source keys");
  for (int key = 0; key < referenceSource->getKeyframeCount(); ++key)
    require(sameKey(referenceSource->getKeyframe(key), referenceBefore->getKeyframe(key)),
            "remap sampling authored source unit metadata or lost reference data");
  for (int key = 0; key < remapCurve->getKeyframeCount(); ++key)
    require(sameKey(remapCurve->getKeyframe(key), remapBefore->getKeyframe(key)),
            "referenced remap undo changed its original keys");
  setReference("sin(");
  const TDoubleParamP invalidReferenceBefore = new TDoubleParam(*referenceSource);
  const int remapHistory = TUndoManager::manager()->getCurrentHistoryIndex();
  const int remapCount = TUndoManager::manager()->getHistoryCount();
  app->getCurrentScene()->setDirtyFlag(false);
  require(!moveStoryboardTiming(sheet, 0, 1, 6, &error, true) && !error.isEmpty(),
          "referenced remap failure was accepted");
  require(TUndoManager::manager()->getCurrentHistoryIndex() == remapHistory &&
              TUndoManager::manager()->getHistoryCount() == remapCount &&
              !app->getCurrentScene()->getDirtyFlag(), "failed remap bake changed transaction state");
  require(referenceSource->getKeyframeCount() == invalidReferenceBefore->getKeyframeCount() &&
              remapCurve->getKeyframeCount() == remapBefore->getKeyframeCount(),
          "failed remap bake changed source key counts");
  for (int key = 0; key < referenceSource->getKeyframeCount(); ++key)
    require(sameKey(referenceSource->getKeyframe(key), invalidReferenceBefore->getKeyframe(key)),
            "failed remap bake changed referenced source metadata");
  for (int key = 0; key < remapCurve->getKeyframeCount(); ++key)
    require(sameKey(remapCurve->getKeyframe(key), remapBefore->getKeyframe(key)),
            "failed remap bake changed reference source");
  for (int row = 0; row < 6; ++row)
    require(sheet->getCell(row, 0) == TXshCell(level, TFrameId(row + 1)) &&
                sheet->getCell(row, 1) == TXshCell(sound, TFrameId(row)),
            "failed remap bake changed picture/audio cells");
  remapCurve->clearKeyframes();
  referenceSource->clearKeyframes();
  tree->removeStageObject(referenceId);
  app->getCurrentColumn()->setColumnIndex(0);
  column->setTimeRemapEnabled(true);
  column->getTimeRemapParam()->setValue(0, 6);
  column->getTimeRemapParam()->setValue(5, 1);
  app->getCurrentFrame()->setFrame(0);
  app->getCurrentXsheet()->notifyXsheetChanged();
  BaseViewerPanel *viewer = nullptr;
  for (auto *candidate : window->findChildren<BaseViewerPanel *>())
    if (candidate->isVisible()) { viewer = candidate; break; }
  require(viewer, "visible native viewer is missing");
  auto *label = viewer->findChild<QLabel *>("viewerTimeRemapStatus");
  require(label && !label->isHidden() && label->text().contains("6"), "source/playback timing readback missing");
  require(sheet->getCell(0, 0).getFrameId() == TFrameId(1), "timing readback changed editable source");

  // Drive context signals, never the title-refresh slot. The two columns use
  // the identical level and drawing, suppressing the incidental level-switch
  // signal that previously hid this stale-readback bug.
  const QString originalTiming = label->text();
  for (int row = 0; row < 6; ++row)
    require(sheet->setCell(row, 2, TXshCell(level, TFrameId(row + 1))),
            "same-level timing column fixture failed");
  app->getCurrentColumn()->setColumnIndex(2);
  require(label->isHidden(), "same-level column switch retained another column's remap label");
  auto *otherColumn = sheet->getColumn(2)->getLevelColumn();
  otherColumn->getTimeRemapParam()->setValue(0, 2);
  otherColumn->getTimeRemapParam()->setValue(5, 2);
  otherColumn->setTimeRemapEnabled(true);
  app->getCurrentXsheet()->notifyXsheetChanged();
  require(!label->isHidden() && label->text() != originalTiming &&
              label->text().contains("source row 2"),
          "active same-level column timing was not displayed");
  app->getCurrentColumn()->setColumnIndex(0);
  require(label->text() == originalTiming, "same-level return did not restore original timing readback");
  app->getCurrentFrame()->setFrame(5);
  require(label->text().contains("Output frame 6") && label->text().contains("source row 1"),
          "frame transition retained stale source/playback timing");
  app->getCurrentFrame()->setFrame(0);
  viewer->enableFullPreview(true);
  require(label->text().contains("Previewing remapped timing"), "preview transition did not update timing mode");
  viewer->enableFullPreview(false);
  require(label->text() == originalTiming, "preview exit did not restore editing timing mode");
  sheet->removeColumn(2);

  // Enter an actual child stack whose selected cell still uses the same asset
  // and whose remap differs. No column/frame/level change can mask a missing
  // xsheetSwitched subscription here.
  auto *timingChild = new TXshChildLevel(L"TimingReadbackChild");
  // TXshChildLevel owns a freshly constructed xsheet; setScene associates it
  // with the parent scene as well as the level itself.
  timingChild->setScene(scene);
  scene->getLevelSet()->insertLevel(timingChild);
  auto *childSheet = timingChild->getXsheet();
  for (int row = 0; row < 6; ++row)
    require(childSheet->setCell(row, 0, TXshCell(level, TFrameId(row + 1))),
            "nested timing readback fixture failed");
  auto *childColumn = childSheet->getColumn(0)->getLevelColumn();
  childColumn->getTimeRemapParam()->setValue(0, 4);
  childColumn->getTimeRemapParam()->setValue(5, 4);
  childColumn->setTimeRemapEnabled(true);
  require(sheet->setCell(0, 2, TXshCell(timingChild, TFrameId(1))), "nested timing exposure failed");
  require(scene->getChildStack()->openChild(0, 2), "cannot enter timing child");
  app->getCurrentXsheet()->setXsheet(scene->getXsheet());
  require(app->getCurrentXsheet()->getXsheet() == childSheet &&
              !label->isHidden() && label->text().contains("source row 4"),
          "same-level child entry retained parent source/playback timing");
  int parentRow = -1, parentColumn = -1;
  require(scene->getChildStack()->closeChild(parentRow, parentColumn), "cannot leave timing child");
  app->getCurrentXsheet()->setXsheet(scene->getXsheet());
  require(app->getCurrentXsheet()->getXsheet() == sheet && label->text() == originalTiming,
          "same-level child exit retained child source/playback timing");
  sheet->removeColumn(2);
  scene->getLevelSet()->removeLevel(timingChild);

  require(!moveStoryboardTiming(sheet, 0, 1, 6, &error), "native mode silently baked remapped timing");
  std::vector<TFrameId> playback;
  for (int row = 0; row < 6; ++row) playback.push_back(column->getRemappedCell(row).getFrameId());
  require(moveStoryboardTiming(sheet, 0, 1, 6, &error, true), "opt-in remapped storyboard move failed");
  for (int row = 0; row < 6; ++row)
    require(column->getRemappedCell(row).getFrameId() == playback[source[row]],
            "rebased time remap lost picture/source correspondence");
  require(sheet->getFrameCount() == 6, "rebased time remap changed scene duration");
  require(TUndoManager::manager()->undo(), "remapped timing undo missing");
  require(column->isTimeRemapEnabled() && column->getTimeRemapParam()->getKeyframeCount() == 2,
          "remapped timing undo lost original curve");
  column->setTimeRemapEnabled(false);
  app->getCurrentXsheet()->notifyXsheetChanged();
  require(label->isHidden(), "timing readback remains after remap disabled");

  curve->deleteKeyframe(5);
  TDoubleKeyframe cycleEnd(2, 20);
  cycleEnd.m_type = TDoubleKeyframe::Linear;
  curve->setKeyframe(cycleEnd);
  camera->enableCycle(true);
  std::vector<double> cycled;
  for (int row = 0; row < 6; ++row) cycled.push_back(curve->getValue(camera->paramsTime(row)));
  require(!moveStoryboardTiming(sheet, 0, 1, 6, &error), "native mode silently baked stage cycle");
  require(moveStoryboardTiming(sheet, 0, 1, 6, &error, true), "opt-in stage cycle move failed");
  require(!camera->isCycleEnabled(), "baked stage cycle still wraps sampled timing");
  for (int row = 0; row < 6; ++row)
    requireNear(curve->getValue(row), cycled[source[row]], "stage cycle bake changed scene-frame output");
  require(TUndoManager::manager()->undo() && camera->isCycleEnabled() && curve->getKeyframeCount() == 2,
          "stage cycle undo did not restore cycle and original keys");
  camera->enableCycle(false);
  curve->enableCycle(true);
  cycled.clear();
  for (int row = 0; row < 6; ++row) cycled.push_back(curve->getValue(row));
  require(moveStoryboardTiming(sheet, 0, 1, 6, &error, true), "parameter cycle bake move failed");
  require(!curve->isCycleEnabled(), "baked parameter cycle still enabled");
  for (int row = 0; row < 6; ++row)
    requireNear(curve->getValue(row), cycled[source[row]], "parameter cycle bake changed scene-frame output");
  require(TUndoManager::manager()->undo() && curve->isCycleEnabled(), "parameter cycle undo failed");
  curve->enableCycle(false);
}

void exportThroughNativeCommand(const char *command, const QString &destination,
                                const QStringList &choices) {
  int handled = 0;
  bool selectedFile = false, matched = true;
  QString mismatch;
  const QString outputName = QFileInfo(destination).fileName();
  std::cerr << "animation-workflow: exporter " << command << " destination="
            << outputName.toStdString() << std::endl;
  auto describe = [&](QDialog *dialog, const QString &expected) {
    QStringList details;
    details << QString("dialog=%1 object=%2 title=%3 expected=%4")
                   .arg(dialog->metaObject()->className(), dialog->objectName(),
                        dialog->windowTitle(), expected);
    for (auto *button : dialog->findChildren<QPushButton *>())
      details << QString("button object=%1 text=%2 visible=%3 enabled=%4")
                     .arg(button->objectName(), button->text())
                     .arg(button->isVisible()).arg(button->isEnabled());
    for (auto *label : dialog->findChildren<QLabel *>())
      if (!label->text().isEmpty()) details << label->text().left(400);
    for (auto *text : dialog->findChildren<QTextEdit *>())
      details << text->toPlainText().left(400);
    return details.join("; ").replace(QFileInfo(destination).absolutePath(), "<fixture>")
        .replace('\n', ' ').left(1800);
  };
  QTimer timer;
  QObject::connect(&timer, &QTimer::timeout, [&]() {
    QWidget *modal = QApplication::activeModalWidget();
    if (!modal || dynamic_cast<DVGui::ProgressDialog *>(modal)) return;
    if (auto *file = dynamic_cast<GenericSaveFilePopup *>(modal)) {
      if (selectedFile) return;
      selectedFile = true;
      file->setFolder(TFilePath(QFileInfo(destination).absolutePath()));
      file->setFilename(TFilePath(QFileInfo(destination).fileName()));
      if (auto *check = file->findChild<QCheckBox *>("svgRenderScene")) check->setChecked(false);
      if (auto *check = file->findChild<QCheckBox *>("svgEmbedImages")) check->setChecked(true);
      if (auto *check = file->findChild<QCheckBox *>("svgOpenBrowser")) check->setChecked(false);
      if (auto *check = file->findChild<QCheckBox *>("svgRasterizeVectors")) check->setChecked(false);
      QTimer::singleShot(0, file, &FileBrowserPopup::onOkPressed);
      return;
    }
    auto *dialog = qobject_cast<QDialog *>(modal);
    if (!dialog) return;
    if (handled >= choices.size()) {
      matched = false;
      mismatch = describe(dialog, "no further dialog");
      dialog->reject();
      return;
    }
    const QString choice = choices[handled++];
    for (auto *button : dialog->findChildren<QPushButton *>())
      if (button->isVisible() && (button->objectName() == choice || button->text().remove('&') == choice)) {
        button->click();
        return;
      }
    matched = false;
    mismatch = describe(dialog, choice);
    dialog->reject();
  });
  timer.start(0);
  CommandManager::instance()->execute(command);
  timer.stop();
  if (!selectedFile || !matched || handled != choices.size())
    throw std::runtime_error(QString(
        "native exporter workflow controls did not match: command=%1 output=%2 "
        "fileSelected=%3 choices=%4/%5; %6")
        .arg(command, outputName).arg(selectedFile).arg(handled).arg(choices.size())
        .arg(mismatch).toStdString());
}
QByteArray fileBytes(const QString &path) {
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "native exporter did not write destination");
  return file.readAll();
}
void exerciseExports(ToonzScene *scene, const QString &folder) {
  scene->getCurrentCamera()->setRes(TDimension(32, 32));
  auto *level = scene->getXsheet()->getCell(0, 0).m_level->getSimpleLevel();
  require(level && level->getPalette(), "export fixture vector palette missing");
  for (const auto &fid : level->getFids()) {
    TVectorImageP image = level->getFrame(fid, true);
    require(bool(image), "export fixture drawing missing");
    image->setPalette(level->getPalette());
    std::vector<TThickPoint> points{TThickPoint(-8, 0, 2), TThickPoint(0, 0, 2), TThickPoint(8, 0, 2)};
    auto *stroke = new TStroke(points);
    stroke->setStyle(1);
    image->addStroke(stroke);
  }
  // The real exporter reports the fixture's sound track as unsupported.
  const QString cancelJson = QDir(folder).filePath("cancel-export.json");
  exportThroughNativeCommand(MI_ExportLottie, cancelJson, {"cancelExportFidelity"});
  require(!QFileInfo::exists(cancelJson) && !QFileInfo::exists(QDir(folder).filePath("cancel-export_images")),
          "Lottie cancel created output files");
  const QString json = QDir(folder).filePath("animation.json");
  exportThroughNativeCommand(MI_ExportLottie, json, {"exportSupportedContent", QObject::tr("OK")});
  const QByteArray jsonBytes = fileBytes(json);
  const auto parsed = QJsonDocument::fromJson(jsonBytes);
  require(parsed.isObject() && !parsed.object().value("layers").toArray().isEmpty(),
          "Lottie consent did not write animation layers");
  exportThroughNativeCommand(MI_ExportLottie, json,
      {QObject::tr("Overwrite"), "cancelExportFidelity"});
  require(fileBytes(json) == jsonBytes, "Lottie cancellation overwrote an existing destination");

  const QString cancelSvg = QDir(folder).filePath("cancel-export.svg");
  exportThroughNativeCommand(MI_ExportAnimatedSVG, cancelSvg, {"cancelExportFidelity"});
  require(!QFileInfo::exists(cancelSvg) && !QFileInfo::exists(QDir(folder).filePath("cancel-export_files")),
          "SVG cancel created output files");
  const QString svg = QDir(folder).filePath("rendered-animation.svg");
  exportThroughNativeCommand(MI_ExportAnimatedSVG, svg, {"renderSceneForExport"});
  const QByteArray svgBytes = fileBytes(svg);
  require(svgBytes.contains("data:image/png;base64,"), "rendered SVG fallback did not embed rendered frames");
  QXmlStreamReader xml(svgBytes);
  while (!xml.atEnd()) xml.readNext();
  require(!xml.hasError(), "rendered SVG output is not well-formed XML");
  const QString assets = QDir(folder).filePath("asset-animation.svg");
  exportThroughNativeCommand(MI_ExportAnimatedSVG, assets, {"exportSupportedContent"});
  require(fileBytes(assets).contains("<svg"), "supported SVG asset export did not write animation");
}

void exerciseNativeTimingBoundaries(ToonzScene *scene) {
  auto *sheet = scene->getXsheet();
  auto *curve = sheet->getStageObject(TStageObjectId::CameraId(0))->getParam(TStageObject::T_Y);
  for (int frame : {-4, -1, 0, 1, 2, 3, 4, 8, 10}) {
    TDoubleKeyframe key(frame, frame * 3.0);
    key.m_type = (frame == -4 || frame == -1 || frame == 8 || frame == 10)
                     ? TDoubleKeyframe::SpeedInOut : TDoubleKeyframe::Linear;
    key.m_speedIn = TPointD(-0.3, -0.6);
    key.m_speedOut = TPointD(0.4, 0.8);
    key.m_linkedHandles = true;
    curve->setKeyframe(key);
  }
  std::vector<TDoubleKeyframe> originals;
  for (int i = 0; i < curve->getKeyframeCount(); ++i) originals.push_back(curve->getKeyframe(i));
  const auto outsideBefore = curve->getKeyframeAt(-4);
  const auto outsideAfter = curve->getKeyframeAt(8);
  const auto outsideLast = curve->getKeyframeAt(10);
  const double beforeSample = curve->getValue(-2.5), afterSample = curve->getValue(9.0);
  QString error;
  require(moveStoryboardTiming(sheet, 1, 2, 5, &error), "native interior storyboard move failed");
  require(sameKey(curve->getKeyframeAt(-4), outsideBefore) &&
          sameKey(curve->getKeyframeAt(8), outsideAfter) &&
          sameKey(curve->getKeyframeAt(10), outsideLast),
          "native storyboard move changed untouched keys or handle links");
  requireNear(curve->getValue(-2.5), beforeSample, "native move changed samples before cut neighbours");
  requireNear(curve->getValue(9.0), afterSample, "native move changed samples after cut neighbours");
  require(TUndoManager::manager()->undo(), "interior timing undo failed");
  require(curve->getKeyframeCount() == int(originals.size()), "interior timing undo changed key count");
  for (size_t i = 0; i < originals.size(); ++i)
    require(sameKey(curve->getKeyframe(int(i)), originals[i]), "interior timing undo changed original key fields");
  curve->clearKeyframes();
}

// AUD-N5: the TApp-free core plans, prepares, applies and reverts a storyboard
// move without the editor's history, dirty flag or notifications, and reports
// the same blockers the editor shows.
void exerciseStoryboardTimingCore(ToonzScene *scene) {
  auto *sheet = scene->getXsheet();
  require(sheet->getFrameCount() >= 6, "storyboard core fixture needs six rows");
  auto *camera = sheet->getStageObject(TStageObjectId::CameraId(0));
  auto *curve = camera->getParam(TStageObject::T_Y);
  for (int frame : {0, 2, 4, 6}) {
    TDoubleKeyframe key(frame, frame * 5.0);
    key.m_type = TDoubleKeyframe::Linear;
    curve->setKeyframe(key);
  }
  const TDoubleParamP original = new TDoubleParam(*curve);
  const int columns = sheet->getColumnCount();
  std::vector<std::vector<TXshCell>> cellsBefore(columns, std::vector<TXshCell>(7));
  for (int c = 0; c < columns; ++c)
    for (int row = 0; row < 7; ++row) cellsBefore[c][row] = sheet->getCell(row, c);
  auto sameCell = [](const TXshCell &a, const TXshCell &b) {
    return a.m_level.getPointer() == b.m_level.getPointer() && a.m_frameId == b.m_frameId;
  };

  require(StoryboardTiming::planMove(sheet, 3, 1, 5, false).blockers.size() == 1 &&
              !StoryboardTiming::planMove(sheet, 3, 1, 5, false).valid,
          "inverted storyboard range was not refused as invalid");
  require(StoryboardTiming::planMove(sheet, 1, 2, 3, false).inPlace,
          "storyboard core did not recognise an in-place request");

  auto plan = StoryboardTiming::planMove(sheet, 1, 2, 5, false);
  const std::vector<int> expectedSource{3, 4, 1, 2};
  require(plan.ready() && plan.start == 1 && plan.source == expectedSource,
          "storyboard core permutation wrong");
  const StoryboardTiming::CurveEntry *entry = nullptr;
  for (const auto &candidate : plan.curves)
    if (candidate.curve == curve) entry = &candidate;
  require(entry && entry->owner == StoryboardTiming::CurveOwner::StageObject &&
              entry->stageObject == camera && !entry->baked,
          "storyboard core lost the camera curve or its owner");

  const int history = TUndoManager::manager()->getHistoryCount();
  TApp::instance()->getCurrentScene()->setDirtyFlag(false);
  auto transaction = StoryboardTiming::prepareMove(sheet, plan);
  transaction->apply(true);
  require(TUndoManager::manager()->getHistoryCount() == history &&
              !TApp::instance()->getCurrentScene()->getDirtyFlag(),
          "storyboard core touched the editor's history or dirty flag");
  for (int row = 1; row <= 4; ++row) {
    const int source = plan.source[row - plan.start];
    for (int c = 0; c < columns; ++c)
      require(sameCell(sheet->getCell(row, c), cellsBefore[c][source]),
              "storyboard core cell permutation wrong");
    requireNear(curve->getValue(row), original->getValue(source),
                "storyboard core curve value wrong at a moved row");
  }
  for (int row : {0, 5, 6}) {
    requireNear(curve->getValue(row), original->getValue(row),
                "storyboard core changed a curve value outside the window");
    for (int c = 0; c < columns; ++c)
      require(sameCell(sheet->getCell(row, c), cellsBefore[c][row]),
              "storyboard core moved a cell outside the window");
  }
  transaction->apply(false);
  require(curve->getKeyframeCount() == original->getKeyframeCount(),
          "storyboard core revert changed the key count");
  for (int i = 0; i < original->getKeyframeCount(); ++i)
    require(sameKey(curve->getKeyframe(i), original->getKeyframe(i)),
            "storyboard core revert changed a key");
  for (int c = 0; c < columns; ++c)
    for (int row = 0; row < 7; ++row)
      require(sameCell(sheet->getCell(row, c), cellsBefore[c][row]),
              "storyboard core revert changed a cell");

  if (columns > 0) {
    sheet->getColumn(0)->lock(true);
    const auto locked = StoryboardTiming::planMove(sheet, 1, 2, 5, false);
    sheet->getColumn(0)->lock(false);
    require(!locked.ready() && locked.blockers.front().kind == "locked_column" &&
                locked.blockers.front().column == 0,
            "storyboard core did not block a locked column");
  }

  auto driven = curve->getKeyframe(0);
  driven.m_type = TDoubleKeyframe::Expression;
  driven.m_expressionText = "10";
  curve->setKeyframe(0, driven);
  const auto exact = StoryboardTiming::planMove(sheet, 1, 2, 5, false);
  const auto baked = StoryboardTiming::planMove(sheet, 1, 2, 5, true);
  bool listed = false;
  for (const auto &candidate : baked.curves)
    if (candidate.curve == curve)
      listed = candidate.baked && candidate.reasons.contains("expression");
  require(!exact.ready() && exact.blockers.front().kind == "bake_required" &&
              baked.ready() && listed,
          "storyboard core did not require the bake opt-in for an expression");
  curve->copy(original.getPointer());
  curve->clearKeyframes();
}

void exerciseCompatibility(ToonzScene *scene) {
  auto *child = new TXshChildLevel;
  child->setName(L"CompatibilityChild");
  TXsheetP nested = new TXsheet;
  nested->setScene(scene);
  child->setXsheet(nested.getPointer());
  scene->getLevelSet()->insertLevel(child);
  for (int row = 0; row < 4000; ++row)
    scene->getXsheet()->setCell(row, 2, TXshCell(child, TFrameId(1)));
  nested->getNavigationTags()->addTag(0, "Note");
  nested->getNavigationTags()->m_tags.front().m_notes = "Compatibility note";
  const int history = TUndoManager::manager()->getHistoryCount();
  const auto issues = SceneChecker::compatibilityReport(scene);
  int noteCount = 0;
  for (const auto &issue : issues)
    if (issue.xsheet == nested.getPointer() && issue.kind == SceneChecker::Compatibility) ++noteCount;
  require(noteCount == 1, "compatibility nested sheet traversal duplicates or loses report");
  require(nested->getNavigationTags()->m_tags.front().m_notes == "Compatibility note" &&
          TUndoManager::manager()->getHistoryCount() == history, "read-only compatibility report mutated scene");
  auto *level = scene->getXsheet()->getCell(0, 0).m_level.getPointer();
  nested->setCell(0, 0, TXshCell(level, TFrameId(1)));
  nested->setCell(1, 0, TXshCell(level, TFrameId(2)));
  auto *handle = TApp::instance()->getCurrentXsheet();
  handle->setXsheet(nested.getPointer());
  QString error;
  const bool moved = moveStoryboardTiming(nested.getPointer(), 0, 0, 2, &error);
  const bool reordered = nested->getCell(0, 0).getFrameId() == TFrameId(2);
  const bool undone = moved && TUndoManager::manager()->undo();
  handle->setXsheet(scene->getXsheet());
  require(moved && reordered && undone && nested->getCell(0, 0).getFrameId() == TFrameId(1),
          "nested storyboard timing move/undo failed");
  require(scene->getXsheet()->getCell(0, 2).getFrameId() == TFrameId(1),
          "nested timing move changed parent exposure timing");

  auto *unused = new TXshChildLevel;
  unused->setName(L"UnusedCompatibilityChild");
  scene->getLevelSet()->insertLevel(unused);
  unused->setScene(scene);
  unused->getXsheet()->getNavigationTags()->addTag(0, "Unused note");
  unused->getXsheet()->getNavigationTags()->m_tags.front().m_notes = "Saved without exposure";
  int unusedNotes = 0;
  for (const auto &issue : SceneChecker::compatibilityReport(scene))
    if (issue.xsheet == unused->getXsheet() && issue.text.contains("Storyboard notes")) ++unusedNotes;
  require(unusedNotes == 1, "compatibility omitted an unused child xsheet saved in the Scene Cast");

  // Exercise the same numeric parameters that the native editors expose,
  // including containers hidden from the normal FX settings UI. Each family
  // is checked separately so one discovered expression cannot mask omissions.
  auto *object = nested->getStageObject(TStageObjectId::PegbarId(7));
  object->insertOffsetLayer(0, object->createOffsetLayer(L"Compatibility offset"));
  PlasticSkeletonP skeleton = new PlasticSkeleton;
  const int root = skeleton->addVertex(PlasticSkeletonVertex(TPointD(0, 0)), -1);
  const int tip = skeleton->addVertex(PlasticSkeletonVertex(TPointD(0, 100)), root);
  require(skeleton->setVertexName(tip, "CompatibilityTip"), "compatibility Plastic vertex setup failed");
  PlasticSkeletonDeformationP deformation = new PlasticSkeletonDeformation;
  deformation->attach(1, skeleton.getPointer());
  object->setPlasticSkeletonDeformation(deformation);
  auto *vertex = deformation->vertexDeformation(1, tip);
  auto *columnFx = dynamic_cast<TLevelColumnFx *>(nested->getColumn(0)->getFx());
  require(vertex && columnFx, "compatibility native channel owners missing");
  TFxP probe(TFx::create("STD_blurFx"));
  require(bool(probe), "compatibility ordinary FX factory failed");
  TParamSetP container(new TParamSet), inner(new TParamSet);
  TDoubleParamP leaf(new TDoubleParam);
  leaf->setName("compatibilityExpression");
  inner->addParam(leaf, "expression");
  container->addParam(TParamP(inner.getPointer()), "nested");
  probe->getParams()->add(new TParamVarT<TParamP>(
      "compatibilityHidden", nullptr, TParamP(container.getPointer()), true));
  nested->getFxDag()->assignUniqueId(probe.getPointer());
  nested->getFxDag()->getInternalFxs()->addFx(probe.getPointer());
  const std::vector<std::pair<const char *, TDoubleParam *>> curves{
      {"stage", object->getParam(TStageObject::T_X)},
      {"offset channel", object->getOffsetParam(0, TStageObject::T_X)},
      {"offset weight", object->getOffsetLayer(0).m_weight.getPointer()},
      {"Plastic skeleton", deformation->skeletonIdsParam().getPointer()},
      {"Plastic vertex", vertex->m_params[SkVD::ANGLE].getPointer()},
      {"time remap", columnFx->getTimeRemapParam()},
      {"column color", columnFx->getColorEffectParam(ColumnColorEffect::Brightness)},
      {"hidden nested FX", leaf.getPointer()}};
  auto expressionWarnings = [&]() {
    int count = 0;
    for (const auto &issue : SceneChecker::compatibilityReport(scene))
      if (issue.xsheet == nested.getPointer() && issue.text.contains("SeExpr animation")) ++count;
    return count;
  };
  for (const auto &entry : curves) {
    auto *curve = entry.second;
    require(curve, "compatibility numeric channel missing");
    curve->clearKeyframes();
    curve->setGrammar(nested->getStageObjectTree()->getGrammar());
    TDoubleKeyframe first(0, 1), last(3, 1);
    first.m_type = TDoubleKeyframe::Expression;
    first.m_expressionText = "seexpr1:1";
    last.m_prevType = TDoubleKeyframe::Expression;
    last.m_type = TDoubleKeyframe::Linear;
    curve->setKeyframe(first);
    curve->setKeyframe(last);
    const auto before = curve->getKeyframe(0);
    const bool dirty = TApp::instance()->getCurrentScene()->getDirtyFlag();
    const int currentHistory = TUndoManager::manager()->getHistoryCount();
    require(expressionWarnings() == 1,
            (std::string("compatibility omitted or duplicated SeExpr in ") + entry.first).c_str());
    require(sameKey(before, curve->getKeyframe(0)) && curve->getKeyframeCount() == 2 &&
                dirty == TApp::instance()->getCurrentScene()->getDirtyFlag() &&
                currentHistory == TUndoManager::manager()->getHistoryCount(),
            "compatibility expression inspection changed animation or authoring state");
    first.m_type = TDoubleKeyframe::Linear;
    curve->setKeyframe(first);
    require(expressionWarnings() == 0, "compatibility treated inactive expression text as active animation");
    curve->clearKeyframes();
  }
  for (const char *type : {"STD_seexprGeneratorFx", "STD_particleCacheFx", "STD_deformerStackFx",
                          "STD_transform3DFx", "STD_lut3DBakeFx", "STD_neuralStyleFx"}) {
    TFxP effect(TFx::create(type));
    require(bool(effect), (std::string("compatibility FX factory unavailable: ") + type).c_str());
    nested->getFxDag()->assignUniqueId(effect.getPointer());
    nested->getFxDag()->getInternalFxs()->addFx(effect.getPointer());
    int found = 0;
    for (const auto &issue : SceneChecker::compatibilityReport(scene))
      if (issue.xsheet == nested.getPointer() && issue.text.contains(type) &&
          issue.text.contains("requires the matching Groundzero effect")) ++found;
    require(found == 1, (std::string("compatibility omitted or duplicated registered FX: ") + type).c_str());
  }

  TFxP generator(TFx::create("STD_seexprGeneratorFx"));
  TFxP color(TFx::create("STD_seexprColorFx"));
  TFxP blur(TFx::create("STD_blurFx"));
  require(generator && color && blur, "compatibility nested macro FX factory failed");
  generator->setFxId(L"MacroCompatibilitySource");
  color->setFxId(L"MacroCompatibilityColor");
  blur->setFxId(L"MacroCompatibilityBlur");
  color->connect("Source", generator.getPointer());
  TFxP innerMacro(TMacroFx::create({generator, color}));
  require(bool(innerMacro), "compatibility inner native macro creation failed");
  innerMacro->setFxId(L"InnerCompatibilityMacro");
  blur->connect("Source", innerMacro.getPointer());
  TFxP outerMacro(TMacroFx::create({innerMacro, blur}));
  require(bool(outerMacro), "compatibility outer native macro creation failed");
  outerMacro->setFxId(L"OuterCompatibilityMacro");
  auto *macroCurve = dynamic_cast<TDoubleParam *>(blur->getParams()->getParam("value"));
  require(macroCurve, "compatibility nested macro numeric parameter missing");
  macroCurve->setGrammar(nested->getStageObjectTree()->getGrammar());
  TDoubleKeyframe macroFirst(0, 1), macroLast(3, 1);
  macroFirst.m_type = TDoubleKeyframe::Expression;
  macroFirst.m_expressionText = "seexpr1:1";
  macroLast.m_prevType = TDoubleKeyframe::Expression;
  macroLast.m_type = TDoubleKeyframe::Linear;
  macroCurve->setKeyframe(macroFirst);
  macroCurve->setKeyframe(macroLast);
  nested->getFxDag()->getInternalFxs()->addFx(outerMacro.getPointer());
  const auto beforeMacroKey = macroCurve->getKeyframe(0);
  const int beforeMacroHistory = TUndoManager::manager()->getHistoryCount();
  const bool beforeMacroDirty = TApp::instance()->getCurrentScene()->getDirtyFlag();
  int nestedSource = 0, nestedColor = 0, macroExpression = 0;
  for (const auto &issue : SceneChecker::compatibilityReport(scene)) {
    if (issue.xsheet != nested.getPointer() || !issue.text.contains("OuterCompatibilityMacro")) continue;
    if (issue.text.contains("requires the matching Groundzero effect")) {
      require(issue.text.contains("InnerCompatibilityMacro"), "compatibility lost nested macro ownership");
      if (issue.text.contains("MacroCompatibilitySource")) ++nestedSource;
      if (issue.text.contains("MacroCompatibilityColor")) ++nestedColor;
    }
    if (issue.text.contains("SeExpr animation")) {
      require(issue.text.contains("MacroCompatibilityBlur"), "compatibility expression owner is ambiguous");
      ++macroExpression;
    }
  }
  require(nestedSource == 1 && nestedColor == 1 && macroExpression == 1,
          "compatibility nested macros omitted or duplicated actual effect warnings");
  require(sameKey(beforeMacroKey, macroCurve->getKeyframe(0)) &&
              beforeMacroHistory == TUndoManager::manager()->getHistoryCount() &&
              beforeMacroDirty == TApp::instance()->getCurrentScene()->getDirtyFlag(),
          "compatibility nested macro inspection changed animation or authoring state");

  SceneCheckPane pane;
  auto *compatibility = pane.findChild<QCheckBox *>("sceneCompatibilityCheck");
  auto *scope = pane.findChild<QLabel *>("sceneCompatibilityScope");
  require(compatibility && scope && !compatibility->isChecked() && scope->isHidden(),
          "native compatibility inventory did not start opt-in");
  pane.show();
  QApplication::processEvents();
  compatibility->setChecked(true);
  require(!scope->isHidden() && scope->text().contains("no historical version") &&
              scope->text().contains("empty report"),
          "native compatibility scope was not visible when enabled");
  compatibility->setChecked(false);
  require(scope->isHidden(), "native compatibility scope did not follow the option");
  pane.hide();
}

void cleanup() {
  auto *app = TApp::instance();
  std::vector<TXshLevel *> levels;
  app->getCurrentScene()->getScene()->getLevelSet()->listLevels(levels);
  for (auto *level : levels) if (auto *simple = level->getSimpleLevel()) {
    simple->getProperties()->setDirtyFlag(false);
    if (simple->getPalette()) simple->getPalette()->setDirtyFlag(false);
  }
  app->getCurrentScene()->setDirtyFlag(false);
  TUndoManager::manager()->reset();
  IoCmd::newScene();
}
}

bool runAnimationWorkflowIntegrationTest(QMainWindow *window, QString *error) {
  try {
    auto checkpoint = [](const char *stage) {
      std::cerr << "animation-workflow: " << stage << std::endl;
    };
    auto *scene = TApp::instance()->getCurrentScene()->getScene();
    require(scene && scene->getXsheet()->getFrameCount() == 0, "animation workflow fixture needs a fresh scene");
    // Use an explicit native browser root: macOS system temporary directories
    // may sit below hidden folders or symlinks that its file tree omits.
    // Library is part of the disposable portable data prepared by the harness.
    const TFilePath libraryPath = ToonzFolder::getLibraryFolder();
    require(QDir().mkpath(libraryPath.getQString()),
            "animation workflow fixture Library unavailable");
    auto *directoryModel = DvDirModel::instance();
    const auto libraryIndex = directoryModel->getIndexByPath(libraryPath);
    require(libraryIndex.isValid(), "native browser Library root unavailable");
    QTemporaryDir temporary(QDir(libraryPath.getQString()).filePath(
        "animation-workflow-XXXXXX"));
    require(temporary.isValid(), "animation workflow fixture directory unavailable");
    directoryModel->refresh(libraryIndex);
    checkpoint("storyboard previews");
    exerciseStoryboardPreviews(scene);
    checkpoint("directory refresh and persistent indexes");
    exerciseDirectoryRefresh(scene, temporary.path());
    checkpoint("recovery");
    exerciseRecovery(scene);
    checkpoint("poses");
    exercisePoses(scene, temporary.path());
    checkpoint("timing");
    exerciseTiming(scene, window, temporary.path());
    checkpoint("timing boundaries");
    exerciseNativeTimingBoundaries(scene);
    checkpoint("storyboard timing core");
    exerciseStoryboardTimingCore(scene);
    checkpoint("export files");
    exerciseExports(scene, temporary.path());
    checkpoint("compatibility and nested timing");
    exerciseCompatibility(scene);
    dialogs({"cancelExportFidelity"}, [&]() { require(!ExportFidelity::confirmLottie({"fixture unsupported effect"}), "Lottie cancel accepted export"); });
    dialogs({"exportSupportedContent"}, [&]() { require(ExportFidelity::confirmLottie({"fixture unsupported effect"}), "Lottie explicit consent failed"); });
    dialogs({"cancelExportFidelity"}, [&]() { require(ExportFidelity::chooseAnimatedSvg() == ExportFidelity::Cancel, "SVG cancel accepted export"); });
    dialogs({"renderSceneForExport"}, [&]() { require(ExportFidelity::chooseAnimatedSvg() == ExportFidelity::RenderedScene, "SVG rendered fallback choice failed"); });
    checkpoint("pose dialog context changes");
    cleanup();
    exercisePoseDialogContexts(temporary.path());
    checkpoint("restoring empty scene");
    cleanup();
    require(TApp::instance()->getCurrentScene()->getScene()->getXsheet()->getFrameCount() == 0,
            "animation workflow fixture did not leave a fresh scene");
    checkpoint("PASS");
    return true;
  } catch (const std::exception &failure) {
    if (error) *error = QString::fromUtf8(failure.what());
  } catch (...) {
    if (error) *error = "Unexpected native animation workflow exception";
  }
  return false;
}
