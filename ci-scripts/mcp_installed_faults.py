"""Failure injection on the installed application: journal, publication, disk, link and cancel
windows (ARC-16).

Usage:
  mcp_installed_faults.py --archive GroundZero-<version>-<platform>.<dmg|zip> --output DIR
      [--case NAME ...] [--keep] [--windows-mesa DIR]
  mcp_installed_faults.py --list

The archive is the one mcp_release_package.py made (the disk image on macOS, the zip on
Windows). It is installed once, as mcp_install_cases.py installs it, and every case runs
the installed Node.js and the installed adapter exactly as a client's configuration does, as a
person with a home folder of their own: a heavy scene is built and saved or rendered through
MCP, a fault is injected into the running worker, and the case then requires what recovery
must show (see mcp_installed_rig.py): the journal recovers with its history intact, no package is
half written, an exact retry never runs twice, the next call works, the person's own files and
earlier package are untouched, and no process of the faulted run is left.

No fault uses a hook in the application. The release build is made without the test options of
the acceptance suite (`--test-write-fault` and the rest are refused by the installed worker;
the case `no_test_hooks` runs it to show so). Faults come from outside, from what any other
process or the machine can do to a running application:

  - a kill (SIGKILL, TerminateProcess) of the worker or the adapter, made at a moment read from
    the files the application itself writes: its journal records, its staging folder, the
    folder it publishes into, a job's frame files;
  - a hold of the journal's lock file, as a second worker on the workspace would take it. Every
    journal append needs that lock, and the kernel frees it when its holder dies, so the worker
    waits at its next append and can be killed exactly there: before it admits an operation, or
    after it staged a whole package and before it records its intent to publish;
  - a suspension of the worker (SIGSTOP and SIGCONT, NtSuspendProcess and NtResumeProcess), as
    a debugger or the system does. Between its intent record and the rename no append waits for
    a lock, and that work, like the registration and the outcome after the rename, takes less
    time than reading the journal does, so the worker is run in steps of microseconds and its
    files are read while it is suspended: the kill lands in the state that was read;
  - a disk of a few megabytes (a mounted disk image on macOS, a virtual disk on Windows) that is
    filled, and folders made read-only with the system's own permissions;
  - the client's side of the link: hanging up, cancelling a request, a job.cancel;
  - a torn last journal line, written while no worker runs, as a crash in the middle of an
    append leaves it (the one fault that cannot be timed from outside).

A window that timing can miss is struck up to five times; every strike gets the full recovery
checks, and the case passes when one hit the window it is named for.

Each case is one row of FAULTS: the window, the fault, how it is injected and what is checked.
`--list` prints them. Cases write their evidence into report.json, which is rewritten after
every case, so a run that is stopped or fails outside a case still leaves the rows it has.
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
import tempfile
import time
import traceback
from collections.abc import Callable, Generator
from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from mcp_install_cases import (
    RENDERER,
    annotate,
    difference,
    editor_program,
    environment,
    make_read_only,
    make_writable,
    remove_work,
    renderer_folder,
    require,
    snapshot,
    unpack,
    write_report,
)
from mcp_installed_disk import Unsupported, Volume, fill, small_volume, wait_for_space
from mcp_installed_rig import Attempt, Context, Rig, Scene, reach_window
from mcp_installed_session import (
    Reply,
    Session,
    Stepper,
    descendants,
    lineage,
    native_workers,
    process_table,
    wait_for,
    worker_rows,
    workers_gone,
)
from mcp_installed_state import (
    JournalHold,
    JournalTail,
    journal_directory,
    operation_types,
    package_problems,
    segment_bytes,
    staged_manifest_is_stored,
    staging_folders,
    staging_has_files,
)
from mcp_release_package import sha256_file

HOLD_SECONDS = 1.0
STRIKE_SECONDS = 90.0
# The steps of a stepped strike, in seconds (see strike_at). The digest of the staged files that
# follows the approach takes milliseconds, so an approach step stays well below that.
APPROACH_STEP = 0.0002
LONGEST_APPROACH_STEP = 0.0008
LONGEST_STEP = 0.01
PATIENCE_SECONDS = 3.0
TERMINAL = {"completed", "failed", "canceled", "deadline_exceeded"}
ROOT_STAGING = ".groundzero-staging-"
CANCEL_DELAYS = (0.0, 0.003, 0.01, 0.03, 0.1)
WRITE_REFUSALS = {"package_write_failed", "partially_applied"}
OUTPUT_ROOTS = "output_roots"
HOOK_OPTIONS = (
    ("--test-write-fault", "journal:before-admit:crash"),
    ("--test-render-fault", "hold-publication"),
    ("--test-publish-fault", "racing_destination"),
    ("--test-journal-limits", "small"),
    ("--test-fault-operation", "any-operation"),
)


@contextmanager
def person(context: Context, name: str) -> Generator[Rig]:
    """Start a person with files of their own and one package already published."""
    with Rig(context, name) as rig:
        rig.seed()
        yield rig


def native_error(reply: Reply, what: str) -> dict[str, Any]:
    """Return a call's error after requiring it to be a typed refusal of the worker.

    A native code is lower case; an adapter code (WORKER_UNAVAILABLE) means the worker was lost.
    """
    require(reply.error is not None, f"{what} succeeded")
    assert reply.error is not None
    code = str(reply.error["code"])
    require(code == code.lower(), f"{what} was not a typed refusal of the worker: {reply.error}")
    return reply.error


# --- strikes at the journal and publication windows ---------------------------------------


def staged_or_done(rig: Rig, attempt: Attempt) -> bool:
    """Whether the save has begun to stage a package, or has already published it."""
    return staging_has_files(rig.workspace) or attempt.target.exists()


def admitted_or_done(rig: Rig, attempt: Attempt) -> bool:
    """Whether the journal holds the save's admission, or the save has already published."""
    return "admit" in operation_types(rig.workspace, attempt.operation) or attempt.target.exists()


