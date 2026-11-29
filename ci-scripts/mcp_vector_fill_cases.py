"""Regions and fills (w5-vector slice VF): handles, policies, plans and gap closure.

`vector.regions` reads a drawing's native regions on a clone as handles bound to its boundaries.
`vector.fill` assigns a style to regions or strokes named by point, handle or area under an
explicit policy; every target is resolved before anything changes, so one refusal refuses the
batch. A fill never closes a gap: `vector.gap_tolerance.set` is the explicit write, and the
tolerance that would close an open contour is reported, never applied. Saved drawings render as
the batch renderer renders them.
"""

from __future__ import annotations

from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_native_oracle import OracleError, compare_files, find_tcomposer, render_with_tcomposer
from mcp_scene_access_cases import _project, discard, open_scene, project_id
from mcp_vector_base_cases import (
    DIGEST,
    DRAWING,
    _add,
    _digest,
    _drawing,
    _edit,
    _pixel,
    _render,
    _square,
    _style,
)

if TYPE_CHECKING:
    from collections.abc import Sequence

    from mcp_acceptance import NativeAcceptance

POLICY = {
    "kind": "areas",
    "empty_only": False,
    "include_nested": True,
    "on_overlap": "topmost",
    "on_boundary": "region",
    "gap_tolerance_centi": 115,
}
RED = {"r": 200, "g": 10, "b": 10, "a": 255}
GREEN = {"r": 10, "g": 200, "b": 10, "a": 255}
BLUE = {"r": 10, "g": 10, "b": 200, "a": 255}
GOLD = {"r": 220, "g": 190, "b": 20, "a": 255}
GREY = {"r": 120, "g": 120, "b": 120, "a": 255}


def _path(corners: Sequence[tuple[float, float]], thickness: float) -> list[dict]:
    """An open polyline as quadratic control points, midpoints between the corners."""
    points: list[dict] = []
    for (x0, y0), (x1, y1) in zip(corners, corners[1:], strict=False):
        points.append({"x": x0, "y": y0, "thickness": thickness})
        points.append({"x": (x0 + x1) / 2, "y": (y0 + y1) / 2, "thickness": thickness})
    x, y = corners[-1]
    points.append({"x": x, "y": y, "thickness": thickness})
    return points


def _ring(case: NativeAcceptance, document: str, name: str) -> dict[str, Any]:
    """A ring (outer and inner loop) whose hole holds an island: three nested regions."""
    target = _drawing(case, document, name)
    loops = [_add(_square(6, 0.25)), _add(_square(3.5, 0.25)), _add(_square(1.5, 0.25))]
    case.mutate("vector.edit", document, **_edit(target, loops))
    return target


def _regions(case: NativeAcceptance, document: str, target: dict, **query: Any) -> dict[str, Any]:
    params = {"document_id": document, **target, "expected_revision": case.revisions[document]}
    return case.success("vector.regions", {**params, "query": "all", **query})


def _fill_params(target: dict, style: int, targets: list[dict], **policy: Any) -> dict[str, Any]:
    return {
        **target,
        "coordinate_space": "drawing_native",
        "sharing": "all_exposures",
        "style_id": style,
        "targets": targets,
        **{**POLICY, **policy},
    }


def _fill(
    case: NativeAcceptance, document: str, target: dict, style: int, targets: list[dict], **policy
) -> dict[str, Any]:
    return case.mutate("vector.fill", document, **_fill_params(target, style, targets, **policy))


def _refused(
    case: NativeAcceptance, document: str, params: dict[str, Any], code: str
) -> dict[str, Any]:
    error = case.failure("vector.fill", case.write_params(document, params))
    case.assertEqual(error["code"], code, error)
    return error


def _point(x: float, y: float) -> dict:
    return {"point": {"x": x, "y": y}}


def _by_depth(listing: dict[str, Any]) -> dict[int, dict]:
    return {row["depth"]: row for row in listing["regions"]}


