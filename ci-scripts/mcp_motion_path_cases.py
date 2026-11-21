"""Exercise document-owned native motion paths through the actual worker."""

from __future__ import annotations

import re
from collections.abc import Mapping, Sequence
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_animation_cases import _pixels_match, _render, _sample, _simple
from mcp_case import acceptance_case

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance


def _points(x: float = 2 / 120, y: float = 0) -> list[dict[str, float]]:
    return [{"x": 0, "y": 0}, {"x": x / 2, "y": y / 2}, {"x": x, "y": y}]


def _geometry(points: Sequence[Mapping[str, float]]) -> dict[str, Any]:
    return {
        "unit": "inch",
        "control_points": points,
        "coordinate_policy": "native_roundtrip",
        "max_coordinate_error_inch": 1e-4,
    }


def _target(object_id: str, channel: str = "path_position") -> dict[str, str]:
    return {
        "object_id": object_id,
        "channel": channel,
        "unit": "percent" if channel == "path_position" else "inch",
    }


def _read(case: NativeAcceptance, method: str, document: str, **params: Any) -> dict[str, Any]:
    return case.success(
        method, {"document_id": document, "expected_revision": case.revisions[document], **params}
    )


def _create(case: NativeAcceptance, document: str, name: str = "Motion") -> dict[str, Any]:
    return case.mutate("motion_path.create", document, name=name, **_geometry(_points()))


def _attach(
    case: NativeAcceptance, document: str, object_id: str, path_id: str, aim: bool = False
) -> dict[str, Any]:
    return case.mutate(
        "object.path.attach",
        document,
        object_id=object_id,
        path_id=path_id,
        aim=aim,
        position_policy="use_path_percentage",
        update_position_keys=False,
    )


def _detach(case: NativeAcceptance, document: str, object_id: str) -> dict[str, Any]:
    return case.mutate(
        "object.path.detach", document, object_id=object_id, position_policy="restore_existing_xy"
    )


@acceptance_case(shared_worker=True)
def motion_path_lifecycle_handles_and_receipts(case: NativeAcceptance) -> None:
    """Exercise every path lifecycle tool, shared locks, no-ops and retired handles."""
    document, _level, column = case.populated_scene()
    path = _create(case, document, "Motion \U0001f680")
    path_id = path["path_id"]
    case.assertEqual(path["consumers"], [])
    case.assertLessEqual(path["max_input_error_inch"], 1e-4)
    listed = _read(case, "motion_path.list", document)["paths"]
    case.assertEqual(
        listed,
        [
            {
                "path_id": path_id,
                "name": "Motion \U0001f680",
                "control_point_count": 3,
                "consumer_count": 0,
            }
        ],
    )
    _attach(case, document, column["object_id"], path_id)
    peg = case.mutate("object.create", document, name="Shared", kind="pegbar")
    _attach(case, document, peg["object_id"], path_id)
    inspection = _read(case, "motion_path.inspect", document, path_id=path_id)
    case.assertEqual(len(inspection["consumers"]), 2)
    revision = case.revisions[document]
    same = _attach(case, document, peg["object_id"], path_id)
    case.assertEqual(same["revision"], revision)
    request = case.write_params(document, {"path_id": path_id, "name": "Renamed"})
    renamed = case.success("motion_path.rename", request)
    case.revisions[document] = renamed["revision"]
    case.assertEqual(case.success("motion_path.rename", request), renamed)
    copied = case.mutate("motion_path.duplicate", document, path_id=path_id, name="Independent")
    case.assertNotEqual(copied["path_id"], path_id)
    case.assertEqual(copied["control_points"], renamed["control_points"])
    case.assertEqual(copied["consumers"], [])
    case.mutate("column.update", document, column_id=column["column_id"], locked=True)
    before = _read(case, "motion_path.inspect", document, path_id=path_id)
    params = case.write_params(
        document, {"path_id": path_id, "sharing": "all_attached", **_geometry(_points(0, 4 / 120))}
    )
    case.assertEqual(case.failure("motion_path.update", params)["code"], "locked")
    case.assertEqual(_read(case, "motion_path.inspect", document, path_id=path_id), before)
    case.mutate("column.update", document, column_id=column["column_id"], locked=False)
    case.mutate(
        "motion_path.update",
        document,
        path_id=path_id,
        sharing="all_attached",
        **_geometry(_points(0, 4 / 120)),
    )
    case.assertEqual(
        _read(case, "motion_path.inspect", document, path_id=copied["path_id"])["control_points"],
        copied["control_points"],
    )
    case.assertEqual(
        case.failure("motion_path.delete", case.write_params(document, {"path_id": path_id}))[
            "code"
        ],
        "invalid_params",
    )
    _detach(case, document, peg["object_id"])
    _detach(case, document, column["object_id"])
    revision = case.revisions[document]
    case.assertEqual(_detach(case, document, column["object_id"])["revision"], revision)
    deleted = case.mutate("motion_path.delete", document, path_id=path_id)
    case.assertTrue(deleted["deleted"])
    error = case.failure(
        "motion_path.inspect",
        {
            "document_id": document,
            "expected_revision": case.revisions[document],
            "path_id": path_id,
        },
    )
    case.assertEqual(error["code"], "invalid_handle")


