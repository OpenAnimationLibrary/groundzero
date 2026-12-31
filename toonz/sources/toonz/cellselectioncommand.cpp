#include "toonzqt/uitranslations.h"
#include <memory>

#include "cellselection.h"
#include "cellkeyframeselection.h"
#include "keyframeselection.h"
#include "keyframedata.h"

// Tnz6 includes
#include "tapp.h"
#include "duplicatepopup.h"
#include "columnselection.h"
#include "reframepopup.h"
#include "shapetweencommand.h"

// TnzQt includes
#include "toonzqt/dvdialog.h"
#include "toonzqt/lineedit.h"
#include "toonzqt/tselectionhandle.h"
#include "toonzqt/gutil.h"
#include "historytypes.h"

// TnzLib includes
#include "toonz/preferences.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"
#include "toonz/txshexrlevel.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/levelset.h"
#include "toonz/tstageobject.h"
#include "toonz/toonzscene.h"
#include "toonz/txsheethandle.h"
#include "toonz/tscenehandle.h"
#include "toonz/tobjecthandle.h"
#include "toonz/stageobjectutil.h"
#include "toonz/hook.h"
#include "toonz/levelproperties.h"
#include "toonz/tframehandle.h"
#include "toonz/tcolumnhandle.h"

// TnzCore includes
#include "tconvert.h"
#include "tsystem.h"
#include "tundo.h"
#include "tmsgcore.h"
#include "trandom.h"
#include "tpalette.h"

// Qt includes
#include <QApplication>
#include <QLabel>
#include <QPushButton>
#include <QMainWindow>
#include <QStringList>

// tcg includes
#include "tcg/tcg_macros.h"

// STD includes
#include <algorithm>
#include <ctime>
#include <map>
#include <vector>

//*********************************************************************************
//    Reverse Cells  command
//*********************************************************************************

namespace {

class ReverseUndo final : public TUndo {
  int m_r0, m_c0, m_r1, m_c1;

public:
  ReverseUndo(int r0, int c0, int r1, int c1)
      : m_r0(r0), m_c0(c0), m_r1(r1), m_c1(c1) {}

  void redo() const override;
  void undo() const override { redo(); }  // Reverse is idempotent :)

  int getSize() const override { return sizeof(*this); }

  QString getHistoryString() override { return QObject::tr("Reverse"); }
  int getHistoryType() override { return HistoryType::Xsheet; }
};

//-----------------------------------------------------------------------------

void ReverseUndo::redo() const {
  TCG_ASSERT(m_r1 >= m_r0 && m_c1 >= m_c0, return);

  TApp::instance()->getCurrentXsheet()->getXsheet()->reverseCells(m_r0, m_c0,
                                                                  m_r1, m_c1);

  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
}

}  // namespace

//=============================================================================

void TCellSelection::reverseCells() {
  if (isEmpty() || areAllColSelectedLocked()) return;

  TUndo *undo =
      new ReverseUndo(m_range.m_r0, m_range.m_c0, m_range.m_r1, m_range.m_c1);
  TUndoManager::manager()->add(undo);

  undo->redo();
}

//*********************************************************************************
//    Swing Cells  command
//*********************************************************************************

namespace {

class SwingUndo final : public TUndo {
  int m_r0, m_c0, m_r1, m_c1;

public:
  SwingUndo(int r0, int c0, int r1, int c1)
      : m_r0(r0), m_c0(c0), m_r1(r1), m_c1(c1) {}

  void redo() const override;
  void undo() const override;

  int getSize() const override { return sizeof(*this); }

  QString getHistoryString() override { return QObject::tr("Swing"); }
  int getHistoryType() override { return HistoryType::Xsheet; }
};

//-----------------------------------------------------------------------------

void SwingUndo::redo() const {
  TApp::instance()->getCurrentXsheet()->getXsheet()->swingCells(m_r0, m_c0,
                                                                m_r1, m_c1);

  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
}

//-----------------------------------------------------------------------------

void SwingUndo::undo() const {
  TCG_ASSERT(m_r1 >= m_r0 && m_c1 >= m_c0, return);

  for (int c = m_c0; c <= m_c1; ++c)
    TApp::instance()->getCurrentXsheet()->getXsheet()->removeCells(m_r1 + 1, c,
                                                                   m_r1 - m_r0);

  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
}

}  // namespace

//=============================================================================

void TCellSelection::swingCells() {
  if (isEmpty() || areAllColSelectedLocked()) return;

  TUndo *undo =
      new SwingUndo(m_range.m_r0, m_range.m_c0, m_range.m_r1, m_range.m_c1);
  TUndoManager::manager()->add(undo);

  undo->redo();
}

//*********************************************************************************
//    Increment Cells  command
//*********************************************************************************

namespace {

class IncrementUndo final : public TUndo {
  int m_r0, m_c0, m_r1, m_c1;
  mutable std::vector<std::pair<TRect, TXshCell>> m_undoCells;

public:
  mutable bool m_ok;

public:
  IncrementUndo(int r0, int c0, int r1, int c1)
      : m_r0(r0), m_c0(c0), m_r1(r1), m_c1(c1), m_ok(true) {}

  void redo() const override;
  void undo() const override;

  int getSize() const override { return sizeof(*this); }

  QString getHistoryString() override { return QObject::tr("Autoexpose"); }
  int getHistoryType() override { return HistoryType::Xsheet; }
};

//-----------------------------------------------------------------------------

void IncrementUndo::redo() const {
  TCG_ASSERT(m_r1 >= m_r0 && m_c1 >= m_c0, return);

  m_undoCells.clear();
  m_ok = TApp::instance()->getCurrentXsheet()->getXsheet()->incrementCells(
      m_r0, m_c0, m_r1, m_c1, m_undoCells);

  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
}

//-----------------------------------------------------------------------------

void IncrementUndo::undo() const {
  TCG_ASSERT(m_r1 >= m_r0 && m_c1 >= m_c0 && m_ok, return);

  TXsheet *xsh = TApp::instance()->getCurrentXsheet()->getXsheet();

  for (int i = m_undoCells.size() - 1; i >= 0; --i) {
    const TRect &r = m_undoCells[i].first;
    int size       = r.x1 - r.x0 + 1;

    if (m_undoCells[i].second.isEmpty())
      xsh->removeCells(r.x0, r.y0, size);
    else {
      xsh->insertCells(r.x0, r.y0, size);
      for (int j = 0; j < size; ++j)
        xsh->setCell(r.x0 + j, r.y0, m_undoCells[i].second);
    }
  }

  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
}

}  // namespace

//=============================================================================

void TCellSelection::incrementCells() {
  if (isEmpty() || areAllColSelectedLocked()) return;

  TXsheet *xsh = TApp::instance()->getCurrentXsheet()->getXsheet();

  std::unique_ptr<IncrementUndo> undo(new IncrementUndo(
      m_range.m_r0, m_range.m_c0, m_range.m_r1, m_range.m_c1));

  if (undo->redo(), !undo->m_ok) {
    DVGui::error(
        QObject::tr("Invalid selection: each selected column must contain one "
                    "single level with increasing frame numbering."));
    return;
  }

  TUndoManager::manager()->add(undo.release());
}

//*********************************************************************************
//    Random Cells  command
//*********************************************************************************

namespace {

class RandomUndo final : public TUndo {
  int m_r0, m_c0, m_r1, m_c1;

