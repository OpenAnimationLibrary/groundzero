"""Brush presets of a granted brush_presets root (drawing-tools slice P1).

The editor's three preset files are read once, hashed and parsed by the native serializer in the
parse helper: each file reports whether the editor would write it back byte for byte, each preset
its engine, name, occurrence and record digest, and inspection its typed parameters and resources.
Nothing in the root changes.
"""

from __future__ import annotations

import hashlib
import struct
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_studio_palette_cases import call, refuse, shared_worker, tree_digest
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

# The first record of each preset fixture of tnztools/tests/brushpreset, as
# tags and values the editor writes with a trailing space.
VECTOR_FIELDS = (
    ("Name", '"Editor plain"'),
    ("Thickness", "2 7.5 "),
    ("Accuracy", "62.5 "),
    ("Smooth", "3 "),
    ("Draw_Order", "1 "),
    ("Break_Sharp_Angles", "1 "),
    ("Pressure_Sensitivity", "0 "),
    ("Cap", "2 "),
    ("Join", "0 "),
    ("Miter", "9 "),
    ("Fluid_Width", "35 "),
    ("Paint_Mode", "PaintBehind "),
    ("StyleInfoVersion", "2 "),
    ("HasVectorStyle", "0 "),
    ("HasTexture", "0 "),
    ("StyleSnapshot", "0 "),
)
TOONZ_FIELDS = (
    ("Name", '"Editor plain"'),
    ("Thickness", "2 7.5 "),
    ("Smooth", "4 "),
    ("Hardness", "42.5 "),
    ("Opacity", "0 0 "),
    ("Draw_Order", "2 "),
    ("Pencil", "1 "),
    ("Pressure_Sensitivity", "0 "),
    ("Modifier_Size", "-1.25 "),
    ("Modifier_Opacity", "0 "),
    ("Modifier_Eraser", "1 "),
    ("Eraser_Mode", "1 "),
    ("Modifier_LockAlpha", "1 "),
    ("Assistants", "0 "),
    ("StyleInfoVersion", "3 "),
    ("HasMyPaint", "0 "),
    ("HasTexture", "0 "),
    ("StyleSnapshot", "0 "),
)


def preset_file(version: str, fields: tuple[tuple[str, str], ...]) -> str:
    """A preset file of one record, laid out as the editor's serializer writes it."""
    record = "".join(f"    <{tag}>\n      {value}\n    </{tag}>\n" for tag, value in fields)
    return (
        f"<version>\n  {version} \n</version>\n<brushes>\n  <brush>\n{record}    </brush>\n"
        "</brushes>\n"
    )


FILES = {
    "brush_vector.txt": preset_file("1 21", VECTOR_FIELDS),
    "brush_toonzraster.txt": preset_file("1 19", TOONZ_FIELDS),
}


# A small MyPaint brush in the file format the editor reads.
MYPAINT_BRUSH = (
    '{"comment": "a test pen", "group": "basic", "version": 3, "settings": '
    '{"radius_logarithmic": {"base_value": 0.4, "inputs": {}}, '
    '"opaque": {"base_value": 1.0, "inputs": {}}}}\n'
)


def stored(name: str) -> bytes:
    return FILES[name].encode()


def preset_root(case: NativeAcceptance, files: tuple[str, ...]) -> Path:
    root = case.directory / "brush-presets"
    root.mkdir()
    for name in files:
        (root / name).write_bytes(stored(name))
    return root


