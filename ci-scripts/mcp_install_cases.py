"""Install, update, downgrade, uninstall and disable cases for a GroundZero release archive.

Usage:
  mcp_install_cases.py --archive GroundZero-<version>-<platform>.<dmg|zip> --output DIR
      [--editor-seconds N] [--keep] [--windows-mesa DIR]

The archive is the one mcp_release_package.py made: the disk image on macOS, the zip on Windows
(mcp_release_archive.py). Every case installs it the way a person does, into a new folder (macOS:
the image attached read-only, GroundZero.app copied out of it with ditto, the image detached;
Windows: the zip unpacked), and runs the installed application with a temporary home folder, so the
per-user folder (macOS ~/Library/Application Support/GroundZero, Windows
%LOCALAPPDATA%\\GroundZero) is the only place user state can land. A case that uses the editor
needs a desktop session: it starts the real editor and ends it after --editor-seconds.

Cases (each is named in report.json with what it proved):
  archive_verifies             the checksum file matches; the archive holds one application
                               folder (macOS: the disk image's volume holds GroundZero.app and a
                               link to /Applications, nothing else a person sees, and the
                               bundle's own signature verifies on the copy) with the
                               template, adapter, Node and a release.json that
                               agrees with the application's build identity; NOTICES and a
                               CycloneDX 1.5 sbom.json of the application's version account
                               for every Mach-O image and DLL of the folder and name a licence
                               for each component
  location_spaces              a folder with spaces: doctor exits 0 (a 16 px render through the
  location_unicode             bundled adapter and Node) and the editor starts, and nothing is
  location_read_only           written into the application folder or beside it; user state is
                               seeded in the per-user folder. The Unicode folder is
                               "Ünïcødé 動画"; the read-only one has every write permission
                               removed (macOS chmod, Windows icacls) after unpacking
  long_workspace               doctor exits 0, its render included, with --folder naming a
                               workspace whose path is LONG_WORKSPACE_UNITS characters long
  update_then_downgrade       user state kept, template files updated, then the older archive
                               installed again: user files byte-identical, doctor still exits 0
  version_mismatch_refused     an adapter whose release.json names another version or digest is
                               refused with INCOMPATIBLE_WORKER; no release.json or a damaged one
                               is handled as the adapter documents
  uninstall_leaves_user_folder removing the application leaves only the per-user locations, and
                               removing those leaves no file; the Qt settings the editor wrote
                               (macOS: its plist in ~/Library/Preferences, Windows: the key
                               HKEY_CURRENT_USER\\Software\\OpenToonz) are only where the
                               uninstall steps name them, are removed by those steps, and the
                               native worker writes none
  bridge_disabled              the editor with the bridge (mcp folder) and without it start the
                               same way: the same files in the per-user folder, no live
                               automation session, no listening socket
  qt_virtual_keyboard_absent   no file or folder of the application is Qt Virtual Keyboard (the
                               framework, the plugin, the plugin folders; on Windows the DLLs),
                               neither sbom.json nor the headings of NOTICES name it, and the
                               application still starts: doctor exits 0 and the editor stays up
                               with nothing about the keyboard in its output
  bundled_ffmpeg               the archive carries ffmpeg and ffprobe (macOS: in Resources/ffmpeg
                               as plain, ad-hoc signed programs that link only the application;
                               Windows: ffmpeg.exe, ffprobe.exe and the build's LICENSE in the
                               ffmpeg folder beside OpenToonz.exe); with no ffmpeg on PATH, a clean
                               home and no --media-tools, a session started the way a client's
                               configuration starts it exports an MP4 through the worker, and the
                               bundled ffprobe and ffmpeg read it back with the frame count and
                               size that were asked for
  diagnostic_bundle            doctor writes a diagnostic bundle only when given --bundle; the
                               bundle's manifest lists every file with its size and SHA-256, the
                               runtime report is the real worker's, the versions are the release
                               record's, the adapter's logs are inside the per-user folder, and no
                               secret planted in the environment and no private path is in a byte
                               of it

The bridge is off by default: the editor is started without live automation options and the
installer registers nothing with Claude Code or Codex, which the cases check by the absence of
their configuration files in the temporary home.

The application draws with desktop OpenGL. A Windows machine without a graphics card (a hosted
CI runner) has only the system's OpenGL 1.1, on which the worker refuses every render and the
editor does not stay up, so there --windows-mesa names a folder that holds Mesa's software
renderer (opengl32.dll and libgallium_wgl.dll). The cases copy it beside the programs of each
copy of the application they unpack to run; the archive never holds it, and archive_verifies
and the next-version archive of update_then_downgrade read the archive as it unpacks.

A disk image that was downloaded on macOS carries the quarantine mark, and so does the
application a person drags out of it; the image these cases attach was made on the runner and
carries none, and installing for a person is covered by the instructions in the help of
mcp_release_package.py.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import plistlib
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import traceback
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from mcp_release_archive import ArchiveError, install_archive, local_kind, make_archive_file
from mcp_release_libraries import left_out_paths
from mcp_release_package import seal_macos_bundle, sha256_file, template_identifier
from mcp_release_sbom import unaccounted_files

if sys.platform == "win32":
    import winreg

MAC = sys.platform == "darwin"
# The archive this machine installs: the disk image on macOS, the zip elsewhere.
ARCHIVE = local_kind()
APPLICATION = ARCHIVE.application
UNICODE_FOLDER = "\u00dcn\u00efc\u00f8d\u00e9 \u52d5\u753b"
SPACE_FOLDER = "Folder With Spaces"
STATE_FILE = ".stuff-template.json"
RELEASE_KEYS = {"schema", "version", "build_digest", "protocol_version", "adapter_version"}
# The macOS archive's release.json also names the oldest macOS it starts on.
MAC_RELEASE_KEYS = RELEASE_KEYS | {"minimum_system"}
# Where the editor and the adapter may leave files, below the home folder. Removing these removes
# everything the application ever wrote (the documented way to remove user state).
if MAC:
    USER_LOCATIONS = (
        "Library/Application Support/GroundZero",
        "Library/Application Support/OpenToonz",
        "Library/Caches/OpenToonz",
        "Library/Preferences",
        "Library/Saved Application State",
    )
else:
    USER_LOCATIONS = (
        "AppData/Local/GroundZero",
        "AppData/Local/OpenToonz",
        "AppData/Roaming/OpenToonz",
    )
# The organisations Qt files settings under: the editor (main.cpp) and the native worker
# (automation.cpp), which keeps its settings in an INI file in its workspace, not in the system's
# store. With no organisation domain Qt names a macOS settings file com.<organisation in lower
# case>[.<application>].plist; on Windows it writes HKEY_CURRENT_USER\Software\<organisation>.
EDITOR_ORGANIZATION = "OpenToonz"
WORKER_ORGANIZATION = "GroundzeroAutomation"
PREFERENCES = "Library/Preferences"
REGISTRY_ROOT = "HKEY_CURRENT_USER\\Software\\"
CONFIGURATIONS = (".claude", ".claude.json", ".codex")
EDITED = "config/brush.txt"
RETIRED = "config/safearea.ini"
UPDATED = "config/colornames.txt"
ADDED = "library/install-case-added.txt"
# Mesa's software renderer, as the Windows workflow stages it beside a program under test: the
# two DLLs, a <program>.local file for each program that draws, and the variables that make Qt
# and Mesa choose it. Mesa's shader cache is off: it would put files of the test's own into the
# person's folders, which the cases list.
RENDERER_FILES = ("opengl32.dll", "libgallium_wgl.dll")
RENDERER_PROGRAMS = ("OpenToonz.exe", "tconverter.exe")
RENDERER_ENVIRONMENT = {
    "GALLIUM_DRIVER": "llvmpipe",
    "MESA_SHADER_CACHE_DISABLE": "true",
    "QT_OPENGL": "desktop",
    "QT_OPENGL_DLL": "opengl32.dll",
}
# A workspace path this long still renders. A helper's private folders lie below the worker's
# runtime in the workspace, and on Windows each of their paths must stay within the 259
# characters the native code opens: with three 36-character ids among them, the graphics
# probe's helper refused to start under a workspace of 112 characters (a deep Documents or
# OneDrive folder), and doctor reported no usable OpenGL. 130 leaves that well behind.
LONG_WORKSPACE_UNITS = 130
# The ownership marker a worker keeps in each folder it claims (its runtime, a render job).
OWNER_MARKER = ".owner.lock"
# What a read-only folder denies its user on Windows: new files and folders, changed data and
# attributes, and removal. Not icacls' W: that simple right includes SYNCHRONIZE, without which
# no file of the folder opens at all, not even to be read or run.
WINDOWS_WRITE_RIGHTS = "(OI)(CI)(WD,AD,WEA,WA,DC,DE)"


class CaseFailure(AssertionError):
    """A case's check failed; the message says what was expected and what was found."""


