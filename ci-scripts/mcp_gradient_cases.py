"""Gradient styles and region isolation (drawing-tools slice G2).

`palette.gradient.set` edits a linear or radial gradient for every user of the style, by native
parameters or by handle positions in the box of a region named by a `vector.regions` handle;
values are stored as the palette file stores them and nothing is clamped (D-DT-9). A usage job
echoes the level-wide users (D-DT-10), and `vector.region.isolate_style` gives one region its own
copy. Gradients render in the worker as the batch renderer renders them (P-DT-5).
"""

from __future__ import annotations

import math
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_native_oracle import OracleError, compare_files, find_tcomposer, render_with_tcomposer
from mcp_scene_access_cases import _project, wait
from mcp_studio_palette_cases import call
from mcp_style_key_cases import (
    LEFT,
    RIGHT,
    _fill,
    _level,
    _pixel,
    _render,
    _sample,
    _set,
)

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

WHITE = {"r": 255, "g": 255, "b": 255, "a": 255}
RED = {"r": 220, "g": 30, "b": 20, "a": 255}
BLUE = {"r": 20, "g": 40, "b": 230, "a": 255}
DRAWING = {"number": 1, "suffix": ""}
POLICY = {"param_policy": "native_roundtrip", "max_param_error": 0.001}
SCOPE = {"style_scope": "all_users_of_style", "target": {"kind": "static"}}


def _gradient(case: NativeAcceptance, document: str, level: str, kind: str, name: str) -> int:
    created = case.mutate(
        "palette.create_style", document, level_id=level, name=name, color=WHITE, kind=kind
    )
    return created["style_id"]


def _shared_gradient(case: NativeAcceptance, document: str) -> tuple[dict, int]:
    """Two squares filled with one linear gradient."""
    target = _level(case, document, length=1)
    style = _gradient(case, document, target["level_id"], "linear_gradient", "Sky")
    _fill(case, document, target, LEFT, style)
    _fill(case, document, target, RIGHT, style)
    return target, style


def _regions(case: NativeAcceptance, document: str, target: dict) -> list[dict[str, Any]]:
    params = {
        "document_id": document,
        **target,
        "expected_revision": case.revisions[document],
        "query": "all",
    }
    return case.success("vector.regions", params)["regions"]


def _region_at(rows: list[dict[str, Any]], point: tuple[float, float]) -> dict[str, Any]:
    x, y = point
    return next(
        row
        for row in rows
        if row["bbox"]["x0"] < x < row["bbox"]["x1"] and row["bbox"]["y0"] < y < row["bbox"]["y1"]
    )


def _set_gradient(
    case: NativeAcceptance, document: str, level: str, style: int, **extra: Any
) -> dict[str, Any]:
    return case.mutate(
        "palette.gradient.set", document, level_id=level, style_id=style, **POLICY, **SCOPE, **extra
    )


def _handles(target: dict, region: str, **handles: tuple[float, float]) -> dict[str, Any]:
    points = {name: {"x": x, "y": y} for name, (x, y) in handles.items()}
    return {
        "space": "region_handles_linear",
        "drawing_id": target["drawing_id"],
        "region_id": region,
        **points,
    }


def _batch_matches(
    case: NativeAcceptance, document: str, worker: Path, name: str, frame: int = 0
) -> None:
    """Save, render one frame with the batch renderer and require the worker's pixels."""
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / name))
    scene = _project(Path(saved["package_directory"]), case.inputs / name, name, "drawings")
    tcomposer = find_tcomposer(case.native_executable.parent)
    if tcomposer is None:
        case.skipTest("no tcomposer next to the application: build its target to compare")
        return
    output = case.directory / f"{name}-batch"
    output.mkdir()
    try:
        batch = render_with_tcomposer(
            tcomposer, scene, output, range(frame, frame + 1), stuff=case.directory / "stuff"
        )
    except OracleError as error:
        case.fail(str(error))
    difference = compare_files(batch[0], worker)
    case.assertTrue(difference.equal, difference.problems)