@acceptance_case
def brush_presets_list_and_inspect_without_changing_the_root(case: NativeAcceptance) -> None:
    """List the three preset files and inspect presets; the root is never written.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    root = preset_root(case, ("brush_vector.txt", "brush_toonzraster.txt"))
    before = tree_digest(root)
    worker = shared_worker(case, {"brush_presets": root})
    listed = call(case, worker, "brush.preset.list", {"root": "brush_presets", "limit": 256})
    files = {row["engine"]: row for row in listed["files"]}
    case.assertEqual(files["fullcolor"]["parse"], "absent")
    case.assertIsNone(files["fullcolor"]["file_revision"])
    for engine in ("vector", "toonz_raster"):
        case.assertIn(files[engine]["parse"], ("lossless", "normalizable", "failed"))
        case.assertRegex(files[engine]["file_revision"], r"^sha256:[0-9a-f]{64}$")
    presets = listed["presets"]
    case.assertTrue(presets, listed)
    case.assertEqual(len(presets), sum(row["preset_count"] for row in listed["files"]))
    first = presets[0]
    inspected = call(
        case,
        worker,
        "brush.preset.inspect",
        {
            "root": "brush_presets",
            "engine": first["engine"],
            "name": first["name"],
            "occurrence": first["occurrence"],
        },
    )
    case.assertEqual(inspected["record_digest"], first["record_digest"])
    case.assertIn("size", inspected["parameters"])
    for resource in inspected["resources"]:
        case.assertIn(resource["status"], ("found", "missing", "outside_root", "non_ascii_lossy"))
    paged = call(case, worker, "brush.preset.list", {"root": "brush_presets", "limit": 1})
    case.assertEqual(paged["presets"], presets[:1])
    case.assertEqual(paged["next_offset"], 1 if len(presets) > 1 else None)
    missing = {"root": "brush_presets", "engine": "fullcolor", "name": "Anything"}
    refuse(case, worker, "brush.preset.inspect", missing, "not_found")
    absent = {"root": "brush_presets", "engine": first["engine"], "name": "No such preset"}
    refuse(case, worker, "brush.preset.inspect", absent, "not_found")
    case.assertEqual(tree_digest(root), before, "a preset read changed the root")


@acceptance_case
def brush_preset_names_held_twice_need_an_occurrence(case: NativeAcceptance) -> None:
    """A duplicated preset name is kept twice and inspection asks which one.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    root = preset_root(case, ("brush_vector.txt",))
    data = (root / "brush_vector.txt").read_bytes()
    start, end = data.index(b"<brush>"), data.index(b"</brush>") + len(b"</brush>")
    (root / "brush_vector.txt").write_bytes(data[:end] + b"\n" + data[start:end] + data[end:])
    worker = shared_worker(case, {"brush_presets": root})
    listed = call(case, worker, "brush.preset.list", {"root": "brush_presets", "engine": "vector"})
    case.assertEqual(listed["files"][0]["parse"], "normalizable")
    twice = [row for row in listed["presets"] if row["occurrence"] == 2]
    case.assertEqual(len(twice), 1, listed)
    name = twice[0]["name"]
    params = {"root": "brush_presets", "engine": "vector", "name": name}
    details = refuse(case, worker, "brush.preset.inspect", params, "name_conflict")
    case.assertEqual(details["occurrences"], 2)
    second = call(case, worker, "brush.preset.inspect", {**params, "occurrence": 2})
    case.assertEqual(second["occurrence"], 2)
    refuse(case, case.worker, "brush.preset.list", {"root": "brush_presets"}, "root_unavailable")


