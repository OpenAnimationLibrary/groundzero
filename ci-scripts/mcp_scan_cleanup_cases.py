"""Exercise scan cleanup jobs: settings capture, autocenter, previews and publication."""

from __future__ import annotations

import math
import random
import struct
import time
import zlib
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

TERMINAL = {"completed", "failed", "canceled", "deadline_exceeded"}
SCAN_DPI = 100
MM = SCAN_DPI / 25.4
# fld_12_acme for pegs at the bottom: a round centre hole and two slots
# 101.6 mm to each side, 12.7 mm from the paper's edge (the guide's own
# figures, in millimetres).
HOLES = ((-101.6, 16.0, 3.0), (0.0, 6.0, 6.0), (101.6, 16.0, 3.0))
HOLE_TO_EDGE = 12.7
PAGE = (1300, 1000)
FIRST = {"number": 1, "suffix": ""}
SECOND = {"number": 2, "suffix": "b"}


def _png(width: int, height: int, rows: list[bytes], dpi: float | None) -> bytes:
    """An 8-bit greyscale PNG; rows top to bottom."""

    def chunk(kind: bytes, data: bytes) -> bytes:
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body))

    header = struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)
    raw = b"".join(b"\x00" + row for row in rows)
    chunks = chunk(b"IHDR", header)
    if dpi is not None:
        ppm = round(dpi / 0.0254)
        chunks += chunk(b"pHYs", struct.pack(">IIB", ppm, ppm, 1))
    chunks += chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")
    return b"\x89PNG\r\n\x1a\n" + chunks


def _inside_hole(x: float, y: float, centre_x: float, edge_y: float) -> bool:
    for offset, width, height in HOLES:
        dx = abs(x - (centre_x + offset * MM))
        dy = abs(y - edge_y)
        if width == height:
            if dx * dx + dy * dy <= (width * MM / 2) ** 2:
                return True
        elif dx <= width * MM / 2 and dy <= height * MM / 2:
            return True
    return False


def scan(angle_degrees: float = 0.0, holes: bool = True, line: bool = True) -> bytes:
    """A page with peg holes at the bottom (dark), turned by angle_degrees about its centre,
    and a dark diagonal line drawn on it."""
    width, height = PAGE
    centre_x, centre_y = width / 2, height / 2
    edge_y = height - HOLE_TO_EDGE * MM
    cos, sin = math.cos(math.radians(angle_degrees)), math.sin(math.radians(angle_degrees))
    rows = []
    for y in range(height):
        row = bytearray(b"\xff" * width)
        for x in range(width):
            # The page point this scan pixel shows, before the page was turned.
            px = centre_x + (x - centre_x) * cos + (y - centre_y) * sin
            py = centre_y - (x - centre_x) * sin + (y - centre_y) * cos
            if holes and _inside_hole(px, py, centre_x, edge_y):
                row[x] = 0
            elif line and abs((px - 400) - (py - 200)) < 3 and 200 < py < 600:
                row[x] = 20
        rows.append(bytes(row))
    return _png(width, height, rows, SCAN_DPI)


SETTINGS: dict[str, Any] = {
    "line_processing": "greyscale",
    "camera": {"width_px": 650, "height_px": 500, "width_inch": 13.0},
    "rotate": 0,
    "flip_x": False,
    "flip_y": False,
    "offset_x": 0,
    "offset_y": 0,
    "autocenter": {"type": "none"},
    "sharpness": 90,
    "despeckling": 2,
    "antialias": "standard",
    "black": {"brightness": 0, "contrast": 50, "color_threshold": 70, "white_threshold": 10},
    "colors": [],
    "on_empty_drawing": "keep",
}
GUIDED = {
    **SETTINGS,
    "autocenter": {
        "type": "field_guide",
        "field_guide": "fld_12_acme",
        "peg_side": "bottom",
        "on_failure": "keep_uncentered",
    },
}


def _write_scans(case: NativeAcceptance, scans: dict[str, bytes]) -> dict[str, str]:
    paths = {}
    for name, data in scans.items():
        path = Path(case.inputs) / name
        path.write_bytes(data)
        paths[name] = str(path)
    return paths


def _files(paths: list[str], drawings: list[dict[str, Any]]) -> dict[str, Any]:
    return {
        "kind": "files",
        "files": [{"path": path, "drawing": drawing} for path, drawing in zip(paths, drawings)],
    }


def _wait(case: NativeAcceptance, job: str) -> dict[str, Any]:
    deadline = time.monotonic() + 180
    while time.monotonic() < deadline:
        record = case.success("job.status", {"job_id": job})
        if record["status"] in TERMINAL:
            return record
        time.sleep(0.1)
    raise AssertionError(f"Cleanup job {job} did not end within 180 seconds")


