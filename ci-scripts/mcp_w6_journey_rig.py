"""The authoring steps of the W6 journey: draw, rig, pin and pose a cutout character.

Each function is one journey step (`mcp_w6_journey.py`) on the top sheet of one document. The
character's parts are vector levels of their own (Body with the head and eyes nested in groups,
Thigh, Shin, Foot, Arm); its rig has hooks, a hierarchy, a handle and a pivot, an offset layer
with a published control and a weight control, and a duplicate that rides a motion path. The
leg is pinned and posed by inverse kinematics, the arm deformed through a Deformer Stack and
baked, four poses applied at four keys and retargeted onto the duplicate, and one channel of
the duplicate driven by an expression on the arm's rotation.
"""

from __future__ import annotations

import math
from typing import Any

from mcp_w6_journey_base import (
    FIRST,
    FRAMES,
    PRECISION,
    Point,
    Session,
    drawing,
    native,
    require,
    rgba_dict,
)

INK = (20, 20, 30, 255)
COAT = (200, 140, 60, 255)
SKIN = (250, 210, 170, 255)
EYE = (40, 90, 200, 255)
LIMB = (90, 60, 140, 255)
BOOT = (30, 160, 60, 255)
PART_COLORS = {
    "Body": {"ink": INK, "coat": COAT, "skin": SKIN, "eye": EYE},
    "Thigh": {"ink": INK, "limb": LIMB},
    "Shin": {"ink": INK, "limb": LIMB},
    "Foot": {"ink": INK, "boot": BOOT},
    "Arm": {"ink": INK, "limb": LIMB, "skin": SKIN},
}
# Shapes in inches from each drawing's origin: (centre, radius x, radius y).
TORSO = ((0.0, 0.3), 0.17, 0.27)
HEAD = ((0.0, 0.75), 0.15, 0.15)
EYES = (((-0.05, 0.78), 0.035, 0.035), ((0.05, 0.78), 0.035, 0.035))
FACE_POINT = (0.0, 0.67)
LIMB_SHAPE = ((0.0, -0.175), 0.05, 0.175)
FOOT_SHAPE = ((0.07, -0.02), 0.1, 0.045)
ARM_SHAPES = {
    1: (((0.0, -0.15), 0.04, 0.15), ((0.0, -0.34), 0.05, 0.05)),
    3: (((0.06, -0.14), 0.04, 0.15), ((0.1, -0.33), 0.05, 0.05)),
}
BODY_X = -1.0
LEG_DROP = 0.35
SHOULDER = (0.15, 0.48)
# The duplicate rides a straight path along y = 0; arc length equals x on each span.
TRACK = (0.6, 1.0, 1.4)
TRACK_EDITED = (0.6, 0.8, 1.4)
PATH_KEYS = {0: 0.0, 3: 25.0, 6: 50.0, 11: 100.0}
# follow_control_points keeps each key between the same two control points: 25 % sat halfway
# along the first span (now 0.2 of 0.8 long), 50 % on the middle point.
PATH_KEYS_FOLLOWED = {0: 0.0, 3: 12.5, 6: 25.0, 11: 100.0}
# Four poses as offsets from the base pose (frame 0): Arm and Thigh rotation in degrees.
POSES = {
    "Reach": {"Arm": 60.0},
    "Wave": {"Arm": -40.0, "Thigh": 10.0},
    "Kick": {"Thigh": 25.0},
    "Rest": {"Arm": 20.0, "Thigh": -10.0},
}
POSE_FRAMES = (0, 3, 6, 9)
SCRATCH_FRAME = 40
# The envelope's rest points (envelopedeformerfx.cpp: a square of half side 200).
ENVELOPE = [(-200, -200), (0, -200), (200, -200), (200, 0), (200, 200), (0, 200), (-200, 200)]
ENVELOPE.append((-200, 0))
DEFORM_SHIFT = 4
BAKED_NUMBER = 101
EXPRESSION_TEXT = "$arm.rot / 4"


def ellipse(shape: tuple[Point, float, float]) -> dict[str, Any]:
    (x, y), radius_x, radius_y = shape
    return {
        "kind": "ellipse",
        "center": {"x": native(x), "y": native(y)},
        "radius_x": native(radius_x),
        "radius_y": native(radius_y),
        "rotation_degrees": 0,
    }


def part_level(session: Session, document: str, name: str, numbers: tuple[int, ...]) -> dict:
    """A vector level with its drawings and one style per colour of the part."""
    level = session.write("level.create", document, name=name, format="vector")["level_id"]
    for number in numbers:
        session.write(
            "drawing.create", document, level_id=level, drawing_id=drawing(number), format="vector"
        )
    part: dict[str, Any] = {"level_id": level}
    for key, color in PART_COLORS[name].items():
        created = session.write(
            "palette.create_style", document, level_id=level, name=key, color=rgba_dict(color)
        )
        part[key] = created["style_id"]
    return part


