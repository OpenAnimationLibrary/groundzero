"""Retirement of resource store entries (BUGS W7CL-66, contract w8-resources).

A store entry lives while an open document of a live worker of the workspace lists it or a render
job folder's snapshot manifest names it. Whatever nothing holds is retired at the safe points: a
document that listed resources is discarded, a resource is removed, a job is released, a worker
starts. The sweep renames every unheld entry to `.retired-<entry>-<uuid>` under an exclusive lock
on the store and removes the renamed folders after it, so a crash between the two leaves the
entry unreachable under its name and the next sweep finishes the removal.
"""

from __future__ import annotations

import hashlib
import json
import os
import time
from collections.abc import Callable
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_color_cases import FRAMES, _lut_over_card
from mcp_failure_cases import _fault_worker
from mcp_journal_cases import CRASH_EXIT_CODE, restart
from mcp_platform_areas import skip_unbuilt_area
from mcp_resource_cases import _import, _list, _store, _write
from mcp_resource_fixtures import cube_text, particle_cache
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

RENDER_FAULT = "needs --test-render-fault hold-launch, which the adapter never passes"
SECOND_WORKER = "starts a second worker on the case's workspace, which an MCP client cannot"
CRASH = "needs --test-write-fault, which the adapter never passes"
SCENE = {
    "name": "Retirement",
    "width_px": 32,
    "height_px": 32,
    "width_in": 32 / 120,
    "height_in": 32 / 120,
    "frame_rate": 24,
}
UNHELD_ENTRIES = 2000
START_SWEEP_SECONDS = 10
# What 2,000 unheld entries may add to the time of an answer over the same store without them.
ANSWER_ADDED_SECONDS = 0.05
ANSWER_ROUNDS = 5


def _names(case: NativeAcceptance) -> set[str]:
    """The entries of the worker's store: everything but its own dot-folders and files."""
    store = _store(case)
    if not store.exists():
        return set()
    return {path.name for path in store.iterdir() if not path.name.startswith(".")}


def _retired(case: NativeAcceptance) -> list[str]:
    """The folders a sweep renamed away and has not removed yet."""
    store = _store(case)
    if not store.exists():
        return []
    return sorted(path.name for path in store.iterdir() if path.name.startswith(".retired-"))


def _lut(case: NativeAcceptance, name: str, size: int) -> tuple[Path, str]:
    """A LUT file whose bytes depend on its size, and the name of its store entry."""
    path = _write(case.inputs / "grades" / f"{name}.cube", cube_text(size))
    return path, hashlib.sha256(path.read_bytes()).hexdigest() + ".cube"


def _wait_until(case: NativeAcceptance, done: Callable[[], bool], what: str) -> None:
    deadline = time.monotonic() + 10
    while not done():
        case.assertLess(time.monotonic(), deadline, what)
        time.sleep(0.05)


def _second_worker(case: NativeAcceptance, name: str) -> Worker:
    """Start another worker on the case's workspace; its first answer follows its start sweep."""
    worker = Worker(
        case.executable, case.workspace, case.inputs, case.directory / f"{name}.stderr.log"
    )
    case.addCleanup(worker.close)
    case.assertEqual(worker.call("automation.list_documents", {})["result"]["documents"], [])
    return worker


def _on(
    case: NativeAcceptance, worker: Worker, method: str, document: str | None, **params: Any
) -> dict[str, Any]:
    """A mutation sent to a worker other than the case's own."""
    response = worker.call(method, case.write_params(document, params))
    case.assertNotIn("error", response, f"{method}: {response}")
    result = response["result"]
    if "document_id" in result and "revision" in result:
        case.revisions[result["document_id"]] = result["revision"]
    return result


def _import_on(
    case: NativeAcceptance, worker: Worker, document: str, path: Path, name: str
) -> dict[str, Any]:
    request = {"kind": "lut", "path": str(path), "name": name}
    return _on(case, worker, "resource.import", document, **request)["resource"]


def _lut_render_document(case: NativeAcceptance) -> tuple[str, str, str]:
    """A document whose effect reads a LUT: its id, the LUT's resource id and entry name."""
    document = case.create()
    path, entry = _lut(case, "grade", 2)
    resource = _import(case, document, "lut", path, "Grade")
    _lut_over_card(case, document, resource["resource_id"])
    return document, resource["resource_id"], entry


