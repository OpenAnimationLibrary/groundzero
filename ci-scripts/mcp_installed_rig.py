"""The rig of the installed-fault cases: one person on the installed application, and what every
fault ends with.

A fault case injects its fault from outside (a kill, a held journal lock, a full disk, a hang-up)
into the installed worker while it does a real save or render, then calls `Rig.settle`. That
reads what the fault left on disk, names the window it hit, starts a new session on the same
workspace and requires the same things after every fault:

  - the journal recovers: it is available, its earlier records are byte for byte as they were
    (a torn last line is the only thing cut), and the operation has the state and verdict its
    window calls for;
  - nothing is half written: a package folder is there whole or not at all, no staging folder
    and no stray name is left, and only the new worker's private folder remains;
  - a package that is there is registered once, by the worker that published it or, when that
    worker was killed first, by the recovery, and opens; one that is not there is not
    registered;
  - an exact retry never runs the operation a second time;
  - the next call works: a new scene is made, saved and read back;
  - the person's own files, the package published before the fault and the journal's history
    are untouched, and no process of the killed run is left.
"""

from __future__ import annotations

import re
from collections.abc import Callable
from contextlib import ExitStack
from dataclasses import dataclass, field
from pathlib import Path
from types import TracebackType
from typing import Any

from mcp_install_cases import CaseFailure, difference, require, snapshot, user_root
from mcp_installed_session import Session, kill_process, native_workers, workers_gone
from mcp_installed_state import (
    new_names,
    operation_records,
    operation_types,
    package_problems,
    runtime_directories,
    segment_bytes,
    staging_folders,
    staging_is_whole,
    write_noise_png,
)

# Window reached, then the operation's state, its verdict kind and what an exact retry gives:
# an error code, or None for the recorded result.
EXPECTED: dict[str, tuple[str, str | None, str | None]] = {
    "not_admitted": ("not_found", None, "document_not_found"),
    "staging_partial": ("interrupted", "not_published", "operation_interrupted"),
    "staging_complete": ("interrupted", "not_published", "operation_interrupted"),
    "intent_recorded": ("interrupted", "not_published", "operation_interrupted"),
    "renamed": ("interrupted", "published", "operation_interrupted"),
    "registered": ("interrupted", "published", "operation_interrupted"),
    "committed": ("completed", None, None),
}
# The windows that leave the package at its target.
PUBLISHED = {"renamed", "registered", "committed"}
USER_FILES = {
    "config/brush.txt": "# my brushes\n",
    "library/mine/preset.txt": "my preset\n",
    "projects/sandbox/scenes/mine.tnz": "my scene\n",
}
# How long a stepped worker runs between two looks at its files, on the first strike. The work
# between two journal records of a save takes far longer. Each further strike halves the step,
# down to an eighth: shorter steps slow the worker a few hundred times.
FINE_STEP = 0.00002
SCENE = {
    "name": "Fault",
    "width_px": 32,
    "height_px": 32,
    "width_in": 32 / 120,
    "height_in": 32 / 120,
    "frame_rate": 24,
}


@dataclass
class Context:
    """What every case gets: the archive, a working folder and the one installed application."""

    archive: Path
    work: Path
    app: Path


@dataclass
class Scene:
    """A document of the worker and the revision it is at."""

    document: str
    revision: str


@dataclass
class Attempt:
    """One save of a heavy scene, ready to be sent and struck."""

    session: Session
    arguments: dict[str, Any]
    target: Path
    operation: str
    workers: list[int] = field(default_factory=list)
    call: int | None = None
    step: float = FINE_STEP
    stepping: dict[str, Any] = field(default_factory=dict)

    def send(self) -> None:
        """Send the save without waiting for its answer."""
        self.call = self.session.send_call("scene.save_copy", self.arguments)


def classify(workspace: Path, operation: str, target: Path) -> str:
    """Name the window a killed save was in, from what it left on disk.

    Args:
        workspace: The workspace folder.
        operation: The save's operation id.
        target: The folder the save was to publish.

    Returns:
        A key of EXPECTED.
    """
    types = operation_types(workspace, operation)
    if "admit" not in types:
        return "not_admitted"
    if "outcome" in types:
        return "committed"
    if "package" in types:
        return "registered"
    if target.exists():
        return "renamed"
    if "intent" in types:
        return "intent_recorded"
    return "staging_complete" if staging_is_whole(workspace) else "staging_partial"


