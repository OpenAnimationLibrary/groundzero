"""Cell edit cases: explicit runs, clear versus delete-time, insert, copy and move, and
replacement, each all or nothing over up to 64 columns and read back after a reopen."""

from __future__ import annotations

from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_sheet_record_cases import save_and_reopen

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

ONE = {"number": 1, "suffix": ""}
ONE_A = {"number": 1, "suffix": "a"}
TWO = {"number": 2, "suffix": ""}


def _fixture(case: NativeAcceptance, columns: int = 2) -> tuple[str, str, list[str]]:
    document = case.create("Cells")
    level = case.mutate("level.create", document, name="Ink", format="vector")["level_id"]
    for drawing in (ONE, ONE_A, TWO):
        case.mutate("drawing.create", document, level_id=level, drawing_id=drawing, format="vector")
    ids = [
        case.mutate("column.create", document, name=f"C{index}")["column_id"]
        for index in range(columns)
    ]
    return document, level, ids


def _run(level: str, drawing: dict[str, Any], length: int) -> dict[str, Any]:
    return {"level_id": level, "drawing_id": drawing, "length": length}


def _blank(length: int) -> dict[str, Any]:
    return {"empty": True, "length": length}


def _rows(case: NativeAcceptance, document: str, column: str, length: int) -> list:
    cells = case.success(
        "column.cells",
        {"document_id": document, "column_id": column, "start_frame": 0, "length": length},
    )["cells"]
    return [
        None if cell["empty"] else (cell["drawing_id"]["number"], cell["drawing_id"]["suffix"])
        for cell in cells
    ]


def _twos(level: str) -> list[dict[str, Any]]:
    return [
        _run(level, ONE, 2),
        _run(level, ONE_A, 2),
        _blank(2),
        _run(level, TWO, 2),
    ]


def _counting(case: NativeAcceptance, document: str, level: str, column: str) -> None:
    runs = [_run(level, (ONE, ONE_A, TWO)[row % 3], 1) for row in range(10)]
    case.mutate(
        "cells.set",
        document,
        columns=[{"column_id": column, "start_frame": 0, "runs": runs}],
        overwrite=False,
    )


def _numbers(rows: list) -> list:
    return [None if row is None else row[0] * 10 + len(row[1]) for row in rows]


@acceptance_case(shared_worker=True)
def cells_set_writes_runs_on_twos_and_reopens(case: NativeAcceptance) -> None:
    """Drawings 1, 1a and 2 on twos with a blank, in two columns at once, read back row for
    row after a save and a reopen through both loaders (SCN-07 #1)."""
    document, level, (first, second) = _fixture(case)
    result = case.mutate(
        "cells.set",
        document,
        columns=[
            {"column_id": first, "start_frame": 0, "runs": _twos(level)},
            {"column_id": second, "start_frame": 4, "runs": _twos(level)},
        ],
        overwrite=False,
    )
    case.assertEqual(result["cells_changed"], 12)
    case.assertEqual(
        [row["cell_range_after"] for row in result["columns"]],
        [{"first_frame": 0, "last_frame": 7}, {"first_frame": 4, "last_frame": 11}],
    )
    case.assertFalse(result["curves_moved"])
    expected = [(1, ""), (1, ""), (1, "a"), (1, "a"), None, None, (2, ""), (2, "")]
    case.assertEqual(_rows(case, document, first, 8), expected)
    case.assertEqual(_rows(case, document, second, 12), [None] * 4 + expected)
    _saved, reopened = save_and_reopen(case, document, "twos")
    columns = case.success("scene.summary", {"document_id": reopened})["columns"]
    case.assertEqual(_rows(case, reopened, columns[0]["column_id"], 8), expected)


