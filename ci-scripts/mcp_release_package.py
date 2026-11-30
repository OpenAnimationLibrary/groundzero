"""Package a build tree as an unsigned GroundZero release archive.

Usage:
  mcp_release_package.py --build-tree DIR --output DIR [--node-archive FILE]
      [--notices PATH] [--sbom FILE] [--pnpm-store DIR]
      [--macdeployqt FILE] [--library-root DIR ...] [--ffmpeg-folder DIR]

macOS (an arm64 build tree: DIR/toonz/OpenToonz.app) makes
  OUTPUT/GroundZero-<version>-macOS-arm64.zip
and Windows (the folder the "Create Package" step of the Windows workflow leaves in
DIR/Opentoonz: windeployqt run, licences copied) makes
  OUTPUT/GroundZero-<version>-Windows-x64.zip
each with a <archive>.sha256 beside it. <version> is the application version the packaged
application reports. The archive holds one folder, installed by unpacking it:

  macOS    GroundZero.app (CFBundleExecutable stays OpenToonz)
             Contents/Resources/stuff-template/, stuff-template.id   read-only stuff
             Contents/Resources/mcp/{dist,node_modules,node/bin/node,package.json,release.json}
             Contents/Resources/ffmpeg/{ffmpeg,ffprobe}   Homebrew's FFmpeg programs, which the
                                       editor (FFmpeg Path) and the MCP worker use by default
             Contents/Resources/NOTICES, sbom.json   third-party licences, CycloneDX 1.5 bill
  Windows  GroundZero\\ OpenToonz.exe, ...
             stuff-template\\, stuff-template.id
             mcp\\{dist,node_modules,node\\node.exe,package.json,release.json}
             ffmpeg\\{ffmpeg.exe,ffprobe.exe,LICENSE}   the pinned static FFmpeg build, which the
                                       editor (FFmpeg Path) and the MCP worker use by default
             NOTICES, sbom.json

The application never writes its own folder: the user's stuff (profiles, layouts, library,
projects) is a copy of stuff-template kept in the per-user folder, which TEnv seeds on first
start and brings up to date when the template changes (toonz/sources/include/tstuffsync.h).

Steps: copy the application; (macOS) macdeployqt over it and its helpers; leave out what
mcp_release_libraries.LEFT_OUT names (Qt Virtual Keyboard: the framework and plugins on macOS,
the DLLs and plugin folders on Windows; the Qt installation has it and the deploy tools copy it,
but it is GPL-3.0 or commercial only and the application does not use it); (macOS) the Qt Quick
and Qt QML Models frameworks, which macdeployqt copied for the keyboard, when no image left in the
bundle links them; (macOS) copy the ffmpeg and ffprobe programs of the Homebrew FFmpeg that
OpenCV's libraries come from into Resources/ffmpeg; (macOS) ci-scripts/macos_bundle.py to rewrite
and verify the dependency closure of the application and of those programs (which then load the
libraries of Contents/Frameworks, ad-hoc signed like every image), after which a program that
still names /opt/homebrew or /usr/local, or that reports another release or library version than
the bundled libraries, stops the package; install the stuff template; build the adapter from
tools/mcp (its dist/, and node_modules with the production dependencies of the lockfile only);
add the pinned Node.js 22.23.5, checked against its
SHA-256 (from --node-archive, or downloaded); run the packaged application once to read its
build identity; add NOTICES and sbom.json (the ones given, else made from the package by
mcp_release_sbom.py, which fails on any component it cannot name a licence for) and write
mcp/release.json from the identity; zip. The adapter compares release.json with the
application it starts and refuses a mismatch.

The Windows package carries FFmpeg too, as the macOS one does. --ffmpeg-folder (required on
Windows, refused on macOS) names a folder that holds ffmpeg.exe, ffprobe.exe and the LICENSE of
the build: the Release Archive workflow downloads the pinned archive (FFMPEG_WINDOWS), checks
its SHA-256 and extracts those three files. The package copies them into ffmpeg\\ beside
OpenToonz.exe, where the editor (its FFmpeg Path default) and the adapter look, and stops unless
both programs run and report the pinned release.

The macOS application declares the oldest macOS it starts on (LSMinimumSystemVersion in its
Info.plist). Homebrew's libraries are built for the macOS of the machine that built them, so a
bundled library can need a newer macOS than the application says. Once everything is in the
bundle, the package reads the minimum macOS of every Mach-O file in it (otool -l: LC_BUILD_VERSION
minos, or the version of LC_VERSION_MIN_MACOSX; the arm64 slices of a universal file), raises
LSMinimumSystemVersion to the highest one (it never lowers it) and records that version and the
file that sets it as minimum_system in release.json. A package that cannot raise it stops.

The archive is neither signed nor notarized. On macOS, a person who downloaded it removes
the quarantine mark, or opens the application once with a right click and Open:

  xattr -dr com.apple.quarantine GroundZero.app

pnpm runs through the corepack of the pinned Node. Set COREPACK_HOME to a folder that holds
pnpm 12.21.0 to work without a network, and give --pnpm-store a store that holds the
adapter's dependencies. Nothing in the worktree is written.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import plistlib
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zipfile
from collections.abc import Callable, Generator
from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path
from typing import Any
from xml.parsers.expat import ExpatError

from mcp_release_components import SbomError
from mcp_release_libraries import (
    FFMPEG_FOLDER,
    FFMPEG_LICENSE_FILE,
    FFMPEG_PROGRAMS,
    FfmpegRelease,
    ffmpeg_program_paths,
    is_macho,
    keg_of,
    left_out_paths,
    left_out_reason,
)
from mcp_release_sbom import NodeRelease, generate

SOURCE = Path(__file__).resolve().parents[1]
NODE_VERSION = "22.23.5"
NODE_URL = f"https://nodejs.org/dist/v{NODE_VERSION}/"
# SHA-256 of the pinned Node.js archives, from https://nodejs.org/dist/v22.23.5/SHASUMS256.txt.
NODE_ARCHIVES = {
    "macos": (
        f"node-v{NODE_VERSION}-darwin-arm64.tar.gz",
        "e7131995759b61a0170b646010d2ad35a5d37b4cb0d471f3e8317eac6f742f3d",
    ),
    "windows": (
        f"node-v{NODE_VERSION}-win-x64.zip",
        "4a191082e9706866830379d577d2cc8a50c776fcd9436a8d061b063ed0d9a0e3",
    ),
}
# The FFmpeg build of the Windows package: gyan.dev's static "essentials" build. The version and
# the SHA-256 are the ones workflow_windows.yml and release.yml check before they extract
# the programs (FFMPEG_VERSION, FFMPEG_SHA256); test_mcp_release_workflow.py keeps the three equal.
FFMPEG_WINDOWS = FfmpegRelease(
    "9.0.2",
    "ffmpeg-9.0.2-essentials_build.7z",
    "4705843ccaaf54257c16ad90f3e952ece33c17df964ecf7bfdbb0f49c7171077",
)
RELEASE_SCHEMA = 1
HELPERS = (
    "lzocompress",
    "lzodecompress",
    "tcleanup",
    "tcomposer",
    "tconverter",
    "tfarmcontroller",
    "tfarmserver",
)
# Programs the build tree holds for the test suites; a release does not ship them.
TEST_ONLY = ("mcp_fake_rhubarb", "mcp_ffprobe_fixture")
STUFF_JUNK = (".DS_Store", "Thumbs.db")
ADAPTER_INPUTS = (
    "package.json",
    "pnpm-lock.yaml",
    "pnpm-workspace.yaml",
    "tsconfig.json",
    "tsconfig.build.json",
)
DEFAULT_LIBRARY_ROOTS = (
    "/opt/homebrew/lib",
    "/opt/homebrew/opt/qt@5/lib",
    "/opt/homebrew/lib/gcc/current",
)
DEFAULT_MACDEPLOYQT = "/opt/homebrew/opt/qt@5/bin/macdeployqt"
STEP_TIMEOUT = 1800
# Frameworks macdeployqt copied because Qt Virtual Keyboard links them; nothing else of the
# application does (otool -L over the application, its helpers and the plugins macdeployqt
# deploys). They are removed when no image left in the bundle links them.
KEYBOARD_ONLY_FRAMEWORKS = ("QtQuick", "QtQmlModels")
# Where the build host keeps libraries; a bundled program that still points there would load the
# host's copy, which a person's machine does not have.
HOST_PREFIXES = ("/opt/homebrew/", "/usr/local/")
FFMPEG_VERSION = re.compile(r"^ff(?:mpeg|probe) version (\S+)", re.MULTILINE)
# The release at the start of a version such as "9.0.2-essentials_build-www.gyan.dev".
FFMPEG_RELEASE = re.compile(r"^\d+(?:\.\d+)+(?=-|$)")
FFMPEG_LIBRARY = re.compile(
    r"^(lib[a-z0-9]+)\s+(\d+)\.\s*(\d+)\.\s*(\d+)\s*/\s*(\d+)\.\s*(\d+)\.\s*(\d+)\s*$",
    re.MULTILINE,
)
DYLIB_VERSION = re.compile(r"current version (\d+\.\d+\.\d+)")
MINIMUM_SYSTEM_KEY = "LSMinimumSystemVersion"
INFO_PLIST = "Contents/Info.plist"
SYSTEM_VERSION = re.compile(r"^\d+(?:\.\d+){1,2}$")
LOAD_COMMAND = re.compile(r"^Load command \d+\s*$", re.MULTILINE)
# A universal file's slices are each listed under "<path> (architecture <name>):" by otool -l.
SLICE_HEADER = re.compile(r"^\S.* \(architecture (\S+)\):$", re.MULTILINE)


class PackageError(RuntimeError):
    """A packaging step failed; the message says which and what to change."""


@dataclass(frozen=True)
class MinimumSystem:
    """The oldest macOS the package declares, and the file that sets it."""

    version: str
    file: str


@dataclass(frozen=True)
class Layout:
    """Where the parts of one platform's archive go inside the application folder."""

    name: str
    root: Path
    resources: Path
    executable: Path
    node_target: Path
    archive_suffix: str

    @property
    def mcp(self) -> Path:
        """The folder that holds the adapter."""
        return self.resources / "mcp"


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