def require(condition: object, message: str) -> None:
    """Fail the case with a message unless the condition holds.

    Args:
        condition: What must be true.
        message: What was expected and, where known, what was found.
    """
    if not condition:
        raise CaseFailure(message)


# --- the installed application and its parts -------------------------------------------------


def resources(app: Path) -> Path:
    """Return the folder that holds the template and the adapter."""
    return app / "Contents" / "Resources" if MAC else app


def adapter(app: Path) -> Path:
    """Return the installed adapter's folder."""
    return resources(app) / "mcp"


def node_program(app: Path) -> Path:
    """Return the installed Node.js."""
    return adapter(app) / "node" / ("bin/node" if MAC else "node.exe")


def editor_program(app: Path) -> Path:
    """Return the installed editor's executable."""
    return app / "Contents" / "MacOS" / "OpenToonz" if MAC else app / "OpenToonz.exe"


def user_root(home: Path) -> Path:
    """Return the per-user GroundZero folder of a home folder."""
    if MAC:
        return home / "Library" / "Application Support" / "GroundZero"
    return home / "AppData" / "Local" / "GroundZero"


def environment(home: Path, path: str | None = None) -> dict[str, str]:
    """Return the environment of one simulated person: their own home, no loader overrides.

    Args:
        home: The temporary home folder.
        path: The person's PATH, when it is not the machine's own.
    """
    env = {k: v for k, v in os.environ.items() if not k.startswith(("DYLD_", "QT_"))}
    if RENDERER.folder is not None:
        env.update(RENDERER_ENVIRONMENT)
    if path is not None:
        env["PATH"] = path
    env["HOME"] = str(home)
    if MAC:
        env["CFFIXED_USER_HOME"] = str(home)
    else:
        env["USERPROFILE"] = str(home)
        env["LOCALAPPDATA"] = str(home / "AppData" / "Local")
        env["APPDATA"] = str(home / "AppData" / "Roaming")
    return env


# --- the software renderer of a machine without a graphics card ------------------------------


@dataclass
class Renderer:
    """The folder --windows-mesa named, or None on a machine that draws by itself."""

    folder: Path | None = None


RENDERER = Renderer()


def renderer_folder(text: str) -> Path:
    """Read the value of --windows-mesa: a folder that holds every file of RENDERER_FILES.

    Args:
        text: The folder as given on the command line.

    Raises:
        argparse.ArgumentTypeError: Not on Windows, or a file is missing.
    """
    if sys.platform != "win32":
        raise argparse.ArgumentTypeError("the Mesa renderer is for Windows")
    folder = Path(text).resolve()
    missing = [name for name in RENDERER_FILES if not (folder / name).is_file()]
    if missing:
        raise argparse.ArgumentTypeError(f"{folder} lacks {missing}")
    return folder


def stage_renderer(app: Path) -> list[str]:
    """Copy the software renderer beside the programs of an unpacked application.

    Args:
        app: The unpacked application, which a case is about to run.

    Returns:
        The names of the files added, none when no renderer was given.
    """
    if RENDERER.folder is None:
        return []
    folder = editor_program(app).parent
    markers = [f"{name}.local" for name in RENDERER_PROGRAMS if (folder / name).is_file()]
    taken = [name for name in (*RENDERER_FILES, *markers) if (folder / name).exists()]
    require(not taken, f"the archive holds {taken}, which the test renderer would replace")
    for name in RENDERER_FILES:
        shutil.copyfile(RENDERER.folder / name, folder / name)
    for name in markers:
        (folder / name).write_bytes(b"install-case-renderer\n")
    return [*RENDERER_FILES, *markers]


# --- file trees ---------------------------------------------------------------------------


def snapshot(root: Path) -> dict[str, str]:
    """Describe every entry below a folder: kind, mode, size and content digest.

    Args:
        root: The folder to describe; links are described, never followed.
    """
    entries: dict[str, str] = {}
    for current, folders, files in os.walk(root):
        for name in sorted(folders + files):
            path = Path(current) / name
            relative = path.relative_to(root).as_posix()
            info = path.lstat()
            if path.is_symlink():
                entries[relative] = f"link:{os.readlink(path)}"
            elif path.is_dir():
                entries[relative] = f"dir:{info.st_mode & 0o777:o}"
            elif name == OWNER_MARKER:
                # A live worker holds its marker locked, and Windows refuses to read a locked
                # byte to anyone else; its bytes are the worker's, not content a case checks.
                entries[relative] = f"marker:{info.st_mode & 0o777:o}:{info.st_size}"
            else:
                digest = sha256_file(path)
                entries[relative] = f"file:{info.st_mode & 0o777:o}:{info.st_size}:{digest}"
    return entries


def tree_digest(entries: dict[str, str]) -> str:
    """Return one digest of a folder's description, for the evidence."""
    lines = "".join(f"{path}\t{kind}\n" for path, kind in sorted(entries.items()))
    return hashlib.sha256(lines.encode("utf-8")).hexdigest()


def difference(before: dict[str, str], after: dict[str, str]) -> dict[str, list[str]]:
    """Name what was added, removed or changed between two snapshots.

    Args:
        before: The earlier snapshot.
        after: The later one.
    """
    return {
        "added": sorted(set(after) - set(before)),
        "removed": sorted(set(before) - set(after)),
        "changed": sorted(p for p in set(before) & set(after) if before[p] != after[p]),
    }


def files_below(root: Path) -> list[str]:
    """Return the relative paths of the regular files below a folder, sorted."""
    return sorted(
        path.relative_to(root).as_posix()
        for path in root.rglob("*")
        if path.is_file() and not path.is_symlink()
    )


def outside_user_locations(home: Path) -> list[str]:
    """Return the files below a home folder that are in none of the documented locations.

    Args:
        home: The temporary home folder.
    """
    stray = []
    for relative in files_below(home):
        if relative.startswith("tmp/"):
            continue
        if not any(relative.startswith(location + "/") for location in USER_LOCATIONS):
            stray.append(relative)
    return stray


def qt_plists(home: Path) -> set[str]:
    """Return the Qt settings files of the editor's and the worker's organisations (macOS).

    Args:
        home: The temporary home folder.
    """
    prefixes = tuple(f"com.{org.lower()}." for org in (EDITOR_ORGANIZATION, WORKER_ORGANIZATION))
    return {
        relative
        for relative in files_below(home)
        if relative.endswith(".plist") and Path(relative).name.lower().startswith(prefixes)
    }


def qt_registry_keys() -> set[str]:
    """Return the registry keys of the editor's and the worker's organisations (Windows).

    The registry is the person's own, not the temporary home folder's: the keys that exist now
    are returned, so a case can tell the ones it made from the ones that were already there.
    """
    if sys.platform != "win32":
        raise OSError("the registry exists only on Windows")
    found = set()
    for organization in (EDITOR_ORGANIZATION, WORKER_ORGANIZATION):
        try:
            winreg.CloseKey(winreg.OpenKey(winreg.HKEY_CURRENT_USER, f"Software\\{organization}"))
        except FileNotFoundError:
            continue
        found.add(REGISTRY_ROOT + organization)
    return found


def qt_settings(home: Path) -> set[str]:
    """Name the Qt settings of the application's organisations that exist now.

    Args:
        home: The temporary home folder, where a macOS person's settings files are.
    """
    return qt_plists(home) if MAC else qt_registry_keys()


def require_documented_settings(written: set[str]) -> None:
    """Require that the Qt settings a run wrote are only the ones the uninstall steps name.

    Args:
        written: What the run added, from qt_settings.
    """
    worker = sorted(name for name in written if WORKER_ORGANIZATION.lower() in name.lower())
    require(not worker, f"the worker wrote Qt settings, which it keeps in an INI file: {worker}")
    if MAC:
        elsewhere = sorted(n for n in written if Path(n).parent.as_posix() != PREFERENCES)
        require(
            not elsewhere, f"Qt settings outside {PREFERENCES}, which no step names: {elsewhere}"
        )