def _unused_closed_path_blocks_import(case: NativeAcceptance, directory: str) -> None:
    """The package's scene with its unused path closed, as a scene of its own, opens read-only
    and its import is blocked by the motion-path profile check."""
    editable = _editable(case)
    source = _edited_scene(case, directory, "unused-closed", _closed)
    opened = case.mutate("scene.open_read_only", None, path=str(source), project_id="standalone")
    plan = case.success("scene.import_plan", {"document_id": opened["document_id"]})
    case.assertFalse(plan["importable"])
    details = [sample["detail"] for item in plan["blockers"] for sample in item["samples"]]
    case.assertTrue(any(BLOCKERS["closed"] in detail for detail in details), details)
    request = {
        "document_id": opened["document_id"],
        "expected_revision": opened["revision"],
        "plan_digest": plan["plan_digest"],
        "accept_losses": [],
    }
    blocked = case.failure("scene.import_editable", case.write_params(None, request))
    case.assertEqual(blocked["code"], "import_blocked")
    case.assertEqual(_editable(case), editable)


@acceptance_case(shared_worker=True)
def motion_path_unused_geometry_and_name_roundtrip(case: NativeAcceptance) -> None:
    """Preserve unused native path geometry and quoted Unicode names through package reopen.
    A hand edit that closes the unused path is refused by scene.open's package digest check;
    the same scene opened read-only is blocked from import by the motion-path profile check."""
    document = case.create()
    name = '中 "quoted" <path> 🚀\nSecond line'
    path = _create(case, document, name)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "unused-path"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    listed = _read(case, "motion_path.list", reopened)["paths"]
    case.assertEqual(len(listed), 1)
    case.assertEqual(listed[0]["name"], name)
    case.assertNotEqual(listed[0]["path_id"], path["path_id"])
    restored = _read(case, "motion_path.inspect", reopened, path_id=listed[0]["path_id"])
    case.assertEqual(restored["control_points"], path["control_points"])
    case.assertEqual(restored["consumers"], [])
    native_file = Path(saved["package_directory"]) / "scene.tnz"
    original = native_file.read_bytes()
    documents = case.success("automation.list_documents", {})
    native_file.write_text(_closed(original.decode("utf-8")), encoding="utf-8")
    error = case.failure(
        "scene.open", case.write_params(None, {"path": saved["package_directory"]})
    )
    case.assertEqual((error["code"], error["details"]["file"]), ("invalid_package", "scene.tnz"))
    case.assertEqual(case.success("automation.list_documents", {}), documents)
    native_file.write_bytes(original)
    _unused_closed_path_blocks_import(case, saved["package_directory"])
    recovered = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    case.assertEqual(len(_read(case, "motion_path.list", recovered)["paths"]), 1)


