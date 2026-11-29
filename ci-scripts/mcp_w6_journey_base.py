"""Sessions, steps and the scene geometry the W6 journey (`mcp_w6_journey.py`) shares.

A `Session` is one worker, raw or through the SDK client, with the document revisions, receipts
and call log of the W5 drawing journey's session; renders here are 256 pixels square. A
`Journey` is the run of one mode: its folders, steps and report. Through the SDK client each
step records the toolsets it called, the toolsets the session had enabled and the number of
tools it exposed; a step fails when its session enabled every toolset or exposed more than 256
tools.
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
import time
from collections.abc import Callable, Generator
from contextlib import contextmanager
from pathlib import Path
from typing import Any

from mcp_drawing_journey import JourneyError, census_toolsets, require
from mcp_png import Pixel, decode_png
from mcp_worker import SDK_CLIENT, Worker

__all__ = ["JourneyError", "require"]

# A 4-inch square camera at 64 pixels per inch; vector drawings use 160/3 units per inch.
SIZE = 256
CAMERA_INCHES = 4.0
PIXELS_PER_INCH = SIZE / CAMERA_INCHES
NATIVE_PER_INCH = 160 / 3
FRAMES = 12
MAX_EXPOSED_TOOLS = 256
# Starter tools of a toolset other than core (tools/mcp/src/toolsets.ts STARTER_TOOLS).
STARTER_OUTSIDE_CORE = frozenset({"animation.set_keys"})
FIRST = {"number": 1, "suffix": ""}
PRECISION = {"coordinate_policy": "native_roundtrip", "max_coordinate_error_inch": 1e-4}
Point = tuple[float, float]


def drawing(number: int) -> dict[str, Any]:
    return {"number": number, "suffix": ""}


def native(value: float) -> float:
    """Inches as vector drawing units (Stage::inch)."""
    return value * NATIVE_PER_INCH


def camera_pixel(point: Point) -> Point:
    """The rendered position (column, row from the top) of a stage point in inches."""
    return SIZE / 2 + point[0] * PIXELS_PER_INCH, SIZE / 2 - point[1] * PIXELS_PER_INCH


def rgba_dict(color: Pixel) -> dict[str, int]:
    return dict(zip("rgba", color, strict=True))


def pixel_digest(pixels: list[Any]) -> str:
    return hashlib.sha256(json.dumps(pixels).encode()).hexdigest()


def centroid(pixels: list[Pixel], color: Pixel, box: tuple[int, int, int, int]) -> Point | None:
    """The mean position of the pixels of one colour inside a box (x0, y0, x1, y1), if any."""
    x0, y0, x1, y1 = box
    found = [
        (index % SIZE + 0.5, index // SIZE + 0.5)
        for index, pixel in enumerate(pixels)
        if tuple(pixel) == color and x0 <= index % SIZE < x1 and y0 <= index // SIZE < y1
    ]
    if not found:
        return None
    return sum(x for x, _ in found) / len(found), sum(y for _, y in found) / len(found)


def near(actual: Point | None, expected: Point, tolerance: float) -> bool:
    return actual is not None and all(
        abs(a - b) <= tolerance for a, b in zip(actual, expected, strict=True)
    )


class Session:
    """One worker (raw or through the SDK client) with revisions, receipts and a call log."""

    def __init__(self, journey: Journey, label: str) -> None:
        self.journey = journey
        self.label = label
        self.revisions: dict[str, str] = {}
        self.operations = 0
        self.worker = Worker(
            journey.executable,
            journey.workspace,
            journey.inputs,
            journey.output / f"{label}.stderr.log",
        )
        journey.session = self

    def call(self, method: str, params: dict[str, Any]) -> dict[str, Any]:
        """Send one call and record its toolset under the running step."""
        self.journey.record_call(method)
        return self.worker.call(method, params)

    def read(self, method: str, params: dict[str, Any]) -> dict[str, Any]:
        """Require a successful result."""
        response = self.call(method, params)
        require("error" not in response, f"{method} failed: {response.get('error')}")
        result = response["result"]
        require(isinstance(result, dict), f"{method} returned a nonobject result")
        return result

    def params(self, document: str | None, params: dict[str, Any]) -> dict[str, Any]:
        """Attach a unique receipt and the document's current revision."""
        self.operations += 1
        result = {**params, "operation_id": f"w6-journey-{self.label}-{self.operations}"}
        if document is not None:
            result.update(document_id=document, expected_revision=self.revisions[document])
        return result

    def write(self, method: str, document: str | None, **params: Any) -> dict[str, Any]:
        """Apply a write and keep the revision it returned."""
        result = self.read(method, self.params(document, params))
        if "document_id" in result and isinstance(result.get("revision"), str):
            self.revisions[result["document_id"]] = result["revision"]
        return result

    def refuse(self, method: str, document: str, code: str, **params: Any) -> dict[str, Any]:
        """Require a structured refusal with `code` that leaves the revision as it was."""
        before = self.revisions[document]
        response = self.call(method, self.params(document, params))
        if "error" not in response:
            self.revisions[document] = response["result"].get("revision", before)
        require("error" in response, f"{method} succeeded where {code} was required")
        error = response["error"]
        require(error.get("code") == code, f"{method}: expected {code}, got {error}")
        summary = self.read("scene.summary", {"document_id": document})
        require(summary["revision"] == before, f"{method} refusal moved the revision")
        return error

    def artifact(self, item: dict[str, Any], name: str) -> list[Pixel]:
        """Read a PNG artifact, check its receipt and keep it under previews/."""
        result = self.read("artifact.read", {"artifact_id": item["artifact_id"]})
        data = base64.b64decode(result["image"]["data"], validate=True)
        require(hashlib.sha256(data).hexdigest() == item["sha256"], "artifact checksum differs")
        width, height, pixels = decode_png(data)
        require((width, height) == (SIZE, SIZE), f"artifact {name} is {width}x{height}")
        (self.journey.output / "previews" / f"{name}.png").write_bytes(data)
        return pixels

    def close(self) -> None:
        """Stop the worker and require a clean exit."""
        if self.journey.session is self:
            self.journey.session = None
        self.worker.close()
        code = self.worker.process.returncode
        require(code == 0, f"{self.label} exited with {code}; see {self.label}.stderr.log")

    def dry_run(self, method: str, document: str, **params: Any) -> dict[str, Any]:
        """A dry run of a write: it returns its plan and keeps the revision."""
        before = self.revisions[document]
        result = self.read(method, self.params(document, {**params, "dry_run": True}))
        require(result.get("revision", before) == before, f"{method} dry run moved the revision")
        return result

    def pinned(self, method: str, document: str, **params: Any) -> dict[str, Any]:
        """A read pinned to the document's current revision."""
        return self.read(
            method,
            {"document_id": document, "expected_revision": self.revisions[document], **params},
        )

    def wait(self, job: str, deadline: float = 300) -> dict[str, Any]:
        """Poll a job to a terminal state."""
        stop = time.monotonic() + deadline
        while time.monotonic() < stop:
            status = self.read("job.status", {"job_id": job})
            if status["status"] in {"completed", "failed", "canceled", "deadline_exceeded"}:
                return status
            time.sleep(0.1)
        raise JourneyError(f"Job {job} did not end within {deadline} s")

    def exposure(self) -> tuple[list[str], int] | None:
        """The SDK session's enabled toolsets and exposed tool count; None for the raw worker."""
        if self.journey.mode != "sdk":
            return None
        listed = self.read("toolsets.list", {})
        enabled = sorted(row["name"] for row in listed["toolsets"] if row["enabled"])
        return enabled, listed["exposed_tool_count"]