def advance(
    stepper: Stepper, arrived: Callable[[], bool], step: float, longest: float
) -> tuple[bool, float]:
    """Step the worker until `arrived` holds; return whether it did, and the last step.

    A step too short for this machine to get the worker running in would never arrive, so a
    step that has not arrived in PATIENCE_SECONDS is doubled, up to `longest`.
    """
    deadline = time.monotonic() + STRIKE_SECONDS
    while not stepper.run_until(arrived, PATIENCE_SECONDS, step):
        if time.monotonic() > deadline:
            return False, step
        step = min(step * 2, longest)
    return True, step


def strike_at(rig: Rig, attempt: Attempt, arrived: Callable[[], bool]) -> None:
    """Send the save, run the worker in steps and kill it, suspended, where `arrived` first holds.

    The worker runs in steps of a fifth of a millisecond until it has staged the package, read
    it back and stored its manifest in the journal, which leaves the digest of the staged files
    before the intent record; from there it runs in steps of `attempt.step`. `arrived` is
    called only while the worker is suspended.
    """
    attempt.send()
    step = attempt.step
    with Stepper(attempt.workers) as stepper:
        near, _ = advance(
            stepper,
            lambda: staged_manifest_is_stored(rig.workspace) or arrived(),
            APPROACH_STEP,
            LONGEST_APPROACH_STEP,
        )
        approach = stepper.steps
        if near:
            _, step = advance(stepper, arrived, step, LONGEST_STEP)
        rig.kill_worker(attempt.workers)
    attempt.stepping = {
        "approach_steps": approach,
        "fine_steps": stepper.steps - approach,
        "first_step_us": round(attempt.step * 1e6, 2),
        "last_step_us": round(step * 1e6, 2),
    }


def strike_before_admit(rig: Rig, attempt: Attempt) -> None:
    """Hold the journal, send the save, and kill the worker while it waits to admit it."""
    with JournalHold(rig.workspace):
        attempt.send()
        time.sleep(HOLD_SECONDS)
        types = operation_types(rig.workspace, attempt.operation)
        require(not types, f"the worker admitted the save while the journal was held: {types}")
        rig.kill_worker(attempt.workers)


def strike_while_staging(rig: Rig, attempt: Attempt) -> None:
    """Kill the worker when the first file of the package is in its staging folder."""
    attempt.send()
    wait_for(lambda: staged_or_done(rig, attempt), STRIKE_SECONDS)
    rig.kill_worker(attempt.workers)


def strike_after_staging(rig: Rig, attempt: Attempt) -> None:
    """Hold the journal once the save is admitted; kill the worker with a whole package staged.

    The worker stages and verifies the package, then waits to record its intent to publish.
    """
    attempt.send()
    wait_for(lambda: admitted_or_done(rig, attempt), STRIKE_SECONDS)
    with JournalHold(rig.workspace):
        wait_for(lambda: staging_is_whole_or_done(rig, attempt), STRIKE_SECONDS)
        time.sleep(HOLD_SECONDS)
        rig.kill_worker(attempt.workers)


def staging_is_whole_or_done(rig: Rig, attempt: Attempt) -> bool:
    """Whether a staged package has its manifest, or the save has already published."""
    manifests = [folder / "manifest.json" for folder in staging_folders(rig.workspace)]
    return any(path.is_file() for path in manifests) or attempt.target.exists()


def strike_after_intent(rig: Rig, attempt: Attempt) -> None:
    """Kill the worker at the step that put the intent in the journal, before the rename."""
    tail = JournalTail(rig.workspace, attempt.operation)
    strike_at(rig, attempt, lambda: "intent" in tail.read() or attempt.target.exists())


def strike_after_rename(rig: Rig, attempt: Attempt) -> None:
    """Kill the worker at the step that put the package in place, before it registers it."""
    strike_at(rig, attempt, attempt.target.exists)


def strike_after_registration(rig: Rig, attempt: Attempt) -> None:
    """Kill the worker at the step that registered the package, before it records the outcome."""
    tail = JournalTail(rig.workspace, attempt.operation)
    strike_at(rig, attempt, lambda: "package" in tail.read())


def strike_after_outcome(rig: Rig, attempt: Attempt) -> None:
    """Kill the worker as soon as the journal holds the save's outcome."""
    attempt.send()
    wait_for(lambda: "outcome" in operation_types(rig.workspace, attempt.operation), STRIKE_SECONDS)
    rig.kill_worker(attempt.workers)


def case_kill_before_admit(context: Context) -> dict[str, Any]:
    """The worker is killed waiting to append the admission of a save."""
    with person(context, "kill-before-admit") as rig:
        return reach_window(rig, "not_admitted", strike_before_admit, levels=1, side=64)


def case_kill_while_staging(context: Context) -> dict[str, Any]:
    """The worker is killed with part of a package in its staging folder."""
    with person(context, "kill-while-staging") as rig:
        return reach_window(rig, "staging_partial", strike_while_staging)


def case_kill_after_staging(context: Context) -> dict[str, Any]:
    """The worker is killed with a whole package staged and no intent recorded."""
    with person(context, "kill-after-staging") as rig:
        return reach_window(rig, "staging_complete", strike_after_staging)


def case_kill_after_intent(context: Context) -> dict[str, Any]:
    """The worker is killed with the intent recorded and the package not yet renamed."""
    with person(context, "kill-after-intent") as rig:
        return reach_window(rig, "intent_recorded", strike_after_intent)


def case_kill_after_rename(context: Context) -> dict[str, Any]:
    """The worker is killed with the package renamed into place and not yet registered."""
    with person(context, "kill-after-rename") as rig:
        return reach_window(rig, "renamed", strike_after_rename)


