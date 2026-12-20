"""Collection preflight: what a package save would check, place and weigh, writing nothing."""

from __future__ import annotations

import json
import os
import platform
import random
import struct
import subprocess
import time
import zlib
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_audio_model import tone, wav_file
from mcp_case import acceptance_case
from mcp_file_publish_cases import exclusive_rename_supported
from mcp_output_root_cases import _flags, _granted, _roots
from mcp_platform_areas import skip_preflight_of_declared_area
from mcp_readonly_tree import UNREADABLE, file_digest
from mcp_resource_cases import _all_kinds
from mcp_rig_cases import _drawing, _hook, _level
from mcp_scene_access_cases import open_scene

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

CHECKS = [
    "document",
    "root",
    "path",
    "parent",
    "collision",
    "filesystem",
    "space",
    "size",
    "journal",
    "external_paths",
]
NOT_CONTAINED = [
    {"class": "models", "reason": "never_packaged"},
    {"class": "fonts", "reason": "not_used_by_worker_scenes"},
    {"class": "plugins", "reason": "builtin_only"},
    {"class": "project_settings", "reason": "private_worker_project"},
    {"class": "editor_view_state", "reason": "user_state"},
]


def _noise_png(path: Path, size: int, seed: int) -> None:
    """An opaque PNG of random colors, which no encoder can compress."""

    def chunk(kind: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(kind + data)
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", crc)

    noise = random.Random(seed)
    rows = bytearray()
    for _ in range(size):
        rows.append(0)
        for _ in range(size):
            rows.extend(noise.randbytes(3) + b"\xff")
    header = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    path.write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", header)
        + chunk(b"IDAT", zlib.compress(bytes(rows)))
        + chunk(b"IEND", b"")
    )


def _raster(case: NativeAcceptance, document: str) -> None:
    first, second = case.inputs / "noise-1.png", case.inputs / "noise-2.png"
    _noise_png(first, 512, 1)
    _noise_png(second, 512, 2)
    level = case.mutate("level.import", document, path=str(first), name="Noise", dpi=120)
    case.mutate(
        "raster.import_png",
        document,
        level_id=level["level_id"],
        drawing_id=_drawing(2),
        path=str(second),
        dpi=120,
    )
    column = case.mutate("column.create", document, name="Noise")
    case.mutate(
        "column.expose",
        document,
        column_id=column["column_id"],
        level_id=level["level_id"],
        drawing_id=_drawing(1),
        start_frame=0,
        length=25,
    )


def _toonz_raster(case: NativeAcceptance, document: str) -> None:
    level = case.mutate("level.create", document, name="Cel", format="toonzRaster")
    target = {"level_id": level["level_id"], "drawing_id": _drawing(1)}
    case.mutate(
        "drawing.create", document, **target, format="toonzRaster", width=64, height=64, dpi=120
    )
    noise = random.Random(3)
    pixels = [
        {"ink": noise.randrange(2), "paint": noise.randrange(2), "tone": noise.randrange(256)}
        for _ in range(64 * 16)
    ]
    case.mutate(
        "raster.patch",
        document,
        **target,
        coordinate_space="raster_pixels_lower_left",
        x=0,
        y=0,
        width=64,
        height=16,
        sharing="all_exposures",
        pixels=pixels,
    )


def _vector(case: NativeAcceptance, document: str) -> None:
    level = _level(case, document, "Ink", 2)
    points = [{"x": x, "y": x / 2, "thickness": 1} for x in range(-40, 41, 4)]
    edit = {"action": "add", "style_id": 1, "closed": False, "points": points}
    for number in (1, 2):
        case.mutate(
            "vector.edit",
            document,
            level_id=level,
            drawing_id=_drawing(number),
            coordinate_space="drawing_native",
            sharing="all_exposures",
            edits=[edit],
        )
    _hook(case, document, level, 1, {1: (0.1, 0.2), 2: (0.2, 0.3)})


def _sound(case: NativeAcceptance, document: str) -> None:
    path = case.inputs / "tone.wav"
    path.write_bytes(wav_file(tone(48000, "pcm_s16", 9600)))
    level = case.mutate("audio.import", document, path=str(path), name="Tone")["source"]
    column = case.mutate("audio.column.create", document, name="Sound", volume_permille=1000)
    case.mutate(
        "audio.clip.place",
        document,
        column_id=column["column"]["column_id"],
        level_id=level["level_id"],
        placement={"timeline_start_frame": 0, "source_start_frame": 0, "frame_count": 4},
        overlap_policy="reject",
    )


