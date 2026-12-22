#pragma once

#ifndef TCOLUMNSELECTION_H
#define TCOLUMNSELECTION_H

#include "tools/alignmentselection.h"
#include "tgeometry.h"
#include <set>
#include "toonz/txshlevel.h"

class ReframePopup;

//=============================================================================
// TColumnSelection
//-----------------------------------------------------------------------------

class TColumnSelection final : public AlignmentSelection {
  std::set<int> m_indices;
  ReframePopup *m_reframePopup;

  void align(VectorAlignment::Type type) override;

public:
  TColumnSelection();
  ~TColumnSelection();

  bool isEmpty() const override;
  void selectColumn(int col, bool on = true);
  void selectNone() override;

  bool isColumnSelected(int col) const;

  const std::set<int> &getIndices() const { return m_indices; }

  void enableCommands() override;
  std::size_t alignmentCount() const override;
  void setAlternativeCommandNames();

  void copyColumns();
  void pasteColumns();
  void pasteColumnsAbove();
  void deleteColumns();
  void cutColumns();
  void insertColumns();
  void insertColumnsAbove();

  void collapse();
  void saveAsTemplate();
  void explodeChild();
  void resequence();
  void cloneChild();
  void convertToSymbol();

  void hideColumns();

  void groupColumns();
  void ungroupColumns();

  void reframeCells(int count);
  void reframe1Cells() { reframeCells(1); }
  void reframe2Cells() { reframeCells(2); }
  void reframe3Cells() { reframeCells(3); }
  void reframe4Cells() { reframeCells(4); }

  void reframeWithEmptyInbetweens();

  // Time remap of the level columns of the selection
  void timeRemapPreset(int preset);
  void columnHold() { timeRemapPreset(0); }
  void columnLoop() { timeRemapPreset(1); }
  void columnReverse() { timeRemapPreset(2); }
  void columnTimeRemapClear();
  static void getLevelSetFromColumnIndices(const std::set<int>& indices,
      std::set<TXshLevel*>& levelSet);
};

#endif  // TCELLSELECTION_H