def case_kill_after_registration(context: Context) -> dict[str, Any]:
    """The worker is killed with the package in place and registered, and no outcome recorded."""
    with person(context, "kill-after-registration") as rig:
        return reach_window(rig, "registered", strike_after_registration)


def case_kill_after_outcome(context: Context) -> dict[str, Any]:
    """The worker is killed as the outcome reaches the journal."""
    with person(context, "kill-after-outcome") as rig:
        return reach_window(rig, "committed", strike_after_outcome)


def case_torn_journal_tail(context: Context) -> dict[str, Any]:
    """A last journal line is torn, as a crash in the middle of an append leaves it."""
    with person(context, "torn-tail") as rig:
        session = rig.session()
        rig.scene(session)
        session.close()
        rig.require_no_processes()
        last = max(segment_bytes(rig.workspace))
        path = journal_directory(rig.workspace) / last
        torn = path.read_bytes().splitlines(keepends=True)[-1][:-21]
        with path.open("ab") as stream:
            stream.write(torn)
        before = segment_bytes(rig.workspace)
        session, recovery = rig.successor(before)
        cut = recovery["truncated_tail_bytes"]
        require(0 < cut <= len(torn), f"the torn {len(torn)} bytes were cut as {cut}: {recovery}")
        quarantine = journal_directory(rig.workspace) / "quarantine"
        require(list(quarantine.glob("tail-*")), "the cut tail was not kept in quarantine")
        proof = rig.finish(session)
        return {"torn_bytes": len(torn), "cut_bytes": cut, **proof}


# --- disk faults ----------------------------------------------------------------------------


def left_staging(folders: list[Path]) -> list[str]:
    """Describe staging a failed save left: each entry, its size, and whether it can be removed.

    A file Windows cannot remove at once is open in some process: a sharing violation (32)
    names a handle that does not share deletion, such as a writer the worker still holds; an
    access denial (5) a file already marked for deletion while another handle is open. Trying
    the removal here says which, where a listing alone cannot.

    Args:
        folders: The staging folders that are still there.
    """
    lines: list[str] = []
    for folder in folders:
        lines.append(f"{folder.name}/")
        for path in sorted(folder.rglob("*")):
            relative = path.relative_to(folder).as_posix()
            if path.is_dir():
                lines.append(f"  {relative}/")
                continue
            size = path.stat().st_size
            try:
                path.unlink()
                removable = "removable"
            except OSError as error:
                removable = f"not removable: {error}"
            lines.append(f"  {relative} ({size} bytes, {removable})")
    return lines


def disk_full_run(context: Context, volume: Volume) -> dict[str, Any]:
    """Fill the volume under a worker that is about to save a package, and recover."""
    workspace = volume.mount / "workspace"
    workspace.mkdir()
    with Rig(context, "disk-full") as rig:
        rig.use_workspace(workspace)
        rig.seed()
        session = rig.session()
        scene = rig.scene(session, levels=4, side=512)
        target = workspace / "copy-full"
        rig.known.add(target.name)
        operation = rig.next_operation("save")
        request = {
            "document_id": scene.document,
            "expected_revision": scene.revision,
            "directory": str(target),
            "operation_id": operation,
        }
        filler = fill(volume.mount, leave=128 * 1024)
        error = native_error(session.call("scene.save_copy", request), "the save on a full disk")
        require(not target.exists(), "a package was published on a full disk")
        left = staging_folders(workspace)
        require(
            not left,
            f"staging was left on a full disk after {error['code']} ({error.get('details')}):\n"
            + "\n".join(left_staging(left)),
        )
        filler.unlink()
        require(wait_for_space(volume.mount, 16 << 20), "the volume did not give its space back")
        session.close()
        rig.require_no_processes()
        session, _recovery = rig.successor(segment_bytes(workspace))
        answer = session.call("operation.status", {"operation_id": operation})
        state = answer.require_data("operation.status")["state"]
        require(state in {"failed", "interrupted", "not_found"}, f"the refused save is {state}")
        proof = rig.finish(session)
        return {"error": error["code"], "state": state, **proof}


def case_disk_full(context: Context) -> dict[str, Any]:
    """The disk fills while a package is staged."""
    volume = small_volume(context.work, "full-disk")
    try:
        return disk_full_run(context, volume)
    finally:
        volume.detach()


def case_read_only_destination(context: Context) -> dict[str, Any]:
    """A package is saved into a folder nobody can write, and onto a name already taken."""
    with person(context, "read-only-destination") as rig:
        session = rig.session()
        scene = rig.scene(session, levels=1)
        locked = rig.workspace / "locked"
        taken = rig.workspace / "taken"
        for folder in (locked, taken):
            folder.mkdir()
            rig.known.add(folder.name)
        (taken / "keep.txt").write_text("keep", encoding="utf-8")
        make_read_only(locked)
        rig.stack.callback(make_writable, locked)
        if sys.platform != "win32" and os.access(locked, os.W_OK):
            raise Unsupported("the folder stays writable for this user (running as root?)")
        pinned = {"document_id": scene.document, "expected_revision": scene.revision}
        first = session.call(
            "scene.save_copy",
            {**pinned, "directory": str(locked / "copy"), "operation_id": rig.next_operation("a")},
        )
        code = native_error(first, "the save into a read-only folder")["code"]
        require(code in WRITE_REFUSALS, f"the save into a read-only folder failed with {code}")
        require(list(locked.iterdir()) == [], "the read-only folder gained a file")
        second = session.call(
            "scene.save_copy",
            {**pinned, "directory": str(taken), "operation_id": rig.next_operation("b")},
        )
        second.require_error("the save onto a taken name", "already_exists")
        require([p.name for p in taken.iterdir()] == ["keep.txt"], "the taken folder changed")
        require(not staging_folders(rig.workspace), "a refused save left staging")
        rig.save(session, scene, "after-refusals")
        make_writable(locked)
        before = segment_bytes(rig.workspace)
        session.close()
        rig.require_no_processes()
        session, _recovery = rig.successor(before)
        return {"read_only": code, "taken": second.code, **rig.finish(session)}