def _pixel_at(path: Path, x: float, y: float) -> tuple[int, ...]:
    """The rendered pixel of a drawing-native point: 2.25 pixels per unit around (16, 15.5)."""
    return _pixel(path, int(16 + 2.25 * x), int(15.5 - 2.25 * y))


def _save(case: NativeAcceptance, document: str, name: str) -> Path:
    """Save a copy of the document and return its package directory."""
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / name))
    return Path(saved["package_directory"])


def _open_read_only(case: NativeAcceptance, package: Path, name: str) -> tuple[Path, str]:
    """Open a saved package's scene read-only: the scene file and the new document."""
    scene = _project(package, case.inputs / name, name, "drawings")
    opened = open_scene(case, case.worker, scene, project_id(case, case.worker, name))
    return scene, opened["document_id"]


def _rendered(case: NativeAcceptance, document: str, name: str) -> tuple[Path, Path, Path]:
    """Save, reopen read-only and render: the scene, the worker's render and the package."""
    package = _save(case, document, name)
    scene, read_only = _open_read_only(case, package, name)
    worker = _render(case, read_only, case.directory / f"{name}-worker")
    discard(case, case.worker, read_only)
    return scene, worker, package


def _batch_equals_worker(case: NativeAcceptance, scene: Path, worker: Path, name: str) -> None:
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
    difference = compare_files(batch[0], worker)
    case.assertTrue(difference.equal, difference.problems)