  std::vector<int> m_shuffle;  //!< Shuffled indices
  std::vector<int> m_elffuhs;  //!< Inverse shuffle indices

public:
  RandomUndo(int r0, int c0, int r1, int c1);

  void shuffleCells(int row, int col, const std::vector<int> &data) const;

  void redo() const override;
  void undo() const override;

  int getSize() const override {
    return sizeof(*this) + 2 * sizeof(int) * m_shuffle.size();
  }

  QString getHistoryString() override { return QObject::tr("Random"); }
  int getHistoryType() override { return HistoryType::Xsheet; }
};

//-----------------------------------------------------------------------------

RandomUndo::RandomUndo(int r0, int c0, int r1, int c1)
    : m_r0(r0), m_c0(c0), m_r1(r1), m_c1(c1) {
  TCG_ASSERT(m_r1 >= m_r0 && m_c1 >= m_c0, return);

  int r, rowCount = r1 - r0 + 1;
  std::vector<std::pair<unsigned int, int>> rndTable(rowCount);

  TRandom rnd(std::time(0));  // Standard seeding
  for (r = 0; r < rowCount; ++r) rndTable[r] = std::make_pair(rnd.getUInt(), r);

  std::sort(rndTable.begin(), rndTable.end());  // Random sort shuffle

  m_shuffle.resize(rowCount);
  m_elffuhs.resize(rowCount);
  for (r = 0; r < rowCount; ++r) {
    m_shuffle[r]                  = rndTable[r].second;
    m_elffuhs[rndTable[r].second] = r;
  }
}

//-----------------------------------------------------------------------------

void RandomUndo::shuffleCells(int row, int col,
                              const std::vector<int> &data) const {
  int rowCount = data.size();
  assert(rowCount > 0);

  TXsheet *xsh = TApp::instance()->getCurrentXsheet()->getXsheet();

  std::vector<TXshCell> bCells(rowCount), aCells(rowCount);
  xsh->getCells(row, col, rowCount, &bCells[0]);

  for (int i = 0; i < rowCount; ++i) aCells[data[i]] = bCells[i];

  xsh->setCells(row, col, rowCount, &aCells[0]);
}

//-----------------------------------------------------------------------------

void RandomUndo::undo() const {
  for (int c = m_c0; c <= m_c1; ++c) shuffleCells(m_r0, c, m_elffuhs);

  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
}

//-----------------------------------------------------------------------------

void RandomUndo::redo() const {
  for (int c = m_c0; c <= m_c1; ++c) shuffleCells(m_r0, c, m_shuffle);

  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
}

}  // namespace

//=============================================================================

void TCellSelection::randomCells() {
  if (isEmpty() || areAllColSelectedLocked()) return;

  TUndo *undo =
      new RandomUndo(m_range.m_r0, m_range.m_c0, m_range.m_r1, m_range.m_c1);
  TUndoManager::manager()->add(undo);

  undo->redo();
}

//*********************************************************************************
//    Step Cells  command
//*********************************************************************************

namespace {

class StepUndo final : public TUndo {
  int m_r0, m_c0, m_r1, m_c1;
  int m_rowsCount, m_colsCount;

  int m_step;
  int m_newRows;

  std::unique_ptr<TXshCell[]> m_cells;

public:
  StepUndo(int r0, int c0, int r1, int c1, int step);

  void redo() const override;
  void undo() const override;

  int getSize() const override { return sizeof(*this); }

  QString getHistoryString() override {
    return UiTranslations::text(QObject::tr("Step %1")).arg(QString::number(m_step));
  }
  int getHistoryType() override { return HistoryType::Xsheet; }
};

//-----------------------------------------------------------------------------

StepUndo::StepUndo(int r0, int c0, int r1, int c1, int step)
    : m_r0(r0)
    , m_c0(c0)
    , m_r1(r1)
    , m_c1(c1)
    , m_rowsCount(r1 - r0 + 1)
    , m_colsCount(c1 - c0 + 1)
    , m_step(step)
    , m_newRows(m_rowsCount * (step - 1))
    , m_cells(new TXshCell[m_rowsCount * m_colsCount]) {
  assert(m_rowsCount > 0 && m_colsCount > 0 && step > 0);
  assert(m_cells);

  int k = 0;
  for (int r = r0; r <= r1; ++r)
    for (int c = c0; c <= c1; ++c)
      m_cells[k++] =
          TApp::instance()->getCurrentXsheet()->getXsheet()->getCell(r, c);
}

//-----------------------------------------------------------------------------

void StepUndo::redo() const {
  TCG_ASSERT(m_rowsCount > 0 && m_colsCount > 0, return);

  TApp::instance()->getCurrentXsheet()->getXsheet()->stepCells(m_r0, m_c0, m_r1,
                                                               m_c1, m_step);

  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
}

//-----------------------------------------------------------------------------

void StepUndo::undo() const {
  TCG_ASSERT(m_rowsCount > 0 && m_colsCount > 0 && m_cells, return);

  TApp *app    = TApp::instance();
  TXsheet *xsh = app->getCurrentXsheet()->getXsheet();

  for (int c = m_c0; c <= m_c1; ++c) xsh->removeCells(m_r1 + 1, c, m_newRows);

  int k = 0;
  for (int r = m_r0; r <= m_r1; ++r)
    for (int c = m_c0; c <= m_c1; ++c) {
      if (m_cells[k].isEmpty())
        xsh->clearCells(r, c);
      else
        xsh->setCell(r, c, m_cells[k]);
      k++;
    }
  app->getCurrentXsheet()->notifyXsheetChanged();
  app->getCurrentScene()->setDirtyFlag(true);
}

}  // namespace

//=============================================================================

void TCellSelection::stepCells(int step) {
  if (isEmpty() || areAllColSelectedLocked()) return;

  TUndo *undo = new StepUndo(m_range.m_r0, m_range.m_c0, m_range.m_r1,
                             m_range.m_c1, step);
  TUndoManager::manager()->add(undo);

  undo->redo();
  m_range.m_r1 += (step - 1) * m_range.getRowCount();
}

//*********************************************************************************
//    Each Cells  command
//*********************************************************************************

namespace {

class EachUndo final : public TUndo {
  int m_r0, m_c0, m_r1, m_c1;
  int m_rowsCount, m_colsCount;

  int m_each;
  int m_newRows;

  std::unique_ptr<TXshCell[]> m_cells;

public:
  EachUndo(int r0, int c0, int r1, int c1, int each);

  void redo() const override;
  void undo() const override;

  int getSize() const override { return sizeof(*this); }

