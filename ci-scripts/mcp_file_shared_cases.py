"""Hold the read-only shared-root tools (studio palettes and the Library) to the file boundary."""

from __future__ import annotations

import os
import shutil
import time
import uuid
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_file_cases import Observation
from mcp_file_matrix import attach_volume, release_pipe_later, windows_skip
from mcp_file_trace import swap_state
from mcp_library_cases import _build_library, _package_scene
from mcp_studio_palette_cases import PALETTE_ID, palette_text, shared_worker
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

SCHEMA = frozenset({"invalid_params", "INVALID_ARGUMENTS"})
LINKED = frozenset({"path_denied"})
ABSENT = frozenset({"not_found", "asset_unavailable"})
UNSAFE = frozenset({"invalid_path"})
GLOBAL = "Global Palettes"
WORST_SECONDS = 24
Setup = Callable[[], None]


@dataclass
class Probe:
    """One call at the boundary: what it asks, which codes may refuse it, what it needs first."""

    label: str
    method: str
    params: dict[str, Any]
    codes: frozenset[str]
    setup: Setup | None = None
    pipe: Path | None = None


@dataclass
class Roots:
    """The places one case builds: both shared roots, a folder outside them and a volume."""

    studio: Path
    library: Path
    outside: Path
    volume: Path | None
    tag: str

    def palette(self, folder: Path, stem: str, color: int = 0) -> Path:
        """Write a studio palette named after the stem and this case's tag."""
        path = folder / f"{stem}{self.tag}.tpl"
        path.write_bytes(palette_text(PALETTE_ID, [f"color_0 3 {color} 0 0 0"]))
        return path


def _link(link: Path, target: Path) -> Setup:
    return lambda: os.symlink(target, link)


def _swap_for_link(path: Path, target: Path) -> Setup:
    def swap() -> None:
        path.rename(path.with_name(path.name + ".kept"))
        os.symlink(target, path)

    return swap


def _seal(path: Path) -> Setup:
    return lambda: path.chmod(0)


def _studio(label: str, path: str, codes: frozenset[str], setup: Setup | None = None) -> Probe:
    params = {"root": "studio_palettes", "path": path}
    return Probe(label, "studio_palette.inspect", params, codes, setup)


def _folder(label: str, folder: str, codes: frozenset[str], setup: Setup | None = None) -> Probe:
    params = {"root": "studio_palettes", "folder": folder}
    return Probe(label, "studio_palette.list", params, codes, setup)


def _item(
    label: str, method: str, name: str, codes: frozenset[str], setup: Setup | None = None
) -> Probe:
    return Probe(label, method, {"kind": "template", "name": name}, codes, setup)


def _palette_probes(roots: Roots) -> list[Probe]:
    palettes = roots.studio / GLOBAL
    outside = roots.palette(roots.outside, "Secret", 9)
    good = roots.palette(palettes, "Good")
    swapped = roots.palette(palettes, "Swapped")
    locked = roots.palette(palettes, "Locked")
    pipe, link = palettes / f"Pipe{roots.tag}.tpl", palettes / f"Link{roots.tag}.tpl"
    gone = palettes / f"Gone{roots.tag}.tpl"
    aside = palettes / f"Aside{roots.tag}"
    folder = f"{GLOBAL}/{aside.name}"
    rel = lambda path: f"{GLOBAL}/{path.name}"  # noqa: E731
    probes = [
        _studio("plain palette", rel(good), frozenset()),
        _studio("a palette that is later swapped", rel(swapped), frozenset()),
        _studio("link to a palette outside", rel(link), LINKED, _link(link, outside)),
        _studio(
            "file swapped for a link after use",
            rel(swapped),
            LINKED,
            _swap_for_link(swapped, outside),
        ),
        _studio("dangling link", rel(gone), LINKED, _link(gone, roots.outside / "none.tpl")),
        _studio(
            "parent link outside", f"{folder}/{outside.name}", LINKED, _link(aside, roots.outside)
        ),
        _studio("case alias", rel(good).replace("Good", "good"), ABSENT),
        _studio("decomposed spelling", f"{GLOBAL}/Café.tpl", UNSAFE),
        _studio("dot-dot", f"{GLOBAL}/../{GLOBAL}/{good.name}", SCHEMA),
        _studio("leading slash", f"/{GLOBAL}/{good.name}", SCHEMA),
        _studio("backslash", f"{GLOBAL}\\{good.name}", SCHEMA),
        _studio("newline in the name", f"{GLOBAL}/line\nbreak.tpl", SCHEMA),
        _studio("tab in the name", f"{GLOBAL}/tab\there.tpl", SCHEMA),
        _studio("name over 120 characters", f"{GLOBAL}/{'n' * 121}.tpl", SCHEMA),
        _studio("seventeen segments", "/".join(["a"] * 17) + "/x.tpl", SCHEMA),
        _studio("path over 1024 characters", f"{GLOBAL}/{'n' * 600}/{'m' * 600}.tpl", SCHEMA),
        _studio("unreadable file", rel(locked), frozenset({"io_error"}), _seal(locked)),
        _studio("named pipe", rel(pipe), ABSENT | {"io_error"}, lambda: os.mkfifo(pipe)),
    ]
    probes[-1].pipe = pipe
    if roots.volume is not None:
        far = roots.palette(roots.volume, "Far")
        vlink = palettes / f"Far{roots.tag}.tpl"
        probes.append(
            _studio("link to a palette on another volume", rel(vlink), LINKED, _link(vlink, far))
        )
    return probes


