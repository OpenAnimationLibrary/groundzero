"""Raster editing (w5-styles-raster slices R1 to R3, W5 item 19).

`raster.fill` floods from a point with the native fill, every option explicit, or fills a
mask; `raster.area.clear` clears a mask as the Selection tool's Delete does. Masks select
pixels by their centres (rectangle, even-odd polygon) or by Toonz raster style. Every edit
is computed on a clone and published only when it changes a pixel; the saved package
reopens with the same digest, the editor's loader reads it and the batch renderer draws it
as the worker does.
"""

from __future__ import annotations

from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_drawing_merge_cases import verify_package
from mcp_vector_base_cases import _pixel

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DRAWING = {"number": 1, "suffix": ""}
SIZE = 8
PAINT = {"r": 30, "g": 160, "b": 90, "a": 255}
SPACE = {"sharing": "all_exposures", "coordinate_space": "raster_pixels_lower_left"}
EMPTY = {"ink": 0, "paint": 0, "tone": 255}
Grid = list[list[dict[str, int]]]


def _whole() -> dict[str, Any]:
    return {"coordinate_space": "raster_pixels_lower_left", "x": 0, "y": 0}


def _read(case: NativeAcceptance, document: str, target: dict) -> list[dict[str, int]]:
    params = {"document_id": document, **target, **_whole(), "width": SIZE, "height": SIZE}
    return case.success("raster.read_pixels", params)["pixels"]


def _ring() -> Grid:
    """An 8 by 8 Toonz raster with a pure ink square outline from 1 to 6 on both axes."""
    grid = [[dict(EMPTY) for _x in range(SIZE)] for _y in range(SIZE)]
    for y in range(1, 7):
        for x in range(1, 7):
            if x in (1, 6) or y in (1, 6):
                grid[y][x] = {"ink": 1, "paint": 0, "tone": 0}
    return grid


def _flat(grid: Grid) -> list[dict[str, int]]:
    return [pixel for row in grid for pixel in row]


def _level(case: NativeAcceptance, document: str, image_format: str) -> dict[str, Any]:
    """A level of one 8 by 8 drawing exposed at frame 0."""
    level = case.mutate("level.create", document, name=image_format, format=image_format)
    target = {"level_id": level["level_id"], "drawing_id": DRAWING}
    case.mutate(
        "drawing.create", document, **target, format=image_format, width=SIZE, height=SIZE, dpi=120
    )
    column = case.mutate("column.create", document, name=image_format)["column_id"]
    case.mutate("column.expose", document, column_id=column, **target, start_frame=0, length=1)
    return target


def _toonz(case: NativeAcceptance, document: str) -> tuple[dict[str, Any], int]:
    target = _level(case, document, "toonzRaster")
    style = case.mutate(
        "palette.create_style", document, level_id=target["level_id"], name="Fill", color=PAINT
    )["style_id"]
    case.mutate(
        "raster.patch",
        document,
        **target,
        **_whole(),
        width=SIZE,
        height=SIZE,
        sharing="all_exposures",
        pixels=_flat(_ring()),
    )
    return target, style


def _toonz_options(style: int, target: str = "areas", **extra: Any) -> dict[str, Any]:
    options = {
        "style_id": style,
        "target": target,
        "empty_only": False,
        "fill_depth": {"min": 0, "max": 0},
        "prevailing": True,
        "region_defined_by_paint": True,
    }
    return {"toonz_raster": {**options, **extra}, "rgba8": None}


def _point(x: int, y: int) -> dict[str, Any]:
    return {"kind": "point", "x": x, "y": y}


def _rect(x: int, y: int, width: int, height: int) -> dict[str, Any]:
    return {"kind": "rect", "rect": {"x": x, "y": y, "width": width, "height": height}}


