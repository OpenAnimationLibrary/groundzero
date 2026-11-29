"""Qualify the deformer FX profile and the deformer tools on the worker (contract w6-deformers).

The deformer effects are fx.* nodes (DA-7); the `deformers` toolset reads a column's chain and
its per-frame render mode (DA-2), reads and writes the Deformer Stack's painted weights as a
typed grid in inches (DA-3, probe P9), and bakes a live vector deformation into drawings under
the consequence protocol (DA-4 to DA-6, probe P8).
"""

from __future__ import annotations

import base64
import json
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_fx_authoring_cases import presets_cover_native_types
from mcp_gradient_cases import _batch_matches
from mcp_native_oracle import compare_files

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DEFORMER_TYPES = (
    "STD_envelopeDeformerFx",
    "STD_envelopeDeformerPlusFx",
    "STD_curveDeformerFx",
    "STD_freeFormDeformerFx",
    "STD_boneDeformerFx",
    "STD_shapeAwareDeformerFx",
    "STD_deformerStackFx",
)
# The envelope's rest points (envelopedeformerfx.cpp: a square of half side 200).
ENVELOPE = [(-200, -200), (0, -200), (200, -200), (200, 0), (200, 200), (0, 200), (-200, 200)]
ENVELOPE.append((-200, 0))
FIRST = {"number": 1, "suffix": ""}
SECOND = {"number": 2, "suffix": ""}


@acceptance_case
def deformer_presets_render_copy_and_reopen(case: NativeAcceptance) -> None:
    """Warp the raster artwork with four deformer types, copy each by preset and reopen."""
    presets_cover_native_types(case, DEFORMER_TYPES[:4])


@acceptance_case
def deformer_stack_presets_render_copy_and_reopen(case: NativeAcceptance) -> None:
    """Warp the raster artwork with bone, shape-aware and stack deformers; copy and reopen."""
    presets_cover_native_types(case, DEFORMER_TYPES[4:])


def _square(half: float, x: float = 0) -> list[dict[str, float]]:
    corners = [(-1, -1), (0, -1), (1, -1), (1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1)]
    return [{"x": x + dx * half, "y": dy * half, "thickness": 0.5} for dx, dy in corners]


def _drawing(
    case: NativeAcceptance, document: str, level: str, drawing: dict, half: float, x: float = 0
) -> None:
    target = {"level_id": level, "drawing_id": drawing}
    case.mutate("drawing.create", document, **target, format="vector")
    edit = {"action": "add", "style_id": 1, "closed": True, "points": _square(half, x)}
    case.mutate(
        "vector.edit",
        document,
        **target,
        coordinate_space="drawing_native",
        sharing="all_exposures",
        edits=[edit],
    )


def _column_fx(case: NativeAcceptance, document: str, column: str) -> str:
    graph = case.success("fx.graph", {"document_id": document})
    return next(node["fx_id"] for node in graph["effects"] if node.get("column_id") == column)


def _vector_column(
    case: NativeAcceptance, document: str, exposures: list[tuple[dict, int, int]]
) -> dict[str, str]:
    """A vector level whose drawings are squares, exposed as (drawing, start, length) runs."""
    level = case.mutate("level.create", document, name="Shapes", format="vector")["level_id"]
    for drawing in {(d["number"], d["suffix"]) for d, _start, _length in exposures}:
        _drawing(case, document, level, {"number": drawing[0], "suffix": drawing[1]}, 5)
    column = case.mutate("column.create", document, name="Shapes")["column_id"]
    for drawing, start, length in exposures:
        case.mutate(
            "column.expose",
            document,
            column_id=column,
            level_id=level,
            drawing_id=drawing,
            start_frame=start,
            length=length,
        )
    return {"level": level, "column": column, "fx": _column_fx(case, document, column)}


def _envelope(case: NativeAcceptance, document: str, shift: float, strokes: bool = True) -> str:
    """An envelope deformer whose deformed points are its rest points moved by shift in x."""
    effect = case.mutate("fx.create", document, type="STD_envelopeDeformerFx")["fx_id"]
    case.mutate(
        "fx.parameter.set", document, fx_id=effect, parameter="deformStrokes", value=strokes
    )
    for index, (x, y) in enumerate(ENVELOPE, start=1):
        case.mutate(
            "fx.parameter.set",
            document,
            fx_id=effect,
            parameter=f"point{index}",
            value=[x + shift, y],
        )
    return effect


def _keyed_envelope(case: NativeAcceptance, document: str, shifts: dict[int, float]) -> str:
    """An envelope deformer with Deform Strokes on whose shift is keyed per frame."""
    effect = case.mutate("fx.create", document, type="STD_envelopeDeformerFx")["fx_id"]
    case.mutate("fx.parameter.set", document, fx_id=effect, parameter="deformStrokes", value=True)
    for index, (x, y) in enumerate(ENVELOPE, start=1):
        for frame, shift in shifts.items():
            case.mutate(
                "fx.parameter.set_key",
                document,
                fx_id=effect,
                parameter=f"point{index}",
                frame=frame,
                value=[x + shift, y],
            )
    return effect


