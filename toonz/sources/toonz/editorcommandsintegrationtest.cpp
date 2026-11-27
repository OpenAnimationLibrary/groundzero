#include "editorcommandsintegrationtest.h"

#include "columncommand.h"
#include "iocommand.h"
#include "menubarcommandids.h"
#include "nativeuiintegrationtest.h"
#include "storyboardtiming.h"
#include "storyboardtimingcore.h"
#include "tapp.h"
#include "trackerpopup.h"
#include "tdoubleparam.h"
#include "toonzqt/menubarcommand.h"
#include "tools/tool.h"
#include "tools/toolhandle.h"
#include "tundo.h"
#include "toonz/hook.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/tpinnedrangeset.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/txsheet.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshcell.h"
#include "toonz/txshnoteset.h"
#include "toonz/txshsimplelevel.h"

#include <QDir>
#include <QImage>
#include <QString>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}

void reset() {
  QString error;
  if (!resetNativeUiIntegrationScene(&error))
    throw std::runtime_error(error.toStdString());
}

TXsheet *sheet() { return TApp::instance()->getCurrentXsheet()->getXsheet(); }
ToonzScene *scene() { return TApp::instance()->getCurrentScene()->getScene(); }
int columns() { return sheet()->getColumnCount(); }
void undo() { TUndoManager::manager()->undo(); }
void redo() { TUndoManager::manager()->redo(); }

QString writeDrawing(const QTemporaryDir &directory) {
  const QString path = directory.filePath("drawing.png");
  QImage picture(16, 16, QImage::Format_ARGB32);
  picture.fill(QColor(20, 100, 190, 255));
  require(picture.save(path), "Cannot write the drawing fixture");
  return path;
}

// E30: an empty sheet shows one placeholder column. Insert Column added the
// requested column and one more, and its undo removed only the requested one.
void insertColumnOnEmptySheetUndoesExactly() {
  for (const int index : {0, 3}) {
    reset();
    require(columns() == 0, "The reset scene is not empty");
    ColumnCmd::insertEmptyColumn(index);
    const int inserted = columns();
    require(inserted == index + 1,
            "Insert Column on an empty sheet added more than the requested "
            "column (and the empty ones before it)");
    undo();
    require(columns() == 0, "Undo of Insert Column left a column behind");
    redo();
    require(columns() == inserted, "Redo of Insert Column changed the sheet");
    undo();
    require(columns() == 0, "Undo after redo left a column behind");
  }
}

// E29: Load Level into the empty column past the last one creates that
// column; undo removed the cells only and left the column.
void loadLevelUndoRemovesTheColumnItCreated(const QString &drawing) {
  for (const int column : {0, 2}) {
    reset();
    IoCmd::LoadResourceArguments args{TFilePath(drawing)};
    args.importPolicy    = IoCmd::LoadResourceArguments::LOAD;
    args.renamePolicy    = IoCmd::LoadResourceArguments::RenamePolicy::NEVER;
    args.convertPolicy   = IoCmd::LoadResourceArguments::ConvertPolicy::NEVER;
    args.cachingBehavior = IoCmd::LoadResourceArguments::ON_DEMAND;
    args.row0            = 0;
    args.col0            = column;
    args.expose          = true;
    require(IoCmd::loadResources(args, false) == 1, "The drawing did not load");
    require(columns() == column + 1 && !sheet()->getCell(0, column).isEmpty(),
            "Load Level did not expose into the chosen column");
    undo();
    require(columns() == 0,
            "Undo of Load Level left the empty column it created");
    redo();
    require(columns() == column + 1 && !sheet()->getCell(0, column).isEmpty(),
            "Redo of Load Level did not restore the column and its cells");
    undo();
    require(columns() == 0, "Undo after redo left the column behind");
  }
}

// E29, same cause in Expose Level: the cells go into a column past the last.
void exposeLevelUndoRemovesTheColumnItCreated(const QString &drawing) {
  reset();
  TXshLevel *level = scene()->loadLevel(TFilePath(drawing));
  require(level && level->getSimpleLevel(), "The drawing did not load");
  TXshSimpleLevel *simple = level->getSimpleLevel();
  const std::vector<TFrameId> fids{simple->getFirstFid()};
  require(IoCmd::exposeLevel(simple, 0, 2, fids, false, false),
          "Expose Level failed");
  require(columns() == 3 && !sheet()->getCell(0, 2).isEmpty(),
          "Expose Level did not fill the chosen column");
  undo();
  require(columns() == 0,
          "Undo of Expose Level left the empty columns it created");
}

bool hasLockedObjectBlocker(const StoryboardTiming::Plan &plan,
                            const TStageObject *object) {
  for (const StoryboardTiming::Blocker &blocker : plan.blockers)
    if (blocker.kind == "locked_object" && blocker.object == object)
      return true;
  return false;
}