@acceptance_case
def resource_entries_are_retired_when_their_document_is_discarded(case: NativeAcceptance) -> None:
    """A LUT and a particle cache no document holds any more leave the store at the discard,
    with no retired folder left, and the same bytes import again."""
    document = case.create()
    lut, lut_entry = _lut(case, "warm", 3)
    cache = particle_cache(case.inputs / "rain.cache", frames=3)
    lut_row = _import(case, document, "lut", lut, "Warm")
    cache_row = _import(case, document, "particle_cache", cache, "Rain")
    case.assertEqual(_names(case), {lut_entry, cache_row["sha256"]})
    case.mutate("scene.discard", document)
    case.assertEqual(_names(case), set())
    case.assertEqual(_retired(case), [])
    again = case.create()
    row = _import(case, again, "lut", lut, "Warm")
    case.assertEqual(row["resource_id"], lut_row["resource_id"])
    case.assertEqual(_names(case), {lut_entry})
    case.assertEqual(_list(case, again, verify=True)["resources"][0]["status"], "ok")


@acceptance_case
def resource_entry_stays_while_another_document_holds_it(case: NativeAcceptance) -> None:
    """An entry two open documents list stays until the last one lets go, by a discard or by
    resource.remove."""
    first, second = case.create(), case.create()
    lut, entry = _lut(case, "shared", 2)
    row = _import(case, first, "lut", lut, "Shared")
    _import(case, second, "lut", lut, "Other")
    case.assertEqual(_names(case), {entry})
    case.mutate("scene.discard", first)
    case.assertEqual(_names(case), {entry}, "the second document still lists it")
    case.assertEqual(_list(case, second, verify=True)["resources"][0]["status"], "ok")
    case.mutate("resource.remove", second, resource_id=row["resource_id"])
    case.assertEqual(_names(case), set())
    case.assertEqual(_retired(case), [])


@acceptance_case(worker_only=RENDER_FAULT)
def resource_entry_stays_while_a_running_render_reads_it(case: NativeAcceptance) -> None:
    """A render job's snapshot reads the LUT from the store: discarding the document leaves the
    entry until the job's folder is gone, then it is retired."""
    _fault_worker(case, "retire-render", "--test-render-fault", "hold-launch")
    document, _resource, entry = _lut_render_document(case)
    job = case.mutate("render.submit", document, profile="rgba8-png", **FRAMES)["job_id"]
    manifest = json.loads(
        (case.workspace / "renders" / job / "snapshot" / "manifest.json").read_text()
    )
    case.assertEqual(
        [(row["entry"], row["location"]) for row in manifest["resources"]], [(entry, "store")]
    )
    case.mutate("scene.discard", document)
    case.assertTrue((_store(case) / entry).exists(), "the running job's snapshot holds the entry")
    case.assertFalse(case.success("job.status", {"job_id": job})["terminal"])
    case.success("job.cancel", case.write_params(None, {"job_id": job}))
    case.assertEqual(case.wait_job(job)["status"], "canceled")
    _wait_until(case, lambda: not (_store(case) / entry).exists(), "the entry outlived its job")
    case.assertEqual(_retired(case), [])


@acceptance_case
def resource_entry_waits_for_a_finished_render_job_to_be_released(case: NativeAcceptance) -> None:
    """A finished job keeps its snapshot manifest, and so its hold, until job.discard."""
    document, _resource, entry = _lut_render_document(case)
    job = case.mutate("render.submit", document, profile="rgba8-png", **FRAMES)["job_id"]
    case.assertEqual(case.wait_job(job)["status"], "completed")
    case.mutate("scene.discard", document)
    case.assertTrue((_store(case) / entry).exists(), "the job's manifest still names the entry")
    case.success("job.discard", case.write_params(None, {"job_id": job}))
    case.assertEqual(_names(case), set())
    case.assertEqual(_retired(case), [])


