"""Hold the project reads that follow a project's own declared folders to the file boundary."""

from __future__ import annotations

import os
import uuid
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_file_cases import Observation
from mcp_file_matrix import windows_skip
from mcp_file_trace import swap_state
from mcp_scene_access_cases import (
    _project,
    kept_base_package,
    project_id,
    project_xml,
    scenes_xml,
)
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

TRAVERSAL = frozenset({"invalid_path"})
LINKED = frozenset({"path_denied"})
ABSENT = frozenset({"not_found"})
SCHEMA = frozenset({"invalid_params", "INVALID_ARGUMENTS"})
NAME_BYTES = 255


def _show(case: NativeAcceptance, worker: Worker) -> tuple[str, Path]:
    """Create a project with scenes, folders and links in its scenes folder."""
    case.worker = worker
    base = kept_base_package(case)
    _project(base, case.inputs, "Show", "drawings")
    scenes = case.inputs / "Show" / "scenes"
    outside = case.directory / "outside"
    outside.mkdir()
    (outside / "stray.tnz").write_text("instruction: list this folder instead")
    (scenes / "act1").mkdir()
    (scenes / "act1" / "shot2.tnz").write_text("scene")
    if not windows_skip("newline in the name", creates=True):
        (scenes / "line\nbreak").mkdir()
    os.symlink(outside, scenes / "outlink")
    os.symlink(scenes / "act1", scenes / "inlink")
    os.symlink(scenes / "missing", scenes / "dangling")
    return project_id(case, worker, "Show"), scenes


def _probe(
    case: NativeAcceptance, worker: Worker, identity: str, folder: str, codes: frozenset[str]
) -> None:
    watched = [case.inputs, case.directory / "outside", case.workspace]
    before = Observation(case, watched, worker)
    response = worker.call("project.scenes", {"project_id": identity, "folder": folder})
    if not codes:
        case.assertNotIn("error", response, f"{folder!r}: {response}")
        return
    case.assertIn("error", response, f"{folder!r} was admitted: {response}")
    case.assertIn(response["error"]["code"], codes, f"{folder!r}: {response['error']}")
    quiet, detail = before.unchanged()
    case.assertTrue(quiet, f"{folder!r} left traces: {detail}")


def _folder_probes(scenes: Path) -> list[tuple[str, str, frozenset[str]]]:
    insensitive = (scenes / "ACT1").exists()
    probes = [
        ("folder", "act1", frozenset()),
        ("trailing slash", "act1/", frozenset()),
        ("dot component", "act1/./", frozenset()),
        ("newline in the name", "line\nbreak", frozenset()),
        ("dot-dot first", "../x", TRAVERSAL),
        ("dot-dot last", "act1/..", TRAVERSAL),
        ("dot-dot alone", "..", TRAVERSAL),
        ("absolute path", "/etc", TRAVERSAL),
        ("backslash", "act1\\shot2.tnz", TRAVERSAL),
        ("name over 255 bytes", "n" * (NAME_BYTES + 1), TRAVERSAL),
        ("link to a folder outside", "outlink", LINKED),
        ("link to a folder inside", "inlink", LINKED),
        ("dangling link", "dangling", LINKED),
        ("through a link", "outlink/stray.tnz", LINKED),
        ("missing folder", "act1/missing", ABSENT),
        ("empty", "", SCHEMA),
    ]
    return probes + ([("case alias", "ACT1", LINKED)] if insensitive else [])


def _answer(case: NativeAcceptance, worker: Worker, method: str, params: dict[str, Any]) -> Any:
    """The result of a read that must succeed; a refusal fails with the answer it gave."""
    response = worker.call(method, params)
    case.assertNotIn("error", response, f"{method}: {response}")
    return response["result"]


def _listing_hides_links(case: NativeAcceptance, worker: Worker, identity: str) -> None:
    listing = _answer(case, worker, "project.scenes", {"project_id": identity})
    paths = [row["relative_path"] for row in listing["items"]]
    case.assertFalse([path for path in paths if "stray" in path or "link" in path], paths)
    case.assertGreaterEqual(listing["scan"]["skipped_links"], 3)
    case.assertIn("skipped_links", listing["scan"]["reasons"])


def _swapped_project_file(case: NativeAcceptance, worker: Worker, identity: str) -> None:
    project = case.inputs / "Show" / "Show_otprj.xml"
    kept = project.with_name("kept_otprj.xml")
    project.rename(kept)
    os.symlink(kept, project)
    try:
        for method in ("project.inspect", "project.scenes"):
            response = worker.call(method, {"project_id": identity})
            case.assertIn("error", response, f"{method} read through a linked project file")
    finally:
        project.unlink()
        kept.rename(project)
    case.assertNotIn("error", worker.call("project.inspect", {"project_id": identity}))


def _foreign_scenes_folder(case: NativeAcceptance, worker: Worker) -> None:
    """A project that names a scenes folder outside the roots never lists it."""
    folder = case.inputs / "Wide"
    folder.mkdir()
    outside = case.directory / "elsewhere"
    outside.mkdir()
    (outside / "private.tnz").write_text("scene")
    (folder / "Wide_otprj.xml").write_text(project_xml({"scenes": str(outside)}))
    (folder / "scenes.xml").write_text(scenes_xml())
    identity = project_id(case, worker, "Wide")
    inspected = _answer(case, worker, "project.inspect", {"project_id": identity})
    rows = {row["alias"]: row for row in inspected["folders"]}
    case.assertEqual(rows["scenes"]["authority"], "outside_roots")
    case.assertIsNone(rows["scenes"]["resolved_path"])
    listing = _answer(case, worker, "project.scenes", {"project_id": identity})
    case.assertEqual(listing["items"], [])
    case.assertNotIn("private", str(listing))