def outline(
    session: Session, document: str, part: dict, shape: tuple[Point, float, float], number: int = 1
) -> int:
    """One closed Line Art outline in the part's ink; returns its stroke index."""
    return session.write(
        "vector.shape.add",
        document,
        level_id=part["level_id"],
        drawing_id=drawing(number),
        sharing="all_exposures",
        shape=ellipse(shape),
        role="line_art",
        radius=0.5,
        style_id=part["ink"],
        outline={"cap": "round", "join": "round", "miter_lower": 0, "miter_upper": 4},
        winding="counterclockwise",
        auto_group=False,
        fill_style_id=None,
    )["stroke_index"]


def fill(
    session: Session, document: str, part: dict, point: Point, style: int, number: int = 1
) -> dict[str, Any]:
    return session.write(
        "vector.fill",
        document,
        level_id=part["level_id"],
        drawing_id=drawing(number),
        coordinate_space="drawing_native",
        sharing="all_exposures",
        x=native(point[0]),
        y=native(point[1]),
        style_id=style,
    )


def restyled_box(result: dict[str, Any]) -> dict[str, float]:
    """The bounding box (drawing units) of the one region a fill restyled, from its plan."""
    restyled = result["plan"]["regions"]["restyled"]
    require(len(restyled) == 1, f"the fill restyled {len(restyled)} regions: {restyled}")
    return restyled[0]["bbox"]


def inside(box: dict[str, float], shape: tuple[Point, float, float]) -> bool:
    """Whether a box lies within a shape's bounding box, with a stroke's width spare."""
    (x, y), radius_x, radius_y = shape
    spare = 1.0
    return (
        box["x0"] >= native(x - radius_x) - spare
        and box["x1"] <= native(x + radius_x) + spare
        and box["y0"] >= native(y - radius_y) - spare
        and box["y1"] <= native(y + radius_y) + spare
    )


def draw_body(session: Session, document: str) -> tuple[dict, list[str]]:
    """Torso filled flat; head and eyes grouped, the eyes nested; face and eyes filled inside."""
    body = part_level(session, document, "Body", (1,))
    indices = [outline(session, document, body, shape) for shape in (TORSO, HEAD, *EYES)]
    require(indices == [0, 1, 2, 3], f"body outline indices {indices}")
    fill(session, document, body, TORSO[0], body["coat"])
    target = {"level_id": body["level_id"], "drawing_id": FIRST, "sharing": "all_exposures"}
    session.write("vector.group.create", document, **target, first_index=1, count=3)
    session.write("vector.group.create", document, **target, first_index=2, count=2, parent_depth=1)
    read = {"document_id": document, "level_id": body["level_id"], "drawing_id": FIRST}
    structure = session.read("vector.structure", read)
    depth = max(row["depth"] for row in structure["groups"])
    require(depth == 2, f"the eyes are not nested in the head: {structure['groups']}")
    face = restyled_box(fill(session, document, body, FACE_POINT, body["skin"]))
    require(inside(face, HEAD) and not inside(face, EYES[0]), f"face region {face}")
    for eye in EYES:
        box = restyled_box(fill(session, document, body, eye[0], body["eye"]))
        require(inside(box, eye), f"the fill at {eye[0]} restyled the region {box}")
    return body, [
        "Body: torso filled, head and eyes grouped two deep (vector.structure depth 2)",
        "the face fill restyled the head group's region only; each eye fill only its eye (M56)",
    ]


def draw_limbs(session: Session, document: str) -> dict[str, dict]:
    """Thigh, Shin and Foot one filled shape each; Arm drawings 1 and 3 an arm and a hand."""
    parts = {}
    for name, shape, paint in (
        ("Thigh", LIMB_SHAPE, "limb"),
        ("Shin", LIMB_SHAPE, "limb"),
        ("Foot", FOOT_SHAPE, "boot"),
    ):
        part = part_level(session, document, name, (1,))
        outline(session, document, part, shape)
        fill(session, document, part, shape[0], part[paint])
        parts[name] = part
    arm = part_level(session, document, "Arm", (1, 3))
    for number, (limb, hand) in ARM_SHAPES.items():
        outline(session, document, arm, limb, number)
        outline(session, document, arm, hand, number)
        fill(session, document, arm, limb[0], arm["limb"], number)
        fill(session, document, arm, (hand[0][0], hand[0][1] - 0.02), arm["skin"], number)
    parts["Arm"] = arm
    return parts