def run(
    argv: list[str], *, cwd: Path | None = None, env: dict[str, str] | None = None
) -> subprocess.CompletedProcess[str]:
    """Run one packaging command and raise PackageError with its output when it fails.

    Args:
        argv: The program and its arguments, run without a shell.
        cwd: The folder to run in.
        env: The environment; the current one when omitted.
    """
    try:
        return subprocess.run(
            argv,
            cwd=cwd,
            env=env,
            check=True,
            capture_output=True,
            text=True,
            timeout=STEP_TIMEOUT,
        )
    except subprocess.CalledProcessError as error:
        tail = (error.stderr or error.stdout or "").strip()[-4000:]
        raise PackageError(f"{Path(argv[0]).name} failed ({error.returncode}): {tail}") from error
    except (OSError, subprocess.TimeoutExpired) as error:
        raise PackageError(f"{argv[0]} could not run: {error}") from error


def host_platform() -> str:
    """Return "macos" or "windows" for the machine that packages."""
    if sys.platform == "darwin":
        return "macos"
    if sys.platform == "win32":
        return "windows"
    raise PackageError(f"Cannot package on {sys.platform}: only macOS and Windows archives exist.")


def parse_arguments(argv: list[str] | None) -> argparse.Namespace:
    """Parse the command line.

    Args:
        argv: The arguments after the program name, or None for sys.argv.
    """
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--build-tree", type=Path, required=True, help="the CMake build tree")
    parser.add_argument("--output", type=Path, required=True, help="a new folder for the results")
    parser.add_argument("--node-archive", type=Path, help="the pinned Node.js archive")
    parser.add_argument("--notices", type=Path, help="NOTICES file or folder to include")
    parser.add_argument("--sbom", type=Path, help="sbom.json to include")
    parser.add_argument("--pnpm-store", type=Path, help="pnpm store to install from")
    parser.add_argument("--macdeployqt", type=Path, default=Path(DEFAULT_MACDEPLOYQT))
    parser.add_argument("--library-root", type=Path, action="append", dest="library_roots")
    parser.add_argument(
        "--ffmpeg-folder",
        type=Path,
        help="Windows: the folder with ffmpeg.exe, ffprobe.exe and LICENSE of FFMPEG_WINDOWS",
    )
    return parser.parse_args(argv)


