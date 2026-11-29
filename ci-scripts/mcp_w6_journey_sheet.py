"""The sheet steps of the W6 journey: nest, remap, track, and the five named refusals.

A small rig (a mast pegbar, a pole and a cloth whose rotation is an expression on the pole's)
is built inside a nested sheet with the `sheet_path`-scoped tools only, used twice with
different timing, cloned, and the source deleted. One instance column is remapped to a loop. A
textured block on a raster level is tracked into a hook that a marker hangs on. The refusals run
on the reopened document: an expression cycle, unmatched morphs, an unsupported retarget, and
two untargeted retimes (a locked track, a remapped column).
"""

from __future__ import annotations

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
)
from mcp_w6_journey_rig import EXPRESSION_TEXT, expression_keys, interpolate

EMPTY = {"kind": "empty", "camera": "match_parent"}
FLAG_FRAMES = 6
POLE_KEYS = {0: 0.0, 5: 50.0}
CLOTH_TEXT = "$pole.rot * 2"
INSTANCE_PLACES = {"Flag": (-0.5, -1.2), "Flag loop": (0.5, -1.2)}
LOOP_REMAP = {"kind": "preset", "preset": "loop", "start_row": 0, "length": 3}
BODY_HOLD = {"kind": "preset", "preset": "hold", "row": 0, "length": FRAMES, "source_row": 0}
RAW_FRAMES = [row % FLAG_FRAMES for row in range(FRAMES)]
REMAPPED_FRAMES = [row % 3 for row in range(FRAMES)]
# Tracking: a textured 8-pixel block on a 64-pixel RGBA level at 64 DPI, one step per drawing.
TARGET_SIZE, TARGET_DPI, BLOCK = 64, 64.0, 8
TARGET_STEP, TARGET_CORNER = (3, 2), (20, 24)
TRACKED_DRAWINGS = 6
TARGET_PLACE = (1.2, 1.2)
MARKER = (220, 40, 40, 255)


def scoped(path: list[dict[str, str]]) -> dict[str, Any]:
    return {"sheet_path": path}


def scoped_column(
    session: Session, document: str, path: list, name: str, level: str
) -> dict[str, str]:
    column = session.write("column.create", document, name=name, **scoped(path))
    session.write(
        "column.expose",
        document,
        column_id=column["column_id"],
        level_id=level,
        drawing_id=FIRST,
        start_frame=0,
        length=FLAG_FRAMES,
        **scoped(path),
    )
    return {"column_id": column["column_id"], "object_id": column["object_id"]}


def scoped_keys(
    session: Session, document: str, path: list, object_id: str, channel: str, **extra: Any
) -> None:
    unit = "degree" if channel == "rotation" else "inch"
    session.write(
        "animation.set_keys",
        document,
        object_id=object_id,
        channel=channel,
        unit=unit,
        **scoped(path),
        **extra,
    )


def linear(values: dict[int, float]) -> list[dict[str, Any]]:
    return [{"frame": f, "value": v, "interpolation": "linear"} for f, v in values.items()]


def build_flag(session: Session, document: str, parts: dict, position: int) -> dict[str, Any]:
    """The definition and its rig, made only with sheet_path-scoped tools."""
    created = session.write(
        "subxsheet.create",
        document,
        name="Flag",
        source=EMPTY,
        column_position=position,
        start_row=0,
    )
    level = created["definition"]["level_id"]
    session.write("column.update", document, column_id=created["instance_column_id"], name="Flag")
    path = [{"column_id": created["instance_column_id"], "level_id": level}]
    mast = session.write("object.create", document, name="Mast", kind="pegbar", **scoped(path))[
        "object_id"
    ]
    pole = scoped_column(session, document, path, "Pole", parts["Thigh"]["level_id"])
    cloth = scoped_column(session, document, path, "Cloth", parts["Foot"]["level_id"])
    for child, above in ((pole["object_id"], mast), (cloth["object_id"], pole["object_id"])):
        session.write(
            "object.parent",
            document,
            object_id=child,
            parent_id=above,
            placement_policy="preserve_local",
            **scoped(path),
        )
    scoped_keys(session, document, path, cloth["object_id"], "y", keys=linear({0: -0.35}))
    scoped_keys(session, document, path, pole["object_id"], "rotation", keys=linear(POLE_KEYS))
    scoped_keys(
        session,
        document,
        path,
        cloth["object_id"],
        "rotation",
        keys=expression_keys(CLOTH_TEXT),
        bindings=[{"name": "pole", "object_id": pole["object_id"]}],
    )
    return {
        "level_id": level,
        "instance": created["instance_column_id"],
        "path": path,
        "pole": pole["object_id"],
        "cloth": cloth["object_id"],
    }


