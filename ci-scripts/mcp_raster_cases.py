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


def _level(
    case: NativeAcceptance, document: str, image_format: str, name: str = ""
) -> dict[str, Any]:
    """A level of one 8 by 8 drawing exposed at frame 0."""
    level = case.mutate("level.create", document, name=name or image_format, format=image_format)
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


IDENTITY = {"a11": 1, "a12": 0, "a13": 0, "a21": 0, "a22": 1, "a23": 0}
SQUARE = [
    {"r": 10, "g": 0, "b": 0, "a": 255},
    {"r": 0, "g": 20, "b": 0, "a": 255},
    {"r": 0, "g": 0, "b": 30, "a": 255},
    {"r": 40, "g": 40, "b": 40, "a": 255},
]
CLEAR = {"r": 0, "g": 0, "b": 0, "a": 0}


def _copy(source: dict, mask: dict, target: dict, **options: Any) -> dict[str, Any]:
    params = {
        "source": {**source, "mask": mask},
        "target": target,
        **SPACE,
        "transform": IDENTITY,
        "resampling": "closest_pixel",
        "compose": "replace",
        "source_after": "keep",
        "palette_mapping": {"mode": "none"},
        "dry_run": False,
    }
    return {**params, **options}


def _square_level(case: NativeAcceptance, document: str) -> dict[str, Any]:
    """An rgba8 8 by 8 drawing with a 2 by 2 square of four colours at the origin."""
    target = _level(case, document, "rgba8")
    case.mutate(
        "raster.patch", document, **target, **_whole(), width=2, height=2,
        sharing="all_exposures", pixels=SQUARE,
    )  # fmt: skip
    return target


def _move_and_scale(case: NativeAcceptance, document: str, target: dict) -> None:
    """An integer move is exact and clears the source; a scale by two repeats pixels."""
    moved = {**IDENTITY, "a13": 5, "a23": 5}
    for resampling in ("triangle", "closest_pixel"):
        preview = _copy(target, _rect(0, 0, 2, 2), target, transform=moved, dry_run=True)
        dry = case.success(
            "raster.area.copy",
            case.write_params(document, {**preview, "resampling": resampling}),
        )
        case.assertEqual((dry["exact"], dry["changed"], dry["losses"]), (True, False, []))
    params = _copy(target, _rect(0, 0, 2, 2), target, transform=moved, source_after="clear")
    done = case.mutate("raster.area.copy", document, **params)
    case.assertEqual((done["selected_pixels"], done["clipped_pixels"]), (4, 0))
    case.assertEqual(done["target_rect"], {"x": 5, "y": 5, "width": 2, "height": 2})
    pixels = _read(case, document, target)
    case.assertEqual(pixels[0], CLEAR, "a move clears the source")
    case.assertEqual(
        [pixels[5 * SIZE + 5], pixels[5 * SIZE + 6], pixels[6 * SIZE + 5], pixels[6 * SIZE + 6]],
        SQUARE,
    )
    scale = {"a11": 2, "a12": 0, "a13": -10, "a21": 0, "a22": 2, "a23": -10}
    scaled = case.mutate(
        "raster.area.copy", document, **_copy(target, _rect(5, 5, 1, 1), target, transform=scale)
    )
    case.assertFalse(scaled["exact"])
    pixels = _read(case, document, target)
    case.assertEqual([pixels[0], pixels[1], pixels[SIZE], pixels[SIZE + 1]], [SQUARE[0]] * 4)


def _clipped(case: NativeAcceptance, document: str, target: dict) -> None:
    """Pixels pushed past the edge are a loss to accept with the plan's digest."""
    near_edge = {**IDENTITY, "a13": 2, "a23": 2}
    params = _copy(target, _rect(5, 5, 2, 2), target, transform=near_edge)
    refused = case.failure("raster.area.copy", case.write_params(document, params))
    case.assertEqual(refused["code"], "losses_not_accepted")
    case.assertEqual(refused["details"]["missing"], ["clipped_pixels"])
    dry = case.success("raster.area.copy", case.write_params(document, {**params, "dry_run": True}))
    case.assertEqual((dry["clipped_pixels"], dry["losses"]), (3, ["clipped_pixels"]))
    accepted = {**params, "plan_digest": dry["plan_digest"], "accept_losses": ["clipped_pixels"]}
    done = case.mutate("raster.area.copy", document, **accepted)
    case.assertEqual((done["changed"], done["clipped_pixels"]), (True, 3))
    case.assertEqual(_read(case, document, target)[7 * SIZE + 7], SQUARE[0])