@acceptance_case
def handles_map_to_native_params(case: NativeAcceptance) -> None:
    """Handles in a region box become the native parameters the renderers draw.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Handles")
    target, style = _shared_gradient(case, document)
    level = target["level_id"]
    left = _region_at(_regions(case, document, target), LEFT)
    box = left["bbox"]
    center = ((box["x0"] + box["x1"]) / 2 + 0.5, (box["y0"] + box["y1"]) / 2)
    head = (center[0], center[1] + 2.0)
    geometry = _handles(target, left["region_id"], center=center, head=head)
    done = _set_gradient(
        case, document, level, style, geometry=geometry, colors={"main_color": RED}
    )
    value = done["value"]
    expected_x = 0.5 / ((box["x1"] - box["x0"]) * 0.005)
    case.assertAlmostEqual(value["x_percent"], expected_x, delta=1e-3)
    case.assertAlmostEqual(value["y_percent"], 0, delta=1e-3)
    case.assertAlmostEqual(value["angle_deg"], 90, delta=1e-3)
    case.assertAlmostEqual(value["size"], 2.0, delta=1e-3)
    case.assertLessEqual(done["max_param_error"], 0.001)
    case.assertEqual(done["same_drawing_regions"], 2)
    reported = done["region"]["handles"]["head"]
    case.assertTrue(math.isclose(reported["y"], head[1], abs_tol=1e-2), reported)
    worker = _render(case, document, 0, case.directory / "worker")
    _batch_matches(case, document, worker, "handles")


@acceptance_case
def shared_edit_and_isolate(case: NativeAcceptance) -> None:
    """A shared edit names its users; an isolated region changes alone and survives reopen.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Isolate")
    target, style = _shared_gradient(case, document)
    level = target["level_id"]
    submitted = case.mutate(
        "drawing.analysis.submit", document, level_id=level, check="style_usage"
    )
    case.assertEqual(wait(case, case.worker, submitted["job_id"])["status"], "completed")
    shared = _set_gradient(
        case,
        document,
        level,
        style,
        colors={"point_color": BLUE},
        usage_job_id=submitted["job_id"],
    )
    usage = shared["level_usage"]
    case.assertEqual((usage["source"], usage["regions"], usage["drawings"]), ("analysis_job", 2, 1))
    stale = case.write_params(
        document,
        {
            "level_id": level,
            "style_id": style,
            **POLICY,
            **SCOPE,
            "usage_job_id": submitted["job_id"],
            "colors": {"point_color": RED},
        },
    )
    case.assertEqual(
        case.handler_failure("palette.gradient.set", stale, "stale_target")["code"], "stale_target"
    )
    right = _region_at(_regions(case, document, target), RIGHT)
    isolate = {
        **target,
        "sharing": "all_exposures",
        "region_id": right["region_id"],
        "name": "Sky right",
        "page_index": 0,
        "animation": "copy",
    }
    preview = case.success(
        "vector.region.isolate_style",
        {**case.write_params(document, isolate), "dry_run": True},
    )
    case.assertFalse(preview["changed"])
    done = case.mutate("vector.region.isolate_style", document, **isolate)
    copy = done["new_style_id"]
    case.assertEqual(
        (done["same_drawing_regions_before"], done["same_drawing_regions_after"]), (2, 1)
    )
    before = _render(case, document, 0, case.directory / "before")
    _set_gradient(case, document, level, copy, colors={"main_color": RED})
    after = _render(case, document, 0, case.directory / "after")
    case.assertEqual(_pixel(after, 8, 15), _pixel(before, 8, 15), "the left square stays")
    case.assertNotEqual(_pixel(after, 24, 15), _pixel(before, 24, 15), "the right one changes")
    inspect = {"document_id": document, "level_id": level, "limit": 128}
    styles = case.success("palette.inspect", inspect)["styles"]
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "isolated"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    again = case.success("scene.summary", {"document_id": reopened})["levels"][0]["level_id"]
    reread = case.success(
        "palette.inspect", {**inspect, "document_id": reopened, "level_id": again}
    )
    case.assertEqual(reread["styles"], styles)