def _toonz_point_fill(case: NativeAcceptance, document: str, target: dict, style: int) -> None:
    """The native point fill paints the inside of the ink ring and nothing else."""
    before = _read(case, document, target)
    filled = case.mutate(
        "raster.fill", document, **target, **SPACE, mode=_point(3, 3), **_toonz_options(style)
    )
    case.assertEqual((filled["changed"], filled["format"]), (True, "toonzRaster"))
    # Prevailing paint also goes under the pure ink at the ends of each filled row.
    case.assertEqual(filled["changed_pixels"], 24)
    case.assertEqual(filled["changed_rect"], {"x": 1, "y": 2, "width": 6, "height": 4})
    expected = _ring()
    for y in range(2, 6):
        for x in range(1, 7):
            expected[y][x] = {**expected[y][x], "paint": style}
    case.assertEqual(_read(case, document, target), _flat(expected))
    case.assertNotEqual(_read(case, document, target), before)
    digest = case.success("drawing.inspect", {"document_id": document, **target})
    case.assertEqual(filled["content_digest"], digest["content_digest"])
    case.assertEqual(filled["savebox"], {"x": 1, "y": 1, "width": 6, "height": 6})
    revision = case.revisions[document]
    again = case.mutate(
        "raster.fill", document, **target, **SPACE, mode=_point(3, 3), **_toonz_options(style)
    )
    case.assertFalse(again["changed"])
    case.assertEqual(case.revisions[document], revision, "a fill that changes nothing")


def _toonz_area_and_clear(case: NativeAcceptance, document: str, target: dict, style: int) -> None:
    """A polygon area fill inks the ring's left edge; a style mask clears that ink only."""
    polygon = {
        "kind": "polygon",
        "points": [
            {"x": 0.5, "y": 0.5},
            {"x": 2, "y": 0.5},
            {"x": 2, "y": 7.5},
            {"x": 0.5, "y": 7.5},
        ],
    }
    area = {"kind": "area", "mask": polygon}
    lines = case.mutate(
        "raster.fill", document, **target, **SPACE, mode=area, **_toonz_options(style, "lines")
    )
    case.assertEqual(lines["changed_pixels"], 6, "the ring's six left pixels take the ink")
    pixels = _read(case, document, target)
    case.assertEqual(pixels[3 * SIZE + 1], {"ink": style, "paint": style, "tone": 0})
    mask = {"kind": "styles", "channel": "ink", "style_ids": [style], "within": None}
    cleared = case.mutate(
        "raster.area.clear", document, **target, **SPACE, mask=mask, channels="ink_only"
    )
    case.assertEqual(cleared["changed_pixels"], 6)
    pixels = _read(case, document, target)
    case.assertEqual(pixels[3 * SIZE + 1], {"ink": 0, "paint": style, "tone": 255})
    case.assertEqual(pixels[SIZE + 1], EMPTY)
    case.assertEqual(pixels[3 * SIZE + 3], {"ink": 0, "paint": style, "tone": 255})
    revision = case.revisions[document]
    nothing = case.mutate(
        "raster.area.clear", document, **target, **SPACE, mask=mask, channels="all"
    )
    case.assertEqual((nothing["changed"], nothing["changed_rect"]), (False, None))
    case.assertEqual(case.revisions[document], revision)


def _rgba(case: NativeAcceptance, document: str) -> dict[str, Any]:
    target = _level(case, document, "rgba8")
    opaque = {"r": 200, "g": 40, "b": 40, "a": 255}
    pixels = [
        opaque if x == 7 else {"r": 0, "g": 0, "b": 0, "a": 0} for _y in range(8) for x in range(8)
    ]
    case.mutate(
        "raster.patch", document, **target, **_whole(), width=8, height=8,
        sharing="all_exposures", pixels=pixels,
    )  # fmt: skip
    return target


