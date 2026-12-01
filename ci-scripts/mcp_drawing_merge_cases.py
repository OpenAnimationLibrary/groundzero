"""Drawing merge and replace (w5-vector slice VD, W5 item 14).

`drawing.merge` puts the content of up to 16 source drawings over or under one destination
drawing of the same format, or replaces the destination's content with one source's, and
never changes the destination's id, suffix, hooks or exposures, the sources or the palette.
Vector merges keep groups and paint and answer the plan protocol; rgba8 merges composite
premultiplied pixels on the same grid; Toonz raster is refused by name.
"""

from __future__ import annotations

import json
import struct
import sys
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_native_oracle import OracleError, compare_files, find_tcomposer, render_with_tcomposer
from mcp_scene_access_cases import _project, discard, open_scene, project_id
from mcp_studio_palette_cases import call
from mcp_vector_base_cases import FILL, ISLAND, _add, _edit, _fill, _pixel, _render, _square

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DIGEST = r"^sha256:[0-9a-f]{64}$"
DESTINATION = {"number": 1, "suffix": "a"}
SOURCE = {"number": 2, "suffix": ""}
UNDER = {"number": 3, "suffix": ""}
FOREIGN = {"number": 4, "suffix": ""}
OTHER = {"r": 90, "g": 10, "b": 160, "a": 255}
Pixel = tuple[int, int, int, int]


def drawing_digest(case: NativeAcceptance, document: str, level: str, drawing: dict) -> str:
    """The content digest of one drawing."""
    params = {"document_id": document, "level_id": level, "drawing_id": drawing}
    return case.success("drawing.inspect", params)["content_digest"]


def level_digests(case: NativeAcceptance, document: str) -> dict[str, dict[str, str]]:
    """Every drawing's content digest by level name and drawing id."""
    digests: dict[str, dict[str, str]] = {}
    for level in case.success("scene.summary", {"document_id": document})["levels"]:
        inspected = case.success(
            "level.inspect", {"document_id": document, "level_id": level["level_id"]}
        )
        digests[level["name"]] = {
            f"{row['number']}{row['suffix']}": drawing_digest(
                case, document, level["level_id"], row
            )
            for row in inspected["drawings"]
        }
    return digests


def verify_package(case: NativeAcceptance, document: str, name: str) -> Path:
    """Save, reopen and read with the editor's loader; render it with tcomposer and the worker.

    Every drawing reopens with its digest through `scene.open` and `scene.open_read_only`,
    and the batch renderer draws frame 0 exactly as the worker does.

    Returns:
        The worker's render of frame 0 of the read-only document.
    """
    digests = level_digests(case, document)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / name))
    package = Path(saved["package_directory"])
    manifest = json.loads((package / "manifest.json").read_text())
    for level in manifest["levels"]:
        for row in level["drawings"]:
            case.assertRegex(row["content_digest"], DIGEST)
    reopened = case.mutate("scene.open", None, path=str(package))["document_id"]
    case.assertEqual(level_digests(case, reopened), digests)
    scene = _project(package, case.inputs / name, name, "drawings")
    read_only = open_scene(case, case.worker, scene, project_id(case, case.worker, name))
    read_only_id = read_only["document_id"]
    summary = call(case, case.worker, "scene.summary", {"document_id": read_only_id})
    for level in summary["levels"]:
        for key, digest in digests[level["name"]].items():
            number = int("".join(ch for ch in key if ch.isdigit()))
            drawing = {"number": number, "suffix": key[len(str(number)) :]}
            params = {
                "document_id": read_only_id,
                "level_id": level["level_id"],
                "drawing_id": drawing,
            }
            case.assertEqual(
                call(case, case.worker, "drawing.inspect", params)["content_digest"], digest
            )
    worker = _render(case, read_only_id, case.directory / f"{name}-worker")
    discard(case, case.worker, read_only_id)
    tcomposer = find_tcomposer(case.native_executable.parent)
    if tcomposer is None:
        case.skipTest("no tcomposer next to the application: build its target to compare")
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
    return worker


def _merge(target: dict[str, Any], sources: list[dict], mode: str, **extra: Any) -> dict:
    return {**target, "sharing": "all_exposures", "sources": sources, "mode": mode, **extra}


def _vector_level(case: NativeAcceptance, document: str, name: str) -> str:
    return case.mutate("level.create", document, name=name, format="vector")["level_id"]


def _painted_square(
    case: NativeAcceptance, document: str, target: dict, center: tuple, style: int
) -> None:
    case.mutate("drawing.create", document, **target, format="vector")
    case.mutate("vector.edit", document, **_edit(target, [_add(_square(3, 0.25, center))]))
    _fill(case, document, target, center, style)


