#include "toonz/sheetframeshift.h"

#include "tdoubleparam.h"
#include "tfx.h"
#include "tparamcontainer.h"
#include "tparamset.h"
#include "toonz/fxdag.h"
#include "toonz/stageobjectutil.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/tpinnedrangeset.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshnoteset.h"
#include "toonz/txshzeraryfxcolumn.h"

#include <QMap>

#include <algorithm>
#include <set>
#include <utility>
#include <vector>

namespace {

typedef std::vector<std::pair<int, int>> Ranges;

void addFxCurves(TFx *fx, std::vector<TDoubleParam *> &curves) {
  TParamContainer *params = fx->getParams();
  for (int i = 0; i < params->getParamCount(); ++i) {
    TParam *param = params->getParamVar(i)->getParam();
    if (auto *curve = dynamic_cast<TDoubleParam *>(param))
      curves.push_back(curve);
    else if (auto *set = dynamic_cast<TParamSet *>(param))
      for (int part = 0; part < set->getParamCount(); ++part)
        if (auto *inner =
                dynamic_cast<TDoubleParam *>(set->getParam(part).getPointer()))
          curves.push_back(inner);
  }
}

Ranges pinRanges(const TStageObject *object) {
  Ranges ranges;
  const TPinnedRangeSet *set = object->getPinnedRangeSet();
  for (int i = 0; i < set->getRangeCount(); ++i)
    ranges.push_back(
        {set->getRangeByIndex(i)->first, set->getRangeByIndex(i)->second});
  return ranges;
}

void setPinRanges(TStageObject *object, const Ranges &ranges) {
  TPinnedRangeSet *set = object->getPinnedRangeSet();
  set->removeAllRanges();
  for (const auto &range : ranges) set->setRange(range.first, range.second);
}

// Rows inserted at a pinned row join its range, so a skeleton stays covered.
Ranges pinsAfterInsert(const Ranges &ranges, int frame) {
  Ranges result;
  for (const auto &range : ranges)
    result.push_back({range.first <= frame ? range.first : range.first + 1,
                      range.second < frame ? range.second : range.second + 1});
  return result;
}

// A removed row leaves its ranges, and a range of that row alone disappears.
Ranges pinsAfterRemove(const Ranges &ranges, int frame) {
  Ranges result;
  for (const auto &range : ranges) {
    const int first = range.first < frame ? range.first
                                          : (range.first == frame ? frame
                                                                  : range.first - 1);
    const int last  = range.second < frame ? range.second
                                           : (range.second == frame ? frame - 1
                                                                    : range.second - 1);
    if (first <= last) result.push_back({first, last});
  }
  return result;
}

}  // namespace

struct SheetFrameShift::Imp {
  struct Curve {
    TDoubleParamP target, before;
  };
  struct Pins {
    TStageObjectP object;
    Ranges before;
  };
  struct Marks {
    TXshColumnP column;
    QMap<int, int> before;
  };

  TXsheet *xsheet;
  std::vector<Curve> curves;
  std::vector<Pins> pins;
  std::vector<Marks> marks;
  std::vector<int> noteRows;

  explicit Imp(TXsheet *sheet) : xsheet(sheet) {
    collectCurves();
    collectPins();
    collectMarks();
    TXshNoteSet *notes = xsheet->getNotes();
    for (int i = 0; i < notes->getCount(); ++i)
      noteRows.push_back(notes->getNoteRow(i));
  }

  void addCurve(TDoubleParam *curve, std::set<TDoubleParam *> &seen) {
    if (!curve || curve->isEditorLocked() || !seen.insert(curve).second) return;
    curves.push_back({curve, static_cast<TDoubleParam *>(curve->clone())});
  }

  void collectCurves() {
    std::set<TDoubleParam *> seen;
    // The keys of the unlocked columns and the camera are moved by the command
    // itself.
    const TStageObjectId camera =
        TStageObjectId::CameraId(xsheet->getCameraColumnIndex());
    TStageObjectTree *tree = xsheet->getStageObjectTree();
    for (int i = 0; i < tree->getStageObjectCount(); ++i) {
      TStageObject *object = tree->getStageObject(i);
      if (object->getId().isColumn() || object->getId() == camera ||
          object->isLocked())
        continue;
      for (TDoubleParam *curve : curvesOf(object)) addCurve(curve, seen);
    }
    std::vector<TDoubleParam *> fxCurves;
    TFxSet *internal = xsheet->getFxDag()->getInternalFxs();
    for (int i = 0; i < internal->getFxCount(); ++i)
      addFxCurves(internal->getFx(i), fxCurves);
    for (int c = 0; c < xsheet->getColumnCount(); ++c) {
      TXshColumn *column = xsheet->getColumn(c);
      if (!column) continue;
      if (TXshZeraryFxColumn *zerary = column->getZeraryFxColumn())
        if (TZeraryColumnFx *wrapper = zerary->getZeraryColumnFx())
          if (wrapper->getZeraryFx()) addFxCurves(wrapper->getZeraryFx(), fxCurves);
      // The remap keys follow the exposures, which move in every column.
      if (TXshLevelColumn *level = column->getLevelColumn())
        if (level->isTimeRemapActive()) addCurve(level->getTimeRemapParam(), seen);
    }
    for (TDoubleParam *curve : fxCurves) addCurve(curve, seen);
  }

