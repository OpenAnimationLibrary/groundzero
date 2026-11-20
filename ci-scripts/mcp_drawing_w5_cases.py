"""Prove the failure behaviour of the drawing tools that existed before W5.

Each case drives one of the earlier vector and raster tools to a limit or a refusal and requires
that the drawing, its revision and the files around it are exactly as they were, or, for a retry,
that nothing is added twice. They are the cases the drawing parity matrix (`mcp_drawing_matrix.py`)
names for the failure rows of DRW-04, DRW-06, DRW-08 and DRW-12.
"""

from __future__ import annotations

import hashlib
import json
import math
import struct
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_image_fixtures import png16, tiff

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DRAWING = {"number": 1, "suffix": ""}
SPACE = {"coordinate_space": "drawing_native", "sharing": "all_exposures"}
MAX_STROKES = 4096
MAX_KNOTS_PER_STROKE = 4096
MAX_KNOTS_PER_DRAWING = 65536
DPI = 96.5


def _segment(x: float, y: float = 0.0, style: int = 1) -> dict[str, Any]:
    """An open three-point stroke centred on x."""
    points = [{"x": x + step - 1, "y": y, "thickness": 1} for step in range(3)]
    return {"action": "add", "style_id": style, "closed": False, "points": points}


def _vector(case: NativeAcceptance, name: str) -> tuple[str, dict[str, Any]]:
    document = case.create(name)
    level = case.mutate("level.create", document, name="Ink", format="vector")
    target = {"level_id": level["level_id"], "drawing_id": DRAWING}
    case.mutate("drawing.create", document, **target, format="vector")
    return document, target


def _add(
    case: NativeAcceptance, document: str, target: dict[str, Any], strokes: list[dict[str, Any]]
) -> None:
    """Add strokes in batches the tool admits, so a drawing can reach its stroke limit."""
    for start in range(0, len(strokes), 128):
        case.mutate("vector.edit", document, **target, **SPACE, edits=strokes[start : start + 128])


def _strokes(case: NativeAcceptance, document: str, target: dict[str, Any]) -> list[dict[str, Any]]:
    found: list[dict[str, Any]] = []
    offset: int | None = 0
    while offset is not None:
        page = case.success(
            "vector.inspect", {"document_id": document, **target, "offset": offset, "limit": 128}
        )
        found.extend(page["strokes"])
        offset = page["next_offset"]
    return found


def _drawing_state(case: NativeAcceptance, document: str, target: dict[str, Any]) -> dict[str, Any]:
    """Everything the tools report about a vector drawing, and the document revision."""
    return {
        "strokes": _strokes(case, document, target),
        "structure": case.success("vector.structure", {"document_id": document, **target}),
        "drawing": case.success("drawing.inspect", {"document_id": document, **target}),
        "revision": case.success("scene.summary", {"document_id": document})["revision"],
    }


def _refused(
    case: NativeAcceptance,
    document: str,
    target: dict[str, Any],
    method: str,
    params: dict[str, Any],
    code: str,
) -> dict[str, Any]:
    """Call a write that must be refused with `code`, and require the drawing unchanged."""
    before = _drawing_state(case, document, target)
    error = case.failure(method, case.write_params(document, {**target, **params}))
    case.assertEqual(error["code"], code, (method, params, error))
    case.assertEqual(_drawing_state(case, document, target), before, (method, params))
    case.assertEqual(case.revisions[document], before["revision"])
    return error


