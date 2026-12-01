"""Qualify live MCP edits through two SDK clients attached to the normal editor."""

from __future__ import annotations

import argparse
import copy
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import traceback
from contextlib import nullcontext
from pathlib import Path
from typing import Any

from mcp_cpu_load import cpu_load
from mcp_live_drawing_oracle import DRAWING_TOOLS
from mcp_live_drawing_oracle import verify_fixture as verify_drawings
from mcp_live_sheet_oracle import SHEET_TOOLS, verify_fixture
from mcp_png import write_fixture
from mcp_slowdown import describe, idle_reference, run_slowdown, summarize
from run_harness_tests import annotation
from run_native_ui_test import isolated_fixture, run_captured_process


def stage_fixture(
    arguments: argparse.Namespace, directory: Path, session: Path, root: Path
) -> Path:
    """Prepare fixed test paths inside an admitted disposable native profile.

    Args:
        arguments: Explicit native application, Node, adapter, and SDK fixture paths.
        directory: Isolated native UI profile owned by this runner.
        session: A new grant path inside a private temporary directory.
        root: The one folder the editor grants to the live file tools, with a two-frame
            8-bit PNG sequence under src/ for the live import.

    Returns:
        The directory holding the fixture configuration and retained evidence.
    """
    fixture = directory / "mcp-live"
    fixture.mkdir()
    settings = {
        "node": str(arguments.node),
        "client": str(arguments.client),
        "adapter": str(arguments.adapter),
        "session": str(session),
        "root": str(root),
    }
    (root / "src").mkdir()
    for frame in (1, 2):
        write_fixture(root / "src" / f"seq.{frame:04d}.png", size=8)
    (fixture / "config.json").write_text(json.dumps(settings) + "\n", encoding="utf-8")
    return fixture


def file_sha256(path: Path) -> str:
    """Return the SHA-256 of one file, read in bounded chunks.

    Args:
        path: The file to hash.

    Returns:
        The lowercase hexadecimal digest.
    """
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


MH_MAGIC_64 = 0xFEEDFACF
LC_SEGMENT_64 = 0x19
LC_CODE_SIGNATURE = 0x1D


def _word(data: bytes, offset: int) -> int:
    """A little-endian 32-bit word of the file, or 0 past its end."""
    if offset < 0 or offset + 4 > len(data):
        return 0
    return int.from_bytes(data[offset : offset + 4], "little")


def _load_commands(data: bytes) -> tuple[list[tuple[int, int, int]], int] | None:
    """The (offset, kind, length) of each load command of a thin 64-bit Mach-O image and where
    the commands end; None for any other file or a malformed command."""
    if len(data) < 32 or _word(data, 0) != MH_MAGIC_64:
        return None
    command, end = 32, 32 + _word(data, 20)
    if end > len(data):
        return None
    commands = []
    for _ in range(_word(data, 16)):
        if command + 8 > end:
            break
        kind, length = _word(data, command), _word(data, command + 4)
        if length < 8 or command + length > end:
            return None
        commands.append((command, kind, length))
        command += length
    return commands, end


def _signature_range(data: bytes) -> tuple[int, list[tuple[int, int]]] | None:
    """Where a signed thin 64-bit Mach-O image's signature starts, and the header fields that
    change with it, as automation_build_identity.cpp reads them; None for any other file."""
    loaded = _load_commands(data)
    if loaded is None:
        return None
    commands, end = loaded
    begin, zeroed, found = 0, [], False
    for command, kind, length in commands:
        if kind == LC_CODE_SIGNATURE and length >= 16:
            begin, found = _word(data, command + 8), True
            zeroed.append((command + 8, 8))
        elif (
            kind == LC_SEGMENT_64
            and length >= 72
            and data[command + 8 : command + 19] == (b"__LINKEDIT\0")
        ):
            zeroed += [(command + 32, 8), (command + 48, 8)]
    if not found or not end <= begin <= len(data):
        return None
    return begin, zeroed