def _every_kind(case: NativeAcceptance) -> str:
    """A worker scene with raster, Toonz raster and vector levels, hooks and a sound."""
    document = case.create("Collected")
    _raster(case, document)
    _toonz_raster(case, document)
    _vector(case, document)
    _sound(case, document)
    return document


def _preflight(case: NativeAcceptance, document: str, directory: str, **extra: Any) -> Any:
    params = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        "directory": directory,
        **extra,
    }
    return case.success("scene.save_preflight", params)


def _refused(case: NativeAcceptance, document: str, **params: Any) -> dict[str, Any]:
    full = {"document_id": document, "expected_revision": case.revisions[document], **params}
    return case.failure("scene.save_preflight", full)


def _states(result: dict[str, Any]) -> dict[str, str]:
    return {check["name"]: check["state"] for check in result["checks"]}


def _failed(result: dict[str, Any], name: str) -> dict[str, Any]:
    check = next(check for check in result["checks"] if check["name"] == name)
    return {"state": check["state"], "code": check["code"]}


def _file_state(path: Path) -> str:
    """A file's content digest; for one the worker holds locked on Windows (the owner lock of
    its runtime folder), which no other process may read, its size stands in for the bytes."""
    digest = file_digest(path)
    return digest if digest != UNREADABLE else f"{UNREADABLE}, {path.stat().st_size} bytes"


def _tree(root: Path) -> dict[str, str]:
    return {
        str(path.relative_to(root)): _file_state(path) if path.is_file() else "dir"
        for path in sorted(root.rglob("*"))
        # .groundzero is the worker's state, .groundzero-logs the adapter's bounded logs.
        if not {".groundzero", ".groundzero-logs", "full"} & set(path.parts)
    }


def _all_items(case: NativeAcceptance, document: str, directory: str) -> list[dict[str, Any]]:
    items: list[dict[str, Any]] = []
    offset: int | None = 0
    while offset is not None:
        page = _preflight(case, document, directory, offset=offset, limit=2)
        items += page["items"]
        offset = page["next_offset"]
    return items


@acceptance_case
def preflight_names_every_dependency_and_bounds_the_size(case: NativeAcceptance) -> None:
    """The preflight of a ready save passes every check, places each dependency in the
    package where the save then writes it, bounds the package's size and files from above
    and states what the package does not contain; it writes nothing, and once the package
    exists the same preflight names the collision."""
    document = _every_kind(case)
    before = _tree(case.workspace)
    result = _preflight(case, document, str(case.workspace / "collected"))
    case.assertEqual(_tree(case.workspace), before)
    states = _states(result)
    case.assertEqual(list(states), CHECKS)
    case.assertIn(states.pop("filesystem"), {"pass", "unknown"})
    case.assertEqual(set(states.values()), {"pass"}, result["checks"])
    case.assertEqual((result["ready"], result["first_failure"]), (True, None))
    case.assertEqual(result["not_contained"], NOT_CONTAINED)
    plan = result["plan"]
    case.assertEqual(
        (plan["location"]["root"], plan["location"]["path"], plan["staging"], plan["save_mode"]),
        ("workspace", "collected", "private_rename", "self_contained"),
    )
    case.assertIs(plan["same_volume_as_workspace"], True)
    items = _all_items(case, document, str(case.workspace / "collected"))
    case.assertEqual(len(items), result["items_total"])
    case.assertEqual(items[: len(result["items"])], result["items"])
    roles = {(item["role"], item["source"]) for item in items}
    case.assertEqual(
        roles,
        {
            ("primary", "memory"),
            ("palette", "memory"),
            ("hook_sidecar", "memory"),
            ("sound", "private_copy"),
        },
    )
    hook = next(item for item in items if item["role"] == "hook_sidecar")
    case.assertEqual((hook["name"], hook["availability"]), ("Ink", "unsaved"))
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "collected"))
    package = Path(saved["package_directory"])
    _matches_package(case, items, package)
    files = [path for path in package.rglob("*") if path.is_file()]
    written = sum(path.stat().st_size for path in files)
    bound = plan["bytes_estimate"]
    case.assertLessEqual(written, bound["upper_bound"])
    case.assertLessEqual(len(files), plan["files_estimate"])
    sound = next(item for item in items if item["role"] == "sound")
    case.assertEqual(bound["known_bytes"], sound["size_bytes"])
    scene = (package / "scene.tnz").read_text(errors="replace")
    for root in (case.workspace, case.inputs, case.directory):
        case.assertNotIn(str(root), scene)
    again = _preflight(case, document, str(case.workspace / "collected"))
    case.assertEqual(
        (again["ready"], again["first_failure"], _failed(again, "collision")),
        (False, "collision", {"state": "fail", "code": "already_exists"}),
    )