def rotation(session: Session, document: str, object_id: str, frames: list, **extra: Any) -> list:
    values = session.read(
        "animation.sample",
        {
            "document_id": document,
            "object_id": object_id,
            "channel": "rotation",
            "unit": "degree",
            "frames": frames,
            **extra,
        },
    )["values"]
    return [row["value"] for row in values]


QUARTERS = [quarter / 4 for quarter in range(FLAG_FRAMES * 4)]


def require_cloth(session: Session, document: str, cloth: str, path: list, label: str) -> None:
    """The cloth's expression samples as twice the pole's keys at every quarter frame."""
    values = rotation(session, document, cloth, QUARTERS, **scoped(path))
    for frame, value in zip(QUARTERS, values, strict=True):
        wanted = 2 * interpolate(POLE_KEYS, frame)
        require(abs(value - wanted) < 1e-6, f"{label} cloth at {frame}: {value}, wanted {wanted}")


def instance(
    session: Session, document: str, level: str, target: dict, timing: dict, **extra: Any
) -> dict[str, Any]:
    return session.write(
        "subxsheet.instance.set",
        document,
        level_id=level,
        target=target,
        start_row=0,
        length=FRAMES,
        timing=timing,
        **extra,
    )


def place_instances(session: Session, document: str, columns: dict[str, str]) -> None:
    summary = session.read("scene.summary", {"document_id": document})
    objects = {row["column_id"]: row["object_id"] for row in summary["columns"]}
    for name, (x, y) in INSTANCE_PLACES.items():
        for channel, value in (("x", x), ("y", y)):
            session.write(
                "animation.set_keys",
                document,
                object_id=objects[columns[name]],
                channel=channel,
                unit="inch",
                keys=linear({0: value}),
            )


def nest(session: Session, document: str, parts: dict, position: int) -> tuple[dict, list[str]]:
    """Step 7: a rig inside a definition, used twice, cloned, the source deleted."""
    flag = build_flag(session, document, parts, position)
    require_cloth(session, document, flag["cloth"], flag["path"], "the definition's")
    existing = {"kind": "existing_column", "column_id": flag["instance"]}
    once = instance(
        session, document, flag["level_id"], existing, {"mode": "play_once", "start_frame": 0}
    )
    modes = [(segment["mode"], segment["length"]) for segment in once["segments"]]
    require(modes == [("play", FLAG_FRAMES), ("hold", FRAMES - FLAG_FRAMES)], f"once {modes}")
    target = {"kind": "new_column", "column_position": position + 1, "name": "Flag loop"}
    loop = instance(session, document, flag["level_id"], target, {"mode": "loop", "start_frame": 0})
    columns = {"Flag": flag["instance"], "Flag loop": loop["column_id"]}
    place_instances(session, document, columns)
    inspected = session.pinned("subxsheet.inspect", document, level_id=flag["level_id"])
    require(inspected["definition"]["instance_columns"] == 2, f"instances {inspected}")
    clone = session.write(
        "subxsheet.clone",
        document,
        level_id=flag["level_id"],
        name="Flag copy",
        nested_policy="share",
        retarget={"column_id": columns["Flag loop"]},
    )
    require(clone["independent"] and clone["grammar_rebound_curves"] > 0, f"clone {clone}")
    copy = clone["definition"]["level_id"]
    instance(
        session, document, copy, existing, {"mode": "play_once", "start_frame": 0}, overwrite=True
    )
    session.write("subxsheet.delete", document, level_id=flag["level_id"])
    objects = {pair["from"]: pair["to"] for pair in clone["object_map"]}
    path = [{"column_id": columns["Flag"], "level_id": copy}]
    require_cloth(session, document, objects[flag["cloth"]], path, "the clone's")
    copied = session.pinned("subxsheet.inspect", document, level_id=copy)["definition"]
    require(copied["instance_columns"] == 2, f"clone instances {copied}")
    facts = {"level_id": copy, "columns": columns, "cloth": objects[flag["cloth"]]}
    return facts, [
        "subxsheet.create, then object.create, column.create, column.expose, object.parent and "
        "animation.set_keys with sheet_path build the Flag rig; its cloth = "
        f"{CLOTH_TEXT!r} samples as computed",
        "used twice: play_once (play 6, hold 6) and loop over 12 rows",
        f"subxsheet.clone rebound {clone['grammar_rebound_curves']} curves; the source deleted, "
        "the clone's expression samples as computed at every quarter frame",
    ]


