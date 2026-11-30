"""Art roles (w5-vector slice VR): `vector.role.set` and its consequences.

Roles are derived from the drawing (zero radius makes Colour Art; Line Art below the first or
above the last Colour Art stroke is Underlay or Overlay), so a role write states every shifted
role, hidden stroke and region change in its plan and refuses the unrequested ones until the
plan is quoted (DRW-06 #3, F2). Viewer-only role hiding is editor view state, not a document
edit, and no tool offers it (DRW-06 #4). Every case ends by saving, reopening, reading the
package with the editor's loader and rendering it with the worker and the batch renderer.
"""

from __future__ import annotations

import math
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_corpus_compare import MAX_CROSS_PLATFORM_FRACTION, cross_platform_problems
from mcp_native_oracle import (
    OracleError,
    compare_files,
    decode_file,
    find_tcomposer,
    render_with_tcomposer,
)
from mcp_scene_access_cases import _project, discard, open_scene, project_id
from mcp_studio_palette_cases import call
from mcp_vector_base_cases import _pixel, _render, _without_ids

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DRAWING = {"number": 1, "suffix": ""}
DIGEST = r"^sha256:[0-9a-f]{64}$"
INK = {"r": 20, "g": 20, "b": 140, "a": 255}
FILL = {"r": 200, "g": 120, "b": 30, "a": 255}
CLEAR = (0, 0, 0, 0)


def drawing(case: NativeAcceptance, document: str, name: str) -> dict[str, Any]:
    """A vector level with one drawing, exposed at frame 0 of its own column."""
    level = case.mutate("level.create", document, name=name, format="vector")["level_id"]
    target = {"level_id": level, "drawing_id": DRAWING}
    case.mutate("drawing.create", document, **target, format="vector")
    column = case.mutate("column.create", document, name=f"{name} exposure")
    case.mutate(
        "column.expose", document, **target, column_id=column["column_id"], start_frame=0, length=1
    )
    return {**target, "column_id": column["column_id"], "object_id": column.get("object_id")}


def style(case: NativeAcceptance, document: str, level: str, color: dict[str, int]) -> int:
    """A new solid style of the level's palette."""
    created = case.mutate(
        "palette.create_style", document, level_id=level, name="Role paint", color=color
    )
    return created["style_id"]


def square(half: float, thickness: float, ink: int, center: tuple[float, float] = (0, 0)) -> dict:
    """A closed square stroke, counterclockwise."""
    x, y = center
    corners = [(-1, -1), (0, -1), (1, -1), (1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1)]
    points = [
        {"x": x + dx * half, "y": y + dy * half, "thickness": thickness} for dx, dy in corners
    ]
    return {"action": "add", "style_id": ink, "closed": True, "points": points}


def segment(start: tuple[float, float], end: tuple[float, float], ink: int, thickness: float = 1):
    """An open straight stroke of three control points."""
    middle = ((start[0] + end[0]) / 2, (start[1] + end[1]) / 2)
    points = [{"x": x, "y": y, "thickness": thickness} for x, y in (start, middle, end)]
    return {"action": "add", "style_id": ink, "closed": False, "points": points}


def target_of(drawn: dict[str, Any]) -> dict[str, Any]:
    """The level and drawing of a fixture, without its column."""
    return {"level_id": drawn["level_id"], "drawing_id": drawn["drawing_id"]}


def add(case: NativeAcceptance, document: str, target: dict, edits: list[dict]) -> None:
    """Add strokes with vector.edit."""
    case.mutate(
        "vector.edit",
        document,
        **target,
        coordinate_space="drawing_native",
        sharing="all_exposures",
        edits=edits,
    )


def fill(case: NativeAcceptance, document: str, target: dict, point: tuple, paint: int) -> None:
    """Fill the region at a point."""
    case.mutate(
        "vector.fill",
        document,
        **target,
        coordinate_space="drawing_native",
        sharing="all_exposures",
        x=point[0],
        y=point[1],
        style_id=paint,
    )


def roles(case: NativeAcceptance, document: str, target: dict) -> list[str]:
    """Every stroke's derived art role, bottom to top."""
    read = {"document_id": document, **target, "limit": 128}
    return [row["role"] for row in case.success("vector.inspect", read)["strokes"]]


def digest(case: NativeAcceptance, document: str, target: dict) -> str:
    """The drawing's canonical content digest."""
    return case.success("drawing.inspect", {"document_id": document, **target})["content_digest"]