@acceptance_case
def brush_resources_list_and_inspect_with_their_presets(case: NativeAcceptance) -> None:
    """List the library's brush resources and inspect one with the presets that name it.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    library = case.directory / "brush-library"
    (library / "mypaint brushes" / "basic").mkdir(parents=True)
    (library / "mypaint brushes" / "basic" / "pen.myb").write_text(MYPAINT_BRUSH)
    (library / "textures").mkdir()
    (library / "textures" / "paper.png").write_bytes(b"not decoded here")
    (library / "textures" / "notes.txt").write_text("not a texture")
    presets = preset_root(case, ("brush_vector.txt",))
    before = tree_digest(library)
    worker = shared_worker(case, {"library": library, "brush_presets": presets})
    listed = call(case, worker, "brush.resource.list", {"root": "library"})
    case.assertEqual(
        [(row["kind"], row["path"]) for row in listed["resources"]],
        [("mypaint_brush", "mypaint brushes/basic/pen.myb"), ("texture", "textures/paper.png")],
    )
    case.assertIsNone(listed["next_offset"])
    pen = call(
        case,
        worker,
        "brush.resource.inspect",
        {"root": "library", "path": "mypaint brushes/basic/pen.myb"},
    )
    case.assertEqual(pen["summary"]["version"], 3)
    case.assertEqual(pen["summary"]["settings"], 2)
    case.assertRegex(pen["file_revision"], r"^sha256:[0-9a-f]{64}$")
    case.assertEqual(pen["used_by"], [])
    case.assertTrue(pen["used_by_complete"])
    refuse(
        case,
        worker,
        "brush.resource.inspect",
        {"root": "library", "path": "textures/notes.txt"},
        "invalid_path",
    )
    case.assertEqual(tree_digest(library), before)
    refuse(case, case.worker, "brush.resource.list", {"root": "library"}, "root_unavailable")


def _write(
    case: NativeAcceptance, worker: Worker, method: str, params: dict[str, Any]
) -> dict[str, Any]:
    case.operations += 1
    return call(case, worker, method, {**params, "operation_id": f"preset-{case.operations}"})


def _refused(
    case: NativeAcceptance, worker: Worker, method: str, params: dict[str, Any], code: str
) -> dict[str, Any]:
    case.operations += 1
    return refuse(
        case, worker, method, {**params, "operation_id": f"preset-{case.operations}"}, code
    )


def _digest(worker_result: dict[str, Any], name: str) -> str:
    return next(row["record_digest"] for row in worker_result["presets"] if row["name"] == name)


@acceptance_case
def brush_preset_writes_pin_revisions_and_keep_recovery(case: NativeAcceptance) -> None:
    """Create, update, delete and import presets with revision pins and recovery copies.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    root = preset_root(case, ("brush_vector.txt",))
    worker = shared_worker(case, {"brush_presets": root}, ("brush_presets",))
    listed = call(case, worker, "brush.preset.list", {"root": "brush_presets", "engine": "vector"})
    revision = listed["files"][0]["file_revision"]
    base = {"root": "brush_presets", "engine": "vector", "normalize": True}
    parameters = {"size": {"min": 1, "max": 4}, "accuracy": 50}
    created = _write(
        case,
        worker,
        "brush.preset.create",
        {**base, "expected_file_revision": revision, "name": "Agent pen", "parameters": parameters},
    )
    case.assertEqual(created["file_revision_before"], revision)
    recovery = root / created["recovery_path"]
    case.assertEqual("sha256:" + hashlib.sha256(recovery.read_bytes()).hexdigest(), revision)
    current = "sha256:" + hashlib.sha256((root / "brush_vector.txt").read_bytes()).hexdigest()
    case.assertEqual(created["file_revision"], current)
    inspected = call(
        case,
        worker,
        "brush.preset.inspect",
        {"root": "brush_presets", "engine": "vector", "name": "Agent pen"},
    )
    case.assertEqual(inspected["parameters"]["size"], {"min": 1, "max": 4})
    again = {**base, "expected_file_revision": current, "name": "Agent pen"}
    _refused(case, worker, "brush.preset.create", again, "name_conflict")
    stale = {**base, "expected_file_revision": revision, "name": "Other pen"}
    _refused(case, worker, "brush.preset.create", stale, "revision_conflict")
    digest = _digest(created, "Agent pen")
    wrong = {**base, "expected_file_revision": current, "name": "Agent pen"}
    _refused(
        case,
        worker,
        "brush.preset.update",
        {**wrong, "record_digest": "sha256:" + "0" * 64},
        "stale_target",
    )
    renamed = _write(
        case,
        worker,
        "brush.preset.update",
        {**wrong, "record_digest": digest, "rename": "Agent pen 2"},
    )
    case.assertIn("Agent pen 2", [row["name"] for row in renamed["presets"]])
    deleted = _write(
        case,
        worker,
        "brush.preset.delete",
        {
            **base,
            "expected_file_revision": renamed["file_revision"],
            "name": "Agent pen 2",
            "record_digest": _digest(renamed, "Agent pen 2"),
        },
    )
    case.assertNotIn("Agent pen 2", [row["name"] for row in deleted["presets"]])
    source = case.inputs / "imported_presets.txt"
    source.write_text(FILES["brush_vector.txt"].replace("Editor plain", "Imported plain"))
    imported = _write(
        case,
        worker,
        "brush.preset.import",
        {**base, "expected_file_revision": deleted["file_revision"], "path": str(source)},
    )
    case.assertIn("Imported plain", [row["name"] for row in imported["presets"]])
    raster = {"root": "brush_presets", "engine": "toonz_raster", "expected_file_revision": "absent"}
    fresh = _write(case, worker, "brush.preset.create", {**raster, "name": "New raster"})
    case.assertIsNone(fresh["recovery_path"])
    case.assertTrue((root / "brush_toonzraster.txt").is_file())
    reader = shared_worker(case, {"brush_presets": root})
    _refused(case, reader, "brush.preset.create", {**raster, "name": "Blocked"}, "root_unavailable")


