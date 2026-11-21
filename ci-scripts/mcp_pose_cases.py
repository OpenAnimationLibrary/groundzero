"""Qualify the scene's pose library (pose.*) through the native worker."""

from __future__ import annotations

from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_rig_cases import _column, _keys, _level, _parent, _read, _refused, _scene

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

KEYS_MODE = {"kind": "keys", "new_key_interpolation": "linear"}


def _pose_rig(case: NativeAcceptance, name: str) -> dict[str, Any]:
    """A peg and a column whose x and rotation change between frames 0 and 5."""
    document = _scene(case, name)
    peg = case.mutate("object.create", document, name="Rig", kind="pegbar")["object_id"]
    # A save drops trailing empty columns, so the arm shows a drawing.
    arm = _column(case, document, "Arm", _level(case, document, "Art", 1), [1])["object_id"]
    _keys(case, document, peg, "x", "inch", f0=0, f5=1)
    _keys(case, document, arm, "rotation", "degree", f0=0, f5=30)
    case.mutate("pose.base.set", document, object_ids=[peg, arm], frame=0)
    return {"document": document, "peg": peg, "arm": arm}


def _value(
    case: NativeAcceptance, document: str, object_id: str, channel: str, frame: int
) -> float:
    unit = "degree" if channel == "rotation" else "inch"
    return case.success(
        "animation.sample",
        {
            "document_id": document,
            "object_id": object_id,
            "channel": channel,
            "unit": unit,
            "frames": [frame],
        },
    )["values"][0]["value"]


def _pose(case: NativeAcceptance, document: str, name: str, frame: int) -> dict[str, Any]:
    return case.mutate("pose.capture", document, name=name, frame=frame)["pose"]


@acceptance_case(shared_worker=True)
def pose_apply_exact_before_after_and_retry_once(case: NativeAcceptance) -> None:
    """Apply current + weight x offset, read exact before and after, and retry once."""
    rig = _pose_rig(case, "Pose apply")
    document = rig["document"]
    pose = _pose(case, document, "Reach", 5)
    offsets = {(item["object_id"], item["channel"]): item["offset"] for item in pose["entries"]}
    case.assertEqual(offsets, {(rig["peg"], "x"): 1, (rig["arm"], "rot"): 30})
    _keys(case, document, rig["peg"], "x", "inch", f10=2)
    params = case.write_params(
        document, {"pose_id": pose["pose_id"], "frame": 10, "weight": 0.5, "mode": KEYS_MODE}
    )
    applied = case.success("pose.apply", params)
    case.revisions[document] = applied["revision"]
    written = {(item["object_id"], item["channel"]): item for item in applied["written"]}
    peg = written[(rig["peg"], "x")]
    case.assertEqual((peg["before"], peg["after"], peg["key_created"]), (2, 2.5, False))
    arm = written[(rig["arm"], "rot")]
    case.assertEqual((arm["before"], arm["after"], arm["key_created"]), (30, 45, True))
    replayed = case.success("pose.apply", params)
    case.assertEqual(replayed, applied)
    case.assertEqual(_value(case, document, rig["peg"], "x", 10), 2.5)
    case.assertEqual(_value(case, document, rig["arm"], "rotation", 10), 45)
    _refused(
        case,
        "pose.apply",
        document,
        "invalid_params",
        pose_id=pose["pose_id"],
        frame=10,
        weight=0,
        mode=KEYS_MODE,
    )
    layered = case.mutate(
        "pose.apply",
        document,
        pose_id=pose["pose_id"],
        frame=0,
        weight=-1,
        mode={"kind": "offset_layer", "layer_name": "Reach layer"},
    )
    case.assertEqual(len(layered["written"]), 2)
    case.assertEqual(_value(case, document, rig["peg"], "x", 0), -1)