@acceptance_case(shared_worker=True)
def motion_path_animation_render_and_reopen(case: NativeAcceptance) -> None:
    """Compare native path motion and aim with ordinary XY/rotation across saved generations."""
    document, _level, column = case.populated_scene()
    path = _create(case, document)
    target = _target(column["object_id"])
    case.mutate("animation.set_keys", document, **target, keys=[_simple(0, 0), _simple(12, 100)])
    case.assertEqual(_sample(case, document, target, [0, 3.5, 6, 12]), [0, 100 * 3.5 / 12, 50, 100])
    _attach(case, document, column["object_id"], path["path_id"])
    reference, _other_level, other = case.populated_scene()
    end = path["control_points"][-1]["x"]
    expected = []
    for frame in (0, 6, 12):
        case.mutate(
            "animation.set_keys",
            reference,
            **_target(other["object_id"], "x"),
            keys=[_simple(0, end * frame / 12)],
        )
        pixels = _render(case, reference, 0)
        expected.append(pixels)
        _pixels_match(case, _render(case, document, frame), pixels)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "path-package"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    new_path = _read(case, "motion_path.list", reopened)["paths"][0]["path_id"]
    case.assertNotEqual(new_path, path["path_id"])
    inspected = _read(case, "motion_path.inspect", reopened, path_id=new_path)
    case.assertEqual(inspected["control_points"], path["control_points"])
    new_object = inspected["consumers"][0]["object_id"]
    case.mutate("scene.discard", document)
    for frame, pixels in zip((0, 6, 12), expected, strict=True):
        _pixels_match(case, _render(case, reopened, frame), pixels)
    vertical = case.mutate(
        "motion_path.update",
        reopened,
        path_id=new_path,
        sharing="all_attached",
        **_geometry(_points(0, 2 / 120)),
    )
    _attach(case, reopened, new_object, new_path, True)
    case.mutate(
        "animation.set_keys", reference, **_target(other["object_id"], "x"), keys=[_simple(0, 0)]
    )
    case.mutate(
        "animation.set_keys",
        reference,
        **_target(other["object_id"], "y"),
        keys=[_simple(0, vertical["control_points"][-1]["y"] / 2)],
    )
    case.mutate(
        "animation.set_keys",
        reference,
        object_id=other["object_id"],
        channel="rotation",
        unit="degree",
        keys=[_simple(0, 90)],
    )
    _pixels_match(case, _render(case, reopened, 6), _render(case, reference, 0))
    _detach(case, reopened, new_object)
    case.assertEqual(_sample(case, reopened, _target(new_object), [6]), [50])


@acceptance_case(shared_worker=True)
def motion_path_geometry_percentage_and_revision_rejections(case: NativeAcceptance) -> None:
    """Refuse malformed geometry, precision loss, unsupported percentages and stale reads."""
    document = case.create()
    peg = case.mutate("object.create", document, kind="pegbar", name="Target")
    for controls in (
        _points(0, 0),
        [{"x": 0, "y": 0}, {"x": 2, "y": 0}, {"x": 1, "y": 0}],
        _points()[:2],
        [{"x": 999999.9, "y": 0}, {"x": 999999.95, "y": 0}, {"x": 1000000, "y": 0}],
    ):
        revision = case.revisions[document]
        case.failure(
            "motion_path.create",
            case.write_params(document, {"name": "Invalid", **_geometry(controls)}),
        )
        case.assertEqual(_read(case, "motion_path.list", document)["paths"], [])
        case.assertEqual(
            case.success("scene.summary", {"document_id": document})["revision"], revision
        )
    precision = {"name": "Exact", **_geometry(_points(1.234567891, 0))}
    precision["max_coordinate_error_inch"] = 0
    case.assertEqual(
        case.failure("motion_path.create", case.write_params(document, precision))["code"],
        "invalid_params",
    )
    path = _create(case, document)
    target = _target(peg["object_id"])
    for key in (
        _simple(0, -1),
        _simple(0, 101),
        {**_simple(0, 50), "step": 2},
        {"frame": 0, "value": 50, "interpolation": "ease_in_out", "outgoing": {"frames": 1}},
    ):
        revision = case.revisions[document]
        case.failure("animation.set_keys", case.write_params(document, {**target, "keys": [key]}))
        case.assertEqual(
            case.success("animation.keys", {"document_id": document, **target})["keys"], []
        )
        case.assertEqual(
            case.success("scene.summary", {"document_id": document})["revision"], revision
        )
    _attach(case, document, peg["object_id"], path["path_id"])
    case.assertEqual(
        case.failure(
            "motion_path.inspect",
            {"document_id": document, "expected_revision": "0", "path_id": path["path_id"]},
        )["code"],
        "revision_conflict",
    )
    foreign = case.create()
    case.assertEqual(
        case.failure(
            "motion_path.inspect",
            {
                "document_id": foreign,
                "expected_revision": case.revisions[foreign],
                "path_id": path["path_id"],
            },
        )["code"],
        "invalid_handle",
    )


