"""Break guards on parallel lanes, each with its own worktree and (for native code) build tree.

A lane is a detached worktree of the commit under test plus, when native guards run, a build
tree configured for that worktree. A lane breaks the guards of one file after another: it
patches the file, rebuilds (only what the patch touches, with the compiler cache shared), runs
the guard's tests against the rebuilt app, and restores the file. The first build of a lane (the
seed) compiles the unpatched commit, so every later build is incremental. Lanes stay within a
disk budget: the number of lanes is the number of build trees.
"""

from __future__ import annotations

import json
import queue
import shlex
import shutil
import signal
import threading
import time
import traceback
from collections.abc import Callable
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from mcp_break_store import Outcome, Store, apply_patch, git
from mcp_break_tests import (
    TIMEOUTS,
    Setting,
    baseline_tests,
    gated,
    red_reason,
    run_baseline_test,
    run_command,
    run_tests,
    terminate_all,
)
from mcp_break_units import (
    ADAPTER_PREFIX,
    EXCLUSIVE_KINDS,
    Unit,
    blocked_reason,
    choose_lanes,
    estimate,
    make_units,
    native_problem,
)

STOP = threading.Event()
SEED_TIMEOUT = 5400
RESERVE_GB = 15.0


@dataclass
class Lane:
    """One worker of the run: a worktree, and a build tree when native guards run."""

    index: int
    tree: Path
    build: Path | None
    seeded: bool = False

    @property
    def name(self) -> str:
        """The name used in progress lines."""
        return f"lane{self.index:02d}"


@dataclass
class Shared:
    """What the lanes of one run share."""

    options: Any
    store: Store
    total: int
    stop: threading.Event = STOP
    lock: threading.Lock = field(default_factory=threading.Lock)
    done: int = 0
    red: set[str] = field(default_factory=set)
    fatal: str = ""
    outcomes: dict[str, Outcome] = field(default_factory=dict)


def request_stop(signal_number: int, frame: object) -> None:
    """Signal handler: end the running commands; each lane restores its file and stops."""
    STOP.set()
    terminate_all()


def install_stop_handlers() -> None:
    """Stop cleanly on SIGINT and SIGTERM (a qualify layer's time limit sends SIGTERM)."""
    signal.signal(signal.SIGINT, request_stop)
    signal.signal(signal.SIGTERM, request_stop)


def lane_app(lane: Lane, options: Any) -> Path:
    """The app a lane's build tree produces."""
    return Path(options.native_app.format(build=lane.build, worktree=lane.tree))


def native_command(lane: Lane, options: Any, template: str) -> list[str]:
    """A build or configure command of the options, for one lane."""
    values = {
        "worktree": lane.tree,
        "build": lane.build,
        "jobs": options.build_slots,
        "lane": lane.index,
    }
    return shlex.split(template.format(**values))


def fingerprint(app: Path) -> tuple[tuple[str, int, int], ...]:
    """Name, modification time and size of every file beside the app (it and its libraries)."""
    if not app.parent.is_dir():
        return ()
    stats = [(path, path.stat()) for path in sorted(app.parent.iterdir()) if path.is_file()]
    return tuple((path.name, info.st_mtime_ns, info.st_size) for path, info in stats)


def build_native(lane: Lane, options: Any, log: Path, timeout: int) -> int:
    """Build the lane's app from the lane's worktree through the slot gate."""
    command = gated(
        native_command(lane, options, options.native_build), options.build_slots, options
    )
    return run_command(command, lane.tree, log, timeout)[0]


def rebuild(lane: Lane, options: Any, app: Path, log: Path) -> str:
    """Rebuild the app after a patch; the reason it failed, or the empty string."""
    before = fingerprint(app)
    code = build_native(lane, options, log, TIMEOUTS["build"])
    if code != 0:
        return f"the native build failed (exit {code}); see {log.name}"
    if fingerprint(app) == before:
        return "the build changed no file beside the app; is the patched file in its target?"
    return ""


def rebuild_adapter(lane: Lane, options: Any, log: Path) -> str:
    """Rebuild the adapter of the lane's worktree; the reason it failed, or the empty string."""
    folder = lane.tree / ADAPTER_PREFIX.rstrip("/")
    command = shlex.split(options.adapter_build.format(adapter=folder))
    code = run_command(gated(command, 1, options), folder, log, TIMEOUTS["adapter"])[0]
    return f"the adapter build failed (exit {code}); see {log.name}" if code else ""