@acceptance_case(shared_worker=True)
def pose_lifecycle_unique_names_reopen(case: NativeAcceptance) -> None:
    """Capture, rename, list, reopen and delete poses; names stay unique."""
    rig = _pose_rig(case, "Pose lifecycle")
    document = rig["document"]
    pose = _pose(case, document, "Reach", 5)
    _refused(case, "pose.capture", document, "name_conflict", name="Reach", frame=5)
    error = _refused(case, "pose.capture", document, "invalid_params", name="Rest", frame=0)
    case.assertEqual(error["details"]["reason"], "no_difference")
    renamed = case.mutate("pose.update", document, pose_id=pose["pose_id"], name="Stretch")
    case.assertEqual(renamed["pose"]["pose_id"], pose["pose_id"])
    listed = _read(case, "pose.inspect", document)
    case.assertEqual([item["name"] for item in listed["poses"]], ["Stretch"])
    case.assertEqual(len(listed["base"]), 22)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "poses"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    again = _read(case, "pose.inspect", reopened)
    case.assertEqual([item["name"] for item in again["poses"]], ["Stretch"])
    detail = _read(case, "pose.inspect", reopened, pose_id=again["poses"][0]["pose_id"])
    case.assertEqual(
        sorted((item["channel"], item["offset"]) for item in detail["pose"]["entries"]),
        [("rot", 30), ("x", 1)],
    )
    case.mutate("pose.delete", document, pose_id=pose["pose_id"])
    error = case.failure(
        "pose.inspect",
        {
            "document_id": document,
            "expected_revision": case.revisions[document],
            "pose_id": pose["pose_id"],
        },
    )
    case.assertEqual(error["code"], "invalid_handle")


@acceptance_case(shared_worker=True)
def pose_references_block_removal_until_updated(case: NativeAcceptance) -> None:
    """A column a pose names is not deleted; once the pose and base drop it, it is."""
    rig = _pose_rig(case, "Pose references")
    document = rig["document"]
    pose = _pose(case, document, "Reach", 5)
    column = next(
        item["column_id"]
        for item in case.success("scene.summary", {"document_id": document})["columns"]
        if item["object_id"] == rig["arm"]
    )
    error = _refused(case, "column.delete", document, "has_dependents", column_id=column)
    case.assertEqual(error["details"]["reason"], "pose_entries")
    case.mutate("pose.base.set", document, object_ids=[rig["peg"]], frame=0)
    case.mutate(
        "pose.update",
        document,
        pose_id=pose["pose_id"],
        entries=[{"object_id": rig["peg"], "channel": "x", "offset": 1}],
    )
    case.mutate("column.delete", document, column_id=column)
    applied = case.mutate(
        "pose.apply", document, pose_id=pose["pose_id"], frame=0, weight=1, mode=KEYS_MODE
    )
    case.assertEqual([item["object_id"] for item in applied["written"]], [rig["peg"]])
    empty = _scene(case, "No base")
    error = _refused(case, "pose.capture", empty, "invalid_params", name="Reach", frame=0)
    case.assertEqual(error["details"]["reason"], "no_base")


@acceptance_case(shared_worker=True)
def pose_entries_leave_with_dropped_columns(case: NativeAcceptance) -> None:
    """A save drops pose entries on the empty trailing columns it drops; the base must remain."""
    rig = _pose_rig(case, "Pose dropped columns")
    document = rig["document"]
    spare = case.mutate("column.create", document, name="Spare")
    _keys(case, document, spare["object_id"], "rotation", "degree", f0=0, f5=10)
    objects = [rig["peg"], rig["arm"], spare["object_id"]]
    case.mutate("pose.base.set", document, object_ids=objects, frame=0)
    pose = _pose(case, document, "Reach", 5)
    case.assertEqual(len(pose["entries"]), 3)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "dropped"))
    case.assertEqual(saved["trailing_empty_columns_dropped"], [spare["column_id"]])
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    listed = _read(case, "pose.inspect", reopened)
    case.assertEqual(len(listed["base"]), 22)
    detail = _read(case, "pose.inspect", reopened, pose_id=listed["poses"][0]["pose_id"])
    case.assertEqual(sorted(item["channel"] for item in detail["pose"]["entries"]), ["rot", "x"])
    source = _read(case, "pose.inspect", document, pose_id=pose["pose_id"])
    case.assertEqual(len(source["pose"]["entries"]), 3)
    case.mutate("pose.base.set", document, object_ids=[spare["object_id"]], frame=0)
    error = _refused(
        case,
        "scene.save_copy",
        document,
        "unsupported_column",
        directory=str(case.workspace / "no-base"),
    )
    case.assertEqual(error["details"]["reason"], "pose_base_dropped")
    case.assertFalse((case.workspace / "no-base").exists())


