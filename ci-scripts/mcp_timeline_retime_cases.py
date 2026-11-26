"""Coordinated retime of a sheet's tracks (w6-structure Part B, slice T3).

`timeline.retime` shifts or stretches one interval across cells, curves, remaps, sound, pins,
notes, cell marks and tags in one write. `dry_run` returns the plan (each track's treatment and
reasons, the losses, the budgets, `plan_digest` and the inverse); a plan with losses runs only
with its digest and each loss kind accepted; a blocked track refuses with `timing_conflict` and
a locked one with `locked`.
"""

from __future__ import annotations

from typing import TYPE_CHECKING, Any

from mcp_animation_cases import _pixels_match, _render
from mcp_audio_model import constant, wav_file
from mcp_case import acceptance_case
from mcp_remap_cases import _cells, _scene
from mcp_subxsheet_cases import _definition, _fill, _path
from mcp_subxsheet_cases import _scene as _nest_scene

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

MOVE = {"notes": "move_with_rows", "cell_marks": "move_with_rows", "tags": "move_with_rows"}
ROTATION = {"channel": "rotation", "unit": "degree"}
ROWS = [1, 2, 3, 4, 1, 2, 3, 4]
SPAN_2 = {"start_row": 2, "length": 2}
SPAN_3 = {"start_row": 2, "length": 3}
SPAN_2_AT_3 = {"start_row": 3, "length": 2}


def _params(interval: dict[str, int], operation: dict[str, Any], **extra: Any) -> dict[str, Any]:
    params: dict[str, Any] = {
        "interval": interval,
        "operation": operation,
        "tracks": {"kind": "all"},
        "curve_policy": {"kind": "exact_only"},
        "sound_policy": "shift_only",
        "annotation_policy": dict(MOVE),
    }
    params.update(extra)
    return params


def _insert(row: int, rows: int, **extra: Any) -> dict[str, Any]:
    return _params({"start_row": row, "length": 1}, {"kind": "shift", "rows": rows}, **extra)


def _stretch(row: int, length: int, new_length: int, **extra: Any) -> dict[str, Any]:
    interval = {"start_row": row, "length": length}
    return _params(interval, {"kind": "stretch", "new_length": new_length}, **extra)


def _peg(case: NativeAcceptance, document: str, keys: dict[int, float]) -> str:
    peg = case.mutate("object.create", document, name="Peg", kind="pegbar")["object_id"]
    records = [{"frame": f, "value": v, "interpolation": "linear"} for f, v in keys.items()]
    case.mutate("animation.set_keys", document, object_id=peg, **ROTATION, keys=records)
    return peg


def _key_frames(case: NativeAcceptance, document: str, peg: str) -> list[int]:
    keys = case.success("animation.keys", {"document_id": document, "object_id": peg, **ROTATION})
    return [key["frame"] for key in keys["keys"]]


def _rotation(case: NativeAcceptance, document: str, peg: str, frames: list) -> list[float]:
    params = {"document_id": document, "object_id": peg, **ROTATION, "frames": frames}
    return [row["value"] for row in case.success("animation.sample", params)["values"]]


def _linear(keys: dict[int, float], frame: float) -> float:
    """The value of linear keys at a frame, held before the first and after the last."""
    points = sorted(keys.items())
    if frame <= points[0][0]:
        return points[0][1]
    for (a, va), (b, vb) in zip(points, points[1:], strict=False):
        if frame <= b:
            return va + (vb - va) * (frame - a) / (b - a)
    return points[-1][1]


def _tracks(plan: dict[str, Any]) -> dict[str, list[dict[str, Any]]]:
    tracks: dict[str, list[dict[str, Any]]] = {}
    for track in plan["tracks"]:
        tracks.setdefault(track["kind"], []).append(track)
    return tracks


def _note(case: NativeAcceptance, document: str, row: int) -> None:
    case.mutate(
        "note.create",
        document,
        anchor={"row": row, "column": {"kind": "position", "index": 0}},
        color_index=0,
        content={"kind": "plain", "text": "Accent"},
    )


def _note_rows(case: NativeAcceptance, document: str) -> list[int]:
    params = {"document_id": document, "expected_revision": case.revisions[document]}
    notes = case.success("note.list", params)["notes"]
    return [note["anchor"]["row"] for note in notes]