@acceptance_case(shared_worker=True)
def clear_keeps_frame_numbers_and_remove_shifts_them(case: NativeAcceptance) -> None:
    """Clearing a middle range keeps later frame numbers; removing the same range moves the
    later cells up; inserting moves them down; other columns never move (SCN-07 #2)."""
    document, level, (cleared, removed, other) = _fixture(case, 3)
    for column in (cleared, removed, other):
        _counting(case, document, level, column)
    before = _numbers(_rows(case, document, other, 12))
    case.mutate("cells.clear", document, column_ids=[cleared], start_frame=3, length=2)
    case.assertEqual(
        _numbers(_rows(case, document, cleared, 12)), before[:3] + [None, None] + before[5:]
    )
    result = case.mutate("cells.remove", document, column_ids=[removed], start_frame=3, length=2)
    case.assertEqual(result["columns"][0]["rows_delta"], -2)
    case.assertEqual(
        _numbers(_rows(case, document, removed, 12)), before[:3] + before[5:] + [None] * 2
    )
    case.assertEqual(_numbers(_rows(case, document, other, 12)), before)
    inserted = case.mutate("cells.insert", document, column_ids=[removed], start_frame=3, length=2)
    case.assertEqual(inserted["columns"][0]["rows_delta"], 2)
    case.assertEqual(
        _numbers(_rows(case, document, removed, 12)), before[:3] + [None, None] + before[5:]
    )
    save_and_reopen(case, document, "clear-remove")


def _refused(case: NativeAcceptance, method: str, document: str, code: str, **params: Any) -> dict:
    revision = case.revisions[document]
    error = case.handler_failure(method, case.write_params(document, params), code)
    case.assertEqual(case.success("scene.summary", {"document_id": document})["revision"], revision)
    return error


@acceptance_case(shared_worker=True)
def mixed_cell_batches_change_nothing(case: NativeAcceptance) -> None:
    """A batch with one locked, one sound or one occupied column is refused whole and changes
    no column; exact no-ops keep the revision (SCN-07 #3, F4)."""
    document, level, (free, locked) = _fixture(case)
    _counting(case, document, level, free)
    case.mutate("column.update", document, column_id=locked, locked=True)
    batch = [
        {"column_id": free, "start_frame": 20, "runs": [_run(level, TWO, 3)]},
        {"column_id": locked, "start_frame": 20, "runs": [_run(level, TWO, 3)]},
    ]
    error = _refused(case, "cells.set", document, "locked", columns=batch, overwrite=False)
    case.assertEqual(error["details"]["column_ids"], [locked])
    created = case.mutate("audio.column.create", document, name="Voice", volume_permille=1000)
    sound = created["column"]["column_id"]
    error = _refused(
        case,
        "cells.clear",
        document,
        "incompatible_column",
        column_ids=[free, sound],
        start_frame=0,
        length=4,
    )
    case.assertEqual(error["details"]["kind"], "sound")
    case.assertEqual(error["details"]["owner_tool"], "audio.clip.place")
    occupied = [{"column_id": free, "start_frame": 8, "runs": [_run(level, TWO, 3)]}]
    error = _refused(
        case, "cells.set", document, "occupied_cells", columns=occupied, overwrite=False
    )
    case.assertEqual(error["details"]["rows"][0], {"column_id": free, "frame": 8})
    revision = case.revisions[document]
    case.mutate("cells.clear", document, column_ids=[free], start_frame=40, length=5)
    case.mutate("cells.insert", document, column_ids=[free], start_frame=40, length=5)
    case.assertEqual(case.revisions[document], revision)
    same = [{"column_id": free, "start_frame": 0, "runs": [_run(level, ONE, 1)]}]
    result = case.mutate("cells.set", document, columns=same, overwrite=True)
    case.assertEqual((result["cells_changed"], case.revisions[document]), (0, revision))


