"""Qualify helper containment: the report, the registry and the starts outside the launcher.

The attempts to escape (read outside the staging folder, write outside it, open a socket,
execute a program, signal the parent) are made by the native domain test `AutomationSandboxTests`
through the test-only helper kind `sandbox_probe`; `test_native_domain_regressions` runs it with
the other domain tests. These cases check what a client and the sources can see: the `sandbox`
report of `runtime.inspect`, that every registered helper kind has a policy row, that nothing
starts a process outside the launcher except the one recorded exclusion, that every program
toonzlib starts goes through the launcher hook the worker sets, and that a graphics probe gets a
verdict under the sandbox.
"""

from __future__ import annotations

import os
import re
import subprocess
import sys
from pathlib import Path
from typing import TYPE_CHECKING

from mcp_case import acceptance_case
from mcp_failure_cases import _fault_worker
from mcp_movie_cases import (
    _check_artifact,
    _decoded_colors,
    _fixture,
    _media_directory,
    _movie_artifact,
    _options,
    _probe,
    _start_configured_worker,
)

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

ROOT = Path(__file__).resolve().parents[1]
APP = ROOT / "toonz" / "sources" / "toonz"
LIB = ROOT / "toonz" / "sources" / "toonzlib"
LAUNCHER = APP / "automation_helper_launch.cpp"
# The launcher toonzlib's program starts are handed to.
TOONZLIB_HOOK = APP / "automation_toonzlib_programs.cpp"
KINDS_HEADER = APP / "automation_helper_launch.h"
# The kind only a test build registers.
TEST_ONLY_KINDS = {"sandbox_probe"}
MEDIA_WARMUP_SECONDS = 120

# The starts that stay outside the launcher (contract w7-helper-sandbox D-SB-10), one row each:
# the file, and the text of every process start in it. Removing a row, and its entry in
# `sandboxExclusions()`, is the whole change when its start is routed through `startHelper`.
# The MP4 writer's FFmpeg and the other starts of toonzlib/thirdparty.cpp (D-SB-11, "for W7 only")
# were the second row; they go through the launcher hook (`THIRDPARTY` below).
EXCLUDED_STARTS = {
    "neural_helper": (LIB / "neuralstyle.cpp", {"process.start();": 1, "setProgram(": 1}),
}

# The one place toonzlib starts a program, the programs it starts through it, and the files the
# editor's readers and writers reach FFmpeg through.
THIRDPARTY = LIB / "thirdparty.cpp"
THIRDPARTY_STARTS = {
    "FFmpeg": 2,  # runFFmpeg and the capability query
    "FFprobe": 1,
    "PdfRenderer": 1,
    "Otlut": 1,
    "Rhubarb": 1,
}
FFMPEG_CALLERS = (
    ROOT / "toonz" / "sources" / "image" / "ffmpeg",
    ROOT / "toonz" / "sources" / "sound" / "ffmpeg",
    ROOT / "toonz" / "sources" / "sound" / "mp3",
)

# What starts a process in the worker's automation sources. `.start(` with arguments is the
# QProcess overload that names the program; `setProgram` is the other way.
START_PATTERNS = (
    re.compile(r"\bsetProgram\("),
    re.compile(r"\bstartDetached\("),
    re.compile(r"\bQProcess::execute\("),
    re.compile(r"(?<![:\w.>])(?:popen|posix_spawnp?|execv[pe]?|execl[pe]?|fork|vfork)\("),
    re.compile(r"\b\w*(?:rocess|elper|ffmpeg)\w*(?:\.|->)start\(\s*[^)\s]"),
)
# The files that may start a process, and why.
MAY_START = {
    "automation_helper_launch.cpp": "the launcher: the one start",
    "automation_toonzlib_programs.cpp": "hands toonzlib's starts to the launcher; a refused one "
    "ends as an unstarted process (FailedToStart)",
    "automation_sandbox_macos.cpp": "the trampoline executes the configured program",
    "automation_sandbox_windows.cpp": "the AppContainer start",
}