def cells(session: Session, document: str, column: str, evaluation: str) -> list:
    read = {"document_id": document, "column_id": column, "start_frame": 0, "length": FRAMES}
    result = session.read("column.cells", {**read, "evaluation": evaluation})
    return [cell.get("subxsheet_frame") for cell in result["cells"]]


def remap(session: Session, document: str, column: str, body: str) -> list[str]:
    """Step 8: remap the loop instance column to a three-frame loop; raw cells stay. The
    body's level column holds its drawing 1 under a hold remap, which renders the same."""
    result = session.write("column.remap.set", document, column_id=column, remap=LOOP_REMAP)
    require(result["raw_cells_changed"] == 0 and result["remap_active"], f"remap {result}")
    held = session.write("column.remap.set", document, column_id=body, remap=BODY_HOLD)
    require(held["remap_active"] and held["rows_showing_empty"] == [], f"body remap {held}")
    raw, shown = (
        cells(session, document, column, "raw"),
        cells(session, document, column, "remapped"),
    )
    require(raw == RAW_FRAMES, f"raw cells {raw}")
    require(shown == REMAPPED_FRAMES, f"remapped cells {shown}")
    return [
        f"column.remap.set loop: raw child frames {raw}, remapped {shown}",
        "column.remap.set hold on the Body level column (drawing 1 on every row)",
    ]


def block_pixels() -> list[dict[str, int]]:
    """A textured block, so each offset matches only once."""
    return [
        {"r": 40 + 25 * x, "g": 230 - 25 * y, "b": (x * y * 37) % 256, "a": 255}
        for y in range(BLOCK)
        for x in range(BLOCK)
    ]


def corner(number: int) -> Point:
    step = number - 1
    return TARGET_CORNER[0] + TARGET_STEP[0] * step, TARGET_CORNER[1] + TARGET_STEP[1] * step


def block_center_inch(number: int) -> Point:
    """The block's centre in drawing number's raster as a hook position: inches from centre."""
    x, y = corner(number)
    half = TARGET_SIZE / 2
    return (x + BLOCK / 2 - half) / TARGET_DPI, (y + BLOCK / 2 - half) / TARGET_DPI


def target_level(session: Session, document: str) -> str:
    level = session.write("level.create", document, name="Target", format="rgba8")["level_id"]
    for number in range(1, TRACKED_DRAWINGS + 1):
        target = {"level_id": level, "drawing_id": drawing(number)}
        session.write(
            "drawing.create",
            document,
            **target,
            format="rgba8",
            width=TARGET_SIZE,
            height=TARGET_SIZE,
            dpi=TARGET_DPI,
        )
        x, y = corner(number)
        session.write(
            "raster.patch",
            document,
            **target,
            coordinate_space="raster_pixels_lower_left",
            x=int(x),
            y=int(y),
            width=BLOCK,
            height=BLOCK,
            sharing="all_exposures",
            pixels=block_pixels(),
        )
    return level


