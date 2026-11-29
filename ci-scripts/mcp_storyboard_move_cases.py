"""Synchronized storyboard retiming on real documents (contract w7-audio AU-7, AU-7b).

`storyboard.move_plan` reads the plan of moving frames `first_frame..last_frame` before
`insertion_frame`: the permutation, the columns, the sound clips it splits, the panels, every
animated curve with its owner, treatment and reasons, the budgets and the inverse move, under one
`plan_digest`. `storyboard.move_range` recomputes the plan and applies it only for the same
digest. Each case checks the result against a model that cuts the block out of a list of rows and
puts it back, at every integer frame, so the model does not share the worker's arithmetic.
"""

from __future__ import annotations

from typing import TYPE_CHECKING, Any

from mcp_audio_model import constant, wav_file
from mcp_case import acceptance_case
from mcp_remap_cases import _cells, _remap, _scene
from mcp_subxsheet_cases import _definition, _fill, _path
from mcp_subxsheet_cases import _scene as _nest_scene
from mcp_timeline_retime_cases import ROTATION, _note, _note_rows, _peg, _rotation

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

COLOR = {"r": 10, "g": 20, "b": 30}
FRAMES = 12
ROWS12 = [1, 2, 3, 4] * 3
SAMPLE_FRAMES = list(range(FRAMES))
MOVE_ARGS = (2, 4, 9)
LOOP = {"kind": "preset", "preset": "loop", "start_row": 0, "length": 4}


def _order(frames: int, first: int, last: int, insertion: int) -> list[int]:
    """The source row shown at each row once the block is cut out and put back."""
    rows = list(range(frames))
    block = rows[first : last + 1]
    del rows[first : last + 1]
    at = insertion - len(block) if insertion > last else insertion
    rows[at:at] = block
    return rows


def _move(
    first: int,
    last: int,
    insertion: int,
    timing: str = "exact",
    clips: str = "reject",
    **extra: Any,
) -> dict[str, Any]:
    move: dict[str, Any] = {
        "first_frame": first,
        "last_frame": last,
        "insertion_frame": insertion,
        "timing_policy": timing,
        "sound_clip_policy": clips,
    }
    move.update(extra)
    return move


def _plan(case: NativeAcceptance, document: str, move: dict[str, Any], **extra: Any) -> dict:
    params = {"document_id": document, "expected_revision": case.revisions[document]}
    return case.success("storyboard.move_plan", {**params, **move, **extra})


def _apply(
    case: NativeAcceptance, document: str, move: dict[str, Any], plan: dict[str, Any]
) -> dict[str, Any]:
    return case.mutate("storyboard.move_range", document, **move, plan_digest=plan["plan_digest"])


def _inverse(applied: dict[str, Any], timing: str = "exact", clips: str = "reject") -> dict:
    back = applied["inverse"]
    return _move(back["first_frame"], back["last_frame"], back["insertion_frame"], timing, clips)


def _panels(case: NativeAcceptance, document: str) -> list[tuple[int, str]]:
    params = {"document_id": document, "expected_revision": case.revisions[document]}
    listed = case.success("storyboard.panels", params)["panels"]
    return [(panel["panel_frame"], panel["caption"]) for panel in listed]


def _clips(case: NativeAcceptance, document: str) -> list[tuple[int, int, int]]:
    params = {"document_id": document, "expected_revision": case.revisions[document]}
    columns = case.success("audio.inspect", params)["columns"]
    clips = [
        (clip["timeline_start_frame"], clip["source_start_frame"], clip["frame_count"])
        for column in columns
        for clip in column["clips"]
    ]
    return sorted(clips)


def _column_id(case: NativeAcceptance, document: str, name: str) -> str:
    summary = case.success("scene.summary", {"document_id": document})
    return next(item["column_id"] for item in summary["columns"] if item["name"] == name)


def _object_id(case: NativeAcceptance, document: str, name: str) -> str:
    summary = case.success("scene.summary", {"document_id": document})
    return next(item["object_id"] for item in summary["objects"] if item["name"] == name)


def _samples(case: NativeAcceptance, document: str, peg: str) -> list[float]:
    return _rotation(case, document, peg, SAMPLE_FRAMES)


def _reopen(case: NativeAcceptance, document: str, name: str) -> str:
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / name))
    return case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]