def case_read_only_journal(context: Context) -> dict[str, Any]:
    """The journal folder cannot be written: writes are refused, reads answer, and it recovers."""
    with person(context, "read-only-journal") as rig:
        folder = journal_directory(rig.workspace)
        before = segment_bytes(rig.workspace)
        make_read_only(folder)
        rig.stack.callback(make_writable, folder)
        session = rig.session()
        status = session.call("journal.status", {}).require_data("journal.status")
        require(status["available"] is False, f"a read-only journal is available: {status}")
        request = {"name": "Refused", "operation_id": rig.next_operation("create")}
        session.call("scene.create", request).require_error("scene.create", "journal_unavailable")
        listed = session.call("automation.list_documents", {}).require_data("list_documents")
        require(listed["documents"] == [], f"a scene was made without a journal: {listed}")
        session.call("automation.capabilities", {"limit": 1}).require_data("capabilities")
        session.close()
        rig.require_no_processes()
        require(segment_bytes(rig.workspace) == before, "the journal changed while read-only")
        make_writable(folder)
        session, _recovery = rig.successor(before)
        return {"reason": status.get("unavailable_reason"), **rig.finish(session)}


def staging_in_root(root: Path) -> list[str]:
    """Return the staging containers of a save that sit in an output root."""
    return sorted(name for name in os.listdir(root) if name.startswith(ROOT_STAGING))


def case_output_root_publication(context: Context) -> dict[str, Any]:
    """The worker is killed copying a package into an output root, the person's folder."""
    with person(context, "output-root") as rig:
        root = context.work / "deliveries-output-root"
        root.mkdir()
        rig.extra = ["--output-root", f"deliveries={root.resolve()}"]
        attempt = rig.begin("root", levels=4)
        attempt.arguments.update(directory="pkg", root="deliveries")
        if OUTPUT_ROOTS in unavailable_areas(attempt.session):
            return output_root_unavailable(rig, attempt, root)
        attempt.send()
        wait_for(lambda: bool(staging_in_root(root)) or (root / "pkg").exists(), STRIKE_SECONDS)
        rig.kill_worker(attempt.workers)
        rig.in_flight(attempt, True)
        attempt.session.close()
        rig.require_no_processes()
        left_by_kill = len(staging_in_root(root))
        session, _recovery = rig.successor(segment_bytes(rig.workspace))
        evidence = root_publication_recovered(session, attempt, root)
        return {"staging_left_by_kill": left_by_kill, **evidence, **rig.finish(session)}


def unavailable_areas(session: Session) -> list[str]:
    """Return the areas the worker's build declares it does not have (automation.capabilities)."""
    told = session.call("automation.capabilities", {"limit": 1}).require_data("capabilities")
    return [str(area) for area in told.get("unavailable_areas", [])]


def output_root_unavailable(rig: Rig, attempt: Attempt, root: Path) -> dict[str, Any]:
    """Hold a build that declares it has no output roots to that declaration.

    A build that lists output_roots under unavailable_areas (every platform builds it now)
    has no publication into the person's folder to interrupt. The save must be refused by
    the worker with the area named, nothing may reach the folder, and the session must go
    on working.

    Args:
        rig: The person.
        attempt: The prepared save into the output root.
        root: The person's delivery folder.
    """
    reply = attempt.session.call("scene.save_copy", attempt.arguments)
    error = native_error(reply, "the save into an output root this build does not have")
    area = error.get("details", {}).get("unavailable_area")
    require(area == OUTPUT_ROOTS, f"the refusal does not name the missing area: {error}")
    require(not os.listdir(root), f"the refused save wrote into the root: {os.listdir(root)}")
    proof = rig.finish(attempt.session)
    return {"refused": error["code"], "unavailable_area": area, **proof}


def root_publication_recovered(session: Session, attempt: Attempt, root: Path) -> dict[str, Any]:
    """Require a killed save into an output root to be settled and its folder to be clean."""
    answer = session.call("operation.status", {"operation_id": attempt.operation})
    answer = answer.require_data("operation.status")
    state = answer["state"]
    require(state in {"interrupted", "completed"}, f"the save is {state}: {answer}")
    require(not staging_in_root(root), f"staging was left in the output root: {os.listdir(root)}")
    published = (root / "pkg").exists()
    if state == "interrupted":
        verdict = answer["verdict"]
        require(verdict["reconciled"] is True, f"the verdict was not reconciled: {verdict}")
        require(
            published == (verdict["kind"] == "published"), f"verdict and folder differ: {verdict}"
        )
        session.call("scene.save_copy", attempt.arguments).require_error(
            "the retry", "operation_interrupted"
        )
    else:
        require(published, "the save completed but its package is not in the output root")
    if published:
        problems = package_problems(root / "pkg")
        require(not problems, f"the package in the output root is not whole: {problems}")
    return {"state": state, "published": published}


# --- the client's side of the link ----------------------------------------------------------


def strike_adapter_killed(rig: Rig, attempt: Attempt) -> None:
    """Kill the adapter process while the worker stages a package."""
    attempt.send()
    wait_for(lambda: staged_or_done(rig, attempt), STRIKE_SECONDS)
    attempt.session.kill_adapter()
    require(workers_gone(rig.app, rig.workspace, 30), "the worker outlived its killed adapter")


def strike_client_hangs_up(rig: Rig, attempt: Attempt) -> None:
    """Close the client's side of the link while the worker stages a package."""
    attempt.send()
    wait_for(lambda: staged_or_done(rig, attempt), STRIKE_SECONDS)
    attempt.session.disconnect()
    require(attempt.session.wait_for_exit(30), "the adapter did not end after the client left")
    require(workers_gone(rig.app, rig.workspace, 30), "the worker outlived its client")


