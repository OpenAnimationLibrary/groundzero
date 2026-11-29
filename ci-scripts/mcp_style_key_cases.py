"""Style keys (drawing-tools slice G1): sampling and the key lifecycle of palette styles.

Keys carry named timing and color space (D-DT-3, D-DT-8); the last key leaves only a value the
caller chose (D-DT-7); a sample at any frame equals the rendered pixel, in the worker and in the
batch renderer; keys, timing and samples survive save and reopen (P-DT-8); a user scene is
sampled read-only through its scene host.
"""

from __future__ import annotations

import base64
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_native_oracle import OracleError, compare_files, find_tcomposer, render_with_tcomposer
from mcp_png import decode_png
from mcp_scene_access_cases import _op, _project, discard, open_scene, project_id, wait
from mcp_studio_palette_cases import call

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DRAWING = {"number": 1, "suffix": ""}
RED = {"r": 200, "g": 40, "b": 20, "a": 255}
BLUE = {"r": 20, "g": 60, "b": 220, "a": 255}
GREEN = {"r": 30, "g": 210, "b": 90, "a": 255}
# The camera is 0.2667 inch over 32 pixels: 2.25 pixels per drawing unit, origin at (16, 16).
LEFT, RIGHT = (-3.5, 0.0), (3.5, 0.0)
LEFT_PIXEL, RIGHT_PIXEL = (8, 15), (24, 15)


def _solid(color: dict[str, int]) -> dict[str, Any]:
    return {"kind": "solid", "color": color}


def _key(frame: int, color: dict, timing: str, space: str = "palette_rgb") -> dict[str, Any]:
    return {"frame": frame, "value": _solid(color), "timing": timing, "color_space": space}


def _square(center: tuple[float, float], half: float) -> list[dict[str, float]]:
    x, y = center
    corners = [(-1, -1), (0, -1), (1, -1), (1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1)]
    return [{"x": x + dx * half, "y": y + dy * half, "thickness": 0.25} for dx, dy in corners]


def _level(case: NativeAcceptance, document: str, length: int = 11) -> dict[str, Any]:
    """A vector level with one drawing of two closed squares, exposed from frame 0."""
    level = case.mutate("level.create", document, name="Swatches", format="vector")["level_id"]
    target = {"level_id": level, "drawing_id": DRAWING}
    case.mutate("drawing.create", document, **target, format="vector")
    edits = [
        {"action": "add", "style_id": 1, "closed": True, "points": _square(center, 3)}
        for center in (LEFT, RIGHT)
    ]
    case.mutate(
        "vector.edit",
        document,
        **target,
        coordinate_space="drawing_native",
        sharing="all_exposures",
        edits=edits,
    )
    column = case.mutate("column.create", document, name="Swatches")["column_id"]
    case.mutate("column.expose", document, **target, column_id=column, start_frame=0, length=length)
    return target


def _style(case: NativeAcceptance, document: str, level: str, name: str, color: dict) -> int:
    created = case.mutate("palette.create_style", document, level_id=level, name=name, color=color)
    return created["style_id"]


def _fill(case: NativeAcceptance, document: str, target: dict, point: tuple, style: int) -> None:
    case.mutate(
        "vector.fill",
        document,
        **target,
        coordinate_space="drawing_native",
        sharing="all_exposures",
        x=point[0],
        y=point[1],
        style_id=style,
    )


def _set(case: NativeAcceptance, document: str, level: str, style: int, keys: list) -> dict:
    return case.mutate("palette.keys.set", document, level_id=level, style_id=style, keys=keys)


def _sample(
    case: NativeAcceptance, document: str, level: str, styles: list[int], frames: list[int]
) -> list[dict[str, Any]]:
    params = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        "level_id": level,
        "style_ids": styles,
        "frames": frames,
    }
    return case.success("palette.style.sample", params)["samples"]


