"""The live part of the W5 drawing journey: the editor draws one stroke and one fill.

The packaged editor is launched as a person launches it, with live automation in edit mode and
one granted folder (`--automation-live edit`, `--automation-live-root`), in a private home so
its preferences stay out of the user's. An SDK client attaches through the adapter
(`tools/mcp/fixtures/live-bridge.mjs`, toolsets `core,brushes,vector`), opens the journey's saved
package, and applies `live.vector.fill` (the belly hole) and `live.brush.stroke` (a second
arm) to the whole saved character drawing, with its nested groups and text. Each edit is undone
and redone by the agent; the scene is saved after every undo and redo, and each saved drawing
is read back by a detached worker. The undone drawing must equal the one before the edit, and
the redone one must equal what the detached `vector.fill` and `brush.stroke` make from the same
saved scene with the same input.
"""

from __future__ import annotations

import configparser
import hashlib
import json
import os
import shutil
import signal
import subprocess
import tempfile
import time
import uuid
from pathlib import Path
from typing import Any

from mcp_live_sheet_oracle import call, import_editable, make_project, operation
from mcp_worker import Worker

LIVE_TOOLSETS = "core,brushes,vector"
CHARACTER = {"number": 1, "suffix": ""}
SESSION_WAIT = 90
RESPONSE_WAIT = 60


class LiveError(AssertionError):
    """The live editor, its client or the comparison did not do what the step requires."""


def require(condition: bool, message: str) -> None:
    if not condition:
        raise LiveError(message)


class Bridge:
    """The SDK client process: one NDJSON line per MCP tool call."""

    def __init__(
        self,
        node: Path,
        adapter: Path,
        executable: Path,
        session: Path,
        log: Path,
        toolsets: str = LIVE_TOOLSETS,
    ):
        environment = {**os.environ, "PATH": f"{node.parent}:{os.environ['PATH']}"}
        self.process = subprocess.Popen(
            [str(node), str(adapter / "fixtures/live-bridge.mjs"), "--executable", str(executable)]
            + ["--session", str(session), "--toolsets", toolsets],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=log.open("wb"),
            env=environment,
        )
        self.sequence = 0
        self.tools = self._line()["result"]["tools"]

    def _line(self) -> dict[str, Any]:
        assert self.process.stdout is not None
        line = self.process.stdout.readline()
        require(bool(line), "the live bridge closed its output; see bridge.log")
        return json.loads(line)

    def call(self, method: str, params: dict[str, Any]) -> dict[str, Any]:
        assert self.process.stdin is not None
        self.sequence += 1
        request = {"id": f"live-{self.sequence}", "method": method, "params": params}
        self.process.stdin.write((json.dumps(request) + "\n").encode())
        self.process.stdin.flush()
        response = self._line()
        require(response.get("id") == request["id"], f"unrelated live response: {response}")
        return response

    def success(self, method: str, params: dict[str, Any]) -> dict[str, Any]:
        response = self.call(method, params)
        require("error" not in response, f"{method} failed: {response.get('error')}")
        return response["result"]

    def close(self) -> int:
        assert self.process.stdin is not None
        self.process.stdin.close()
        return self.process.wait(timeout=30)


# A person's editor launched for an agent: no start-up dialog (it is modal, and live writes
# wait while a modal window is open), no network version check, no autosave in the middle.
QUIET_PREFERENCES = {
    "startupPopupEnabled": "false",
    "latestVersionCheckEnabled": "false",
    "autosaveEnabled": "false",
}


class CaseKeptConfig(configparser.ConfigParser):
    """An INI parser that keeps the editor's camelCase keys."""

    def optionxform(self, optionstr: str) -> str:
        return optionstr


def quiet_profile(executable: Path) -> None:
    """Write the start-up preferences into the packaged copy's own profile for this user."""
    stuff = executable.parents[2] / "portablestuff"
    require(stuff.is_dir(), f"the live journey needs a packaged copy with portablestuff: {stuff}")
    settings = stuff / "profiles/layouts" / f"settings.{os.environ.get('USER', 'user')}"
    settings.mkdir(parents=True, exist_ok=True)
    parser = CaseKeptConfig(interpolation=None)
    path = settings / "preferences.ini"
    if path.exists():
        parser.read(path, encoding="utf-8")
    if not parser.has_section("General"):
        parser.add_section("General")
    for key, value in QUIET_PREFERENCES.items():
        parser.set("General", key, value)
    with path.open("w", encoding="utf-8") as handle:
        parser.write(handle, space_around_delimiters=False)


