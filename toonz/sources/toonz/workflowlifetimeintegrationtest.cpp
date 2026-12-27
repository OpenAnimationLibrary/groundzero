#include "workflowlifetimeintegrationtest.h"

#include "columnselection.h"
#include "mainwindow.h"
#include "menubar.h"
#include "menubarcommandids.h"
#include "tapp.h"
#include "toonz/navigationtags.h"
#include "toonz/preferences.h"
#include "toonz/tframehandle.h"
#include "toonz/tscenehandle.h"
#include "toonzqt/tselectionhandle.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonzqt/menubarcommand.h"
#include "tundo.h"
#include "xsheetviewer.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QPointer>
#include <QStringList>
#include <QTimer>

#include <iostream>
#include <stdexcept>

namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

void waitForWorkflow(MainWindow& window, const QString& profile) {
  QElapsedTimer deadline;
  deadline.start();
  while (window.currentRoomSet() != profile && deadline.elapsed() < 10000)
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 10);
  require(window.currentRoomSet() == profile,
          "pending workflow did not activate before the fixture deadline");
}

void switchTo(MainWindow& window, const QString& profile) {
  window.requestRoomSetChange(profile);
  QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 10);
  waitForWorkflow(window, profile);
}

class SavedWorkflow final {
  MainWindow& m_window;
  const QString m_profile;
  const QString m_roomName;
  const bool m_lazy;

public:
  explicit SavedWorkflow(MainWindow& window)
      : m_window(window)
      , m_profile(window.currentRoomSet())
      , m_roomName(window.getCurrentRoom()->getName())
      , m_lazy(Preferences::instance()->isLazyLoadRoomsEnabled()) {}

  void restore() const {
    Preferences::instance()->setValue(lazyLoadRooms, m_lazy);
    switchTo(m_window, m_profile);
    if (!m_lazy)
      for (int i = 0; i < m_window.getRoomCount(); ++i)
        require(!m_window.getRoom(i)->notInitialized(),
                "workflow fixture left an eager profile with unloaded rooms");
    auto* tabs = m_window.findChild<RoomTabWidget*>();
    require(tabs,
            "workflow fixture lost the room tab widget during restoration");
    for (int i = 0; i < m_window.getRoomCount(); ++i) {
      if (m_window.getRoom(i)->getName() != m_roomName) continue;
      tabs->setCurrentIndex(i);
      require(m_window.getCurrentRoom() == m_window.getRoom(i),
              "workflow fixture did not restore the original selected room");
      return;
    }
    throw std::runtime_error("workflow fixture lost the original room name");
  }
};

int uninitializedRoom(MainWindow& window) {
  for (int i = 0; i < window.getRoomCount(); ++i)
    if (window.getRoom(i)->notInitialized()) return i;
  throw std::runtime_error("workflow fixture has no uninitialized lazy room");
}

