"""Write sbom.json (CycloneDX 1.5) and NOTICES for a packaged GroundZero application.

Usage:
  mcp_release_sbom.py --application DIR --build-tree DIR --output DIR [--platform macos|windows]
      [--lockfile FILE] [--library-root DIR ...]

DIR is the packaged application folder (GroundZero.app on macOS, GroundZero on Windows) with
its mcp/release.json. mcp_release_package.py calls generate() itself when it is not given
--sbom and --notices; this command makes the same documents for an application that is already
packaged. Nothing in the application is changed.

What the bill lists, and where each fact comes from:
  GroundZero         the application's own programs and libraries; the repository's LICENSE.txt
  Node.js            the pinned release; the LICENSE the package copied beside it
  npm packages       the production closure of tools/mcp/pnpm-lock.yaml; versions, licences and
                     texts from the package folders installed in mcp/node_modules
  native libraries   macOS: each Mach-O file below Frameworks and PlugIns, traced to its
                     Homebrew keg, whose sbom.spdx.json gives the version, licence and source;
                     Windows: each DLL, matched by name to mcp_release_libraries.WINDOWS_PREBUILT
  FFmpeg             macOS: its Homebrew keg, with the libraries and the two programs;
                     Windows: the two programs of the ffmpeg folder and the LICENSE kept beside
                     them, for the pinned release (mcp_release_package.FFMPEG_WINDOWS)
  compiled-in code   mcp_release_libraries.STATIC and the Windows entries without a DLL; the
                     licences CMake fetches (Partio) are read from the build tree
  LZO                the two programs lzocompress and lzodecompress, the only files it is
                     compiled into: the Homebrew keg the build tree's CMakeCache.txt names
                     (macOS) or the repository's 2.03 (Windows)

A GPL component (a GPL licence, not the LGPL) gets a paragraph in NOTICES that names its
licence and the exact source of its version, and where its entry says how the application uses
it (mcp_release_libraries.NOTES). A GPL component built from a git revision has the revision's
archive pinned in mcp_release_libraries.GIT_SOURCES; one that is not pinned is an error.

Every component needs a name, a version, an accepted SPDX licence, a source and a licence text.
A component that lacks one, a file that no component accounts for, a locked package that is not
installed and an installed package that is not locked are all errors; all of them are reported
together.
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import re
import sys
import textwrap
import uuid
from collections import Counter
from collections.abc import Callable, Iterable
from dataclasses import dataclass, field
from datetime import UTC, datetime
from pathlib import Path
from typing import Any

from mcp_release_components import (
    LICENSES,
    Component,
    Problems,
    SbomError,
    check_component,
    license_files,
    load_texts,
)
from mcp_release_libraries import (
    SOURCE,
    FfmpegRelease,
    Scan,
    application_binaries,
    application_component,
    mach_o_uuids,
    macos_scan,
    package_statement,
    windows_scan,
)

LOCKFILE = SOURCE / "tools" / "mcp" / "pnpm-lock.yaml"
KEY_LINE = re.compile(r"^( *)('[^']*'|\"[^\"]*\"|[^\s'\"#][^:]*?):(?: +(.*))?$")
ARCHIVE_SUFFIXES = (".tar.gz", ".tgz", ".tar.xz", ".tar.bz2", ".zip", ".7z")
SPEC_VERSION = "1.5"
NOTICE_WIDTH = 78


@dataclass(frozen=True)
class NodeRelease:
    """The pinned Node.js release.

    Attributes:
        version: The version, such as "22.23.5".
        archive: The file name of the release archive for the platform.
        sha256: The archive's SHA-256.
    """

    version: str
    archive: str
    sha256: str


@dataclass(frozen=True)
class Documents:
    """The two documents the release carries."""

    notices: str
    sbom: dict[str, Any]


# --- the lockfile ---------------------------------------------------------------------------


@dataclass
class Lock:
    """The parts of a pnpm lockfile the bill reads."""

    roots: list[tuple[str, str]] = field(default_factory=list)
    snapshots: dict[str, tuple[bool, list[tuple[str, str]]]] = field(default_factory=dict)
    integrity: dict[str, str] = field(default_factory=dict)


@dataclass(frozen=True)
class Locked:
    """One package of the production closure."""

    name: str
    version: str
    integrity: str
    optional: bool


def _split(key: str) -> tuple[str, str]:
    """Split "name@version(peers)" into the name and the version with its peers."""
    at = key.index("@", 1)
    return key[:at], key[at + 1 :]


def _bare(version: str) -> str:
    """Return a lockfile version without its peer-dependency suffix."""
    return version.split("(", 1)[0]


def _lines(text: str) -> Iterable[tuple[str, int, str, str]]:
    """Yield (section, indent, key, value) for every key line of a lockfile's last document."""
    document = text.split("\n---\n")[-1]
    section = ""
    for raw in document.splitlines():
        match = KEY_LINE.match(raw)
        if raw.strip() in {"", "---"} or raw.lstrip().startswith("#") or not match:
            continue
        indent = len(match.group(1))
        key = match.group(2).strip("'\"")
        if indent == 0:
            section = key
        yield section, indent, key, match.group(3) or ""


