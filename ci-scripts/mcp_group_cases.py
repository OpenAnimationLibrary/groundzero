"""Exercise native vector grouping and stacking through the real worker and PLI renderer."""

from __future__ import annotations

import base64
import sys
from itertools import pairwise
from typing import TYPE_CHECKING, Any

import mcp_vector_roles_cases as roles
from mcp_case import acceptance_case
from mcp_png import Pixel, decode_png

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DRAWING = {"number": 1, "suffix": ""}
COLORS: tuple[Pixel, ...] = ((210, 40, 60, 255), (40, 160, 220, 255), (40, 190, 80, 255))
SIZE = 256
SCALE = SIZE / (1.2 * 53.33333)


def _rectangle(x: float) -> dict[str, Any]:
    points = (
        (x - 5, -5),
        (x, -5),
        (x + 5, -5),
        (x + 5, 0),
        (x + 5, 5),
        (x, 5),
        (x - 5, 5),
        (x - 5, 0),
        (x - 5, -5),
    )
    return {
        "action": "add",
        "style_id": 1,
        "closed": True,
        "points": [{"x": px, "y": py, "thickness": 1} for px, py in points],
    }


def _new_scene(case: NativeAcceptance) -> tuple[str, dict[str, Any], list[int]]:
    document = case.mutate(
        "scene.create",
        None,
        name="Native groups",
        width_px=64,
        height_px=64,
        width_in=1.2,
        height_in=1.2,
        frame_rate=24,
    )["document_id"]
    level = case.mutate("level.create", document, name="Grouped artwork", format="vector")
    target = {"level_id": level["level_id"], "drawing_id": DRAWING}
    case.mutate("drawing.create", document, **target, format="vector")
    styles = []
    for color in COLORS:
        result = case.mutate(
            "palette.create_style",
            document,
            level_id=target["level_id"],
            name="Group paint",
            color=dict(zip("rgba", color, strict=True)),
        )
        styles.append(result["style_id"])
    column = case.mutate("column.create", document, name="Shared drawing")
    case.mutate(
        "column.expose", document, **target, column_id=column["column_id"], start_frame=0, length=2
    )
    return document, target, styles


def _edit(
    case: NativeAcceptance, document: str, target: dict[str, Any], edits: list[dict[str, Any]]
) -> None:
    case.mutate(
        "vector.edit",
        document,
        **target,
        coordinate_space="drawing_native",
        sharing="all_exposures",
        edits=edits,
    )


def _fill(
    case: NativeAcceptance, document: str, target: dict[str, Any], x: float, style: int
) -> None:
    case.mutate(
        "vector.fill",
        document,
        **target,
        coordinate_space="drawing_native",
        sharing="all_exposures",
        x=x,
        y=0,
        style_id=style,
    )


def _fixture(case: NativeAcceptance) -> tuple[str, dict[str, Any], list[int]]:
    document, target, styles = _new_scene(case)
    _edit(case, document, target, [_rectangle(x) for x in (-16, 0, 16)])
    for x, style in zip((-16, 0, 16), styles, strict=True):
        _fill(case, document, target, x, style)
    return document, target, styles


def _structure(case: NativeAcceptance, document: str, target: dict[str, Any]) -> dict[str, Any]:
    return case.success("vector.structure", {"document_id": document, **target})


def _geometry(
    case: NativeAcceptance, document: str, target: dict[str, Any]
) -> list[dict[str, Any]]:
    return case.success("vector.inspect", {"document_id": document, **target, "limit": 128})[
        "strokes"
    ]


def _preview(case: NativeAcceptance, document: str, frame: int = 0) -> list[Pixel]:
    job = case.mutate("render.preview", document, frame=frame, width=SIZE, height=SIZE)
    state = case.wait_job(job["job_id"])
    case.assertEqual(state["status"], "completed", state)
    case.assertIs(state["writers_closed"], True)
    artifact = case.success("job.result", {"job_id": job["job_id"]})["artifacts"][0]
    result = case.success("artifact.read", {"artifact_id": artifact["artifact_id"]})
    width, height, pixels = decode_png(base64.b64decode(result["image"]["data"], validate=True))
    case.assertEqual((width, height), (SIZE, SIZE))
    return pixels


def _sample(pixels: list[Pixel], x: float, y: float = 0) -> Pixel:
    return pixels[round(SIZE / 2 - y * SCALE) * SIZE + round(SIZE / 2 + x * SCALE)]