@acceptance_case(shared_worker=True)
def cell_bounds_are_refused_before_any_change(case: NativeAcceptance) -> None:
    """Rows past 999999, empty or oversized lengths, repeated columns and nested sheets are
    refused with the document unchanged (SCN-07 F1 for the cell tools)."""
    document, level, (column, high) = _fixture(case)
    _counting(case, document, level, column)
    near_end = [{"column_id": high, "start_frame": 999990, "runs": [_run(level, ONE, 5)]}]
    case.mutate("cells.set", document, columns=near_end, overwrite=False)
    late = [{"column_id": column, "start_frame": 999999, "runs": [_run(level, ONE, 2)]}]
    error = _refused(case, "cells.set", document, "invalid_params", columns=late, overwrite=True)
    case.assertEqual(error["details"]["reason"], "frame_range")
    error = _refused(
        case,
        "cells.insert",
        document,
        "invalid_params",
        column_ids=[high],
        start_frame=999990,
        length=10,
    )
    case.assertEqual(error["details"]["reason"], "frame_range")
    _refused(
        case,
        "cells.clear",
        document,
        "invalid_params",
        column_ids=[column, column],
        start_frame=0,
        length=1,
    )
    # X1 resolves sheet_path: a drawing level's column names no sub-xsheet instance, so the
    # path is refused at its first step (replaces the pre-X1 unsupported_target with reason
    # nested_sheet_editing). Editing inside a real instance: mcp_subxsheet_cases.
    nested = [{"column_id": column, "level_id": level}]
    error = _refused(
        case,
        "cells.remove",
        document,
        "invalid_handle",
        column_ids=[column],
        start_frame=0,
        length=1,
        sheet_path=nested,
    )
    case.assertEqual(error["details"]["step"], 0)
    for length in (0, 100001):
        case.schema_failure(
            "cells.clear",
            case.write_params(
                document, {"column_ids": [column], "start_frame": 0, "length": length}
            ),
        )
    case.schema_failure(
        "cells.remove",
        case.write_params(document, {"column_ids": [column], "start_frame": -1, "length": 1}),
    )


@acceptance_case(shared_worker=True)
def cell_copies_share_drawings_and_moves_clear_their_source(case: NativeAcceptance) -> None:
    """Copy references a block (the same drawings, not new ones), insert shifts the target,
    a move clears its source, and an inserting move onto its own column is refused."""
    document, level, (source, target) = _fixture(case)
    _counting(case, document, level, source)
    _counting(case, document, level, target)
    original = _numbers(_rows(case, document, source, 12))
    copy = {"column_ids": [source], "start_frame": 0, "length": 3}
    case.mutate(
        "cells.copy",
        document,
        source=copy,
        destination={"column_ids": [target], "start_frame": 5},
        placement="replace",
        source_after="keep",
    )
    case.assertEqual(
        _numbers(_rows(case, document, target, 12)), original[:5] + original[:3] + original[8:]
    )
    result = case.mutate(
        "cells.copy",
        document,
        source=copy,
        destination={"column_ids": [target], "start_frame": 0},
        placement="insert",
        source_after="clear",
    )
    case.assertEqual(result["source_cells_cleared"], 3)
    case.assertEqual(_numbers(_rows(case, document, source, 4)), [None] * 3 + original[3:4])
    case.assertEqual(_numbers(_rows(case, document, target, 3)), original[:3])
    summary = case.success("scene.summary", {"document_id": document})
    case.assertEqual(len(summary["levels"][0]["drawings"]), 3)
    error = _refused(
        case,
        "cells.copy",
        document,
        "invalid_params",
        source={"column_ids": [target], "start_frame": 0, "length": 2},
        destination={"column_ids": [target], "start_frame": 4},
        placement="insert",
        source_after="clear",
    )
    case.assertEqual(error["details"]["reason"], "overlapping_move_insert")
    save_and_reopen(case, document, "copy")