  void collectPins() {
    TStageObjectTree *tree = xsheet->getStageObjectTree();
    for (int i = 0; i < tree->getStageObjectCount(); ++i) {
      TStageObject *object = tree->getStageObject(i);
      if (!object->getId().isColumn() || object->isLocked()) continue;
      TXshColumn *column = xsheet->getColumn(object->getId().getIndex());
      if (!column || column->isLocked()) continue;
      const Ranges ranges = pinRanges(object);
      if (!ranges.empty()) pins.push_back({object, ranges});
    }
  }

  void collectMarks() {
    for (int c = 0; c < xsheet->getColumnCount(); ++c) {
      TXshColumn *column = xsheet->getColumn(c);
      TXshCellColumn *cells = column ? column->getCellColumn() : nullptr;
      if (cells && !cells->getCellMarks().isEmpty())
        marks.push_back({column, cells->getCellMarks()});
    }
  }
};

SheetFrameShift::SheetFrameShift(TXsheet *xsheet) : m_imp(new Imp(xsheet)) {}

SheetFrameShift::~SheetFrameShift() {}

void SheetFrameShift::insertFrame(int frame) {
  Imp &s = *m_imp;
  for (const auto &curve : s.curves) ::insertFrame(curve.target.getPointer(), frame);
  for (const auto &pins : s.pins)
    setPinRanges(pins.object.getPointer(),
                 pinsAfterInsert(pinRanges(pins.object.getPointer()), frame));
  TXshNoteSet *notes = s.xsheet->getNotes();
  for (int i = 0; i < notes->getCount(); ++i)
    if (notes->getNoteRow(i) >= frame)
      notes->setNoteRow(i, notes->getNoteRow(i) + 1);
  for (const auto &entry : s.marks) {
    TXshCellColumn *cells = entry.column->getCellColumn();
    const QMap<int, int> now = cells->getCellMarks();
    cells->clearCellMarks();
    for (auto it = now.begin(); it != now.end(); ++it)
      cells->setCellMark(it.key() >= frame ? it.key() + 1 : it.key(), it.value());
  }
}

void SheetFrameShift::removeFrame(int frame) {
  Imp &s = *m_imp;
  for (const auto &curve : s.curves) ::removeFrame(curve.target.getPointer(), frame);
  for (const auto &pins : s.pins)
    setPinRanges(pins.object.getPointer(),
                 pinsAfterRemove(pinRanges(pins.object.getPointer()), frame));
  TXshNoteSet *notes = s.xsheet->getNotes();
  for (int i = 0; i < notes->getCount(); ++i)
    if (notes->getNoteRow(i) > frame)
      notes->setNoteRow(i, notes->getNoteRow(i) - 1);
  for (const auto &entry : s.marks) {
    TXshCellColumn *cells = entry.column->getCellColumn();
    const QMap<int, int> now = cells->getCellMarks();
    cells->clearCellMarks();
    for (auto it = now.begin(); it != now.end(); ++it) {
      if (it.key() == frame) continue;
      cells->setCellMark(it.key() > frame ? it.key() - 1 : it.key(), it.value());
    }
  }
}

void SheetFrameShift::restore() const {
  const Imp &s = *m_imp;
  for (const auto &curve : s.curves)
    curve.target->copy(curve.before.getPointer());
  for (const auto &pins : s.pins)
    setPinRanges(pins.object.getPointer(), pins.before);
  TXshNoteSet *notes = s.xsheet->getNotes();
  for (int i = 0; i < int(s.noteRows.size()) && i < notes->getCount(); ++i)
    notes->setNoteRow(i, s.noteRows[i]);
  for (const auto &entry : s.marks) {
    TXshCellColumn *cells = entry.column->getCellColumn();
    cells->clearCellMarks();
    for (auto it = entry.before.begin(); it != entry.before.end(); ++it)
      cells->setCellMark(it.key(), it.value());
  }
}