def case_adapter_killed(context: Context) -> dict[str, Any]:
    """The adapter is killed in the middle of a save."""
    with person(context, "adapter-killed") as rig:
        return reach_window(rig, None, strike_adapter_killed, reply_expected=False)


def case_client_hangs_up(context: Context) -> dict[str, Any]:
    """The client disconnects in the middle of a save."""
    with person(context, "client-hangs-up") as rig:
        return reach_window(rig, None, strike_client_hangs_up, reply_expected=False)


def case_request_cancelled(context: Context) -> dict[str, Any]:
    """The client cancels a save's request while the worker waits to admit it."""
    with person(context, "request-cancelled") as rig:
        attempt = rig.begin("cancelled", levels=1, side=64)
        session = attempt.session
        with JournalHold(rig.workspace):
            attempt.send()
            time.sleep(HOLD_SECONDS)
            assert attempt.call is not None
            session.abandon(attempt.call)
            time.sleep(HOLD_SECONDS)
        done = wait_for(
            lambda: "outcome" in operation_types(rig.workspace, attempt.operation), STRIKE_SECONDS
        )
        require(done, "the cancelled request's save never finished: it is abandoned, not undone")
        answer = session.call("operation.status", {"operation_id": attempt.operation})
        require(answer.require_data("operation.status")["state"] == "completed", "not completed")
        problems = package_problems(attempt.target)
        require(not problems, f"the package is not whole: {problems}")
        before = snapshot(attempt.target)
        session.call("scene.save_copy", attempt.arguments).require_data("the retry")
        changes = difference(before, snapshot(attempt.target))
        require(not any(changes.values()), f"the retry changed the package: {changes}")
        copies = sorted(path.name for path in rig.workspace.glob("copy-*"))
        require(copies == [attempt.target.name], f"the retry made another copy: {copies}")
        return {"state": "completed", **rig.finish(session)}


# --- cancel windows of render jobs ------------------------------------------------------------


def job_record(session: Session, job: str) -> dict[str, Any]:
    """Read a job's record."""
    return session.call("job.status", {"job_id": job}).require_data("job.status")


def wait_terminal(session: Session, job: str, seconds: float = 120.0) -> dict[str, Any]:
    """Poll a job until it is in a terminal state and return its record."""
    deadline = time.monotonic() + seconds
    while True:
        record = job_record(session, job)
        if record["status"] in TERMINAL:
            return record
        require(time.monotonic() < deadline, f"job {job} is still {record['status']}")
        time.sleep(0.02)


# The most frames an image-sequence render takes (render.capabilities max_frames).
SEQUENCE_FRAMES = 120


def submit(rig: Rig, session: Session, scene: Scene, frames: int, size: int) -> str:
    """Start a render of `frames` frames and return its job id."""
    result = rig.edit(
        session,
        scene,
        "render.submit",
        start_frame=0,
        end_frame=frames - 1,
        width=size,
        height=size,
    )
    return str(result["job_id"])


def helper_processes(rig: Rig) -> set[int]:
    """Return the processes below the worker, which a finished job must not leave behind."""
    workers = native_workers(rig.app, rig.workspace)
    return descendants(process_table(), workers[0]) if workers else set()


def require_atomic(
    rig: Rig, session: Session, job: str, record: dict[str, Any], frames: int
) -> str:
    """Require a terminal job to have published everything or nothing; return which."""
    require(record["writers_closed"] is True, f"the job's writers are still open: {record}")
    if record["status"] == "completed":
        result = session.call("job.result", {"job_id": job}).require_data("job.result")
        published = rig.workspace / record["outputs"]["directory"] / "frames"
        listed = {entry["sha256"] for entry in result["artifacts"]}
        found = {sha256_file(path) for path in published.iterdir()}
        require(len(result["artifacts"]) == frames, f"{len(result['artifacts'])} artifacts")
        require(listed == found, "a published frame is not the artifact the job reported")
        return "completed"
    folder = rig.workspace / "renders" / job
    require(record["status"] == "canceled", f"the job ended {record['status']}: {record}")
    require(not folder.exists(), "a canceled job left its output folder")
    refusal = session.call("job.result", {"job_id": job})
    refusal.require_error("job.result of a canceled job", "artifacts_unavailable")
    return "canceled"


def prove_render(rig: Rig, session: Session, scene: Scene) -> None:
    """Require the next render to work: a preview frame completes."""
    result = rig.edit(session, scene, "render.preview", frame=0, width=32, height=32)
    record = wait_terminal(session, str(result["job_id"]))
    require(record["status"] == "completed", f"the next render ended {record['status']}")


def case_cancel_before_commit(context: Context) -> dict[str, Any]:
    """A job is canceled while it renders frames, long before it publishes."""
    with person(context, "cancel-before-commit") as rig:
        rig.known.add("renders")
        session = rig.session()
        scene = rig.scene(session, frames=SEQUENCE_FRAMES)
        baseline = helper_processes(rig)
        job = submit(rig, session, scene, SEQUENCE_FRAMES, 512)
        running = wait_for(lambda: job_record(session, job)["status"] == "running", 60, 0.02)
        require(running, "the job never reached running")
        rig.write(session, "job.cancel", {"job_id": job})
        record = wait_terminal(session, job)
        outcome = require_atomic(rig, session, job, record, SEQUENCE_FRAMES)
        require(outcome == "canceled", f"the job finished before the cancel took effect: {record}")
        require(record["completed_frames"] < record["frame_count"], "every frame was rendered")
        require(not list(rig.workspace.rglob("frame*.png")), "frames were left by a canceled job")
        settled = wait_for(lambda: helper_processes(rig) == baseline, 15, 0.2)
        require(settled, "a process of the canceled job is still running")
        prove_render(rig, session, scene)
        return {"outcome": outcome, **rig.finish(session)}


