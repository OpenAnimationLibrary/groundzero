#include "automation_effects.h"

#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>

namespace GroundzeroAutomation {
namespace {

constexpr int maximumErrors = 64;
// The adapter appends its own codes, at most 8, to a described tool's list.
constexpr int maximumNativeErrors = maximumErrors - 8;

struct Declaration {
  ToolEffects effects;
  QStringList errors;
};

const ToolEffects kInspect{"read", "reads", {}, "none", {}, false};
const ToolEffects kInspectWorker{"read", "none", {}, "none", {}, false};
const ToolEffects kInspectPrivate{"read", "reads", {"reads_private"},
                                  "none", {},      false};
const ToolEffects kJobRead{"read", "none", {}, "reads", {}, false};
const ToolEffects kListShared{"read", "none", {"reads_shared_roots"},
                              "none", {},     false};
const ToolEffects kParseShared{"read", "none",           {"reads_shared_roots"},
                               "none", {"parse_helper"}, false};
const ToolEffects kEdit{"document_write", "writes", {}, "none", {}, true};
const ToolEffects kAdd{"document_write", "writes", {}, "none", {}, false};
// overwrites, no FX graph change, dry run offered.
const ToolEffects kEditPlanned{
    "document_write", "writes", {}, "none", {}, true, false, true};
// Additive, no FX graph change, dry run offered.
const ToolEffects kAddPlanned{
    "document_write", "writes", {}, "none", {}, false, false, true};
const ToolEffects kEditFromFile{"document_write", "writes", {"reads_roots"},
                                "none",           {},       true};
// Writes that can change the FX graph (see ToolEffects::fxGraph).
const ToolEffects kFxEdit{
    "document_write", "writes", {}, "none", {}, true, true};
const ToolEffects kFxAdd{
    "document_write", "writes", {}, "none", {}, false, true};
// Overwrites, changes the FX graph, dry run offered (deformer.bake).
const ToolEffects kFxEditPlanned{
    "document_write", "writes", {}, "none", {}, true, true, true};
const ToolEffects kFxEditFromFile{
    "document_write", "writes", {"reads_roots"}, "none", {}, true, true};
const ToolEffects kImport{
    "document_write", "writes", {"reads_roots", "writes_private"},
    "none",           {},       false};
const ToolEffects kExport{"document_write", "reads", {"writes_caller_path"},
                          "none",           {},      false};
const ToolEffects kConvert{"job_start",           "reads",
                           {"writes_private"},    "starts",
                           {"conversion_helper"}, false};
const ToolEffects kConvertFiles{
    "job_start",           "reads", {"reads_roots", "writes_private"}, "starts",
    {"conversion_helper"}, false};

// The animation key writes also address effect channels (fx_id), which
// answer the FX profile's refusals.
QStringList withFxKeyErrors(QStringList errors) {
  errors << "INVALID_PARAMS" << "NATIVE_FAILURE" << "OUT_OF_RANGE"
         << "PARAMETER_CONSTRAINT" << "RESOURCE_LIMIT" << "STALE_ENTITY"
         << "UNSUPPORTED_FX" << "UNSUPPORTED_PARAMETER" << "unsupported_target";
  return errors;
}

// One row per native tool. Its effects say what the tool can change; its
// errors are the codes it returns beyond those common to its class and inputs
// (see commonErrors). A tool registered without a row stops the worker.
const QHash<QString, Declaration>& declarations() {
  static const QHash<QString, Declaration> table{
      {"annotation_column.set_text",
       {kEdit, {"incompatible_column", "locked", "occupied_cells"}}},
      {"cell_mark.define", {kEdit, {"unsupported_content"}}},
      {"cell_mark.list",
       {kInspect,
        {"incompatible_column", "stale_revision", "unsupported_content"}}},
      {"cell_mark.set", {kEdit, {"incompatible_column", "locked"}}},
      {"note.create", {kAdd, {}}},
      {"note.delete", {kEdit, {}}},
      {"note.list", {kInspect, {"stale_revision", "unsupported_content"}}},
      {"note.update", {kEdit, {}}},
      {"animation.channels",
       {kInspect,
        {"resource_limit", "unsupported_channel", "unsupported_target"}}},
      {"animation.copy_curve",
       {kFxEdit,
        withFxKeyErrors({"invalid_handle", "invalid_unit", "locked",
                         "unsupported_channel", "unsupported_interpolation"})}},
      {"animation.delete_keys",
       {kFxEdit, withFxKeyErrors({"invalid_argument", "invalid_unit", "locked",
                                  "missing_key", "unsupported_channel",
                                  "unsupported_interpolation"})}},
      {"animation.duplicate_keys",
       {kFxEdit, withFxKeyErrors({"invalid_argument", "invalid_unit", "locked",
                                  "missing_key", "unsupported_channel",
                                  "unsupported_interpolation"})}},
      {"animation.insert_breakdown",
       {kFxEdit,
        withFxKeyErrors({"invalid_argument", "invalid_unit", "locked",
                         "unsupported_channel", "unsupported_interpolation"})}},
      {"animation.keys",
       {kInspect,
        {"invalid_unit", "resource_limit", "unsupported_channel",
         "unsupported_target"}}},
      {"animation.move_keys",
       {kFxEdit, withFxKeyErrors({"invalid_argument", "invalid_unit", "locked",
                                  "missing_key", "unsupported_channel",
                                  "unsupported_interpolation"})}},
      {"animation.retime_curve",
       {kFxEdit,
        withFxKeyErrors({"invalid_unit", "locked", "unsupported_channel",
                         "unsupported_interpolation"})}},
      {"animation.sample",
       {kInspect,
        {"cycle", "deadline_exceeded", "invalid_argument", "invalid_unit",
         "parse_error", "resource_limit", "unsupported_channel",
         "unsupported_interpolation", "unsupported_reference",
         "unsupported_target"}}},
      {"animation.set_cycle",
       {kEdit,
        {"invalid_argument", "invalid_unit", "locked", "unsupported_channel",
         "unsupported_interpolation"}}},
      {"animation.set_keys",
       {kFxEdit,
        withFxKeyErrors({"cycle", "invalid_argument", "invalid_handle",
                         "invalid_unit", "locked", "parse_error",
                         "unsupported_channel", "unsupported_interpolation",
                         "unsupported_reference"})}},
      {"curve_data.import",
       {kImport,
        {"asset_unavailable", "invalid_asset", "invalid_path", "io_error",
         "name_conflict", "not_found", "parse_error", "path_denied",
         "resource_limit"}}},
      {"curve_data.inspect",
       {kInspectPrivate, {"not_found", "parse_error", "stale_revision"}}},
      {"curve_data.remove", {kEdit, {"in_use", "not_found"}}},
      {"expression.bake",
       {kEdit,
        {"cycle", "invalid_argument", "locked", "parse_error",
         "unsupported_channel", "unsupported_interpolation",
         "unsupported_reference"}}},
      {"expression.dependencies",
       {kInspect, {"stale_revision", "unsupported_channel"}}},
      {"expression.rebind",
       {kEdit,
        {"cycle", "invalid_argument", "locked", "parse_error",
         "unsupported_channel", "unsupported_interpolation",
         "unsupported_reference"}}},
      {"expression.validate",
       {kInspect,
        {"invalid_argument", "invalid_unit", "locked", "resource_limit",
         "stale_revision", "unsupported_channel",
         "unsupported_interpolation"}}},
      {"artifact.read",
       {ToolEffects{"read", "none", {"reads_private"}, "reads", {}, false},
        {"invalid_artifact", "job_discarded", "path_denied", "unknown_artifact",
         "unsupported_artifact_kind"}}},
      {"assistance.inspect",
       {ToolEffects{"read", "none", {"reads_application"}, "none", {}, false},
        {}}},
      {"assistance.neural.preview",
       {ToolEffects{"job_start",
                    "reads",
                    {"writes_private"},
                    "starts",
                    {"neural_helper"},
                    false},
        {"component_unavailable", "deadline_exceeded", "fx_preflight_failed",
         "invalid_handle", "reference_capture_failed", "render_busy",
         "render_limit", "render_output_failed", "unknown_drawing",
         "unsafe_component_location", "unsupported_containment",
         "unsupported_reference", "unsupported_render_settings"}}},
      {"assistants.edit",
       {kEdit,
        {"missing_drawing", "resource_limit", "stale_target",
         "unsupported_content", "unsupported_geometry", "unsupported_kind",
         "unsupported_type"}}},
      {"assistants.inspect",
       {kInspect, {"missing_drawing", "stale_revision", "unsupported_type"}}},
      {"assistants.preview",
       {kInspect,
        {"missing_drawing", "resource_limit", "stale_revision",
         "unsupported_geometry", "unsupported_type"}}},
      {"assistants.types", {kInspectWorker, {}}},
      {"audio.clip.place",
       {kEdit, {"audio_overlap", "incompatible_column", "timing_conflict"}}},
      {"audio.clip.remove", {kEdit, {"locked", "not_found"}}},
      {"audio.clip.update", {kEdit, {"not_found"}}},
      {"audio.column.create", {kFxAdd, {}}},
      {"audio.column.set_volume", {kEdit, {"locked"}}},
      {"audio.import",
       {kImport, {"invalid_asset", "name_conflict", "unsupported_format"}}},
      {"audio.inspect", {kInspect, {"revision_conflict"}}},
      {"audio.mixdown",
       {kExport,
        {"already_exists", "io_error", "missing_parent",
         "publication_unsupported", "timing_conflict"}}},
      {"automation.capabilities", {kInspectWorker, {}}},
      {"automation.list_documents", {kInspectWorker, {}}},
      {"brush.erase",
       {kEdit,
        {"asset_unavailable", "deadline_exceeded", "not_found",
         "unsupported_geometry", "unsupported_style", "unsupported_type"}}},
      {"brush.erase.raster",
       {kEdit,
        {"asset_unavailable", "deadline_exceeded", "not_found",
         "unsupported_geometry", "unsupported_style", "unsupported_type"}}},
      {"brush.stroke.range",
       {kEdit,
        {"asset_unavailable", "deadline_exceeded", "not_found",
         "unsupported_geometry", "unsupported_style", "unsupported_type"}}},
      {"brush.preset.apply",
       {ToolEffects{"document_write",
                    "writes",
                    {"reads_shared_roots"},
                    "none",
                    {"parse_helper"},
                    true},
        {"io_error", "locked", "not_found", "root_unavailable", "stale_target",
         "unsupported_preset", "unsupported_style", "unsupported_type"}}},
      {"brush.preset.create",
       {ToolEffects{"document_write",
                    "none",
                    {"reads_shared_roots", "writes_shared_roots"},
                    "none",
                    {"parse_helper"},
                    false},
        {"asset_unavailable", "io_error", "name_conflict", "not_found",
         "resource_limit", "revision_conflict", "root_unavailable",
         "stale_target", "unsupported_preset"}}},
      {"brush.preset.delete",
       {ToolEffects{"document_write",
                    "none",
                    {"reads_shared_roots", "writes_shared_roots"},
                    "none",
                    {"parse_helper"},
                    true},
        {"asset_unavailable", "io_error", "name_conflict", "not_found",
         "resource_limit", "revision_conflict", "root_unavailable",
         "stale_target", "unsupported_preset"}}},
      {"brush.preset.import",
       {ToolEffects{
            "document_write",
            "none",
            {"reads_roots", "reads_shared_roots", "writes_shared_roots"},
            "none",
            {"parse_helper"},
            false},
        {"asset_unavailable", "io_error", "name_conflict", "not_found",
         "resource_limit", "revision_conflict", "root_unavailable",
         "stale_target", "unsupported_preset"}}},
      {"brush.preset.update",
       {ToolEffects{"document_write",
                    "none",
                    {"reads_shared_roots", "writes_shared_roots"},
                    "none",
                    {"parse_helper"},
                    true},
        {"asset_unavailable", "io_error", "name_conflict", "not_found",
         "resource_limit", "revision_conflict", "root_unavailable",
         "stale_target", "unsupported_preset"}}},
      {"brush.preset.inspect",
       {kParseShared,
        {"io_error", "name_conflict", "not_found", "resource_limit",
         "root_unavailable", "unsupported_preset"}}},
      {"brush.preset.list",
       {kParseShared,
        {"io_error", "resource_limit", "root_unavailable",
         "unsupported_preset"}}},
      {"brush.resource.import",
       {ToolEffects{"document_write",
                    "none",
                    {"reads_roots", "writes_shared_roots"},
                    "none",
                    {"parse_helper"},
                    false},
        {"already_exists", "asset_unavailable", "io_error", "resource_limit",
         "root_unavailable", "unsupported_preset"}}},
      {"brush.resource.inspect",
       {kParseShared,
        {"io_error", "not_found", "resource_limit", "root_unavailable",
         "unsupported_preset"}}},
      {"brush.resource.list",
       {kListShared, {"io_error", "resource_limit", "root_unavailable"}}},
      {"brush.tip.import_abr",
       {ToolEffects{"document_write",
                    "none",
                    {"reads_roots", "writes_shared_roots"},
                    "none",
                    {"parse_helper"},
                    false},
        {"already_exists", "asset_unavailable", "io_error", "resource_limit",
         "root_unavailable", "unsupported_preset"}}},
      {"brush.stroke",
       {kEditPlanned,
        {"asset_unavailable", "deadline_exceeded", "not_found",
         "stale_selection", "unknown_selection", "unsupported_geometry",
         "unsupported_kind", "unsupported_style", "unsupported_type"}}},
      {"brush.stroke.raster",
       {kEditPlanned,
        {"asset_unavailable", "deadline_exceeded", "not_found",
         "unsupported_geometry", "unsupported_kind", "unsupported_style",
         "unsupported_type"}}},
      {"camera.create", {kAdd, {"name_conflict", "unsupported_target"}}},
      {"cleanup.preview",
       {kConvertFiles,
        {"conversion_busy", "scene_host_failed", "invalid_asset",
         "invalid_handle", "invalid_path", "io_error", "job_discarded",
         "missing_drawing", "path_denied", "source_changed", "unknown_job",
         "unsupported_containment", "unsupported_format",
         "unsupported_precision", "unsupported_type"}}},
      {"cleanup.submit",
       {kConvertFiles,
        {"conversion_busy", "scene_host_failed", "invalid_asset",
         "invalid_handle", "invalid_path", "io_error", "job_discarded",
         "missing_drawing", "path_denied", "source_changed", "unknown_job",
         "unsupported_containment", "unsupported_format",
         "unsupported_precision", "unsupported_type"}}},
      {"conversion.capabilities",
       {ToolEffects{"read", "none", {}, "none", {"parse_helper"}, false}, {}}},
      {"conversion.publish",
       {ToolEffects{
            "document_write", "writes", {"reads_private"}, "none", {}, false},
        {"invalid_artifact", "job_discarded", "locked", "missing_drawing",
         "name_conflict", "result_unavailable", "source_changed",
         "unsupported_target", "unsupported_type"}}},
      {"conversion.rasterize",
       {kConvert,
        {"conversion_busy", "scene_host_failed", "invalid_handle", "io_error",
         "job_discarded", "missing_drawing", "render_unavailable",
         "source_changed", "unknown_job", "unsupported_containment",
         "unsupported_type"}}},
      {"conversion.svg_export",
       {ToolEffects{"job_start",
                    "reads",
                    {"writes_private", "writes_caller_path"},
                    "starts",
                    {"conversion_helper"},
                    false},
        {"already_exists", "conversion_busy", "scene_host_failed",
         "invalid_handle", "invalid_path", "io_error", "job_discarded",
         "missing_drawing", "missing_parent", "path_denied",
         "render_unavailable", "source_changed", "unknown_job",
         "unsupported_containment", "unsupported_type"}}},
      {"conversion.svg_import",
       {kConvertFiles,
        {"conversion_busy", "invalid_asset", "io_error", "path_denied",
         "invalid_path", "resource_limit", "unsupported_containment",
         "unsupported_content", "unsupported_drawing_id", "unsupported_type"}}},
      {"conversion.to_toonz_raster",
       {kConvertFiles,
        {"conversion_busy", "scene_host_failed", "invalid_asset",
         "invalid_handle", "invalid_path", "io_error", "job_discarded",
         "missing_drawing", "path_denied", "source_changed", "unknown_job",
         "unsupported_containment", "unsupported_format",
         "unsupported_precision", "unsupported_type"}}},
      {"conversion.vectorize",
       {kConvertFiles,
        {"conversion_busy", "scene_host_failed", "invalid_asset",
         "invalid_handle", "invalid_path", "io_error", "job_discarded",
         "missing_drawing", "path_denied", "source_changed", "unknown_job",
         "unsupported_containment", "unsupported_drawing_id",
         "unsupported_format", "unsupported_precision", "unsupported_type"}}},
      {"camera.duplicate", {kAdd, {"name_conflict", "unsupported_target"}}},
      {"camera.inspect", {kInspect, {"unsupported_target"}}},
      {"camera.list", {kInspect, {"stale_revision", "unsupported_target"}}},
      {"camera.remove",
       {kEdit, {"has_dependents", "in_use", "locked", "unsupported_target"}}},
      {"camera.select", {kEdit, {"unsupported_target"}}},
      {"camera.update",
       {kEdit, {"locked", "name_conflict", "unsupported_target"}}},
      {"cells.clear",
       {kEdit,
        {"incompatible_column", "invalid_handle", "locked", "scene_limit",
         "unsupported_target"}}},
      {"cells.copy",
       {kEdit,
        {"incompatible_column", "invalid_handle", "locked", "scene_limit",
         "unsupported_level", "unsupported_target"}}},
      {"cells.insert",
       {kEdit,
        {"incompatible_column", "invalid_handle", "locked", "scene_limit",
         "unsupported_target"}}},
      {"cells.remove",
       {kEdit,
        {"incompatible_column", "invalid_handle", "locked", "scene_limit",
         "unsupported_target"}}},
      {"cells.retime",
       {kEdit,
        {"incompatible_column", "invalid_handle", "locked", "scene_limit",
         "unsupported_target"}}},
      {"cells.replace",
       {kEdit,
        {"incompatible_column", "invalid_handle", "locked", "missing_drawing",
         "missing_level", "scene_limit", "unsupported_level",
         "unsupported_target"}}},
      {"cells.set",
       {kEdit,
        {"incompatible_column", "invalid_handle", "locked", "missing_drawing",
         "missing_level", "occupied_cells", "scene_limit", "unsupported_level",
         "unsupported_target"}}},
      {"cast.list", {kInspect, {"stale_revision"}}},
      {"cast.usage", {kInspect, {"stale_revision"}}},
      {"column.cells", {kInspect, {"incompatible_column"}}},
      {"column.create", {kFxAdd, {"unsupported_target"}}},
      {"column.delete",
       {kFxEdit,
        {"has_dependents", "incompatible_column", "locked",
         "unsupported_target"}}},
      {"column.duplicate",
       {kFxAdd, {"incompatible_column", "unsupported_target"}}},
      {"column.kinds", {kInspectWorker, {}}},
      {"column.move", {kFxEdit, {"invalid_handle", "unsupported_target"}}},
      {"column.expose",
       {kEdit,
        {"incompatible_column", "locked", "missing_drawing",
         "occupied_cells"}}},
      {"timeline.retime",
       {kFxEditPlanned,
        {"already_exists", "invalid_handle", "locked", "losses_not_accepted",
         "plan_changed", "resource_limit", "scene_limit", "stale_handle",
         "timing_conflict"}}},
      {"column.remap.set",
       {kFxEdit,
        {"invalid_handle", "locked", "stale_handle", "unsupported_target"}}},
      {"column.update", {kEdit, {"locked"}}},
      {"control.publish",
       {kAdd, {"locked", "name_conflict", "unsupported_channel"}}},
      {"control.unpublish", {kEdit, {"locked"}}},
      {"control.update",
       {kEdit, {"locked", "name_conflict", "unsupported_channel"}}},
      {"deformer.bake",
       {kFxEditPlanned,
        {"asset_unavailable", "deadline_exceeded", "locked",
         "losses_not_accepted", "name_conflict", "not_found", "plan_changed",
         "unsupported_geometry", "unsupported_level", "unsupported_target",
         "unsupported_type"}}},
      {"deformer.chain.inspect",
       {kInspect, {"revision_conflict", "unsupported_target"}}},
      {"deformer.weights.get",
       {kInspect,
        {"resource_limit", "revision_conflict", "unsupported_target"}}},
      {"deformer.weights.set", {kFxEdit, {"locked", "unsupported_target"}}},
      {"delivery.preflight",
       {ToolEffects{"read",
                    "none",
                    {"reads_private", "reads_output_roots"},
                    "reads",
                    {},
                    false},
        {"artifacts_unavailable", "invalid_path", "job_discarded",
         "path_denied", "result_unavailable", "root_unavailable", "unknown_job",
         "unsupported_target"}}},
      {"delivery.publish",
       {ToolEffects{"output_write",
                    "none",
                    {"reads_private", "writes_output_roots"},
                    "reads",
                    {},
                    false},
        {"already_exists", "artifacts_unavailable", "delivery_write_failed",
         "destination_unwritable", "insufficient_space", "invalid_artifact",
         "invalid_path", "io_error", "job_discarded", "missing_parent",
         "path_denied", "publication_unsupported", "result_unavailable",
         "root_unavailable", "unknown_job", "unsupported_target"}}},
      {"drawing.analysis.submit",
       {ToolEffects{"job_start", "reads", {}, "starts", {}, false},
        {"analysis_busy", "not_found", "scene_host_failed", "source_changed",
         "unsupported_type"}}},
      {"drawing.clone", {kAdd, {"already_exists", "unsupported_drawing_id"}}},
      {"drawing.create", {kAdd, {"already_exists", "unsupported_drawing_id"}}},
      {"drawing.inspect", {kInspect, {"not_found", "unsupported_type"}}},
      {"drawing.merge",
       {kEditPlanned,
        {"asset_unavailable", "locked", "losses_not_accepted", "not_found",
         "plan_changed", "unsupported_style", "unsupported_target",
         "unsupported_type"}}},
      {"drawing.remove",
       {kEdit, {"has_dependents", "in_use", "locked", "not_found"}}},
      {"drawing.renumber",
       {kEdit,
        {"already_exists", "locked", "not_found", "unsupported_drawing_id"}}},
      {"fx.catalog", {kInspectWorker, {}}},
      {"fx.connect",
       {kFxEdit, {"GRAPH_CYCLE", "NATIVE_FAILURE", "UNKNOWN_PORT"}}},
      {"fx.create", {kFxAdd, {"UNSUPPORTED_FX", "has_dependents"}}},
      {"fx.delete", {kFxEdit, {"UNSUPPORTED_FX", "has_dependents"}}},
      {"fx.disconnect", {kFxEdit, {"UNKNOWN_PORT"}}},
      {"fx.duplicate",
       {kFxAdd, {"INVALID_PARAMS", "UNSUPPORTED_FX", "locked"}}},
      {"fx.enabled.set", {kFxEdit, {"UNSUPPORTED_FX", "locked"}}},
      {"fx.graph", {kInspect, {"invalid_handle"}}},
      {"fx.graph.delta",
       {kInspect, {"delta_unavailable", "invalid_handle", "stale_revision"}}},
      {"fx.group.create",
       {kFxAdd,
        {"NATIVE_FAILURE", "STALE_ENTITY", "invalid_group", "locked",
         "resource_limit"}}},
      {"fx.group.remove",
       {kFxEdit,
        {"INVALID_GRAPH", "NATIVE_FAILURE", "locked", "unknown_group"}}},
      {"fx.group.rename",
       {kFxEdit,
        {"INVALID_GRAPH", "NATIVE_FAILURE", "locked", "unknown_group"}}},
      {"fx.layout.set",
       {kFxEdit, {"NATIVE_FAILURE", "STALE_ENTITY", "locked"}}},
      {"fx.link.add",
       {kFxEdit,
        {"NATIVE_FAILURE", "STALE_ENTITY", "already_linked",
         "link_incompatible", "locked", "resource_limit", "unsupported_link"}}},
      {"fx.link.remove",
       {kFxEdit, {"NATIVE_FAILURE", "STALE_ENTITY", "locked"}}},
      {"fx.macro.create", {kFxEdit, {"INVALID_MACRO", "invalid_handle"}}},
      {"fx.macro.expand", {kFxEdit, {"INVALID_MACRO"}}},
      {"fx.output.select", {kFxEdit, {"INVALID_OUTPUT"}}},
      {"fx.parameter.get",
       {kInspect, {"UNSUPPORTED_FX", "UNSUPPORTED_PARAMETER"}}},
      {"fx.parameter.set",
       {kFxEdit,
        {"INVALID_PARAMS", "OUT_OF_RANGE", "PARAMETER_CONSTRAINT",
         "UNKNOWN_PARAMETER", "UNSUPPORTED_FX", "UNSUPPORTED_PARAMETER",
         "locked"}}},
      {"fx.parameter.set_key",
       {kFxEdit,
        {"NOT_ANIMATABLE", "OUT_OF_RANGE", "UNKNOWN_PARAMETER", "locked"}}},
      {"fx.port_group.set",
       {kFxEdit,
        {"GRAPH_CYCLE", "INVALID_CONNECTION", "NATIVE_FAILURE",
         "PORT_TYPE_MISMATCH", "STALE_ENTITY", "UNSUPPORTED_FX", "locked",
         "resource_limit", "unknown_port_group"}}},
      {"fx.preset.apply",
       {kFxEditFromFile,
        {"INCOMPATIBLE_PRESET", "INVALID_PARAMS", "INVALID_PRESET",
         "PRESET_READ_FAILED", "RESOURCE_LIMIT", "UNREGISTERED_PRESET",
         "locked"}}},
      {"fx.preset.save",
       {kExport,
        {"ALREADY_EXISTS", "INVALID_PARAMS", "MISSING_PARENT",
         "PRESET_WRITE_FAILED", "RESOURCE_LIMIT", "publication_unsupported"}}},
      {"fx.recipe.list", {kInspectWorker, {}}},
      {"fx.rename", {kFxEdit, {"INVALID_PARAMS", "UNSUPPORTED_FX", "locked"}}},
      {"fx.terminal.set", {kFxEdit, {}}},
      {"hook.delete",
       {kEdit, {"has_dependents", "locked", "missing_key", "not_found"}}},
      {"hook.inspect", {kInspect, {"unsupported_level"}}},
      {"hook.set", {kEdit, {"locked", "missing_drawing"}}},
      {"journal.status",
       {ToolEffects{"read", "none", {"reads_private"}, "none", {}, false}, {}}},
      {"job.cancel",
       {ToolEffects{"job_control", "none", {}, "controls", {}, true},
        {"job_discarded"}}},
      {"job.discard",
       {ToolEffects{
            "job_control", "none", {"writes_private"}, "controls", {}, true},
        {"in_use", "io_error", "job_discarded", "path_denied",
         "scene_host_failed"}}},
      {"job.list", {kJobRead, {}}},
      {"job.result",
       {kJobRead,
        {"artifacts_unavailable", "invalid_artifact", "job_discarded",
         "result_unavailable", "scene_host_failed"}}},
      {"job.status", {kJobRead, {"job_discarded", "scene_host_failed"}}},
      {"inbetween.generate",
       {kEdit,
        {"already_exists", "asset_unavailable", "deadline_exceeded", "locked",
         "not_found", "stale_target", "unsupported_drawing_id",
         "unsupported_geometry", "unsupported_grouping", "unsupported_type"}}},
      {"inbetween.hints.list",
       {kInspect, {"not_found", "stale_revision", "unsupported_type"}}},
      {"inbetween.hints.set",
       {kEdit,
        {"asset_unavailable", "not_found", "unsupported_drawing_id",
         "unsupported_geometry", "unsupported_type"}}},
      {"inbetween.review",
       {kInspect,
        {"asset_unavailable", "not_found", "resource_limit", "stale_revision",
         "stale_target", "unsupported_drawing_id", "unsupported_type"}}},
      {"intake.import",
       {ToolEffects{"document_write",
                    "writes",
                    {"reads_roots", "writes_private"},
                    "starts",
                    {"parse_helper"},
                    false,
                    true},
        {"analysis_busy", "invalid_argument", "invalid_asset", "invalid_path",
         "io_error", "name_conflict", "not_found", "path_denied",
         "resource_limit", "source_changed", "unsupported_format",
         "unsupported_precision"}}},
      {"intake.preflight",
       {ToolEffects{"read", "reads", {"reads_roots"}, "none", {}, false},
        {"invalid_argument", "invalid_path", "io_error", "not_found",
         "path_denied", "resource_limit", "stale_revision"}}},
      {"intake.provenance",
       {ToolEffects{"read", "reads", {"reads_roots"}, "none", {}, false}, {}}},
      {"level.canvas.resize",
       {kEditPlanned,
        {"deadline_exceeded", "locked", "losses_not_accepted", "plan_changed",
         "scene_limit", "unsupported_level", "unsupported_precision"}}},
      {"level.create", {kAdd, {"name_conflict"}}},
      {"level.duplicate",
       {kAdd, {"asset_unavailable", "name_conflict", "unsupported_level"}}},
      {"level.import",
       {kImport, {"invalid_asset", "name_conflict", "unsupported_precision"}}},
      {"level.inspect", {kInspect, {}}},
      {"level.remove",
       {kEdit,
        {"has_dependents", "in_use", "locked", "missing_drawing",
         "unsupported_level", "unsupported_target"}}},
      {"level.rename", {kEdit, {"name_conflict", "unsupported_level"}}},
      {"level.settings.set",
       {kEdit, {"locked", "unsupported_level", "unsupported_target"}}},
      {"library.inspect",
       {kParseShared,
        {"invalid_library_item", "io_error", "not_found", "path_denied",
         "root_unavailable"}}},
      {"library.delete",
       {ToolEffects{"output_write",
                    "none",
                    {"reads_shared_roots", "writes_shared_roots"},
                    "none",
                    {},
                    true},
        {"already_exists", "in_use", "invalid_path", "io_error", "locked",
         "not_found", "path_denied", "read_only", "revision_conflict",
         "root_unavailable"}}},
      {"library.list",
       {kListShared,
        {"resource_limit", "revision_conflict", "root_unavailable"}}},
      {"library.preview",
       {ToolEffects{"read", "reads", {"reads_shared_roots"}, "none", {}, false},
        {"already_exists",
         "artifacts_unavailable",
         "duplicate_identity",
         "empty_level",
         "in_use",
         "invalid_artifact",
         "invalid_library_item",
         "invalid_package",
         "invalid_path",
         "invalid_scene",
         "io_error",
         "missing_drawing",
         "missing_level",
         "not_found",
         "package_limit",
         "package_write_failed",
         "path_denied",
         "read_only",
         "reader_unavailable",
         "resource_limit",
         "revision_conflict",
         "root_unavailable",
         "scene_limit",
         "unsupported_column",
         "unsupported_level",
         "unsupported_target",
         "writer_unavailable"}}},
      {"library.publish",
       {ToolEffects{
            "output_write",
            "reads",
            {"reads_shared_roots", "writes_shared_roots", "writes_private"},
            "none",
            {},
            true},
        {"already_exists",
         "artifacts_unavailable",
         "duplicate_identity",
         "empty_level",
         "invalid_artifact",
         "invalid_library_item",
         "invalid_package",
         "invalid_path",
         "invalid_scene",
         "io_error",
         "locked",
         "missing_drawing",
         "missing_level",
         "not_found",
         "package_limit",
         "package_write_failed",
         "path_denied",
         "read_only",
         "reader_unavailable",
         "root_unavailable",
         "scene_limit",
         "unsupported_column",
         "unsupported_level",
         "unsupported_target",
         "writer_unavailable"}}},
      {"library.rename",
       {ToolEffects{"output_write",
                    "none",
                    {"reads_shared_roots", "writes_shared_roots"},
                    "none",
                    {},
                    true},
        {"already_exists", "invalid_path", "io_error", "locked", "not_found",
         "path_denied", "read_only", "revision_conflict", "root_unavailable"}}},
      {"library.thumbnail",
       {kParseShared,
        {"asset_unavailable", "not_found", "resource_limit",
         "root_unavailable"}}},
      {"lipsync.apply",
       {kEdit,
        {"incompatible_column", "locked", "missing_drawing", "stale_analysis",
         "timing_conflict", "unsupported_level"}}},
      {"lipsync.import",
       {ToolEffects{
            "document_write", "reads", {"reads_roots"}, "none", {}, false},
        {"invalid_asset"}}},
      {"lipsync.inspect", {kInspect, {}}},
      {"motion_path.create", {kAdd, {}}},
      {"motion_path.delete", {kEdit, {}}},
      {"motion_path.duplicate", {kAdd, {}}},
      {"motion_path.inspect", {kInspect, {"revision_conflict"}}},
      {"motion_path.list", {kInspect, {"revision_conflict"}}},
      {"motion_path.rename", {kEdit, {}}},
      {"motion_path.update", {kEdit, {"locked", "unsupported_target"}}},
      {"object.create", {kAdd, {}}},
      {"object.delete",
       {kEdit, {"has_dependents", "locked", "unsupported_kind"}}},
      {"object.duplicate",
       {kFxAdd, {"unsupported_kind", "unsupported_target"}}},
      {"object.group", {kAdd, {"invalid_handle", "unsupported_target"}}},
      {"object.group.rename", {kEdit, {"not_found"}}},
      {"object.groups", {kInspect, {"revision_conflict"}}},
      {"object.handles.set", {kEdit, {}}},
      {"object.parent",
       {kEdit,
        {"cycle", "invalid_parent", "locked", "unsupported_interpolation",
         "unsupported_target"}}},
      {"object.path.attach", {kEdit, {}}},
      {"object.path.detach", {kEdit, {}}},
      {"object.pivot.set", {kEdit, {}}},
      {"object.rename", {kEdit, {"locked", "unsupported_target"}}},
      {"object.ungroup", {kEdit, {"not_found"}}},
      {"offset_layer.create", {kAdd, {"name_conflict", "unsupported_target"}}},
      {"offset_layer.delete", {kEdit, {"has_dependents"}}},
      {"offset_layer.bake",
       {kEdit, {"locked", "name_conflict", "unsupported_interpolation"}}},
      {"offset_layer.duplicate",
       {kAdd, {"locked", "name_conflict", "unsupported_target"}}},
      {"offset_layer.train",
       {kAdd,
        {"locked", "name_conflict", "not_found", "unsupported_interpolation",
         "unsupported_target"}}},
      {"offset_layer.update", {kEdit, {"name_conflict"}}},
      {"package.remove",
       {ToolEffects{"output_write",
                    "none",
                    {"writes_caller_path", "writes_output_roots"},
                    "none",
                    {},
                    true},
        {"in_use", "invalid_package", "modify_not_granted", "not_found",
         "package_read_failed", "package_write_failed",
         "publication_unsupported", "root_unavailable",
         "unregistered_package"}}},
      {"palette.clone_style", {kAdd, {"unsupported_style"}}},
      {"palette.color_model.inspect",
       {ToolEffects{"read", "reads", {"reads_private"}, "none", {}, false},
        {"revision_conflict", "unsupported_palette", "unsupported_type"}}},
      {"palette.color_model.remove",
       {kEdit, {"locked", "unsupported_palette", "unsupported_type"}}},
      {"palette.color_model.repick",
       {ToolEffects{
            "document_write", "writes", {"reads_private"}, "none", {}, true},
        {"asset_unavailable", "locked", "unsupported_palette",
         "unsupported_style", "unsupported_type"}}},
      {"palette.color_model.set",
       {ToolEffects{"document_write",
                    "writes",
                    {"reads_roots", "writes_private"},
                    "none",
                    {},
                    true},
        {"asset_unavailable", "io_error", "locked", "not_found", "path_denied",
         "invalid_path", "unsupported_palette", "unsupported_type"}}},
      {"palette.create_style", {kAdd, {"unsupported_style"}}},
      {"palette.inspect", {kInspect, {"unsupported_type"}}},
      {"palette.link.set",
       {kEdit, {"locked", "unsupported_style", "unsupported_type"}}},
      {"palette.link.update",
       {ToolEffects{"document_write",
                    "writes",
                    {"reads_shared_roots"},
                    "none",
                    {"parse_helper"},
                    true},
        {"duplicate_identity", "invalid_path", "io_error", "locked",
         "not_found", "path_denied", "root_unavailable", "unsupported_palette",
         "unsupported_style", "unsupported_type"}}},
      {"palette.links",
       {ToolEffects{"read",
                    "reads",
                    {"reads_shared_roots"},
                    "none",
                    {"parse_helper"},
                    false},
        {"revision_conflict", "unsupported_type"}}},
      {"palette.page.create", {kAdd, {}}},
      {"palette.page.move", {kEdit, {}}},
      {"palette.page.remove", {kEdit, {"page_not_empty"}}},
      {"palette.page.rename", {kEdit, {}}},
      {"palette.pages", {kInspect, {"unsupported_type"}}},
      {"palette.gradient.set",
       {kEdit,
        {"locked", "missing_key", "not_found", "stale_handle", "stale_target",
         "unsupported_geometry", "unsupported_style", "unsupported_type"}}},
      {"palette.keys.copy",
       {kEdit,
        {"already_exists", "locked", "missing_key", "not_found",
         "unsupported_style", "unsupported_type"}}},
      {"palette.keys.delete",
       {kEdit,
        {"locked", "missing_key", "not_found", "unsupported_style",
         "unsupported_type"}}},
      {"palette.keys.retime",
       {kEdit,
        {"already_exists", "locked", "missing_key", "not_found",
         "unsupported_style", "unsupported_type"}}},
      {"palette.keys.set",
       {kEdit,
        {"locked", "not_found", "unsupported_style", "unsupported_type"}}},
      {"palette.reference_colors.apply",
       {kEdit,
        {"locked", "unsupported_palette", "unsupported_style",
         "unsupported_type"}}},
      {"palette.rename_style", {kEdit, {"unsupported_style"}}},
      {"palette.style.move", {kEdit, {}}},
      {"palette.style.sample",
       {kInspect,
        {"not_found", "resource_limit", "scene_host_failed", "source_changed",
         "stale_revision", "unsupported_type"}}},
      {"palette.studio.load",
       {ToolEffects{"document_write",
                    "writes",
                    {"reads_shared_roots"},
                    "none",
                    {"parse_helper"},
                    true},
        {"duplicate_identity", "invalid_path", "io_error", "locked",
         "not_found", "path_denied", "revision_conflict", "root_unavailable",
         "unsupported_palette", "unsupported_style", "unsupported_type"}}},
      {"palette.style.remap",
       {kEditPlanned,
        {"in_use", "losses_not_accepted", "plan_changed", "stale_analysis",
         "unknown_job", "unsupported_style"}}},
      {"palette.style.replace_type",
       {kEditPlanned,
        {"losses_not_accepted", "plan_changed", "unsupported_style"}}},
      {"palette.style.set_params",
       {kEdit, {"missing_key", "unsupported_style"}}},
      {"palette.style_types", {kInspectWorker, {}}},
      {"palette.texture_style.create",
       {ToolEffects{"document_write",
                    "writes",
                    {"reads_roots", "writes_private"},
                    "none",
                    {},
                    false},
        {"io_error", "unsupported_format", "unsupported_precision",
         "unsupported_style"}}},
      {"palette.update_style", {kEdit, {"unsupported_style"}}},
      {"plastic.deformation.detach",
       {kEdit,
        {"has_dependents", "locked", "not_found", "unsupported_target"}}},
      {"plastic.mesh.create",
       {kAdd,
        {"asset_unavailable", "deadline_exceeded", "locked", "name_conflict",
         "not_found", "render_unavailable", "resource_limit",
         "unsupported_geometry", "unsupported_level", "unsupported_target"}}},
      {"plastic.mesh.inspect",
       {kInspect,
        {"asset_unavailable", "not_found", "resource_limit",
         "revision_conflict", "unsupported_level"}}},
      {"plastic.mesh.remesh",
       {kEdit,
        {"asset_unavailable", "deadline_exceeded", "invalid_params", "locked",
         "not_found", "render_unavailable", "resource_limit",
         "unsupported_geometry", "unsupported_level", "unsupported_target"}}},
      {"plastic.rigidity.set",
       {kEdit,
        {"asset_unavailable", "invalid_params", "locked", "not_found",
         "resource_limit", "unsupported_level"}}},
      {"plastic.skeleton.create",
       {kAdd,
        {"already_exists", "invalid_params", "locked", "name_conflict",
         "resource_limit", "unsupported_target"}}},
      {"plastic.skeleton.delete",
       {kEdit,
        {"has_dependents", "locked", "not_found", "unsupported_target"}}},
      {"plastic.skeleton.edit",
       {kEdit,
        {"has_dependents", "invalid_params", "locked", "name_conflict",
         "not_found", "resource_limit", "unsupported_target"}}},
      {"plastic.skeleton.inspect",
       {kInspect, {"not_found", "revision_conflict", "unsupported_target"}}},
      {"pose.apply",
       {kEdit,
        {"locked", "name_conflict", "stale_target", "unsupported_interpolation",
         "unsupported_target"}}},
      {"pose.base.set", {kEdit, {"invalid_handle", "unsupported_target"}}},
      {"pose.capture", {kAdd, {"name_conflict", "unsupported_target"}}},
      {"pose.delete", {kEdit, {}}},
      {"pose.inspect", {kInspect, {"revision_conflict"}}},
      {"pose.update", {kEdit, {"name_conflict", "unsupported_target"}}},
      {"project.inspect", {kInspectWorker, {"not_found", "path_denied"}}},
      {"project.create",
       {ToolEffects{"document_write",
                    "none",
                    {"writes_caller_path"},
                    "none",
                    {"parse_helper"},
                    false},
        {"already_exists", "invalid_project", "io_error", "name_conflict"}}},
      {"project.duplicate",
       {ToolEffects{"document_write",
                    "none",
                    {"reads_roots", "writes_caller_path"},
                    "none",
                    {"parse_helper"},
                    false},
        {"already_exists", "invalid_project", "io_error", "name_conflict",
         "not_found", "source_changed"}}},
      {"project.list",
       {ToolEffects{"read", "none", {"reads_roots"}, "none", {}, false},
        {"invalid_path", "io_error", "not_found", "path_denied",
         "revision_conflict"}}},
      {"project.scenes",
       {ToolEffects{"read", "none", {"reads_roots"}, "none", {}, false},
        {"invalid_path", "invalid_project", "io_error", "not_found",
         "path_denied", "resource_limit", "revision_conflict"}}},
      {"operation.list",
       {ToolEffects{"read", "none", {"reads_private"}, "none", {}, false},
        {"journal_unavailable"}}},
      {"operation.status",
       {ToolEffects{"read", "none", {"reads_private"}, "none", {}, false},
        {"journal_unavailable"}}},
      {"raster.export_png",
       {kExport,
        {"already_exists", "asset_unavailable", "io_error",
         "publication_unsupported"}}},
      {"raster.import_png",
       {kEditFromFile,
        {"already_exists", "asset_unavailable", "io_error",
         "unsupported_precision"}}},
      {"raster.area.clear",
       {kEdit,
        {"asset_unavailable", "deadline_exceeded", "locked", "not_found",
         "unsupported_precision", "unsupported_type"}}},
      {"raster.area.copy",
       {kEditPlanned,
        {"asset_unavailable", "deadline_exceeded", "locked",
         "losses_not_accepted", "not_found", "plan_changed",
         "unsupported_precision", "unsupported_style", "unsupported_transform",
         "unsupported_type"}}},
      {"raster.fill",
       {kEdit,
        {"asset_unavailable", "deadline_exceeded", "locked", "not_found",
         "unsupported_precision", "unsupported_style", "unsupported_type"}}},
      {"raster.patch", {kEdit, {}}},
      {"raster.read_pixels", {kInspect, {"not_found", "unsupported_type"}}},
      {"render.capabilities", {kInspectWorker, {}}},
      {"render.preflight",
       {ToolEffects{"read",
                    "reads",
                    {},
                    "none",
                    {"parse_helper", "media_tools"},
                    false},
        {"scene_host_failed", "stale_revision"}}},
      {"render.preview",
       {ToolEffects{
            "job_start", "reads", {"writes_private"}, "starts", {}, false},
        {"fx_preflight_failed", "invalid_package", "missing_dependency",
         "render_blocked", "render_busy", "render_limit", "render_unavailable",
         "source_changed", "unsupported_level"}}},
      {"render.submit",
       {ToolEffects{"job_start",
                    "reads",
                    {"writes_private"},
                    "starts",
                    {"media_tools"},
                    false},
        {"fx_preflight_failed", "invalid_package", "package_write_failed",
         "render_blocked", "render_busy", "render_limit",
         "render_output_failed", "render_unavailable", "unaccepted_conversion",
         "unsupported_level", "unsupported_render_settings"}}},
      {"color.match.analyze",
       {ToolEffects{"read",
                    "reads",
                    {"reads_private"},
                    "reads",
                    {"parse_helper"},
                    false},
        {"artifacts_unavailable", "frame_mismatch", "invalid_asset",
         "invalid_handle", "unknown_job", "unsupported_artifact_kind"}}},
      {"resource.import",
       {ToolEffects{"document_write",
                    "writes",
                    {"reads_roots", "writes_private"},
                    "none",
                    {"parse_helper"},
                    false},
        {"invalid_asset", "io_error", "name_conflict", "not_found",
         "unsupported_format", "unsupported_platform"}}},
      {"resource.list", {kInspectPrivate, {}}},
      {"resource.remove",
       {ToolEffects{
            "document_write", "writes", {"writes_private"}, "none", {}, true},
        {"in_use"}}},
      {"retarget.apply",
       {kEdit,
        {"invalid_handle", "locked", "resource_limit", "stale_target",
         "unsupported_interpolation"}}},
      {"retarget.propose",
       {kInspect, {"invalid_handle", "resource_limit", "revision_conflict"}}},
      {"review.compare.submit",
       {ToolEffects{
            "job_start", "reads", {"writes_private"}, "starts", {}, false},
        {"analysis_busy", "artifacts_unavailable", "frame_mismatch",
         "invalid_artifact", "io_error", "profile_conflict", "resource_limit",
         "unknown_artifact", "unknown_job", "unsupported_artifact_kind"}}},
      {"rig.dependents", {kInspect, {"invalid_handle", "revision_conflict"}}},
      {"rig.ik.apply",
       {kEditPlanned,
        {"locked", "plan_changed", "unsupported_interpolation",
         "unsupported_target"}}},
      {"rig.evaluate", {kInspect, {"invalid_handle"}}},
      {"rig.inspect", {kInspect, {"revision_conflict"}}},
      {"rig.pin.clear", {kEdit, {"invalid_handle", "locked", "not_found"}}},
      {"rig.pin.set",
       {kEdit, {"locked", "unsupported_interpolation", "unsupported_target"}}},
      {"rig.skeleton.inspect",
       {kInspect, {"resource_limit", "revision_conflict"}}},
      {"runtime.inspect",
       {ToolEffects{
            "read", "none", {}, "none", {"parse_helper", "media_tools"}, false},
        {}}},
      {"scene.check.submit",
       {ToolEffects{"job_start",
                    "reads",
                    {"reads_roots"},
                    "starts",
                    {"parse_helper"},
                    false},
        {"analysis_busy", "invalid_handle", "io_error", "scene_host_failed",
         "source_changed"}}},
      {"scene.create",
       {ToolEffects{"document_lifecycle",
                    "creates",
                    {"reads_roots"},
                    "none",
                    {"parse_helper"},
                    false},
        {"invalid_project", "not_found", "source_changed"}}},
      {"scene.dependencies",
       {ToolEffects{"read", "reads", {"reads_roots"}, "none", {}, false},
        {"stale_revision"}}},
      {"scene.discard",
       {ToolEffects{"document_lifecycle", "discards", {}, "none", {}, true},
        {"render_busy"}}},
      {"scene.import_editable",
       {ToolEffects{"job_start",
                    "reads",
                    {"reads_roots", "writes_private"},
                    "starts",
                    {},
                    false},
        {"forbidden_dependency", "import_blocked", "losses_not_accepted",
         "plan_changed", "render_busy",
         "render_limit", "scene_host_failed", "source_changed",
         "unsupported_target"}}},
      {"scene.import_plan",
       {ToolEffects{"read", "reads", {}, "none", {}, false},
        {"scene_host_failed", "source_changed", "unsupported_target"}}},
      {"scene.inventory",
       {kInspect,
        {"invalid_handle", "resource_limit", "scene_host_failed",
         "stale_revision"}}},
      {"scene.open",
       {ToolEffects{"document_lifecycle",
                    "creates",
                    {"reads_roots", "reads_private", "writes_private",
                     "reads_output_roots"},
                    "none",
                    {},
                    false},
        {"import_not_ready", "invalid_package", "missing_drawing",
         "package_limit", "package_read_failed", "project_unavailable",
         "reader_unavailable", "root_unavailable", "scene_host_failed",
         "unknown_job", "unregistered_package", "unsupported_level"}}},
      {"scene.open_read_only",
       {ToolEffects{"document_lifecycle",
                    "opens_read_only",
                    {"reads_roots"},
                    "none",
                    {"scene_host"},
                    false},
        {"invalid_project", "invalid_scene", "io_error", "not_found",
         "project_mismatch", "scene_limit", "source_changed",
         "unsupported_type"}}},
      {"scene.package_info",
       {ToolEffects{"read",
                    "none",
                    {"reads_roots", "reads_private", "reads_output_roots"},
                    "none",
                    {},
                    false},
        {"invalid_package", "package_limit", "package_read_failed",
         "root_unavailable", "unregistered_package"}}},
      {"scene.guides.set", {kEdit, {}}},
      {"scene.output.set", {kEdit, {}}},
      {"scene.properties.inspect", {kInspect, {"stale_revision"}}},
      {"scene.save_preflight",
       {ToolEffects{"read",
                    "reads",
                    {"reads_roots", "reads_private", "reads_output_roots"},
                    "none",
                    {},
                    false},
        {"invalid_path", "path_denied", "root_unavailable", "stale_revision",
         "unsupported_target"}}},
      {"scene.save_copy",
       {ToolEffects{"document_write",
                    "reads",
                    {"writes_caller_path", "writes_output_roots"},
                    "none",
                    {},
                    false},
        {"already_exists", "empty_level", "invalid_package", "missing_drawing",
         "missing_level", "missing_parent", "package_limit",
         "package_write_failed", "publication_unsupported",
         "reader_unavailable", "root_unavailable", "scene_limit",
         "unsupported_column", "unsupported_level", "writer_unavailable"}}},
      {"scene.settings", {kEdit, {"timing_conflict"}}},
      {"scene.source_status",
       {ToolEffects{"read", "reads", {"reads_roots"}, "none", {}, false},
        {"resource_limit", "scene_host_failed", "stale_revision",
         "unsupported_target"}}},
      {"scene.summary", {kInspect, {"scene_host_failed"}}},
      {"scene.validate", {kInspect, {"stale_revision"}}},
      {"shared.consumers",
       {ToolEffects{"read",
                    "reads",
                    {"reads_roots", "reads_shared_roots"},
                    "none",
                    {},
                    false},
        {"root_unavailable"}}},
      {"shared.roots", {kListShared, {}}},
      {"storyboard.panel.create", {kAdd, {"already_exists"}}},
      {"subxsheet.clone",
       {kFxAdd,
        {"cycle", "locked", "name_conflict", "unsupported_level",
         "unsupported_target"}}},
      {"subxsheet.collapse",
       {kFxEditPlanned,
        {"has_dependents", "incompatible_column", "locked",
         "losses_not_accepted", "name_conflict", "plan_changed",
         "resource_limit", "unsupported_target", "unsupported_transform"}}},
      {"subxsheet.create",
       {ToolEffects{"document_write",
                    "writes",
                    {"reads_roots", "reads_private", "writes_private",
                     "reads_output_roots"},
                    "none",
                    {},
                    false,
                    true},
        {"name_conflict", "unsupported_target", "cycle", "invalid_package",
         "unregistered_package", "package_read_failed", "root_unavailable",
         "path_denied", "invalid_path", "resource_limit", "scene_limit",
         "missing_drawing", "reader_unavailable"}}},
      {"subxsheet.delete", {kFxEdit, {"in_use", "unsupported_level"}}},
      {"subxsheet.explode",
       {kFxEditPlanned,
        {"has_dependents", "incompatible_column", "locked",
         "losses_not_accepted", "plan_changed", "timing_conflict",
         "unsupported_target", "unsupported_transform"}}},
      {"subxsheet.export_package",
       {ToolEffects{"document_write",
                    "reads",
                    {"writes_caller_path", "writes_output_roots"},
                    "none",
                    {},
                    false},
        {"already_exists", "empty_level", "invalid_package", "missing_drawing",
         "missing_parent", "package_write_failed", "publication_unsupported",
         "reader_unavailable", "root_unavailable", "scene_limit",
         "unsupported_level", "unsupported_target", "writer_unavailable"}}},
      {"subxsheet.inspect",
       {kInspect, {"stale_revision", "unsupported_level", "resource_limit"}}},
      {"subxsheet.instance.set",
       {kFxEdit,
        {"cycle", "incompatible_column", "locked", "occupied_cells",
         "unsupported_level"}}},
      {"subxsheet.rename", {kEdit, {"name_conflict", "unsupported_level"}}},
      {"storyboard.panel.delete", {kEdit, {"not_found"}}},
      {"storyboard.panel.update", {kEdit, {"already_exists", "not_found"}}},
      {"storyboard.panels", {kInspect, {"revision_conflict"}}},
      {"studio_palette.delete",
       {ToolEffects{"output_write",
                    "none",
                    {"reads_shared_roots", "writes_shared_roots"},
                    "none",
                    {"parse_helper"},
                    true},
        {"in_use", "io_error", "locked", "not_found", "read_only",
         "revision_conflict", "root_unavailable", "unsupported_palette"}}},
      {"studio_palette.folder.delete",
       {ToolEffects{"output_write",
                    "none",
                    {"reads_shared_roots", "writes_shared_roots"},
                    "none",
                    {},
                    true},
        {"already_exists", "io_error", "locked", "not_found", "read_only",
         "root_unavailable"}}},
      {"studio_palette.find", {kParseShared, {"root_unavailable"}}},
      {"studio_palette.folder.create",
       {ToolEffects{"output_write",
                    "none",
                    {"reads_shared_roots", "writes_shared_roots"},
                    "none",
                    {},
                    false},
        {"already_exists", "io_error", "locked", "not_found", "path_denied",
         "read_only", "root_unavailable"}}},
      {"studio_palette.import",
       {ToolEffects{
            "output_write",
            "none",
            {"reads_roots", "reads_shared_roots", "writes_shared_roots"},
            "none",
            {"parse_helper"},
            false},
        {"already_exists", "io_error", "locked", "not_found", "path_denied",
         "read_only", "root_unavailable", "unsupported_palette",
         "unsupported_style"}}},
      {"studio_palette.inspect",
       {kParseShared,
        {"io_error", "not_found", "revision_conflict", "root_unavailable",
         "unsupported_palette"}}},
      {"studio_palette.move",
       {ToolEffects{"output_write",
                    "none",
                    {"reads_shared_roots", "writes_shared_roots"},
                    "none",
                    {"parse_helper"},
                    false},
        {"already_exists", "io_error", "locked", "not_found", "read_only",
         "revision_conflict", "root_unavailable", "unsupported_palette"}}},
      {"studio_palette.preview",
       {ToolEffects{"read",
                    "reads",
                    {"reads_shared_roots"},
                    "none",
                    {"parse_helper"},
                    false},
        {"already_exists", "in_use", "invalid_path", "io_error", "locked",
         "not_found", "path_denied", "read_only", "resource_limit",
         "revision_conflict", "root_unavailable", "unsupported_palette",
         "unsupported_style", "unsupported_type"}}},
      {"studio_palette.reference_colors.apply",
       {ToolEffects{"output_write",
                    "none",
                    {"reads_shared_roots", "writes_shared_roots"},
                    "none",
                    {"parse_helper"},
                    true},
        {"io_error", "locked", "not_found", "read_only", "revision_conflict",
         "root_unavailable", "unsupported_palette", "unsupported_style"}}},
      {"studio_palette.publish",
       {ToolEffects{"output_write",
                    "reads",
                    {"reads_shared_roots", "writes_shared_roots"},
                    "none",
                    {"parse_helper"},
                    false},
        {"already_exists", "io_error", "locked", "not_found", "path_denied",
         "read_only", "root_unavailable", "unsupported_palette",
         "unsupported_type"}}},
      {"studio_palette.list",
       {kListShared,
        {"io_error", "not_found", "path_denied", "root_unavailable"}}},
      {"studio_palette.update",
       {ToolEffects{"output_write",
                    "reads",
                    {"reads_shared_roots", "writes_shared_roots"},
                    "none",
                    {"parse_helper"},
                    true},
        {"io_error", "locked", "not_found", "read_only", "revision_conflict",
         "root_unavailable", "unsupported_palette", "unsupported_type"}}},
      {"text.fonts", {kInspectWorker, {}}},
      {"tool.describe", {kInspectWorker, {"unknown_tool"}}},
      {"tracker.analyze",
       {ToolEffects{"job_start", "reads", {}, "starts", {}, false},
        {"analysis_busy", "invalid_handle", "missing_drawing",
         "render_unavailable", "resource_limit", "unsupported_drawing_id",
         "unsupported_level", "unsupported_target"}}},
      {"tracker.apply",
       {kEdit,
        {"artifacts_unavailable", "invalid_handle", "job_discarded", "locked",
         "not_found", "resource_limit", "result_unavailable", "stale_target",
         "unknown_job", "unsupported_level", "unsupported_target"}}},
      {"tracker.regions.set",
       {kEdit, {"locked", "not_found", "resource_limit", "unsupported_level"}}},
      {"vector.edit",
       {kEditPlanned,
        {"losses_not_accepted", "plan_changed", "unsupported_geometry",
         "unsupported_target"}}},
      {"vector.export_svg",
       {kExport,
        {"already_exists", "asset_unavailable", "invalid_argument", "io_error",
         "not_found", "publication_unsupported", "unsupported_content",
         "unsupported_type", "writer_unavailable"}}},
      {"vector.fill",
       {kEditPlanned,
        {"locked", "losses_not_accepted", "not_found", "plan_changed",
         "stale_handle", "stale_target", "unsupported_style",
         "unsupported_target"}}},
      {"vector.gap_tolerance.set",
       {kEditPlanned,
        {"locked", "losses_not_accepted", "not_found", "plan_changed",
         "unsupported_geometry", "unsupported_grouping", "unsupported_type"}}},
      {"vector.group.create",
       {kEdit, {"not_found", "unsupported_grouping", "unsupported_type"}}},
      {"vector.group.remove",
       {kEdit, {"not_found", "unsupported_grouping", "unsupported_type"}}},
      {"vector.inspect",
       {kInspect,
        {"asset_unavailable", "not_found", "resource_limit", "source_changed",
         "stale_revision", "unsupported_type"}}},
      {"vector.opacity.inspect",
       {kInspect, {"not_found", "revision_conflict", "unsupported_type"}}},
      {"vector.opacity.profile.set",
       {kEdit, {"stale_selection", "unknown_selection"}}},
      {"vector.opacity.set", {kEdit, {"stale_selection", "unknown_selection"}}},
      {"vector.order.move",
       {kEdit, {"not_found", "unsupported_grouping", "unsupported_type"}}},
      {"vector.region.isolate_style",
       {kEditPlanned,
        {"locked", "losses_not_accepted", "not_found", "plan_changed",
         "stale_handle", "unsupported_style", "unsupported_type"}}},
      {"vector.regions",
       {kInspect,
        {"invalid_handle", "not_found", "resource_limit", "stale_revision",
         "unsupported_geometry", "unsupported_grouping", "unsupported_type"}}},
      {"vector.role.set",
       {kEditPlanned,
        {"asset_unavailable", "locked", "losses_not_accepted", "not_found",
         "plan_changed", "stale_selection", "unknown_selection",
         "unsupported_geometry", "unsupported_grouping", "unsupported_style",
         "unsupported_target", "unsupported_type"}}},
      {"vector.select",
       {kInspect,
        {"not_found", "resource_limit", "revision_conflict",
         "unsupported_type"}}},
      {"vector.shape.add",
       {kAddPlanned,
        {"locked", "losses_not_accepted", "not_found", "plan_changed",
         "unsupported_geometry", "unsupported_style", "unsupported_type"}}},
      {"vector.stroke.edit",
       {kEditPlanned,
        {"locked", "losses_not_accepted", "not_found", "plan_changed",
         "unsupported_geometry", "unsupported_grouping", "unsupported_style",
         "unsupported_type"}}},
      {"vector.strokes.copy",
       {kAddPlanned,
        {"asset_unavailable", "locked", "losses_not_accepted", "not_found",
         "plan_changed", "unsupported_geometry", "unsupported_grouping",
         "unsupported_style", "unsupported_target", "unsupported_type"}}},
      {"vector.structure", {kInspect, {"not_found", "unsupported_type"}}},
      {"vector.text.create",
       {kEditPlanned,
        {"already_exists", "font_fallback", "font_not_found", "locked",
         "losses_not_accepted", "missing_glyph", "not_found", "plan_changed",
         "stale_target", "unsupported_format", "unsupported_grouping",
         "unsupported_outline", "unsupported_target", "unsupported_type"}}},
      {"vector.transform",
       {kEditPlanned,
        {"already_exists", "locked", "losses_not_accepted", "plan_changed",
         "stale_selection", "unknown_selection", "unsupported_geometry",
         "unsupported_grouping", "unsupported_transform", "unsupported_type"}}},
  };
  return table;
}

// Success shapes of the tools whose descriptors do not build their own, keyed
// by tool name. The file is a resource of the executable.
const QJsonObject& successSchemas() {
  static const QJsonObject schemas = [] {
    QFile file(":/automation/automation_output_schemas.json");
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(
        file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
      throw Error("internal_error",
                  "automation_output_schemas.json is missing or malformed.");
    return document.object();
  }();
  return schemas;
}

bool isRead(const ToolEffects& effects) { return effects.kind == "read"; }

bool isWrite(const ToolEffects& effects) {
  return effects.kind != "read" && effects.kind != "session";
}

QJsonArray grants(const ToolEffects& effects) {
  QJsonArray result{"inspect"};
  static const QSet<QString> drafting{"writes", "creates", "discards"};
  if (drafting.contains(effects.document)) result.append("draft");
  if (effects.files.contains("writes_caller_path") ||
      effects.files.contains("writes_shared_roots") ||
      effects.files.contains("writes_output_roots"))
    result.append("file");
  if (effects.job == "starts" || effects.job == "controls")
    result.append("job");
  return result;
}

QJsonObject effectsObject(const ToolEffects& effects) {
  const bool writes = isWrite(effects);
  const bool keepsRevision =
      effects.kind == "document_write" && effects.document == "writes";
  return {
      {"class", effects.kind},
      {"document", effects.document},
      {"files", QJsonArray::fromStringList(effects.files)},
      {"job", effects.job},
      {"processes", QJsonArray::fromStringList(effects.processes)},
      {"overwrites", effects.overwrites},
      {"undo", "none"},
      {"no_op", keepsRevision ? "revision_kept" : "not_applicable"},
      {"after_change_failure", writes ? "partially_applied" : "not_applicable"},
      {"rollback", "never_claimed"},
      {"retry", writes ? "receipt_replay" : "repeat_safe"},
      {"dry_run", effects.dryRun ? "plan_only" : "none"},
      {"grants", grants(effects)}};
}

// Handles other than documents, jobs and artifacts are resolved by lookups
// that refuse an unknown or retired handle with invalid_handle.
bool takesHandle(const QJsonObject& inputs) {
  static const QSet<QString> dedicated{"document_id", "operation_id", "job_id",
                                       "artifact_id"};
  for (const QString& input : inputs.keys())
    if (input.endsWith("_id") && !dedicated.contains(input)) return true;
  // A sheet_path names columns and definitions by handle.
  return inputs.contains("sheet_path") || inputs.contains("parent_sheet_path");
}

QStringList commonErrors(const ToolEffects& effects,
                         const QJsonObject& inputs) {
  QStringList result{"invalid_params", "method_not_found",   "worker_busy",
                     "native_error",   "response_too_large", "grant_denied"};
  if (inputs.contains("document_id"))
    result << "document_not_found" << "read_only_document";
  if (takesHandle(inputs)) result.append("invalid_handle");
  if (inputs.contains("job_id")) result.append("unknown_job");
  if (inputs.contains("path") || inputs.contains("directory") ||
      inputs.contains("output_path"))
    result << "path_denied" << "invalid_path";
  if (!isWrite(effects)) return result;
  result << "operation_conflict" << "partially_applied" << "resource_limit"
         << "operation_in_progress" << "operation_interrupted"
         << "receipt_expired" << "journal_unavailable" << "journal_busy";
  if (inputs.contains("expected_revision")) result.append("revision_conflict");
  return result;
}

[[noreturn]] void undeclared(const QString& name, const QString& problem) {
  throw Error("internal_error",
              "Tool " + name + " " + problem +
                  " in toolDeclarations (automation_effects.cpp).");
}

// A write requires operation_id. A read may name one only to look it up
// (operation.status), and is marked read-only where it was described.
void requireConsistent(const QString& name, const ToolEffects& effects,
                       const QJsonObject& descriptor) {
  const bool receipts = descriptor.value("inputSchema")
                            .toObject()
                            .value("required")
                            .toArray()
                            .contains(QJsonValue("operation_id"));
  const bool readOnly = descriptor.value("annotations")
                            .toObject()
                            .value("readOnlyHint")
                            .toBool(!receipts);
  if (isRead(effects) != readOnly || (!readOnly && !receipts))
    undeclared(name,
               readOnly ? "is described read-only, so it needs class read"
                        : "requires operation_id, so it needs a writing class");
}

// A write replayed from the workspace journal by a later worker carries a
// receipt beside its recorded result, so every write's success shape admits
// one.
QJsonObject receiptSchema() {
  const QJsonObject instance{
      {"type", "string"}, {"minLength", 36}, {"maxLength", 36}};
  return {{"type", "object"},
          {"additionalProperties", false},
          {"required", QJsonArray{"source", "recorded_by_worker",
                                  "recorded_at_ms", "handles_expired"}},
          {"properties",
           QJsonObject{
               {"source", QJsonObject{{"type", "string"},
                                      {"enum", QJsonArray{"journal"}}}},
               {"recorded_by_worker", instance},
               {"recorded_at_ms", QJsonObject{{"type", "integer"},
                                              {"minimum", 0},
                                              {"maximum", 9007199254740991.0}}},
               {"handles_expired", QJsonObject{{"type", "boolean"}}}}}};
}

QJsonObject withReceipt(QJsonObject success) {
  if (success.contains("oneOf")) {
    QJsonArray alternatives;
    for (const QJsonValue& alternative : success.value("oneOf").toArray())
      alternatives.append(withReceipt(alternative.toObject()));
    success.insert("oneOf", alternatives);
    return success;
  }
  if (!success.value("properties").isObject()) return success;
  QJsonObject properties = success.value("properties").toObject();
  properties.insert("receipt", receiptSchema());
  success.insert("properties", properties);
  return success;
}

QJsonObject receiptOutputSchema(QJsonObject descriptor) {
  QJsonObject schema = descriptor.value("outputSchema").toObject();
  QJsonArray shapes  = schema.value("oneOf").toArray();
  if (shapes.isEmpty()) return descriptor;
  shapes.replace(0, withReceipt(shapes.at(0).toObject()));
  schema.insert("oneOf", shapes);
  descriptor.insert("outputSchema", schema);
  return descriptor;
}

}  // namespace

QJsonObject declaredTool(QJsonObject descriptor, const ToolEffects& effects,
                         const QStringList& errors) {
  if (isWrite(effects) && descriptor.contains("outputSchema"))
    descriptor = receiptOutputSchema(descriptor);
  const QString name = descriptor.value("name").toString();
  const QJsonObject inputs =
      descriptor.value("inputSchema").toObject().value("properties").toObject();
  requireConsistent(name, effects, descriptor);
  QStringList codes = commonErrors(effects, inputs);
  for (const QString& code : errors)
    if (!codes.contains(code)) codes.append(code);
  if (codes.size() > maximumNativeErrors)
    undeclared(name, "declares more than 56 error codes; trim its row");
  descriptor.remove("mutates_document");
  descriptor.insert("effects", effectsObject(effects));
  descriptor.insert("errors", QJsonArray::fromStringList(codes));
  descriptor.insert(
      "annotations",
      QJsonObject{{"readOnlyHint", isRead(effects)},
                  {"destructiveHint", effects.overwrites && !isRead(effects)},
                  {"idempotentHint", true},
                  {"openWorldHint", false}});
  return descriptor;
}

QJsonObject declaredTool(const QJsonObject& descriptor) {
  const QString name = descriptor.value("name").toString();
  const auto found   = declarations().constFind(name);
  if (found == declarations().constEnd())
    undeclared(name, "has no effect declaration: add a row for it");
  const QJsonValue listed = successSchemas().value(name);
  if (listed.isObject() == descriptor.contains("outputSchema"))
    throw Error("internal_error",
                "Tool " + name +
                    (listed.isObject()
                         ? " has an outputSchema in its descriptor and in "
                           "automation_output_schemas.json; keep one."
                         : " has no outputSchema: add its success shape to "
                           "automation_output_schemas.json."));
  if (listed.isObject())
    return declaredTool(withOutputSchema(descriptor, listed.toObject()),
                        found->effects, found->errors);
  return declaredTool(descriptor, found->effects, found->errors);
}

QStringList declaredToolNames() { return declarations().keys(); }

QStringList outputSchemaNames() { return successSchemas().keys(); }

bool changesFxGraph(const QString& tool) {
  const auto found = declarations().constFind(tool);
  return found != declarations().constEnd() && found->effects.fxGraph;
}

bool advancesRevision(const QJsonObject& descriptor) {
  static const QSet<QString> advancing{"writes", "creates", "discards"};
  return advancing.contains(
      descriptor.value("effects").toObject().value("document").toString());
}

QJsonObject errorEnvelopeSchema() {
  const QJsonObject error{
      {"type", "object"},
      {"additionalProperties", false},
      {"required", QJsonArray{"code", "message", "details"}},
      {"properties",
       QJsonObject{{"code", QJsonObject{{"type", "string"},
                                        {"minLength", 1},
                                        {"maxLength", 64}}},
                   {"message", QJsonObject{{"type", "string"},
                                           {"minLength", 0},
                                           {"maxLength", 2048}}},
                   {"details", QJsonObject{{"type", "object"}}}}}};
  return {{"type", "object"},
          {"additionalProperties", false},
          {"required", QJsonArray{"error"}},
          {"properties", QJsonObject{{"error", error}}}};
}

namespace {

QJsonObject stringSchema(int minimum, int maximum) {
  return {{"type", "string"}, {"minLength", minimum}, {"maxLength", maximum}};
}

QJsonObject enumSchema(const QStringList& values) {
  return {{"type", "string"}, {"enum", QJsonArray::fromStringList(values)}};
}

QJsonObject arraySchema(const QJsonObject& items, int minimum, int maximum) {
  return {{"type", "array"},
          {"items", items},
          {"minItems", minimum},
          {"maxItems", maximum}};
}

QJsonObject strictObject(const QJsonObject& properties,
                         const QStringList& required) {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", properties},
          {"required", QJsonArray::fromStringList(required)}};
}

QJsonObject strictObject(const QJsonObject& properties) {
  return strictObject(properties, properties.keys());
}

QJsonObject effectsSchema() {
  const QStringList files{
      "reads_roots",         "reads_shared_roots", "reads_application",
      "reads_private",       "writes_private",     "writes_caller_path",
      "writes_shared_roots", "reads_output_roots", "writes_output_roots"};
  const QStringList processes{"parse_helper",      "media_tools",
                              "neural_helper",     "scene_host",
                              "conversion_helper", "lipsync_tools"};
  const QStringList grants{"inspect", "draft",        "file",
                           "job",     "live_inspect", "live_edit"};
  return strictObject(
      {{"class",
        enumSchema({"read", "document_write", "document_lifecycle", "job_start",
                    "job_control", "session", "output_write"})},
       {"document", enumSchema({"none", "reads", "writes", "creates",
                                "opens_read_only", "discards"})},
       {"files", arraySchema(enumSchema(files), 0, 9)},
       {"job", enumSchema({"none", "starts", "controls", "reads"})},
       {"processes",
        arraySchema(enumSchema(processes), 0, int(processes.size()))},
       {"overwrites", QJsonObject{{"type", "boolean"}}},
       {"undo", enumSchema({"none", "one_native_undo_entry"})},
       {"no_op", enumSchema({"revision_kept", "not_applicable"})},
       {"after_change_failure",
        enumSchema({"partially_applied", "not_applicable"})},
       {"rollback",
        QJsonObject{{"type", "string"}, {"const", "never_claimed"}}},
       {"retry", enumSchema({"receipt_replay", "repeat_safe"})},
       {"dry_run", enumSchema({"plan_only", "none"})},
       {"grants", arraySchema(enumSchema(grants), 1, 4)}});
}

QJsonObject descriptorSchema() {
  const QJsonObject boolean{{"type", "boolean"}};
  const QJsonObject object{{"type", "object"}};
  // Effects, errors and outputSchema come only when declarations are asked for.
  QStringList required{"name", "description", "toolset", "inputSchema",
                       "annotations"};
  return strictObject(
      {{"name", stringSchema(1, 128)},
       {"description", stringSchema(1, 8192)},
       {"toolset", stringSchema(1, 32)},
       {"inputSchema", object},
       {"outputSchema", object},
       {"annotations", strictObject({{"readOnlyHint", boolean},
                                     {"destructiveHint", boolean},
                                     {"idempotentHint", boolean},
                                     {"openWorldHint", boolean}})},
       {"effects", effectsSchema()},
       {"errors", arraySchema(stringSchema(1, 64), 1, maximumErrors)}},
      required);
}

// A field of the result runtime.inspect also reports, such as the platform.
QJsonObject runtimeFieldSchema(const QString& field) {
  return successSchemas()
      .value("runtime.inspect")
      .toObject()
      .value("properties")
      .toObject()
      .value(field)
      .toObject();
}

QJsonObject readOnlyScenesSchema() {
  const QJsonObject count{
      {"type", "integer"}, {"minimum", 0}, {"maximum", 9007199254740991.0}};
  return strictObject({{"available", QJsonObject{{"type", "boolean"}}},
                       {"max_documents", count},
                       {"host_memory_bytes", count},
                       {"open_deadline_ms", count},
                       {"read_deadline_ms", count},
                       {"profile", stringSchema(1, 64)}});
}

QJsonObject authoritySchema() {
  const QJsonObject path = stringSchema(1, 4096);
  const QJsonObject sharedRoot =
      strictObject({{"role", enumSchema(sharedRootRoles())},
                    {"path", path},
                    {"writable", QJsonObject{{"type", "boolean"}}}});
  return strictObject(
      {{"grants",
        arraySchema(enumSchema({"inspect", "draft", "file", "job"}), 1, 4)},
       {"domains", arraySchema(stringSchema(1, 32), 1, 64)},
       {"workspace", path},
       {"input_roots", arraySchema(path, 0, 16)},
       {"shared_roots", arraySchema(sharedRoot, 0, 4)},
       {"output_roots",
        arraySchema(
            strictObject(
                {{"name", QJsonObject{{"type", "string"},
                                      {"minLength", 1},
                                      {"maxLength", 32},
                                      {"pattern", "^[a-z][a-z0-9_-]{0,31}$"}}},
                 {"path", path},
                 {"modify", QJsonObject{{"type", "boolean"}}}}),
            0, 8)},
       {"media_tools",
        QJsonObject{
            {"oneOf", QJsonArray{path, QJsonObject{{"type", "null"}}}}}},
       {"digest", stringSchema(64, 64)}});
}

}  // namespace

QJsonObject capabilitiesResultSchema() {
  const QJsonObject toolset =
      strictObject({{"name", stringSchema(1, 32)},
                    {"description", stringSchema(1, 1024)},
                    {"tools", arraySchema(stringSchema(1, 128), 0, 1024)}});
  return strictObject(
      {{"protocol_version", QJsonObject{{"type", "integer"}, {"const", 6}}},
       {"workspace", stringSchema(1, 4096)},
       {"tools", arraySchema(descriptorSchema(), 0, 64)},
       {"tool_count",
        QJsonObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 1024}}},
       {"next_offset",
        QJsonObject{{"oneOf", QJsonArray{QJsonObject{{"type", "integer"},
                                                     {"minimum", 1},
                                                     {"maximum", 4096}},
                                         QJsonObject{{"type", "null"}}}}}},
       {"toolsets", arraySchema(toolset, 1, 64)},
       {"media_tools_configured", QJsonObject{{"type", "boolean"}}},
       {"isolation",
        QJsonObject{{"type", "string"}, {"const", "private_process"}}},
       {"platform", runtimeFieldSchema("platform")},
       {"worker", runtimeFieldSchema("worker")},
       {"read_only_scenes", readOnlyScenesSchema()},
       {"journal",
        strictObject(
            {{"available", QJsonObject{{"type", "boolean"}}},
             {"state", enumSchema({"ok", "damaged", "unavailable"})},
             {"format_version",
              QJsonObject{
                  {"type", "integer"}, {"minimum", 1}, {"maximum", 65535}}},
             {"path", QJsonObject{{"type", "string"},
                                  {"const", ".groundzero/journal"}}}})},
       {"authority", authoritySchema()}});
}