@acceptance_case(shared_worker=True)
def coincident_points_and_a_duplicate_retry_add_one_stroke(case: NativeAcceptance) -> None:
    """A stroke whose points coincide is stored once, and a retry adds no second one.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document, target = _vector(case, "Coincident points")
    point = {"x": 4, "y": 4, "thickness": 1}
    degenerate = {"action": "add", "style_id": 1, "closed": False, "points": [point] * 3}
    params = case.write_params(document, {**target, **SPACE, "edits": [degenerate]})
    first = case.success("vector.edit", params)
    case.revisions[document] = first["revision"]
    stored = _strokes(case, document, target)
    case.assertEqual(len(stored), 1)
    case.assertEqual([p["x"] for p in stored[0]["points"]], [4, 4, 4])
    after_first = _drawing_state(case, document, target)
    for attempt in range(3):
        retried = case.success("vector.edit", params)
        case.assertEqual(retried, first, f"retry {attempt}")
        case.assertEqual(_drawing_state(case, document, target), after_first, f"retry {attempt}")
    changed = {**params, "edits": [{**degenerate, "style_id": 0}]}
    error = case.failure("vector.edit", changed)
    case.assertEqual(error["code"], "operation_conflict")
    case.assertEqual(_drawing_state(case, document, target), after_first)
    other = case.mutate("vector.edit", document, **target, **SPACE, edits=[_segment(20)])
    case.assertNotEqual(other["revision"], first["revision"])
    case.assertEqual(len(_strokes(case, document, target)), 2)


@acceptance_case(shared_worker=True)
def deleting_a_group_member_expires_the_old_indices(case: NativeAcceptance) -> None:
    """After a member of a group is deleted, its old indices and revision cannot hit a neighbour.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document, target = _vector(case, "Group member delete")
    _add(case, document, target, [_segment(10 * index) for index in range(5)])
    case.mutate(
        "vector.group.create",
        document,
        **target,
        sharing="all_exposures",
        first_index=1,
        count=3,
    )
    before = _strokes(case, document, target)
    identities = [stroke["native_id"] for stroke in before]
    stale = case.write_params(
        document, {**target, **SPACE, "edits": [{"action": "delete", "index": 2}]}
    )
    case.mutate(
        "vector.edit", document, **target, **SPACE, edits=[{"action": "delete", "index": 1}]
    )
    survivors = _strokes(case, document, target)
    case.assertEqual(
        [stroke["native_id"] for stroke in survivors], [identities[i] for i in (0, 2, 3, 4)]
    )
    after_delete = _drawing_state(case, document, target)
    error = case.failure("vector.edit", stale)
    case.assertEqual(error["code"], "revision_conflict")
    case.assertEqual(_drawing_state(case, document, target), after_delete)
    renumbered = case.success("vector.inspect", {"document_id": document, **target})
    case.assertEqual(renumbered["strokes"][1]["native_id"], identities[2])
    case.mutate(
        "vector.edit", document, **target, **SPACE, edits=[{"action": "delete", "index": 1}]
    )
    final = [stroke["native_id"] for stroke in _strokes(case, document, target)]
    case.assertEqual(final, [identities[i] for i in (0, 3, 4)])


def _profile(count: int) -> list[dict[str, float]]:
    """A strictly increasing envelope of `count` knots from 0 to 1."""
    return [
        {"position": index / (count - 1), "opacity": 0.25 if index % 2 else 0.75}
        for index in range(count)
    ]


def _knots(case: NativeAcceptance, document: str, target: dict[str, Any], stroke: int) -> int:
    page = case.success(
        "vector.opacity.inspect",
        {
            "document_id": document,
            "expected_revision": case.revisions[document],
            **target,
            "stroke_index": stroke,
            "offset": 0,
            "limit": 1,
        },
    )
    return page["knot_count"]