def _style(case: NativeAcceptance, document: str, level: str, colour: dict) -> int:
    created = case.mutate(
        "palette.create_style", document, level_id=level, name="Paint", color=colour
    )
    return created["style_id"]


def _first_x(case: NativeAcceptance, document: str, target: dict) -> list[float]:
    read = {"document_id": document, **target, "offset": 0, "limit": 128}
    return [stroke["points"][0]["x"] for stroke in case.success("vector.inspect", read)["strokes"]]


def _cells(case: NativeAcceptance, document: str, column: str) -> list[Any]:
    params = {"document_id": document, "column_id": column, "start_frame": 0, "length": 2}
    return [cell["drawing_id"] for cell in case.success("column.cells", params)["cells"]]


def _vector_scene(case: NativeAcceptance) -> tuple[str, str, str, dict[str, int]]:
    document = case.create("Merge vector")
    ink = _vector_level(case, document, "Ink")
    styles = {
        "fill": _style(case, document, ink, FILL),
        "island": _style(case, document, ink, ISLAND),
    }
    _painted_square(case, document, {"level_id": ink, "drawing_id": DESTINATION}, (-4, 0), 2)
    _painted_square(case, document, {"level_id": ink, "drawing_id": SOURCE}, (4, 0), 3)
    case.mutate("drawing.create", document, level_id=ink, drawing_id=UNDER, format="vector")
    case.mutate("drawing.create", document, level_id=ink, drawing_id=FOREIGN, format="vector")
    column = case.mutate("column.create", document, name="Merged")["column_id"]
    case.mutate(
        "column.expose",
        document,
        column_id=column,
        level_id=ink,
        drawing_id=DESTINATION,
        start_frame=0,
        length=2,
    )
    return document, ink, column, styles


def _merge_over(case: NativeAcceptance, document: str, ink: str, column: str) -> None:
    target = {"level_id": ink, "drawing_id": DESTINATION}
    source = {"level_id": ink, "drawing_id": SOURCE}
    source_digest = drawing_digest(case, document, ink, SOURCE)
    before, revision = drawing_digest(case, document, ink, DESTINATION), case.revisions[document]
    params = _merge(target, [source], "over")
    dry = case.success("drawing.merge", case.write_params(document, {**params, "dry_run": True}))
    case.assertEqual((dry["dry_run"], dry["changed"], dry["revision"]), (True, False, revision))
    case.assertEqual(dry["content_digest"], before)
    case.assertRegex(dry["plan_digest"], DIGEST)
    case.assertEqual(dry["plan"]["requested"]["strokes_added"], 1)
    case.assertEqual(dry["plan"]["unrequested"], [])
    merged = case.mutate("drawing.merge", document, **params, plan_digest=dry["plan_digest"])
    case.assertEqual(
        (merged["changed"], merged["format"], merged["stroke_count"]), (True, "vector", 2)
    )
    case.assertEqual((merged["drawing_id"], merged["exposures_unchanged"]), (DESTINATION, True))
    case.assertEqual(merged["plan_digest"], dry["plan_digest"])
    case.assertEqual(merged["content_digest"], drawing_digest(case, document, ink, DESTINATION))
    case.assertEqual(_first_x(case, document, target), [-7, 1])
    case.assertEqual(drawing_digest(case, document, ink, SOURCE), source_digest)
    case.assertEqual(_cells(case, document, column), [DESTINATION, DESTINATION])
    revision = case.revisions[document]
    empty = _merge(target, [{"level_id": ink, "drawing_id": UNDER}], "over")
    case.assertFalse(case.mutate("drawing.merge", document, **empty)["changed"])
    case.assertEqual(case.revisions[document], revision, "an exact no-op keeps the revision")


def _merge_under_and_replace(case: NativeAcceptance, document: str, ink: str) -> None:
    under = {"level_id": ink, "drawing_id": UNDER}
    case.mutate("vector.edit", document, **_edit(under, [_add(_square(1, 0.25, (0, 6)))]))
    sources = [{"level_id": ink, "drawing_id": SOURCE}]
    case.mutate("drawing.merge", document, **_merge(under, sources, "under"))
    case.assertEqual(_first_x(case, document, under), [1, -1])
    replaced = case.mutate("drawing.merge", document, **_merge(under, sources, "replace"))
    case.assertEqual(replaced["stroke_count"], 1)
    case.assertEqual(
        drawing_digest(case, document, ink, UNDER), drawing_digest(case, document, ink, SOURCE)
    )