def _palette(case: NativeAcceptance, document: str, level: str) -> dict[str, Any]:
    return case.success("palette.inspect", {"document_id": document, "level_id": level})


def _between_levels(case: NativeAcceptance, document: str, source: dict, style: int) -> None:
    """Toonz raster between levels maps styles explicitly; into rgba8 it flattens."""
    other = case.mutate("level.create", document, name="Other", format="toonzRaster")
    target = {"level_id": other["level_id"], "drawing_id": DRAWING}
    case.mutate(
        "drawing.create", document, **target, format="toonzRaster", width=SIZE, height=SIZE, dpi=120
    )
    palette = _palette(case, document, other["level_id"])
    mask = _rect(0, 0, SIZE, SIZE)
    identity = _copy(source, mask, target, palette_mapping={"mode": "identity"})
    error = case.handler_failure(
        "raster.area.copy", case.write_params(document, identity), "invalid_params"
    )
    case.assertEqual(error["details"]["reason"], "palette_mapping")
    partial = {"mode": "explicit", "map": [{"from": 1, "to": 1}]}
    error = case.handler_failure(
        "raster.area.copy",
        case.write_params(document, _copy(source, mask, target, palette_mapping=partial)),
        "unsupported_style",
    )
    case.assertEqual(
        (error["details"]["reason"], error["details"]["styles"]), ("missing_in_map", [style])
    )
    full = {"mode": "explicit", "map": [{"from": 1, "to": 1}, {"from": style, "to": 1}]}
    done = case.mutate(
        "raster.area.copy", document, **_copy(source, mask, target, palette_mapping=full)
    )
    case.assertEqual(done["styles_used"], [1])
    case.assertEqual(
        _read(case, document, target)[3 * SIZE + 3], {"ink": 0, "paint": 1, "tone": 255}
    )
    case.assertEqual(_palette(case, document, other["level_id"]), palette, "the palette stays")
    rgba = _level(case, document, "rgba8", "Flat")
    flatten = {"mode": "flatten", "palette_frame": 0}
    case.mutate("raster.area.copy", document, **_copy(source, mask, rgba, palette_mapping=flatten))
    case.assertEqual(_read(case, document, rgba)[3 * SIZE + 3], PAINT)
    back = _copy(rgba, mask, source, palette_mapping={"mode": "none"})
    case.handler_failure("raster.area.copy", case.write_params(document, back), "unsupported_type")
    flat = {"a11": 0, "a12": 0, "a13": 0, "a21": 0, "a22": 1, "a23": 0}
    case.handler_failure(
        "raster.area.copy",
        case.write_params(document, _copy(rgba, mask, rgba, transform=flat)),
        "unsupported_transform",
    )