@acceptance_case(worker_only=SECOND_WORKER)
def resource_entry_stays_while_another_worker_holds_it(case: NativeAcceptance) -> None:
    """Two workers share one workspace's store: neither a second worker's start nor its
    discards retire an entry the first worker's open document lists."""
    first = case.create()
    kept_path, kept = _lut(case, "kept", 2)
    _import(case, first, "lut", kept_path, "Kept")
    other = _second_worker(case, "second")
    case.assertEqual(_names(case), {kept}, "the second worker's start sweep retired it")
    own_path, own = _lut(case, "own", 3)
    created = _on(case, other, "scene.create", None, **SCENE)["document_id"]
    _import_on(case, other, created, own_path, "Own")
    _import_on(case, other, created, kept_path, "Kept too")
    case.assertEqual(_names(case), {kept, own})
    _on(case, other, "scene.discard", created)
    case.assertEqual(_names(case), {kept}, "only the entry nothing holds goes")
    case.mutate("scene.discard", first)
    case.assertEqual(_names(case), set(), "the first worker's discard retires the last entry")


@acceptance_case(worker_only=SECOND_WORKER)
def resource_entry_of_a_killed_worker_is_retired_by_the_next_sweep(case: NativeAcceptance) -> None:
    """A worker that dies holds nothing: its holds file is ignored and removed, and the next
    sweep of a live worker retires its entries."""
    document = case.create()
    dead_path, dead = _lut(case, "dead", 2)
    _import(case, document, "lut", dead_path, "Dead")
    survivor = _second_worker(case, "survivor")
    case.assertEqual(_names(case), {dead})
    case.worker.process.kill()
    case.worker.process.wait(timeout=10)
    own_path, own = _lut(case, "own", 3)
    created = _on(case, survivor, "scene.create", None, **SCENE)["document_id"]
    _import_on(case, survivor, created, own_path, "Own")
    case.assertEqual(_names(case), {own}, "the killed worker's entry stayed")
    holds = _store(case) / ".holds"
    case.assertEqual(len(list(holds.iterdir())), 1, "only the live worker keeps a holds file")


@acceptance_case(worker_only=CRASH)
def resource_retirement_crash_leaves_a_consistent_store(case: NativeAcceptance) -> None:
    """A worker that dies between renaming entries away and removing them leaves them unreachable
    under their names; the next worker's start removes them, and what another worker holds is
    intact."""
    keeper = _second_worker(case, "keeper")
    kept_path, kept = _lut(case, "kept", 2)
    held = _on(case, keeper, "scene.create", None, **SCENE)["document_id"]
    _import_on(case, keeper, held, kept_path, "Kept")
    restart(case, "crashing", "--test-write-fault", "resources:retire:crash")
    document = case.create()
    dropped_path, dropped = _lut(case, "dropped", 3)
    cache_row = _import(case, document, "particle_cache", particle_cache(case.inputs / "c"), "Rain")
    _import(case, document, "lut", kept_path, "Kept")
    _import(case, document, "lut", dropped_path, "Dropped")
    case.assertEqual(_names(case), {kept, dropped, cache_row["sha256"]})
    discard = case.write_params(document, {})
    with case.assertRaises(RuntimeError):
        case.worker.call("scene.discard", discard)
    case.assertEqual(case.worker.process.wait(timeout=30), CRASH_EXIT_CODE)
    case.assertEqual(_names(case), {kept}, "an entry kept its name between plan and removal")
    case.assertEqual(len(_retired(case)), 2)
    restart(case, "after-crash")
    case.assertEqual(case.success("automation.list_documents", {})["documents"], [])
    case.assertEqual(_retired(case), [], "the start sweep left a retired folder")
    case.assertEqual(_names(case), {kept})
    listed = _on_list(case, keeper, held)
    case.assertEqual([row["status"] for row in listed], ["ok"])
    reopened = case.create()
    _import(case, reopened, "lut", dropped_path, "Dropped")
    case.assertEqual(_names(case), {kept, dropped})


@acceptance_case(worker_only=CRASH)
def resource_retirement_stopped_after_the_plan_is_finished_by_the_next_sweep(
    case: NativeAcceptance,
) -> None:
    """A sweep stopped between the renames and the removal still answers its request; the
    renamed folders stay unreachable by name until a later sweep removes them."""
    restart(case, "stopped", "--test-write-fault", "resources:retire")
    document = case.create()
    first_path, first = _lut(case, "first", 2)
    _import(case, document, "lut", first_path, "First")
    case.mutate("scene.discard", document)
    case.assertEqual(_names(case), set(), "an entry kept its name between plan and removal")
    case.assertEqual(len(_retired(case)), 1)
    second_document = case.create()
    second_path, second = _lut(case, "second", 3)
    _import(case, second_document, "lut", second_path, "Second")
    case.assertEqual(_retired(case), [], "a later sweep left the retired folder")
    case.assertEqual(_names(case), {second})
    case.assertNotEqual(first, second)