def delete_registry_key(path: str) -> None:
    """Delete a key of HKEY_CURRENT_USER and everything below it (Windows).

    Args:
        path: The key, below HKEY_CURRENT_USER.
    """
    if sys.platform != "win32":
        raise OSError("the registry exists only on Windows")
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path, 0, winreg.KEY_ALL_ACCESS) as key:
        children = []
        try:
            while True:
                children.append(winreg.EnumKey(key, len(children)))
        except OSError:
            pass
    for child in children:
        delete_registry_key(f"{path}\\{child}")
    winreg.DeleteKey(winreg.HKEY_CURRENT_USER, path)


def remove_qt_settings(home: Path, written: set[str]) -> None:
    """Remove Qt settings the way the uninstall steps say: delete the plist, delete the key.

    Args:
        home: The temporary home folder.
        written: The settings to remove, from qt_settings.
    """
    for name in sorted(written):
        if MAC:
            (home / name).unlink()
        else:
            delete_registry_key(name.removeprefix("HKEY_CURRENT_USER\\"))


def make_read_only(folder: Path) -> None:
    """Remove every write permission below a folder, as a locked-down installation has.

    Args:
        folder: The application folder.
    """
    if MAC:
        subprocess.run(["chmod", "-R", "a-w", str(folder)], check=True)
    else:
        user = os.environ["USERNAME"]
        subprocess.run(
            ["icacls", str(folder), "/deny", f"{user}:{WINDOWS_WRITE_RIGHTS}"], check=True
        )


def make_writable(folder: Path) -> None:
    """Undo make_read_only, so the folder can be replaced or removed."""
    if not folder.exists():
        return
    if MAC:
        subprocess.run(["chmod", "-R", "u+w", str(folder)], check=True)
    else:
        user = os.environ["USERNAME"]
        subprocess.run(["icacls", str(folder), "/remove:d", user], check=True)


def remove(folder: Path) -> None:
    """Remove a folder this run made."""
    make_writable(folder)
    shutil.rmtree(folder, ignore_errors=True)


# --- archives -----------------------------------------------------------------------------


def extract(archive: Path, destination: Path) -> Path:
    """Install an archive into a new folder, the way a person does, and return the application.

    macOS attaches the disk image read-only, copies GroundZero.app out of it with ditto and
    detaches it; Windows unpacks the zip (mcp_release_archive.install_archive).

    Args:
        archive: The release archive.
        destination: The folder to install into; made if it is missing.
    """
    try:
        app = install_archive(ARCHIVE, archive, destination)
    except ArchiveError as error:
        raise CaseFailure(f"{archive.name} did not install: {error}") from error
    require(app.is_dir(), f"{archive.name} did not install {APPLICATION}")
    return app


def unpack(archive: Path, destination: Path) -> Path:
    """Install an archive to run it: as `extract` does, then with the renderer the run was given.

    Args:
        archive: The release archive.
        destination: The folder to install into; made if it is missing.
    """
    app = extract(archive, destination)
    stage_renderer(app)
    return app


def pack_application(app: Path, archive: Path) -> None:
    """Make the archive of an application folder the way mcp_release_package.py does.

    On macOS the bundle is sealed again first, as the package seals it once nothing else will
    be added, and the disk image is made from it; elsewhere it is zipped.

    Args:
        app: The application folder.
        archive: The archive to write, with the extension of this machine's archive.
    """
    if MAC:
        seal_macos_bundle(app)
    make_archive_file(ARCHIVE, app, archive)


def install(archive: Path, parent: Path) -> Path:
    """Install an archive into a folder, replacing an installation already there.

    Args:
        archive: The release archive.
        parent: The folder that holds the application folder.
    """
    remove(parent / APPLICATION)
    return unpack(archive, parent)


def stamp_next_release(archive: Path, scratch: Path) -> Path:
    """Make the archive of a next version: another stuff template, the same program files.

    The application's version and build digest are compiled in, so the next version differs in
    its data: one template file changed, one added, one removed, and the template id recomputed.

    Args:
        archive: The release archive this version came from.
        scratch: A new folder for the work.
    """
    app = extract(archive, scratch / "next")
    template = resources(app) / "stuff-template"
    (template / UPDATED).write_text(
        (template / UPDATED).read_text(encoding="utf-8") + "\n# next version\n", encoding="utf-8"
    )
    (template / EDITED).write_text("# next version of the brush list\n", encoding="utf-8")
    (template / ADDED).write_text("added by the next version\n", encoding="utf-8")
    (template / RETIRED).unlink()
    (resources(app) / "stuff-template.id").write_text(
        template_identifier(template) + "\n", encoding="ascii"
    )
    result = scratch / f"next-{archive.name}"
    pack_application(app, result)
    return result


# --- running the installed application -----------------------------------------------------


def run_doctor(
    app: Path,
    home: Path,
    arguments: tuple[str, ...] = (),
    extra_environment: dict[str, str] | None = None,
) -> subprocess.CompletedProcess[str]:
    """Run the installed adapter's doctor with the installed Node.js, as a person would.

    Args:
        app: The installed application.
        home: The temporary home folder.
        arguments: What the person types after `doctor`.
        extra_environment: Variables the person's shell has set besides the home folder's.
    """
    command = [str(node_program(app)), str(adapter(app) / "dist" / "cli.js"), "doctor", *arguments]
    # Node.js writes UTF-8 whatever the machine's code page is, and doctor prints the folders.
    return subprocess.run(
        command,
        env={**environment(home), **(extra_environment or {})},
        capture_output=True,
        encoding="utf-8",
        errors="replace",
        timeout=300,
        check=False,
    )


def require_doctor_passes(result: subprocess.CompletedProcess[str]) -> None:
    """Require a doctor run to exit 0, with its server, worker and render checks."""
    output = result.stdout + result.stderr
    require(result.returncode == 0, f"doctor exited {result.returncode}:\n{output[-3000:]}")
    require("Render" in output, f"doctor reported no render check:\n{output[-3000:]}")
    require("carries this adapter" in output, f"doctor did not use its own app:\n{output[-3000:]}")


@dataclass
class EditorRun:
    """What one run of the installed editor left behind."""

    pid: int
    log: str
    listening: list[str]
    sessions: list[str]


def live_sessions(pid: int) -> list[str]:
    """Return the live-automation session files that name a process, from the discovery folder."""
    if sys.platform == "win32":
        return []
    found = []
    for path in Path(f"/private/tmp/gz-live-{os.getuid()}").glob("session-*.json"):
        try:
            if json.loads(path.read_text(encoding="utf-8")).get("pid") == pid:
                found.append(path.name)
        except (OSError, ValueError):
            continue
    return found


def listening_sockets(pid: int) -> list[str]:
    """Return the lines that show a process listening on a network or live-automation socket."""
    if sys.platform == "win32":
        shown = subprocess.run(["netstat", "-ano"], capture_output=True, text=True, check=False)
        return [
            line.strip()
            for line in shown.stdout.splitlines()
            if "LISTENING" in line and line.split()[-1] == str(pid)
        ]
    shown = subprocess.run(
        ["lsof", "-nP", "-a", "-p", str(pid), "-i"], capture_output=True, text=True, check=False
    )
    unix = subprocess.run(
        ["lsof", "-nP", "-a", "-p", str(pid), "-U"], capture_output=True, text=True, check=False
    )
    named = [line for line in unix.stdout.splitlines() if "gz-live" in line]
    return [line for line in shown.stdout.splitlines()[1:] if "LISTEN" in line] + named


def signal_group(process: subprocess.Popen[bytes], number: int) -> None:
    """Send a signal to the editor's process group, which is the editor and its children."""
    try:
        os.killpg(process.pid, number)
    except ProcessLookupError:
        pass


def stop(process: subprocess.Popen[bytes]) -> None:
    """End the editor and every process it started."""
    if process.poll() is not None:
        return
    if sys.platform == "win32":
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(process.pid)], check=False)
    else:
        signal_group(process, signal.SIGTERM)
    try:
        process.wait(timeout=20)
    except subprocess.TimeoutExpired:
        if sys.platform != "win32":
            signal_group(process, signal.SIGKILL)
        process.wait(timeout=20)