def planned(
    case: NativeAcceptance, method: str, document: str, params: dict, unrequested: list[str]
) -> dict[str, Any]:
    """Run a planned write: a dry run that changes nothing, then the write quoting the plan.

    The dry run's plan must name exactly `unrequested`; without them quoted the write is
    refused with the same plan, and nothing changes.
    """
    revision = case.revisions[document]
    before = case.success("vector.structure", {"document_id": document, **_drawing_of(params)})
    dry = case.success(method, case.write_params(document, {**params, "dry_run": True}))
    case.assertEqual((dry["dry_run"], dry["changed"], dry["revision"]), (True, False, revision))
    case.assertEqual(dry["plan"]["unrequested"], unrequested, dry["plan"])
    case.assertRegex(dry["plan_digest"], DIGEST)
    if unrequested:
        refused = case.failure(method, case.write_params(document, params))
        case.assertEqual(refused["code"], "losses_not_accepted", refused)
        case.assertEqual(refused["details"]["missing"], unrequested)
        case.assertEqual(refused["details"]["plan_digest"], dry["plan_digest"])
        case.assertEqual(case.revisions[document], revision)
        accepted = {**params, "plan_digest": dry["plan_digest"], "accept_losses": unrequested}
    else:
        accepted = params
    after = case.success("vector.structure", {"document_id": document, **_drawing_of(params)})
    case.assertEqual(after, before, "a dry run or a refusal changed the drawing")
    result = case.mutate(method, document, **accepted)
    case.assertIs(result["changed"], True)
    case.assertEqual(result["plan_digest"], dry["plan_digest"])
    return result


def _drawing_of(params: dict[str, Any]) -> dict[str, Any]:
    if "destination" in params:
        return {key: params["destination"][key] for key in ("level_id", "drawing_id")}
    return {key: params[key] for key in ("level_id", "drawing_id")}


def _level_index(case: NativeAcceptance, document: str, level: str) -> int:
    rows = case.success("scene.summary", {"document_id": document})["levels"]
    return next(index for index, row in enumerate(rows) if row["level_id"] == level)


def _without_digests(structure: dict[str, Any]) -> dict[str, Any]:
    strokes = [{k: v for k, v in row.items() if k != "native_id"} for row in structure["strokes"]]
    ids = {"geometry_revision": None, "document_id": None, "level_id": None}
    return {**structure, "strokes": strokes, **ids}


def _reread(case: NativeAcceptance, document: str, target: dict) -> dict[str, Any]:
    read = {"document_id": document, **target}
    return {
        "digest": digest(case, document, target),
        "strokes": _without_ids(case.success("vector.inspect", {**read, "limit": 128})["strokes"]),
        "structure": _without_digests(case.success("vector.structure", read)),
    }


def verify_saved(
    case: NativeAcceptance,
    document: str,
    targets: list[dict[str, Any]],
    name: str,
    probes: dict[tuple[int, int], tuple[int, ...]],
) -> None:
    """The verification rule of w5-vector section 7 for every drawing of `targets`.

    The package reopens with each drawing's digest, strokes and groups unchanged; the editor's
    loader reads the same digests; the worker's render of the read-only scene shows each probe
    pixel (camera of case.create: 2.25 pixels per unit, origin at pixel (16, 16)) and equals
    the batch renderer's.
    """
    before = [_reread(case, document, target) for target in targets]
    levels = [_level_index(case, document, target["level_id"]) for target in targets]
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / name))
    package = Path(saved["package_directory"])
    reopened = case.mutate("scene.open", None, path=str(package))["document_id"]
    rows = case.success("scene.summary", {"document_id": reopened})["levels"]
    for index, target, expected in zip(levels, targets, before, strict=True):
        again = {**target, "level_id": rows[index]["level_id"]}
        case.assertEqual(_reread(case, reopened, again), expected)
    scene = _project(package, case.inputs / name, name, "drawings")
    opened = open_scene(case, case.worker, scene, project_id(case, case.worker, name))
    read_only = opened["document_id"]
    loaded = call(case, case.worker, "scene.summary", {"document_id": read_only})["levels"]
    for index, target, expected in zip(levels, targets, before, strict=True):
        params = {"document_id": read_only, "level_id": loaded[index]["level_id"]}
        params["drawing_id"] = target["drawing_id"]
        loaded_digest = call(case, case.worker, "drawing.inspect", params)["content_digest"]
        case.assertEqual(loaded_digest, expected["digest"], "editor loader digest")
    worker = _render(case, read_only, case.directory / f"{name}-worker")
    discard(case, case.worker, read_only)
    for (column, row), color in probes.items():
        case.assertEqual(_pixel(worker, column, row), color, (column, row))
    tcomposer = find_tcomposer(case.native_executable.parent)
    if tcomposer is None:
        case.skipTest("no tcomposer next to the application: build its target to compare")
        return
    output = case.directory / f"{name}-batch"
    output.mkdir()
    try:
        batch = render_with_tcomposer(
            tcomposer, scene, output, range(0, 1), stuff=case.directory / f"{name}-stuff"
        )
    except OracleError as error:
        case.fail(str(error))
    _same_frame(case, batch[0], worker)