def _keyed_free_form(case: NativeAcceptance, document: str, shifts: dict[int, float]) -> str:
    """A free-form deformer with Deform Strokes on whose rest lattice is keyed shift to the left
    of its deformed one, so it translates by shift: deform() is a direct evaluation, so the
    deformed points are exact."""
    effect = case.mutate("fx.create", document, type="STD_freeFormDeformerFx")["fx_id"]
    case.mutate("fx.parameter.set", document, fx_id=effect, parameter="deformStrokes", value=True)
    for frame, shift in shifts.items():
        case.mutate(
            "fx.parameter.set_key",
            document,
            fx_id=effect,
            parameter="center",
            frame=frame,
            value=[-shift, 0],
        )
    return effect


def _chain(case: NativeAcceptance, document: str, source: str, effects: list[str]) -> None:
    """Feed source through effects in order; only the last one is rendered by the xsheet."""
    previous = source
    for effect in effects:
        case.mutate("fx.connect", document, fx_id=effect, port="Source", source_fx_id=previous)
        case.mutate("fx.terminal.set", document, fx_id=previous, enabled=False)
        previous = effect
    case.mutate("fx.terminal.set", document, fx_id=previous, enabled=True)


def _inspect(case: NativeAcceptance, document: str, column: str, frames: list[int]) -> dict:
    params = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        "column_id": column,
        "frames": frames,
    }
    return case.success("deformer.chain.inspect", params)


def _modes(result: dict[str, Any]) -> list[tuple[str, str]]:
    return [(row["mode"], row["reason"]) for row in result["render_modes"]]


def _refused(
    case: NativeAcceptance, document: str, method: str, code: str, reason: str | None, **params
) -> dict[str, Any]:
    revision = case.revisions[document]
    error = case.failure(method, case.write_params(document, params))
    case.assertEqual(error["code"], code, error)
    if reason is not None:
        case.assertEqual(error["details"].get("reason"), reason, error)
    summary = case.success("scene.summary", {"document_id": document})
    case.assertEqual(summary["revision"], revision)
    return error


def _reopen(case: NativeAcceptance, document: str, name: str) -> str:
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / name))
    case.mutate("scene.discard", document)
    opened = case.mutate("scene.open", None, path=saved["package_directory"])
    return opened["document_id"]


def _column_named(case: NativeAcceptance, document: str, name: str) -> str:
    columns = case.success("scene.summary", {"document_id": document})["columns"]
    return next(column["column_id"] for column in columns if column["name"] == name)


@acceptance_case
def deformer_graph_through_fx_tools(case: NativeAcceptance) -> None:
    """Build, reorder, bypass and remove a deformer chain with fx.* tools; reopen keeps it."""
    document = case.create("Deformer graph")
    shapes = _vector_column(case, document, [(FIRST, 0, 4)])
    envelope = _envelope(case, document, 4)
    stack = case.mutate("fx.create", document, type="STD_deformerStackFx")["fx_id"]
    case.mutate("fx.parameter.set", document, fx_id=stack, parameter="deformStrokes", value=True)
    _chain(case, document, shapes["fx"], [envelope, stack])
    chain = _inspect(case, document, shapes["column"], [0])
    case.assertEqual([link["fx_id"] for link in chain["chain"]], [envelope, stack])
    case.assertEqual(_modes(chain), [("live_vector", "qualified")])
    case.assertFalse(chain["branched"])
    case.assertFalse(chain["time_remap_active"])
    case.assertEqual(chain["render_modes"][0]["drawing_id"], FIRST)
    # Reorder: the stack takes the column, the envelope takes the stack.
    case.mutate("fx.connect", document, fx_id=stack, port="Source", source_fx_id=shapes["fx"])
    case.mutate("fx.connect", document, fx_id=envelope, port="Source", source_fx_id=stack)
    case.mutate("fx.terminal.set", document, fx_id=stack, enabled=False)
    case.mutate("fx.terminal.set", document, fx_id=envelope, enabled=True)
    chain = _inspect(case, document, shapes["column"], [0])
    case.assertEqual([link["fx_id"] for link in chain["chain"]], [stack, envelope])
    case.mutate("fx.enabled.set", document, fx_id=envelope, enabled=False)
    chain = _inspect(case, document, shapes["column"], [0])
    case.assertEqual([link["enabled"] for link in chain["chain"]], [True, False])
    case.assertEqual(_modes(chain), [("no_active_deformer", "rest_equals_deformed")])
    case.mutate("fx.enabled.set", document, fx_id=envelope, enabled=True)
    restored = _reopen(case, document, "deformer-graph")
    column = _column_named(case, restored, "Shapes")
    chain = _inspect(case, restored, column, [0])
    case.assertEqual(
        [link["type"] for link in chain["chain"]], ["STD_deformerStackFx", "STD_envelopeDeformerFx"]
    )
    case.assertEqual(_modes(chain), [("live_vector", "qualified")])
    case.mutate("fx.delete", restored, fx_id=chain["chain"][0]["fx_id"])
    case.assertEqual(len(_inspect(case, restored, column, [0])["chain"]), 0)


