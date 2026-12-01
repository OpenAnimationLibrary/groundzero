"""The release archive of each platform: its name, how it is made and how a person installs it.

  macOS    GroundZero-<version>-macOS-arm64.dmg   a compressed, read-only disk image (UDZO,
                                                  APFS) whose volume, GroundZero, holds
                                                  GroundZero.app and Applications, a link to
                                                  /Applications that the application is dragged
                                                  onto
  Windows  GroundZero-<version>-Windows-x64.zip   one folder, GroundZero, unpacked into a folder
                                                  the person chooses

Each archive has <archive>.sha256 beside it: one line, "<sha256>  <archive name>", that ends in a
line feed on Windows too, as sha256sum -c and shasum -c read it.

The disk image is made by hdiutil from a staging folder that ditto fills. ditto keeps every
attribute of the bundle, and the bundle itself is only read, so the seal and the ad-hoc
signature mcp_release_package.py gave the application still verify on the copy a person makes.
The volume is APFS, which keeps a file name's bytes as they are given. HFS+ stores every name
decomposed (NFD): stuff/doc/español, written precomposed, came out of an HFS+ image under a
name the seal does not list, and the copied application was called damaged. UDZO and APFS
open on every macOS the application starts on (APFS images from 10.13). hdiutil can fail now
and then while the system still holds the
staging folder, so it is tried again, as the macOS workflow does.

Installing copies the application out the way a person does. On macOS the image is attached
read-only at a mount point of its own and not shown in the Finder, the volume must hold the
application and the Applications link and nothing else a person sees, ditto copies the
application out, and the image is detached. hdiutil exits 16 while another process (Spotlight,
for one) still holds the volume, so the detach is tried again with a growing wait and then
forced; a volume that still stays is reported, since the copy has already been made. On Windows
the zip is unpacked.
"""

from __future__ import annotations

import contextlib
import hashlib
import os
import subprocess
import sys
import tempfile
import time
import zipfile
from dataclasses import dataclass
from pathlib import Path

VOLUME_NAME = "GroundZero"
APPLICATIONS_LINK = "Applications"
APPLICATIONS_TARGET = "/Applications"
HDIUTIL = "/usr/bin/hdiutil"
DITTO = "/usr/bin/ditto"
# APFS keeps names as given; HFS+ decomposes them and breaks the bundle's seal (see above).
FILE_SYSTEM = "APFS"
# hdiutil create: ten tries five seconds apart, as the macOS workflow's "Create Artifact" step.
CREATE_ATTEMPTS = 10
CREATE_WAIT = 5.0
# hdiutil attach of an image that was just written can find it briefly busy.
ATTACH_ATTEMPTS = 3
ATTACH_WAIT = 5.0
# hdiutil detach: five tries with a growing wait, then once with -force.
DETACH_ATTEMPTS = 5
DETACH_WAIT = 2.0
STEP_TIMEOUT = 1800


class ArchiveError(RuntimeError):
    """An archive could not be made or installed; the message says which step and why."""


@dataclass(frozen=True)
class ArchiveKind:
    """How one platform's release is shipped.

    Attributes:
        platform: "macos" or "windows".
        suffix: What follows the version in the archive's name.
        extension: ".dmg" for a disk image, ".zip" for a zip.
        application: The application folder the archive holds and a person installs.
    """

    platform: str
    suffix: str
    extension: str
    application: str

    def name(self, version: str) -> str:
        """Return the archive's file name for a version.

        Args:
            version: The application version the packaged application reports.
        """
        return f"GroundZero-{version}-{self.suffix}{self.extension}"

    @property
    def pattern(self) -> str:
        """The shell pattern that matches the archive of any version."""
        return self.name("*")


MACOS = ArchiveKind("macos", "macOS-arm64", ".dmg", "GroundZero.app")
WINDOWS = ArchiveKind("windows", "Windows-x64", ".zip", "GroundZero")
KINDS = {kind.platform: kind for kind in (MACOS, WINDOWS)}


def archive_kind(platform: str) -> ArchiveKind:
    """Return how a platform's release is shipped.

    Args:
        platform: "macos" or "windows".
    """
    try:
        return KINDS[platform]
    except KeyError:
        raise ArchiveError(f"No release archive exists for {platform}.") from None