@acceptance_case
def fill_targets_and_policies(case: NativeAcceptance) -> None:
    """Fill by handle, point, area and stroke; empty-only skips paint; the render shows it.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Fills")
    target = _ring(case, document, "Ring")
    level = target["level_id"]
    paints = [_style(case, document, level, color) for color in (RED, GREEN, BLUE, GOLD)]
    ring, hole, island, line = paints
    rows = _by_depth(_regions(case, document, target))
    case.assertEqual([rows[depth]["style_id"] for depth in (0, 1, 2)], [0, 0, 0])
    done = _fill(case, document, target, ring, [{"region_id": rows[0]["region_id"]}])
    entry = done["filled"][0]
    case.assertEqual(
        (entry["target"], len(entry["region_ids"]), entry["previous_style_ids"]),
        ("region_id", 1, [0]),
    )
    case.assertEqual(done["plan"]["unrequested"], [])
    case.assertRegex(done["plan_digest"], DIGEST)
    filled = _fill(case, document, target, hole, [_point(-2.6, 0)])
    case.assertEqual(filled["filled"][0]["regions_total"], 1)
    rectangle = {"rect": {"x0": -2, "y0": -2, "x1": 2, "y1": 2}}
    island_done = _fill(case, document, target, island, [{"area": rectangle}])
    case.assertEqual(island_done["filled"][0]["regions_total"], 1, "the rectangle holds the island")
    after = _by_depth(_regions(case, document, target))
    case.assertEqual([after[depth]["style_id"] for depth in (0, 1, 2)], [ring, hole, island])
    revision = case.revisions[document]
    everything = {"area": {"rect": {"x0": -8, "y0": -8, "x1": 8, "y1": 8}}}
    skipped = _fill(case, document, target, line, [everything], empty_only=True)
    case.assertEqual((skipped["changed"], skipped["skipped_not_empty"]), (False, 3))
    case.assertEqual(case.revisions[document], revision, "an empty-only no-op moved the revision")
    stroke = _fill(case, document, target, line, [_point(6.05, 0)], kind="lines")
    case.assertEqual(stroke["filled"][0]["strokes_total"], 1)
    read = {"document_id": document, **target, "offset": 0, "limit": 8}
    strokes = case.success("vector.inspect", read)["strokes"]
    case.assertEqual([row["style_id"] for row in strokes], [line, 1, 1])
    final = _by_depth(_regions(case, document, target))
    case.assertEqual([final[depth]["style_id"] for depth in (0, 1, 2)], [ring, hole, island])
    scene, worker, _package = _rendered(case, document, "fills")
    case.assertEqual(_pixel_at(worker, -4.8, 0.5), tuple(RED.values()), "ring paint")
    case.assertEqual(_pixel_at(worker, -2.6, 0), tuple(GREEN.values()), "hole paint")
    case.assertEqual(_pixel_at(worker, 0, 0), tuple(BLUE.values()), "island paint")
    _batch_equals_worker(case, scene, worker, "fills")


@acceptance_case
def region_handles_expire_on_boundary_change(case: NativeAcceptance) -> None:
    """A handle survives fills and dies with its boundary; unknown ids are invalid handles.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Handles")
    target = _ring(case, document, "Ring")
    paint = _style(case, document, target["level_id"], RED)
    first = _regions(case, document, target)
    rows = _by_depth(first)
    case.assertEqual(first["region_count"], 3)
    case.assertEqual(rows[1]["parent_region_id"], rows[0]["region_id"])
    case.assertEqual(rows[2]["parent_region_id"], rows[1]["region_id"])
    _fill(case, document, target, paint, [{"region_id": rows[1]["region_id"]}])
    again = _fill(case, document, target, 0, [{"region_id": rows[1]["region_id"]}])
    case.assertEqual(again["filled"][0]["previous_style_ids"], [paint], "paint kept the handle")
    topology = first["topology_digest"]
    case.assertEqual(_regions(case, document, target)["topology_digest"], topology)
    apart = _edit(target, [_add(_square(1, 0.25, (20, 0)))])
    case.mutate("vector.edit", document, **apart)
    case.assertNotEqual(_regions(case, document, target)["topology_digest"], topology)
    ringed = _fill_params(target, paint, [{"region_id": rows[1]["region_id"]}])
    error = _refused(case, document, ringed, "stale_handle")
    case.assertEqual(error["details"]["reason"], "boundary_changed", "a boundary far from it")
    crossing = _path([(-5, 0), (0, 0), (5, 0)], 0.25)
    edit = _edit(target, [_add(crossing, closed=False)])
    plan = case.mutate("vector.edit", document, **edit, dry_run=True)
    accepted = {"plan_digest": plan["plan_digest"]}
    if plan["plan"]["unrequested"]:
        accepted["accept_losses"] = plan["plan"]["unrequested"]
    case.mutate("vector.edit", document, **edit, **accepted)
    case.assertNotEqual(_regions(case, document, target)["topology_digest"], topology)
    before = _digest(case, document, target)
    stale = _fill_params(target, paint, [{"region_id": rows[1]["region_id"]}])
    error = _refused(case, document, stale, "stale_handle")
    case.assertEqual(error["details"]["reason"], "boundary_changed")
    case.assertEqual(_digest(case, document, target), before)
    unknown = _fill_params(target, paint, [{"region_id": "region_never-issued"}])
    _refused(case, document, unknown, "invalid_handle")
    other = _drawing(case, document, "Other")
    case.mutate("vector.edit", document, **_edit(other, [_add(_square(2, 0.25))]))
    current = _regions(case, document, target)["regions"][0]["region_id"]
    own = _style(case, document, other["level_id"], RED)
    foreign = _fill_params(other, own, [{"region_id": current}])
    error = _refused(case, document, foreign, "stale_handle")
    case.assertEqual(error["details"]["reason"], "other_drawing")


