#pragma once

// The native parts of the detached column tools that the live column tools
// (automation_live_columns.cpp) run on the editor's root sheet unchanged.

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>

class TFx;
class TStageObject;
class TXshColumn;
class TXsheet;

namespace GroundzeroAutomation {

// column.create's native step: a level column at `index`, visible, named.
void insertAutomationColumn(TXsheet& sheet, int index, const std::string& name);

// The fields column.update writes.
struct ColumnState final {
  std::string name;
  bool preview, camstand, locked;
  unsigned char alpha;
  int filter;
  bool operator==(const ColumnState& other) const;
};
ColumnState columnState(TXshColumn* column, TStageObject* object);
// column.update's planned fields from its arguments; throws its errors.
// `filters` is the scene's color filter count.
ColumnState plannedColumnState(TXshColumn* column, const ColumnState& current,
                               const QJsonObject& params, int filters);
// Whether the arguments change more than the lock (a locked column refuses).
bool changesColumnContent(const QJsonObject& params);
void writeColumnState(TXshColumn* column, TStageObject* object,
                      const ColumnState& state);

// column.move's order: `moving` as a block before `target` of `before`.
std::vector<TXshColumn*> plannedColumnOrder(
    const std::vector<TXshColumn*>& before, const std::set<TXshColumn*>& moving,
    int target);
// Reorders the sheet's columns into `after`; throws native_error otherwise.
void applyColumnOrder(TXsheet& sheet, const std::vector<TXshColumn*>& after);

// How refusals name effects and stage objects: a detached document's handles
// or the live service's.
struct ColumnNames final {
  std::function<QString(TFx*)> fx;
  std::function<QString(TStageObject*)> object;
  // automationObjectDependents with the same names.
  std::function<QJsonArray(TStageObject*)> dependents;
};

// The effects every input of which comes from `columnFx`, directly or through
// such effects (the editor's column-header delete and copy rule), in
// discovery order.
std::vector<TFx*> automationExclusiveBranch(TXsheet& sheet, TFx* columnFx);

// column.delete's dependents checks: a column FX that feeds effects needs
// fx_policy delete_exclusive or disconnect ("refuse" counts as none), and a
// column object with children needs children_policy reattach_to_parent.
// Throws has_dependents.
void requireColumnDeletePolicies(TXsheet& sheet, TStageObject* object, TFx* fx,
                                 const QJsonObject& params,
                                 const ColumnNames& names);

// column.delete's effects: the branch delete_exclusive removes, and the
// consumers left with an empty port. Refuses a macro in the branch.
struct ColumnDeleteFx final {
  std::vector<TFx*> removed, disconnected;
};
ColumnDeleteFx planColumnDeleteFx(TXsheet& sheet, TFx* fx,
                                  const QString& policy,
                                  const ColumnNames& names);

// The stage objects parented to `object`, in tree order.
std::vector<TStageObject*> columnChildren(TXsheet& sheet, TStageObject* object);

// column.duplicate's checks on the source: a level column that follows no
// motion path or IK.
void requireDuplicableColumn(TXshColumn* column, TStageObject* object);
// column.duplicate's branch for fx_policy: none for column_only, the
// exclusive branch otherwise; refuses a macro and a graph past 4096 effects.
std::vector<TFx*> planColumnDuplicateFx(TXsheet& sheet, TXshColumn* source,
                                        const QString& policy,
                                        const ColumnNames& names);

struct ColumnCopyOptions final {
  std::string name;
  bool keepParent = false;
  std::vector<TFx*> branch;
};
// What column.duplicate's native step made: the copied column and its stage
// object, and each branch effect with its clone, in branch order.
struct ColumnCopy final {
  TXshColumn* column   = nullptr;
  TStageObject* object = nullptr;
  std::vector<std::pair<TFx*, TFx*>> clones;
};
// column.duplicate's native step: a clone of column `from` at `index`, its
// stage object's parameters copied, renamed, under the source's parent or the
// table, and the branch cloned onto it.
ColumnCopy duplicateAutomationColumn(TXsheet& sheet, int from, int index,
                                     const ColumnCopyOptions& options);

}  // namespace GroundzeroAutomation