def _xy_placements(
    case: NativeAcceptance, document: str, object_id: str, frames: Sequence[int]
) -> list[tuple[float, float]]:
    samples = _read(case, "rig.evaluate", document, object_ids=[object_id], frames=list(frames))
    return [
        (sample["placement"]["dx_inch"], sample["placement"]["dy_inch"])
        for sample in samples["samples"]
    ]


def _xy_keys(case: NativeAcceptance, document: str, object_id: str) -> dict[str, list[Any]]:
    return {
        channel: case.success(
            "animation.keys", {"document_id": document, **_target(object_id, channel)}
        )["keys"]
        for channel in ("x", "y", "path_position")
    }


@acceptance_case(shared_worker=True)
def attach_refuses_position_key_updates_and_keeps_xy_keys(case: NativeAcceptance) -> None:
    """update_position_keys true is a schema refusal that changes nothing; an attach and a detach
    leave an object's x, y and path-position keys as they were and the detach gives back the
    placement the xy keys made before the attach (SCN-12 F4, D-AC-2)."""
    document = case.create()
    peg = case.mutate("object.create", document, kind="pegbar", name="Rider")["object_id"]
    path_id = _create(case, document)["path_id"]
    for channel, value in (("x", 0.05), ("y", 0.02)):
        keys = [_simple(0, 0), _simple(12, value)]
        case.mutate("animation.set_keys", document, **_target(peg, channel), keys=keys)
    keys_before = _xy_keys(case, document, peg)
    case.assertEqual(len(keys_before["x"]), 2)
    case.assertEqual(keys_before["path_position"], [])
    placements = _xy_placements(case, document, peg, FRAMES)
    case.assertAlmostEqual(placements[1][0], 0.025, delta=1e-4)
    revision = case.revisions[document]
    case.schema_failure(
        "object.path.attach",
        case.write_params(
            document,
            {
                "object_id": peg,
                "path_id": path_id,
                "aim": False,
                "position_policy": "use_path_percentage",
                "update_position_keys": True,
            },
        ),
    )
    case.assertEqual(case.revisions[document], revision)
    case.assertEqual(_xy_keys(case, document, peg), keys_before)
    _attach(case, document, peg, path_id)
    case.assertEqual(_xy_keys(case, document, peg), keys_before)
    _detach(case, document, peg)
    case.assertEqual(_xy_keys(case, document, peg), keys_before)
    for actual, expected in zip(_xy_placements(case, document, peg, FRAMES), placements):
        case.assertAlmostEqual(actual[0], expected[0], delta=1e-6)
        case.assertAlmostEqual(actual[1], expected[1], delta=1e-6)


def _edited_scene(case: NativeAcceptance, directory: str, name: str, change: Any) -> Path:
    """The saved package's scene file rewritten through `change`, placed in a read root as a
    scene of its own, which is how a foreign or hand-edited scene reaches the worker."""
    folder = case.inputs / name
    folder.mkdir()
    scene = folder / "scene.tnz"
    scene.write_text(change((Path(directory) / "scene.tnz").read_text(encoding="utf-8")), "utf-8")
    return scene


def _closed(text: str) -> str:
    """Make the first path's last control point the first one's, as a closed spline is."""
    match = re.search(r"<stroke>\s*(.*?)\s*</stroke>", text, re.S)
    assert match, "the saved scene has no spline stroke"
    numbers = match.group(1).split()
    numbers[-3:] = numbers[1:4]
    return text[: match.start(1)] + " ".join(numbers) + text[match.end(1) :]


def _thick(text: str) -> str:
    """Give the first path's middle control point a native thickness."""
    match = re.search(r"<stroke>\s*(.*?)\s*</stroke>", text, re.S)
    assert match, "the saved scene has no spline stroke"
    numbers = match.group(1).split()
    numbers[6] = "0.5"
    return text[: match.start(1)] + " ".join(numbers) + text[match.end(1) :]


