"""A scene's structure as the tools read it, and the comparison of two readings.

The corpus compares rendered frames and file digests (`mcp_corpus_compare.py`). Bytes that change
when a scene is saved are no regression by themselves, and an unchanged picture can hide a
changed scene, so this module reads what the scene holds: its columns and their settings, the
cells of every column, its levels and drawings, the effect graph with its wiring, the camera, the
stage objects and the scene and output options. Every id a document makes up for itself is
replaced by what the id stands for, so two documents of one scene read the same.

`read_structure` asks the worker; `structure_of` is the pure half that turns the answers into the
reading, and `differences` names each place two readings differ.
"""

from __future__ import annotations

import json
from typing import TYPE_CHECKING, Any

from mcp_studio_palette_cases import call

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance
    from mcp_worker import Worker

COLUMN_FIELDS = (
    "name",
    "kind",
    "position",
    "last_frame",
    "visible",
    "camstand_visible",
    "preview_visible",
    "locked",
    "opacity",
    "color_filter_id",
)
CAMERA_FIELDS = ("width_px", "height_px", "width_in", "height_in")
OUTPUT_FIELDS = (
    "bpp",
    "frame_rate",
    "linear_color_space",
    "shrink",
    "step",
    "range",
    "aspect_export",
)
SCENE_OPTIONS = (
    "background_color",
    "column_filters_on_render",
    "field_guide",
    "markers",
    "sync_color_settings",
)
SUB_XSHEET_FORMAT = "subxsheet"


def _ordered(items: list[Any], lead: str) -> list[Any]:
    """The items in an order that does not depend on the document that listed them."""
    return sorted(items, key=lambda item: (str(item[lead]), json.dumps(item, sort_keys=True)))


def _label(level: dict[str, Any]) -> str:
    return f"{level['name']}/{level['format']}"


def _drawing(drawing: dict[str, Any]) -> str:
    return f"{drawing['number']}{drawing.get('suffix', '')}"


def _cell(cell: dict[str, Any], labels: dict[str, str]) -> str:
    if cell.get("empty") or labels.get(cell.get("level_id", "")) == "":
        return ""
    where = labels.get(cell.get("level_id", ""), "?")
    return f"{where}#{_drawing(cell['drawing_id'])}" if "drawing_id" in cell else where


def _cells(answer: dict[str, Any], labels: dict[str, str]) -> Any:
    if "error" in answer:
        return {"refused": answer["error"]["code"]}
    return [_cell(cell, labels) for cell in answer["result"]["cells"]]


def _levels(summary: dict[str, Any]) -> list[dict[str, Any]]:
    # A cast whose levels share a name can list one level twice: it is one level.
    unique = {level["level_id"]: level for level in summary["levels"]}.values()
    return _ordered(
        [
            {
                "level": _label(level),
                "drawings": [_drawing(drawing) for drawing in level.get("drawings", [])],
                "frame_count": level.get("frame_count"),
            }
            for level in unique
        ],
        "level",
    )


def _objects(summary: dict[str, Any]) -> list[dict[str, Any]]:
    names = {row["object_id"]: row["name"] for row in summary["objects"]}
    return _ordered(
        [
            {
                "kind": row["kind"],
                "name": row["name"],
                "parent": names.get(row["parent_id"]),
                "locked": row["locked"],
            }
            for row in summary["objects"]
        ],
        "name",
    )


def _fx_names(graph: dict[str, Any]) -> dict[str, str]:
    """A name for every effect that says what it is and which column it belongs to."""
    names = {graph["xsheet_fx_id"]: "xsheet"}
    seen: dict[str, int] = {}
    rows = sorted(
        graph["effects"],
        key=lambda row: (row.get("type", ""), row.get("name", ""), row.get("column_index", -1)),
    )
    for row in rows:
        stem = f"{row.get('type')}:{row.get('name')}:{row.get('column_index')}"
        seen[stem] = seen.get(stem, 0) + 1
        names[row["fx_id"]] = f"{stem}:{seen[stem]}"
    return names


def _effects(graph: dict[str, Any]) -> dict[str, Any]:
    names = _fx_names(graph)
    nodes = [
        {
            "fx": names[row["fx_id"]],
            "enabled": row.get("enabled"),
            "terminal": row.get("terminal"),
            "ports": _ordered(
                [
                    {
                        "name": port.get("name"),
                        "type": port.get("type"),
                        "from": names.get(port.get("source_fx_id")),
                    }
                    for port in row.get("ports", [])
                ],
                "name",
            ),
        }
        for row in graph["effects"]
    ]
    return {"output": names.get(graph["current_output_fx_id"]), "nodes": _ordered(nodes, "fx")}


def _options(properties: dict[str, Any]) -> dict[str, Any]:
    options = {key: properties.get(key) for key in SCENE_OPTIONS}
    for block in ("output", "preview"):
        options[block] = {key: properties[block].get(key) for key in OUTPUT_FIELDS}
    return options


def _last_frame(cells: Any) -> int:
    """The last frame a column's cells expose, or -1 when they expose none."""
    filled = [index for index, cell in enumerate(cells) if cell] if isinstance(cells, list) else []
    return filled[-1] if filled else -1


