"""Resource files for the resource store and colour cases, written with the standard library.

Each writer produces the smallest well-formed file of its kind, so a case can damage it on
purpose: 3D `.cube` and `.3dl` LUTs, uncompressed scanline OpenEXR files (flat, layered or
deep), and particle cache packages of ASCII particle database (`.pda`) frames.
"""

from __future__ import annotations

import json
import struct
from collections.abc import Callable, Sequence
from pathlib import Path

EXR_MAGIC = 20000630
EXR_DEEP_FLAG = 0x800
HALF = 1
FLOAT = 2
Color = tuple[float, float, float]


def cube_text(size: int = 2, transform: Callable[[Color], Color] | None = None) -> bytes:
    """A 3D `.cube` LUT of `size` points a side, identity unless `transform` is given."""
    lines = ['TITLE "groundzero fixture"', f"LUT_3D_SIZE {size}"]
    step = size - 1
    for blue in range(size):
        for green in range(size):
            for red in range(size):
                color = (red / step, green / step, blue / step)
                out = transform(color) if transform else color
                lines.append(" ".join(f"{value:.6f}" for value in out))
    return ("\n".join(lines) + "\n").encode()


def warm(color: Color) -> Color:
    """A warm grade: red lifted, blue lowered, within 0..1."""
    red, green, blue = color
    return (min(1.0, red * 0.9 + 0.1), green, blue * 0.8)


def three_dl_text(output_depth: int = 10, value: int | None = None) -> bytes:
    """A `.3dl` LUT with a 2-point grid; `value` replaces the last entry (to break it)."""
    maximum = (1 << output_depth) - 1
    lines = ["3DMESH", f"Mesh 0 {output_depth}", "0 1023"]
    rows = []
    for red in (0, maximum):
        for green in (0, maximum):
            for blue in (0, maximum):
                rows.append([red, green, blue])
    if value is not None:
        rows[-1] = [value, value, value]
    lines.extend(" ".join(str(item) for item in row) for row in rows)
    return ("\n".join(lines) + "\n").encode()


def _attribute(name: str, kind: str, value: bytes) -> bytes:
    return name.encode() + b"\0" + kind.encode() + b"\0" + struct.pack("<i", len(value)) + value


def _channel_list(
    channels: Sequence[tuple[str, int]], sampling: dict[str, int] | None = None
) -> bytes:
    data = b""
    for name, pixel_type in sorted(channels):
        step = (sampling or {}).get(name, 1)
        data += name.encode() + b"\0" + struct.pack("<iB3xii", pixel_type, 0, step, step)
    return data + b"\0"


def _box(width: int, height: int) -> bytes:
    return struct.pack("<iiii", 0, 0, width - 1, height - 1)


def _common_header(
    width: int,
    height: int,
    channels: Sequence[tuple[str, int]],
    sampling: dict[str, int] | None = None,
) -> bytes:
    return (
        _attribute("channels", "chlist", _channel_list(channels, sampling))
        + _attribute("compression", "compression", b"\0")
        + _attribute("dataWindow", "box2i", _box(width, height))
        + _attribute("displayWindow", "box2i", _box(width, height))
        + _attribute("lineOrder", "lineOrder", b"\0")
        + _attribute("pixelAspectRatio", "float", struct.pack("<f", 1.0))
        + _attribute("screenWindowCenter", "v2f", struct.pack("<ff", 0.0, 0.0))
        + _attribute("screenWindowWidth", "float", struct.pack("<f", 1.0))
    )


