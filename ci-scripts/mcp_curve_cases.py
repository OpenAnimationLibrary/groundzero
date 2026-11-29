"""Qualify whole-curve ownership and exact timing using the native worker."""

from __future__ import annotations

from copy import deepcopy
from typing import TYPE_CHECKING, Any

from mcp_animation_cases import (
    _animated_scene,
    _inspect,
    _peg,
    _pixels_match,
    _render,
    _reopen,
    _rich_keys,
    _sample,
    _simple,
    _target,
)
from mcp_case import acceptance_case

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance


def _mapping(numerator: int, denominator: int, shift: int = 0) -> dict[str, Any]:
    return {
        "origin_frame": 0,
        "shift_frames": shift,
        "scale": {"numerator": numerator, "denominator": denominator},
        "step_policy": "scale_exact",
    }


def _copy(source: dict[str, str], destination: dict[str, str]) -> dict[str, Any]:
    return {"source": source, "destination": destination, "destination_policy": "replace_all"}


@acceptance_case(shared_worker=True)
def whole_curve_copy_preserves_independence_and_receipts(case: NativeAcceptance) -> None:
    """Copy every supported unit, retain exact receipts, and replace with empty defaults."""
    document = case.create()
    source, destination = _peg(case, document), _peg(case, document)
    channels = {"x": "inch", "y": "inch", "z": "native_z", "rotation": "degree"}
    channels.update(scale="scalar", scale_x="scalar", scale_y="scalar")
    for channel, unit in channels.items():
        left = {**source, "channel": channel, "unit": unit}
        right = {**destination, "channel": channel, "unit": unit}
        case.mutate("animation.set_keys", document, **left, keys=_rich_keys())
        request = case.write_params(document, _copy(left, right))
        copied = case.success("animation.copy_curve", request)
        case.revisions[document] = copied["revision"]
        case.assertTrue(copied["independent"])
        case.assertEqual(copied["affected_domains"], ["destination_channel"])
        case.assertEqual(copied["keys"], _inspect(case, document, left)["keys"])
        case.assertEqual(case.success("animation.copy_curve", request), copied)
        revision = case.revisions[document]
        same = case.mutate("animation.copy_curve", document, **_copy(right, right))
        case.assertEqual(same["revision"], revision)
        same = case.mutate("animation.copy_curve", document, **_copy(left, right))
        case.assertEqual(same["revision"], revision)
        case.mutate("animation.delete_keys", document, **left, frames=[0, 12, 24, 36])
        case.assertEqual(_inspect(case, document, right)["keys"], copied["keys"])
        emptied = case.mutate("animation.copy_curve", document, **_copy(left, right))
        case.assertEqual(emptied["keys"], [])
        default = 1 if unit == "scalar" else 0
        case.assertEqual(emptied["default_value"], default)
        case.assertEqual(_sample(case, document, right, [0, 6.5]), [default, default])
    case.mutate("animation.set_keys", document, **source, keys=[_simple(0, 3)])
    cross = {**destination, "channel": "y"}
    copied = case.mutate("animation.copy_curve", document, **_copy(source, cross))
    case.assertEqual(copied["keys"][0]["value"], 3)


def _samples_match(case: NativeAcceptance, actual: list[float], expected: list[float]) -> None:
    for value, reference in zip(actual, expected, strict=True):
        case.assertAlmostEqual(value, reference, delta=1e-7)


@acceptance_case(shared_worker=True)
def whole_curve_retime_preserves_samples_rendering_and_reopen(case: NativeAcceptance) -> None:
    """Verify rational retime against pre-edit samples, native pixels and saved generations."""
    document, target = _animated_scene(case)
    camera = case.success("camera.inspect", {"document_id": document})
    case.mutate("animation.delete_keys", document, **_target(camera["object_id"]), frames=[0, 36])
    frames = [index / 4 for index in range(145)]
    values = _sample(case, document, target, frames)
    pixels = [_render(case, document, frame) for frame in (0, 6, 12, 18)]
    before = case.success("scene.summary", {"document_id": document})
    request = case.write_params(document, {**target, **_mapping(3, 2, 4)})
    result = case.success("animation.retime_curve", request)
    case.revisions[document] = result["revision"]
    case.assertEqual(result["affected_domains"], ["target_channel"])
    case.assertEqual([key["frame"] for key in result["keys"]], [4, 22, 40, 58])
    case.assertEqual(result["keys"][1]["incoming"]["frame_delta"], -6)
    case.assertEqual(case.success("animation.retime_curve", request), result)
    after = case.success("scene.summary", {"document_id": document})
    case.assertEqual(after["columns"], before["columns"])
    mapped = [frame * 1.5 + 4 for frame in frames]
    _samples_match(case, _sample(case, document, target, mapped), values)
    for frame, expected in zip((4, 13, 22, 31), pixels, strict=True):
        _pixels_match(case, _render(case, document, frame), expected)
    revision = case.revisions[document]
    identity = case.mutate("animation.retime_curve", document, **target, **_mapping(7, 7))
    case.assertEqual(identity["revision"], revision)
    reopened, reopened_target = _reopen(case, document, "retimed-copy")
    case.mutate("scene.discard", document)
    _samples_match(case, _sample(case, reopened, reopened_target, mapped), values)
    for frame, expected in zip((4, 13, 22, 31), pixels, strict=True):
        _pixels_match(case, _render(case, reopened, frame), expected)


