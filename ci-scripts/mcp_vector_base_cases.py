"""The vector base (w5-vector slice V0).

Every vector write publishes the drawing its saved file reopens to; `vector.edit` returns its
plan, previews it with `dry_run` (no receipt, revision kept) and refuses unrequested
consequences such as paint loss until the plan is quoted and accepted (D-VW-3). A saved drawing
reopens exactly, the editor's loader reads the same digest, and the batch renderer draws it as
the worker does (D-VW-5).
"""

from __future__ import annotations

import base64
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_native_oracle import OracleError, compare_files, find_tcomposer, render_with_tcomposer
from mcp_png import decode_png
from mcp_scene_access_cases import _op, _project, discard, open_scene, project_id, wait
from mcp_studio_palette_cases import call

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DRAWING = {"number": 1, "suffix": ""}
DIGEST = r"^sha256:[0-9a-f]{64}$"
FILL = {"r": 23, "g": 41, "b": 73, "a": 255}
ISLAND = {"r": 200, "g": 120, "b": 30, "a": 255}


def _square(half: float, thickness: float, center: tuple[float, float] = (0, 0)) -> list[dict]:
    x, y = center
    corners = [(-1, -1), (0, -1), (1, -1), (1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1)]
    return [{"x": x + dx * half, "y": y + dy * half, "thickness": thickness} for dx, dy in corners]


def _add(points: list[dict], style: int = 1, closed: bool = True) -> dict[str, Any]:
    return {"action": "add", "style_id": style, "closed": closed, "points": points}


def _drawing(case: NativeAcceptance, document: str, name: str) -> dict[str, Any]:
    level = case.mutate("level.create", document, name=name, format="vector")["level_id"]
    target = {"level_id": level, "drawing_id": DRAWING}
    case.mutate("drawing.create", document, **target, format="vector")
    column = case.mutate("column.create", document, name=f"{name} exposure")
    case.mutate(
        "column.expose", document, **target, column_id=column["column_id"], start_frame=0, length=1
    )
    return target


def _edit(target: dict[str, Any], edits: list[dict], **extra: Any) -> dict[str, Any]:
    return {
        **target,
        "coordinate_space": "drawing_native",
        "sharing": "all_exposures",
        "edits": edits,
        **extra,
    }


def _style(case: NativeAcceptance, document: str, level: str, color: dict) -> int:
    created = case.mutate(
        "palette.create_style", document, level_id=level, name="Paint", color=color
    )
    return created["style_id"]


def _fill(case: NativeAcceptance, document: str, target: dict, point: tuple, style: int) -> None:
    case.mutate(
        "vector.fill",
        document,
        **target,
        coordinate_space="drawing_native",
        sharing="all_exposures",
        x=point[0],
        y=point[1],
        style_id=style,
    )


def _digest(case: NativeAcceptance, document: str, target: dict) -> str:
    return case.success("drawing.inspect", {"document_id": document, **target})["content_digest"]