def _panel(case: NativeAcceptance, document: str, frame: int, caption: str) -> None:
    case.mutate(
        "storyboard.panel.create",
        document,
        panel_frame=frame,
        caption=caption,
        notes="",
        color=COLOR,
    )


def _near(case: NativeAcceptance, actual: list[float], expected: list[float]) -> None:
    case.assertEqual(len(actual), len(expected))
    for left, right in zip(actual, expected, strict=True):
        case.assertAlmostEqual(left, right, delta=1e-6)


@acceptance_case(shared_worker=True)
def storyboard_move_permutes_every_track_and_inverts(case: NativeAcceptance) -> None:
    """Cells, an animated curve and panels follow the permutation at every integer frame, the
    same after a save and reopen, and the returned inverse restores them (PRD-11 #2, #4)."""
    document, _level, column = _scene(case, ROWS12)
    peg = _peg(case, document, {0: 0, 6: 60, 11: 110})
    _panel(case, document, 3, "Moved")
    _panel(case, document, 10, "Kept")
    cells = _cells(case, document, column, "raw")
    samples = _samples(case, document, peg)
    move = _move(*MOVE_ARGS)
    revision = case.revisions[document]
    plan = _plan(case, document, move)
    case.assertEqual(case.revisions[document], revision)
    case.assertTrue(plan["admissible"])
    case.assertFalse(plan["in_place"])
    case.assertEqual(
        plan["permutation"],
        {
            "start_frame": 2,
            "frame_count": 7,
            "runs": [
                {
                    "source_first_frame": 5,
                    "source_last_frame": 8,
                    "destination_first_frame": 2,
                },
                {
                    "source_first_frame": 2,
                    "source_last_frame": 4,
                    "destination_first_frame": 6,
                },
            ],
        },
    )
    case.assertEqual(plan["panels"], [{"from_frame": 3, "to_frame": 7, "caption": "Moved"}])
    case.assertEqual(plan["tag_collisions"], [])
    case.assertEqual(plan["inverse"], {"first_frame": 6, "last_frame": 8, "insertion_frame": 2})
    curve = next(item for item in plan["curves"] if item.get("object_id") == peg)
    case.assertEqual(
        (curve["owner"], curve["treatment"], curve["reasons"]),
        ("stage_object", "exact", []),
    )
    case.assertEqual(plan["curve_counts"], {"exact": plan["curve_count"], "bake": 0, "blocked": 0})

    applied = _apply(case, document, move, plan)
    order = _order(FRAMES, *MOVE_ARGS)
    case.assertEqual(_cells(case, document, column, "raw"), [cells[s] for s in order])
    _near(case, _samples(case, document, peg), [samples[s] for s in order])
    case.assertEqual(_panels(case, document), [(7, "Moved"), (10, "Kept")])
    case.assertEqual((applied["changed"], applied["curves_baked"]), (True, 0))
    case.assertEqual(applied["inverse"], plan["inverse"])

    reopened = _reopen(case, document, "storyboard-move-reopen")
    re_column = _column_id(case, reopened, "Steps")
    re_peg = _object_id(case, reopened, "Peg")
    case.assertEqual(_cells(case, reopened, re_column, "raw"), [cells[s] for s in order])
    _near(case, _samples(case, reopened, re_peg), [samples[s] for s in order])
    case.assertEqual(_panels(case, reopened), [(7, "Moved"), (10, "Kept")])

    back = _inverse(applied)
    _apply(case, document, back, _plan(case, document, back))
    case.assertEqual(_cells(case, document, column, "raw"), cells)
    _near(case, _samples(case, document, peg), samples)
    case.assertEqual(_panels(case, document), [(3, "Moved"), (10, "Kept")])

    # The inverse restored the planned state, so the first plan is current again; a move made
    # since leaves it stale.
    _apply(case, document, move, _plan(case, document, move))
    stale = case.write_params(document, dict(move, plan_digest=plan["plan_digest"]))
    case.handler_failure("storyboard.move_range", stale, "revision_conflict")


