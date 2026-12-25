#pragma once

#ifndef TXSHLEVELCOLUMN_INCLUDED
#define TXSHLEVELCOLUMN_INCLUDED

#include "toonz/txshcolumn.h"
#include "toonz/txshlevel.h"
#include "timage.h"

#include <cstdint>
#include <functional>
#include <map>
#include <utility>
#include <vector>

#include <memory>
#include "toonz/tshapetween.h"

#undef DVAPI
#undef DVVAR
#ifdef TOONZLIB_EXPORTS
#define DVAPI DV_EXPORT_API
#define DVVAR DV_EXPORT_VAR
#else
#define DVAPI DV_IMPORT_API
#define DVVAR DV_IMPORT_VAR
#endif

// Forward declarations
class TLevelColumnFx;
class TXshCell;
class TXshLevel;
class TDoubleParam;
class TSceneHandle;
class TXsheetHandle;
struct VectorAction;
struct VectorActionPreview;

namespace otam {
struct Action;
struct BoneAnimation;
}

struct AMActionBinding {
  TXshLevelP level;
  TFilePath path{};
  int startRow = 0;
  std::shared_ptr<const otam::Action> action;
};

struct AMBoneBinding {
  TXshLevelP level;
  std::shared_ptr<const otam::BoneAnimation> animation;
};

// All layers share the level and drawing of their column binding.
struct VectorActionLayer {
  TFilePath path;
  int startRow;
  std::shared_ptr<const VectorAction> action;
};

struct VectorActionBinding {
  TXshLevelP level;
  TFrameId fid;
  TFilePath path{};
  int startRow =
      0;  // Scene/output row; content time-remap does not retime keys.
  std::shared_ptr<const VectorAction> action;
  std::uint64_t revision = 0;
  // The existing path/startRow/action fields are the active editing target.
  std::vector<VectorActionLayer> others;

  DVAPI bool matches(const TXshCell &cell) const;
};

DVAPI void changeVectorActionBinding(TXshLevelColumn *column,
                                     const VectorActionBinding &binding,
                                     TSceneHandle *sceneHandle,
                                     TXsheetHandle *xsheetHandle,
                                     const QString &label);

//=============================================================================
//! The TXshLevelColumn class provides a column of levels in xsheet and allows
//! its management.
/*!
Inherits \b TXshCellColumn.

The class defines column of levels getLevelColumn(), more than \b TXshCellColumn
has a pointer to \b TLevelColumnFx getLevelColumnFx().

Note: Previously had an icon identification string for level icon management,
but it has been removed in the current implementation.
*/
//=============================================================================

class DVAPI TXshLevelColumn final : public TXshCellColumn {
  PERSIST_DECLARATION(TXshLevelColumn)

  TLevelColumnFx *m_fx;
  bool m_iconVisible;
  std::shared_ptr<const AMActionBinding> m_amAction;
  std::shared_ptr<const AMBoneBinding> m_amBones;
  // UI-thread only. Write permission never travels with the scene or a clone.
  std::map<TFilePath, std::function<bool(const VectorAction &)>>
      m_actionWriters;
  std::shared_ptr<const VectorActionBinding> m_vectorAction;
  std::shared_ptr<const VectorActionPreview> m_vectorActionPreview;
  //! Sorted by start row; the ranges don't overlap.
  std::vector<TShapeTween> m_shapeTweens;
  //! Removals of cells which lost tween data, so that inserting the cells back
  //! (undo) restores it.
  struct TweenRemoval {
    int row, rowCount;
    std::vector<TShapeTween> before, after;
  };
  std::vector<TweenRemoval> m_tweenRemovals;

public:
  // Shape tweens
  const std::vector<TShapeTween> &getShapeTweens() const {
    return m_shapeTweens;
  }
  //! The tween whose range holds \b row, or null.
  const TShapeTween *getShapeTween(int row) const;
  void setShapeTweens(const std::vector<TShapeTween> &tweens);
  //! Adds a tween, replacing those whose ranges it overlaps.
  void addShapeTween(const TShapeTween &tween);
  //! The tweens whose ranges lie within the \b rowCount rows from \b row, with
  //! rows counted from \b row. They travel with those cells.
  std::vector<TShapeTween> getShapeTweensWithin(int row, int rowCount) const;
  //! Removes the tweens whose ranges lie within those rows.
  void removeShapeTweensWithin(int row, int rowCount);
  //! Adds tweens whose rows are counted from \b row.
  void addShapeTweensAt(int row, const std::vector<TShapeTween> &tweens);