void exerciseTimelineShortcuts() {
  auto* app                    = TApp::instance();
  QPointer<XsheetViewer> saved = app->getCurrentXsheetViewer();
  app->setCurrentXsheetViewer(nullptr);

  // The preceding New Scene fixture leaves an empty sheet. Run the real
  // command handlers before any timeline receives an enter event.
  auto* frame      = app->getCurrentFrame();
  auto* tags       = app->getCurrentXsheet()->getXsheet()->getNavigationTags();
  auto* commands   = CommandManager::instance();
  const int start  = frame->getFrame();
  const bool dirty = app->getCurrentScene()->getDirtyFlag();
  bool notified    = false;
  QObject observer;
  QObject::connect(app->getCurrentXsheet(), &TXsheetHandle::xsheetChanged,
                   &observer, [&] { notified = true; });
  auto* previousTag = commands->getAction(MI_PrevTaggedFrame);
  auto* nextTag     = commands->getAction(MI_NextTaggedFrame);
  require(previousTag && nextTag, "timeline commands were not registered");
  require(tags->getCount() == 0, "timeline fixture needs an untagged sheet");
  commands->execute(MI_ToggleTaggedFrame);
  require(notified && tags->isTagged(start) &&
              app->getCurrentScene()->getDirtyFlag(),
          "tag shortcut did not notify the sheet and mark the scene dirty");
  frame->setFrame(start + 1);
  commands->execute(MI_ToggleTaggedFrame);
  require(previousTag->isEnabled(),
          "previous tag was disabled without a timeline");
  commands->execute(MI_PrevTaggedFrame);
  require(frame->getFrame() == start && nextTag->isEnabled(),
          "previous tag did not update navigation");
  commands->execute(MI_NextTaggedFrame);
  require(frame->getFrame() == start + 1, "next tag needs a timeline");
  frame->setFrame(start);
  notified = false;
  commands->execute(MI_ClearTags);
  require(notified && !nextTag->isEnabled() && tags->getCount() == 0 &&
              !app->getCurrentXsheetViewer(),
          "tag shortcuts did not clear the sheet without a timeline");

  app->getCurrentScene()->setDirtyFlag(dirty);

  QWidget parent;
  {
    XsheetViewer active(&parent);
    auto* keys = active.getKeyframeSelection();
    keys->select(start, 0);
    const int history = TUndoManager::manager()->getCurrentHistoryIndex();
    bool copied       = false;
    QObject callbacks;
    QObject::connect(QApplication::clipboard(), &QClipboard::dataChanged,
                     &callbacks, [&]() { copied = true; });
    keys->shiftKeyframesDown();
    require(!copied && keys->isSelected(start, 0) &&
                TUndoManager::manager()->getCurrentHistoryIndex() == history,
            "a keyframe shift without a timeline changed editor state");
    {
      XsheetViewer previous(&parent);
      app->setCurrentXsheetViewer(&previous);
      keys->shiftKeyframesDown();
      require(!copied && previous.getKeyframeSelection()->isEmpty(),
              "a keyframe shortcut wrote to another timeline");
      app->setCurrentXsheetViewer(&active);
      keys->makeCurrent();
    }
    require(app->getCurrentXsheetViewer() == &active &&
                TSelection::getCurrent() == keys,
            "closing an older timeline detached the active one");
  }
  require(!app->getCurrentXsheetViewer() && !TSelection::getCurrent(),
          "closing the active timeline left dangling shortcut targets");
  // The file browser temporarily pushes a different selection. Closing its
  // underlying timeline must leave no target to restore when it pops.
  auto* handle = TSelectionHandle::getCurrent();
  {
    XsheetViewer covered(&parent);
    covered.getColumnSelection()->makeCurrent();
    handle->pushSelection();
  }
  handle->popSelection();
  require(!handle->getSelection(), "a closed timeline was restored by a popup");
  app->setCurrentXsheetViewer(saved.data());
}

void exercisePendingSwitch(MainWindow& window) {
  Preferences::instance()->setValue(lazyLoadRooms, true);
  const QString original  = window.currentRoomSet();
  const QString initial   = original == "Default" ? "Tradigital" : "Default";
  const QString requested = original == "Cutout" ? "Tradigital" : "Cutout";
  switchTo(window, initial);
  auto* tabs = window.findChild<RoomTabWidget*>();
  require(tabs, "workflow fixture has no native room tabs");
  const int lazyIndex = uninitializedRoom(window);
  QPointer<Room> room = window.getRoom(lazyIndex);
  QObject callbacks;
  QStringList switchedProfiles;
  bool initializing      = false;
  bool nestedCallbackRan = false;
  bool nestedRoomAlive   = false;
  QObject::connect(&window, &MainWindow::roomSetChanged, &callbacks,
                   [&](const QString& profile) {
                     if (profile != initial)
                       switchedProfiles.push_back(profile);
                   });
  window.requestRoomSetChange(original);
  window.requestRoomSetChange(requested);
  QTimer::singleShot(0, &callbacks, [&]() {
    nestedCallbackRan = initializing;
    nestedRoomAlive   = room && window.currentRoomSet() == initial;
  });
  initializing = true;
  tabs->setCurrentIndex(lazyIndex);
  initializing = false;
  require(
      nestedCallbackRan && nestedRoomAlive,
      "lazy initialization did not retain its room through queued callbacks");
  require(room && !room->notInitialized(),
          "a pending workflow retired the room before lazy initialization "
          "returned");
  require(window.getCurrentRoom() == room.data(),
          "lazy initialization did not activate its selected room");
  require(window.currentRoomSet() == initial && switchedProfiles.isEmpty(),
          "a pending workflow switched before lazy initialization returned");
  waitForWorkflow(window, requested);
  require(room.isNull() && switchedProfiles == QStringList{requested},
          "lazy initialization lost or duplicated the latest pending workflow "
          "request");
}

}  // namespace

void exerciseWorkflowRoomLifetime(QMainWindow* window) {
  auto* main = qobject_cast<MainWindow*>(window);
  require(
      main && main->getCurrentRoom(),
      "workflow lifetime fixture requires a native window with a current room");
  const SavedWorkflow saved(*main);
  try {
    exerciseTimelineShortcuts();
    exercisePendingSwitch(*main);
  } catch (...) {
    saved.restore();
    throw;
  }
  saved.restore();
  std::cerr << "native-ui-integration: checkpoint: lazy room pending workflow "
               "lifetime passed"
            << std::endl;
}
