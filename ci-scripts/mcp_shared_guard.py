"""The shared-file guard: no tool changes a granted shared or output root unless it says so.

A worker is launched with shared roots (`--shared-root ROLE=DIR`) and output roots
(`--output-root NAME=DIR`). `mcp_worker.Worker.call` brackets every call with this guard: the files
under each granted root are listed before and after, and a file that was added, removed or changed
by a call whose tool does not declare `writes_shared_roots` (for a shared root) or
`writes_output_roots` (for an output root) in its effect row fails the call.

The listing is a walk with one `lstat` per entry. A file is hashed only when its size, modification
time, change time or inode differs from the stamp the previous walk of the same root recorded, so a
call that touches nothing costs two stat walks and no reads. A file rewritten with the same bytes
is a new stamp and the same digest: it is not a change.

File times are coarse (a kernel tick on Linux), so a file written just after a walk can carry the
very stamp that walk recorded. A stamp is therefore trusted only when its times are older than the
previous walk by `SETTLE_NS`; a younger file is hashed again.

A tool that starts a job and declares a write kind (a render or an export into an output root) is
a writer until its job ends: files may change under that kind during any call, for as long as
a job it started has not been seen in a terminal state. The terminal state is read from the result
of any call that reports it (`job.status`, `job.result`, `job.cancel`, `job.list`); the call that
reports it is still allowed to change files.

Calls of different workers on one root can overlap in a threaded case; such a bracket cannot say
who wrote a file, so its comparison is skipped and counted in `SharedGuard.skipped`.

A worker's start-up has no call of its own: it removes the staging a crashed worker left (the
journal's reconcile of dead writers) before it reads its first request, and the guard cannot tell
that apart from the first call. Staging removals are therefore allowed in a worker's first bracket.
"""

from __future__ import annotations

import hashlib
import os
import stat
import threading
import time
from collections.abc import Iterator, Sequence
from dataclasses import dataclass
from pathlib import Path
from typing import Any

SHARED = "shared"
OUTPUT = "output"
FLAGS = {"--shared-root": SHARED, "--output-root": OUTPUT}
DECLARES = {SHARED: "writes_shared_roots", OUTPUT: "writes_output_roots"}
TERMINAL = frozenset({"completed", "failed", "canceled", "deadline_exceeded"})
REPORTED = 12
SETTLE_NS = 50_000_000
STAGING_PREFIXES = (".gz-stage-", ".groundzero-stage-", ".groundzero-staging-")
# What macOS itself writes at the top of a volume, at a time of its choosing. A root that is a
# mounted disk image gets these while a call runs; no tool wrote them.
VOLUME_METADATA = frozenset({".fseventsd", ".Spotlight-V100", ".Trashes", ".TemporaryItems"})

_epochs: dict[str, int] = {}
_epoch_lock = threading.Lock()


class SharedFileViolation(AssertionError):
    """A tool changed files under a granted root without declaring that it writes there."""


@dataclass(frozen=True)
class Stamp:
    """What one walk saw of one entry: its kind, mode and, for a file, its content digest.

    Attributes:
        kind: `file`, `dir` or `link`.
        mode: The permission bits.
        digest: The SHA-256 of a file, the target of a link, or an empty string for a directory.
        key: The size, modification time, change time and inode that decide whether to re-hash.
    """

    kind: str
    mode: int
    digest: str
    key: tuple[int, int, int, int]


Listing = dict[str, Stamp]


def _bump(root: str) -> int:
    with _epoch_lock:
        _epochs[root] = _epochs.get(root, 0) + 1
        return _epochs[root]


def _clock_ns() -> int:
    return time.time_ns()


def _digest(path: str) -> str:
    with open(path, "rb") as handle:
        return hashlib.file_digest(handle, "sha256").hexdigest()


class RootIndex:
    """One granted root and the stamps its previous walk recorded."""

    def __init__(self, kind: str, label: str, path: Path) -> None:
        self.kind = kind
        self.label = label
        self.path = path
        self.key = os.path.realpath(path)
        self.hashed = 0
        self._known: Listing = {}
        self._settled_before = 0

    def walk(self) -> Listing:
        """List every entry under the root, hashing only files whose stamp key changed."""
        found: Listing = {}
        started = _clock_ns()
        pending = [""]
        while pending:
            relative = pending.pop()
            directory = os.path.join(self.path, relative) if relative else str(self.path)
            try:
                entries = sorted(os.scandir(directory), key=lambda entry: entry.name)
            except OSError:
                continue
            for entry in entries:
                if not relative and entry.name in VOLUME_METADATA:
                    continue
                # Names use `/` on every platform, so a listing reads the same everywhere and
                # `_startup_cleanup` finds a staging folder below the top of the root.
                name = f"{relative}/{entry.name}" if relative else entry.name
                stamp = self._stamp(name, entry)
                if stamp is None:
                    continue
                found[name] = stamp
                if stamp.kind == "dir":
                    pending.append(name)
        self._known = found
        self._settled_before = started - SETTLE_NS
        return found

    def _stamp(self, name: str, entry: os.DirEntry[str]) -> Stamp | None:
        try:
            info = entry.stat(follow_symlinks=False)
        except OSError:
            return None
        mode = stat.S_IMODE(info.st_mode)
        key = (info.st_size, info.st_mtime_ns, info.st_ctime_ns, info.st_ino)
        if stat.S_ISDIR(info.st_mode):
            return Stamp("dir", mode, "", (0, 0, 0, info.st_ino))
        if stat.S_ISLNK(info.st_mode):
            try:
                return Stamp("link", mode, os.readlink(entry.path), key)
            except OSError:
                return None
        if not stat.S_ISREG(info.st_mode):
            # A named pipe or a device blocks a reader; it is stamped, never opened.
            return Stamp("special", mode, "", key)
        known = self._known.get(name)
        settled = max(info.st_mtime_ns, info.st_ctime_ns) < self._settled_before
        if known is not None and known.kind == "file" and known.key == key and settled:
            return Stamp("file", mode, known.digest, key)
        try:
            digest = _digest(entry.path)
        except OSError:
            return None
        self.hashed += 1
        return Stamp("file", mode, digest, key)