def _styles(case: NativeAcceptance, document: str, level: str) -> list[dict[str, Any]]:
    params = {"document_id": document, "level_id": level, "limit": 128}
    return case.success("palette.inspect", params)["styles"]


def _render(case: NativeAcceptance, document: str, frame: int, folder: Path) -> Path:
    """Render one frame at the camera's 32 by 32 pixels through the worker."""
    request = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        "start_frame": frame,
        "end_frame": frame,
        "step": 1,
        "width": 32,
        "height": 32,
        "operation_id": _op(case),
    }
    job = call(case, case.worker, "render.submit", request)["job_id"]
    case.assertEqual(wait(case, case.worker, job)["status"], "completed")
    artifact = call(case, case.worker, "job.result", {"job_id": job})["artifacts"][0]
    image = call(case, case.worker, "artifact.read", {"artifact_id": artifact["artifact_id"]})
    folder.mkdir(parents=True)
    path = folder / f"frame.{frame + 1:04d}.png"
    path.write_bytes(base64.b64decode(image["image"]["data"], validate=True))
    return path


def _pixel(path: Path, column: int, row: int) -> dict[str, int]:
    width, _height, pixels = decode_png(path.read_bytes())
    return dict(zip("rgba", pixels[row * width + column], strict=True))


def _swatches(case: NativeAcceptance, document: str) -> tuple[dict, int, int]:
    """Two filled squares whose styles animate in palette RGB and in linear light."""
    target = _level(case, document)
    level = target["level_id"]
    left = _style(case, document, level, "Warm", RED)
    right = _style(case, document, level, "Cool", RED)
    _fill(case, document, target, LEFT, left)
    _fill(case, document, target, RIGHT, right)
    _set(case, document, level, left, [_key(0, RED, "linear"), _key(10, BLUE, "linear")])
    _set(
        case,
        document,
        level,
        right,
        [_key(0, RED, "slow_both", "linear_light"), _key(10, GREEN, "linear", "linear_light")],
    )
    return target, left, right