def _merge_foreign(case: NativeAcceptance, document: str, ink: str) -> None:
    other = _vector_level(case, document, "Other")
    for colour in (FILL, ISLAND, OTHER):
        foreign_style = _style(case, document, other, colour)
    case.assertEqual(foreign_style, 4)
    _painted_square(case, document, {"level_id": other, "drawing_id": SOURCE}, (0, -4), 4)
    target = {"level_id": ink, "drawing_id": FOREIGN}
    source = [{"level_id": other, "drawing_id": SOURCE}]
    refused = case.handler_failure(
        "drawing.merge",
        case.write_params(document, _merge(target, source, "over")),
        "unsupported_style",
    )
    case.assertEqual(refused["details"]["reason"], "missing_in_destination")
    case.assertEqual(refused["details"]["styles"], [{"style_id": 4, "to": 4}])
    mapped = _merge(target, source, "over", style_map=[{"from": 4, "to": 3}])
    case.mutate("drawing.merge", document, **mapped)
    styles = case.success(
        "vector.inspect", {"document_id": document, **target, "offset": 0, "limit": 8}
    )
    case.assertEqual([stroke["style_id"] for stroke in styles["strokes"]], [1])
    palette = case.success("palette.inspect", {"document_id": document, "level_id": ink})
    case.assertEqual(palette["total"], 4, "the destination palette never changes")


@acceptance_case
def drawing_merge_vector_over_under_replace_keeps_identity(case: NativeAcceptance) -> None:
    """Merge painted vector drawings over, under and in place; identity and paint survive.

    The destination keeps its suffixed id and exposures, the source is unchanged, a foreign
    level's styles must map to existing destination styles, and the saved package reopens
    with every digest and renders as the batch renderer draws it.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, ink, column, _styles = _vector_scene(case)
    _merge_over(case, document, ink, column)
    _merge_under_and_replace(case, document, ink)
    _merge_foreign(case, document, ink)
    worker = verify_package(case, document, "MergeVector")
    # The camera is 0.2667 inch over 32 pixels: 2.25 pixels per unit, origin at (16, 16).
    case.assertEqual(_pixel(worker, 7, 15), tuple(FILL.values()), "destination paint")
    case.assertEqual(_pixel(worker, 25, 15), tuple(ISLAND.values()), "merged source paint")


def _float32(value: float) -> float:
    """`value` rounded to the nearest single-precision float, as an SSE register holds it."""
    return float(struct.unpack("<f", struct.pack("<f", value))[0])


def _over(bottom: Pixel, top: Pixel) -> Pixel:
    """The native premultiplied over of two 8-bit rasters (TRop::over, common/trop/tover.cpp).

    Each channel, alpha included, is the top value plus the bottom value scaled by the top's
    transparency; a transparent top keeps the bottom. The build picks one of two native
    loops: do_overT2 works in double precision and truncates, while a 64-bit Windows build
    (USE_SSE2) runs do_over_SSE2, which works in single precision and rounds to nearest even
    (_mm_cvtps_epi32). The worker runs on this machine, so the platform selects the loop.
    """
    if top[3] == 255:
        return top
    if top[3] == 0:
        return bottom
    if sys.platform == "win32":
        factor = _float32(_float32(255.0 - top[3]) / _float32(255.0))
        scaled = [_float32(top[index] + _float32(bottom[index] * factor)) for index in range(4)]
        out = [round(min(_float32(255.0), value)) for value in scaled]
        return (out[0], out[1], out[2], out[3])
    rest = 255 - top[3]
    out = [min(255, int(top[index] + (bottom[index] * rest) / 255.0)) for index in range(3)]
    alpha = int(top[3] + (bottom[3] * rest) / 255.0)
    return (out[0], out[1], out[2], alpha)


RECT = {"coordinate_space": "raster_pixels_lower_left", "x": 0, "y": 0, "width": 4, "height": 1}
LAYERS = {
    1: [(0, 0, 0, 0), (100, 50, 0, 200), (10, 20, 30, 40), (255, 255, 255, 255)],
    2: [(60, 0, 0, 128), (0, 0, 90, 90), (0, 0, 0, 0), (20, 10, 5, 30)],
    3: [(5, 5, 5, 5), (200, 0, 0, 255), (40, 40, 0, 41), (0, 0, 0, 0)],
}


def _pixels(case: NativeAcceptance, document: str, level: str, number: int) -> list[Pixel]:
    params = {"document_id": document, "level_id": level, "drawing_id": _id(number), **RECT}
    rows = case.success("raster.read_pixels", params)["pixels"]
    return [(row["r"], row["g"], row["b"], row["a"]) for row in rows]


def _id(number: int) -> dict[str, Any]:
    return {"number": number, "suffix": ""}


def _rgba_scene(case: NativeAcceptance) -> tuple[str, str]:
    document = case.create("Merge rgba")
    level = case.mutate("level.create", document, name="Paint", format="rgba8")["level_id"]
    for number, pixels in LAYERS.items():
        target = {"level_id": level, "drawing_id": _id(number)}
        case.mutate(
            "drawing.create", document, **target, format="rgba8", width=4, height=1, dpi=120
        )
        values = [dict(zip("rgba", pixel, strict=True)) for pixel in pixels]
        case.mutate(
            "raster.patch", document, **target, **RECT, sharing="all_exposures", pixels=values
        )
    column = case.mutate("column.create", document, name="Paint")["column_id"]
    case.mutate(
        "column.expose",
        document,
        column_id=column,
        level_id=level,
        drawing_id=_id(1),
        start_frame=0,
        length=1,
    )
    return document, level


@acceptance_case
def drawing_merge_rgba_composites_premultiplied(case: NativeAcceptance) -> None:
    """Composite rgba8 drawings over and under exactly as the native premultiplied over.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, level = _rgba_scene(case)
    target = {"level_id": level, "drawing_id": _id(1)}
    sources = [{"level_id": level, "drawing_id": _id(number)} for number in (2, 3)]
    over = case.mutate("drawing.merge", document, **_merge(target, sources, "over"))
    case.assertEqual((over["plan"], over["plan_digest"], over["format"]), (None, None, "rgba8"))
    expected = [
        _over(_over(bottom, middle), top)
        for bottom, middle, top in zip(LAYERS[1], LAYERS[2], LAYERS[3], strict=True)
    ]
    case.assertEqual(_pixels(case, document, level, 1), expected)
    case.assertEqual(_pixels(case, document, level, 2), LAYERS[2])
    target = {"level_id": level, "drawing_id": _id(2)}
    case.mutate("drawing.merge", document, **_merge(target, sources[1:], "under"))
    case.assertEqual(
        _pixels(case, document, level, 2),
        [_over(below, above) for above, below in zip(LAYERS[2], LAYERS[3], strict=True)],
    )
    case.mutate("drawing.merge", document, **_merge(target, sources[1:], "replace"))
    case.assertEqual(_pixels(case, document, level, 2), LAYERS[3])
    verify_package(case, document, "MergeRgba")