def marker_level(session: Session, document: str) -> str:
    """A vector level whose drawing 1 is a red filled square at its origin."""
    level = session.write("level.create", document, name="Marker", format="vector")["level_id"]
    session.write("drawing.create", document, level_id=level, drawing_id=FIRST, format="vector")
    style = session.write(
        "palette.create_style",
        document,
        level_id=level,
        name="marker",
        color=dict(zip("rgba", MARKER, strict=True)),
    )["style_id"]
    half = native(0.05)
    corners = [(-1, -1), (0, -1), (1, -1), (1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1)]
    edit = {
        "action": "add",
        "style_id": style,
        "closed": True,
        "points": [{"x": dx * half, "y": dy * half, "thickness": 0.5} for dx, dy in corners],
    }
    target = {
        "level_id": level,
        "drawing_id": FIRST,
        "coordinate_space": "drawing_native",
        "sharing": "all_exposures",
    }
    session.write("vector.edit", document, **target, edits=[edit])
    session.write("vector.fill", document, **target, x=0, y=0, style_id=style)
    return level


def column_rows(session: Session, document: str, name: str, level: str, numbers: list) -> dict:
    column = session.write("column.create", document, name=name)
    runs = [{"level_id": level, "drawing_id": drawing(n), "length": 1} for n in numbers]
    session.write(
        "cells.set",
        document,
        columns=[{"column_id": column["column_id"], "start_frame": 0, "runs": runs}],
        overwrite=True,
    )
    return {"column_id": column["column_id"], "object_id": column["object_id"]}


def track_rows(session: Session, document: str, level: str, column: str) -> dict[str, Any]:
    """Analyse the tracked rows as a job; return its ended status and result rows."""
    job = session.write(
        "tracker.analyze",
        document,
        level_id=level,
        column_id=column,
        start_row=0,
        end_row=TRACKED_DRAWINGS - 1,
        threshold=0.2,
        sensitivity=10,
    )
    ended = session.wait(job["job_id"])
    require(ended["status"] == "completed", f"tracker job {ended}")
    rows: list[dict[str, Any]] = []
    offset: int | None = 0
    while offset is not None:
        page = session.read("job.result", {"job_id": job["job_id"], "offset": offset, "limit": 256})
        rows += page["rows"]
        offset = page["next_offset"]
    return {"ended": ended, "rows": rows}


def track(session: Session, document: str) -> tuple[dict, list[str]]:
    """Step 9: track the block into hook 1 and hang a marker on that hook."""
    level = target_level(session, document)
    numbers = list(range(1, TRACKED_DRAWINGS + 1))
    numbers += [TRACKED_DRAWINGS] * (FRAMES - TRACKED_DRAWINGS)
    target = column_rows(session, document, "Target", level, numbers)
    for channel, value in zip(("x", "y"), TARGET_PLACE, strict=True):
        session.write(
            "animation.set_keys",
            document,
            object_id=target["object_id"],
            channel=channel,
            unit="inch",
            keys=linear({0: value}),
        )
    first = block_center_inch(1)
    session.write(
        "hook.set",
        document,
        level_id=level,
        hook_number=1,
        unit="inch",
        positions=[{"drawing_id": FIRST, "a": {"x": first[0], "y": first[1]}}],
        **PRECISION,
    )
    region = [{"hook_number": 1, "width_inch": 0.25, "height_inch": 0.25}]
    session.write("tracker.regions.set", document, level_id=level, regions=region)
    tracked = track_rows(session, document, level, target["column_id"])
    rows = sorted(row["row"] for row in tracked["rows"] if row["state"] == "tracked")
    require(rows == list(range(1, TRACKED_DRAWINGS)), f"tracked rows {tracked['rows']}")
    applied = session.write(
        "tracker.apply",
        document,
        job_id=tracked["ended"]["job_id"],
        source_digest=tracked["ended"]["tracking"]["source_digest"],
        selections=[{"hook_number": 1, "rows": rows}],
    )
    numbers_keyed = sorted(key["drawing_id"]["number"] for key in applied["hooks"][0]["keys"])
    require(numbers_keyed == list(range(2, TRACKED_DRAWINGS + 1)), f"keys {numbers_keyed}")
    marker = column_rows(session, document, "Marker", marker_level(session, document), [1] * FRAMES)
    session.write(
        "object.parent",
        document,
        object_id=marker["object_id"],
        parent_id=target["object_id"],
        placement_policy="preserve_local",
        parent_handle={"kind": "hook", "hook_number": 1},
    )
    positions = {
        row["row"]: (row["position"]["x"], row["position"]["y"]) for row in tracked["rows"]
    }
    return {"positions": positions}, [
        f"tracker.regions.set, tracker.analyze job tracked rows {rows}, tracker.apply keyed hook 1 "
        f"on drawings {numbers_keyed}; a marker column hangs on that hook",
    ]


