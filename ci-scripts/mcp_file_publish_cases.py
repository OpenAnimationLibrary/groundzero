"""Publish outputs when the exclusive rename is refused or another party takes the name."""

from __future__ import annotations

import ctypes
import errno
import os
import platform
import shutil
import uuid
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_file_matrix import attach_volume
from mcp_file_tools import PATH_TOOLS, PathTool
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

OTHER_PARTY = b"other party\n"
REFUSED = "publication_unsupported"
AT_FDCWD = -2  # <sys/fcntl.h> on macOS, the only system the volume probes run on
STAGING = (
    "package-*",
    "mixdown-*",
    "preset-*",
    "export-*.png",
    "import-*.png",
    "macro-verify-*",
    "preset-check-*",
    "preset-apply-*",
    "subxsheet-export-*",
)
# name, faults, whether a file output is published, whether a folder output is
SCENARIOS = (
    ("another party takes the name", ["racing_destination"], "taken", "taken"),
    (
        "another party takes the name, no exclusive rename",
        ["racing_destination", "exclusive_rename_refused"],
        "taken",
        "refused",
    ),
    ("no exclusive rename", ["exclusive_rename_refused"], "published", "refused"),
    (
        "no atomic primitive",
        ["exclusive_rename_refused", "hard_link_refused"],
        "refused",
        "refused",
    ),
)


def staging_left(workspace: Path) -> list[Path]:
    """Return the scratch and staging entries the code creates and a worker must remove."""
    found: list[Path] = []
    for runtime in workspace.glob("runtime_*"):
        for pattern in STAGING:
            found.extend(runtime.rglob(pattern))
    return found


def _worker(case: NativeAcceptance, faults: list[str] | None) -> None:
    """Start a worker on the case's workspace, with test faults unless faults is None."""
    worker = Worker(
        case.executable,
        case.workspace,
        case.inputs,
        case.directory / f"publish-{uuid.uuid4().hex[:6]}.log",
        test_arguments=() if faults is None else ("--test-publish-fault", ",".join(faults)),
    )
    case.addCleanup(worker.close)
    case.worker = worker


def _destination(case: NativeAcceptance, tool: PathTool) -> Path:
    return case.workspace / f"out-{uuid.uuid4().hex[:6]}{tool.suffix}"


def _check_taken(
    case: NativeAcceptance, tool: PathTool, destination: Path, response: dict[str, Any]
) -> None:
    case.assertIn("error", response, f"{tool.name} replaced a destination: {response}")
    if tool.suffix:
        case.assertEqual(destination.read_bytes(), OTHER_PARTY)
    else:
        case.assertEqual(list(destination.iterdir()), [])


def _check_refused(case: NativeAcceptance, destination: Path, response: dict[str, Any]) -> None:
    case.assertEqual(response.get("error", {}).get("code"), REFUSED, response)
    case.assertIn("file system", response["error"]["message"])
    case.assertFalse(destination.exists())


def _check_published(case: NativeAcceptance, tool: PathTool, destination: Path) -> None:
    case.assertTrue(destination.is_file(), f"{tool.name} published nothing")
    case.assertGreater(destination.stat().st_size, 100)
    case.assertNotEqual(destination.read_bytes(), OTHER_PARTY)


def _one(case: NativeAcceptance, tool: PathTool, faults: list[str], outcome: str) -> None:
    _worker(case, faults)
    state = tool.prepare(case)
    destination = _destination(case, tool)
    response = tool.drive(case, state, str(destination))
    if outcome == "taken":
        _check_taken(case, tool, destination, response)
    elif outcome == "refused":
        _check_refused(case, destination, response)
    else:
        case.assertNotIn("error", response, response)
        _check_published(case, tool, destination)
    case.assertEqual(staging_left(case.workspace), [], "staging was left behind")


