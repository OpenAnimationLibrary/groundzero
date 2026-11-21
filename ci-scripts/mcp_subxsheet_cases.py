"""Nested sheet cases (scene-structure X1, w6-structure SA-1 to SA-5): definitions made,
timed, edited in place through sheet_path, cloned and deleted, and the refusals that keep
the sheet tree finite and every instance accounted for."""

from __future__ import annotations

from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case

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


def _definition(
    case: NativeAcceptance, document: str, name: str, **params: Any
) -> dict[str, Any]:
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
    _refused(case, "subxsheet.create", document, "name_conflict", name="Inner", source=EMPTY,
             column_position=0, start_row=0)
    _refused(case, "subxsheet.rename", document, "name_conflict", level_id=outer_id, name="Ink")
    renamed = case.mutate("subxsheet.rename", document, level_id=outer_id, name="Renamed")
    case.assertEqual(renamed["definition"]["name"], "Renamed")
    case.mutate("column.delete", document, column_id=outer["instance_column_id"])
    deleted = case.mutate("subxsheet.delete", document, level_id=outer_id)
    case.assertEqual(deleted["orphaned_definitions"], [inner["definition"]["level_id"]])
    case.handler_failure(
        "subxsheet.inspect",
        {"document_id": document, "expected_revision": case.revisions[document],
         "level_id": outer_id},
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
