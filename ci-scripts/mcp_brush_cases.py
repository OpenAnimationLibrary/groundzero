"""The brushes toolset: sampled strokes through the native brush engines (drawing-tools B1-B4).

A gesture is replayed through the editor's own engine on a copy of the drawing, published after
the native PLI round trip, and read back: a dry run and the write agree on what the engine
made, an exact retry replays the receipt, save and reopen keep the drawing, and the same request
in a fresh worker gives the same engine output (determinism is claimed for one build and
platform, D-DT-12).
"""

from __future__ import annotations

import math
import uuid
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_drawing_cases import _style
from mcp_style_remap_cases import SPACE, _square, _usage_job
from mcp_text_cases import _pixels
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DRAWING = {"number": 1, "suffix": ""}
DIGEST = r"^sha256:[0-9a-f]{64}$"


def curve(pressure: bool = True, scale: float = 1.0) -> list[dict[str, Any]]:
    """A smooth arc of 25 samples, 8 ms apart, in drawing units."""
    samples = []
    for index in range(25):
        t = index / 24
        sample: dict[str, Any] = {
            "x": scale * (-60 + 120 * t),
            "y": scale * 30 * math.sin(t * math.pi),
            "t_ms": 8 * index,
        }
        if pressure:
            sample["pressure"] = round(0.2 + 0.7 * t, 4)
        samples.append(sample)
    return samples


def vector_brush(**overrides: Any) -> dict[str, Any]:
    """Every option of the vector engine, explicit."""
    brush = {
        "engine": "vector",
        "style_id": 1,
        "size": {"min": 2, "max": 8},
        "accuracy": 20,
        "smooth": 0,
        "pressure_sensitivity": True,
        "break_sharp_angles": False,
        "fluid_width": 0,
        "cap": "round",
        "join": "round",
        "miter_limit": 4,
        "paint_mode": "normal",
        "draw_order": "over_all",
        "auto_close": False,
        "auto_fill": False,
        "auto_group": False,
        "art_layer": "off",
        "fitting": {"pixel_size": 1},
    }
    brush.update(overrides)
    return brush


def vector_level(case: NativeAcceptance, document: str, name: str = "Brush") -> str:
    level = case.mutate("level.create", document, name=name, format="vector")["level_id"]
    case.mutate("drawing.create", document, level_id=level, drawing_id=DRAWING, format="vector")
    return level


def stroke_args(level: str, **overrides: Any) -> dict[str, Any]:
    args = {
        "level_id": level,
        "drawing_id": DRAWING,
        "sharing": "all_exposures",
        "brush": vector_brush(),
        "samples": curve(),
        "pressure_input": "samples",
        "assistance": {"mode": "off"},
    }
    args.update(overrides)
    return args


def stroke_tool(args: dict[str, Any]) -> str:
    """brush.stroke paints vector drawings, brush.stroke.raster the others."""
    return "brush.stroke" if args["brush"]["engine"] == "vector" else "brush.stroke.raster"


def preview(case: NativeAcceptance, document: str, args: dict[str, Any]) -> dict[str, Any]:
    """brush.stroke with dry_run: what the write would give; the revision stays."""
    before = case.revisions[document]
    params = case.write_params(document, {**args, "dry_run": True})
    planned = case.success(stroke_tool(args), params)
    case.assertIs(planned["dry_run"], True)
    case.assertEqual(planned["revision"], before)
    return planned


def inspect(case: NativeAcceptance, document: str, level: str) -> dict[str, Any]:
    return case.success(
        "drawing.inspect", {"document_id": document, "level_id": level, "drawing_id": DRAWING}
    )


def expose(case: NativeAcceptance, document: str, level: str) -> None:
    column = case.mutate("column.create", document, name="Brush exposure")
    case.mutate(
        "column.expose",
        document,
        level_id=level,
        drawing_id=DRAWING,
        column_id=column["column_id"],
        start_frame=0,
        length=1,
    )


def _fresh_call(worker: Worker, method: str, params: dict[str, Any]) -> dict[str, Any]:
    if "operation_id" in params:
        params = {**params, "operation_id": f"{params['operation_id']}-{uuid.uuid4().hex}"}
    response = worker.call(method, params)
    if "error" in response:
        raise AssertionError(f"{method}: {response}")
    return response["result"]