@dataclass
class _Position:
    """Where the line reader is inside a lockfile entry."""

    group: str = ""
    entry: str = ""
    name: str = ""


DEPENDENCY_GROUPS = frozenset({"dependencies", "optionalDependencies"})


def _importer(lock: Lock, at: _Position, indent: int, key: str, value: str) -> None:
    """Read one line of the importers section: the project's direct dependencies."""
    if indent == 4:
        at.group = key
    elif indent == 6:
        at.name = key
    elif indent == 8 and key == "version" and at.group in DEPENDENCY_GROUPS:
        lock.roots.append((at.name, value.strip("'\"")))


def _snapshot(lock: Lock, at: _Position, indent: int, key: str, value: str) -> None:
    """Read one line of the snapshots section: each package's dependencies."""
    if indent == 2:
        at.entry = key
        lock.snapshots[key] = (False, [])
    elif indent == 4:
        at.group = key
        if key == "optional" and value == "true":
            lock.snapshots[at.entry] = (True, lock.snapshots[at.entry][1])
    elif indent == 6 and at.group in DEPENDENCY_GROUPS:
        lock.snapshots[at.entry][1].append((key, value.strip("'\"")))


def _package(lock: Lock, at: _Position, indent: int, key: str, value: str) -> None:
    """Read one line of the packages section: each package's integrity hash."""
    if indent == 2:
        at.entry = key
    elif indent == 4 and key == "resolution":
        found = re.search(r"integrity: (sha\d+-[A-Za-z0-9+/=]+)", value)
        lock.integrity[at.entry] = found.group(1) if found else ""


def parse_lockfile(text: str) -> Lock:
    """Read the roots, the dependency graph and the integrity hashes of a pnpm lockfile.

    pnpm may write an environment document before the project's; the last document is the
    project's.

    Args:
        text: The contents of pnpm-lock.yaml.
    """
    lock = Lock()
    at = _Position()
    handlers = {"importers": _importer, "snapshots": _snapshot, "packages": _package}
    for section, indent, key, value in _lines(text):
        if section in handlers:
            handlers[section](lock, at, indent, key, value)
    return lock


def production_closure(lock: Lock, problems: Problems) -> list[Locked]:
    """Return every package the production dependencies need, directly or not.

    Args:
        lock: The parsed lockfile.
        problems: Where a package missing from the lockfile's graph is recorded.
    """
    found: dict[str, Locked] = {}
    todo = list(lock.roots)
    while todo:
        name, version = todo.pop()
        key = f"{name}@{version}"
        if key in found:
            continue
        snapshot = lock.snapshots.get(key)
        if snapshot is None:
            problems.add(f"{key}: in the lockfile's dependencies but has no snapshot")
            continue
        bare = _bare(version)
        found[key] = Locked(name, bare, lock.integrity.get(f"{name}@{bare}", ""), snapshot[0])
        todo.extend(snapshot[1])
    return sorted(found.values(), key=lambda item: (item.name, item.version))


# --- npm packages ---------------------------------------------------------------------------


def installed_packages(node_modules: Path) -> dict[tuple[str, str], Path]:
    """Index the package folders of a hoisted node_modules by (name, version), nested ones too.

    Args:
        node_modules: The adapter's node_modules folder.
    """
    found: dict[tuple[str, str], Path] = {}
    if not node_modules.is_dir():
        return found
    for child in sorted(node_modules.iterdir()):
        if child.name.startswith("."):
            continue
        folders = sorted(child.iterdir()) if child.name.startswith("@") else [child]
        for folder in folders:
            record = _package_json(folder)
            if record:
                found[(str(record["name"]), str(record["version"]))] = folder
                found.update(installed_packages(folder / "node_modules"))
    return found