@acceptance_case(shared_worker=True)
def opacity_knots_are_bounded_from_both_sides(case: NativeAcceptance) -> None:
    """4096 knots on a stroke and 65536 in a drawing are admitted; one more is refused unchanged.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document, target = _vector(case, "Knot bounds")
    _add(case, document, target, [_segment(5 * index) for index in range(17)])
    write = {**target, "sharing": "all_exposures"}
    full = _profile(MAX_KNOTS_PER_STROKE)
    case.mutate(
        "vector.opacity.profile.set", document, **write, stroke_indices=list(range(16)), knots=full
    )
    for index in (0, 15):
        case.assertEqual(_knots(case, document, target, index), MAX_KNOTS_PER_STROKE)
    case.assertEqual(_knots(case, document, target, 16), 0)
    before = _drawing_state(case, document, target)
    over_stroke = case.write_params(
        document,
        {**write, "stroke_indices": [16], "knots": _profile(MAX_KNOTS_PER_STROKE + 1)},
    )
    error = case.failure("vector.opacity.profile.set", over_stroke)
    case.assertEqual(error["code"], case.schema_code())
    over_drawing = case.write_params(
        document, {**write, "stroke_indices": [16], "knots": _profile(2)}
    )
    error = case.failure("vector.opacity.profile.set", over_drawing)
    case.assertEqual(error["code"], "resource_limit")
    case.assertEqual(_drawing_state(case, document, target), before)
    case.assertEqual(_knots(case, document, target, 16), 0)
    case.assertEqual(16 * MAX_KNOTS_PER_STROKE, MAX_KNOTS_PER_DRAWING)
    case.mutate(
        "vector.opacity.profile.set", document, **write, stroke_indices=[0], knots=_profile(2)
    )
    case.mutate(
        "vector.opacity.profile.set", document, **write, stroke_indices=[16], knots=_profile(2)
    )
    case.assertEqual(_knots(case, document, target, 16), 2)


@acceptance_case(shared_worker=True)
def out_of_range_and_misordered_knots_are_refused_unchanged(case: NativeAcceptance) -> None:
    """Knots outside 0 to 1, out of order, tripled or without both ends refuse the whole write.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document, target = _vector(case, "Bad knots")
    _add(case, document, target, [_segment(0), _segment(10)])
    write = {**target, "sharing": "all_exposures", "stroke_indices": [0, 1]}
    good = [{"position": 0, "opacity": 0.5}, {"position": 1, "opacity": 0.5}]
    case.mutate("vector.opacity.profile.set", document, **write, knots=good)
    before = _drawing_state(case, document, target)

    def knot(position: float, opacity: float) -> dict[str, float]:
        return {"position": position, "opacity": opacity}

    schema = {
        "position above one": [knot(0, 0.5), knot(1.0000001, 0.5)],
        "position below zero": [knot(-0.0000001, 0.5), knot(1, 0.5)],
        "opacity above one": [knot(0, 1.0000001), knot(1, 0.5)],
        "opacity below zero": [knot(0, 0.5), knot(1, -0.0000001)],
        "position as text": [knot(0, 0.5), {"position": "1", "opacity": 0.5}],
        "unknown field": [knot(0, 0.5), {**knot(1, 0.5), "tension": 1}],
    }
    semantic = {
        "one knot": [knot(0, 0.5)],
        "first knot not at zero": [knot(0.1, 0.5), knot(1, 0.5)],
        "last knot not at one": [knot(0, 0.5), knot(0.9, 0.5)],
        "decreasing position": [knot(0, 0.5), knot(0.7, 0.5), knot(0.6, 0.5), knot(1, 0.5)],
        "three knots at one position": [
            knot(0, 0.5),
            knot(0.5, 0.1),
            knot(0.5, 0.5),
            knot(0.5, 0.9),
            knot(1, 0.5),
        ],
        "four knots at one position": [knot(0, 0.5)] + [knot(0.5, 0.5)] * 4 + [knot(1, 0.5)],
    }
    for label, knots in schema.items():
        with case.subTest(refused=label):
            error = case.failure(
                "vector.opacity.profile.set", {**write, **_stamp(case, document), "knots": knots}
            )
            case.assertEqual(error["code"], case.schema_code(), label)
            case.assertEqual(_drawing_state(case, document, target), before, label)
    for label, knots in semantic.items():
        with case.subTest(refused=label):
            error = case.failure(
                "vector.opacity.profile.set", {**write, **_stamp(case, document), "knots": knots}
            )
            case.assertEqual(error["code"], "invalid_params", label)
            case.assertEqual(_drawing_state(case, document, target), before, label)
    for scalar in (1001, -1, 0.5, 1e9):
        with case.subTest(scalar=scalar):
            params = {**write, **_stamp(case, document), "opacity_per_mille": scalar}
            error = case.failure("vector.opacity.set", params)
            case.assertEqual(error["code"], case.schema_code(), scalar)
            case.assertEqual(_drawing_state(case, document, target), before, scalar)


def _stamp(case: NativeAcceptance, document: str) -> dict[str, Any]:
    """A fresh operation id and the current revision, for a call built by hand."""
    stamped = case.write_params(document, {})
    return {key: stamped[key] for key in ("document_id", "expected_revision", "operation_id")}


