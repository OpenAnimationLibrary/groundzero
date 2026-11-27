"""Vector geometry and width (w5-vector slice VG).

`vector.shape.add` adds rectangles, ellipses and polygons as editable native strokes;
`vector.stroke.edit` splits, joins, closes and reverses strokes and states how fills, groups,
width, opacity and outline travel; `vector.edit` sets width by normalized arc position and never
turns Line Art into Colour Art. Every case ends with the verification rule of the contract
(section 7): the drawing reopens with the same digest and reads, the editor's loader reads the
same digest, and the worker and the batch renderer draw it alike.
"""

from __future__ import annotations

from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_native_oracle import OracleError, compare_files, find_tcomposer, render_with_tcomposer
from mcp_scene_access_cases import _project, discard, open_scene, project_id
from mcp_studio_palette_cases import call
from mcp_vector_base_cases import (
    DIGEST,
    DRAWING,
    FILL,
    ISLAND,
    _digest,
    _drawing,
    _pixel,
    _render,
    _style,
    _without_ids,
)

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

OUTLINE = {"cap": "round", "join": "round", "miter_lower": 0, "miter_upper": 4}
CLEAR = (0, 0, 0, 0)
SCALE = 2.25


def _shape(target: dict[str, Any], form: dict[str, Any], **extra: Any) -> dict[str, Any]:
    """Arguments of vector.shape.add for a Line Art shape at the origin, unless overridden."""
    shape = {"center": {"x": 0, "y": 0}, "rotation_degrees": 0, **form}
    args = {
        **target,
        "sharing": "all_exposures",
        "shape": shape,
        "role": "line_art",
        "radius": 0.25,
        "style_id": 1,
        "outline": OUTLINE,
        "winding": "counterclockwise",
        "auto_group": False,
        "fill_style_id": None,
    }
    return {**args, **extra}


def _stroke_edit(target: dict[str, Any], operation: str, **fields: Any) -> dict[str, Any]:
    return {**target, "sharing": "all_exposures", "operation": operation, **fields}


def _edit(target: dict[str, Any], edits: list[dict[str, Any]]) -> dict[str, Any]:
    return {
        **target,
        "coordinate_space": "drawing_native",
        "sharing": "all_exposures",
        "edits": edits,
    }


def _line(radius: float, y: float = 0, outline: dict | None = None) -> dict[str, Any]:
    points = [{"x": x, "y": y, "thickness": radius} for x in (-6, -3, 0, 3, 6)]
    edit = {"action": "add", "style_id": 1, "closed": False, "points": points}
    return {**edit, "outline": outline} if outline else edit


def _open_stroke(style: int, *points: tuple[float, float]) -> dict[str, Any]:
    """An open Line Art stroke of radius 1 through the given control points."""
    controls = [{"x": x, "y": y, "thickness": 1} for x, y in points]
    return {"action": "add", "style_id": style, "closed": False, "points": controls}


def _width(index: int, **width: Any) -> dict[str, Any]:
    return {"action": "set_width", "index": index, "width": width}


def _profile(*knots: tuple[float, float]) -> list[dict[str, float]]:
    return [{"position": position, "radius": radius} for position, radius in knots]


def _strokes(case: NativeAcceptance, document: str, target: dict) -> list[dict[str, Any]]:
    read = {"document_id": document, **target, "limit": 128, "include_width": True}
    return case.success("vector.inspect", read)["strokes"]


def _radii(stroke: dict[str, Any]) -> list[float]:
    return [sample["radius"] for sample in stroke["width_samples"]]


def _at(x: float, y: float) -> tuple[int, int]:
    """The pixel of a drawing point: 2.25 pixels per unit, origin at (16, 16)."""
    return int(16 + x * SCALE), int(16 - y * SCALE)