@acceptance_case
def brush_preset_apply_returns_the_stroke_settings(case: NativeAcceptance) -> None:
    """Apply a preset to a vector level and paint with the settings it returns.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    root = preset_root(case, ("brush_vector.txt",))
    worker = shared_worker(case, {"brush_presets": root})
    created = call(
        case,
        worker,
        "scene.create",
        {
            "operation_id": "apply-scene",
            "name": "Apply",
            "width_px": 32,
            "height_px": 32,
            "width_in": 32 / 120,
            "height_in": 32 / 120,
            "frame_rate": 24,
        },
    )
    document, revision = created["document_id"], created["revision"]
    level = call(
        case,
        worker,
        "level.create",
        {
            "document_id": document,
            "expected_revision": revision,
            "operation_id": "apply-level",
            "name": "Ink",
            "format": "vector",
        },
    )
    listed = call(case, worker, "brush.preset.list", {"root": "brush_presets", "engine": "vector"})
    preset = listed["presets"][0]
    params = {
        "document_id": document,
        "expected_revision": level["revision"],
        "level_id": level["level_id"],
        "root": "brush_presets",
        "engine": "vector",
        "name": preset["name"],
        "record_digest": preset["record_digest"],
    }
    matched = call(
        case,
        worker,
        "brush.preset.apply",
        {
            **params,
            "operation_id": "apply-match",
            "target": {"kind": "match_existing", "on_no_match": "fail"},
        },
    )
    case.assertEqual(matched["action"], "matched")
    case.assertEqual(matched["revision"], level["revision"], "matching changed the document")
    brush = matched["brush"]
    case.assertEqual((brush["engine"], brush["style_id"]), ("vector", matched["style_id"]))
    made = call(
        case,
        worker,
        "brush.preset.apply",
        {
            **params,
            "operation_id": "apply-create",
            "target": {
                "kind": "create_style",
                "name": "Preset ink",
                "color": {"r": 10, "g": 20, "b": 30, "a": 255},
            },
        },
    )
    case.assertEqual(made["action"], "created")
    case.assertNotEqual(made["revision"], level["revision"])
    stale = {**params, "expected_revision": made["revision"], "operation_id": "apply-stale"}
    stale["record_digest"] = "sha256:" + "0" * 64
    stale["target"] = {"kind": "match_existing", "on_no_match": "fail"}
    refuse(case, worker, "brush.preset.apply", stale, "stale_target")


def abr_file(names: int = 2) -> bytes:
    """A version 1 ABR file of sampled 3x2 tips, as the parser reads them."""
    body = b""
    for index in range(names):
        image = bytes([0, 255, 128, 64, 255, index * 40])
        sample = (
            struct.pack(">ih", 0, 25)
            + b"\x01"
            + bytes(8)
            + struct.pack(">iiiih", 0, 0, 2, 3, 8)
            + b"\x00"
            + image
        )
        body += struct.pack(">hi", 2, len(sample)) + sample
    return struct.pack(">HH", 1, names) + body


@acceptance_case
def brush_resources_and_abr_tips_import_without_replacing(case: NativeAcceptance) -> None:
    """Import a MyPaint brush and the tips of an ABR file into a writable library root.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    library = case.directory / "import-library"
    library.mkdir()
    worker = shared_worker(case, {"library": library}, ("library",))
    pen = case.inputs / "pen.myb"
    pen.write_text(MYPAINT_BRUSH)
    params = {"root": "library", "kind": "mypaint_brush", "path": str(pen)}
    imported = _write(case, worker, "brush.resource.import", params)
    case.assertEqual(imported["path"], "mypaint brushes/pen.myb")
    case.assertEqual(imported["summary"]["settings"], 2)
    case.assertEqual((library / "mypaint brushes" / "pen.myb").read_text(), MYPAINT_BRUSH)
    _refused(case, worker, "brush.resource.import", params, "already_exists")
    abr = case.inputs / "tips.abr"
    abr.write_bytes(abr_file())
    tips = _write(case, worker, "brush.tip.import_abr", {"root": "library", "path": str(abr)})
    case.assertEqual(tips["abr_version"], 1)
    case.assertEqual(
        [item["path"] for item in tips["imported"]],
        ["brushtips/tip_001.png", "brushtips/tip_002.png"],
    )
    case.assertEqual((tips["imported"][0]["width"], tips["imported"][0]["height"]), (3, 2))
    case.assertTrue((library / "brushtips" / "tip_001.png").read_bytes().startswith(b"\x89PNG"))
    again = {"root": "library", "path": str(abr)}
    _refused(case, worker, "brush.tip.import_abr", again, "already_exists")
    reader = shared_worker(case, {"library": library})
    _refused(case, reader, "brush.resource.import", params, "root_unavailable")
