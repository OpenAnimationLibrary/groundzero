#pragma once

// The native parts of the detached column tools that the live column tools
// (automation_live_columns.cpp) run on the editor's root sheet unchanged.

#include "automation.h"

#include <QJsonObject>

#include <set>
#include <string>
#include <vector>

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

}  // namespace GroundzeroAutomation