@acceptance_case
def chain_modes_per_frame_with_reasons(case: NativeAcceptance) -> None:
    """Each frame says whether strokes deform live or the image is warped, and why."""
    document = case.create("Deformer modes")
    shapes = _vector_column(case, document, [(FIRST, 0, 2), (SECOND, 3, 2)])
    keyed = _keyed_envelope(case, document, {0: 0, 1: 4})
    _chain(case, document, shapes["fx"], [keyed])
    result = _inspect(case, document, shapes["column"], [0, 1, 2, 3])
    case.assertEqual(
        _modes(result),
        [
            ("no_active_deformer", "rest_equals_deformed"),
            ("live_vector", "qualified"),
            ("no_active_deformer", "empty_cell"),
            ("live_vector", "qualified"),
        ],
    )
    case.assertEqual([row["drawing_id"] for row in result["render_modes"]][2:], [None, SECOND])
    case.mutate("fx.parameter.set", document, fx_id=keyed, parameter="deformStrokes", value=False)
    case.assertEqual(
        _modes(_inspect(case, document, shapes["column"], [1])),
        [("raster_warp", "deform_strokes_off")],
    )
    # A strokes-off deformer at rest before a deforming one still breaks the stroke path.
    second = _envelope(case, document, 4)
    _chain(case, document, shapes["fx"], [keyed, second])
    case.assertEqual(
        _modes(_inspect(case, document, shapes["column"], [0])),
        [("raster_warp", "intervening_deformer_strokes_off")],
    )
    case.mutate("fx.delete", document, fx_id=keyed)
    blur = case.mutate("fx.create", document, type="STD_blurFx")["fx_id"]
    _chain(case, document, shapes["fx"], [blur, second])
    case.assertEqual(
        _modes(_inspect(case, document, shapes["column"], [1])), [("raster_warp", "intervening_fx")]
    )
    case.mutate("fx.enabled.set", document, fx_id=blur, enabled=False)
    case.assertEqual(
        _modes(_inspect(case, document, shapes["column"], [1])), [("live_vector", "qualified")]
    )
    case.mutate("fx.terminal.set", document, fx_id=shapes["fx"], enabled=True)
    case.assertTrue(_inspect(case, document, shapes["column"], [1])["branched"])
    _raster_column_is_warped(case, document, second)


def _raster_column_is_warped(case: NativeAcceptance, document: str, effect: str) -> None:
    level = case.mutate("level.import", document, path=str(case.fixture), name="Raster", dpi=120)
    column = case.mutate("column.create", document, name="Raster")["column_id"]
    case.mutate(
        "column.expose",
        document,
        column_id=column,
        level_id=level["level_id"],
        drawing_id=FIRST,
        start_frame=0,
        length=2,
    )
    source = _column_fx(case, document, column)
    _chain(case, document, source, [effect])
    case.assertEqual(
        _modes(_inspect(case, document, column, [0])), [("raster_warp", "non_vector_drawing")]
    )
    _refused(
        case,
        document,
        "deformer.bake",
        "unsupported_level",
        "non_vector_drawing",
        **_bake_args(column, 0, 1, {"kind": "new_drawings", "first_number": 50}),
    )
    case.assertEqual(
        case.failure("deformer.chain.inspect", {"document_id": document})["code"],
        case.schema_code(),
    )


def _bake_args(column: str, start: int, end: int, output: dict, **extra: Any) -> dict[str, Any]:
    return {
        "column_id": column,
        "start_row": start,
        "end_row": end,
        "exposure_policy": "first_row_per_drawing",
        "output": output,
        "fx_policy": "disable_baked_deformers",
        "fold_policy": "reject",
        **extra,
    }


def _worker_png(case: NativeAcceptance, document: str, frame: int, folder: Path) -> Path:
    job = case.mutate(
        "render.submit",
        document,
        start_frame=frame,
        end_frame=frame,
        step=1,
        width=32,
        height=32,
    )["job_id"]
    case.assertEqual(case.wait_job(job)["status"], "completed")
    artifact = case.success("job.result", {"job_id": job})["artifacts"][0]
    image = case.success("artifact.read", {"artifact_id": artifact["artifact_id"]})
    folder.mkdir(parents=True)
    path = folder / f"frame.{frame + 1:04d}.png"
    path.write_bytes(base64.b64decode(image["image"]["data"], validate=True))
    return path