def stuff_is_ready(state: Path, template_id: str) -> bool:
    """Whether the per-user stuff has been brought up to date with this template."""
    try:
        return json.loads(state.read_text(encoding="utf-8")).get("template_id") == template_id
    except (OSError, ValueError):
        return False


def log_tail(log: Path) -> str:
    """Return the end of an editor's output, for a failure message."""
    return log.read_text(encoding="utf-8", errors="replace")[-3000:]


def require_running(process: subprocess.Popen[bytes], log: Path) -> None:
    """Fail the case with the editor's exit status and output when it has ended.

    Args:
        process: The editor.
        log: Where its output is kept.
    """
    status = process.poll()
    if status is not None:
        # Windows reports a crash as an NTSTATUS, which reads as one in hexadecimal.
        raise CaseFailure(
            f"the editor exited {status} ({status & 0xFFFFFFFF:#010x}):\n" + log_tail(log)
        )


def run_editor(app: Path, home: Path, seconds: int, log: Path) -> EditorRun:
    """Start the installed editor, let it run, and require that it stayed up.

    The editor is up when the per-user stuff folder has been brought up to date with the
    application's template and the process is still running `seconds` later. It is ended with
    SIGTERM (TerminateProcess on Windows).

    Args:
        app: The installed application.
        home: The temporary home folder.
        seconds: How long the editor must stay up once its stuff is ready.
        log: Where its output is kept.
    """
    state = user_root(home) / "stuff" / STATE_FILE
    template_id = installed_template_id(app)
    with log.open("wb") as stream:
        process = subprocess.Popen(
            [str(editor_program(app))],
            env=environment(home),
            stdout=stream,
            stderr=subprocess.STDOUT,
            start_new_session=sys.platform != "win32",
        )
    try:
        deadline = time.monotonic() + 120
        while not stuff_is_ready(state, template_id):
            require_running(process, log)
            require(time.monotonic() < deadline, "no stuff in 120 s:\n" + log_tail(log))
            time.sleep(0.5)
        stay = time.monotonic() + seconds
        while time.monotonic() < stay:
            require_running(process, log)
            time.sleep(0.5)
        run = EditorRun(
            pid=process.pid,
            log=str(log),
            listening=listening_sockets(process.pid),
            sessions=live_sessions(process.pid),
        )
    finally:
        stop(process)
    return run


# --- one simulated person ----------------------------------------------------------------


@dataclass
class Person:
    """A temporary home folder and the folder an archive is installed into."""

    home: Path
    parent: Path

    @property
    def app(self) -> Path:
        """The installed application folder."""
        return self.parent / APPLICATION

    @property
    def stuff(self) -> Path:
        """The per-user stuff folder."""
        return user_root(self.home) / "stuff"


def new_person(work: Path, name: str, folder: str) -> Person:
    """Make a person with an empty home and an empty install folder.

    Args:
        work: The run's working folder.
        name: A short name for this person's folders.
        folder: The name of the folder the archive is installed into.
    """
    home = work / f"home-{name}"
    parent = work / f"install-{name}" / folder
    (home / "tmp").mkdir(parents=True)
    parent.mkdir(parents=True)
    return Person(home=home, parent=parent)


def require_template_seeded(person: Person, archive_id: str) -> int:
    """Require the per-user stuff to hold the installed template, and return how many files.

    Args:
        person: The person whose stuff was seeded.
        archive_id: The template id the archive carries.
    """
    state = json.loads((person.stuff / STATE_FILE).read_text(encoding="utf-8"))
    require(state["template_id"] == archive_id, "the record names another template")
    template = resources(person.app) / "stuff-template"
    missing = [p for p in files_below(template) if not (person.stuff / p).is_file()]
    require(not missing, f"template files missing from the user's stuff: {missing[:10]}")
    sample = files_below(template)[:200]
    unwritable = [p for p in sample if not os.access(person.stuff / p, os.W_OK)]
    require(not unwritable, f"seeded files the user cannot write: {unwritable[:10]}")
    return len(files_below(template))


def installed_template_id(app: Path) -> str:
    """Return the template identifier an installed application carries."""
    return (resources(app) / "stuff-template.id").read_text(encoding="ascii").strip()


# --- cases ---------------------------------------------------------------------------------


@dataclass
class Context:
    """What every case gets."""

    archive: Path
    work: Path
    editor_seconds: int


def require_checksum_file(archive: Path) -> None:
    """Require the .sha256 beside an archive to be the one line `sha256sum -c` checks it by.

    The bytes are compared: a line that ends in CR LF, as text mode writes it on Windows,
    names a file "<archive>\\r" to a checksum tool that does not strip the CR.

    Args:
        archive: The release archive.
    """
    line = archive.with_name(archive.name + ".sha256").read_bytes()
    wanted = f"{sha256_file(archive)}  {archive.name}\n".encode("ascii")
    require(line == wanted, f"the .sha256 file is {line!r}, not {wanted!r}")


def case_archive_verifies(context: Context) -> dict[str, Any]:
    """Check the checksum, the archive's layout and release.json against the application."""
    require_checksum_file(context.archive)
    app = extract(context.archive, context.work / "verify")
    record = json.loads((adapter(app) / "release.json").read_text(encoding="utf-8"))
    wanted = MAC_RELEASE_KEYS if MAC else RELEASE_KEYS
    require(set(record) == wanted, f"release.json has keys {sorted(record)}")
    if MAC:
        require_declared_minimum(app, record["minimum_system"])
        require_sealed_bundle(app)
    manifest = subprocess.run(
        [str(editor_program(app)), "--automation-build-manifest"],
        env=environment(context.work),
        capture_output=True,
        timeout=120,
        check=True,
    )
    digest = json.loads(manifest.stdout)["build_digest"]
    require(record["build_digest"] == digest, "release.json is not the application's identity")
    template = resources(app) / "stuff-template"
    require(
        installed_template_id(app) == template_identifier(template),
        "stuff-template.id is not the template's identifier",
    )
    shipped = {path.name for path in app.rglob("*")}
    held = sorted(shipped & {"portablestuff", "mcp_fake_rhubarb", "mcp_ffprobe_fixture"})
    require(not held, f"the archive holds programs or folders it must not: {held}")
    require(node_program(app).is_file(), "no bundled Node.js")
    require(
        "typescript" not in {p.name for p in (adapter(app) / "node_modules").iterdir()},
        "a development dependency is installed",
    )
    bill = require_bill_of_materials(app, record["version"])
    remove(app.parent)
    return {"version": record["version"], "build_digest": digest, **bill}


def require_sealed_bundle(app: Path) -> None:
    """Require the bundle's own signature to hold over every file, as macOS checks a download.

    A bundle whose images are signed one by one but which has no signature of its own opens
    from a folder but is called damaged when it was downloaded.

    Args:
        app: The unpacked application.
    """
    signed = subprocess.run(
        # --verbose=2 names each file that is missing or altered, not only that one is.
        ["/usr/bin/codesign", "--verify", "--deep", "--strict", "--verbose=2", str(app)],
        capture_output=True,
        text=True,
    )
    require(signed.returncode == 0, f"the bundle's signature fails: {signed.stderr.strip()}")


def require_declared_minimum(app: Path, minimum: dict[str, str]) -> None:
    """Require the application to declare the macOS version release.json records for it.

    Args:
        app: The unpacked application.
        minimum: The minimum_system entry of release.json.
    """
    info = plistlib.loads((app / "Contents" / "Info.plist").read_bytes())
    require(
        info.get("LSMinimumSystemVersion") == minimum["version"],
        f"Info.plist declares {info.get('LSMinimumSystemVersion')!r} as the oldest macOS, "
        f"release.json {minimum['version']!r}",
    )


def require_bill_of_materials(app: Path, version: str) -> dict[str, int]:
    """Require NOTICES and a complete, licensed sbom.json in an unpacked application.

    Args:
        app: The unpacked application.
        version: The version release.json names.
    """
    notices = resources(app) / "NOTICES"
    require(notices.is_file() and notices.stat().st_size > 0, "the archive has no NOTICES")
    bill = json.loads((resources(app) / "sbom.json").read_text(encoding="utf-8"))
    kind = (bill.get("bomFormat"), bill.get("specVersion"))
    require(kind == ("CycloneDX", "1.5"), f"sbom.json is not a CycloneDX 1.5 document: {kind}")
    root = bill["metadata"]["component"]
    require(root["version"] == version, f"sbom.json describes {root['version']}, not {version}")
    unlicensed = [c["name"] for c in [root, *bill["components"]] if not c.get("licenses")]
    require(not unlicensed, f"components with no licence in sbom.json: {unlicensed}")
    unlisted = unaccounted_files(bill, app)
    require(not unlisted, f"files no component of sbom.json accounts for: {unlisted[:10]}")
    return {"sbom_components": len(bill["components"]) + 1}


