"""Import reports: what a source was and how its palette was mapped (w5-vector VD, DRW-03 #2).

`intake.import` reports per source its format (container, pixel layout, bit depth), the
frames it holds and the one selected, and how an indexed palette reached the RGBA8 drawing
(`expanded_to_rgba8` with the entry counts). Native level and palette files (PLI, TLV, TPL,
TZP, TZL) are refused by name and point at `scene.import_editable`. `scene.import_plan`
states per kept level what the import does to its palette: the styles it keeps, the ones it
turns into solid styles and whether a studio palette link is dropped.
"""

from __future__ import annotations

import re
import struct
import zlib
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_import_job_cases import adopt, imported
from mcp_png import SIGNATURE
from mcp_scene_access_cases import _project, discard, open_scene, project_id
from mcp_studio_palette_cases import call

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

PALETTE = [(255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 255)]
# Entry 0 is fully transparent, entry 1 half; the others are opaque.
ALPHAS = [0, 128]
INDICES = [[0, 1], [2, 3]]
CHOICES = {"storage": "copy", "on_existing": "refuse", "dpi_policy": "value", "dpi": 120}


def _chunk(kind: bytes, data: bytes) -> bytes:
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def indexed_png() -> bytes:
    """A 2 by 2 palette PNG with four entries and a tRNS chunk for the first two."""
    raw = b"".join(b"\x00" + bytes(row) for row in INDICES)
    chunks = [
        _chunk(b"IHDR", struct.pack(">IIBBBBB", 2, 2, 8, 3, 0, 0, 0)),
        _chunk(b"PLTE", b"".join(bytes(colour) for colour in PALETTE)),
        _chunk(b"tRNS", bytes(ALPHAS)),
        _chunk(b"IDAT", zlib.compress(raw)),
        _chunk(b"IEND", b""),
    ]
    return SIGNATURE + b"".join(chunks)


def indexed_bmp() -> bytes:
    """A 2 by 2 8-bit BMP with a colour table of four used entries, bottom-up rows."""
    table = b"".join(bytes((blue, green, red, 0)) for red, green, blue in PALETTE)
    rows = b"".join(bytes(row) + b"\x00\x00" for row in reversed(INDICES))
    header = struct.pack("<IiiHHIIiiII", 40, 2, 2, 1, 8, 0, len(rows), 4724, 4724, 4, 0)
    offset = 14 + len(header) + len(table)
    return b"BM" + struct.pack("<IHHI", offset + len(rows), 0, 0, offset) + header + table + rows


def _import(case: NativeAcceptance, document: str, folder: Path, name: str) -> dict[str, Any]:
    """Import one file; a helper-decoded format runs as a job whose rows are the drawings."""
    params = {"source_directory": str(folder), "file_names": [name], "name": name.replace(".", "_")}
    result = case.mutate("intake.import", document, **CHOICES, **params, exposure="none")
    if "drawings" in result:
        return result
    job = result["job"]["job_id"]
    case.assertEqual(case.wait_job(job)["status"], "completed")
    page = case.success("job.result", {"job_id": job, "offset": 0, "limit": 64})
    summary = case.success("scene.summary", {"document_id": document})
    case.revisions[document] = summary["revision"]
    return {"level": page["summary"]["level"], "drawings": page["rows"]}


def _pixels(case: NativeAcceptance, document: str, level: str) -> list[tuple[int, ...]]:
    params = {
        "document_id": document,
        "level_id": level,
        "drawing_id": {"number": 1, "suffix": ""},
        "coordinate_space": "raster_pixels_lower_left",
        "x": 0,
        "y": 0,
        "width": 2,
        "height": 2,
    }
    rows = case.success("raster.read_pixels", params)["pixels"]
    return [(row["r"], row["g"], row["b"], row["a"]) for row in rows]


def _expected(alphas: list[int]) -> list[tuple[int, ...]]:
    """The premultiplied pixels of INDICES, bottom row first."""
    result = []
    for row in reversed(INDICES):
        for index in row:
            alpha = alphas[index] if index < len(alphas) else 255
            colour = [round(value * alpha / 255) for value in PALETTE[index]]
            result.append((*colour, alpha))
    return result


