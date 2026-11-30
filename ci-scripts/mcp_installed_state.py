"""What the installed application leaves on disk: its journal, its packages and its staging.

Nothing here starts the application. The installed-fault cases read these files to find the
moment to strike (a journal record, a staging folder, a target folder) and to judge afterwards
what a killed or refused write left behind. One piece, `JournalHold`, takes part in the fault:
it holds the journal's append lock as a second worker on the workspace would, which stops the
worker at its next append without any hook in the application.
"""

from __future__ import annotations

import hashlib
import json
import os
import random
import struct
import sys
import time
import zlib
from pathlib import Path
from types import TracebackType
from typing import Any

from mcp_install_cases import CaseFailure

if sys.platform == "win32":
    import msvcrt
else:
    import fcntl

JOURNAL_PARTS = (".groundzero", "journal")
HASH_CHARACTERS = 64
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


def journal_directory(workspace: Path) -> Path:
    """Return the folder that holds a workspace's journal segments and lock."""
    return workspace.joinpath(*JOURNAL_PARTS)


def segment_bytes(workspace: Path) -> dict[str, bytes]:
    """Return the bytes of every journal segment, by file name."""
    segments = sorted(journal_directory(workspace).glob("seg-*.jsonl"))
    return {path.name: path.read_bytes() for path in segments}


def parse_segment(data: bytes) -> list[dict[str, Any]]:
    """Return the records of one segment whose line carries the right hash.

    Each line is the SHA-256 of its JSON in hex, a space, the JSON and a newline. A last line
    without its newline is a write in progress or a torn one: it is not a record yet.

    Args:
        data: The segment's bytes.
    """
    records = []
    for line in data.split(b"\n")[:-1]:
        digest, _, body = line.partition(b" ")
        if len(digest) != HASH_CHARACTERS or hashlib.sha256(body).hexdigest().encode() != digest:
            continue
        records.append(json.loads(body))
    return records


def journal_records(workspace: Path) -> list[dict[str, Any]]:
    """Return every verified record of a workspace's journal, in file order."""
    found: list[dict[str, Any]] = []
    for data in segment_bytes(workspace).values():
        found.extend(parse_segment(data))
    return found


def operation_records(workspace: Path, operation_id: str) -> list[dict[str, Any]]:
    """Return the journal records that name an operation, in order."""
    return [
        record
        for record in journal_records(workspace)
        if record.get("operation_id") == operation_id
    ]


def operation_types(workspace: Path, operation_id: str) -> list[str]:
    """Return the types of the journal records that name an operation, in order."""
    return [str(record["type"]) for record in operation_records(workspace, operation_id)]


class JournalTail:
    """The records an operation gains in the journal after this is made.

    Reading and checking the whole journal takes longer than the worker needs between two of a
    save's records. This reads only the bytes appended since it last looked, so a case that
    steps the worker can look after every step.
    """

    def __init__(self, workspace: Path, operation_id: str) -> None:
        self.folder = journal_directory(workspace)
        self.operation = operation_id
        self.types: list[str] = []
        segments = segment_bytes(workspace)
        self.read_to = {name: data.rfind(b"\n") + 1 for name, data in segments.items()}

    def read(self) -> list[str]:
        """Return the types of the operation's records appended so far, in order."""
        for path in sorted(self.folder.glob("seg-*.jsonl")):
            start = self.read_to.get(path.name, 0)
            with path.open("rb") as stream:
                stream.seek(start)
                data = stream.read()
            whole = data[: data.rfind(b"\n") + 1]
            self.read_to[path.name] = start + len(whole)
            self.types.extend(
                str(record["type"])
                for record in parse_segment(whole)
                if record.get("operation_id") == self.operation
            )
        return self.types


def runtime_directories(workspace: Path) -> list[Path]:
    """Return the private folders of the workers that ran on a workspace."""
    return sorted(path for path in workspace.glob("runtime_*") if path.is_dir())


def staging_folders(workspace: Path) -> list[Path]:
    """Return the package staging folders that exist now, in any worker's private folder."""
    found: list[Path] = []
    for runtime in runtime_directories(workspace):
        found.extend(path for path in runtime.glob("package-*") if path.is_dir())
    return found


def staging_has_files(workspace: Path) -> bool:
    """Whether a package is being written: some staging folder holds a file."""
    return any(
        any(item.is_file() for item in folder.rglob("*")) for folder in staging_folders(workspace)
    )


def staging_is_whole(workspace: Path) -> bool:
    """Whether a staged package has its manifest, which is written after every other file."""
    return any((folder / "manifest.json").is_file() for folder in staging_folders(workspace))


def staged_manifest_is_stored(workspace: Path) -> bool:
    """Whether a staged package's manifest is among the journal's blobs, named by its SHA-256.

    The worker stores it there once it has read the staged package back; what follows is the
    digest of the staged files and the record of its intent to publish.
    """
    blobs = journal_directory(workspace) / "blobs"
    for folder in staging_folders(workspace):
        try:
            staged = (folder / "manifest.json").read_bytes()
        except OSError:
            # Not written yet, or the worker has just renamed the folder away.
            continue
        return (blobs / hashlib.sha256(staged).hexdigest()).is_file()
    return False