def exr_bytes(
    width: int,
    height: int,
    channels: dict[str, float],
    pixel_type: int = HALF,
    sampling: dict[str, int] | None = None,
) -> bytes:
    """A flat single-part scanline EXR whose every pixel holds the given channel values.

    Channel names with a dot (`diffuse.R`) form layers, as OpenEXR reads them. `sampling`
    subsamples a channel by the same step in x and y (width and height must divide by it).
    """
    names = sorted(channels)
    steps = sampling or {}
    header = (
        struct.pack("<ii", EXR_MAGIC, 2)
        + _common_header(width, height, [(name, pixel_type) for name in names], steps)
        + b"\0"
    )
    code = "<e" if pixel_type == HALF else "<f"
    blocks = []
    for y in range(height):
        data = b"".join(
            struct.pack(code, channels[name]) * (width // steps.get(name, 1))
            for name in names
            if y % steps.get(name, 1) == 0
        )
        blocks.append(struct.pack("<ii", y, len(data)) + data)
    offset = len(header) + 8 * height
    table = b""
    for block in blocks:
        table += struct.pack("<Q", offset)
        offset += len(block)
    return header + table + b"".join(blocks)


def deep_exr_bytes(width: int = 2, height: int = 2) -> bytes:
    """A single-part deep scanline EXR, one FLOAT `Z` sample per pixel."""
    header = (
        struct.pack("<ii", EXR_MAGIC, 2 | EXR_DEEP_FLAG)
        + _common_header(width, height, [("Z", FLOAT)])
        + _attribute("chunkCount", "int", struct.pack("<i", height))
        + _attribute("maxSamplesPerPixel", "int", struct.pack("<i", 1))
        + _attribute("name", "string", b"deep")
        + _attribute("type", "string", b"deepscanline")
        + _attribute("version", "int", struct.pack("<i", 1))
        + b"\0"
    )
    blocks = []
    for y in range(height):
        offsets = b"".join(struct.pack("<i", index + 1) for index in range(width))
        samples = struct.pack("<f", 1.0) * width
        sizes = struct.pack("<QQQ", len(offsets), len(samples), len(samples))
        blocks.append(struct.pack("<i", y) + sizes + offsets + samples)
    offset = len(header) + 8 * height
    table = b""
    for block in blocks:
        table += struct.pack("<Q", offset)
        offset += len(block)
    return header + table + b"".join(blocks)


def two_layer_exr() -> bytes:
    """The matrix fixture: an 8 x 8 half EXR, RGBA plus a normal layer."""
    return exr_bytes(
        8,
        8,
        {
            "R": 0.8,
            "G": 0.4,
            "B": 0.2,
            "A": 1.0,
            "normal.X": -1.0,
            "normal.Y": 0.5,
            "normal.Z": 1.0,
        },
    )


# Resource fixtures FX presets name by key: (kind, file name, bytes).
RESOURCE_FIXTURES: dict[str, tuple[str, str, Callable[[], bytes]]] = {
    "identity_cube": ("lut", "identity.cube", lambda: cube_text(17)),
    "warm_cube": ("lut", "warm.cube", lambda: cube_text(17, warm)),
    "two_layer_exr": ("exr_sequence", "two-layer.exr", two_layer_exr),
}


def pda_frame(ids: Sequence[int], shift: float = 0.0) -> bytes:
    """An ASCII particle database frame with a position and an id per particle."""
    lines = ["ATTRIBUTES", "position id", "TYPES", "V I"]
    lines.append(f"NUMBER_OF_PARTICLES: {len(ids)}")
    lines.append("BEGIN DATA")
    for index, identity in enumerate(ids):
        lines.append(f"{index + shift} {index} 0 {identity}")
    return ("\n".join(lines) + "\n").encode()


def particle_cache(folder: Path, frames: int = 2, ids: Sequence[int] = (1, 2)) -> Path:
    """A particle cache package: cache.otpc and one `.pda` frame a frame under frames/."""
    (folder / "frames").mkdir(parents=True)
    entries = []
    for frame in range(1, frames + 1):
        name = f"frames/{frame:06d}.pda"
        (folder / name).write_bytes(pda_frame(ids, shift=frame))
        entries.append({"frame": frame, "file": name})
    manifest = {
        "format": "opentoonz-particle-cache",
        "version": 1,
        "fps": 24,
        "firstFrame": 1,
        "lastFrame": frames,
        "frames": entries,
    }
    (folder / "cache.otpc").write_text(json.dumps(manifest))
    return folder