// W7SB-1: the editor's storyboard move did not check locked stage objects
// (the camera), which the worker's move refuses.
void storyboardMoveRefusesALockedStageObject(const QString &drawing) {
  reset();
  TXshLevel *level = scene()->loadLevel(TFilePath(drawing));
  require(level && level->getSimpleLevel(), "The drawing did not load");
  const TFrameId fid = level->getSimpleLevel()->getFirstFid();
  for (int row = 0; row < 8; ++row)
    sheet()->setCell(row, 0, TXshCell(level, fid));
  TStageObject *camera = sheet()->getStageObject(
      TStageObjectId::CameraId(sheet()->getCameraColumnIndex()));
  require(camera, "The sheet has no camera");
  TDoubleParam *track = camera->getParam(TStageObject::T_Y);
  track->setValue(0, 0.0);
  track->setValue(7, 70.0);

  const int history = TUndoManager::manager()->getHistoryCount();
  camera->lock(true);
  require(hasLockedObjectBlocker(
              StoryboardTiming::planMove(sheet(), 1, 2, 6, true), camera),
          "The plan did not name the locked camera as a blocker");
  QString error;
  require(!moveStoryboardTiming(sheet(), 1, 2, 6, &error, true) &&
              !error.isEmpty() &&
              TUndoManager::manager()->getHistoryCount() == history,
          "The storyboard move went through a locked camera");

  camera->lock(false);
  require(!hasLockedObjectBlocker(
              StoryboardTiming::planMove(sheet(), 1, 2, 6, true), camera),
          "The unlocked camera still blocks the plan");
  require(moveStoryboardTiming(sheet(), 1, 2, 6, &error, true) &&
              TUndoManager::manager()->getHistoryCount() == history + 1,
          "The storyboard move did not run with the camera unlocked");
}

// W6TK-1: a tracking run rasterized its frames and wrote its hook keys on the
// tracking thread, with no undo and no dirty flag. The run is driven here as
// the popup drives it, one frame at a time: the application thread loads a
// frame, the matching leaves its keys pending, the application thread applies
// them; finish() adds one undo for the whole run.
void trackingRunWritesItsKeysWithOneUndo(const QTemporaryDir &directory) {
  reset();
  for (int frame = 1; frame <= 4; ++frame) {
    QImage picture(128, 128, QImage::Format_ARGB32);
    picture.fill(QColor(255, 255, 255, 255));
    for (int y = 40; y < 60; ++y)
      for (int x = 40 + 4 * frame; x < 60 + 4 * frame; ++x)
        picture.setPixelColor(x, y, QColor(0, 0, 0, 255));
    require(picture.save(directory.filePath(QString("tracked.%1.png")
                                                .arg(frame, 4, 10, QChar('0')))),
            "Cannot write a tracked frame");
  }
  TXshLevel *level = scene()->loadLevel(TFilePath(directory.filePath("tracked..png")));
  require(level && level->getSimpleLevel() &&
              level->getSimpleLevel()->getFrameCount() == 4,
          "The tracked sequence did not load");
  TXshSimpleLevel *simple = level->getSimpleLevel();
  for (int row = 0; row < 4; ++row)
    sheet()->setCell(row, 0, TXshCell(level, TFrameId(row + 1)));
  TApp *app = TApp::instance();
  app->getCurrentLevel()->setLevel(simple);
  app->getCurrentColumn()->setColumnIndex(0);
  app->getCurrentFrame()->setFrame(0);
  app->getCurrentTool()->setTool("T_Selection");

  // W8-18: a tracker that cannot start (no region is defined yet) is released
  // without touching what its setup never made.
  {
    Tracker unstarted(0.2, 0.01, 0, 0, 1, 3);
    require(!unstarted.getLastError().isEmpty(),
            "A tracker without a region started");
  }

  Hook *hook = simple->getHookSet()->addHook();
  require(hook, "The level has no hook");
  hook->setTrackerObjectId(0);
  hook->setTrackerRegionWidth(20);
  hook->setTrackerRegionHeight(20);
  hook->setAPos(TFrameId(1), TPointD(-14, 0));

  const int history = TUndoManager::manager()->getHistoryCount();
  app->getCurrentScene()->setDirtyFlag(false);
  Tracker tracker(0.2, 0.01, 0, 0, 1, 3);
  require(tracker.getLastError().isEmpty(), "The tracker could not start");
  for (int step = 0; step + 1 < tracker.getFramesNumber(); ++step) {
    require(tracker.loadNextFrame(), "A frame could not be loaded");
    require(tracker.trackCurrentFrame(), "A frame could not be tracked");
    require(!simple->getHookSet()->getHook(0)->isKeyframe(TFrameId(step + 2)),
            "The tracking thread wrote its key itself");
    tracker.applyTrackedKeys();
    require(simple->getHookSet()->getHook(0)->isKeyframe(TFrameId(step + 2)),
            "A tracked frame has no key");
  }
  require(TUndoManager::manager()->getHistoryCount() == history,
          "The run added history before it finished");
  tracker.finish();
  require(TUndoManager::manager()->getHistoryCount() == history + 1 &&
              app->getCurrentScene()->getDirtyFlag(),
          "A tracking run did not leave one undo and a changed scene");
  undo();
  const Hook *restored = simple->getHookSet()->getHook(0);
  require(restored->isKeyframe(TFrameId(1)) && !restored->isKeyframe(TFrameId(2)) &&
              !restored->isKeyframe(TFrameId(3)),
          "Undo of a tracking run did not take back its keys");
  redo();
  require(simple->getHookSet()->getHook(0)->isKeyframe(TFrameId(3)),
          "Redo of a tracking run did not bring back its keys");
}