@acceptance_case
def preflight_counts_the_fx_resource_files(case: NativeAcceptance) -> None:
    """The size and file bounds include the resource files the save copies into the package.

    A LUT, an EXR sequence, a reference image and a particle cache come into an empty scene:
    the preflight's known bytes and files estimate grow by the files the save then writes under
    resources/, and the package stays inside both bounds (PRD-10 #1).
    """
    document = case.create("Resources")
    target = str(case.workspace / "resource-package")
    bare = _preflight(case, document, target)["plan"]
    _all_kinds(case, document)
    plan = _preflight(case, document, target)["plan"]
    saved = case.mutate("scene.save_copy", document, directory=target)
    package = Path(saved["package_directory"])
    copied = [path for path in (package / "resources").rglob("*") if path.is_file()]
    case.assertTrue(copied, "The saved package carries no resource file")
    grown = plan["bytes_estimate"]["known_bytes"] - bare["bytes_estimate"]["known_bytes"]
    case.assertEqual(grown, sum(path.stat().st_size for path in copied))
    case.assertEqual(plan["files_estimate"] - bare["files_estimate"], len(copied))
    written = [path for path in package.rglob("*") if path.is_file()]
    case.assertLessEqual(
        sum(path.stat().st_size for path in written), plan["bytes_estimate"]["upper_bound"]
    )
    case.assertLessEqual(len(written), plan["files_estimate"])


def _matches_package(case: NativeAcceptance, items: list[dict[str, Any]], package: Path) -> None:
    """Every packaged item is where the save wrote it."""
    manifest = json.loads((package / "manifest.json").read_text())
    written = {entry["path"] for entry in manifest["files"]}
    written |= {level["path"] for level in manifest["levels"]}
    for item in items:
        with case.subTest(item=item):
            case.assertIn(item["package_path"], written)


def _full_volume(case: NativeAcceptance) -> Path | None:
    """A small disk image mounted inside the workspace."""
    if platform.system() != "Darwin":
        return None
    image = case.directory / "full.dmg"
    mount = case.workspace / "full"
    mount.mkdir()
    subprocess.run(
        ["hdiutil", "create", "-size", "8m", "-fs", "APFS", "-volname", "gzqfull", str(image)],
        check=True,
        capture_output=True,
    )
    subprocess.run(
        ["hdiutil", "attach", str(image), "-mountpoint", str(mount), "-nobrowse"],
        check=True,
        capture_output=True,
    )
    case.addCleanup(
        subprocess.run, ["hdiutil", "detach", "-force", str(mount)], capture_output=True
    )
    return mount


def _place_failures(case: NativeAcceptance, document: str) -> None:
    taken = case.workspace / "taken"
    taken.mkdir()
    locked = case.workspace / "locked"
    locked.mkdir()
    locked.chmod(0o555)
    case.addCleanup(locked.chmod, 0o755)
    volume = _full_volume(case)
    before = _tree(case.workspace)
    expected = {
        "taken": ("collision", "already_exists"),
        "absent/package": ("parent", "missing_parent"),
        "locked/package": ("parent", "package_write_failed"),
    }
    for directory, (name, code) in expected.items():
        with case.subTest(directory=directory):
            result = _preflight(case, document, str(case.workspace / directory))
            case.assertEqual(result["first_failure"], name)
            case.assertEqual(_failed(result, name), {"state": "fail", "code": code})
    if volume is not None:
        result = _preflight(case, document, str(volume / "package"))
        case.assertEqual(_failed(result, "space"), {"state": "fail", "code": "insufficient_space"})
        case.assertIs(result["plan"]["same_volume_as_workspace"], False)
        case.assertEqual(sorted(path.name for path in volume.iterdir() if path.name[0] != "."), [])
    case.assertEqual(_tree(case.workspace), before)