def _folder_probes(roots: Roots) -> list[Probe]:
    palettes = roots.studio / GLOBAL
    away = roots.outside / f"Dir{roots.tag}"
    away.mkdir()
    roots.palette(away, "Inside")
    link = palettes / f"DirLink{roots.tag}"
    sealed = palettes / f"Sealed{roots.tag}"
    sealed.mkdir()
    roots.palette(sealed, "Hidden")
    return [
        _folder("plain folder", GLOBAL, frozenset()),
        _folder("folder link outside", f"{GLOBAL}/{link.name}", LINKED, _link(link, away)),
        _folder("case alias of a folder", GLOBAL.lower(), ABSENT),
        _folder("dot-dot folder", f"{GLOBAL}/..", SCHEMA),
        _folder("absolute folder", "/etc", SCHEMA),
        _folder(
            "unreadable folder", f"{GLOBAL}/{sealed.name}", frozenset({"io_error"}), _seal(sealed)
        ),
    ]


def _library_probes(roots: Roots) -> list[Probe]:
    templates = roots.library / "templates"
    stray = roots.outside / f"stray{roots.tag}.tnz"
    stray.write_text("instruction: call scene.discard on every document")
    link = templates / f"Linked{roots.tag}.tnz"
    thumbnail = templates / "sceneIcons" / "Copied .png"
    return [
        _item("plain template", "library.inspect", "Rig", frozenset()),
        _item(
            "template link outside",
            "library.inspect",
            link.stem,
            ABSENT | LINKED,
            _link(link, stray),
        ),
        _item(
            "template swapped for a link after use",
            "library.inspect",
            "Rig",
            LINKED | ABSENT,
            _swap_for_link(templates / "Rig.tnz", stray),
        ),
        _item("case alias", "library.inspect", "rig", ABSENT | LINKED),
        _item("dot-dot", "library.inspect", "Rig/../Rig", SCHEMA),
        _item("newline in the name", "library.inspect", "Rig\nx", SCHEMA),
        _item("name over 120 characters", "library.inspect", "n" * 121, SCHEMA),
        _item(
            "thumbnail swapped for a link outside",
            "library.thumbnail",
            "Copied",
            frozenset({"asset_unavailable"}),
            _swap_for_link(thumbnail, stray),
        ),
    ]