  QString getHistoryString() override {
    return UiTranslations::text(QObject::tr("Each %1")).arg(QString::number(m_each));
  }
  int getHistoryType() override { return HistoryType::Xsheet; }
};

//-----------------------------------------------------------------------------

EachUndo::EachUndo(int r0, int c0, int r1, int c1, int each)
    : m_r0(r0)
    , m_c0(c0)
    , m_r1(r1)
    , m_c1(c1)
    , m_rowsCount(r1 - r0 + 1)
    , m_colsCount(c1 - c0 + 1)
    , m_each(each)
    , m_newRows((m_rowsCount % each) ? m_rowsCount / each + 1
                                     : m_rowsCount / each)
    , m_cells(new TXshCell[m_rowsCount * m_colsCount]) {
  assert(m_rowsCount > 0 && m_colsCount > 0 && each > 0);
  assert(m_cells);

  int k = 0;
  for (int r = r0; r <= r1; ++r)
    for (int c = c0; c <= c1; ++c)
      m_cells[k++] =
          TApp::instance()->getCurrentXsheet()->getXsheet()->getCell(r, c);
}

//-----------------------------------------------------------------------------

void EachUndo::redo() const {
  TCG_ASSERT(m_rowsCount > 0 && m_colsCount > 0, return);

  TApp::instance()->getCurrentXsheet()->getXsheet()->eachCells(m_r0, m_c0, m_r1,
                                                               m_c1, m_each);

  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
}

//-----------------------------------------------------------------------------

void EachUndo::undo() const {
  TCG_ASSERT(m_rowsCount > 0 && m_colsCount > 0 && m_cells, return);

  TApp *app    = TApp::instance();
  TXsheet *xsh = app->getCurrentXsheet()->getXsheet();

  for (int c = m_c0; c <= m_c1; ++c)
    xsh->insertCells(m_r0 + m_newRows, c, m_rowsCount - m_newRows);

  int k = 0;
  for (int r = m_r0; r <= m_r1; ++r)
    for (int c = m_c0; c <= m_c1; ++c) {
      if (m_cells[k].isEmpty())
        xsh->clearCells(r, c);
      else
        xsh->setCell(r, c, m_cells[k]);
      k++;
    }

  app->getCurrentXsheet()->notifyXsheetChanged();
  app->getCurrentScene()->setDirtyFlag(true);
}

}  // namespace

//=============================================================================

void TCellSelection::eachCells(int each) {
  if (isEmpty() || areAllColSelectedLocked()) return;

  TUndo *undo = new EachUndo(m_range.m_r0, m_range.m_c0, m_range.m_r1,
                             m_range.m_c1, each);
  TUndoManager::manager()->add(undo);

  undo->redo();
  m_range.m_r1 = m_range.m_r0 + (m_range.m_r1 - m_range.m_r0 + each) / each - 1;
}

//*********************************************************************************
//    Reframe command : 強制的にNコマ打ちにする
//*********************************************************************************

namespace {

class ReframeUndo final : public TUndo {
  int m_r0, m_r1;
  int m_step;

  std::vector<int> m_orgRows;
  std::vector<int> m_newRows;
  int m_maximumRows;

  int m_withBlank;
  std::unique_ptr<TXshCell[]> m_cells;
  std::vector<int> m_columnIndeces;

public:
  ReframeUndo(int r0, int r1, std::vector<int> columnIndeces, int step,
              int withBlank = -1);
  ~ReframeUndo();
  void undo() const override;
  void redo() const override;
  void onAdd() override;  // run initial reframing
  int maximumRows() { return m_maximumRows; }
  bool isValid() { return !m_columnIndeces.empty(); }
  void repeat() const;

  int getSize() const override { return sizeof(*this); }

  QString getHistoryString() override {
    if (m_withBlank == -1)
      return UiTranslations::text(QObject::tr("Reframe to %1's")).arg(QString::number(m_step));
    else
      return UiTranslations::text(QObject::tr("Reframe to %1's with %2 blanks"))
          .arg(QString::number(m_step))
          .arg(QString::number(m_withBlank));
  }
  int getHistoryType() override { return HistoryType::Xsheet; }
};

//-----------------------------------------------------------------------------

ReframeUndo::ReframeUndo(int r0, int r1, std::vector<int> columnIndeces,
                         int step, int withBlank)
    : m_r0(r0)
    , m_r1(r1)
    , m_step(step)
    , m_columnIndeces(columnIndeces)
    , m_withBlank(withBlank) {
  TXsheet *xsh = TApp::instance()->getCurrentXsheet()->getXsheet();

  // check if columns are cell column and not empty
  auto colItr = m_columnIndeces.begin();
  while (colItr != m_columnIndeces.end()) {
    if (xsh->isColumnEmpty(*colItr) ||
        !xsh->getColumn(*colItr)->getCellColumn())
      colItr = m_columnIndeces.erase(colItr);
    else
      colItr++;
  }
  if (m_columnIndeces.empty()) return;

  int orgCellAmount = 0;
  // if the bottom cells are followed by hold cells, include them as target rows
  // for each column
  for (auto colIndex : m_columnIndeces) {
    int rTo                = m_r1;
    TXshCellColumn *column = xsh->getColumn(colIndex)->getCellColumn();
    int colLen0, colLen1;
    column->getRange(colLen0, colLen1);
    TXshCell tmpCell = column->getCell(m_r1);
    while (rTo < colLen1) {
      if (column->getCell(rTo + 1) != tmpCell) break;
      rTo++;
    }
    int nr = rTo - m_r0 + 1;
    m_orgRows.push_back(nr);
    orgCellAmount += nr;
  }
  m_cells.reset(new TXshCell[orgCellAmount]);
  assert(m_cells);
  int k = 0;
  for (int c = 0; c < (int)m_columnIndeces.size(); c++)
    for (int r = r0; r < r0 + m_orgRows[c]; r++)
      m_cells[k++] = xsh->getCell(r, m_columnIndeces[c]);

  m_newRows.clear();
}

//-----------------------------------------------------------------------------

ReframeUndo::~ReframeUndo() {}

//-----------------------------------------------------------------------------

void ReframeUndo::undo() const {
  TApp *app    = TApp::instance();
  TXsheet *xsh = app->getCurrentXsheet()->getXsheet();
  int rowCount = m_r1 - m_r0;
  if (rowCount < 0 || m_columnIndeces.empty()) return;

  for (int c = 0; c < m_columnIndeces.size(); c++) {
    /*-- コマンド後に縮んだカラムはその分引き伸ばす --*/
    if (m_newRows[c] < m_orgRows[c])
      xsh->insertCells(m_r0 + m_newRows[c], m_columnIndeces[c],
                       m_orgRows[c] - m_newRows[c]);
    /*-- コマンド後に延びたカラムはその分縮める --*/
    else if (m_newRows[c] > m_orgRows[c])
      xsh->removeCells(m_r0 + m_orgRows[c], m_columnIndeces[c],
                       m_newRows[c] - m_orgRows[c]);
  }

  if (m_cells) {
    int k = 0;
    for (int c = 0; c < m_columnIndeces.size(); c++)
      for (int r = m_r0; r < m_r0 + m_orgRows[c]; r++) {
        if (m_cells[k].isEmpty())
          xsh->clearCells(r, m_columnIndeces[c]);
        else
          xsh->setCell(r, m_columnIndeces[c], m_cells[k]);
        k++;
      }
  }
  app->getCurrentXsheet()->notifyXsheetChanged();
}

//-----------------------------------------------------------------------------

void ReframeUndo::redo() const {
  if (m_r1 - m_r0 < 0 || m_columnIndeces.empty()) return;

  TApp *app = TApp::instance();

  for (int c = 0; c < m_columnIndeces.size(); c++)
    app->getCurrentXsheet()->getXsheet()->reframeCells(
        m_r0, m_r0 + m_orgRows[c] - 1, m_columnIndeces[c], m_step, m_withBlank);

  app->getCurrentXsheet()->notifyXsheetChanged();
}
//-----------------------------------------------------------------------------

void ReframeUndo::onAdd() {
  if (m_r1 - m_r0 < 0 || m_columnIndeces.empty()) return;

  TApp *app = TApp::instance();

  m_maximumRows = 0;

  for (int c = 0; c < m_columnIndeces.size(); c++) {
    int nrows = app->getCurrentXsheet()->getXsheet()->reframeCells(
        m_r0, m_r0 + m_orgRows[c] - 1, m_columnIndeces[c], m_step, m_withBlank);
    m_newRows.push_back(nrows);
    m_maximumRows = std::max(m_maximumRows, nrows);
  }

  app->getCurrentScene()->setDirtyFlag(true);
  app->getCurrentXsheet()->notifyXsheetChanged();
}

//-----------------------------------------------------------------------------

void ReframeUndo::repeat() const {}

//-----------------------------------------------------------------------------
// return true if
// 1) cells in the range contain at least one blank cell, OR
// 2) for each column in the col-range, all cells in the row-range are identical
bool hasBlankOrAllIdentical(const TXsheet *xsh,
                            const TCellSelection::Range &range) {
  bool isIdentical = true;
  for (int c = range.m_c0; c <= range.m_c1; c++) {
    if (xsh->isColumnEmpty(c)) return true;
    int colRange0, colRange1;
    TXshCellColumn *column = xsh->getColumn(c)->getCellColumn();
    if (!column) return true;
    column->getRange(colRange0, colRange1);
    if (range.m_r0 > colRange1) return true;

    TXshCell cell = column->getCell(range.m_r0);
    int rTo       = std::min(range.m_r1, colRange1);
    for (int r = range.m_r0; r <= rTo; r++) {
      if (column->isCellEmpty(r)) return true;
      if (isIdentical && cell != column->getCell(r)) isIdentical = false;
    }
  }
  return isIdentical;
}

//-----------------------------------------------------------------------------
// return true if
// 1) columns in the vector contain at least one blank cell, OR
// 2) for each column, all cells are identical
bool hasBlankOrAllIdentical(const TXsheet *xsh,
                            const std::vector<int> &colIndices) {
  bool isIdentical = true;
  for (auto c : colIndices) {
    if (xsh->isColumnEmpty(c)) return true;
    int colRange0, colRange1;
    TXshCellColumn *column = xsh->getColumn(c)->getCellColumn();
    if (!column) return true;
    column->getRange(colRange0, colRange1);
    // if the columns starts with blank cell, then return true
    if (colRange0 != 0) return true;
    TXshCell cell = column->getCell(colRange0);
    for (int r = colRange0 + 1; r <= colRange1; r++) {
      if (column->isCellEmpty(r)) return true;
      if (isIdentical && cell != column->getCell(r)) isIdentical = false;
    }
  }
  return isIdentical;
}

}  // namespace

