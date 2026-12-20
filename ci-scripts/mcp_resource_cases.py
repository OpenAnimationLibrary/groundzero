"""The resource store (contract w8-resources): resource.import, resource.list, resource.remove.

Every file an effect reads enters through resource.import: named by its absolute path in a
granted root with no alias, `..` or link, copied read-only into the workspace store, hashed and
parsed in the helper process. A refusal names its error and leaves the revision and the store as
they were; a malformed file ends only the helper (probe P-RS-1); packages carry the resources and
a reopen verifies every byte.
"""

from __future__ import annotations

import hashlib
import json
import shutil
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_png import write_fixture
from mcp_resource_fixtures import (
    cube_text,
    deep_exr_bytes,
    exr_bytes,
    particle_cache,
    three_dl_text,
    warm,
)
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

STORE = ".groundzero-resources"


def _import(case: NativeAcceptance, document: str, kind: str, path: Path, name: str, **extra: Any):
    request = {"kind": kind, "path": str(path), "name": name, **extra}
    return case.mutate("resource.import", document, **request)["resource"]


def _list(case: NativeAcceptance, document: str, **extra: Any) -> dict[str, Any]:
    return case.success("resource.list", {"document_id": document, **extra})


def _store(case: NativeAcceptance) -> Path:
    """The worker's store: in its workspace, which a shared worker's case is a folder of."""
    shared = case.workspace.parent.name == "workspace"
    return (case.workspace.parent if shared else case.workspace) / STORE


BOOKKEEPING = {".lock", ".holds"}


def _store_entries(case: NativeAcceptance) -> set[str]:
    """What the store holds, without its lock and holds folder or a staging folder in flight."""
    store = _store(case)
    if not store.exists():
        return set()
    return {
        path.name
        for path in store.iterdir()
        if not path.name.startswith(".staging-") and path.name not in BOOKKEEPING
    }


def _refused(
    case: NativeAcceptance, document: str, kind: str, path: Path | str, **extra: Any
) -> dict[str, Any]:
    """Refuse an import; the revision and the store stay as they were."""
    revision = case.revisions[document]
    entries = _store_entries(case)
    request = {"kind": kind, "path": str(path), "name": "Refused", **extra}
    error = case.failure("resource.import", case.write_params(document, request))
    summary = case.success("scene.summary", {"document_id": document})
    case.assertEqual(summary["revision"], revision, error)
    case.assertEqual(_store_entries(case), entries, error)
    return error


def _write(path: Path, data: bytes) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return path


@acceptance_case(shared_worker=True)
def resource_import_list_and_remove(case: NativeAcceptance) -> None:
    """A LUT is copied, hashed and parsed once; the same bytes return the same row."""
    document = case.create()
    source = _write(case.inputs / "grades" / "warm.cube", cube_text(3, warm))
    digest = hashlib.sha256(source.read_bytes()).hexdigest()
    resource = _import(case, document, "lut", source, "Warm")
    case.assertEqual(resource["sha256"], digest)
    case.assertEqual(
        (resource["kind"], resource["name"], resource["frames"], resource["users"]),
        ("lut", "Warm", 1, []),
    )
    case.assertEqual(resource["bytes"], source.stat().st_size)
    stored = _store(case) / f"{digest}.cube"
    case.assertEqual(stored.read_bytes(), source.read_bytes())
    case.assertEqual(stored.stat().st_mode & 0o222, 0, "the store copy must be read-only")
    revision = case.revisions[document]
    again = _import(case, document, "lut", source, "Warm")
    case.assertEqual(again["resource_id"], resource["resource_id"])
    case.assertEqual(case.revisions[document], revision, "a repeated import changes nothing")
    clash = _refused(case, document, "lut", source)
    case.assertEqual(clash["code"], "name_conflict")
    other = _write(case.inputs / "grades" / "identity.cube", cube_text(2))
    error = case.failure(
        "resource.import",
        case.write_params(document, {"kind": "lut", "path": str(other), "name": "Warm"}),
    )
    case.assertEqual(error["code"], "name_conflict")
    listed = _list(case, document)
    case.assertEqual([row["resource_id"] for row in listed["resources"]], [resource["resource_id"]])
    case.assertEqual(listed["resources"][0]["status"], "not_verified")
    case.assertIsNone(listed["next_cursor"])
    unknown = {"document_id": document, "resource_id": "res_" + "0" * 32}
    case.assertEqual(case.failure("resource.list", unknown)["code"], "invalid_handle")
    no_id = {"document_id": document, "detail": "full"}
    case.assertEqual(case.failure("resource.list", no_id)["code"], "invalid_params")
    full = _list(case, document, resource_id=resource["resource_id"], detail="full", verify=True)
    case.assertEqual(full["resources"][0]["status"], "ok")
    summary = full["detail"]["summary"]
    case.assertEqual((summary["format"], summary["mesh"]), ("cube", 3))
    case.assertEqual(full["detail"]["provenance"]["source_root"], "input_root")
    case.assertTrue(full["detail"]["provenance"]["source_path"].endswith("grades/warm.cube"))
    removed = case.mutate("resource.remove", document, resource_id=resource["resource_id"])
    case.assertEqual(removed["removed"], resource["resource_id"])
    case.assertEqual(_list(case, document)["resources"], [])
    case.assertFalse(stored.exists(), "a store entry no document holds is removed")
    gone = case.failure(
        "resource.remove", case.write_params(document, {"resource_id": resource["resource_id"]})
    )
    case.assertEqual(gone["code"], "invalid_handle")