def expose(session: Session, document: str, parts: dict[str, dict]) -> dict[str, dict]:
    """One column per part, its drawing 1 on every frame of the shot."""
    columns = {}
    for name, part in parts.items():
        column = session.write("column.create", document, name=name)
        session.write(
            "column.expose",
            document,
            column_id=column["column_id"],
            level_id=part["level_id"],
            drawing_id=FIRST,
            start_frame=0,
            length=FRAMES,
        )
        columns[name] = {"column_id": column["column_id"], "object_id": column["object_id"]}
    return columns


def draw(session: Session, document: str) -> tuple[dict, dict, list[str]]:
    """Step 1: the cutout character, each part a level of its own, exposed in a column."""
    body, proved = draw_body(session, document)
    parts = {"Body": body, **draw_limbs(session, document)}
    columns = expose(session, document, parts)
    proved.append(f"{len(parts)} part levels, each exposed in its own column for {FRAMES} frames")
    return parts, columns, proved


def keys(session: Session, document: str, object_id: str, channel: str, values: dict) -> None:
    """Linear keys on one channel; inch units for x and y, degrees for rotation."""
    unit = {"rotation": "degree", "path_position": "percent"}.get(channel, "inch")
    records = [
        {"frame": frame, "value": value, "interpolation": "linear"}
        for frame, value in values.items()
    ]
    session.write(
        "animation.set_keys",
        document,
        object_id=object_id,
        channel=channel,
        unit=unit,
        keys=records,
    )


def parent(session: Session, document: str, child: str, parent_id: str, **extra: Any) -> dict:
    return session.write(
        "object.parent",
        document,
        object_id=child,
        parent_id=parent_id,
        placement_policy="preserve_local",
        **extra,
    )


def hook(session: Session, document: str, level: str, number: int, at: dict[int, Point]) -> None:
    positions = [
        {"drawing_id": drawing(frame), "a": {"x": x, "y": y}} for frame, (x, y) in at.items()
    ]
    session.write(
        "hook.set",
        document,
        level_id=level,
        hook_number=number,
        unit="inch",
        positions=positions,
        **PRECISION,
    )


def build_hierarchy(session: Session, document: str, parts: dict, columns: dict) -> list[str]:
    """The leg chain under the body, the arm on the body's shoulder hook, a handle and a pivot."""
    ids = {name: column["object_id"] for name, column in columns.items()}
    keys(session, document, ids["Body"], "x", {0: BODY_X})
    parent(session, document, ids["Thigh"], ids["Body"])
    for child, above in (("Shin", "Thigh"), ("Foot", "Shin")):
        parent(session, document, ids[child], ids[above])
        keys(session, document, ids[child], "y", {0: -LEG_DROP})
    hook(session, document, parts["Body"]["level_id"], 1, {1: SHOULDER})
    hook(session, document, parts["Arm"]["level_id"], 2, {1: (0, 0), 3: (0, 0)})
    hung = parent(
        session,
        document,
        ids["Arm"],
        ids["Body"],
        parent_handle={"kind": "hook", "hook_number": 1},
        report_frames=[0],
    )
    require(hung["parent_handle"]["native"] == "H1", f"arm parent handle {hung['parent_handle']}")
    handled = session.write(
        "object.handles.set",
        document,
        object_id=ids["Arm"],
        handle={"kind": "hook", "hook_number": 2},
        placement_policy="native_no_compensation",
        report_frames=[0],
    )
    require(handled["handle"]["native"] == "H2", f"arm handle {handled['handle']}")
    pivot = session.write(
        "object.pivot.set",
        document,
        object_id=ids["Body"],
        unit="inch",
        center={"x": 0, "y": 0.3},
        policy={"kind": "preserve_world_at_frame", "frame": 0},
        report_frames=[0],
        **PRECISION,
    )
    require(pivot["world_placement_preserved"], f"the pivot moved the body: {pivot}")
    return [
        "leg chain Body > Thigh > Shin > Foot by object.parent; Arm hung on Body hook H1",
        "Arm handle set to its own hook H2; Body pivot moved with its world placement kept",
    ]


def publish_controls(session: Session, document: str, arm: str) -> dict[str, Any]:
    """An offset layer on the arm, keyed in x with a keyed weight; two published controls."""
    layer = session.write("offset_layer.create", document, object_id=arm, name="Sway")["layer"]
    layer_id = layer["layer_id"]
    for channel, unit, records in (
        ("x", "inch", [{"frame": 0, "value": 0.04, "interpolation": "constant"}]),
        (
            "weight",
            "scalar",
            [
                {"frame": 0, "value": 0, "interpolation": "linear"},
                {"frame": FRAMES - 1, "value": 1, "interpolation": "linear"},
            ],
        ),
    ):
        session.write(
            "animation.set_keys",
            document,
            object_id=arm,
            layer_id=layer_id,
            channel=channel,
            unit=unit,
            keys=records,
        )
    controls = {}
    for name, target in (
        ("Wave", {"kind": "base_channel", "channel": "rotation"}),
        ("Sway amount", {"kind": "layer_weight", "layer_id": layer_id}),
    ):
        published = session.write(
            "control.publish", document, object_id=arm, name=name, target=target
        )["control"]
        controls[name] = published["control_id"]
    return {"layer_id": layer_id, "controls": controls}