def verified_node_archive(platform: str, given: Path | None, scratch: Path) -> Path:
    """Return the pinned Node.js archive, checked against its SHA-256.

    Args:
        platform: "macos" or "windows".
        given: An archive the caller supplies; downloaded when omitted.
        scratch: Where a download is kept.
    """
    name, expected = NODE_ARCHIVES[platform]
    archive = given or scratch / name
    if given is None:
        try:
            urllib.request.urlretrieve(NODE_URL + name, archive)
        except OSError as error:
            raise PackageError(
                f"Cannot download {NODE_URL}{name}: {error}. Fix: pass --node-archive."
            ) from error
    actual = sha256_file(archive)
    if actual != expected:
        raise PackageError(
            f"{archive} is not the pinned Node.js {NODE_VERSION} archive {name}: "
            f"SHA-256 {actual}, expected {expected}."
        )
    return archive


def extract_node(archive: Path, destination: Path) -> Path:
    """Unpack the Node.js archive and return the folder that holds the program.

    Args:
        archive: The verified tar.gz or zip.
        destination: A new folder.
    """
    destination.mkdir()
    if archive.suffix == ".zip":
        with zipfile.ZipFile(archive) as bundle:
            bundle.extractall(destination)
    else:
        with tarfile.open(archive) as bundle:
            bundle.extractall(destination, filter="data")
    roots = [entry for entry in destination.iterdir() if entry.is_dir()]
    if len(roots) != 1:
        raise PackageError(f"{archive} does not hold one Node.js folder.")
    return roots[0]


def node_program(node_root: Path) -> Path:
    """Return the node program inside an unpacked Node.js folder."""
    program = node_root / ("node.exe" if sys.platform == "win32" else "bin/node")
    if not program.is_file():
        raise PackageError(f"No node program at {program}.")
    return program


def corepack_script(node_root: Path) -> Path:
    """Return corepack's script inside an unpacked Node.js folder."""
    base = node_root if sys.platform == "win32" else node_root / "lib"
    script = base / "node_modules" / "corepack" / "dist" / "corepack.js"
    if not script.is_file():
        raise PackageError(f"No corepack at {script}.")
    return script


def pnpm(node_root: Path, folder: Path, arguments: list[str], store: Path | None) -> None:
    """Run pnpm, through the corepack of the pinned Node.js, in a folder.

    Args:
        node_root: The unpacked pinned Node.js.
        folder: Where to run.
        arguments: pnpm's arguments.
        store: A store to install from, preferring it to the network.
    """
    argv = [str(node_program(node_root)), str(corepack_script(node_root)), "pnpm", *arguments]
    if store is not None:
        argv += ["--store-dir", str(store), "--prefer-offline"]
    environment = dict(os.environ, CI="true")
    run(argv, cwd=folder, env=environment)


def reject_links(folder: Path) -> None:
    """Raise PackageError when a folder holds a symbolic link.

    Args:
        folder: The folder to walk.
    """
    for path in folder.rglob("*"):
        if path.is_symlink():
            raise PackageError(f"{path} is a link; an archive holds files only here.")


def build_adapter(node_root: Path, scratch: Path, store: Path | None) -> Path:
    """Build tools/mcp and return a folder holding its dist, production node_modules, package.json.

    Args:
        node_root: The unpacked pinned Node.js.
        scratch: A folder for the build.
        store: A pnpm store, or None.
    """
    source = SOURCE / "tools" / "mcp"
    build, production = scratch / "adapter-build", scratch / "adapter-prod"
    result = scratch / "adapter"
    for folder in (build, production):
        folder.mkdir()
        for name in ADAPTER_INPUTS:
            shutil.copy2(source / name, folder / name)
    shutil.copytree(source / "src", build / "src")
    flags = ["--frozen-lockfile", "--ignore-scripts"]
    pnpm(node_root, build, ["install", *flags], store)
    typescript = build / "node_modules" / "typescript" / "bin" / "tsc"
    run(
        [str(node_program(node_root)), str(typescript), "-p", "tsconfig.build.json"],
        cwd=build,
    )
    hoisted = ["--prod", *flags, "--config.node-linker=hoisted"]
    pnpm(node_root, production, ["install", *hoisted], store)
    shutil.rmtree(production / "node_modules" / ".bin", ignore_errors=True)
    result.mkdir()
    shutil.copytree(build / "dist", result / "dist")
    shutil.copytree(production / "node_modules", result / "node_modules")
    shutil.copy2(source / "package.json", result / "package.json")
    reject_links(result)
    if not (result / "dist" / "cli.js").is_file():
        raise PackageError("The adapter build produced no dist/cli.js.")
    if not (result / "node_modules" / "@modelcontextprotocol" / "server").is_dir():
        raise PackageError("The production install has no @modelcontextprotocol/server.")
    if (result / "node_modules" / "typescript").exists():
        raise PackageError("The production install holds a development dependency.")
    return result


def template_identifier(template: Path) -> str:
    """Return a digest of every file of a stuff template, by relative path.

    The application reads it to know when the template changed.

    Args:
        template: The installed stuff-template folder.
    """
    lines = sorted(
        f"{path.relative_to(template).as_posix()}\t{sha256_file(path)}\n"
        for path in template.rglob("*")
        if path.is_file()
    )
    return hashlib.sha256("".join(lines).encode("utf-8")).hexdigest()


def install_template(resources: Path) -> str:
    """Copy the source stuff to resources/stuff-template, write stuff-template.id, return the id.

    Args:
        resources: The folder that holds the template, beside the application's other data.
    """
    source = SOURCE / "stuff"
    template = resources / "stuff-template"
    reject_links(source)
    shutil.copytree(source, template, ignore=shutil.ignore_patterns(*STUFF_JUNK))
    identifier = template_identifier(template)
    (resources / "stuff-template.id").write_text(identifier + "\n", encoding="ascii")
    return identifier