def _clip(case: NativeAcceptance, document: str, start: int, count: int) -> None:
    path = case.inputs / "storyboard-move.wav"
    path.write_bytes(wav_file(constant(48000, "pcm_s16", 48000, 300)))
    source = case.mutate("audio.import", document, path=str(path), name="Line")["source"]
    column = case.mutate("audio.column.create", document, name="Line", volume_permille=1000)
    placement = {
        "timeline_start_frame": start,
        "source_start_frame": 0,
        "frame_count": count,
    }
    case.mutate(
        "audio.clip.place",
        document,
        column_id=column["column"]["column_id"],
        level_id=source["level_id"],
        placement=placement,
        overlap_policy="reject",
    )


def _clip_rows(clips: list[tuple[int, int, int]], frames: int) -> list[int | None]:
    """The source frame each row plays, or None, from `(timeline, source, count)` clips."""
    rows: list[int | None] = [None] * frames
    for start, source, count in clips:
        for offset in range(count):
            if start + offset < frames:
                rows[start + offset] = source + offset
    return rows


@acceptance_case(shared_worker=True)
def storyboard_move_sound_clips_split_or_reject(case: NativeAcceptance) -> None:
    """A clip across a cut blocks the plan under `reject`; under `split_at_cuts` the plan lists
    each cut and the clips end as the row-by-row model lays them out, source offsets kept
    (PRD-11 #2, F3)."""
    document, _level, _column = _scene(case, ROWS12)
    _clip(case, document, 0, 10)
    before = _clips(case, document)
    case.assertEqual(before, [(0, 0, 10)])
    reject = _move(*MOVE_ARGS)
    blocked = _plan(case, document, reject)
    case.assertFalse(blocked["admissible"])
    crossings = [item for item in blocked["blocking"] if item["kind"] == "clip_crosses_cut"]
    case.assertEqual(sorted(item["cut_frame"] for item in crossings), [2, 5, 9])
    refusal = case.write_params(document, dict(reject, plan_digest=blocked["plan_digest"]))
    case.handler_failure("storyboard.move_range", refusal, "timing_conflict")

    split = _move(*MOVE_ARGS, clips="split_at_cuts")
    plan = _plan(case, document, split)
    case.assertTrue(plan["admissible"])
    case.assertEqual(sorted(item["cut_frame"] for item in plan["clip_splits"]), [2, 5, 9])
    case.assertEqual({item["clip_start_frame"] for item in plan["clip_splits"]}, {0})
    kinds = {(item["kind"], item["moves"]) for item in plan["columns"]}
    case.assertIn(("sound", True), kinds)
    applied = _apply(case, document, split, plan)
    order = _order(FRAMES, *MOVE_ARGS)
    rows = _clip_rows(before, FRAMES)
    case.assertEqual(_clip_rows(_clips(case, document), FRAMES), [rows[s] for s in order])
    case.assertTrue(len(_clips(case, document)) > 1)
    back = _inverse(applied, clips="split_at_cuts")
    _apply(case, document, back, _plan(case, document, back))
    case.assertEqual(_clip_rows(_clips(case, document), FRAMES), rows)


def _reasons_scene(case: NativeAcceptance) -> dict[str, Any]:
    """An expression, a cycle, a remap and an offset layer on one sheet."""
    document, _level, column = _scene(case, ROWS12)
    plain = _peg(case, document, {0: 0, 6: 60, 11: 110})
    reader = case.mutate("object.create", document, name="Clock", kind="pegbar")["object_id"]
    expression = [
        {
            "frame": 0,
            "interpolation": "expression",
            "expression": {"text": "frame*2", "unit": "degree"},
        },
        {"frame": 14, "value": 0, "interpolation": "linear"},
    ]
    case.mutate("animation.set_keys", document, object_id=reader, **ROTATION, keys=expression)
    cycled = _peg(case, document, {0: 0, 4: 40, 8: 0})
    case.mutate("animation.set_cycle", document, object_id=cycled, **ROTATION, enabled=True)
    layer = case.mutate("offset_layer.create", document, object_id=plain, name="Breath")
    keys = [
        {"frame": 0, "value": 0, "interpolation": "linear"},
        {"frame": 8, "value": 80, "interpolation": "linear"},
    ]
    layer_id = layer["layer"]["layer_id"]
    case.mutate(
        "animation.set_keys",
        document,
        object_id=plain,
        layer_id=layer_id,
        **ROTATION,
        keys=keys,
    )
    _remap(case, document, column, LOOP)
    return {"document": document, "column": column, "pegs": [plain, reader, cycled]}