def _package_json(folder: Path) -> dict[str, Any] | None:
    """Return a package folder's package.json, or None when it is not a package."""
    path = folder / "package.json"
    if not path.is_file():
        return None
    record = json.loads(path.read_text(encoding="utf-8"))
    return record if "name" in record and "version" in record else None


def package_license(record: dict[str, Any]) -> str:
    """Return the SPDX expression a package.json declares, or "" when it declares none.

    Args:
        record: The parsed package.json.
    """
    declared = record.get("license")
    if isinstance(declared, dict):
        declared = declared.get("type")
    if isinstance(declared, str):
        return declared
    listed = [i for i in record.get("licenses", []) if isinstance(i, dict)]
    several = [str(item.get("type", "")) for item in listed]
    return " OR ".join(several) if several and all(several) else ""


def integrity_hash(integrity: str) -> tuple[tuple[str, str], ...]:
    """Convert an npm "sha512-<base64>" integrity string to a CycloneDX hash pair.

    Args:
        integrity: The lockfile's integrity value.
    """
    algorithm, _, encoded = integrity.partition("-")
    names = {"sha256": "SHA-256", "sha384": "SHA-384", "sha512": "SHA-512"}
    if algorithm not in names:
        return ()
    return ((names[algorithm], base64.b64decode(encoded).hex()),)


def npm_component(item: Locked, folder: Path) -> Component:
    """Make the component of one installed npm package.

    Args:
        item: The lockfile's entry.
        folder: The package's folder in node_modules.
    """
    record = _package_json(folder) or {}
    base = item.name.rsplit("/", 1)[-1]
    return Component(
        name=item.name,
        version=item.version,
        license=package_license(record),
        source=f"https://registry.npmjs.org/{item.name}/-/{base}-{item.version}.tgz",
        purl="pkg:npm/" + item.name.replace("@", "%40", 1) + f"@{item.version}",
        texts=load_texts(license_files(folder)),
        hashes=integrity_hash(item.integrity),
    )


def npm_components(lockfile: Path, node_modules: Path, problems: Problems) -> list[Component]:
    """Return the components of the adapter's production packages, checked both ways.

    Args:
        lockfile: tools/mcp/pnpm-lock.yaml.
        node_modules: The packaged adapter's node_modules.
        problems: Where a locked package that is not installed, or an installed one that is
            not locked, is recorded.
    """
    locked = production_closure(parse_lockfile(lockfile.read_text(encoding="utf-8")), problems)
    installed = installed_packages(node_modules)
    found = []
    for item in locked:
        folder = installed.pop((item.name, item.version), None)
        if folder is not None:
            found.append(npm_component(item, folder))
        elif not item.optional:
            problems.add(f"{item.name}@{item.version}: locked for production, not installed")
    for name, version in sorted(installed):
        problems.add(f"{name}@{version}: installed in the archive, not in the production lockfile")
    return found


# --- the application ------------------------------------------------------------------------


def mcp_folder(application: Path, platform: str) -> Path:
    """Return the folder that holds the adapter inside the application folder."""
    if platform == "macos":
        return application / "Contents" / "Resources" / "mcp"
    return application / "mcp"


def node_component(node: NodeRelease, files: list[str], mcp: Path, problems: Problems) -> Component:
    """Make the component of the bundled Node.js.

    Args:
        node: The pinned release.
        files: The archive files of the Node.js program.
        mcp: The adapter folder; node/LICENSE in it is the licence text.
        problems: Where a missing LICENSE is recorded.
    """
    licence = mcp / "node" / "LICENSE"
    if not licence.is_file():
        problems.add(f"Node.js {node.version}: {licence} is missing from the application")
    return Component(
        name="Node.js",
        version=node.version,
        license="MIT",
        source=f"https://nodejs.org/dist/v{node.version}/{node.archive}",
        files=tuple(sorted(files)),
        texts=load_texts([licence]) if licence.is_file() else (),
        hashes=(("SHA-256", node.sha256),),
    )


