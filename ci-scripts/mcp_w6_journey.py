"""Journey W6: rig, pose, nest, retime, save, reopen and render one cutout character.

One scripted journey on the packaged copy of the app, run once with the raw worker and once
through the MCP SDK client and the adapter, each on its own fresh workspace, and then in the
packaged editor (`mcp_w6_journey_live.py`). The steps (`records/w6-exit-journey.md` maps each
to the W6 exit checklist):

1. draw a cutout character with the W5 vector tools, each part a level of its own, the eyes
   filled inside groups nested in the head;
2. rig it: hierarchy, hooks, a handle and a pivot, an offset layer with a published control
   and a weight control; duplicate the rig and rename a control on the copy; the copy rides a
   motion path whose edit keeps its percentage keys between the same control points;
3. pin the foot at frame 0 and pose the knee by IK from a dry run's plan;
4. deform the arm through a Deformer Stack with painted weights, refuse a folded bake, bake;
5. capture four poses and apply them at four keys; retarget the arm onto the duplicate;
6. drive one channel of the duplicate by an expression on the arm's rotation;
7. build a rig inside a nested sheet with the sheet_path-scoped tools, use it twice with
   different timing, clone it, delete the source and evaluate the clone's expression;
8. remap one instance column with a loop and read its cells raw and remapped;
9. track a target on a raster level, apply it to a hook and hang a marker on it;
10. save, reopen in a new worker and compare sampled channel values (every integer and quarter
    frame) with values computed here, and every rendered frame (worker and tcomposer);
11. the five named refusals, each leaving the revision as it was.

Through the SDK client every session starts with `core` and enables only the toolsets a step's
calls need; the report records them per step, with the number of tools exposed.

Usage: python3 ci-scripts/mcp_w6_journey.py --executable APP --node NODE
    --adapter TOOLS_MCP_DIR --output DIR [--modes worker,sdk,live]
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import sys
import traceback
from pathlib import Path
from typing import Any

import mcp_w6_journey_rig as rig
import mcp_w6_journey_sheet as sheet
from mcp_native_oracle import OracleError, compare_files, find_tcomposer, render_with_tcomposer
from mcp_scene_access_cases import _project
from mcp_w6_journey_base import (
    FRAMES,
    SIZE,
    Journey,
    Point,
    Session,
    camera_pixel,
    centroid,
    near,
    pixel_digest,
    require,
)
from mcp_w6_journey_live import live_journey
from mcp_w6_journey_rig import BOOT, FOOT_SHAPE, PATH_KEYS_FOLLOWED, TRACK_EDITED, interpolate
from mcp_w6_journey_sheet import MARKER, POLE_KEYS, QUARTERS
from run_harness_tests import annotation

MODES = ("worker", "sdk", "live")


def create_scene(session: Session) -> str:
    """A 256-pixel square camera of 4 inches at 24 frames per second."""
    created = session.write(
        "scene.create",
        None,
        name="Walker",
        width_px=256,
        height_px=256,
        width_in=4.0,
        height_in=4.0,
        frame_rate=24,
    )
    return created["document_id"]


def compose(session: Session, journey: Journey) -> str:
    """Run the authoring steps of the journey; return the document."""
    with journey.step("draw the cutout character") as step:
        document = create_scene(session)
        parts, columns, proved = rig.draw(session, document)
        step["proved"] += proved
    with journey.step("rig it with published controls and duplicate it") as step:
        built, proved = rig.rig(session, document, parts, columns)
        step["proved"] += proved
    with journey.step("ride a motion path and follow its control points") as step:
        step["proved"] += rig.ride_path(session, document, built["copy"])
    with journey.step("pin the foot and pose the knee by IK") as step:
        leg, proved = rig.pin_and_solve(session, document, columns)
        step["proved"] += proved
    with journey.step("deform the arm and bake it") as step:
        baked, proved = rig.deform(session, document, parts, columns)
        step["proved"] += proved
    with journey.step("give the cape a Plastic mesh and skeleton") as step:
        cape, proved = rig.plastic(session, document, columns)
        step["proved"] += proved
    with journey.step("pose at four keys and retarget onto the duplicate") as step:
        poses, proved = rig.poses(session, document, built)
        step["proved"] += proved
    with journey.step("drive a channel by an expression") as step:
        step["proved"] += rig.expression(session, document, built)
    journey.facts.update(
        parts=parts, columns=columns, built=built, leg=leg, baked=baked, cape=cape, poses=poses
    )
    return document


def nest_and_track(session: Session, journey: Journey, document: str) -> None:
    """Steps 7 to 9: the nested rig used twice, its loop remapped, the tracked marker."""
    parts = journey.facts["parts"]
    with journey.step("nest a rig with the scoped tools, use it twice, clone it") as step:
        position = len(session.read("scene.summary", {"document_id": document})["columns"])
        flag, proved = sheet.nest(session, document, parts, position)
        step["proved"] += proved
    with journey.step("remap one instance column to a loop") as step:
        step["proved"] += sheet.remap(
            session,
            document,
            flag["columns"]["Flag loop"],
            journey.facts["columns"]["Body"]["column_id"],
        )
    journey.facts["flag"] = flag

    def track() -> list[str]:
        journey.facts["tracked"], proved = sheet.track(session, document)
        return proved

    journey.independent("track a target into a hook and hang a marker on it", track)


QUARTER_FRAMES = [quarter / 4 for quarter in range(FRAMES * 4)]
ROTATIONS = (("arm", "Arm"), ("thigh", "Thigh"), ("shin", "Shin"), ("copy shin", "copy Shin"))


def references(session: Session, document: str) -> dict[str, Any]:
    """The handles the comparison reads, found by name so both documents are read alike."""
    scene = sheet.named(session, document)
    copy = scene["levels"]["Flag copy"]
    inspected = session.pinned("subxsheet.inspect", document, level_id=copy)
    inner = {column["name"]: column["object_id"] for column in inspected["sheet"]["columns"]}
    path = [{"column_id": scene["Flag"]["column_id"], "level_id": copy}]
    return {"scene": scene, "cloth": inner["Cloth"], "path": path}


def placements(session: Session, document: str, object_id: str) -> list[list[float]]:
    samples = session.pinned(
        "rig.evaluate", document, object_ids=[object_id], frames=list(range(FRAMES))
    )["samples"]
    keys = ("a11", "a12", "a21", "a22", "dx_inch", "dy_inch")
    return [[sample["placement"][key] for key in keys] for sample in samples]


def samples(session: Session, document: str, refs: dict[str, Any]) -> dict[str, list]:
    """Sampled rotations at every quarter frame and stage placements at every frame."""
    scene = refs["scene"]
    values: dict[str, list] = {
        label: sheet.rotation(session, document, scene[name]["object_id"], QUARTER_FRAMES)
        for label, name in ROTATIONS
    }
    values["cloth"] = sheet.rotation(
        session, document, refs["cloth"], QUARTERS, sheet_path=refs["path"]
    )
    for label, name in (("body", "Body"), ("copy root", "copy Body copy"), ("foot", "Foot")):
        values[label] = placements(session, document, scene[name]["object_id"])
    return values


def expectations() -> dict[str, list[float]]:
    """The values computed here from the keys the journey wrote."""
    arm = rig.expected_arm_keys()
    length = TRACK_EDITED[-1] - TRACK_EDITED[0]
    return {
        "arm": [interpolate(arm, frame) for frame in QUARTER_FRAMES],
        "copy shin": [interpolate(arm, frame) / 4 for frame in QUARTER_FRAMES],
        "cloth": [2 * interpolate(POLE_KEYS, frame) for frame in QUARTERS],
        "copy path": [
            TRACK_EDITED[0] + length * interpolate(PATH_KEYS_FOLLOWED, frame) / 100
            for frame in range(FRAMES)
        ],
    }


def check_samples(values: dict[str, list]) -> str:
    sampled = {**values, "copy path": [row[4] for row in values["copy root"]]}
    for key, wanted in expectations().items():
        for index, (got, want) in enumerate(zip(sampled[key], wanted, strict=True)):
            require(abs(got - want) <= 1e-4, f"{key} sample {index}: {got}, computed {want}")
    feet = values["foot"]
    moved = max(abs(a - b) for row in feet for a, b in zip(row, feet[0], strict=True))
    require(moved <= 1e-9, f"the pinned foot's placement moved by {moved}: {feet}")
    return (
        f"arm, the duplicate's shin and path, and the clone's cloth equal the computed values at "
        f"{len(QUARTER_FRAMES)} quarter frames; the pinned foot's placement is the same in all "
        f"{FRAMES} frames"
    )


def render(session: Session, document: str, label: str) -> dict[int, list]:
    """Every frame through render.submit with the rgba8-png profile; pixels by frame."""
    job = session.write(
        "render.submit",
        document,
        start_frame=0,
        end_frame=FRAMES - 1,
        width=SIZE,
        height=SIZE,
        profile="rgba8-png",
    )
    status = session.wait(job["job_id"])
    require(status["status"] == "completed", f"render {label}: {status}")
    artifacts = session.read("job.result", {"job_id": job["job_id"]})["artifacts"]
    require(len(artifacts) == FRAMES, f"render {label} gave {len(artifacts)} frames")
    return {
        item["frame"]: session.artifact(item, f"{label}-{item['frame']:02d}") for item in artifacts
    }


LEFT_LEG = (0, 130, 128, 205)
TOP_RIGHT = (128, 0, 256, 128)


def check_render(frames: dict[int, list], placement: list[float], tracked: bool) -> list[str]:
    """The pinned foot renders where rig.evaluate places it, in every frame; the marker
    follows the tracked hook."""
    a11, a12, a21, a22, dx, dy = placement
    x, y = FOOT_SHAPE[0]
    foot: Point = (a11 * x + a12 * y + dx, a21 * x + a22 * y + dy)
    first = centroid(frames[0], BOOT, LEFT_LEG)
    require(near(first, camera_pixel(foot), 2), f"foot at {first}, wanted {camera_pixel(foot)}")
    assert first is not None
    for frame, pixels in frames.items():
        seen = centroid(pixels, BOOT, LEFT_LEG)
        require(near(seen, first, 0.75), f"the foot moved in frame {frame}: {seen} from {first}")
        if not tracked:
            continue
        marker = centroid(pixels, MARKER, TOP_RIGHT)
        wanted = camera_pixel(sheet.marker_expectation(frame))
        require(near(marker, wanted, 2.5), f"marker in frame {frame} at {marker}, not {wanted}")
    return [
        f"the pinned foot renders at the same pixel in all {FRAMES} frames ({first})",
        "the marker on the tracked hook renders at the tracked block's place in every frame",
    ]


def digests(frames: dict[int, list]) -> dict[int, str]:
    return {frame: pixel_digest(pixels) for frame, pixels in sorted(frames.items())}


def batch_render(journey: Journey, package: Path) -> list[str]:
    """Render the saved package with tcomposer; each frame equals the worker's."""
    tcomposer = find_tcomposer(journey.native.parent)
    require(tcomposer is not None, f"no tcomposer beside {journey.native}")
    assert tcomposer is not None
    scene = _project(package, journey.output / "batch", "walker", "drawings")
    output = journey.output / "batch" / "frames"
    output.mkdir()
    try:
        batch = render_with_tcomposer(
            tcomposer, scene, output, range(FRAMES), stuff=journey.output / "batch" / "stuff"
        )
    except OracleError as error:
        raise AssertionError(f"tcomposer: {error}") from error
    for frame, image in enumerate(batch):
        worker = journey.output / "previews" / f"saved-{frame:02d}.png"
        difference = compare_files(image, worker)
        require(difference.equal, f"tcomposer frame {frame}: {difference.problems}")
    return [f"tcomposer renders the saved package equal to the worker in all {FRAMES} frames"]