def require_no_virtual_keyboard(app: Path) -> dict[str, int]:
    """Require an unpacked application to hold no Qt Virtual Keyboard and no bill entry for it.

    Args:
        app: The unpacked application.
    """
    held = [p.relative_to(app).as_posix() for p in left_out_paths(app)]
    require(not held, f"the archive holds what the release leaves out: {held[:10]}")
    bill = (resources(app) / "sbom.json").read_text(encoding="utf-8").lower()
    require("virtualkeyboard" not in bill, "sbom.json names Qt Virtual Keyboard")
    lines = (resources(app) / "NOTICES").read_text(encoding="utf-8").splitlines()
    headings = [
        lines[i - 1].lower() for i, line in enumerate(lines) if line.startswith("License: ")
    ]
    named = [h for h in headings if "virtual keyboard" in h or "virtualkeyboard" in h]
    require(not named, f"NOTICES has an entry for Qt Virtual Keyboard: {named}")
    return {"notices_entries": len(headings), "paths_checked": len(files_below(app))}


def case_qt_virtual_keyboard_absent(context: Context) -> dict[str, Any]:
    """The package has no Qt Virtual Keyboard, and the worker and the editor start without it."""
    person = new_person(context.work, "keyboard", "keyboard")
    app = unpack(context.archive, person.parent)
    log = context.work / "keyboard.log"
    try:
        checked = require_no_virtual_keyboard(app)
        require_doctor_passes(run_doctor(app, person.home))
        editor = run_editor(app, person.home, context.editor_seconds, log)
        spoken = [
            n
            for n in log.read_text(encoding="utf-8", errors="replace").splitlines()
            if "virtualkeyboard" in n.lower()
        ]
        require(not spoken, f"the editor's output names the keyboard: {spoken[:5]}")
    finally:
        remove(person.parent.parent)
    return {**checked, "editor_pid": editor.pid}


def bare_path() -> str:
    """Return the PATH of a person who installed nothing: the system's folders only."""
    if sys.platform == "win32":
        root = os.environ.get("SystemRoot", r"C:\Windows")
        return os.pathsep.join([rf"{root}\System32", root])
    return "/usr/bin:/bin:/usr/sbin:/sbin"


BARE_PATH = bare_path()
PROGRAM_SUFFIX = ".exe" if sys.platform == "win32" else ""
MOVIE_FRAMES = 3
MOVIE_SIZE = 32
MOVIE_COLOR = [24, 72, 192, 255]


def require_macos_program(program: Path) -> None:
    """Require a bundled program to carry no quarantine mark, a valid signature, no host links.

    Args:
        program: The ffmpeg or ffprobe file of the macOS application.
    """
    mark = subprocess.run(
        ["/usr/bin/xattr", "-p", "com.apple.quarantine", str(program)], capture_output=True
    )
    require(mark.returncode != 0, f"{program.name} carries the quarantine mark")
    signed = subprocess.run(
        ["/usr/bin/codesign", "--verify", "--strict", str(program)],
        capture_output=True,
        text=True,
    )
    require(signed.returncode == 0, f"codesign rejects {program.name}: {signed.stderr.strip()}")
    links = subprocess.run(
        ["/usr/bin/otool", "-L", str(program)], capture_output=True, text=True, check=True
    ).stdout
    host = [n for n in links.split() if n.startswith(("/opt/homebrew/", "/usr/local/"))]
    require(not host, f"{program.name} links the build host: {host[:3]}")


def require_bundled_programs(app: Path, home: Path) -> dict[str, str]:
    """Require ffmpeg and ffprobe to be plain programs that run, as the package ships them.

    These are the rules the worker applies to a configured program folder (a regular file only the
    owner writes, no quarantine mark, a valid signature), checked here as the system's own tools
    read them. On Windows the programs are ffmpeg.exe and ffprobe.exe, and the build's LICENSE
    must sit beside them.

    Args:
        app: The unpacked application.
        home: The person's temporary home folder.

    Returns:
        The first line each program prints for -version.
    """
    folder = resources(app) / "ffmpeg"
    versions = {}
    for name in ("ffmpeg", "ffprobe"):
        program = folder / f"{name}{PROGRAM_SUFFIX}"
        require(program.is_file() and not program.is_symlink(), f"{program} is not a plain file")
        if sys.platform != "win32":
            mode = program.stat().st_mode
            require(mode & 0o100 != 0 and mode & 0o022 == 0, f"{name} has mode {mode & 0o777:o}")
        if MAC:
            require_macos_program(program)
        shown = subprocess.run(
            [str(program), "-version"],
            env=environment(home, BARE_PATH),
            capture_output=True,
            text=True,
            timeout=60,
            check=True,
        )
        versions[name] = shown.stdout.splitlines()[0]
    if sys.platform == "win32":
        licence = folder / "LICENSE"
        require(licence.is_file() and licence.stat().st_size > 0, f"{licence} is missing or empty")
    return versions


def media_evidence(session: Any, capabilities: dict[str, Any]) -> str:
    """Say why a worker cannot write MP4: what it reports, probed again, and what it logged.

    The report of a failed case is all that is kept of a run, so the worker's own account of
    its media tools (the version line each program printed, the failed rule or probe) and of
    its graphics probe, and the end of its standard error, where it names a program start it
    refused or the status a program ended with, go into the message.

    Args:
        session: The mcp_installed_session.Session the capabilities were read from.
        capabilities: The result of render.capabilities.
    """
    try:
        probed = session.call("runtime.inspect", {"probes": ["media"]})
        runtime: Any = probed.error or {k: probed.data.get(k) for k in ("media", "graphics")}
    except AssertionError as error:
        runtime = f"runtime.inspect was not answered: {error}"
    told = {"mp4": capabilities.get("mp4"), "runtime": runtime}
    said = session.diagnostics()[-1500:]
    return f"{json.dumps(told, sort_keys=True)[:3000]}\nadapter said: {said}"


def export_movie(app: Path, home: Path, workspace: Path, log: Path) -> dict[str, Any]:
    """Start the installed adapter as a client does, with no --media-tools, and export an MP4.

    Args:
        app: The installed application.
        home: The person's temporary home folder.
        workspace: The folder the session works in, which the movie is written below.
        log: Where the adapter's standard error is kept.

    Returns:
        The movie artifact the finished job reported.
    """
    from mcp_installed_session import Session  # imports this module, so only at run time

    session = Session(
        app, home, ["--workspace", str(workspace), "--toolsets", "core"], log, BARE_PATH
    )
    try:
        session.initialize()

        def call(tool: str, **arguments: Any) -> dict[str, Any]:
            return session.call(tool, arguments).require_data(tool)

        capabilities = call("render.capabilities")
        mp4 = capabilities["mp4"]
        if not (mp4.get("media_tools_configured") is True and mp4.get("writer_registered") is True):
            raise CaseFailure(
                "the worker did not take the bundled ffmpeg: "
                + media_evidence(session, capabilities)
            )
        require(
            "opaque8-mp4" in capabilities["profiles"],
            f"no MP4 profile: {media_evidence(session, capabilities)}",
        )
        scene = call(
            "scene.create",
            name="Bundled ffmpeg",
            operation_id="create",
            width_px=MOVIE_SIZE,
            height_px=MOVIE_SIZE,
            frame_rate=24,
        )
        document = scene["document_id"]
        card = call(
            "fx.create",
            document_id=document,
            expected_revision=scene["revision"],
            operation_id="card",
            type="colorCardFx",
            frame_count=MOVIE_FRAMES,
        )
        colored = call(
            "fx.parameter.set",
            document_id=document,
            expected_revision=card["revision"],
            operation_id="color",
            fx_id=card["fx_id"],
            parameter="color",
            value=MOVIE_COLOR,
        )
        connected = call(
            "fx.terminal.set",
            document_id=document,
            expected_revision=colored["revision"],
            operation_id="connect",
            fx_id=card["fx_id"],
            enabled=True,
        )
        job = call(
            "render.submit",
            document_id=document,
            expected_revision=connected["revision"],
            operation_id="movie",
            profile="opaque8-mp4",
            start_frame=0,
            end_frame=MOVIE_FRAMES - 1,
            width=MOVIE_SIZE,
            height=MOVIE_SIZE,
        )
        status = job
        deadline = time.monotonic() + 120
        while status["status"] not in {"completed", "failed", "canceled", "deadline_exceeded"}:
            require(time.monotonic() < deadline, f"the movie job did not end: {status}")
            time.sleep(0.2)
            status = call("job.status", job_id=job["job_id"])
        require(status["status"] == "completed", f"the movie job ended {status}")
        artifacts = call("job.result", job_id=job["job_id"])["artifacts"]
        require(len(artifacts) == 1, f"the job published {len(artifacts)} artifacts")
        return artifacts[0]
    finally:
        session.close()


