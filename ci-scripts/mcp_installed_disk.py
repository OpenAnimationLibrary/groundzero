"""Disk faults for the installed-fault cases: a volume of a few megabytes, filled on demand.

The faults are the operating system's own: a mounted disk image (macOS) or virtual disk
(Windows) of a fixed size, and a filler file that takes the free space. The application is not
told; it meets a full disk the way it does on a person's machine.
"""

from __future__ import annotations

import errno
import shutil
import subprocess
import sys
import time
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path

FILL_BLOCK = bytes(1 << 20)


class Unsupported(Exception):
    """This machine cannot make the fault; the case is reported as skipped, with this reason."""


@dataclass
class Volume:
    """A small mounted volume and the means to take it away again."""

    mount: Path
    detach: Callable[[], None]


def run_quietly(command: list[str], what: str) -> None:
    """Run a command that must succeed; raise Unsupported with its output when it does not.

    Args:
        command: The program and its arguments.
        what: What the command was for, for the message.
    """
    shown = subprocess.run(command, capture_output=True, text=True, check=False, timeout=300)
    if shown.returncode != 0:
        output = (shown.stdout + shown.stderr)[-300:]
        raise Unsupported(f"{what} failed ({shown.returncode}): {output}")


def macos_volume(work: Path, name: str, megabytes: int) -> Volume:
    """Mount a new APFS disk image of a fixed size below `work`."""
    if shutil.which("hdiutil") is None:
        raise Unsupported("a small disk needs hdiutil")
    image = work / f"{name}.dmg"
    mount = work / f"{name}-volume"
    mount.mkdir()
    run_quietly(
        [
            "hdiutil",
            "create",
            "-size",
            f"{megabytes}m",
            "-fs",
            "APFS",
            "-volname",
            name,
            str(image),
        ],
        "hdiutil create",
    )
    run_quietly(
        ["hdiutil", "attach", "-nobrowse", "-mountpoint", str(mount), str(image)], "hdiutil attach"
    )

    def detach() -> None:
        subprocess.run(
            ["hdiutil", "detach", "-force", str(mount)], capture_output=True, check=False
        )

    return Volume(mount.resolve(), detach)


def diskpart(script: Path, lines: list[str], what: str) -> None:
    """Run a diskpart script of the given lines; raise Unsupported when it does not succeed."""
    script.write_text("\n".join(lines) + "\n", encoding="ascii")
    run_quietly(["diskpart", "/s", str(script)], what)


def windows_volume(work: Path, name: str, megabytes: int) -> Volume:
    """Attach a new NTFS virtual disk of a fixed size, mounted in a folder below `work`.

    Needs an administrator, which the hosted Windows runners are.
    """
    image = work / f"{name}.vhd"
    mount = work / f"{name}-volume"
    mount.mkdir()
    select = f'select vdisk file="{image}"'
    diskpart(
        work / f"{name}-attach.txt",
        [
            f'create vdisk file="{image}" maximum={megabytes} type=expandable',
            select,
            "attach vdisk",
            "create partition primary",
            f"format fs=ntfs quick label={name}",
            f'assign mount="{mount}"',
        ],
        "diskpart attach",
    )

    def detach() -> None:
        script = work / f"{name}-detach.txt"
        script.write_text(f"{select}\ndetach vdisk\n", encoding="ascii")
        subprocess.run(["diskpart", "/s", str(script)], capture_output=True, check=False)

    return Volume(mount.resolve(), detach)


def small_volume(work: Path, name: str, megabytes: int = 40) -> Volume:
    """Make a mounted volume of a few megabytes.

    Args:
        work: A folder of this run; the image and the mount point are made in it.
        name: A short name, unique within the run.
        megabytes: The volume's size.

    Raises:
        Unsupported: The machine cannot make one.
    """
    if sys.platform == "darwin":
        return macos_volume(work, name, megabytes)
    if sys.platform == "win32":
        return windows_volume(work, name, megabytes)
    raise Unsupported("a small disk is made with hdiutil (macOS) or diskpart (Windows)")


def fill(directory: Path, leave: int) -> Path:
    """Fill a volume with one file, then give `leave` bytes of it back; return the file.

    The file grows a megabyte at a time until a write is refused, so what can still be written
    afterwards is `leave` bytes plus the rest of that last megabyte: about 0.9 MB of a 40 MB
    APFS image for a `leave` of 128 KB, while the volume reports some 2 MB free that it keeps
    for itself.

    Args:
        directory: A folder on the volume.
        leave: The bytes to give back.
    """
    filler = directory / "filler.bin"
    with filler.open("wb", buffering=0) as handle:
        try:
            while True:
                handle.write(FILL_BLOCK)
        except OSError as error:
            if error.errno != errno.ENOSPC:
                raise
    with filler.open("r+b") as handle:
        handle.truncate(max(0, filler.stat().st_size - leave))
    return filler


def free_bytes(path: Path) -> int:
    """Return the bytes free on the volume a path is on."""
    return shutil.disk_usage(path).free


def wait_for_space(path: Path, wanted: int, seconds: float = 60.0) -> bool:
    """Whether a volume has `wanted` bytes free within a time; APFS gives space back late."""
    deadline = time.monotonic() + seconds
    while free_bytes(path) < wanted:
        if time.monotonic() > deadline:
            return False
        time.sleep(0.5)
    return True