@acceptance_case(worker_only="sends JSON text that no client library can build")
def non_finite_knots_never_reach_the_drawing(case: NativeAcceptance) -> None:
    """NaN, Infinity and a number too large for a double are refused as text, nothing applied.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document, target = _vector(case, "Non finite knots")
    _add(case, document, target, [_segment(0)])
    before = _drawing_state(case, document, target)
    base = case.write_params(
        document, {**target, "sharing": "all_exposures", "stroke_indices": [0], "knots": []}
    )
    template = json.dumps(
        {"id": "nonfinite", "method": "vector.opacity.profile.set", "params": base}
    )
    for literal in ("NaN", "Infinity", "-Infinity", "1e999", "-1e999"):
        with case.subTest(literal=literal):
            hostile = template.replace(
                '"knots": []',
                '"knots": [{"position": 0, "opacity": %s}, {"position": 1, "opacity": 1}]'
                % literal,
            )
            case.assertIn(literal, hostile)
            response = case.worker.exchange(hostile.encode())
            case.assertIn("error", response, literal)
            case.assertNotEqual(response["error"]["code"], "internal_error", literal)
            case.assertEqual(_drawing_state(case, document, target), before, literal)
    for number in (math.nan, math.inf):
        case.assertFalse(math.isfinite(number))


@acceptance_case(shared_worker=True)
def grouping_over_a_range_that_touches_a_group_is_refused(case: NativeAcceptance) -> None:
    """A range holding part of a group cannot be grouped, so no neighbour is reordered.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document, target = _vector(case, "Partly grouped range")
    _add(case, document, target, [_segment(10 * index) for index in range(6)])
    case.mutate(
        "vector.group.create", document, **target, sharing="all_exposures", first_index=2, count=2
    )
    identities = [stroke["native_id"] for stroke in _strokes(case, document, target)]
    spans = case.success("vector.structure", {"document_id": document, **target})["groups"]
    case.assertEqual([(g["first_index"], g["count"]) for g in spans], [(2, 2)])
    for first, count in ((1, 2), (3, 2), (3, 1), (2, 1), (0, 3), (3, 3)):
        with case.subTest(first_index=first, count=count):
            _refused(
                case,
                document,
                target,
                "vector.group.create",
                {"sharing": "all_exposures", "first_index": first, "count": count},
                "unsupported_grouping",
            )
    after = [stroke["native_id"] for stroke in _strokes(case, document, target)]
    case.assertEqual(after, identities)
    whole = case.mutate(
        "vector.group.create", document, **target, sharing="all_exposures", first_index=1, count=3
    )
    case.assertTrue(whole["changed"])
    case.assertEqual(
        [stroke["native_id"] for stroke in _strokes(case, document, target)], identities
    )