def rig_record(session: Session, document: str, root: str) -> dict[str, dict]:
    """rig.inspect of one rig, its objects by name."""
    page = session.pinned("rig.inspect", document, root_object_id=root)
    return {item["name"]: item for item in page["objects"]}


def duplicate_rig(session: Session, document: str, ids: dict, rig: dict) -> tuple[dict, list]:
    """Duplicate the whole rig; the copy has its own controls; rename one on the copy only."""
    copy = session.write(
        "object.duplicate",
        document,
        object_id=ids["Body"],
        name="Body copy",
        scope="subtree",
        level_sharing="shared",
    )
    require(copy["independent"], "the duplicate is not independent")
    pairs = {item["source_control_id"]: item["control_id"] for item in copy["control_map"]}
    require(set(pairs) == set(rig["controls"].values()), f"control_map {copy['control_map']}")
    root = copy["object"]["object_id"]
    copied = rig_record(session, document, root)
    arm_copy = next(item for item in copied.values() if item["controls"])
    weight = pairs[rig["controls"]["Sway amount"]]
    renamed = session.write("control.update", document, control_id=weight, name="Copy sway")
    require(renamed["control"]["name"] == "Copy sway", f"rename: {renamed['control']}")
    original = rig_record(session, document, ids["Body"])["Arm"]["controls"]
    names = [item["name"] for item in original]
    require(names == ["Wave", "Sway amount"], f"the original controls changed: {names}")
    objects = {name: item["object_id"] for name, item in copied.items()}
    return {"root": root, "arm": arm_copy["object_id"], "objects": objects}, [
        f"object.duplicate subtree: {len(copied)} objects, control_map of {len(pairs)} controls",
        "control.update renamed the copy's weight control; the original keeps 'Sway amount'",
    ]


def rig(session: Session, document: str, parts: dict, columns: dict) -> tuple[dict, list[str]]:
    """Step 2: hierarchy, hooks, handle, pivot, an offset layer and published controls."""
    ids = {name: column["object_id"] for name, column in columns.items()}
    proved = build_hierarchy(session, document, parts, columns)
    controls = publish_controls(session, document, ids["Arm"])
    arm = rig_record(session, document, ids["Body"])["Arm"]
    published = [(item["name"], item["resolved"]) for item in arm["controls"]]
    require(published == [("Wave", True), ("Sway amount", True)], f"controls {published}")
    proved.append("offset layer Sway on the arm; controls Wave and Sway amount published")
    duplicate, more = duplicate_rig(session, document, ids, controls)
    return {"ids": ids, **controls, "copy": duplicate}, proved + more


def line(anchors: tuple[float, ...]) -> list[dict[str, float]]:
    """A straight path along y = 0, each off-curve point halfway along its span."""
    points = [{"x": anchors[0], "y": 0.0}]
    for start, end in zip(anchors, anchors[1:], strict=False):
        points += [{"x": (start + end) / 2, "y": 0.0}, {"x": end, "y": 0.0}]
    return points


def path_offsets(session: Session, document: str, object_id: str) -> list[float]:
    frames = sorted(PATH_KEYS)
    samples = session.pinned("rig.evaluate", document, object_ids=[object_id], frames=frames)
    return [sample["placement"]["dx_inch"] for sample in samples["samples"]]


def expected_offsets(anchors: tuple[float, ...], percents: dict[int, float]) -> list[float]:
    length = anchors[-1] - anchors[0]
    return [anchors[0] + length * percents[frame] / 100 for frame in sorted(percents)]


def ride_path(session: Session, document: str, copy: dict) -> list[str]:
    """The duplicate follows a motion path; moving a control point keeps its keys' places."""
    geometry = {"unit": "inch", **PRECISION}
    path = session.write(
        "motion_path.create", document, name="Track", control_points=line(TRACK), **geometry
    )["path_id"]
    keys(session, document, copy["root"], "path_position", PATH_KEYS)
    session.write(
        "object.path.attach",
        document,
        object_id=copy["root"],
        path_id=path,
        aim=False,
        position_policy="use_path_percentage",
        update_position_keys=False,
    )
    before = path_offsets(session, document, copy["root"])
    wanted = expected_offsets(TRACK, PATH_KEYS)
    require(all(abs(a - b) <= 1e-4 for a, b in zip(before, wanted, strict=True)), f"{before}")
    updated = session.write(
        "motion_path.update",
        document,
        path_id=path,
        sharing="all_attached",
        percentage_keys="follow_control_points",
        control_points=line(TRACK_EDITED),
        **geometry,
    )
    rewritten = updated["percentage_keys_rewritten"]
    require(len(rewritten) == 1, f"percentage keys rewritten: {rewritten}")
    after = path_offsets(session, document, copy["root"])
    wanted = expected_offsets(TRACK_EDITED, PATH_KEYS_FOLLOWED)
    require(all(abs(a - b) <= 1e-3 for a, b in zip(after, wanted, strict=True)), f"{after}")
    copy["path_id"] = path
    return [
        "the duplicate rides a motion path (path_position keys 0, 25, 50, 100 %)",
        f"motion_path.update percentage_keys follow_control_points rewrote "
        f"{rewritten[0]['keys_rewritten']} keys; placements {[round(v, 4) for v in after]}",
    ]


