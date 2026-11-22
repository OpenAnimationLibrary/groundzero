"""Read the required output fields the schema check cannot follow to their writer.

`mcp_schema_required` proves a required field by finding the write on every path from a tool's
handler. A few writers sit outside that path: the sheet scope the dispatcher adds to every
sheet-scoped write (echoing the request's validated `sheet_path`), the import job's record
(reached through the job registry's virtual call), and rows built in loops (palette mappings,
sub-xsheet blocking rows, shaped text runs). These fields are
listed under `read` in automation_output_schema_proofs.json; the cases here read them where
they are written. Fields whose writer the check cannot follow (the alternatives of a `oneOf`
chosen by `kind`, a graph delta the dispatcher attaches) stay under `carried` with a
`proven_by` link to the case that reads them, here or in another case file; the close runs
those cases and `mcp_schema_required.py --promote-cases` moves the fields to `read`.
"""

from __future__ import annotations

from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_gradient_cases import _gradient
from mcp_import_job_cases import imported
from mcp_import_report_cases import _linked_scene
from mcp_scene_access_cases import open_scene, project_id
from mcp_studio_palette_cases import call
from mcp_style_key_cases import RED, _level, _sample, _style
from mcp_style_type_cases import _create, catalog, procedural
from mcp_subxsheet_cases import _collapse, _expression_scene
from mcp_text_cases import _fixture as _text_fixture

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance


def _inner_sheet(case: NativeAcceptance, document: str) -> list[dict[str, str]]:
    made = case.mutate(
        "subxsheet.create",
        document,
        name="Inner",
        column_position=0,
        start_row=0,
        source={"kind": "empty", "camera": "match_parent"},
    )
    return [{"column_id": made["instance_column_id"], "level_id": made["definition"]["level_id"]}]


def _scoped(case: NativeAcceptance, method: str, document: str, **params: Any) -> dict[str, Any]:
    result = case.mutate(method, document, **params)
    case.assertEqual(result["scope"]["sheet_path"], params["sheet_path"], method)
    return result


@acceptance_case(shared_worker=True)
def scoped_writes_echo_their_sheet_path(case: NativeAcceptance) -> None:
    """Every sheet-scoped write reports the sheet it changed: `scope.sheet_path` repeats the
    request's path, each step with its `column_id` and `level_id` (column, camera, object,
    note and cell-mark writes); fx.graph.delta, which journals the top sheet only, reports an
    empty path."""
    document = case.create("Scoped writes")
    path = _inner_sheet(case, document)
    column = _scoped(case, "column.create", document, name="Art", sheet_path=path)
    _scoped(case, "column.update", document, column_id=column["column_id"], name="Art 2",
            sheet_path=path)  # fmt: skip
    camera = case.success("camera.inspect", {"document_id": document, "sheet_path": path})
    _scoped(case, "camera.update", document, camera_id=camera["camera_id"], width_px=64,
            height_px=36, sheet_path=path)  # fmt: skip
    peg = _scoped(case, "object.create", document, name="Peg", kind="pegbar", sheet_path=path)
    _scoped(case, "object.parent", document, object_id=column["object_id"],
            parent_id=peg["object_id"], placement_policy="preserve_local",
            sheet_path=path)  # fmt: skip
    _scoped(case, "note.create", document, sheet_path=path, color_index=0,
            anchor={"row": 0, "column": {"kind": "position", "index": 0}},
            content={"kind": "plain", "text": "Inside"})  # fmt: skip
    _scoped(case, "cell_mark.set", document, column_id=column["column_id"],
            marks=[{"row": 0, "mark_id": 1}], sheet_path=path)  # fmt: skip
    delta = case.success(
        "fx.graph.delta",
        {"document_id": document, "from_revision": "1", "sheet_path": []},
    )
    case.assertEqual(delta["sheet_path"], [])


@acceptance_case
def import_record_and_palette_rows_carry_their_fields(case: NativeAcceptance) -> None:
    """scene.import_plan's converted_to_solid rows carry style_id and native_tag, and the
    completed import job's record carries the levels and drawings it wrote."""
    worker = case.worker
    opened = open_scene(case, worker, _linked_scene(case), project_id(case, worker, "LinkedShow"))
    document = opened["document_id"]
    plan = call(case, worker, "scene.import_plan", {"document_id": document})
    row = plan["palette_mappings"][0]["converted_to_solid"][0]
    case.assertEqual((row["style_id"], row["native_tag"]), (2, 3))
    record = imported(case, worker, document)
    status = call(case, worker, "job.status", {"job_id": record["job_id"]})
    case.assertEqual((status["import"]["levels"], status["import"]["drawings"]), (1, 1))


