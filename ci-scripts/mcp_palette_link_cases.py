"""Qualify studio palettes brought into level palettes, their links and reference colors."""

from __future__ import annotations

import hashlib
from collections.abc import Sequence
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_studio_palette_cases import shared_worker, tree_digest

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

PALETTE_ID = "1700000001_1111111111111111111"
WARM = "Global Palettes/Warm.tpl"
DRAWING = {"number": 1, "suffix": ""}
# Style 1 and style 2 share a display color: identity is the style id (PRD-09 F6).
WARM_STYLES = [
    ("color_0", (255, 255, 255, 0)),
    ("Sky Blue é", (10, 20, 30, 255)),
    ("Paint", (200, 100, 50, 255)),
    ("Paint Twin", (200, 100, 50, 255)),
]


def studio_text(palette_id: str, styles: Sequence[tuple[str, Sequence[int]]]) -> bytes:
    """Write a native studio palette whose styles carry their own global names."""
    body = "".join(
        f'<style>"|-{palette_id}-{index}" "{name}" 3 {" ".join(map(str, color))}</style>'
        for index, (name, color) in enumerate(styles)
    )
    tail = " ".join(str(index) for index in range(2, len(styles)))
    return (
        f'<palette name="{palette_id}">\n<version>71 0</version><styles>{body}</styles>'
        f"<stylepages><page><name>colors</name><indices>0 1</indices></page>"
        f"<page><name>Fills</name><indices>{tail}</indices></page></stylepages></palette>\n"
    ).encode()


def revision(path: Path) -> str:
    return "sha256:" + hashlib.sha256(path.read_bytes()).hexdigest()


def studio(case: NativeAcceptance) -> Path:
    """Build a studio root with the Warm palette and switch the case to a worker using it."""
    root = case.directory / "studio"
    (root / "Global Palettes").mkdir(parents=True)
    (root / WARM).write_bytes(studio_text(PALETTE_ID, WARM_STYLES))
    # The replacement uses the same workspace journal as the default worker.
    case.worker.close()
    case.worker = shared_worker(case, {"studio_palettes": root})
    return root


def level(case: NativeAcceptance, document: str, image_format: str) -> str:
    created = case.mutate("level.create", document, name=f"Art {image_format}", format=image_format)
    size = {} if image_format == "vector" else {"width": 2, "height": 2, "dpi": 120}
    case.mutate(
        "drawing.create",
        document,
        level_id=created["level_id"],
        drawing_id=DRAWING,
        format=image_format,
        **size,
    )
    return created["level_id"]


def pin(root: Path, path: str = WARM) -> dict[str, str]:
    return {
        "root": "studio_palettes",
        "path": path,
        "expected_file_revision": revision(root / path),
    }


def links(case: NativeAcceptance, document: str, level_id: str) -> dict[str, Any]:
    params = {
        "document_id": document,
        "expected_revision": case.revisions[document],
        "level_id": level_id,
    }
    return case.success("palette.links", params)


def refuse(
    case: NativeAcceptance, method: str, document: str | None, code: str, **params: Any
) -> Any:
    details = case.failure(method, case.write_params(document, params))
    case.assertEqual(details["code"], code, details)
    return details["details"]


def reopen(case: NativeAcceptance, document: str, name: str) -> tuple[str, str]:
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / name))
    opened = case.mutate("scene.open", None, path=saved["package_directory"])
    restored = opened["document_id"]
    summary = case.success("scene.summary", {"document_id": restored})
    return restored, summary["levels"][0]["level_id"]


def _check_merge(case: NativeAcceptance, root: Path, image_format: str) -> None:
    document = case.create(f"Merge {image_format}")
    level_id = level(case, document, image_format)
    loaded = case.mutate(
        "palette.studio.load",
        document,
        level_id=level_id,
        source=pin(root),
        mode="merge",
        link="on",
    )
    case.assertEqual(
        [(row["source_style_id"], row["style_id"]) for row in loaded["style_map"]],
        [(1, 2), (2, 3), (3, 4)],
    )
    case.assertEqual(loaded["source"]["palette_id"], PALETTE_ID)
    case.assertEqual(loaded["added_page_indices"], [1, 2])
    case.assertEqual(loaded["changed_style_ids"], [2, 3, 4])
    case.assertEqual(loaded["effects"]["document"]["change"], "palette_styles")
    state = links(case, document, level_id)
    case.assertEqual(state["linked_style_count"], 3)
    rows = state["styles"]
    case.assertEqual(rows[2]["link"]["global_name"], f"+{PALETTE_ID}-1")
    case.assertEqual(rows[2]["link"]["original_name"], "Sky Blue é")
    case.assertEqual(rows[2]["source"]["status"], "resolved")
    case.assertFalse(rows[2]["source"]["differs"])
    case.assertEqual(rows[3]["color"], rows[4]["color"])
    case.assertEqual(
        (rows[3]["link"]["source_style_id"], rows[4]["link"]["source_style_id"]), (2, 3)
    )
    pages = case.success("palette.pages", {"document_id": document, "level_id": level_id})
    case.assertEqual([page["name"] for page in pages["pages"]][1:], ["Warm", "Fills"])
    restored, restored_level = reopen(case, document, f"merge-{image_format}")
    case.assertEqual(links(case, restored, restored_level)["styles"], rows)