def _relative_lut(case: NativeAcceptance) -> str:
    """A LUT in the worker's workspace, named relative to it: an alias of its absolute path."""
    _write(_store(case).parent / "relative.cube", cube_text(2))
    return "relative.cube"


@acceptance_case(shared_worker=True)
def resource_import_refuses_unsafe_paths(case: NativeAcceptance) -> None:
    """Links, aliases, `..`, paths outside the roots and wrong kinds are refused unchanged."""
    document = case.create()
    folder = case.inputs / "luts"
    good = _write(folder / "good.cube", cube_text(2))
    (case.inputs / "linked").symlink_to(folder, target_is_directory=True)
    (folder / "link.cube").symlink_to(good)
    _write(case.inputs / "notes.txt", b"not a lut")
    cases = [
        (case.inputs / "linked" / "good.cube", "path_denied", "link"),
        (folder / "link.cube", "path_denied", "link"),
        (f"{folder}/../luts/good.cube", "invalid_path", None),
        ("luts/good.cube", "not_found", None),
        (_relative_lut(case), "path_denied", "alias"),
        (f"{folder}//good.cube", "path_denied", "alias"),
        (f"{folder}/./good.cube", "path_denied", "alias"),
        ("/groundzero-outside-every-root/good.cube", "path_denied", None),
        (folder / "missing.cube", "not_found", None),
        (case.inputs / "notes.txt", "unsupported_format", None),
    ]
    for path, code, reason in cases:
        error = _refused(case, document, "lut", path)
        case.assertEqual(error["code"], code, path)
        if reason:
            case.assertEqual(error["details"]["reason"], reason, path)
    renamed = _write(folder / "dir.cube" / "x", b"")
    error = _refused(case, document, "lut", renamed.parent)
    case.assertEqual((error["code"], error["details"]["reason"]), ("invalid_asset", "not_regular"))
    error = _refused(case, document, "particle_cache", good)
    case.assertEqual(
        (error["code"], error["details"]["reason"]), ("invalid_asset", "not_directory")
    )
    error = _refused(case, document, "lut", good, first_frame=1, last_frame=2)
    case.assertEqual(error["code"], "invalid_params")


@acceptance_case(shared_worker=True)
def resource_kind_bounds_refused(case: NativeAcceptance) -> None:
    """Each kind's size and frame bounds are checked before anything is copied."""
    document = case.create()
    large = _write(case.inputs / "large.cube", cube_text(2) + b"#" * (8 * 1024 * 1024))
    case.assertEqual(_refused(case, document, "lut", large)["code"], "resource_limit")
    pattern = case.inputs / "seq" / "beauty.####.exr"
    _write(pattern.parent / "beauty.0001.exr", exr_bytes(2, 2, {"R": 0.5, "G": 0.5, "B": 0.5}))
    error = _refused(case, document, "exr_sequence", pattern, first_frame=1, last_frame=241)
    case.assertEqual(error["code"], "resource_limit")
    error = _refused(case, document, "exr_sequence", pattern, first_frame=1, last_frame=2)
    case.assertEqual(error["code"], "not_found")
    case.assertEqual(error["details"]["file"], "beauty.0002.exr")
    error = _refused(case, document, "exr_sequence", pattern)
    case.assertEqual(error["code"], "invalid_params")


