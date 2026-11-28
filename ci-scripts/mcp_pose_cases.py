"""Qualify the scene's pose library (pose.*) through the native worker."""

from __future__ import annotations

from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_rig_cases import _column, _keys, _level, _parent, _read, _refused, _scene
from mcp_subxsheet_cases import _definition, _path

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
    case.mutate(
        "pose.update",
        document,
        pose_id=pose["pose_id"],
        entries=[{"object_id": rig["peg"], "channel": "x", "offset": 1}],
    )
    case.mutate("pose.base.set", document, object_ids=[rig["peg"]], frame=0)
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
    case.mutate(
        "pose.update",
        document,
        pose_id=pose["pose_id"],
        entries=[{"object_id": spare["object_id"], "channel": "rot", "offset": 10}],
    )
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


POSE_LIMIT = 1024
OBJECT_LIMIT = 256


def _offsets(pose: dict[str, Any]) -> dict[tuple[str, str], float]:
    return {(item["object_id"], item["channel"]): item["offset"] for item in pose["entries"]}


def _table(case: NativeAcceptance, document: str) -> str:
    objects = case.success("scene.summary", {"document_id": document})["objects"]
    return next(item["object_id"] for item in objects if item["kind"] == "table")


@acceptance_case
def pose_objects_are_top_sheet_and_the_library_has_limits(case: NativeAcceptance) -> None:
    """The table is not a pose target, a sub-xsheet's object is not an object of the document,
    a base names at most 256 objects and a library holds at most 1024 poses; each refusal
    leaves the library as it was (DRW-21 #1)."""
    document = _scene(case, "Pose sheets")
    created = _definition(case, document, "Inner")
    inner = case.mutate(
        "object.create", document, kind="pegbar", name="Inner peg", sheet_path=_path(created)
    )["object_id"]
    peg = case.mutate("object.create", document, name="Rig", kind="pegbar")["object_id"]
    _keys(case, document, peg, "x", "inch", f0=0, f5=1)
    _refused(
        case,
        "pose.base.set",
        document,
        "unsupported_target",
        object_ids=[_table(case, document)],
        frame=0,
    )
    _refused(case, "pose.base.set", document, "invalid_handle", object_ids=[inner], frame=0)
    case.assertEqual(_read(case, "pose.inspect", document)["base"], [])
    case.schema_failure(
        "pose.base.set",
        case.write_params(document, {"object_ids": [peg] * (OBJECT_LIMIT + 1), "frame": 0}),
    )
    case.assertEqual(
        case.mutate("pose.base.set", document, object_ids=[peg], frame=0)["objects"], 1
    )
    pose = _pose(case, document, "Reach", 5)
    entry = {"object_id": inner, "channel": "x", "offset": 1}
    _refused(
        case, "pose.update", document, "invalid_handle", pose_id=pose["pose_id"], entries=[entry]
    )
    case.assertEqual(
        _offsets(_read(case, "pose.inspect", document, pose_id=pose["pose_id"])["pose"]),
        {(peg, "x"): 1},
    )
    for index in range(POSE_LIMIT - 1):
        _pose(case, document, f"Copy {index:04d}", 5)
    listed = _read(case, "pose.inspect", document)
    case.assertEqual(len(listed["poses"]), POSE_LIMIT)
    _refused(case, "pose.capture", document, "resource_limit", name="One too many", frame=5)
    case.assertEqual(len(_read(case, "pose.inspect", document)["poses"]), POSE_LIMIT)