def library_roots(arguments: argparse.Namespace) -> list[Path]:
    """Return the folders macOS libraries are copied from: the given ones, else the defaults.

    Args:
        arguments: The parsed command line.
    """
    return arguments.library_roots or [Path(r) for r in DEFAULT_LIBRARY_ROOTS if Path(r).is_dir()]


def add_extras(layout: Layout, arguments: argparse.Namespace, platform: str, version: str) -> None:
    """Add NOTICES and sbom.json: the ones the caller gave, and made ones for what is missing.

    Args:
        layout: The platform's layout.
        arguments: The parsed command line.
        platform: "macos" or "windows".
        version: The version the packaged application reports.
    """
    notices, sbom = arguments.notices, arguments.sbom
    made = None
    if notices is None or sbom is None:
        archive, sha256 = NODE_ARCHIVES[platform]
        made = generate(
            layout.root,
            platform,
            version=version,
            node=NodeRelease(NODE_VERSION, archive, sha256),
            build_tree=arguments.build_tree.resolve(strict=True),
            library_roots=library_roots(arguments) if platform == "macos" else (),
            ffmpeg=FFMPEG_WINDOWS if platform == "windows" else None,
        )
    target = layout.resources / "NOTICES"
    if notices is None and made is not None:
        target.write_text(made.notices, encoding="utf-8")
    elif notices is not None and notices.is_dir():
        shutil.copytree(notices, target)
    elif notices is not None:
        shutil.copy2(notices, target)
    if sbom is None and made is not None:
        text = json.dumps(made.sbom, indent=2) + "\n"
        (layout.resources / "sbom.json").write_text(text, encoding="utf-8")
    elif sbom is not None:
        shutil.copy2(sbom, layout.resources / "sbom.json")


def install_adapter(layout: Layout, adapter: Path, node_root: Path) -> None:
    """Put the adapter and the pinned Node.js inside the application.

    Args:
        layout: The platform's layout.
        adapter: The folder build_adapter returned.
        node_root: The unpacked pinned Node.js.
    """
    shutil.copytree(adapter, layout.mcp)
    layout.node_target.parent.mkdir(parents=True)
    shutil.copy2(node_program(node_root), layout.node_target)
    shutil.copy2(node_root / "LICENSE", layout.mcp / "node" / "LICENSE")
    if sys.platform != "win32":
        layout.node_target.chmod(0o755)


@contextmanager
def clean_environment() -> Generator[None]:
    """Run without DYLD_ and QT_ overrides, so the packaged copy must stand on its own."""
    removed = {k: v for k, v in os.environ.items() if k.startswith(("DYLD_", "QT_"))}
    for key in removed:
        del os.environ[key]
    try:
        yield
    finally:
        os.environ.update(removed)


def read_identity(executable: Path) -> dict[str, Any]:
    """Start the packaged application's worker once and return what it reports about itself.

    Args:
        executable: The packaged application's main program.

    Returns:
        version and build_digest (worker.build) and protocol_version (capabilities).
    """
    from mcp_worker import Worker  # the acceptance client; imported here to keep --help light

    with tempfile.TemporaryDirectory(prefix="groundzero-identity-") as directory:
        root = Path(directory).resolve(strict=True)
        (root / "workspace").mkdir()
        (root / "inputs").mkdir()
        worker = Worker(executable, root / "workspace", root / "inputs", root / "worker.log")
        try:
            request = {"id": "identity", "method": "automation.capabilities"}
            request["params"] = {"limit": 1}
            response = worker.exchange(json.dumps(request).encode())
        finally:
            worker.close()
    result = response.get("result")
    if not isinstance(result, dict):
        raise PackageError(f"automation.capabilities failed in the packaged app: {response}")
    build = result["worker"]["build"]
    return {
        "version": build["version"],
        "build_digest": build["build_digest"],
        "protocol_version": result["protocol_version"],
    }


def write_release(
    layout: Layout, identity: dict[str, Any], minimum: MinimumSystem | None = None
) -> None:
    """Write mcp/release.json from the packaged application's own identity.

    Args:
        layout: The platform's layout.
        identity: What read_identity returned.
        minimum: The oldest macOS the macOS package declares and what sets it; None on Windows.
    """
    adapter = json.loads((layout.mcp / "package.json").read_text(encoding="utf-8"))
    record: dict[str, Any] = {
        "schema": RELEASE_SCHEMA,
        "version": identity["version"],
        "build_digest": identity["build_digest"],
        "protocol_version": identity["protocol_version"],
        "adapter_version": adapter["version"],
    }
    if minimum is not None:
        record["minimum_system"] = {"version": minimum.version, "file": minimum.file}
    (layout.mcp / "release.json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")


def macos_layout(output: Path) -> Layout:
    """Return the macOS layout under an output folder."""
    root = output / "GroundZero.app"
    resources = root / "Contents" / "Resources"
    return Layout(
        name="macOS-arm64",
        root=root,
        resources=resources,
        executable=root / "Contents" / "MacOS" / "OpenToonz",
        node_target=resources / "mcp" / "node" / "bin" / "node",
        archive_suffix="macOS-arm64",
    )


def windows_layout(output: Path) -> Layout:
    """Return the Windows layout under an output folder."""
    root = output / "GroundZero"
    return Layout(
        name="Windows-x64",
        root=root,
        resources=root,
        executable=root / "OpenToonz.exe",
        node_target=root / "mcp" / "node" / "node.exe",
        archive_suffix="Windows-x64",
    )


def leave_out(application: Path) -> list[str]:
    """Remove what the release leaves out, and the folders that hold nothing else afterwards.

    Args:
        application: The application folder, deployed.

    Returns:
        The removed paths, relative to the application folder.
    """
    removed = []
    for path in left_out_paths(application):
        removed.append(path.relative_to(application).as_posix())
        if path.is_dir() and not path.is_symlink():
            shutil.rmtree(path)
        else:
            path.unlink()
        parent = path.parent
        while parent != application and not any(parent.iterdir()):
            parent.rmdir()
            parent = parent.parent
    return removed


def otool_dependencies(image: Path) -> tuple[str, ...]:
    """Return the dylib names a Mach-O image links, read with otool.

    Args:
        image: The Mach-O file.
    """
    from macos_bundle import command, parse_image

    return parse_image(command(["/usr/bin/otool", "-l", str(image)])).dependencies


