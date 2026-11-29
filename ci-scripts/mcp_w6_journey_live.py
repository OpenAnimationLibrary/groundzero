"""The live part of the W6 journey: the packaged editor opens the journey's saved package.

The editor is launched as a person launches it (`--automation-live edit`, one granted folder, a
private home; `mcp_drawing_journey_live.Editor`). An SDK client attaches through the adapter
(`tools/mcp/fixtures/live-bridge.mjs`, toolsets `core,animation,sheet`) and opens the package the
worker mode saved. `live.inspect` must name the levels and columns the detached worker reads
from the same package, and the live twins must refuse the W6 data by name: an expression key on
`live.animation.set_keys`, and `live.cells.retime` on the remapped Body column. Neither
refusal may change the editor's document fingerprint.
"""

from __future__ import annotations

import hashlib
import shutil
import tempfile
from pathlib import Path
from typing import Any

from mcp_drawing_journey_live import Bridge, Editor, write_fields

LIVE_TOOLSETS = "core,animation,sheet,vector"
SCENE = "walker/scene.tnz"
TORSO_Y = 16.0  # the torso's centre, 0.3 inch above the body's origin, in drawing units


class LiveError(AssertionError):
    """The live editor, its client or the comparison did not do what the step requires."""


def require(condition: bool, message: str) -> None:
    if not condition:
        raise LiveError(message)


class LiveScene:
    """One attached client on the opened package."""

    def __init__(self, bridge: Bridge, root: Path) -> None:
        self.bridge = bridge
        status = self.bridge.success("live.status", {})
        snapshot = self.bridge.success("live.inspect", {"scene_epoch": status["scene_epoch"]})
        sha = hashlib.sha256((root / SCENE).read_bytes()).hexdigest()
        opened = bridge.success(
            "live.document.open",
            {
                **write_fields(snapshot),
                "source": "path",
                "root": root.name,
                "path": SCENE,
                "expected_sha256": sha,
                "unsaved_policy": "cancel_if_dirty",
            },
        )
        require(opened["outcome"] == "opened", f"live open: {opened}")
        require(opened["resources"]["missing"] == 0, f"live open resources: {opened['resources']}")

    def inspect(self) -> dict[str, Any]:
        status = self.bridge.success("live.status", {})
        require(isinstance(status.get("scene_epoch"), str), f"no scene in the editor: {status}")
        return self.bridge.success("live.inspect", {"scene_epoch": status["scene_epoch"]})

    def refused(self, tool: str, fields: dict[str, Any]) -> dict[str, Any]:
        """A live write that must be refused and must leave the fingerprint as it was."""
        before = self.inspect()
        response = self.bridge.call(tool, {**write_fields(before), **fields})
        require("error" in response, f"{tool} was accepted: {response.get('result')}")
        after = self.inspect()
        require(
            after["document_fingerprint"] == before["document_fingerprint"],
            f"the refused {tool} changed the document",
        )
        return response["error"]


def named(snapshot: dict[str, Any], section: str, name: str, key: str) -> str:
    """The handle of the first row of that name (the original rig's, before its copy's)."""
    found = [row[key] for row in snapshot[section] if row["name"] == name]
    require(bool(found), f"no live {section} row {name!r}")
    return found[0]


def expression_refusal(scene: LiveScene, snapshot: dict[str, Any]) -> str:
    keys = [
        {
            "frame": 0,
            "interpolation": "expression",
            "expression": {"text": "$arm.rot / 4", "unit": "degree"},
        },
        {"frame": 24, "value": 0, "interpolation": "linear"},
    ]
    error = scene.refused(
        "live.animation.set_keys",
        {
            "object_id": named(snapshot, "stage_objects", "Thigh", "object_id"),
            "channel": "rotation",
            "unit": "degree",
            "keys": keys,
        },
    )
    # The adapter checks the twin's narrowed schema: expression is not an interpolation the
    # live twin lists, and the refusal names that field (W6 decision on BUGS W6J-4).
    issues = error.get("details", {}).get("issues", [])
    named_field = [issue for issue in issues if "keys/0/interpolation" in issue]
    require(
        error.get("code") == "INVALID_ARGUMENTS" and bool(named_field), f"expression key: {error}"
    )
    return f"live.animation.set_keys with an expression key refused: {named_field[0]}"