def _group(first: int, count: int, index: int = 0) -> dict[str, Any]:
    return {"index": index, "parent_index": None, "first_index": first, "count": count, "depth": 1}


def _spans(case: NativeAcceptance, groups: list[dict[str, Any]]) -> list[dict[str, Any]]:
    """The spans without their content digests, which every span must carry."""
    spans = []
    for group in groups:
        case.assertRegex(group["content_digest"], r"^sha256:[0-9a-f]{64}$")
        spans.append({key: value for key, value in group.items() if key != "content_digest"})
    return spans


def _mutate(
    case: NativeAcceptance,
    document: str,
    target: dict[str, Any],
    method: str,
    params: dict[str, int],
) -> dict[str, Any]:
    before = _geometry(case, document, target)
    result = case.mutate(method, document, **target, sharing="all_exposures", **params)
    after = _geometry(case, document, target)
    case.assertEqual(result["scope"], "detached")
    case.assertIs(result["undo_available"], False)
    case.assertEqual(result["geometry_indices_invalidated"], result["changed"])
    case.assertEqual(result["stroke_count"], len(before))
    case.assertEqual(len(result["order_mapping"]), len(before))
    for index, mapping in enumerate(result["order_mapping"]):
        case.assertEqual(mapping["previous_index"], index)
        case.assertEqual(mapping["native_id"], before[index]["native_id"])
        expected = {**before[index], "index": mapping["index"]}
        case.assertEqual(after[mapping["index"]], expected)
    case.assertEqual(result["groups"], _structure(case, document, target)["groups"])
    return result


def _check_reopened_pixels(
    case, directory: str, pixels: list[Pixel], restored: list[Pixel]
) -> None:
    """Allow adjacent quantizations of black ink on overlap edges."""
    case.assertEqual(len(pixels), len(restored))
    for index, (old, new) in enumerate(zip(pixels, restored, strict=True)):
        if old == new:
            continue
        if sys.platform != "darwin" or directory != "overlap-order":
            case.fail(f"Reopened pixel {index} changed from {old} to {new}")
        # The red fill (210, 40, 60) under black ink gives half-integer
        # red at quarter and three-quarter coverage. Only red may round.
        if {old, new} in (
            {(52, 10, 15, 255), (53, 10, 15, 255)},
            {(157, 30, 45, 255), (158, 30, 45, 255)},
        ):
            continue
        if (
            old[:3] == new[:3] == (0, 0, 0)
            and 0 < old[3] < 255
            and 0 < new[3] < 255
            and abs(old[3] - new[3]) == 1
        ):
            continue
        case.fail(f"Reopened pixel {index} changed from {old} to {new}")


def _reopen(
    case: NativeAcceptance, document: str, target: dict[str, Any], directory: str
) -> tuple[str, dict[str, Any]]:
    before = _structure(case, document, target)
    geometry = _geometry(case, document, target)
    pixels = _preview(case, document)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / directory))
    case.mutate("scene.discard", document)
    opened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    summary = case.success("scene.summary", {"document_id": opened})
    target = {**target, "level_id": summary["levels"][0]["level_id"]}
    actual = _structure(case, opened, target)
    for key in ("stroke_count", "groups", "order", "inside_group_depth", "write_admission"):
        case.assertEqual(actual[key], before[key], key)
    for prior, current in zip(geometry, _geometry(case, opened, target), strict=True):
        case.assertEqual(
            {k: v for k, v in prior.items() if k != "native_id"},
            {k: v for k, v in current.items() if k != "native_id"},
        )
    restored = _preview(case, opened)
    _check_reopened_pixels(case, directory, pixels, restored)
    _check_reopened_pixels(case, directory, pixels, _preview(case, opened, 1))
    return opened, target