// W6T-1: Insert Frame and Remove Frame move a pegbar's keys, the pinned
// ranges, the notes and the cell marks with the cells, and one undo gives all
// of them back.
void frameCommandsMoveEveryTrack(const QString &drawing) {
  reset();
  TXshLevel *level = scene()->loadLevel(TFilePath(drawing));
  require(level && level->getSimpleLevel(), "The drawing did not load");
  const TFrameId fid = level->getSimpleLevel()->getFirstFid();
  for (int row = 0; row < 8; ++row)
    sheet()->setCell(row, 0, TXshCell(level, fid));
  TStageObject *pegbar = sheet()->getStageObject(TStageObjectId::PegbarId(0));
  TDoubleParam *track  = pegbar->getParam(TStageObject::T_X);
  track->setValue(2, 1.0);
  track->setValue(5, 4.0);
  sheet()->getStageObject(TStageObjectId::ColumnId(0))
      ->getPinnedRangeSet()
      ->setRange(3, 6);
  TXshNoteSet::Note note;
  note.m_row = 4;
  note.m_col = 0;
  sheet()->getNotes()->addNote(note);
  sheet()->getColumn(0)->getCellColumn()->setCellMark(5, 2);

  TApp::instance()->getCurrentFrame()->setFrame(3);
  CommandManager::instance()->execute(MI_InsertSceneFrame);
  const TPinnedRangeSet *pins =
      sheet()->getStageObject(TStageObjectId::ColumnId(0))->getPinnedRangeSet();
  require(track->getKeyframeCount() == 2 && track->getKeyframe(1).m_frame == 6 &&
              pins->getRangeByIndex(0)->second == 7 &&
              sheet()->getNotes()->getNoteRow(0) == 5 &&
              sheet()->getColumn(0)->getCellColumn()->getCellMark(6) == 2,
          "Insert Frame did not move the pegbar, pins, note and mark");
  undo();
  require(track->getKeyframe(1).m_frame == 5 &&
              pins->getRangeByIndex(0)->second == 6 &&
              sheet()->getNotes()->getNoteRow(0) == 4 &&
              sheet()->getColumn(0)->getCellColumn()->getCellMark(5) == 2,
          "Undo of Insert Frame did not put the tracks back");

  TApp::instance()->getCurrentFrame()->setFrame(5);
  CommandManager::instance()->execute(MI_RemoveSceneFrame);
  require(track->getKeyframeCount() == 1 &&
              !sheet()->getColumn(0)->getCellColumn()->getCellMarks().contains(5),
          "Remove Frame left the key and the mark of the removed row");
  undo();
  require(track->getKeyframeCount() == 2 && track->getValue(5) == 4.0 &&
              sheet()->getColumn(0)->getCellColumn()->getCellMark(5) == 2,
          "Undo of Remove Frame did not bring back the key and the mark");
}

}  // namespace

void runEditorCommandNativeChecks() {
  QTemporaryDir directory(QDir::current().filePath("editor-commands-XXXXXX"));
  require(directory.isValid(), "Cannot prepare the disposable fixture folder");
  const QString drawing = writeDrawing(directory);
  insertColumnOnEmptySheetUndoesExactly();
  loadLevelUndoRemovesTheColumnItCreated(drawing);
  exposeLevelUndoRemovesTheColumnItCreated(drawing);
  storyboardMoveRefusesALockedStageObject(drawing);
  frameCommandsMoveEveryTrack(drawing);
  trackingRunWritesItsKeysWithOneUndo(directory);
  reset();
  std::cout << "editor-commands: PASS" << std::endl;
}
