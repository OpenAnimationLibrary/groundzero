"""Nested sheet cases (scene-structure X1, w6-structure SA-1 to SA-5): definitions made,
timed, edited in place through sheet_path, cloned and deleted, and the refusals that keep
the sheet tree finite and every instance accounted for."""

from __future__ import annotations

import base64
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_failure_cases import _fault_worker
from mcp_file_publish_cases import staging_left
from mcp_png import decode_png

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

ONE = {"number": 1, "suffix": ""}
TWO = {"number": 2, "suffix": ""}
THREE = {"number": 3, "suffix": ""}
EMPTY = {"kind": "empty", "camera": "match_parent"}


def _scene(case: NativeAcceptance) -> tuple[str, str]:
    document = case.create("Nest")
    level = case.mutate("level.create", document, name="Ink", format="vector")["level_id"]
    for drawing in (ONE, TWO, THREE):
        case.mutate("drawing.create", document, level_id=level, drawing_id=drawing, format="vector")
    return document, level


def _definition(case: NativeAcceptance, document: str, name: str, **params: Any) -> dict[str, Any]:
    params.setdefault("column_position", 0)
    params.setdefault("start_row", 0)
    return case.mutate("subxsheet.create", document, name=name, source=EMPTY, **params)


def _path(created: dict[str, Any]) -> list[dict[str, str]]:
    return [
        {
            "column_id": created["instance_column_id"],
            "level_id": created["definition"]["level_id"],
        }
    ]


def _fill(
    case: NativeAcceptance, document: str, path: list[dict[str, str]], level: str, rows: int
) -> str:
    column = case.mutate("column.create", document, name="Inner", sheet_path=path)["column_id"]
    runs = [
        {"level_id": level, "drawing_id": (ONE, TWO, THREE)[row % 3], "length": 1}
        for row in range(rows)
    ]
    case.mutate(
        "cells.set",
        document,
        sheet_path=path,
        columns=[{"column_id": column, "start_frame": 0, "runs": runs}],
        overwrite=False,
    )
    return column


def _inspect(case: NativeAcceptance, document: str, level: str) -> dict[str, Any]:
    return case.success(
        "subxsheet.inspect",
        {"document_id": document, "expected_revision": case.revisions[document], "level_id": level},
    )


def _refused(case: NativeAcceptance, method: str, document: str, code: str, **params: Any) -> dict:
    before = case.revisions[document]
    error = case.handler_failure(method, case.write_params(document, params), code)
    case.assertEqual(case.revisions[document], before)
    return error


@acceptance_case(shared_worker=True)
def two_instances_time_one_definition_and_edits_reach_both(case: NativeAcceptance) -> None:
    document, level = _scene(case)
    created = _definition(case, document, "Walk")
    definition = created["definition"]["level_id"]
    path = _path(created)
    inner = _fill(case, document, path, level, 3)
    loop = case.mutate(
        "subxsheet.instance.set",
        document,
        level_id=definition,
        target={"kind": "new_column", "column_position": 1, "name": "Loop"},
        start_row=0,
        length=7,
        timing={"mode": "loop", "start_frame": 0},
    )
    case.assertEqual(loop["cells_changed"], 7)
    case.assertEqual(
        [(s["parent_start_row"], s["length"], s["child_start_frame"]) for s in loop["segments"]],
        [(0, 3, 0), (3, 3, 0), (6, 1, 0)],
    )
    once = case.mutate(
        "subxsheet.instance.set",
        document,
        level_id=definition,
        target={"kind": "existing_column", "column_id": created["instance_column_id"]},
        start_row=0,
        length=5,
        timing={"mode": "play_once", "start_frame": 0},
    )
    case.assertEqual(
        [(s["mode"], s["length"]) for s in once["segments"]], [("play", 3), ("hold", 2)]
    )
    inspected = _inspect(case, document, definition)
    case.assertEqual(inspected["definition"]["instance_columns"], 2)
    case.assertEqual(inspected["definition"]["frame_count"], 3)
    case.assertEqual(inspected["total_instance_runs"], 2)
    case.assertEqual(inspected["row_space"], "parent_sheet_local")
    # One edit inside the definition reaches both instances, and says so.
    edited = case.mutate(
        "cells.set",
        document,
        sheet_path=path,
        columns=[
            {
                "column_id": inner,
                "start_frame": 1,
                "runs": [{"level_id": level, "drawing_id": THREE, "length": 1}],
            }
        ],
        overwrite=True,
    )
    case.assertEqual(
        edited["scope"],
        {
            "sheet_path": path,
            "definition_level_id": definition,
            "instance_columns": 2,
            "shared": True,
        },
    )
    cells = case.success(
        "column.cells",
        {
            "document_id": document,
            "column_id": inner,
            "start_frame": 0,
            "length": 3,
            "sheet_path": path,
        },
    )["cells"]
    case.assertEqual([cell["drawing_id"]["number"] for cell in cells], [1, 3, 3])


@acceptance_case(shared_worker=True)
def handles_of_another_sheet_and_unknown_paths_are_refused(case: NativeAcceptance) -> None:
    document, level = _scene(case)
    created = _definition(case, document, "Inner")
    path = _path(created)
    inner = _fill(case, document, path, level, 2)
    top = case.mutate("column.create", document, name="Top")["column_id"]
    # A column of the child sheet is not a column of the top sheet, and back.
    _refused(case, "column.update", document, "invalid_handle", column_id=inner, name="X")
    _refused(
        case, "column.update", document, "invalid_handle", column_id=top, name="X", sheet_path=path
    )
    wrong = [{"column_id": top, "level_id": created["definition"]["level_id"]}]
    _refused(case, "column.create", document, "invalid_handle", name="X", sheet_path=wrong)
    # The scope never outlives a request: the next unscoped call sees the top sheet.
    case.mutate("column.update", document, column_id=top, name="Still top")


