#pragma once

// The storyboard timing move without the editor: plan a block move of sheet
// rows, then apply or revert it. Nothing here reads TApp, so the editor's
// wrapper (storyboardtiming.cpp) and the detached worker use the same plan.
//
// Moving [first, last] before row `insertion` permutes the rows of one window
// of the sheet. Exposures, sound clips (split at the cuts, source offsets
// kept), pinned ranges, tags and every animated curve found through the
// Function Editor's own model move together: a curve moves exactly when each
// cut keeps its interpolation, and is sampled ("baked") otherwise.

#include "tdoubleparam.h"
#include "toonz/navigationtags.h"
#include "toonz/tpinnedrangeset.h"
#include "toonz/tstageobject.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"

#include <QString>
#include <QStringList>

#include <map>
#include <memory>
#include <set>
#include <vector>

class TFx;
class TXshLevelColumn;

namespace StoryboardTiming {

enum class CurveOwner { StageObject, FxParameter, SoundGain, Other };

/// What stops a move. `kind` is one of invalid_range, locked_column,
/// time_remap, stage_cycle, snapshot_budget, locked_channel, locked_object,
/// bake_required, sample_range, sample_budget.
struct Blocker {
  QString kind;
  QString text;
  int column            = -1;
  TDoubleParam *curve   = nullptr;
  TStageObject *object  = nullptr;  ///< the locked stage object of locked_object
};

/// One animated curve of the sheet. `baked` is true when the curve cannot
/// move exactly; `reasons` then names why, in the shared timing vocabulary
/// (expression, cycle, time_remap, non_keyframe_segment, step_not_one,
/// unrepresentable_cut, offset_layer).
struct CurveEntry {
  TDoubleParam *curve        = nullptr;
  CurveOwner owner           = CurveOwner::Other;
  TStageObject *stageObject  = nullptr;
  TFx *fx                    = nullptr;
  bool offsetLayer           = false;
  bool baked                 = false;
  QStringList reasons;
};

/// The result of planning. `valid` is false when the range is outside the
/// sheet; `inPlace` is true when the request leaves every row where it is.
/// With `blockers` empty the plan can be prepared and applied.
struct Plan {
  bool valid   = false;
  bool inPlace = false;
  int start    = 0;
  /// The source row of destination row `start + i`.
  std::vector<int> source;
  std::vector<CurveEntry> curves;
  std::vector<Blocker> blockers;
  int sampleStart = 0;
  int sampleEnd   = -1;
  std::map<TDoubleParam *, TStageObject *> cycleOwners;
  std::map<TDoubleParam *, TXshLevelColumn *> remapped;
  std::vector<TStageObjectP> cycledObjects;

  bool ready() const { return valid && !inPlace && blockers.empty(); }
};

/// The prepared change: every snapshot of the sheet before and after the
/// move. apply(true) moves, apply(false) restores. Neither touches the
/// editor's handles; the caller marks the scene dirty and notifies.
class Transaction {
public:
  Transaction(TXsheet *sheet, const Plan &plan);
  void apply(bool after) const;
  int size() const;

private:
  struct CurveState {
    TDoubleParamP target, before, after;
  };
  struct PinState {
    TStageObjectP object;
    TPinnedRangeSet before, after;
  };
  struct SoundState {
    int column;
    TXshColumnP before, after;
  };

  TXsheetP m_sheet;
  int m_start;
  std::vector<int> m_columns;
  std::vector<std::vector<TXshCell>> m_before, m_after;
  std::vector<SoundState> m_sounds;
  std::vector<CurveState> m_curves;
  std::vector<PinState> m_pins;
  std::vector<TStageObjectP> m_cycledObjects;
  std::vector<NavigationTags::Tag> m_tagsBefore, m_tagsAfter;
};

/// Plan moving rows [first, last] before row `insertion`. `allowBake` lets a
/// curve that cannot move exactly be sampled instead of blocking the plan.
/// The blockers are listed in the order the editor reports them.
Plan planMove(TXsheet *sheet, int first, int last, int insertion, bool allowBake);

/// Build the transaction of a ready plan.
///
/// Throws:
///   std::runtime_error when a driven curve cannot be sampled; the message
///   names the frame and the evaluator's error. Nothing was changed.
std::unique_ptr<Transaction> prepareMove(TXsheet *sheet, const Plan &plan);

}  // namespace StoryboardTiming