def _sound(case: NativeAcceptance, document: str, timeline: int) -> str:
    path = case.inputs / f"retime-{timeline}.wav"
    path.write_bytes(wav_file(constant(8000, "pcm_s16", 8000, 100)))
    level = case.mutate("audio.import", document, path=str(path), name="Voice")["source"]
    column = case.mutate("audio.column.create", document, name="Voice", volume_permille=1000)
    column_id = column["column"]["column_id"]
    placement = {"timeline_start_frame": timeline, "source_start_frame": 0, "frame_count": 3}
    case.mutate(
        "audio.clip.place",
        document,
        column_id=column_id,
        level_id=level["level_id"],
        placement=placement,
        overlap_policy="reject",
    )
    return column_id


def _clip_starts(case: NativeAcceptance, document: str) -> list[int]:
    params = {"document_id": document, "expected_revision": case.revisions[document]}
    columns = case.success("audio.inspect", params)["columns"]
    return [clip["timeline_start_frame"] for column in columns for clip in column["clips"]]


@acceptance_case(shared_worker=True)
def preflight_lists_exclusions(case: NativeAcceptance) -> None:
    """A dry-run stretch reports every track it changes and why: sound excluded under a
    stretch, notes kept by the caller, a time-reading expression blocked; nothing changes;
    the commit is refused with the plan (SCN-08 #5)."""
    document, _level, column = _scene(case, ROWS)
    peg = _peg(case, document, {0: 0, 2: 20, 6: 60})
    reader = case.mutate("object.create", document, name="Clock", kind="pegbar")["object_id"]
    expression = [
        {
            "frame": 0,
            "interpolation": "expression",
            "expression": {"text": "frame*2", "unit": "degree"},
        },
        {"frame": 12, "value": 0, "interpolation": "linear"},
    ]
    case.mutate("animation.set_keys", document, object_id=reader, **ROTATION, keys=expression)
    sound = _sound(case, document, 4)
    _note(case, document, 5)
    policy = dict(MOVE, notes="keep_rows")
    params = _stretch(2, 4, 8, annotation_policy=policy, dry_run=True)
    revision = case.revisions[document]
    plan = case.mutate("timeline.retime", document, **params)["plan"]
    case.assertEqual(case.revisions[document], revision)
    tracks = _tracks(plan)
    case.assertEqual(
        [(t["track"]["column_id"], t["treatment"]) for t in tracks["cells"]], [(column, "exact")]
    )
    case.assertEqual(
        [(t["track"], t["treatment"], t["reasons"]) for t in tracks["sound"]],
        [({"column_id": sound}, "excluded", ["sound_stretch"])],
    )
    case.assertEqual(
        [(t["treatment"], t["reasons"]) for t in tracks["notes"]],
        [("excluded", ["excluded_by_caller"])],
    )
    curves = {t["track"]["object_id"]: t for t in tracks["stage_curve"]}
    case.assertEqual((curves[peg]["treatment"], curves[peg]["reasons"]), ("exact", []))
    case.assertEqual(
        (curves[reader]["treatment"], curves[reader]["reasons"]), ("blocked", ["expression"])
    )
    case.assertEqual(plan["losses"], [{"kind": "excluded_tracks", "count": 2}])
    case.assertIsNone(plan["inverse"])
    params.pop("dry_run")
    error = case.handler_failure(
        "timeline.retime", case.write_params(document, params), "timing_conflict"
    )
    case.assertEqual(error["details"]["plan_digest"], plan["plan_digest"])
    case.assertEqual(_key_frames(case, document, peg), [0, 2, 6])
    case.assertEqual(_clip_starts(case, document), [4])


@acceptance_case(shared_worker=True)
def zero_negative_length_refused(case: NativeAcceptance) -> None:
    """Zero and negative lengths are schema errors; a zero shift, a removal whose interval
    is not the removed span and a field of the other operation are refused by name; the
    document does not change (SCN-08 F1)."""
    document, _level, _column = _scene(case, ROWS)
    for interval in ({"start_row": 0, "length": 0}, {"start_row": 0, "length": -2}):
        params = _params(interval, {"kind": "shift", "rows": 1})
        case.schema_failure("timeline.retime", case.write_params(document, params))
    case.schema_failure("timeline.retime", case.write_params(document, _stretch(0, 4, 0)))
    refusals = (
        (_insert(2, 0), "zero_rows"),
        (_params(SPAN_3, {"kind": "shift", "rows": -2}), "interval_mismatch"),
        (_params(SPAN_2, {"kind": "stretch", "rows": 2}), "unexpected_field"),
        (_params(SPAN_2, {"kind": "stretch"}), "missing_field"),
    )
    for params, reason in refusals:
        error = case.handler_failure(
            "timeline.retime", case.write_params(document, params), "invalid_params"
        )
        case.assertEqual(error["details"]["reason"], reason)


