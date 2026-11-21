"""Render-time remap of a level column (w6-structure Part B, slice T1).

`column.remap.set` replaces a level column's remap with a hold, loop or reverse preset, explicit
keys or clear; raw cells never change and the render shows the remapped cells. `column.cells`
reads raw cells by default and the rendered ones with `evaluation: "remapped"`; `cells.retime`
refuses a remapped column unless `remap_policy` is `keep_curve`.
"""

from __future__ import annotations

from pathlib import Path
from typing import TYPE_CHECKING, Any

import mcp_rig_cases as rig
from mcp_animation_cases import _pixels_match, _render
from mcp_case import acceptance_case
from mcp_native_oracle import OracleError, compare_files, find_tcomposer, render_with_tcomposer
from mcp_scene_access_cases import _project
from mcp_vector_base_cases import _add, _edit, _fill, _square, _style

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

ROWS = 12
# Raw cells: drawings 1 to 4 on rows 0 to 3, then drawing 1 held to row 11.
RAW = [1, 2, 3, 4] + [1] * 8
LOOP = [1, 2, 3, 4] * 3
REVERSE = [4, 3, 2, 1] + [1] * 8
HOLD = [3] * ROWS
PRESETS = (
    ({"kind": "preset", "preset": "loop", "start_row": 0, "length": 4}, LOOP),
    ({"kind": "preset", "preset": "reverse", "start_row": 0, "length": 4}, REVERSE),
    ({"kind": "preset", "preset": "hold", "row": 0, "length": ROWS, "source_row": 2}, HOLD),
)


def _drawing(number: int) -> dict[str, Any]:
    return {"number": number, "suffix": ""}


def _expose(case: NativeAcceptance, document: str, column: str, level: str, rows: list) -> None:
    runs = [{"level_id": level, "drawing_id": _drawing(n), "length": 1} for n in rows]
    case.mutate(
        "cells.set",
        document,
        columns=[{"column_id": column, "start_frame": 0, "runs": runs}],
        overwrite=True,
    )


def _scene(case: NativeAcceptance, rows: list) -> tuple[str, str, str]:
    """A scene whose one column shows `rows` of a level of four squares at four places."""
    document = case.create("Remap")
    level = case.mutate("level.create", document, name="Steps", format="vector")["level_id"]
    style = _style(case, document, level, {"r": 23, "g": 41, "b": 73, "a": 255})
    for number, x in zip((1, 2, 3, 4), (-5, -2, 1, 4), strict=True):
        target = {"level_id": level, "drawing_id": _drawing(number)}
        case.mutate("drawing.create", document, **target, format="vector")
        case.mutate("vector.edit", document, **_edit(target, [_add(_square(1.2, 0.25, (x, 0)))]))
        _fill(case, document, target, (x, 0), style)
    column = case.mutate("column.create", document, name="Steps")["column_id"]
    _expose(case, document, column, level, rows)
    return document, level, column


def _cells(case: NativeAcceptance, document: str, column: str, evaluation: str) -> list:
    params = {
        "document_id": document,
        "column_id": column,
        "start_frame": 0,
        "length": ROWS,
        "evaluation": evaluation,
    }
    result = case.success("column.cells", params)
    case.assertEqual(result["evaluation"], evaluation)
    return [None if cell["empty"] else cell["drawing_id"]["number"] for cell in result["cells"]]


def _remap(case: NativeAcceptance, document: str, column: str, remap: dict) -> dict[str, Any]:
    return case.mutate("column.remap.set", document, column_id=column, remap=remap)


def _batch_frames(case: NativeAcceptance, document: str, name: str, frames: range) -> list[Path]:
    """Save the document and render `frames` of the package with the batch renderer."""
    tcomposer = find_tcomposer(case.native_executable.parent)
    if tcomposer is None:
        case.skipTest("no tcomposer next to the application: build its target to compare")
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / name))
    scene = _project(Path(saved["package_directory"]), case.inputs / name, name, "drawings")
    output = case.directory / f"{name}-batch"
    output.mkdir()
    try:
        return render_with_tcomposer(
            tcomposer, scene, output, frames, stuff=case.directory / f"{name}-stuff"
        )
    except OracleError as error:
        case.fail(str(error))