def torn_allowance(before: dict[str, bytes], truncated: int) -> dict[str, int]:
    """Return how many bytes of each segment must survive: all, less a cut torn tail.

    Args:
        before: The segments' bytes before the new worker started.
        truncated: The bytes the new worker's recovery reported cutting off the last segment.
    """
    names = sorted(before)
    return {
        name: len(before[name]) - (truncated if index == len(names) - 1 else 0)
        for index, name in enumerate(names)
    }


class Rig:
    """One simulated person, the installed application, and the checks that end every fault."""

    def __init__(self, context: Context, name: str) -> None:
        self.context = context
        self.name = name
        self.app = context.app
        self.home = context.work / f"home-{name}"
        (self.home / "tmp").mkdir(parents=True)
        self.inputs = context.work / f"inputs-{name}"
        self.inputs.mkdir()
        self.logs = context.work / f"logs-{name}"
        self.logs.mkdir()
        self.workspace = user_root(self.home) / "mcp-workspace"
        self.explicit = False
        self.extra: list[str] = []
        self.sessions: list[Session] = []
        self.operations = 0
        self.images = 0
        self.known: set[str] = set()
        self.user_files: dict[str, str] = {}
        self.seed_tree: dict[str, str] = {}
        self.stack = ExitStack()
        self.stack.callback(self.reap)

    def __enter__(self) -> Rig:
        return self

    def __exit__(
        self,
        kind: type[BaseException] | None,
        error: BaseException | None,
        trace: TracebackType | None,
    ) -> None:
        self.stack.close()

    # --- processes and sessions -------------------------------------------------------------

    def use_workspace(self, workspace: Path) -> None:
        """Run the next sessions on a workspace of the case's choosing, such as a small volume."""
        self.workspace = workspace
        self.explicit = True

    def session(self) -> Session:
        """Start a session on the installed adapter, as a client's configuration does."""
        arguments = ["--toolsets", "core", "--input-root", str(self.inputs), *self.extra]
        if self.explicit:
            arguments.extend(["--workspace", str(self.workspace)])
        session = Session(
            self.app, self.home, arguments, self.logs / f"adapter-{len(self.sessions) + 1}.log"
        )
        self.sessions.append(session)
        self.stack.callback(session.close)
        session.initialize()
        return session

    def reap(self) -> None:
        """Kill any worker of this workspace that is still running."""
        for pid in native_workers(self.app, self.workspace):
            kill_process(pid)

    def kill_worker(self, pids: list[int] | None = None) -> None:
        """Kill the worker process outright and wait until it is gone.

        Args:
            pids: The worker's identifiers when the case looked them up beforehand, which keeps
                the time from the moment it chose to the kill to a fraction of a millisecond;
                a search of the machine's processes takes tens of milliseconds.
        """
        pids = pids or native_workers(self.app, self.workspace)
        require(pids, "there was no worker process to kill")
        for pid in pids:
            kill_process(pid)
        require(workers_gone(self.app, self.workspace, 15), "the killed worker is still running")

    def require_no_processes(self, seconds: float = 30.0) -> None:
        """Require that no worker of this workspace is left running."""
        left = workers_gone(self.app, self.workspace, seconds)
        require(left, f"a worker of {self.workspace.name} is still running after {seconds} s")

    # --- calls ------------------------------------------------------------------------------

    def next_operation(self, what: str) -> str:
        """Return an operation id no earlier call of this person used."""
        self.operations += 1
        text = f"fault-{self.name}-{what}-{self.operations}"
        return re.sub(r"[^A-Za-z0-9-]", "-", text)

    def write(self, session: Session, tool: str, arguments: dict[str, Any]) -> dict[str, Any]:
        """Call a write tool under a new operation id and return its result."""
        operation = {"operation_id": self.next_operation(tool.replace(".", "-"))}
        return session.call(tool, {**arguments, **operation}).require_data(tool)

    def edit(self, session: Session, scene: Scene, tool: str, **arguments: Any) -> dict[str, Any]:
        """Write to a document at its current revision and follow the revision."""
        pinned = {"document_id": scene.document, "expected_revision": scene.revision}
        result = self.write(session, tool, {**arguments, **pinned})
        if "revision" in result:
            scene.revision = result["revision"]
        return result

    def scene(self, session: Session, levels: int = 0, side: int = 64, frames: int = 0) -> Scene:
        """Make a scene with `levels` imported noise images and, if asked, a colour card.

        No two images of a person are the same, so no two packages have the same manifest: the
        registry names a package by its manifest, and a check of who registered one save's
        package must not be answered by another save's.

        Args:
            session: The session to make it in.
            levels: How many images to import, each in its own column.
            side: The images' width and height in pixels; a package holds each one.
            frames: The length in frames of a colour card, which gives renders something to do.
        """
        created = self.write(session, "scene.create", SCENE)
        scene = Scene(created["document_id"], created["revision"])
        for index in range(levels):
            self.images += 1
            image = self.inputs / f"noise-{side}-{self.images}.png"
            write_noise_png(image, side, self.images)
            level = self.edit(
                session, scene, "level.import", path=str(image), name=f"Noise{index}", dpi=120
            )
            column = self.edit(session, scene, "column.create", name=f"Column{index}")
            self.edit(
                session,
                scene,
                "column.expose",
                column_id=column["column_id"],
                level_id=level["level_id"],
                drawing_id={"number": 1, "suffix": ""},
                start_frame=0,
                length=25,
            )
        if frames:
            self.edit(session, scene, "fx.create", type="colorCardFx", frame_count=frames)
        return scene

    def save(self, session: Session, scene: Scene, name: str) -> Path:
        """Save a scene as a package in the workspace and require the package to be whole."""
        target = self.workspace / name
        self.known.add(name)
        self.edit(session, scene, "scene.save_copy", directory=str(target))
        problems = package_problems(target)
        require(not problems, f"the package {name} is not whole: {problems}")
        return target

    def seed(self) -> None:
        """Give the person state to lose: files of their own and a package already published."""
        stuff = user_root(self.home) / "stuff"
        for relative, text in USER_FILES.items():
            path = stuff / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8")
        session = self.session()
        self.save(session, self.scene(session, levels=1), "seed-copy")
        session.close()
        self.known.update(path.name for path in self.workspace.iterdir())
        self.user_files = snapshot(stuff)
        self.seed_tree = snapshot(self.workspace / "seed-copy")

    def begin(self, label: str, levels: int = 6, side: int = 512) -> Attempt:
        """Make a heavy scene in a new session and prepare, not send, its save."""
        session = self.session()
        scene = self.scene(session, levels=levels, side=side)
        target = self.workspace / f"copy-{label}"
        self.known.add(target.name)
        arguments = {
            "document_id": scene.document,
            "expected_revision": scene.revision,
            "directory": str(target),
            "operation_id": self.next_operation("save"),
        }
        workers = native_workers(self.app, self.workspace)
        require(workers, "the worker that made the scene is not running")
        return Attempt(session, arguments, target, arguments["operation_id"], workers)

    # --- what every fault ends with -----------------------------------------------------------

    def in_flight(self, attempt: Attempt, reply_expected: bool) -> dict[str, Any]:
        """Read the answer the killed save's session gave, and require it to be honest.

        An adapter that is still up answers a call whose worker died with WORKER_UNAVAILABLE,
        outcome_unknown and the operation named in pending_operations; it never invents a
        result. A save that finished before the strike answers with its result.

        Args:
            attempt: The save that was in flight.
            reply_expected: False when the strike killed or hung up the adapter itself.
        """
        assert attempt.call is not None
        if not reply_expected:
            return {"answered": False}
        reply = attempt.session.finish_call(attempt.call, 90)
        if reply.error is None:
            return {"answered": "result"}
        require(reply.code == "WORKER_UNAVAILABLE", f"the in-flight save answered {reply.error}")
        assert reply.error is not None
        details = reply.error["details"]
        pending = [row.get("operation_id") for row in details.get("pending_operations", [])]
        require(details.get("outcome_unknown") is True, f"outcome_unknown is not true: {details}")
        require(attempt.operation in pending, f"the lost operation is not named: {details}")
        return {"answered": "WORKER_UNAVAILABLE"}

    def settle(
        self, attempt: Attempt, *, reply_expected: bool = True
    ) -> tuple[str, dict[str, Any]]:
        """Let a fault finish, read what it left, and check the application recovers from it.

        Args:
            attempt: The save that was struck.
            reply_expected: See `in_flight`.

        Returns:
            The window the fault hit, and the evidence of the checks.
        """
        answered = self.in_flight(attempt, reply_expected)
        attempt.session.close()
        self.require_no_processes()
        window = classify(self.workspace, attempt.operation, attempt.target)
        before = segment_bytes(self.workspace)
        evidence = self.recover(attempt, window, before)
        return window, {**answered, **evidence}

    def require_prefix(self, before: dict[str, bytes], truncated: int) -> None:
        """Require every journal segment to start with the bytes it had, less a cut torn tail."""
        after = segment_bytes(self.workspace)
        for name, length in torn_allowance(before, truncated).items():
            require(name in after, f"the journal segment {name} was removed")
            require(after[name].startswith(before[name][:length]), f"{name} was rewritten")

    def successor(self, before: dict[str, bytes]) -> tuple[Session, dict[str, Any]]:
        """Start a new session after a fault and require the journal to have recovered.

        Args:
            before: The journal segments' bytes as the fault left them.

        Returns:
            The session and the journal's report of its recovery.
        """
        session = self.session()
        journal = session.call("journal.status", {}).require_data("journal.status")
        require(journal["available"] is True, f"the journal is not available: {journal}")
        require(journal["state"] == "ok", f"the journal is {journal['state']}: {journal}")
        recovery = journal["last_recovery"]
        self.require_prefix(before, recovery["truncated_tail_bytes"])
        return session, recovery

    def finish(self, session: Session) -> dict[str, Any]:
        """End a case's checks: nothing left behind, the next call works, nothing of theirs lost.

        Args:
            session: The session that ran the checks; it is closed here.
        """
        self.require_clean()
        proof = self.prove_next_call(session)
        session.close()
        self.require_no_processes()
        self.require_user_state()
        return proof

    def recover(self, attempt: Attempt, window: str, before: dict[str, bytes]) -> dict[str, Any]:
        """Start a new session and require what a recovery from this window must show."""
        state, kind, retry = EXPECTED[window]
        session, recovery = self.successor(before)
        answer = session.call("operation.status", {"operation_id": attempt.operation})
        answer = answer.require_data("operation.status")
        require(answer["state"] == state, f"{window}: operation is {answer['state']}: {answer}")
        self.require_verdict(answer, kind)
        self.require_retry(session, attempt, window, retry)
        registration = self.require_publication(session, attempt, window, recovery)
        proof = self.finish(session)
        result = {"state": state, "verdict": kind, "retry": retry or "recorded_result"}
        return {**result, **registration, **proof}

    def require_verdict(self, answer: dict[str, Any], kind: str | None) -> None:
        """Require an interrupted operation's reconciled verdict, and none for the others."""
        verdict = answer["verdict"]
        if kind is None:
            require(
                verdict is None, f"an operation that is not interrupted has a verdict: {verdict}"
            )
            return
        require(verdict["kind"] == kind, f"the verdict is {verdict['kind']}, not {kind}")
        require(verdict["reconciled"] is True, f"the verdict was not reconciled: {verdict}")
        found = verdict["evidence"]["found"]
        wanted = {"matches"} if kind == "published" else {"absent", "not_applicable"}
        require(found in wanted, f"the verdict found {found}, expected one of {sorted(wanted)}")

    def require_retry(
        self, session: Session, attempt: Attempt, window: str, retry: str | None
    ) -> None:
        """Send the save again, unchanged: it is never run a second time."""
        reply = session.call("scene.save_copy", attempt.arguments)
        if retry is None:
            data = reply.require_data(f"{window}: the retry")
            require(data["receipt"]["source"] == "journal", f"not from the journal: {data}")
            return
        reply.require_error(f"{window}: the retry", retry)

    def require_publication(
        self, session: Session, attempt: Attempt, window: str, recovery: dict[str, Any]
    ) -> dict[str, Any]:
        """Require a published package whole, registered once and open; any other absent.

        The worker registers the package after the rename and before the outcome. Only a worker
        killed between the rename and that record leaves the registration to the recovery, so
        the recovery registers one package from the window `renamed` and none from any other,
        and the journal names the package for the operation once if it is published and never
        if it is not.

        Returns:
            Who registered the package, for the evidence.
        """
        published = window in PUBLISHED
        require(attempt.target.exists() == published, f"{window}: the target's presence is wrong")
        records = operation_records(self.workspace, attempt.operation)
        packages = [record for record in records if record["type"] == "package"]
        recovered = recovery["registered_packages"]
        wanted = 1 if window == "renamed" else 0
        require(
            recovered == wanted,
            f"{window}: the recovery registered {recovered} packages, not {wanted}: {recovery}",
        )
        require(
            len(packages) == int(published),
            f"{window}: the journal registers the package {len(packages)} times: {packages}",
        )
        if not published:
            return {}
        problems = package_problems(attempt.target)
        require(not problems, f"{window}: the published package is not whole: {problems}")
        info = session.call("scene.package_info", {"path": str(attempt.target)})
        info = info.require_data("scene.package_info")
        writer = next(record["w"] for record in records if record["type"] == "admit")
        require_registration(info, packages[0], writer)
        opened = self.write(session, "scene.open", {"path": str(attempt.target)})
        require(
            opened["package_id"] == info["package_id"] and opened["document_id"],
            f"{window}: the published package did not open as itself: {opened}",
        )
        return {"registered_by": "recovery" if recovered else "worker"}

    def require_clean(self) -> None:
        """Require no staging, no stray name and only the live worker's private folder."""
        staging = staging_folders(self.workspace)
        require(not staging, f"staging was left behind: {[p.name for p in staging]}")
        runtimes = runtime_directories(self.workspace)
        require(len(runtimes) == 1, f"worker folders left: {[p.name for p in runtimes]}")
        stray = new_names(self.workspace, self.known)
        require(not stray, f"names appeared in the workspace: {stray}")

    def prove_next_call(self, session: Session) -> dict[str, Any]:
        """Require the next call to work: make a scene, save it, and read the package back."""
        scene = self.scene(session, levels=1)
        target = self.save(session, scene, f"next-{self.operations}")
        info = session.call("scene.package_info", {"path": str(target)})
        info.require_data("scene.package_info")
        return {"next_package": target.name}

    def require_user_state(self) -> None:
        """Require the person's files and the package published before the fault unchanged."""
        stuff = difference(self.user_files, snapshot(user_root(self.home) / "stuff"))
        require(not any(stuff.values()), f"the person's files changed: {stuff}")
        seeded = difference(self.seed_tree, snapshot(self.workspace / "seed-copy"))
        require(not any(seeded.values()), f"the earlier package changed: {seeded}")