def _fresh_output(
    case: NativeAcceptance, args: dict[str, Any], drawing: dict[str, Any] | None = None
) -> str:
    """The output digest of the same stroke in a new worker on a new document."""
    fresh = Worker(
        case.native_executable,
        case.workspace,
        case.inputs,
        case.directory / "brush-fresh.stderr.log",
    )
    case.addCleanup(fresh.close)
    scene = {
        "operation_id": "fresh-scene",
        "name": "Fresh",
        "width_px": 32,
        "height_px": 32,
        "width_in": 32 / 120,
        "height_in": 32 / 120,
        "frame_rate": 24,
    }
    created = _fresh_call(fresh, "scene.create", scene)
    document = created["document_id"]
    drawing = drawing or {"format": "vector"}
    level = _fresh_call(
        fresh,
        "level.create",
        {
            "document_id": document,
            "expected_revision": created["revision"],
            "operation_id": "fresh-level",
            "name": "Brush",
            "format": drawing["format"],
        },
    )
    revision = level["revision"]
    if drawing.get("style"):
        style = _fresh_call(
            fresh,
            "palette.create_style",
            {
                "document_id": document,
                "expected_revision": revision,
                "operation_id": "fresh-style",
                "level_id": level["level_id"],
                "name": "Editable paint",
                "color": {"r": 23, "g": 41, "b": 73, "a": 255},
            },
        )
        revision = style["revision"]
    shape = {key: value for key, value in drawing.items() if key != "style"}
    made = _fresh_call(
        fresh,
        "drawing.create",
        {
            **shape,
            "document_id": document,
            "expected_revision": revision,
            "operation_id": "fresh-drawing",
            "level_id": level["level_id"],
            "drawing_id": DRAWING,
        },
    )
    params = {
        **args,
        "level_id": level["level_id"],
        "document_id": document,
        "expected_revision": made["revision"],
        "operation_id": "fresh-stroke",
    }
    return _fresh_call(fresh, stroke_tool(args), params)["output_digest"]


@acceptance_case
def brush_stroke_replays_publishes_and_reopens(case: NativeAcceptance) -> None:
    """A vector gesture: dry run equals write, retry replays, reopen and a fresh worker agree.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Brush")
    level = vector_level(case, document)
    # Inside the 32 px camera (about 14 drawing units wide).
    args = stroke_args(level, samples=curve(scale=0.1))
    before = case.revisions[document]
    planned = preview(case, document, args)
    case.assertEqual(case.revisions[document], before)
    case.assertEqual(planned["engine"], "vector")
    case.assertEqual(len(planned["vector"]["strokes_added"]), 1, planned)
    case.assertEqual(planned["vector"]["strokes_added"][0]["kind"], "centerline")
    params = case.write_params(document, args)
    result = case.success("brush.stroke", params)
    case.revisions[document] = result["revision"]
    case.assertNotEqual(result["revision"], before)
    case.assertEqual(case.success("brush.stroke", params), result, "retry did not replay")
    for key in ("content_digest", "inputs_digest", "output_digest"):
        case.assertRegex(result[key], DIGEST)
    case.assertEqual(result["output_digest"], planned["output_digest"])
    case.assertEqual(result["inputs_digest"], planned["inputs_digest"])
    case.assertEqual(result["determinism"], "same_build_and_platform")
    case.assertEqual(result["assistance"], {"mode": "off", "multiplier": 1, "fingerprint": None})
    case.assertIsNone(result["raster"])
    vector = result["vector"]
    case.assertEqual(len(vector["strokes_added"]), 1)
    case.assertEqual(vector["stroke_count_after"], 1)
    case.assertEqual(vector["camera_dpi"], 120)
    case.assertLess(vector["max_quantization_error"], 0.01)
    case.assertGreater(result["generated_point_count"], 0)
    case.assertEqual(inspect(case, document, level)["content_digest"], result["content_digest"])
    expose(case, document, level)
    pixels = _pixels(case, document)
    case.assertTrue(any(pixel[3] for pixel in pixels), "the stroke rendered nothing")
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "brush"))
    opened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    reopened_level = case.success("scene.summary", {"document_id": opened})["levels"][0]
    case.assertEqual(
        inspect(case, opened, reopened_level["level_id"])["content_digest"],
        result["content_digest"],
    )
    case.assertEqual(_pixels(case, opened), pixels)
    case.assertEqual(_fresh_output(case, args), result["output_digest"])


@acceptance_case
def brush_stroke_paint_modes_and_options(case: NativeAcceptance) -> None:
    """Paint Fills makes a filled shape; Break splits at corners; no pressure uses max size.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Brush options")
    level = vector_level(case, document)
    shape = case.mutate(
        "brush.stroke",
        document,
        **stroke_args(level, brush=vector_brush(paint_mode="paint_fills")),
    )
    case.assertEqual([s["kind"] for s in shape["vector"]["strokes_added"]], ["fill_shape"])
    case.assertTrue(shape["vector"]["strokes_added"][0]["closed"])
    case.assertGreaterEqual(shape["vector"]["regions_filled"], 1)
    zigzag = [
        {"x": -40 + 20 * index, "y": 20 * (index % 2), "t_ms": 10 * index} for index in range(5)
    ]
    second = vector_level(case, document, "Corners")
    broken = case.mutate(
        "brush.stroke",
        document,
        **stroke_args(
            second,
            brush=vector_brush(break_sharp_angles=True, pressure_sensitivity=False),
            samples=zigzag,
            pressure_input="none",
        ),
    )
    case.assertGreater(len(broken["vector"]["strokes_added"]), 1, broken)