@acceptance_case(shared_worker=True)
def storyboard_move_reports_reasons_and_bakes_reviewed_curves(
    case: NativeAcceptance,
) -> None:
    """An expression, a cycle and a remap block the exact plan with their reasons and refuse
    the move; the bake plan samples them, every integer frame matches the model, and the
    inverse restores the values (PRD-11 #3, SCN-08 #3, F4, F5)."""
    scene = _reasons_scene(case)
    document, column, pegs = scene["document"], scene["column"], scene["pegs"]
    raw = _cells(case, document, column, "raw")
    shown = _cells(case, document, column, "remapped")
    samples = [_samples(case, document, peg) for peg in pegs]
    exact = _move(*MOVE_ARGS)
    blocked = _plan(case, document, exact, limit=512)
    case.assertFalse(blocked["admissible"])
    reasons = {reason for curve in blocked["curves"] for reason in curve["reasons"]}
    case.assertTrue({"expression", "cycle", "time_remap"} <= reasons, reasons)
    case.assertTrue(all(c["treatment"] != "bake" for c in blocked["curves"]))
    layered = [curve for curve in blocked["curves"] if "layer" in curve]
    case.assertEqual([curve["layer"] for curve in layered], ["Breath"])
    refusal = case.write_params(document, dict(exact, plan_digest=blocked["plan_digest"]))
    case.handler_failure("storyboard.move_range", refusal, "timing_conflict")

    bake = _move(*MOVE_ARGS, timing="bake")
    plan = _plan(case, document, bake, limit=512)
    case.assertTrue(plan["admissible"])
    case.assertNotEqual(plan["plan_digest"], blocked["plan_digest"])
    baked = [curve for curve in plan["curves"] if curve["treatment"] == "bake"]
    case.assertTrue(all(c["sampled_range"] and c["loss"] for c in baked))
    case.assertTrue(any(c["loss"]["expression"] for c in baked))
    case.assertTrue(any(c["loss"]["cycle"] for c in baked))
    case.assertTrue(any(c["loss"]["time_remap"] for c in baked))
    applied = _apply(case, document, bake, plan)
    case.assertEqual(applied["curves_baked"], len(baked))
    order = _order(FRAMES, *MOVE_ARGS)
    case.assertEqual(_cells(case, document, column, "raw"), [raw[s] for s in order])
    case.assertEqual(_cells(case, document, column, "remapped"), [shown[s] for s in order])
    for peg, before in zip(pegs, samples, strict=True):
        _near(case, _samples(case, document, peg), [before[s] for s in order])

    back = _inverse(applied, "bake")
    _apply(case, document, back, _plan(case, document, back))
    case.assertEqual(_cells(case, document, column, "raw"), raw)
    case.assertEqual(_cells(case, document, column, "remapped"), shown)
    for peg, before in zip(pegs, samples, strict=True):
        _near(case, _samples(case, document, peg), before)