def judge(guard: dict[str, Any], lane: Lane, shared: Shared, log: Path) -> Outcome:
    """Build what the patch needs, run the guard's tests, and say what happened."""
    options = shared.options
    started = time.monotonic()
    setting = Setting(lane.tree, options.app, options, options.adapter)
    problem = native_problem(guard)
    if problem:
        return Outcome(guard["id"], "invalid", problem)
    if guard.get("native"):
        setting.app = lane_app(lane, options)
        problem = rebuild(lane, options, setting.app, log)
    if not problem and guard["file"].startswith(ADAPTER_PREFIX):
        problem = rebuild_adapter(lane, options, log)
        setting.adapter = lane.tree / ADAPTER_PREFIX.rstrip("/")
    built = round(time.monotonic() - started, 1)
    if problem:
        return Outcome(guard["id"], "error", problem, build_seconds=built)
    verdict = run_tests(guard, setting, log)
    if not verdict.failed and verdict.skipped:
        detail = f"{verdict.skipped} skipped, so the break was never exercised"
        return Outcome(guard["id"], "error", detail, build_seconds=built)
    if verdict.failed:
        return Outcome(
            guard["id"],
            "killed",
            detail=verdict.note,
            killed_by=verdict.killed_by,
            build_seconds=built,
        )
    detail = "every named test still passed"
    return Outcome(guard["id"], "survived", detail=detail, build_seconds=built)


def check_clean(outcome: Outcome, lane: Lane) -> Outcome:
    """Require the lane's worktree to be clean again; if not, heal it and report an error."""
    dirty = git(lane.tree, "status", "--porcelain", "--untracked-files=no").strip()
    if not dirty:
        return outcome
    git(lane.tree, "checkout", "--", ".")
    detail = f"the worktree was not clean after the guard: {dirty[:300]}"
    return Outcome(
        outcome.guard,
        "error",
        detail=detail,
        seconds=outcome.seconds,
        build_seconds=outcome.build_seconds,
        lane=outcome.lane,
    )


def break_one(guard: dict[str, Any], lane: Lane, shared: Shared) -> Outcome:
    """Break one guard in the lane's worktree, run its tests, restore the file."""
    path = lane.tree / guard["file"]
    original = path.read_bytes()
    try:
        patched = apply_patch(original.decode("utf-8"), guard)
    except ValueError as problem:
        return Outcome(guard["id"], "invalid", str(problem), lane=lane.index)
    started = time.monotonic()
    path.write_bytes(patched.encode("utf-8"))
    try:
        outcome = judge(guard, lane, shared, shared.store.log(guard["id"]))
    finally:
        path.write_bytes(original)
    outcome.seconds = round(time.monotonic() - started, 1)
    outcome.lane = lane.index
    return check_clean(outcome, lane)


def break_guarded(guard: dict[str, Any], lane: Lane, shared: Shared) -> Outcome:
    """Break one guard; a failure of the runner itself is that guard's error, not the run's."""
    try:
        return break_one(guard, lane, shared)
    except Exception as problem:  # the guard's file is restored; the run goes on
        detail = f"internal error: {type(problem).__name__}: {problem}"
        return Outcome(guard["id"], "error", detail, lane=lane.index)


def record(guard: dict[str, Any], outcome: Outcome, lane: Lane, shared: Shared) -> None:
    """Save an outcome and print one progress line."""
    with shared.lock:
        shared.store.save(guard, outcome)
        shared.outcomes[guard["id"]] = outcome
        shared.done += 1
        text = outcome.killed_by or outcome.detail
        print(
            f"[{shared.done}/{shared.total}] {lane.name} {outcome.status:9} {outcome.guard} "
            f"{text} ({outcome.build_seconds:.0f}s build, {outcome.seconds:.0f}s total)",
            flush=True,
        )


