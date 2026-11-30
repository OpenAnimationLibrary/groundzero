"""Take a file's or folder's access away and give it back, as each platform spells it."""

from __future__ import annotations

import os
import subprocess
from pathlib import Path

EVERYONE = "*S-1-1-0"


def _icacls(path: Path, *arguments: str) -> None:
    subprocess.run(["icacls", str(path), *arguments], check=True, capture_output=True)


def deny_reading(path: Path) -> None:
    """Make a file unreadable to its owner too.

    Windows has no mode bits for this (chmod only sets the read-only attribute), so it gets a
    deny entry for Everyone, which an administrator's token is also subject to.

    Args:
        path: The file.
    """
    if os.name == "nt":
        _icacls(path, "/deny", f"{EVERYONE}:(RD)")
    else:
        os.chmod(path, 0)


def allow_reading(path: Path) -> None:
    """Undo deny_reading.

    Args:
        path: The file.
    """
    if os.name == "nt":
        _icacls(path, "/remove:d", EVERYONE)
    else:
        os.chmod(path, 0o644)


def deny_writing(folder: Path) -> None:
    """Make a folder refuse new files and folders, even to its owner.

    Args:
        folder: The folder.
    """
    if os.name == "nt":
        _icacls(folder, "/deny", f"{EVERYONE}:(WD,AD)")
    else:
        os.chmod(folder, 0o555)


def allow_writing(folder: Path) -> None:
    """Undo deny_writing.

    Args:
        folder: The folder.
    """
    if os.name == "nt":
        _icacls(folder, "/remove:d", EVERYONE)
    else:
        os.chmod(folder, 0o755)