def require_movie_reads_back(app: Path, home: Path, workspace: Path, movie: dict[str, Any]) -> int:
    """Require the exported file to decode with the bundled programs: frames, size, container.

    Args:
        app: The installed application.
        home: The person's temporary home folder.
        workspace: The session's workspace.
        movie: The artifact the job reported.

    Returns:
        The size of the file in bytes.
    """
    require(movie.get("container") == "mp4", f"the artifact is not an MP4: {movie}")
    path = workspace / movie["workspace_relative_path"]
    require(path.is_file() and path.stat().st_size > 0, f"no movie file at {path}")
    env = environment(home, BARE_PATH)
    folder = resources(app) / "ffmpeg"
    probe = subprocess.run(
        [str(folder / f"ffprobe{PROGRAM_SUFFIX}"), "-v", "error", "-count_frames"]
        + ["-show_streams", "-of", "json", str(path)],
        env=env,
        capture_output=True,
        text=True,
        timeout=60,
        check=True,
    )
    (stream,) = json.loads(probe.stdout)["streams"]
    found = (stream["codec_type"], stream["width"], stream["height"], int(stream["nb_read_frames"]))
    wanted = ("video", MOVIE_SIZE, MOVIE_SIZE, MOVIE_FRAMES)
    require(found == wanted, f"the movie holds {found}, expected {wanted}")
    decoded = subprocess.run(
        [str(folder / f"ffmpeg{PROGRAM_SUFFIX}"), "-v", "error", "-i", str(path)]
        + ["-f", "null", "-"],
        env=env,
        capture_output=True,
        text=True,
        timeout=60,
        check=False,
    )
    require(
        decoded.returncode == 0 and not decoded.stderr, f"ffmpeg cannot decode it: {decoded.stderr}"
    )
    return path.stat().st_size


def case_bundled_ffmpeg(context: Context) -> dict[str, Any]:
    """An installed archive with no FFmpeg of the person's own exports an MP4 with its own."""
    require(shutil.which("ffmpeg", path=BARE_PATH) is None, f"an ffmpeg is on {BARE_PATH}")
    person = new_person(context.work, "ffmpeg", "ffmpeg")
    app = unpack(context.archive, person.parent)
    workspace = person.home / "movies"
    workspace.mkdir()
    try:
        versions = require_bundled_programs(app, person.home)
        movie = export_movie(app, person.home, workspace, context.work / "ffmpeg.log")
        size = require_movie_reads_back(app, person.home, workspace, movie)
    finally:
        remove(person.parent.parent)
    return {"programs": versions, "movie_bytes": size, "codec": movie.get("codec")}


def case_location(context: Context, name: str, folder: str, read_only: bool) -> dict[str, Any]:
    """Install into one kind of folder, run the worker and the editor, and compare trees."""
    person = new_person(context.work, name, folder)
    app = unpack(context.archive, person.parent)
    archive_id = installed_template_id(app)
    if read_only:
        make_read_only(app)
    try:
        before = snapshot(app)
        require_doctor_passes(run_doctor(app, person.home))
        editor = run_editor(app, person.home, context.editor_seconds, context.work / f"{name}.log")
        changes = difference(before, snapshot(app))
        require(not any(changes.values()), f"the application folder changed: {changes}")
        beside = sorted(p.name for p in person.parent.iterdir())
        require(beside == [APPLICATION], f"files appeared beside the application: {beside}")
        seeded = require_template_seeded(person, archive_id)
        stray = outside_user_locations(person.home)
        require(not stray, f"files outside the per-user locations: {stray[:10]}")
        absent = [c for c in CONFIGURATIONS if (person.home / c).exists()]
        require(not absent, f"the installer or the editor registered itself: {absent}")
    finally:
        make_writable(app)
        remove(person.parent.parent)
    return {
        "folder": folder,
        "template_files": seeded,
        "application_tree_digest": tree_digest(before),
        "editor_pid": editor.pid,
    }


def case_location_spaces(context: Context) -> dict[str, Any]:
    """A folder with spaces."""
    return case_location(context, "spaces", SPACE_FOLDER, False)


def case_location_unicode(context: Context) -> dict[str, Any]:
    """A folder with Latin-1 and non-Latin-1 characters."""
    return case_location(context, "unicode", UNICODE_FOLDER, False)


def case_location_read_only(context: Context) -> dict[str, Any]:
    """An application folder nobody can write."""
    return case_location(context, "readonly", SPACE_FOLDER + " read-only", True)


def long_folder(base: Path, units: int) -> Path:
    """Return a folder below `base` whose absolute path is `units` characters long.

    Args:
        base: Where the folder goes.
        units: The length of the folder's path.
    """
    left = units - len(str(base)) - 1
    require(left > 0, f"{base} is already {len(str(base))} characters, not under {units}")
    name = ("An animation project kept in a folder with a long name " * 8)[:left].rstrip(" .")
    return base / name.ljust(left, "x")


def case_long_workspace(context: Context) -> dict[str, Any]:
    """doctor renders in a workspace whose path is LONG_WORKSPACE_UNITS characters long."""
    person = new_person(context.work, "long", SPACE_FOLDER)
    app = unpack(context.archive, person.parent)
    workspace = long_folder(person.home / "Documents", LONG_WORKSPACE_UNITS)
    workspace.mkdir(parents=True)
    result = run_doctor(app, person.home, ("--folder", str(workspace)))
    require_doctor_passes(result)
    used = "named by --folder" in result.stdout
    require(used, f"doctor did not use the folder:\n{result.stdout}")
    remove(person.parent.parent)
    return {"workspace_units": len(str(workspace))}


def make_user_state(person: Person) -> dict[str, str]:
    """Edit one template file and add files of the user's own; return their digests."""
    (person.stuff / EDITED).write_text("# my brushes\n", encoding="utf-8")
    mine = {
        "library/mine/preset.txt": "my preset\n",
        "projects/sandbox/scenes/mine.tnz": "my scene\n",
    }
    for relative, text in mine.items():
        target = person.stuff / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text, encoding="utf-8")
    watched = [EDITED, *mine]
    return {relative: sha256_file(person.stuff / relative) for relative in watched}


def require_user_state_kept(person: Person, kept: dict[str, str]) -> None:
    """Require every file in `kept` to exist with the same bytes."""
    changed = [
        relative
        for relative, digest in kept.items()
        if not (person.stuff / relative).is_file() or sha256_file(person.stuff / relative) != digest
    ]
    require(not changed, f"user files changed or lost: {changed}")


WORKSPACE_FILE = "scenes/mine.tnz"


def worker_owned(relative: str) -> bool:
    """Whether a workspace path belongs to the workers, not to the person.

    A worker's private runtime folder (runtime_*) and a finished render job (renders/job_*) keep
    a claim marker nobody holds once their worker ended, and the next worker to start, of
    whatever version, removes them. The journal folder (.groundzero) is the workers' bookkeeping.

    Args:
        relative: The path below the workspace.
    """
    parts = relative.split("/")
    if parts[0] == ".groundzero" or parts[0].startswith("runtime_"):
        return True
    return parts[0] == "renders" and len(parts) > 2 and parts[1].startswith("job_")