@acceptance_case(shared_worker=True)
def pose_update_refuses_the_table_as_pose_base_set_does(case: NativeAcceptance) -> None:
    """pose.update names the top sheet's pegbars, columns and cameras like pose.base.set: an
    entry on the table refuses the whole update, the pose keeps its entries and a later
    pose.apply writes only the objects the pose named (DRW-21 #1). A base that names the table
    is refused for the table even when the list goes on to repeat an object, so the check on
    the handle refuses the table by itself, not only the check on the entry after it."""
    rig = _pose_rig(case, "Pose table")
    document, peg, arm = rig["document"], rig["peg"], rig["arm"]
    pose = _pose(case, document, "Reach", 5)
    stored = _offsets(pose)
    case.assertEqual(stored, {(peg, "x"): 1, (arm, "rot"): 30})
    on_peg = {"object_id": peg, "channel": "x", "offset": 1}
    table = _table(case, document)
    on_table = {"object_id": table, "channel": "x", "offset": 1}
    _refused(
        case,
        "pose.base.set",
        document,
        "unsupported_target",
        object_ids=[table, peg, peg],
        frame=0,
    )
    _refused(
        case,
        "pose.update",
        document,
        "unsupported_target",
        pose_id=pose["pose_id"],
        entries=[on_peg, on_table],
    )
    kept = _read(case, "pose.inspect", document, pose_id=pose["pose_id"])["pose"]
    case.assertEqual(_offsets(kept), stored)
    applied = case.mutate(
        "pose.apply", document, pose_id=pose["pose_id"], frame=10, weight=1, mode=KEYS_MODE
    )
    case.assertEqual(sorted(item["object_id"] for item in applied["written"]), sorted([peg, arm]))


def _base_values(case: NativeAcceptance, document: str) -> dict[tuple[str, str], float]:
    base = _read(case, "pose.inspect", document)["base"]
    return {(item["object_id"], item["channel"]): item["value"] for item in base}


@acceptance_case(shared_worker=True)
def base_change_under_a_stored_pose_is_a_revision_conflict(case: NativeAcceptance) -> None:
    """A pose stores offsets from the base value of each entry it names, so a base that changes
    one of those values would give the pose another meaning: pose.base.set refuses it as
    revision_conflict (reason base_changed, naming the pose), like any call whose basis moved,
    and changes nothing. The same base again is accepted. With the pose deleted the base moves,
    and the next capture is measured from the new base (W7CL-65)."""
    rig = _pose_rig(case, "Pose rebase")
    document, peg, arm = rig["document"], rig["peg"], rig["arm"]
    pose = _pose(case, document, "Reach", 5)
    stored = _offsets(pose)
    case.assertEqual(stored, {(peg, "x"): 1, (arm, "rot"): 30})
    error = _refused(
        case, "pose.base.set", document, "revision_conflict", object_ids=[peg, arm], frame=5
    )
    case.assertEqual(error["details"]["reason"], "base_changed")
    case.assertEqual(error["details"]["poses"], [pose["pose_id"]])
    base = _base_values(case, document)
    case.assertEqual((base[(peg, "x")], base[(arm, "rot")]), (0, 0))
    kept = _read(case, "pose.inspect", document, pose_id=pose["pose_id"])["pose"]
    case.assertEqual(_offsets(kept), stored)
    case.mutate("pose.base.set", document, object_ids=[peg, arm], frame=0)
    case.mutate("pose.delete", document, pose_id=pose["pose_id"])
    case.mutate("pose.base.set", document, object_ids=[peg, arm], frame=5)
    base = _base_values(case, document)
    case.assertEqual((base[(peg, "x")], base[(arm, "rot")]), (1, 30))
    error = _refused(case, "pose.capture", document, "invalid_params", name="Same", frame=5)
    case.assertEqual(error["details"]["reason"], "no_difference")
    back = _pose(case, document, "Back", 0)
    case.assertEqual(_offsets(back), {(peg, "x"): -1, (arm, "rot"): -30})