@acceptance_case(shared_worker=True)
def storyboard_move_refusals_change_nothing(case: NativeAcceptance) -> None:
    """A range outside the sheet, a locked column, a stale revision and a changed plan are
    refused by name and leave the document as it was; an in-place request changes nothing;
    the curve list pages under one digest (PRD-11 F1, F2)."""
    document, _level, column = _scene(case, ROWS12)
    # Two animated pegs: two curves, so a page of one has a next page.
    _peg(case, document, {0: 0, 11: 110})
    _peg(case, document, {0: 0, 11: 110})
    move = _move(*MOVE_ARGS)
    plan = _plan(case, document, move)
    for first, last, insertion in ((5, 2, 9), (0, 12, 3), (2, 4, 13)):
        params = case.write_params(document, _move(first, last, insertion))
        params.pop("operation_id")
        error = case.failure("storyboard.move_plan", params)
        case.assertEqual(error["code"], "invalid_params")
        case.assertEqual(error["details"]["reason"], "frame_range")
    stale = {"document_id": document, "expected_revision": "0", **move}
    case.assertEqual(case.failure("storyboard.move_plan", stale)["code"], "revision_conflict")
    wrong = case.write_params(document, dict(move, plan_digest="0" * 64))
    error = case.handler_failure("storyboard.move_range", wrong, "revision_conflict")
    case.assertEqual(error["details"]["scope"], "plan")
    case.assertEqual(error["details"]["plan_digest"], plan["plan_digest"])

    case.mutate("column.update", document, column_id=column, locked=True)
    locked = _plan(case, document, move)
    case.assertFalse(locked["admissible"])
    case.assertIn("locked_column", {item["kind"] for item in locked["blocking"]})
    refusal = case.write_params(document, dict(move, plan_digest=locked["plan_digest"]))
    error = case.handler_failure("storyboard.move_range", refusal, "locked")
    case.assertEqual(error["details"]["targets"][0]["column_id"], column)
    case.mutate("column.update", document, column_id=column, locked=False)

    idle = _move(2, 4, 3)
    idle_plan = _plan(case, document, idle)
    case.assertTrue(idle_plan["in_place"])
    revision = case.revisions[document]
    result = _apply(case, document, idle, idle_plan)
    case.assertEqual((result["changed"], case.revisions[document]), (False, revision))

    first = _plan(case, document, move, limit=1)
    case.assertEqual((len(first["curves"]), first["next_offset"]), (1, 1))
    last = _plan(case, document, move, offset=first["curve_count"], limit=1)
    case.assertEqual((last["curves"], last["next_offset"]), ([], None))
    case.assertEqual(first["plan_digest"], plan["plan_digest"])


@acceptance_case(shared_worker=True)
def storyboard_move_child_sheet_instance_moves_as_cells(case: NativeAcceptance) -> None:
    """A sub-xsheet instance column moves as cells of the root sheet; the definition's own
    sheet and its local time are not touched (PRD-11 F5)."""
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
        length=FRAMES,
        timing={"mode": "loop", "start_frame": 0},
    )
    instance = _column_id(case, document, "Loop")
    inspect = {"document_id": document, "level_id": definition}
    inside = case.success(
        "subxsheet.inspect", {**inspect, "expected_revision": case.revisions[document]}
    )["definition"]
    before = _cells(case, document, instance, "raw")
    move = _move(*MOVE_ARGS)
    plan = _plan(case, document, move)
    listed = {item["column_id"]: item for item in plan["columns"]}
    case.assertEqual((listed[instance]["kind"], listed[instance]["moves"]), ("cells", True))
    _apply(case, document, move, plan)
    order = _order(FRAMES, *MOVE_ARGS)
    case.assertEqual(_cells(case, document, instance, "raw"), [before[s] for s in order])
    after = case.success(
        "subxsheet.inspect", {**inspect, "expected_revision": case.revisions[document]}
    )["definition"]
    case.assertEqual(after, inside)
    validation = {"document_id": document, "expected_revision": case.revisions[document]}
    checks = case.success("scene.validate", validation)["items"]
    case.assertEqual([row for row in checks if row["severity"] == "error"], [])