def case_update_then_downgrade(context: Context) -> dict[str, Any]:
    """Install N, make user state, install N+1 over it, then N again."""
    next_archive = stamp_next_release(context.archive, context.work / "next-release")
    person = new_person(context.work, "update", SPACE_FOLDER)
    seconds = context.editor_seconds
    app = install(context.archive, person.parent)
    require_doctor_passes(run_doctor(app, person.home))
    run_editor(app, person.home, seconds, context.work / "update-1.log")
    kept = make_user_state(person)
    workspace = user_root(person.home) / "mcp-workspace"
    workspace_files = files_below(workspace)
    require(workspace_files, "doctor left no workspace")
    scratch = [p for p in workspace_files if worker_owned(p)]
    require(scratch, "doctor left nothing of a worker's own in the workspace")
    own = [p for p in workspace_files if not worker_owned(p)]
    (workspace / WORKSPACE_FILE).parent.mkdir(parents=True, exist_ok=True)
    (workspace / WORKSPACE_FILE).write_text("my workspace scene\n", encoding="utf-8")
    mine = sha256_file(workspace / WORKSPACE_FILE)
    first_colors = (person.stuff / UPDATED).read_text(encoding="utf-8")

    app = install(next_archive, person.parent)
    run_editor(app, person.home, seconds, context.work / "update-2.log")
    require_user_state_kept(person, kept)
    colors = (person.stuff / UPDATED).read_text(encoding="utf-8")
    require("# next version" in colors, "an unmodified template file was not updated")
    require((person.stuff / ADDED).is_file(), "a file the new template added did not appear")
    require(not (person.stuff / RETIRED).exists(), "a retired unmodified template file stayed")
    state = json.loads((person.stuff / STATE_FILE).read_text(encoding="utf-8"))
    require(state["template_id"] == installed_template_id(app), "the record is not the new id")
    require_doctor_passes(run_doctor(app, person.home))
    swept_at_update = [p for p in scratch if not (workspace / p).exists()]

    app = install(context.archive, person.parent)
    run_editor(app, person.home, seconds, context.work / "update-3.log")
    require_user_state_kept(person, kept)
    require((person.stuff / UPDATED).read_text(encoding="utf-8") == first_colors, "not reverted")
    require(not (person.stuff / ADDED).exists(), "a file only the newer template had stayed")
    require((person.stuff / RETIRED).is_file(), "a template file was not restored on downgrade")
    require_doctor_passes(run_doctor(app, person.home))
    lost = [p for p in own if not (workspace / p).exists()]
    require(not lost, f"workspace files no worker owns were lost by the downgrade: {lost[:10]}")
    require(
        (workspace / WORKSPACE_FILE).is_file() and sha256_file(workspace / WORKSPACE_FILE) == mine,
        f"{WORKSPACE_FILE} in the workspace changed or was lost",
    )
    remove(person.parent.parent)
    return {
        "user_files_kept": sorted(kept),
        "workspace_files_kept": sorted([*own, WORKSPACE_FILE]),
        "worker_files": len(scratch),
        "worker_files_removed_by_the_update": len(swept_at_update),
    }


def stamped(app: Path, **changes: Any) -> dict[str, Any]:
    """Rewrite release.json with changed fields and return the original record."""
    path = adapter(app) / "release.json"
    original = json.loads(path.read_text(encoding="utf-8"))
    path.write_text(json.dumps({**original, **changes}) + "\n", encoding="utf-8")
    return original


def require_refused(result: subprocess.CompletedProcess[str], *needles: str) -> None:
    """Require a failed doctor that says INCOMPATIBLE_WORKER and names each needle."""
    output = result.stdout + result.stderr
    require(result.returncode != 0, f"doctor passed with a mismatched release:\n{output[-2000:]}")
    require("INCOMPATIBLE_WORKER" in output, f"no INCOMPATIBLE_WORKER:\n{output[-2000:]}")
    missing = [needle for needle in needles if needle not in output]
    require(not missing, f"the refusal does not name {missing}:\n{output[-2000:]}")


def case_version_mismatch(context: Context) -> dict[str, Any]:
    """Stamp another version, then another digest, into release.json; then damage it."""
    person = new_person(context.work, "mismatch", SPACE_FOLDER)
    app = unpack(context.archive, person.parent)
    original = json.loads((adapter(app) / "release.json").read_text(encoding="utf-8"))
    digest = original["build_digest"]
    other = "ab" * 32
    stamped(app, version="0.0-older")
    labelled = ("[app]", "[adapter]/release.json", "[adapter] is ", "[app] is ")
    require_refused(
        run_doctor(app, person.home), "0.0-older", original["version"], digest[:12], *labelled
    )
    stamped(app, **original)
    stamped(app, build_digest=other)
    require_refused(run_doctor(app, person.home), other[:12], digest[:12])
    stamped(app, **original)
    require_doctor_passes(run_doctor(app, person.home))
    release = adapter(app) / "release.json"
    release.write_text("{ not json\n", encoding="utf-8")
    damaged = run_doctor(app, person.home)
    require(damaged.returncode != 0, "doctor accepted a damaged release.json")
    require("release.json" in damaged.stdout + damaged.stderr, "the refusal does not name the file")
    release.unlink()
    require_doctor_passes(run_doctor(app, person.home))
    remove(person.parent.parent)
    return {"refused": ["version", "build_digest", "damaged"], "source_checkout": "accepted"}


def case_uninstall(context: Context) -> dict[str, Any]:
    """Remove the application, then the documented user locations, and list what is left."""
    person = new_person(context.work, "uninstall", SPACE_FOLDER)
    app = unpack(context.archive, person.parent)
    existing = qt_settings(person.home)
    require_doctor_passes(run_doctor(app, person.home))
    run_editor(app, person.home, context.editor_seconds, context.work / "uninstall.log")
    remove(app)
    require(not list(person.parent.iterdir()), "files remain where the application was")
    stray = outside_user_locations(person.home)
    require(not stray, f"files left outside the per-user locations: {stray[:10]}")
    left = files_below(person.home)
    require(left, "the application left no user state to remove")
    written = qt_settings(person.home) - existing
    require_documented_settings(written)
    remove_qt_settings(person.home, written)
    kept = sorted(qt_settings(person.home) - existing)
    require(not kept, f"the uninstall steps left Qt settings: {kept}")
    for location in USER_LOCATIONS:
        shutil.rmtree(person.home / location, ignore_errors=True)
    remaining = [p for p in files_below(person.home) if not p.startswith("tmp/")]
    require(not remaining, f"removing the per-user locations left files: {remaining[:10]}")
    remove(person.parent.parent)
    return {"user_files_removed": len(left), "qt_settings_removed": sorted(written)}


def case_bridge_disabled(context: Context) -> dict[str, Any]:
    """Start the editor with and without the adapter folder; they must start the same way."""
    runs: dict[str, tuple[Person, EditorRun]] = {}
    for name in ("with", "without"):
        person = new_person(context.work, f"bridge-{name}", SPACE_FOLDER)
        app = unpack(context.archive, person.parent)
        if name == "without":
            shutil.rmtree(adapter(app))
        editor = run_editor(app, person.home, context.editor_seconds, context.work / f"{name}.log")
        unasked = editor.sessions
        require(not unasked, f"the editor started live automation unasked: {unasked}")
        require(not editor.listening, f"the editor listens on a socket: {editor.listening}")
        runs[name] = (person, editor)
    listings = {name: files_below(person.home) for name, (person, _) in runs.items()}
    require(
        listings["with"] == listings["without"],
        "the editor left other files with the bridge than without: "
        f"{sorted(set(listings['with']) ^ set(listings['without']))[:10]}",
    )
    registered = [c for c in CONFIGURATIONS if (runs["with"][0].home / c).exists()]
    require(not registered, f"the install registered the bridge with a client: {registered}")
    for person, _ in runs.values():
        remove(person.parent.parent)
    return {"files_with_and_without_bridge": len(listings["with"])}


# Planted in the person's environment; none may reach a byte of a diagnostic bundle.
PLANTED_SECRETS = {
    "GZQ_FARM_SECRET": "gzq-farm-secret-sentinel-4f9c2e71",
    "GROUNDZERO_LIVE_TOKEN": "ab12cd34" * 8,
    "ANTHROPIC_API_KEY": "sk-ant-api03-GZQsentinelKEY0123456789abcd",
}


