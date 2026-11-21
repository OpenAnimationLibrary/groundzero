#pragma once

// The W6 data of the live root snapshot (amendment AM-LC-2): sub-xsheets,
// time remaps, offset layers and published channels, motion paths, IK pins,
// hooks, Plastic, poses, annotations, storyboard panels, sound, morph hints
// and effect parameters no live tool edits. Each is written into its section
// only where the scene holds it, so it is inside the document fingerprint and
// the scope check of every live write, and it puts the scene outside the
// profile only where the detached admission refuses it too. Which live write
// refuses it, and by which reason, is the profile rule of AM-LC-2-2.

#include "automation_expression.h"

#include <QString>

#include <functional>

class TDoubleParam;
class TParam;
class TStageObject;
class TXshColumn;
class TXshLevel;
class ToonzScene;

namespace GroundzeroAutomation {
namespace Live {

class SceneState;
class SnapshotWriter;

// The core's traversal as the W6 writers see it: the writer, a curve writer
// that adds one curve's record fields to the current object inside the
// core's key budget (never a profile reason: these curves are present data),
// and the core's deadline check.
struct W6Reader final {
  SnapshotWriter& writer;
  std::function<void(TDoubleParam*)> curve;
  std::function<void()> check;
};

// A level's kind as live.inspect names it: vector, toonz_raster, raster,
// mesh, meta, sub_xsheet, sound or annotation_text; empty for a kind the
// detached admission refuses (a palette level, anything else).
QString liveLevelKind(const TXshLevel& level);
// A root column's kind: level, generator, sound, annotation or mesh; empty
// for a kind the detached admission refuses (a palette column).
QString liveColumnKind(const TXshColumn& column);

// The W6 fields of a stage object record: status, spline, offset_layers,
// published, pinned_ranges, plastic and controller, each only when present.
void writeW6StageFields(W6Reader& reader, TStageObject& object);
// The W6 fields of a level record: sheet (a sub-xsheet's size), hooks,
// texts (an annotation level's) and morph_hints, each only when present.
void writeW6LevelFields(W6Reader& reader, TXshLevel& level);
// The W6 fields of a root column record: cell_marks and a sound column's
// volume, each only when present. (A time remap is its column effect's
// timeRemap parameters, in the fx section.)
void writeW6ColumnFields(W6Reader& reader, TXshColumn& column);
// The section scene_content: poses, notes, cell_mark_definitions and
// storyboard panels of the root sheet.
void writeSceneContent(W6Reader& reader, ToonzScene& scene);
// The record fields of an effect parameter of a type no live tool edits
// (string, file path, font, not-animatable number, spectrum, tone curve):
// type opaque and its value text at frame 0 and at each key. Returns false
// for any other type.
bool writeOpaqueParameter(SnapshotWriter& writer, TParam& param);

// The detached column tools rewrite the expression texts that name columns
// a structural edit renumbers (column create, move, delete, duplicate, a
// generator's delete); the live twins do not, so such an edit is refused
// (unsupported_target, reason expression_rewrite, the keys listed). An
// expression naming a column that goes away is the detached plan's own
// has_dependents (expression_references). GUI thread, before any change.
void requireNoLiveExpressionRewrite(SceneState& state,
                                    const ColumnRenumbering& renumber,
                                    TStageObject* removed = nullptr);

}  // namespace Live
}  // namespace GroundzeroAutomation