def _compound(
    case: NativeAcceptance, document: str, target: dict[str, Any], style: int
) -> tuple[str, dict[str, Any]]:
    groups = _structure(case, document, target)["groups"]
    case.mutate(
        "vector.transform",
        document,
        **target,
        coordinate_space="drawing_native",
        sharing="all_exposures",
        thickness_mode="preserve",
        matrix={"a11": 1, "a12": 0, "a13": 2, "a21": 0, "a22": 1, "a23": 0},
    )
    color = (230, 130, 30, 255)
    case.mutate(
        "palette.update_style",
        document,
        level_id=target["level_id"],
        style_id=style,
        color=dict(zip("rgba", color, strict=True)),
    )
    renamed = {"number": 7, "suffix": "ab"}
    case.mutate(
        "drawing.renumber",
        document,
        level_id=target["level_id"],
        sharing="all_exposures",
        mapping=[{"drawing_id": target["drawing_id"], "destination_drawing_id": renamed}],
    )
    target = {**target, "drawing_id": renamed}
    # The move changes the strokes, so their spans keep only their place.
    moved = _structure(case, document, target)["groups"]
    case.assertEqual(_spans(case, moved), _spans(case, groups))
    case.assertEqual(_sample(_preview(case, document), -14), color)
    return _reopen(case, document, target, "grouped-compound")


@acceptance_case(shared_worker=True)
def vector_groups_preserve_paint_and_roundtrip(case: NativeAcceptance) -> None:
    """Preserve held drawings, native IDs and pixels through grouping and a compound save.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, target, styles = _fixture(case)
    clone_id = {"number": 2, "suffix": "b"}
    case.mutate("drawing.clone", document, **target, destination_drawing_id=clone_id)
    clone = {**target, "drawing_id": clone_id}
    clone_geometry = _geometry(case, document, clone)
    pixels = _preview(case, document)
    for x, color in zip((-16, 0, 16), COLORS, strict=True):
        case.assertEqual(_sample(pixels, x), color)
    result = _mutate(case, document, target, "vector.group.create", {"first_index": 0, "count": 2})
    case.assertEqual(_spans(case, result["groups"]), [_group(0, 2)])
    result = _mutate(
        case,
        document,
        target,
        "vector.order.move",
        {"first_index": 0, "count": 2, "before_index": 3},
    )
    case.assertEqual(_spans(case, result["groups"]), [_group(1, 2)])
    case.assertEqual([entry["index"] for entry in result["order_mapping"]], [1, 2, 0])
    case.assertEqual(_geometry(case, document, clone), clone_geometry)
    case.assertEqual(_structure(case, document, clone)["groups"], [])
    case.assertEqual(_preview(case, document), pixels)
    case.assertEqual(_preview(case, document, 1), pixels)
    document, target = _compound(case, document, target, styles[0])
    result = _mutate(case, document, target, "vector.group.remove", {"first_index": 1})
    case.assertEqual(result["groups"], [])
    _reopen(case, document, target, "ungrouped")


def _reject(
    case: NativeAcceptance,
    document: str,
    target: dict[str, Any],
    method: str,
    params: dict[str, Any],
    *,
    code: str,
) -> None:
    before = _structure(case, document, target)
    geometry = _geometry(case, document, target)
    request = case.write_params(document, {**target, "sharing": "all_exposures", **params})
    error = case.failure(method, request)
    case.assertEqual(error["code"], code, error)
    case.assertEqual(_structure(case, document, target), before)
    case.assertEqual(_geometry(case, document, target), geometry)


@acceptance_case(shared_worker=True)
def vector_groups_reject_partial_boundaries(case: NativeAcceptance) -> None:
    """Reject a private native edit that would erase a multi-stroke painted region.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, target, styles = _new_scene(case)
    corners = ((-5, -5), (5, -5), (5, 5), (-5, 5), (-5, -5))
    edits = []
    for first, last in pairwise(corners):
        points = (first, ((first[0] + last[0]) / 2, (first[1] + last[1]) / 2), last)
        edits.append(
            {
                "action": "add",
                "style_id": 1,
                "closed": False,
                "points": [{"x": x, "y": y, "thickness": 1} for x, y in points],
            }
        )
    _edit(case, document, target, edits)
    _fill(case, document, target, 0, styles[0])
    pixels = _preview(case, document)
    case.assertEqual(_sample(pixels, 0), COLORS[0])
    _reject(
        case,
        document,
        target,
        "vector.group.create",
        {"first_index": 0, "count": 2},
        code="unsupported_grouping",
    )
    case.assertEqual(_preview(case, document), pixels)
    result = _mutate(case, document, target, "vector.group.create", {"first_index": 0, "count": 4})
    case.assertEqual(_spans(case, result["groups"]), [_group(0, 4)])
    case.assertEqual(_preview(case, document), pixels)
    _reopen(case, document, target, "whole-boundary")