def guard_loop(lane: Lane, jobs: queue.Queue[Unit], shared: Shared) -> None:
    """Break the guards of unit after unit until the queue is empty or the run is stopped."""
    seed(lane, shared)
    while not shared.stop.is_set():
        try:
            unit = jobs.get_nowait()
        except queue.Empty:
            return
        for guard in unit.guards:
            if shared.stop.is_set():
                return
            outcome = break_guarded(guard, lane, shared)
            # Stopping kills the running tests, which then fail: that is not a result.
            if not shared.stop.is_set():
                record(guard, outcome, lane, shared)


def baseline_loop(lane: Lane, jobs: queue.Queue[dict[str, Any]], shared: Shared) -> None:
    """Run groups of tests unpatched until none is left; collect the names that fail."""
    options = shared.options
    log = shared.store.logs / f"baseline-{lane.name}.log"
    setting = Setting(lane.tree, options.app, options, options.adapter)
    while not shared.stop.is_set():
        try:
            test = jobs.get_nowait()
        except queue.Empty:
            return
        red = run_baseline_test(test, setting, log)
        with shared.lock:
            shared.red |= red
            print(f"baseline {lane.name} {test['kind']} failing: {sorted(red) or 'none'}")


def seed(lane: Lane, shared: Shared) -> None:
    """Build the unpatched commit in the lane, so that later builds are incremental."""
    if lane.build is None or lane.seeded or shared.stop.is_set():
        return
    log = shared.store.logs / f"seed-{lane.name}.log"
    started = time.monotonic()
    code = build_native(lane, shared.options, log, SEED_TIMEOUT)
    if code != 0:
        shared.fatal = f"{lane.name}: the unpatched commit does not build (exit {code}); see {log}"
        shared.stop.set()
        return
    lane.seeded = True
    with shared.lock:
        print(f"seeded {lane.name} in {time.monotonic() - started:.0f}s", flush=True)


def prepare_lane(lane: Lane, jobs: queue.Queue[dict[str, Any]], shared: Shared) -> None:
    """The first phase of a lane: its share of the baseline, then its seed build."""
    baseline_loop(lane, jobs, shared)
    seed(lane, shared)


def run_phase(
    lanes: list[Lane], target: Callable[..., None], jobs: queue.Queue[Any], shared: Shared
) -> None:
    """Run `target(lane, jobs, shared)` on a thread per lane and wait for all of them."""

    def guarded(lane: Lane) -> None:
        try:
            target(lane, jobs, shared)
        except Exception:  # a lane that fails stops the run, with its traceback as the reason
            shared.fatal = f"{lane.name}: {traceback.format_exc()}"
            shared.stop.set()

    threads = [threading.Thread(target=guarded, args=(lane,)) for lane in lanes]
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join()


def reusable(tree: Path, commit: str) -> bool:
    """Whether a lane worktree left by an earlier run is at the commit and unmodified."""
    if not tree.is_dir():
        return False
    try:
        same = git(tree, "rev-parse", "HEAD").strip() == commit
        return same and not git(tree, "status", "--porcelain", "--untracked-files=no").strip()
    except Exception:  # an unusable folder is replaced, whatever git said about it
        return False


def create_lane(options: Any, commit: str, index: int, native: bool) -> Lane:
    """Create one lane's worktree (or reuse the one a stopped run left)."""
    root = options.output / "lanes" / f"lane{index:02d}"
    tree = root / "tree"
    if not reusable(tree, commit):
        shutil.rmtree(root, ignore_errors=True)
        git(options.repo, "worktree", "prune")
        root.mkdir(parents=True)
        git(options.repo, "worktree", "add", "--detach", str(tree), commit)
    build = options.build_root / f"{options.lane_prefix}{index:02d}" if native else None
    return Lane(index, tree, build)


def lane_count(options: Any, units: int, native: bool) -> int:
    """The lanes this run uses: as requested, within the build-tree budget and the free disk."""
    tree_gb = options.tree_gb if native else 0.5
    probe = options.output
    while not probe.exists():
        probe = probe.parent
    free_gb = shutil.disk_usage(probe).free / 1024**3
    return choose_lanes(options.lanes, units, tree_gb, options.tree_budget_gb, free_gb, RESERVE_GB)


def remove_lanes(lanes: list[Lane], options: Any, finished: bool) -> None:
    """Remove the lanes' worktrees and build trees after a finished run (keep them to resume)."""
    if not finished or options.keep_trees:
        return
    for lane in lanes:
        shutil.rmtree(lane.tree.parent, ignore_errors=True)
        if lane.build is not None:
            shutil.rmtree(lane.build, ignore_errors=True)
    git(options.repo, "worktree", "prune")