//=============================================================================

void TCellSelection::reframeCells(int count) {
  if (isEmpty() || areAllColSelectedLocked()) return;

  // Inside shape tweens, set their timing rather than collapse them
  if (ShapeTweenCmd::reframe(m_range.m_r0, m_range.m_c0, m_range.m_r1,
                             m_range.m_c1, count))
    return;

  std::vector<int> colIndeces;
  for (int c = m_range.m_c0; c <= m_range.m_c1; c++) colIndeces.push_back(c);
  if (ShapeTweenCmd::refuseReframe(m_range.m_r0, m_range.m_r1, colIndeces))
    return;

  ReframeUndo *undo =
      new ReframeUndo(m_range.m_r0, m_range.m_r1, colIndeces, count);

  if (!undo->isValid()) {
    delete undo;
    return;
  }

  // reframing executed on adding undo
  TUndoManager::manager()->add(undo);
}

void TColumnSelection::reframeCells(int count) {
  if (isEmpty()) return;

  int rowCount =
      TApp::instance()->getCurrentXsheet()->getXsheet()->getFrameCount();
  std::vector<int> colIndeces;
  std::set<int>::const_iterator it;
  for (it = m_indices.begin(); it != m_indices.end(); it++)
    colIndeces.push_back(*it);
  if (ShapeTweenCmd::refuseReframe(0, rowCount - 1, colIndeces)) return;

  ReframeUndo *undo = new ReframeUndo(0, rowCount - 1, colIndeces, count);

  if (!undo->isValid()) {
    delete undo;
    return;
  }

  // reframing executed on adding undo
  TUndoManager::manager()->add(undo);
}

//=============================================================================

void TCellSelection::reframeWithEmptyInbetweens() {
  if (isEmpty() || areAllColSelectedLocked()) return;

  std::vector<int> colIndeces;
  for (int c = m_range.m_c0; c <= m_range.m_c1; c++) colIndeces.push_back(c);
  if (ShapeTweenCmd::refuseReframe(m_range.m_r0, m_range.m_r1, colIndeces))
    return;

  // destruction of m_reframePopup will be done along with the main window
  if (!m_reframePopup) m_reframePopup = new ReframePopup();

  // check if the reframe popup should show the "insert blank" field.
  // The field will be hidden when;
  // 1) selected cells contain blank cell, OR
  // 2) for each column, all selected cells are identical
  bool showInsertBlankField = !hasBlankOrAllIdentical(
      TApp::instance()->getCurrentXsheet()->getXsheet(), m_range);

  m_reframePopup->showInsertBlankField(showInsertBlankField);

  int ret = m_reframePopup->exec();
  if (ret == QDialog::Rejected) return;

  int step, blank;
  m_reframePopup->getValues(step, blank);

  ReframeUndo *undo =
      new ReframeUndo(m_range.m_r0, m_range.m_r1, colIndeces, step, blank);

  if (!undo->isValid()) {
    delete undo;
    return;
  }

  // reframing executed on adding undo
  TUndoManager::manager()->add(undo);

  // select reframed range
  selectCells(m_range.m_r0, m_range.m_c0,
              m_range.m_r0 + undo->maximumRows() - 1, m_range.m_c1);
}

void TColumnSelection::reframeWithEmptyInbetweens() {
  if (isEmpty()) return;

  int rowCount =
      TApp::instance()->getCurrentXsheet()->getXsheet()->getFrameCount();
  std::vector<int> colIndeces;
  std::set<int>::const_iterator it;
  for (it = m_indices.begin(); it != m_indices.end(); it++)
    colIndeces.push_back(*it);
  if (ShapeTweenCmd::refuseReframe(0, rowCount - 1, colIndeces)) return;

  if (!m_reframePopup) m_reframePopup = new ReframePopup();

  // check if the reframe popup should show the "insert blank" field.
  // The field will be hidden when;
  // 1) selected columns contain blank cell, OR
  // 2) for each column, all contained cells are identical
  bool showInsertBlankField = !hasBlankOrAllIdentical(
      TApp::instance()->getCurrentXsheet()->getXsheet(), colIndeces);

  m_reframePopup->showInsertBlankField(showInsertBlankField);

  int ret = m_reframePopup->exec();
  if (ret == QDialog::Rejected) return;

  int step, blank;
  m_reframePopup->getValues(step, blank);

  ReframeUndo *undo = new ReframeUndo(0, rowCount - 1, colIndeces, step, blank);

  if (!undo->isValid()) {
    delete undo;
    return;
  }

  // reframing executed on adding undo
  TUndoManager::manager()->add(undo);
}

//*********************************************************************************
//    Reset Step Cells  command
//*********************************************************************************

namespace {

class ResetStepUndo final : public TUndo {
  int m_r0, m_c0, m_r1, m_c1;
  int m_rowsCount, m_colsCount;

  std::unique_ptr<TXshCell[]> m_cells;
  QMap<int, int> m_insertedCells;  //!< Count of inserted cells, by column

public:
  ResetStepUndo(int r0, int c0, int r1, int c1);

  void redo() const override;
  void undo() const override;