def drop_unlinked_frameworks(
    application: Path,
    names: tuple[str, ...] = KEYBOARD_ONLY_FRAMEWORKS,
    dependencies: Callable[[Path], tuple[str, ...]] = otool_dependencies,
) -> list[str]:
    """Remove the named frameworks that no image outside them links, until none is left.

    A framework another one links stays until that one is gone, so a chain of them (Qt Quick
    links Qt QML Models) goes in order.

    Args:
        application: The application folder, deployed and with what the release leaves out gone.
        names: Framework names without the ".framework" suffix.
        dependencies: Reads the dylib names an image links; replaceable for a test.

    Returns:
        The removed folders, relative to the application folder.
    """
    removed: list[str] = []
    contents = application / "Contents"
    while True:
        present = {n: contents / "Frameworks" / f"{n}.framework" for n in names}
        present = {name: path for name, path in present.items() if path.is_dir()}
        images = [path for path in sorted(contents.rglob("*")) if is_macho(path)]
        linked: set[str] = set()
        for image in images:
            for name, framework in present.items():
                if framework in image.parents:
                    continue
                if any(f"/{name}.framework/" in link for link in dependencies(image)):
                    linked.add(name)
        unlinked = sorted(set(present) - linked)
        if not unlinked:
            return removed
        for name in unlinked:
            shutil.rmtree(present[name])
            removed.append(present[name].relative_to(application).as_posix())


def require_left_out_absent(application: Path) -> None:
    """Raise PackageError when the application folder holds what the release leaves out.

    Args:
        application: The application folder, complete.
    """
    held = [p.relative_to(application).as_posix() for p in left_out_paths(application)]
    if held:
        reason = left_out_reason(held[0])
        raise PackageError(f"The package holds what the release leaves out ({reason}): {held[:10]}")


def add_ffmpeg(layout: Layout, arguments: argparse.Namespace) -> str:
    """Copy ffmpeg and ffprobe of the Homebrew FFmpeg into Resources/ffmpeg.

    That FFmpeg is the one whose libraries the application loads through OpenCV, so the programs
    are built from the same release and macos_bundle.py lets them share the libraries.

    Args:
        layout: The macOS layout.
        arguments: The parsed command line.

    Returns:
        The FFmpeg release the programs come from, such as "8.1.2".
    """
    programs = ffmpeg_program_paths(library_roots(arguments))
    keg = keg_of(programs["ffmpeg"]) if programs else None
    if keg is None:
        raise PackageError(
            "No Homebrew FFmpeg with ffmpeg and ffprobe was found (opt/ffmpeg/bin below the "
            "library roots). Fix: brew install ffmpeg, the formula OpenCV's libraries link, "
            "or pass its prefix's lib folder with --library-root."
        )
    folder = layout.resources / FFMPEG_FOLDER
    folder.mkdir()
    for name, source in programs.items():
        shutil.copy2(source, folder / name)
        (folder / name).chmod(0o755)
    return re.sub(r"_\d+$", "", keg.version)


@dataclass(frozen=True)
class FfmpegReport:
    """What `ffmpeg -version` says: the release, and each library as (built against, loaded)."""

    version: str
    libraries: dict[str, tuple[str, str]]


def parse_ffmpeg_report(output: str) -> FfmpegReport:
    """Read the output of `ffmpeg -version` or `ffprobe -version`.

    Args:
        output: Its standard output.
    """
    found = FFMPEG_VERSION.search(output)
    if found is None:
        raise PackageError(f"The program printed no version line: {output[:300]!r}")
    libraries = {}
    for line in FFMPEG_LIBRARY.finditer(output):
        name, *numbers = line.groups()
        libraries[name] = (".".join(numbers[:3]), ".".join(numbers[3:]))
    return FfmpegReport(found.group(1), libraries)


def program_report(program: Path) -> FfmpegReport:
    """Run a packaged FFmpeg program with -version and read what it reports.

    Args:
        program: The ffmpeg or ffprobe file inside the application.
    """
    return parse_ffmpeg_report(run([str(program), "-version"]).stdout)


def dylib_version(dylib: Path) -> str:
    """Return the current version a dylib declares for itself, read with otool.

    Args:
        dylib: The Mach-O dynamic library.
    """
    from macos_bundle import command

    lines = command(["/usr/bin/otool", "-L", str(dylib)]).splitlines()
    found = DYLIB_VERSION.search(lines[1]) if len(lines) > 1 else None
    if found is None:
        raise PackageError(f"{dylib} declares no current version: {lines[:2]}")
    return found.group(1)


def require_ffmpeg_closed(
    folder: Path, dependencies: Callable[[Path], tuple[str, ...]] = otool_dependencies
) -> None:
    """Raise PackageError when a bundled FFmpeg program still points at the build host.

    Args:
        folder: Contents/Resources/ffmpeg of the packaged application.
        dependencies: Reads the dylib names an image links; replaceable for a test.
    """
    for name in FFMPEG_PROGRAMS:
        host = [d for d in dependencies(folder / name) if d.startswith(HOST_PREFIXES)]
        if host:
            raise PackageError(
                f"{name} in the package still links the build host's {host[:3]}. Fix: "
                "ci-scripts/macos_bundle.py rewrites every image below Contents; check that it ran."
            )


def require_matching_libraries(
    application: Path,
    report: FfmpegReport,
    version_of: Callable[[Path], str] = dylib_version,
) -> list[str]:
    """Require every library a program reports to be the bundled one it was built against.

    Args:
        application: The application folder.
        report: What the program printed.
        version_of: Reads a dylib's current version; replaceable for a test.

    Returns:
        The libraries checked, sorted.
    """
    frameworks = application / "Contents" / "Frameworks"
    for name, (built, loaded) in report.libraries.items():
        held = sorted(frameworks.glob(f"{name}.*.dylib"))
        if len(held) != 1:
            raise PackageError(f"The program reports {name}; Contents/Frameworks holds {held}.")
        bundled = version_of(held[0])
        if not built == loaded == bundled:
            raise PackageError(
                f"{name}: the program was built against {built} and loads {loaded}, but the "
                f"package bundles {bundled}. Fix: package from one Homebrew FFmpeg release."
            )
    return sorted(report.libraries)