@acceptance_case
def copy_resampling_bounds_mapping(case: NativeAcceptance) -> None:
    """Move, scale and paste pixels with explicit resampling, clipping and palette mapping.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Raster copy")
    source, style = _toonz(case, document)
    case.mutate(
        "raster.fill", document, **source, **SPACE, mode=_point(3, 3), **_toonz_options(style)
    )
    rgba = _square_level(case, document)
    _move_and_scale(case, document, rgba)
    _clipped(case, document, rgba)
    _between_levels(case, document, source, style)
    verify_package(case, document, "RasterCopy")


SECOND = {"number": 2, "suffix": ""}


def _resizable(case: NativeAcceptance, document: str) -> tuple[str, int]:
    """A Toonz raster level of two 8 by 8 drawings (a painted ring, and the ring alone),
    the first held for two frames, with one hook on the first drawing."""
    target, style = _toonz(case, document)
    level = target["level_id"]
    case.mutate(
        "raster.fill", document, **target, **SPACE, mode=_point(3, 3), **_toonz_options(style)
    )
    second = {"level_id": level, "drawing_id": SECOND}
    case.mutate(
        "drawing.create", document, **second, format="toonzRaster", width=SIZE, height=SIZE, dpi=120
    )
    case.mutate(
        "raster.patch", document, **second, **_whole(), width=SIZE, height=SIZE,
        sharing="all_exposures", pixels=_flat(_ring()),
    )  # fmt: skip
    column = case.success("scene.summary", {"document_id": document})["columns"][0]["column_id"]
    case.mutate(
        "column.expose",
        document,
        column_id=column,
        **target,
        start_frame=0,
        length=2,
        overwrite=True,
    )
    case.mutate("column.expose", document, column_id=column, **second, start_frame=2, length=1)
    case.mutate(
        "hook.set",
        document,
        level_id=level,
        hook_number=1,
        unit="inch",
        positions=[{"drawing_id": DRAWING, "a": {"x": 0.01, "y": 0.02}}],
        coordinate_policy="native_roundtrip",
        max_coordinate_error_inch=1e-4,
    )
    return level, style


def _resize(level: str, width: int, height: int, anchor: str, **extra: Any) -> dict:
    return {
        "level_id": level,
        "width": width,
        "height": height,
        "anchor": anchor,
        "offset": {"x": 0, "y": 0},
        "hook_policy": "follow_artwork",
        "dry_run": False,
        **extra,
    }


def _hook(case: NativeAcceptance, document: str, level: str) -> tuple[float, float]:
    params = {"document_id": document, "expected_revision": case.revisions[document]}
    hooks = case.success("hook.inspect", {**params, "level_id": level})["hooks"]
    point = hooks[0]["keys"][0]["a"]
    return round(point["x"], 5), round(point["y"], 5)


def _cells(case: NativeAcceptance, document: str) -> list[Any]:
    column = case.success("scene.summary", {"document_id": document})["columns"][0]["column_id"]
    params = {"document_id": document, "column_id": column, "start_frame": 0, "length": 3}
    return [cell["drawing_id"] for cell in case.success("column.cells", params)["cells"]]


def _expand(case: NativeAcceptance, document: str, level: str) -> None:
    """A centred expansion copies every pixel two right and one up, and moves nothing."""
    target = {"level_id": level, "drawing_id": DRAWING}
    before, hook, cells = (
        _read(case, document, target),
        _hook(case, document, level),
        _cells(case, document),
    )
    grown = case.mutate("level.canvas.resize", document, **_resize(level, 12, 10, "center"))
    case.assertEqual(
        (grown["changed"], grown["losses"], grown["placement"]), (True, [], {"x": 2, "y": 1})
    )
    case.assertEqual(grown["artwork_offset_in"], {"x": 0, "y": 0})
    case.assertEqual(
        grown["camera_fit"], {"width_in": 0.1, "height_in": 10 / 120, "xres": 12, "yres": 10}
    )
    case.assertEqual((grown["committed_drawings"], grown["drawings_total"]), (2, 2))
    params = {"document_id": document, **target, "coordinate_space": "raster_pixels_lower_left"}
    after = case.success("raster.read_pixels", {**params, "x": 2, "y": 1, "width": 8, "height": 8})
    case.assertEqual(after["pixels"], before, "pixels are copied, never resampled")
    case.assertEqual((_hook(case, document, level), _cells(case, document)), (hook, cells))
    inspected = case.success("drawing.inspect", {"document_id": document, **target})
    case.assertEqual(
        (inspected["width"], inspected["height"], inspected["dpi"]), (12, 10, [120, 120])
    )


def _crop(case: NativeAcceptance, document: str, level: str) -> None:
    """A crop from the lower left is a loss; keep_coordinates also leaves the hook behind."""
    hook = _hook(case, document, level)
    params = _resize(level, 6, 6, "bottom_left", hook_policy="keep_coordinates")
    refused = case.failure("level.canvas.resize", case.write_params(document, params))
    case.assertEqual(refused["code"], "losses_not_accepted")
    case.assertEqual(sorted(refused["details"]["missing"]), ["cropped_pixels", "hooks_left_behind"])
    dry = case.success(
        "level.canvas.resize", case.write_params(document, {**params, "dry_run": True})
    )
    case.assertEqual(dry["changed"], False)
    case.assertGreater(dry["cropped_pixels_total"], 0)
    case.assertEqual(dry["artwork_offset_in"], {"x": 3 / 120, "y": 2 / 120})
    stale = {**params, "plan_digest": dry["plan_digest"], "accept_losses": dry["losses"]}
    first = {"level_id": level, "drawing_id": DRAWING}
    case.mutate(
        "raster.patch", document, **first, **_whole(), width=1, height=1,
        sharing="all_exposures", pixels=[{"ink": 1, "paint": 0, "tone": 0}],
    )  # fmt: skip
    changed = case.failure("level.canvas.resize", case.write_params(document, stale))
    case.assertEqual(changed["code"], "plan_changed", "the person changed a drawing since")
    dry = case.success(
        "level.canvas.resize", case.write_params(document, {**params, "dry_run": True})
    )
    accepted = {**params, "plan_digest": dry["plan_digest"], "accept_losses": dry["losses"]}
    done = case.mutate("level.canvas.resize", document, **accepted)
    case.assertEqual(done["size_after"], {"width": 6, "height": 6})
    case.assertEqual(_hook(case, document, level), hook, "keep_coordinates keeps the hook")


def _follow(case: NativeAcceptance, document: str, level: str) -> None:
    """follow_artwork moves the hook with the artwork's stage displacement."""
    hook = _hook(case, document, level)
    moved = case.mutate(
        "level.canvas.resize", document, **_resize(level, 10, 6, "left", offset={"x": 1, "y": 0})
    )
    shift = moved["artwork_offset_in"]
    case.assertEqual(shift, {"x": -1 / 120, "y": 0})
    case.assertEqual(_hook(case, document, level), (round(hook[0] + shift["x"], 5), hook[1]))
    case.assertTrue(all(row["moved"] for row in moved["hooks"]))


