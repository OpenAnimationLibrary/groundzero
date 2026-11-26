"""The live part of both W7 journeys: the packaged editor opens each journey's saved package.

The editor is launched as a person launches it (`--automation-live edit`, one granted folder, a
private home; `mcp_drawing_journey_live.Editor`). An SDK client attaches through the adapter
(`tools/mcp/fixtures/live-bridge.mjs`, toolsets `core,intake`) and opens the package the worker
mode saved. `live.inspect` must name the levels and columns the detached worker reads from the
same package, `live.recovery.status` reads and `live.recovery.retry` is refused by name (the
journey's editor has recovery mode off), and the live twins refuse W7 inputs by name:
`live.intake.import` with a reference column (`reference_column_not_live`) and `live.fx.create` of
a W7-admitted type (`type_not_live`). No refusal may change the editor's document fingerprint.

The shared-file guard (`mcp_shared_guard`) brackets every bridge call over the granted folder: no
live call but `live.document.open` may change a file under it.
"""

from __future__ import annotations

import hashlib
import shutil
import tempfile
import traceback
from pathlib import Path
from typing import TYPE_CHECKING, Any

from mcp_drawing_journey_live import Bridge, Editor, write_fields
from mcp_shared_guard import OUTPUT, RootIndex, SharedGuard
from run_harness_tests import annotation

if TYPE_CHECKING:
    import argparse

LIVE_TOOLSETS = "core,intake"
SCENE = "package/scene.tnz"
RECOVERY_STATES = {"disabled", "pending", "saving", "complete", "partial", "failed"}
OPENS_A_DOCUMENT = {"effects": {"files": ["writes_output_roots"]}}
W7_FX_TYPE = "STD_particlesFx"


class LiveError(AssertionError):
    """The live editor, its client or the comparison did not do what the step requires."""


def require(condition: bool, message: str) -> None:
    if not condition:
        raise LiveError(message)


class GuardedBridge(Bridge):
    """The SDK bridge whose every call is bracketed by the shared-file guard over a folder."""

    def __init__(self, *arguments: Any, granted: Path, **options: Any) -> None:
        super().__init__(*arguments, **options)
        self.guard = SharedGuard([RootIndex(OUTPUT, "live", granted)])

    def call(self, method: str, params: dict[str, Any]) -> dict[str, Any]:
        """Send one call; only `live.document.open` may change a file under the folder."""
        declared = OPENS_A_DOCUMENT if method == "live.document.open" else None
        ticket = self.guard.before(method, declared)
        response = super().call(method, params)
        self.guard.after(ticket, declared, response)
        return response


class LiveScene:
    """One attached client on the opened package."""

    def __init__(self, bridge: GuardedBridge, root: Path) -> None:
        self.bridge = bridge
        status = bridge.success("live.status", {})
        snapshot = bridge.success("live.inspect", {"scene_epoch": status["scene_epoch"]})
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
        self.root = root

    def status(self) -> dict[str, Any]:
        status = self.bridge.success("live.status", {})
        require(isinstance(status.get("scene_epoch"), str), f"no scene in the editor: {status}")
        return status

    def inspect(self) -> dict[str, Any]:
        return self.bridge.success("live.inspect", {"scene_epoch": self.status()["scene_epoch"]})

    def refused(
        self, tool: str, fields: dict[str, Any], base: tuple[str, ...] | None = None
    ) -> dict[str, Any]:
        """A live write that must be refused and must leave the fingerprint as it was.

        Args:
            tool: The live tool.
            fields: The tool's own arguments.
            base: The write fields it takes (all four of `write_fields` when omitted).
        """
        before = self.inspect()
        common = write_fields(before)
        selected = common if base is None else {key: common[key] for key in base}
        response = self.bridge.call(tool, {**selected, **fields})
        require("error" in response, f"{tool} was accepted: {response.get('result')}")
        after = self.inspect()
        require(
            after["document_fingerprint"] == before["document_fingerprint"],
            f"the refused {tool} changed the document",
        )
        return response["error"]


def _named(error: dict[str, Any], reason: str, field: str) -> bool:
    """Whether a refusal names the input: by its reason, or by the schema issue on its field."""
    if error.get("details", {}).get("reason") == reason:
        return True
    issues = error.get("details", {}).get("issues", [])
    return error.get("code") == "INVALID_ARGUMENTS" and any(field in issue for issue in issues)