@acceptance_case
def paint_removal_and_boundary_removal_consequences(case: NativeAcceptance) -> None:
    """Style 0 removes paint and keeps strokes; removing a painted boundary reports its loss.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Removal")
    target = _ring(case, document, "Ring")
    paint = _style(case, document, target["level_id"], GREEN)
    read = {"document_id": document, **target, "offset": 0, "limit": 8}
    strokes = case.success("vector.inspect", read)["strokes"]
    everything = {"area": {"rect": {"x0": -8, "y0": -8, "x1": 8, "y1": 8}}}
    _fill(case, document, target, paint, [everything])
    painted = _regions(case, document, target)
    case.assertEqual(sorted(row["style_id"] for row in painted["regions"]), [paint] * 3)
    preview = _fill_params(target, 0, [everything])
    dry = case.mutate("vector.fill", document, **preview, dry_run=True)
    case.assertEqual((dry["changed"], dry["dry_run"]), (False, True))
    case.assertEqual(len(dry["plan"]["regions"]["restyled"]), 3)
    case.assertEqual(dry["plan"]["unrequested"], [], "paint removal is what the call asked for")
    removed = case.mutate("vector.fill", document, **preview)
    case.assertEqual(removed["plan_digest"], dry["plan_digest"])
    case.assertEqual(case.success("vector.inspect", read)["strokes"], strokes)
    case.assertEqual({row["style_id"] for row in _regions(case, document, target)["regions"]}, {0})
    _fill(case, document, target, paint, [everything])
    delete = _edit(target, [{"action": "delete", "index": 1}])
    refused = case.failure("vector.edit", case.write_params(document, delete))
    case.assertEqual(refused["code"], "losses_not_accepted")
    case.assertIn("painted_region_lost", refused["details"]["missing"])
    lost = refused["details"]["plan"]["regions"]["lost"]
    case.assertTrue(lost and all(row["style_id"] == paint for row in lost), lost)


@acceptance_case
def ambiguous_open_and_incompatible_fill_outcomes(case: NativeAcceptance) -> None:
    """Ambiguous points, open contours, empty space and a stroke style on regions are refused.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Outcomes")
    target = _ring(case, document, "Ring")
    paint = _style(case, document, target["level_id"], RED)
    resolve = {"query": "point", "point": {"x": 0, "y": 5.9}}
    edge = _regions(case, document, target, **resolve)["point"]
    case.assertEqual(edge["outcome"], "on_boundary")
    case.assertEqual(edge["on_boundary_stroke_indices"], [0])
    before = _digest(case, document, target)
    error = _refused(
        case,
        document,
        _fill_params(target, paint, [_point(0, 5.9)], on_boundary="refuse"),
        "unsupported_target",
    )
    case.assertEqual(error["details"]["reason"], "on_boundary")
    case.assertEqual(error["details"]["target_index"], 0)
    outside = _fill_params(target, paint, [_point(0, 5), _point(12, 12)])
    error = _refused(case, document, outside, "not_found")
    case.assertEqual(error["details"]["reason"], "outside_all_regions")
    case.assertEqual(error["details"]["target_index"], 1)
    case.assertEqual(_digest(case, document, target), before, "a refused batch changed the drawing")
    removal = _fill_params(target, 0, [_point(0, 5.9)], kind="lines")
    error = _refused(case, document, removal, "unsupported_style")
    case.assertEqual(error["details"]["reason"], "paint_removal_areas_only")
    toward = _fill_params(
        target, paint, [_point(0, 5.9)], kind="lines_and_areas", on_boundary="refuse"
    )
    case.assertTrue(
        case.mutate("vector.fill", document, **toward)["changed"], "a stroke fills first"
    )
    _overlap_outcomes(case, document)


def _overlapping_groups(case: NativeAcceptance, document: str, target: dict) -> None:
    """Two one-stroke groups whose squares overlap.

    Strokes that intersect cannot be grouped apart, so the groups are made from two apart
    squares and then moved over each other: strokes of different groups never intersect.
    """
    apart = [_add(_square(2, 0.25, (-8, 0))), _add(_square(2, 0.25, (8, 0)))]
    case.mutate("vector.edit", document, **_edit(target, apart))
    for first in (0, 1):
        group = {"sharing": "all_exposures", "first_index": first, "count": 1}
        case.mutate("vector.group.create", document, **target, **group)
    moved = [
        {"action": "update", "index": index, "style_id": 1, "closed": True, "points": points}
        for index, points in enumerate((_square(4, 0.25, (-2, 0)), _square(4, 0.25, (2, 0))))
    ]
    plan = case.mutate("vector.edit", document, **_edit(target, moved), dry_run=True)
    accepted = {"plan_digest": plan["plan_digest"]}
    if plan["plan"]["unrequested"]:
        accepted["accept_losses"] = plan["plan"]["unrequested"]
    case.mutate("vector.edit", document, **_edit(target, moved), **accepted)