def _reject_unchanged(
    case: NativeAcceptance, document: str, method: str, params: dict[str, Any]
) -> None:
    before = case.success("scene.summary", {"document_id": document})
    case.failure(method, case.write_params(document, params))
    case.assertEqual(case.success("scene.summary", {"document_id": document}), before)


@acceptance_case(shared_worker=True)
def whole_curve_rejections_and_quantized_steps(case: NativeAcceptance) -> None:
    """Refuse nonexact timing, locks and invalid endpoints without changing keys or revisions."""
    document = case.create()
    source, target = _peg(case, document), _peg(case, document)
    case.mutate("animation.set_keys", document, **source, keys=_rich_keys())
    case.mutate("animation.copy_curve", document, **_copy(source, target))
    before = _inspect(case, document, target)
    for mapping in (_mapping(1, 5), _mapping(1, 1, -1), _mapping(1000000, 1), _mapping(0, 1)):
        _reject_unchanged(case, document, "animation.retime_curve", {**target, **mapping})
        case.assertEqual(_inspect(case, document, target), before)
    for bad in (
        {**target, "unit": "degree"},
        {**target, "object_id": "missing"},
        {**target, "channel": "rotation", "unit": "degree"},
    ):
        _reject_unchanged(case, document, "animation.copy_curve", _copy(source, bad))
    stepped = deepcopy(_rich_keys())
    stepped[0]["step"] = 2
    case.mutate("animation.set_keys", document, **target, keys=stepped)
    _reject_unchanged(case, document, "animation.retime_curve", {**target, **_mapping(1, 2)})
    frames = [0, 1.99, 2, 2.01, 5.99, 6, 12, 18, 36]
    values = _sample(case, document, target, frames)
    doubled = case.mutate("animation.retime_curve", document, **target, **_mapping(2, 1, 3))
    case.assertEqual([key["step"] for key in doubled["keys"]], [4, 1, 1, 1])
    for actual, expected in zip(
        _sample(case, document, target, [frame * 2 + 3 for frame in frames]), values, strict=True
    ):
        case.assertAlmostEqual(actual, expected, delta=1e-7)
    stale = case.write_params(document, {**target, **_mapping(1, 1)})
    stale["expected_revision"] = "0"
    case.assertEqual(case.failure("animation.retime_curve", stale)["code"], "revision_conflict")
    column = case.mutate("column.create", document, name="Locked")
    case.mutate("column.update", document, column_id=column["column_id"], locked=True)
    locked = _target(column["object_id"])
    _reject_unchanged(case, document, "animation.copy_curve", _copy(source, locked))
    _reject_unchanged(case, document, "animation.retime_curve", {**locked, **_mapping(1, 1)})
    copied = case.mutate("animation.copy_curve", document, **_copy(locked, target))
    case.assertEqual(copied["keys"], [])


def _bake(start_row: int, end_row: int, interpolation: str = "linear") -> dict[str, Any]:
    return {
        "kind": "bake",
        "start_row": start_row,
        "end_row": end_row,
        "new_key_interpolation": interpolation,
    }


