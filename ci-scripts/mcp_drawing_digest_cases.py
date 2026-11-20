"""The canonical drawing digest (w5-styles-raster slice C0).

`drawing.inspect` reports each drawing's `content_digest`; a saved package records it per
drawing; reopening the package with `scene.open` compares it, and the editor's own loader
(`scene.open_read_only`) reads the same digest back.
"""

from __future__ import annotations

import json
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_drawing_cases import DPI, INDEXED, RECTANGLE, RGBA, _style
from mcp_scene_access_cases import _project, discard, open_scene, project_id
from mcp_studio_palette_cases import call

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DRAWING = {"number": 1, "suffix": ""}
DIGEST = r"^sha256:[0-9a-f]{64}$"


def _inspect(case: NativeAcceptance, document: str, level: str) -> dict[str, Any]:
    return case.success(
        "drawing.inspect", {"document_id": document, "level_id": level, "drawing_id": DRAWING}
    )


def _artwork(case: NativeAcceptance, document: str) -> dict[str, str]:
    """A vector drawing off the PLI grid and a drawing of each raster format."""
    levels = {}
    for name in ("vector", "rgba8", "toonzRaster"):
        level = case.mutate("level.create", document, name=name, format=name)["level_id"]
        target = {"level_id": level, "drawing_id": DRAWING}
        size = {} if name == "vector" else {"width": 3, "height": 2, "dpi": DPI}
        case.mutate("drawing.create", document, **target, format=name, **size)
        levels[name] = level
        if name == "vector":
            points = [
                {"x": 0.1 + index * 1.37, "y": (index % 2) * 0.731, "thickness": 0.5 + index / 7}
                for index in range(7)
            ]
            edit = {"action": "add", "style_id": 1, "points": points}
            case.mutate(
                "vector.edit",
                document,
                **target,
                coordinate_space="drawing_native",
                sharing="all_exposures",
                edits=[edit],
            )
            continue
        if name == "toonzRaster":
            _style(case, document, target["level_id"])
        pixels = RGBA if name == "rgba8" else INDEXED
        case.mutate(
            "raster.patch", document, **target, **RECTANGLE, sharing="all_exposures", pixels=pixels
        )
    return levels


def _digests(case: NativeAcceptance, document: str) -> dict[str, str]:
    summary = case.success("scene.summary", {"document_id": document})
    return {
        level["name"]: _inspect(case, document, level["level_id"])["content_digest"]
        for level in summary["levels"]
    }


@acceptance_case
def drawing_digest_is_recorded_and_read_back_by_every_loader(case: NativeAcceptance) -> None:
    """Record each drawing's digest at save; scene.open and the editor's loader read it back.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    document = case.create("Digests")
    levels = _artwork(case, document)
    vector = _inspect(case, document, levels["vector"])
    case.assertRegex(vector["content_digest"], DIGEST)
    case.assertEqual(vector["gap_tolerance_centi"], 115)
    case.assertNotIn("gap_tolerance_centi", _inspect(case, document, levels["rgba8"]))
    digests = _digests(case, document)
    case.assertEqual(len(set(digests.values())), 3, digests)
    case.assertEqual(_digests(case, document), digests, "The digest is not deterministic")
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "digests"))
    package = Path(saved["package_directory"])
    manifest = json.loads((package / "manifest.json").read_text())
    recorded = {
        level["name"]: [drawing["content_digest"] for drawing in level["drawings"]]
        for level in manifest["levels"]
    }
    case.assertEqual(recorded, {name: [digest] for name, digest in digests.items()})
    reopened = case.mutate("scene.open", None, path=str(package))["document_id"]
    case.assertEqual(_digests(case, reopened), digests)
    scene = _project(package, case.inputs / "digests", "Digests", "drawings")
    opened = open_scene(case, case.worker, scene, project_id(case, case.worker, "Digests"))
    read_only = opened["document_id"]
    summary = call(case, case.worker, "scene.summary", {"document_id": read_only})
    editor = {
        level["name"]: call(
            case,
            case.worker,
            "drawing.inspect",
            {"document_id": read_only, "level_id": level["level_id"], "drawing_id": DRAWING},
        )["content_digest"]
        for level in summary["levels"]
    }
    case.assertEqual(editor, digests, "The editor's loader reads other drawings")
    discard(case, case.worker, read_only)