def _overlap_outcomes(case: NativeAcceptance, document: str) -> None:
    """Two groups whose regions overlap: refuse by default, topmost lists what it covers."""
    target = _drawing(case, document, "Overlap")
    paint = _style(case, document, target["level_id"], RED)
    _overlapping_groups(case, document, target)
    middle = _regions(case, document, target, query="point", point={"x": 0, "y": 0})["point"]
    case.assertEqual(middle["outcome"], "overlapping_groups")
    case.assertEqual(len(middle["overlapping_groups"]), 2)
    before = _digest(case, document, target)
    request = _fill_params(target, paint, [_point(0, 0)], on_overlap="refuse")
    error = _refused(case, document, request, "unsupported_target")
    case.assertEqual(error["details"]["reason"], "overlapping_groups")
    dry = case.mutate(
        "vector.fill", document, **_fill_params(target, paint, [_point(0, 0)]), dry_run=True
    )
    case.assertEqual(len(dry["plan"]["covered_by_fill"]), 1, "the hidden stroke is listed")
    case.assertEqual(dry["plan"]["unrequested"], [], "paint covering a stroke is the fill's own")
    case.assertEqual(_digest(case, document, target), before)
    done = case.mutate("vector.fill", document, **_fill_params(target, paint, [_point(0, 0)]))
    case.assertEqual(done["filled"][0]["regions_total"], 1)
    case.assertEqual(done["plan_digest"], dry["plan_digest"])


