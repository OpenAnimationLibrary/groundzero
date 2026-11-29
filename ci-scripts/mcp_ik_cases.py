"""Qualify skeleton pins and inverse kinematics (rig.pin.*, rig.ik.apply) through the worker."""

from __future__ import annotations

import math
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_animation_cases import _pixels_match, _render
from mcp_case import acceptance_case
from mcp_native_oracle import OracleError, compare_files, find_tcomposer, render_with_tcomposer
from mcp_rig_cases import (
    _assert_near,
    _centroid,
    _column,
    _drawing,
    _keys,
    _parent,
    _pixel,
    _read,
    _refused,
    _reopen,
    _revision,
    _scene,
    _square,
)
from mcp_scene_access_cases import _project
from mcp_style_key_cases import _render as _frame_file

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

Point = tuple[float, float]
ANKLE: Point = (0, -0.5)


def _two_drawing_level(case: NativeAcceptance, document: str) -> str:
    """A level whose drawing 1 is a red square at the origin and drawing 2 is empty."""
    level = case.mutate("level.create", document, name="Leg", format="vector")["level_id"]
    for number in (1, 2):
        case.mutate(
            "drawing.create", document, level_id=level, drawing_id=_drawing(number), format="vector"
        )
    _square(case, document, level, (0, 0))
    return level


def _leg(case: NativeAcceptance, name: str, knee_drop: float = 0.5) -> dict[str, Any]:
    """Hip at (0, 0.5), knee and ankle below it; only the ankle shows a marker."""
    document = _scene(case, name)
    level = _two_drawing_level(case, document)
    leg: dict[str, Any] = {"document": document}
    for part, drawing in (("hip", 2), ("knee", 2), ("ankle", 1)):
        leg[part] = _column(case, document, part.title(), level, [drawing] * 3)
    _keys(case, document, leg["hip"]["object_id"], "y", "inch", f0=0.5)
    for child, parent, drop in (("knee", "hip", 0.5), ("ankle", "knee", knee_drop)):
        _parent(case, document, leg[child]["object_id"], leg[parent]["object_id"])
        _keys(case, document, leg[child]["object_id"], "y", "inch", f0=-drop)
    return leg


def _pin(case: NativeAcceptance, leg: dict[str, Any], part: str, frame: int) -> dict[str, Any]:
    return case.mutate(
        "rig.pin.set",
        leg["document"],
        column_id=leg[part]["column_id"],
        frame=frame,
        new_key_interpolation="linear",
    )


def _foot(case: NativeAcceptance, document: str, frame: int) -> Point:
    return _centroid(case, _render(case, document, frame))


def _joints(case: NativeAcceptance, leg: dict[str, Any], frame: int) -> dict[str, Point]:
    skeleton = _read(
        case,
        "rig.skeleton.inspect",
        leg["document"],
        column_id=leg["knee"]["column_id"],
        frame=frame,
    )
    by_column = {bone["column_id"]: bone["joint_stage"] for bone in skeleton["bones"]}
    return {
        part: (by_column[leg[part]["column_id"]]["x"], by_column[leg[part]["column_id"]]["y"])
        for part in ("hip", "knee", "ankle")
    }


def _ik(case: NativeAcceptance, leg: dict[str, Any], target: Point, **extra: Any) -> dict[str, Any]:
    params = {
        "effector_column_id": leg["knee"]["column_id"],
        "frame": 2,
        "target": {"x": target[0], "y": target[1]},
        "grab_point": {"kind": "handle"},
        "max_drags": 8,
        "max_residual_inch": 0.01,
        "new_key_interpolation": "linear",
        **extra,
    }
    if params.get("dry_run"):
        return case.success("rig.ik.apply", case.write_params(leg["document"], params))
    return case.mutate("rig.ik.apply", leg["document"], **params)


def _rotated(center: Point, point: Point, degrees: float) -> Point:
    radians = math.radians(degrees)
    dx, dy = point[0] - center[0], point[1] - center[1]
    return (
        center[0] + dx * math.cos(radians) - dy * math.sin(radians),
        center[1] + dx * math.sin(radians) + dy * math.cos(radians),
    )