def registered_kinds() -> dict[str, str]:
    """The helper kinds `HelperKinds` declares: constant name to kind string."""
    text = KINDS_HEADER.read_text()
    return dict(re.findall(r'inline constexpr char (\w+)\[\] = "([^"]+)";', text))


def policy_body() -> str:
    """The launcher's policy rows: the row builders and `registeredPolicies()`."""
    text = LAUNCHER.read_text()
    start = text.index("HelperPolicy selfHelper(")
    return text[start : text.index("[[noreturn]] void refuseLaunch", start)]


def process_starts_in(text: str) -> list[str]:
    """The lines of `text`, comments left out, that start a process."""
    found = []
    for number, line in enumerate(text.splitlines(), start=1):
        code = line.split("//", 1)[0]
        if any(pattern.search(code) for pattern in START_PATTERNS):
            found.append(f"{number}: {line.strip()}")
    return found


def starts_outside_the_launcher() -> list[str]:
    """Every process start in the automation sources that is not one of MAY_START."""
    found = []
    for path in sorted(APP.glob("automation_*.cpp")):
        if path.name not in MAY_START:
            found += [f"{path.name}:{line}" for line in process_starts_in(path.read_text())]
    return found


@acceptance_case
def sandbox_report_names_the_contained_kinds(case: NativeAcceptance) -> None:
    """`runtime.inspect` reports how helpers are contained on this platform.

    On macOS the mode is `profile`, helpers are enforced and every registered kind is listed;
    elsewhere the mode is `none` and no kind is. The recorded exclusions are listed by name and
    equal the pinned starts of this file.
    """
    report = case.success("runtime.inspect", {})["sandbox"]
    mode = {"darwin": "profile", "win32": "app_container"}.get(sys.platform, "none")
    case.assertEqual(report["mode"], mode, report)
    case.assertIs(report["enforced"], mode != "none", report)
    if mode != "none":
        # A direct worker on macOS and Linux has no supervisor, so it does not contain its
        # helpers; the adapter's worker does, and on Windows every worker owns its job.
        supervised = Path(str(case.executable)).suffix == ".mjs" or sys.platform == "win32"
        case.assertIs(report["helpers_contained"], supervised, report)
    registered = set(registered_kinds().values())
    # A Windows container cannot reach the input roots the scene host reads.
    uncontained = {"scene_host"} if mode == "app_container" else set()
    listed = set(report["contained_kinds"])
    case.assertEqual(len(listed), len(report["contained_kinds"]), "A kind is listed twice")
    if mode != "none":
        case.assertTrue(registered - TEST_ONLY_KINDS - uncontained <= listed, report)
        case.assertTrue(listed <= registered - uncontained, report)
    else:
        case.assertEqual(listed, set(), report)
    excluded = set(EXCLUDED_STARTS) | ({"scene_host_windows"} if uncontained else set())
    case.assertEqual(sorted(report["excluded"]), sorted(excluded), report)


@acceptance_case
def sandbox_every_registered_kind_has_a_policy(case: NativeAcceptance) -> None:
    """A helper kind that `HelperKinds` declares and the registry does not list fails here.

    The domain test `AutomationHelperLaunchTests` checks the registry itself; this reads the
    sources so a lane that adds a kind without a policy row (and so without a sandbox profile,
    which is derived from the row) is named before its start is ever reached.
    """
    body = policy_body()
    kinds = registered_kinds()
    case.assertTrue(kinds, "No helper kind was found in the launcher header")
    missing = [name for name in kinds if not re.search(rf"\b{name}\b", body)]
    case.assertEqual(missing, [], f"Helper kinds without a policy row: {missing}")
    # Every row's reads are categories the profile builder knows.
    known = {
        "application",
        "staging",
        "input_roots",
        "media_tools",
        "lipsync_tools",
        "named_files",
        "named_directories",
    }
    categories = set(re.findall(r'"(\w+)"', (APP / "automation_sandbox_macos.cpp").read_text()))
    case.assertTrue(known <= categories, "The macOS profile builder lacks a read category")