  int getSize() const override { return sizeof(*this); }
};

//-----------------------------------------------------------------------------

ResetStepUndo::ResetStepUndo(int r0, int c0, int r1, int c1)
    : m_r0(r0)
    , m_c0(c0)
    , m_r1(r1)
    , m_c1(c1)
    , m_rowsCount(m_r1 - m_r0 + 1)
    , m_colsCount(m_c1 - m_c0 + 1)
    , m_cells(new TXshCell[m_rowsCount * m_colsCount]) {
  assert(m_rowsCount > 0 && m_colsCount > 0);
  assert(m_cells);

  TApp *app = TApp::instance();

  int k = 0;
  for (int c = c0; c <= c1; ++c) {
    TXshCell prevCell;
    m_insertedCells[c] = 0;

    for (int r = r0; r <= r1; ++r) {
      const TXshCell &cell =
          app->getCurrentXsheet()->getXsheet()->getCell(r, c);
      m_cells[k++] = cell;

      if (prevCell != cell) {
        prevCell = cell;
        m_insertedCells[c]++;
      }
    }
  }
}

//-----------------------------------------------------------------------------

void ResetStepUndo::redo() const {
  TCG_ASSERT(m_rowsCount > 0 && m_colsCount > 0, return);

  TApp::instance()->getCurrentXsheet()->getXsheet()->resetStepCells(m_r0, m_c0,
                                                                    m_r1, m_c1);

  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
}

//-----------------------------------------------------------------------------

void ResetStepUndo::undo() const {
  TApp *app    = TApp::instance();
  TXsheet *xsh = app->getCurrentXsheet()->getXsheet();

  int k = 0;
  for (int c = m_c0; c <= m_c1; ++c) {
    xsh->removeCells(m_r0, c, m_insertedCells[c]);

    xsh->insertCells(m_r0, c, m_rowsCount);
    for (int r = m_r0; r <= m_r1; ++r) xsh->setCell(r, c, m_cells[k++]);
  }

  app->getCurrentXsheet()->notifyXsheetChanged();
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
}

}  // namespace

//=============================================================================

void TCellSelection::resetStepCells() {
  if (isEmpty() || areAllColSelectedLocked()) return;

  TUndo *undo =
      new ResetStepUndo(m_range.m_r0, m_range.m_c0, m_range.m_r1, m_range.m_c1);
  TUndoManager::manager()->add(undo);

  undo->redo();
}

//*********************************************************************************
//    Increase Step Cells  command
//*********************************************************************************

namespace {

class IncreaseStepUndo final : public TUndo {
  int m_r0, m_c0, m_r1, m_c1;
  int m_rowsCount, m_colsCount;

  std::unique_ptr<TXshCell[]> m_cells;
  QMap<int, int> m_insertedCells;

public:
  mutable int m_newR1;  //!< r1 updated by TXsheet::increaseStepCells()

public:
  IncreaseStepUndo(int r0, int c0, int r1, int c1);

  void redo() const override;
  void undo() const override;

  int getSize() const override { return sizeof(*this); }
};

//-----------------------------------------------------------------------------

IncreaseStepUndo::IncreaseStepUndo(int r0, int c0, int r1, int c1)
    : m_r0(r0)
    , m_c0(c0)
    , m_r1(r1)
    , m_c1(c1)
    , m_rowsCount(m_r1 - m_r0 + 1)
    , m_colsCount(m_c1 - m_c0 + 1)
    , m_cells(new TXshCell[m_rowsCount * m_colsCount])
    , m_newR1(m_r1) {
  assert(m_cells);

  int k = 0;
  for (int c = c0; c <= c1; ++c) {
    TXshCell prevCell;
    m_insertedCells[c] = 0;

    for (int r = r0; r <= r1; ++r) {
      const TXshCell &cell =
          TApp::instance()->getCurrentXsheet()->getXsheet()->getCell(r, c);
      m_cells[k++] = cell;

      if (prevCell != cell) {
        prevCell = cell;
        m_insertedCells[c]++;
      }
    }
  }
}

//-----------------------------------------------------------------------------

void IncreaseStepUndo::redo() const {
  m_newR1 = m_r1;
  TApp::instance()->getCurrentXsheet()->getXsheet()->increaseStepCells(
      m_r0, m_c0, m_newR1, m_c1);

  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
}

//-----------------------------------------------------------------------------

void IncreaseStepUndo::undo() const {
  TApp *app    = TApp::instance();
  TXsheet *xsh = app->getCurrentXsheet()->getXsheet();

  int k = 0;
  for (int c = m_c0; c <= m_c1; ++c) {
    xsh->removeCells(m_r0, c, m_rowsCount + m_insertedCells[c]);

    xsh->insertCells(m_r0, c, m_rowsCount);
    for (int r = m_r0; r <= m_r1; ++r) xsh->setCell(r, c, m_cells[k++]);
  }

  app->getCurrentXsheet()->notifyXsheetChanged();
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
}

}  // namespace

//=============================================================================

void TCellSelection::increaseStepCells() {
  if (isEmpty()) {
    int row = TTool::getApplication()->getCurrentFrame()->getFrame();
    int col = TTool::getApplication()->getCurrentColumn()->getColumnIndex();
    TXsheet *xsh = TApp::instance()->getCurrentXsheet()->getXsheet();
    m_range.m_r0 = row;
    m_range.m_r1 = row;
    m_range.m_c0 = col;
    m_range.m_c1 = col;
    TXshCell cell;
    cell = xsh->getCell(row, col);
    if (cell.isEmpty()) return;
  }
  if (areAllColSelectedLocked()) return;

  IncreaseStepUndo *undo = new IncreaseStepUndo(m_range.m_r0, m_range.m_c0,
                                                m_range.m_r1, m_range.m_c1);
  TUndoManager::manager()->add(undo);

  undo->redo();

  if (undo->m_newR1 != m_range.m_r1) {
    m_range.m_r1 = undo->m_newR1;
    TApp::instance()->getCurrentSelection()->notifySelectionChanged();
  }
}

//*********************************************************************************
//    Decrease Step Cells  command
//*********************************************************************************

namespace {

class DecreaseStepUndo final : public TUndo {
  int m_r0, m_c0, m_r1, m_c1;
  int m_rowsCount, m_colsCount;

  std::unique_ptr<TXshCell[]> m_cells;
  QMap<int, int> m_removedCells;

public:
  mutable int m_newR1;  //!< r1 updated by TXsheet::decreaseStepCells()

public:
  DecreaseStepUndo(int r0, int c0, int r1, int c1);

  void redo() const override;
  void undo() const override;