def _consumer_with_layer(text: str) -> str:
    """Add an offset layer to the pegbar that follows the path."""
    layer = (
        "<offsetLayers><layer><name>Extra</name><weight><default>1</default></weight>"
        "</layer></offsetLayers>"
    )
    consumer = re.search(
        r'<pegbar id="Peg\d+">(?:(?!</pegbar>).)*?<splinep>.*?</pegbar>', text, re.S
    )
    assert consumer, "the saved scene has no path consumer"
    block = consumer.group(0)
    return text.replace(block, block.replace("</sc>", "</sc>" + layer, 1), 1)


BLOCKERS = {
    "closed": "Motion paths must have distinct open endpoints.",
    "thick": "zero native thickness",
    "layered": "offset layers cannot consume motion paths",
}


def _editable(case: NativeAcceptance) -> list[str]:
    documents = case.success("automation.list_documents", {})["documents"]
    return sorted(item["document_id"] for item in documents if item["access"] == "editable")


@acceptance_case(shared_worker=True)
def hand_edited_path_data_is_refused_before_it_is_editable(case: NativeAcceptance) -> None:
    """A package edited by hand after saving is refused at scene.open; a scene whose spline is
    closed or carries thickness, or whose path consumer has an offset layer, opens read-only
    but its import plan is blocked by the motion-path profile and scene.import_editable is
    refused, so no editable document appears (SCN-12 F3)."""
    document = case.create()
    peg = case.mutate("object.create", document, kind="pegbar", name="Rider")["object_id"]
    path_id = _create(case, document)["path_id"]
    _attach(case, document, peg, path_id)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "foreign"))
    directory, scene = saved["package_directory"], Path(saved["package_directory"]) / "scene.tnz"
    original = scene.read_bytes()
    scene.write_text(_closed(original.decode("utf-8")), encoding="utf-8")
    refused = case.failure("scene.open", case.write_params(None, {"path": directory}))
    case.assertEqual(
        (refused["code"], refused["details"]["file"]), ("invalid_package", "scene.tnz")
    )
    scene.write_bytes(original)
    editable = _editable(case)
    for kind, change in (
        ("intact", lambda text: text),
        ("closed", _closed),
        ("thick", _thick),
        ("layered", _consumer_with_layer),
    ):
        source = _edited_scene(case, directory, kind, change)
        opened = case.mutate(
            "scene.open_read_only", None, path=str(source), project_id="standalone"
        )
        plan = case.success("scene.import_plan", {"document_id": opened["document_id"]})
        case.assertEqual(plan["importable"], kind == "intact", (kind, plan["blockers"]))
        if kind == "intact":
            case.assertEqual(plan["blockers"], [])
            continue
        details = [sample["detail"] for item in plan["blockers"] for sample in item["samples"]]
        case.assertTrue(any(BLOCKERS[kind] in detail for detail in details), (kind, details))
        request = {
            "document_id": opened["document_id"],
            "expected_revision": opened["revision"],
            "plan_digest": plan["plan_digest"],
            "accept_losses": [],
        }
        blocked = case.failure("scene.import_editable", case.write_params(None, request))
        case.assertEqual(blocked["code"], "import_blocked", kind)
        case.assertEqual(_editable(case), editable)
    reopened = case.mutate("scene.open", None, path=directory)["document_id"]
    case.assertEqual(len(_read(case, "motion_path.list", reopened)["paths"]), 1)


PROFILE_REASONS = {"motion_path_outside_profile", "rig_outside_profile"}