@acceptance_case(shared_worker=True)
def base_dropping_an_object_a_pose_names_is_a_revision_conflict(case: NativeAcceptance) -> None:
    """The rule covers an entry the new base leaves out: setting the base on fewer objects than a
    pose names is refused as revision_conflict, while a base that only adds an object, or drops
    one no pose names, is accepted and the stored pose still applies as before (W7CL-65)."""
    rig = _pose_rig(case, "Pose offset rule")
    document, peg, arm = rig["document"], rig["peg"], rig["arm"]
    pose = _pose(case, document, "Reach", 5)
    stored = _offsets(pose)
    error = _refused(
        case, "pose.base.set", document, "revision_conflict", object_ids=[peg], frame=0
    )
    case.assertEqual(error["details"]["poses"], [pose["pose_id"]])
    case.assertEqual({object_id for object_id, _ in _base_values(case, document)}, {peg, arm})
    extra = case.mutate("object.create", document, name="Extra", kind="pegbar")["object_id"]
    case.mutate("pose.base.set", document, object_ids=[peg, arm, extra], frame=0)
    wider = {object_id for object_id, _ in _base_values(case, document)}
    case.assertEqual(wider, {peg, arm, extra})
    kept = _read(case, "pose.inspect", document, pose_id=pose["pose_id"])["pose"]
    case.assertEqual(_offsets(kept), stored)
    case.mutate(
        "pose.update",
        document,
        pose_id=pose["pose_id"],
        entries=[{"object_id": peg, "channel": "x", "offset": 1}],
    )
    case.mutate("pose.base.set", document, object_ids=[peg], frame=0)
    case.assertEqual({object_id for object_id, _ in _base_values(case, document)}, {peg})
    applied = case.mutate(
        "pose.apply", document, pose_id=pose["pose_id"], frame=10, weight=1, mode=KEYS_MODE
    )
    written = {(item["object_id"], item["channel"]): item for item in applied["written"]}
    case.assertEqual(sorted(written), [(peg, "x")])
    case.assertEqual((written[(peg, "x")]["before"], written[(peg, "x")]["after"]), (1, 2))


SKIPPED_PARTS = ("Arm", "Leg", "Head", "Tail", "Wing", "Fin")
SIMILAR_SCALE = [
    {
        "frame": 0,
        "value": 1,
        "interpolation": "similar_shape",
        "expression": {"text": "$drv.rot"},
        "offset_frames": 0,
    },
    {"frame": 24, "value": 2, "interpolation": "linear"},
]


def _peg_rig(case: NativeAcceptance, document: str, root: str) -> dict[str, str]:
    """A pegbar root and one pegbar child for each of SKIPPED_PARTS, by name."""
    parts = {"root": case.mutate("object.create", document, name=root, kind="pegbar")["object_id"]}
    for name in SKIPPED_PARTS:
        parts[name] = case.mutate("object.create", document, name=name, kind="pegbar")["object_id"]
        _parent(case, document, parts[name], parts["root"])
    return parts


def _skipped_rig_sources(case: NativeAcceptance, document: str, source: dict[str, str]) -> None:
    """Give each source part one thing a copy of its curves leaves out, and the arm a cycle."""
    driver = case.mutate("object.create", document, name="Driver", kind="pegbar")["object_id"]
    _keys(case, document, driver, "rotation", "degree", f0=0, f24=90)
    path_keys = [
        {"frame": 0, "value": 0, "interpolation": "linear"},
        {"frame": 12, "value": 100, "interpolation": "linear"},
    ]
    case.mutate(
        "animation.set_keys",
        document,
        object_id=source["Leg"],
        channel="path_position",
        unit="percent",
        keys=path_keys,
    )
    case.mutate("offset_layer.create", document, object_id=source["Head"], name="Sway")
    lift = {"kind": "base_channel", "channel": "y"}
    case.mutate("control.publish", document, object_id=source["Tail"], name="Lift", target=lift)
    case.mutate(
        "animation.set_keys",
        document,
        object_id=source["Wing"],
        channel="scale",
        unit="scalar",
        keys=SIMILAR_SCALE,
        bindings=[{"name": "drv", "object_id": driver}],
    )
    table = case.inputs / "fin-curve.csv"
    table.write_bytes(b"0;0.01\n10;0.02\n20.25;0.03\n")
    format_ = {"separator": "semicolon", "header_rows": 0}
    curve = case.mutate(
        "curve_data.import", document, path=str(table), name="Fin curve", format=format_
    )["curve_data"]
    reference = {"curve_data_id": curve["curve_data_id"], "field": 1, "unit": "inch"}
    file_keys = [
        {"frame": 0, "interpolation": "file", "file": reference},
        {"frame": 6, "value": 0, "interpolation": "linear"},
    ]
    case.mutate(
        "animation.set_keys",
        document,
        object_id=source["Fin"],
        channel="y",
        unit="inch",
        keys=file_keys,
    )
    _keys(case, document, source["Arm"], "x", "inch", f0=0, f12=1)
    case.mutate(
        "animation.set_cycle",
        document,
        object_id=source["Arm"],
        channel="x",
        unit="inch",
        enabled=True,
    )