def require_matching_ffmpeg(
    application: Path,
    release: str,
    report_of: Callable[[Path], FfmpegReport] = program_report,
    version_of: Callable[[Path], str] = dylib_version,
    dependencies: Callable[[Path], tuple[str, ...]] = otool_dependencies,
) -> dict[str, Any]:
    """Require the bundled FFmpeg programs to be closed over the bundle and one release with it.

    Both programs must name no build host path, report the release their keg has, and load the
    libraries of Contents/Frameworks at the versions they were built against (the same files
    OpenCV's video module loads, which macos_bundle.py keeps to one copy).

    Args:
        application: The application folder, with the closure rewritten.
        release: The release of the Homebrew FFmpeg the programs were copied from.
        report_of: Runs a program and reads its report; replaceable for a test.
        version_of: Reads a dylib's current version; replaceable for a test.
        dependencies: Reads the dylib names an image links; replaceable for a test.

    Returns:
        What was checked, for the summary.
    """
    folder = application / "Contents" / "Resources" / FFMPEG_FOLDER
    require_ffmpeg_closed(folder, dependencies)
    checked: set[str] = set()
    for name in FFMPEG_PROGRAMS:
        report = report_of(folder / name)
        if report.version != release:
            raise PackageError(
                f"{name} reports release {report.version}, but its libraries are {release}."
            )
        checked.update(require_matching_libraries(application, report, version_of))
    missing = {"libavcodec", "libavformat", "libavutil"} - checked
    if missing:
        raise PackageError(f"The programs reported no {sorted(missing)}; the check proved nothing.")
    return {"ffmpeg_release": release, "ffmpeg_libraries": sorted(checked)}


WINDOWS_FFMPEG_FIX = (
    f"Fix: extract bin/ffmpeg.exe, bin/ffprobe.exe and LICENSE of {FFMPEG_WINDOWS.archive} into "
    "one folder and pass it with --ffmpeg-folder (release.yml does)."
)


def require_ffmpeg_folder(folder: Path | None, platform: str) -> None:
    """Raise PackageError unless --ffmpeg-folder is what the platform's package needs.

    The Windows package carries the programs and their licence, so a missing folder, program or
    licence stops it before anything is built. The macOS package copies the programs of the
    Homebrew FFmpeg instead and takes no folder.

    Args:
        folder: The value of --ffmpeg-folder.
        platform: "macos" or "windows".
    """
    if platform == "macos":
        if folder is not None:
            raise PackageError(
                "--ffmpeg-folder is for the Windows package; the macOS package copies the "
                "programs of the Homebrew FFmpeg (--library-root)."
            )
        return
    if folder is None:
        raise PackageError(
            f"The Windows package bundles FFmpeg {FFMPEG_WINDOWS.version}, but no "
            f"--ffmpeg-folder was given. {WINDOWS_FFMPEG_FIX}"
        )
    if not folder.is_dir():
        raise PackageError(f"--ffmpeg-folder {folder} is not a folder. {WINDOWS_FFMPEG_FIX}")
    wanted = [*(f"{name}.exe" for name in FFMPEG_PROGRAMS), FFMPEG_LICENSE_FILE]
    absent = [name for name in wanted if not (folder / name).is_file()]
    if absent:
        raise PackageError(f"--ffmpeg-folder {folder} lacks {absent}. {WINDOWS_FFMPEG_FIX}")


def add_windows_ffmpeg(layout: Layout, folder: Path) -> None:
    """Copy ffmpeg.exe, ffprobe.exe and the build's LICENSE into the package's ffmpeg folder.

    The folder is beside OpenToonz.exe: the editor's FFmpeg Path default ("./ffmpeg") and the
    adapter's installed media tools folder both name it.

    Args:
        layout: The Windows layout.
        folder: The folder require_ffmpeg_folder checked.
    """
    target = layout.resources / FFMPEG_FOLDER
    if target.exists():
        raise PackageError(
            f"{target} exists before FFmpeg is added. Fix: leave ffmpeg out of the folder the "
            "build's package step makes; the package adds the pinned build itself."
        )
    target.mkdir()
    for name in (*(f"{program}.exe" for program in FFMPEG_PROGRAMS), FFMPEG_LICENSE_FILE):
        shutil.copy2(folder / name, target / name)


def require_pinned_ffmpeg(
    application: Path,
    release: FfmpegRelease = FFMPEG_WINDOWS,
    report_of: Callable[[Path], FfmpegReport] = program_report,
) -> dict[str, Any]:
    """Require both bundled FFmpeg programs to run and to report the pinned release.

    Args:
        application: The Windows application folder.
        release: The pinned build.
        report_of: Runs a program and reads its report; replaceable for a test.

    Returns:
        What was checked, for the summary.
    """
    for name in FFMPEG_PROGRAMS:
        reported = report_of(application / FFMPEG_FOLDER / f"{name}.exe").version
        found = FFMPEG_RELEASE.match(reported)
        if found is None or found.group(0) != release.version:
            raise PackageError(
                f"{name}.exe reports version {reported}, but the package pins FFmpeg "
                f"{release.version} ({release.archive}). Fix: pass the folder extracted from "
                "that archive, or change FFMPEG_WINDOWS and the FFMPEG_VERSION and "
                "FFMPEG_SHA256 of workflow_windows.yml and release.yml together."
            )
    return {"ffmpeg_release": release.version}


def otool_load_commands(image: Path) -> str:
    """Return the load commands of a Mach-O file as otool -l prints them.

    Args:
        image: The Mach-O file; each slice of a universal one is listed under its architecture.
    """
    return run(["/usr/bin/otool", "-l", str(image)]).stdout


def system_version(text: str, where: str) -> str:
    """Return a macOS version as given, raising PackageError when it is not one.

    Args:
        text: A version such as "27.2" or "10.15.1".
        where: What the version was read from, for the message.
    """
    if not SYSTEM_VERSION.match(text):
        raise PackageError(f"{where} is not a macOS version such as 27.2: {text!r}.")
    return text