def _verify(
    case: NativeAcceptance,
    document: str,
    target: dict[str, Any],
    name: str,
    expected: list[tuple[tuple[float, float], tuple[int, ...]]],
) -> None:
    """Save, reopen, read with the editor's loader and render with both renderers.

    Args:
        case: The acceptance fixture.
        document: The edited document.
        target: Its level and drawing.
        name: A short name for the package and the scene folder.
        expected: Drawing points with the RGBA the render must show there.
    """
    strokes = _strokes(case, document, target)
    digest = _digest(case, document, target)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / name))
    package = Path(saved["package_directory"])
    reopened = case.mutate("scene.open", None, path=str(package))["document_id"]
    level = case.success("scene.summary", {"document_id": reopened})["levels"][0]["level_id"]
    again = {"level_id": level, "drawing_id": DRAWING}
    case.assertEqual(_digest(case, reopened, again), digest)
    # Native stroke ids are per process; everything else reads back as saved.
    case.assertEqual(_without_ids(_strokes(case, reopened, again)), _without_ids(strokes))
    scene = _project(package, case.inputs / name, name, "drawings")
    opened = open_scene(case, case.worker, scene, project_id(case, case.worker, name))
    read_only = opened["document_id"]
    rows = call(case, case.worker, "scene.summary", {"document_id": read_only})["levels"]
    params = {"document_id": read_only, "level_id": rows[0]["level_id"], "drawing_id": DRAWING}
    case.assertEqual(call(case, case.worker, "drawing.inspect", params)["content_digest"], digest)
    worker = _render(case, read_only, case.directory / f"{name}-worker")
    discard(case, case.worker, read_only)
    for point, colour in expected:
        case.assertEqual(_pixel(worker, *_at(*point)), colour, f"pixel at {point}")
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


def _close(case: NativeAcceptance, got: list[float], want: list[float]) -> None:
    """Radii agree within the PLI radius step (255 steps of the stroke's largest radius)."""
    case.assertEqual(len(got), len(want))
    for left, right in zip(got, want, strict=True):
        case.assertAlmostEqual(left, right, delta=0.02)