@acceptance_case(shared_worker=True)
def read_only_scene_reports_path_data_outside_the_profile(case: NativeAcceptance) -> None:
    """scene.open_read_only lists a closed or thick spline, or a path consumer with an offset
    layer, as content outside the profile, from the same profile checks scene.import_plan runs,
    and does not report such a scene as renderable (W6C-4)."""
    document = case.create()
    peg = case.mutate("object.create", document, kind="pegbar", name="Rider")["object_id"]
    _attach(case, document, peg, _create(case, document)["path_id"])
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "read-only"))
    for kind, change in (
        ("intact", lambda text: text),
        ("closed", _closed),
        ("thick", _thick),
        ("layered", _consumer_with_layer),
    ):
        source = _edited_scene(case, saved["package_directory"], f"read-only-{kind}", change)
        opened = case.mutate(
            "scene.open_read_only", None, path=str(source), project_id="standalone"
        )
        rows = [row for row in opened["content"]["unsupported"] if row["reason"] in PROFILE_REASONS]
        blockers = [row for row in opened["render"]["blockers"] if row["reason"] in PROFILE_REASONS]
        case.assertEqual(opened["render"]["renderable"], kind == "intact", (kind, blockers))
        if kind == "intact":
            case.assertEqual((rows, blockers), ([], []))
            continue
        case.assertTrue(any(BLOCKERS[kind] in row["detail"] for row in rows), (kind, rows))
        case.assertEqual({row["kind"] for row in rows}, {"scene"})
        case.assertEqual([row["rule"] for row in blockers], ["anywhere"] * len(rows))
        plan = case.success("scene.import_plan", {"document_id": opened["document_id"]})
        planned = [
            sample["detail"]
            for item in plan["blockers"]
            for sample in item["samples"]
            if "profile check refuses" in sample["detail"]
        ]
        case.assertEqual(sorted(planned), sorted(row["detail"] for row in rows), kind)


def _line(*anchors: float) -> list[dict[str, float]]:
    """A straight path along x through the given on-curve points, each off-curve point at
    the middle of its span, so arc length equals x and every expectation is exact."""
    points = [{"x": anchors[0], "y": 0.0}]
    for start, end in zip(anchors, anchors[1:], strict=False):
        points += [{"x": (start + end) / 2, "y": 0.0}, {"x": end, "y": 0.0}]
    return points


def _update(
    case: NativeAcceptance, document: str, path_id: str, points: list, policy: str
) -> dict[str, Any]:
    return case.mutate(
        "motion_path.update",
        document,
        path_id=path_id,
        sharing="all_attached",
        percentage_keys=policy,
        **_geometry(points),
    )


def _placements(
    case: NativeAcceptance, document: str, object_id: str, frames: Sequence[int]
) -> list[float]:
    samples = _read(case, "rig.evaluate", document, object_ids=[object_id], frames=list(frames))
    for sample in samples["samples"]:
        case.assertAlmostEqual(sample["placement"]["dy_inch"], 0, places=9)
    return [sample["placement"]["dx_inch"] for sample in samples["samples"]]


def _key_values(case: NativeAcceptance, document: str, object_id: str) -> list[float]:
    keys = case.success("animation.keys", {"document_id": document, **_target(object_id)})
    return [key["value"] for key in keys["keys"]]


FRAMES = (0, 6, 12, 18)


@acceptance_case(shared_worker=True)
def percentage_keys_keep_and_follow(case: NativeAcceptance) -> None:
    """motion_path.update keeps percentage keys by default and, with follow_control_points,
    rewrites them so each key frame keeps its place between the same two control points;
    a control-point count change is refused by name; the result survives a reopen
    (SCN-12 #3, F4; D-AC-2)."""
    document = case.create()
    peg = case.mutate("object.create", document, kind="pegbar", name="Rider")["object_id"]
    path_id = case.mutate("motion_path.create", document, name="Line", **_geometry(_line(0, 1, 2)))[
        "path_id"
    ]
    keys = [_simple(frame, value) for frame, value in zip(FRAMES, (25, 50, 75, 100), strict=True)]
    case.mutate("animation.set_keys", document, **_target(peg), keys=keys)
    _attach(case, document, peg, path_id)
    for actual, expected in zip(_placements(case, document, peg, FRAMES), (0.5, 1, 1.5, 2)):
        case.assertAlmostEqual(actual, expected, delta=1e-4)
    kept = _update(case, document, path_id, _line(0, 1.5, 2), "keep")
    case.assertEqual((kept["percentage_keys"], kept["percentage_keys_rewritten"]), ("keep", []))
    case.assertEqual(_key_values(case, document, peg), [25, 50, 75, 100])
    for actual, expected in zip(_placements(case, document, peg, FRAMES), (0.5, 1, 1.5, 2)):
        case.assertAlmostEqual(actual, expected, delta=1e-4)
    error = case.handler_failure(
        "motion_path.update",
        case.write_params(
            document,
            {
                "path_id": path_id,
                "sharing": "all_attached",
                "percentage_keys": "follow_control_points",
                **_geometry(_line(0, 0.5, 1, 2)),
            },
        ),
        "unsupported_target",
    )
    case.assertEqual(error["details"]["reason"], "topology_changed")
    # In 0..1.5..2 the keys sit at 1/3 and 2/3 of the first span, on the middle point and at
    # the end; moving the middle point to 0.5 moves them to 1/6, 1/3, 0.5 and 2. The native
    # arc length of a straight span differs from its length by about 1e-5, hence the deltas.
    followed = _update(case, document, path_id, _line(0, 0.5, 2), "follow_control_points")
    expected_keys = [100 / 12, 100 / 6, 25, 100]
    case.assertEqual(followed["percentage_keys_truncated"], False)
    [entry] = followed["percentage_keys_rewritten"]
    case.assertEqual((entry["object_id"], entry["keys_rewritten"]), (peg, 3))
    case.assertEqual([key["before"] for key in entry["keys"]], [25, 50, 75])
    for key, expected in zip(entry["keys"], expected_keys, strict=False):
        case.assertAlmostEqual(key["after"], expected, delta=1e-3)
    values = _key_values(case, document, peg)
    for actual, expected in zip(values, expected_keys, strict=True):
        case.assertAlmostEqual(actual, expected, delta=1e-3)
    placements = _placements(case, document, peg, FRAMES)
    for actual, expected in zip(placements, (1 / 6, 1 / 3, 0.5, 2), strict=True):
        case.assertAlmostEqual(actual, expected, delta=1e-4)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "follow"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    listed = _read(case, "motion_path.list", reopened)["paths"][0]
    rider = _read(case, "motion_path.inspect", reopened, path_id=listed["path_id"])["consumers"][0]
    case.assertEqual(_key_values(case, reopened, rider["object_id"]), values)
    case.assertEqual(_placements(case, reopened, rider["object_id"], FRAMES), placements)