def _start(
    case: NativeAcceptance, method: str, document: str, source: dict[str, Any], **extra: Any
) -> dict[str, Any]:
    return case.mutate(
        method,
        document,
        source=source,
        on_drawing_failure="continue",
        **({"settings": SETTINGS} | extra),
    )


@acceptance_case
def cleanup_preview_registers_peg_holes(case: NativeAcceptance) -> None:
    """DRW-16 #3, F1: registration before publication; no holes is a stated failure."""
    paths = _write_scans(case, {"turned.png": scan(2.0), "plain.png": scan(holes=False)})
    document = case.create("Preview")
    started = _start(
        case,
        "cleanup.preview",
        document,
        _files([paths["turned.png"], paths["plain.png"]], [FIRST, SECOND]),
        settings=GUIDED,
        view="processed",
    )
    case.assertEqual((started["kind"], started["lane"]), ("cleanup_preview", "conversion"))
    record = _wait(case, started["job_id"])
    case.assertEqual(record["status"], "completed", record)
    rows = case.success("job.result", {"job_id": started["job_id"]})["rows"]
    turned, plain = rows
    registration = turned["registration"]
    case.assertTrue(registration["autocenter"]["succeeded"], registration)
    case.assertAlmostEqual(abs(registration["angle_degrees"]), 2.0, delta=0.1)
    case.assertFalse(plain["registration"]["autocenter"]["succeeded"])
    case.assertEqual(plain["outcome"], "converted")
    for row in rows:
        artifact = case.success("artifact.read", {"artifact_id": row["preview_artifact_id"]})
        case.assertEqual(artifact["kind"], "conversion_preview")
        case.assertLessEqual(max(artifact["width"], artifact["height"]), 1024)
    error = case.failure(
        "conversion.publish",
        case.write_params(
            document,
            {
                "job_id": started["job_id"],
                "name": "Preview",
                "exposures": "none",
                "failed_drawings": "refuse",
            },
        ),
    )
    case.assertEqual((error["code"], error["details"]["reason"]), ("result_unavailable", "preview"))


@acceptance_case
def cleanup_submit_stages_a_toonz_raster_level(case: NativeAcceptance) -> None:
    """DRW-16 #1, #2, F2: captured settings, scans untouched, the level published and reopened."""
    data = scan(0.0)
    paths = _write_scans(case, {"scan.png": data})
    document = case.create("Cleanup")
    started = _start(case, "cleanup.submit", document, _files([paths["scan.png"]], [FIRST]))
    record = _wait(case, started["job_id"])
    case.assertEqual(record["status"], "completed", record)
    case.assertEqual(record["inputs"]["request"]["settings"], SETTINGS)
    case.assertEqual(Path(paths["scan.png"]).read_bytes(), data)
    result = case.success("job.result", {"job_id": started["job_id"]})
    row = result["rows"][0]
    case.assertEqual(row["output"]["format"], "toonzRaster")
    case.assertEqual((row["output"]["width"], row["output"]["height"]), (650, 500))
    case.assertFalse(row["registration"]["empty_output"])
    case.assertEqual(row["preserved"]["palette"], "cleanup_palette")
    case.assertEqual(result["summary"]["palette"]["source"], "cleanup_palette")
    level = case.mutate(
        "conversion.publish",
        document,
        job_id=started["job_id"],
        name="Cleaned",
        exposures="none",
        failed_drawings="refuse",
    )["level"]
    case.assertEqual((level["format"], level["drawings"]), ("toonzRaster", [FIRST]))
    described = case.success(
        "drawing.inspect",
        {"document_id": document, "level_id": level["level_id"], "drawing_id": FIRST},
    )
    case.assertEqual(described["dpi"], [50.0, 50.0])
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "cleaned"))
    opened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    reopened = case.success("scene.summary", {"document_id": opened})["levels"]
    case.assertEqual([item["name"] for item in reopened], ["Cleaned"])