def remap_refusal(scene: LiveScene, snapshot: dict[str, Any]) -> str:
    error = scene.refused(
        "live.cells.retime",
        {
            "column_ids": [named(snapshot, "columns", "Body", "column_id")],
            "start_frame": 4,
            "length": 2,
            "operation": {"kind": "step", "factor": 2},
        },
    )
    reason = error.get("details", {}).get("reason")
    require(reason == "time_remap_active", f"live.cells.retime on the remapped column: {error}")
    return "live.cells.retime on the remapped Body column refused time_remap_active"


def edited(scene: LiveScene, tool: str, fields: dict[str, Any]) -> str:
    """A live write that must succeed, adding one history entry."""
    before = scene.inspect()
    result = scene.bridge.success(tool, {**write_fields(before), **fields})
    history = result["history"]
    require(history["entries_added"] == 1, f"{tool} history: {history}")
    after = scene.inspect()
    changed = after["document_fingerprint"] != before["document_fingerprint"]
    require(changed, f"{tool} left the document as it was")
    return f"{tool} on the W6 package applied with one history entry"


def live_edits(scene: LiveScene, snapshot: dict[str, Any], styles: dict[str, int]) -> list[str]:
    """An ordinary cell edit on the arm column and a fill of the body's torso."""
    arm = named(snapshot, "columns", "Arm", "column_id")
    arm_level = named(snapshot, "levels", "Arm", "level_id")
    run = {"level_id": arm_level, "drawing_id": {"number": 3, "suffix": ""}, "length": 1}
    cell = edited(
        scene,
        "live.cells.set",
        {"columns": [{"column_id": arm, "start_frame": 11, "runs": [run]}], "overwrite": True},
    )
    fill = edited(
        scene,
        "live.vector.fill",
        {
            "level_id": named(snapshot, "levels", "Body", "level_id"),
            "drawing_id": {"number": 1, "suffix": ""},
            "sharing": "all_exposures",
            "coordinate_space": "drawing_native",
            "x": 0,
            "y": TORSO_Y,
            "style_id": styles["skin"],
        },
    )
    return [cell, fill]


def live_checks(
    paths: dict[str, Path], root: Path, output: Path, worker: dict[str, Any]
) -> list[str]:
    """Launch the editor, attach, open the package, compare and refuse; stop the editor."""
    editor = Editor(paths["executable"], root, output)
    try:
        bridge = Bridge(
            paths["node"],
            paths["adapter"],
            paths["executable"],
            editor.session,
            output / "bridge.log",
            toolsets=LIVE_TOOLSETS,
        )
        scene = LiveScene(bridge, root)
        snapshot = scene.inspect()
        levels = sorted(row["name"] for row in snapshot["levels"])
        columns = [row["name"] for row in snapshot["columns"]]
        names = worker["names"]
        require(levels == names["levels"], f"live levels {levels} != {names['levels']}")
        require(columns == names["columns"], f"live columns {columns} != {names['columns']}")
        proved = [
            f"live session listed {len(bridge.tools)} tools ({LIVE_TOOLSETS})",
            f"live.inspect names the {len(levels)} levels and {len(columns)} columns the "
            "detached worker reads from the package",
            expression_refusal(scene, snapshot),
            remap_refusal(scene, snapshot),
            *live_edits(scene, snapshot, worker["styles"]),
        ]
        require(bridge.close() == 0, "the live bridge did not exit cleanly; see bridge.log")
        return proved
    finally:
        editor.stop()


def live_journey(
    paths: dict[str, Path], package: Path, output: Path, worker: dict[str, Any]
) -> list[str]:
    """Copy the saved package into a granted folder and run the live checks on it.

    `worker` holds the level and column names the worker mode read from the reopened package
    (`names`) and the body's style ids (`styles`).

    Returns:
        What the step proved, one line each.
    """
    root = Path(tempfile.mkdtemp(prefix="gzw6-", dir="/tmp")).resolve()
    try:
        shutil.copytree(package, root / "walker")
        return live_checks(paths, root, output, worker)
    finally:
        shutil.rmtree(root, ignore_errors=True)