def _png_header(width: int, height: int) -> bytes:
    """A PNG that declares its size and holds no pixels."""
    import struct
    import zlib

    def chunk(kind: bytes, body: bytes) -> bytes:
        return (
            struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
        )

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    pixels = zlib.compress(b"\0" * 4)
    return (
        b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", pixels) + chunk(b"IEND", b"")
    )


def _malformed_inputs(case: NativeAcceptance) -> list[tuple[str, Path, str, str]]:
    """Probe P-RS-1: one damaged file of each sort, with its kind, code and cause."""
    root = case.inputs / "malformed"
    flat = exr_bytes(4, 4, {"R": 1.0, "G": 0.5, "B": 0.25, "A": 1.0})
    png = root / "good.png"
    root.mkdir(parents=True)
    write_fixture(png, size=8)
    rows: list[tuple[str, Path, str, str]] = [
        (
            "lut",
            _write(root / "one_d.cube", b"LUT_1D_SIZE 2\n0 0 0\n1 1 1\n"),
            "invalid_asset",
            "rejected",
        ),
        (
            "lut",
            _write(root / "nan.cube", cube_text(2).replace(b"1.000000", b"nan", 1)),
            "invalid_asset",
            "rejected",
        ),
        ("lut", _write(root / "short.cube", cube_text(3)[:-40]), "invalid_asset", "rejected"),
        ("lut", _write(root / "range.3dl", three_dl_text(10, 4000)), "invalid_asset", "rejected"),
        ("exr_sequence", _write(root / "truncated.exr", flat[:60]), "invalid_asset", "rejected"),
        (
            "exr_sequence",
            _write(root / "garbage.exr", flat[:8] + b"\xff" * 64),
            "invalid_asset",
            "rejected",
        ),
        ("exr_sequence", _write(root / "deep.exr", deep_exr_bytes()), "invalid_asset", "rejected"),
        (
            "reference_image",
            _write(root / "cut.png", png.read_bytes()[:40]),
            "invalid_asset",
            "rejected",
        ),
        (
            "exr_sequence",
            _write(root / "wide.exr", exr_bytes(9000, 1, {"Y": 0.5})),
            "resource_limit",
            "out_of_bounds",
        ),
        (
            "reference_image",
            _write(root / "huge.png", _png_header(5000, 5000)),
            "resource_limit",
            "out_of_bounds",
        ),
    ]
    modern = particle_cache(root / "modern")
    _write(modern / "frames" / "000001.bgeo.sc", b"\x7fBgeo")
    manifest = json.loads((modern / "cache.otpc").read_text())
    manifest["frames"][0]["file"] = "frames/000001.bgeo.sc"
    (modern / "cache.otpc").write_text(json.dumps(manifest))
    rows.append(("particle_cache", modern, "invalid_asset", "rejected"))
    escaping = particle_cache(root / "escaping")
    manifest = json.loads((escaping / "cache.otpc").read_text())
    manifest["frames"][0]["file"] = "../../escaping/frames/000001.pda"
    (escaping / "cache.otpc").write_text(json.dumps(manifest))
    rows.append(("particle_cache", escaping, "invalid_asset", "rejected"))
    corrupt = particle_cache(root / "corrupt")
    _write(corrupt / "frames" / "000002.pda", b"ATTRIBUTES\nposition id\nTYPES\n")
    rows.append(("particle_cache", corrupt, "invalid_asset", "rejected"))
    duplicate = particle_cache(root / "duplicate", ids=(4, 4))
    rows.append(("particle_cache", duplicate, "invalid_asset", "rejected"))
    return rows


