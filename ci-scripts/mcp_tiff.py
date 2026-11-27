"""Decode the sixteen-bit RGBA TIFF files the worker writes, with the standard library only.

An independent reader for acceptance tests: it shares no code with libtiff or the native writer.
It reads one-directory classic TIFF files of contiguous RGB samples stored without compression,
in either byte order, which is every form the `rgba16-tiff` profile writes. Anything else
(other compressions, planar or tiled data, several directories, BigTIFF) is refused with a
ValueError, never guessed.
"""

from __future__ import annotations

import struct
from dataclasses import dataclass, field
from pathlib import Path

TAGS = {
    256: "width",
    257: "length",
    258: "bits",
    259: "compression",
    262: "photometric",
    273: "strip_offsets",
    277: "samples",
    278: "rows_per_strip",
    274: "orientation",
    279: "strip_bytes",
    282: "x_resolution",
    283: "y_resolution",
    284: "planar",
    296: "resolution_unit",
    338: "extra_samples",
}
TYPES = {3: ("H", 2), 4: ("I", 4), 5: ("II", 8)}
ASSOCIATED_ALPHA = 1
MAX_DIMENSION = 2048


@dataclass
class TiffImage:
    """A decoded sixteen-bit image.

    Attributes:
        width: Pixels per row.
        height: Rows.
        byte_order: "little" or "big".
        extra_samples: The ExtraSamples tag (1 is associated, that is premultiplied, alpha).
        tags: Every tag the reader knows, by name, as a list of numbers.
        pixels: Row-major (r, g, b, a) values from 0 to 65535 as the file stores them, top row
            first when the orientation is top-left (the only one read).
    """

    width: int
    height: int
    byte_order: str
    extra_samples: list[int]
    tags: dict[str, list[int]] = field(default_factory=dict)
    pixels: list[tuple[int, int, int, int]] = field(default_factory=list)


def _values(data: bytes, order: str, entry: int) -> tuple[int, list[int]]:
    tag, kind, count = struct.unpack_from(order + "HHI", data, entry)
    if kind not in TYPES:
        raise ValueError(f"Unsupported TIFF field type {kind} for tag {tag}")
    form, width = TYPES[kind]
    size = width * count
    where = entry + 8 if size <= 4 else struct.unpack_from(order + "I", data, entry + 8)[0]
    if where + size > len(data):
        raise ValueError(f"TIFF tag {tag} lies outside the file")
    pairs = len(form)
    flat = struct.unpack_from(order + form[0] * (count * pairs), data, where)
    return tag, list(flat)


def _directory(data: bytes) -> tuple[str, dict[str, list[int]]]:
    """The byte order and the known tags of the file's only directory."""
    if data[:2] not in (b"II", b"MM"):
        raise ValueError("Not a TIFF file")
    order = "<" if data[:2] == b"II" else ">"
    magic, directory = struct.unpack_from(order + "HI", data, 2)
    if magic != 42:
        raise ValueError("Not a classic TIFF file")
    (count,) = struct.unpack_from(order + "H", data, directory)
    tags: dict[str, list[int]] = {}
    for index in range(count):
        tag, values = _values(data, order, directory + 2 + 12 * index)
        if tag in TAGS:
            tags[TAGS[tag]] = values
    (following,) = struct.unpack_from(order + "I", data, directory + 2 + 12 * count)
    if following != 0:
        raise ValueError("The TIFF has more than one directory")
    return order, tags


def _check_form(tags: dict[str, list[int]]) -> None:
    """Refuse any form but uncompressed contiguous 16-bit RGB with one extra sample."""
    expected = {
        "compression": [1],
        "planar": [1],
        "photometric": [2],
        "samples": [4],
        "bits": [16, 16, 16, 16],
        "orientation": [1],
    }
    for name, value in expected.items():
        found = tags.get(name, value if name == "orientation" else None)
        if found != value:
            raise ValueError(f"Unsupported TIFF {name}: {found}")


def decode_tiff16(data: bytes) -> TiffImage:
    """Decode an uncompressed sixteen-bit RGBA TIFF, refusing any other form."""
    order, tags = _directory(data)
    _check_form(tags)
    width, height = tags["width"][0], tags["length"][0]
    if not 0 < width <= MAX_DIMENSION or not 0 < height <= MAX_DIMENSION:
        raise ValueError("TIFF dimensions exceed the acceptance-test bound")
    strips = b"".join(
        data[offset : offset + size]
        for offset, size in zip(tags["strip_offsets"], tags["strip_bytes"], strict=True)
    )
    if len(strips) != width * height * 8:
        raise ValueError("The TIFF strips do not hold exactly its pixels")
    values = struct.unpack(f"{order}{width * height * 4}H", strips)
    pixels = [
        (values[index], values[index + 1], values[index + 2], values[index + 3])
        for index in range(0, len(values), 4)
    ]
    return TiffImage(
        width,
        height,
        "little" if order == "<" else "big",
        tags.get("extra_samples", []),
        tags,
        pixels,
    )


def decode_tiff16_file(path: Path) -> TiffImage:
    """Decode the file at `path`."""
    return decode_tiff16(path.read_bytes())