def _expected_skips(source: dict[str, str]) -> list[tuple]:
    named = [
        ("Leg", "path_position", "path"),
        ("Head", "offset_layers", "offset_layer"),
        ("Tail", "controls", "published_control"),
        ("Wing", "scale", "similar_shape"),
        ("Fin", "y", "file"),
    ]
    return sorted((source[part], channel, reason) for part, channel, reason in named)


def _listed_skips(report: dict[str, Any]) -> list[tuple]:
    rows = report["skipped_curves"]
    return sorted((item["object_id"], item["channel"], item["reason"]) for item in rows)


def _x_curve(case: NativeAcceptance, document: str, object_id: str) -> dict[str, Any]:
    params = {"document_id": document, "object_id": object_id, "channel": "x", "unit": "inch"}
    return case.success("animation.keys", params)


@acceptance_case(shared_worker=True)
def retarget_reports_every_skipped_class_and_handles_cycles(case: NativeAcceptance) -> None:
    """Besides expression curves, retarget reports a path position, offset layers, published
    controls, a similar-shape curve and a file curve as skipped, in the proposal and again in
    the apply; a cycle is kept on a replace without a frame range and skipped with one
    (DRW-21 #4)."""
    document = _scene(case, "Retarget skips")
    source = _peg_rig(case, document, "Hip")
    target = _peg_rig(case, document, "Pelvis")
    _skipped_rig_sources(case, document, source)
    _keys(case, document, target["Arm"], "x", "inch", f0=2)
    rigs = {"source_root_id": source["root"], "target_root_id": target["root"]}
    proposal = _read(case, "retarget.propose", document, **rigs)
    expected = _expected_skips(source)
    case.assertEqual(_listed_skips(proposal), expected)
    pairs = [
        {"source_object_id": source[part], "target_object_id": target[part]}
        for part in SKIPPED_PARTS
    ]
    channels = ["x", "y", "z", "rotation", "scale_x", "scale_y", "scale"]
    params = {
        **rigs,
        "mapping_digest": proposal["mapping_digest"],
        "pairs": pairs,
        "channels": channels,
        "value_mode": "relative",
        "key_mode": "replace",
    }
    applied = case.mutate("retarget.apply", document, **params)
    case.assertEqual((applied["curves_written"], applied["keys_written"]), (1, 2))
    case.assertEqual(_listed_skips(applied), expected)
    arm = _x_curve(case, document, target["Arm"])
    case.assertTrue(arm["cycle"])
    case.assertEqual([key["value"] for key in arm["keys"]], [2, 3])
    case.assertAlmostEqual(_value(case, document, target["Arm"], "x", 18), 3.5, 9)
    for part, channel, unit in (("Leg", "path_position", "percent"), ("Fin", "y", "inch")):
        keys = case.success(
            "animation.keys",
            {
                "document_id": document,
                "object_id": target[part],
                "channel": channel,
                "unit": unit,
            },
        )["keys"]
        case.assertEqual(keys, [], part)
    ranged = _read(case, "retarget.propose", document, **rigs)
    window = {"start_frame": 0, "end_frame": 12}
    limited = case.mutate(
        "retarget.apply",
        document,
        **rigs,
        mapping_digest=ranged["mapping_digest"],
        pairs=pairs[:1],
        channels=["x"],
        value_mode="relative",
        key_mode="replace",
        frame_range=window,
    )
    case.assertEqual(limited["curves_written"], 0)
    case.assertEqual(_listed_skips(limited), [(source["Arm"], "x", "cycle")])
    kept = _x_curve(case, document, target["Arm"])
    case.assertEqual((kept["cycle"], [key["value"] for key in kept["keys"]]), (True, [2, 3]))