@acceptance_case
def brush_stroke_refusals_change_nothing(case: NativeAcceptance) -> None:
    """Every refusal keeps the revision and the drawing, the engine settings' included.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Brush refusals")
    level = vector_level(case, document)
    late = curve()
    late[3] = {**late[3], "t_ms": 1}
    far = [
        {"x": 30000 if index % 2 else -30000, "y": 0, "t_ms": index, "pressure": 1}
        for index in range(4)
    ]
    refusals = [
        (stroke_args(level, samples=late), "invalid_params"),
        (stroke_args(level, pressure_input="none"), "invalid_params"),
        (stroke_args(level, samples=curve(pressure=False)), "invalid_params"),
        (stroke_args(level, brush=vector_brush(style_id=4000)), "unsupported_style"),
        (stroke_args(level, brush=vector_brush(size={"min": 9, "max": 2})), "invalid_params"),
        (
            stroke_args(
                level, brush=vector_brush(paint_mode="paint_fills", art_layer="colour_art")
            ),
            "invalid_params",
        ),
        (
            stroke_args(level, brush=vector_brush(fitting={"pixel_size": 0.05}), samples=far),
            "resource_limit",
        ),
    ]
    for args, code in refusals:
        case.handler_failure("brush.stroke", case.write_params(document, args), code)
    raster = case.mutate("level.create", document, name="Paper", format="toonzRaster")
    case.mutate(
        "drawing.create",
        document,
        level_id=raster["level_id"],
        drawing_id=DRAWING,
        format="toonzRaster",
        width=64,
        height=64,
        dpi=72,
    )
    case.handler_failure(
        "brush.stroke",
        case.write_params(document, stroke_args(raster["level_id"])),
        "unsupported_type",
    )
    case.schema_failure(
        "brush.stroke",
        case.write_params(document, stroke_args(level, brush=vector_brush(tip="round"))),
    )
    case.assertEqual(inspect(case, document, level)["stroke_count"], 0)


RASTER_SIZE = {"width": 32, "height": 32, "dpi": 120}


def raster_level(case: NativeAcceptance, document: str, image_format: str) -> str:
    level = case.mutate("level.create", document, name=image_format, format=image_format)
    case.mutate(
        "drawing.create",
        document,
        level_id=level["level_id"],
        drawing_id=DRAWING,
        format=image_format,
        **RASTER_SIZE,
    )
    return level["level_id"]


def raster_line(y: float = 16.5) -> list[dict[str, Any]]:
    return [{"x": 4 + 2.4 * index, "y": y, "t_ms": 6 * index} for index in range(11)]


def toonz_brush(style: int, **overrides: Any) -> dict[str, Any]:
    brush = {
        "engine": "toonz_raster",
        "style_id": style,
        "size": {"min": 3, "max": 3},
        "hardness": 100,
        "smooth": 0,
        "pencil": True,
        "pressure_sensitivity": False,
        "draw_order": "over_all",
        "lock_alpha": False,
    }
    brush.update(overrides)
    return brush


def fullcolor_brush(**overrides: Any) -> dict[str, Any]:
    brush = {
        "engine": "fullcolor",
        "color": {"r": 20, "g": 90, "b": 200, "a": 255},
        "size": {"min": 3, "max": 5},
        "hardness": 80,
        "opacity": {"min": 100, "max": 100},
        "pressure_sensitivity": False,
        "lock_alpha": False,
    }
    brush.update(overrides)
    return brush


def _raster_stroke(
    case: NativeAcceptance, document: str, level: str, brush: dict[str, Any]
) -> tuple[dict[str, Any], dict[str, Any]]:
    args = stroke_args(level, brush=brush, samples=raster_line(), pressure_input="none")
    planned = preview(case, document, args)
    result = case.mutate(stroke_tool(args), document, **args)
    case.assertEqual(result["output_digest"], planned["output_digest"])
    case.assertIsNone(planned["vector"])
    case.assertIsNone(result["vector"])
    raster = result["raster"]
    case.assertGreater(raster["changed_pixels"], 0)
    case.assertEqual(raster, planned["raster"])
    case.assertRegex(raster["engine_version"], r"^(toonz_raster|fullcolor)@")
    rect = raster["changed_rect"]
    case.assertLessEqual(rect["y"], 16)
    case.assertGreaterEqual(rect["y"] + rect["height"], 17)
    case.assertEqual(inspect(case, document, level)["content_digest"], result["content_digest"])
    return args, result


def _reopened_digests(case: NativeAcceptance, document: str) -> dict[str, str]:
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "rasters"))
    opened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    levels = case.success("scene.summary", {"document_id": opened})["levels"]
    return {
        level["name"]: inspect(case, opened, level["level_id"])["content_digest"]
        for level in levels
    }


@acceptance_case
def brush_raster_engines_paint_reopen_and_repeat(case: NativeAcceptance) -> None:
    """Toonz raster and full-colour strokes: preview equals write, reopen and repeat agree.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Raster brushes")
    toonz = raster_level(case, document, "toonzRaster")
    style = _style(case, document, toonz)
    toonz_args, toonz_result = _raster_stroke(case, document, toonz, toonz_brush(style))
    color = raster_level(case, document, "rgba8")
    color_args, color_result = _raster_stroke(case, document, color, fullcolor_brush())
    case.assertEqual(
        _reopened_digests(case, document),
        {
            "toonzRaster": toonz_result["content_digest"],
            "rgba8": color_result["content_digest"],
        },
    )
    toonz_drawing = {"format": "toonzRaster", **RASTER_SIZE, "style": True}
    case.assertEqual(_fresh_output(case, toonz_args, toonz_drawing), toonz_result["output_digest"])
    color_drawing = {"format": "rgba8", **RASTER_SIZE}
    case.assertEqual(_fresh_output(case, color_args, color_drawing), color_result["output_digest"])


