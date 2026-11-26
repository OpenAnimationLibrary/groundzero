"""Storyboard interval moves over the tracks the first move cases leave out (contract w7-audio
AU-7): effect parameter and Plastic vertex curves, pinned ranges and panel colour and notes, the
two plan budgets, and sound at a fractional frame rate that is not the source's.

Each case reads the plan, applies it and compares the result with the row model of
`mcp_storyboard_move_cases`, which cuts the block out of a list of rows and puts it back.
"""

from __future__ import annotations

from typing import TYPE_CHECKING, Any

from mcp_audio_cases import _assert_mix, _mixdown
from mcp_audio_model import Clip, Column, Source, offline_mix, tone, wav_file
from mcp_case import acceptance_case
from mcp_plastic_cases import ARM, _bar_column, _mesh
from mcp_remap_cases import _scene
from mcp_rig_cases import _parent, _read
from mcp_storyboard_move_cases import (
    FRAMES,
    MOVE_ARGS,
    ROWS12,
    SAMPLE_FRAMES,
    _apply,
    _clip_rows,
    _clips,
    _inverse,
    _move,
    _near,
    _order,
    _plan,
)
from mcp_timeline_retime_cases import ROTATION, _peg

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

ONE = {"number": 1, "suffix": ""}
BLUR = {"channel": "value", "unit": "native_fxLength"}
TIP = {"plastic_vertex": "Tip", "channel": "vertex_distance", "unit": "inch"}
BUDGET_LIMIT = 2_000_000
LAST_ROW = 999_999
FRACTIONAL_RATE = 23.976


def _linear(*points: tuple[int, float]) -> list[dict[str, Any]]:
    return [{"frame": frame, "value": value, "interpolation": "linear"} for frame, value in points]


def _effect_values(case: NativeAcceptance, document: str, effect: str) -> list[float]:
    params = {"document_id": document, "fx_id": effect, **BLUR, "frames": SAMPLE_FRAMES}
    return [item["value"] for item in case.success("animation.sample", params)["values"]]


@acceptance_case(shared_worker=True)
def storyboard_move_follows_effect_parameter_curves(case: NativeAcceptance) -> None:
    """An effect's parameter curve is an `fx_parameter` curve of the plan, moves exactly with the
    rows to the values of the row model at every integer frame, and the inverse restores it
    (PRD-11 #2)."""
    document, _level, _column = _scene(case, ROWS12)
    effect = case.mutate("fx.create", document, type="STD_blurFx", name="Blur")["fx_id"]
    keys = _linear((0, 2), (6, 9), (11, 13))
    case.mutate("animation.set_keys", document, fx_id=effect, **BLUR, keys=keys)
    before = _effect_values(case, document, effect)
    move = _move(*MOVE_ARGS)
    plan = _plan(case, document, move)
    case.assertTrue(plan["admissible"])
    [curve] = [item for item in plan["curves"] if item["owner"] == "fx_parameter"]
    case.assertEqual(
        (curve["fx_id"], curve["channel"], curve["treatment"], curve["reasons"]),
        (effect, "value", "exact", []),
    )
    applied = _apply(case, document, move, plan)
    order = _order(FRAMES, *MOVE_ARGS)
    _near(case, _effect_values(case, document, effect), [before[row] for row in order])
    back = _inverse(applied)
    _apply(case, document, back, _plan(case, document, back))
    _near(case, _effect_values(case, document, effect), before)


def _plastic_values(case: NativeAcceptance, document: str, column: str) -> list[float]:
    params = {"document_id": document, "column_id": column, **TIP, "frames": SAMPLE_FRAMES}
    return [item["value"] for item in case.success("animation.sample", params)["values"]]


@acceptance_case
def storyboard_move_follows_plastic_vertex_curves(case: NativeAcceptance) -> None:
    """A Plastic vertex curve is an `other_native` curve of the plan on the mesh column's object,
    moves exactly with the rows to the values of the row model at every integer frame, and the
    inverse restores it (PRD-11 #2)."""
    document = case.create("Plastic move")
    bar = _bar_column(case, document, rows=FRAMES)
    column = _mesh(case, document, bar["column"])["mesh_column_id"]
    case.mutate("plastic.skeleton.create", document, column_id=column, skeleton_id=1, vertices=ARM)
    keys = _linear((0, 0), (6, 0.05), (11, 0.02))
    case.mutate("animation.set_keys", document, column_id=column, **TIP, keys=keys)
    before = _plastic_values(case, document, column)
    move = _move(*MOVE_ARGS)
    plan = _plan(case, document, move)
    case.assertTrue(plan["admissible"], plan["blocking"])
    objects = case.success("scene.summary", {"document_id": document})["columns"]
    mesh_object = next(item["object_id"] for item in objects if item["column_id"] == column)
    plastic = [item for item in plan["curves"] if item["owner"] == "other_native"]
    case.assertTrue(plastic, plan["curves"])
    for curve in plastic:
        case.assertEqual(
            (curve["object_id"], curve["channel"], curve["treatment"]),
            (mesh_object, "plastic", "exact"),
        )
    applied = _apply(case, document, move, plan)
    order = _order(FRAMES, *MOVE_ARGS)
    _near(case, _plastic_values(case, document, column), [before[row] for row in order])
    back = _inverse(applied)
    _apply(case, document, back, _plan(case, document, back))
    _near(case, _plastic_values(case, document, column), before)