@acceptance_case(shared_worker=True)
def svg_export_of_the_largest_drawing_and_a_taken_destination(case: NativeAcceptance) -> None:
    """The most strokes a drawing admits export in full; an existing file is never replaced.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document, target = _vector(case, "Largest SVG")
    columns = 64
    strokes = [
        _segment((index % columns) * 4, (index // columns) * 4) for index in range(MAX_STROKES)
    ]
    _add(case, document, target, strokes)
    case.assertEqual(len(_strokes(case, document, target)), MAX_STROKES)
    error = case.failure(
        "vector.edit",
        case.write_params(document, {**target, **SPACE, "edits": [_segment(0, 500)]}),
    )
    case.assertEqual(error["code"], "resource_limit")
    path = case.workspace / "largest.svg"
    exported = case.mutate(
        "vector.export_svg", document, **target, path=str(path), stroke_mode="centerline"
    )
    data = path.read_bytes()
    case.assertEqual(exported["bytes"], len(data))
    case.assertEqual(exported["sha256"], hashlib.sha256(data).hexdigest())
    case.assertEqual(exported["strokes_written"], MAX_STROKES)
    case.assertEqual(data.count(b"<path"), MAX_STROKES)
    taken = case.workspace / "taken.svg"
    taken.write_bytes(b"<svg>a file that was here first</svg>")
    revision = case.revisions[document]
    for mode in ("outline", "centerline"):
        params = {**target, "path": str(taken), "stroke_mode": mode}
        case.handler_failure(
            "vector.export_svg", case.write_params(document, params), "already_exists"
        )
        case.assertEqual(taken.read_bytes(), b"<svg>a file that was here first</svg>")
    case.assertEqual(case.revisions[document], revision)
    leftovers = sorted(p.name for p in case.workspace.rglob("*.svg") if p.name != "drawing.svg")
    case.assertEqual(leftovers, ["largest.svg", "taken.svg"])


RECT = {"coordinate_space": "raster_pixels_lower_left"}
WIDTH, HEIGHT = 7, 5


def _raster(case: NativeAcceptance, image_format: str) -> tuple[str, dict[str, Any]]:
    document = case.create(f"{image_format} patch")
    level = case.mutate("level.create", document, name="Pixels", format=image_format)
    target = {"level_id": level["level_id"], "drawing_id": DRAWING}
    case.mutate(
        "drawing.create",
        document,
        **target,
        format=image_format,
        width=WIDTH,
        height=HEIGHT,
        dpi=DPI,
    )
    if image_format == "toonzRaster":
        for number in range(3):
            case.mutate(
                "palette.create_style",
                document,
                level_id=target["level_id"],
                name=f"Paint {number}",
                color={"r": 20 * number, "g": 90, "b": 200, "a": 255},
            )
    return document, target


def _pixel(image_format: str, seed: int) -> dict[str, Any]:
    if image_format == "rgba8":
        alpha = 255 - seed
        return {"r": seed % (alpha + 1), "g": (seed * 3) % (alpha + 1), "b": 0, "a": alpha}
    return {"ink": 1 + seed % 3, "paint": seed % 4, "tone": (seed * 7) % 256}


def _read(case: NativeAcceptance, document: str, target: dict[str, Any], **box: int) -> Any:
    region = {"x": 0, "y": 0, "width": WIDTH, "height": HEIGHT, **box}
    return case.success("raster.read_pixels", {"document_id": document, **target, **RECT, **region})


def _patch_params(
    target: dict[str, Any], pixels: list[dict[str, Any]], **box: int
) -> dict[str, Any]:
    region = {"x": 0, "y": 0, "width": WIDTH, "height": HEIGHT, **box}
    return {**target, **RECT, **region, "sharing": "all_exposures", "pixels": pixels}


def _raster_state(case: NativeAcceptance, document: str, target: dict[str, Any]) -> dict[str, Any]:
    return {
        "pixels": _read(case, document, target),
        "drawing": case.success("drawing.inspect", {"document_id": document, **target}),
        "level": case.success(
            "level.inspect", {"document_id": document, "level_id": target["level_id"]}
        ),
        "revision": case.success("scene.summary", {"document_id": document})["revision"],
    }


@acceptance_case(shared_worker=True)
def raster_patch_changes_only_its_rectangle(case: NativeAcceptance) -> None:
    """A patch leaves every other pixel, the size, DPI and level settings as they were.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    for image_format in ("rgba8", "toonzRaster"):
        with case.subTest(format=image_format):
            document, target = _raster(case, image_format)
            sibling = {**target, "drawing_id": {"number": 2, "suffix": ""}}
            case.mutate(
                "drawing.create",
                document,
                **sibling,
                format=image_format,
                width=WIDTH,
                height=HEIGHT,
                dpi=DPI,
            )
            seeds = [_pixel(image_format, index) for index in range(WIDTH * HEIGHT)]
            case.mutate("raster.patch", document, **_patch_params(target, seeds))
            before = _raster_state(case, document, target)
            untouched = _read(case, document, sibling)
            inner = [_pixel(image_format, 100 + index) for index in range(6)]
            box = {"x": 2, "y": 1, "width": 3, "height": 2}
            result = case.mutate("raster.patch", document, **_patch_params(target, inner, **box))
            case.assertEqual(result["pixels_changed"], 6)
            after = _raster_state(case, document, target)
            expected = list(before["pixels"]["pixels"])
            for row in range(2):
                for column in range(3):
                    expected[(1 + row) * WIDTH + 2 + column] = inner[row * 3 + column]
            case.assertEqual(after["pixels"]["pixels"], expected)
            case.assertEqual(after["pixels"]["row_order"], before["pixels"]["row_order"])
            case.assertEqual(after["pixels"]["channels"], before["pixels"]["channels"])
            for key in ("width", "height", "dpi", "channels", "format", "coordinate_space"):
                case.assertEqual(after["drawing"][key], before["drawing"][key], key)
            case.assertEqual(after["drawing"]["dpi"], [DPI, DPI])
            case.assertNotEqual(
                after["drawing"]["content_digest"], before["drawing"]["content_digest"]
            )
            case.assertEqual(after["level"], before["level"])
            case.assertEqual(_read(case, document, sibling), untouched)
            saved = case.mutate(
                "scene.save_copy", document, directory=str(case.workspace / f"patch-{image_format}")
            )
            reopened = case.mutate("scene.open", None, path=saved["package_directory"])[
                "document_id"
            ]
            summary = case.success("scene.summary", {"document_id": reopened})
            restored = {"level_id": summary["levels"][0]["level_id"], "drawing_id": DRAWING}
            case.assertEqual(_read(case, reopened, restored)["pixels"], expected)
            drawing = case.success("drawing.inspect", {"document_id": reopened, **restored})
            case.assertEqual(drawing["dpi"], [DPI, DPI])
            case.assertEqual((drawing["width"], drawing["height"]), (WIDTH, HEIGHT))