def case_cancel_at_commit(context: Context) -> dict[str, Any]:
    """A job is canceled as its last frame is written, while it verifies and publishes."""
    with person(context, "cancel-at-commit") as rig:
        rig.known.add("renders")
        session = rig.session()
        frames = 24
        scene = rig.scene(session, frames=frames)
        outcomes = []
        for delay in CANCEL_DELAYS:
            job = submit(rig, session, scene, frames, 256)
            folder = rig.workspace / "renders" / job / "frames"
            written = wait_for(lambda: len(list(folder.glob("*.png"))) >= frames, 120, 0.0005)
            require(written, f"the job never wrote its {frames} frames")
            time.sleep(delay)
            rig.write(session, "job.cancel", {"job_id": job})
            record = wait_terminal(session, job)
            outcomes.append(require_atomic(rig, session, job, record, frames))
        prove_render(rig, session, scene)
        return {"outcomes": outcomes, **rig.finish(session)}


def case_cancel_after_commit(context: Context) -> dict[str, Any]:
    """A job is canceled after it published: the cancel changes nothing."""
    with person(context, "cancel-after-commit") as rig:
        rig.known.add("renders")
        session = rig.session()
        scene = rig.scene(session, frames=4)
        job = submit(rig, session, scene, 4, 64)
        record = wait_terminal(session, job)
        require(require_atomic(rig, session, job, record, 4) == "completed", f"not done: {record}")
        folder = rig.workspace / record["outputs"]["directory"]
        before = snapshot(folder)
        result = session.call("job.result", {"job_id": job}).require_data("job.result")
        again = rig.write(session, "job.cancel", {"job_id": job})
        require(again["status"] == "completed", f"the cancel changed the job: {again}")
        changes = difference(before, snapshot(folder))
        require(not any(changes.values()), f"the cancel changed the published frames: {changes}")
        same = session.call("job.result", {"job_id": job}).require_data("job.result")
        # The record notes the late request as not effective; nothing else may change.
        noted = same["job"].pop("cancellation")
        result["job"].pop("cancellation")
        require(same == result, "the job's result changed after the cancel")
        require(
            (noted["requested"], noted["effective"]) == (True, False),
            f"the late cancel is not noted as requested and not effective: {noted}",
        )
        return {"outcome": "completed", **rig.finish(session)}


def case_worker_killed_mid_render(context: Context) -> dict[str, Any]:
    """The worker is killed with a job's frames half written."""
    with person(context, "worker-killed-render") as rig:
        rig.known.add("renders")
        session = rig.session()
        scene = rig.scene(session, frames=SEQUENCE_FRAMES)
        # Looked up before the job starts: on Windows the search takes a second or more, in
        # which a job could write its last frame and publish.
        workers = native_workers(rig.app, rig.workspace)
        launchers = worker_launchers(rig, session)
        job = submit(rig, session, scene, SEQUENCE_FRAMES, 512)
        frames = rig.workspace / "renders" / job / "frames"
        started = wait_for(lambda: frames.is_dir() and any(frames.glob("*.png")), 60, 0.005)
        require(started, "the job wrote no frame")
        rig.kill_worker(workers)
        require(launchers_ended(launchers), "the killed worker's supervisor is still there")
        lost = job_record(session, job)
        require(lost["status"] == "unknown", f"the adapter reports the lost job as {lost}")
        require(lost["worker_loss"]["cause"] == "worker_exit", f"the loss cause: {lost}")
        session.close()
        rig.require_no_processes()
        session, _recovery = rig.successor(segment_bytes(rig.workspace))
        answer = job_record(session, job)
        require(answer["status"] == "unknown", f"the successor reports {answer['status']}")
        require(answer["observed_by"] == "journal", f"observed by {answer['observed_by']}")
        require(not (rig.workspace / "renders" / job).exists(), "the lost job's folder remains")
        require(not list(rig.workspace.rglob("frame*.png")), "frames of a lost job remain")
        gone = session.call("job.result", {"job_id": job})
        gone.require_error("job.result of a lost job", "result_unavailable")
        scene = rig.scene(session, frames=2)
        prove_render(rig, session, scene)
        return {"job_status": answer["status"], **rig.finish(session)}


def worker_launchers(rig: Rig, session: Session) -> set[int]:
    """Return the processes between the adapter and its worker: the supervisor on macOS."""
    rows = process_table()
    found: set[int] = set()
    for row in worker_rows(rows, rig.app, rig.workspace):
        found |= lineage(rows, session.process.pid, row.pid) - {row.pid}
    return found


def launchers_ended(launchers: set[int], seconds: float = 30.0) -> bool:
    """Whether the adapter has seen the end of what it started its worker through, within a time.

    The adapter names the cause of a loss when the process it started has ended and its pipes
    are closed. The supervisor outlives a killed worker by some milliseconds; a call that
    reaches the adapter just as the supervisor ends is written into a pipe nobody reads and
    can name the loss a protocol failure. So the case asks for the lost job only once the
    adapter has reaped that process: a process that has ended and is not yet reaped is still
    listed.
    """
    return wait_for(lambda: not launchers & {row.pid for row in process_table()}, seconds, 0.05)