def joints(session: Session, document: str, columns: dict, frame: int) -> dict[str, Point]:
    skeleton = session.pinned(
        "rig.skeleton.inspect", document, column_id=columns["Shin"]["column_id"], frame=frame
    )
    by_column = {bone["column_id"]: bone["joint_stage"] for bone in skeleton["bones"]}
    return {
        name: (
            by_column[columns[name]["column_id"]]["x"],
            by_column[columns[name]["column_id"]]["y"],
        )
        for name in ("Thigh", "Shin", "Foot")
    }


def rotated(center: Point, point: Point, degrees: float) -> Point:
    radians = math.radians(degrees)
    dx, dy = point[0] - center[0], point[1] - center[1]
    return (
        center[0] + dx * math.cos(radians) - dy * math.sin(radians),
        center[1] + dx * math.sin(radians) + dy * math.cos(radians),
    )


IK_FRAME = 6


def pin_and_solve(session: Session, document: str, columns: dict) -> tuple[dict, list[str]]:
    """Step 3: pin the foot at frame 0, bend the knee, pose the leg by IK from a dry run."""
    pinned = session.write(
        "rig.pin.set",
        document,
        column_id=columns["Foot"]["column_id"],
        frame=0,
        new_key_interpolation="linear",
    )
    require(pinned["placement_captured"] and pinned["ik_enabled"], f"pin: {pinned}")
    keys(session, document, columns["Shin"]["object_id"], "rotation", {0: 0, IK_FRAME: 30})
    before = joints(session, document, columns, IK_FRAME)
    target = rotated(before["Foot"], before["Shin"], 20)
    request = {
        "effector_column_id": columns["Shin"]["column_id"],
        "frame": IK_FRAME,
        "target": {"x": target[0], "y": target[1]},
        "grab_point": {"kind": "handle"},
        "max_drags": 8,
        "max_residual_inch": 0.01,
        "new_key_interpolation": "linear",
    }
    plan = session.dry_run("rig.ik.apply", document, **request)
    require(plan["dry_run"] and plan["converged"], f"IK plan: {plan}")
    applied = session.write("rig.ik.apply", document, **request, plan_digest=plan["plan_digest"])
    require(applied["joints"] == plan["joints"], "the applied joints differ from the plan's")
    after = joints(session, document, columns, IK_FRAME)
    knee = math.dist(after["Shin"], target)
    ankle = math.dist(after["Foot"], before["Foot"])
    require(knee <= 0.01 and ankle <= 1e-6, f"IK: knee {knee} from target, ankle moved {ankle}")
    root = rig_record(session, document, columns["Body"]["object_id"])["Body"]
    require(root["status"] == "ik", f"the body's status is {root['status']}")
    return {"ankle": before["Foot"], "knee_target": target}, [
        "rig.pin.set foot at frame 0: placement captured, IK on",
        f"rig.ik.apply dry run converged; applied with its plan_digest; knee {knee:.4f} in "
        "from the target, ankle unmoved",
    ]


def fx_of_column(session: Session, document: str, column: str) -> str:
    graph = session.read("fx.graph", {"document_id": document})
    return next(node["fx_id"] for node in graph["effects"] if node.get("column_id") == column)


def set_envelope(session: Session, document: str, stack: str, mirrored: bool) -> None:
    """The stack's layer a moves its envelope by DEFORM_SHIFT in x, or mirrors it (a fold)."""
    for index, (x, y) in enumerate(ENVELOPE, start=1):
        value = [-x, y] if mirrored else [x + DEFORM_SHIFT, y]
        session.write(
            "fx.parameter.set", document, fx_id=stack, parameter=f"a_point{index}", value=value
        )


def deformer_chain(session: Session, document: str, column: str) -> dict[str, Any]:
    params = {"column_id": column, "frames": [0, FRAMES - 1]}
    return session.pinned("deformer.chain.inspect", document, **params)