@acceptance_case(shared_worker=True)
def raster_patch_refuses_bad_payloads_before_writing(case: NativeAcceptance) -> None:
    """A wrong pixel count, an oversized rectangle and an invalid tone leave the drawing as it was.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    for image_format in ("rgba8", "toonzRaster"):
        with case.subTest(format=image_format):
            document, target = _raster(case, image_format)
            seeds = [_pixel(image_format, index) for index in range(WIDTH * HEIGHT)]
            case.mutate("raster.patch", document, **_patch_params(target, seeds))
            before = _raster_state(case, document, target)
            fresh = [_pixel(image_format, 50 + index) for index in range(WIDTH * HEIGHT)]
            wrong_length = {
                "one pixel short": _patch_params(target, fresh[:-1]),
                "one pixel over": _patch_params(target, [*fresh, fresh[0]]),
                "none": _patch_params(target, []),
                "one for a rectangle of two": _patch_params(target, fresh[:1], width=2, height=1),
            }
            outside = {
                "past the right edge": _patch_params(
                    target, fresh[:6], x=WIDTH - 1, width=2, height=3
                ),
                "past the top edge": _patch_params(
                    target, fresh[:6], y=HEIGHT - 1, width=3, height=2
                ),
                "origin outside": _patch_params(target, fresh[:1], x=WIDTH, width=1, height=1),
            }
            for label, params in {**wrong_length, **outside}.items():
                with case.subTest(refused=label):
                    error = case.failure("raster.patch", case.write_params(document, params))
                    case.assertIn(error["code"], {"invalid_params", case.schema_code()}, label)
                    case.assertEqual(_raster_state(case, document, target), before, label)
            huge = {
                "wider than any drawing": _patch_params(target, fresh[:1], width=8193),
                "negative origin": _patch_params(target, fresh[:1], x=-1, width=1, height=1),
                "more than 16384 pixels": _patch_params(target, fresh[:1], width=8192, height=3),
            }
            for label, params in huge.items():
                with case.subTest(refused=label):
                    error = case.failure("raster.patch", case.write_params(document, params))
                    case.assertIn(error["code"], {"invalid_params", case.schema_code()}, label)
                    case.assertEqual(_raster_state(case, document, target), before, label)
            tone_key = "a" if image_format == "rgba8" else "tone"
            for bad in (256, -1, 1.5):
                bent = [*fresh[:-1], {**fresh[-1], tone_key: bad}]
                with case.subTest(refused=f"{tone_key} {bad}"):
                    error = case.failure(
                        "raster.patch", case.write_params(document, _patch_params(target, bent))
                    )
                    case.assertIn(error["code"], {"invalid_params", case.schema_code()}, bad)
                    case.assertEqual(_raster_state(case, document, target), before, bad)


@acceptance_case(shared_worker=True)
def raster_payloads_are_tagged_and_state_their_precision(case: NativeAcceptance) -> None:
    """RGBA is premultiplied 8-bit; ink, paint and tone are indexes; neither is read as the other.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document, target = _raster(case, "rgba8")
    rgba_all = [{"r": 255, "g": 255, "b": 255, "a": 255}] * (WIDTH * HEIGHT)
    case.mutate("raster.patch", document, **_patch_params(target, rgba_all))
    read = _read(case, document, target)
    case.assertEqual(read["channels"], "rgba8_premultiplied")
    case.assertEqual(
        case.success("drawing.inspect", {"document_id": document, **target})["channels"],
        "rgba8_premultiplied",
    )
    edge = [
        {"r": 0, "g": 0, "b": 0, "a": 0},
        {"r": 1, "g": 1, "b": 1, "a": 1},
        {"r": 127, "g": 0, "b": 127, "a": 254},
        {"r": 255, "g": 255, "b": 255, "a": 255},
    ]
    case.mutate("raster.patch", document, **_patch_params(target, edge, width=4, height=1))
    case.assertEqual(_read(case, document, target, width=4, height=1)["pixels"], edge)
    before = _raster_state(case, document, target)
    refusals = {
        "colour above alpha, which is not premultiplied": {"r": 255, "g": 0, "b": 0, "a": 1},
        "colour without alpha": {"r": 1, "g": 0, "b": 0, "a": 0},
        "alpha above eight bits": {"r": 0, "g": 0, "b": 0, "a": 256},
        "channel above eight bits": {"r": 256, "g": 0, "b": 0, "a": 255},
        "fractional channel": {"r": 0.5, "g": 0, "b": 0, "a": 255},
        "ink paint tone on an rgba8 drawing": {"ink": 1, "paint": 0, "tone": 0},
        "colour and index mixed": {"r": 0, "g": 0, "b": 0, "a": 0, "ink": 1},
        "missing alpha": {"r": 0, "g": 0, "b": 0},
    }
    for label, pixel in refusals.items():
        with case.subTest(refused=label):
            params = _patch_params(target, [pixel], width=1, height=1)
            error = case.failure("raster.patch", case.write_params(document, params))
            case.assertIn(error["code"], {"invalid_params", case.schema_code()}, label)
            case.assertEqual(_raster_state(case, document, target), before, label)
    document, target = _raster(case, "toonzRaster")
    styles = case.success(
        "palette.inspect", {"document_id": document, "level_id": target["level_id"]}
    )
    last_style = len(styles["styles"]) - 1
    indexed = [
        {"ink": 0, "paint": 0, "tone": 0},
        {"ink": last_style, "paint": last_style, "tone": 255},
        {"ink": 1, "paint": 2, "tone": 128},
    ]
    case.mutate("raster.patch", document, **_patch_params(target, indexed, width=3, height=1))
    read = _read(case, document, target, width=3, height=1)
    case.assertEqual((read["channels"], read["pixels"]), ("ink_paint_tone", indexed))
    case.assertEqual(
        case.success("drawing.inspect", {"document_id": document, **target})["channels"],
        "ink_paint_tone",
    )
    before = _raster_state(case, document, target)
    refusals = {
        "tone above eight bits": {"ink": 1, "paint": 1, "tone": 256},
        "ink outside the palette": {"ink": last_style + 1, "paint": 0, "tone": 0},
        "paint outside the palette": {"ink": 0, "paint": 4096, "tone": 0},
        "rgba on a Toonz raster drawing": {"r": 0, "g": 0, "b": 0, "a": 255},
        "index and colour mixed": {"ink": 1, "paint": 1, "tone": 1, "a": 255},
        "missing tone": {"ink": 1, "paint": 1},
    }
    for label, pixel in refusals.items():
        with case.subTest(refused=label):
            params = _patch_params(target, [pixel], width=1, height=1)
            error = case.failure("raster.patch", case.write_params(document, params))
            case.assertIn(error["code"], {"invalid_params", case.schema_code()}, label)
            case.assertEqual(_raster_state(case, document, target), before, label)