@acceptance_case(shared_worker=True)
def locked_track_refuses_whole_call(case: NativeAcceptance) -> None:
    """A locked column whose cells would move refuses the whole retime with every locked
    target and changes nothing; a listed retime that leaves it out moves the other column
    and reports the locked one as an excluded loss (SCN-08 F2)."""
    document, level, locked = _scene(case, ROWS)
    other = case.mutate("column.create", document, name="Other")["column_id"]
    runs = [{"level_id": level, "drawing_id": {"number": 1, "suffix": ""}, "length": 6}]
    case.mutate(
        "cells.set",
        document,
        columns=[{"column_id": other, "start_frame": 0, "runs": runs}],
        overwrite=True,
    )
    case.mutate("column.update", document, column_id=locked, locked=True)
    error = case.handler_failure(
        "timeline.retime", case.write_params(document, _insert(2, 2)), "locked"
    )
    case.assertIn({"column_id": locked}, [t["track"] for t in error["details"]["targets"]])
    listed = _insert(2, 2, tracks={"kind": "listed", "column_ids": [other]})
    refused = case.handler_failure(
        "timeline.retime", case.write_params(document, listed), "losses_not_accepted"
    )
    case.assertEqual(refused["details"]["missing"], ["excluded_tracks"])
    listed.update(plan_digest=refused["details"]["plan_digest"], accept_losses=["excluded_tracks"])
    moved = case.mutate("timeline.retime", document, **listed)
    case.assertTrue(moved["applied"])
    case.assertEqual(_cells(case, document, locked, "raw"), ROWS + [None] * 4)
    case.assertEqual(_cells(case, document, other, "raw")[:8], [1, 1, None, None, 1, 1, 1, 1])


@acceptance_case(shared_worker=True)
def shift_moves_every_track_and_inverse_restores(case: NativeAcceptance) -> None:
    """An insert moves cells, keys, a note, a tag, a cell mark and a sound clip with their
    rows; the curve samples equal the planned curve (the moved keys, computed here) at every
    integer and quarter frame; the render follows; the state survives a reopen; the plan's
    inverse restores the document (R-7, V-1, V-2)."""
    document, _level, column = _scene(case, ROWS)
    peg = _peg(case, document, {0: 0, 4: 40, 8: 80})
    _note(case, document, 5)
    case.mutate(
        "storyboard.panel.create",
        document,
        panel_frame=6,
        caption="Pose",
        notes="",
        color={"r": 1, "g": 2, "b": 3},
    )
    case.mutate("cell_mark.set", document, column_id=column, marks=[{"row": 4, "mark_id": 1}])
    _sound(case, document, 5)
    summary = case.success("scene.summary", {"document_id": document})
    frames = [f / 4 for f in range(0, 64)]
    before = _rotation(case, document, peg, frames)
    rendered = [_render(case, document, frame) for frame in (0, 1, 2, 5)]
    result = case.mutate("timeline.retime", document, **_insert(2, 3))
    case.assertTrue(result["applied"] and result["curves_moved"])
    case.assertEqual(result["rows_delta"], 3)
    shifted = [1, 2, None, None, None, 3, 4, 1, 2, 3, 4, None]
    case.assertEqual(_cells(case, document, column, "raw"), shifted)
    case.assertEqual(_key_frames(case, document, peg), [0, 7, 11])
    for frame, value in zip(frames, _rotation(case, document, peg, frames), strict=True):
        case.assertAlmostEqual(value, _linear({0: 0, 7: 40, 11: 80}, frame), places=9)
    case.assertEqual(_note_rows(case, document), [8])
    read = {"document_id": document, "expected_revision": case.revisions[document]}
    panels = case.success("storyboard.panels", read)["panels"]
    case.assertEqual([p["panel_frame"] for p in panels], [9])
    marks = case.success("cell_mark.list", {**read, "start_row": 0, "length": 12})
    case.assertEqual(marks["columns"][0]["marks"], [{"row": 7, "mark_id": 1}])
    case.assertEqual(_clip_starts(case, document), [8])
    for frame, image in zip((0, 1, 5, 8), rendered, strict=True):
        _pixels_match(case, _render(case, document, frame), image)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "retime"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    columns = case.success("scene.summary", {"document_id": reopened})["columns"]
    shown = _cells(case, document, column, "raw")
    case.assertEqual(_cells(case, reopened, columns[0]["column_id"], "raw"), shown)
    inverse = result["plan"]["inverse"]
    case.assertEqual(inverse["operation"], {"kind": "shift", "rows": -3})
    case.mutate("timeline.retime", document, **_params(inverse["interval"], inverse["operation"]))
    restored = case.success("scene.summary", {"document_id": document})
    for key in ("columns", "frame_count"):
        case.assertEqual(restored.get(key), summary.get(key))
    case.assertEqual(_rotation(case, document, peg, frames), before)
    case.assertEqual(_note_rows(case, document), [5])
    case.assertEqual(_clip_starts(case, document), [5])