@acceptance_case(shared_worker=True)
def resource_helper_refuses_malformed_files(case: NativeAcceptance) -> None:
    """Probe P-RS-1: a damaged file of every kind ends the helper with a cause, never the worker."""
    document = case.create()
    for kind, path, code, cause in _malformed_inputs(case):
        error = _refused(case, document, kind, path)
        case.assertEqual(error["code"], code, (path, error))
        case.assertEqual(error["details"]["cause"], cause, (path, error))
    linked = particle_cache(case.inputs / "malformed" / "linked")
    (linked / "frames" / "000003.pda").symlink_to(linked / "frames" / "000001.pda")
    error = _refused(case, document, "particle_cache", linked)
    case.assertEqual((error["code"], error["details"]["reason"]), ("path_denied", "link"))
    good = _write(case.inputs / "after.cube", cube_text(2))
    case.assertEqual(_import(case, document, "lut", good, "After")["name"], "After")


def _fault_worker(case: NativeAcceptance, fault: str) -> Worker:
    # Each live worker needs exclusive ownership of its workspace.
    workspace = case.directory / f"workspace-{fault}"
    workspace.mkdir()
    worker = Worker(
        case.executable,
        workspace,
        case.inputs,
        case.directory / f"resource-{fault}.stderr.log",
        test_arguments=("--test-child-fault", fault),
    )
    case.addCleanup(worker.close)
    return worker


@acceptance_case(worker_only="needs --test-child-fault, which the adapter never passes")
def resource_helper_crash_and_hang_are_contained(case: NativeAcceptance) -> None:
    """A helper that crashes or hangs is reported with its cause; the worker stays alive."""
    source = _write(case.inputs / "fault.cube", cube_text(2))
    for fault, cause in (("crash", "crashed"), ("hang", "timeout")):
        worker = _fault_worker(case, fault)
        response = worker.call(
            "scene.create",
            {
                "name": "Fault",
                "width_px": 32,
                "height_px": 32,
                "frame_rate": 24,
                "operation_id": f"{fault}-create",
            },
        )
        case.assertIn("result", response, response)
        created = response["result"]
        params = {
            "document_id": created["document_id"],
            "expected_revision": created["revision"],
            "operation_id": f"{fault}-import",
            "kind": "lut",
            "path": str(source),
            "name": "Fault",
        }
        error = worker.call("resource.import", params)["error"]
        case.assertEqual((error["code"], error["details"]["cause"]), ("invalid_asset", cause))
        alive = worker.call("scene.summary", {"document_id": created["document_id"]})
        case.assertEqual(alive["result"]["revision"], created["revision"])


def _all_kinds(case: NativeAcceptance, document: str) -> dict[str, dict[str, Any]]:
    root = case.inputs / "kinds"
    lut = _write(root / "warm.cube", cube_text(2, warm))
    pattern = root / "aov" / "pass.##.exr"
    for frame in (3, 4):
        layers = {"R": 0.1 * frame, "G": 0.2, "B": 0.3, "normal.X": -1.0, "normal.Y": 2.5}
        _write(pattern.parent / f"pass.0{frame}.exr", exr_bytes(4, 2, layers))
    png = root / "reference.png"
    write_fixture(png, size=8)
    cache = particle_cache(root / "rain.cache", frames=3)
    return {
        "lut": _import(case, document, "lut", lut, "Warm"),
        "exr": _import(
            case, document, "exr_sequence", pattern, "Pass", first_frame=3, last_frame=4
        ),
        "image": _import(case, document, "reference_image", png, "Reference"),
        "cache": _import(case, document, "particle_cache", cache, "Rain"),
    }


@acceptance_case(shared_worker=True)
def resource_kinds_report_their_contents(case: NativeAcceptance) -> None:
    """EXR parts and layers, cache frames and image sizes are read from the helper's summary."""
    document = case.create()
    rows = _all_kinds(case, document)
    case.assertEqual(rows["exr"]["frames"], 2)
    case.assertEqual(rows["cache"]["frames"], 3)
    case.assertEqual(rows["image"]["frames"], 1)
    detail = _list(case, document, resource_id=rows["exr"]["resource_id"], detail="full")["detail"]
    part = detail["summary"]["parts"][0]
    case.assertEqual(sorted(part["layers"]), ["normal"])
    case.assertEqual(
        sorted(channel["name"] for channel in part["channels"]),
        ["B", "G", "R", "normal.X", "normal.Y"],
    )
    case.assertEqual({channel["pixel_type"] for channel in part["channels"]}, {"half"})
    case.assertEqual((detail["first_frame"], detail["last_frame"]), (3, 4))
    cache = _list(case, document, resource_id=rows["cache"]["resource_id"], detail="full")
    frames = cache["detail"]["summary"]["frames"]
    case.assertEqual(
        [(item["frame"], item["status"]) for item in frames], [(1, "ok"), (2, "ok"), (3, "ok")]
    )
    image = _list(case, document, resource_id=rows["image"]["resource_id"], detail="full")
    case.assertEqual(
        (image["detail"]["summary"]["width"], image["detail"]["summary"]["height"]), (8, 8)
    )
    paged = _list(case, document, limit=3)
    case.assertEqual(len(paged["resources"]), 3)
    rest = _list(case, document, limit=3, cursor=paged["next_cursor"])
    case.assertEqual(len(rest["resources"]), 1)
    case.assertIsNone(rest["next_cursor"])