def _same_frame(case: NativeAcceptance, batch: Path, worker: Path) -> None:
    """The batch renderer's frame is the worker's, exactly, except on Apple's software renderer.

    There the edge pixels depend on the timing of the draw calls as well as on what is drawn: a
    pause of 100 microseconds before a draw moved one row of an edge by one level. The worker and
    the batch renderer make the same draws at different speeds, so their frames are held to a
    bound the corpus already accepts for renderers that differ (one premultiplied level, at most
    its share of the frame's pixels), not to equality.
    """
    report = call(case, case.worker, "runtime.inspect", {"probes": ["graphics"]})
    probe = report["graphics"]["probe"]
    case.assertIsNotNone(probe, "the graphics probe did not run; no renderer to compare against")
    if report["platform"]["os"] != "macos" or probe["renderer_class"] != "software":
        difference = compare_files(batch, worker)
        case.assertTrue(difference.equal, difference.problems)
        return
    width, height, _ = decode_file(worker)
    rule = {
        "premultiplied": 1,
        "pixels_per_frame": math.ceil(MAX_CROSS_PLATFORM_FRACTION * width * height),
    }
    case.assertEqual(cross_platform_problems(batch, worker, rule), [])


def _layered(case: NativeAcceptance) -> tuple[str, dict[str, Any], int, int]:
    """A filled square, three Line Art segments and one Colour Art segment on top."""
    document = case.create("Roles")
    target = target_of(drawing(case, document, "Roles"))
    ink = style(case, document, target["level_id"], INK)
    paint = style(case, document, target["level_id"], FILL)
    add(
        case,
        document,
        target,
        [
            square(4, 0.5, ink),
            segment((-5, -6), (5, -6), ink),
            segment((-5, 6), (5, 6), ink),
            segment((6.5, -3), (6.5, 3), ink),
            segment((-6.5, -3), (-6.5, 3), ink, 0),
        ],
    )
    fill(case, document, target, (0, 0), paint)
    return document, target, ink, paint


def role_set(target: dict, action: str, **extra: Any) -> dict[str, Any]:
    """vector.role.set parameters."""
    return {**target, "sharing": "all_exposures", "action": action, **extra}


def _second_colour_art(case: NativeAcceptance, document: str, target: dict) -> dict[str, Any]:
    """The top segment becomes Colour Art: Line Art now lies between two Colour Art
    strokes, so the square and the bottom segment below them shift to Underlay, which the
    call did not ask for."""
    hidden = planned(
        case,
        "vector.role.set",
        document,
        role_set(target, "to_colour_art", stroke_indices=[2]),
        ["role_shift"],
    )
    shifted = [row for row in hidden["plan"]["roles"] if not row["requested"]]
    case.assertEqual(
        shifted,
        [
            {"index_after": index, "before": "line_art", "after": "underlay", "requested": False}
            for index in (0, 1)
        ],
    )
    case.assertEqual(
        hidden["plan"]["render_visibility"],
        [{"index_after": 2, "change": "hidden", "requested": True}],
    )
    return hidden