  int getSize() const override { return sizeof(*this); }
};

//-----------------------------------------------------------------------------

DecreaseStepUndo::DecreaseStepUndo(int r0, int c0, int r1, int c1)
    : m_r0(r0)
    , m_c0(c0)
    , m_r1(r1)
    , m_c1(c1)
    , m_rowsCount(m_r1 - m_r0 + 1)
    , m_colsCount(m_c1 - m_c0 + 1)
    , m_cells(new TXshCell[m_rowsCount * m_colsCount])
    , m_newR1(m_r1) {
  assert(m_cells);

  int k = 0;
  for (int c = c0; c <= c1; ++c) {
    TXshCell prevCell =
        TApp::instance()->getCurrentXsheet()->getXsheet()->getCell(r0, c);
    m_removedCells[c] = 0;

    bool removed = false;
    m_cells[k++] = prevCell;

    for (int r = r0 + 1; r <= r1; ++r) {
      const TXshCell &cell =
          TApp::instance()->getCurrentXsheet()->getXsheet()->getCell(r, c);
      m_cells[k++] = cell;

      if (prevCell == cell) {
        if (!removed) {
          removed = true;
          m_removedCells[c]++;
        }
      } else {
        removed  = false;
        prevCell = cell;
      }
    }
  }
}

//-----------------------------------------------------------------------------

void DecreaseStepUndo::redo() const {
  m_newR1 = m_r1;
  TApp::instance()->getCurrentXsheet()->getXsheet()->decreaseStepCells(
      m_r0, m_c0, m_newR1, m_c1);

  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
}

//-----------------------------------------------------------------------------

void DecreaseStepUndo::undo() const {
  TApp *app    = TApp::instance();
  TXsheet *xsh = app->getCurrentXsheet()->getXsheet();

  int k = 0;
  for (int c = m_c0; c <= m_c1; ++c) {
    xsh->removeCells(m_r0, c, m_rowsCount - m_removedCells[c]);

    xsh->insertCells(m_r0, c, m_rowsCount);
    for (int r = m_r0; r <= m_r1; ++r) xsh->setCell(r, c, m_cells[k++]);
  }

  app->getCurrentXsheet()->notifyXsheetChanged();
  app->getCurrentScene()->setDirtyFlag(true);
}

}  // namespace

//=============================================================================

void TCellSelection::decreaseStepCells() {
  if (isEmpty()) {
    int row = TTool::getApplication()->getCurrentFrame()->getFrame();
    int col = TTool::getApplication()->getCurrentColumn()->getColumnIndex();
    int r1  = row;
    TXsheet *xsh = TApp::instance()->getCurrentXsheet()->getXsheet();
    TXshCell cell;
    TXshCell nextCell;
    bool sameCells = true;
    cell           = xsh->getCell(row, col);
    if (cell.isEmpty()) return;

    for (int i = 1; sameCells; i++) {
      nextCell = xsh->getCell(row + i, col);
      if (nextCell.m_frameId == cell.m_frameId &&
          nextCell.m_level == cell.m_level) {
        r1 = row + i;
      } else
        sameCells = false;
    }
    m_range.m_r0 = row;
    m_range.m_r1 = r1;
    m_range.m_c0 = col;
    m_range.m_c1 = col;
    TApp::instance()->getCurrentSelection()->notifySelectionChanged();
  }
  DecreaseStepUndo *undo = new DecreaseStepUndo(m_range.m_r0, m_range.m_c0,
                                                m_range.m_r1, m_range.m_c1);
  TUndoManager::manager()->add(undo);

  undo->redo();

  if (undo->m_newR1 != m_range.m_r1) {
    m_range.m_r1 = undo->m_newR1;
    TApp::instance()->getCurrentSelection()->notifySelectionChanged();
  }
}

//*********************************************************************************
//    Rollup Cells  command
//*********************************************************************************

namespace {

class RollupUndo : public TUndo {
  int m_r0, m_c0, m_r1, m_c1;

public:
  RollupUndo(int r0, int c0, int r1, int c1)
      : m_r0(r0), m_c0(c0), m_r1(r1), m_c1(c1) {}

  void redo() const override {
    TApp *app    = TApp::instance();
    TXsheet *xsh = app->getCurrentXsheet()->getXsheet();

    xsh->rollupCells(m_r0, m_c0, m_r1, m_c1);

    app->getCurrentXsheet()->notifyXsheetChanged();
    app->getCurrentScene()->setDirtyFlag(true);
  }

  void undo() const override {
    TApp *app    = TApp::instance();
    TXsheet *xsh = app->getCurrentXsheet()->getXsheet();

    xsh->rolldownCells(m_r0, m_c0, m_r1, m_c1);

    app->getCurrentXsheet()->notifyXsheetChanged();
    app->getCurrentScene()->setDirtyFlag(true);
  }

  int getSize() const override { return sizeof(*this); }

  QString getHistoryString() override { return QObject::tr("Roll Up"); }
  int getHistoryType() override { return HistoryType::Xsheet; }
};

}  // namespace

//=============================================================================

void TCellSelection::rollupCells() {
  TUndo *undo =
      new RollupUndo(m_range.m_r0, m_range.m_c0, m_range.m_r1, m_range.m_c1);
  TUndoManager::manager()->add(undo);

  undo->redo();
}

//*********************************************************************************
//    Rolldown Cells  command
//*********************************************************************************

namespace {

class RolldownUndo final : public RollupUndo {
public:
  RolldownUndo(int r0, int c0, int r1, int c1) : RollupUndo(r0, c0, r1, c1) {}

  void redo() const override { RollupUndo::undo(); }
  void undo() const override { RollupUndo::redo(); }

  QString getHistoryString() override { return QObject::tr("Roll Down"); }
};

}  // namespace

//=============================================================================

void TCellSelection::rolldownCells() {
  TUndo *undo =
      new RolldownUndo(m_range.m_r0, m_range.m_c0, m_range.m_r1, m_range.m_c1);
  TUndoManager::manager()->add(undo);

  undo->redo();
}

//*********************************************************************************
//    Set Keyframes  command
//*********************************************************************************

void TCellSelection::setKeyframes() {
  if (isEmpty()) return;

  // Preliminary data-fetching
  TApp *app = TApp::instance();

  TXsheetHandle *xshHandle = app->getCurrentXsheet();
  TXsheet *xsh             = xshHandle->getXsheet();

  int row = m_range.m_r0, col = m_range.m_c0;

  const TXshCell &cell = xsh->getCell(row, col);
  if (cell.getSoundLevel() || cell.getSoundTextLevel()) return;

  const TStageObjectId &id =
      col >= 0 ? TStageObjectId::ColumnId(col)
               : TStageObjectId::CameraId(xsh->getCameraColumnIndex());

  TStageObject *obj = xsh->getStageObject(id);
  if (!obj) return;

  // Command body
  if (obj->isFullKeyframe(row)) {
    const TStageObject::Keyframe &key = obj->getKeyframe(row);

    UndoRemoveKeyFrame *undo = new UndoRemoveKeyFrame(id, row, key, xshHandle);
    undo->setObjectHandle(app->getCurrentObject());

    TUndoManager::manager()->add(undo);
    undo->redo();
  } else {
    UndoSetKeyFrame *undo = new UndoSetKeyFrame(id, row, xshHandle);
    undo->setObjectHandle(app->getCurrentObject());

    TUndoManager::manager()->add(undo);
    undo->redo();
  }

  TApp::instance()->getCurrentScene()->setDirtyFlag(
      true);  // Should be moved inside the undos!
}

//*********************************************************************************
//    Clone Level  command
//*********************************************************************************

bool TCellSelection::canCloneLevel(const TXshSimpleLevel *level) {
  if (!level || level->getPath().isUneditable()) return false;
  const int type = level->getType();
  // Retained SVGs have their own level type. Retained EXRs expose their
  // raster previews through the ordinary raster level type.
  return type == PLI_XSHLEVEL || type == TZP_XSHLEVEL ||
         (type == OVL_XSHLEVEL && !dynamic_cast<const TXshExrLevel *>(level));
}