def _float_tiff() -> bytes:
    """A 2 by 2 grayscale TIFF of 32-bit floating-point samples."""
    samples = struct.pack("<4f", 0.0, 0.25, 0.5, 1.0)
    fields = (
        (256, 3, 2),
        (257, 3, 2),
        (258, 3, 32),
        (259, 3, 1),
        (262, 3, 1),
        (273, 4, 8),
        (277, 3, 1),
        (278, 3, 2),
        (279, 4, len(samples)),
        (339, 3, 3),
    )
    entries = b"".join(
        struct.pack("<HHIHH" if kind == 3 else "<HHII", tag, kind, 1, *_inline(kind, value))
        for tag, kind, value in fields
    )
    directory = struct.pack("<H", len(fields)) + entries + struct.pack("<I", 0)
    return b"II*\x00" + struct.pack("<I", 8 + len(samples)) + samples + directory


def _inline(kind: int, value: int) -> tuple[int, ...]:
    return (value, 0) if kind == 3 else (value,)


@acceptance_case(shared_worker=True)
def deeper_sources_are_refused_by_name(case: NativeAcceptance) -> None:
    """A 16-bit PNG and a 32-bit TIFF are refused as unsupported precision, never narrowed.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document = case.create("Deep source")
    level = case.mutate("level.create", document, name="Deep", format="rgba8")
    destination = {"level_id": level["level_id"], "drawing_id": DRAWING}
    deep = case.inputs / "deep.png"
    deep.write_bytes(png16())
    before = case.success("scene.summary", {"document_id": document})
    for method, params in (
        ("raster.import_png", {**destination, "path": str(deep), "dpi": 120}),
        ("level.import", {"name": "Deep", "path": str(deep), "dpi": 120}),
    ):
        with case.subTest(tool=method):
            error = case.failure(method, case.write_params(document, params))
            case.assertEqual(error["code"], "unsupported_precision", error)
            case.assertIn("8 bits", error["message"])
            case.assertEqual(case.success("scene.summary", {"document_id": document}), before)
    folder = case.inputs / "wide"
    folder.mkdir()
    (folder / "float.tif").write_bytes(_float_tiff())
    (folder / "deep.tif").write_bytes(tiff(depth=16))
    listed = case.success(
        "intake.preflight",
        {
            "document_id": document,
            "source_directory": str(folder),
            "file_names": ["float.tif", "deep.tif"],
        },
    )
    status = {row["name"]: row["status"] for row in listed["files"]}
    case.assertEqual(status, {"float.tif": "unsupported_precision", "deep.tif": "supported"})
    case.assertEqual(case.success("scene.summary", {"document_id": document}), before)


def _read_arguments(tool: str, document: str, level: str) -> dict[str, Any]:
    """The arguments of a read of one level of a document; some reads also name a drawing."""
    arguments: dict[str, Any] = {
        "document_id": document,
        "expected_revision": "1",
        "level_id": level,
    }
    if tool in {"vector.regions", "assistants.inspect"}:
        arguments["drawing_id"] = DRAWING
    if tool == "vector.regions":
        arguments["query"] = "all"
    if tool == "palette.style.sample":
        arguments["style_ids"] = [1]
        arguments["frames"] = [0]
    return arguments


@acceptance_case(shared_worker=True)
def drawing_reads_refuse_unknown_documents_and_levels(case: NativeAcceptance) -> None:
    """The region, assistant, link, colour-model and sample reads refuse what they cannot serve.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    document, target = _vector(case, "Refused reads")
    before = _drawing_state(case, document, target)
    for tool in (
        "vector.regions",
        "assistants.inspect",
        "palette.links",
        "palette.color_model.inspect",
        "palette.style.sample",
    ):
        with case.subTest(tool=tool, refused="unknown document"):
            error = case.failure(
                tool, _read_arguments(tool, "document_missing", target["level_id"])
            )
            case.assertEqual(error["code"], "document_not_found", tool)
        with case.subTest(tool=tool, refused="unknown level"):
            arguments = _read_arguments(tool, document, "level_missing")
            arguments["expected_revision"] = case.revisions[document]
            error = case.failure(tool, arguments)
            case.assertIn(error["code"], {"not_found", "invalid_handle", "invalid_params"}, tool)
        with case.subTest(tool=tool, refused="stale revision"):
            arguments = _read_arguments(tool, document, target["level_id"])
            arguments["expected_revision"] = str(int(case.revisions[document]) + 7)
            error = case.failure(tool, arguments)
            case.assertIn(
                error["code"], {"stale_revision", "revision_conflict", "unsupported_type"}, tool
            )
    case.assertEqual(_drawing_state(case, document, target), before)