def _erase(
    case: NativeAcceptance, document: str, level: str, eraser: dict[str, Any]
) -> dict[str, Any]:
    tool = "brush.erase" if eraser["engine"] == "vector" else "brush.erase.raster"
    return case.mutate(
        tool,
        document,
        level_id=level,
        drawing_id=DRAWING,
        sharing="all_exposures",
        eraser=eraser,
    )


def _rectangle(x0: float, y0: float, x1: float, y1: float) -> list[dict[str, float]]:
    return [{"x": x0, "y": y0}, {"x": x1, "y": y0}, {"x": x1, "y": y1}, {"x": x0, "y": y1}]


def _vertical(x: float) -> list[dict[str, Any]]:
    return [{"x": x, "y": 2 + 3 * index, "t_ms": 5 * index} for index in range(11)]


@acceptance_case
def brush_erase_engines_and_modes(case: NativeAcceptance) -> None:
    """Each eraser engine in normal and area mode; nothing erased keeps the revision.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Erasers")
    toonz = raster_level(case, document, "toonzRaster")
    style = _style(case, document, toonz)
    _raster_stroke(case, document, toonz, toonz_brush(style))
    hard = {
        "engine": "toonz_raster",
        "mode": "normal",
        "size": 5,
        "hardness": 100,
        "pencil": False,
        "target": "lines_and_areas",
        "selective_style_id": None,
        "samples": _vertical(16),
    }
    erased = _erase(case, document, toonz, hard)
    case.assertEqual((erased["engine"], erased["mode"]), ("toonz_raster", "normal"))
    case.assertGreater(erased["raster"]["changed_pixels"], 0)
    area = {
        "engine": "toonz_raster",
        "mode": "area",
        "polygon": _rectangle(0, 0, 2, 2),
        "invert": True,
        "pencil": True,
        "target": "lines_and_areas",
        "selective_style_id": None,
    }
    case.assertGreater(_erase(case, document, toonz, area)["raster"]["changed_pixels"], 0)
    revision = case.revisions[document]
    again = _erase(case, document, toonz, area)
    case.assertEqual((again["revision"], again["raster"]["changed_pixels"]), (revision, 0))
    color = raster_level(case, document, "rgba8")
    _raster_stroke(case, document, color, fullcolor_brush())
    soft = {
        "engine": "fullcolor",
        "mode": "normal",
        "size": 6,
        "hardness": 50,
        "opacity": 100,
        "samples": _vertical(10),
    }
    case.assertGreater(_erase(case, document, color, soft)["raster"]["changed_pixels"], 0)
    region = {
        "engine": "fullcolor",
        "mode": "area",
        "polygon": _rectangle(20, 0, 32, 32),
        "invert": False,
    }
    case.assertGreater(_erase(case, document, color, region)["raster"]["changed_pixels"], 0)
    vector = vector_level(case, document, "Lines")
    case.mutate("brush.stroke", document, **stroke_args(vector, samples=curve(scale=0.1)))
    cut = {
        "engine": "vector",
        "mode": "normal",
        "size": 10,
        "selective_style_id": None,
        "samples": [{"x": 0, "y": -2 + index, "t_ms": 3 * index} for index in range(8)],
        "fitting": {"pixel_size": 0.25},
    }
    pieces = _erase(case, document, vector, cut)["vector"]
    case.assertEqual(pieces["strokes_removed"], 1)
    case.assertGreaterEqual(pieces["strokes_split"], 1)
    whole = {
        "engine": "vector",
        "mode": "area",
        "polygon": _rectangle(-10, -5, 10, 10),
        "invert": False,
        "selective_style_id": None,
    }
    case.assertEqual(_erase(case, document, vector, whole)["vector"]["stroke_count_after"], 0)
    flat = {**whole, "polygon": [{"x": 1, "y": 1}, {"x": 1, "y": 1}, {"x": 2, "y": 2}]}
    params = case.write_params(
        document,
        {"level_id": vector, "drawing_id": DRAWING, "sharing": "all_exposures", "eraser": flat},
    )
    case.handler_failure("brush.erase", params, "unsupported_geometry")
    wrong = {**params, "eraser": {**hard, "selective_style_id": None}}
    case.handler_failure("brush.erase.raster", wrong, "unsupported_type")


def _point(name: str, x: float, y: float) -> dict[str, Any]:
    return {"name": name, "x": x, "y": y}


def _inline(replicators: list[dict[str, Any]], assistants: list[dict[str, Any]]) -> dict[str, Any]:
    return {
        "mode": "inline",
        "objects": [*replicators, *assistants],
        "magnetism": 1,
        "guide_screen_scale": 1,
    }


def _mirror(x: float) -> dict[str, Any]:
    return {"type": "mirror", "points": [_point("a", x, 0), _point("b", x, -50)], "fields": []}


@acceptance_case
def brush_stroke_inline_assistance(case: NativeAcceptance) -> None:
    """Frozen inline replicators and assistants; jitter and long chains are refused.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Assisted")
    level = vector_level(case, document)
    mirrored = stroke_args(level, samples=curve(scale=0.1), assistance=_inline([_mirror(0)], []))
    planned = preview(case, document, mirrored)
    result = case.mutate("brush.stroke", document, **mirrored)
    case.assertEqual(len(result["vector"]["strokes_added"]), 2)
    case.assertEqual(result["output_digest"], planned["output_digest"])
    assistance = result["assistance"]
    case.assertEqual((assistance["mode"], assistance["multiplier"]), ("inline", 2))
    case.assertRegex(assistance["fingerprint"], DIGEST)
    line = {
        "type": "line",
        "points": [_point("a", -6, -1), _point("b", 6, 1)],
        "fields": [{"name": "restrictA", "value": True}],
    }
    guided = stroke_args(level, samples=curve(scale=0.1), assistance=_inline([], [line]))
    case.assertEqual(case.mutate("brush.stroke", document, **guided)["assistance"]["multiplier"], 1)
    toonz = raster_level(case, document, "toonzRaster")
    style = _style(case, document, toonz)
    raster_mirror = _inline([_mirror(16)], [])
    painted = case.mutate(
        "brush.stroke.raster",
        document,
        **stroke_args(
            toonz,
            brush=toonz_brush(style),
            samples=raster_line()[:5],
            pressure_input="none",
            assistance=raster_mirror,
        ),
    )
    rect = painted["raster"]["changed_rect"]
    case.assertGreater(rect["x"] + rect["width"], 20, "the mirror copy is missing")
    jitter = {"type": "jitter", "points": [_point("center", 0, 0)], "fields": []}
    refusals = [
        (_inline([jitter], []), "unsupported_kind"),
        (_inline([_mirror(index) for index in range(6)], []), "resource_limit"),
        (_inline([], [{**line, "points": [_point("zz", 0, 0)]}]), "invalid_params"),
    ]
    for assistance, code in refusals:
        args = stroke_args(level, assistance=assistance)
        case.handler_failure("brush.stroke", case.write_params(document, args), code)