def identity_sha256(path: Path) -> str:
    """Return the SHA-256 the build identity records for one file.

    A signed thin 64-bit Mach-O image is hashed up to its code signature, with the signature's
    offset and size and the __LINKEDIT sizes taken as zero: the release signs the bundle after
    the identity is recorded. Every other file is hashed whole.

    Args:
        path: The file to hash.

    Returns:
        The lowercase hexadecimal digest.
    """
    data = path.read_bytes()
    # Only the macOS build leaves the signature out (Q_OS_MACOS in the source).
    signed = _signature_range(data) if sys.platform == "darwin" else None
    if signed is None:
        return hashlib.sha256(data).hexdigest()
    begin, zeroed = signed
    image = bytearray(data[:begin])
    for offset, length in zeroed:
        image[offset : offset + length] = bytes(length)
    return hashlib.sha256(image).hexdigest()


def build_manifest(executable: Path) -> dict[str, Any]:
    """Ask the application for the files its build identity covers.

    Args:
        executable: The application's main executable.

    Returns:
        The manifest: build_digest and the covered files with their paths.
    """
    result = subprocess.run(
        [str(executable), "--automation-build-manifest"],
        stdin=subprocess.DEVNULL,
        capture_output=True,
        timeout=60,
        check=True,
    )
    return json.loads(result.stdout.decode("utf-8"))


def verified_build_digest(executable: Path) -> str:
    """Return the application's build_digest after recomputing it over the files it names.

    Args:
        executable: The application's main executable.

    Returns:
        The build_digest, equal to this runner's SHA-256 of the manifest lines.
    """
    manifest = build_manifest(executable)
    files = manifest["files"]
    if not files or files[0]["name"] != "executable":
        raise AssertionError("The build manifest does not start with the executable")
    if Path(files[0]["path"]).resolve() != executable.resolve():
        raise AssertionError("The build manifest names another executable")
    lines = "".join(f"{entry['name']}\t{identity_sha256(Path(entry['path']))}\n" for entry in files)
    digest = hashlib.sha256(lines.encode("utf-8")).hexdigest()
    if digest != manifest["build_digest"]:
        raise AssertionError("The build manifest's digest does not match its files")
    return digest


def validate_build(fixture: Path, sdk: dict[str, Any], executable: Path) -> str:
    """Require the hello and live.capabilities to name the build this run started.

    Args:
        fixture: The retained evidence directory from the completed app process.
        sdk: Evidence written by the official SDK journey process.
        executable: The native application the runner launched.

    Returns:
        The build identity's build_digest that both handshake records carried.
    """
    expected = verified_build_digest(executable)
    security = json.loads((fixture / "security-boundaries.json").read_text(encoding="utf-8"))
    for label, build in (
        ("connector hello", security.get("hello_build")),
        ("live.capabilities", sdk.get("capabilities_build")),
    ):
        if not isinstance(build, dict) or build.get("build_digest") != expected:
            raise AssertionError(f"The {label} build is not the launched build's identity")
    return expected


def validate_evidence(fixture: Path, report: dict[str, Any], executable: Path) -> None:
    """Require independent SDK and native completion records from the same run.

    Args:
        fixture: The retained evidence directory from the completed app process.
        report: Runner result receiving validated completion counts.
        executable: The native application the runner launched.
    """
    sdk = json.loads((fixture / "sdk.json").read_text(encoding="utf-8"))
    native = json.loads((fixture / "native.json").read_text(encoding="utf-8"))
    if sdk.get("status") != "passed" or native.get("status") != "passed":
        raise AssertionError("Live SDK and independent native observations must both pass")
    report["build_digest"] = validate_build(fixture, sdk, executable)
    validate_clients(sdk)
    validate_catalog(sdk)
    validate_phases(native)
    validate_handoff(sdk, native)
    if native.get("sdk_exit_code") != 0 or native.get("sdk_exit_status") != "normal":
        raise AssertionError("The SDK fixture did not exit normally")
    if native.get("service_running") is not False:
        raise AssertionError("The live automation grant was not revoked before completion")
    if native.get("active_shutdown") is not True:
        raise AssertionError("The native application did not exit with an active live grant")
    report["sdk_calls"] = sdk["calls"]
    report["native_phases"] = native["phases"]