def save_reopen(journey: Journey, session: Session, document: str) -> Session:
    """Sample and render, save, reopen in a new worker, compare, and render with tcomposer."""
    with journey.step("sample, render and save") as step:
        before = samples(session, document, references(session, document))
        step["proved"].append(check_samples(before))
        frames = render(session, document, "saved")
        tracked = "tracked" in journey.facts
        step["proved"] += check_render(frames, before["foot"][0], tracked)
        saved = session.write(
            "scene.save_copy", document, directory=str(journey.workspace / "walker")
        )
    session.close()
    session = Session(journey, "reopened")
    with journey.step("reopen in a new worker and compare") as step:
        reopened = session.write("scene.open", None, path=saved["package_directory"])
        document = reopened["document_id"]
        after = samples(session, document, references(session, document))
        summary = session.read("scene.summary", {"document_id": document})
        journey.facts["names"] = {
            "levels": sorted(row["name"] for row in summary["levels"]),
            "columns": [row["name"] for row in summary["columns"]],
        }
        if after != before:
            (journey.output / "samples-before.json").write_text(json.dumps(before))
            (journey.output / "samples-after.json").write_text(json.dumps(after))
        require(after == before, "the reopened samples differ from the saved ones")
        again = digests(render(session, document, "reopened"))
        require(again == digests(frames), "the reopened render differs from the saved one")
        step["proved"] += [
            "every sampled rotation and placement equal after reopening",
            f"render.submit of {FRAMES} frames (rgba8-png) equal after reopening",
        ]
    journey.independent(
        "render the saved package with tcomposer",
        lambda: batch_render(journey, Path(saved["package_directory"])),
    )
    journey.facts.update(package=saved["package_directory"], reopened=document)
    return session