def local_kind() -> ArchiveKind:
    """Return the archive this machine installs: the disk image on macOS, else the zip.

    The unit tests of the install cases read zips on Linux as Windows does.
    """
    return MACOS if sys.platform == "darwin" else WINDOWS


def sha256_file(path: Path) -> str:
    """Return the lowercase SHA-256 of a file, read in bounded chunks.

    Args:
        path: The file to hash.
    """
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def write_checksum(archive: Path) -> Path:
    """Write <archive>.sha256 beside the archive and return it.

    One line that ends in a line feed on Windows too, where text mode would write CR LF:
    sha256sum -c and shasum -c read the file's name up to the end of the line.

    Args:
        archive: The finished archive.
    """
    checksum = archive.with_name(archive.name + ".sha256")
    checksum.write_text(f"{sha256_file(archive)}  {archive.name}\n", encoding="ascii", newline="\n")
    return checksum


# --- making -----------------------------------------------------------------------------------


def run_tool(
    argv: list[str], step: str, *, attempts: int = 1, wait: float = 0.0
) -> subprocess.CompletedProcess[str]:
    """Run a command, trying it again after a wait, and raise ArchiveError when every try failed.

    Args:
        argv: The program and its arguments, run without a shell.
        step: What the command does, for the message.
        attempts: How many times it is tried.
        wait: The seconds between two tries.
    """
    failure = ""
    for attempt in range(1, attempts + 1):
        try:
            done = subprocess.run(
                argv, capture_output=True, text=True, timeout=STEP_TIMEOUT, check=False
            )
        except (OSError, subprocess.TimeoutExpired) as error:
            failure = str(error)
        else:
            if done.returncode == 0:
                return done
            failure = f"exit {done.returncode}: {(done.stderr or done.stdout).strip()[-2000:]}"
        if attempt < attempts:
            print(f"{step}: try {attempt} of {attempts} failed ({failure})", file=sys.stderr)
            time.sleep(wait)
    raise ArchiveError(f"{step} failed after {attempts} tries: {failure}")


def make_zip(application: Path, archive: Path) -> None:
    """Zip an application folder, with the folder itself as the one entry at the top.

    Args:
        application: The application folder.
        archive: The zip to write.
    """
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as bundle:
        for path in sorted(application.rglob("*")):
            bundle.write(path, path.relative_to(application.parent).as_posix())


def make_disk_image(application: Path, image: Path) -> None:
    """Make the disk image a person drags the application out of.

    The staging folder holds a ditto copy of the application (every attribute kept, the
    original only read) and the Applications link; hdiutil makes a compressed, read-only image
    of it.

    Args:
        application: The sealed GroundZero.app.
        image: The .dmg to write; replaced when it exists.
    """
    with tempfile.TemporaryDirectory(prefix="groundzero-image-") as name:
        staging = Path(name) / VOLUME_NAME
        staging.mkdir()
        run_tool([DITTO, str(application), str(staging / application.name)], "ditto to staging")
        os.symlink(APPLICATIONS_TARGET, staging / APPLICATIONS_LINK)
        image.unlink(missing_ok=True)
        create = [HDIUTIL, "create", "-volname", VOLUME_NAME, "-srcfolder", str(staging)]
        create += ["-fs", FILE_SYSTEM, "-format", "UDZO", "-ov", str(image)]
        run_tool(create, "hdiutil create", attempts=CREATE_ATTEMPTS, wait=CREATE_WAIT)
    if not image.is_file():
        raise ArchiveError(f"hdiutil create reported success but left no {image.name}.")


def make_archive_file(kind: ArchiveKind, application: Path, archive: Path) -> None:
    """Make a platform's archive of an application folder.

    Args:
        kind: The platform's archive.
        application: The finished application folder.
        archive: The file to write, named with the kind's extension.
    """
    if archive.suffix != kind.extension:
        raise ArchiveError(f"A {kind.platform} archive is a {kind.extension}, not {archive.name}.")
    if kind.extension == ".dmg":
        make_disk_image(application, archive)
    else:
        make_zip(application, archive)


# --- installing -------------------------------------------------------------------------------