@acceptance_case
def role_writes_with_underlay_overlay_consequences(case: NativeAcceptance) -> None:
    """Colour Art, Underlay and Overlay by role writes and Colour Art copies, through save.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, target, _ink, _paint = _layered(case)
    _second_colour_art(case, document, target)
    over = planned(
        case,
        "vector.role.set",
        document,
        role_set(target, "move_to_overlay", stroke_indices=[0]),
        [],
    )
    case.assertEqual(over["targets"], [4])
    case.assertEqual(
        roles(case, document, target),
        ["underlay", "colour_art", "line_art", "colour_art", "overlay"],
    )
    case.assertEqual(
        over["role_counts"], {"line_art": 1, "colour_art": 2, "underlay": 1, "overlay": 1}
    )
    # Native copies of open strokes: below everything, Colour Art, nothing else changes.
    lines = target_of(drawing(case, document, "Copies"))
    add(case, document, lines, [segment((-5, y), (5, y), 1) for y in (-3, 3)])
    copies = planned(
        case, "vector.role.set", document, role_set(lines, "create_colour_art_copies"), []
    )
    case.assertEqual((copies["added"], copies["targets"]), (2, [0, 1]))
    case.assertEqual(copies["order_mapping"][0], {"previous_index": 0, "index": 2})
    case.assertEqual(roles(case, document, lines), ["colour_art"] * 2 + ["line_art"] * 2)
    verify_saved(
        case,
        document,
        [target, lines],
        "roles",
        {(16, 16): tuple(FILL.values()), (16, 2): CLEAR, (16, 29): tuple(INK.values())},
    )


@acceptance_case
def role_change_hiding_or_topology_needs_plan(case: NativeAcceptance) -> None:
    """A role write that hides a stroke under paint, or shifts roles, needs its plan.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Role plans")
    target = target_of(drawing(case, document, "Cover"))
    ink = style(case, document, target["level_id"], INK)
    paint = style(case, document, target["level_id"], FILL)
    add(case, document, target, [segment((-6, -6.5), (6, -6.5), ink, 0), square(4, 0.5, ink)])
    case.mutate(
        "vector.group.create", document, **target, sharing="all_exposures", first_index=1, count=1
    )
    add(
        case,
        document,
        target,
        [segment((-6, 0), (6, 0), ink), segment((-6, 6.5), (6, 6.5), ink, 0)],
    )
    fill(case, document, target, (0, 2), paint)
    # Moving the middle segment to Underlay puts it below the painted square's group: the
    # paint now covers it, which the call did not ask for.
    revision, before = case.revisions[document], digest(case, document, target)
    params = case.write_params(document, role_set(target, "move_to_underlay", stroke_indices=[2]))
    refused = case.failure("vector.role.set", params)
    case.assertEqual(refused["code"], "losses_not_accepted", refused)
    case.assertEqual(refused["details"]["missing"], ["newly_covered"])
    covered = refused["details"]["plan"]["covered_by_fill"]
    case.assertEqual(
        [(row["index_after"], row["region"]["style_id"]) for row in covered], [(0, paint)]
    )
    case.assertEqual((case.revisions[document], digest(case, document, target)), (revision, before))
    stale = {**params, "plan_digest": "sha256:" + "0" * 64, "accept_losses": ["newly_covered"]}
    case.assertEqual(case.failure("vector.role.set", stale)["code"], "plan_changed")
    done = planned(
        case,
        "vector.role.set",
        document,
        role_set(target, "move_to_underlay", stroke_indices=[2]),
        ["newly_covered"],
    )
    case.assertEqual(done["targets"], [0])
    case.assertEqual(roles(case, document, target)[0], "underlay")
    # Inside the square the paint hides the segment; outside it the segment shows.
    verify_saved(
        case,
        document,
        [target],
        "role-plans",
        {(20, 16): tuple(FILL.values()), (29, 16): tuple(INK.values())},
    )


@acceptance_case
def viewer_role_hiding_is_not_document_state(case: NativeAcceptance) -> None:
    """No tool offers viewer-only role hiding; renders never hide Line Art (DRW-06 #4).

    Args:
        case: A fresh native worker acceptance fixture.
    """
    tools = case.capabilities()["tools"]
    # What a tool offers is its name and input. vector.inspect reports that hiding roles is
    # editor view state (viewer_role_hiding), and brush.stroke's art_layer picks the role of new
    # strokes; neither hides anything.
    words = ("hidden_role", "role_hid", "show_art", "viewer_role")
    for tool in tools:
        text = (tool["name"] + str(tool["inputSchema"])).lower()
        case.assertFalse(any(word in text for word in words), tool["name"])
    listed = next(tool for tool in tools if tool["name"] == "vector.role.set")
    actions = listed["inputSchema"]["properties"]["action"]["enum"]
    case.assertEqual(
        actions,
        [
            "to_colour_art",
            "to_line_art",
            "move_to_underlay",
            "move_to_overlay",
            "create_colour_art_copies",
        ],
    )
    described = case.success("tool.describe", {"names": ["vector.role.set"]})["tools"][0]
    case.assertEqual(described["effects"]["dry_run"], "plan_only")
    document, target, _ink, _paint = _layered(case)
    _second_colour_art(case, document, target)
    # Underlay, Overlay and Line Art all render; only Colour Art is skipped.
    verify_saved(
        case,
        document,
        [target],
        "viewer-roles",
        {(16, 16): tuple(FILL.values()), (16, 29): tuple(INK.values()), (16, 2): CLEAR},
    )