def refusals(scene: LiveScene, effects: bool = False) -> list[str]:
    """The twins refuse the W7 inputs by name and change nothing.

    On the effects journey's scene the root graph holds detached-only effects, which the live
    profile refuses as a whole (`unsupported_target`) before it looks at the type; the type
    itself is refused by name on the production journey's scene.
    """
    reference = scene.refused(
        "live.intake.import",
        {
            "name": "Reference",
            "storage": "copy",
            "on_existing": "refuse",
            "dpi_policy": "value",
            "dpi": 120,
            "exposure": "reference_column",
            "start_frame": 0,
            "root": scene.root.name,
            "source_directory": "package",
            "file_names": ["none.png"],
        },
    )
    require(_named(reference, "reference_column_not_live", "exposure"), f"{reference}")
    admitted = scene.refused("live.fx.create", {"type": W7_FX_TYPE, "frame_count": 1})
    if effects:
        reasons = " ".join(admitted.get("details", {}).get("reasons", []))
        require(
            admitted.get("code") == "unsupported_target" and "global FX control" in reasons,
            f"{admitted}",
        )
    else:
        require(_named(admitted, "type_not_live", "type"), f"{admitted}")
    return [
        "live.intake.import with a reference column is refused by name "
        f"({reference.get('code')}), changing nothing",
        f"live.fx.create of {W7_FX_TYPE} is refused by name ({admitted.get('code')}), changing "
        "nothing",
    ]


def recovery(scene: LiveScene) -> list[str]:
    """`live.recovery.status` reads; `live.recovery.retry` is refused while the mode is off."""
    status = scene.bridge.success(
        "live.recovery.status", {"scene_epoch": scene.status()["scene_epoch"]}
    )
    require(status.get("state") in RECOVERY_STATES, f"live.recovery.status: {status}")
    error = scene.refused(
        "live.recovery.retry", {}, base=("instance_id", "scene_epoch", "operation_id")
    )
    require(error.get("details", {}).get("reason") == "recovery_mode_disabled", f"{error}")
    return [
        f"live.recovery.status reads (state {status['state']}); live.recovery.retry is refused "
        "(recovery_mode_disabled) and changes nothing"
    ]


def compare(snapshot: dict[str, Any], names: dict[str, Any]) -> list[str]:
    """The live levels and the drawing columns include every name the detached worker read."""
    levels = {row["name"] for row in snapshot["levels"]}
    columns = {row["name"] for row in snapshot["columns"]}
    detached_levels = set(names["levels"]) - SOUND_NAMES
    detached_columns = set(names["drawing_columns"])
    require(detached_levels <= levels, f"live levels miss {sorted(detached_levels - levels)}")
    require(detached_columns <= columns, f"live columns miss {sorted(detached_columns - columns)}")
    return [
        f"live.inspect names the {len(detached_levels)} levels and {len(detached_columns)} "
        "columns the detached worker reads from the package"
    ]


# Sound sources and their columns are not drawing content: the live snapshot lists them apart.
SOUND_NAMES = {"Clicks", "Voice", "Aifc", "Wide", "Narration"}


def live_checks(
    arguments: argparse.Namespace,
    package: Path,
    output: Path,
    names: dict[str, Any],
    effects: bool = False,
) -> list[str]:
    """Launch the editor, attach, open the package, compare, read and refuse; stop the editor."""
    root = Path(tempfile.mkdtemp(prefix="gzw7-", dir="/tmp")).resolve()
    try:
        shutil.copytree(package, root / "package")
        editor = Editor(arguments.executable, root, output)
        try:
            bridge = GuardedBridge(
                arguments.node,
                arguments.adapter,
                arguments.executable,
                editor.session,
                output / "bridge.log",
                toolsets=LIVE_TOOLSETS,
                granted=root,
            )
            scene = LiveScene(bridge, root)
            proved = [f"live session listed {len(bridge.tools)} tools ({LIVE_TOOLSETS})"]
            proved += compare(scene.inspect(), names)
            proved += recovery(scene)
            proved += refusals(scene, effects)
            require(bridge.close() == 0, "the live bridge did not exit cleanly; see bridge.log")
            return proved
        finally:
            editor.stop()
    finally:
        shutil.rmtree(root, ignore_errors=True)


def run_live(
    arguments: argparse.Namespace, worker: dict[str, Any], effects: bool = False
) -> dict[str, Any]:
    """Open the worker mode's saved package in the packaged editor; the live mode's report."""
    output = arguments.output / "live"
    output.mkdir()
    report: dict[str, Any] = {"mode": "live", "proved": []}
    try:
        facts = worker.get("facts", {})
        require(bool(facts.get("package")), "the worker mode saved no package")
        report["proved"] = live_checks(
            arguments, Path(facts["package"]), output, facts["names"], effects
        )
        report["status"] = "passed"
    except Exception as error:  # noqa: BLE001 (the report keeps the failure and its traceback)
        report.update(status="failed", failures=[f"{type(error).__name__}: {error}"])
        report["traceback"] = traceback.format_exc()
        annotation("W7 journey (live)", report["failures"][0])
    return report