@acceptance_case
def cleanup_refuses_settings_and_scans_before_a_job(case: NativeAcceptance) -> None:
    """DRW-16 F1: invalid DPI, settings of the other line mode and unreadable scans refused."""
    paths = _write_scans(
        case,
        {
            "nodpi.png": _png(4, 4, [b"\xff" * 4] * 4, None),
            "broken.png": b"\x89PNG\r\n\x1a\nnot a png",
        },
    )
    document = case.create("Refusals")

    def refused(code: str, **params: Any) -> dict[str, Any]:
        merged = {"settings": SETTINGS, "on_drawing_failure": "continue", **params}
        error = case.failure("cleanup.submit", case.write_params(document, merged))
        case.assertEqual(error["code"], code, error)
        return error

    error = refused("invalid_params", source=_files([paths["nodpi.png"]], [FIRST]))
    case.assertEqual(error["details"]["field"], "source.source_dpi")
    refused("invalid_asset", source=_files([paths["broken.png"]], [FIRST]))
    no_line = {**SETTINGS, "line_processing": "none"}
    error = refused(
        "invalid_params",
        source={**_files([paths["nodpi.png"]], [FIRST]), "source_dpi": 100},
        settings=no_line,
    )
    case.assertEqual(error["details"]["field"], "settings.black")
    wide = {**SETTINGS, "camera": {"width_px": 8000, "height_px": 10, "width_inch": 1.0}}
    error = refused(
        "invalid_params",
        source={**_files([paths["nodpi.png"]], [FIRST]), "source_dpi": 100},
        settings=wide,
    )
    case.assertEqual(error["details"]["field"], "settings.camera")
    case.assertEqual(case.success("job.list", {"kind": "cleanup"})["jobs"], [])


def _tiff(width: int, height: int, pixels: bytes, dpi: int) -> bytes:
    """An uncompressed little-endian 8-bit greyscale TIFF with its resolution."""
    entries = [
        (256, 3, 1, width),
        (257, 3, 1, height),
        (258, 3, 1, 8),
        (259, 3, 1, 1),
        (262, 3, 1, 1),
        (273, 4, 1, 0),
        (277, 3, 1, 1),
        (278, 3, 1, height),
        (279, 4, 1, len(pixels)),
        (282, 5, 1, 0),
        (283, 5, 1, 0),
        (296, 3, 1, 2),
    ]
    directory = 8
    after = directory + 2 + 12 * len(entries) + 4
    rational = after
    data = rational + 8
    out = bytearray(b"II*\x00" + struct.pack("<I", directory))
    out += struct.pack("<H", len(entries))
    for tag, kind, count, value in entries:
        if tag == 273:
            value = data
        if tag in (282, 283):
            value = rational
        packed = struct.pack("<HHI", tag, kind, count)
        packed += struct.pack("<HH", value, 0) if kind == 3 else struct.pack("<I", value)
        out += packed
    out += struct.pack("<I", 0) + struct.pack("<II", dpi, 1) + pixels
    return bytes(out)


@acceptance_case
def tiff_scans_clean_up_and_mutations_end_typed(case: NativeAcceptance) -> None:
    """P-13: TIFF scans clean up, and mutated TIFFs end refused or as typed job failures."""
    width, height = 64, 48
    pixels = bytes(
        0 if 20 <= x < 40 and 10 <= y < 30 else 255 for y in range(height) for x in range(width)
    )
    valid = _tiff(width, height, pixels, SCAN_DPI)
    settings = {
        **SETTINGS,
        "line_processing": "none",
        "camera": {"width_px": 64, "height_px": 48, "width_inch": 0.64},
    }
    settings.pop("black")
    settings.pop("colors")
    document = case.create("TIFF")
    seed = random.Random(13)
    outcomes: dict[str, int] = {}
    for index in range(24):
        data = bytearray(valid)
        if index:
            for _ in range(1 + index % 4):
                # The header and image directory, where a reader can go wrong.
                data[seed.randrange(len(data) - len(pixels))] = seed.randrange(256)
        path = Path(case.inputs) / f"mutant-{index}.tif"
        path.write_bytes(bytes(data))
        params = case.write_params(
            document,
            {
                "source": _files([str(path)], [FIRST]),
                "settings": settings,
                "on_drawing_failure": "fail_job",
            },
        )
        response = case.worker.call("cleanup.submit", params)
        if "error" in response:
            code = response["error"]["code"]
            case.assertIn(
                code,
                {
                    "invalid_asset",
                    "unsupported_format",
                    "unsupported_precision",
                    "resource_limit",
                    "invalid_params",
                },
                response,
            )
            outcomes[code] = outcomes.get(code, 0) + 1
            continue
        record = _wait(case, response["result"]["job_id"])
        case.assertIn(record["status"], {"completed", "failed"}, record)
        if index == 0:
            case.assertEqual(record["status"], "completed", record)
        if record["status"] == "failed":
            case.assertEqual(record["failure"]["code"], "conversion_failed", record)
        outcomes[record["status"]] = outcomes.get(record["status"], 0) + 1
        case.success("job.discard", case.write_params(None, {"job_id": record["job_id"]}))
    case.assertEqual(case.success("automation.capabilities", {})["protocol_version"], 5)
    print(f"probe P-13: {outcomes}")