def differences(before: Listing, after: Listing) -> list[str]:
    """One line for every entry that was added, removed or changed between two listings."""
    lines = []
    for name in sorted(before.keys() | after.keys()):
        old, new = before.get(name), after.get(name)
        if old is None:
            lines.append(f"added {name}")
        elif new is None:
            lines.append(f"removed {name}")
        elif old.kind != new.kind:
            lines.append(f"changed {name}: {old.kind} became {new.kind}")
        elif old.digest != new.digest:
            lines.append(f"changed {name}: content")
        elif old.mode != new.mode:
            lines.append(f"changed {name}: mode")
    return lines


@dataclass
class Ticket:
    """The state a call began with: the method, its declaration and each root's listing."""

    method: str
    declared: frozenset[str]
    before: dict[int, Listing]
    epochs: dict[int, int]
    first: bool


class SharedGuard:
    """The granted roots of one worker and the jobs that may still be writing under them."""

    def __init__(self, roots: Sequence[RootIndex]) -> None:
        self.roots = list(roots)
        self.skipped = 0
        self._writers: dict[str, frozenset[str]] = {}
        self._calls = 0

    @classmethod
    def from_arguments(cls, arguments: Sequence[str]) -> SharedGuard | None:
        """The guard for the roots a worker's command line grants, or none when it grants none.

        A worker started with `--test-path-swap` has no guard: the hook swaps a granted folder
        during a call on purpose.
        """
        if "--test-path-swap" in arguments:
            return None
        roots = []
        for flag, value in zip(arguments, arguments[1:], strict=False):
            kind = FLAGS.get(flag)
            label, separator, directory = value.partition("=")
            if kind and separator:
                roots.append(RootIndex(kind, label, Path(directory)))
        return cls(roots) if roots else None

    def before(self, method: str, tool: dict[str, Any] | None) -> Ticket:
        """List every root as a call to `method` begins. `tool` is its published declaration."""
        files = (tool or {}).get("effects", {}).get("files", [])
        listings = {index: root.walk() for index, root in enumerate(self.roots)}
        epochs = {index: _bump(root.key) for index, root in enumerate(self.roots)}
        first = self._calls == 0
        self._calls += 1
        return Ticket(method, frozenset(files), listings, epochs, first)

    def after(self, ticket: Ticket, tool: dict[str, Any] | None, response: dict[str, Any]) -> None:
        """Compare every root with its listing before the call and refuse an undeclared change.

        Raises:
            SharedFileViolation: Naming the tool, the root, what changed and the declaration
                that would allow it.
        """
        allowed = ticket.declared.union(*self._writers.values())
        problems = []
        for index, root in enumerate(self.roots):
            overlapped = _bump(root.key) != ticket.epochs[index] + 1
            after = root.walk()
            if overlapped:
                self.skipped += 1
                continue
            needed = DECLARES[root.kind]
            changes = differences(ticket.before[index], after)
            if ticket.first:
                changes = [change for change in changes if not _startup_cleanup(change)]
            if changes and needed not in allowed:
                problems.append((root, needed, changes))
        self._track_jobs(ticket, tool, response)
        if problems:
            raise SharedFileViolation(_message(ticket.method, problems))

    def _track_jobs(
        self, ticket: Ticket, tool: dict[str, Any] | None, response: dict[str, Any]
    ) -> None:
        result = response.get("result")
        if not isinstance(result, dict):
            return
        for job, state in _job_states(result):
            if state in TERMINAL:
                self._writers.pop(job, None)
        writes = ticket.declared & set(DECLARES.values())
        starts = (tool or {}).get("effects", {}).get("job") == "starts"
        job = result.get("job_id")
        if writes and starts and isinstance(job, str) and result.get("status") not in TERMINAL:
            self._writers[job] = frozenset(writes)


def _startup_cleanup(change: str) -> bool:
    """Whether a difference is the removal of staging, which a worker's start-up may do."""
    if not change.startswith("removed "):
        return False
    return any(part.startswith(STAGING_PREFIXES) for part in change[len("removed ") :].split("/"))


def _job_states(result: dict[str, Any]) -> Iterator[tuple[str, str]]:
    """Every (job id, status) pair a result reports, on itself or in a `jobs` list."""
    rows = [result, *(row for row in result.get("jobs", []) if isinstance(row, dict))]
    for row in rows:
        job, status = row.get("job_id"), row.get("status", row.get("state"))
        if isinstance(job, str) and isinstance(status, str):
            yield job, status


def _message(method: str, problems: list[tuple[RootIndex, str, list[str]]]) -> str:
    lines = [
        f"{method} changed files under a granted root without declaring that it writes there; "
        "declare the effect on the tool's row (automation_effects.cpp) or stop the change:"
    ]
    for root, needed, changes in problems:
        lines.append(f"  {root.kind} root {root.label}: needs {needed}")
        lines += [f"    {change}" for change in changes[:REPORTED]]
        if len(changes) > REPORTED:
            lines.append(f"    and {len(changes) - REPORTED} more")
    return "\n".join(lines)