@acceptance_case(shared_worker=True)
def vector_order_preserves_groups_and_stacking(case: NativeAcceptance) -> None:
    """Move independent overlapping painted groups and verify the intended visible overlap.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, target, styles = _new_scene(case)
    for index, x in enumerate((-3, 3)):
        _edit(case, document, target, [_rectangle(x)])
        _fill(case, document, target, x, styles[index])
        _mutate(case, document, target, "vector.group.create", {"first_index": index, "count": 1})
    before = _preview(case, document)
    case.assertEqual(_sample(before, 0), COLORS[1])
    result = _mutate(
        case,
        document,
        target,
        "vector.order.move",
        {"first_index": 0, "count": 1, "before_index": 2},
    )
    case.assertEqual(_spans(case, result["groups"]), [_group(0, 1), _group(1, 1, 1)])
    after = _preview(case, document)
    case.assertNotEqual(after, before)
    case.assertEqual(_sample(after, 0), COLORS[0])
    for pixels in (before, after):
        case.assertEqual(_sample(pixels, -5), COLORS[0])
        case.assertEqual(_sample(pixels, 5), COLORS[1])
    _reopen(case, document, target, "overlap-order")


def _bad_ranges(case: NativeAcceptance, document: str, target: dict[str, Any]) -> None:
    cases = (
        ("vector.group.create", {"first_index": 0, "count": 1}, "unsupported_grouping"),
        # A root range of a whole group and a stroke now nests (D-NG-9); half of one does not.
        ("vector.group.create", {"first_index": 1, "count": 2}, "unsupported_grouping"),
        ("vector.group.remove", {"first_index": 1}, "invalid_params"),
        ("vector.group.remove", {"first_index": 2}, "not_found"),
        (
            "vector.order.move",
            {"first_index": 0, "count": 1, "before_index": 3},
            "unsupported_grouping",
        ),
        (
            "vector.order.move",
            {"first_index": 2, "count": 1, "before_index": 1},
            "unsupported_grouping",
        ),
        ("vector.order.move", {"first_index": 0, "count": 2, "before_index": 4}, "invalid_params"),
        ("vector.group.create", {"first_index": 0, "count": 0}, case.schema_code()),
        ("vector.group.create", {"first_index": 0, "count": 4097}, case.schema_code()),
        (
            "vector.group.create",
            {"first_index": 0, "count": 1, "drawing_id": {"number": 999, "suffix": ""}},
            "not_found",
        ),
        (
            "vector.group.create",
            {"first_index": 0, "count": 1, "sharing": "one_exposure"},
            case.schema_code(),
        ),
        ("vector.group.create", {"first_index": 3, "count": 1}, "invalid_params"),
        ("vector.group.create", {"first_index": 0.5, "count": 1}, case.schema_code()),
        ("vector.group.create", {"first_index": 0, "count": 1, "extra": 1}, case.schema_code()),
    )
    for method, params, code in cases:
        with case.subTest(method=method, params=params):
            _reject(case, document, target, method, params, code=code)


@acceptance_case(shared_worker=True)
def vector_group_noops_and_rejections(case: NativeAcceptance) -> None:
    """Keep revisions and native state unchanged for exact no-ops and invalid selections.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, target, _ = _fixture(case)
    stale = case.write_params(
        document, {**target, "sharing": "all_exposures", "first_index": 0, "count": 2}
    )
    _mutate(case, document, target, "vector.group.create", {"first_index": 0, "count": 2})
    before = _structure(case, document, target)
    revision = case.revisions[document]
    noops = [("vector.group.create", {"first_index": 0, "count": 2})]
    noops.extend(
        ("vector.order.move", {"first_index": 0, "count": 2, "before_index": index})
        for index in range(3)
    )
    for method, params in noops:
        result = _mutate(case, document, target, method, params)
        case.assertIs(result["changed"], False)
        case.assertEqual(case.revisions[document], revision)
    case.assertEqual(case.failure("vector.group.create", stale)["code"], "revision_conflict")
    case.assertEqual(_structure(case, document, target), before)
    _bad_ranges(case, document, target)
    _raster_rejection(case, document, target)
    _mutate(case, document, target, "vector.group.remove", {"first_index": 0})
    result = _mutate(
        case,
        document,
        target,
        "vector.order.move",
        {"first_index": 0, "count": 2, "before_index": 3},
    )
    case.assertEqual([entry["index"] for entry in result["order_mapping"]], [1, 2, 0])
    case.assertEqual(result["groups"], [])