@acceptance_case
def shapes_are_editable_native_strokes(case: NativeAcceptance) -> None:
    """Rectangles, polygons and ellipses arrive as closed native strokes, grouped and filled.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Shapes")
    target = _drawing(case, document, "Shapes")
    paint = _style(case, document, target["level_id"], FILL)
    island = _style(case, document, target["level_id"], ISLAND)
    rectangle = {"kind": "rectangle", "width": 5, "height": 6, "center": {"x": -3.5, "y": 0}}
    butt = {"cap": "butt", "join": "miter", "miter_lower": 0, "miter_upper": 4}
    added = case.mutate(
        "vector.shape.add",
        document,
        **_shape(target, rectangle, outline=butt, auto_group=True, fill_style_id=paint),
    )
    case.assertEqual(
        (added["stroke_index"], added["control_point_count"], added["closed"]), (0, 17, True)
    )
    case.assertEqual((added["group_first_index"], added["plan"]["unrequested"]), (0, []))
    case.assertEqual(added["pivot"], {"x": -3.5, "y": 0})
    case.assertEqual(added["start_point"], {"x": -1, "y": 3})
    case.assertRegex(added["filled_region_id"], r"^region_")
    case.assertRegex(added["content_digest"], DIGEST)
    hexagon = {
        "kind": "polygon",
        "radius": 2,
        "sides": 6,
        "rotation_degrees": 15,
        "center": {"x": 3, "y": 0},
    }
    turned = case.mutate(
        "vector.shape.add",
        document,
        **_shape(target, hexagon, winding="clockwise", auto_group=True, fill_style_id=island),
    )
    case.assertEqual((turned["control_point_count"], turned["winding"]), (25, "clockwise"))
    case.assertIsNotNone(turned["filled_region_id"], "clockwise auto fill painted nothing")
    ellipse = {"kind": "ellipse", "radius_x": 1, "radius_y": 0.5, "center": {"x": 3.5, "y": 5.5}}
    case.mutate(
        "vector.shape.add", document, **_shape(target, ellipse, role="colour_art", radius=0)
    )
    strokes = _strokes(case, document, target)
    case.assertEqual([stroke["closed"] for stroke in strokes], [True, True, True])
    case.assertEqual(strokes[0]["outline"], butt)
    case.assertEqual(strokes[2]["role"], "colour_art")
    revision, digest = case.revisions[document], _digest(case, document, target)
    wrong = _shape(target, {"kind": "polygon", "radius": 2, "width": 3})
    refused = case.failure("vector.shape.add", case.write_params(document, wrong))
    case.assertEqual(
        (refused["code"], refused["details"]["reason"]), ("invalid_params", "shape_fields")
    )
    preview = case.write_params(document, {**_shape(target, rectangle), "dry_run": True})
    dry = case.success("vector.shape.add", preview)
    case.assertEqual((dry["changed"], dry["revision"]), (False, revision))
    case.assertEqual(_digest(case, document, target), digest)
    painted = [((-3.5, 0), tuple(FILL.values())), ((3, 0), tuple(ISLAND.values()))]
    _verify(case, document, target, "shapes", [*painted, ((4.5, 5.5), CLEAR)])


@acceptance_case
def split_join_reverse_keep_fill_group_width_opacity(case: NativeAcceptance) -> None:
    """Split a filled loop, reverse, group, join and close it: the paint stays, data travels.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Structure")
    target = _drawing(case, document, "Structure")
    paint = _style(case, document, target["level_id"], FILL)
    rectangle = {"kind": "rectangle", "width": 10, "height": 8}
    case.mutate("vector.shape.add", document, **_shape(target, rectangle))
    profile = _profile((0, 0.25), (0.5, 0.75), (1, 0.25))
    case.mutate("vector.edit", document, **_edit(target, [_width(0, profile=profile)]))
    case.mutate(
        "vector.opacity.profile.set",
        document,
        **target,
        sharing="all_exposures",
        stroke_indices=[0],
        knots=[{"position": 0, "opacity": 0.4}, {"position": 1, "opacity": 0.9}],
    )
    fill = {"coordinate_space": "drawing_native", "sharing": "all_exposures", "x": 0, "y": 0}
    case.mutate("vector.fill", document, **target, **fill, style_id=paint)
    split = case.mutate(
        "vector.stroke.edit",
        document,
        **_stroke_edit(target, "split", index=0, positions=[0.25, 0.75]),
    )
    case.assertEqual((split["result_indices"], split["plan"]["unrequested"]), ([0, 1], []))
    case.assertEqual(
        (split["opacity"], split["width"], split["outline_from"]), ("sliced", "sliced", "source")
    )
    case.assertEqual(split["index_map"], [{"previous_index": 0, "index": 0}])
    pieces = _strokes(case, document, target)
    case.assertEqual([piece["closed"] for piece in pieces], [False, False])
    case.assertTrue(all(piece["opacity_knots"] > 0 for piece in pieces))
    reverse = case.mutate(
        "vector.stroke.edit", document, **_stroke_edit(target, "reverse", index=1)
    )
    case.assertEqual((reverse["opacity"], reverse["width"]), ("reversed", "reversed"))
    reversed_piece = _strokes(case, document, target)[1]
    _close(case, _radii(reversed_piece), list(reversed(_radii(pieces[1]))))
    group = {**target, "sharing": "all_exposures", "first_index": 0, "count": 2}
    case.mutate("vector.group.create", document, **group)
    first = {"index": 0, "end": "end"}
    joined = case.mutate(
        "vector.stroke.edit",
        document,
        **_stroke_edit(
            target,
            "join",
            first=first,
            second={"index": 1, "end": "end"},
            smooth=False,
            keep_properties_of="second",
        ),
    )
    case.assertEqual((joined["result_indices"], joined["group_first_index"]), ([0], 0))
    case.assertEqual((joined["width"], joined["outline_from"]), ("concatenated", "second"))
    case.assertEqual(joined["plan"]["unrequested"], [])
    case.assertEqual((joined["moved_end_points"], joined["endpoint_moved_by"]), ([], None))
    closed = case.mutate("vector.stroke.edit", document, **_stroke_edit(target, "close", index=0))
    case.assertGreaterEqual(closed["endpoint_moved_by"], 0)
    case.assertTrue(_strokes(case, document, target)[0]["closed"])
    _verify(case, document, target, "structure", [((0, 0), tuple(FILL.values()))])


