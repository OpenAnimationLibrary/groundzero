"""Nested sheet cases (scene-structure X1, w6-structure SA-1 to SA-5): definitions made,
timed, edited in place through sheet_path, cloned and deleted, and the refusals that keep
the sheet tree finite and every instance accounted for."""

from __future__ import annotations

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