# The live core's own tools: reads, receipts, history and session steps.
CORE_TOOLS = {
    "live.capabilities",
    "live.status",
    "live.inspect",
    "live.receipt",
    "live.history.undo",
    "live.history.redo",
    "live.session.get",
    "live.session.set",
}
FX_TOOLS: tuple[str, ...] = (
    "live.fx.parameter.set",
    "live.fx.parameter.set_key",
    "live.fx.connect",
    "live.fx.disconnect",
    "live.fx.terminal.set",
    "live.fx.create",
    "live.fx.delete",
    "live.fx.output.select",
    "live.fx.link.remove",
)
INTAKE_TOOLS: tuple[str, ...] = ("live.level.settings.set", "live.intake.import")
# The recovery tools add no undo entry; the journey's editor has recovery mode off, so its retry
# is refused by name (unsupported_target) and the status read succeeds.
RECOVERY_TOOLS: tuple[str, ...] = ("live.recovery.status", "live.recovery.retry")
REFUSED_RECOVERY_TOOL = "live.recovery.retry"
# Advertised edits with no oracle case that compares the live tool, the editor's own command and
# the detached tool by saved scene, each with its reason.
BY_HAND_EXCEPTIONS: dict[str, str] = {
    # The stage tree's next group id is a native counter that no undo and no new scene rewinds,
    # so the editor's Group run after the live one saves the next id. The oracle compares the
    # live and detached scenes; tests/mcp_live_objects_test.cpp (oneEntryAndThreeWays, case
    # objects-group) compares the live and editor group stacks relative to their first id.
    "live.object.group": "native group id counter; routes compared by relative group stacks",
    # The editor's commands for these drawing edits run only through a tool on a viewer (the
    # vector Brush, the Fill tool) or a widget (the Style Editor's private undo), or do not exist
    # (no editor command writes given pixel values). The oracle compares the live and detached
    # drawings; the Brush tool and the builder brush.stroke runs are one code path, proven equal
    # by tnztools' brushstroke_test (each builder alone against the tool, 101 cases).
    "live.brush.stroke": "editor route is the Brush tool on a viewer; builder = tool by test",
    "live.vector.fill": "editor route is the Fill tool on a viewer; live and detached compared",
    "live.raster.patch": "no editor command writes given pixels; live and detached compared",
    "live.palette.update_style": "Style Editor undo is private; live and detached compared",
}
# The drawing edits the editor has its own command for, each with the oracle case of the live
# fixture (tests/mcp_live_drawing_test.cpp, threeWayCases) in which the live tool, the person's
# command and the detached tool leave the same drawing.
EDITOR_ROUTE_CASES: dict[str, str] = {
    "live.vector.group.create": "group-create",
    "live.vector.group.remove": "group-remove",
    "live.vector.order.move": "order-move",
}
# The document tools an editor lists with a granted folder (R-F1), as the journey's editor
# does: an open, a save and a digest add no undo entry (R-O6), so there is nothing to undo.
DOCUMENT_TOOLS = {"live.document.open", "live.document.save", "live.document.hash"}


def require_by_hand_cases(tools: tuple[str, ...], cases: list[dict[str, Any]]) -> dict[str, int]:
    """Require, for every live edit, a case whose live, editor and detached scenes are equal.

    Args:
        tools: The advertised live edits of one oracle.
        cases: The oracle's results: the detached tool name and one digest per route.

    Returns:
        The number of such three-way cases per tool.
    """
    counts = dict.fromkeys(tools, 0)
    for case in cases:
        digests = case.get("digests", {})
        tool = f"live.{case.get('tool')}"
        if tool in counts and set(digests) == {"live", "editor", "detached"}:
            counts[tool] += len(set(digests.values())) == 1
    missing = sorted(tool for tool in tools if not counts[tool] and tool not in BY_HAND_EXCEPTIONS)
    if missing:
        raise AssertionError(f"No live, by-hand and detached case for {missing}")
    stale = sorted(tool for tool in tools if counts[tool] and tool in BY_HAND_EXCEPTIONS)
    if stale:
        raise AssertionError(f"Listed as a by-hand exception but proven: {stale}")
    return counts