  // Tweens follow the cells which are inserted and removed
  void insertEmptyCells(int row, int rowCount = 1) override;
  void removeCells(int row, int rowCount = 1) override;
  // Icon visibility management
  bool isIconVisible() const { return m_iconVisible; }
  void setIconVisible(bool visible) { m_iconVisible = visible; }

  // Construction/Destruction
  TXshLevelColumn();
  ~TXshLevelColumn() override;

  // Type information
  TXshColumn::ColumnType getColumnType() const override;

  // Cell validation
  bool canSetCell(const TXshCell &cell) const override;

  // Column type casting
  TXshLevelColumn *getLevelColumn() override { return this; }

  AMActionBinding getAMAction() const;
  void setAMAction(const AMActionBinding &binding);
  AMBoneBinding getAMBones() const;
  void setAMBones(const AMBoneBinding &binding);

  bool autoSavesVectorAction() const {
    return m_actionWriters.count(getVectorAction().path) != 0;
  }
  void setVectorActionWriter(std::function<bool(const VectorAction &)> writer) {
    const auto binding = getVectorAction();
    if (writer && binding.action)
      m_actionWriters[binding.path] = std::move(writer);
    else
      m_actionWriters.erase(binding.path);
  }
  void applyVectorActionEdit(const VectorActionBinding &binding);
  VectorActionBinding getVectorAction() const;
  void setVectorAction(const VectorActionBinding &binding);
  TImageP vectorActionPose(const TXshCell &cell, const TImageP &image,
                           double frame) const;
  void setVectorActionPreview(std::uint64_t revision, int row,
                              const TImageP &image);
  TImageP vectorActionPreview(const VectorActionBinding &binding,
                              int row) const;

  // Cloning
  TXshColumn *clone() const override;

  // Serialization
  void loadData(TIStream &is) override;
  void saveData(TOStream &os) override;

  // Effects access
  TLevelColumnFx *getLevelColumnFx() const;
  TFx *getFx() const override;

  // Also gives the time remap curve the expression grammar of the xsheet
  void setXsheet(TXsheet *xsheet) override;

  // Cell operations
  // Used in TCellData::getNumbers
  // reservedLevel can be nonzero if the preferences option
  // "LinkColumnNameWithLevel" is ON and the column name is the same as some
  // level in the scene cast.
  bool setNumbers(int row, int rowCount, const TXshCell cells[],
                  TXshLevel *reservedLevel = nullptr);

  // Time remap (doc/time_remap.md). The curve and its flag
  // belong to the column fx. The remap is applied at render and preview time
  // only: getCell() is not affected, the xsheet shows the original timing.
  TDoubleParam *getTimeRemapParam() const;
  bool isTimeRemapEnabled() const;
  void setTimeRemapEnabled(bool enabled);
  //! True if the cells are looked up through the remap curve
  bool isTimeRemapActive() const;
  //! True if the remap has been used (enabled, or its curve has keys or is
  //! cycled); only then it is saved with the scene.
  bool isTimeRemapUsed() const;
  //! The row of the cell shown at \b row of the output
  int getRemappedRow(int row) const;
  //! The cell shown at \b row of the output, i.e. getCell() through the remap
  TXshCell getRemappedCell(int row) const;

  //! True if the Color Effect of the column fx (doc/animate_color_effect.md)
  //! is used: one of its parameters is not at its default.
  bool isColorEffectUsed() const;

  // Disable copying and moving
  TXshLevelColumn(const TXshLevelColumn &)            = delete;
  TXshLevelColumn &operator=(const TXshLevelColumn &) = delete;

  TXshLevelColumn(TXshLevelColumn &&)            = delete;
  TXshLevelColumn &operator=(TXshLevelColumn &&) = delete;

private:
  // Private helper methods if needed
};

#ifdef _WIN32
template class DV_EXPORT_API TSmartPointerT<TXshLevelColumn>;
#endif

// Smart pointer typedef for TXshLevelColumn
typedef TSmartPointerT<TXshLevelColumn> TXshLevelColumnP;

#endif  // TXSHLEVELCOLUMN_INCLUDED