@acceptance_case
def bake_new_drawings_equals_live_render(case: NativeAcceptance) -> None:
    """Probe P8: a baked drawing holds the live deformation of its row exactly and renders, in
    the worker and tcomposer, as the same shape drawn directly; the report names rows, shared
    uses and digests that survive reopen."""
    document = case.create("Deformer bake")
    shapes = _vector_column(case, document, [(FIRST, 0, 2), (SECOND, 2, 2)])
    keyed = _keyed_free_form(case, document, {0: 3, 3: 9})
    _chain(case, document, shapes["fx"], [keyed])
    for row in (0, 2):
        live = _worker_png(case, document, row, case.directory / f"live-{row}")
        _batch_matches(case, document, live, f"live-batch-{row}", row)
    args = _bake_args(shapes["column"], 0, 3, {"kind": "new_drawings", "first_number": 101})
    plan = case.mutate("deformer.bake", document, **args, dry_run=True)
    case.assertTrue(plan["dry_run"])
    case.assertEqual(plan["losses"], [])
    case.assertEqual(plan["disabled_fx"], [keyed])
    rows = [(row["source"], row["output"], row["row_used"]) for row in plan["drawings"]]
    case.assertEqual(
        rows,
        [(FIRST, {"number": 101, "suffix": ""}, 0), (SECOND, {"number": 102, "suffix": ""}, 2)],
    )
    case.assertEqual(
        plan["drawings"][0]["other_exposures"], [{"column_id": shapes["column"], "row": 1}]
    )
    baked = case.mutate("deformer.bake", document, **args, plan_digest=plan["plan_digest"])
    case.assertFalse(baked["dry_run"])
    case.assertEqual(baked["drawings"], plan["drawings"])
    case.assertIsNotNone(baked["graph_delta"])
    chain = _inspect(case, document, shapes["column"], [0, 2])
    case.assertEqual([link["enabled"] for link in chain["chain"]], [False])
    case.assertEqual([row["drawing_id"]["number"] for row in chain["render_modes"]], [101, 102])
    for row, shift in ((0, 3), (2, 7)):
        number = 101 if row == 0 else 102
        _require_translated(case, document, shapes["level"], number, shift)
        rendered = _worker_png(case, document, row, case.directory / f"baked-{row}")
        reference = _reference_png(case, shift, f"reference-{row}")
        difference = compare_files(reference, rendered)
        case.assertTrue(difference.equal, (row, difference.problems))
        _batch_matches(case, document, rendered, f"baked-batch-{row}", row)
    restored = _reopen(case, document, "deformer-baked")
    levels = case.success("scene.summary", {"document_id": restored})["levels"]
    level_id = next(row["level_id"] for row in levels if row["name"] == "Shapes")
    for drawing in baked["drawings"]:
        params = {"document_id": restored, "level_id": level_id, "drawing_id": drawing["output"]}
        inspected = case.success("drawing.inspect", params)
        case.assertEqual(inspected["content_digest"], drawing["content_digest"])


@acceptance_case
def live_deformed_render_equals_the_stored_shape(case: NativeAcceptance) -> None:
    """Probe P8 (BUGS W6D-2): a drawing deformed live renders, in the worker and tcomposer, as the
    same shape drawn directly, edge coverage included: the live bounds are those of the
    deformed strokes, so the fringe of the antialiasing ends where a stored drawing's tile does."""
    document = case.create("Deformer live render")
    shapes = _vector_column(case, document, [(FIRST, 0, 2), (SECOND, 2, 2)])
    keyed = _keyed_free_form(case, document, {0: 3, 3: 9})
    _chain(case, document, shapes["fx"], [keyed])
    for row, shift in ((0, 3), (2, 7)):
        live = _worker_png(case, document, row, case.directory / f"live-{row}")
        reference = _reference_png(case, shift, f"reference-{row}")
        difference = compare_files(reference, live)
        case.assertTrue(difference.equal, (row, difference.problems))
        _batch_matches(case, document, live, f"live-batch-{row}", row)


def _points(case: NativeAcceptance, document: str, level: str, number: int) -> list[tuple]:
    params = {
        "document_id": document,
        "level_id": level,
        "drawing_id": {"number": number, "suffix": ""},
    }
    strokes = case.success("vector.inspect", params)["strokes"]
    return [(point["x"], point["y"]) for point in strokes[0]["points"]]


def _require_translated(
    case: NativeAcceptance, document: str, level: str, number: int, shift: float
) -> None:
    expected = [(point["x"], point["y"]) for point in _square(5, shift)]
    case.assertEqual(_points(case, document, level, number), expected)


def _reference_png(case: NativeAcceptance, shift: float, name: str) -> Path:
    """The shape a bake must give, drawn directly in a scene of its own and rendered."""
    document = case.create(name)
    level = case.mutate("level.create", document, name="Shapes", format="vector")["level_id"]
    _drawing(case, document, level, FIRST, 5, shift)
    column = case.mutate("column.create", document, name="Shapes")["column_id"]
    case.mutate(
        "column.expose",
        document,
        column_id=column,
        level_id=level,
        drawing_id=FIRST,
        start_frame=0,
        length=1,
    )
    path = _worker_png(case, document, 0, case.directory / name)
    case.mutate("scene.discard", document)
    return path