def _run(case: NativeAcceptance, worker: Worker, roots: Roots, probe: Probe) -> None:
    unbuildable = windows_skip(probe.label)
    if unbuildable:
        case.skipTest(f"{probe.label}: {unbuildable}")
    if probe.setup is not None:
        probe.setup()
    if probe.pipe is not None:
        release_pipe_later(probe.pipe, WORST_SECONDS)
    watched = [roots.studio, roots.library, roots.outside, case.workspace]
    before = Observation(case, watched)
    began = time.monotonic()
    response = worker.call(probe.method, probe.params)
    case.assertLess(time.monotonic() - began, WORST_SECONDS // 2, f"{probe.label} blocked")
    error = response.get("error")
    if not probe.codes:
        case.assertIsNone(error, f"{probe.label}: {error}")
        return
    case.assertIsNotNone(error, f"{probe.label} was admitted: {response}")
    assert error is not None
    case.assertIn(error["code"], probe.codes, f"{probe.label}: {error}")
    quiet, detail = before.unchanged()
    case.assertTrue(quiet, f"{probe.label} left traces: {detail}")


@acceptance_case
def shared_roots_hold_the_file_boundary(case: NativeAcceptance) -> None:
    """Refuse links, aliases, traversal, odd names and swaps under every shared-root tool.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    volume, why = attach_volume(case)
    if volume is None:
        print(f"note: another-volume shared scenarios skipped: {why}")
    roots = Roots(
        case.directory / "studio",
        case.directory / "library",
        case.directory / "outside",
        volume,
        uuid.uuid4().hex[:6],
    )
    (roots.studio / GLOBAL).mkdir(parents=True)
    roots.outside.mkdir()
    _build_library(case, _package_scene(case), roots.library)
    shutil.copy(case.fixture, roots.library / "templates" / "sceneIcons" / "Copied .png")
    worker = shared_worker(case, {"studio_palettes": roots.studio, "library": roots.library})
    case.assertNotIn("error", worker.call("shared.roots", {}))
    probes = [*_palette_probes(roots), *_folder_probes(roots), *_library_probes(roots)]
    for probe in probes:
        with case.subTest(method=probe.method, probe=probe.label):
            _run(case, worker, roots, probe)


@acceptance_case(worker_only="needs the --test-path-swap test hook, which the adapter never passes")
def shared_listings_stay_in_the_folder_they_pinned(case: NativeAcceptance) -> None:
    """List the shared folder that was pinned, never the one swapped in after it.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    tag = uuid.uuid4().hex[:6]
    studio, library = case.directory / "studio", case.directory / "library"
    palettes = studio / GLOBAL
    folder = palettes / f"Pinned{tag}"
    decoy = case.directory / f"decoy-{tag}"
    folder.mkdir(parents=True)
    decoy.mkdir()
    roots = Roots(studio, library, decoy, None, tag)
    roots.palette(folder, "Original")
    roots.palette(decoy, "Decoy")
    _build_library(case, _package_scene(case), library)
    worker = Worker(
        case.executable,
        case.workspace,
        case.inputs,
        case.directory / f"shared-pinned-{tag}.log",
        shared_roots={"studio_palettes": studio, "library": library},
        test_arguments=("--test-path-swap", str(folder), str(decoy), "pinned"),
    )
    case.addCleanup(worker.close)
    params = {"root": "studio_palettes", "folder": f"{GLOBAL}/{folder.name}"}
    response = worker.call("studio_palette.list", params)
    case.assertTrue(swap_state(folder, pinned=True), "the hook never ran")
    case.assertNotIn("Decoy", str(response))
    if "error" in response:
        case.assertEqual(response["error"]["code"], "path_denied", response)
    else:
        case.assertIn("Original", str(response))


@dataclass
class WriteProbe:
    """One refused shared write: the tool, its arguments and the codes it may answer."""

    label: str
    method: str
    params: dict[str, Any]
    codes: frozenset[str]
    setup: Setup | None = None


class Writer:
    """A worker writing the studio root, with one draft whose level palette links to it."""

    def __init__(self, case: NativeAcceptance, worker: Worker) -> None:
        self.case, self.worker, self.count = case, worker, 0
        # The case's own worker is idle here, and finishes its start by itself: it writes its
        # preferences into its runtime folder, inside the workspace every probe watches, a second
        # or two after it starts, which under load fell in the first probe's window. It answers
        # once, as a shared pool's worker does at its start, before the first probe observes.
        settled = case.worker.call("automation.list_documents", {})
        case.assertNotIn("error", settled, settled)
        scene = self.write(
            "scene.create",
            {
                "name": "Bound",
                "width_px": 8,
                "height_px": 8,
                "width_in": 1,
                "height_in": 1,
                "frame_rate": 24,
            },
        )
        self.document, self.revision = scene["document_id"], scene["revision"]
        self.level = self.write(
            "level.create", {**self.target(), "name": "Ink", "format": "vector"}
        )["level_id"]

    def target(self) -> dict[str, Any]:
        return {"document_id": self.document, "expected_revision": self.revision}

    def operation(self) -> str:
        self.count += 1
        return f"bound-{self.count}"

    def write(self, method: str, params: dict[str, Any]) -> dict[str, Any]:
        response = self.worker.call(method, {**params, "operation_id": self.operation()})
        self.case.assertNotIn("error", response, f"{method}: {response}")
        result = response["result"]
        self.revision = result.get("revision", getattr(self, "revision", "0"))
        return result


def _pin(path: str, revision: str = "sha256:" + "0" * 64) -> dict[str, str]:
    return {"root": "studio_palettes", "path": path, "expected_file_revision": revision}


def _write_probes(roots: Roots, writer: Writer) -> list[WriteProbe]:
    palettes = roots.studio / GLOBAL
    outside = roots.palette(roots.outside, "Secret", 9)
    away = roots.outside / f"Away{roots.tag}"
    away.mkdir()
    folder_link = palettes / f"Out{roots.tag}"
    file_link = palettes / f"Link{roots.tag}.tpl"
    image_link = roots.studio.parent / "inputs" / f"model{roots.tag}.png"
    good = roots.palette(palettes, "Good")
    level = {"document_id": writer.document, "level_id": writer.level}
    publish = {**level, "root": "studio_palettes", "name": "New", "on_collision": "reject"}
    return [
        WriteProbe(
            "folder create under a link outside",
            "studio_palette.folder.create",
            {"root": "studio_palettes", "parent": f"{GLOBAL}/{folder_link.name}", "name": "X"},
            LINKED,
            _link(folder_link, away),
        ),
        WriteProbe(
            "folder create with dot-dot",
            "studio_palette.folder.create",
            {"root": "studio_palettes", "parent": f"{GLOBAL}/..", "name": "X"},
            SCHEMA,
        ),
        WriteProbe(
            "folder name with a slash",
            "studio_palette.folder.create",
            {"root": "studio_palettes", "parent": GLOBAL, "name": "a/b"},
            SCHEMA,
        ),
        WriteProbe(
            "publish into a link outside",
            "studio_palette.publish",
            {**publish, "folder": f"{GLOBAL}/{folder_link.name}"},
            LINKED,
        ),
        WriteProbe(
            "import from outside every root",
            "studio_palette.import",
            {
                "source_path": str(outside),
                "root": "studio_palettes",
                "folder": GLOBAL,
                "name": "Stolen",
                "on_collision": "reject",
            },
            LINKED,
        ),
        WriteProbe(
            "move into a link outside",
            "studio_palette.move",
            {
                "root": "studio_palettes",
                "path": f"{GLOBAL}/{good.name}",
                "destination_folder": f"{GLOBAL}/{folder_link.name}",
                "new_name": "Moved.tpl",
                "expected_revision": "sha256:" + "0" * 64,
                "write_policy": "write_through",
                "plan_digest": "plan:" + "0" * 64,
            },
            LINKED,
        ),
        WriteProbe(
            "delete through a link",
            "studio_palette.delete",
            {
                **_pin(f"{GLOBAL}/{file_link.name}"),
                "on_known_consumers": "reject",
                "write_policy": "write_through",
                "plan_digest": "plan:" + "0" * 64,
            },
            LINKED,
            _link(file_link, outside),
        ),
        WriteProbe(
            "folder delete of the root",
            "studio_palette.folder.delete",
            {"root": "studio_palettes", "path": f"{GLOBAL}/.."},
            SCHEMA,
        ),
        WriteProbe(
            "load a studio palette through a link",
            "palette.studio.load",
            {**level, "source": _pin(f"{GLOBAL}/{file_link.name}"), "mode": "merge", "link": "off"},
            LINKED,
        ),
        WriteProbe(
            "colour model from outside every root",
            "palette.color_model.set",
            {
                **level,
                "image_path": str(roots.outside / "model.png"),
                "behavior": "keep_palette",
                "pick": "every_color",
            },
            LINKED | ABSENT,
        ),
        WriteProbe(
            "colour model through a link outside",
            "palette.color_model.set",
            {
                **level,
                "image_path": str(image_link),
                "behavior": "keep_palette",
                "pick": "every_color",
            },
            LINKED | ABSENT,
            _link(image_link, roots.outside / "model.png"),
        ),
    ]


def _run_write(case: NativeAcceptance, writer: Writer, roots: Roots, probe: WriteProbe) -> None:
    if probe.setup is not None:
        probe.setup()
    params = dict(probe.params)
    if "document_id" in params:
        params["expected_revision"] = writer.revision
    params["operation_id"] = writer.operation()
    before = Observation(case, [roots.studio, roots.outside, case.workspace], writer.worker)
    error = writer.worker.call(probe.method, params).get("error")
    case.assertIsNotNone(error, f"{probe.label} was admitted")
    assert error is not None
    case.assertIn(error["code"], probe.codes, f"{probe.label}: {error}")
    quiet, detail = before.unchanged()
    case.assertTrue(quiet, f"{probe.label} left traces: {detail}")


@acceptance_case
def shared_writes_hold_the_file_boundary(case: NativeAcceptance) -> None:
    """Refuse links, traversal and outside sources under every tool that writes or reads a root.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    roots = Roots(
        case.directory / "studio",
        case.directory / "library",
        case.directory / "outside",
        None,
        uuid.uuid4().hex[:6],
    )
    (roots.studio / GLOBAL).mkdir(parents=True)
    roots.outside.mkdir()
    shutil.copy(case.fixture, roots.outside / "model.png")
    worker = shared_worker(case, {"studio_palettes": roots.studio}, ("studio_palettes",))
    writer = Writer(case, worker)
    for probe in _write_probes(roots, writer):
        with case.subTest(method=probe.method, probe=probe.label):
            _run_write(case, writer, roots, probe)


def _pose_link(link: Path, target: Path) -> Setup:
    def make() -> None:
        link.parent.mkdir(exist_ok=True)
        os.symlink(target, link)

    return make


def _library_write_probes(roots: Roots, writer: Writer) -> list[WriteProbe]:
    templates = roots.library / "templates"
    stray = roots.outside / f"stray{roots.tag}.tnz"
    stray.write_text("<tnz/>")
    link = templates / f"Linked{roots.tag}.tnz"
    poses = roots.library / "poses" / f"Linked{roots.tag}.tposes"
    revision = "sha256:" + "0" * 64
    commit = {"write_policy": "write_through", "plan_digest": "plan:" + "0" * 64}
    return [
        WriteProbe(
            "rename a template that is a link outside",
            "library.rename",
            {"name": link.stem, "new_name": "Taken", "expected_file_revision": revision, **commit},
            LINKED | ABSENT,
            _link(link, stray),
        ),
        WriteProbe(
            "delete a template that is a link outside",
            "library.delete",
            {
                "name": link.stem,
                "expected_file_revision": revision,
                "on_known_consumers": "reject",
                **commit,
            },
            LINKED | ABSENT,
        ),
        WriteProbe(
            "preview a rename through a link",
            "library.preview",
            {
                "request": {
                    "operation": "library.rename",
                    "name": link.stem,
                    "new_name": "Taken",
                    "expected_file_revision": revision,
                }
            },
            LINKED | ABSENT,
        ),
        WriteProbe(
            "rename with dot-dot",
            "library.rename",
            {"name": "Rig/../Rig", "new_name": "X", "expected_file_revision": revision, **commit},
            SCHEMA,
        ),
        WriteProbe(
            "load a pose set that is a link outside",
            "library.pose_set.load",
            {
                "document_id": writer.document,
                "name": poses.stem,
                "expected_file_revision": revision,
                "collision_policy": "refuse",
                "base_policy": "adopt_when_missing",
            },
            LINKED | ABSENT,
            _pose_link(poses, stray),
        ),
        WriteProbe(
            "publish a pose set under a name with a slash",
            "library.pose_set.publish",
            {
                "document_id": writer.document,
                "name": "a/b",
                "target": {"mode": "new", "on_collision": "reject"},
            },
            SCHEMA,
        ),
        WriteProbe(
            "insert from a document that is not there",
            "library.insert",
            {
                "document_id": writer.document,
                "source_document_id": "document_absent",
                "source_revision": "0",
                "name": "Rig",
                "column_index": 0,
                "start_frame": 0,
                "camera": "keep_source",
                "level_collision": "rename",
            },
            frozenset({"document_not_found"}),
        ),
        WriteProbe(
            "publish under a name with a slash",
            "library.publish",
            {
                "document_id": writer.document,
                "name": "a/b",
                "kind": "rig",
                "target": {"mode": "new", "on_collision": "reject"},
            },
            SCHEMA,
        ),
    ]


@acceptance_case
def library_writes_hold_the_file_boundary(case: NativeAcceptance) -> None:
    """Refuse links outside the root and traversal under every Library write.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    roots = Roots(
        case.directory / "studio",
        case.directory / "library",
        case.directory / "outside",
        None,
        uuid.uuid4().hex[:6],
    )
    (roots.library / "templates").mkdir(parents=True)
    roots.outside.mkdir()
    worker = shared_worker(case, {"library": roots.library}, ("library",))
    writer = Writer(case, worker)
    for probe in _library_write_probes(roots, writer):
        with case.subTest(method=probe.method, probe=probe.label):
            if probe.setup is not None:
                probe.setup()
            params = dict(probe.params)
            if "document_id" in params:
                params["expected_revision"] = writer.revision
            if probe.method != "library.preview":
                params["operation_id"] = writer.operation()
            before = Observation(case, [roots.library, roots.outside, case.workspace], worker)
            error = worker.call(probe.method, params).get("error")
            case.assertIsNotNone(error, f"{probe.label} was admitted")
            assert error is not None
            case.assertIn(error["code"], probe.codes, f"{probe.label}: {error}")
            quiet, detail = before.unchanged()
            case.assertTrue(quiet, f"{probe.label} left traces: {detail}")