@acceptance_case
def preflight_reports_every_failing_check(case: NativeAcceptance) -> None:
    """Each failing check is a result naming its code, the first failure first; a read-only
    document, a stale revision, a root not granted, a path outside the grammar and an offset
    past the items are errors; nothing is written either way."""
    document = _every_kind(case)
    empty = case.create("Empty level")
    case.mutate("level.create", empty, name="Blank", format="vector")
    before = _tree(case.workspace)
    result = _preflight(case, empty, str(case.workspace / "blank"))
    case.assertEqual(
        (result["first_failure"], _failed(result, "document")),
        ("document", {"state": "fail", "code": "empty_level"}),
    )
    case.assertEqual(_tree(case.workspace), before)
    if platform.system() != "Windows":
        _place_failures(case, document)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "source"))
    opened = open_scene(case, case.worker, Path(saved["scene_path"]), "standalone")
    case.revisions[opened["document_id"]] = opened["revision"]
    error = _refused(case, opened["document_id"], directory=str(case.workspace / "copy"))
    case.assertEqual(
        (error["code"], error["details"]["reason"], error["details"]["next"]),
        ("unsupported_target", "read_only_document", "scene.import_plan"),
    )
    stale = case.failure(
        "scene.save_preflight",
        {"document_id": document, "expected_revision": "0", "directory": "x"},
    )
    case.assertEqual(stale["code"], "stale_revision")
    case.assertEqual(
        _refused(case, document, directory="x", root="renders")["code"], "root_unavailable"
    )
    case.assertEqual(_refused(case, document, directory="x", offset=4096)["code"], "invalid_params")
    _root_refusals(case)


def _root_refusals(case: NativeAcceptance) -> None:
    roots = _roots(case, "renders")
    (roots["renders"] / "real").mkdir()
    os.symlink(roots["renders"] / "real", roots["renders"] / "alias")
    _granted(case, _flags(roots))
    document = case.create("Rooted")
    case.mutate("level.create", document, name="Ink", format="vector")
    result = _preflight(case, document, "real/package", root="renders")
    plan = result["plan"]
    case.assertEqual(
        (plan["location"]["root"], plan["location"]["path"], plan["staging"]),
        ("renders", "real/package", "private_then_copy"),
    )
    case.assertRegex(plan["location"]["root_sha256"], "^[0-9a-f]{64}$")
    linked = _preflight(case, document, "alias/package", root="renders")
    # Where a build lacks output roots, the root check fails first and the path check is
    # never reached.
    skip_preflight_of_declared_area(case, linked)
    case.assertEqual(_failed(linked, "path"), {"state": "fail", "code": "path_denied"})
    for directory, reason in (
        ("../escape", "grammar"),
        ("real/.groundzero-x", "reserved"),
        ("/absolute", "grammar"),
        ("real/new name", "grammar"),
    ):
        with case.subTest(directory=directory):
            error = _refused(case, document, directory=directory, root="renders")
            case.assertEqual((error["code"], error["details"]["reason"]), ("invalid_path", reason))
    case.assertEqual(sorted(os.listdir(roots["renders"])), ["alias", "real"])
    case.assertEqual(os.listdir(roots["renders"] / "real"), [])


def _image_root(case: NativeAcceptance, name: str, size: str, fs: str = "APFS") -> Path | None:
    """A disk image of its own volume, mounted as a canonical directory for an output root."""
    if platform.system() != "Darwin":
        return None
    mount = case.directory / name
    mount.mkdir()
    # FAT names are at most 11 upper-case characters.
    volume = name.replace("-", "").upper()[:11]
    # A busy image service may reject creation while other shards mount
    # volumes. Retry only creation and preserve hdiutil diagnostics.
    for attempt in range(3):
        image = case.directory / f"{name}-{attempt}.dmg"
        result = subprocess.run(
            ["hdiutil", "create", "-size", size, "-fs", fs, "-volname", volume, str(image)],
            capture_output=True,
            text=True,
        )
        if result.returncode == 0:
            break
        if attempt == 2:
            case.fail(f"hdiutil create failed ({result.returncode}): {result.stderr}")
        time.sleep(attempt + 1)
    subprocess.run(
        ["hdiutil", "attach", str(image), "-mountpoint", str(mount), "-nobrowse"],
        check=True,
        capture_output=True,
    )
    case.addCleanup(
        subprocess.run, ["hdiutil", "detach", "-force", str(mount)], capture_output=True
    )
    return mount.resolve()