def generate(
    application: Path,
    platform: str,
    *,
    version: str,
    node: NodeRelease,
    build_tree: Path | None = None,
    library_roots: Iterable[Path] = (),
    lockfile: Path = LOCKFILE,
    timestamp: str | None = None,
    uuid_of: Callable[[Path], frozenset[str]] = mach_o_uuids,
    ffmpeg: FfmpegRelease | None = None,
) -> Documents:
    """Make NOTICES and sbom.json for a packaged application folder.

    Args:
        application: GroundZero.app (macOS) or GroundZero (Windows), complete but for the two
            documents.
        platform: "macos" or "windows".
        version: The version the packaged application reports.
        node: The pinned Node.js release.
        build_tree: The CMake build tree; the licences CMake fetched (Partio) are read from it.
        library_roots: macOS: the folders the build copied libraries from.
        lockfile: The adapter's pnpm-lock.yaml.
        timestamp: ISO 8601 time for the document; now when omitted.
        uuid_of: macOS: reads a Mach-O file's UUIDs; replaceable for a test.
        ffmpeg: Windows: the pinned FFmpeg build whose programs the application holds in its
            ffmpeg folder; None for an application that holds none.

    Raises:
        SbomError: Listing every problem found, when there is any.
    """
    problems = Problems()
    if platform == "macos":
        scan = macos_scan(application, library_roots, build_tree, problems, uuid_of)
    else:
        scan = windows_scan(application, build_tree, problems, ffmpeg)
    mcp = mcp_folder(application, platform)
    components = _all_components(scan, node, mcp, lockfile, problems)
    root = application_component(version, scan.own, problems)
    for component in (root, *components):
        check_component(component, problems)
    statement = package_statement(platform, version, components, problems)
    problems.raise_any()
    stamp = timestamp or datetime.now(UTC).strftime("%Y-%m-%dT%H:%M:%SZ")
    return Documents(notices_text(root, components, statement), cyclonedx(root, components, stamp))


def _all_components(
    scan: Scan, node: NodeRelease, mcp: Path, lockfile: Path, problems: Problems
) -> list[Component]:
    """Return every third-party component, sorted by name, with no name repeated."""
    found = [node_component(node, scan.node, mcp, problems)]
    found += npm_components(lockfile, mcp / "node_modules", problems)
    found += scan.components
    found.sort(key=lambda item: (item.name.lower(), item.version, item.linkage))
    for label in repeated(found):
        problems.add(f"{label}: listed twice")
    return found


def repeated(found: Iterable[Component]) -> list[str]:
    """Return the label of every component that is listed more than once.

    One release of a library can be in the archive in two ways, compiled into the application
    and as a library file beside it (libdeflate: OpenEXR builds it in, and a Homebrew library
    links its own). Those are two components. The same name, version and linkage twice is a
    mistake in the listing.
    """
    seen: set[tuple[str, str, str]] = set()
    labels = []
    for item in found:
        key = (item.name, item.version, item.linkage)
        if key in seen:
            labels.append(item.label)
        seen.add(key)
    return labels


# --- the documents --------------------------------------------------------------------------


def _licenses(expression: str) -> list[dict[str, Any]]:
    """Return a CycloneDX licence choice for an SPDX expression."""
    if expression in LICENSES:
        return [{"license": {"id": expression}}]
    return [{"expression": expression}]


def _reference(url: str) -> dict[str, str]:
    """Return a CycloneDX external reference for a component's source URL."""
    kind = "distribution" if url.endswith(ARCHIVE_SUFFIXES) else "website"
    return {"type": kind, "url": url}


def bom_component(component: Component, *, shared: bool = False) -> dict[str, Any]:
    """Return one component as CycloneDX 1.5 JSON.

    Args:
        component: A checked component.
        shared: Whether another component has the same name and version (the other linkage of
            the same release); the reference then names the linkage, so it stays unique.
    """
    reference = f"{component.name}@{component.version}"
    entry: dict[str, Any] = {
        "type": component.kind,
        "bom-ref": f"{reference}#{component.linkage}" if shared else reference,
        "name": component.name,
        "version": component.version,
        "licenses": _licenses(component.license),
        "externalReferences": [_reference(component.source)],
    }
    if component.linkage:
        entry["properties"] = [{"name": "groundzero:linkage", "value": component.linkage}]
    if component.purl:
        entry["purl"] = component.purl
    if component.hashes:
        entry["hashes"] = [{"alg": a, "content": h} for a, h in component.hashes]
    if component.files:
        entry["evidence"] = {"occurrences": [{"location": f} for f in component.files]}
    return entry