def _leg_column(
    case: NativeAcceptance, document: str, level: str, name: str, parent: str | None
) -> dict[str, Any]:
    column = case.mutate("column.create", document, name=name)
    case.mutate(
        "column.expose",
        document,
        column_id=column["column_id"],
        level_id=level,
        drawing_id=ONE,
        start_frame=0,
        length=FRAMES,
    )
    if parent is not None:
        _parent(case, document, column["object_id"], parent)
    return column


def _pinned_ranges(case: NativeAcceptance, document: str, column: str) -> dict[str, list]:
    skeleton = _read(case, "rig.skeleton.inspect", document, column_id=column, frame=0)
    return {bone["column_id"]: bone["pinned_ranges"] for bone in skeleton["bones"]}


def _tags(case: NativeAcceptance, document: str) -> list[tuple[Any, ...]]:
    params = {"document_id": document, "expected_revision": case.revisions[document]}
    panels = case.success("storyboard.panels", params)["panels"]
    return [(p["panel_frame"], p["caption"], p["color"], p["notes"]) for p in panels]


def _tag(case: NativeAcceptance, document: str, frame: int, caption: str, notes: str) -> tuple:
    color = {"r": 200 - frame, "g": 10 + frame, "b": 30}
    case.mutate(
        "storyboard.panel.create",
        document,
        panel_frame=frame,
        caption=caption,
        notes=notes,
        color=color,
    )
    return (frame, caption, color, notes)


@acceptance_case(shared_worker=True)
def storyboard_move_follows_pinned_ranges_and_keeps_tag_colour_and_notes(
    case: NativeAcceptance,
) -> None:
    """A pinned range follows its rows (the part of it inside the block lands where the rows
    land), a moved panel keeps its colour and its multi-line notes and no panel collides, and
    the inverse restores the ranges and the panels (PRD-11 #2, SCN-08 #3, SCN-17 #3)."""
    document, level, _column = _scene(case, ROWS12)
    hip = _leg_column(case, document, level, "Hip", None)
    knee = _leg_column(case, document, level, "Knee", hip["object_id"])
    ankle = _leg_column(case, document, level, "Ankle", knee["object_id"])
    pinned = case.mutate(
        "rig.pin.set",
        document,
        column_id=ankle["column_id"],
        frame=5,
        new_key_interpolation="linear",
    )
    case.assertEqual(pinned["range"], {"first": 5, "last": 1000000})
    moved = _tag(case, document, 3, "Moved", "Line one\nLine two")
    kept = _tag(case, document, 10, "Kept", "Stays")
    watched = ankle["column_id"]
    start = {"start_frame": 5, "end_frame": 1000000}
    case.assertEqual(_pinned_ranges(case, document, watched)[watched], [start])
    move = _move(*MOVE_ARGS)
    plan = _plan(case, document, move)
    case.assertTrue(plan["admissible"], plan["blocking"])
    case.assertEqual(plan["tag_collisions"], [])
    case.assertEqual(plan["panels"], [{"from_frame": 3, "to_frame": 7, "caption": "Moved"}])
    applied = _apply(case, document, move, plan)
    ranges = _pinned_ranges(case, document, watched)
    case.assertEqual(
        ranges[watched], [{"start_frame": 2, "end_frame": 5}, dict(start, start_frame=9)]
    )
    case.assertEqual(
        [ranges[hip["column_id"]], ranges[knee["column_id"]]],
        [[], []],
    )
    case.assertEqual(_tags(case, document), [(7, *moved[1:]), kept])
    back = _inverse(applied)
    _apply(case, document, back, _plan(case, document, back))
    case.assertEqual(_pinned_ranges(case, document, watched)[watched], [start])
    case.assertEqual(_tags(case, document), [moved, kept])


def _far_column(case: NativeAcceptance, document: str) -> None:
    level = case.mutate("level.create", document, name="Ink", format="vector")["level_id"]
    case.mutate("drawing.create", document, level_id=level, drawing_id=ONE, format="vector")
    column = case.mutate("column.create", document, name="Far")["column_id"]
    case.mutate(
        "column.expose",
        document,
        column_id=column,
        level_id=level,
        drawing_id=ONE,
        start_frame=LAST_ROW,
        length=1,
    )


