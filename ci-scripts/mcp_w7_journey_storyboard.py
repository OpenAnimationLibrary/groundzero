"""Step 2 of the W7 production journey: storyboard panels and a reviewed move of one section.

The section is frames 0 to 11 of the production scene: a vector column of four drawings with a
loop remap (so its raw and remapped cells differ), a peg keyed linearly and a peg driven by an
expression, two sticky notes, two cell marks, the click clip of step 1 (which crosses the cuts),
and two storyboard panels. `storyboard.move_plan` first names why an exact move is blocked; the
reviewed bake plan then applies with its digest, the returned `inverse` is applied, and the
original move is applied again. Each state is compared with the model of the move (rows cut out
and put back), at every frame, and the offline mix with the audio model.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import TYPE_CHECKING, Any

from mcp_audio_cases import _inspect
from mcp_remap_cases import RAW, _cells, _drawing, _expose, _remap
from mcp_storyboard_move_cases import (
    LOOP,
    MOVE_ARGS,
    _apply,
    _clip_rows,
    _inverse,
    _near,
    _order,
    _panel,
    _panels,
    _plan,
    _samples,
)
from mcp_storyboard_move_cases import _move as _move_request
from mcp_timeline_retime_cases import ROTATION, _note, _note_rows, _peg
from mcp_vector_base_cases import _add, _edit, _fill, _square, _style
from mcp_w7_journey_dialogue import MIXED_END, Dialogue, check_mix

if TYPE_CHECKING:
    from mcp_w7_journey_base import JourneyCase

ROWS = 12
CLICK_ROWS = 24
POLICY = {"notes": "move_with_rows", "cell_marks": "move_with_rows"}
MARKS = [{"row": 4, "mark_id": 1}, {"row": 11, "mark_id": 2}]
PANELS = ((3, "Moved"), (10, "Kept"))


@dataclass
class Section:
    """The handles and the plan of the section.

    Attributes:
        column: The remapped vector column.
        pegs: The linear peg and the expression peg.
        first_plan: The digest of the first reviewed plan (a stale digest from then on).
    """

    column: str
    pegs: list[str]
    first_plan: str = ""


def build(case: JourneyCase, document: str) -> Section:
    """The section's column, pegs, notes, marks and panels, and the loop remap."""
    level = case.mutate("level.create", document, name="Steps", format="vector")["level_id"]
    style = _style(case, document, level, {"r": 23, "g": 41, "b": 73, "a": 255})
    for number, x in zip((1, 2, 3, 4), (-5, -2, 1, 4), strict=True):
        target = {"level_id": level, "drawing_id": _drawing(number)}
        case.mutate("drawing.create", document, **target, format="vector")
        case.mutate("vector.edit", document, **_edit(target, [_add(_square(1.2, 0.25, (x, 0)))]))
        _fill(case, document, target, (x, 0), style)
    column = case.mutate("column.create", document, name="Steps")["column_id"]
    _expose(case, document, column, level, RAW)
    plain = _peg(case, document, {0: 0, 6: 60, 11: 110})
    clock = case.mutate("object.create", document, name="Clock", kind="pegbar")["object_id"]
    keys = [
        {
            "frame": 0,
            "interpolation": "expression",
            "expression": {"text": "frame*2", "unit": "degree"},
        },
        {"frame": 14, "value": 0, "interpolation": "linear"},
    ]
    case.mutate("animation.set_keys", document, object_id=clock, **ROTATION, keys=keys)
    for row in (3, 10):
        _note(case, document, row)
    case.mutate("cell_mark.set", document, column_id=column, marks=MARKS)
    for frame, caption in PANELS:
        _panel(case, document, frame, caption)
    _remap(case, document, column, LOOP)
    return Section(column, [plain, clock])


def _click_column(case: JourneyCase, dialogue: Dialogue) -> list[int | None]:
    """The source frame the click column plays at each of its 24 rows."""
    column = dialogue.columns["Clicks"]
    row = next(c for c in _inspect(case, dialogue.document)["columns"] if c["column_id"] == column)
    clips = [
        (c["timeline_start_frame"], c["source_start_frame"], c["frame_count"]) for c in row["clips"]
    ]
    return _clip_rows(sorted(clips), CLICK_ROWS)


def read_state(case: JourneyCase, dialogue: Dialogue, section: Section) -> dict[str, Any]:
    """Everything the move permutes, read as the model reads it."""
    document = dialogue.document
    shown = case.read("cell_mark.list", document, start_row=0, length=ROWS)
    return {
        "raw": _cells(case, document, section.column, "raw"),
        "remapped": _cells(case, document, section.column, "remapped"),
        "samples": [_samples(case, document, peg) for peg in section.pegs],
        "panels": _panels(case, document),
        "notes": sorted(_note_rows(case, document)),
        "marks": sorted(
            next(c for c in shown["columns"] if c["column_id"] == section.column)["marks"],
            key=lambda mark: mark["row"],
        ),
        "clicks": _click_column(case, dialogue),
    }