@acceptance_case
def resize_keeps_pixels_hooks_and_exposures_by_policy(case: NativeAcceptance) -> None:
    """Expand, crop and shift a Toonz raster level's canvas; reopen and render it.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Canvas")
    level, _style = _resizable(case, document)
    _expand(case, document, level)
    _crop(case, document, level)
    _follow(case, document, level)
    verify_package(case, document, "Canvas")
    vector = case.mutate("level.create", document, name="Ink", format="vector")["level_id"]
    case.mutate("drawing.create", document, level_id=vector, drawing_id=DRAWING, format="vector")
    error = case.handler_failure(
        "level.canvas.resize", case.write_params(document, _resize(vector, 4, 4, "center")),
        "unsupported_level",
    )  # fmt: skip
    case.assertEqual(error["details"]["reason"], "vector_level")
    revision = case.revisions[document]
    same = case.mutate("level.canvas.resize", document, **_resize(level, 10, 6, "center"))
    case.assertEqual((same["changed"], case.revisions[document]), (False, revision))


@acceptance_case(worker_only="needs --test-write-fault, which the adapter never passes")
def canvas_resize_allocation_and_commit_fault(case: NativeAcceptance) -> None:
    """A preparation failure changes nothing; a commit failure names what changed.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    from mcp_failure_cases import _fault_worker

    _fault_worker(case, "canvas-prepare", "--test-write-fault", "native:canvas-prepare")
    document = case.create("Canvas fault")
    level, _style = _resizable(case, document)
    revision = case.revisions[document]
    error = case.failure(
        "level.canvas.resize", case.write_params(document, _resize(level, 12, 12, "center"))
    )
    case.assertEqual(
        (error["code"], error["details"]["bound"]), ("resource_limit", "prepared_bytes")
    )
    case.assertEqual(case.success("scene.summary", {"document_id": document})["revision"], revision)
    _fault_worker(case, "canvas-commit", "--test-write-fault", "native:canvas-commit")
    case.revisions.clear()
    document = case.create("Canvas commit")
    level, _style = _resizable(case, document)
    error = case.failure(
        "level.canvas.resize", case.write_params(document, _resize(level, 12, 12, "center"))
    )
    case.assertEqual(error["code"], "partially_applied")
    case.assertEqual(
        (error["details"]["cause_code"], error["details"]["committed_drawings"]),
        ("native_error", 1),
    )
    sizes = [
        case.success(
            "drawing.inspect", {"document_id": document, "level_id": level, "drawing_id": drawing}
        )["width"]
        for drawing in (DRAWING, SECOND)
    ]
    case.assertEqual(sizes, [12, 8], "the first drawing was replaced, the second was not")