def _refused(case: NativeAcceptance, document: str, params: dict, code: str, reason: str) -> None:
    error = case.handler_failure("drawing.merge", case.write_params(document, params), code)
    case.assertEqual(error["details"].get("reason"), reason, error)


@acceptance_case
def drawing_merge_refusals_change_nothing(case: NativeAcceptance) -> None:
    """Refuse Toonz raster, other formats, other grids, wrong source counts and locked uses.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document, level = _rgba_scene(case)
    target = {"level_id": level, "drawing_id": _id(1)}
    own = [{"level_id": level, "drawing_id": _id(2)}]
    vector = _vector_level(case, document, "Ink")
    case.mutate("drawing.create", document, level_id=vector, drawing_id=_id(1), format="vector")
    raster = case.mutate("level.create", document, name="Tlv", format="toonzRaster")["level_id"]
    case.mutate(
        "drawing.create",
        document,
        level_id=raster,
        drawing_id=_id(1),
        format="toonzRaster",
        width=4,
        height=1,
        dpi=120,
    )
    small = case.mutate("level.create", document, name="Small", format="rgba8")["level_id"]
    case.mutate(
        "drawing.create",
        document,
        level_id=small,
        drawing_id=_id(1),
        format="rgba8",
        width=2,
        height=1,
        dpi=120,
    )
    tlv = {"level_id": raster, "drawing_id": _id(1)}
    _refused(case, document, _merge(tlv, own, "over"), "unsupported_type", "toonz_raster_merge")
    vector_source = [{"level_id": vector, "drawing_id": _id(1)}]
    _refused(
        case, document, _merge(target, vector_source, "over"), "unsupported_type", "format_differs"
    )
    other_grid = [{"level_id": small, "drawing_id": _id(1)}]
    _refused(
        case,
        document,
        _merge(target, other_grid, "over"),
        "unsupported_target",
        "raster_geometry_differs",
    )
    both = own + [{"level_id": level, "drawing_id": _id(3)}]
    _refused(
        case, document, _merge(target, both, "replace"), "invalid_params", "replace_one_source"
    )
    itself = [{"level_id": level, "drawing_id": _id(1)}]
    _refused(case, document, _merge(target, itself, "over"), "invalid_params", "same_drawing")
    _refused(
        case, document, _merge(target, own + own, "over"), "invalid_params", "duplicate_source"
    )
    mapped = _merge(target, own, "over", style_map=[{"from": 1, "to": 1}])
    _refused(case, document, mapped, "invalid_params", "style_map_unused")
    missing = [{"level_id": level, "drawing_id": _id(9)}]
    case.handler_failure(
        "drawing.merge", case.write_params(document, _merge(target, missing, "over")), "not_found"
    )
    column = case.success("scene.summary", {"document_id": document})["columns"][0]["column_id"]
    case.mutate("column.update", document, column_id=column, locked=True)
    case.handler_failure(
        "drawing.merge", case.write_params(document, _merge(target, own, "over")), "locked"
    )