def new_names(workspace: Path, known: set[str]) -> list[str]:
    """Return the names directly in a workspace that are not in `known` and are not a worker's.

    Args:
        workspace: The workspace folder.
        known: The names it held before the fault, plus the folders the case made on purpose.
    """
    return sorted(
        path.name
        for path in workspace.iterdir()
        if path.name not in known and not path.name.startswith("runtime_")
    )


def file_problem(path: Path, size: int, digest: str) -> str:
    """Return what is wrong with one package file against its manifest entry, or ''."""
    if path.is_symlink() or not path.is_file():
        return "is missing"
    data = path.read_bytes()
    if len(data) != size:
        return f"has {len(data)} bytes, the manifest says {size}"
    if hashlib.sha256(data).hexdigest() != digest:
        return "differs from the manifest"
    return ""


def package_problems(directory: Path) -> list[str]:
    """Return what is wrong with a published package folder; empty when it is whole.

    The check is the one the application makes when it reopens a package: the manifest lists
    each file with its size and digest, every listed file is there as listed, and no file
    beside them is.

    Args:
        directory: The package folder.
    """
    manifest = directory / "manifest.json"
    if not manifest.is_file():
        return ["manifest.json is missing"]
    try:
        entries = [
            (str(entry["path"]), int(entry["size_bytes"]), str(entry["sha256"]))
            for entry in json.loads(manifest.read_bytes())["files"]
        ]
    except (ValueError, KeyError, TypeError) as error:
        return [f"manifest.json cannot be read: {error!r}"]
    problems = []
    expected = {"manifest.json"}
    for relative, size, digest in entries:
        expected.add(relative)
        problem = file_problem(directory / relative, size, digest)
        if problem:
            problems.append(f"{relative} {problem}")
    present = {
        path.relative_to(directory).as_posix()
        for path in directory.rglob("*")
        if path.is_file() or path.is_symlink()
    }
    problems.extend(f"{name} is not in the manifest" for name in sorted(present - expected))
    return problems


def png_chunk(kind: bytes, data: bytes) -> bytes:
    """Return one PNG chunk: length, type, data and CRC."""
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def write_noise_png(path: Path, side: int, seed: int) -> None:
    """Write a square RGBA PNG of random pixels, stored without compression.

    A package that holds such an image takes real time and space to write, which widens the
    staging window of a save.

    Args:
        path: The file to write.
        side: Width and height in pixels.
        seed: Makes the image reproducible.
    """
    generator = random.Random(seed)
    rows = b"".join(b"\x00" + generator.randbytes(side * 4) for _ in range(side))
    header = struct.pack(">IIBBBBB", side, side, 8, 6, 0, 0, 0)
    path.write_bytes(
        PNG_SIGNATURE
        + png_chunk(b"IHDR", header)
        + png_chunk(b"IDAT", zlib.compress(rows, 0))
        + png_chunk(b"IEND", b"")
    )


def try_lock(descriptor: int) -> bool:
    """Take the journal's lock without waiting; whether it was taken."""
    try:
        if sys.platform == "win32":
            msvcrt.locking(descriptor, msvcrt.LK_NBLCK, 1)
        else:
            fcntl.flock(descriptor, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        return False
    return True


def unlock(descriptor: int) -> None:
    """Give the journal's lock back."""
    if sys.platform == "win32":
        os.lseek(descriptor, 0, os.SEEK_SET)
        msvcrt.locking(descriptor, msvcrt.LK_UNLCK, 1)
    else:
        fcntl.flock(descriptor, fcntl.LOCK_UN)


class JournalHold:
    """Hold the workspace journal's append lock, as a second worker on the workspace would.

    Every journal append takes an exclusive lock on the journal's lock file, which the
    operating system releases when its holder dies. A worker that finds it held waits for it:
    five seconds for an admission, thirty for the other records. While this holds the lock the
    worker is paused at its next append, so the case can kill it exactly there.

    Release it before starting the next worker, whose recovery needs the same lock.
    """

    def __init__(self, workspace: Path) -> None:
        self.path = journal_directory(workspace) / "lock"
        self.descriptor: int | None = None

    def acquire(self, seconds: float = 20.0) -> None:
        """Take the lock, waiting for a worker that is mid-append to let it go.

        Args:
            seconds: How long to try before failing the case.
        """
        descriptor = os.open(self.path, os.O_RDWR | getattr(os, "O_BINARY", 0))
        deadline = time.monotonic() + seconds
        while not try_lock(descriptor):
            if time.monotonic() > deadline:
                os.close(descriptor)
                raise CaseFailure(f"the journal lock was not free within {seconds} s")
            time.sleep(0.001)
        self.descriptor = descriptor

    def release(self) -> None:
        """Give the lock back; harmless when it is not held."""
        descriptor, self.descriptor = self.descriptor, None
        if descriptor is None:
            return
        unlock(descriptor)
        os.close(descriptor)

    def __enter__(self) -> JournalHold:
        self.acquire()
        return self

    def __exit__(
        self,
        kind: type[BaseException] | None,
        error: BaseException | None,
        trace: TracebackType | None,
    ) -> None:
        self.release()