def require_registration(info: dict[str, Any], record: dict[str, Any], writer: str) -> None:
    """Require the registry to admit a package by the record of the save that published it.

    Args:
        info: What scene.package_info answered for the package's folder, in a later worker.
        record: The journal's package record of the save.
        writer: The worker that admitted the save, which did the rename.
    """
    require(
        info["package_id"] == record["package_id"],
        f"the registry admits {info['package_id']}, the save registered {record['package_id']}",
    )
    require(info["admission"] == "workspace_registry", f"admitted as {info['admission']}")
    require(info["relocated"] is False, f"registered at another place: {record['location']}")
    publisher = info["published_by"]["worker_instance_id"]
    require(
        publisher == writer == record["published_by"],
        f"published by {publisher}, registered for {record['published_by']}, saved by {writer}",
    )


def reach_window(
    rig: Rig,
    wanted: str | None,
    strike: Callable[[Rig, Attempt], None],
    *,
    reply_expected: bool = True,
    attempts: int = 5,
    levels: int = 6,
    side: int = 512,
) -> dict[str, Any]:
    """Strike saves until one is hit in the wanted window; every strike is checked.

    A fault from outside meets a window by timing, so a strike can land earlier or later than
    wanted. Each strike ends with the full recovery checks whichever window it hit; the case
    passes when one hit the window it is named for, and fails, naming what it hit, when none
    does. A strike that steps the worker gets half the step of the one before it, down to an
    eighth of the first.

    Args:
        rig: The person.
        wanted: A key of EXPECTED, or None when any window is the case's subject.
        strike: Sends the attempt's save, waits for the moment and applies the fault.
        reply_expected: See `Rig.in_flight`.
        attempts: How many strikes to try.
        levels: How many images the saved scene holds; more make the staging window wider.
        side: The images' width and height in pixels.
    """
    seen: list[str] = []
    stepping: list[dict[str, Any]] = []
    for number in range(attempts):
        attempt = rig.begin(f"{rig.name}-{number}", levels, side)
        attempt.step = FINE_STEP / 2 ** min(number, 3)
        strike(rig, attempt)
        reached, evidence = rig.settle(attempt, reply_expected=reply_expected)
        seen.append(reached)
        if attempt.stepping:
            stepping.append(attempt.stepping)
            evidence = {**evidence, "stepping": stepping}
        if wanted in (None, reached):
            return {"window": reached, "strikes": number + 1, "seen": seen, **evidence}
    raise CaseFailure(
        f"no strike hit the {wanted} window in {attempts} tries; they hit {seen}"
        + (f", stepped as {stepping}" if stepping else "")
    )