def case_no_test_hooks(context: Context) -> dict[str, Any]:
    """The installed worker refuses every test option the acceptance suite injects faults with."""
    with Rig(context, "no-hooks") as rig:
        folder = context.work / "hook-workspace"
        folder.mkdir()
        for option, value in HOOK_OPTIONS:
            command = [
                str(editor_program(context.app)),
                "--automation-worker",
                "--workspace",
                str(folder),
                option,
                value,
            ]
            shown = subprocess.run(
                command,
                env=environment(rig.home),
                stdin=subprocess.DEVNULL,
                capture_output=True,
                text=True,
                timeout=120,
                check=False,
            )
            require(shown.returncode != 0, f"the installed worker accepted {option}")
            require("invalid_argument" in shown.stderr, f"{option}: {shown.stderr[-400:]}")
        require(not list(folder.iterdir()), "a refused start left files in the workspace")
        return {"refused_options": [option for option, _ in HOOK_OPTIONS]}


# --- the matrix and its runner ------------------------------------------------------------------


@dataclass(frozen=True)
class Fault:
    """One row of the matrix: a window, the fault injected into it, and what is checked."""

    name: str
    window: str
    fault: str
    injection: str
    checked: str
    run: Callable[[Context], dict[str, Any]]


RECOVERY = (
    "journal available and its history byte for byte, operation state and reconciled verdict, "
    "exact retry not re-run, package whole or absent, no staging or stray name, next call works, "
    "user files and earlier package untouched, no process left"
)
# What a struck save is checked for besides, whichever window the strike hit (Rig.recover).
REGISTRATION = "package registered once and open if published, never registered if not"
FAULTS: tuple[Fault, ...] = (
    Fault(
        "no_test_hooks",
        "none: the shipped binary",
        "an acceptance-suite test option passed to the installed worker",
        "the installed program is started with each --test-* option",
        "it refuses every one (invalid_argument) and writes nothing",
        case_no_test_hooks,
    ),
    Fault(
        "kill_before_admit",
        "journal append: admission",
        "worker killed waiting for the journal lock to admit a save",
        "journal lock held from outside, SIGKILL after 1 s with no admit record",
        f"retry executes (document gone); {REGISTRATION}; {RECOVERY}",
        case_kill_before_admit,
    ),
    Fault(
        "kill_while_staging",
        "package staging: partial",
        "worker killed with a first file in the staging folder",
        "SIGKILL when a file appears in runtime_*/package-*",
        f"interrupted, not_published; {REGISTRATION}; {RECOVERY}",
        case_kill_while_staging,
    ),
    Fault(
        "kill_after_staging",
        "package staging: whole, no intent",
        "worker killed with a verified package staged, waiting to record its intent",
        "journal lock held after the admit record, SIGKILL once staging has its manifest",
        f"interrupted, not_published; {REGISTRATION}; {RECOVERY}",
        case_kill_after_staging,
    ),
    Fault(
        "kill_after_intent",
        "publication: intent recorded, not renamed",
        "worker killed after the intent record, while it flushes the package",
        "worker run in steps of microseconds, SIGKILL while it is suspended at the intent record",
        f"interrupted, not_published, target absent; {REGISTRATION}; {RECOVERY}",
        case_kill_after_intent,
    ),
    Fault(
        "kill_after_rename",
        "publication rename, not yet registered",
        "worker killed after the package was renamed into place, before it registered it",
        "worker run in steps of microseconds, SIGKILL while it is suspended at the rename",
        f"interrupted, published, registered once by the recovery, opens; {RECOVERY}",
        case_kill_after_rename,
    ),
    Fault(
        "kill_after_registration",
        "publication registered, journal commit",
        "worker killed after it registered the package, before its outcome",
        "worker run in steps of microseconds, SIGKILL while it is suspended at the package record",
        f"interrupted, published, registered once by the worker and not again, opens; {RECOVERY}",
        case_kill_after_registration,
    ),
    Fault(
        "kill_after_outcome",
        "journal commit: outcome appended",
        "worker killed as the outcome record is written",
        "SIGKILL when the outcome record appears in the journal",
        f"completed, retry returns the recorded result; {REGISTRATION}; {RECOVERY}",
        case_kill_after_outcome,
    ),
    Fault(
        "torn_journal_tail",
        "journal append: torn last line",
        "a crash in the middle of an append",
        "a cut copy of the last record appended to the segment while no worker runs",
        f"tail cut and quarantined, history before it intact; {RECOVERY}",
        case_torn_journal_tail,
    ),
    Fault(
        "disk_full",
        "package staging on a full disk",
        "no space left while the package is written",
        "workspace on a 40 MB disk image or virtual disk, filled to under 1.2 MB of room",
        f"typed refusal, nothing published or staged; {RECOVERY}",
        case_disk_full,
    ),
    Fault(
        "read_only_destination",
        "package publication target",
        "destination folder read-only; destination name taken",
        "chmod or icacls on the folder; a folder with a file already at the name",
        f"package_write_failed and already_exists, folders untouched; {RECOVERY}",
        case_read_only_destination,
    ),
    Fault(
        "read_only_journal",
        "journal append: unwritable journal",
        "the journal folder cannot be written",
        "chmod -R a-w or icacls deny on the journal folder before the worker starts",
        f"journal_unavailable for writes, reads answer, nothing written; {RECOVERY}",
        case_read_only_journal,
    ),
    Fault(
        "output_root_publication",
        "publication into an output root",
        "worker killed copying a package into the person's delivery folder",
        "SIGKILL when the staging container appears in the output root",
        f"no staging left in the root, package whole or absent, reconciled; {RECOVERY}",
        case_output_root_publication,
    ),
    Fault(
        "adapter_killed",
        "link: adapter",
        "adapter process killed in the middle of a save",
        "SIGKILL of the adapter when staging begins",
        f"worker ends with it, any window recovers; {REGISTRATION}; {RECOVERY}",
        case_adapter_killed,
    ),
    Fault(
        "client_hangs_up",
        "link: client",
        "client closes the connection in the middle of a save",
        "the adapter's standard input closed when staging begins",
        f"adapter and worker end, any window recovers; {REGISTRATION}; {RECOVERY}",
        case_client_hangs_up,
    ),
    Fault(
        "request_cancelled",
        "link: MCP cancellation",
        "client cancels a save's request while the worker waits to admit it",
        "journal lock held, notifications/cancelled sent, lock released",
        "the save still runs once and is never rolled back or repeated; package whole; no copy",
        case_request_cancelled,
    ),
    Fault(
        "cancel_before_commit",
        "job cancel: before publication",
        "job.cancel while frames render",
        "job.cancel once the job is running",
        "canceled, nothing published, no process left, next render works",
        case_cancel_before_commit,
    ),
    Fault(
        "cancel_at_commit",
        "job cancel: at publication",
        "job.cancel as the last frame is written",
        "job.cancel at 0 to 100 ms after the last frame file appears, five jobs",
        "each job completed whole or canceled with nothing; never partial",
        case_cancel_at_commit,
    ),
    Fault(
        "cancel_after_commit",
        "job cancel: after publication",
        "job.cancel of a finished job",
        "job.cancel after the job completed",
        "job unchanged, published frames and result byte for byte",
        case_cancel_after_commit,
    ),
    Fault(
        "worker_killed_mid_render",
        "job: worker lost",
        "worker killed with half the frames written",
        "SIGKILL after the first frame file appears",
        "adapter reports unknown with the loss cause, successor reports it from the journal, "
        "no frames kept, next render works",
        case_worker_killed_mid_render,
    ),
)