def _check_update(case: NativeAcceptance, root: Path, document: str, level_id: str) -> None:
    stale = pin(root)
    changed = [*WARM_STYLES]
    changed[1] = ("Sky Blue é", (11, 22, 33, 255))
    (root / WARM).write_bytes(studio_text(PALETTE_ID, changed))
    details = refuse(
        case,
        "palette.link.update",
        document,
        "revision_conflict",
        level_id=level_id,
        style_ids=[2],
        sources=[stale],
    )
    case.assertEqual(details["scope"], "shared_file")
    case.assertTrue(links(case, document, level_id)["styles"][2]["source"]["differs"])
    updated = case.mutate(
        "palette.link.update", document, level_id=level_id, style_ids=[2, 3], sources=[pin(root)]
    )
    case.assertEqual([row["style_id"] for row in updated["updated"]], [2])
    case.assertEqual(updated["updated"][0]["after"], {"r": 11, "g": 22, "b": 33, "a": 255})
    case.assertEqual(updated["unchanged_style_ids"], [3])
    refuse(
        case,
        "palette.link.update",
        document,
        "duplicate_identity",
        level_id=level_id,
        style_ids=[2],
        sources=[pin(root), pin(root)],
    )


def _check_link_states(case: NativeAcceptance, document: str, level_id: str) -> None:
    color = {"r": 1, "g": 2, "b": 3, "a": 255}
    details = refuse(
        case,
        "palette.update_style",
        document,
        "unsupported_style",
        level_id=level_id,
        style_id=2,
        color=color,
    )
    case.assertEqual(details["link"], "on")
    off = case.mutate(
        "palette.link.set", document, level_id=level_id, style_ids=[2, 3], state="off"
    )
    case.assertEqual([row["previous_state"] for row in off["styles"]], ["on", "on"])
    case.mutate("palette.update_style", document, level_id=level_id, style_id=2, color=color)
    edited = links(case, document, level_id)["styles"][2]["link"]
    case.assertEqual((edited["state"], edited["edited"]), ("off", True))
    refuse(
        case,
        "palette.reference_colors.apply",
        document,
        "unsupported_style",
        level_id=level_id,
        colors=[{"style_id": 2, "color": {"r": 0, "g": 0, "b": 0}}],
    )
    case.mutate("palette.link.set", document, level_id=level_id, style_ids=[2, 3, 4], state="none")
    state = links(case, document, level_id)
    case.assertEqual(state["linked_style_count"], 0)
    restored, restored_level = reopen(case, document, "unlinked")
    case.assertEqual(links(case, restored, restored_level)["linked_style_count"], 0)


@acceptance_case
def studio_palette_merge_links_round_trip(case: NativeAcceptance) -> None:
    """Merge a pinned studio palette with on links into vector and Toonz raster levels."""
    root = studio(case)
    before = tree_digest(root)
    for image_format in ("vector", "toonzRaster"):
        with case.subTest(image_format=image_format):
            _check_merge(case, root, image_format)
    case.assertEqual(tree_digest(root), before)


@acceptance_case
def studio_palette_links_update_switch_and_detach(case: NativeAcceptance) -> None:
    """Update linked colors from a re-pinned source, switch links off, then detach them."""
    root = studio(case)
    document = case.create("Links")
    level_id = level(case, document, "vector")
    case.mutate(
        "palette.studio.load",
        document,
        level_id=level_id,
        source=pin(root),
        mode="merge",
        link="on",
    )
    _check_update(case, root, document, level_id)
    _check_link_states(case, document, level_id)


@acceptance_case
def studio_palette_isolated_copy_and_replace(case: NativeAcceptance) -> None:
    """Load an isolated copy with no global links, and replace by style id with refusals."""
    root = studio(case)
    document = case.create("Isolated")
    level_id = level(case, document, "toonzRaster")
    loaded = case.mutate(
        "palette.studio.load",
        document,
        level_id=level_id,
        source=pin(root),
        mode="replace",
        link="none",
    )
    case.assertEqual([row["style_id"] for row in loaded["style_map"]], [0, 1, 2, 3])
    case.assertEqual(loaded["changed_style_ids"], [1, 2, 3])
    state = links(case, document, level_id)
    case.assertEqual(state["linked_style_count"], 0)
    case.assertEqual([style["name"] for style in state["styles"]], [n for n, _ in WARM_STYLES])
    restored, restored_level = reopen(case, document, "isolated")
    case.assertEqual(links(case, restored, restored_level)["styles"], state["styles"])
    again = case.mutate(
        "palette.studio.load",
        document,
        level_id=level_id,
        source=pin(root),
        mode="replace",
        link="none",
    )
    case.assertFalse(again["changed"])
    case.assertIsNone(again["effects"]["document"])
    case.mutate(
        "palette.create_style",
        document,
        level_id=level_id,
        name="Extra",
        color={"r": 1, "g": 1, "b": 1, "a": 255},
    )
    details = refuse(
        case,
        "palette.studio.load",
        document,
        "unsupported_palette",
        level_id=level_id,
        source=pin(root),
        mode="replace",
        link="off",
    )
    case.assertEqual(details["reason"], "target_has_more_styles")