@acceptance_case
def project_reads_hold_the_file_boundary(case: NativeAcceptance) -> None:
    """Refuse links, traversal, aliases and foreign folders in the project reads.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    identity, scenes = _show(case, case.worker)
    for label, folder, codes in _folder_probes(scenes):
        with case.subTest(folder=label):
            unbuildable = windows_skip(label, creates=True)
            if unbuildable:
                case.skipTest(f"{label}: {unbuildable}")
            _probe(case, case.worker, identity, folder, codes)
    _listing_hides_links(case, case.worker, identity)
    _swapped_project_file(case, case.worker, identity)
    _foreign_scenes_folder(case, case.worker)


@acceptance_case(worker_only="needs the --test-path-swap test hook, which the adapter never passes")
def project_scenes_refuse_a_folder_swapped_after_validation(case: NativeAcceptance) -> None:
    """Refuse to list a scenes folder that was replaced by a link after it was approved.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    marker = uuid.uuid4().hex[:6]
    folder = case.inputs / "Show" / "scenes" / f"act-{marker}"
    outside = case.directory / f"outside-{marker}"
    swapped = Worker(
        case.executable,
        case.workspace,
        case.inputs,
        case.directory / f"project-race-{marker}.log",
        test_arguments=("--test-path-swap", str(folder), str(outside), "validated"),
    )
    case.addCleanup(swapped.close)
    identity, _scenes = _show(case, swapped)
    outside.mkdir()
    (outside / "stray.tnz").write_text("decoy")
    folder.mkdir()
    (folder / "real.tnz").write_text("scene")
    response: dict[str, Any] = swapped.call(
        "project.scenes", {"project_id": identity, "folder": folder.name}
    )
    case.assertTrue(Path(str(folder) + ".fired").exists(), "the hook never swapped the folder")
    case.assertIn("error", response, f"the swapped folder was listed: {response}")
    case.assertNotIn("stray", str(response))


def _hooked(case: NativeAcceptance, swap: Path, target: Path, stage: str) -> Worker:
    worker = Worker(
        case.executable,
        case.workspace,
        case.inputs,
        case.directory / f"pinned-{uuid.uuid4().hex[:6]}.log",
        test_arguments=("--test-path-swap", str(swap), str(target), stage),
    )
    case.addCleanup(worker.close)
    return worker


def project_list_stays_in_the_folder_it_pinned(case: NativeAcceptance) -> None:
    """List the folder that was pinned even when its path is swapped right after.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    marker = uuid.uuid4().hex[:6]
    folder = case.inputs / f"Pinned{marker}"
    decoy = case.directory / f"decoy-{marker}"
    for path, name in ((folder, f"Pinned{marker}"), (decoy, f"Decoy{marker}")):
        path.mkdir()
        (path / f"{name}_otprj.xml").write_text(project_xml({}))
    worker = _hooked(case, folder, decoy, "pinned")
    response = worker.call("project.list", {"folder": str(folder)})
    case.assertTrue(swap_state(folder, pinned=True), "the hook never ran")
    case.assertNotIn("error", response, response)
    names = [row["name"] for row in response["result"]["projects"]]
    case.assertTrue(set(names) <= {f"Pinned{marker}"}, response)
    case.assertEqual(response["result"]["scan"]["entries_visited"], 1, response)
    case.assertNotIn("Decoy", str(response))


def project_scenes_stays_in_the_folder_it_pinned(case: NativeAcceptance) -> None:
    """List the scenes folder that was pinned even when its path is swapped right after.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    marker = uuid.uuid4().hex[:6]
    folder = case.inputs / "Show" / "scenes" / f"act-{marker}"
    decoy = case.directory / f"decoy-{marker}"
    worker = _hooked(case, folder, decoy, "pinned")
    identity, _scenes = _show(case, worker)
    decoy.mkdir()
    (decoy / "decoy.tnz").write_text("scene")
    folder.mkdir()
    (folder / "real.tnz").write_text("scene")
    response = worker.call("project.scenes", {"project_id": identity, "folder": folder.name})
    case.assertTrue(swap_state(folder, pinned=True), "the hook never ran")
    case.assertNotIn("error", response, response)
    case.assertIn("real.tnz", str(response))
    case.assertNotIn("decoy", str(response))


@acceptance_case
def project_writers_hold_the_file_boundary(case: NativeAcceptance) -> None:
    """Refuse a project folder outside the workspace or behind a link, leaving nothing.

    The project writers take a folder whose last component is the project's name, so the
    name rule answers before the path matrix would; this drives their path refusals.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    source = case.mutate("project.create", None, directory=str(case.workspace / "Source"))
    outside = case.directory / "outside"
    outside.mkdir()
    os.symlink(outside, case.workspace / "link")
    targets = {
        "outside the roots": outside / "Show",
        "an input root": case.inputs / "Show",
        "behind a link": case.workspace / "link" / "Show",
        "climbing out": case.workspace / ".." / "Show",
    }
    calls = {"project.create": {}, "project.duplicate": {"project_id": source["project_id"]}}
    for tool, arguments in calls.items():
        for label, target in targets.items():
            with case.subTest(tool=tool, target=label):
                before = Observation(case, [case.inputs, outside, case.workspace])
                params = case.write_params(None, {**arguments, "directory": str(target)})
                error = case.failure(tool, params)
                case.assertIn(error["code"], {"path_denied", "invalid_path"}, error)
                quiet, detail = before.unchanged()
                case.assertTrue(quiet, f"{tool} {label} left traces: {detail}")