@acceptance_case(shared_worker=True)
def containment_cycles_and_in_use_deletes_are_refused(case: NativeAcceptance) -> None:
    document, level = _scene(case)
    outer = _definition(case, document, "Outer")
    path = _path(outer)
    _fill(case, document, path, level, 2)
    inner = _definition(case, document, "Inner", parent_sheet_path=path)
    outer_id = outer["definition"]["level_id"]
    inner_path = path + _path(inner)
    _fill(case, document, inner_path, level, 2)
    # Outer inside Inner would contain itself; Outer inside Outer too.
    for sheet in (inner_path, path):
        error = _refused(
            case,
            "subxsheet.instance.set",
            document,
            "cycle",
            level_id=outer_id,
            target={
                "kind": "new_column",
                "column_position": 0,
                "name": "Loop",
                "parent_sheet_path": sheet,
            },
            start_row=0,
            length=1,
            timing={"mode": "hold", "frame": 0},
        )
        case.assertEqual(error["details"]["reason"], "containment_cycle")
    error = _refused(case, "subxsheet.delete", document, "in_use", level_id=outer_id)
    case.assertEqual(
        [(row["column_id"], row["start_row"]) for row in error["details"]["instances"]],
        [(outer["instance_column_id"], 0)],
    )
    _refused(
        case,
        "subxsheet.create",
        document,
        "name_conflict",
        name="Inner",
        source=EMPTY,
        column_position=0,
        start_row=0,
    )
    _refused(case, "subxsheet.rename", document, "name_conflict", level_id=outer_id, name="Ink")
    renamed = case.mutate("subxsheet.rename", document, level_id=outer_id, name="Renamed")
    case.assertEqual(renamed["definition"]["name"], "Renamed")
    case.mutate("column.delete", document, column_id=outer["instance_column_id"])
    deleted = case.mutate("subxsheet.delete", document, level_id=outer_id)
    case.assertEqual(deleted["orphaned_definitions"], [inner["definition"]["level_id"]])
    case.handler_failure(
        "subxsheet.inspect",
        {
            "document_id": document,
            "expected_revision": case.revisions[document],
            "level_id": outer_id,
        },
        "invalid_handle",
    )


@acceptance_case(shared_worker=True)
def a_clone_is_independent_of_its_source(case: NativeAcceptance) -> None:
    document, level = _scene(case)
    created = _definition(case, document, "Source")
    path = _path(created)
    inner = _fill(case, document, path, level, 3)
    source = created["definition"]["level_id"]
    clone = case.mutate(
        "subxsheet.clone",
        document,
        level_id=source,
        name="Copy",
        nested_policy="share",
        retarget={"column_id": created["instance_column_id"]},
    )
    case.assertTrue(clone["independent"])
    case.assertEqual(clone["retargeted_rows"], 1)
    case.assertGreater(clone["grammar_rebound_curves"], 0)
    case.assertEqual(clone["shared_levels"], [level])
    copy = clone["definition"]["level_id"]
    copied = next(pair["to"] for pair in clone["column_map"] if pair["from"] == inner)
    copy_path = [{"column_id": created["instance_column_id"], "level_id": copy}]
    case.mutate(
        "cells.clear",
        document,
        sheet_path=copy_path,
        column_ids=[copied],
        start_frame=0,
        length=3,
    )
    case.assertEqual(_inspect(case, document, source)["definition"]["instance_columns"], 0)
    case.assertEqual(_inspect(case, document, copy)["definition"]["frame_count"], 0)
    case.assertEqual(_inspect(case, document, source)["definition"]["frame_count"], 3)


def _timing(case: NativeAcceptance, document: str, level: str) -> list[tuple]:
    runs = _inspect(case, document, level)["instances"]
    return [
        (len(run["parent_sheet_path"]), run["start_row"], run["end_row"], run["segments"])
        for run in runs
    ]


@acceptance_case(shared_worker=True)
def nested_sheets_survive_save_and_reopen(case: NativeAcceptance) -> None:
    document, level = _scene(case)
    outer = _definition(case, document, "Outer")
    path = _path(outer)
    _fill(case, document, path, level, 3)
    inner = _definition(case, document, "Inner", parent_sheet_path=path, column_position=1)
    inner_path = path + _path(inner)
    _fill(case, document, inner_path, level, 2)
    outer_id = outer["definition"]["level_id"]
    case.mutate(
        "subxsheet.instance.set",
        document,
        level_id=outer_id,
        target={"kind": "new_column", "column_position": 1, "name": "Again"},
        start_row=4,
        length=6,
        timing={"mode": "explicit", "frames": [2, 1, 0, None, 0, 0]},
    )
    before = {
        "outer": _timing(case, document, outer_id),
        "inner": _timing(case, document, inner["definition"]["level_id"]),
    }
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "nest"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    levels = {
        row["name"]: row["level_id"]
        for row in case.success("scene.summary", {"document_id": reopened})["levels"]
    }
    after = {
        "outer": _timing(case, reopened, levels["Outer"]),
        "inner": _timing(case, reopened, levels["Inner"]),
    }
    case.assertEqual(after, before)
    case.assertEqual(_inspect(case, reopened, levels["Outer"])["definition"]["instance_columns"], 2)


def _quadrants(case: NativeAcceptance, document: str) -> str:
    return case.mutate("level.import", document, path=str(case.fixture), name="Quadrants", dpi=120)[
        "level_id"
    ]


def _expose(case: NativeAcceptance, document: str, level: str, path: list[dict[str, str]]) -> None:
    column = case.mutate("column.create", document, name="Art", sheet_path=path)["column_id"]
    case.mutate(
        "column.expose",
        document,
        column_id=column,
        level_id=level,
        drawing_id=ONE,
        start_frame=0,
        length=1,
        sheet_path=path,
    )


@acceptance_case(shared_worker=True)
def a_sixteen_deep_nest_renders_as_its_flat_equivalent(case: NativeAcceptance) -> None:
    flat = case.create("Flat")
    _expose(case, flat, _quadrants(case, flat), [])
    nested = case.create("Nested")
    art = _quadrants(case, nested)
    path: list[dict[str, str]] = []
    for depth in range(16):
        created = _definition(case, nested, f"Depth{depth + 1}", parent_sheet_path=path)
        path = path + _path(created)
    _expose(case, nested, art, path)
    error = _refused(
        case,
        "subxsheet.create",
        nested,
        "resource_limit",
        name="Depth17",
        source=EMPTY,
        column_position=0,
        start_row=0,
        parent_sheet_path=path,
    )
    case.assertEqual(error["details"]["limit"], 16)
    image = case.preview(nested)
    case.assertEqual(image, case.preview(flat))
    case.assertTrue(any(pixel[3] for pixel in decode_png(image)[2]))


def _walk(case: NativeAcceptance) -> tuple[str, list[str], str, dict[str, Any]]:
    """A document whose only top column shows Walk: Ink, Quadrants and a nested Blink."""
    document, ink = _scene(case)
    art = _quadrants(case, document)
    walk = _definition(case, document, "Walk")
    path = _path(walk)
    _fill(case, document, path, ink, 3)
    _expose(case, document, art, path)
    blink = _definition(case, document, "Blink", parent_sheet_path=path, column_position=2)
    _fill(case, document, path + _path(blink), ink, 2)
    return document, [ink, art], walk["definition"]["level_id"], blink


def _path_of(case: NativeAcceptance, document: str, level: str) -> list[dict[str, str]]:
    run = _inspect(case, document, level)["instances"][0]
    return run["parent_sheet_path"] + [{"column_id": run["column_id"], "level_id": level}]