def _filled_square(case: NativeAcceptance, document: str, level: str) -> int:
    """A closed square from -5 to 5 filled with a new style; returns that style."""
    corners = [(-5, -5), (0, -5), (5, -5), (5, 0), (5, 5), (0, 5), (-5, 5), (-5, 0), (-5, -5)]
    points = [{"x": x, "y": y, "thickness": 0.5} for x, y in corners]
    edit = {"action": "add", "style_id": 1, "closed": True, "points": points}
    target = {"level_id": level, "drawing_id": DRAWING}
    case.mutate(
        "vector.edit",
        document,
        **target,
        coordinate_space="drawing_native",
        sharing="all_exposures",
        edits=[edit],
    )
    style = case.mutate(
        "palette.create_style",
        document,
        level_id=level,
        name="Fill",
        color={"r": 200, "g": 30, "b": 30, "a": 255},
    )["style_id"]
    case.mutate(
        "vector.fill",
        document,
        **target,
        coordinate_space="drawing_native",
        sharing="all_exposures",
        x=0,
        y=0,
        style_id=style,
    )
    return style


def _across() -> list[dict[str, Any]]:
    return [{"x": -2 + 1.2 * index, "y": 0.5, "t_ms": 5 * index} for index in range(11)]


@acceptance_case
def brush_stroke_paint_inside_and_selection(case: NativeAcceptance) -> None:
    """Paint Inside clips to the region under the start; Paint Selection to a selection.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Constrained")
    level = vector_level(case, document)
    style = _filled_square(case, document, level)
    brush = vector_brush(style_id=style, paint_mode="paint_inside")
    inside = case.mutate(
        "brush.stroke",
        document,
        **stroke_args(level, brush=brush, samples=_across(), pressure_input="none"),
    )
    added = inside["vector"]["strokes_added"]
    case.assertEqual([stroke["kind"] for stroke in added], ["fill_shape"])
    case.assertLessEqual(added[0]["bbox"]["x1"], 5.0001, "the paint left the region")
    outside = [{"x": 20 + index, "y": 20, "t_ms": index} for index in range(5)]
    args = stroke_args(level, brush=brush, samples=outside, pressure_input="none")
    case.handler_failure("brush.stroke", case.write_params(document, args), "unsupported_geometry")
    query = {"mode": "nearest_centerline", "x": 5, "y": 0, "max_distance": 1}
    selected = case.success(
        "vector.select",
        {
            "document_id": document,
            "expected_revision": case.revisions[document],
            "level_id": level,
            "drawing_id": DRAWING,
            "coordinate_space": "drawing_native",
            "query": query,
        },
    )
    selection = vector_brush(
        style_id=style, paint_mode="paint_selection", selection_id=selected["selection_id"]
    )
    painted = case.mutate(
        "brush.stroke",
        document,
        **stroke_args(level, brush=selection, samples=_across(), pressure_input="none"),
    )
    case.assertEqual(len(painted["vector"]["strokes_added"]), 1)
    stale = stroke_args(level, brush=selection, samples=_across(), pressure_input="none")
    case.handler_failure("brush.stroke", case.write_params(document, stale), "stale_selection")
    missing = stroke_args(
        level,
        brush=vector_brush(style_id=style, paint_mode="paint_selection"),
        samples=_across(),
        pressure_input="none",
    )
    case.handler_failure("brush.stroke", case.write_params(document, missing), "invalid_params")


def range_args(level: str, first: int, last: int, **overrides: Any) -> dict[str, Any]:
    """brush.stroke.range arguments: the arc on the first drawing, raised on the last."""
    raised = [{**sample, "y": sample["y"] + 1.5} for sample in curve(scale=0.1)]
    spec: dict[str, Any] = {
        "brush": vector_brush(),
        "first": {"drawing_id": {"number": first, "suffix": ""}, "samples": curve(scale=0.1)},
        "last": {"drawing_id": {"number": last, "suffix": ""}, "samples": raised},
        "curve": "linear",
        "include_first": True,
        "include_last": True,
        "pressure_input": "samples",
    }
    spec.update(overrides)
    return {"level_id": level, "sharing": "all_exposures", "range": spec}


@acceptance_case
def brush_stroke_range_draws_every_drawing_between(case: NativeAcceptance) -> None:
    """A Frame Range stroke: one revision, interpolated drawings, reopen keeps them.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Range")
    level = vector_level(case, document)
    for number in (2, 3, 4):
        drawing = {"number": number, "suffix": ""}
        case.mutate("drawing.create", document, level_id=level, drawing_id=drawing, format="vector")
    before = case.revisions[document]
    result = case.mutate("brush.stroke.range", document, **range_args(level, 1, 4))
    case.assertEqual(int(result["revision"]), int(before) + 1)
    drawings = result["drawings"]
    case.assertEqual([item["drawing_id"]["number"] for item in drawings], [1, 2, 3, 4])
    case.assertEqual([round(item["t"], 6) for item in drawings], [0, 0.333333, 0.666667, 1])
    case.assertEqual({item["strokes_added"] for item in drawings}, {1})
    digests = [item["content_digest"] for item in drawings]
    case.assertEqual(len(set(digests)), 4, "the drawings are not interpolated")
    for item in drawings:
        target = case.success(
            "drawing.inspect",
            {"document_id": document, "level_id": level, "drawing_id": item["drawing_id"]},
        )
        case.assertEqual(target["content_digest"], item["content_digest"])
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "range"))
    opened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    reopened = case.success("scene.summary", {"document_id": opened})["levels"][0]["level_id"]
    for item in drawings:
        target = case.success(
            "drawing.inspect",
            {"document_id": opened, "level_id": reopened, "drawing_id": item["drawing_id"]},
        )
        case.assertEqual(target["content_digest"], item["content_digest"])
    refusals = [
        (range_args(level, 2, 2), "invalid_params"),
        (range_args(level, 1, 9), "not_found"),
        (
            range_args(level, 1, 4, brush=vector_brush(paint_mode="paint_inside")),
            "unsupported_geometry",
        ),
    ]
    for args, code in refusals:
        case.handler_failure("brush.stroke.range", case.write_params(document, args), code)


