"""Run the tests that must notice a broken guard: one command per test kind, gated by slots.

A group of tests is `{"kind": ..., ...}` as `mcp_break_guards.json` writes it. `run_group`
returns a verdict: failed means a test noticed the break. Every command runs in its own process
group with a time limit; the commands that start a worker or the editor window hold slots of the
machine's slot gate while they run (the editor window holds all of them).
"""

from __future__ import annotations

import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import unittest
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from mcp_break_units import live_case

PYTHON = sys.executable
SCRATCH = Path("/tmp")  # Short on purpose: the worker's socket paths have a length limit.
RUNNER = Path(__file__).with_name("mcp_break_checks.py")
TIMED_OUT = 124
TERM_GRACE_SECONDS = 15
TAIL_BYTES = 400_000
BASELINE_CASES = 10
TIMEOUTS = {
    "unit": 900,
    "static": 600,
    "acceptance": 900,
    "domain": 1200,
    "gui": 1500,
    "live": 1500,
    "build": 2400,
    "adapter": 600,
}
FAILED_LINE = {
    "unit": re.compile(r"^(?:FAIL|ERROR): (\w+) \(", re.MULTILINE),
    "acceptance": re.compile(r"^(?:FAIL|ERROR): test_(\w+) \(", re.MULTILINE),
    "domain": re.compile(r"domain tests: (\w+): "),
}


@dataclass
class Setting:
    """Where a group of tests runs and what it runs against."""

    tree: Path
    app: Path | None
    options: Any
    adapter: Path | None = None  # a built tools/mcp folder (dist/ and fixtures/), for live


@dataclass
class Step:
    """One command of a group of tests."""

    argv: list[str]
    weight: int
    timeout: int
    env: dict[str, str] = field(default_factory=dict)
    scratch: Path | None = None


@dataclass
class Verdict:
    """The result of a group of tests; failed means the break was noticed."""

    failed: bool
    killed_by: str = ""
    note: str = ""


def stop_group(process: subprocess.Popen[bytes]) -> None:
    """End a command and everything it started: SIGTERM, then SIGKILL after a grace period."""
    for signal_number in (signal.SIGTERM, signal.SIGKILL):
        try:
            os.killpg(process.pid, signal_number)
        except ProcessLookupError:
            return
        try:
            process.wait(timeout=TERM_GRACE_SECONDS)
            return
        except subprocess.TimeoutExpired:
            continue


ACTIVE: set[subprocess.Popen[bytes]] = set()
ACTIVE_LOCK = threading.Lock()


def terminate_all() -> None:
    """Send SIGTERM to every command that is running (the run is being stopped)."""
    with ACTIVE_LOCK:
        for process in list(ACTIVE):
            try:
                os.killpg(process.pid, signal.SIGTERM)
            except ProcessLookupError:
                continue


def run_command(
    argv: list[str], cwd: Path, log: Path, timeout: int, env: dict[str, str] | None = None
) -> tuple[int, str]:
    """Run a command with a time limit, appending its output to a log.

    Returns:
        The exit status (124 when the command timed out) and the end of what it printed.
    """
    with log.open("ab") as handle:
        start = handle.tell()
        handle.write(f"\n$ {shlex.join(argv)}\n".encode())
        handle.flush()
        process = subprocess.Popen(
            argv,
            cwd=cwd,
            env=env,
            stdin=subprocess.DEVNULL,
            stdout=handle,
            stderr=subprocess.STDOUT,
            start_new_session=True,
        )
        with ACTIVE_LOCK:
            ACTIVE.add(process)
        try:
            code = process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            handle.write(b"\n[timed out]\n")
            handle.flush()
            stop_group(process)
            code = TIMED_OUT
        finally:
            with ACTIVE_LOCK:
                ACTIVE.discard(process)
    with log.open("rb") as handle:
        handle.seek(max(start, log.stat().st_size - TAIL_BYTES))
        return code, handle.read().decode("utf-8", errors="replace")


def gated(argv: list[str], weight: int, options: Any) -> list[str]:
    """Put the slot gate and the weight in front of a command that needs slots."""
    if options.gate and weight:
        return [*shlex.split(options.gate), str(weight), *argv]
    return argv


def app_environment(setting: Setting) -> dict[str, str]:
    """The environment of a command that starts the app: --env settings and the library path."""
    env = {}
    for item in setting.options.env:
        name, _, value = item.partition("=")
        env[name] = value
    if sys.platform == "darwin" and setting.app is not None:
        env["DYLD_LIBRARY_PATH"] = str(setting.app.parent)
    return env