@acceptance_case
def bake_refusals_before_change(case: NativeAcceptance) -> None:
    """Branched chains, non-deformers, strokes-off deformers, folds, used numbers and a range
    the deformers leave unchanged are refused with the revision unchanged."""
    document = case.create("Deformer refusals")
    shapes = _vector_column(case, document, [(FIRST, 0, 3)])
    envelope = _envelope(case, document, 4)
    _chain(case, document, shapes["fx"], [envelope])
    new = {"kind": "new_drawings", "first_number": 1}
    _refused(
        case,
        document,
        "deformer.bake",
        "name_conflict",
        None,
        **_bake_args(shapes["column"], 0, 2, new),
    )
    fresh = {"kind": "new_drawings", "first_number": 20}
    case.mutate("fx.terminal.set", document, fx_id=shapes["fx"], enabled=True)
    _refused(
        case,
        document,
        "deformer.bake",
        "unsupported_target",
        "branched",
        **_bake_args(shapes["column"], 0, 2, fresh),
    )
    case.mutate("fx.terminal.set", document, fx_id=shapes["fx"], enabled=False)
    case.mutate(
        "fx.parameter.set", document, fx_id=envelope, parameter="deformStrokes", value=False
    )
    _refused(
        case,
        document,
        "deformer.bake",
        "unsupported_target",
        "deform_strokes_off",
        **_bake_args(shapes["column"], 0, 2, fresh),
    )
    case.mutate("fx.parameter.set", document, fx_id=envelope, parameter="deformStrokes", value=True)
    blur = case.mutate("fx.create", document, type="STD_blurFx")["fx_id"]
    _chain(case, document, shapes["fx"], [envelope, blur])
    _refused(
        case,
        document,
        "deformer.bake",
        "unsupported_target",
        "intervening_fx",
        **_bake_args(shapes["column"], 0, 2, fresh),
    )
    case.mutate("fx.delete", document, fx_id=blur)
    case.mutate("fx.terminal.set", document, fx_id=envelope, enabled=True)
    for index, (x, y) in enumerate(ENVELOPE, start=1):
        case.mutate(
            "fx.parameter.set", document, fx_id=envelope, parameter=f"point{index}", value=[-x, y]
        )
    error = _refused(
        case,
        document,
        "deformer.bake",
        "unsupported_geometry",
        "folded",
        **_bake_args(shapes["column"], 0, 2, fresh),
    )
    case.assertEqual(error["details"]["inverted_cells"], 256)
    report = case.mutate(
        "deformer.bake",
        document,
        **_bake_args(shapes["column"], 0, 2, fresh, fold_policy="report"),
        dry_run=True,
    )
    case.assertEqual(report["losses"], ["folded_cells"])
    case.assertEqual(report["drawings"][0]["inverted_cells"], 256)
    _refused(
        case,
        document,
        "deformer.bake",
        "invalid_params",
        None,
        **_bake_args(shapes["column"], 2, 1, fresh),
    )
    for index, (x, y) in enumerate(ENVELOPE, start=1):
        case.mutate(
            "fx.parameter.set", document, fx_id=envelope, parameter=f"point{index}", value=[x, y]
        )
    _refused(
        case,
        document,
        "deformer.bake",
        "unsupported_target",
        "rest_equals_deformed",
        **_bake_args(shapes["column"], 0, 2, fresh),
    )