@acceptance_case
def sample_matches_render(case: NativeAcceptance) -> None:
    """A sample at a frame between keys is the pixel both renderers draw there.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Sampled")
    target, left, right = _swatches(case, document)
    level = target["level_id"]
    samples = _sample(case, document, level, [left, right], [5])
    worker = _render(case, document, 5, case.directory / "worker")
    for sample, pixel in zip(samples, (LEFT_PIXEL, RIGHT_PIXEL), strict=True):
        case.assertFalse(sample["keyed"])
        case.assertEqual(sample["segment"]["from_frame"], 0)
        case.assertEqual(_pixel(worker, *pixel), sample["value"]["color"], sample)
    # Palette RGB, linear: halfway between the keys channel by channel.
    case.assertEqual(samples[0]["value"]["color"], {"r": 110, "g": 50, "b": 120, "a": 255})
    case.assertNotEqual(samples[1]["value"]["color"], samples[0]["value"]["color"])
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "sampled"))
    scene = _project(Path(saved["package_directory"]), case.inputs / "keys", "Keys", "drawings")
    tcomposer = find_tcomposer(case.native_executable.parent)
    if tcomposer is None:
        case.skipTest("no tcomposer next to the application: build its target to compare")
        return
    output = case.directory / "batch"
    output.mkdir()
    try:
        batch = render_with_tcomposer(
            tcomposer, scene, output, range(5, 6), stuff=case.directory / "stuff"
        )
    except OracleError as error:
        case.fail(str(error))
    difference = compare_files(batch[0], worker)
    case.assertTrue(difference.equal, difference.problems)


@acceptance_case
def key_lifecycle_preserves_interpolation(case: NativeAcceptance) -> None:
    """Set, change, retime, copy and delete keys; named timing survives save and reopen.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Keys")
    level = _level(case, document)["level_id"]
    paint = _style(case, document, level, "Paint", RED)
    shadow = _style(case, document, level, "Shadow", GREEN)
    keys = [
        _key(0, RED, "slow_start"),
        _key(8, BLUE, "hold", "linear_light"),
        _key(16, GREEN, "slow_end"),
    ]
    created = _set(case, document, level, paint, keys)
    case.assertEqual(created["created_frames"], [0, 8, 16])
    changed = _set(case, document, level, paint, [{"frame": 8, "timing": "slow_both"}])
    kept = changed["style"]["keys"][1]
    case.assertEqual(
        (kept["timing"], kept["color_space"], kept["value"]),
        ("slow_both", "linear_light", _solid(BLUE)),
    )
    revision = case.revisions[document]
    _set(case, document, level, paint, [{"frame": 8, "timing": "slow_both"}])
    case.assertEqual(case.revisions[document], revision, "an identical key is a no-op")
    moved = case.mutate(
        "palette.keys.retime",
        document,
        level_id=level,
        style_id=paint,
        moves=[{"frame": 0, "to_frame": 16}, {"frame": 16, "to_frame": 0}],
    )
    case.assertEqual(moved["style"]["keys"][0]["timing"], "slow_end")
    copied = case.mutate(
        "palette.keys.copy",
        document,
        source={"level_id": level, "style_id": paint, "frames": [8, 16]},
        target={"level_id": level, "style_id": shadow},
        frame_offset=4,
        mode="merge_reject_conflicts",
    )
    case.assertEqual((copied["copied_frames"], copied["style"]["name"]), ([12, 20], "Shadow"))
    styles = _styles(case, document, level)
    rows = {row["style_id"]: row for row in styles}
    case.assertEqual(rows[paint]["animation"][1]["timing"], "slow_both")
    case.assertTrue(rows[paint]["animated"])
    case.assertIsNone(rows[paint]["static_value"])
    frames = list(range(0, 25, 2))
    samples = _sample(case, document, level, [paint, shadow], frames)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "keys"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    again = case.success("scene.summary", {"document_id": reopened})["levels"][0]["level_id"]
    case.assertEqual(_styles(case, reopened, again), styles)
    case.assertEqual(_sample(case, reopened, again, [paint, shadow], frames), samples)