@acceptance_case(
    worker_only=("needs the --test-publish-fault test hook, which the adapter never passes")
)
def publication_never_replaces_and_refuses_without_an_atomic_primitive(
    case: NativeAcceptance,
) -> None:
    """Never replace a name another party created, whichever primitive publishes.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    for tool in PATH_TOOLS.values():
        if tool.mode != "write":
            continue
        for name, faults, files, folders in SCENARIOS:
            with case.subTest(tool=tool.name, scenario=name):
                unhooked = _windows_unhooked(faults)
                if unhooked:
                    case.skipTest(unhooked)
                _one(case, tool, faults, files if tool.suffix else folders)


def _windows_unhooked(faults: list[str]) -> str:
    """Why these --test-publish-fault faults cannot run on Windows, or an empty string.

    Every fault plays a POSIX primitive: the exclusive rename (renameatx_np, renameat2),
    the hard-link fallback and the destination raced in between them are hooked in the
    POSIX publishApproved of automation_files.cpp. Windows publishes with one primitive,
    MoveFileExW without MOVEFILE_REPLACE_EXISTING, which fails atomically when the name
    exists and has no fallback, and its publishApproved holds none of these hooks: the
    worker accepts the flag and publishes as if it were absent, so the scenario would not
    test what it names.
    """
    if os.name != "nt" or not faults:
        return ""
    return f"{', '.join(faults)}: the fault hooks exist only in the POSIX publication"


def _probe_folder(volume: Path) -> Path:
    folder = volume / f".probe-{uuid.uuid4().hex[:8]}"
    folder.mkdir()
    (folder / "source").write_bytes(b"probe")
    return folder


def _unsupported(error: int, *also: int) -> bool:
    """Whether a refusal means the file system lacks the primitive, as the worker reads it
    (refusedForLackOfSupport in automation_files.cpp); anything else is a probe fault."""
    return error in {errno.ENOTSUP, errno.EOPNOTSUPP, errno.EINVAL, errno.ENOSYS, *also}


def exclusive_rename_supported(volume: Path) -> bool:
    """Whether the volume takes renameatx_np with RENAME_EXCL, as its kernel answers there.

    The worker publishes a folder (a package, a delivery, any output into an output root)
    only by this rename, and a file first by it. Both names are absolute: a bare destination
    resolves against AT_FDCWD, the current directory on another volume, and fails EXDEV
    whatever this file system supports. The probe leaves nothing on the volume.

    Args:
        volume: A directory on the mounted volume to probe.
    """
    folder = _probe_folder(volume)
    try:
        libc = ctypes.CDLL(None, use_errno=True)
        renamed = libc.renameatx_np(
            AT_FDCWD, os.fsencode(folder / "source"), AT_FDCWD, os.fsencode(folder / "c"), 4
        )
        failure = ctypes.get_errno()
    finally:
        shutil.rmtree(folder)
    if renamed == 0:
        return True
    if _unsupported(failure):
        return False
    raise OSError(failure, f"the exclusive-rename probe failed on {volume}", str(volume))


def _hard_link_supported(volume: Path) -> bool:
    """Whether the volume hard-links a file to a new name: the worker's second primitive for
    a file, refused like the rename or with EPERM (linkPublish in automation_files.cpp)."""
    folder = _probe_folder(volume)
    try:
        os.link(folder / "source", folder / "linked")
    except OSError as error:
        if error.errno is None or not _unsupported(error.errno, errno.EPERM):
            raise
        return False
    finally:
        shutil.rmtree(folder)
    return True


@acceptance_case
def publication_on_other_file_systems_is_atomic_or_refused(case: NativeAcceptance) -> None:
    """Publish where the file system can create a name atomically; refuse where it cannot.

    The expectation comes from asking the kernel on the same volume, so a file system that
    supports neither primitive must give the typed refusal and nothing at the destination.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    if platform.system() != "Darwin":
        case.skipTest("the disk images and the exclusive-rename probe are macOS tools")
    tried: list[str] = []
    for index, file_system in enumerate(("HFS+", "ExFAT", "MS-DOS")):
        volume, why = attach_volume(case, file_system, f"fs{index}")
        if volume is None:
            tried.append(f"{file_system}: not available ({why})")
            continue
        workspace = volume / "workspace"
        workspace.mkdir()
        exclusive = exclusive_rename_supported(volume)
        # The worker tries the hard link only where the rename is refused.
        linked = not exclusive and _hard_link_supported(volume)
        primitive = "exclusive rename" if exclusive else f"no exclusive rename, hard link {linked}"
        tried.append(f"{file_system}: {primitive}")
        case.workspace = workspace
        for name in ("raster.export_png", "audio.mixdown", "scene.save_copy"):
            tool = PATH_TOOLS[name]
            # A file falls back to the hard link; a folder (the package) has only the rename.
            atomic = exclusive or (linked and bool(tool.suffix))
            with case.subTest(file_system=file_system, tool=name):
                outcome = _outcome(case, tool, name != "scene.save_copy")
                case.assertEqual(outcome, "published" if atomic else "refused")
                tried.append(f"{file_system} {name}: {outcome}")
    print("file systems tried:\n  " + "\n  ".join(tried))


def _outcome(case: NativeAcceptance, tool: PathTool, typed: bool) -> str:
    """Publish once; a refusal must leave no staging folder, even with AppleDouble files."""
    _worker(case, None)
    state = tool.prepare(case)
    destination = _destination(case, tool)
    response = tool.drive(case, state, str(destination))
    case.assertEqual(staging_left(case.workspace), [], "a refusal left staging behind")
    if "error" not in response:
        case.assertTrue(destination.exists())
        return "published"
    if typed:
        case.assertEqual(response["error"]["code"], REFUSED, response)
    case.assertFalse(destination.exists())
    return "refused"