def python_step(argv: list[str], timeout: int) -> list[Step]:
    """A step that runs Python from the tree and needs no slot."""
    return [Step([PYTHON, *argv], 0, timeout)]


def unit_steps(test: dict[str, Any], setting: Setting) -> list[Step]:
    """Python unittest modules of ci-scripts/tests."""
    discover = ["-m", "unittest", "discover", "-s", "ci-scripts/tests", "-p", test["pattern"]]
    return python_step(discover, TIMEOUTS["unit"])


def static_steps(test: dict[str, Any], setting: Setting) -> list[Step]:
    """A script of ci-scripts that exits non-zero when it finds a problem."""
    return python_step([f"ci-scripts/{test['script']}.py"], TIMEOUTS["static"])


def acceptance_steps(test: dict[str, Any], setting: Setting) -> list[Step]:
    """Named NativeAcceptance cases of the tree against the app, one worker at a time."""
    argv = [PYTHON, str(RUNNER), "--acceptance-worktree", str(setting.tree)]
    argv += ["--app", str(setting.app)]
    if setting.options.media_tools:
        argv += ["--media-tools", str(setting.options.media_tools)]
    timeout = TIMEOUTS["acceptance"] + 60 * len(test["names"])
    return [Step([*argv, *test["names"]], 1, timeout, app_environment(setting))]


def domain_steps(test: dict[str, Any], setting: Setting) -> list[Step]:
    """Named native domain test groups, run by the worker's --test-domains flag."""
    # Imported here: the acceptance runner must import the tree's own mcp_worker, not ours.
    from mcp_worker import FULL_AUTHORITY

    scratch = Path(tempfile.mkdtemp(prefix="gzq-dom-", dir=SCRATCH)).resolve()
    (scratch / "workspace").mkdir()
    (scratch / "inputs").mkdir()
    argv = [str(setting.app), "--automation-worker", "--workspace", str(scratch / "workspace")]
    argv += ["--input-root", str(scratch / "inputs"), *FULL_AUTHORITY, "--test-domains"]
    env = {**app_environment(setting), "GROUNDZERO_DOMAIN_TESTS": ",".join(test["names"])}
    return [Step(argv, 1, TIMEOUTS["domain"], env, scratch)]


def window_step(script: str, extra: list[str], kind: str, setting: Setting) -> list[Step]:
    """A journey script that opens the editor window and so holds the gate's slots."""
    scratch = Path(tempfile.mkdtemp(prefix="gzq-win-", dir=SCRATCH)).resolve()
    argv = [PYTHON, f"ci-scripts/{script}.py", "--executable", str(setting.app)]
    argv += ["--stuff", str(setting.tree / "stuff"), *extra, "--output", str(scratch / "run")]
    weight = setting.options.gui_slots
    return [Step(argv, weight, TIMEOUTS[kind], app_environment(setting), scratch)]


def gui_steps(test: dict[str, Any], setting: Setting) -> list[Step]:
    """The editor-window suite script of the guard, with its own output folder."""
    return window_step(test["script"], [], "gui", setting)


def live_steps(test: dict[str, Any], setting: Setting) -> list[Step]:
    """The live-editor journey (mcp_live.py): the SDK client against the editor window."""
    adapter = setting.adapter
    if adapter is None:
        raise ValueError("a live test needs a built adapter")
    extra = ["--node", str(setting.options.node), "--adapter", str(adapter / "dist/cli.js")]
    extra += ["--client", str(adapter / "fixtures/live-client.mjs")]
    return window_step("mcp_live", extra, "live", setting)


KIND_STEPS = {
    "unit": unit_steps,
    "static": static_steps,
    "acceptance": acceptance_steps,
    "domain": domain_steps,
    "gui": gui_steps,
    "live": live_steps,
}


def test_label(test: dict[str, Any]) -> str:
    """A short name for a group of tests."""
    return test.get("pattern") or test.get("script") or ",".join(test["names"])


def failed_names(test: dict[str, Any], text: str) -> list[str]:
    """The cases a failing run's output names (live: the guard's cases the output mentions)."""
    if test["kind"] == "live":
        return [name for name in test["names"] if live_case(name) in text]
    pattern = FAILED_LINE.get(test["kind"])
    return pattern.findall(text) if pattern else []


def verdict_of_failure(test: dict[str, Any], code: int, text: str) -> Verdict:
    """The verdict of a run that did not exit 0: which tests failed, and a note if unsure."""
    names = failed_names(test, text)
    label = ",".join(names[:3]) or test_label(test)
    if code == TIMED_OUT:
        label += " (timed out)"
    note = ""
    if test["kind"] == "live" and not names and code != TIMED_OUT:
        note = "no case named by the guard appears in the failure output"
    return Verdict(True, label, note)