@acceptance_case(shared_worker=True)
def inexact_stretch_baked_with_report(case: NativeAcceptance) -> None:
    """A stretch whose key lands between rows is blocked under exact_only and baked under
    bake_inexact once its plan is quoted; the baked curve equals the stretched original at
    every row of the reported range, and the inverse is null (SCN-08 F3 via T3)."""
    document, _level, _column = _scene(case, ROWS)
    peg = _peg(case, document, {0: 0, 1: 30, 4: 40})
    error = case.handler_failure(
        "timeline.retime", case.write_params(document, _stretch(0, 4, 6)), "timing_conflict"
    )
    [curve] = [t for t in error["details"]["plan"]["tracks"] if t["kind"] == "stage_curve"]
    case.assertEqual((curve["treatment"], curve["reasons"]), ("blocked", ["unrepresentable_cut"]))
    original = _rotation(case, document, peg, [r * 4 / 6 for r in range(0, 7)])
    policy = {"kind": "bake_inexact", "new_key_interpolation": "linear"}
    baking = _stretch(0, 4, 6, curve_policy=policy)
    refused = case.handler_failure(
        "timeline.retime", case.write_params(document, baking), "losses_not_accepted"
    )
    baking.update(plan_digest=refused["details"]["plan_digest"], accept_losses=["baked_curves"])
    result = case.mutate("timeline.retime", document, **baking)
    [baked] = [t for t in result["plan"]["tracks"] if t["kind"] == "stage_curve"]
    report = baked["bake_report"]
    case.assertEqual(report["sampled_range"], {"start_row": 0, "end_row": 6})
    case.assertEqual(report["max_abs_deviation"], 0)
    case.assertIsNone(result["plan"]["inverse"])
    samples = _rotation(case, document, peg, list(range(0, 7)))
    for value, expected in zip(samples, original, strict=True):
        case.assertAlmostEqual(value, expected, places=9)


@acceptance_case(shared_worker=True)
def remap_moves_with_its_rows_or_blocks(case: NativeAcceptance) -> None:
    """A remap moves with its column under a shift when every output row keeps the cell it
    rendered (a hold); a loop cut inside its run and any stretch of a remapped column are
    blocked (time_remap) and nothing changes."""
    document, _level, column = _scene(case, ROWS)
    hold = {"kind": "preset", "preset": "hold", "row": 0, "length": 8, "source_row": 2}
    case.mutate("column.remap.set", document, column_id=column, remap=hold)
    result = case.mutate("timeline.retime", document, **_insert(4, 2))
    remap = [t for t in result["plan"]["tracks"] if t["kind"] == "remap"]
    case.assertEqual(
        [(t["track"], t["treatment"]) for t in remap], [({"column_id": column}, "exact")]
    )
    case.assertEqual(_cells(case, document, column, "remapped")[:10], [3] * 10)
    loop = {"kind": "preset", "preset": "loop", "start_row": 0, "length": 4}
    case.mutate("column.remap.set", document, column_id=column, remap=loop)
    for params in (_insert(2, 1), _stretch(8, 2, 4)):
        error = case.handler_failure(
            "timeline.retime", case.write_params(document, params), "timing_conflict"
        )
        [track] = [t for t in error["details"]["plan"]["tracks"] if t["kind"] == "remap"]
        case.assertEqual((track["treatment"], track["reasons"]), ("blocked", ["time_remap"]))


def _instance_frames(
    case: NativeAcceptance, document: str, column: str, length: int
) -> list[int | None]:
    """The zero-based frame of its definition that each row of an instance column shows."""
    params = {"document_id": document, "column_id": column, "start_frame": 0, "length": length}
    cells = case.success("column.cells", params)["cells"]
    return [None if cell["empty"] else cell["subxsheet_frame"] for cell in cells]