def _remove_unused_style(case: NativeAcceptance, document: str, level: str) -> tuple[int, int]:
    """Remove a style nothing uses by a remap onto a kept one; returns (removed, kept)."""
    removed = _style(case, document, level)
    kept = case.mutate(
        "palette.create_style",
        document,
        level_id=level,
        name="Kept paint",
        color={"r": 200, "g": 60, "b": 30, "a": 255},
    )["style_id"]
    request = {
        "level_id": level,
        "style_ids": [removed],
        "to_style_id": kept,
        "remove_sources": True,
        "usage_job_id": _usage_job(case, document, level),
    }
    plan = case.mutate("palette.style.remap", document, **request, dry_run=True)
    case.mutate(
        "palette.style.remap",
        document,
        **request,
        dry_run=False,
        plan_digest=plan["plan_digest"],
        accept_losses=plan["losses"],
    )
    return removed, kept


def _refuses_removed_style(
    case: NativeAcceptance, document: str, args: dict[str, Any], removed: int
) -> None:
    params = case.write_params(document, args)
    error = case.handler_failure(stroke_tool(args), params, "unsupported_style")
    case.assertEqual(error["details"]["reason"], "not_paged", error)
    case.assertEqual(error["details"]["style_id"], removed, error)


@acceptance_case
def removed_style_is_not_attachable_to_a_vector_brush(case: NativeAcceptance) -> None:
    """A style a remap removed keeps its palette slot but sits on no page, and a level that uses
    it is refused at save (M46). The vector brush refuses it with `unsupported_style`, reason
    `not_paged`, the drawing stays as it was, and a paged style still draws (W8-16)."""
    document = case.create("Brush removed style")
    level = vector_level(case, document)
    removed, kept = _remove_unused_style(case, document, level)
    before = inspect(case, document, level)["content_digest"]
    brush = vector_brush(style_id=removed)
    _refuses_removed_style(case, document, stroke_args(level, brush=brush), removed)
    case.assertEqual(inspect(case, document, level)["content_digest"], before)
    painted = stroke_args(level, brush=vector_brush(style_id=kept))
    drawn = case.mutate("brush.stroke", document, **painted)
    case.assertNotEqual(drawn["content_digest"], before)