@acceptance_case
def smooth_join_moves_both_ends_and_names_them(case: NativeAcceptance) -> None:
    """A smooth join joins two apart strokes at one joint and says where each end went (M42).

    The dry run names the same moved end points as the join and changes nothing; the joint is
    the control point the joined stroke holds between its far ends; the joint's pixel is inked.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("SmoothJoin")
    target = _drawing(case, document, "SmoothJoin")
    paint = _style(case, document, target["level_id"], FILL)
    corner = [_open_stroke(paint, (-10, 0), (-5, 0), (0, 0))]
    corner.append(_open_stroke(paint, (4, 3), (4, 8), (4, 13)))
    case.mutate("vector.edit", document, **_edit(target, corner))
    ends = {
        "first": {"index": 0, "end": "end"},
        "second": {"index": 1, "end": "start"},
        "keep_properties_of": "first",
    }
    revision, digest = case.revisions[document], _digest(case, document, target)
    preview = _stroke_edit(target, "join", **ends, smooth=True, dry_run=True)
    dry = case.success("vector.stroke.edit", case.write_params(document, preview))
    case.assertEqual((dry["changed"], dry["revision"]), (False, revision))
    case.assertEqual(_digest(case, document, target), digest)
    joined = case.mutate(
        "vector.stroke.edit", document, **_stroke_edit(target, "join", **ends, smooth=True)
    )
    case.assertEqual(joined["moved_end_points"], dry["moved_end_points"])
    first, second = joined["moved_end_points"]
    case.assertEqual((first["stroke"], first["previous_index"], first["end"]), ("first", 0, "end"))
    case.assertEqual(
        (second["stroke"], second["previous_index"], second["end"]), ("second", 1, "start")
    )
    case.assertEqual((first["from"], second["from"]), ({"x": 0, "y": 0}, {"x": 4, "y": 3}))
    joint = first["to"]
    case.assertEqual(second["to"], joint)
    # The native weights exp(-0.01 * length) put the joint at (-0.262, 3.762) for these strokes.
    case.assertAlmostEqual(joint["x"], -0.262, delta=0.02)
    case.assertAlmostEqual(joint["y"], 3.762, delta=0.02)
    farthest = max(first["moved_by"], second["moved_by"])
    case.assertGreater(farthest, 3)
    case.assertAlmostEqual(joined["endpoint_moved_by"], farthest, delta=1e-9)
    case.assertEqual(joined["result_indices"], [0])
    points = _strokes(case, document, target)[0]["points"]
    case.assertEqual(len(_strokes(case, document, target)), 1)
    case.assertEqual(len(points), 5)
    case.assertAlmostEqual(points[2]["x"], joint["x"], delta=1e-6)
    case.assertAlmostEqual(points[2]["y"], joint["y"], delta=1e-6)
    case.assertEqual(
        [(points[0]["x"], points[0]["y"]), (points[4]["x"], points[4]["y"])], [(-10, 0), (4, 13)]
    )
    joint_pixel = ((joint["x"], joint["y"]), tuple(FILL.values()))
    _verify(case, document, target, "smoothjoin", [joint_pixel, ((6, -6), CLEAR)])


@acceptance_case
def width_by_arc_position_separate_from_opacity(case: NativeAcceptance) -> None:
    """Radii at normalized arc positions land on the control points; opacity stays as it was.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Width")
    target = _drawing(case, document, "Width")
    case.mutate("vector.edit", document, **_edit(target, [_line(1)]))
    opacity = {**target, "sharing": "all_exposures", "stroke_indices": [0]}
    case.mutate("vector.opacity.set", document, **opacity, opacity_per_mille=500)
    before = _strokes(case, document, target)[0]
    profile = _profile((0, 0.5), (1, 2.5))
    case.mutate("vector.edit", document, **_edit(target, [_width(0, profile=profile)]))
    stroke = _strokes(case, document, target)[0]
    positions = [sample["position"] for sample in stroke["width_samples"]]
    for got, want in zip(positions, (0, 0.25, 0.5, 0.75, 1), strict=True):
        case.assertAlmostEqual(got, want, delta=1e-9)
    _close(case, _radii(stroke), [0.5, 1, 1.5, 2, 2.5])
    case.assertEqual(
        (stroke["opacity_per_mille"], stroke["opacity_knots"]),
        (before["opacity_per_mille"], before["opacity_knots"]),
    )
    case.mutate("vector.edit", document, **_edit(target, [_width(0, uniform_radius=1.5)]))
    uniform = _radii(_strokes(case, document, target)[0])
    _close(case, uniform, [1.5] * len(uniform))
    _verify(case, document, target, "width", [((0, 3), CLEAR)])