def refusals(journey: Journey, session: Session) -> None:
    """The five named refusals on the reopened scene, each a step of its own."""
    document = journey.facts["reopened"]
    scene = sheet.named(session, document)
    checks = {
        "an expression cycle": lambda: [sheet.refuse_cycle(session, document, scene)],
        "unmatched morphs": lambda: [sheet.refuse_morphs(session, document, scene)],
        "an unsupported retarget": lambda: [sheet.refuse_retarget(session, document, scene)],
        "untargeted retimes": lambda: [sheet.refuse_retimes(session, document, scene)],
    }
    for name, check in checks.items():
        journey.independent(f"refuse {name}", check)


def run_mode(arguments: argparse.Namespace, mode: str) -> dict[str, Any]:
    """Run the whole journey in one mode; the report keeps every step and every failure."""
    journey = Journey(arguments, mode)
    try:
        session = Session(journey, "author")
        document = compose(session, journey)
        nest_and_track(session, journey, document)
        session = save_reopen(journey, session, document)
        refusals(journey, session)
        session.close()
    except Exception as error:
        message = f"{type(error).__name__}: {error}"
        if journey.steps and "failed" not in journey.steps[-1]:
            journey.steps[-1]["failed"] = message
        journey.failures.append(message)
        journey.report["traceback"] = traceback.format_exc()
    finally:
        try:
            if journey.session is not None:
                journey.session.close()
        except Exception as error:
            journey.failures.append(f"closing the worker: {error}")
    for failure in journey.failures:
        annotation(f"W6 journey ({mode})", failure)
    journey.report.update(
        status="failed" if journey.failures else "passed",
        failures=journey.failures,
        package=journey.facts.get("package"),
        names=journey.facts.get("names"),
        styles=journey.facts["parts"]["Body"] if "parts" in journey.facts else None,
    )
    return journey.report