def version_key(text: str) -> tuple[int, int, int]:
    """Return a macOS version as numbers that compare, "27.2" equal to "27.2.0".

    Args:
        text: A version that system_version accepted.
    """
    numbers = [int(part) for part in text.split(".")]
    return (numbers[0], numbers[1], numbers[2] if len(numbers) > 2 else 0)


def load_command_minimum(block: str) -> str | None:
    """Return the macOS version one load command declares, or None when it declares none.

    Args:
        block: The text of one load command in otool -l's output.
    """
    kind = re.search(r"^\s*cmd (LC_\w+)\s*$", block, re.MULTILINE)
    if kind is None or kind.group(1) not in ("LC_BUILD_VERSION", "LC_VERSION_MIN_MACOSX"):
        return None

    def field(name: str) -> str:
        found = re.search(rf"^\s*{name} (\S+)\s*$", block, re.MULTILINE)
        if found is None:
            raise PackageError(f"A {kind.group(1)} load command has no {name} field: {block[:200]}")
        return found.group(1)

    if kind.group(1) == "LC_VERSION_MIN_MACOSX":
        return system_version(field("version"), "LC_VERSION_MIN_MACOSX version")
    if field("platform").lower() not in ("1", "macos"):
        return None
    return system_version(field("minos"), "LC_BUILD_VERSION minos")


def parse_minimum_systems(output: str) -> list[str]:
    """Return the macOS versions an image declares, one per slice that declares one.

    A universal file has one slice per architecture; the archive is arm64, so only the arm64
    slices (arm64e too) count. Text that is no Mach-O listing (otool says "is not an object
    file") declares none.

    Args:
        output: What otool -l printed for one file.
    """
    pieces = SLICE_HEADER.split(output)
    if len(pieces) == 1:
        slices = [output]
    else:
        pairs = zip(pieces[1::2], pieces[2::2], strict=True)
        slices = [text for architecture, text in pairs if architecture.startswith("arm64")]
    found = []
    for text in slices:
        for block in LOAD_COMMAND.split(text)[1:]:
            version = load_command_minimum(block)
            if version is not None:
                found.append(version)
    return found


def bundled_minimum_system(
    application: Path, load_commands: Callable[[Path], str] = otool_load_commands
) -> MinimumSystem:
    """Return the highest minimum macOS any Mach-O file of the application declares.

    Args:
        application: The application folder, complete.
        load_commands: Reads a file's otool -l output; replaceable for a test.

    Returns:
        The version and the file (relative to the application folder, "/" separators) that
        declares it; the first in path order when several declare it.
    """
    highest: MinimumSystem | None = None
    for image in sorted((application / "Contents").rglob("*")):
        if not is_macho(image):
            continue
        for version in parse_minimum_systems(load_commands(image)):
            if highest is None or version_key(version) > version_key(highest.version):
                highest = MinimumSystem(version, image.relative_to(application).as_posix())
    if highest is None:
        raise PackageError(
            f"No Mach-O file in {application} declares a minimum macOS version, so the "
            "package cannot say which macOS it starts on. Fix: check that otool -l lists "
            "LC_BUILD_VERSION for the bundle's files."
        )
    return highest


def declared_system_version(info: dict[str, Any]) -> str | None:
    """Return the LSMinimumSystemVersion an Info.plist declares, None when it has none.

    Args:
        info: The Info.plist as plistlib read it.
    """
    declared = info.get(MINIMUM_SYSTEM_KEY)
    if declared is None:
        return None
    where = f"{INFO_PLIST} {MINIMUM_SYSTEM_KEY}"
    if not isinstance(declared, str):
        raise PackageError(f"{where} is {declared!r}, not text.")
    return system_version(declared, where)


def raise_minimum_system(
    application: Path, load_commands: Callable[[Path], str] = otool_load_commands
) -> MinimumSystem:
    """Make the application's LSMinimumSystemVersion at least what its bundled files need.

    The Info.plist's value is raised to the highest minimum of the Mach-O files (set when it is
    absent or lower) and never lowered.

    Args:
        application: The application folder, complete.
        load_commands: Reads a file's otool -l output; replaceable for a test.

    Returns:
        The version now declared and what sets it: the file that needs it, or Info.plist when it
        already declared a higher one.
    """
    needed = bundled_minimum_system(application, load_commands)
    path = application / INFO_PLIST
    try:
        original = path.read_bytes()
        info = plistlib.loads(original)
    except (OSError, ValueError, ExpatError) as error:
        raise PackageError(
            f"{path} cannot be read as an Info.plist ({error}), so {MINIMUM_SYSTEM_KEY} cannot be "
            f"raised to {needed.version}, which {needed.file} needs."
        ) from error
    declared = declared_system_version(info)
    if declared is not None and version_key(declared) > version_key(needed.version):
        return MinimumSystem(declared, INFO_PLIST)
    info[MINIMUM_SYSTEM_KEY] = needed.version
    form = plistlib.FMT_BINARY if original.startswith(b"bplist") else plistlib.FMT_XML
    try:
        path.write_bytes(plistlib.dumps(info, fmt=form))
        written = plistlib.loads(path.read_bytes()).get(MINIMUM_SYSTEM_KEY)
    except (OSError, ValueError, ExpatError) as error:
        raise PackageError(
            f"{INFO_PLIST} declares {declared or 'no'} {MINIMUM_SYSTEM_KEY} and cannot be "
            f"raised to {needed.version}, which {needed.file} needs ({error}); the application "
            "would not start on older macOS. Fix: make the file writable."
        ) from error
    if written != needed.version:
        raise PackageError(
            f"{INFO_PLIST} reads {MINIMUM_SYSTEM_KEY} {written!r} after it was set to "
            f"{needed.version}."
        )
    return needed