def _rgba_fills(case: NativeAcceptance, document: str, target: dict) -> None:
    """A translucent point fill is written premultiplied; an area fill goes behind."""
    colour = {"r": 200, "g": 100, "b": 0, "a": 128}
    options = {
        "toonz_raster": None,
        "rgba8": {"color": colour, "fill_depth": 0, "empty_only": True},
    }
    filled = case.mutate("raster.fill", document, **target, **SPACE, mode=_point(0, 0), **options)
    case.assertEqual(filled["changed_pixels"], 56, "the transparent area left of the column")
    pixels = _read(case, document, target)
    case.assertEqual(pixels[0], {"r": 100, "g": 50, "b": 0, "a": 128})
    case.assertEqual(pixels[7], {"r": 200, "g": 40, "b": 40, "a": 255})
    case.assertEqual(filled["savebox"], {"x": 0, "y": 0, "width": 8, "height": 8})
    behind = {"toonz_raster": None, "rgba8": {**options["rgba8"], "empty_only": False}}
    area = {"kind": "area", "mask": _rect(6, 0, 2, 1)}
    case.mutate("raster.fill", document, **target, **SPACE, mode=area, **behind)
    pixels = _read(case, document, target)
    case.assertEqual(pixels[7], {"r": 200, "g": 40, "b": 40, "a": 255}, "opaque art stays on top")
    case.assertEqual(pixels[6]["a"], 192, "translucent paint under translucent paint")
    case.mutate(
        "raster.area.clear", document, **target, **SPACE, mask=_rect(0, 0, 2, 8), channels="all"
    )
    case.assertEqual(_read(case, document, target)[SIZE + 1], {"r": 0, "g": 0, "b": 0, "a": 0})


@acceptance_case
def raster_fill_and_clear_reopen_and_render_as_the_batch_renderer(case: NativeAcceptance) -> None:
    """Fill and clear Toonz raster and rgba8 drawings; every loader and renderer agrees.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Raster edits")
    target, style = _toonz(case, document)
    _toonz_point_fill(case, document, target, style)
    _toonz_area_and_clear(case, document, target, style)
    rgba = _rgba(case, document)
    _rgba_fills(case, document, rgba)
    worker = verify_package(case, document, "RasterEdits")
    # The 8 by 8 drawings sit at the camera centre: pixel (16, 16) is drawing pixel (4, 3).
    case.assertEqual(_pixel(worker, 16, 16)[3], 255)


def _refuse(case: NativeAcceptance, document: str, tool: str, params: dict, code: str) -> dict:
    return case.handler_failure(tool, case.write_params(document, params), code)


@acceptance_case
def raster_edit_refusals_change_nothing(case: NativeAcceptance) -> None:
    """Options of the other format, rgba8 channels, style masks on rgba8, vector drawings,
    style 0 on lines, points outside and locked exposures are refused before any change.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Raster refusals")
    target, style = _toonz(case, document)
    rgba = _rgba(case, document)
    fill = {**target, **SPACE, "mode": _point(3, 3)}
    wrong = {
        **fill,
        "toonz_raster": None,
        "rgba8": {"color": PAINT, "fill_depth": 0, "empty_only": False},
    }
    error = _refuse(case, document, "raster.fill", wrong, "invalid_params")
    case.assertEqual(error["details"]["reason"], "options_format")
    zero = {**fill, **_toonz_options(0, "lines")}
    case.assertEqual(
        _refuse(case, document, "raster.fill", zero, "invalid_params")["details"]["reason"],
        "style_zero",
    )
    outside = {**target, **SPACE, "mode": _point(8, 0), **_toonz_options(style)}
    _refuse(case, document, "raster.fill", outside, "invalid_params")
    channels = {**rgba, **SPACE, "mask": _rect(0, 0, 1, 1), "channels": "paint_only"}
    error = _refuse(case, document, "raster.area.clear", channels, "invalid_params")
    case.assertEqual(error["details"]["reason"], "channels")
    styles = {"kind": "styles", "channel": "ink", "style_ids": [1], "within": None}
    mask = {**rgba, **SPACE, "mask": styles, "channels": "all"}
    error = _refuse(case, document, "raster.area.clear", mask, "invalid_params")
    case.assertEqual(error["details"]["reason"], "mask_format")
    vector = case.mutate("level.create", document, name="Ink", format="vector")["level_id"]
    case.mutate("drawing.create", document, level_id=vector, drawing_id=DRAWING, format="vector")
    clear = {"level_id": vector, "drawing_id": DRAWING, **SPACE, "mask": _rect(0, 0, 1, 1)}
    _refuse(case, document, "raster.area.clear", {**clear, "channels": "all"}, "unsupported_type")
    column = case.success("scene.summary", {"document_id": document})["columns"][0]["column_id"]
    case.mutate("column.update", document, column_id=column, locked=True)
    _refuse(case, document, "raster.fill", {**fill, **_toonz_options(style)}, "locked")