def _cells(case: NativeAcceptance, document: str, level: str) -> list[list]:
    """The drawing numbers of every column of a definition's sheet over its first six rows."""
    path = _path_of(case, document, level)
    found = []
    for column in _inspect(case, document, level)["sheet"]["columns"]:
        cells = case.success(
            "column.cells",
            {
                "document_id": document,
                "column_id": column["column_id"],
                "start_frame": 0,
                "length": 6,
                "sheet_path": path,
            },
        )["cells"]
        found.append([(cell.get("drawing_id") or {}).get("number") for cell in cells])
    return found


def _package_source(path: str, collision: str = "rename") -> dict[str, str]:
    return {"kind": "package", "path": path, "camera": "keep_source", "level_collision": collision}


@acceptance_case(shared_worker=True)
def export_reopen_elsewhere_remove_instance(case: NativeAcceptance) -> None:
    document, levels, walk, blink = _walk(case)
    revision = case.revisions[document]
    exported = case.mutate(
        "subxsheet.export_package",
        document,
        level_id=walk,
        directory=str(case.workspace / "walk-template"),
    )
    # The document is unchanged: exporting is a save of one sheet.
    case.assertEqual(exported["revision"], revision)
    case.assertEqual(exported["included_levels"], levels)
    case.assertEqual(exported["included_definitions"], [blink["definition"]["level_id"]])
    case.assertEqual(exported["frame_count"], 3)
    case.assertTrue(exported["registered"])
    # Opened as a scene, the package's root sheet is Walk's sheet.
    opened = case.mutate("scene.open", None, path=exported["package_directory"])["document_id"]
    names = sorted(
        row["name"] for row in case.success("scene.summary", {"document_id": opened})["levels"]
    )
    case.assertEqual(names, ["Blink", "Ink", "Quadrants"])
    # Nested elsewhere: Ink collides with the new document's own Ink and is renamed.
    other, _ink = _scene(case)
    nested = case.mutate(
        "subxsheet.create",
        other,
        name="Walk",
        column_position=0,
        start_row=0,
        source=_package_source(exported["package_directory"]),
    )
    mapped = {row["source_name"]: (row["name"], row["kind"]) for row in nested["level_map"]}
    case.assertEqual(
        mapped,
        {
            "Ink": ("Ink_2", "vector"),
            "Quadrants": ("Quadrants", "rgba8"),
            "Blink": ("Blink", "subxsheet"),
        },
    )
    case.assertEqual(nested["instance_rows"], {"start_row": 0, "end_row": 2})
    case.assertIn("scene_properties", nested["dropped_source_data"])
    copy = nested["definition"]["level_id"]
    case.assertEqual(nested["definition"]["nested_definitions"], [_mapped_id(nested, "Blink")])
    image = case.preview(document)
    case.assertTrue(any(pixel[3] for pixel in decode_png(image)[2]))
    case.assertEqual(case.preview(other), image)
    case.assertEqual(_cells(case, other, copy), _cells(case, document, walk))
    # A second instance, then one removed: the shared definition stays with the other.
    case.mutate(
        "subxsheet.instance.set",
        other,
        level_id=copy,
        target={"kind": "new_column", "column_position": 1, "name": "Again"},
        start_row=0,
        length=3,
        timing={"mode": "play_once", "start_frame": 0},
    )
    deleted = case.mutate("column.delete", other, column_id=nested["instance_column_id"])
    case.assertNotIn("error", deleted)
    case.assertEqual(_inspect(case, other, copy)["definition"]["instance_columns"], 1)
    saved = case.mutate("scene.save_copy", other, directory=str(case.workspace / "elsewhere"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    case.assertEqual(case.preview(reopened), case.preview(other))


def _mapped_id(created: dict[str, Any], source_name: str) -> str:
    return next(
        row["level_id"] for row in created["level_map"] if row["source_name"] == source_name
    )


@acceptance_case
def exports_and_package_sources_refuse_before_changing(case: NativeAcceptance) -> None:
    document, (level, _art), walk, _blink = _walk(case)
    target = case.workspace / "walk-refusals"
    exported = case.mutate(
        "subxsheet.export_package", document, level_id=walk, directory=str(target)
    )
    # Never replaces: the same directory again is taken.
    _refused(
        case,
        "subxsheet.export_package",
        document,
        "already_exists",
        level_id=walk,
        directory=str(target),
    )
    _refused(
        case,
        "subxsheet.export_package",
        document,
        "unsupported_level",
        level_id=level,
        directory=str(case.workspace / "not-a-sheet"),
    )
    case.assertFalse((case.workspace / "not-a-sheet").exists())
    source = exported["package_directory"]
    copies = sorted(case.workspace.glob("runtime_*/opened-*"))
    case.assertTrue(list(case.workspace.glob("runtime_*")), "no runtime folder to watch")
    _refused(
        case,
        "subxsheet.create",
        document,
        "name_conflict",
        name="Again",
        column_position=0,
        start_row=0,
        source=_package_source(source, "reject"),
    )
    _refused(
        case,
        "subxsheet.create",
        document,
        "invalid_params",
        name="Again",
        column_position=0,
        start_row=0,
        source={"kind": "empty", "camera": "match_parent", "path": source},
    )
    stray = case.workspace / "not-registered"
    stray.mkdir()
    (stray / "manifest.json").write_text("{}")
    _refused(
        case,
        "subxsheet.create",
        document,
        "unregistered_package",
        name="Again",
        column_position=0,
        start_row=0,
        source=_package_source(str(stray)),
    )
    # A package whose root nests two deep cannot go under a fifteen-deep parent.
    deep: list[dict[str, str]] = []
    for depth in range(15):
        created = _definition(case, document, f"Deep{depth + 1}", parent_sheet_path=deep)
        deep = deep + _path(created)
    error = _refused(
        case,
        "subxsheet.create",
        document,
        "resource_limit",
        name="TooDeep",
        column_position=0,
        start_row=0,
        parent_sheet_path=deep,
        source=_package_source(source),
    )
    case.assertEqual(error["details"]["limit"], 16)
    # Each refused nesting removed the private copy it opened.
    case.assertEqual(sorted(case.workspace.glob("runtime_*/opened-*")), copies)


EXPORT_FAULTS = ("package:staged", "export:definition", "package:manifest", "publish")


@acceptance_case(worker_only="needs --test-write-fault, which the adapter never passes")
def a_failed_export_leaves_no_partial_directory(case: NativeAcceptance) -> None:
    for point in EXPORT_FAULTS:
        with case.subTest(point=point):
            workspace = _fault_worker(
                case, "export-" + point.replace(":", "-"), "--test-write-fault", point
            )
            document, _levels, walk, _blink = _walk(case)
            revision = case.revisions[document]
            target = workspace / "walk-template"
            params = case.write_params(document, {"level_id": walk, "directory": str(target)})
            error = case.failure("subxsheet.export_package", params)
            code = error["details"].get("cause_code", error["code"])
            case.assertEqual(code, "package_write_failed", error)
            case.assertFalse(target.exists(), "a failed export published its target")
            case.assertEqual(staging_left(workspace), [])
            summary = case.success("scene.summary", {"document_id": document})
            case.assertEqual(summary["revision"], revision)


def _read(case: NativeAcceptance, method: str, document: str, **params: Any) -> dict[str, Any]:
    request = {"document_id": document, "expected_revision": case.revisions[document], **params}
    return case.success(method, request)


@acceptance_case(shared_worker=True)
def summary_counts_definitions_and_nesting_depth(case: NativeAcceptance) -> None:
    flat, _ink = _scene(case)
    summary = case.success("scene.summary", {"document_id": flat})
    case.assertEqual(
        (summary["definitions"], summary["nesting_depth"], summary["expanded_instances"]),
        (0, 0, 0),
    )
    document, _levels, walk, _blink = _walk(case)
    summary = case.success("scene.summary", {"document_id": document})
    case.assertEqual(
        (summary["definitions"], summary["nesting_depth"], summary["expanded_instances"]),
        (2, 2, 2),
    )
    row = next(row for row in summary["levels"] if row["level_id"] == walk)
    case.assertEqual((row["format"], row["frame_count"]), ("subxsheet", 3))


@acceptance_case(shared_worker=True)
def level_inspect_reports_a_subxsheet_and_its_frames(case: NativeAcceptance) -> None:
    document, (ink, _art), walk, _blink = _walk(case)

    def inspect(level: str) -> dict[str, Any]:
        return case.success("level.inspect", {"document_id": document, "level_id": level})

    case.assertEqual((inspect(walk)["format"], inspect(walk)["frame_count"]), ("subxsheet", 3))
    case.assertNotIn("frame_count", inspect(ink))


@acceptance_case(shared_worker=True)
def column_cells_report_the_child_frame_each_row_shows(case: NativeAcceptance) -> None:
    document, _levels, walk, _blink = _walk(case)
    placed = case.mutate(
        "subxsheet.instance.set",
        document,
        level_id=walk,
        target={"kind": "new_column", "column_position": 1, "name": "Timed"},
        start_row=0,
        length=4,
        timing={"mode": "explicit", "frames": [2, 1, 0, None]},
    )
    request = {"document_id": document, "column_id": placed["column_id"]}
    cells = case.success("column.cells", {**request, "start_frame": 0, "length": 4})["cells"]
    case.assertEqual([cell.get("subxsheet_frame") for cell in cells], [2, 1, 0, None])


@acceptance_case(shared_worker=True)
def deleting_the_last_instance_reports_the_orphaned_definitions(case: NativeAcceptance) -> None:
    document, _levels, walk, blink = _walk(case)
    second = case.mutate(
        "subxsheet.instance.set",
        document,
        level_id=walk,
        target={"kind": "new_column", "column_position": 1, "name": "Again"},
        start_row=0,
        length=3,
        timing={"mode": "play_once", "start_frame": 0},
    )
    first = _path_of(case, document, walk)[0]["column_id"]
    case.assertEqual(
        case.mutate("column.delete", document, column_id=first)["orphaned_definitions"], []
    )
    deleted = case.mutate("column.delete", document, column_id=second["column_id"])
    # Walk lost its last instance, and Blink, shown only inside Walk, with it.
    case.assertEqual(
        sorted(deleted["orphaned_definitions"]), sorted([walk, blink["definition"]["level_id"]])
    )
    # The render preflight walks the child sheets too: an orphan fails its FX check.
    report = _read(case, "render.preflight", document, kind="preview", frame=0, width=32, height=32)
    check = next(check for check in report["checks"] if check["id"] == "fx_graph")
    case.assertEqual((check["status"], check["code"]), ("fail", "unsupported_level"), check)
    case.assertEqual(check["details"]["reason"], "orphan_definition")


@acceptance_case(shared_worker=True)
def usage_and_validate_walk_the_child_sheets(case: NativeAcceptance) -> None:
    document, (ink, art), walk, blink = _walk(case)
    spare = case.mutate("level.create", document, name="Spare", format="vector")["level_id"]
    case.mutate("drawing.create", document, level_id=spare, drawing_id=ONE, format="vector")
    usage = _read(case, "cast.usage", document, limit=128)
    case.assertEqual((usage["scope"], usage["traversal_complete"]), ("all_sheets", True), usage)
    case.assertNotIn("nested_sheet_expansion", usage["excluded_checks"])
    walk_path = _path_of(case, document, walk)
    used = {(row["level_id"], len(row.get("sheet_path", []))) for row in usage["items"]}
    case.assertIn((walk, 0), used)
    case.assertIn((art, 1), used)
    case.assertIn((ink, 2), used)
    case.assertIn((blink["definition"]["level_id"], 1), used)
    rows = [row for row in usage["items"] if row["level_id"] == art]
    case.assertEqual(rows[0]["sheet_path"], walk_path)
    issues = _read(case, "scene.validate", document, limit=128)["items"]
    codes = {(row["code"], row.get("level_id")) for row in issues}
    case.assertNotIn("unsupportedLevel", {code for code, _level in codes})
    case.assertIn(("unusedLevel", spare), codes)
    case.assertNotIn(("unusedLevel", ink), codes)


@acceptance_case(shared_worker=True)
def an_animated_child_sheet_saves_and_renders(case: NativeAcceptance) -> None:
    """Keys in a child sheet pass the definitions check of render, save and reopen."""
    document, level = _scene(case)
    path = _path(_definition(case, document, "Animated"))
    _fill(case, document, path, level, 3)
    peg = case.mutate("object.create", document, kind="pegbar", name="Peg", sheet_path=path)
    case.mutate(
        "animation.set_keys",
        document,
        object_id=peg["object_id"],
        channel="x",
        unit="inch",
        keys=[
            {"frame": 0, "value": 0, "interpolation": "linear"},
            {"frame": 2, "value": 0.05, "interpolation": "linear"},
        ],
        sheet_path=path,
    )
    case.preview(document)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "animated"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    summary = case.success("scene.summary", {"document_id": reopened})
    case.assertEqual(summary["definitions"], 1)


# ------------------------------------------------------------------ X2


def _frame(case: NativeAcceptance, document: str, frame: int) -> bytes:
    """The PNG the worker renders for one frame, read through its artifact."""
    job = case.mutate("render.preview", document, frame=frame, width=48, height=48)
    status = case.wait_job(job["job_id"])
    case.assertEqual(status["status"], "completed", status)
    artifact = case.success("job.result", {"job_id": job["job_id"]})["artifacts"][0]
    return base64.b64decode(
        case.success("artifact.read", {"artifact_id": artifact["artifact_id"]})["image"]["data"]
    )


def _frames(case: NativeAcceptance, document: str, frames: tuple[int, ...]) -> list[bytes]:
    return [_frame(case, document, frame) for frame in frames]


def _keys_x(object_id: str, values: list[tuple[int, float]]) -> dict[str, Any]:
    return {
        "object_id": object_id,
        "channel": "x",
        "unit": "inch",
        "keys": [{"frame": f, "value": v, "interpolation": "linear"} for f, v in values],
    }


def _column_fx(case: NativeAcceptance, document: str, column: str) -> str:
    graph = case.success("fx.graph", {"document_id": document})
    return next(node["fx_id"] for node in graph["effects"] if node.get("column_id") == column)


def _art_column(case: NativeAcceptance, document: str, level: str, name: str, **scope: Any) -> dict:
    column = case.mutate("column.create", document, name=name, **scope)
    case.mutate(
        "column.expose",
        document,
        column_id=column["column_id"],
        level_id=level,
        drawing_id=ONE,
        start_frame=0,
        length=12,
        **scope,
    )
    return column


def _collapse_scene(case: NativeAcceptance) -> tuple[str, list[str]]:
    """Two art columns: one under an animated pegbar, one through a blur; the camera moves."""
    document = case.create("Collapse")
    level = _quadrants(case, document)
    first = _art_column(case, document, level, "Pegged")
    second = _art_column(case, document, level, "Blurred")
    peg = case.mutate("object.create", document, kind="pegbar", name="Peg")["object_id"]
    case.mutate(
        "object.parent",
        document,
        object_id=first["object_id"],
        parent_id=peg,
        placement_policy="preserve_local",
    )
    case.mutate("animation.set_keys", document, **_keys_x(peg, [(0, 0.0), (8, 0.06)]))
    case.mutate("animation.set_keys", document, **_keys_x(second["object_id"], [(0, 0.04)]))
    camera = case.success("camera.inspect", {"document_id": document})["object_id"]
    case.mutate("animation.set_keys", document, **_keys_x(camera, [(0, 0.0), (8, 0.03)]))
    source = _column_fx(case, document, second["column_id"])
    blur = case.mutate("fx.create", document, type="STD_blurFx", name="Blur")["fx_id"]
    case.mutate("fx.connect", document, fx_id=blur, port="Source", source_fx_id=source)
    case.mutate("fx.terminal.set", document, fx_id=source, enabled=False)
    case.mutate("fx.terminal.set", document, fx_id=blur, enabled=True)
    case.mutate("fx.parameter.set", document, fx_id=blur, parameter="value", value=3)
    return document, [first["column_id"], second["column_id"]]


def _collapse(case: NativeAcceptance, document: str, **params: Any) -> dict[str, Any]:
    params.setdefault("name", "Inner")
    params.setdefault("peg_policy", "bring_parent_pegbars")
    params.setdefault("expression_policy", "refuse_breaking")
    return case.mutate("subxsheet.collapse", document, **params)


@acceptance_case(shared_worker=True)
def collapse_dry_run_then_commit_renders_equal(case: NativeAcceptance) -> None:
    """P-5: both peg policies on an animated pegbar, a moving camera and a blur chain."""
    for policy, equal in (("bring_parent_pegbars", True), ("columns_only", False)):
        document, columns = _collapse_scene(case)
        frames = (0, 4, 8)
        before = _frames(case, document, frames)
        revision = case.revisions[document]
        plan = _collapse(case, document, column_ids=columns, peg_policy=policy, dry_run=True)
        case.assertEqual(case.revisions[document], revision)
        case.assertIsNone(plan["applied"])
        case.assertTrue(plan["plan"]["admissible"], plan["plan"]["blocking"])
        case.assertEqual(plan["plan"]["render_equivalence"]["expected"], equal)
        case.assertEqual(len(plan["plan"]["moves"]["fx_moved"]), 1)
        case.assertEqual(len(plan["plan"]["moves"]["pegbars_copied"]), int(equal))
        done = _collapse(
            case, document, column_ids=columns, peg_policy=policy, plan_digest=plan["plan_digest"]
        )["applied"]
        case.assertEqual([row["from"] for row in done["column_map"]], columns)
        case.assertEqual(len(done["fx_map"]), 3)
        case.assertEqual(done["definition"]["frame_count"], 12)
        after = _frames(case, document, frames)
        if equal:
            case.assertEqual(after, before)
        else:
            case.assertNotEqual(after, before)
        summary = case.success(
            "scene.summary",
            {"document_id": document},
        )
        case.assertEqual(summary["definitions"], 1)


def _expression_scene(case: NativeAcceptance) -> tuple[str, list[dict[str, Any]]]:
    """Three art columns; the third's rotation follows the second's, the second's the first's."""
    document = case.create("Expressions")
    level = _quadrants(case, document)
    columns = [_art_column(case, document, level, name) for name in ("A", "B", "C")]
    rotation = {"channel": "rotation", "unit": "degree"}
    case.mutate(
        "animation.set_keys",
        document,
        object_id=columns[0]["object_id"],
        **rotation,
        keys=[
            {"frame": 0, "value": 0, "interpolation": "linear"},
            {"frame": 10, "value": 90, "interpolation": "linear"},
        ],
    )
    for follower, leader in ((2, "col2"), (1, "col1")):
        case.mutate(
            "animation.set_keys",
            document,
            object_id=columns[follower]["object_id"],
            **rotation,
            keys=[
                {
                    "frame": 0,
                    "interpolation": "expression",
                    "expression": {"text": f"{leader}.rot", "unit": "degree"},
                },
                {"frame": 10, "value": 0, "interpolation": "linear"},
            ],
        )
    return document, columns


@acceptance_case(shared_worker=True)
def collapse_rewrites_inner_references_and_bakes_breaking_ones(case: NativeAcceptance) -> None:
    """References inside the selection follow it; one crossing it blocks or bakes."""
    document, columns = _expression_scene(case)
    ids = [columns[1]["column_id"], columns[2]["column_id"]]
    plan = _collapse(case, document, column_ids=ids, dry_run=True)["plan"]
    case.assertFalse(plan["admissible"])
    breaking = plan["expressions"]["breaking"]
    case.assertEqual([(row["token"], row["direction"]) for row in breaking], [("col1", "outbound")])
    case.assertEqual(plan["expressions"]["rewritten"], 1)
    error = _refused(
        case,
        "subxsheet.collapse",
        document,
        "has_dependents",
        column_ids=ids,
        name="Inner",
        peg_policy="columns_only",
        expression_policy="refuse_breaking",
    )
    case.assertEqual(error["details"]["reason"], "breaking_reference")
    bake = {"expression_policy": "bake_breaking", "bake_range": {"start_frame": 0, "end_frame": 10}}
    plan = _collapse(case, document, column_ids=ids, dry_run=True, **bake)
    case.assertTrue(plan["plan"]["admissible"], plan["plan"]["blocking"])
    case.assertEqual(plan["plan"]["losses"], ["baked_expressions"])
    _refused(
        case,
        "subxsheet.collapse",
        document,
        "losses_not_accepted",
        column_ids=ids,
        name="Inner",
        peg_policy="bring_parent_pegbars",
        plan_digest=plan["plan_digest"],
        **bake,
    )
    done = _collapse(
        case,
        document,
        column_ids=ids,
        plan_digest=plan["plan_digest"],
        accept_losses=["baked_expressions"],
        **bake,
    )["applied"]
    case.assertEqual(done["expressions_rewritten"], 1)
    case.assertEqual(len(done["curves_baked"]), 1)
    path = [{"column_id": done["instance_column_id"], "level_id": done["definition"]["level_id"]}]
    moved = {row["from"]: row["to"] for row in done["object_map"]}
    sample = case.success(
        "animation.sample",
        {
            "document_id": document,
            "object_id": moved[columns[2]["object_id"]],
            "channel": "rotation",
            "unit": "degree",
            "frames": [0, 5],
            "sheet_path": path,
        },
    )
    case.assertEqual([round(row["value"], 6) for row in sample["values"]], [0, 45])


@acceptance_case(shared_worker=True)
def policies_required_and_plan_changed(case: NativeAcceptance) -> None:
    """Missing policies are schema errors; a plan quoted after a change is plan_changed."""
    document, columns = _collapse_scene(case)
    ids = [columns[0]]
    missing = case.failure(
        "subxsheet.collapse", case.write_params(document, {"column_ids": ids, "name": "Inner"})
    )
    # The adapter's schema check answers first in SDK mode.
    case.assertIn(missing["code"], {"invalid_params", "INVALID_ARGUMENTS"}, missing)
    plan = _collapse(case, document, column_ids=ids, dry_run=True)
    case.mutate("column.update", document, column_id=columns[1], name="Renamed")
    error = _refused(
        case,
        "subxsheet.collapse",
        document,
        "plan_changed",
        column_ids=ids,
        name="Inner",
        peg_policy="bring_parent_pegbars",
        expression_policy="refuse_breaking",
        plan_digest=plan["plan_digest"],
    )
    case.assertNotEqual(error["details"]["plan_digest"], plan["plan_digest"])


def _explode_scene(case: NativeAcceptance) -> tuple[str, str, list[dict[str, str]]]:
    """A definition of two art columns, one under an animated pegbar, played from row 3."""
    document = case.create("Explode")
    level = _quadrants(case, document)
    created = _definition(case, document, "Shot", start_row=3)
    path = _path(created)
    scope = {"sheet_path": path}
    first = _art_column(case, document, level, "Inner", **scope)
    _art_column(case, document, level, "Other", **scope)
    peg = case.mutate("object.create", document, kind="pegbar", name="Peg", **scope)["object_id"]
    case.mutate(
        "object.parent",
        document,
        object_id=first["object_id"],
        parent_id=peg,
        placement_policy="preserve_local",
        **scope,
    )
    case.mutate("animation.set_keys", document, **_keys_x(peg, [(0, 0.0), (8, 0.06)]), **scope)
    case.mutate(
        "subxsheet.instance.set",
        document,
        level_id=created["definition"]["level_id"],
        target={"kind": "existing_column", "column_id": created["instance_column_id"]},
        start_row=3,
        length=12,
        timing={"mode": "play_once", "start_frame": 0},
        overwrite=True,
    )
    return document, created["instance_column_id"], path


def _explode(case: NativeAcceptance, document: str, column: str, **params: Any) -> dict:
    params.setdefault("peg_policy", "bring_pegbars")
    params.setdefault("placement_policy", "require_identity")
    params.setdefault("timing_policy", "shift")
    params.setdefault("expression_policy", "refuse_breaking")
    params.setdefault("annotation_policy", "refuse_if_present")
    return case.mutate("subxsheet.explode", document, column_id=column, **params)


@acceptance_case(shared_worker=True)
def explode_policies_handle_each_native_loss(case: NativeAcceptance) -> None:
    """P-6: timing, the instance's own placement and child notes block or are handled exactly."""
    document, column, path = _explode_scene(case)
    plan = _explode(case, document, column, timing_policy="require_identity", dry_run=True)["plan"]
    case.assertEqual(plan["timing"], {"kind": "shift", "shift_frames": 3})
    case.assertIn("timing_conflict", [row["reason"] for row in plan["blocking"]])
    note = {"row": 0, "column": {"kind": "position", "index": 0}}
    case.mutate(
        "note.create",
        document,
        anchor=note,
        color_index=0,
        content={"kind": "plain", "text": "inside"},
        sheet_path=path,
    )
    frames = (3, 7, 11)
    before = _frames(case, document, frames)
    plan = _explode(case, document, column, dry_run=True)
    case.assertIn("annotations_present", [row["reason"] for row in plan["plan"]["blocking"]])
    plan = _explode(case, document, column, annotation_policy="drop", dry_run=True)
    case.assertTrue(plan["plan"]["admissible"], plan["plan"]["blocking"])
    case.assertEqual(plan["plan"]["losses"], ["dropped_notes"])
    case.assertTrue(plan["plan"]["render_equivalence"]["expected"])
    case.assertEqual(plan["plan"]["definition_after"], "orphaned")
    done = _explode(
        case,
        document,
        column,
        annotation_policy="drop",
        plan_digest=plan["plan_digest"],
        accept_losses=["dropped_notes"],
    )["applied"]
    case.assertEqual(len(done["column_map"]), 2)
    case.assertEqual(done["curves_shifted"], 1)
    case.assertEqual(len(done["inserted_pegbars"]), 2)
    case.assertTrue(done["definition_orphaned"])
    # An orphaned definition is not saved (AM-X1-1); the caller deletes it.
    case.mutate("subxsheet.delete", document, level_id=path[0]["level_id"])
    case.assertEqual(_frames(case, document, frames), before)


@acceptance_case(shared_worker=True)
def explode_carries_the_instance_placement(case: NativeAcceptance) -> None:
    """An instance column with its own placement explodes render-equal under a new pegbar."""
    document, column, path = _explode_scene(case)
    summary = case.success("scene.summary", {"document_id": document})
    object_id = next(row["object_id"] for row in summary["columns"] if row["column_id"] == column)
    case.mutate("animation.set_keys", document, **_keys_x(object_id, [(0, 0.05)]))
    frames = (3, 7)
    before = _frames(case, document, frames)
    plan = _explode(case, document, column, dry_run=True)["plan"]
    case.assertEqual(plan["instance_transform"], "unsupported")
    plan = _explode(
        case, document, column, placement_policy="carry_instance_transform", dry_run=True
    )
    case.assertEqual(plan["plan"]["instance_transform"], "carried_by_new_pegbar")
    done = _explode(
        case,
        document,
        column,
        placement_policy="carry_instance_transform",
        plan_digest=plan["plan_digest"],
    )["applied"]
    case.assertEqual(len(done["inserted_pegbars"]), 3)
    case.mutate("subxsheet.delete", document, level_id=path[0]["level_id"])
    case.assertEqual(_frames(case, document, frames), before)


@acceptance_case(shared_worker=True)
def collapse_moves_notes_and_cell_marks_with_their_columns(case: NativeAcceptance) -> None:
    """A note and cell marks on a collapsed column go into the child sheet with it."""
    document, columns = _collapse_scene(case)
    case.mutate(
        "note.create",
        document,
        anchor={"row": 2, "column": {"kind": "position", "index": 1}},
        color_index=1,
        content={"kind": "plain", "text": "blur here"},
    )
    case.mutate("cell_mark.set", document, column_id=columns[1], marks=[{"row": 1, "mark_id": 3}])
    plan = _collapse(case, document, column_ids=columns[1:], dry_run=True)
    case.assertEqual(
        plan["plan"]["annotations"],
        {"notes_moved": 1, "cell_marks_moved": 1, "tags": "stay_in_parent"},
    )
    done = _collapse(case, document, column_ids=columns[1:], plan_digest=plan["plan_digest"])
    applied = done["applied"]
    case.assertEqual((applied["notes_moved"], applied["cell_marks_moved"]), (1, 1))
    path = [
        {"column_id": applied["instance_column_id"], "level_id": applied["definition"]["level_id"]}
    ]
    inner = case.success(
        "note.list",
        {
            "document_id": document,
            "expected_revision": case.revisions[document],
            "sheet_path": path,
        },
    )["notes"]
    case.assertEqual(
        [(note["plain_text"], note["anchor"]["row"]) for note in inner], [("blur here", 2)]
    )
    outer = case.success(
        "note.list", {"document_id": document, "expected_revision": case.revisions[document]}
    )["notes"]
    case.assertEqual(outer, [])


CURVE_SOURCE = b"10;0\n20.5;0.25\n-30;0.5\n45;1\n"


@acceptance_case(shared_worker=True)
def export_carries_the_curve_data_its_file_keys_name(case: NativeAcceptance) -> None:
    """W6E-13: a definition with file keys exports with assets/curves/<sha256>.csv."""
    document, level = _scene(case)
    path = _path(_definition(case, document, "Driven"))
    _fill(case, document, path, level, 4)
    source = case.inputs / "drive.csv"
    source.write_bytes(CURVE_SOURCE)
    curve = case.mutate(
        "curve_data.import",
        document,
        path=str(source),
        name="Drive",
        format={"separator": "semicolon", "header_rows": 0},
    )["curve_data"]
    unused = case.inputs / "unused.csv"
    unused.write_bytes(b"1;2\n3;4\n")
    case.mutate(
        "curve_data.import",
        document,
        path=str(unused),
        name="Unused",
        format={"separator": "semicolon", "header_rows": 0},
    )
    peg = case.mutate("object.create", document, kind="pegbar", name="Peg", sheet_path=path)
    reference = {"curve_data_id": curve["curve_data_id"], "field": 0, "unit": "degree"}
    case.mutate(
        "animation.set_keys",
        document,
        object_id=peg["object_id"],
        channel="rotation",
        unit="degree",
        keys=[
            {"frame": 0, "interpolation": "file", "file": reference},
            {"frame": 3, "value": 0, "interpolation": "linear"},
        ],
        sheet_path=path,
    )
    exported = case.mutate(
        "subxsheet.export_package",
        document,
        level_id=path[0]["level_id"],
        directory=str(case.workspace / "driven"),
    )
    curves = Path(exported["package_directory"]) / "assets" / "curves"
    case.assertEqual(
        sorted(entry.name for entry in curves.iterdir()), [curve["canonical_sha256"] + ".csv"]
    )
    reopened = case.mutate("scene.open", None, path=exported["package_directory"])
    peg_id = next(
        row["object_id"]
        for row in case.success("scene.summary", {"document_id": reopened["document_id"]})[
            "objects"
        ]
        if row.get("name") == "Peg"
    )
    sample = case.success(
        "animation.sample",
        {
            "document_id": reopened["document_id"],
            "object_id": peg_id,
            "channel": "rotation",
            "unit": "degree",
            "frames": [0, 1, 2],
        },
    )
    case.assertEqual([round(row["value"], 6) for row in sample["values"]], [10, 20.5, -30])


@acceptance_case(shared_worker=True)
def column_kinds_name_the_subxsheet_tools(case: NativeAcceptance) -> None:
    """The sub_xsheet column kind names the tools that make and remove its columns."""
    document, _level = _scene(case)
    created = _definition(case, document, "Listed")
    kinds = {row["kind"]: row for row in case.success("column.kinds", {})["kinds"]}
    row = kinds["sub_xsheet"]
    case.assertEqual(
        (row["create_tool"], row["create_toolset"], row["delete_tool"]),
        ("subxsheet.create", "subxsheets", "column.delete"),
    )
    case.assertTrue(row["creatable"])
    case.assertTrue(row["available"])
    case.assertIsNone(row["reason"])
    deleted = case.mutate("column.delete", document, column_id=created["instance_column_id"])
    case.assertEqual(deleted["orphaned_definitions"], [created["definition"]["level_id"]])


def _keys(object_id: str, channel: str, unit: str, keys: list[dict[str, Any]], path: list) -> dict:
    return {
        "object_id": object_id,
        "channel": channel,
        "unit": unit,
        "keys": keys,
        "sheet_path": path,
    }


@acceptance_case(shared_worker=True)
def keys_of_every_kind_inside_a_definition_save_reopen_and_render(case: NativeAcceptance) -> None:
    """W6J-2: speed, ease, linear, constant, expression, similar-shape and file keys in a child
    sheet pass the definitions check of render and save, and reopen rendering the same."""
    document = case.create("Kinds")
    level = _quadrants(case, document)
    created = _definition(case, document, "Keyed")
    path = _path(created)
    a, b, c = (_art_column(case, document, level, name, sheet_path=path) for name in "ABC")
    x = [
        {
            "frame": 0,
            "value": 0.01 / 3,
            "interpolation": "speed_in_out",
            "outgoing": {"frame_delta": 2, "value_delta": 0.001},
        },
        {
            "frame": 4,
            "value": 0.05,
            "interpolation": "ease_in_out",
            "incoming": {"kind": "speed", "frame_delta": -1, "value_delta": -0.002},
            "outgoing": {"frames": 1},
        },
        {
            "frame": 8,
            "value": 0.02,
            "interpolation": "linear",
            "incoming": {"kind": "ease", "frames": 1},
        },
        {"frame": 10, "value": 0.07, "interpolation": "constant"},
    ]
    case.mutate("animation.set_keys", document, **_keys(a["object_id"], "x", "inch", x, path))
    rotation = [
        {"frame": 0, "value": 0, "interpolation": "linear"},
        {"frame": 11, "value": 100 / 3, "interpolation": "linear"},
    ]
    case.mutate(
        "animation.set_keys",
        document,
        **_keys(a["object_id"], "rotation", "degree", rotation, path),
    )
    expression = [
        {
            "frame": 0,
            "interpolation": "expression",
            "expression": {"text": "col1.rot*0.5", "unit": "degree"},
        },
        {"frame": 11, "value": 0, "interpolation": "linear"},
    ]
    case.mutate(
        "animation.set_keys",
        document,
        **_keys(b["object_id"], "rotation", "degree", expression, path),
    )
    similar = [
        {
            "frame": 0,
            "value": 5,
            "interpolation": "similar_shape",
            "expression": {"text": "col1.rot"},
            "offset_frames": 0,
        },
        {"frame": 11, "value": 7, "interpolation": "linear"},
    ]
    case.mutate(
        "animation.set_keys", document, **_keys(c["object_id"], "rotation", "degree", similar, path)
    )
    source = case.inputs / "kinds.csv"
    source.write_bytes(b"0;0.01\n10;0.02\n20.25;0.03\n")
    curve = case.mutate(
        "curve_data.import",
        document,
        path=str(source),
        name="Kinds",
        format={"separator": "semicolon", "header_rows": 0},
    )["curve_data"]
    peg = case.mutate("object.create", document, kind="pegbar", name="Peg", sheet_path=path)
    reference = {"curve_data_id": curve["curve_data_id"], "field": 1, "unit": "inch"}
    file_keys = [
        {"frame": 0, "interpolation": "file", "file": reference},
        {"frame": 2, "value": 0, "interpolation": "linear"},
    ]
    case.mutate(
        "animation.set_keys", document, **_keys(peg["object_id"], "y", "inch", file_keys, path)
    )
    frames = (0, 2, 5, 9)
    before = _frames(case, document, frames)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "kinds"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    case.assertEqual(_frames(case, reopened, frames), before)
    again = case.mutate("scene.save_copy", reopened, directory=str(case.workspace / "kinds-again"))
    case.assertTrue(again["package_directory"])


@acceptance_case(shared_worker=True)
def renders_refuse_an_orphan_definition_as_save_does(case: NativeAcceptance) -> None:
    """W6J-3: a render of a scene with an orphan definition is refused as its save is."""
    document, level = _scene(case)
    created = _definition(case, document, "Shown")
    _fill(case, document, _path(created), level, 2)
    case.mutate(
        "subxsheet.clone",
        document,
        level_id=created["definition"]["level_id"],
        name="Orphan",
        nested_policy="share",
    )
    save = _refused(
        case, "scene.save_copy", document, "unsupported_level", directory=str(case.workspace / "o")
    )
    error = _refused(
        case, "render.preview", document, "unsupported_level", frame=0, width=16, height=16
    )
    case.assertEqual(error["details"]["reason"], save["details"]["reason"])


@acceptance_case(shared_worker=True)
def explode_can_delete_the_definition_with_its_last_instance(case: NativeAcceptance) -> None:
    """delete_definition removes the definition the explode orphans, so the scene saves."""
    document, column, _ = _explode_scene(case)
    frames = (3, 7)
    before = _frames(case, document, frames)
    plan = _explode(case, document, column, delete_definition=True, dry_run=True)
    case.assertEqual(plan["plan"]["definition_after"], "deleted")
    done = _explode(
        case, document, column, delete_definition=True, plan_digest=plan["plan_digest"]
    )["applied"]
    case.assertTrue(done["definition_deleted"])
    case.assertFalse(done["definition_orphaned"])
    summary = case.success("scene.summary", {"document_id": document})
    case.assertEqual(summary["definitions"], 0)
    case.assertEqual(_frames(case, document, frames), before)
    case.mutate("scene.save_copy", document, directory=str(case.workspace / "exploded"))


@acceptance_case(shared_worker=True)
def collapse_blocks_an_effect_a_stage_expression_names(case: NativeAcceptance) -> None:
    """W8-27: subxsheet.collapse blocks a plan whose moving effect a stage expression names
    (fx.<id>), because the effect would leave the parent sheet and the reference would stop
    resolving; the blocker names the effect and the key, the write is refused before any change,
    and the same collapse is admitted once no expression names the effect."""
    document = case.create("Collapse")
    level = _quadrants(case, document)
    column = _art_column(case, document, level, "Blurred")
    source = _column_fx(case, document, column["column_id"])
    blur = case.mutate("fx.create", document, type="STD_blurFx")
    case.mutate("fx.connect", document, fx_id=blur["fx_id"], port="Source", source_fx_id=source)
    case.mutate("fx.terminal.set", document, fx_id=source, enabled=False)
    case.mutate("fx.terminal.set", document, fx_id=blur["fx_id"], enabled=True)
    follower = case.mutate("object.create", document, kind="pegbar", name="Follower")["object_id"]
    channel = {"channel": "rotation", "unit": "degree"}
    named = [
        {
            "frame": 0,
            "interpolation": "expression",
            "expression": {"text": f"fx.{blur['name']}.value * 0 + 3", "unit": "degree"},
        },
        {"frame": 11, "value": 0, "interpolation": "linear"},
    ]
    case.mutate("animation.set_keys", document, object_id=follower, **channel, keys=named)
    columns = [column["column_id"]]
    plan = _collapse(case, document, column_ids=columns, dry_run=True)
    case.assertFalse(plan["plan"]["admissible"])
    rows = [row for row in plan["plan"]["blocking"] if row["reason"] == "expression_references"]
    case.assertEqual(len(rows), 1, plan["plan"]["blocking"])
    case.assertEqual(rows[0]["fx_id"], blur["fx_id"])
    case.assertEqual(rows[0]["dependents"][0]["object_id"], follower)
    error = _refused(
        case,
        "subxsheet.collapse",
        document,
        "has_dependents",
        column_ids=columns,
        name="Inner",
        peg_policy="bring_parent_pegbars",
        expression_policy="refuse_breaking",
        plan_digest=plan["plan_digest"],
    )
    case.assertEqual(error["details"]["reason"], "expression_references")
    plain = [{"frame": 0, "value": 5, "interpolation": "linear"}]
    case.mutate("animation.set_keys", document, object_id=follower, **channel, keys=plain)
    plan = _collapse(case, document, column_ids=columns, dry_run=True)
    case.assertTrue(plan["plan"]["admissible"], plan["plan"]["blocking"])