@acceptance_case
def stale_region_or_locked_drawing_refuses_batch(case: NativeAcceptance) -> None:
    """A stale handle refuses the whole batch; a read-only document accepts no fill.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Stale")
    target = _ring(case, document, "Ring")
    paint = _style(case, document, target["level_id"], BLUE)
    handle = _by_depth(_regions(case, document, target))[2]["region_id"]
    crossing = _edit(target, [_add(_path([(-5, 0), (0, 0), (5, 0)], 0.25), closed=False)])
    plan = case.mutate("vector.edit", document, **crossing, dry_run=True)
    accept = {"plan_digest": plan["plan_digest"]}
    if plan["plan"]["unrequested"]:
        accept["accept_losses"] = plan["plan"]["unrequested"]
    case.mutate("vector.edit", document, **crossing, **accept)
    before = _digest(case, document, target)
    batch = [_point(-4.8, 3), {"region_id": handle}]
    error = _refused(case, document, _fill_params(target, paint, batch), "stale_handle")
    case.assertEqual(error["details"]["target_index"], 1)
    case.assertEqual(_digest(case, document, target), before, "a batch was applied in part")
    package = _save(case, document, "locked")
    _scene, read_only = _open_read_only(case, package, "locked")
    level = case.worker.call("scene.summary", {"document_id": read_only})["result"]["levels"][0]
    params = {
        "document_id": read_only,
        "expected_revision": "0",
        "operation_id": "locked-fill",
        **_fill_params({"level_id": level["level_id"], "drawing_id": DRAWING}, paint, batch),
    }
    response = case.worker.call("vector.fill", params)
    case.assertEqual(response["error"]["code"], "read_only_document", response)
    discard(case, case.worker, read_only)


def _contour(case: NativeAcceptance, document: str) -> dict[str, Any]:
    """A square outline with a gap of 3 units between two ends of radius 1."""
    target = _drawing(case, document, "Contour")
    corners = [(1.5, -6), (6, -6), (6, 6), (-6, 6), (-6, -6), (-1.5, -6)]
    case.mutate("vector.edit", document, **_edit(target, [_add(_path(corners, 1), closed=False)]))
    return target


@acceptance_case
def gap_closure_never_beyond_stated_tolerance(case: NativeAcceptance) -> None:
    """A fill never closes a gap; the tolerance that would is reported, never applied.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Gap")
    target = _contour(case, document)
    paint = _style(case, document, target["level_id"], GOLD)
    open_point = {"query": "point", "point": {"x": 0, "y": 0}}
    point = _regions(case, document, target, **open_point)
    case.assertEqual(point["regions"], [])
    case.assertEqual(point["point"]["outcome"], "open_contour")
    required = point["point"]["required_gap_tolerance_centi"]
    case.assertEqual(required, 225, "the native point-to-point rule: 3 * 3 / (1 + 1) ** 2")
    before = _digest(case, document, target)
    error = _refused(case, document, _fill_params(target, paint, [_point(0, 0)]), "not_found")
    case.assertEqual(error["details"]["reason"], "open_contour")
    case.assertEqual(error["details"]["required_gap_tolerance_centi"], required)
    other = _fill_params(target, paint, [_point(0, 0)], gap_tolerance_centi=required)
    stale = _refused(case, document, other, "stale_target")
    case.assertEqual(stale["details"]["gap_tolerance_centi"], 115)
    case.assertEqual(_digest(case, document, target), before)
    setting = {**target, "sharing": "all_exposures"}
    below = case.mutate(
        "vector.gap_tolerance.set", document, **setting, gap_tolerance_centi=required - 1
    )
    case.assertEqual((below["changed"], below["plan"]["regions"]["created"]), (True, []))
    case.assertEqual(
        _regions(case, document, target, **open_point)["point"]["outcome"], "open_contour"
    )
    dry = case.mutate(
        "vector.gap_tolerance.set", document, **setting, gap_tolerance_centi=required, dry_run=True
    )
    case.assertEqual((dry["changed"], len(dry["plan"]["regions"]["created"])), (False, 1))
    closed = case.mutate(
        "vector.gap_tolerance.set", document, **setting, gap_tolerance_centi=required
    )
    case.assertEqual(closed["plan_digest"], dry["plan_digest"])
    region = _regions(case, document, target, **open_point)
    case.assertEqual(region["point"]["outcome"], "region")
    case.assertTrue(region["regions"][0]["gap_closed"])
    stated = {"gap_tolerance_centi": required}
    done = _fill(case, document, target, paint, [_point(0, 0)], **stated)
    case.assertTrue(done["changed"])
    scene, worker, package = _rendered(case, document, "gap")
    case.assertEqual(_pixel_at(worker, 0, 0), tuple(GOLD.values()), "the closed contour is painted")
    _batch_equals_worker(case, scene, worker, "gap")
    reopened = case.mutate("scene.open", None, path=str(package))["document_id"]
    level = case.success("scene.summary", {"document_id": reopened})["levels"][0]["level_id"]
    found = case.success(
        "drawing.inspect", {"document_id": reopened, "level_id": level, "drawing_id": DRAWING}
    )
    case.assertEqual(found["gap_tolerance_centi"], required, "the hundredth survives a save")