@acceptance_case
def fx_policy_required_and_unbaked_rows_listed(case: NativeAcceptance) -> None:
    """Disabling the baked deformers lists the unbaked rows it changes; overwriting and those
    rows are losses the call must accept with the plan's digest."""
    document = case.create("Deformer policies")
    shapes = _vector_column(case, document, [(FIRST, 0, 2), (SECOND, 2, 4)])
    envelope = _envelope(case, document, 4)
    _chain(case, document, shapes["fx"], [envelope])
    overwrite = {"kind": "overwrite_drawings"}
    args = _bake_args(shapes["column"], 0, 1, overwrite)
    plan = case.mutate("deformer.bake", document, **args, dry_run=True)
    case.assertEqual(plan["unbaked_rows_changed"], [{"start_row": 2, "length": 4}])
    case.assertEqual(plan["losses"], ["overwritten_drawings", "unbaked_rows_changed"])
    error = _refused(case, document, "deformer.bake", "losses_not_accepted", None, **args)
    case.assertEqual(
        sorted(error["details"]["missing"]), ["overwritten_drawings", "unbaked_rows_changed"]
    )
    kept = case.mutate(
        "deformer.bake", document, **{**args, "fx_policy": "keep_enabled"}, dry_run=True
    )
    case.assertEqual((kept["unbaked_rows_changed"], kept["disabled_fx"]), ([], []))
    _refused(
        case,
        document,
        "deformer.bake",
        "plan_changed",
        None,
        **args,
        plan_digest=kept["plan_digest"],
        accept_losses=["overwritten_drawings", "unbaked_rows_changed"],
    )
    before = case.success(
        "vector.inspect",
        {"document_id": document, "level_id": shapes["level"], "drawing_id": FIRST},
    )
    case.mutate(
        "deformer.bake",
        document,
        **args,
        plan_digest=plan["plan_digest"],
        accept_losses=["overwritten_drawings", "unbaked_rows_changed"],
    )
    after = case.success(
        "vector.inspect",
        {"document_id": document, "level_id": shapes["level"], "drawing_id": FIRST},
    )
    shifted = [
        (point["x"] - origin["x"], point["y"] - origin["y"])
        for point, origin in zip(
            after["strokes"][0]["points"], before["strokes"][0]["points"], strict=True
        )
    ]
    # The envelope deformer inverts its mapping by Newton steps; a baked point is then rounded
    # to the PLI grid of 1/16384 native unit (W8-21, automation_deformer_test), so the shift
    # differs from 4 by the inversion's error, which 1/128 bounds.
    step = 1 / 128
    case.assertTrue(all(abs(dx - 4) <= step and abs(dy) <= step for dx, dy in shifted), shifted)
    chain = _inspect(case, document, shapes["column"], [0, 3])
    case.assertEqual(_modes(chain)[1], ("no_active_deformer", "no_enabled_deformer"))


def _weights(case: NativeAcceptance, document: str, stack: str, layer: str = "a") -> Any:
    params = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        "fx_id": stack,
        "layer": layer,
    }
    return case.success("deformer.weights.get", params)["weights"]


def _stack(case: NativeAcceptance, document: str, shift: float) -> str:
    """A Deformer Stack with Deform Strokes on whose layer a moves its envelope by shift."""
    stack = case.mutate("fx.create", document, type="STD_deformerStackFx")["fx_id"]
    case.mutate("fx.parameter.set", document, fx_id=stack, parameter="deformStrokes", value=True)
    for index, (x, y) in enumerate(ENVELOPE, start=1):
        case.mutate(
            "fx.parameter.set",
            document,
            fx_id=stack,
            parameter=f"a_point{index}",
            value=[x + shift, y],
        )
    return stack


@acceptance_case
def weights_grid_bounds_and_roundtrip(case: NativeAcceptance) -> None:
    """Probe P9: a grid set in inches reads back equal after reopen, and the painted half of a
    drawing deforms where the paint is; malformed and oversized grids are refused."""
    document = case.create("Deformer weights")
    shapes = _vector_column(case, document, [(FIRST, 0, 2)])
    stack = _stack(case, document, 4)
    _chain(case, document, shapes["fx"], [stack])
    case.assertIsNone(_weights(case, document, stack))
    rect = {"kind": "inch", "x0": -0.5, "y0": -0.5, "x1": 0.5, "y1": 0.5}
    grid = {"kind": "grid", "width": 2, "height": 1, "rect": rect, "values": [255, 0]}
    written = case.mutate("deformer.weights.set", document, fx_id=stack, layer="a", grid=grid)
    case.assertEqual((written["width"], written["height"]), (2, 1))
    case.assertEqual(written["weight_combination"], "multiply")
    expected = {
        "kind": "grid",
        "width": 2,
        "height": 1,
        "rect_inch": {"x0": -0.5, "y0": -0.5, "x1": 0.5, "y1": 0.5},
        "values": [255, 0],
    }
    case.assertEqual(_weights(case, document, stack), expected)
    revision = case.revisions[document]
    case.mutate("deformer.weights.set", document, fx_id=stack, layer="a", grid=grid)
    case.assertEqual(case.revisions[document], revision, "an unchanged grid is a no-op")
    _weights_refusals(case, document, stack, grid)
    baked = case.mutate(
        "deformer.bake",
        document,
        **_bake_args(shapes["column"], 0, 1, {"kind": "new_drawings", "first_number": 7}),
    )
    case.assertEqual(baked["losses"], [])
    before, after = (
        case.success(
            "vector.inspect",
            {"document_id": document, "level_id": shapes["level"], "drawing_id": drawing},
        )["strokes"][0]["points"]
        for drawing in (FIRST, {"number": 7, "suffix": ""})
    )
    left = [b["x"] - a["x"] for a, b in zip(before, after, strict=True) if a["x"] < 0]
    right = [b["x"] - a["x"] for a, b in zip(before, after, strict=True) if a["x"] > 0]
    case.assertTrue(min(left) > max(right) > 0, (left, right))
    case.assertTrue(max(left) < 4, left)
    restored = _reopen(case, document, "deformer-weights")
    graph = case.success("fx.graph", {"document_id": restored})
    copy = next(node["fx_id"] for node in graph["effects"] if node["type"] == "STD_deformerStackFx")
    case.assertEqual(_weights(case, restored, copy), expected)
    case.mutate("deformer.weights.set", restored, fx_id=copy, layer="a", grid={"kind": "clear"})
    case.assertIsNone(_weights(case, restored, copy))