def _without_trailing_columns(
    summary: dict[str, Any],
    cells: list[dict[str, Any]],
    graph: dict[str, Any],
    labels: dict[str, str],
    dropped: int,
) -> tuple[dict[str, Any], list[dict[str, Any]], dict[str, Any]]:
    """The answers without the last `dropped` columns, as a save that drops trailing empty
    columns leaves them: the native saver writes no column, stage object or effect for them
    (droppedColumns in automation_persistence.cpp). An input one of those effects fed reads
    as unconnected, since the reading names no source it does not list."""
    if not dropped:
        return summary, cells, graph
    count = len(summary["columns"]) - dropped
    if count < 0:
        raise AssertionError(f"{dropped} columns dropped of {len(summary['columns'])}")
    gone = summary["columns"][count:]
    for column, answer in zip(gone, cells[count:], strict=True):
        read = _cells(answer, labels)
        if not isinstance(read, list) or any(read):
            raise AssertionError(f"the save dropped column {column['name']!r}, which is not empty")
    columns = {column["column_id"] for column in gone}
    objects = {column.get("object_id") for column in gone}
    effects = {row["fx_id"] for row in graph["effects"] if row.get("column_id") in columns}
    kept = [row for row in graph["effects"] if row["fx_id"] not in effects]
    return (
        {
            **summary,
            "columns": summary["columns"][:count],
            "objects": [row for row in summary["objects"] if row["object_id"] not in objects],
        },
        cells[:count],
        {**graph, "effects": kept},
    )


def structure_of(
    summary: dict[str, Any],
    cells: list[dict[str, Any]],
    graph: dict[str, Any],
    properties: dict[str, Any],
    emptied: frozenset[str] = frozenset(),
    dropped: int = 0,
) -> dict[str, Any]:
    """The reading of a scene from the answers of scene.summary, column.cells (one answer per
    column, in order), fx.graph and scene.properties.inspect; the cells of the `emptied` levels
    read as empty, as an import that drops those levels leaves them, and the last `dropped`
    columns, which must then be empty, are left out with their objects and effects, as a save
    that drops trailing empty columns leaves them. With emptied cells the scene is as long as
    its columns' cells still run, as a sheet counts its frames."""
    labels = {
        level["level_id"]: "" if level["level_id"] in emptied else _label(level)
        for level in summary["levels"]
    }
    summary, cells, graph = _without_trailing_columns(summary, cells, graph, labels, dropped)
    columns = [
        {**{key: column.get(key) for key in COLUMN_FIELDS}, "cells": _cells(answer, labels)}
        for column, answer in zip(summary["columns"], cells, strict=True)
    ]
    frame_count = summary["frame_count"]
    if emptied:
        for column in columns:
            column["last_frame"] = _last_frame(column["cells"])
        frame_count = max((column["last_frame"] for column in columns), default=-1) + 1
    return {
        "frame_rate": summary["frame_rate"],
        "frame_count": frame_count,
        "camera": {key: summary["camera"][key] for key in CAMERA_FIELDS},
        "columns": columns,
        "levels": _levels(summary),
        "objects": _objects(summary),
        "effects": _effects(graph),
        "options": _options(properties),
    }


def read_structure(
    case: NativeAcceptance,
    worker: Worker,
    opened: dict[str, Any],
    emptied: frozenset[str] = frozenset(),
    dropped: int = 0,
) -> dict[str, Any]:
    """Read an open document, read-only or editable, through the worker's read tools; the cells
    of the `emptied` levels read as empty and the last `dropped` columns are left out, as
    structure_of has it."""
    document = opened["document_id"]
    summary = call(case, worker, "scene.summary", {"document_id": document})
    for name, page in summary.get("pages", {}).items():
        case.assertIsNone(page["next_offset"], f"the {name} of the scene do not fit one page")
    graph = call(case, worker, "fx.graph", {"document_id": document})
    case.assertIsNone(graph.get("next_offset"), "the effects of the scene do not fit one page")
    length = max(summary["frame_count"], 1)
    cells = [
        worker.call(
            "column.cells",
            {
                "document_id": document,
                "column_id": column["column_id"],
                "start_frame": 0,
                "length": length,
            },
        )
        for column in summary["columns"]
    ]
    pinned = {"document_id": document, "expected_revision": opened["revision"]}
    properties = call(case, worker, "scene.properties.inspect", pinned)
    return structure_of(summary, cells, graph, properties, emptied, dropped)


def without_sub_xsheets(structure: dict[str, Any]) -> dict[str, Any]:
    """The reading with the sub-xsheet levels left out, as an import that empties them has it."""
    kept = [
        row for row in structure["levels"] if not row["level"].endswith(f"/{SUB_XSHEET_FORMAT}")
    ]
    return {**structure, "levels": kept}


def differences(before: Any, after: Any, where: str = "scene") -> list[str]:
    """Name each place two readings differ, as `place: before -> after`."""
    if isinstance(before, dict) and isinstance(after, dict):
        found = []
        for key in sorted(set(before) | set(after)):
            found += differences(before.get(key), after.get(key), f"{where}.{key}")
        return found
    if isinstance(before, list) and isinstance(after, list) and len(before) == len(after):
        found = []
        for index, (left, right) in enumerate(zip(before, after, strict=True)):
            found += differences(left, right, f"{where}[{index}]")
        return found
    return [] if before == after else [f"{where}: {before!r} -> {after!r}"]


def options_off(structure: dict[str, Any]) -> list[str]:
    """Name each option an old scene must read as off that this reading holds on.

    A scene written before an option existed has no setting for it, so the option reads as off:
    no aspect-ratio export in the output or the preview, and no column color filters on render.
    """
    found = []
    for block in ("output", "preview"):
        mode = structure["options"][block]["aspect_export"]["mode"]
        if mode != "none":
            found.append(f"{block}: the aspect-ratio export is {mode}")
    if structure["options"]["column_filters_on_render"] is not False:
        found.append("the column color filters are applied on render")
    return found