@acceptance_case(shared_worker=True)
def inexact_cut_refused_then_baked_with_report(case: NativeAcceptance) -> None:
    """A retime that would put keys between frames is refused by name until bake_policy
    asks for a bake; the bake keys every row of a range that covers the retimed keys, holds
    the retimed original's value at every integer frame and reports the range and the lost
    interpolation; an exact retime never bakes (SCN-08 #4, F3)."""
    document = case.create()
    target = _peg(case, document)
    case.mutate("animation.set_keys", document, **target, keys=_rich_keys())
    keys = _inspect(case, document, target)["keys"]
    # Scale 2/5 and shift 3 put the keys at 0, 12, 24 and 36 on rows 3, 7.8, 12.6 and 17.4.
    inexact = {**target, **_mapping(2, 5, 3)}
    for policy in ({}, {"bake_policy": {"kind": "refuse"}}):
        error = case.handler_failure(
            "animation.retime_curve",
            case.write_params(document, {**inexact, **policy}),
            "invalid_params",
        )
        case.assertEqual(error["details"]["reason"], "inexact_map")
    short = case.handler_failure(
        "animation.retime_curve",
        case.write_params(document, {**inexact, "bake_policy": _bake(4, 17)}),
        "invalid_params",
    )
    case.assertEqual(
        (short["details"]["reason"], short["details"]["first_row"], short["details"]["last_row"]),
        ("range_short_of_keys", 3, 18),
    )
    case.assertEqual(_inspect(case, document, target)["keys"], keys)
    # Rows 0 to 2 lie before the first retimed key and hold its value, as row 3 does.
    held = _sample(case, document, target, [(row - 3) * 2.5 for row in range(3, 25)])
    rows = list(range(0, 25))
    expected = held[:1] * 3 + held
    request = case.write_params(document, {**inexact, "bake_policy": _bake(3, 18)})
    baked = case.success("animation.retime_curve", request)
    case.revisions[document] = baked["revision"]
    case.assertEqual(case.success("animation.retime_curve", request), baked)
    report = baked["bake_report"]
    case.assertEqual(report["sampled_range"], {"start_row": 3, "end_row": 18})
    case.assertEqual(
        (report["exact_at"], report["max_abs_deviation"], report["live_link_lost"]),
        ("all_integer_frames_in_range", 0, False),
    )
    case.assertIn("speed_in_out", report["interpolation_lost"])
    case.assertEqual([key["frame"] for key in baked["keys"]], list(range(3, 19)))
    case.assertEqual({key["interpolation"] for key in baked["keys"][:-1]}, {"linear"})
    _samples_match(case, _sample(case, document, target, rows), expected)
    exact = case.mutate(
        "animation.retime_curve", document, **target, **_mapping(2, 1), bake_policy=_bake(0, 40)
    )
    case.assertIsNone(exact["bake_report"])
    case.assertEqual([key["frame"] for key in exact["keys"]], list(range(6, 38, 2)))
    reopened, reopened_target = _reopen(case, document, "baked-copy")
    case.assertEqual(_inspect(case, reopened, reopened_target)["keys"], exact["keys"])
    _samples_match(
        case,
        _sample(case, reopened, reopened_target, [row * 2 for row in rows]),
        expected,
    )


@acceptance_case(shared_worker=True)
def expression_segment_refused_then_baked(case: NativeAcceptance) -> None:
    """A curve with an expression segment cannot be retimed exactly: refused by name
    (non_keyframe_segment) unless bake_policy asks for a bake, which samples it at every row,
    reports the lost live link and keeps the values at every integer frame (SCN-08 F3)."""
    document = case.create()
    driver = case.mutate("object.create", document, kind="pegbar", name="Driver")["object_id"]
    follower = case.mutate("object.create", document, kind="pegbar", name="Follower")["object_id"]
    rotation = {"channel": "rotation", "unit": "degree"}
    case.mutate(
        "animation.set_keys",
        document,
        object_id=driver,
        **rotation,
        keys=[_simple(0, 0), _simple(24, 48)],
    )
    case.mutate(
        "animation.set_keys",
        document,
        object_id=follower,
        **rotation,
        keys=[
            {
                "frame": 0,
                "interpolation": "expression",
                "expression": {"text": "$drv.rot * 2 + 1", "unit": "degree"},
            },
            _simple(24, 0),
        ],
        bindings=[{"name": "drv", "object_id": driver}],
    )
    target = {"object_id": follower, **rotation}
    rows = list(range(0, 25))
    expected = _sample(case, document, target, rows)
    shifted = {**target, **_mapping(1, 1, 4)}
    error = case.handler_failure(
        "animation.retime_curve", case.write_params(document, shifted), "invalid_params"
    )
    case.assertEqual(error["details"]["reason"], "non_keyframe_segment")
    baked = case.mutate("animation.retime_curve", document, **shifted, bake_policy=_bake(4, 28))
    report = baked["bake_report"]
    case.assertTrue(report["live_link_lost"])
    case.assertIn("expression", report["interpolation_lost"])
    case.assertEqual(report["sampled_range"], {"start_row": 4, "end_row": 28})
    case.assertNotIn("expression", {key["interpolation"] for key in baked["keys"]})
    _samples_match(case, _sample(case, document, target, [row + 4 for row in rows]), expected)