def require_editor_route_cases(cases: list[dict[str, Any]]) -> None:
    """Require each drawing edit with an editor command to have its own equal three-way case.

    Args:
        cases: The drawing oracle's results: case name, detached tool name and one digest per
            route.
    """
    proven = {
        (f"live.{case.get('tool')}", case.get("case"))
        for case in cases
        if set(case.get("digests", {})) == {"live", "editor", "detached"}
        and len(set(case["digests"].values())) == 1
    }
    missing = sorted(
        tool for tool, name in EDITOR_ROUTE_CASES.items() if (tool, name) not in proven
    )
    if missing:
        raise AssertionError(f"No equal live, editor and detached case of its own for {missing}")


def validate_clients(sdk: dict[str, Any]) -> None:
    """Require actual client closure and the lifecycle and ownership observations.

    Args:
        sdk: Evidence written by the official SDK journey process.
    """
    if sdk.get("clients") != 6 or sdk.get("clients_closed") != 6:
        raise AssertionError("All six sequential SDK clients must close their transports")
    if sdk.get("concurrent_clients") != 2:
        raise AssertionError("The live service must be exercised by two concurrent SDK clients")
    for key in (
        "active_shutdown_observed",
        "stop_during_commit_observed",
        "concurrent_connections_observed",
        "queued_beside_person_observed",
    ):
        if sdk.get(key) is not True:
            raise AssertionError(f"The SDK journey did not observe {key}")
    if not sdk.get("core_toolset_refusals"):
        raise AssertionError("No --toolsets core client was refused the tools outside core")


def _refusal(result: dict[str, Any]) -> dict[str, Any]:
    """The refusal a tool result carries, or empty: a success may hold an `error` field (the
    recovery status names the last copy's error, null when there is none)."""
    error = result.get("error")
    return error if isinstance(error, dict) else {}


def validate_catalog(sdk: dict[str, Any]) -> None:
    """Require the advertised catalog to be exactly the qualified edits, each one exercised.

    Args:
        sdk: Evidence written by the official SDK journey process.
    """
    expected = {
        *CORE_TOOLS,
        *FX_TOOLS,
        *SHEET_TOOLS,
        *INTAKE_TOOLS,
        *DRAWING_TOOLS,
        *DOCUMENT_TOOLS,
        *RECOVERY_TOOLS,
    }
    if set(sdk.get("catalog", [])) != expected:
        raise AssertionError("The editor must advertise the exact live catalog")
    succeeded = {call["tool"] for call in sdk["calls"] if not _refusal(call["result"])}
    if succeeded - {"live.attach"} != expected - {REFUSED_RECOVERY_TOOL}:
        raise AssertionError("The SDK journey must exercise the exact live catalog")
    refused = [
        call
        for call in sdk["calls"]
        if call["tool"] == REFUSED_RECOVERY_TOOL
        and _refusal(call["result"]).get("code") == "unsupported_target"
    ]
    if not refused:
        raise AssertionError("The SDK journey must see live.recovery.retry refused by name")
    # W4 exit: every advertised domain edit is applied, then undone and redone by the agent
    # with the document compared before and after.
    unproven = expected - CORE_TOOLS - DOCUMENT_TOOLS - set(RECOVERY_TOOLS)
    unproven -= set(sdk.get("round_trips", []))
    if unproven:
        raise AssertionError(f"No agent undo and redo round trip for {sorted(unproven)}")