@acceptance_case(shared_worker=True)
def hold_loop_reverse_raw_unchanged_render_follows(case: NativeAcceptance) -> None:
    """Hold, loop and reverse through the remap: raw cells stay, the remapped read and the
    render follow and equal a column that holds those cells raw; the state survives a
    reopen; previous restores the column (SCN-08 #1; probe P-TR-2)."""
    document, _level, column = _scene(case, RAW)
    reference, reference_level, reference_column = _scene(case, RAW)
    for remap, shown in PRESETS:
        result = _remap(case, document, column, remap)
        case.assertEqual(
            (result["raw_cells_changed"], result["remap_active"], result["rows_showing_empty"]),
            (0, True, []),
        )
        case.assertEqual(_cells(case, document, column, "raw"), RAW)
        case.assertEqual(_cells(case, document, column, "remapped"), shown)
        _expose(case, reference, reference_column, reference_level, shown)
        for frame in (0, 2, 5, 9):
            _pixels_match(case, _render(case, document, frame), _render(case, reference, frame))
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "remap"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    columns = case.success("scene.summary", {"document_id": reopened})["columns"]
    reopened_column = columns[0]["column_id"]
    case.assertEqual(_cells(case, reopened, reopened_column, "remapped"), HOLD)
    case.assertEqual(_cells(case, reopened, reopened_column, "raw"), RAW)
    batch = _batch_frames(case, document, "remap-batch", range(4, 8))
    expected = _batch_frames(case, reference, "reference-batch", range(4, 8))
    for image, raw in zip(batch, expected, strict=True):
        difference = compare_files(raw, image)
        case.assertTrue(difference.equal, difference.problems)
    restored = _remap(case, document, column, result["previous"])
    case.assertEqual(restored["remap"], result["previous"])
    case.assertEqual(_cells(case, document, column, "remapped"), REVERSE)
    cleared = _remap(case, document, column, {"kind": "clear"})
    case.assertEqual((cleared["remap"], cleared["remap_active"]), ({"kind": "clear"}, False))
    case.assertEqual(_cells(case, document, column, "remapped"), RAW)


@acceptance_case(shared_worker=True)
def remap_refusals_change_nothing(case: NativeAcceptance) -> None:
    """Refusals before any change: an empty held row, a run outside the cells, keys out of
    order, a locked column and a column that is not a level column; an identical state keeps
    the revision; the descriptor names column.remap.set and samples effective_source_row."""
    document, _level, column = _scene(case, RAW)
    failures = (
        (
            {"kind": "preset", "preset": "hold", "row": 0, "length": 2, "source_row": 20},
            "empty_source",
        ),
        ({"kind": "preset", "preset": "loop", "start_row": 8, "length": 8}, "outside_cells"),
        (
            {
                "kind": "keys",
                "keys": [
                    {"row": 3, "source_row": 0, "interpolation": "linear"},
                    {"row": 1, "source_row": 2, "interpolation": "linear"},
                ],
            },
            "keys_not_increasing",
        ),
    )
    for remap, reason in failures:
        error = case.handler_failure(
            "column.remap.set",
            case.write_params(document, {"column_id": column, "remap": remap}),
            "invalid_params",
        )
        case.assertEqual(error["details"]["reason"], reason)
    keys = {
        "kind": "keys",
        "cycle": False,
        "keys": [
            {"row": 0, "source_row": 3, "interpolation": "constant"},
            {"row": 6, "source_row": 0, "interpolation": "linear"},
        ],
    }
    stored = _remap(case, document, column, keys)
    case.assertEqual(stored["remap"], keys)
    revision = case.revisions[document]
    case.assertEqual(_remap(case, document, column, keys)["revision"], revision)
    target = {"document_id": document, "column_id": column}
    channels = case.success("animation.channels", target)["channels"]
    case.assertEqual(
        (channels[0]["edit_via"], channels[0]["value_meaning"], channels[0]["writable"]),
        ("column.remap.set", "source_row_one_based", False),
    )
    sampled = case.success(
        "animation.sample",
        {**target, "channel": "time_remap", "unit": "frame_number", "frames": [0, 3, 6, 9]},
    )["values"]
    case.assertEqual([row["effective_source_row"] for row in sampled], [3, 3, 0, 9])
    case.mutate("column.update", document, column_id=column, locked=True)
    case.handler_failure(
        "column.remap.set",
        case.write_params(document, {"column_id": column, "remap": {"kind": "clear"}}),
        "locked",
    )
    case.mutate("column.update", document, column_id=column, locked=False)
    sound = case.mutate("audio.column.create", document, name="Voice", volume_permille=1000)[
        "column"
    ]["column_id"]
    error = case.handler_failure(
        "column.remap.set",
        case.write_params(document, {"column_id": sound, "remap": {"kind": "clear"}}),
        "unsupported_target",
    )
    case.assertEqual(error["details"]["reason"], "not_a_level_column")