def marker_expectation(frame: int) -> Point:
    """Where the marker must render (stage inches): the target's place plus the block centre."""
    number = min(frame + 1, TRACKED_DRAWINGS)
    x, y = block_center_inch(number)
    return TARGET_PLACE[0] + x, TARGET_PLACE[1] + y


# ---------------------------------------------------------------- refusals on the reopened scene


def named(session: Session, document: str) -> dict[str, dict[str, str]]:
    """The reopened scene's columns and objects by name (the duplicate's by 'copy <name>')."""
    summary = session.read("scene.summary", {"document_id": document})
    found: dict[str, dict[str, str]] = {}
    for row in summary["columns"]:
        found.setdefault(
            row["name"], {"column_id": row["column_id"], "object_id": row["object_id"]}
        )
    root = next(row["object_id"] for row in summary["objects"] if row["name"] == "Body copy")
    page = session.pinned("rig.inspect", document, root_object_id=root)
    for item in page["objects"]:
        found[f"copy {item['name']}"] = {"object_id": item["object_id"]}
    levels = {row["name"]: row["level_id"] for row in summary["levels"]}
    found["levels"] = levels
    return found


def refuse_cycle(session: Session, document: str, scene: dict) -> str:
    error = session.refuse(
        "animation.set_keys",
        document,
        "cycle",
        object_id=scene["Arm"]["object_id"],
        channel="rotation",
        unit="degree",
        keys=expression_keys("$shin.rot + 1"),
        bindings=[{"name": "shin", "object_id": scene["copy Shin"]["object_id"]}],
    )
    path = [(step["object_id"], step["channel"]) for step in error["details"]["path"]]
    named_objects = {item[0] for item in path}
    wanted = {scene["Arm"]["object_id"], scene["copy Shin"]["object_id"]}
    require(path[0] == path[-1] and named_objects == wanted, f"cycle path {path}")
    return f"cycle: arm rotation on the duplicate's shin ({EXPRESSION_TEXT!r} on it), path {path}"


def morph_params(level: str, pairs: list[dict[str, int]]) -> dict[str, Any]:
    return {
        "level_id": level,
        "first_drawing_id": FIRST,
        "last_drawing_id": drawing(3),
        "coordinate_space": "drawing_native",
        "matching": {"manual_pairs": pairs, "zone_hints": [], "auto_match": False},
        "unmatched_policy": "omit",
    }


def generate(session: Session, document: str, review: dict, pairs: list) -> dict[str, Any]:
    level = review["level_id"]
    return {
        **morph_params(level, pairs),
        "sharing": "all_exposures",
        "review_digest": review["review_digest"],
        "curve": {"kind": "linear"},
        "targets": [{"drawing_id": drawing(2), "t": 0.5}],
        "on_existing": "reject",
        "geometry_policy": "native_pli_roundtrip",
    }