@acceptance_case(shared_worker=True)
def pins_then_ik_apply_foot_stays(case: NativeAcceptance) -> None:
    """Pin the ankle at frame 0, bend the knee, pose it by IK: the foot pixel stays."""
    leg = _leg(case, "Pinned leg")
    document = leg["document"]
    # The knee bends after the pin; under IK the hip moves so the ankle stays (the root's own
    # x and y animation would move the whole rig, foot included, as in the editor).
    _keys(case, document, leg["knee"]["object_id"], "rotation", "degree", f0=0, f2=40)
    pinned = _pin(case, leg, "ankle", 0)
    case.assertTrue(pinned["placement_captured"] and pinned["ik_enabled"])
    case.assertEqual(pinned["range"], {"first": 0, "last": 1000000})
    for frame in (0, 1, 2):
        _assert_near(case, _foot(case, document, frame), _pixel(ANKLE), 0.75)
    joints = _joints(case, leg, 2)
    _assert_near(case, joints["ankle"], ANKLE, 1e-6)
    target = _rotated(joints["ankle"], joints["knee"], 30)
    plan = _ik(case, leg, target, dry_run=True)
    case.assertTrue(plan["dry_run"] and plan["converged"])
    case.assertEqual(plan["joint_limits"], "none")
    case.assertEqual(_revision(case, document), case.revisions[document])
    applied = _ik(case, leg, target, plan_digest=plan["plan_digest"])
    case.assertEqual(applied["joints"], plan["joints"])
    after = _joints(case, leg, 2)
    _assert_near(case, after["knee"], target, 0.01)
    _assert_near(case, after["ankle"], ANKLE, 1e-6)
    renders = [_render(case, document, frame) for frame in (0, 1, 2)]
    for pixels in renders:
        _assert_near(case, _centroid(case, pixels), _pixel(ANKLE), 0.75)
    rig = _read(case, "rig.inspect", document, root_object_id=leg["hip"]["object_id"])
    case.assertEqual(rig["objects"][0]["status"], "ik")
    reopened = _reopen(case, document, "pinned-leg")
    for frame, expected in enumerate(renders):
        _pixels_match(case, _render(case, reopened, frame), expected)


@acceptance_case(shared_worker=True)
def unreachable_and_zero_length_unconverged(case: NativeAcceptance) -> None:
    """Unreachable targets and a zero-length bone come back unconverged and are not written."""
    leg = _leg(case, "Short leg")
    document = leg["document"]
    _pin(case, leg, "ankle", 0)
    far = _ik(case, leg, (5, 5), dry_run=True, max_drags=3)
    case.assertFalse(far["converged"])
    case.assertEqual(far["drags_used"], 3)
    case.assertGreater(far["residual_inch"], 1)
    error = _refused(
        case,
        "rig.ik.apply",
        document,
        "invalid_params",
        effector_column_id=leg["knee"]["column_id"],
        frame=2,
        target={"x": 5, "y": 5},
        grab_point={"kind": "handle"},
        max_drags=3,
        max_residual_inch=0.01,
        new_key_interpolation="linear",
    )
    case.assertEqual(error["details"]["reason"], "residual")
    folded = _leg(case, "Folded leg", knee_drop=0)
    _pin(case, folded, "ankle", 0)
    zero = _ik(case, folded, (0.5, 0), dry_run=True)
    case.assertFalse(zero["converged"])
    case.assertEqual(zero["drags_used"], 8)


@acceptance_case(shared_worker=True)
def pin_clear_range_extends_previous(case: NativeAcceptance) -> None:
    """A pin cuts the previous one; clearing it hands the frames back; the skeleton resets."""
    leg = _leg(case, "Stepping leg")
    document = leg["document"]
    _pin(case, leg, "ankle", 0)
    before = [_foot(case, document, frame) for frame in (0, 2)]
    cut = _pin(case, leg, "knee", 2)
    case.assertEqual(
        cut["shortened"],
        [{"column_id": leg["ankle"]["column_id"], "range": {"first": 0, "last": 1}}],
    )
    case.assertFalse(cut["placement_captured"])
    skeleton = _read(
        case, "rig.skeleton.inspect", document, column_id=leg["knee"]["column_id"], frame=2
    )
    case.assertTrue(skeleton["ik_enabled"] and skeleton["ik_cover"])
    pinned = {bone["column_id"]: bone["pinned"] for bone in skeleton["bones"]}
    case.assertEqual(pinned[leg["knee"]["column_id"]], "pinned")
    case.assertEqual(pinned[leg["ankle"]["column_id"]], "free")
    stale = case.failure(
        "rig.skeleton.inspect",
        {
            "document_id": document,
            "expected_revision": "1",
            "column_id": leg["knee"]["column_id"],
            "frame": 2,
        },
    )
    case.assertEqual(stale["code"], "revision_conflict")
    cleared = case.mutate(
        "rig.pin.clear",
        document,
        scope={"kind": "range", "column_id": leg["knee"]["column_id"], "frame": 3},
    )
    case.assertEqual(
        cleared["extended"],
        {"column_id": leg["ankle"]["column_id"], "range": {"first": 0, "last": 1000000}},
    )
    for frame, expected in zip((0, 2), before, strict=True):
        _assert_near(case, _foot(case, document, frame), expected, 0.01)
    error = _refused(
        case,
        "rig.pin.clear",
        document,
        "invalid_params",
        scope={"kind": "range", "column_id": leg["ankle"]["column_id"], "frame": 0},
    )
    case.assertEqual(error["details"]["reason"], "first_pin")
    reset = case.mutate(
        "rig.pin.clear",
        document,
        scope={"kind": "skeleton", "column_id": leg["ankle"]["column_id"]},
    )
    case.assertFalse(reset["ik_enabled"])
    rig = _read(case, "rig.inspect", document, root_object_id=leg["hip"]["object_id"])
    case.assertEqual(rig["objects"][0]["status"], "xy")
    case.assertTrue(all(not item["pinned_ranges"] for item in rig["objects"]))