def _visible(directory: Path) -> list[str]:
    """Entries a test cares about: the volume's own hidden files are left out."""
    return sorted(
        name for name in os.listdir(directory) if not name.startswith(".") or "groundzero" in name
    )


def _cause(error: dict[str, Any]) -> str:
    """The code a failure after the save began reports under partially_applied."""
    return error["details"].get("cause_code", error["code"])


def _strings(value: Any) -> list[str]:
    if isinstance(value, dict):
        return [text for item in value.values() for text in _strings(item)]
    if isinstance(value, list):
        return [text for item in value for text in _strings(item)]
    return [value] if isinstance(value, str) else []


@acceptance_case
def package_published_to_an_output_root_on_another_volume(case: NativeAcceptance) -> None:
    """A package saved into an output root on another volume is copied in from private
    staging and published there under its location alone; it states its save mode and
    what it does not contain, and opens again from that root."""
    image = _image_root(case, "deliveries", "64m")
    root = image if image is not None else _roots(case, "deliveries")["deliveries"]
    (root / "shots").mkdir()
    _granted(case, ("--output-root", f"deliveries={root}"))
    document = _every_kind(case)
    planned = _preflight(case, document, "shots/pkg", root="deliveries")
    case.assertEqual(planned["plan"]["staging"], "private_then_copy")
    saved = case.mutate("scene.save_copy", document, directory="shots/pkg", root="deliveries")
    case.assertEqual(
        (saved["location"]["root"], saved["location"]["path"], saved["staging"]),
        ("deliveries", "shots/pkg", "private_then_copy"),
    )
    case.assertEqual(
        (saved["package_directory"], saved["scene_path"], saved["manifest_path"]),
        (None, None, None),
    )
    case.assertFalse([text for text in _strings(saved) if str(root) in text], saved)
    case.assertIs(saved["registered"], True)
    package = root / "shots" / "pkg"
    files = [path for path in package.rglob("*") if path.is_file()]
    case.assertEqual(
        (saved["files"], saved["bytes"]),
        (len(files), sum(path.stat().st_size for path in files)),
    )
    case.assertLessEqual(saved["bytes"], planned["plan"]["bytes_estimate"]["upper_bound"])
    case.assertEqual(_visible(root / "shots"), ["pkg"])
    manifest = json.loads((package / "manifest.json").read_text())
    case.assertEqual(
        (manifest["save_mode"], manifest["not_contained"]), ("self_contained", NOT_CONTAINED)
    )
    shape = case.success("scene.summary", {"document_id": document})
    opened = case.mutate("scene.open", None, path="shots/pkg", root="deliveries")
    case.assertEqual(
        (opened["package_id"], opened["location"], opened["package_directory"]),
        (saved["package_id"], saved["location"], None),
    )
    reopened = case.success("scene.summary", {"document_id": opened["document_id"]})
    case.assertEqual(len(reopened["levels"]), len(shape["levels"]))
    info = case.success("scene.package_info", {"path": "shots/pkg", "root": "deliveries"})
    case.assertEqual((info["save_mode"], info["not_contained"]), ("self_contained", NOT_CONTAINED))
    refused = case.failure("scene.package_info", {"path": "shots/absent", "root": "deliveries"})
    case.assertEqual(refused["code"], "unregistered_package")