def prepare_macos(layout: Layout, build_tree: Path, arguments: argparse.Namespace) -> str:
    """Copy the application from the build tree and close its dependencies.

    Args:
        layout: The macOS layout.
        build_tree: The CMake build tree.
        arguments: The parsed command line.

    Returns:
        The release of the FFmpeg programs added to the application.
    """
    source = build_tree / "toonz" / "OpenToonz.app"
    if not (source / "Contents" / "MacOS" / "OpenToonz").is_file():
        raise PackageError(f"{source} is not a built application. Fix: build the OpenToonz target.")
    run(["/usr/bin/ditto", str(source), str(layout.root)])
    for name in TEST_ONLY:
        (layout.root / "Contents" / "MacOS" / name).unlink(missing_ok=True)
    helpers = layout.root / "Contents" / "MacOS"
    deploy = [str(arguments.macdeployqt), str(layout.root), "-verbose=1", "-always-overwrite"]
    deploy += [f"-executable={helpers / helper}" for helper in HELPERS]
    closure = str(SOURCE / "ci-scripts" / "macos_bundle.py")
    rewrite = [sys.executable, closure, str(layout.root)]
    for root in library_roots(arguments):
        rewrite += ["--library-root", str(root)]
    run(deploy)
    leave_out(layout.root)
    drop_unlinked_frameworks(layout.root)
    release = add_ffmpeg(layout, arguments)
    for step in (rewrite, [sys.executable, closure, "--verify", str(layout.root)]):
        run(step)
    return release


def prepare_windows(layout: Layout, build_tree: Path, ffmpeg_folder: Path) -> None:
    """Copy the deployed Windows folder, without its portable stuff and debug files, and add FFmpeg.

    Args:
        layout: The Windows layout.
        build_tree: The build tree holding the Opentoonz folder the Windows workflow makes.
        ffmpeg_folder: The checked folder of the pinned FFmpeg programs and licence.
    """
    source = build_tree / "Opentoonz"
    if not any(entry.name.lower() == "opentoonz.exe" for entry in source.glob("*.exe")):
        raise PackageError(f"{source} holds no OpenToonz.exe. Fix: run the Windows package step.")
    shutil.copytree(source, layout.root, ignore=shutil.ignore_patterns("*.pdb", "vc_redist*.exe"))
    shutil.rmtree(layout.root / "portablestuff", ignore_errors=True)
    for name in TEST_ONLY:
        (layout.root / f"{name}.exe").unlink(missing_ok=True)
    found = next(e for e in layout.root.glob("*.exe") if e.name.lower() == "opentoonz.exe")
    if found.name != layout.executable.name:
        found.rename(layout.executable)
    leave_out(layout.root)
    add_windows_ffmpeg(layout, ffmpeg_folder)


def seal_macos_bundle(application: Path) -> None:
    """Sign the application bundle as a whole, ad hoc, once nothing else will be added to it.

    Each image is already signed on its own, but macOS checks a downloaded application by the
    bundle's signature, which lists every file. Without one it calls the application damaged.
    The build identity in release.json leaves code signatures out, so it still holds.

    Args:
        application: The finished application bundle.
    """
    run(
        ["/usr/bin/codesign", "--force", "--deep", "--sign", "-", "--timestamp=none"]
        + [str(application)]
    )
    run(["/usr/bin/codesign", "--verify", "--deep", "--strict", str(application)])


def make_archive(layout: Layout, version: str, output: Path) -> Path:
    """Zip the application folder and write the checksum beside the archive.

    Args:
        layout: The platform's layout.
        version: The application version the packaged application reports.
        output: The output folder.
    """
    archive = output / f"GroundZero-{version}-{layout.archive_suffix}.zip"
    if sys.platform == "darwin":
        run(
            ["/usr/bin/ditto", "-c", "-k", "--norsrc", "--noextattr", "--noqtn", "--noacl"]
            + ["--keepParent", str(layout.root), str(archive)]
        )
    else:
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as bundle:
            for path in sorted(layout.root.rglob("*")):
                bundle.write(path, path.relative_to(layout.root.parent).as_posix())
    checksum = archive.with_name(archive.name + ".sha256")
    # One line that ends in a line feed on Windows too, where text mode would write CR LF:
    # sha256sum -c and shasum -c read the file's name up to the end of the line.
    line = f"{sha256_file(archive)}  {archive.name}\n"
    checksum.write_text(line, encoding="ascii", newline="\n")
    return archive


def package(arguments: argparse.Namespace) -> dict[str, Any]:
    """Make the archive and return a summary of what was made.

    Args:
        arguments: The parsed command line.
    """
    platform = host_platform()
    require_ffmpeg_folder(arguments.ffmpeg_folder, platform)
    output = arguments.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    layout = macos_layout(output) if platform == "macos" else windows_layout(output)
    with tempfile.TemporaryDirectory(prefix="groundzero-package-") as name:
        scratch = Path(name)
        archive = verified_node_archive(platform, arguments.node_archive, scratch)
        node_root = extract_node(archive, scratch / "node")
        adapter = build_adapter(node_root, scratch, arguments.pnpm_store)
        build_tree = arguments.build_tree.resolve(strict=True)
        proven: dict[str, Any] = {}
        minimum: MinimumSystem | None = None
        if platform == "macos":
            release = prepare_macos(layout, build_tree, arguments)
        else:
            prepare_windows(layout, build_tree, arguments.ffmpeg_folder)
        identifier = install_template(layout.resources)
        install_adapter(layout, adapter, node_root)
        if platform == "macos":
            closure = SOURCE / "ci-scripts" / "macos_bundle.py"
            run([sys.executable, str(closure), "--verify", str(layout.root)])
            minimum = raise_minimum_system(layout.root)
        require_left_out_absent(layout.root)
        with clean_environment():
            if platform == "macos":
                proven = require_matching_ffmpeg(layout.root, release)
            else:
                proven = require_pinned_ffmpeg(layout.root)
            identity = read_identity(layout.executable)
        add_extras(layout, arguments, platform, identity["version"])
        write_release(layout, identity, minimum)
        if platform == "macos":
            seal_macos_bundle(layout.root)
        packed = make_archive(layout, identity["version"], output)
    return {
        "archive": str(packed),
        "sha256": sha256_file(packed),
        "version": identity["version"],
        "build_digest": identity["build_digest"],
        "template_id": identifier,
        **({"minimum_system": minimum.version} if minimum is not None else {}),
        **proven,
    }


def main(argv: list[str] | None = None) -> int:
    """Package and print the summary as JSON."""
    try:
        summary = package(parse_arguments(argv))
    except (PackageError, SbomError, OSError) as error:
        print(f"::error title=Release package::{error}", file=sys.stderr)
        return 1
    print(json.dumps(summary, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