def cyclonedx(root: Component, components: list[Component], timestamp: str) -> dict[str, Any]:
    """Return the bill of materials as a CycloneDX 1.5 document.

    Args:
        root: The application.
        components: Everything else the archive ships.
        timestamp: ISO 8601 time of the document.
    """
    releases = Counter((c.name, c.version) for c in components)
    body = {
        "component": bom_component(root),
        "components": [
            bom_component(c, shared=releases[(c.name, c.version)] > 1) for c in components
        ],
    }
    identity = hashlib.sha256(json.dumps(body, sort_keys=True).encode("utf-8")).hexdigest()
    return {
        "bomFormat": "CycloneDX",
        "specVersion": SPEC_VERSION,
        "serialNumber": f"urn:uuid:{uuid.uuid5(uuid.NAMESPACE_URL, identity)}",
        "version": 1,
        "metadata": {
            "timestamp": timestamp,
            "tools": {"components": [{"type": "application", "name": "mcp_release_sbom.py"}]},
            "component": body["component"],
        },
        "components": body["components"],
    }


def _wrapped(note: str) -> str:
    """Return a note as a paragraph that fits NOTICES, keeping every link on one line."""
    return textwrap.fill(note, NOTICE_WIDTH, break_long_words=False, break_on_hyphens=False)


def notices_text(
    root: Component, components: list[Component], statement: tuple[str, ...] = ()
) -> str:
    """Return NOTICES: the application's licence and every component's, with their texts.

    Args:
        root: The application.
        components: Everything else the archive ships.
        statement: Paragraphs about the licence of the package as a whole, which come first.
    """
    rule = "=" * 78
    parts = [
        f"{root.name} {root.version} bundles the third-party components listed below. Each "
        "entry names the component, its version, its licence and where its source is, and "
        "then reproduces the licence text it ships with.\n",
        "The same list, as a CycloneDX 1.5 bill of materials, is sbom.json.\n",
    ]
    parts += [f"{_wrapped(paragraph)}\n" for paragraph in statement]
    for component in (root, *components):
        parts.append(f"{rule}\n{component.label}\nLicense: {component.license}")
        parts.append(f"Source: {component.source}")
        parts += [f"\n{_wrapped(note)}" for note in component.notes]
        parts.append(f"{rule}\n")
        for label, text in component.texts:
            parts.append(f"--- {label} ---\n{text.strip()}\n")
    return "\n".join(parts) + "\n"


def unaccounted_files(sbom: dict[str, Any], application: Path) -> list[str]:
    """Return the Mach-O images and DLLs of an application folder no component accounts for.

    Args:
        sbom: A document made by cyclonedx.
        application: The application folder the document describes.
    """
    listed = set()
    everything = [sbom["metadata"]["component"], *sbom["components"]]
    for component in everything:
        for place in component.get("evidence", {}).get("occurrences", []):
            listed.add(place["location"])
    return [name for name in application_binaries(application) if name not in listed]


# --- command line ---------------------------------------------------------------------------


def parse_arguments(argv: list[str] | None) -> argparse.Namespace:
    """Parse the command line.

    Args:
        argv: The arguments after the program name, or None for sys.argv.
    """
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--application", type=Path, required=True)
    parser.add_argument("--build-tree", type=Path, required=True, help="the CMake build tree")
    parser.add_argument("--output", type=Path, required=True, help="a new folder")
    parser.add_argument("--platform", choices=("macos", "windows"))
    parser.add_argument("--lockfile", type=Path, default=LOCKFILE)
    parser.add_argument("--library-root", type=Path, action="append", dest="library_roots")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    """Write sbom.json and NOTICES for an already packaged application."""
    from mcp_release_package import FFMPEG_WINDOWS, NODE_ARCHIVES, NODE_VERSION, host_platform

    arguments = parse_arguments(argv)
    platform = arguments.platform or host_platform()
    application = arguments.application.resolve(strict=True)
    release = json.loads(
        (mcp_folder(application, platform) / "release.json").read_text(encoding="utf-8")
    )
    archive, sha256 = NODE_ARCHIVES[platform]
    try:
        documents = generate(
            application,
            platform,
            version=release["version"],
            node=NodeRelease(NODE_VERSION, archive, sha256),
            build_tree=arguments.build_tree.resolve(strict=True),
            library_roots=arguments.library_roots or [],
            lockfile=arguments.lockfile,
            ffmpeg=FFMPEG_WINDOWS if platform == "windows" else None,
        )
    except SbomError as error:
        print(f"::error title=Release bill of materials::{error}", file=sys.stderr)
        return 1
    arguments.output.mkdir(parents=True, exist_ok=False)
    (arguments.output / "NOTICES").write_text(documents.notices, encoding="utf-8")
    sbom = json.dumps(documents.sbom, indent=2) + "\n"
    (arguments.output / "sbom.json").write_text(sbom, encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