def load_durations(path: Path | None) -> dict[str, float]:
    """Recorded seconds per acceptance test (the qualify layer's durations file), if given."""
    if path is None or not path.is_file():
        return {}
    return json.loads(path.read_text(encoding="utf-8")).get("acceptance", {})


def fill_queue(items: list[Any]) -> queue.Queue[Any]:
    """A queue holding the items in order."""
    jobs: queue.Queue[Any] = queue.Queue()
    for item in items:
        jobs.put(item)
    return jobs


def judge_baseline(
    ready: list[dict[str, Any]], lanes: list[Lane], shared: Shared
) -> list[dict[str, Any]]:
    """Run (or resume) the baseline; record the guards it rules out and return the others."""
    red = shared.store.load_baseline()
    if red is None:
        tests = baseline_tests(ready)
        windows = [test for test in tests if test["kind"] in EXCLUSIVE_KINDS]
        others = [test for test in tests if test["kind"] not in EXCLUSIVE_KINDS]
        run_phase(lanes, prepare_lane, fill_queue(others), shared)
        # Alone, after every lane's baseline share and seed build: they measure GUI latency.
        if windows and not shared.stop.is_set():
            run_phase(lanes[:1], baseline_loop, fill_queue(windows), shared)
        red = shared.red
        if not shared.stop.is_set():
            shared.store.save_baseline(red)
    shared.red = red
    judgeable = []
    for guard in ready:
        reason = red_reason(guard, red)
        if reason:
            record(guard, Outcome(guard["id"], "error", reason), lanes[0], shared)
        else:
            judgeable.append(guard)
    return judgeable


def run_ready(ready: list[dict[str, Any]], options: Any, store: Store, commit: str) -> Shared:
    """Prepare lanes, run the baseline, then break every ready guard; return the shared state."""
    STOP.clear()  # a stop requested during an earlier run in this process is over
    durations = load_durations(options.durations)
    native = any(guard.get("native") for guard in ready)
    count = lane_count(options, len(make_units(ready, durations)), native)
    lanes = [create_lane(options, commit, index + 1, native) for index in range(count)]
    shared = Shared(options, store, len(ready))
    try:
        judgeable = judge_baseline(ready, lanes, shared)
        if not shared.stop.is_set():
            units = make_units(judgeable, durations)
            run_phase(lanes, guard_loop, fill_queue(units), shared)
    finally:
        remove_lanes(lanes, options, finished=not shared.stop.is_set())
    if shared.fatal:
        raise SystemExit(f"break_checks: {shared.fatal}")
    return shared


def plan_run(ready: list[dict[str, Any]], options: Any) -> dict[str, Any]:
    """What a run of these guards would do: units, lanes, disk and time. Starts nothing."""
    units = make_units(ready, load_durations(options.durations))
    native = any(guard.get("native") for guard in ready)
    lanes = lane_count(options, len(units), native)
    tree_gb = options.tree_gb if native else 0.5
    return {
        "guards": len(ready),
        "units": len(units),
        "lanes": lanes,
        "native_guards": sum(bool(guard.get("native")) for guard in ready),
        "build_tree_gb": round(lanes * tree_gb, 1),
        **estimate(units, lanes, native),
    }


def break_all(guards: list[dict[str, Any]], options: Any) -> list[Outcome]:
    """Break every guard that can run, in parallel lanes; return one outcome per finished guard."""
    commit = git(options.repo, "rev-parse", "HEAD").strip()
    store = Store(options.output, commit, options.resume)
    outcomes: dict[str, Outcome] = {}
    ready = []
    for guard in guards:
        reason = blocked_reason(guard, options)
        cached = store.load(guard) if options.resume else None
        if reason:
            outcomes[guard["id"]] = Outcome(guard["id"], "not run", reason)
        elif cached is not None:
            outcomes[guard["id"]] = cached
        else:
            ready.append(guard)
    if ready:
        outcomes.update(run_ready(ready, options, store, commit).outcomes)
    return [outcomes[guard["id"]] for guard in guards if guard["id"] in outcomes]