def build_stack(session: Session, document: str, column: str) -> tuple[str, list[str]]:
    """A Deformer Stack on the arm column, Deform Strokes on, with a painted weight grid."""
    source = fx_of_column(session, document, column)
    stack = session.write("fx.create", document, type="STD_deformerStackFx")["fx_id"]
    session.write("fx.parameter.set", document, fx_id=stack, parameter="deformStrokes", value=True)
    set_envelope(session, document, stack, mirrored=False)
    session.write("fx.connect", document, fx_id=stack, port="Source", source_fx_id=source)
    session.write("fx.terminal.set", document, fx_id=source, enabled=False)
    session.write("fx.terminal.set", document, fx_id=stack, enabled=True)
    chain = deformer_chain(session, document, column)
    modes = [(row["mode"], row["reason"]) for row in chain["render_modes"]]
    require([link["fx_id"] for link in chain["chain"]] == [stack], f"chain {chain['chain']}")
    require(modes == [("live_vector", "qualified")] * 2, f"render modes {modes}")
    rect = {"kind": "inch", "x0": -0.1, "y0": -0.4, "x1": 0.1, "y1": 0.05}
    grid = {"kind": "grid", "width": 2, "height": 1, "rect": rect, "values": [255, 0]}
    session.write("deformer.weights.set", document, fx_id=stack, layer="a", grid=grid)
    weights = session.pinned("deformer.weights.get", document, fx_id=stack, layer="a")["weights"]
    require(weights["values"] == [255, 0], f"weights read back {weights}")
    return stack, [
        "Deformer Stack chained to the arm by fx.*; deformer.chain.inspect: live_vector",
        "deformer.weights.set grid read back by deformer.weights.get",
    ]


def bake_arguments(column: str) -> dict[str, Any]:
    return {
        "column_id": column,
        "start_row": 0,
        "end_row": FRAMES - 1,
        "exposure_policy": "first_row_per_drawing",
        "output": {"kind": "new_drawings", "first_number": BAKED_NUMBER},
        "fx_policy": "disable_baked_deformers",
        "fold_policy": "reject",
    }


def deform(session: Session, document: str, parts: dict, columns: dict) -> tuple[dict, list]:
    """Step 4: deform the arm, refuse a folded bake, then bake from the dry run's plan."""
    column = columns["Arm"]["column_id"]
    stack, proved = build_stack(session, document, column)
    set_envelope(session, document, stack, mirrored=True)
    error = session.refuse(
        "deformer.bake", document, "unsupported_geometry", **bake_arguments(column)
    )
    require(error["details"].get("reason") == "folded", f"fold refusal {error}")
    set_envelope(session, document, stack, mirrored=False)
    plan = session.dry_run("deformer.bake", document, **bake_arguments(column))
    require(plan["losses"] == [] and plan["disabled_fx"] == [stack], f"bake plan {plan}")
    baked = session.write(
        "deformer.bake", document, **bake_arguments(column), plan_digest=plan["plan_digest"]
    )
    require(baked["drawings"] == plan["drawings"], "the bake differs from its plan")
    chain = deformer_chain(session, document, column)
    numbers = [row["drawing_id"]["number"] for row in chain["render_modes"]]
    require([link["enabled"] for link in chain["chain"]] == [False], "the stack is still on")
    require(numbers == [BAKED_NUMBER] * 2, f"the arm shows drawings {numbers}")
    level = parts["Arm"]["level_id"]
    source, result = (
        session.read(
            "vector.inspect", {"document_id": document, "level_id": level, "drawing_id": number}
        )["strokes"][0]["points"]
        for number in (FIRST, drawing(BAKED_NUMBER))
    )
    moved = [b["x"] - a["x"] for a, b in zip(source, result, strict=True)]
    require(max(moved) > 0, f"the baked arm did not move: {moved}")
    proved += [
        "deformer.bake with the stack folded: unsupported_geometry, reason folded, revision kept",
        f"deformer.bake dry run then commit with plan_digest: drawing {BAKED_NUMBER}, stack off",
    ]
    return {"stack": stack, "digest": baked["drawings"][0]["content_digest"]}, proved


def channel_value(session: Session, document: str, object_id: str, frame: float) -> float:
    return session.read(
        "animation.sample",
        {
            "document_id": document,
            "object_id": object_id,
            "channel": "rotation",
            "unit": "degree",
            "frames": [frame],
        },
    )["values"][0]["value"]


