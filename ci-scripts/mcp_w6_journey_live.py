"""The live part of the W6 journey: the packaged editor opens the journey's saved package.

The editor is launched as a person launches it (`--automation-live edit`, one granted folder, a
private home; `mcp_drawing_journey_live.Editor`). An SDK client attaches through the adapter
(`tools/mcp/fixtures/live-bridge.mjs`, toolsets `core,animation,sheet`) and opens the package the
worker mode saved. `live.inspect` must name the levels and columns the detached worker reads
from the same package, and the live twins must refuse the W6 data by name: an expression key on
`live.animation.set_keys`, and `live.cells.retime` on the remapped instance column. Neither
refusal may change the editor's document fingerprint.
"""

from __future__ import annotations

import hashlib
import shutil
import tempfile
from pathlib import Path
from typing import Any

from mcp_drawing_journey_live import Bridge, Editor, write_fields
from mcp_worker import Worker

LIVE_TOOLSETS = "core,animation,sheet"
SCENE = "walker/scene.tnz"


class LiveError(AssertionError):
    """The live editor, its client or the comparison did not do what the step requires."""


def require(condition: bool, message: str) -> None:
    if not condition:
        raise LiveError(message)


def detached_names(executable: Path, package: Path, work: Path) -> dict[str, list[str]]:
    """The level and top-sheet column names a detached worker reads from the saved package."""
    (work / "workspace").mkdir(parents=True)
    (work / "inputs").mkdir()
    worker = Worker(executable, work / "workspace", work / "inputs", work / "worker.log")
    try:
        opened = worker.call("scene.open", {"path": str(package), "operation_id": "live-read-1"})
        require("error" not in opened, f"detached open: {opened.get('error')}")
        document = opened["result"]["document_id"]
        summary = worker.call("scene.summary", {"document_id": document})["result"]
        return {
            "levels": sorted(row["name"] for row in summary["levels"]),
            "columns": [row["name"] for row in summary["columns"]],
        }
    finally:
        worker.close()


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


def named_column(snapshot: dict[str, Any], name: str) -> str:
    found = [row["column_id"] for row in snapshot["columns"] if row["name"] == name]
    require(len(found) == 1, f"live column {name!r}: {found}")
    return found[0]


def named_object(snapshot: dict[str, Any], name: str) -> str:
    found = [row["object_id"] for row in snapshot["columns"] if row["name"] == name]
    require(len(found) == 1, f"live object {name!r}: {found}")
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
            "object_id": named_object(snapshot, "Thigh"),
            "channel": "rotation",
            "unit": "degree",
            "keys": keys,
        },
    )
    text = str(error)
    require("expression" in text, f"the expression key is not named: {error}")
    return f"live.animation.set_keys with an expression key refused: {error.get('code')}"


def remap_refusal(scene: LiveScene, snapshot: dict[str, Any]) -> str:
    error = scene.refused(
        "live.cells.retime",
        {
            "column_ids": [named_column(snapshot, "Flag loop")],
            "start_frame": 4,
            "length": 2,
            "operation": {"kind": "step", "factor": 2},
        },
    )
    reason = error.get("details", {}).get("reason")
    require(reason == "time_remap_active", f"live.cells.retime on the remapped column: {error}")
    return "live.cells.retime on the remapped instance column refused time_remap_active"


def live_checks(paths: dict[str, Path], root: Path, output: Path) -> list[str]:
    """Launch the editor, attach, open the package, compare and refuse; stop the editor."""
    detached = detached_names(paths["executable"], root / "walker", output / "detached")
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
        require(levels == detached["levels"], f"live levels {levels} != {detached['levels']}")
        require(columns == detached["columns"], f"live columns {columns}")
        proved = [
            f"live session listed {len(bridge.tools)} tools ({LIVE_TOOLSETS})",
            f"live.inspect names the {len(levels)} levels and {len(columns)} columns the "
            "detached worker reads from the package",
            expression_refusal(scene, snapshot),
            remap_refusal(scene, snapshot),
        ]
        require(bridge.close() == 0, "the live bridge did not exit cleanly; see bridge.log")
        return proved
    finally:
        editor.stop()


def live_journey(paths: dict[str, Path], package: Path, output: Path) -> list[str]:
    """Copy the saved package into a granted folder and run the live checks on it.

    Returns:
        What the step proved, one line each.
    """
    root = Path(tempfile.mkdtemp(prefix="gzw6-", dir="/tmp")).resolve()
    try:
        shutil.copytree(package, root / "walker")
        return live_checks(paths, root, output)
    finally:
        shutil.rmtree(root, ignore_errors=True)