@acceptance_case(worker_only="needs --test-publish-fault, which the adapter never passes")
def package_publication_never_replaces(case: NativeAcceptance) -> None:
    """An existing name is refused before any work, a name that appears just before the
    rename is kept and the save refused, and a volume without a no-replace rename refuses
    the save as publication_unsupported; none leaves a staging container.

    Whether the FAT32 volume has the rename is asked of its kernel: macOS's msdos takes
    RENAME_EXCL, so there the package is published like on any other volume."""
    root = _roots(case, "deliveries")["deliveries"]
    (root / "taken").mkdir()
    _granted(case, ("--output-root", f"deliveries={root}"))
    document = case.create("Never replaced")
    params = case.write_params(document, {"directory": "taken", "root": "deliveries"})
    case.assertEqual(case.failure("scene.save_copy", params)["code"], "already_exists")
    _granted(
        case,
        ("--output-root", f"deliveries={root}", "--test-publish-fault", "racing_destination"),
    )
    document = case.create("Raced")
    params = case.write_params(document, {"directory": "raced", "root": "deliveries"})
    error = case.failure("scene.save_copy", params)
    case.assertEqual(
        (_cause(error), error["details"]["stage"], error["details"]["published"]),
        ("package_write_failed", "publish", False),
    )
    case.assertEqual((root / "raced").read_text(), "other party\n")
    case.assertEqual(_visible(root), ["raced", "taken"])
    fat = _image_root(case, "fat", "40m", "MS-DOS FAT32")
    if fat is None:
        return
    _granted(case, ("--output-root", f"deliveries={root}", "--output-root", f"fat={fat}"))
    document = case.create("On FAT")
    params = case.write_params(document, {"directory": "pkg", "root": "fat"})
    if exclusive_rename_supported(fat):
        case.success("scene.save_copy", params)
        case.assertEqual(_visible(fat), ["pkg"])
        case.assertTrue((fat / "pkg" / "manifest.json").is_file())
        return
    error = case.failure("scene.save_copy", params)
    case.assertEqual(error["code"], "publication_unsupported", error)
    case.assertEqual(_visible(fat), [])
    after = _preflight(case, document, "pkg", root="fat")
    case.assertEqual(
        {"state": "fail", "code": "publication_unsupported"}, _failed(after, "filesystem")
    )


@acceptance_case
def disk_full_and_read_only_output_roots_leave_nothing(case: NativeAcceptance) -> None:
    """A save that runs out of space in an output root is refused unpublished and removes
    its container; a root the worker cannot write refuses the save before any work."""
    if os.name == "nt":
        case.skipTest("Windows grants access by ACL; chmod sets only the read-only attribute")
    roots = _roots(case, "locked")
    full = _image_root(case, "full-root", "8m")
    flags = ["--output-root", f"locked={roots['locked']}"]
    if full is not None:
        flags += ["--output-root", f"full={full}"]
    roots["locked"].chmod(0o555)
    case.addCleanup(roots["locked"].chmod, 0o755)
    _granted(case, tuple(flags))
    document = case.create("Too big")
    big = case.inputs / "big.png"
    _noise_png(big, 1024, 9)
    level = case.mutate("level.import", document, path=str(big), name="Big", dpi=120)
    for number in (2, 3):
        _noise_png(big, 1024, 9 + number)
        case.mutate(
            "raster.import_png",
            document,
            level_id=level["level_id"],
            drawing_id=_drawing(number),
            path=str(big),
            dpi=120,
        )
    params = case.write_params(document, {"directory": "pkg", "root": "locked"})
    error = case.failure("scene.save_copy", params)
    case.assertEqual(error["code"], "package_write_failed")
    case.assertEqual(os.listdir(roots["locked"]), [])
    if full is None:
        return
    params = case.write_params(document, {"directory": "pkg", "root": "full"})
    error = case.failure("scene.save_copy", params)
    case.assertEqual(
        (_cause(error), error["details"]["published"]), ("package_write_failed", False)
    )
    case.assertEqual(_visible(full), [])


@acceptance_case(worker_only="needs --test-write-fault, which the adapter never passes")
def staged_file_changed_before_copy_is_refused(case: NativeAcceptance) -> None:
    """A staged file that changes after the package was verified is refused by its manifest
    hash while it is copied into the output root; nothing is published or left."""
    root = _roots(case, "deliveries")["deliveries"]
    _granted(
        case,
        (
            "--output-root",
            f"deliveries={root}",
            "--test-write-fault",
            "publish:staged-changed",
        ),
    )
    document = case.create("Changed")
    _level(case, document, "Ink", 1)
    params = case.write_params(document, {"directory": "pkg", "root": "deliveries"})
    error = case.failure("scene.save_copy", params)
    case.assertEqual(
        (_cause(error), error["details"]["reason"], error["details"]["published"]),
        ("package_write_failed", "staged_changed", False),
    )
    case.assertEqual(os.listdir(root), [])