def _weights_refusals(case: NativeAcceptance, document: str, stack: str, grid: dict) -> None:
    method = "deformer.weights.set"
    _refused(
        case,
        document,
        method,
        "invalid_params",
        None,
        fx_id=stack,
        layer="b",
        grid={**grid, "values": [1, 2, 3]},
    )
    flat = {"kind": "inch", "x0": 0.5, "y0": -0.5, "x1": 0.5, "y1": 0.5}
    _refused(
        case,
        document,
        method,
        "invalid_params",
        None,
        fx_id=stack,
        layer="b",
        grid={**grid, "rect": flat},
    )
    envelope = _envelope(case, document, 0)
    _refused(
        case,
        document,
        method,
        "unsupported_target",
        "not_a_deformer_stack",
        fx_id=envelope,
        layer="a",
        grid=grid,
    )
    pinned = {"document_id": document, "expected_revision": case.revisions[document]}
    error = case.failure("deformer.weights.get", {**pinned, "fx_id": envelope, "layer": "a"})
    case.assertEqual(error["code"], "unsupported_target")
    wide = {**grid, "width": 257, "values": [0] * 257}
    error = case.failure(
        method, case.write_params(document, {"fx_id": stack, "layer": "b", "grid": wide})
    )
    case.assertEqual(error["code"], case.schema_code())
    editor = {**grid, "rect": {"kind": "editor_default"}}
    case.mutate(method, document, fx_id=stack, layer="c", grid=editor)
    box = _weights(case, document, stack, "c")["rect_inch"]
    half = 5 / (160 / 3)
    case.assertTrue(box["x0"] < -half and box["x1"] > half and box["y0"] < -half, box)
    case.mutate(method, document, fx_id=stack, layer="c", grid={"kind": "clear"})
    case.mutate("fx.delete", document, fx_id=envelope)


@acceptance_case
def catalog_lists_large_parameter_sets_on_request(case: NativeAcceptance) -> None:
    """The default fx.catalog is summaries in pages of at most 64 that join to every admitted
    type, each page under 64 KiB; naming types gives the full entries, with every parameter
    (AM-W6D-1-8, S2)."""
    first = case.success("fx.catalog", {})
    case.assertLess(len(json.dumps(first)), 64 * 1024)
    case.assertLessEqual(len(first["effects"]), 64)
    summaries = case.fx_catalog()
    entries = {entry["type"]: entry for entry in summaries["effects"]}
    case.assertEqual(len(entries), len(summaries["effects"]))
    case.assertTrue(set(DEFORMER_TYPES) <= set(entries))
    full = case.success("fx.catalog", {"types": sorted(entries)[:64]})
    for entry in full["effects"]:
        kind = entry["type"]
        case.assertTrue(entry["parameters_listed"], kind)
        case.assertEqual(len(entry["parameters"]), entry["parameter_count"], kind)
        listed = entries[kind]
        case.assertFalse(listed["parameters_listed"], kind)
        case.assertNotIn("parameters", listed, kind)
        case.assertEqual(listed["parameter_count"], entry["parameter_count"], kind)
    error = case.failure("fx.catalog", {"types": ["STD_noSuchFx"]})
    case.assertEqual(error["code"], "invalid_params")
    case.assertEqual(error["details"]["types"], ["STD_noSuchFx"])
    paged = case.failure("fx.catalog", {"types": ["STD_blurFx"], "limit": 5})
    case.assertEqual(paged["code"], "invalid_params")
    past = case.failure("fx.catalog", {"offset": len(entries)})
    case.assertEqual(past["code"], "invalid_params")


@acceptance_case
def parameter_pages_join_to_the_whole_list(case: NativeAcceptance) -> None:
    """fx.parameter.get pages a Deformer Stack's 268 parameters, the pages join to the catalog's
    list, next_offset is null on the last page, and every other admitted type pages to its full
    parameter count (a type with more than 64 parameters takes several pages)."""
    document = case.create("Parameter pages")
    stack = case.mutate("fx.create", document, type="STD_deformerStackFx")["fx_id"]
    catalog = case.success("fx.catalog", {"types": ["STD_deformerStackFx"]})["effects"][0]
    names: list[str] = []
    offset: int | None = 0
    pages = 0
    while offset is not None:
        params = {"document_id": document, "fx_id": stack, "offset": offset, "limit": 100}
        page = case.success("fx.parameter.get", params)
        names.extend(item["name"] for item in page["parameters"])
        offset = page["next_offset"]
        pages += 1
    case.assertEqual(pages, 3)
    case.assertEqual(names, [item["name"] for item in catalog["parameters"]])
    first = case.success("fx.parameter.get", {"document_id": document, "fx_id": stack})
    case.assertEqual((len(first["parameters"]), first["next_offset"]), (64, 64))
    past = {"document_id": document, "fx_id": stack, "offset": 268}
    case.assertEqual(case.failure("fx.parameter.get", past)["code"], "invalid_params")
    for entry in case.fx_catalog()["effects"]:
        if entry["type"] in DEFORMER_TYPES:
            continue
        effect = case.mutate("fx.create", document, type=entry["type"])["fx_id"]
        total = 0
        offset = 0
        while offset is not None:
            params = {"document_id": document, "fx_id": effect, "offset": offset}
            page = case.success("fx.parameter.get", params)
            case.assertLessEqual(len(page["parameters"]), 64, entry["type"])
            total += len(page["parameters"])
            offset = page["next_offset"]
        case.assertEqual(total, entry["parameter_count"], entry["type"])