def expected_state(before: dict[str, Any], order: list[int]) -> dict[str, Any]:
    """The model of the move: each row's content comes from the row `order` names."""
    landing = order.index
    long_order = order + list(range(ROWS, CLICK_ROWS))
    return {
        "raw": [before["raw"][s] for s in order],
        "remapped": [before["remapped"][s] for s in order],
        "samples": [[row[s] for s in order] for row in before["samples"]],
        "panels": [(landing(3), "Moved"), (10, "Kept")],
        "notes": sorted([landing(3), landing(10)]),
        "marks": sorted(
            [{"row": landing(4), "mark_id": 1}, {"row": landing(11), "mark_id": 2}],
            key=lambda mark: mark["row"],
        ),
        "clicks": [before["clicks"][s] for s in long_order],
    }


def check_state(case: JourneyCase, actual: dict[str, Any], wanted: dict[str, Any]) -> None:
    """Every part of the state equals the model's (sampled curves within 1e-6)."""
    for name in ("raw", "remapped", "panels", "notes", "marks", "clicks"):
        case.assertEqual(actual[name], wanted[name], name)
    for got, want in zip(actual["samples"], wanted["samples"], strict=True):
        _near(case, got, want)


def move(
    case: JourneyCase, dialogue: Dialogue, section: Section
) -> tuple[dict[str, Any], dict[str, Any], dict[str, Any]]:
    """Plan the exact move, see why it is blocked, apply the reviewed bake, return the pieces."""
    document = dialogue.document
    exact = _move_request(*MOVE_ARGS, clips="split_at_cuts", annotation_policy=POLICY)
    blocked = _plan(case, document, exact, limit=512)
    case.assertFalse(blocked["admissible"])
    reasons = {reason for curve in blocked["curves"] for reason in curve["reasons"]}
    case.assertTrue({"expression", "time_remap"} <= reasons, reasons)
    refusal = case.write_params(document, dict(exact, plan_digest=blocked["plan_digest"]))
    case.handler_failure("storyboard.move_range", refusal, "timing_conflict")
    bake = _move_request(*MOVE_ARGS, timing="bake", clips="split_at_cuts", annotation_policy=POLICY)
    plan = _plan(case, document, bake, limit=512)
    case.assertTrue(plan["admissible"])
    baked = [curve for curve in plan["curves"] if curve["treatment"] == "bake"]
    case.assertTrue(baked and all(c["sampled_range"] and c["loss"] for c in baked))
    case.assertEqual(sorted(item["cut_frame"] for item in plan["clip_splits"]), [2, 5, 9])
    case.assertEqual(plan["annotations"]["notes_moved"], 1)
    section.first_plan = plan["plan_digest"]
    applied = _apply(case, document, bake, plan)
    case.assertEqual(applied["curves_baked"], len(baked))
    return bake, plan, applied


def run(case: JourneyCase, dialogue: Dialogue) -> tuple[Section, list[str]]:
    """Step 2: build the section, move it (reviewed bake), apply the inverse, apply it again."""
    document = dialogue.document
    section = build(case, document)
    before = read_state(case, dialogue, section)
    case.assertEqual(before["clicks"][:ROWS], list(range(ROWS)))
    order = _order(ROWS, *MOVE_ARGS)
    bake, _digest_plan, applied = move(case, dialogue, section)
    moved = expected_state(before, order)
    check_state(case, read_state(case, dialogue, section), moved)
    proved = [
        "the exact move is blocked with the reasons expression and time_remap (timing_conflict); "
        "the reviewed bake applies with its digest and every frame equals the model of the move",
        "panels, notes, cell marks and the split click clip follow their rows",
    ]
    proved.append(check_mix(case, dialogue, 0, MIXED_END))
    back = _inverse(applied, "bake", "split_at_cuts")
    back["annotation_policy"] = POLICY
    _apply(case, document, back, _plan(case, document, back, limit=512))
    check_state(case, read_state(case, dialogue, section), before)
    proved.append("the returned inverse restores every row, curve sample, panel and clip row")
    again = _plan(case, document, bake, limit=512)
    case.assertTrue(again["admissible"])
    case.assertNotEqual(again["plan_digest"], section.first_plan)
    _apply(case, document, bake, again)
    check_state(case, read_state(case, dialogue, section), moved)
    proved.append("applying the move again (a fresh plan) gives the first moved state")
    proved.append(check_mix(case, dialogue, 0, MIXED_END))
    return section, proved


def stale_digest_refusal(case: JourneyCase, dialogue: Dialogue, section: Section) -> str:
    """The first plan's digest no longer matches: `revision_conflict`, scope `plan`."""
    bake = _move_request(*MOVE_ARGS, timing="bake", clips="split_at_cuts", annotation_policy=POLICY)
    stale = case.write_params(dialogue.document, dict(bake, plan_digest=section.first_plan))
    error = case.handler_failure("storyboard.move_range", stale, "revision_conflict")
    case.assertEqual(error["details"]["scope"], "plan")
    return "storyboard.move_range with a stale plan digest is revision_conflict (scope plan)"