def _availability(items: list[dict[str, Any]]) -> dict[tuple[str, str | None], str]:
    return {(item["role"], item["name"]): item["availability"] for item in items}


def _private_files(case: NativeAcceptance, folder: str) -> list[Path]:
    return sorted(path for path in case.workspace.glob(f"runtime_*/{folder}/*") if path.is_file())


def _agrees_with_the_save(
    case: NativeAcceptance, document: str, directory: Path, result: dict[str, Any]
) -> None:
    """The preflight is ready exactly when `scene.save_copy` then succeeds; a refusal names the
    first failure and publishes nothing."""
    params = case.write_params(document, {"directory": str(directory)})
    if result["ready"]:
        saved = case.success("scene.save_copy", params)
        case.revisions[document] = saved["revision"]
        return
    case.assertIsNotNone(result["first_failure"])
    case.assertEqual(_failed(result, result["first_failure"])["state"], "fail")
    case.failure("scene.save_copy", params)
    case.assertFalse(directory.exists())


@acceptance_case
def preflight_names_a_missing_private_copy(case: NativeAcceptance) -> None:
    """The sound copy and the level copies the worker holds privately are deleted: the sound
    item reads `missing` with no size, a level whose copy is gone no longer reads `present`,
    and the preflight is not ready, as the save that follows is refused (PRD-10 #1)."""
    document = case.create("Gone")
    _raster(case, document)
    _vector(case, document)
    _sound(case, document)
    target = case.workspace / "gone"
    ready = _preflight(case, document, str(target))
    case.assertEqual((ready["ready"], ready["first_failure"]), (True, None))
    before = _availability(_all_items(case, document, str(target)))
    case.assertEqual(before[("sound", "Tone")], "present")
    sounds, copies = _private_files(case, "sounds"), _private_files(case, "levels")
    case.assertEqual(len(sounds), 1, sounds)
    for private in [*sounds, *copies]:
        private.unlink()
    result = _preflight(case, document, str(target))
    items = _all_items(case, document, str(target))
    after = _availability(items)
    case.assertEqual(after[("sound", "Tone")], "missing")
    case.assertIsNone(next(item for item in items if item["role"] == "sound")["size_bytes"])
    if copies:
        case.assertNotEqual(after[("primary", "Noise")], "present")
    case.assertFalse(result["ready"], "a save would refuse the missing sound copy")
    _agrees_with_the_save(case, document, target, result)


@acceptance_case
def preflight_names_a_missing_hook_sidecar(case: NativeAcceptance) -> None:
    """A level's hook sidecar is deleted from the private copy of the package a document was
    opened from: the item is still listed and no longer reads `present`, and the preflight is
    ready only if the save that follows succeeds and writes the sidecar again (F3). The
    package the document was opened from is not what the preflight reads."""
    document = case.create("Sidecar")
    _vector(case, document)
    package = case.workspace / "package"
    sidecar = next(
        item for item in _all_items(case, document, str(package)) if item["role"] == "hook_sidecar"
    )
    saved = case.mutate("scene.save_copy", document, directory=str(package))
    opened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    published = Path(saved["package_directory"]) / sidecar["package_path"]
    case.assertTrue(published.is_file(), f"the package holds no sidecar at {published}")
    target = case.workspace / "again"
    present = _availability(_all_items(case, opened, str(target)))
    case.assertEqual(present[("hook_sidecar", sidecar["name"])], "present")
    copies = sorted(case.workspace.glob(f"runtime_*/opened-*/{sidecar['package_path']}"))
    case.assertEqual(len(copies), 1, copies)
    published.unlink()
    case.assertEqual(
        _availability(_all_items(case, opened, str(target)))[("hook_sidecar", sidecar["name"])],
        "present",
        "the document reads its private copy, not the package it was opened from",
    )
    copies[0].unlink()
    result = _preflight(case, opened, str(target))
    after = _availability(_all_items(case, opened, str(target)))
    case.assertIn(("hook_sidecar", sidecar["name"]), after)
    case.assertNotEqual(after[("hook_sidecar", sidecar["name"])], "present")
    _agrees_with_the_save(case, opened, target, result)
    if result["ready"]:
        case.assertTrue((target / sidecar["package_path"]).is_file())
