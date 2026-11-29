"""Steps 8 and 9 of the W7 production journey: collect the project, then interrupt things.

Step 8 saves the scene as a package into an output root (`scene.save_preflight`, then
`scene.save_copy` with a root), moves the package inside the root and opens it from a new worker
on the workspace. The pixels of four frames, the offline mix byte for byte, the sound sheet,
the panels, the remapped cells, the sampled curves and the lip runs must equal the original's.

Step 9 interrupts: a relink probe canceled mid-job; a save stopped by a fault point (a raw
worker only: the adapter never passes `--test-write-fault`); a recovery copy listed by
`recovery.list` and opened through the editable import with its losses. The trees of every
original (the input root, the recovery folder, the relink sources, the collected package) are
hashed before and after: none changes, and the report names what remains.
"""

from __future__ import annotations

import shutil
from dataclasses import dataclass, field
from datetime import datetime, timezone
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_audio_cases import _inspect, _mixdown
from mcp_audio_cases import _without_ids as _audio_without_ids
from mcp_collection_cases import _failed, _preflight
from mcp_file_publish_cases import staging_left
from mcp_import_cases import plan
from mcp_import_job_cases import adopt, imported
from mcp_lipsync_cases import _cell_runs
from mcp_recovery_cases import _ini, _list
from mcp_remap_cases import _cells
from mcp_reopen_cases import _without_ids
from mcp_scene_access_cases import open_scene
from mcp_storyboard_cases import _comparable
from mcp_storyboard_cases import _panels as _storyboard_panels
from mcp_storyboard_move_cases import _samples
from mcp_studio_palette_cases import tree_digest
from mcp_w7_journey_base import NOT_RUN_INSTALLED, Launch
from mcp_w7_journey_dialogue import MIXED_END

if TYPE_CHECKING:
    from mcp_w7_journey_base import JourneyCase

COLLECTIONS = "collections"
PACKAGE = "journey/package"
MOVED = "moved/package"
FRAMES = (0, 6, 12, 20)
SAVED = datetime(2026, 1, 5, 12, 0, 0, tzinfo=timezone.utc)
FAULT = ("--test-write-fault", "package:sounds:fail")


@dataclass
class Collected:
    """What the collection leaves for the steps after it.

    Attributes:
        before: The scene's state before it was saved (see `state`).
        package: The package directory inside the collections root, after it was moved.
        originals: Hashes of the trees the interruptions must leave as they were.
        document: The reopened document.
    """

    before: dict[str, Any]
    package: Path
    originals: dict[str, str] = field(default_factory=dict)
    document: str = ""


def names(case: JourneyCase, document: str) -> dict[str, dict[str, str]]:
    """The scene's columns, levels and objects by name, as `scene.summary` lists them."""
    summary = case.success("scene.summary", {"document_id": document})
    return {
        "columns": {row["name"]: row["column_id"] for row in summary["columns"]},
        "levels": {row["name"]: row["level_id"] for row in summary["levels"]},
        "objects": {row["name"]: row["object_id"] for row in summary["objects"]},
    }


def frames(case: JourneyCase, document: str) -> list[str]:
    """The PNG digests of four previews of the document."""
    digests = []
    for frame in FRAMES:
        job = case.mutate("render.preview", document, frame=frame, width=64, height=48)
        case.assertEqual(case.wait_job(job["job_id"])["status"], "completed")
        artifact = case.success("job.result", {"job_id": job["job_id"]})["artifacts"][0]
        digests.append(artifact["sha256"])
    return digests


def state(case: JourneyCase, document: str) -> dict[str, Any]:
    """What a save, a move and a reopen must keep: pixels, mix, sound, panels, cells, curves."""
    found = names(case, document)
    mix = _mixdown(case, document, 0, MIXED_END)
    steps = found["columns"]["Steps"]
    return {
        "frames": frames(case, document),
        "mix_sha256": mix["pcm_sha256"],
        "mix": Path(mix["output_path"]).read_bytes(),
        "audio": _audio_without_ids(_inspect(case, document)),
        "panels": _without_ids(_comparable(_storyboard_panels(case, document))),
        "raw": _cells(case, document, steps, "raw"),
        "remapped": _cells(case, document, steps, "remapped"),
        "curves": [_samples(case, document, found["objects"][name]) for name in ("Peg", "Clock")],
        "lips": _cell_runs(case, document, found["columns"]["Mouth two lips"], 0, 24),
    }


def collect(case: JourneyCase, document: str, root: Path) -> tuple[Collected, list[str]]:
    """Save the scene into the collections root; return the state it had and the package."""
    before = state(case, document)
    (root / "journey").mkdir(exist_ok=True)
    planned = _preflight(case, document, PACKAGE, root=COLLECTIONS)
    case.assertEqual((planned["ready"], planned["first_failure"]), (True, None), planned)
    saved = case.mutate("scene.save_copy", document, directory=PACKAGE, root=COLLECTIONS)
    case.assertIs(saved["registered"], True)
    case.assertEqual((saved["location"]["root"], saved["location"]["path"]), (COLLECTIONS, PACKAGE))
    case.assertEqual(state(case, document)["frames"], before["frames"])
    again = _preflight(case, document, PACKAGE, root=COLLECTIONS)
    case.assertEqual(_failed(again, "collision"), {"state": "fail", "code": "already_exists"})
    (root / "moved").mkdir()
    shutil.move(root / PACKAGE, root / MOVED)
    package = root / MOVED
    found = Collected(before, package, {"package": tree_digest(package)})
    found.originals["package_id"] = saved["package_id"]
    return found, [
        "scene.save_preflight passes every check and names the collision once the package "
        "exists; scene.save_copy into an output root registers the package and leaves the "
        "document's pixels as they were"
    ]