def _on_list(case: NativeAcceptance, worker: Worker, document: str) -> list[dict[str, Any]]:
    response = worker.call("resource.list", {"document_id": document, "verify": True})
    case.assertNotIn("error", response, response)
    return response["result"]["resources"]


@acceptance_case(worker_only=SECOND_WORKER)
def resource_store_staging_of_a_dead_worker_is_removed(case: NativeAcceptance) -> None:
    """A staging folder is named for the worker that made it: one of a worker that is gone
    is removed at the next start, one of a live worker and one without an owner are not."""
    # The sweep is part of the store: a build that declares it unavailable has nothing to remove.
    skip_unbuilt_area(case, "resource_store")
    case.success("automation.list_documents", {})
    runtimes = sorted(path.name for path in case.workspace.glob("runtime_*"))
    case.assertEqual(len(runtimes), 1, runtimes)
    store = _store(case)
    store.mkdir()
    suffix = "-" + "0" * 32
    alive = store / (".staging-" + runtimes[0].removeprefix("runtime_") + suffix)
    dead = store / (".staging-" + "12345678-1234-4234-8234-123456789abc" + suffix)
    unowned = store / (".staging-" + "0" * 32)
    for folder in (alive, dead, unowned):
        (folder / "data").mkdir(parents=True)
    _second_worker(case, "second")
    case.assertTrue(alive.exists(), "a live worker's staging folder was removed")
    case.assertFalse(dead.exists(), "a dead worker's staging folder was kept")
    case.assertTrue(unowned.exists(), "a staging folder without an owner was removed")


@acceptance_case(worker_only=SECOND_WORKER)
def resource_retirement_handles_two_thousand_entries(case: NativeAcceptance) -> None:
    """With 2,000 unheld entries in the store, resource.list and scene.summary answer within 50 ms
    of what they take without them, measured in the same window, and without reading the store (it
    is made unreadable meanwhile); the start of another worker retires exactly the 2,000, within
    10 s, and keeps the entry a live worker's document holds and the one a job's snapshot manifest
    names."""
    document = case.create()
    lut, kept = _lut(case, "kept", 2)
    _import(case, document, "lut", lut, "Kept")
    store = _store(case)
    baseline = min(_answer_time(case, document) for _attempt in range(ANSWER_ROUNDS))
    for number in range(UNHELD_ENTRIES):
        name = hashlib.sha256(f"unheld-{number}".encode()).hexdigest() + ".cube"
        _write(store / name, b"x")
    named = hashlib.sha256(b"named by a job").hexdigest() + ".cube"
    _write(store / named, b"x")
    manifest = {"resources": [{"entry": named, "location": "store"}]}
    _write(
        case.workspace / "renders" / "job_fabricated" / "snapshot" / "manifest.json",
        json.dumps(manifest).encode(),
    )
    case.assertEqual(len(_names(case)), UNHELD_ENTRIES + 2)
    os.chmod(store, 0)
    try:
        answers = [_answer_time(case, document) for _attempt in range(ANSWER_ROUNDS)]
    finally:
        os.chmod(store, 0o755)
    case.assertLess(min(answers), baseline + ANSWER_ADDED_SECONDS, (baseline, answers))
    started = time.monotonic()
    _second_worker(case, "second")
    case.assertLess(time.monotonic() - started, START_SWEEP_SECONDS)
    case.assertEqual(_names(case), {kept, named})
    case.assertEqual(_retired(case), [])
    case.assertEqual(_list(case, document, verify=True)["resources"][0]["status"], "ok")


def _answer_time(case: NativeAcceptance, document: str) -> float:
    """Seconds resource.list and scene.summary take, the slower of the two."""
    slowest = 0.0
    for method in ("resource.list", "scene.summary"):
        started = time.perf_counter()
        case.success(method, {"document_id": document})
        slowest = max(slowest, time.perf_counter() - started)
    return slowest