@acceptance_case(shared_worker=True)
def delete_after_detach_restores_from_package(case: NativeAcceptance) -> None:
    """A path in use is not deleted; detach reports the state an attach restores; after
    detach the path is deleted, and the package saved before is the recovery (SCN-12 #4,
    D-AC-5)."""
    document = case.create()
    peg = case.mutate("object.create", document, kind="pegbar", name="Rider")["object_id"]
    path_id = case.mutate("motion_path.create", document, name="Line", **_geometry(_line(0, 1, 2)))[
        "path_id"
    ]
    case.mutate(
        "animation.set_keys", document, **_target(peg), keys=[_simple(0, 0), _simple(18, 100)]
    )
    _attach(case, document, peg, path_id, aim=True)
    placements = _placements(case, document, peg, FRAMES)
    inspected = _read(case, "motion_path.inspect", document, path_id=path_id)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "before"))
    refused = case.handler_failure(
        "motion_path.delete", case.write_params(document, {"path_id": path_id}), "invalid_params"
    )
    case.assertIn("Detach", refused["message"])
    detached = _detach(case, document, peg)
    case.assertEqual(
        (detached["path_id"], detached["position_policy"]), (None, "restore_existing_xy")
    )
    case.assertEqual(_read(case, "motion_path.inspect", document, path_id=path_id)["consumers"], [])
    consumer = inspected["consumers"][0]
    _attach(case, document, peg, path_id, aim=consumer["aim"])
    case.assertEqual(
        _read(case, "motion_path.inspect", document, path_id=path_id)["consumers"],
        inspected["consumers"],
    )
    case.assertEqual(_placements(case, document, peg, FRAMES), placements)
    _detach(case, document, peg)
    case.assertTrue(case.mutate("motion_path.delete", document, path_id=path_id)["deleted"])
    gone = case.failure(
        "motion_path.inspect",
        {
            "document_id": document,
            "expected_revision": case.revisions[document],
            "path_id": path_id,
        },
    )
    case.assertEqual(gone["code"], "invalid_handle")
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    [restored] = _read(case, "motion_path.list", reopened)["paths"]
    case.assertEqual(restored["consumer_count"], 1)
    path = _read(case, "motion_path.inspect", reopened, path_id=restored["path_id"])
    case.assertEqual(path["control_points"], inspected["control_points"])
    rider = path["consumers"][0]["object_id"]
    case.assertEqual(_key_values(case, reopened, rider), [0, 100])
    case.assertEqual(_placements(case, reopened, rider, FRAMES), placements)