namespace {

class LevelNamePopup final : public DVGui::Dialog {
  DVGui::LineEdit *m_name;
  QLabel *m_label;
  QPushButton *m_ok, *m_cancel;

public:
  LevelNamePopup(const std::wstring &defaultLevelName)
      : DVGui::Dialog(TApp::instance()->getMainWindow(), true, true,
                      "Clone Level") {
    setWindowTitle(
        QObject::tr("Clone Level", "CloneLevelUndo::LevelNamePopup"));

    beginHLayout();

    m_label = new QLabel(
        QObject::tr("Level Name:", "CloneLevelUndo::LevelNamePopup"));
    addWidget(m_label);

    m_name = new DVGui::LineEdit;
    addWidget(m_name);

    m_name->setText(QString::fromStdWString(defaultLevelName));

    endHLayout();

    m_ok     = new QPushButton(QObject::tr("Ok"));
    m_cancel = new QPushButton(QObject::tr("Cancel"));
    addButtonBarWidget(m_ok, m_cancel);

    m_ok->setDefault(true);

    connect(m_ok, SIGNAL(clicked()), this, SLOT(accept()));
    connect(m_cancel, SIGNAL(clicked()), this, SLOT(reject()));
  }

  QString getName() const { return m_name->text().trimmed(); }

  void showConflict() {
    m_label->setText(QObject::tr("That name is in use. Choose a new name."));
    m_name->selectAll();
    m_name->setFocus();
  }
};

//-----------------------------------------------------------------------------

// Build the new drawings outside the Cast. A bad frame later in the range
// must not leave earlier clones in the scene or shift any existing column.
TXshSimpleLevelP cloneDrawingsForLevel(ToonzScene *scene, TXshSimpleLevel *src,
                                       const TFilePath &path,
                                       const std::set<TFrameId> &frames) {
  const int type       = src->getType();
  TXshSimpleLevelP dst = new TXshSimpleLevel(path.getWideName());
  dst->setScene(scene);
  dst->setType(type);
  dst->setPath(scene->codeFilePath(path), true);
  dst->clonePropertiesFrom(src);
  *dst->getHookSet() = *src->getHookSet();

  if (type == OVL_XSHLEVEL) {
    dst->initializePalette();
    dst->set16BitChannelLevel(src->is16BitChannelLevel());
    dst->setFloatChannelLevel(src->isFloatChannelLevel());
  } else {
    if (!src->getPalette()) return {};
    dst->setPalette(src->getPalette()->clone());
    if (!dst->getPalette()) return {};
    dst->getPalette()->setDirtyFlag(true);
  }

  const auto expected = type == PLI_XSHLEVEL   ? TImage::VECTOR
                        : type == TZP_XSHLEVEL ? TImage::TOONZ_RASTER
                                               : TImage::RASTER;
  UCHAR flags         = ImageManager::dontPutInCache;
  if (src->is16BitChannelLevel()) flags |= ImageManager::is64bitEnabled;
  if (src->isFloatChannelLevel()) flags |= ImageManager::isFloatEnabled;
  for (const auto &fid : frames) {
    TImageP image = src->getFullsampledFrame(fid, flags);
    if (!image || image->getType() != expected) return {};
    TImageP copy = image->cloneImage();
    if (!copy || copy == image || copy->getType() != expected) return {};
    dst->setFrame(fid, copy);
  }
  dst->copyAuthoringMetadataFrom(src);
  dst->setDirtyFlag(true);
  return dst;
}

class CloneLevelUndo final : public TUndo {
  struct Column {
    TXshColumnP data = TXshColumn::createEmpty(TXshColumn::eLevelType);
    TStageObjectP stage;
  };

  TXsheetP m_sheet;
  int m_first = 0;
  std::vector<TXshSimpleLevelP> m_levels;
  mutable std::vector<Column> m_columns;
  mutable bool m_applied = false;

  static bool destinationExists(const TFilePath &path) {
    return TSystem::doesExistFileOrLevel(path) ||
           TSystem::doesExistFileOrLevel(TXshSimpleLevel::getHookPath(path)) ||
           (path.getType() == "tlv" &&
            TSystem::doesExistFileOrLevel(path.withType("tpl")));
  }

  bool nameInUse(const TFilePath &path) const {
    auto *scene = m_sheet->getScene();
    auto *cast  = scene->getLevelSet();
    if (cast->hasLevel(path.getWideName()) || cast->getLevel(*scene, path) ||
        destinationExists(path))
      return true;
    for (const auto &level : m_levels)
      if (level->getName() == path.getWideName() ||
          scene->decodeFilePath(level->getPath()) == path)
        return true;
    return false;
  }

  void notify() const {
    TApp *app = TApp::instance();
    app->getCurrentXsheet()->notifyXsheetChanged();
    app->getCurrentScene()->setDirtyFlag(true);
    app->getCurrentScene()->notifyCastChange();
  }

public:
  explicit CloneLevelUndo(TXsheet *sheet) : m_sheet(sheet) {}

  bool prepare(const TCellSelection::Range &range, bool entireLevels,
               QString &error);
  bool apply() const;
  void redo() const override {
    if (!apply())
      DVGui::warning(QObject::tr("Could not restore the cloned drawings."));
  }
  void undo() const override;

  int getSize() const override {
    return sizeof(*this) + m_columns.size() * sizeof(Column) +
           m_levels.size() * sizeof(TXshSimpleLevelP);
  }