QJsonObject toolDescriptionResultSchema(int maximumTools) {
  const QJsonObject tool = strictObject(
      {{"name", stringSchema(1, 128)},
       {"toolset", stringSchema(1, 32)},
       {"inputSchema", QJsonObject{{"type", "object"}}},
       {"effects", effectsSchema()},
       {"errors", arraySchema(stringSchema(1, 64), 1, maximumErrors)},
       {"outputSchema", QJsonObject{{"type", "object"}}}});
  return strictObject({{"tools", arraySchema(tool, 1, maximumTools)}});
}

QJsonObject documentListResultSchema() {
  const QJsonObject document = strictObject(
      {{"document_id", stringSchema(1, 128)},
       {"revision", stringSchema(1, 80)},
       {"access", enumSchema({"editable", "read_only"})},
       {"host_state",
        QJsonObject{{"oneOf", QJsonArray{enumSchema({"ready", "lost"}),
                                         QJsonObject{{"type", "null"}}}}}}});
  return strictObject({{"documents", arraySchema(document, 0, 256)}});
}

QJsonObject outputSchema(const QJsonObject& success) {
  return {{"type", "object"},
          {"oneOf", QJsonArray{success, errorEnvelopeSchema()}}};
}

QJsonObject withOutputSchema(QJsonObject descriptor,
                             const QJsonObject& success) {
  descriptor.insert("outputSchema", outputSchema(success));
  return descriptor;
}

}  // namespace GroundzeroAutomation
