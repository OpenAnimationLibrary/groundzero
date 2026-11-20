"""Qualify palette colour models: attach, pick, re-pick, remove and keep through a package."""

from __future__ import annotations

import hashlib
import struct
import zlib
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_palette_link_cases import level, refuse

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

QUADRANTS = {(255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255), (255, 255, 0, 255)}
MAGENTA = (255, 0, 255, 255)
CHIPS = ((255, 0, 0, 255), (0, 128, 255, 255), (20, 200, 40, 255), (250, 250, 10, 255))


def write_png(path: Path, rows: list[list[tuple[int, int, int, int]]]) -> None:
    """Write an 8-bit RGBA PNG without an image library."""

    def chunk(kind: bytes, data: bytes) -> bytes:
        return (
            struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
        )

    raw = b"".join(b"\0" + b"".join(bytes(pixel) for pixel in row) for row in rows)
    header = struct.pack(">IIBBBBB", len(rows[0]), len(rows), 8, 6, 0, 0, 0)
    path.write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", header)
        + chunk(b"IDAT", zlib.compress(raw))
        + chunk(b"IEND", b"")
    )


def chip_grid(path: Path) -> None:
    """A 2 by 2 grid of 6-pixel chips between 1-pixel magenta lines, inside a white margin.

    The native chip finder needs a line's corners inside the image, so the grid does not
    touch the edges.
    """
    size, lines = 17, {1, 8, 15}
    rows = []
    for y in range(size):
        row = []
        for x in range(size):
            if x in (0, size - 1) or y in (0, size - 1):
                row.append((255, 255, 255, 255))
            elif x in lines or y in lines:
                row.append(MAGENTA)
            else:
                row.append(CHIPS[int(x > size // 2) + 2 * int(y > size // 2)])
        rows.append(row)
    write_png(path, rows)


def sha(path: Path) -> str:
    return "sha256:" + hashlib.sha256(path.read_bytes()).hexdigest()


def inspect(case: NativeAcceptance, document: str, level_id: str) -> dict[str, Any]:
    params = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        "level_id": level_id,
    }
    return case.success("palette.color_model.inspect", params)["color_model"]


def styles(case: NativeAcceptance, document: str, level_id: str) -> list[dict[str, Any]]:
    params = {"document_id": document, "level_id": level_id, "limit": 128}
    return case.success("palette.inspect", params)["styles"]


def color_tuple(style: dict[str, Any]) -> tuple[int, int, int, int]:
    color = style["color"]
    return (color["r"], color["g"], color["b"], color["a"])


def attach(
    case: NativeAcceptance, document: str, level_id: str, behavior: str, **extra: Any
) -> dict[str, Any]:
    params = {"image_path": str(case.fixture), "behavior": behavior, "pick": "every_color", **extra}
    return case.mutate("palette.color_model.set", document, level_id=level_id, **params)


@acceptance_case
def color_model_behaviors_follow_the_native_loader(case: NativeAcceptance) -> None:
    """keep_palette only attaches, replace_palette makes the palette, add_colors adds a page."""
    document = case.create("Colour models")
    kept_level = level(case, document, "vector")
    before = styles(case, document, kept_level)
    kept = attach(case, document, kept_level, "keep_palette")
    case.assertEqual((kept["added_style_ids"], kept["changed_style_ids"]), ([], []))
    case.assertTrue(kept["changed"])
    model = kept["color_model"]
    case.assertEqual((model["present"], model["asset_revision"]), (True, sha(case.fixture)))
    case.assertEqual((model["width"], model["height"]), (32, 32))
    case.assertEqual(styles(case, document, kept_level), before)
    replaced_level = level(case, document, "toonzRaster")
    replaced = attach(case, document, replaced_level, "replace_palette")
    case.assertEqual(replaced["added_style_ids"], [2, 3, 4, 5])
    picked = styles(case, document, replaced_level)
    case.assertEqual({color_tuple(style) for style in picked[2:6]}, QUADRANTS)
    document = case.create("Colour model page")
    added_level = level(case, document, "vector")
    pages_before = case.success("palette.pages", {"document_id": document, "level_id": added_level})
    added = attach(case, document, added_level, "add_colors")
    case.assertEqual(len(added["added_style_ids"]), 4)
    pages = case.success("palette.pages", {"document_id": document, "level_id": added_level})
    case.assertEqual(pages["page_count"], pages_before["page_count"] + 1)
    case.assertEqual(pages["pages"][-1]["style_ids"], added["added_style_ids"])


@acceptance_case
def color_model_survives_package_save_and_reopen(case: NativeAcceptance) -> None:
    """A package carries the image as an asset; the reopened palette names the same bytes."""
    document = case.create("Colour model package")
    vector = level(case, document, "vector")
    raster = level(case, document, "toonzRaster")
    attach(case, document, vector, "keep_palette")
    attach(case, document, raster, "add_colors")
    expected = (inspect(case, document, vector), inspect(case, document, raster))
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "model-pkg"))
    package = Path(saved["package_directory"])
    assets = sorted(path.name for path in (package / "assets").glob("*-color-model.png"))
    case.assertEqual(len(assets), 2)
    for name in assets:
        case.assertEqual(sha(package / "assets" / name), sha(case.fixture))
    opened = case.mutate("scene.open", None, path=str(package))
    restored = opened["document_id"]
    levels = {
        row["name"]: row["level_id"]
        for row in case.success("scene.summary", {"document_id": restored})["levels"]
    }
    case.assertEqual(
        (
            inspect(case, restored, levels["Art vector"]),
            inspect(case, restored, levels["Art toonzRaster"]),
        ),
        expected,
    )
    again = case.mutate("scene.save_copy", restored, directory=str(case.workspace / "model-pkg-2"))
    case.assertTrue(Path(again["package_directory"]).is_dir())