class Journey:
    """The run of one mode: its folders, sessions, steps, facts and report."""

    def __init__(self, arguments: argparse.Namespace, mode: str) -> None:
        self.mode = mode
        self.output = arguments.output / mode
        for name in ("workspace", "inputs", "previews", "batch"):
            (self.output / name).mkdir(parents=True)
        self.workspace = self.output / "workspace"
        self.inputs = self.output / "inputs"
        self.native = arguments.executable
        if mode == "sdk":
            os.environ["GROUNDZERO_NATIVE_EXECUTABLE"] = str(arguments.executable)
            os.environ["PATH"] = f"{arguments.node.parent}:{os.environ['PATH']}"
            self.executable = arguments.adapter / "fixtures" / SDK_CLIENT
        else:
            self.executable = arguments.executable
        self.toolset_of = census_toolsets(Path(__file__).resolve().parent)
        self.steps: list[dict[str, Any]] = []
        self.report: dict[str, Any] = {"mode": mode, "status": "running", "steps": self.steps}
        self.facts: dict[str, Any] = {}
        self.failures: list[str] = []
        self.recording: dict[str, Any] | None = None
        self.session: Session | None = None

    def record_call(self, method: str) -> None:
        """Count a call and its toolset under the running step."""
        if self.recording is None:
            return
        self.recording["calls"] += 1
        self.recording["toolsets"].add(self.toolset_of.get(method, "adapter"))
        self.recording["methods"].add(method)

    def _check_exposure(self, record: dict[str, Any]) -> None:
        """Record the SDK session's enabled toolsets and exposed tools; require them bounded."""
        exposure = self.session.exposure() if self.session else None
        if exposure is None:
            return
        enabled, exposed = exposure
        record["enabled_toolsets"], record["exposed_tools"] = enabled, exposed
        every = set(self.toolset_of.values())
        # The starter view lists animation.set_keys without its toolset (toolsets.ts).
        needed = {
            self.toolset_of.get(method, "adapter")
            for method in record["methods"]
            if not (method in STARTER_OUTSIDE_CORE and "starter" in enabled)
        }
        missing = needed - set(enabled) - {"core", "adapter"}
        require(not missing, f"{record['step']}: toolsets {sorted(missing)} are not enabled")
        require(not every <= set(enabled), f"{record['step']}: the session enabled every toolset")
        require(exposed <= MAX_EXPOSED_TOOLS, f"{record['step']}: {exposed} tools exposed")

    @contextmanager
    def step(self, name: str) -> Generator[dict[str, Any]]:
        """Record one step: its calls, toolsets, proofs and the SDK session's exposure."""
        record: dict[str, Any] = {
            "step": name,
            "calls": 0,
            "toolsets": set(),
            "methods": set(),
            "proved": [],
        }
        self.steps.append(record)
        self.recording = record
        started = time.monotonic()
        try:
            yield record
        finally:
            record["seconds"] = round(time.monotonic() - started, 2)
            self.recording = None
            record["toolsets"] = sorted(record["toolsets"] - {"adapter"})
            record["methods"] = sorted(record["methods"])
        self._check_exposure(record)

    def independent(self, name: str, action: Callable[[], list[str]]) -> bool:
        """Run a step the later steps do not need: a failure is recorded and the journey goes on.

        Returns:
            Whether the step passed.
        """
        try:
            with self.step(name) as record:
                record["proved"] += action()
        except Exception as error:
            message = f"{type(error).__name__}: {error}"
            self.recording = None
            self.steps[-1]["failed"] = message
            self.failures.append(f"{name}: {message}")
            return False
        return True