def validate_phases(native: dict[str, Any]) -> None:
    """Require native evidence for the fixed lifecycle and ownership transitions.

    Args:
        native: Independent native controller observations from the same GUI process.
    """
    phases = {entry["phase"] for entry in native["phases"]}
    expected = {
        "human-undo",
        "human-redo",
        "human-stage-edit",
        "history-reset",
        "history-trim",
        "person-frame",
        "peg-reinsert",
        "fx-reinsert",
        "fx-output-and-linked-pair",
        "fx-suppressed-edit",
        "fx-parameter-replace",
        "camera-size-edit",
        "excluded-artwork-edit",
        "scene-null",
        "scene-replace",
        "scene-reinstate",
        "inspect-mode",
        "edit-mode",
        "modal-open",
        "modal-close",
        "admission-timeout",
        "stop",
        "restart",
        "restart-discover",
        "arm-stop-on-history",
        "shutdown",
        "camera-lock",
        "camera-unlock",
        "curve-lock",
        "curve-unlock",
        "cycle-enable",
        "cycle-disable",
        "nested-loop-open",
        "nested-loop-close",
        "gesture-begin",
        "gesture-end",
        "save-begin",
        "save-end",
        "handoff-open",
        "handoff-artist-edit",
        "handoff-reinspect",
    }
    if not expected.issubset(phases):
        raise AssertionError(f"Missing native journey phases: {sorted(expected - phases)}")
    if native.get("panel") is not True:
        raise AssertionError("The Live Automation panel run did not pass")
    if native.get("stop_during_history") is not True:
        raise AssertionError("Native Stop was not observed inside a committing history callback")


def validate_handoff(sdk: dict[str, Any], native: dict[str, Any]) -> None:
    """Require the J16 handoff in both records: the editor held the package the agent built.

    Args:
        sdk: Evidence written by the official SDK journey process.
        native: Independent native controller observations from the same GUI process.
    """
    handoff = sdk.get("handoff")
    if not isinstance(handoff, dict) or len(str(handoff.get("package_sha256"))) != 64:
        raise AssertionError("The SDK journey recorded no handoff package")
    if not {"scene.create", "animation.set_keys", "scene.save_copy"} <= set(handoff["detached"]):
        raise AssertionError("The handoff package was not built and saved by the detached server")
    seen = {entry["phase"]: entry["handoff"] for entry in native["phases"] if "handoff" in entry}
    opened = seen.get("handoff-open", {})
    if opened.get("scene_sha256") != handoff["package_sha256"] or opened.get("dirty") is not False:
        raise AssertionError("The editor did not hold the unchanged handoff package after the open")
    final = seen.get("handoff-reinspect", {})
    if final.get("camera_x_keys") != handoff["final_keys"]:
        raise AssertionError("The editor does not hold the agent's edit made after the person's")
    if final.get("scene_sha256") != handoff.get("saved_sha256") or final.get("dirty") is not False:
        raise AssertionError("The editor does not hold the scene file the live save wrote")


def confirm_process_group_exit(state: dict[str, Any]) -> None:
    """Verify POSIX descendants exited after the already reaped native parent.

    Args:
        state: The captured runner's original process identity and cleanup witness.
    """
    if os.name == "nt":
        return
    state["safe_to_release"] = False
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        try:
            os.killpg(state["pid"], 0)
        except ProcessLookupError:
            state["safe_to_release"] = True
            return
        time.sleep(0.05)
    raise AssertionError("The native parent exited but its original process group remains")


def drawing_oracle(executable: Path, fixture: Path) -> dict[str, Any]:
    """Compare the live drawing cases the fixture wrote with the detached tools.

    Args:
        executable: The application whose worker applies the detached tools.
        fixture: The retained live fixture folder.

    Returns:
        {"status": "passed", "cases": [...]} or {"status": "failed", "error": ...}.
    """
    try:
        with tempfile.TemporaryDirectory(
            prefix="gzd-", dir=None if os.name == "nt" else "/tmp"
        ) as work:
            cases = verify_drawings(executable, fixture, Path(work).resolve())
            return {"status": "passed", "cases": cases}
    except (AssertionError, OSError, RuntimeError, ValueError) as error:
        return {"status": "failed", "error": str(error)}