def _refuse_over_budget(
    case: NativeAcceptance, document: str, move: dict[str, Any], limit: str
) -> dict[str, Any]:
    plan = _plan(case, document, move)
    case.assertFalse(plan["admissible"])
    case.assertEqual([item["kind"] for item in plan["blocking"]], [limit])
    params = case.write_params(document, dict(move, plan_digest=plan["plan_digest"]))
    error = case.handler_failure("storyboard.move_range", params, "resource_limit")
    case.assertEqual(error["details"]["limit"], limit)
    return plan["budgets"]


@acceptance_case
def storyboard_move_budgets_block_before_any_change(case: NativeAcceptance) -> None:
    """A plan that would bake more than two million samples, or snapshot more than two million
    exposures, is not admissible and its move is a `resource_limit` that names the budget and
    changes nothing (PRD-11 F6)."""
    document = case.create("Budgets")
    _far_column(case, document)
    for _ in range(3):
        peg = _peg(case, document, {0: 0, 4: 40, 8: 0})
        case.mutate("animation.set_cycle", document, object_id=peg, **ROTATION, enabled=True)
    baked = _move(0, LAST_ROW // 2, LAST_ROW + 1, timing="bake")
    budgets = _refuse_over_budget(case, document, baked, "sample_budget")
    case.assertEqual(
        (budgets["bake_samples"], budgets["bake_samples_limit"]),
        (3 * (LAST_ROW + 1), BUDGET_LIMIT),
    )
    for name in ("Second", "Third"):
        case.mutate("column.create", document, name=name)
    exact = _move(0, LAST_ROW // 2, LAST_ROW + 1)
    budgets = _refuse_over_budget(case, document, exact, "snapshot_budget")
    case.assertEqual(
        (budgets["snapshots"], budgets["snapshots_limit"]),
        (3 * (LAST_ROW + 1), BUDGET_LIMIT),
    )


def _model_clips(source: Source, rows: list[int | None]) -> list[Clip]:
    """The clips that show source frame `rows[row]` at each row, with runs joined."""
    clips: list[Clip] = []
    for row, frame in enumerate(rows):
        if frame is None:
            continue
        last = clips[-1] if clips else None
        if last and last.timeline + last.count == row and last.start + last.count == frame:
            last.count += 1
        else:
            clips.append(Clip(source, row, frame, 1))
    return clips


@acceptance_case(shared_worker=True)
def storyboard_move_sound_at_a_fractional_rate_mixes_as_the_row_model(
    case: NativeAcceptance,
) -> None:
    """At 23.976 frames a second a 44.1 kHz clip split by a move keeps its source offsets: its
    rows equal the row model and the mixdown equals the independent mix of the model's clips,
    before the move, after it and after its inverse (SCN-08 F5)."""
    document, _level, _column = _scene(case, ROWS12)
    case.mutate("scene.settings", document, frame_rate=FRACTIONAL_RATE)
    source = tone(44100, "pcm_s16", 44100, step=127)
    path = case.inputs / "fractional-rate.wav"
    path.write_bytes(wav_file(source))
    level = case.mutate("audio.import", document, path=str(path), name="Line")["source"]
    sound = case.mutate("audio.column.create", document, name="Line", volume_permille=1000)
    placement = {"timeline_start_frame": 0, "source_start_frame": 0, "frame_count": 10}
    case.mutate(
        "audio.clip.place",
        document,
        column_id=sound["column"]["column_id"],
        level_id=level["level_id"],
        placement=placement,
        overlap_policy="reject",
    )
    rows = _clip_rows(_clips(case, document), FRAMES)
    end = FRAMES - 1
    whole = offline_mix([Column(_model_clips(source, rows), 1000)], 0, end, FRACTIONAL_RATE)
    _assert_mix(case, _mixdown(case, document, 0, end), whole)
    move = _move(*MOVE_ARGS, clips="split_at_cuts")
    applied = _apply(case, document, move, _plan(case, document, move))
    moved_rows = [rows[row] for row in _order(FRAMES, *MOVE_ARGS)]
    case.assertEqual(_clip_rows(_clips(case, document), FRAMES), moved_rows)
    expected = offline_mix(
        [Column(_model_clips(source, moved_rows), 1000)], 0, end, FRACTIONAL_RATE
    )
    _assert_mix(case, _mixdown(case, document, 0, end), expected)
    back = _inverse(applied, clips="split_at_cuts")
    _apply(case, document, back, _plan(case, document, back))
    case.assertEqual(_clip_rows(_clips(case, document), FRAMES), rows)
    _assert_mix(case, _mixdown(case, document, 0, end), whole)