def run_fault(fault: Fault, context: Context) -> dict[str, Any]:
    """Run one case and return its row of the report."""
    row: dict[str, Any] = {
        "window": fault.window,
        "fault": fault.fault,
        "injection": fault.injection,
        "checked": fault.checked,
    }
    started = time.monotonic()
    try:
        row["evidence"] = fault.run(context)
        row["status"] = "passed"
    except Unsupported as reason:
        row.update(status="skipped", reason=str(reason))
    except Exception as error:
        # Whatever a case raises is that case's failure; the cases after it still run.
        row.update(status="failed", error=f"{error!r}\n{traceback.format_exc()[-5500:]}")
    row["seconds"] = round(time.monotonic() - started, 1)
    return row


def run_cases(
    context: Context, only: list[str] | None, report: dict[str, Any], output: Path
) -> None:
    """Run the cases, each to its end whatever the others did, and fill the report.

    Args:
        context: The archive, the working folder and the installed application.
        only: The case names to run, or None for all.
        report: The report, whose status stays "failed" until every case has run.
        output: The folder the report is written into after every case.
    """
    before = snapshot(context.app)
    for fault in FAULTS:
        if only and fault.name not in only:
            continue
        row = run_fault(fault, context)
        report["cases"][fault.name] = row
        write_report(output, report)
        print(f"{fault.name}: {row['status']} ({row['seconds']} s)", flush=True)
        if row["status"] == "failed":
            print(row["error"], file=sys.stderr, flush=True)
            annotate(fault.name, row["error"])
    changes = difference(before, snapshot(context.app))
    report["application_unchanged"] = not any(changes.values())
    statuses = {row["status"] for row in report["cases"].values()}
    if "failed" not in statuses and report["application_unchanged"]:
        report["status"] = "incomplete" if "skipped" in statuses else "passed"


def print_matrix() -> None:
    """Print the matrix: one block per window."""
    for fault in FAULTS:
        print(f"{fault.name}\n  window:    {fault.window}\n  fault:     {fault.fault}")
        print(f"  injection: {fault.injection}\n  checked:   {fault.checked}")


def parse_arguments(argv: list[str] | None) -> argparse.Namespace:
    """Parse the command line.

    Args:
        argv: The arguments after the program name, or None for sys.argv.
    """
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--archive", type=Path)
    parser.add_argument("--output", type=Path, help="a new folder for the report")
    parser.add_argument("--case", action="append", dest="only", help="run only this case")
    parser.add_argument("--keep", action="store_true", help="keep the working folder")
    parser.add_argument("--list", action="store_true", help="print the matrix and stop")
    parser.add_argument(
        "--windows-mesa",
        type=renderer_folder,
        help="Windows without a graphics card: the folder of Mesa's opengl32.dll",
    )
    arguments = parser.parse_args(argv)
    if not arguments.list and (arguments.archive is None or arguments.output is None):
        parser.error("--archive and --output are required")
    unknown = sorted(set(arguments.only or []) - {fault.name for fault in FAULTS})
    if unknown:
        parser.error(f"unknown cases: {unknown}")
    return arguments


def exit_code(status: str) -> int:
    """Return the exit code of a run: 0 passed, 3 incomplete (a case skipped), 1 otherwise."""
    return {"passed": 0, "incomplete": 3}.get(status, 1)


def main(argv: list[str] | None = None) -> int:
    """Run the matrix against an archive and write report.json.

    Returns:
        0 when every case passed, 1 when one failed, 3 when none failed but one was skipped.
    """
    arguments = parse_arguments(argv)
    if arguments.list:
        print_matrix()
        return 0
    RENDERER.folder = arguments.windows_mesa
    arguments.output.mkdir(parents=True, exist_ok=False)
    work = Path(tempfile.mkdtemp(prefix="gz-faults-")).resolve()
    report: dict[str, Any] = {"archive": arguments.archive.name, "status": "failed", "cases": {}}
    try:
        archive = arguments.archive.resolve(strict=True)
        context = Context(archive, work, unpack(archive, work / "installed"))
        run_cases(context, arguments.only, report, arguments.output)
    except Exception:
        # What stops the run outside a case is reported like a case's failure, not lost.
        report["error"] = traceback.format_exc()[-6000:]
        print(report["error"], file=sys.stderr, flush=True)
        annotate("run", report["error"])
    finally:
        write_report(arguments.output, report)
        remove_work(work, arguments.keep)
    return exit_code(report["status"])


if __name__ == "__main__":
    raise SystemExit(main())
