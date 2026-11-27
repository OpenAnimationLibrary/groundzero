// Insert Frame and Remove Frame move the cells, the keys of the unlocked
// columns and the camera, and the tags; the tracks that follow the rows beyond
// those (the keys of a pegbar, time remap keys, pinned ranges, notes and cell
// marks) stayed on their old rows, so after an Insert Frame they no longer
// matched the cells that moved (W6T-1). SheetFrameShift moves them and puts
// them back for undo.

#include "toonz/sheetframeshift.h"

#include "tconvert.h"
#include "tdoubleparam.h"
#include "tenv.h"
#include "toonz/preferences.h"
#include "toonz/tpinnedrangeset.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshnoteset.h"
#include "toonz/txshsimplelevel.h"

#include <QCoreApplication>
#include <QDir>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}

std::vector<double> keyFrames(TDoubleParam *curve) {
  std::vector<double> frames;
  for (int i = 0; i < curve->getKeyframeCount(); ++i)
    frames.push_back(curve->getKeyframe(i).m_frame);
  return frames;
}

std::vector<std::pair<int, int>> pins(TStageObject *object) {
  std::vector<std::pair<int, int>> ranges;
  const TPinnedRangeSet *set = object->getPinnedRangeSet();
  for (int i = 0; i < set->getRangeCount(); ++i)
    ranges.push_back(
        {set->getRangeByIndex(i)->first, set->getRangeByIndex(i)->second});
  return ranges;
}

struct Fixture {
  ToonzScene scene;
  TXsheet *xsheet = scene.getXsheet();
  TStageObject *pegbar = nullptr, *column = nullptr;
  TXshLevelColumn *levelColumn = nullptr;

  Fixture() {
    TXshLevel *level = scene.createNewLevel(PLI_XSHLEVEL, L"A");
    require(level && level->getSimpleLevel(), "no level");
    for (int row = 0; row < 8; ++row)
      xsheet->setCell(row, 0, TXshCell(level, TFrameId(1)));
    pegbar = xsheet->getStageObject(TStageObjectId::PegbarId(0));
    column = xsheet->getStageObject(TStageObjectId::ColumnId(0));
    pegbar->getParam(TStageObject::T_X)->setValue(2, 1.0);
    pegbar->getParam(TStageObject::T_X)->setValue(5, 4.0);
    column->getPinnedRangeSet()->setRange(3, 6);
    TXshNoteSet::Note note;
    note.m_row = 4;
    note.m_col = 0;
    xsheet->getNotes()->addNote(note);
    TXshCellColumn *cells = xsheet->getColumn(0)->getCellColumn();
    cells->setCellMark(1, 1);
    cells->setCellMark(5, 2);
    levelColumn = xsheet->getColumn(0)->getLevelColumn();
    require(levelColumn, "the column is not a level column");
    levelColumn->setTimeRemapEnabled(true);
    levelColumn->getTimeRemapParam()->setValue(3, 10.0);
    levelColumn->getTimeRemapParam()->setValue(6, 20.0);
  }

  QMap<int, int> marks() {
    return xsheet->getColumn(0)->getCellColumn()->getCellMarks();
  }
};

void insertFrameMovesEveryTrack() {
  Fixture f;
  SheetFrameShift shift(f.xsheet);
  shift.insertFrame(4);
  require(keyFrames(f.pegbar->getParam(TStageObject::T_X)) ==
              std::vector<double>({2, 6}),
          "a pegbar key after the inserted row did not move");
  require(keyFrames(f.levelColumn->getTimeRemapParam()) ==
              std::vector<double>({3, 7}),
          "a time remap key after the inserted row did not move");
  require(pins(f.column) == std::vector<std::pair<int, int>>({{3, 7}}),
          "a pinned range across the inserted row did not grow with it");
  require(f.xsheet->getNotes()->getNoteRow(0) == 5,
          "a note on the inserted row did not move with its cell");
  require(f.marks().keys() == QList<int>({1, 6}) && f.marks()[6] == 2,
          "a cell mark after the inserted row did not move with its cell");
}

void removeFrameDropsWhatIsOnTheRowAndMovesTheRest() {
  Fixture f;
  SheetFrameShift shift(f.xsheet);
  shift.removeFrame(5);
  require(keyFrames(f.pegbar->getParam(TStageObject::T_X)) ==
              std::vector<double>({2}),
          "a pegbar key on the removed row stayed");
  require(keyFrames(f.levelColumn->getTimeRemapParam()) ==
              std::vector<double>({3, 5}),
          "a time remap key after the removed row did not move up");
  require(pins(f.column) == std::vector<std::pair<int, int>>({{3, 5}}),
          "a pinned range across the removed row did not shrink");
  require(f.xsheet->getNotes()->getNoteRow(0) == 4,
          "a note before the removed row moved");
  require(f.marks().keys() == QList<int>({1}),
          "a cell mark on the removed row stayed");
}

void restoreGivesBackEveryTrack() {
  Fixture f;
  SheetFrameShift shift(f.xsheet);
  shift.removeFrame(5);
  shift.restore();
  require(keyFrames(f.pegbar->getParam(TStageObject::T_X)) ==
              std::vector<double>({2, 5}) &&
              f.pegbar->getParam(TStageObject::T_X)->getValue(5) == 4.0,
          "restore did not bring back the key of the removed row");
  require(keyFrames(f.levelColumn->getTimeRemapParam()) ==
              std::vector<double>({3, 6}),
          "restore did not bring back the time remap keys");
  require(pins(f.column) == std::vector<std::pair<int, int>>({{3, 6}}) &&
              f.xsheet->getNotes()->getNoteRow(0) == 4 &&
              f.marks().keys() == QList<int>({1, 5}),
          "restore did not bring back the pins, notes and marks");
}

void lockedObjectsAndColumnsStay() {
  Fixture f;
  f.pegbar->lock(true);
  f.xsheet->getColumn(0)->lock(true);
  SheetFrameShift shift(f.xsheet);
  shift.insertFrame(0);
  require(keyFrames(f.pegbar->getParam(TStageObject::T_X)) ==
              std::vector<double>({2, 5}),
          "the keys of a locked stage object moved");
  require(pins(f.column) == std::vector<std::pair<int, int>>({{3, 6}}),
          "the pinned ranges of a locked column moved");
  require(f.marks().keys() == QList<int>({2, 6}),
          "the cell marks of a locked column did not follow its cells");
}

}  // namespace

int main(int argc, char *argv[]) {
  QCoreApplication app(argc, argv);
  try {
    QTemporaryDir dir;
    require(dir.isValid(), "no temporary directory");
    const QString stuffPath = QDir(dir.path()).filePath("stuff");
    QDir().mkpath(QDir(stuffPath).filePath("profiles/layouts/rooms/Default"));
    TEnv::setStuffDir(TFilePath(stuffPath.toStdWString()));
    Preferences::instance();

    insertFrameMovesEveryTrack();
    removeFrameDropsWhatIsOnTheRowAndMovesTheRest();
    restoreGivesBackEveryTrack();
    lockedObjectsAndColumnsStay();
  } catch (const TException &e) {
    std::cerr << "sheetframeshift: " << ::to_string(e.getMessage()) << std::endl;
    return 1;
  } catch (const std::exception &e) {
    std::cerr << "sheetframeshift: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "sheetframeshift: PASS" << std::endl;
  return 0;
}