@acceptance_case(shared_worker=True)
def storyboard_move_annotation_policy_is_required_and_followed(case: NativeAcceptance) -> None:
    """A move over sticky notes and cell marks needs `annotation_policy`; each kind follows its
    rows under `move_with_rows` and stays under `keep_rows`; the plan counts both; the result
    and the inverse agree (SCN-17 #3)."""
    document, _level, column = _scene(case, ROWS12)
    for row in (3, 10):
        _note(case, document, row)
    marks = [{"row": 4, "mark_id": 1}, {"row": 11, "mark_id": 2}]
    case.mutate("cell_mark.set", document, column_id=column, marks=marks)
    order = _order(FRAMES, *MOVE_ARGS)
    landing = order.index

    bare = _move(*MOVE_ARGS)
    error = case.failure(
        "storyboard.move_plan",
        {"document_id": document, "expected_revision": case.revisions[document], **bare},
    )
    case.assertEqual(error["code"], "invalid_params")
    case.assertEqual(error["details"]["reason"], "annotation_policy_required")
    case.assertEqual(error["details"]["notes_in_range"], 1)

    notes = _move(
        *MOVE_ARGS, annotation_policy={"notes": "move_with_rows", "cell_marks": "keep_rows"}
    )
    plan = _plan(case, document, notes)
    case.assertEqual(
        plan["annotations"],
        {"notes_in_range": 1, "cell_marks_in_range": 1, "notes_moved": 1, "cell_marks_moved": 0},
    )
    case.assertEqual(plan["annotation_policy"], notes["annotation_policy"])
    case.assertEqual(plan["tag_collisions"], [])
    applied = _apply(case, document, notes, plan)
    case.assertEqual(applied["counts"]["notes_moved"], 1)
    case.assertEqual(_note_rows(case, document), [landing(3), 10])
    read = {"document_id": document, "expected_revision": case.revisions[document]}
    shown = case.success("cell_mark.list", {**read, "start_row": 0, "length": FRAMES})
    case.assertEqual(shown["columns"][0]["marks"], marks)

    back = _inverse(applied)
    back["annotation_policy"] = notes["annotation_policy"]
    _apply(case, document, back, _plan(case, document, back))
    case.assertEqual(_note_rows(case, document), [3, 10])

    marked = _move(
        *MOVE_ARGS, annotation_policy={"notes": "keep_rows", "cell_marks": "move_with_rows"}
    )
    plan = _plan(case, document, marked)
    case.assertEqual(plan["annotations"]["cell_marks_moved"], 1)
    _apply(case, document, marked, plan)
    read = {"document_id": document, "expected_revision": case.revisions[document]}
    shown = case.success("cell_mark.list", {**read, "start_row": 0, "length": FRAMES})
    expected = [{"row": landing(4), "mark_id": 1}, {"row": 11, "mark_id": 2}]
    case.assertEqual(
        sorted(shown["columns"][0]["marks"], key=lambda m: m["row"]),
        sorted(expected, key=lambda m: m["row"]),
    )
    case.assertEqual(_note_rows(case, document), [3, 10])


def _gain_at(keys: list[dict[str, Any]], frame: int) -> float:
    """A constant or linear gain curve at an integer frame; the first value holds before it."""
    before = [key for key in keys if key["frame"] <= frame]
    if not before:
        return keys[0]["value"]
    key = before[-1]
    following = next((item for item in keys if item["frame"] > key["frame"]), None)
    if key["interpolation"] == "constant" or following is None:
        return key["value"]
    span = following["frame"] - key["frame"]
    return key["value"] + (frame - key["frame"]) / span * (following["value"] - key["value"])


@acceptance_case(shared_worker=True)
def storyboard_move_sound_gain_follows_rows(case: NativeAcceptance) -> None:
    """A sound column's gain curve is a `sound_gain` curve of the plan and, moved exactly, gives
    at every integer frame the gain the model reads at the row's source (PRD-11 #2)."""
    document, _level, _column = _scene(case, ROWS12)
    _clip(case, document, 0, 10)
    read = {"document_id": document, "expected_revision": case.revisions[document]}
    sound = case.success("audio.inspect", read)["columns"][0]["column_id"]
    keys = [
        {"frame": 0, "value": 0.2, "interpolation": "linear"},
        {"frame": 11, "value": 1.0, "interpolation": "linear"},
    ]
    case.mutate("audio.gain.set", document, column_id=sound, keys=keys)
    move = _move(*MOVE_ARGS, clips="split_at_cuts")
    plan = _plan(case, document, move)
    gains = [curve for curve in plan["curves"] if curve["owner"] == "sound_gain"]
    case.assertEqual(
        [(c["column_id"], c["channel"], c["treatment"]) for c in gains],
        [(sound, "volume", "exact")],
    )
    applied = _apply(case, document, move, plan)
    order = _order(FRAMES, *MOVE_ARGS)
    read = {"document_id": document, "expected_revision": case.revisions[document]}
    moved = case.success("audio.inspect", read)["columns"][0]["gain_keys"]
    for row in range(FRAMES):
        case.assertAlmostEqual(_gain_at(moved, row), _gain_at(keys, order[row]), delta=1e-6)
    back = _inverse(applied, clips="split_at_cuts")
    _apply(case, document, back, _plan(case, document, back))
    read = {"document_id": document, "expected_revision": case.revisions[document]}
    restored = case.success("audio.inspect", read)["columns"][0]["gain_keys"]
    for row in range(FRAMES):
        case.assertAlmostEqual(_gain_at(restored, row), _gain_at(keys, row), delta=1e-6)