@acceptance_case
def indexed_source_palette_mapping(case: NativeAcceptance) -> None:
    """Report the format and palette expansion of indexed PNG and BMP sources, and read back
    the pixels of both: a BMP's palette colours reach the drawing, not a grey of their red.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Indexed")
    folder = case.inputs / "indexed"
    folder.mkdir()
    (folder / "pal.png").write_bytes(indexed_png())
    (folder / "pal.bmp").write_bytes(indexed_bmp())
    (folder / "art.pli").write_bytes(b"not read")
    png = _import(case, document, folder, "pal.png")
    row = png["drawings"][0]
    case.assertEqual(
        row["source_format"], {"container": "png", "pixel_format": "indexed8", "bit_depth": 8}
    )
    case.assertEqual((row["frames_in_source"], row["frame_selected"]), (1, 0))
    case.assertEqual(
        row["palette_mapping"],
        {"kind": "expanded_to_rgba8", "entries": 4, "transparent_entries": 2},
    )
    case.assertIn("expanded_to_rgba8", row["conversion"])
    case.assertEqual(_pixels(case, document, png["level"]["level_id"]), _expected(ALPHAS))
    bmp = _import(case, document, folder, "pal.bmp")
    row = bmp["drawings"][0]
    case.assertEqual(row["source_format"]["container"], "bmp")
    case.assertEqual(row["source_format"]["pixel_format"], "indexed8")
    case.assertEqual(
        row["palette_mapping"],
        {"kind": "expanded_to_rgba8", "entries": 4, "transparent_entries": 0},
    )
    # A BMP palette has no alpha: every entry is opaque, with the colours of the table.
    case.assertEqual(_pixels(case, document, bmp["level"]["level_id"]), _expected([]))
    provenance = case.success(
        "intake.provenance", {"document_id": document, "level_id": png["level"]["level_id"]}
    )
    case.assertEqual(provenance["sources"][0]["palette_mapping"]["entries"], 4)
    params = {"source_directory": str(folder), "file_names": ["art.pli"], "name": "Art"}
    request = case.write_params(document, {**CHOICES, **params, "exposure": "none"})
    refused = case.handler_failure("intake.import", request, "unsupported_format")
    case.assertEqual(refused["details"]["reason"], "palette_bearing_source")
    case.assertEqual(refused["details"]["owner_tool"], "scene.import_editable")


def _linked_scene(case: NativeAcceptance) -> Path:
    """A saved scene with a Toonz raster level whose style 2 is linked to a studio palette."""
    document = case.create("Linked")
    level = case.mutate("level.create", document, name="Ink", format="toonzRaster")["level_id"]
    target = {"level_id": level, "drawing_id": {"number": 1, "suffix": ""}}
    case.mutate(
        "drawing.create", document, **target, format="toonzRaster", width=4, height=4, dpi=120
    )
    colour = {"r": 10, "g": 120, "b": 200, "a": 255}
    style = case.mutate(
        "palette.create_style", document, level_id=level, name="Linked", color=colour
    )
    case.assertEqual(style["style_id"], 2)
    column = case.mutate("column.create", document, name="Ink")["column_id"]
    case.mutate("column.expose", document, column_id=column, **target, start_frame=0, length=1)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "linked"))
    package = Path(saved["package_directory"])
    palettes = list((package / "assets").rglob("*.tpl"))
    case.assertEqual(len(palettes), 1, palettes)
    text = palettes[0].read_text()
    linked, count = re.subn(r"<style>\s*Linked 3", '<style> "|-4242_2" "@Linked" Linked 3', text)
    case.assertEqual(count, 1, text)
    palettes[0].write_text(linked)
    return _project(package, case.inputs / "linked", "LinkedShow", "drawings")


@acceptance_case
def import_editable_palette_mapping(case: NativeAcceptance) -> None:
    """The import plan states per level which styles stay and which become solid styles.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    scene = _linked_scene(case)
    worker = case.worker
    opened = open_scene(case, worker, scene, project_id(case, worker, "LinkedShow"))
    document = opened["document_id"]
    plan = call(case, worker, "scene.import_plan", {"document_id": document})
    mappings = plan["palette_mappings"]
    case.assertEqual(len(mappings), 1, plan)
    mapping = mappings[0]
    case.assertEqual(mapping["name"], "Ink")
    case.assertEqual((mapping["styles"], mapping["kept"], mapping["converted_total"]), (3, 2, 1))
    case.assertEqual(
        mapping["converted_to_solid"],
        [{"style_id": 2, "kind": "studio_linked", "native_tag": 3}],
    )
    case.assertFalse(mapping["studio_links_dropped"])
    losses = {row["kind"]: row for row in plan["losses"]}
    case.assertEqual(losses["style_not_admitted"]["count"], 1)
    record = imported(case, worker, document)
    adopted = adopt(case, worker, record["job_id"])
    levels = call(case, worker, "scene.summary", {"document_id": adopted["document_id"]})["levels"]
    palette = call(
        case,
        worker,
        "palette.inspect",
        {"document_id": adopted["document_id"], "level_id": levels[0]["level_id"]},
    )
    style = next(row for row in palette["styles"] if row["style_id"] == 2)
    case.assertEqual(style["color"], {"r": 10, "g": 120, "b": 200, "a": 255})
    discard(case, worker, document)