def _raster_rejection(case: NativeAcceptance, document: str, target: dict[str, Any]) -> None:
    level = case.mutate("level.create", document, name="Raster target", format="rgba8")
    raster = {"level_id": level["level_id"], "drawing_id": DRAWING}
    case.mutate("drawing.create", document, **raster, format="rgba8", width=2, height=2, dpi=120)
    _reject(
        case,
        document,
        target,
        "vector.group.create",
        {**raster, "first_index": 0, "count": 1},
        code="unsupported_type",
    )


# ---- Flat group copy and transform options (w5-vector slice VR) -------------


def _copy_source(case: NativeAcceptance) -> tuple[str, dict[str, Any], dict[str, Any], int]:
    """A painted square grouped with a segment below it, beside an ungrouped segment."""
    document = case.create("Group copy")
    source = roles.target_of(roles.drawing(case, document, "Art"))
    ink = roles.style(case, document, source["level_id"], roles.INK)
    paint = roles.style(case, document, source["level_id"], roles.FILL)
    roles.add(
        case,
        document,
        source,
        [
            roles.square(2.5, 0.5, ink, (-4, 3)),
            roles.segment((-6, -2), (-2, -2), ink),
            roles.segment((3, 6), (6, 6), ink),
        ],
    )
    roles.fill(case, document, source, (-4, 3), paint)
    case.mutate(
        "vector.group.create", document, **source, sharing="all_exposures", first_index=0, count=2
    )
    return document, source, {"ink": ink, "paint": paint}, paint


def _copy(source: dict, first: int, count: int, destination: dict, **extra: Any) -> dict[str, Any]:
    return {
        "sharing": "all_exposures",
        "source": {**source, "first_index": first, "count": count},
        "destination": destination,
        **extra,
    }


def _refuse_copy(
    case: NativeAcceptance, document: str, params: dict, code: str, reason: str
) -> dict[str, Any]:
    destination = {key: params["destination"][key] for key in ("level_id", "drawing_id")}
    before = roles.digest(case, document, destination)
    error = case.failure("vector.strokes.copy", case.write_params(document, params))
    case.assertEqual((error["code"], error["details"].get("reason")), (code, reason), error)
    case.assertEqual(roles.digest(case, document, destination), before)
    return error


def _refuse_copy_into_nested_group(
    case: NativeAcceptance, document: str, source: dict, ink: int
) -> None:
    """A destination between a nested group and its parent's own stroke splits the parent."""
    nested = {**source, "drawing_id": {"number": 4, "suffix": ""}}
    case.mutate("drawing.create", document, **nested, format="vector")
    segments = [roles.segment((-6, y), (6, y), ink) for y in (-9, -8, -7)]
    roles.add(case, document, nested, segments)
    for count in (2, 3):
        case.mutate(
            "vector.group.create",
            document,
            **nested,
            sharing="all_exposures",
            first_index=0,
            count=count,
        )
    between = _copy(source, 2, 1, {**nested, "position": "before_index", "before_index": 2})
    _refuse_copy(case, document, between, "unsupported_grouping", "split_destination")


def _refuse_copy_crossed_by_destination(
    case: NativeAcceptance, document: str, source: dict, destination: dict, ink: int
) -> None:
    """Loose strokes that bound a region alone are refused where a destination stroke cuts it."""
    loose = {**source, "drawing_id": {"number": 3, "suffix": ""}}
    case.mutate("drawing.create", document, **loose, format="vector")
    roles.add(case, document, loose, [roles.square(2.5, 0.5, ink, (0, -6))])
    crossed = _copy(loose, 0, 1, {**destination, "position": "top"})
    _refuse_copy(case, document, crossed, "native_error", "copied_regions_changed")