@acceptance_case
def studio_palette_load_refusals_change_nothing(case: NativeAcceptance) -> None:
    """Refuse stale pins, non-solid sources, missing ids for links and ambiguous on links."""
    root = studio(case)
    document = case.create("Refusals")
    level_id = level(case, document, "vector")
    before = case.revisions[document]
    stale = {**pin(root), "expected_file_revision": "sha256:" + "0" * 64}
    refuse(
        case,
        "palette.studio.load",
        document,
        "revision_conflict",
        level_id=level_id,
        source=stale,
        mode="merge",
        link="off",
    )
    plain = root / "Global Palettes/Plain.tpl"
    plain.write_bytes(
        studio_text(PALETTE_ID, WARM_STYLES).replace(f' name="{PALETTE_ID}"'.encode(), b"")
    )
    details = refuse(
        case,
        "palette.studio.load",
        document,
        "unsupported_palette",
        level_id=level_id,
        source=pin(root, "Global Palettes/Plain.tpl"),
        mode="merge",
        link="on",
    )
    case.assertEqual(details["reason"], "no_palette_id")
    copy = root / "Global Palettes/Copy.tpl"
    copy.write_bytes((root / WARM).read_bytes())
    details = refuse(
        case,
        "palette.studio.load",
        document,
        "duplicate_identity",
        level_id=level_id,
        source=pin(root),
        mode="merge",
        link="on",
    )
    case.assertEqual(len(details["matches"]), 2)
    texture = root / "Global Palettes/Texture.tpl"
    texture.write_bytes(
        studio_text("tex_1", WARM_STYLES[:2]).replace(
            b'"Sky Blue \xc3\xa9" 3 10 20 30 255', b"line 2 1 2 3 255 0 1"
        )
    )
    details = refuse(
        case,
        "palette.studio.load",
        document,
        "unsupported_style",
        level_id=level_id,
        source=pin(root, "Global Palettes/Texture.tpl"),
        mode="merge",
        link="none",
    )
    case.assertEqual(details["reason"], "not_solid")
    case.assertEqual(case.revisions[document], before)
    case.assertEqual(links(case, document, level_id)["linked_style_count"], 0)


@acceptance_case
def reference_colors_keep_ids_and_alpha(case: NativeAcceptance) -> None:
    """Apply a batch of reference colors to unlinked solid styles, keeping ids and alpha."""
    document = case.create("Reference colors")
    level_id = level(case, document, "toonzRaster")
    case.mutate(
        "palette.create_style",
        document,
        level_id=level_id,
        name="Half",
        color={"r": 9, "g": 9, "b": 9, "a": 128},
    )
    applied = case.mutate(
        "palette.reference_colors.apply",
        document,
        level_id=level_id,
        colors=[
            {"style_id": 2, "color": {"r": 100, "g": 110, "b": 120}},
            {"style_id": 1, "color": {"r": 0, "g": 0, "b": 0}},
        ],
    )
    case.assertEqual((applied["changed_style_ids"], applied["unchanged_style_ids"]), ([2], [1]))
    styles = case.success("palette.inspect", {"document_id": document, "level_id": level_id})
    case.assertEqual(styles["styles"][2]["color"], {"r": 100, "g": 110, "b": 120, "a": 128})
    duplicate = [{"style_id": 2, "color": {"r": 1, "g": 1, "b": 1}}] * 2
    refuse(
        case,
        "palette.reference_colors.apply",
        document,
        "invalid_params",
        level_id=level_id,
        colors=duplicate,
    )
    outside = [{"style_id": 40, "color": {"r": 1, "g": 1, "b": 1}}]
    refuse(
        case,
        "palette.reference_colors.apply",
        document,
        "invalid_params",
        level_id=level_id,
        colors=outside,
    )
    case.mutate(
        "palette.update_style",
        document,
        level_id=level_id,
        style_id=2,
        keyframe=3,
        color={"r": 5, "g": 5, "b": 5, "a": 128},
    )
    details = refuse(
        case,
        "palette.reference_colors.apply",
        document,
        "unsupported_palette",
        level_id=level_id,
        colors=[{"style_id": 1, "color": {"r": 1, "g": 1, "b": 1}}],
    )
    case.assertEqual(details["reason"], "animated")