def refuse_morphs(session: Session, document: str, scene: dict) -> str:
    """A reviewed inbetween of the arm, then generation with conflicting manual pairs."""
    level = scene["levels"]["Arm"]
    reviewed = session.pinned("inbetween.review", document, **morph_params(level, []))
    pairs = [(row["first_index"], row["last_index"]) for row in reviewed["pairs"]]
    require(pairs == [(0, 0), (1, 1)], f"arm review pairs {pairs}")
    review = {"level_id": level, "review_digest": reviewed["review_digest"]}
    conflicting = [{"first_index": 0, "last_index": 0}, {"first_index": 1, "last_index": 0}]
    error = session.refuse(
        "inbetween.generate",
        document,
        "invalid_params",
        **generate(session, document, review, conflicting),
    )
    reasons = [row.get("reason") for row in error["details"].get("pairs", [])]
    require(reasons == ["conflict"], f"the conflicting pair is not listed: {error}")
    made = session.write("inbetween.generate", document, **generate(session, document, review, []))
    require(made["generated"][0]["created"], f"inbetween {made}")
    return (
        f"unmatched morphs: inbetween.generate with arm strokes {conflicting} refused "
        "invalid_params listing the conflict; the reviewed pairs generate drawing 2"
    )


def refuse_retarget(session: Session, document: str, scene: dict) -> str:
    """The duplicate's shin is an expression: a retarget onto it copies nothing and names it."""
    rigs = {
        "source_root_id": scene["Body"]["object_id"],
        "target_root_id": scene["copy Body copy"]["object_id"],
    }
    proposal = session.pinned("retarget.propose", document, **rigs)
    shin = scene["Shin"]["object_id"]
    reasons = {
        (row["object_id"], row["channel"]): row["reason"] for row in proposal["skipped_curves"]
    }
    require(
        reasons.get((shin, "rotation")) == "expression", f"skipped {proposal['skipped_curves']}"
    )
    before = session.revisions[document]
    applied = session.write(
        "retarget.apply",
        document,
        **rigs,
        mapping_digest=proposal["mapping_digest"],
        pairs=[{"source_object_id": shin, "target_object_id": scene["copy Shin"]["object_id"]}],
        channels=["rotation"],
        value_mode="absolute",
        key_mode="replace",
    )
    skipped = [(row["channel"], row["reason"]) for row in applied["skipped_curves"]]
    require(applied["curves_written"] == 0 and ("rotation", "expression") in skipped, f"{applied}")
    require(
        session.revisions[document] == before, "a retarget that copied nothing moved the revision"
    )
    return f"unsupported retarget: onto an expression curve, nothing copied, skipped {skipped}"


def retime(interval_row: int, rows: int) -> dict[str, Any]:
    return {
        "interval": {"start_row": interval_row, "length": 1},
        "operation": {"kind": "shift", "rows": rows},
        "tracks": {"kind": "all"},
        "curve_policy": {"kind": "exact_only"},
        "sound_policy": "shift_only",
        "annotation_policy": {
            "notes": "move_with_rows",
            "cell_marks": "move_with_rows",
            "tags": "move_with_rows",
        },
    }


def refuse_retimes(session: Session, document: str, scene: dict) -> str:
    """A locked track the retime does not exclude, and cells.retime on the remapped column."""
    foot = scene["Foot"]["column_id"]
    session.write("column.update", document, column_id=foot, locked=True)
    error = session.refuse("timeline.retime", document, "locked", **retime(2, 2))
    targets = [row["track"] for row in error["details"]["targets"]]
    require({"column_id": foot} in targets, f"locked targets {targets}")
    session.write("column.update", document, column_id=foot, locked=False)
    body = scene["Body"]["column_id"]
    error = session.refuse(
        "cells.retime",
        document,
        "unsupported_target",
        column_ids=[body],
        start_frame=4,
        length=2,
        operation={"kind": "step", "factor": 2},
    )
    details = error["details"]
    require(details.get("reason") == "time_remap_active", f"remapped retime {error}")
    return (
        "untargeted retimes: timeline.retime over a locked column refused locked naming it; "
        "cells.retime on the remapped Body column without remap_policy refused time_remap_active"
    )