class Editor:
    """The packaged editor launched with live edit and one granted folder, in a private home."""

    def __init__(self, executable: Path, root: Path, output: Path) -> None:
        quiet_profile(executable)
        self.grant = Path(tempfile.mkdtemp(prefix="gzj-", dir="/tmp")).resolve()
        os.chmod(self.grant, 0o700)
        self.home = Path(tempfile.mkdtemp(prefix="gzjh-", dir="/tmp")).resolve()
        self.session = self.grant / "session.json"
        environment = {**os.environ, "CFFIXED_USER_HOME": str(self.home), "HOME": str(self.home)}
        self.process = subprocess.Popen(
            [str(executable), "--automation-live", "edit"]
            + ["--automation-live-session", str(self.session), "--automation-live-root", str(root)],
            stdout=(output / "editor.log").open("wb"),
            stderr=subprocess.STDOUT,
            env=environment,
            start_new_session=True,
        )
        deadline = time.monotonic() + SESSION_WAIT
        while not self.session.exists() and self.process.poll() is None:
            require(time.monotonic() < deadline, "the editor wrote no live session file")
            time.sleep(0.25)
        require(self.process.poll() is None, f"the editor exited {self.process.returncode}")

    def stop(self) -> int:
        """End the editor's process group; return its exit code."""
        if self.process.poll() is None:
            os.killpg(self.process.pid, signal.SIGTERM)
            try:
                self.process.wait(timeout=20)
            except subprocess.TimeoutExpired:
                os.killpg(self.process.pid, signal.SIGKILL)
                self.process.wait(timeout=20)
        for folder in (self.grant, self.home):
            shutil.rmtree(folder, ignore_errors=True)
        return self.process.returncode


def write_fields(snapshot: dict[str, Any]) -> dict[str, Any]:
    return {
        "instance_id": snapshot["instance_id"],
        "scene_epoch": snapshot["scene_epoch"],
        "operation_id": str(uuid.uuid4()),
        "expected_fingerprint": snapshot["document_fingerprint"],
    }


def level_handle(snapshot: dict[str, Any], name: str) -> str:
    found = [row["level_id"] for row in snapshot["levels"] if row["name"] == name]
    require(len(found) == 1, f"live level {name!r}: {found}")
    return found[0]


class LiveDrawing:
    """One attached client on one opened scene, saving a snapshot after every history move."""

    def __init__(self, bridge: Bridge, root: Path, scene: str, snapshots: Path) -> None:
        self.bridge, self.root, self.scene, self.snapshots = bridge, root, scene, snapshots
        before = self.inspect()
        sha = hashlib.sha256((root / scene).read_bytes()).hexdigest()
        opened = bridge.success(
            "live.document.open",
            {
                **write_fields(before),
                "source": "path",
                # The editor names each granted folder by its folder name.
                "root": root.name,
                "path": scene,
                "expected_sha256": sha,
                "unsaved_policy": "cancel_if_dirty",
            },
        )
        require(opened["outcome"] == "opened", f"live open: {opened}")
        require(opened["resources"]["missing"] == 0, f"live open resources: {opened['resources']}")
        self.saved: list[str] = []

    def inspect(self) -> dict[str, Any]:
        status = self.ready()
        return self.bridge.success("live.inspect", {"scene_epoch": status["scene_epoch"]})

    def ready(self) -> dict[str, Any]:
        """live.status once the editor has a scene (its epoch is a string)."""
        deadline = time.monotonic() + RESPONSE_WAIT
        while True:
            status = self.bridge.success("live.status", {})
            if isinstance(status.get("scene_epoch"), str):
                return status
            require(time.monotonic() < deadline, f"the editor holds no scene: {status}")
            time.sleep(0.5)

    def save(self, label: str) -> Path:
        """Save the scene in place and keep a copy of its folder as `label`."""
        snapshot = self.inspect()
        saved = self.bridge.success(
            "live.document.save", {**write_fields(snapshot), "mode": "save_all"}
        )
        require(saved["outcome"] == "saved" and saved["failed"] == 0, f"live save {label}: {saved}")
        target = self.snapshots / label
        shutil.copytree((self.root / self.scene).parent, target)
        self.saved.append(label)
        return target / Path(self.scene).name

    def history(self, tool: str, entry: str) -> None:
        snapshot = self.inspect()
        self.bridge.success(
            tool,
            {
                "instance_id": snapshot["instance_id"],
                "scene_epoch": snapshot["scene_epoch"],
                "operation_id": str(uuid.uuid4()),
                "entry_id": entry,
                "history_token": snapshot["history"]["token"],
            },
        )

    def edit(self, tool: str, fields: dict[str, Any], label: str) -> dict[str, Path]:
        """Apply one live edit, undo it and redo it, saving after the undo and the redo."""
        before = self.inspect()
        request = {**write_fields(before), "level_id": level_handle(before, "Courier"), **fields}
        result = self.bridge.success(tool, request)
        require(result["changed"] is True, f"{tool} changed nothing: {result}")
        entry = result["history"]["entry_id"]
        require(result["history"]["entries_added"] == 1, f"{tool} history: {result['history']}")
        self.history("live.history.undo", entry)
        undone = self.save(f"{label}-undone")
        self.history("live.history.redo", entry)
        return {"undone": undone, "redone": self.save(f"{label}-redone")}