@acceptance_case(shared_worker=True)
def ik_cover_breaking_edits_are_refused(case: NativeAcceptance) -> None:
    """Column and parent edits that would leave a frame unpinned are refused before writing."""
    leg = _leg(case, "Covered leg")
    document = leg["document"]
    _pin(case, leg, "ankle", 0)
    ankle = leg["ankle"]
    error = _refused(
        case, "column.delete", document, "unsupported_target", column_id=ankle["column_id"]
    )
    case.assertEqual((error["details"]["reason"], error["details"]["frame"]), ("ik_cover", 0))
    peg = case.mutate("object.create", document, name="Peg", kind="pegbar")["object_id"]
    error = _refused(
        case,
        "object.parent",
        document,
        "unsupported_target",
        object_id=ankle["object_id"],
        parent_id=peg,
        placement_policy="preserve_local",
    )
    case.assertEqual(error["details"]["reason"], "ik_cover")
    copy = {"column_id": ankle["column_id"], "name": "Ankle copy", "fx_policy": "column_only"}
    error = _refused(
        case,
        "column.duplicate",
        document,
        "unsupported_target",
        parent_policy="same_parent",
        **copy,
    )
    case.assertEqual(error["details"]["reason"], "ik_cover")
    case.mutate("column.duplicate", document, parent_policy="table", **copy)
    case.mutate("column.move", document, column_ids=[ankle["column_id"]], before_position=0)
    reopened = _reopen(case, document, "covered-leg")
    skeleton = _read(
        case,
        "rig.skeleton.inspect",
        reopened,
        column_id=_column_named(case, reopened, "Hip"),
        frame=0,
    )
    case.assertTrue(skeleton["ik_enabled"] and skeleton["ik_cover"])


def _column_named(case: NativeAcceptance, document: str, name: str) -> str:
    columns = case.success("scene.summary", {"document_id": document})["columns"]
    return next(item["column_id"] for item in columns if item["name"] == name)


def _tcomposer_frame(case: NativeAcceptance, package: Path, name: str, frame: int) -> Path | None:
    """Render one frame of a saved package with the batch renderer; None without tcomposer."""
    tcomposer = find_tcomposer(case.native_executable.parent)
    if tcomposer is None:
        return None
    scene = _project(package, case.inputs / name, name, "drawings")
    output = case.directory / f"{name}-batch"
    output.mkdir()
    try:
        batch = render_with_tcomposer(
            tcomposer, scene, output, range(frame, frame + 1), stuff=case.directory / "stuff"
        )
    except OracleError as error:
        case.fail(str(error))
    return batch[0]


@acceptance_case
def pinned_skeleton_beside_motion_path_renders_and_saves(case: NativeAcceptance) -> None:
    """A pegbar on a motion path and a pinned Hip > Knee > Ankle skeleton in one scene render,
    save and reopen, and the batch renderer draws the saved scene as the worker does (W6J-1)."""
    leg = _leg(case, "Path and pins")
    document = leg["document"]
    peg = case.mutate("object.create", document, kind="pegbar", name="Rider")["object_id"]
    points = [{"x": 0, "y": 0}, {"x": 0.1, "y": 0}, {"x": 0.2, "y": 0}]
    path = case.mutate(
        "motion_path.create",
        document,
        name="Ride",
        unit="inch",
        control_points=points,
        coordinate_policy="native_roundtrip",
        max_coordinate_error_inch=1e-4,
    )["path_id"]
    case.mutate(
        "object.path.attach",
        document,
        object_id=peg,
        path_id=path,
        aim=False,
        position_policy="use_path_percentage",
        update_position_keys=False,
    )
    _pin(case, leg, "ankle", 0)
    worker = _frame_file(case, document, 0, case.directory / "worker")
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "path-pins"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    case.assertEqual(len(_read(case, "motion_path.list", reopened)["paths"]), 1)
    _pixels_match(case, _render(case, reopened, 0), _render(case, document, 0))
    batch = _tcomposer_frame(case, Path(saved["package_directory"]), "path-pins", 0)
    if batch is None:
        case.skipTest("no tcomposer next to the application: build its target to compare")
        return
    difference = compare_files(batch, worker)
    case.assertTrue(difference.equal, difference.problems)