def bundle_files(bundle: Path, manifest: dict[str, Any]) -> list[str]:
    """Require the manifest to list every other file, with the size and digest it has.

    Args:
        bundle: The bundle folder.
        manifest: The parsed manifest.json.

    Returns:
        The listed paths, sorted.
    """
    listed = sorted(entry["path"] for entry in manifest["files"])
    present = files_below(bundle)
    present.remove("manifest.json")
    require(listed == present, f"the manifest lists {listed}, the bundle holds {present}")
    for entry in manifest["files"]:
        data = (bundle / entry["path"]).read_bytes()
        require(len(data) == entry["bytes"], f"{entry['path']} is not the size the manifest says")
        require(hashlib.sha256(data).hexdigest() == entry["sha256"], f"{entry['path']} digest")
    return listed


def diagnostic_bundles(home: Path) -> list[Path]:
    """Return the diagnostic bundles below a home folder.

    A bundle is a folder that holds doctor.txt beside the manifest.json that lists its files. A
    manifest.json alone is not one: the worker writes one into every render's snapshot folder.

    Args:
        home: The person's temporary home folder.
    """
    return sorted(
        manifest.parent
        for manifest in home.rglob("manifest.json")
        if (manifest.parent / "doctor.txt").is_file()
    )


def case_diagnostic_bundle(context: Context) -> dict[str, Any]:
    """Run doctor with and without --bundle on the installed application."""
    person = new_person(context.work, "bundle", SPACE_FOLDER)
    app = unpack(context.archive, person.parent)
    before = snapshot(app)
    plain = run_doctor(app, person.home, (), PLANTED_SECRETS)
    require_doctor_passes(plain)
    require("Bundle:" not in plain.stdout, "doctor wrote a bundle without being asked")
    unasked = diagnostic_bundles(person.home)
    require(not unasked, f"a bundle appeared unasked: {unasked}")
    bundle = person.home / "tmp" / "diagnostic-bundle"
    asked = run_doctor(app, person.home, ("--bundle", str(bundle)), PLANTED_SECRETS)
    require_doctor_passes(asked)
    require(f"Bundle: {bundle}" in asked.stdout, f"doctor named no bundle:\n{asked.stdout[-2000:]}")
    found = diagnostic_bundles(person.home)
    require(found == [bundle], f"the bundles below the home folder are {found}, not {[bundle]}")
    manifest = json.loads((bundle / "manifest.json").read_text(encoding="utf-8"))
    listed = bundle_files(bundle, manifest)
    text = "\n".join((bundle / name).read_text(encoding="utf-8") for name in listed)
    private = [*PLANTED_SECRETS.values(), str(person.home), str(context.work)]
    leaked = [value for value in private if value in text]
    require(not leaked, f"the bundle holds what must stay private: {leaked}")
    runtime = json.loads((bundle / "runtime.json").read_text(encoding="utf-8"))
    require(
        "unavailable" not in runtime and {"worker", "platform", "graphics"} <= runtime.keys(),
        f"runtime.json is not the worker's report: {sorted(runtime)}",
    )
    record = json.loads((adapter(app) / "release.json").read_text(encoding="utf-8"))
    versions = json.loads((bundle / "versions.json").read_text(encoding="utf-8"))
    for key in ("version", "build_digest"):
        require(versions["release"][key] == record[key], f"versions.json disagrees on {key}")
    require(any(name.startswith("logs/adapter/session-") for name in listed), "no adapter log")
    stray = outside_user_locations(person.home)
    require(not stray, f"files outside the per-user locations: {stray[:10]}")
    changes = difference(before, snapshot(app))
    require(not any(changes.values()), f"the application folder changed: {changes}")
    remove(person.parent.parent)
    return {"bundle_files": len(listed), "bundle_bytes": sum(e["bytes"] for e in manifest["files"])}


CASES: tuple[tuple[str, Callable[[Context], dict[str, Any]]], ...] = (
    ("archive_verifies", case_archive_verifies),
    ("location_spaces", case_location_spaces),
    ("location_unicode", case_location_unicode),
    ("location_read_only", case_location_read_only),
    ("long_workspace", case_long_workspace),
    ("update_then_downgrade", case_update_then_downgrade),
    ("version_mismatch_refused", case_version_mismatch),
    ("uninstall_leaves_user_folder", case_uninstall),
    ("bridge_disabled", case_bridge_disabled),
    ("qt_virtual_keyboard_absent", case_qt_virtual_keyboard_absent),
    ("bundled_ffmpeg", case_bundled_ffmpeg),
    ("diagnostic_bundle", case_diagnostic_bundle),
)


def annotate(case: str, error: str) -> None:
    """Show a failed case on the GitHub run, which the full log is not always reachable from.

    Args:
        case: The case's name.
        error: What the case reported; its tail is shown.
    """
    if os.environ.get("GITHUB_ACTIONS") != "true":
        return
    text = error[-1500:].replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")
    print(f"::error title=Install case {case}::{text}", flush=True)


def write_report(output: Path, report: dict[str, Any]) -> None:
    """Write the report as it stands into the output folder."""
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n", "utf-8")


def run_cases(
    context: Context, only: list[str] | None, report: dict[str, Any], output: Path
) -> None:
    """Run the cases, each to its end whatever the others did, and fill the report.

    Args:
        context: The archive, the working folder and the editor time.
        only: The case names to run, or None for all.
        report: The report, whose status stays "failed" until every case has passed.
        output: The folder the report is written into after every case.
    """
    for name, case in CASES:
        if only and name not in only:
            continue
        started = time.monotonic()
        try:
            evidence = case(context)
            outcome: dict[str, Any] = {"status": "passed", "evidence": evidence}
        except Exception:
            # Whatever a case raises is that case's failure; the cases after it still run.
            outcome = {"status": "failed", "error": traceback.format_exc()[-6000:]}
        outcome["seconds"] = round(time.monotonic() - started, 1)
        report["cases"][name] = outcome
        write_report(output, report)
        print(f"{name}: {outcome['status']} ({outcome['seconds']} s)", flush=True)
        if outcome["status"] == "failed":
            print(outcome["error"], file=sys.stderr, flush=True)
            annotate(name, outcome["error"])
    if all(c["status"] == "passed" for c in report["cases"].values()):
        report["status"] = "passed"


def parse_arguments(argv: list[str] | None) -> argparse.Namespace:
    """Parse the command line.

    Args:
        argv: The arguments after the program name, or None for sys.argv.
    """
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--archive", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True, help="a new folder for the report")
    parser.add_argument("--editor-seconds", type=int, default=25)
    parser.add_argument("--case", action="append", dest="only", help="run only this case")
    parser.add_argument("--keep", action="store_true", help="keep the working folder")
    parser.add_argument(
        "--windows-mesa",
        type=renderer_folder,
        help="Windows without a graphics card: the folder of Mesa's opengl32.dll",
    )
    return parser.parse_args(argv)


def remove_work(work: Path, keep: bool) -> None:
    """Remove the working folder; failing to must not cost the run its report or its result."""
    try:
        make_writable(work)
    except (OSError, subprocess.SubprocessError) as error:
        print(f"cannot make {work} writable: {error!r}", file=sys.stderr, flush=True)
    if not keep:
        shutil.rmtree(work, ignore_errors=True)


def main(argv: list[str] | None = None) -> int:
    """Run the cases against an archive and write report.json.

    The report is rewritten after every case, so a run that is stopped or fails outside a case
    still leaves the rows it has.
    """
    arguments = parse_arguments(argv)
    RENDERER.folder = arguments.windows_mesa
    arguments.output.mkdir(parents=True, exist_ok=False)
    work = Path(tempfile.mkdtemp(prefix="gz-install-")).resolve()
    report: dict[str, Any] = {"archive": arguments.archive.name, "status": "failed", "cases": {}}
    try:
        context = Context(arguments.archive.resolve(strict=True), work, arguments.editor_seconds)
        run_cases(context, arguments.only, report, arguments.output)
    except Exception:
        # What stops the run outside a case is reported like a case's failure, not lost.
        report["error"] = traceback.format_exc()[-6000:]
        print(report["error"], file=sys.stderr, flush=True)
        annotate("run", report["error"])
    finally:
        write_report(arguments.output, report)
        remove_work(work, arguments.keep)
    return 0 if report["status"] == "passed" else 1


if __name__ == "__main__":
    raise SystemExit(main())