@acceptance_case
def vector_edit_plans_dry_runs_and_accepted_losses(case: NativeAcceptance) -> None:
    """Refuse a paint loss with its plan, preview it without a receipt, then accept it.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Plans")
    target = _drawing(case, document, "Ink")
    case.mutate("vector.edit", document, **_edit(target, [_add(_square(5, 1))]))
    paint = _style(case, document, target["level_id"], FILL)
    _fill(case, document, target, (0, 0), paint)
    revision, digest = case.revisions[document], _digest(case, document, target)
    remove = _edit(target, [{"action": "delete", "index": 0}])
    refused = case.failure("vector.edit", case.write_params(document, remove))
    case.assertEqual(refused["code"], "losses_not_accepted")
    case.assertEqual(refused["details"]["missing"], ["painted_region_lost"])
    lost = refused["details"]["plan"]["regions"]["lost"]
    case.assertEqual([row["style_id"] for row in lost], [paint])
    case.assertRegex(refused["details"]["plan_digest"], DIGEST)
    case.assertEqual(_digest(case, document, target), digest)
    preview = case.write_params(document, {**remove, "dry_run": True})
    dry = case.success("vector.edit", preview)
    case.assertEqual((dry["dry_run"], dry["changed"], dry["revision"]), (True, False, revision))
    case.assertEqual(dry["plan_digest"], refused["details"]["plan_digest"])
    case.assertEqual(dry["content_digest"], digest)
    stale = {
        **remove,
        "plan_digest": "sha256:" + "0" * 64,
        "accept_losses": ["painted_region_lost"],
    }
    changed = case.failure("vector.edit", {**preview, **stale, "dry_run": False})
    case.assertEqual(changed["code"], "plan_changed")
    case.assertEqual(changed["details"]["plan_digest"], dry["plan_digest"])
    accepted = {
        **preview,
        "dry_run": False,
        "plan_digest": dry["plan_digest"],
        "accept_losses": dry["plan"]["unrequested"],
    }
    done = case.success("vector.edit", accepted)
    case.assertNotEqual(done["revision"], revision, "The dry run's operation_id kept a receipt")
    case.assertEqual(done["content_digest"], _digest(case, document, target))
    case.assertEqual(case.success("vector.edit", accepted), done)
    case.revisions[document] = done["revision"]


@acceptance_case
def vector_region_boxes_may_pass_the_coordinate_bound_by_the_radius(
    case: NativeAcceptance,
) -> None:
    """A region box includes the stroke radius, so a painted loop at the coordinate bound drawn
    with the widest stroke has one past 32768 (M37); the plan of vector.edit and vector.regions
    report it, within the 33023 their output schemas admit (32768 and the 255 radius limit).

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Edge regions")
    target = _drawing(case, document, "Edge")
    case.mutate("vector.edit", document, **_edit(target, [_add(_square(100, 255, (32600, 0)))]))
    paint = _style(case, document, target["level_id"], FILL)
    _fill(case, document, target, (32600, 0), paint)
    query = {"document_id": document, **target, "expected_revision": case.revisions[document]}
    listed = case.success("vector.regions", {**query, "query": "all"})["regions"]
    remove = _edit(target, [{"action": "delete", "index": 0}], dry_run=True)
    plan = case.success("vector.edit", case.write_params(document, remove))["plan"]
    case.assertEqual([row["style_id"] for row in plan["regions"]["lost"]], [paint])
    for row in (*listed, *plan["regions"]["lost"]):
        for side in ("x0", "x1", "y0", "y1"):
            case.assertLessEqual(abs(row["bbox"][side]), 33023, row)
        case.assertGreater(row["bbox"]["x1"], 32768, row)
        case.assertLessEqual(abs(row["internal_point"]["x"]), 33023, row)


@acceptance_case
def vector_plans_are_declared_and_group_spans_carry_digests(case: NativeAcceptance) -> None:
    """vector.edit declares dry_run plan_only; vector.structure spans carry content digests.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    described = case.success("tool.describe", {"names": ["vector.edit", "vector.inspect"]})
    effects = {tool["name"]: tool["effects"]["dry_run"] for tool in described["tools"]}
    case.assertEqual(effects, {"vector.edit": "plan_only", "vector.inspect": "none"})
    document = case.create("Spans")
    target = _drawing(case, document, "Spans")
    lines = [_add(_square(2, 1, (x, 0)), closed=True) for x in (-8, -3, 3)]
    case.mutate("vector.edit", document, **_edit(target, lines))
    case.mutate(
        "vector.group.create",
        document,
        **target,
        sharing="all_exposures",
        first_index=1,
        count=2,
    )
    read = {"document_id": document, **target}
    span = case.success("vector.structure", read)["groups"][0]["content_digest"]
    case.assertRegex(span, DIGEST)
    moved = _edit(
        target,
        [
            {
                "action": "update",
                "index": 0,
                "style_id": 1,
                "points": _square(2, 1, (-9, 0)),
                "closed": True,
            }
        ],
    )
    case.mutate("vector.edit", document, **moved)
    case.assertEqual(case.success("vector.structure", read)["groups"][0]["content_digest"], span)
    inside = _edit(
        target,
        [
            {
                "action": "update",
                "index": 2,
                "style_id": 1,
                "points": _square(2, 1, (4, 0)),
                "closed": True,
            }
        ],
    )
    case.mutate("vector.edit", document, **inside)
    case.assertNotEqual(case.success("vector.structure", read)["groups"][0]["content_digest"], span)


def _render(case: NativeAcceptance, document: str, folder: Path) -> Path:
    """Render frame 0 at the camera's 32 by 32 pixels through the worker."""
    request = {
        "document_id": document,
        "expected_revision": "0",
        "start_frame": 0,
        "end_frame": 0,
        "step": 1,
        "width": 32,
        "height": 32,
        "operation_id": _op(case),
    }
    job = call(case, case.worker, "render.submit", request)["job_id"]
    case.assertEqual(wait(case, case.worker, job)["status"], "completed")
    artifact = call(case, case.worker, "job.result", {"job_id": job})["artifacts"][0]
    image = call(case, case.worker, "artifact.read", {"artifact_id": artifact["artifact_id"]})
    folder.mkdir(parents=True)
    path = folder / "frame.0001.png"
    path.write_bytes(base64.b64decode(image["image"]["data"], validate=True))
    return path