def _rig_part(
    case: NativeAcceptance, document: str, name: str, level: str, parent: str | None
) -> str:
    part = _column(case, document, name, level, [1])["object_id"]
    if parent is not None:
        _parent(case, document, part, parent)
    return part


@acceptance_case(shared_worker=True)
def retarget_propose_ambiguity_skipped_then_apply(case: NativeAcceptance) -> None:
    """Pair two rigs by name, skip a twice-used name, copy keys relatively, refuse a stale map."""
    document = _scene(case, "Retarget")
    level = _level(case, document, "Art", 1)
    hip = _rig_part(case, document, "Hip", level, None)
    leg = _rig_part(case, document, "Leg_L", level, hip)
    fingers = [_rig_part(case, document, "Finger", level, hip) for _ in range(2)]
    pelvis = _rig_part(case, document, "Pelvis", level, None)
    target_leg = _rig_part(case, document, "leg l", level, pelvis)
    _rig_part(case, document, "Finger", level, pelvis)
    keys = [
        {"frame": 0, "value": 0, "interpolation": "constant"},
        {"frame": 10, "value": 1, "interpolation": "linear"},
    ]
    case.mutate("animation.set_keys", document, object_id=leg, channel="x", unit="inch", keys=keys)
    _keys(case, document, target_leg, "x", "inch", f0=2)
    rigs = {"source_root_id": hip, "target_root_id": pelvis}
    proposal = _read(case, "retarget.propose", document, **rigs)
    pairs = {
        (item["source_object_id"], item["target_object_id"]): item["confidence"]
        for item in proposal["pairs"]
    }
    case.assertEqual(pairs, {(hip, pelvis): "root", (leg, target_leg): "normalized"})
    case.assertEqual(proposal["ambiguous_names"], ["finger"])
    case.assertEqual(sorted(proposal["unmatched"]), sorted(fingers))
    params = {
        **rigs,
        "mapping_digest": proposal["mapping_digest"],
        "pairs": [{"source_object_id": leg, "target_object_id": target_leg}],
        "channels": ["x"],
        "value_mode": "relative",
        "key_mode": "replace",
    }
    applied = case.mutate("retarget.apply", document, **params)
    case.assertEqual((applied["curves_written"], applied["keys_written"]), (1, 2))
    for frame in range(11):
        source = _value(case, document, leg, "x", frame)
        case.assertAlmostEqual(_value(case, document, target_leg, "x", frame), source + 2, 9)
    written = case.success(
        "animation.keys",
        {"document_id": document, "object_id": target_leg, "channel": "x", "unit": "inch"},
    )
    case.assertEqual([key["interpolation"] for key in written["keys"]], ["constant", "linear"])
    error = _refused(case, "retarget.apply", document, "stale_target", **params)
    case.assertEqual(error["details"]["reason"], "mapping_changed")
    overlapping = case.failure(
        "retarget.propose",
        {
            "document_id": document,
            "expected_revision": case.revisions[document],
            "source_root_id": hip,
            "target_root_id": leg,
        },
    )
    case.assertEqual(
        (overlapping["code"], overlapping["details"]["reason"]),
        ("invalid_params", "overlapping_rigs"),
    )