def _pda_without_ids(count: int) -> bytes:
    """An ASCII particle database frame with positions and no id attribute."""
    lines = ["ATTRIBUTES", "position", "TYPES", "V", f"NUMBER_OF_PARTICLES: {count}", "BEGIN DATA"]
    lines.extend(f"{index} 0 0" for index in range(count))
    return ("\n".join(lines) + "\n").encode()


@acceptance_case(shared_worker=True)
def resource_cache_frame_without_ids_is_missing_attribute(case: NativeAcceptance) -> None:
    """A cache frame without an id attribute imports and lists as missing_attribute (FXR-16 F1).

    The frame is neither missing nor corrupt, so the cache is admitted; its neighbours stay ok.
    """
    document = case.create()
    cache = particle_cache(case.inputs / "no-ids.cache", frames=3)
    _write(cache / "frames" / "000002.pda", _pda_without_ids(2))
    resource = _import(case, document, "particle_cache", cache, "NoIds")
    case.assertEqual(resource["frames"], 3)
    detail = _list(case, document, resource_id=resource["resource_id"], detail="full")["detail"]
    frames = [(item["frame"], item["status"]) for item in detail["summary"]["frames"]]
    case.assertEqual(frames, [(1, "ok"), (2, "missing_attribute"), (3, "ok")])


@acceptance_case(shared_worker=True)
def resource_packages_carry_and_verify_resources(case: NativeAcceptance) -> None:
    """A package carries every resource; a moved copy reopens, a damaged one is refused."""
    document = case.create()
    rows = _all_kinds(case, document)
    saved = case.mutate(
        "scene.save_copy", document, directory=str(case.workspace / "with-resources")
    )
    package = Path(saved["package_directory"])
    for row in rows.values():
        entry = next((package / "resources").glob(row["sha256"] + "*"))
        case.assertTrue(entry.exists(), row)
    manifest = json.loads((package / "manifest.json").read_text())
    case.assertNotIn("fx_external_resources", [item["class"] for item in manifest["not_contained"]])
    moved = case.workspace / "moved" / "copy"
    shutil.copytree(package, moved)
    reopened = case.mutate("scene.open", None, path=str(moved))["document_id"]
    listed = _list(case, reopened, verify=True)["resources"]
    case.assertEqual(
        sorted((row["resource_id"], row["sha256"], row["status"]) for row in listed),
        sorted((row["resource_id"], row["sha256"], "ok") for row in rows.values()),
    )
    _damaged_package_refused(case, package, rows["exr"], "changed", _flip_byte)
    _damaged_package_refused(case, package, rows["cache"], "missing", _delete_frame)


def _flip_byte(path: Path) -> None:
    target = sorted(item for item in path.rglob("*") if item.is_file())[-1]
    target.chmod(0o644)
    data = bytearray(target.read_bytes())
    data[-1] ^= 0xFF
    target.write_bytes(bytes(data))


def _delete_frame(path: Path) -> None:
    target = sorted(path.rglob("*.pda"))[-1]
    target.unlink()


def _damaged_package_refused(case, package: Path, row: dict[str, Any], cause: str, damage) -> None:
    copy = case.workspace / f"damaged-{cause}"
    shutil.copytree(package, copy)
    damage(next((copy / "resources").glob(row["sha256"] + "*")))
    error = case.failure("scene.open", case.write_params(None, {"path": str(copy)}))
    case.assertEqual(error["code"], "invalid_package", error)
    case.assertEqual(error["details"]["resource_id"], row["resource_id"], error)
    case.assertEqual(error["details"]["cause"], cause, error)