def _without_ids(strokes: list[dict]) -> list[dict]:
    return [{key: value for key, value in row.items() if key != "native_id"} for row in strokes]


def _pixel(path: Path, column: int, row: int) -> tuple[int, ...]:
    width, _height, pixels = decode_png(path.read_bytes())
    return tuple(pixels[row * width + column])


def _painted_ring(case: NativeAcceptance, document: str) -> dict[str, Any]:
    """A filled ring with a Colour Art island filled in its hole, and an opacity envelope."""
    target = _drawing(case, document, "Ring")
    edits = [
        _add(_square(1, 0)),
        _add(_square(6, 0.25)),
        _add(_square(3, 0.25)),
        _add(
            [
                {"x": -6, "y": -6.5, "thickness": 1},
                {"x": 0, "y": -6.5, "thickness": 1},
                {"x": 6, "y": -6.5, "thickness": 1},
            ],
            closed=False,
        ),
    ]
    case.mutate("vector.edit", document, **_edit(target, edits))
    ring = _style(case, document, target["level_id"], FILL)
    island = _style(case, document, target["level_id"], ISLAND)
    _fill(case, document, target, (-4.5, 0.5), ring)
    _fill(case, document, target, (0, 0), island)
    case.mutate(
        "vector.opacity.profile.set",
        document,
        **target,
        sharing="all_exposures",
        stroke_indices=[3],
        knots=[{"position": 0, "opacity": 0.1}, {"position": 1, "opacity": 0.9}],
    )
    return target


@acceptance_case
def vector_drawing_reopens_exactly_and_renders_as_the_batch_renderer(
    case: NativeAcceptance,
) -> None:
    """Save a painted ring with Colour Art; every loader reads it and both renderers agree.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Ring")
    target = _painted_ring(case, document)
    read = {"document_id": document, **target, "offset": 0, "limit": 128}
    strokes = case.success("vector.inspect", read)["strokes"]
    digest = _digest(case, document, target)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "ring"))
    package = Path(saved["package_directory"])
    reopened = case.mutate("scene.open", None, path=str(package))["document_id"]
    level = case.success("scene.summary", {"document_id": reopened})["levels"][0]["level_id"]
    again = {"level_id": level, "drawing_id": DRAWING}
    case.assertEqual(_digest(case, reopened, again), digest)
    reread = case.success("vector.inspect", {**read, "document_id": reopened, **again})
    # Native stroke ids are per process; everything else reads back as saved.
    case.assertEqual(_without_ids(reread["strokes"]), _without_ids(strokes))
    scene = _project(package, case.inputs / "ring", "Ring", "drawings")
    opened = open_scene(case, case.worker, scene, project_id(case, case.worker, "Ring"))
    read_only = opened["document_id"]
    rows = call(case, case.worker, "scene.summary", {"document_id": read_only})["levels"]
    params = {"document_id": read_only, "level_id": rows[0]["level_id"], "drawing_id": DRAWING}
    case.assertEqual(call(case, case.worker, "drawing.inspect", params)["content_digest"], digest)
    worker = _render(case, read_only, case.directory / "worker")
    discard(case, case.worker, read_only)
    # The camera is 0.2667 inch over 32 pixels: 2.25 pixels per unit, origin at (16, 16).
    case.assertEqual(_pixel(worker, 5, 14), tuple(FILL.values()), "ring paint")
    case.assertEqual(_pixel(worker, 11, 15), (0, 0, 0, 0), "the ring's hole stays unpainted")
    case.assertEqual(_pixel(worker, 16, 15), tuple(ISLAND.values()), "Colour Art island paint")
    tcomposer = find_tcomposer(case.native_executable.parent)
    if tcomposer is None:
        case.skipTest("no tcomposer next to the application: build its target to compare")
        return
    output = case.directory / "batch"
    output.mkdir()
    try:
        batch = render_with_tcomposer(
            tcomposer, scene, output, range(0, 1), stuff=case.directory / "stuff"
        )
    except OracleError as error:
        case.fail(str(error))
    difference = compare_files(batch[0], worker)
    case.assertTrue(difference.equal, difference.problems)