def capture_poses(session: Session, document: str, ids: dict) -> dict[str, str]:
    """Each pose keyed at a scratch frame, captured against the base, then its keys removed."""
    session.write("pose.base.set", document, object_ids=[ids["Arm"], ids["Thigh"]], frame=0)
    base = {name: channel_value(session, document, ids[name], 0) for name in ("Arm", "Thigh")}
    poses = {}
    for offset, (name, entries) in enumerate(POSES.items()):
        frame = SCRATCH_FRAME + offset
        for part in ("Arm", "Thigh"):
            value = base[part] + entries.get(part, 0.0)
            keys(session, document, ids[part], "rotation", {frame: value})
        captured = session.write("pose.capture", document, name=name, frame=frame)["pose"]
        found = {(row["object_id"], row["channel"]): row["offset"] for row in captured["entries"]}
        wanted = {(ids[part], "rot"): value for part, value in entries.items()}
        require(found == wanted, f"pose {name}: {found}")
        poses[name] = captured["pose_id"]
    scratch = [SCRATCH_FRAME + offset for offset in range(len(POSES))]
    for part in ("Arm", "Thigh"):
        session.write(
            "animation.delete_keys",
            document,
            object_id=ids[part],
            channel="rotation",
            unit="degree",
            frames=scratch,
        )
    return poses


def interpolate(keyed: dict[int, float], frame: float) -> float:
    """Linear keys, held before the first and after the last (0 with no keys)."""
    if not keyed:
        return 0.0
    points = sorted(keyed.items())
    if frame <= points[0][0]:
        return points[0][1]
    for (a, va), (b, vb) in zip(points, points[1:], strict=False):
        if frame <= b:
            return va + (vb - va) * (frame - a) / (b - a)
    return points[-1][1]


def expected_arm_keys() -> dict[int, float]:
    """The arm's keys after the four applies: each key is current + offset (weight 1)."""
    keyed: dict[int, float] = {}
    for frame, entries in zip(POSE_FRAMES, POSES.values(), strict=True):
        if "Arm" in entries:
            keyed[frame] = interpolate(keyed, frame) + entries["Arm"]
    return keyed


def apply_poses(session: Session, document: str, ids: dict, poses: dict) -> list[str]:
    for frame, name in zip(POSE_FRAMES, POSES, strict=True):
        applied = session.write(
            "pose.apply",
            document,
            pose_id=poses[name],
            frame=frame,
            weight=1,
            mode={"kind": "keys", "new_key_interpolation": "linear"},
        )
        for row in applied["written"]:
            part = "Arm" if row["object_id"] == ids["Arm"] else "Thigh"
            change = row["after"] - row["before"]
            require(abs(change - POSES[name][part]) < 1e-9, f"pose {name} wrote {row}")
    expected = expected_arm_keys()
    for frame in range(FRAMES):
        value = channel_value(session, document, ids["Arm"], frame)
        require(abs(value - interpolate(expected, frame)) < 1e-9, f"arm at {frame}: {value}")
    return [
        f"pose.base.set, pose.capture of {len(POSES)} poses, pose.apply at frames {POSE_FRAMES}",
        f"arm rotation keys {expected} sample as computed at every frame",
    ]


def retarget(session: Session, document: str, ids: dict, copy: dict) -> list[str]:
    """Copy the arm's posed rotation onto the duplicate's arm."""
    rigs = {"source_root_id": ids["Body"], "target_root_id": copy["root"]}
    proposal = session.pinned("retarget.propose", document, **rigs)
    pairs = {item["source_object_id"]: item["target_object_id"] for item in proposal["pairs"]}
    require(pairs.get(ids["Arm"]) == copy["arm"], f"retarget pairs {proposal['pairs']}")
    applied = session.write(
        "retarget.apply",
        document,
        **rigs,
        mapping_digest=proposal["mapping_digest"],
        pairs=[{"source_object_id": ids["Arm"], "target_object_id": copy["arm"]}],
        channels=["rotation"],
        value_mode="absolute",
        key_mode="replace",
    )
    require(applied["curves_written"] == 1, f"retarget wrote {applied}")
    for frame in range(FRAMES):
        source = channel_value(session, document, ids["Arm"], frame)
        target = channel_value(session, document, copy["arm"], frame)
        require(abs(source - target) < 1e-9, f"retargeted arm at {frame}: {target} != {source}")
    skipped = sorted({(row["channel"], row["reason"]) for row in applied["skipped_curves"]})
    return [
        f"retarget.propose paired {len(pairs)} parts; retarget.apply copied the arm's rotation "
        f"onto the duplicate ({applied['keys_written']} keys); reported uncopied {skipped}",
    ]


def poses(session: Session, document: str, built: dict) -> tuple[dict, list[str]]:
    """Step 5: four poses at four keys, then a retarget onto the duplicate."""
    ids, copy = built["ids"], built["copy"]
    captured = capture_poses(session, document, ids)
    proved = apply_poses(session, document, ids, captured)
    proved += retarget(session, document, ids, copy)
    return captured, proved


def expression_keys(text: str) -> list[dict[str, Any]]:
    return [
        {"frame": 0, "interpolation": "expression", "expression": {"text": text, "unit": "degree"}},
        {"frame": 24, "value": 0, "interpolation": "linear"},
    ]


