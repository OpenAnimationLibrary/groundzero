#pragma once

// The live sheet domain of the W4 live sheet contract: cells, columns, scene
// and output settings, stage objects and cameras edited in the open editor.
//
// This is its shared base (slice S1). Each domain slice fills in its own
// tool table, in its own file:
//   cellsTools()     automation_live_cells.cpp     S2
//   columnsTools()   automation_live_columns.cpp   S3
//   settingsTools()  automation_live_settings.cpp  S4
//   objectsTools()   automation_live_objects.cpp   S5
//   cameraTools()    automation_live_camera.cpp    S6
// The base gives every tool the same admission (runSheetTool), input
// projection (R-T2), result fields (R-T3) and domain busy reasons (R-O3).
// The shared rules themselves are the core's (automation_live_core.h,
// automation_live_history.h); this file never restates them.

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <functional>

class TStageObject;
class TXsheet;
class TDoubleKeyframe;

namespace GroundzeroAutomation {
namespace Live {

class SceneState;

// --- Snapshot sections (R-S3; AM-LS-1, AM-LS-2),
// automation_live_sheet_snapshot.cpp. The core's root snapshot calls these, so
// every field below is inside the document fingerprint.

// The core's traversal budget as the sheet sections see it.
struct SnapshotReader final {
  std::function<void()> check;
  std::function<void(const QString&)> unsupported;
  int runs = 0;
};
// columns[i] fields: exposures as runs {start, length, level_id, drawing_id}
// (at most 1024 runs in the scene), name, kind, camstand_visible,
// preview_visible, opacity, color_filter_id, object_locked, group_stack and
// fx_group_stack.
QJsonObject sheetColumnFields(SceneState& state, TXsheet& sheet, int index,
                              SnapshotReader& reader);
// stage_objects[] fields: group_stack, cycle and, on a camera, the rest of
// its TCamera (x_prevalence, interest_rect).
QJsonObject sheetStageFields(TStageObject& object);
// Root sections: scene_properties (output and preview blocks, background,
// filters, color sync) and camera_roles (output and preview camera ids).
void addSheetSections(SceneState& state, QJsonObject& snapshot);
// AM-LS-2: a key of a kind the detached tools read (constant, linear,
// ease_in_out, speed_in_out with any step); anything else, or a cycle, keeps
// the scene outside the qualified profile.
bool readableKey(const TDoubleKeyframe& key);

// One bound of the detached input made smaller for the live tool (D-LS-18).
// `path` names properties from the input root; "items" steps into an array's
// items, and every oneOf alternative holding the next property is narrowed.
// Only narrowing is allowed: a value above the detached bound is refused.
struct SchemaNarrowing final {
  QStringList path;
  QString keyword;
  double value = 0;
};

// What a tool's apply returns: the `history` object the core's commit
// returned (commitUndo, commitBlock or unchangedHistory), and how to describe
// the detached result's domain fields with live handles (R-T3). `fields` runs
// after the service has taken in the edit's membership change, so the handles
// it issues are those of the scene after the edit.
struct SheetOutcome final {
  QJsonObject history;
  std::function<QJsonObject(SceneState& state)> fields;
  // The context_reset runInEditorContext returned, added to the result when
  // it is not empty.
  QJsonObject contextReset = {};
};

using SheetApply =
    std::function<SheetOutcome(SceneState& state, const QJsonObject& params)>;

struct SheetTool final {
  // The detached tool mirrored; the live tool is "live." + mirrors (R-T1).
  QString mirrors;
  QString description;
  QList<SchemaNarrowing> narrowing;
  // The reasons of this contract the write waits for (R-O3, R-O8), as
  // contract.json lists them per tool; sheetBusyReasons() detects them.
  QStringList busyReasons;
  // GUI thread, after the admission: preflight, decide change or no change
  // (R-U4), commit through the core, verify (R-C3), notify (R-C4).
  SheetApply apply;
};

QList<SheetTool> cellsTools();
QList<SheetTool> columnsTools();
QList<SheetTool> settingsTools();
QList<SheetTool> objectsTools();
QList<SheetTool> cameraTools();

// Every sheet tool, in slice order.
const QList<SheetTool>& sheetTools();
// The live descriptor of a tool: the detached input projected by R-T2 and
// narrowed, the live name and a write annotation.
QJsonObject sheetDescriptor(const SheetTool& tool);
// The detached tool's descriptor from the worker catalogs; throws when absent.
QJsonObject detachedDescriptor(const QString& name);
// R-T2: drop document_id, expected_revision, sheet_path and the detached
// operation_id, add the live write properties, apply the narrowing.
QJsonObject projectInput(const QJsonObject& detachedInput,
                         const QList<SchemaNarrowing>& narrowing);

// The admission every sheet write takes before its apply runs, in this
// order: R-O1 and R-O8 (requireWritable), the tool's domain busy reasons
// (R-O3), R-S1 and R-S2 (requireDocumentFresh), then a scene outside the
// qualified profile is refused (R-S3). Nothing changes before it passes.
void admitSheetWrite(SceneState& state, const QStringList& busyReasons,
                     const QJsonObject& params);
// The subset of `wanted` that holds now. sub_xsheet_open is the core's
// (requireWritable) and is not repeated here. GUI thread.
QStringList sheetBusyReasons(const QStringList& wanted);
// Every reason sheetBusyReasons() knows.
QStringList sheetBusyReasonNames();

// Admit and run one sheet tool, then add the common result fields (R-T3):
// changed, undo_entry_added, before_fingerprint, after_fingerprint,
// observation_serial and history.
QJsonObject runSheetTool(SceneState& state, const QString& method,
                         const QJsonObject& params);

// SEAM(w4-core 853ccae19, context helpers): run a route that renumbers or
// removes what the person's context names, inside a commit, and keep the
// person's context following its targets (R-X2, R-X5). Returns the result's
// context_reset ({} when nothing fell back). This base predates the core's
// helper: the route runs as it is and the result is {}. At merge the body
// becomes `return withEditorContext(state, [&](const EditorContext&) {
// return route(); });` and sheetContextFollows() returns true, which enables
// the tests of the final behaviour.
struct SheetContextRemap;
QJsonObject runInEditorContext(SceneState& state,
                               const std::function<SheetContextRemap()>& route);
bool sheetContextFollows();

// R-C3, the scope half: throws native_error when a snapshot taken after the
// edit differs from the one before outside the edit's declared scope.
// `outside` removes the declared scope from a snapshot value.
void requireOutsideUnchanged(
    const QJsonObject& before, const QJsonObject& after,
    const std::function<QJsonObject(QJsonObject)>& outside);

}  // namespace Live
}  // namespace GroundzeroAutomation