@acceptance_case(shared_worker=True)
def cell_replacement_keeps_timing(case: NativeAcceptance) -> None:
    """Replace a level by another and drawings by pairs inside an interval; timing and cells
    outside it stay; a target without the exposed drawing is refused."""
    document, level, (column, _other) = _fixture(case)
    _counting(case, document, level, column)
    other = case.mutate("level.create", document, name="Paint", format="vector")["level_id"]
    case.mutate("drawing.create", document, level_id=other, drawing_id=ONE, format="vector")
    error = _refused(
        case,
        "cells.replace",
        document,
        "missing_drawing",
        column_ids=[column],
        start_frame=0,
        length=3,
        mapping={"kind": "level", "from_level_id": level, "to_level_id": other},
    )
    case.assertIn(ONE_A, error["details"]["drawings"])
    case.mutate(
        "cells.replace",
        document,
        column_ids=[column],
        start_frame=0,
        length=10,
        mapping={
            "kind": "drawings",
            "pairs": [
                {
                    "from": {"level_id": level, "drawing_id": TWO},
                    "to": {"level_id": other, "drawing_id": ONE},
                },
            ],
        },
    )
    cells = case.success(
        "column.cells",
        {"document_id": document, "column_id": column, "start_frame": 0, "length": 10},
    )["cells"]
    levels = [cell["level_id"] for cell in cells]
    case.assertEqual([index for index, value in enumerate(levels) if value == other], [2, 5, 8])
    case.assertEqual(levels.count(level), 7)
    save_and_reopen(case, document, "replace")


def _retime(case: NativeAcceptance, document: str, column: str, **operation: Any) -> dict:
    return case.mutate(
        "cells.retime", document, column_ids=[column], start_frame=0, length=4, operation=operation
    )


@acceptance_case(shared_worker=True)
def cell_retiming_follows_the_native_functions(case: NativeAcceptance) -> None:
    """Reverse, step, each, roll and time stretch change the timing of an interval and shift
    the rest of the column; invalid combinations are refused before any change."""
    document, level, (column, other) = _fixture(case)
    _counting(case, document, level, column)
    before = _numbers(_rows(case, document, column, 10))
    _retime(case, document, column, kind="reverse")
    case.assertEqual(_numbers(_rows(case, document, column, 4)), before[3::-1])
    _retime(case, document, column, kind="reverse")
    stepped = _retime(case, document, column, kind="step", factor=2)
    case.assertEqual(stepped["columns"][0]["rows_delta"], 4)
    case.assertEqual(
        _numbers(_rows(case, document, column, 14)),
        [value for value in before[:4] for _ in (0, 1)] + before[4:10],
    )
    _retime(case, document, column, kind="each", factor=2)
    case.assertEqual(
        _numbers(_rows(case, document, column, 4)), [before[0], before[1], before[2], before[2]]
    )
    _counting(case, document, level, other)
    stretched = case.mutate(
        "cells.retime",
        document,
        column_ids=[other],
        start_frame=0,
        length=1,
        operation={"kind": "time_stretch", "new_length": 4},
    )
    case.assertEqual(stretched["operation"], "time_stretch")
    case.assertEqual(_numbers(_rows(case, document, other, 5)), [before[0]] * 4 + before[1:2])
    _refused(
        case,
        "cells.retime",
        document,
        "invalid_params",
        column_ids=[column],
        start_frame=0,
        length=4,
        operation={"kind": "repeat", "until_frame": 2},
    )
    _refused(
        case,
        "cells.retime",
        document,
        "invalid_params",
        column_ids=[column],
        start_frame=0,
        length=1,
        operation={"kind": "swing"},
    )
    _refused(
        case,
        "cells.retime",
        document,
        "invalid_params",
        column_ids=[column],
        start_frame=0,
        length=4,
        operation={
            "kind": "reframe",
            "step": 2,
            "blank_entries": "keep",
            "inserted_blank_steps": 1,
            "extend_over_hold": False,
        },
    )
    save_and_reopen(case, document, "retime")


def _object_keys(case: NativeAcceptance, document: str, object_id: str) -> list[Any]:
    target = {"object_id": object_id, "channel": "x", "unit": "inch"}
    return case.success("animation.keys", {"document_id": document, **target})["keys"]