def run_live(arguments: argparse.Namespace, worker: dict[str, Any] | None) -> dict[str, Any]:
    """Open the worker mode's saved package in the packaged editor (mcp_w6_journey_live)."""
    output = arguments.output / "live"
    output.mkdir()
    report: dict[str, Any] = {"mode": "live", "proved": []}
    paths = {
        "executable": arguments.executable,
        "node": arguments.node,
        "adapter": arguments.adapter,
    }
    try:
        require(bool(worker and worker.get("package")), "the worker mode saved no package")
        assert worker is not None
        report["proved"] = live_journey(paths, Path(worker["package"]), output, worker)
        report["status"] = "passed"
    except Exception as error:
        report.update(status="failed", failures=[f"{type(error).__name__}: {error}"])
        report["traceback"] = traceback.format_exc()
        annotation("W6 journey (live)", report["failures"][0])
    return report


def parse_arguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    for option in ("executable", "node", "adapter", "output"):
        parser.add_argument(f"--{option}", type=Path, required=True)
    parser.add_argument("--modes", default=",".join(MODES))
    arguments = parser.parse_args()
    for option in ("executable", "node", "adapter"):
        setattr(arguments, option, getattr(arguments, option).resolve(strict=True))
    arguments.output = arguments.output.resolve()
    arguments.output.mkdir(parents=True, exist_ok=False)
    return arguments


def main() -> int:
    """Run the journey in each mode and write report.json; exit 0 only if every mode passed."""
    arguments = parse_arguments()
    modes = [mode for mode in arguments.modes.split(",") if mode]
    require(bool(modes) and set(modes) <= set(MODES), f"unknown modes {modes}")
    # A packaged copy must run on its own libraries: no loader or Qt overrides reach it.
    for key in [key for key in os.environ if key.startswith(("DYLD_", "QT_"))]:
        del os.environ[key]
    executable = arguments.executable
    report: dict[str, Any] = {
        "journey": "w6-rig",
        "executable": str(executable),
        "executable_sha256": hashlib.sha256(executable.read_bytes()).hexdigest(),
        "bundled_stuff": (executable.parents[1] / "portablestuff").is_dir()
        or (executable.parents[2] / "portablestuff").is_dir(),
        "modes": {},
    }
    for mode in modes:
        if mode == "live":
            report["modes"][mode] = run_live(arguments, report["modes"].get("worker"))
        else:
            report["modes"][mode] = run_mode(arguments, mode)
    # A run is judged by the modes it was asked for: all three by default.
    passed = all(item["status"] == "passed" for item in report["modes"].values())
    report["status"] = "passed" if passed else "failed"
    (arguments.output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps({"status": report["status"], "report": str(arguments.output / "report.json")}))
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