  QString getHistoryString() override {
    QStringList names;
    for (const auto &level : m_levels)
      names << QString::fromStdWString(level->getName());
    return QObject::tr("Clone Cells %1").arg(names.join(", "));
  }
  int getHistoryType() override { return HistoryType::Xsheet; }
};

bool CloneLevelUndo::prepare(const TCellSelection::Range &range,
                             bool entireLevels, QString &error) {
  auto *scene           = m_sheet->getScene();
  const auto generation = m_sheet->columnGeneration();
  const auto history    = TUndoManager::manager()->changeGeneration();
  struct Exposure {
    int row, col;
    TXshCell cell;
  };
  std::vector<Exposure> exposures;
  std::map<TXshSimpleLevel *, std::set<TFrameId>> drawings;
  for (int col = range.m_c0; col <= range.m_c1; ++col) {
    for (int row = range.m_r0; row <= range.m_r1; ++row) {
      const auto &cell = m_sheet->getCell(row, col);
      if (cell.isEmpty()) continue;
      auto *src = cell.getSimpleLevel();
      if (!TCellSelection::canCloneLevel(src)) {
        error = QObject::tr(
            "Select only vector, Toonz raster or raster drawings to clone.");
        return false;
      }
      // Check every exposure before asking for names. Shift's getFids() list
      // cannot include missing drawings referenced by the Xsheet.
      const auto &fid = cell.getFrameId();
      if (!src->isFid(fid)) {
        error =
            QObject::tr("Drawing %1 is missing from %2. No levels were cloned.")
                .arg(QString::number(fid.getNumber()) + fid.getLetter(),
                     QString::fromStdWString(src->getName()));
        return false;
      }
      exposures.push_back({row, col, cell});
      drawings[src].insert(fid);
    }
  }
  if (drawings.empty()) return false;

  std::map<TXshSimpleLevel *, TXshLevelP> clones;
  for (auto &entry : drawings) {
    auto *src         = entry.first;
    const auto source = src->getPath();
    auto path         = scene->decodeFilePath(
                source.isEmpty() ? scene->getDefaultLevelPath(
                                       src->getType(), src->getName() + L"_clone")
                                 : source.withName(source.getWideName() + L"_clone"));
    const bool conflict = nameInUse(path);
    if (drawings.size() == 1 || conflict) {
      LevelNamePopup popup(path.getWideName());
      if (conflict) popup.showConflict();
      for (;;) {
        if (popup.exec() != QDialog::Accepted) return false;
        const auto name = popup.getName();
        if (!isValidFileName_message(name) ||
            isReservedFileName_message(name.section('.', 0, 0).toUpper()))
          return false;
        auto *app = TApp::instance();
        if (app->getCurrentScene()->getScene() != scene ||
            app->getCurrentXsheet()->getXsheet() != m_sheet.getPointer() ||
            m_sheet->columnGeneration() != generation ||
            TUndoManager::manager()->changeGeneration() != history)
          return false;
        path = path.withName(name.toStdWString());
        if (path.getWideName() != name.toStdWString() || name.endsWith('.')) {
          error = QObject::tr(
              "Enter a level name without a frame number or trailing dot.");
          return false;
        }
        if (!nameInUse(path)) break;
        popup.showConflict();
      }
    }

    // Keep the selected IDs in the set so Shift never masks a missing drawing.
    if (entireLevels) {
      std::vector<TFrameId> fids;
      src->getFids(fids);
      entry.second.insert(fids.begin(), fids.end());
    }
    auto level = cloneDrawingsForLevel(scene, src, path, entry.second);
    if (!level) {
      error = QObject::tr(
                  "Could not copy every drawing in %1. No levels were cloned.")
                  .arg(QString::fromStdWString(src->getName()));
      return false;
    }
    clones.emplace(src, level.getPointer());
    m_levels.push_back(level);
  }

  // Explicitly own any missing columns between the sheet and the destination.
  // Existing empty columns can have keys, locks and other authored settings.
  m_first = std::min(m_sheet->getColumnCount(), range.m_c1 + 1);
  m_columns.resize(range.m_c1 + range.getColCount() + 1 - m_first);
  for (const auto &item : exposures) {
    const auto &cell = item.cell;
    if (m_sheet->getCell(item.row, item.col) != cell) return false;
    auto &dst = m_columns[item.col + range.getColCount() - m_first];
    if (!dst.data->getCellColumn()->setCell(
            item.row,
            TXshCell(clones.at(cell.getSimpleLevel()), cell.getFrameId())))
      return false;
  }
  return true;
}

bool CloneLevelUndo::apply() const {
  if (m_applied) return false;
  auto *scene = m_sheet->getScene();
  auto *cast  = scene->getLevelSet();
  std::vector<TXshSimpleLevel *> pending;
  int added    = 0;
  int inserted = 0;
  try {
    // A later name dialog may have allowed a file to appear. A redo can
    // legitimately encounter the clone's own saved file.
    const bool firstRun = !m_columns.front().stage;
    for (const auto &level : m_levels) {
      auto *byName = cast->getLevel(level->getName());
      auto *byPath = cast->getLevel(*scene, level->getPath());
      if ((byName && byName != level.getPointer()) ||
          (byPath && byPath != level.getPointer()) ||
          (firstRun &&
           destinationExists(scene->decodeFilePath(level->getPath()))))
        return false;
      if (!byName) pending.push_back(level.getPointer());
    }
    for (auto *level : pending) {
      cast->insertLevel(level);
      ++added;
    }
    for (auto &column : m_columns) {
      const int col = m_first + inserted;
      m_sheet->insertColumn(col, column.data.getPointer(),
                            column.stage.getPointer());
      ++inserted;
      if (!column.stage) {
        column.stage = m_sheet->getStageObject(TStageObjectId::ColumnId(col));
        int first, last;
        if (Preferences::instance()->isLinkColumnNameWithLevelEnabled() &&
            column.data->getCellColumn()->getRange(first, last))
          column.stage->setName(
              ::to_string(m_sheet->getCell(first, col).m_level->getName()));
      }
    }
  } catch (...) {
    while (inserted) m_sheet->removeColumn(m_first + --inserted);
    while (added) cast->removeLevel(pending[--added]);
    return false;
  }
  m_applied = true;
  notify();
  return true;
}

void CloneLevelUndo::undo() const {
  if (!m_applied) return;
  auto *scene = m_sheet->getScene();
  for (int i = int(m_columns.size()); i > 0; --i)
    m_sheet->removeColumn(m_first + i - 1);
  std::set<TXshLevel *> used;
  scene->getTopXsheet()->getUsedLevels(used);
  auto *cast = scene->getLevelSet();
  for (const auto &level : m_levels)
    if (!used.count(level.getPointer()) &&
        cast->getLevel(level->getName()) == level.getPointer())
      cast->removeLevel(level.getPointer());
  m_applied = false;
  notify();
}

}  // namespace

//-----------------------------------------------------------------------------

void TCellSelection::cloneLevel() {
  const bool entireLevels =
      QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier);
  QString error;
  if (!cloneDrawings(entireLevels, error) && !error.isEmpty())
    DVGui::warning(error);
}

bool TCellSelection::cloneDrawings(bool entireLevels, QString &error) {
  error.clear();
  if (isEmpty() || m_range.m_r0 < 0 || m_range.m_c0 < 0) return false;
  auto *sheet = TApp::instance()->getCurrentXsheet()->getXsheet();
  if (!sheet || !sheet->getScene()) return false;
  auto undo        = std::make_unique<CloneLevelUndo>(sheet);
  const auto range = m_range;
  try {
    if (!undo->prepare(range, entireLevels, error)) return false;
  } catch (...) {
    error = QObject::tr("Could not read or copy the selected drawings.");
    return false;
  }
  if (!undo->apply()) {
    error = QObject::tr("Could not insert the cloned drawings.");
    return false;
  }
  TUndoManager::manager()->add(undo.release());
  return true;
}

//=============================================================================

void TCellSelection::shiftKeyframes(int direction) {
  if (isEmpty() || areAllColSelectedLocked()) return;

  int shift = m_range.getRowCount() * direction;
  if (!shift) return;

  TXsheetHandle *xsheet = TApp::instance()->getCurrentXsheet();
  TXsheet *xsh          = xsheet->getXsheet();
  TCellKeyframeSelection *cellKeyframeSelection = new TCellKeyframeSelection(
      new TCellSelection(), new TKeyframeSelection());

  cellKeyframeSelection->setXsheetHandle(xsheet);

  TUndoManager::manager()->beginBlock();
  for (int col = m_range.m_c0; col <= m_range.m_c1; col++) {
    TXshColumn *column = xsh->getColumn(col);
    if (!column || column->isLocked()) continue;

    TStageObjectId colId =
        col < 0 ? TStageObjectId::ColumnId(xsh->getCameraColumnIndex())
                : TStageObjectId::ColumnId(col);
    TStageObject *colObj = xsh->getStageObject(colId);
    TStageObject::KeyframeMap keyframes;
    colObj->getKeyframes(keyframes);
    if (!keyframes.size()) continue;
    int row = m_range.m_r0;
    for (TStageObject::KeyframeMap::iterator it = keyframes.begin();
         it != keyframes.end(); it++) {
      if (it->first < m_range.m_r0) continue;
      row = it->first;
      cellKeyframeSelection->selectCellsKeyframes(row, col,
                                                  xsh->getFrameCount(), col);
      cellKeyframeSelection->getKeyframeSelection()->shiftKeyframes(
          row, row + shift, col, col);
      break;
    }
  }
  TUndoManager::manager()->endBlock();

  delete cellKeyframeSelection;
}