@acceptance_case(shared_worker=True)
def reframe_to_twos_with_blanks_shifts_later_rows_and_leaves_curves(
    case: NativeAcceptance,
) -> None:
    """Reframing four rows that hold a blank to twos reports rows_delta, moves the later rows of
    the column down by it, never moves a curve of this or another column, and a zero or negative
    length is refused (SCN-08 #2, F1)."""
    document, level, (column, other) = _fixture(case)
    objects = {
        item["column_id"]: item["object_id"]
        for item in case.success("scene.summary", {"document_id": document})["columns"]
    }
    for name in (column, other):
        keys = [{"frame": 0, "value": 0.1, "interpolation": "linear"}]
        keys.append({"frame": 6, "value": 0.4, "interpolation": "linear"})
        case.mutate(
            "animation.set_keys",
            document,
            object_id=objects[name],
            channel="x",
            unit="inch",
            keys=keys,
        )
    keys_before = [_object_keys(case, document, objects[name]) for name in (column, other)]
    runs = [_run(level, ONE, 1), _run(level, ONE_A, 1), _blank(1), _run(level, TWO, 1)]
    runs += [_run(level, ONE, 1)] * 4
    case.mutate(
        "cells.set",
        document,
        columns=[{"column_id": column, "start_frame": 0, "runs": runs}],
        overwrite=False,
    )
    before = _numbers(_rows(case, document, column, 16))
    case.assertEqual(before[:8], [10, 11, None, 20, 10, 10, 10, 10])
    reframe = {
        "kind": "reframe",
        "step": 2,
        "blank_entries": "keep",
        "inserted_blank_steps": 0,
        "extend_over_hold": False,
    }
    done = _retime(case, document, column, **reframe)
    case.assertIs(done["curves_moved"], False)
    [result] = done["columns"]
    case.assertEqual((result["column_id"], result["rows_delta"]), (column, 4))
    case.assertEqual(
        _numbers(_rows(case, document, column, 16)),
        [10, 10, 11, 11, None, None, 20, 20, 10, 10, 10, 10] + [None] * 4,
    )
    keys_after = [_object_keys(case, document, objects[name]) for name in (column, other)]
    case.assertEqual(keys_after, keys_before)
    for length in (0, -3):
        params = {"column_ids": [column], "start_frame": 0, "length": length, "operation": reframe}
        case.schema_failure("cells.retime", case.write_params(document, params))
        case.assertEqual(
            _numbers(_rows(case, document, column, 16)),
            [10, 10, 11, 11, None, None, 20, 20, 10, 10, 10, 10] + [None] * 4,
        )
    save_and_reopen(case, document, "reframe")


@acceptance_case(shared_worker=True)
def a_batch_with_one_bad_target_is_refused_whole_by_every_tool_that_takes_a_list(
    case: NativeAcceptance,
) -> None:
    """Every tool of the sheet that names several columns refuses the whole list when one is
    locked or unknown: the error says which, no column changes and the revision stays."""
    document, level, (free, locked, spare) = _fixture(case, 3)
    _counting(case, document, level, free)
    _counting(case, document, level, spare)
    case.mutate("column.update", document, column_id=locked, locked=True)
    before = {column: _rows(case, document, column, 12) for column in (free, spare)}
    revision = case.revisions[document]
    window = {"start_frame": 2, "length": 3}
    lists = {
        "cells.clear": window,
        "cells.remove": window,
        "cells.insert": window,
        "cells.retime": {**window, "operation": {"kind": "reverse"}},
    }
    for tool, arguments in lists.items():
        with case.subTest(tool=tool):
            error = _refused(
                case, tool, document, "locked", column_ids=[free, locked, spare], **arguments
            )
            case.assertEqual(error["details"]["column_ids"], [locked])
            error = case.handler_failure(
                tool,
                case.write_params(
                    document, {"column_ids": [free, "column_bogus", spare], **arguments}
                ),
                "invalid_handle",
            )
            case.assertEqual(case.revisions[document], revision)
            for column, rows in before.items():
                case.assertEqual(_rows(case, document, column, 12), rows)
    order = [
        c["column_id"] for c in case.success("scene.summary", {"document_id": document})["columns"]
    ]
    error = case.handler_failure(
        "column.move",
        case.write_params(document, {"column_ids": [spare, "column_bogus"], "before_position": 0}),
        "invalid_handle",
    )
    summary = case.success("scene.summary", {"document_id": document})["columns"]
    case.assertEqual([c["column_id"] for c in summary], order)
    case.assertEqual(case.revisions[document], revision)