@acceptance_case
def profiles_survive_split_join_reverse_capped_closed(case: NativeAcceptance) -> None:
    """A capped open stroke and a closed one keep their width profile through each edit.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Profiles")
    target = _drawing(case, document, "Profiles")
    butt = {"cap": "butt", "join": "bevel", "miter_lower": 0, "miter_upper": 4}
    case.mutate("vector.edit", document, **_edit(target, [_line(1, -3, butt)]))
    profile = _profile((0, 0.5), (1, 2))
    case.mutate("vector.edit", document, **_edit(target, [_width(0, profile=profile)]))
    whole = _radii(_strokes(case, document, target)[0])
    case.mutate(
        "vector.stroke.edit", document, **_stroke_edit(target, "split", index=0, positions=[0.5])
    )
    halves = _strokes(case, document, target)
    case.assertEqual([half["outline"] for half in halves], [butt, butt])
    case.assertAlmostEqual(_radii(halves[0])[0], whole[0], delta=0.02)
    case.assertAlmostEqual(_radii(halves[1])[-1], whole[-1], delta=0.02)
    case.assertAlmostEqual(_radii(halves[0])[-1], _radii(halves[1])[0], delta=0.02)
    case.mutate("vector.stroke.edit", document, **_stroke_edit(target, "reverse", index=1))
    join = {"first": {"index": 0, "end": "end"}, "second": {"index": 1, "end": "end"}}
    joined = case.mutate(
        "vector.stroke.edit",
        document,
        **_stroke_edit(target, "join", **join, smooth=False, keep_properties_of="first"),
    )
    case.assertEqual(joined["outline_from"], "first")
    rejoined = _strokes(case, document, target)[0]
    case.assertEqual(rejoined["outline"], butt)
    case.assertAlmostEqual(_radii(rejoined)[0], whole[0], delta=0.02)
    case.assertAlmostEqual(_radii(rejoined)[-1], whole[-1], delta=0.02)
    ellipse = {"kind": "ellipse", "radius_x": 2, "radius_y": 1.5, "center": {"x": 0, "y": 3}}
    case.mutate("vector.shape.add", document, **_shape(target, ellipse))
    loop = _profile((0, 0.25), (0.5, 1), (1, 0.25))
    case.mutate("vector.edit", document, **_edit(target, [_width(1, profile=loop)]))
    radii = _radii(_strokes(case, document, target)[1])
    case.mutate("vector.stroke.edit", document, **_stroke_edit(target, "reverse", index=1))
    flipped = _strokes(case, document, target)[1]
    case.assertTrue(flipped["closed"])
    _close(case, _radii(flipped), list(reversed(radii)))
    ends = _width(1, profile=_profile((0, 0.25), (1, 1)))
    refused = case.failure("vector.edit", case.write_params(document, _edit(target, [ends])))
    case.assertEqual(refused["details"]["reason"], "closed_ends_differ")
    _verify(case, document, target, "profiles", [((6.5, 6.5), CLEAR)])


@acceptance_case
def reset_width_never_makes_colour_art(case: NativeAcceptance) -> None:
    """A width write keeps Line Art at 0.05 or more and refuses Colour Art.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Roles")
    target = _drawing(case, document, "Roles")
    case.mutate("vector.edit", document, **_edit(target, [_line(1), _line(0, 3)]))
    digest = _digest(case, document, target)
    # Below the 0.05 floor is outside the input schema of set_width.
    for width in ({"uniform_radius": 0}, {"profile": _profile((0, 0.01), (1, 1))}):
        params = case.write_params(document, _edit(target, [_width(0, **width)]))
        case.schema_failure("vector.edit", params)
    colour = _edit(target, [_width(1, uniform_radius=2)])
    refused = case.failure("vector.edit", case.write_params(document, colour))
    case.assertEqual(
        (refused["code"], refused["details"]["reason"]), ("unsupported_target", "colour_art_width")
    )
    case.assertEqual(_digest(case, document, target), digest)
    floor = case.mutate("vector.edit", document, **_edit(target, [_width(0, uniform_radius=0.05)]))
    case.assertEqual((floor["plan"]["roles"], floor["plan"]["unrequested"]), ([], []))
    roles = [stroke["role"] for stroke in _strokes(case, document, target)]
    case.assertEqual(roles, ["line_art", "colour_art"])
    _verify(case, document, target, "roles", [((0, 3), CLEAR)])