@acceptance_case
def gradient_keys_sample_and_reopen(case: NativeAcceptance) -> None:
    """A created gradient is animated, renders as the batch renderer does, and reopens exactly.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Gradient keys")
    target = _level(case, document)
    level = target["level_id"]
    style = _gradient(case, document, level, "radial_gradient", "Sun")
    _fill(case, document, target, LEFT, style)
    first = {
        "kind": "radial_gradient",
        "main_color": RED,
        "point_color": WHITE,
        "x_percent": -20.0,
        "y_percent": 0.0,
        "radius_percent": 30.0,
        "smooth_percent": 10.0,
    }
    last = {**first, "main_color": BLUE, "x_percent": 20.0, "radius_percent": 70.0}
    keys = [
        {"frame": 0, "value": first, "timing": "linear", "color_space": "palette_rgb"},
        {"frame": 10, "value": last, "timing": "linear", "color_space": "palette_rgb"},
    ]
    done = case.mutate(
        "palette.keys.set", document, level_id=level, style_id=style, keys=keys, **POLICY
    )
    case.assertEqual(done["max_param_error"], 0)
    middle = _sample(case, document, level, [style], [5])[0]["value"]
    case.assertAlmostEqual(middle["x_percent"], 0.0, delta=1e-9)
    case.assertAlmostEqual(middle["radius_percent"], 50.0, delta=1e-9)
    frames = [0, 3, 5, 10]
    samples = _sample(case, document, level, [style], frames)
    # Near the square's left edge, outside the outer circle at both frames: the main color.
    first_pixel = _pixel(_render(case, document, 0, case.directory / "first"), 3, 15)
    middle_render = _render(case, document, 5, case.directory / "middle")
    case.assertNotEqual(_pixel(middle_render, 3, 15), first_pixel, "the gradient animates")
    _batch_matches(case, document, middle_render, "animated", frame=5)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "keys"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    again = case.success("scene.summary", {"document_id": reopened})["levels"][0]["level_id"]
    case.assertEqual(_sample(case, reopened, again, [style], frames), samples)


@acceptance_case
def degenerate_bounds_and_unsupported_styles(case: NativeAcceptance) -> None:
    """Refusals name their cause and change nothing; nothing is clamped.

    A region always has a box with extent, so the degenerate-box refusal is proven by the native
    domain test (automation_gradient_test handlesMatchGradientHandles).

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Refusals")
    target, style = _shared_gradient(case, document)
    level = target["level_id"]
    left = _region_at(_regions(case, document, target), LEFT)
    base = {"document_id": document, "level_id": level, **POLICY, **SCOPE}
    solid = case.mutate("palette.create_style", document, level_id=level, name="Flat", color=RED)[
        "style_id"
    ]
    far = _handles(target, left["region_id"], center=(500.0, 0.0))
    refusals = [
        ({**base, "style_id": solid, "colors": {"main_color": BLUE}}, "unsupported_style"),
        ({**base, "style_id": style, "geometry": far}, "invalid_params"),
        ({**base, "style_id": style}, "invalid_params"),
        (
            {
                **base,
                "style_id": style,
                "target": {"kind": "key", "frame": 4},
                "colors": {"main_color": BLUE},
            },
            "missing_key",
        ),
        (
            {
                **base,
                "style_id": style,
                "geometry": {"space": "native_radial", "radius_percent": 5},
            },
            "invalid_params",
        ),
    ]
    for params, code in refusals:
        case.handler_failure("palette.gradient.set", case.write_params(document, params), code)
    _set(
        case,
        document,
        level,
        solid,
        [
            {
                "frame": 0,
                "value": {"kind": "solid", "color": RED},
                "timing": "linear",
                "color_space": "palette_rgb",
            }
        ],
    )
    raster = case.mutate("level.create", document, name="Paint", format="toonzRaster")["level_id"]
    on_raster = case.write_params(
        document, {**base, "level_id": raster, "style_id": 1, "colors": {"main_color": BLUE}}
    )
    case.handler_failure("palette.gradient.set", on_raster, "unsupported_type")
    unpainted = call(
        case,
        case.worker,
        "vector.regions",
        {
            "document_id": document,
            **target,
            "expected_revision": case.revisions[document],
            "query": "all",
        },
    )["regions"]
    case.assertTrue(unpainted)