@acceptance_case
def sandbox_nothing_starts_a_process_outside_the_launcher(case: NativeAcceptance) -> None:
    """Only the launcher starts a helper; the recorded exclusion is pinned to its lines.

    A process start in an `automation_*.cpp` file other than the launcher, the trampoline and
    the Windows container start fails this case. The Neural helper starts in toonzlib; its exact
    start counts are pinned, so a new start, or a routed one, forces a new decision (contract
    w7-helper-sandbox D-SB-10).
    """
    case.assertEqual(starts_outside_the_launcher(), [])
    for name, (path, pins) in EXCLUDED_STARTS.items():
        text = path.read_text()
        for needle, count in pins.items():
            case.assertEqual(
                text.count(needle), count, f"{name}: {needle!r} in {path.name} changed"
            )
        case.assertNotIn("startHelper", text, f"{name} is routed: remove its exclusion row")


def function_body(text: str, signature: str) -> str:
    """The text of the function that starts with `signature`, up to its closing brace."""
    start = text.index(signature)
    depth = 0
    for position in range(text.index("{", start), len(text)):
        depth += {"{": 1, "}": -1}.get(text[position], 0)
        if depth == 0:
            return text[start : position + 1]
    raise AssertionError(f"{signature} has no closing brace")


@acceptance_case
def sandbox_toonzlib_programs_start_through_the_launcher_hook(case: NativeAcceptance) -> None:
    """Every program toonzlib starts goes through one function and the worker's launcher (W7P-1).

    D-SB-11 left the MP4 writer's FFmpeg and the other starts of `toonzlib/thirdparty.cpp`
    outside the launcher "for W7 only". `startProgram` is now the one place that file starts a
    process, and it hands the start to the launcher `ThirdParty::setProgramLauncher` holds; the
    worker sets it during `initializeNative`. Nothing in the writers, readers and decoders that
    use FFmpeg starts a process itself, and the `native:ffmpeg` and `native:ffprobe` kinds are
    the policy rows those starts run under.
    """
    text = THIRDPARTY.read_text()
    case.assertEqual(text.count("process.start("), 1, "thirdparty.cpp starts a process twice")
    body = function_body(text, "void startProgram(")
    case.assertIn("process.start(executable, arguments)", body)
    case.assertLess(body.index("if (!launcher)"), body.index("launcher(process, start)"), body)
    for program, count in THIRDPARTY_STARTS.items():
        case.assertEqual(
            text.count(f"startProgram(process, Program::{program}"),
            count,
            f"the starts of {program} in thirdparty.cpp changed",
        )
    case.assertEqual(
        process_starts_in(text.replace(body, "")), [], "thirdparty.cpp starts a process"
    )
    callers = [path for directory in FFMPEG_CALLERS for path in sorted(directory.glob("*.cpp"))]
    case.assertTrue(callers, "No FFmpeg caller was found")
    for path in callers:
        case.assertEqual(process_starts_in(path.read_text()), [], f"{path.name} starts a process")
    case.assertIn("routeToonzlibProgramsThroughLauncher();", (APP / "automation.cpp").read_text())
    hook = function_body(TOONZLIB_HOOK.read_text(), "void launchToonzlibProgram(")
    case.assertIn("startHelper(process, nativeLaunch(start))", hook)


