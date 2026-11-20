"""The brushes toolset: sampled strokes through the native brush engines (drawing-tools B1-B4).

A gesture is replayed through the editor's own engine on a copy of the drawing, published after
the native PLI round trip, and read back: the preview and the write agree on what the engine
made, an exact retry replays the receipt, save and reopen keep the drawing, and the same request
in a fresh worker gives the same engine output (determinism is claimed for one build and
platform, D-DT-12).
"""

from __future__ import annotations

import math
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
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
        "coordinate_space": "drawing_native",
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
        "geometry_policy": "native_pli_roundtrip",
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


def preview(case: NativeAcceptance, document: str, args: dict[str, Any]) -> dict[str, Any]:
    params = {**args, "document_id": document, "expected_revision": case.revisions[document]}
    return case.success("brush.stroke.preview", params)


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


def _fresh_output(case: NativeAcceptance, args: dict[str, Any]) -> str:
    """The output digest of the same stroke in a new worker on a new document."""
    fresh = Worker(
        case.native_executable,
        case.workspace,
        case.inputs,
        case.directory / "brush-fresh.stderr.log",
    )
    case.addCleanup(fresh.close)
    created = fresh.call(
        "scene.create",
        {
            "operation_id": "fresh-scene",
            "name": "Fresh",
            "width_px": 32,
            "height_px": 32,
            "width_in": 32 / 120,
            "height_in": 32 / 120,
            "frame_rate": 24,
        },
    )["result"]
    document, revision = created["document_id"], created["revision"]
    level = fresh.call(
        "level.create",
        {
            "document_id": document,
            "expected_revision": revision,
            "operation_id": "fresh-level",
            "name": "Brush",
            "format": "vector",
        },
    )["result"]
    drawing = fresh.call(
        "drawing.create",
        {
            "document_id": document,
            "expected_revision": level["revision"],
            "operation_id": "fresh-drawing",
            "level_id": level["level_id"],
            "drawing_id": DRAWING,
            "format": "vector",
        },
    )["result"]
    result = fresh.call(
        "brush.stroke",
        {
            **args,
            "level_id": level["level_id"],
            "document_id": document,
            "expected_revision": drawing["revision"],
            "operation_id": "fresh-stroke",
        },
    )
    case.assertNotIn("error", result, result)
    return result["result"]["output_digest"]


@acceptance_case
def brush_stroke_replays_publishes_and_reopens(case: NativeAcceptance) -> None:
    """A vector gesture: preview equals write, retry replays, reopen and a fresh worker agree.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Brush")
    level = vector_level(case, document)
    args = stroke_args(level)
    before = case.revisions[document]
    planned = preview(case, document, args)
    case.assertEqual(case.revisions[document], before)
    case.assertEqual(planned["engine"], "vector")
    case.assertEqual(len(planned["strokes"]), 1, planned)
    case.assertEqual(planned["strokes"][0]["kind"], "centerline")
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
    """Every refusal keeps the revision and the drawing; the preview refuses a stale revision.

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
    stale = {**stroke_args(level), "document_id": document, "expected_revision": "999999"}
    case.assertEqual(case.failure("brush.stroke.preview", stale)["code"], "stale_revision")
    case.schema_failure(
        "brush.stroke",
        case.write_params(document, stroke_args(level, brush=vector_brush(tip="round"))),
    )
    case.assertEqual(inspect(case, document, level)["stroke_count"], 0)