@acceptance_case(shared_worker=True)
def retime_under_a_remap_needs_keep_curve(case: NativeAcceptance) -> None:
    """cells.retime on a remapped column is refused by name (time_remap_active) unless
    remap_policy is keep_curve, which retimes the raw cells under the same curve and lists
    the rendered rows that changed (D-TR-5)."""
    document, _level, column = _scene(case, RAW)
    _remap(case, document, column, PRESETS[1][0])
    retime = {
        "column_ids": [column],
        "start_frame": 4,
        "length": 2,
        "operation": {"kind": "step", "factor": 2},
    }
    error = case.handler_failure(
        "cells.retime", case.write_params(document, retime), "unsupported_target"
    )
    case.assertEqual(
        (error["details"]["reason"], error["details"]["column_ids"]),
        ("time_remap_active", [column]),
    )
    kept = case.mutate("cells.retime", document, **retime, remap_policy="keep_curve")
    case.assertEqual(_cells(case, document, column, "remapped")[:4], [4, 3, 2, 1])
    [entry] = kept["remapped_rows_changed"]
    case.assertEqual(entry["column_id"], column)
    case.assertFalse(entry["rows_changed_truncated"])


@acceptance_case(shared_worker=True)
def hooks_follow_the_remap(case: NativeAcceptance) -> None:
    """A child parented to a hook of a remapped column follows the hook of the drawing the
    render shows, not of the raw cell: rig.evaluate and the render agree (probe P-TR-2,
    hooks half)."""
    document = rig._scene(case, "Remap hooks")
    body = rig._level(case, document, "Body", 4)
    marker = rig._level(case, document, "Marker", 1)
    rig._square(case, document, marker, (0, 0))
    body_column = rig._column(case, document, "Body", body, [1, 2, 3, 4])
    child = rig._column(case, document, "Child", marker, [1, 1, 1, 1])
    places: dict[int, rig.Point] = {
        1: (-0.5, 0.0),
        2: (-0.25, 0.25),
        3: (0.25, -0.25),
        4: (0.5, 0.0),
    }
    rig._hook(case, document, body, 1, dict(places))
    rig._parent(
        case,
        document,
        child["object_id"],
        body_column["object_id"],
        parent_handle={"kind": "hook", "hook_number": 1},
    )
    reverse = {"kind": "preset", "preset": "reverse", "start_row": 0, "length": 4}
    rig._marker_at(case, document, 0, places[1])
    _remap(case, document, body_column["column_id"], reverse)
    samples = rig._evaluate(case, document, child["object_id"], [0, 1, 2, 3])
    for sample, drawing in zip(samples, (4, 3, 2, 1), strict=True):
        rig._assert_near(case, rig._xy(sample["parent_attachment_local"]), places[drawing], 1e-5)
    for frame, drawing in ((0, 4), (3, 1)):
        rig._marker_at(case, document, frame, places[drawing])