@acceptance_case
def removed_style_is_not_attachable_to_a_toonz_raster_brush(case: NativeAcceptance) -> None:
    """The Toonz raster brush refuses a removed (unpaged) style the same way (W8-16)."""
    document = case.create("Brush removed raster style")
    level = raster_level(case, document, "toonzRaster")
    removed, kept = _remove_unused_style(case, document, level)
    before = inspect(case, document, level)["content_digest"]
    args = stroke_args(
        level, brush=toonz_brush(removed), samples=raster_line(), pressure_input="none"
    )
    _refuses_removed_style(case, document, args, removed)
    case.assertEqual(inspect(case, document, level)["content_digest"], before)
    _raster_stroke(case, document, level, toonz_brush(kept))


@acceptance_case
def drawing_results_await_visual_review(case: NativeAcceptance) -> None:
    """A drawing write that changes the drawing returns the server's visual_review marker, in the
    brush and the vector family alike: status awaiting_visual_review, family drawing, and the
    preview tool to look with. The tool's output schema declares the marker. A dry run, which
    changes nothing, and a read of the drawing carry none (W7CL-47)."""
    document = case.create("Drawing review")
    level = vector_level(case, document)
    marker = {
        "status": "awaiting_visual_review",
        "family": "drawing",
        "preview_tool": "render.preview",
    }
    planned = preview(case, document, stroke_args(level))
    case.assertNotIn("visual_review", planned)
    stroked = case.mutate("brush.stroke", document, **stroke_args(level))
    case.assertEqual(stroked["visual_review"], marker)
    target = {"level_id": level, "drawing_id": DRAWING, **SPACE}
    edited = case.mutate("vector.edit", document, **target, edits=[_square(0)])
    case.assertEqual(edited["visual_review"], marker)
    case.assertNotIn("visual_review", inspect(case, document, level))
    tools = {tool["name"]: tool for tool in case.capabilities()["tools"]}
    for name in ("brush.stroke", "brush.erase", "vector.edit", "vector.fill", "raster.fill"):
        shape = tools[name]["outputSchema"]["oneOf"][0]["properties"]
        case.assertEqual(
            shape["visual_review"]["properties"]["family"]["enum"], ["drawing", "recipe"]
        )
        case.assertFalse(shape["visual_review"]["additionalProperties"], name)