@acceptance_case
def sandbox_native_writer_ffmpeg_runs_under_the_launcher(case: NativeAcceptance) -> None:
    """A movie renders with its FFmpeg started through the launcher hook (W7P-1, W7S-2).

    The writer's FFmpeg reads the frames the worker rendered and writes the render's destination
    folder, which is why its policy kind names write directories. A worker with the real media
    tools no longer lists `mp4_writer_ffmpeg` among its exclusions, reports `native:ffmpeg` and
    `native:ffprobe` as contained where the platform enforces, renders a movie that an
    independent ffprobe and ffmpeg read back as the frames it was given, and writes no refusal
    of a program start to its log.
    """
    _start_configured_worker(case, _media_directory(case))
    # The first start of the media programs through the launcher took 12 to 19 s on a loaded
    # machine, over the 30 s of a call that also renders; it is done here, before the render.
    with case.worker.patient(MEDIA_WARMUP_SECONDS):
        report = case.success("runtime.inspect", {"probes": ["media"]})["sandbox"]
    case.assertNotIn("mp4_writer_ffmpeg", report["excluded"], report)
    if report["enforced"]:
        case.assertIn("native:ffmpeg", report["contained_kinds"], report)
        case.assertIn("native:ffprobe", report["contained_kinds"], report)
    document, _effect = _fixture(case)
    artifact = _movie_artifact(case, case.mutate("render.submit", document, **_options()))
    path = _check_artifact(case, artifact)
    _probe(case, path, artifact)
    _decoded_colors(case, path)
    log = case.worker.log_path.read_text(encoding="utf-8", errors="replace")
    case.assertNotIn("automation-programs:", log)


@acceptance_case
def sandbox_graphics_probe_gets_a_verdict_under_the_sandbox(case: NativeAcceptance) -> None:
    """The graphics probe helper starts under its profile and reports; it never fails closed.

    A sandbox that does not apply ends the helper with `sandbox_failed`; any other verdict
    (a context, or an honest `no_context`) shows the profile admitted the helper. Endings, when
    a run did not end cleanly, carry how it ended.
    """
    graphics = case.success("runtime.inspect", {"probes": ["graphics"]})["graphics"]
    probe = graphics["probe"]
    case.assertIsNotNone(probe, graphics)
    case.assertNotEqual(probe["result"], "sandbox_failed", probe)
    for ending in probe["endings"]:
        case.assertIn(
            ending["how"],
            {
                "exited",
                "exit_status",
                "crashed",
                "failed_to_start",
                "start_timeout",
                "no_reply",
                "killed_by_worker",
                "sandbox_failed",
            },
            ending,
        )
        case.assertNotEqual(ending["how"], "sandbox_failed", ending)


@acceptance_case(worker_only="starts its own workers on fresh workspaces, which the adapter owns")
def sandbox_graphics_probe_under_cpu_load_ends_without_a_gap(case: NativeAcceptance) -> None:
    """Fresh workers under twice as many busy processes as cores each get a clean probe (W7S-3).

    The W6 close saw one probe that ended without a result at 1-minute load 28. The endings
    SB-1 records (`how`, exit code, signal, start and elapsed time, stderr tail) would explain
    the next one, so this case is that reproduction in small: it starts six workers one after
    the other while the machine is loaded and forces each worker's graphics probe. A probe may
    answer `context_ready` or an honest `no_context`; it must not answer `crashed`, `timeout`
    or `sandbox_failed`, and any ending it records fails the case with the ending in the message.
    """
    busy = [
        subprocess.Popen(
            [sys.executable, "-c", "while True: pass"],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        for _ in range(2 * (os.cpu_count() or 1))
    ]

    def stop_load() -> None:
        for process in busy:
            process.kill()
            process.wait()

    case.addCleanup(stop_load)
    for attempt in range(6):
        _fault_worker(case, f"probe-load-{attempt}")
        graphics = case.success("runtime.inspect", {"probes": ["graphics"]})["graphics"]
        probe = graphics["probe"]
        case.assertIsNotNone(probe, graphics)
        case.assertNotIn(probe["result"], {"crashed", "timeout", "sandbox_failed"}, probe)
        case.assertEqual(probe["endings"], [], probe)
