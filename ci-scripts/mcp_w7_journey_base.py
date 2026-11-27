"""The run, the steps and the acceptance fixture the two W7 journeys share.

`Journey` is the run of one mode (`worker`: the raw native worker; `sdk`: the MCP SDK client and
the adapter): its folders, steps, facts and report. Through the SDK client each step records the
toolsets it called, the toolsets the session had enabled and the number of tools it exposed, and
fails when its session enabled every toolset or exposed more than 256 tools.

`JourneyCase` is the acceptance fixture (`mcp_acceptance.NativeAcceptance`) driven by the journey
instead of by unittest. The journeys call the helpers of the case modules through it, so each
tool is called with the arguments its own acceptance cases use; every call goes through
`mcp_worker.Worker.call`, which brackets it with the shared-file guard
(`mcp_shared_guard.SharedGuard`) for each `--shared-root` and `--output-root` of the launch, in
raw and in SDK mode alike.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import sys
import time
import traceback
from collections.abc import Callable, Generator
from contextlib import contextmanager
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, NoReturn, cast

from mcp_acceptance import NativeAcceptance
from mcp_drawing_journey import (
    INSTALLED_HELP,
    NOT_RUN_INSTALLED,
    JourneyError,
    census_toolsets,
    require,
)
from mcp_png import write_fixture
from mcp_worker import SDK_CLIENT, Worker, fixture_program
from run_harness_tests import annotation

__all__ = ["NOT_RUN_INSTALLED", "JourneyError", "require"]

MODES = ("worker", "sdk", "live")
MAX_EXPOSED_TOOLS = 256
# Starter tools of a toolset other than core (tools/mcp/src/toolsets.ts STARTER_TOOLS).
STARTER_OUTSIDE_CORE = frozenset({"animation.set_keys"})
FAKE_RHUBARB = "mcp_fake_rhubarb"
EXECUTABLE_MODE = 0o755
READABLE_MODE = 0o644
LIBRARY = "library"
DELIVERIES = "deliveries"
# The exit checklist lines the steps prove (MASTER-PLAN section 3, W7 and W8).
JOURNEY_W7 = "W7: Journey W7 (dialogue, panels, lip-sync, retime, movie with sound, collect)"
INTERRUPTED = "W7: interrupted relink, collection and recovery leave originals intact"
SHARED = "W7: shared files change only through declared tools"
JOURNEY_W8 = "W8: Journey W8 (look, particles, SeExpr, cache, LUT, render twice, reopen)"
PROVENANCE = "W8: seeds and FX versions recorded on every render job"
NAMED_FAILURES = "W8: stale caches, expression errors and missing resources end in named errors"
EXCLUDED = "W8: every excluded FX type and 3D feature is listed with its reason"


def file_sha256(path: Path) -> str:
    """The SHA-256 of one file."""
    with path.open("rb") as handle:
        return hashlib.file_digest(handle, "sha256").hexdigest()


def tool_directory(root: Path, name: str) -> Path:
    """The program `name` of a tool directory (`.exe` on Windows)."""
    return root / (name + (".exe" if os.name == "nt" else ""))


@dataclass
class Launch:
    """What a worker of the journey is launched with: every option the journey grants.

    Attributes:
        media_tools: The pinned FFmpeg directory (`--media-tools`), with its digests.
        lipsync_tools: The Rhubarb directory (`--lipsync-tools`), with its digest.
        library: The shared Library root (`--shared-root library=`), granted for writing.
        outputs: Output roots by name (`--output-root NAME=`).
        extra: Further launch arguments.
        pin: Whether the media tools' SHA-256 are given as expected digests.
    """

    media_tools: Path
    lipsync_tools: Path | None = None
    library: Path | None = None
    outputs: dict[str, Path] = field(default_factory=dict)
    extra: tuple[str, ...] = ()
    pin: bool = True

    def arguments(self) -> tuple[str, ...]:
        """The test arguments a `Worker` takes beyond its media tools and shared roots."""
        arguments: list[str] = []
        if self.pin:
            pins = [
                f"ffmpeg={file_sha256(tool_directory(self.media_tools, 'ffmpeg'))}",
                f"ffprobe={file_sha256(tool_directory(self.media_tools, 'ffprobe'))}",
            ]
            arguments += ["--media-tools-sha256", ",".join(pins)]
        if self.lipsync_tools is not None:
            digest = file_sha256(tool_directory(self.lipsync_tools, "rhubarb"))
            arguments += ["--lipsync-tools", str(self.lipsync_tools)]
            arguments += ["--lipsync-tools-sha256", f"rhubarb={digest}"]
        for name, root in self.outputs.items():
            arguments += ["--output-root", f"{name}={root}"]
        return (*arguments, *self.extra)


def private_rhubarb(directory: Path, fake: Path) -> Path:
    """A tool directory of the test-built fake Rhubarb and the small `res/` tree it needs.

    The fake accepts exactly the argument lists the worker builds and refuses any environment but
    the one R-PROG-8 fixes (`tests/mcp_fake_rhubarb.cpp`); `GZ_RHUBARB_DIR` names a real one.
    """
    require(fake.is_file(), f"the fake Rhubarb is not built at {fake}")
    (directory / "res" / "sphinx").mkdir(parents=True)
    program = directory / "rhubarb"
    shutil.copy2(fake, program)
    program.chmod(EXECUTABLE_MODE)
    for relative in ("res/words", "res/sphinx/model"):
        (directory / relative).write_bytes(b"words")
        (directory / relative).chmod(READABLE_MODE)
    return directory


class RecordingWorker:
    """A `Worker` whose every call is counted under the running step."""

    def __init__(self, worker: Worker, journey: Journey) -> None:
        self.worker = worker
        self.journey = journey

    def call(self, method: str, params: dict[str, Any]) -> dict[str, Any]:
        """Send one call, recording its tool under the running step."""
        self.journey.record_call(method)
        return self.worker.call(method, params)

    def __getattr__(self, name: str) -> Any:
        return getattr(self.worker, name)


class JourneyCase(NativeAcceptance):
    """The acceptance fixture, driven by a journey: one worker at a time on a private tree.

    The journey owns the order of the calls; nothing here runs as a test. A helper of a case
    module that would skip is a failure here, never a silent pass.
    """

    def __init__(self, journey: Journey) -> None:
        super().__init__("runTest")
        self.journey = journey
        self.directory = journey.output / "case"
        self.workspace = self.directory / "workspace"
        self.inputs = self.directory / "inputs"
        for folder in (self.workspace, self.inputs):
            folder.mkdir(parents=True)
        self.output = journey.output
        self.executable = journey.executable
        self.media_tools = journey.arguments.media_tools
        self.revisions: dict[str, str] = {}
        self.operations = 0
        self.root_worker = None
        self.fixture = self.inputs / "quadrants.png"
        write_fixture(self.fixture)
        self._worker: RecordingWorker | None = None
        self.guards: list[Any] = []
        self.launch = Launch(media_tools=journey.arguments.media_tools)
        self.generation = 0

    @property
    def installed(self) -> bool:
        """Whether the journey runs on an installed release build (no test options)."""
        return bool(self.journey.arguments.installed)

    @property
    def running(self) -> bool:
        """Whether a worker is running."""
        return self._worker is not None

    @property
    def worker(self) -> Worker:
        """The running worker, wrapped so its calls are recorded."""
        assert self._worker is not None, "no worker is running"
        return cast("Worker", self._worker)

    @worker.setter
    def worker(self, value: Worker | RecordingWorker) -> None:
        recorded = (
            value if isinstance(value, RecordingWorker) else RecordingWorker(value, self.journey)
        )
        self._worker = recorded

    def skipTest(self, reason: Any) -> NoReturn:  # noqa: N802 (unittest's own name)
        """A journey step never skips: say what a case would have skipped."""
        raise JourneyError(f"a step would have been skipped: {reason}")

    def start(self, workspace: Path | None = None) -> None:
        """Stop the running worker and start one with this case's launch options.

        Args:
            workspace: The worker's workspace; the case's own when omitted.
        """
        if self._worker is not None:
            self.stop()
        self.generation += 1
        self.workspace = workspace or self.workspace
        launch = self.launch
        shared = {LIBRARY: launch.library} if launch.library is not None else {}
        self.worker = Worker(
            self.executable,
            self.workspace,
            self.inputs,
            self.directory / f"worker-{self.generation}.stderr.log",
            media_tools=launch.media_tools,
            shared_roots=shared,
            shared_write=(LIBRARY,) if shared else (),
            test_arguments=launch.arguments(),
        )
        self.guards.append(self.worker.guard)

    @contextmanager
    def private(self, launch: Launch) -> Generator[None]:
        """Run with a worker of another launch on a workspace of its own, then restore this one.

        The running worker, its launch, its workspace and its document revisions are kept; the
        private worker's documents are never visible to the caller afterwards.
        """
        held = (self._worker, self.launch, self.workspace, self.revisions)
        self._worker, self.launch, self.revisions = None, launch, {}
        self.generation += 1
        try:
            folder = self.directory / f"private-{self.generation}"
            folder.mkdir()
            self.start(folder)
            yield
        finally:
            if self._worker is not None:
                self.stop()
            self._worker, self.launch, self.workspace, self.revisions = held

    def stop(self) -> None:
        """Close the running worker and require a clean exit."""
        worker, self._worker = self.worker, None
        worker.close()
        code = worker.process.returncode
        require(code == 0, f"the worker exited with {code}; see {worker.log_path}")

    def contained(self) -> bool:
        """Whether this worker contains its helpers (SDK mode on macOS; never a raw worker)."""
        return bool(self.success("runtime.inspect", {})["sandbox"]["helpers_contained"])

    def read(self, method: str, document: str, **params: Any) -> dict[str, Any]:
        """A read pinned to the document's current revision."""
        pinned = {"document_id": document, "expected_revision": self.revisions[document]}
        return self.success(method, {**pinned, **params})

    def exposure(self) -> tuple[list[str], int] | None:
        """The SDK session's enabled toolsets and exposed tool count; None for the raw worker."""
        if not self.through_sdk:
            return None
        listed = self.success("toolsets.list", {})
        enabled = sorted(row["name"] for row in listed["toolsets"] if row["enabled"])
        return enabled, listed["exposed_tool_count"]

    def refuse(self, method: str, document: str, code: str, **params: Any) -> dict[str, Any]:
        """Require a refusal named `code` of a write; the revision stays as it was."""
        before = self.revisions[document]
        error = self.failure(method, self.write_params(document, params))
        self.assertEqual(error["code"], code, error)
        summary = self.success("scene.summary", {"document_id": document})
        self.assertEqual(summary["revision"], before, f"{method} refusal moved the revision")
        return error