def expression(session: Session, document: str, built: dict) -> list[str]:
    """Step 6: the duplicate's shin rotation follows the arm's rotation by an expression."""
    shin = built["copy"]["objects"]["Shin"]
    arm = built["ids"]["Arm"]
    length = session.refuse(
        "animation.set_keys",
        document,
        "unsupported_reference",
        object_id=shin,
        channel="rotation",
        unit="degree",
        keys=expression_keys("$arm.x"),
        bindings=[{"name": "arm", "object_id": arm}],
    )
    require(length["details"].get("reason") == "preference_dependent_unit", f"{length}")
    written = session.write(
        "animation.set_keys",
        document,
        object_id=shin,
        channel="rotation",
        unit="degree",
        keys=expression_keys(EXPRESSION_TEXT),
        bindings=[{"name": "arm", "object_id": arm}],
    )
    reference = written["keys"][0]["expression"]["references"][0]
    require(reference["object_id"] == arm, f"expression reference {reference}")
    expected = expected_arm_keys()
    for quarter in range(FRAMES * 4):
        frame = quarter / 4
        value = channel_value(session, document, shin, frame)
        wanted = interpolate(expected, frame) / 4
        require(abs(value - wanted) < 1e-6, f"expression at {frame}: {value}, wanted {wanted}")
    return [
        "a length reference ($arm.x) refused unsupported_reference (D-W6S-2)",
        f"the duplicate's shin rotation = {EXPRESSION_TEXT!r}, sampled as computed at every "
        "quarter frame",
    ]


CAPE = (200, 60, 160, 255)
CAPE_DPI = 64.0
CAPE_BONES = [("Root", -1, (0.0, 0.2)), ("Mid", 0, (0.0, 0.0)), ("Tip", 1, (0.0, -0.2))]
MESH_OPTIONS = {"edge_length_inch": 0.05, "margin_px": 2, "max_vertices": 1000}


def cape_column(session: Session, document: str, body: str) -> str:
    """An RGBA cape (a 16 by 40 pixel bar at 64 DPI) hung on the body, on every frame."""
    level = session.write("level.create", document, name="Cape", format="rgba8")["level_id"]
    target = {"level_id": level, "drawing_id": FIRST}
    session.write(
        "drawing.create", document, **target, format="rgba8", width=32, height=48, dpi=CAPE_DPI
    )
    bar = {
        "kind": "area",
        "mask": {"kind": "rect", "rect": {"x": 8, "y": 4, "width": 16, "height": 40}},
    }
    session.write(
        "raster.fill",
        document,
        **target,
        sharing="all_exposures",
        coordinate_space="raster_pixels_lower_left",
        mode=bar,
        toonz_raster=None,
        rgba8={"color": rgba_dict(CAPE), "fill_depth": 0, "empty_only": False},
    )
    column = session.write("column.create", document, name="Cape")
    session.write(
        "column.expose",
        document,
        column_id=column["column_id"],
        **target,
        start_frame=0,
        length=FRAMES,
    )
    parent(session, document, column["object_id"], body)
    keys(session, document, column["object_id"], "x", {0: -0.2})
    keys(session, document, column["object_id"], "y", {0: 0.3})
    return column["column_id"]


def plastic(session: Session, document: str, columns: dict) -> tuple[dict, list[str]]:
    """Step 4b: a Plastic mesh and skeleton on the cape, beside the arm's deformer."""
    cape = cape_column(session, document, columns["Body"]["object_id"])
    created = session.write(
        "plastic.mesh.create", document, column_id=cape, name="Cape_mesh", **MESH_OPTIONS
    )
    require(
        created["source_kind"] == "raster" and created["texture_column_id"] == cape, f"{created}"
    )
    mesh = created["mesh_column_id"]
    vertices = [
        {"name": name, "parent": up, "position": {"x": x, "y": y}}
        for name, up, (x, y) in CAPE_BONES
    ]
    session.write(
        "plastic.skeleton.create", document, column_id=mesh, skeleton_id=1, vertices=vertices
    )
    inspected = session.pinned("plastic.skeleton.inspect", document, column_id=mesh, frame=0)
    names = [vertex["name"] for vertex in inspected["skeletons"][0]["vertices"]]
    require(names == [name for name, _up, _at in CAPE_BONES], f"cape skeleton {names}")
    meshes = session.pinned(
        "plastic.mesh.inspect", document, level_id=created["mesh_level_id"], drawing_id=FIRST
    )["meshes"]
    count = sum(len(item["vertices"]) for item in meshes)
    return {"mesh_column": mesh, "mesh_level": created["mesh_level_id"]}, [
        f"plastic.mesh.create on the raster cape: {count} vertices; the mesh column wired above it",
        f"plastic.skeleton.create: skeleton 1 {names} read back by plastic.skeleton.inspect",
    ]