@acceptance_case
def remapped_column_reads_remapped_cells_and_refuses_bake(case: NativeAcceptance) -> None:
    """With a time remap the chain reads the drawing the render shows (the remapped cell) and
    says the remap is active; the bake, which would read raw cells, is refused until it is
    cleared (DA-2, DA-4, D-TR-6)."""
    document = case.create("Deformer remap")
    shapes = _vector_column(case, document, [(FIRST, 0, 2), (SECOND, 2, 2)])
    envelope = _envelope(case, document, 4)
    _chain(case, document, shapes["fx"], [envelope])
    hold = {"kind": "preset", "preset": "hold", "row": 0, "length": 4, "source_row": 2}
    case.mutate("column.remap.set", document, column_id=shapes["column"], remap=hold)
    chain = _inspect(case, document, shapes["column"], [0, 1])
    case.assertTrue(chain["time_remap_active"])
    case.assertEqual([row["drawing_id"] for row in chain["render_modes"]], [SECOND, SECOND])
    case.assertEqual(_modes(chain), [("live_vector", "qualified")] * 2)
    args = _bake_args(shapes["column"], 0, 3, {"kind": "new_drawings", "first_number": 30})
    _refused(case, document, "deformer.bake", "unsupported_target", "time_remap_active", **args)
    case.mutate("column.remap.set", document, column_id=shapes["column"], remap={"kind": "clear"})
    plan = case.mutate("deformer.bake", document, **args, dry_run=True)
    case.assertEqual([row["source"] for row in plan["drawings"]], [FIRST, SECOND])


@acceptance_case
def chain_modes_for_plastic_and_subxsheet_cells(case: NativeAcceptance) -> None:
    """DA-2's plastic_parented and subxsheet reasons on states the R6 and X1 tools make: a
    vector column meshed under a Plastic skeleton, and a sub-xsheet instance column, each warped
    by a keyed envelope; the bake refuses both before any change. (depth_blur needs Multiplane
    Depth, which no tool enables.)"""
    document = case.create("Deformer states")
    shapes = _vector_column(case, document, [(FIRST, 0, 2)])
    keyed = _keyed_envelope(case, document, {0: 0, 1: 4})
    _chain(case, document, shapes["fx"], [keyed])
    meshed = case.mutate(
        "plastic.mesh.create",
        document,
        column_id=shapes["column"],
        name="Shapes_mesh",
        edge_length_inch=0.1,
        margin_px=2,
        max_vertices=1000,
    )
    case.assertEqual(meshed["source_kind"], "vector")
    root = {"name": "Root", "parent": -1, "position": {"x": 0, "y": 0}}
    case.mutate(
        "plastic.skeleton.create",
        document,
        column_id=meshed["mesh_column_id"],
        skeleton_id=1,
        vertices=[root],
    )
    result = _inspect(case, document, shapes["column"], [1])
    case.assertEqual(_modes(result), [("raster_warp", "plastic_parented")])
    bake = {
        "column_id": shapes["column"],
        "start_row": 1,
        "end_row": 1,
        "exposure_policy": "first_row_per_drawing",
        "output": {"kind": "new_drawings", "first_number": 50},
        "fx_policy": "keep_enabled",
        "fold_policy": "reject",
    }
    _refused(case, document, "deformer.bake", "unsupported_target", "plastic_parented", **bake)
    nested = case.mutate(
        "subxsheet.create",
        document,
        name="Inner",
        source={"kind": "empty", "camera": "match_parent"},
        column_position=0,
        start_row=0,
    )
    instance = nested["instance_column_id"]
    _chain(case, document, _column_fx(case, document, instance), [_envelope(case, document, 4)])
    result = _inspect(case, document, instance, [0])
    case.assertEqual(_modes(result), [("raster_warp", "subxsheet")])
    bake.update(column_id=instance, start_row=0, end_row=0)
    _refused(case, document, "deformer.bake", "unsupported_level", "subxsheet", **bake)