@acceptance_case
def last_key_needs_explicit_value(case: NativeAcceptance) -> None:
    """Deleting every key requires the value the style keeps; the palette frame never decides.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Last key")
    level = _level(case, document)["level_id"]
    paint = _style(case, document, level, "Paint", RED)
    _set(case, document, level, paint, [_key(0, RED, "linear"), _key(6, BLUE, "linear")])
    base = {"document_id": document, "level_id": level, "style_id": paint}
    every = {**base, "frames": [0, 6]}
    for params, code in (
        (every, "invalid_params"),
        ({**base, "frames": [0, 3]}, "missing_key"),
        (
            {**every, "when_last_key_removed": {"kind": "keep_value_of_frame", "frame": 3}},
            "invalid_params",
        ),
        (
            {
                **base,
                "frames": [0],
                "when_last_key_removed": {"kind": "keep_value_of_frame", "frame": 0},
            },
            "invalid_params",
        ),
    ):
        written = case.write_params(document, params)
        case.assertEqual(case.handler_failure("palette.keys.delete", written, code)["code"], code)
    removed = case.mutate(
        "palette.keys.delete",
        document,
        level_id=level,
        style_id=paint,
        frames=[0, 6],
        when_last_key_removed={"kind": "keep_value_of_frame", "frame": 6},
    )
    case.assertEqual(removed["static_value_source"], "deleted_key")
    case.assertEqual(removed["style"]["static_value"], _solid(BLUE))
    case.assertFalse(removed["style"]["animated"])
    for sample in _sample(case, document, level, [paint], [0, 3, 6, 40]):
        case.assertEqual(sample["value"], _solid(BLUE))
        case.assertIsNone(sample["segment"])
    _set(case, document, level, paint, [_key(2, GREEN, "hold")])
    given = case.mutate(
        "palette.keys.delete",
        document,
        level_id=level,
        style_id=paint,
        frames=[2],
        when_last_key_removed={"kind": "explicit", "value": _solid(RED)},
    )
    case.assertEqual(
        (given["static_value_source"], given["style"]["static_value"]), ("explicit", _solid(RED))
    )


@acceptance_case
def key_writes_refuse_and_replay(case: NativeAcceptance) -> None:
    """Refusals change nothing; an exact retry replays; a reused operation id conflicts.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Refusals")
    level = _level(case, document)["level_id"]
    paint = _style(case, document, level, "Paint", RED)
    _set(case, document, level, paint, [_key(0, RED, "linear"), _key(4, BLUE, "linear")])
    base = {"document_id": document, "level_id": level, "style_id": paint}
    refusals = [
        ("palette.keys.set", {**base, "keys": [{"frame": 2, "timing": "hold"}]}, "invalid_params"),
        ("palette.keys.set", {**base, "keys": [_key(70000, RED, "linear")]}, "invalid_params"),
        (
            "palette.keys.set",
            {**base, "style_id": 4000, "keys": [_key(1, RED, "linear")]},
            "not_found",
        ),
        ("palette.keys.retime", {**base, "moves": [{"frame": 0, "to_frame": 4}]}, "already_exists"),
        ("palette.keys.retime", {**base, "moves": [{"frame": 1, "to_frame": 2}]}, "missing_key"),
        (
            "palette.keys.copy",
            {
                "document_id": document,
                "source": {"level_id": level, "style_id": paint, "frames": []},
                "target": {"level_id": level, "style_id": paint},
                "frame_offset": 0,
                "mode": "replace_all",
            },
            "invalid_params",
        ),
    ]
    for method, params, code in refusals:
        case.handler_failure(method, case.write_params(document, params), code)
    stale = {**case.write_params(document, {**base, "frames": [4]}), "expected_revision": "0"}
    case.assertEqual(case.failure("palette.keys.delete", stale)["code"], "revision_conflict")
    write = case.write_params(document, {**base, "keys": [_key(9, GREEN, "slow_end")]})
    first = case.success("palette.keys.set", write)
    case.assertEqual(case.success("palette.keys.set", write), first)
    conflicting = {
        **write,
        "keys": [_key(9, RED, "slow_end")],
        "expected_revision": first["revision"],
    }
    case.assertEqual(case.failure("palette.keys.set", conflicting)["code"], "operation_conflict")


@acceptance_case
def user_scene_is_sampled_read_only(case: NativeAcceptance) -> None:
    """A user scene's styles are sampled through its scene host and refuse key writes.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Shot")
    target, left, right = _swatches(case, document)
    expected = _sample(case, document, target["level_id"], [left, right], [0, 5, 10])
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "shot"))
    scene = _project(Path(saved["package_directory"]), case.inputs / "user", "User", "drawings")
    opened = open_scene(case, case.worker, scene, project_id(case, case.worker, "User"))
    read_only = opened["document_id"]
    levels = call(case, case.worker, "scene.summary", {"document_id": read_only})["levels"]
    params = {
        "document_id": read_only,
        "expected_revision": "0",
        "level_id": levels[0]["level_id"],
        "style_ids": [left, right],
        "frames": [0, 5, 10],
    }
    case.assertEqual(call(case, case.worker, "palette.style.sample", params)["samples"], expected)
    write = {
        "document_id": read_only,
        "expected_revision": "0",
        "operation_id": _op(case),
        "level_id": levels[0]["level_id"],
        "style_id": left,
        "keys": [_key(3, GREEN, "linear")],
    }
    case.assertEqual(case.failure("palette.keys.set", write)["code"], "read_only_document")
    discard(case, case.worker, read_only)