class Journey:
    """The run of one mode: its folders, case, steps, facts and report."""

    def __init__(self, arguments: argparse.Namespace, mode: str, name: str) -> None:
        self.mode = mode
        self.name = name
        self.arguments = arguments
        self.output = arguments.output / mode
        self.output.mkdir(parents=True)
        self.native = arguments.executable
        if mode == "sdk":
            os.environ["GROUNDZERO_NATIVE_EXECUTABLE"] = str(arguments.executable)
            os.environ["PATH"] = f"{arguments.node.parent}:{os.environ['PATH']}"
            self.executable = arguments.adapter / "fixtures" / SDK_CLIENT
        else:
            self.executable = arguments.executable
        self.toolset_of = census_toolsets(Path(__file__).resolve().parent)
        self.steps: list[dict[str, Any]] = []
        self.report: dict[str, Any] = {
            "journey": name,
            "mode": mode,
            "status": "running",
            "steps": self.steps,
        }
        self.facts: dict[str, Any] = {}
        self.failures: list[str] = []
        self.recording: dict[str, Any] | None = None
        self.case = JourneyCase(self)

    def record_call(self, method: str) -> None:
        """Count a call and its toolset under the running step."""
        if self.recording is None:
            return
        self.recording["calls"] += 1
        self.recording["toolsets"].add(self.toolset_of.get(method, "adapter"))
        self.recording["methods"].add(method)

    def _check_exposure(self, record: dict[str, Any]) -> None:
        """Record the SDK session's enabled toolsets and exposed tools; require them bounded."""
        exposure = self.case.exposure() if self.case.running else None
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
    def step(self, name: str, checklist: str = "") -> Generator[dict[str, Any]]:
        """Record one step: its calls, toolsets, proofs and the SDK session's exposure.

        Args:
            name: The step's name in the report.
            checklist: The exit checklist line the step proves (`records/w7-exit-journey.md`).
        """
        record: dict[str, Any] = {
            "step": name,
            "checklist": checklist,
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

    def independent(self, name: str, action: Callable[[], list[str]], checklist: str = "") -> bool:
        """Run a step the later steps do not need: a failure is recorded and the journey goes on.

        Returns:
            Whether the step passed.
        """
        try:
            with self.step(name, checklist) as record:
                record["proved"] += action()
        except Exception as error:  # noqa: BLE001 (any failure of a step is its record)
            message = f"{type(error).__name__}: {error}"
            self.recording = None
            self.steps[-1]["failed"] = message
            self.failures.append(f"{name}: {message}")
            return False
        return True


def parse_arguments(description: str) -> argparse.Namespace:
    """The command line both W7 journeys take."""
    parser = argparse.ArgumentParser(description=description)
    for option in ("executable", "node", "adapter", "output", "media-tools"):
        parser.add_argument(f"--{option}", type=Path, required=True)
    parser.add_argument("--fake-rhubarb", type=Path)
    parser.add_argument("--repository", type=Path)
    parser.add_argument("--modes", default=",".join(MODES))
    parser.add_argument("--installed", action="store_true", help=INSTALLED_HELP)
    arguments = parser.parse_args()
    for option in ("executable", "node", "adapter", "media_tools"):
        setattr(arguments, option, getattr(arguments, option).resolve(strict=True))
    arguments.output = arguments.output.resolve()
    arguments.output.mkdir(parents=True, exist_ok=False)
    return arguments


def prepare(journey: Journey) -> None:
    """The private roots, the fake Rhubarb and the launch options of one mode's workers."""
    arguments = journey.arguments
    roots = journey.output / "roots"
    outputs = {}
    for name in ("deliveries", "exports", "collections"):
        (roots / name).mkdir(parents=True)
        outputs[name] = (roots / name).resolve()
    library = roots / LIBRARY
    (library / "templates").mkdir(parents=True)
    fake = arguments.fake_rhubarb or fixture_program(arguments.executable, FAKE_RHUBARB)
    journey.case.launch = Launch(
        media_tools=arguments.media_tools,
        lipsync_tools=private_rhubarb(roots / "rhubarb", fake),
        library=library.resolve(),
        outputs=outputs,
    )
    journey.facts["roots"] = {**outputs, LIBRARY: library.resolve()}


def prepare_plain(journey: Journey) -> None:
    """The launch options of a journey that needs only the media tools."""
    journey.case.launch = Launch(media_tools=journey.arguments.media_tools)


def run_mode(
    arguments: argparse.Namespace,
    mode: str,
    name: str,
    compose: Callable[[Journey], None],
    setup: Callable[[Journey], None],
) -> dict[str, Any]:
    """Run one journey in one detached mode; the report keeps every step and every failure."""
    journey = Journey(arguments, mode, name)
    try:
        setup(journey)
        journey.case.start()
        compose(journey)
    except Exception as error:  # noqa: BLE001 (the report keeps the failure and its traceback)
        message = f"{type(error).__name__}: {error}"
        if journey.steps and "failed" not in journey.steps[-1]:
            journey.steps[-1]["failed"] = message
        journey.failures.append(message)
        journey.report["traceback"] = traceback.format_exc()
    finally:
        try:
            if journey.case.running:
                journey.case.stop()
        except Exception as error:  # noqa: BLE001 (a worker that did not exit cleanly)
            journey.failures.append(f"closing the worker: {error}")
    for failure in journey.failures:
        annotation(f"{name} ({mode})", failure)
    journey.report.update(
        status="failed" if journey.failures else "passed",
        failures=journey.failures,
        facts={key: value for key, value in journey.facts.items() if key in REPORTED_FACTS},
        guard=guard_report(journey.case),
    )
    return journey.report


def guard_report(case: JourneyCase) -> dict[str, Any]:
    """The shared-file guard's coverage over the workers of the run."""
    guards = [guard for guard in case.guards if guard is not None]
    roots = sorted({f"{root.kind}:{root.label}" for guard in guards for root in guard.roots})
    return {
        "workers": len(case.guards),
        "workers_guarded": len(guards),
        "roots": roots,
        "files_hashed": sum(root.hashed for guard in guards for root in guard.roots),
        "overlapped_skipped": sum(guard.skipped for guard in guards),
    }


REPORTED_FACTS = frozenset({"package", "names", "roots", "limits"})


def drive(
    name: str,
    description: str,
    compose: Callable[[Journey], None],
    live: Callable[[argparse.Namespace, dict[str, Any]], dict[str, Any]],
    setup: Callable[[Journey], None],
) -> int:
    """Run the journey in each mode asked for (all three by default); exit 0 only if all passed."""
    arguments = parse_arguments(description)
    modes = [mode for mode in arguments.modes.split(",") if mode]
    require(bool(modes) and set(modes) <= set(MODES), f"unknown modes {modes}")
    # A packaged copy must run on its own libraries: no loader or Qt overrides reach it.
    for key in [key for key in os.environ if key.startswith(("DYLD_", "QT_"))]:
        del os.environ[key]
    executable = arguments.executable
    report: dict[str, Any] = {
        "journey": name,
        "executable": str(executable),
        "executable_sha256": file_sha256(executable),
        "bundled_stuff": (executable.parents[1] / "portablestuff").is_dir()
        or (executable.parents[2] / "portablestuff").is_dir(),
        "modes": {},
    }
    for mode in modes:
        if mode == "live":
            report["modes"][mode] = live(
                arguments, report["modes"].get("worker") or report["modes"].get("sdk", {})
            )
        else:
            report["modes"][mode] = run_mode(arguments, mode, name, compose, setup)
    # A run is judged by the modes it was asked for: all three by default.
    passed = all(item["status"] == "passed" for item in report["modes"].values())
    report["status"] = "passed" if passed else "failed"
    path = arguments.output / "report.json"
    path.write_text(json.dumps(report, indent=2, default=str) + "\n")
    print(json.dumps({"status": report["status"], "report": str(path)}))
    return 0 if passed else 1


def main(
    name: str,
    description: str,
    compose: Callable[[Journey], None],
    live: Callable[[argparse.Namespace, dict[str, Any]], dict[str, Any]],
    setup: Callable[[Journey], None] = prepare,
) -> None:
    """Entry point of a journey script."""
    sys.exit(drive(name, description, compose, live, setup))