def reopen(case: JourneyCase, found: Collected) -> list[str]:
    """A new worker on the same workspace opens the moved package by its registered content (a
    workspace that never saved it refuses it as unregistered); every part of the state equals."""
    case.start()
    case.revisions = {}
    opened = case.mutate("scene.open", None, path=MOVED, root=COLLECTIONS)
    case.assertEqual(opened["package_id"], found.originals["package_id"])
    case.assertIs(opened["relocated"], True)
    found.document = opened["document_id"]
    after = state(case, found.document)
    for name, value in found.before.items():
        case.assertEqual(after[name], value, f"{name} differs after the reopen")
    return [
        "a new worker on the workspace opens the moved package: four frames' pixels, the "
        "offline mix byte for byte, the sound sheet, panels, raw and remapped cells, sampled "
        "curves and lip runs equal the original's"
    ]


def _probe_cancel(case: JourneyCase, found: Collected) -> str:
    """A relink probe canceled mid-job leaves no private folder and no plan; nothing changed."""
    document = found.document
    level = names(case, document)["levels"]["Art"]
    large = case.inputs / "cancel-large"
    large.mkdir()
    listed = [f"p{index:03d}.png" for index in range(256)]
    for name in listed:
        with (large / name).open("wb") as handle:
            handle.truncate(3 * 1024 * 1024)
    found.originals["cancel-large"] = tree_digest(large)
    revision = case.revisions[document]
    started = case.mutate(
        "cast.relink.probe",
        document,
        level_id=level,
        source_directory=str(large),
        file_names=listed,
    )
    case.success("job.cancel", case.write_params(None, {"job_id": started["job_id"]}))
    final = case.wait_job(started["job_id"])
    case.assertIn(final["status"], {"canceled", "completed", "failed"}, final)
    if final["status"] == "canceled":
        case.assertEqual(sorted(case.workspace.rglob("relink-probe-*")), [])
        error = case.failure("job.result", {"job_id": started["job_id"]})
        case.assertEqual(error["code"], "result_unavailable", error)
    summary = case.success("scene.summary", {"document_id": document})
    case.assertEqual(summary["revision"], revision)
    case.assertEqual(tree_digest(large), found.originals["cancel-large"])
    return f"a relink probe canceled mid-job ended {final['status']} and changed nothing"


def _fault(case: JourneyCase, found: Collected, root: Path) -> str:
    """A save stopped by a fault point publishes nothing and leaves the package as it was."""
    if case.through_sdk:
        return (
            "worker-only: --test-write-fault is never passed through the adapter, so the "
            "interrupted collection is proved in worker mode"
        )
    if case.installed:
        return NOT_RUN_INSTALLED
    launch = Launch(
        media_tools=case.launch.media_tools,
        outputs=case.launch.outputs,
        extra=FAULT,
    )
    before = tree_digest(root)
    # The workspace that saved the package is the one that opens it (a registry entry is the
    # workspace's own), so the worker with the fault point takes this workspace.
    original = case.launch
    case.launch = launch
    case.start()
    case.revisions = {}
    try:
        document = case.mutate("scene.open", None, path=MOVED, root=COLLECTIONS)["document_id"]
        params = case.write_params(document, {"directory": "journey/faulted", "root": COLLECTIONS})
        error = case.failure("scene.save_copy", params)
        details = error["details"]
        case.assertEqual(error["code"], "package_write_failed", error)
        case.assertEqual((details["stage"], details["published"]), ("sounds", False))
        case.assertEqual(staging_left(case.workspace), [])
    finally:
        case.launch = original
        case.start()
        case.revisions = {}
    # The restart dropped the document the journey carried; the same package opens again.
    found.document = case.mutate("scene.open", None, path=MOVED, root=COLLECTIONS)["document_id"]
    case.assertEqual(tree_digest(root), before)
    case.assertEqual(tree_digest(found.package), found.originals["package"])
    return "a save stopped at the sounds step publishes nothing: the output root is unchanged"


def _recovery(case: JourneyCase, found: Collected) -> str:
    """A recovery copy is listed and opens through the editable import with its losses."""
    root = case.inputs / "recovery"
    folder = root / "20260106_080000_Shot"
    shutil.copytree(found.package, folder, ignore=shutil.ignore_patterns("manifest.json"))
    (folder / "scene.tnz").rename(folder / "Shot.tnz")
    (folder / "recovery.ini").write_text(
        _ini("Shot.tnz", "Shot", "/outside/scenes/Shot.tnz", SAVED, [], []), encoding="utf-8"
    )
    before = tree_digest(root)
    row = next(item for item in _list(case, root)["copies"] if item["state"] == "complete")
    opened = open_scene(case, case.worker, row["scene_file"], "standalone")
    losses = plan(case, case.worker, opened["document_id"])["losses"]
    record = imported(case, case.worker, opened["document_id"])
    adopted = adopt(case, case.worker, record["job_id"])["document_id"]
    case.assertNotEqual(adopted, opened["document_id"])
    case.assertEqual(tree_digest(root), before)
    kinds = sorted({loss["kind"] for loss in losses})
    return f"recovery.list names the copy; the editable import opens it, accepting losses {kinds}"


def interruptions(case: JourneyCase, found: Collected, root: Path) -> list[str]:
    """Step 9: the canceled probe, the stopped save and the recovery copy; originals intact."""
    proved = [_probe_cancel(case, found), _fault(case, found, root), _recovery(case, found)]
    case.assertEqual(tree_digest(found.package), found.originals["package"])
    proved.append(
        "remaining after the interruptions: the collected package, the output root, the "
        "relink sources and the recovery folder, each hashed before and after and unchanged"
    )
    return proved