def run_step(step: Step, setting: Setting, log: Path) -> tuple[int, str]:
    """Run one step through the slot gate; remove its scratch folder afterwards."""
    env = {**os.environ, **step.env}
    argv = gated(step.argv, step.weight, setting.options)
    try:
        return run_command(argv, setting.tree, log, step.timeout, env)
    finally:
        if step.scratch is not None:
            shutil.rmtree(step.scratch, ignore_errors=True)


def run_group(test: dict[str, Any], setting: Setting, log: Path) -> Verdict:
    """Run one group of tests; the verdict is failed as soon as a step exits non-zero."""
    for step in KIND_STEPS[test["kind"]](test, setting):
        code, text = run_step(step, setting, log)
        if code != 0:
            return verdict_of_failure(test, code, text)
    return Verdict(False)


def run_baseline_test(test: dict[str, Any], setting: Setting, log: Path) -> set[str]:
    """Run a group of tests unpatched; the names in it that fail."""
    red: set[str] = set()
    for step in KIND_STEPS[test["kind"]](test, setting):
        code, text = run_step(step, setting, log)
        red |= red_keys(test, code, text)
    return red


def run_tests(guard: dict[str, Any], setting: Setting, log: Path) -> Verdict:
    """Run a guard's groups of tests in order; stop at the first one that fails."""
    for test in guard["tests"]:
        verdict = run_group(test, setting, log)
        if verdict.failed:
            return verdict
    return Verdict(False)


def test_keys(test: dict[str, Any]) -> list[str]:
    """The names a group of tests answers for in the baseline."""
    kind = test["kind"]
    if kind in ("acceptance", "domain"):
        return [f"{kind}:{name}" for name in test["names"]]
    if kind == "live":
        return ["live"]
    return [f"{kind}:{test.get('pattern') or test.get('script')}"]


def baseline_tests(guards: list[dict[str, Any]]) -> list[dict[str, Any]]:
    """The distinct groups of tests to run unpatched: each case, name or script once."""
    singles: dict[str, dict[str, Any]] = {}
    cases: set[str] = set()
    domains: set[str] = set()
    for test in (test for guard in guards for test in guard["tests"]):
        if test["kind"] == "acceptance":
            cases.update(test["names"])
        elif test["kind"] == "domain":
            domains.update(test["names"])
        else:
            singles.setdefault(test_keys(test)[0], test)
    names = sorted(cases)
    tests = [
        {"kind": "acceptance", "names": names[start : start + BASELINE_CASES]}
        for start in range(0, len(names), BASELINE_CASES)
    ]
    if domains:
        tests.append({"kind": "domain", "names": sorted(domains)})
    return tests + list(singles.values())


def red_keys(test: dict[str, Any], code: int, text: str) -> set[str]:
    """The names an unpatched run proved failing: those it printed, else all it covered."""
    if code == 0:
        return set()
    keys = test_keys(test)
    printed = {f"{test['kind']}:{name}" for name in failed_names(test, text)}
    return (printed & set(keys)) or set(keys)


def red_reason(guard: dict[str, Any], red: set[str]) -> str:
    """Why a guard cannot be judged: a test it names fails before anything is broken."""
    failing = sorted(key for test in guard["tests"] for key in test_keys(test) if key in red)
    return f"{', '.join(failing)} fails before anything is broken" if failing else ""


def run_acceptance(worktree: Path, app: Path, names: list[str], media_tools: Path | None) -> int:
    """Run named NativeAcceptance cases of a worktree against a built app."""
    if sys.platform == "darwin":
        os.environ["DYLD_LIBRARY_PATH"] = str(app.parent)
    sys.path.insert(0, str(worktree / "ci-scripts"))
    import mcp_acceptance

    case_class = mcp_acceptance.NativeAcceptance
    case_class.executable = app
    # The worker takes paths as they are stored, so the folder is named without a link.
    output = Path(tempfile.mkdtemp(prefix="gzq-break-", dir=SCRATCH)).resolve()
    case_class.output = output
    case_class.media_tools = media_tools
    suite = unittest.TestSuite(case_class(f"test_{name}") for name in names)
    try:
        result = unittest.TextTestRunner(verbosity=2).run(suite)
    finally:
        shutil.rmtree(output, ignore_errors=True)
    return 0 if result.wasSuccessful() else 1