@acceptance_case(shared_worker=True)
def collapse_blocking_rows_name_their_reason(case: NativeAcceptance) -> None:
    """Every row of a blocked subxsheet.collapse plan carries its reason and message
    (blockRecord writes both for each row)."""
    document, columns = _expression_scene(case)
    ids = [columns[1]["column_id"], columns[2]["column_id"]]
    plan = _collapse(case, document, column_ids=ids, dry_run=True)["plan"]
    case.assertFalse(plan["admissible"])
    case.assertTrue(plan["blocking"], plan)
    for row in plan["blocking"]:
        case.assertTrue(row["reason"] and row["message"], row)


@acceptance_case
def text_font_runs_carry_every_field(case: NativeAcceptance) -> None:
    """vector.text.create lists each shaped run with its block, font, size, direction, glyphs
    and font-table digest (the text inspector writes all of them for every run)."""
    document, target = _text_fixture(case)
    result = case.success("vector.text.create", case.write_params(document, target))
    case.revisions[document] = result["revision"]
    case.assertTrue(result["font_runs"], result)
    for run in result["font_runs"]:
        case.assertGreaterEqual(run["block"], 0)
        case.assertTrue(run["family"] and run["pixel_size"] > 0, run)
        case.assertIsInstance(run["right_to_left"], bool)
        case.assertTrue(run["glyph_ids"] and all(item > 0 for item in run["glyph_ids"]), run)
        case.assertRegex(run["name_table_sha256"], r"^[0-9a-f]{64}$")


@acceptance_case
def gradient_and_procedural_styles_report_their_value_kinds(case: NativeAcceptance) -> None:
    """palette.rename_style and palette.clone_style on a gradient style report its main color
    (`color`) and a static value of kind linear_gradient with main_color and point_color;
    palette.style.sample reports `color` for a solid style, both gradient colors for a gradient
    and `native_tag` for a class that is neither (a fur style)."""
    document = case.create("Style value kinds")
    level = _level(case, document, length=1)["level_id"]
    solid = _style(case, document, level, "Flat", RED)
    gradient = _gradient(case, document, level, "linear_gradient", "Sky")
    fur = next(item for item in procedural(catalog(case, "vector")) if item["kind"] == "fur")
    furry = _create(case, document, level, fur, "mid")
    renamed = case.mutate(
        "palette.rename_style", document, level_id=level, style_id=gradient, name="Sky 2"
    )
    cloned = case.mutate(
        "palette.clone_style",
        document,
        level_id=level,
        style_id=gradient,
        name="Sky copy",
        page_index=0,
    )
    for record in (renamed, cloned):
        case.assertIsInstance(record["color"], dict)
        case.assertEqual(record["static_value"]["kind"], "linear_gradient")
        case.assertIn("main_color", record["static_value"])
        case.assertIn("point_color", record["static_value"])
    values = {
        row["style_id"]: row["value"]
        for row in _sample(case, document, level, [solid, gradient, furry], [0])
    }
    case.assertEqual(values[solid]["kind"], "solid")
    case.assertIn("color", values[solid])
    case.assertEqual(values[gradient]["kind"], "linear_gradient")
    case.assertIn("main_color", values[gradient])
    case.assertIn("point_color", values[gradient])
    case.assertEqual(values[furry]["kind"], "not_admitted")
    case.assertIn("native_tag", values[furry])


@acceptance_case
def reopened_package_reports_where_it_lives(case: NativeAcceptance) -> None:
    """scene.open of a package this workspace registered reports its `location`: the root it
    lies under and its path beneath that root (admission always records both)."""
    document = case.create("Located")
    _level(case, document, length=1)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "located"))
    case.mutate("scene.discard", document)
    opened = case.mutate("scene.open", None, path=saved["package_directory"])
    location = opened["location"]
    case.assertIsInstance(location, dict)
    case.assertTrue(location["root"] and location["path"], location)