@acceptance_case
def color_model_chip_grid_repick_and_remove(case: NativeAcceptance) -> None:
    """Chip-grid picks record positions; repick restores their colours; remove detaches."""
    grid = case.inputs / "chips.png"
    chip_grid(grid)
    document = case.create("Chips")
    level_id = level(case, document, "vector")
    chip = {
        "grid_color": {"r": 255, "g": 0, "b": 255, "a": 255},
        "line_width": 1,
        "order": "upper_left",
    }
    loaded = case.mutate(
        "palette.color_model.set",
        document,
        level_id=level_id,
        image_path=str(grid),
        behavior="add_colors",
        pick="chip_grid",
        chip_grid=chip,
    )
    model = loaded["color_model"]
    case.assertEqual(len(model["picked_style_ids"]), 4)
    by_id = {style["style_id"]: color_tuple(style) for style in styles(case, document, level_id)}
    case.assertEqual({by_id[style_id] for style_id in model["picked_style_ids"]}, set(CHIPS))
    first = model["picked_style_ids"][0]
    case.mutate(
        "palette.update_style",
        document,
        level_id=level_id,
        style_id=first,
        color={"r": 1, "g": 1, "b": 1, "a": 255},
    )
    repicked = case.mutate("palette.color_model.repick", document, level_id=level_id, frame=0)
    case.assertEqual(repicked["changed_style_ids"], [first])
    case.assertEqual(color_tuple(styles(case, document, level_id)[first]), by_id[first])
    unchanged = case.mutate("palette.color_model.repick", document, level_id=level_id, frame=0)
    case.assertFalse(unchanged["changed"])
    removed = case.mutate("palette.color_model.remove", document, level_id=level_id)
    case.assertTrue(removed["changed"])
    after = inspect(case, document, level_id)
    case.assertEqual(
        (after["present"], after["picked_style_ids"]), (False, model["picked_style_ids"])
    )
    case.assertFalse(
        case.mutate("palette.color_model.remove", document, level_id=level_id)["changed"]
    )
    details = refuse(
        case,
        "palette.color_model.repick",
        document,
        "asset_unavailable",
        level_id=level_id,
        frame=0,
    )
    case.assertEqual(details["reason"], "no_color_model")


@acceptance_case
def color_model_refusals_change_nothing(case: NativeAcceptance) -> None:
    """A missing or non-PNG image is asset_unavailable before any change."""
    document = case.create("Refusals")
    level_id = level(case, document, "vector")
    revision = case.revisions[document]
    missing = {"behavior": "keep_palette", "pick": "every_color"}
    details = refuse(
        case,
        "palette.color_model.set",
        document,
        "asset_unavailable",
        level_id=level_id,
        image_path=str(case.inputs / "absent.png"),
        **missing,
    )
    case.assertEqual(details["reason"], "missing_image")
    text = case.inputs / "text.png"
    text.write_text("not an image")
    details = refuse(
        case,
        "palette.color_model.set",
        document,
        "asset_unavailable",
        level_id=level_id,
        image_path=str(text),
        **missing,
    )
    case.assertEqual(details["reason"], "not_png")
    refuse(
        case,
        "palette.color_model.set",
        document,
        "invalid_params",
        level_id=level_id,
        image_path=str(case.fixture),
        behavior="keep_palette",
        pick="every_color",
        chip_grid={
            "grid_color": {"r": 0, "g": 0, "b": 0, "a": 255},
            "line_width": 1,
            "order": "upper_left",
        },
    )
    case.assertEqual(case.revisions[document], revision)
    case.assertFalse(inspect(case, document, level_id)["present"])