def sheet_oracle(executable: Path, fixture: Path) -> dict[str, Any]:
    """Compare the live sheet's three-way cases the fixture wrote, whatever else failed.

    Args:
        executable: The application whose worker applies the detached tools.
        fixture: The retained live fixture folder.

    Returns:
        {"status": "passed", "cases": [...]} or {"status": "failed", "error": ...}.
    """
    try:
        with tempfile.TemporaryDirectory(
            prefix="gzs-", dir=None if os.name == "nt" else "/tmp"
        ) as work:
            # The worker compares canonical paths: /tmp is a link on macOS.
            cases = verify_fixture(executable, fixture, Path(work).resolve())
            return {"status": "passed", "cases": cases}
    except (AssertionError, OSError, RuntimeError, ValueError) as error:
        return {"status": "failed", "error": str(error)}


def qualify(
    arguments: argparse.Namespace,
    report: dict[str, Any],
    session: Path,
    root: Path,
    reference: dict[str, Any] | None = None,
) -> None:
    """Run the fixed asynchronous native suite and retain evidence after cleanup.

    Args:
        arguments: Parsed paths for the real application and official SDK fixture.
        report: Runner result, updated only from observed process evidence.
        session: A new private grant path outside retained evidence.
        root: A new private folder the editor grants to the live file tools.
        reference: The idle calibration of a --load stage; the run's slowdown factors are
            recorded in the report against it, whatever the outcome.
    """
    state: dict[str, Any] = {"safe_to_release": True}
    with isolated_fixture(arguments.stuff, arguments.executable, arguments.windows_mesa, state) as (
        directory,
        environment,
    ):
        fixture = stage_fixture(arguments, directory, session, root)
        environment["GROUNDZERO_NATIVE_UI_SUITE"] = "mcp-live"
        try:
            result = run_captured_process(
                [str(arguments.executable), "--test-native-ui"],
                cwd=directory,
                environment=environment,
                timeout=180,
                runtime_state=state,
            )
            report["native_exit_code"] = result.returncode
            # The three-way cases stand on their own: they are compared even when a later,
            # unrelated native test fails, and the report keeps both outcomes.
            report["sheet_oracle"] = sheet_oracle(arguments.executable, fixture)
            report["drawing_oracle"] = drawing_oracle(arguments.executable, fixture)
            if result.returncode != 0:
                raise AssertionError("Live GUI qualification failed; inspect native-output.txt")
            for oracle in ("sheet_oracle", "drawing_oracle"):
                if report[oracle]["status"] != "passed":
                    raise AssertionError(f"Live {oracle} failed: {report[oracle]}")
            report["by_hand_cases"] = require_by_hand_cases(
                (*SHEET_TOOLS, *INTAKE_TOOLS, *DRAWING_TOOLS),
                report["sheet_oracle"]["cases"] + report["drawing_oracle"]["cases"],
            )
            require_editor_route_cases(report["drawing_oracle"]["cases"])
            confirm_process_group_exit(state)
            validate_evidence(fixture, report, arguments.executable)
        finally:
            (arguments.output / "native-output.txt").write_bytes(state.get("output", b""))
            report["process_tree_stopped"] = state["safe_to_release"]
            if reference is not None:
                report["slowdown"] = run_slowdown(reference, fixture)
            report["native_process_id"] = state.get("pid")
            report["started_at"] = state.get("started_at")
            report["finished_at"] = state.get("finished_at")
            if state["safe_to_release"]:
                shutil.copytree(fixture, arguments.output / "evidence")
    report["status"] = "passed"