def attach(image: Path, mount: Path) -> None:
    """Attach a disk image read-only at a mount point, without showing it in the Finder.

    Args:
        image: The .dmg.
        mount: An empty folder to mount the volume on.
    """
    command = [HDIUTIL, "attach", "-nobrowse", "-readonly", "-noautoopen"]
    command += ["-mountpoint", str(mount), str(image)]
    run_tool(command, "hdiutil attach", attempts=ATTACH_ATTEMPTS, wait=ATTACH_WAIT)


def detach(mount: Path) -> bool:
    """Detach a mounted volume, waiting out a volume that is briefly busy, then forcing it.

    Returns:
        Whether the volume was detached. One that stays is reported as a warning: the
        application has been copied by then, and the runner discards the mount.

    Args:
        mount: The mount point.
    """
    command = [HDIUTIL, "detach", str(mount)]

    def detached(argv: list[str]) -> str:
        """Run one detach; return "" when it worked, else what went wrong."""
        try:
            done = subprocess.run(argv, capture_output=True, text=True, timeout=120, check=False)
        except (OSError, subprocess.TimeoutExpired) as error:
            return str(error)
        return "" if done.returncode == 0 else f"exit {done.returncode}: {done.stderr.strip()}"

    for attempt in range(DETACH_ATTEMPTS):
        if not detached(command):
            return True
        time.sleep(DETACH_WAIT * (attempt + 1))
    failure = detached([*command, "-force"])
    if not failure:
        return True
    print(
        f"::warning title=Disk image left mounted::hdiutil could not detach {mount} "
        f"({failure[:300]}) after {DETACH_ATTEMPTS} tries and a forced one",
        file=sys.stderr,
    )
    return False


def require_volume_layout(mount: Path, kind: ArchiveKind) -> Path:
    """Require the volume to hold the application and the Applications link, nothing else seen.

    Names that start with a dot (.fseventsd, the file system's own) are not shown to a person
    and are not counted.

    Args:
        mount: The mounted volume.
        kind: The platform's archive.

    Returns:
        The application on the volume.
    """
    shown = sorted(entry.name for entry in mount.iterdir() if not entry.name.startswith("."))
    wanted = sorted([kind.application, APPLICATIONS_LINK])
    if shown != wanted:
        raise ArchiveError(f"The disk image's volume holds {shown}, not {wanted}.")
    link = mount / APPLICATIONS_LINK
    if not link.is_symlink() or os.readlink(link) != APPLICATIONS_TARGET:
        raise ArchiveError(f"{APPLICATIONS_LINK} on the volume is not a link to /Applications.")
    application = mount / kind.application
    if application.is_symlink() or not application.is_dir():
        raise ArchiveError(f"{kind.application} on the volume is not a folder.")
    return application


def copy_from_disk_image(image: Path, target: Path, kind: ArchiveKind) -> None:
    """Copy the application out of a disk image as a person drags it to a folder.

    Args:
        image: The .dmg.
        target: Where the application goes; its parent exists and it does not.
        kind: The platform's archive.
    """
    mount = Path(tempfile.mkdtemp(prefix="groundzero-volume-"))
    try:
        attach(image, mount)
    except ArchiveError:
        mount.rmdir()
        raise
    try:
        application = require_volume_layout(mount, kind)
        run_tool([DITTO, str(application), str(target)], "ditto from the disk image")
    finally:
        if detach(mount):
            # Only the empty mount point is left; rmdir never reaches into a volume.
            with contextlib.suppress(OSError):
                mount.rmdir()


def install_archive(kind: ArchiveKind, archive: Path, destination: Path) -> Path:
    """Install an archive into a folder, the way a person does, and return the application.

    Args:
        kind: The platform's archive.
        archive: The release archive.
        destination: The folder that gets the application; made if it is missing. It must not
            hold the application already: files of two releases in one folder are refused.
    """
    if archive.suffix != kind.extension:
        raise ArchiveError(f"A {kind.platform} release is a {kind.extension}, not {archive.name}.")
    destination.mkdir(parents=True, exist_ok=True)
    target = destination / kind.application
    if target.exists() or target.is_symlink():
        raise ArchiveError(f"{target} exists; an archive is installed into a new folder only.")
    if kind.extension == ".dmg":
        copy_from_disk_image(archive, target, kind)
    else:
        with zipfile.ZipFile(archive) as bundle:
            bundle.extractall(destination)
    if not target.is_dir():
        raise ArchiveError(f"{archive.name} did not install {kind.application}.")
    return target