def _definition_of(case: NativeAcceptance, document: str, level: str) -> dict[str, Any]:
    params = {"document_id": document, "expected_revision": case.revisions[document]}
    return case.success("subxsheet.inspect", {**params, "level_id": level})["definition"]


@acceptance_case(shared_worker=True)
def shift_over_a_sub_xsheet_instance_moves_it_as_cells_and_keeps_local_time(
    case: NativeAcceptance,
) -> None:
    """A retime over a sheet that holds a sub-xsheet instance lists the instance column as a
    `nested_instance` track that moves exactly with its parent rows: it shows the same frame of
    its definition on each moved row, the definition itself is untouched, and the inverse
    restores the instance (SCN-08 #5, F5)."""
    document, level = _nest_scene(case)
    created = _definition(case, document, "Walk")
    definition = created["definition"]["level_id"]
    _fill(case, document, _path(created), level, 3)
    case.mutate(
        "subxsheet.instance.set",
        document,
        level_id=definition,
        target={"kind": "new_column", "column_position": 1, "name": "Loop"},
        start_row=0,
        length=12,
        timing={"mode": "loop", "start_frame": 0},
    )
    summary = case.success("scene.summary", {"document_id": document})
    loop = next(item["column_id"] for item in summary["columns"] if item["name"] == "Loop")
    before = _instance_frames(case, document, loop, 12)
    case.assertEqual(before, [row % 3 for row in range(12)])
    inside = _definition_of(case, document, definition)
    result = case.mutate("timeline.retime", document, **_insert(2, 3))
    tracks = [item for item in result["plan"]["tracks"] if item["track"].get("column_id") == loop]
    case.assertEqual(
        [(item["kind"], item["treatment"], item["reasons"]) for item in tracks],
        [("nested_instance", "exact", ["nested_definition"])],
    )
    shifted = _instance_frames(case, document, loop, 15)
    case.assertEqual(shifted, before[:2] + [None] * 3 + before[2:])
    case.assertEqual(_definition_of(case, document, definition), inside)
    checks = case.success(
        "scene.validate", {"document_id": document, "expected_revision": case.revisions[document]}
    )["items"]
    case.assertEqual([row for row in checks if row["severity"] == "error"], [])
    inverse = result["plan"]["inverse"]
    case.mutate("timeline.retime", document, **_params(inverse["interval"], inverse["operation"]))
    case.assertEqual(_instance_frames(case, document, loop, 12), before)
    case.assertEqual(_definition_of(case, document, definition), inside)


def _panel_frames(case: NativeAcceptance, document: str) -> list[int]:
    params = {"document_id": document, "expected_revision": case.revisions[document]}
    return [panel["panel_frame"] for panel in case.success("storyboard.panels", params)["panels"]]


@acceptance_case(shared_worker=True)
def a_removal_that_puts_two_tags_on_one_row_is_refused_until_the_tags_are_kept(
    case: NativeAcceptance,
) -> None:
    """Removing rows 3 and 4 would land the tag on row 3 and the tag on row 5 on one row: the
    whole retime is refused `already_exists` naming the row and nothing changes; with the tags
    kept on their rows and that exclusion accepted, the rows go and both tags stay
    (SCN-17 #3, SCN-08 F4)."""
    document, _level, column = _scene(case, ROWS)
    for frame, caption in ((3, "Removed"), (5, "Later")):
        case.mutate(
            "storyboard.panel.create",
            document,
            panel_frame=frame,
            caption=caption,
            notes="",
            color={"r": frame, "g": 20, "b": 30},
        )
    removal = _params(SPAN_2_AT_3, {"kind": "shift", "rows": -2})
    error = case.handler_failure(
        "timeline.retime", case.write_params(document, removal), "already_exists"
    )
    case.assertEqual(error["details"]["frames"], [3])
    case.assertEqual(_panel_frames(case, document), [3, 5])
    case.assertEqual(_cells(case, document, column, "raw")[:8], ROWS)
    kept = dict(removal, annotation_policy=dict(MOVE, tags="keep_rows"))
    refused = case.handler_failure(
        "timeline.retime", case.write_params(document, kept), "losses_not_accepted"
    )
    case.assertEqual(refused["details"]["missing"], ["excluded_tracks"])
    kept.update(plan_digest=refused["details"]["plan_digest"], accept_losses=["excluded_tracks"])
    case.assertTrue(case.mutate("timeline.retime", document, **kept)["applied"])
    case.assertEqual(_panel_frames(case, document), [3, 5])
    case.assertEqual(_cells(case, document, column, "raw")[:6], [1, 2, 3, 2, 3, 4])