@acceptance_case
def flat_group_copy_keeps_membership_and_paint(case: NativeAcceptance) -> None:
    """Copy a painted flat group within a level and to another level (DRW-06 #1, flat part).

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, source, styles, paint = _copy_source(case)
    other = roles.target_of(roles.drawing(case, document, "Other"))
    top = {**other, "position": "top"}
    _refuse_copy(case, document, _copy(source, 0, 1, top), "unsupported_grouping", "partial_group")
    # The new level's palette has no styles of these ids yet.
    error = _refuse_copy(
        case, document, _copy(source, 0, 2, top), "unsupported_style", "missing_in_destination"
    )
    case.assertEqual(
        sorted(error["details"]["missing_in_destination"]), sorted({styles["ink"], paint})
    )
    other_ink = roles.style(case, document, other["level_id"], roles.INK)
    other_paint = roles.style(
        case, document, other["level_id"], {"r": 40, "g": 190, "b": 80, "a": 255}
    )
    mapping = [{"from": styles["ink"], "to": other_ink}, {"from": paint, "to": other_paint}]
    params = _copy(source, 0, 2, top, offset={"x": 8, "y": -6}, style_map=mapping)
    copied = roles.planned(case, "vector.strokes.copy", document, params, [])
    case.assertEqual((copied["copied_first_index"], copied["copied_count"]), (0, 2))
    case.assertEqual(copied["groups"], [{"first_index": 0, "count": 2}])
    case.assertEqual(copied["regions_copied"], 1)
    case.assertEqual(copied["styles_used"], sorted(mapping, key=lambda row: row["from"]))
    structure = _structure(case, document, other)
    case.assertEqual(_spans(case, structure["groups"]), [_group(0, 2)])
    # Within the level: a second drawing with an ungrouped stroke takes the group at the bottom.
    second = {**source, "drawing_id": {"number": 2, "suffix": ""}}
    case.mutate("drawing.create", document, **second, format="vector")
    roles.add(case, document, second, [roles.segment((-6, -6), (6, -6), styles["ink"])])
    same = _copy(source, 0, 2, {**second, "position": "before_index", "before_index": 0})
    _refuse_copy(case, document, {**same, "style_map": mapping[:1]}, "invalid_params", "style_map")
    within = roles.planned(case, "vector.strokes.copy", document, same, [])
    case.assertEqual(within["groups"], [{"first_index": 0, "count": 2}])
    inside = _copy(source, 2, 1, {**second, "position": "before_index", "before_index": 1})
    _refuse_copy(case, document, inside, "unsupported_grouping", "split_destination")
    _refuse_copy_into_nested_group(case, document, source, styles["ink"])
    _refuse_copy_crossed_by_destination(case, document, source, second, styles["ink"])
    case.assertEqual(
        case.success("vector.structure", {"document_id": document, **source})["stroke_count"], 3
    )
    roles.verify_saved(
        case,
        document,
        [source, second, other],
        "group-copy",
        {(7, 9): tuple(roles.FILL.values()), (25, 22): (40, 190, 80, 255)},
    )


def _peg_column(case: NativeAcceptance, document: str, column_object: str) -> None:
    """Parent a column to a pegbar turned 90 degrees."""
    peg = case.mutate("object.create", document, name="Turn", kind="pegbar")["object_id"]
    case.mutate(
        "object.parent",
        document,
        object_id=column_object,
        parent_id=peg,
        placement_policy="preserve_local",
    )
    keys = [{"frame": 0, "value": 90, "interpolation": "linear"}]
    case.mutate(
        "animation.set_keys", document, object_id=peg, channel="rotation", unit="degree", keys=keys
    )


def _transform(target: dict, matrix: dict[str, float], **extra: Any) -> dict[str, Any]:
    identity = {"a11": 1, "a12": 0, "a13": 0, "a21": 0, "a22": 1, "a23": 0}
    return {
        **target,
        "coordinate_space": "drawing_native",
        "sharing": "all_exposures",
        "thickness_mode": "preserve",
        "matrix": {**identity, **matrix},
        **extra,
    }


def _first_point(case: NativeAcceptance, document: str, target: dict, index: int) -> dict:
    return _geometry(case, document, target)[index]["points"][0]


def _sides(ink: int) -> list[dict[str, Any]]:
    corners = ((-2, -2), (2, -2), (2, 2), (-2, 2), (-2, -2))
    return [roles.segment(start, end, ink, 0.5) for start, end in pairwise(corners)]


@acceptance_case
def transform_options(case: NativeAcceptance) -> None:
    """Pivot, subset with plan, stage space under a pegbar and duplicate_for_cells (DRW-06 #2).

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Transform options")
    drawn = roles.drawing(case, document, "Moved")
    target = roles.target_of(drawn)
    ink = roles.style(case, document, target["level_id"], roles.INK)
    paint = roles.style(case, document, target["level_id"], roles.FILL)
    roles.add(case, document, target, _sides(ink))
    roles.fill(case, document, target, (0, 0), paint)
    turned = case.mutate(
        "vector.transform",
        document,
        **_transform(target, {"a11": -1, "a22": -1}, pivot={"x": 1, "y": 0}),
    )
    case.assertEqual(turned["image_matrix"]["a13"], 2)
    case.assertEqual(_first_point(case, document, target, 0)["x"], 4)
    # Moving one side away opens the painted square: the subset's plan names the loss.
    side = _transform(target, {"a23": 3}, stroke_indices=[0])
    moved = roles.planned(case, "vector.transform", document, side, ["painted_region_lost"])
    case.assertEqual(moved["plan"]["regions"]["painted_lost"], 1)
    back = _transform(target, {"a23": -3}, stroke_indices=[0])
    roles.planned(case, "vector.transform", document, back, [])
    roles.fill(case, document, target, (2, 0), paint)
    _peg_column(case, document, drawn["object_id"])
    plain = case.mutate("column.create", document, name="Unturned")
    case.mutate(
        "column.expose", document, **target, column_id=plain["column_id"], start_frame=1, length=1
    )
    staged = case.mutate(
        "vector.transform",
        document,
        **_transform(
            target,
            {"a13": 1},
            space="stage",
            stage_reference={"column_id": drawn["column_id"], "frame": 0},
        ),
    )
    case.assertAlmostEqual(staged["image_matrix"]["a23"], -1, places=9)
    case.assertAlmostEqual(staged["image_matrix"]["a13"], 0, places=9)
    case.assertEqual(staged["other_exposure_placements_differ"], 1)
    cells = [{"column_id": plain["column_id"], "start_frame": 1, "length": 1}]
    duplicate = _transform(target, {"a13": -1}, sharing="duplicate_for_cells", cells=cells)
    duplicate["destination_drawing_id"] = {"number": 2, "suffix": ""}
    wrong = {**duplicate, "cells": [{**cells[0], "start_frame": 0}]}
    error = case.failure("vector.transform", case.write_params(document, wrong))
    case.assertEqual(
        (error["code"], error["details"]["reason"]), ("invalid_params", "cells_not_source")
    )
    copied = case.mutate("vector.transform", document, **duplicate)
    case.assertEqual(
        (copied["cells_replaced"], copied["duplicated_drawing_id"]),
        (1, duplicate["destination_drawing_id"]),
    )
    shown = case.success(
        "column.cells",
        {"document_id": document, "column_id": plain["column_id"], "start_frame": 1, "length": 1},
    )["cells"][0]
    case.assertEqual(shown["drawing_id"], duplicate["destination_drawing_id"])
    second = {**target, "drawing_id": duplicate["destination_drawing_id"]}
    case.assertEqual(
        _first_point(case, document, second, 0)["x"],
        _first_point(case, document, target, 0)["x"] - 1,
    )
    # Frame 0 shows the turned column: drawing (2, -1) moves to stage (1, 2), pixel (18, 11).
    roles.verify_saved(
        case,
        document,
        [target, second],
        "transform-options",
        {(18, 11): tuple(roles.FILL.values())},
    )


@acceptance_case
def vector_structure_reports_split_and_interleaved(case: NativeAcceptance) -> None:
    """Nested drawings built by the tools are canonical: admitted up to depth 8 (NG-1).

    A split group or a group interleaving its own strokes only arises from editor moves in
    memory (the loader repairs both), so the domain test testInterleavedRefusedWithoutReorder
    covers their reporting and refusal; here the published drawings report none of them.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, target, _ = _fixture(case)
    for first, count in ((0, 1), (1, 2), (0, 3)):
        case.mutate(
            "vector.group.create",
            document,
            **target,
            sharing="all_exposures",
            first_index=first,
            count=count,
        )
    structure = _structure(case, document, target)
    case.assertEqual(max(group["depth"] for group in structure["groups"]), 2)
    case.assertEqual((structure["write_admission"], structure["unsupported_reasons"]), (True, []))
    case.assertEqual(structure["write_depth_limit"], 8)
    tools = case.capabilities()["tools"]
    listed = next(tool for tool in tools if tool["name"] == "vector.group.create")
    case.assertEqual(listed["inputSchema"]["properties"]["parent_depth"]["maximum"], 7)