@acceptance_case
def nested_hole_fill_renders_as_the_batch_renderer(case: NativeAcceptance) -> None:
    """A painted nested hole renders as tcomposer renders it; the island and ring stay empty.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Nested")
    ring = _ring(case, document, "Ring")
    paint = _style(case, document, ring["level_id"], RED)
    holes = _by_depth(_regions(case, document, ring))
    _fill(case, document, ring, paint, [{"region_id": holes[1]["region_id"]}])
    skipped = _fill(
        case, document, ring, paint, [{"region_id": holes[1]["region_id"]}], empty_only=True
    )
    case.assertEqual((skipped["changed"], skipped["skipped_not_empty"]), (False, 1))
    scene, worker, _package = _rendered(case, document, "nested")
    case.assertEqual(_pixel_at(worker, -2.6, 0), tuple(RED.values()), "the hole is painted")
    case.assertEqual(_pixel_at(worker, -4.8, 0.5), (0, 0, 0, 0), "the ring stays empty")
    case.assertEqual(_pixel_at(worker, 0, 0), (0, 0, 0, 0), "the island stays empty")
    _batch_equals_worker(case, scene, worker, "nested")


@acceptance_case
def overlapping_group_fill_hides_the_lower_stroke_as_the_batch_renderer(
    case: NativeAcceptance,
) -> None:
    """Paint in the upper of two overlapping groups covers the lower group's stroke.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Overlap")
    target = _drawing(case, document, "Overlap")
    _overlapping_groups(case, document, target)
    paint = _style(case, document, target["level_id"], RED)
    request = _fill_params(target, paint, [_point(0, 0)])
    case.mutate("vector.fill", document, **request)
    scene, worker, _package = _rendered(case, document, "overlap")
    case.assertEqual(_pixel_at(worker, 0, 0), tuple(RED.values()), "the upper group's paint")
    case.assertEqual(_pixel_at(worker, 2, 0), tuple(RED.values()), "the lower stroke is covered")
    _batch_equals_worker(case, scene, worker, "overlap")


@acceptance_case
def fills_in_two_drawings_of_one_level_stay_apart(case: NativeAcceptance) -> None:
    """Each drawing has its own regions and handles; a save and reopen keeps both fills.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Pair")
    first = _drawing(case, document, "Pair")
    second = {"level_id": first["level_id"], "drawing_id": {"number": 2, "suffix": ""}}
    case.mutate("drawing.create", document, **second, format="vector")
    case.mutate("vector.edit", document, **_edit(first, [_add(_square(5, 0.25))]))
    case.mutate("vector.edit", document, **_edit(second, [_add(_square(2, 0.25))]))
    red = _style(case, document, first["level_id"], RED)
    blue = _style(case, document, first["level_id"], BLUE)
    _fill(case, document, first, red, [_point(0, 0)])
    handle = _regions(case, document, second)["regions"][0]["region_id"]
    wrong = _fill_params(first, blue, [{"region_id": handle}])
    case.assertEqual(
        _refused(case, document, wrong, "stale_handle")["details"]["reason"], "other_drawing"
    )
    _fill(case, document, second, blue, [{"region_id": handle}])
    digests = [_digest(case, document, drawing) for drawing in (first, second)]
    case.assertNotEqual(digests[0], digests[1])
    package = _save(case, document, "pair")
    reopened = case.mutate("scene.open", None, path=str(package))["document_id"]
    level = case.success("scene.summary", {"document_id": reopened})["levels"][0]["level_id"]
    for drawing, digest in zip((first, second), digests, strict=True):
        again = {**drawing, "level_id": level}
        case.assertEqual(_digest(case, reopened, again), digest)
        styles = _regions(case, reopened, again)["regions"][0]["style_id"]
        case.assertEqual(styles, red if drawing is first else blue)


@acceptance_case
def nested_group_fill_paints_the_nested_region(case: NativeAcceptance) -> None:
    """A point in a nested group's square fills that square, not the outer group's region.

    Three squares in one group, the last two in a group nested in it; the probe reads the
    plan's region and the pixel of each region, not the centre pixel (journey defect M56).

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Nested fill")
    target = _drawing(case, document, "Nested")
    squares = [
        _add(_square(6, 0.25)),
        _add(_square(1.5, 0.25, (-3, 0))),
        _add(_square(1.5, 0.25, (3, 0))),
    ]
    case.mutate("vector.edit", document, **_edit(target, squares))
    group = {"sharing": "all_exposures", "count": 3, "first_index": 0}
    case.mutate("vector.group.create", document, **target, **group)
    inner = {"sharing": "all_exposures", "count": 2, "first_index": 1, "parent_depth": 1}
    case.mutate("vector.group.create", document, **target, **inner)
    paint = _style(case, document, target["level_id"], RED)
    inside = [_point(-3, 0)]
    before = _digest(case, document, target)
    refused = _fill_params(target, paint, inside, on_overlap="refuse")
    error = _refused(case, document, refused, "unsupported_target")
    case.assertEqual(error["details"]["reason"], "overlapping_groups")
    case.assertEqual(len(error["details"]["point"]["overlapping_groups"]), 2)
    case.assertEqual(_digest(case, document, target), before)
    dry = case.mutate("vector.fill", document, **_fill_params(target, paint, inside), dry_run=True)
    restyled = dry["plan"]["regions"]["restyled"]
    case.assertEqual(len(restyled), 1)
    box = restyled[0]["bbox"]
    case.assertLess(box["x1"] - box["x0"], 4, "the nested square's region, not the outer one")
    case.assertLess(box["x1"], 0)
    done = case.mutate("vector.fill", document, **_fill_params(target, paint, inside))
    case.assertEqual(done["plan_digest"], dry["plan_digest"])
    case.assertEqual(done["filled"][0]["regions_total"], 1)
    scene, worker, _package = _rendered(case, document, "nestedfill")
    case.assertEqual(_pixel_at(worker, -3, 0), tuple(RED.values()), "the nested square")
    case.assertEqual(_pixel_at(worker, 3, 0), (0, 0, 0, 0), "its sibling stays empty")
    case.assertEqual(_pixel_at(worker, 0, 4), (0, 0, 0, 0), "the outer group's region stays empty")
    _batch_equals_worker(case, scene, worker, "nestedfill")