def parse_arguments() -> argparse.Namespace:
    """Accept explicit executable paths without discovering tools on PATH.

    Returns:
        Canonical input paths and a newly created output directory.
    """
    parser = argparse.ArgumentParser(description=__doc__)
    inputs = ("executable", "stuff", "node", "adapter", "client")
    for option in (*inputs, "output"):
        parser.add_argument(f"--{option}", type=Path, required=True)
    parser.add_argument("--windows-mesa", type=Path)
    parser.add_argument(
        "--repeat",
        type=int,
        default=1,
        help="run the journey this many times, each in its own folder of the output (M10)",
    )
    parser.add_argument(
        "--load",
        action="store_true",
        help="keep one spinning process per core busy for the whole run (M10)",
    )
    arguments = parser.parse_args()
    if arguments.repeat < 1:
        parser.error("--repeat must be at least 1")
    for name in inputs:
        setattr(arguments, name, getattr(arguments, name).resolve(strict=True))
    arguments.output = arguments.output.resolve()
    if arguments.windows_mesa:
        arguments.windows_mesa = arguments.windows_mesa.resolve(strict=True)
    arguments.output.mkdir(parents=True, exist_ok=False)
    return arguments


def run_once(arguments: argparse.Namespace, reference: dict[str, Any] | None = None) -> int:
    """Run the qualification once and write its report.

    Args:
        arguments: Parsed paths for the real application and official SDK fixture; its
            output folder receives the evidence and report.
        reference: The idle calibration of a --load stage, or None.

    Returns:
        Zero only when the native app and every SDK client complete all checks.
    """
    report: dict[str, Any] = {"status": "failed", "profile": "normal-app-live-mcp"}
    try:
        parent = None if os.name == "nt" else "/tmp"
        with (
            tempfile.TemporaryDirectory(prefix="gzl-", dir=parent) as grant,
            tempfile.TemporaryDirectory(prefix="gzr-", dir=parent) as root,
        ):
            session = Path(grant).resolve() / "session.json"
            qualify(arguments, report, session, Path(root).resolve(), reference)
    except (AssertionError, KeyError, OSError, ValueError, RuntimeError, subprocess.TimeoutExpired):
        report["error"] = traceback.format_exc()
        annotation(
            "Live MCP GUI qualification failed",
            f"{describe(report.get('slowdown'))}\n{report['error']}".lstrip(),
        )
    (arguments.output / "report.json").write_text(
        json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8"
    )
    return 0 if report["status"] == "passed" else 1


def run_series(
    arguments: argparse.Namespace, reference: dict[str, Any] | None
) -> tuple[int, list[dict[str, Any]]]:
    """Run the journey --repeat times, each in its own folder of the output when repeated.

    Args:
        arguments: Parsed paths and counts.
        reference: The idle calibration of a --load stage, or None.

    Returns:
        The number of failed runs and each run's report in run order.
    """
    failures = 0
    reports = []
    for number in range(1, arguments.repeat + 1):
        run = copy.copy(arguments)
        if arguments.repeat > 1:
            run.output = arguments.output / f"run-{number}"
            run.output.mkdir()
        failures += run_once(run, reference) != 0
        reports.append(json.loads((run.output / "report.json").read_text(encoding="utf-8")))
        if reference is not None:
            slowdown = describe(reports[-1].get("slowdown"))
            print(f"run {number}: {reports[-1]['status']}, {slowdown}", flush=True)
    return failures, reports


def main() -> int:
    """Emit retained evidence and CI annotations for every failed qualification.

    Returns:
        Zero only when every run of the native app and its SDK clients completed all checks.
    """
    try:
        arguments = parse_arguments()
    except (OSError, ValueError):
        annotation("Live MCP GUI setup failed", traceback.format_exc())
        return 1
    reference = None
    if arguments.load:
        # Idle: taken before the burners start.
        try:
            reference = idle_reference(arguments.executable)
        except (AssertionError, OSError, ValueError, subprocess.SubprocessError):
            annotation("Live MCP slowdown reference failed", traceback.format_exc())
            return 1
    with cpu_load() if arguments.load else nullcontext():
        failures, reports = run_series(arguments, reference)
    if arguments.repeat > 1:
        summary = summarize(reference, reports)
        (arguments.output / "summary.json").write_text(
            json.dumps(summary, indent=2, sort_keys=True) + "\n", encoding="utf-8"
        )
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