def character_digest(executable: Path, scene: Path, work: Path) -> str:
    """The content digest of the character drawing in a saved scene."""
    return detached_digests(executable, scene, work, [])[0]


def detached_digests(
    executable: Path, scene: Path, work: Path, edits: list[tuple[str, dict[str, Any]]]
) -> list[str]:
    """Import a saved scene in a new worker; digest the character before and after each edit."""
    case = work / "case"
    (case / "scenes").mkdir(parents=True)
    (case / "drawings").mkdir()
    shutil.copytree(scene.parent, case / "scenes" / scene.parent.name)
    inputs, workspace = work / "inputs", work / "workspace"
    workspace.mkdir(parents=True)
    project = make_project(case, inputs)
    worker = Worker(executable, workspace, inputs, work / "worker.log")
    try:
        document = import_editable(worker, project / "scenes" / scene.parent.name / scene.name)
        summary = call(worker, "scene.summary", {"document_id": document})
        level = next(row["level_id"] for row in summary["levels"] if row["name"] == "Courier")
        target = {"document_id": document, "level_id": level, "drawing_id": CHARACTER}
        digests = [call(worker, "drawing.inspect", target)["content_digest"]]
        revision = summary["revision"]
        for tool, fields in edits:
            params = {**target, **fields, "expected_revision": revision}
            result = call(worker, tool, {**params, "operation_id": operation(worker)})
            revision = result["revision"]
            digests.append(call(worker, "drawing.inspect", target)["content_digest"])
        return digests
    finally:
        worker.close()


def live_edits(ink: int, paint: int, brush: dict[str, Any]) -> list[tuple[str, dict[str, Any]]]:
    """A fill of the belly hole and a second arm, mirroring the first, on the character."""
    samples = [
        {"x": -11.0 - 0.8 * index, "y": -10.0 + 0.6 * index, "t_ms": 8 * index}
        for index in range(14)
    ]
    drawing = {"drawing_id": CHARACTER, "sharing": "all_exposures"}
    return [
        (
            "vector.fill",
            {**drawing, "coordinate_space": "drawing_native", "style_id": paint, "x": 0, "y": -12},
        ),
        (
            "brush.stroke",
            {
                **drawing,
                "brush": {**brush, "style_id": ink},
                "samples": samples,
                "pressure_input": "none",
                "assistance": {"mode": "off"},
            },
        ),
    ]


def live_session(
    paths: dict[str, Path], root: Path, output: Path, edits: list[tuple[str, dict[str, Any]]]
) -> tuple[list[str], list[dict[str, Path]]]:
    """Launch the editor, attach, open the scene, apply each edit live; stop the editor."""
    editor = Editor(paths["executable"], root, output)
    try:
        bridge = Bridge(
            paths["node"],
            paths["adapter"],
            paths["executable"],
            editor.session,
            output / "bridge.log",
        )
        drawing = LiveDrawing(bridge, root, "courier/scene.tnz", output / "snapshots")
        saved = [
            drawing.edit(f"live.{tool}", fields, tool.replace(".", "-")) for tool, fields in edits
        ]
        require(bridge.close() == 0, "the live bridge did not exit cleanly; see bridge.log")
        return bridge.tools, saved
    finally:
        editor.stop()


def live_journey(paths: dict[str, Path], package: Path, output: Path, edits: list) -> list[str]:
    """Draw one fill and one stroke live, undo and redo each, compare with the detached tools.

    Returns:
        What the step proved, one line each.
    """
    root = Path(tempfile.mkdtemp(prefix="gzjr-", dir="/tmp")).resolve()
    try:
        shutil.copytree(package, root / "courier")
        scene = root / "courier/scene.tnz"
        expected = detached_digests(paths["executable"], scene, output / "detached", edits)
        tools, saved = live_session(paths, root, output, edits)
    finally:
        shutil.rmtree(root, ignore_errors=True)
    outside = [name for name in tools if name.startswith("live.cells.")]
    require(not outside, f"the live session lists tools outside its toolsets: {outside}")
    proved = [f"live session listed {len(tools)} tools ({LIVE_TOOLSETS})"]
    for index, ((tool, _fields), files) in enumerate(zip(edits, saved, strict=True)):
        work = output / f"read-{index}"
        undone = character_digest(paths["executable"], files["undone"], work / "undone")
        redone = character_digest(paths["executable"], files["redone"], work / "redone")
        require(undone == expected[index], f"live {tool}: the undo did not restore the drawing")
        require(redone == expected[index + 1], f"live {tool}: the drawing differs from detached")
        proved.append(f"live.{tool}: undo restores, redo equals detached {tool} ({redone[:15]})")
    return proved