@acceptance_case
def polygon_that_cuts_a_stroke_does_not_recolour_it(case: NativeAcceptance) -> None:
    """A polygon holds a stroke for a lines fill only if it does not cross it (W8-42).

    A diamond of reach 8 cuts the diagonal stroke at (-4, -4) and (4, 4) though it holds its
    middle: nothing is recoloured. A diamond of reach 14 holds the stroke whole.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("CutStroke")
    target = _drawing(case, document, "CutStroke")
    paint = _style(case, document, target["level_id"], RED)
    diagonal = _add(_path([(-5, -5), (5, 5)], 0.25), closed=False)
    case.mutate("vector.edit", document, **_edit(target, [diagonal]))

    def diamond(reach: float) -> dict[str, Any]:
        corners = [(0, -reach), (reach, 0), (0, reach), (-reach, 0)]
        return {"area": {"polygon": [{"x": x, "y": y} for x, y in corners]}}

    def styles() -> list[int]:
        read = {"document_id": document, **target, "offset": 0, "limit": 8}
        return [row["style_id"] for row in case.success("vector.inspect", read)["strokes"]]

    before = _digest(case, document, target)
    cut = _fill(case, document, target, paint, [diamond(8)], kind="lines")
    case.assertEqual((cut["changed"], cut["filled"][0]["strokes_total"]), (False, 0))
    case.assertEqual(
        _digest(case, document, target), before, "a cutting polygon changed the drawing"
    )
    case.assertEqual(styles(), [1])
    around = _fill(case, document, target, paint, [diamond(14)], kind="lines")
    case.assertEqual((around["changed"], around["filled"][0]["strokes_total"]), (True, 1))
    case.assertEqual(styles(), [paint])


@acceptance_case
def vector_fill_tools_declare_their_plans(case: NativeAcceptance) -> None:
    """The fill tools offer dry runs; vector.regions is a read in the vector toolset.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    names = ["vector.fill", "vector.gap_tolerance.set", "vector.regions"]
    described = {
        row["name"]: row for row in case.success("tool.describe", {"names": names})["tools"]
    }
    case.assertEqual(described["vector.fill"]["effects"]["dry_run"], "plan_only")
    case.assertEqual(described["vector.gap_tolerance.set"]["effects"]["dry_run"], "plan_only")
    case.assertEqual(described["vector.regions"]["effects"]["class"], "read")
    case.assertEqual(described["vector.regions"]["toolset"], "vector")
    case.assertEqual(described["vector.gap_tolerance.set"]["toolset"], "vector")
    case.assertEqual(described["vector.fill"]["toolset"], "vector")
