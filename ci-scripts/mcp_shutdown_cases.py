"""Qualify the worker's exit once its input ends: bounded, in every state, with cleanup done."""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path
from typing import TYPE_CHECKING, Any

import mcp_analysis_cases
import mcp_failure_cases
import mcp_processes
import mcp_scene_check_cases
from mcp_case import acceptance_case
from mcp_scene_access_cases import (
    DEADLINE,
    DEADLINE_EXIT,
    SLACK,
    call,
    close_and_time,
    corpus,
    fault_worker,
    host_processes,
    open_scene,
)
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance


def _process_starts(worker: Worker) -> dict[int, float]:
    """When the started process and every process under it began, in whole seconds.

    Through the SDK client the started process is a Node client, which never loads the OpenMP
    runtime; the native worker is one of the processes under it, so all of them are watched.
    None are watched on Windows: the runtime registers a process there in an environment
    variable of the process itself, which ends with it, so there is no file to leave.
    """
    if os.name == "nt":
        return {}
    rows = mcp_processes.table()
    under = set(mcp_processes.tree(rows, worker.process.pid))
    starts: dict[int, float] = {}
    for row in rows:
        if row.pid not in under:
            continue
        if row.started is None:
            raise AssertionError(f"the process table gives no start for process {row.pid}")
        starts[row.pid] = row.started
    return starts


def _left_registration(pid: int, started: float) -> bool:
    """Whether a process left the file the OpenMP runtime registers it in, outside the workspace.

    The runtime (Homebrew's libomp, loaded through OpenBLAS by OpenCV) writes the file when the
    process starts and removes it in its own destructor, so a process that ends without
    destructors leaves it: a signal, a crash, or an `_exit` that did not remove it first. A file
    of that name older than the process is an earlier such process's, since a later process can
    get the same pid.
    """
    path = Path(f"/tmp/__KMP_REGISTERED_LIB_{pid}")
    return path.exists() and path.stat().st_mtime >= started - 1


def _left_registrations(starts: dict[int, float]) -> list[int]:
    """The processes of `_process_starts` that ended leaving their registration file."""
    return [pid for pid, started in starts.items() if _left_registration(pid, started)]


def _held(marker: Path) -> bool:
    """Whether a process holds the claim marker's POSIX advisory lock."""
    import fcntl

    with marker.open("rb") as handle:
        try:
            fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return True
        fcntl.flock(handle, fcntl.LOCK_UN)
        return False


def _claims(workspace: Path) -> list[Path]:
    """Claim markers outside the private runtime directories, which keep theirs by design."""
    return [
        marker
        for marker in workspace.rglob(".owner.lock")
        if not any(part.startswith("runtime_") for part in marker.relative_to(workspace).parts)
    ]


@acceptance_case
def end_of_input_during_a_render_cleans_up(case: NativeAcceptance) -> None:
    """Input ending mid-render cancels it, removes its output and exits in time; a finished
    job keeps its output and a claim marker no process holds, for a later worker to sweep."""
    document = mcp_failure_cases._scene(case, 120)
    done = case.wait_job(case.mutate("render.preview", document, frame=0)["job_id"])
    case.assertEqual(done["status"], "completed")
    running = case.mutate(
        "render.submit", document, start_frame=0, end_frame=119, width=256, height=256
    )["job_id"]
    starts = _process_starts(case.worker)
    elapsed, code = close_and_time(case, case.worker)
    case.assertEqual(code, 0)
    case.assertLess(elapsed, DEADLINE + SLACK)
    case.assertEqual(_left_registrations(starts), [], "a process left its OpenMP registration")
    renders = case.workspace / "renders"
    case.assertEqual(sorted(path.name for path in renders.iterdir()), [done["job_id"]])
    case.assertFalse((renders / running).exists())
    marker = renders / done["job_id"] / ".owner.lock"
    case.assertEqual(_claims(case.workspace), [marker])
    if os.name != "nt":
        case.assertFalse(_held(marker), "the exited worker's claim is still held")


@acceptance_case(
    worker_only="needs --test-render-fault startup-posted-work, which the adapter never passes"
)
def end_of_input_at_start_leaves_queued_work_to_start_up(case: NativeAcceptance) -> None:
    """Input ending as a worker starts: the work its start-up queued for the application
    thread runs before any input is read, so the teardown ends the process, not the deadline."""
    mcp_failure_cases._fault_worker(case, "posted", "--test-render-fault", "startup-posted-work")
    _elapsed, code = close_and_time(case, case.worker)
    case.assertEqual(code, 0, "the shutdown deadline ended the process")


@acceptance_case(
    worker_only="needs --test-render-fault slow-render-thread, which the adapter never passes"
)
def end_of_input_while_a_render_thread_holds_a_tile_ends_cleanly(case: NativeAcceptance) -> None:
    """A render thread still holding a tile when its job's shutdown budget runs out keeps the
    tile: the worker ends without clearing the image cache under the thread, and in time."""
    workspace = mcp_failure_cases._fault_worker(
        case, "slow-thread", "--test-render-fault", "slow-render-thread"
    )
    document = mcp_failure_cases._scene(case)
    case.mutate("render.submit", document, start_frame=0, end_frame=3, width=32, height=32)
    marker = workspace / "slow-render-thread.started"
    deadline = time.monotonic() + 30
    while not marker.exists() and time.monotonic() < deadline:
        time.sleep(0.02)
    case.assertTrue(marker.exists(), "no render thread reached the held tile")
    elapsed, code = close_and_time(case, case.worker)
    case.assertEqual(code, 0, case.worker.log_path.read_text(errors="replace"))
    case.assertLess(elapsed, DEADLINE + SLACK)


@acceptance_case(
    worker_only="needs the --test-child-fault test hook, which the adapter never passes"
)
def end_of_input_during_a_request_is_bounded(case: NativeAcceptance) -> None:
    """A request still running when input ends gets what remains of the deadline; the worker
    then ends itself and its scene host ends with it."""
    scenes = corpus(case)
    worker = fault_worker(case, "host-hang", "request")
    assert worker.process.stdin is not None
    params = {"path": str(scenes["B"]), "project_id": "standalone", "operation_id": "hang"}
    request = {"id": "hang", "method": "scene.open_read_only", "params": params}
    worker.process.stdin.write(json.dumps(request).encode() + b"\n")
    worker.process.stdin.flush()
    deadline = time.monotonic() + 20
    while not host_processes(worker) and time.monotonic() < deadline:
        time.sleep(0.05)
    hosts = host_processes(worker)
    case.assertEqual(len(hosts), 1)
    elapsed, code = close_and_time(case, worker)
    case.assertEqual(code, DEADLINE_EXIT)
    case.assertLess(elapsed, DEADLINE + SLACK)
    deadline = time.monotonic() + 5
    while mcp_processes.alive(hosts[0][0]) and time.monotonic() < deadline:
        time.sleep(0.05)
    case.assertFalse(mcp_processes.alive(hosts[0][0]), "The scene host outlived its worker")


@acceptance_case(
    worker_only=("needs --test-render-fault teardown-hang, which the adapter never passes")
)
def shutdown_deadline_ends_a_stuck_teardown(case: NativeAcceptance) -> None:
    """A teardown that never finishes ends at the deadline with its own exit code, and the
    next worker in the workspace sweeps what it left."""
    workspace = case.directory / "stuck-workspace"
    workspace.mkdir()
    stuck = Worker(
        case.executable,
        workspace,
        case.inputs,
        case.directory / "stuck.stderr.log",
        test_arguments=("--test-render-fault", "teardown-hang"),
    )
    case.addCleanup(stuck.close)
    stuck.call("automation.capabilities", {})
    starts = _process_starts(stuck)
    elapsed, code = close_and_time(case, stuck)
    case.assertEqual(code, DEADLINE_EXIT)
    case.assertEqual(_left_registrations(starts), [], "a process left its OpenMP registration")
    case.assertLess(elapsed, DEADLINE + SLACK)
    case.assertIn("shutdown deadline passed", stuck.log_path.read_text(errors="replace"))
    case.assertEqual(len(list(workspace.glob("runtime_*"))), 1)
    successor = Worker(
        case.executable, workspace, case.inputs, case.directory / "successor.stderr.log"
    )
    case.addCleanup(successor.close)
    successor.call("automation.capabilities", {})
    case.assertEqual(len(list(workspace.glob("runtime_*"))), 1, "The abandoned runtime stayed")


APPLICATIONS = """
ObjC.import('AppKit');
var workspace = $.NSWorkspace.sharedWorkspace, rows = [];
var apps = workspace.runningApplications;
for (var i = 0; i < apps.count; i++) {
  var app = apps.objectAtIndex(i);
  rows.push(app.processIdentifier + " " + app.activationPolicy);
}
rows.push("front " + workspace.frontmostApplication.processIdentifier);
rows.join("\\n");
"""


def _applications() -> tuple[dict[int, int], int]:
    """Running applications' activation policies by process id, and the frontmost one."""
    listing = subprocess.run(
        ["osascript", "-l", "JavaScript", "-e", APPLICATIONS],
        capture_output=True,
        text=True,
        check=True,
    ).stdout.split()
    pairs = dict(zip(listing[0::2], listing[1::2], strict=True))
    front = int(pairs.pop("front"))
    return {int(pid): int(policy) for pid, policy in pairs.items()}, front


# Samples every application's activation policy until the seconds given pass, spinning the run
# loop so that NSWorkspace sees each launch and policy change, and returns each process's first
# sighting under each policy as "pid policy milliseconds". "ready" is written once it samples.
WATCH = """
ObjC.import('AppKit');
function run(argv) {
  var seconds = parseFloat(argv[0]);
  var workspace = $.NSWorkspace.sharedWorkspace, seen = {}, rows = [];
  $.NSFileHandle.fileHandleWithStandardOutput.writeData(
    $('ready\\n').dataUsingEncoding($.NSUTF8StringEncoding));
  var start = $.NSDate.date;
  while (-start.timeIntervalSinceNow < seconds) {
    $.NSRunLoop.currentRunLoop.runUntilDate($.NSDate.dateWithTimeIntervalSinceNow(0.002));
    var apps = workspace.runningApplications;
    for (var i = 0; i < apps.count; i++) {
      var app = apps.objectAtIndex(i);
      var row = app.processIdentifier + ' ' + app.activationPolicy;
      if (!seen[row]) {
        seen[row] = true;
        rows.push(row + ' ' + Math.round(-start.timeIntervalSinceNow * 1000));
      }
    }
  }
  return rows.join('\\n');
}
"""
WATCH_SECONDS = 15


def _watch() -> subprocess.Popen[str]:
    """Start sampling activation policies, and return once the sampling has begun."""
    watcher = subprocess.Popen(
        ["osascript", "-l", "JavaScript", "-e", WATCH, str(WATCH_SECONDS)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    assert watcher.stdout is not None
    if watcher.stdout.readline().strip() != "ready":
        watcher.kill()
        raise AssertionError(f"The policy watcher did not start: {watcher.communicate()[1]}")
    return watcher


def _sightings(watcher: subprocess.Popen[str]) -> dict[int, list[tuple[int, int]]]:
    """Each process's activation policies the watcher saw, with when, in milliseconds."""
    output, errors = watcher.communicate(timeout=WATCH_SECONDS + 60)
    if watcher.returncode != 0:
        raise AssertionError(f"The policy watcher failed: {errors}")
    sightings: dict[int, list[tuple[int, int]]] = {}
    for line in output.split("\n"):
        if line.strip():
            pid, policy, milliseconds = (int(field) for field in line.split())
            sightings.setdefault(pid, []).append((policy, milliseconds))
    return sightings


def _command(pid: int) -> str:
    """The executable path of a running process, or an empty string once it has ended."""
    listing = subprocess.run(
        ["ps", "-o", "comm=", "-p", str(pid)], capture_output=True, text=True, check=False
    )
    return listing.stdout.strip()


def _helper(worker: Worker) -> int:
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        for row in mcp_processes.table():
            if row.parent == worker.process.pid and "--parse-helper gl_probe" in row.command:
                return row.pid
        time.sleep(0.05)
    raise AssertionError("The graphics probe helper did not start")


@acceptance_case(
    worker_only="needs the --test-child-fault test hook, which the adapter never passes"
)
def automation_processes_stay_in_the_background(case: NativeAcceptance) -> None:
    """Workers, scene hosts and helpers are no regular applications and never take focus,
    and a worker still renders."""
    if sys.platform != "darwin":
        case.skipTest("activation policies are a macOS property")
    _policies, front = _applications()
    scenes = corpus(case)
    opened = case.success(
        "scene.open_read_only",
        {"path": str(scenes["B"]), "project_id": "standalone", "operation_id": "background"},
    )
    hosts = host_processes(case.worker)
    case.assertEqual(len(hosts), 1)
    # Watched from before the probe worker starts until after its helper has: a process that
    # checked in as a regular application and turned prohibited only afterwards was regular
    # for a moment, which one sample in twenty caught (issue #200).
    watcher = _watch()
    case.addCleanup(watcher.kill)
    prober = fault_worker(case, "hang", "background")
    assert prober.process.stdin is not None
    request = {"id": "probe", "method": "runtime.inspect", "params": {"probes": ["graphics"]}}
    prober.process.stdin.write(json.dumps(request).encode() + b"\n")
    prober.process.stdin.flush()
    helper = _helper(prober)
    policies, now_front = _applications()
    automation = {
        "worker": case.worker.process.pid,
        "scene host": hosts[0][0],
        "probe worker": prober.process.pid,
        "probe helper": helper,
    }
    for name, pid in automation.items():
        case.assertNotEqual(policies.get(pid, 2), 0, f"The {name} is a regular application")
    sightings = _sightings(watcher)
    for name in ("probe worker", "probe helper"):
        seen = sightings.get(automation[name], [])
        case.assertTrue(seen, f"The policy watcher never saw the {name}, so it cannot tell")
        regular = [milliseconds for policy, milliseconds in seen if policy == 0]
        if regular:
            case.fail(
                f"The {name} was a regular application {regular[0]} ms into the watch "
                f"(policies seen, with the ms: {seen})"
            )
    if now_front != front:
        # Someone else's application may come to the front meanwhile (Safari did, in a full
        # run); no automation process of this or another test may be it.
        case.assertNotIn(now_front, automation.values(), "An automation process took focus")
        case.assertNotIn("OpenToonz", _command(now_front), "An automation process took focus")
    case.assertTrue(case.preview(case.create("Background")).startswith(b"\x89PNG"))
    params = {"document_id": opened["document_id"], "expected_revision": "0"}
    case.success("scene.discard", {**params, "operation_id": "background-discard"})
    _elapsed, code = close_and_time(case, prober)
    case.assertEqual(code, DEADLINE_EXIT, "input ended while the probe helper hung")


def _graphics(case: NativeAcceptance, worker: Worker, *probes: str) -> dict[str, Any]:
    params = {"probes": list(probes)} if probes else {}
    return worker.call("runtime.inspect", params)["result"]["graphics"]


def _preflight(case: NativeAcceptance, worker: Worker) -> dict[str, Any]:
    created = worker.call(
        "scene.create",
        {
            "operation_id": f"probe-scene-{worker.process.pid}",
            "name": "Probe",
            "width_px": 32,
            "height_px": 32,
            "frame_rate": 24,
        },
    )["result"]
    params = {"document_id": created["document_id"], "expected_revision": created["revision"]}
    return worker.call("render.preflight", {**params, "kind": "preview", "frame": 0})["result"]


@acceptance_case(
    worker_only="needs the --test-child-fault test hook, which the adapter never passes"
)
def graphics_probe_timeout_is_not_a_verdict(case: NativeAcceptance) -> None:
    """A probe that does not finish in time leaves graphics unknown and is tried again; a
    probe that fails is the verdict and is kept."""
    hung = fault_worker(case, "hang", "graphics-hang")
    graphics = _graphics(case, hung, "graphics")
    case.assertEqual(graphics["probe"]["result"], "timeout", graphics)
    case.assertEqual(graphics["state"]["verified"], "not_run", graphics)
    case.assertIn("probe_timeout", graphics["state"]["reasons"])
    report = _preflight(case, hung)
    check = next(check for check in report["checks"] if check["id"] == "graphics")
    case.assertEqual(report["probes_run"], ["graphics"], report)
    case.assertEqual(check["details"]["probe_result"], "timeout", check)
    crashed = fault_worker(case, "crash", "graphics-crash")
    graphics = _graphics(case, crashed, "graphics")
    case.assertEqual(graphics["probe"]["result"], "crashed", graphics)
    case.assertEqual(graphics["state"]["verified"], "failed", graphics)
    case.assertEqual(_preflight(case, crashed)["probes_run"], [], "A failed probe was retried")


@acceptance_case
def end_of_input_during_an_analysis_job_is_bounded(case: NativeAcceptance) -> None:
    """Input ending while an analysis job runs in application-thread slices still exits in
    time and cleanly; meanwhile polls answered off that thread see the job's progress."""
    document, level = mcp_analysis_cases._heavy_level(case, drawings=200)
    job = mcp_analysis_cases._submit(case, document, level, check="regions")["job_id"]
    running = mcp_analysis_cases._wait_running(case, job)
    case.assertEqual(running["lane"], "analysis")
    case.assertFalse(running["terminal"], f"no progress was published before the end: {running}")
    starts = _process_starts(case.worker)
    elapsed, code = close_and_time(case, case.worker)
    case.assertEqual(code, 0)
    case.assertLess(elapsed, DEADLINE + SLACK)
    case.assertEqual(_left_registrations(starts), [], "a process left its OpenMP registration")


def _hosted_check(case: NativeAcceptance, scene: Path, name: str) -> tuple[str, int]:
    """Start a slow scene check on a read-only document; return the job and its host."""
    opened = open_scene(case, case.worker, scene, "standalone")["document_id"]
    params = {"document_id": opened, "expected_revision": "0", "operation_id": f"hosted-{name}"}
    job = call(case, case.worker, "scene.check.submit", {**params, "check": "unused_styles"})
    case.assertEqual(job["executor"], "scene_host")
    time.sleep(0.2)
    status = call(case, case.worker, "job.status", {"job_id": job["job_id"]})
    case.assertFalse(status["terminal"], status)
    host = next(pid for pid, owner in host_processes(case.worker) if owner == opened)
    return job["job_id"], host


@acceptance_case
def hosted_scene_check_ends_with_its_host_and_its_worker(case: NativeAcceptance) -> None:
    """A scene check running in a scene host fails when its host is killed, and one still
    running when input ends goes with the worker: in time, with the host gone and no claim
    left."""
    mcp_scene_check_cases._slow_worker(case)
    document, _levels = mcp_scene_check_cases._scene(case)
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "hosted"))
    package = case.inputs / "hosted"
    shutil.copytree(saved["package_directory"], package)
    job, host = _hosted_check(case, package / "scene.tnz", "killed")
    os.kill(host, mcp_processes.KILL)
    record = call(case, case.worker, "job.status", {"job_id": job})
    case.assertEqual((record["status"], record["failure"]["code"]), ("failed", "scene_host_failed"))
    _job, host = _hosted_check(case, package / "scene.tnz", "closed")
    elapsed, code = close_and_time(case, case.worker)
    case.assertEqual(code, 0)
    case.assertLess(elapsed, DEADLINE + SLACK)
    deadline = time.monotonic() + 5
    while mcp_processes.alive(host) and time.monotonic() < deadline:
        time.sleep(0.05)
    case.assertFalse(mcp_processes.alive(host), "The scene host outlived its worker")
    case.assertEqual(_claims(case.workspace), [])


@acceptance_case
def end_of_input_during_a_region_rebuild(case: NativeAcceptance) -> None:
    """Input ending while one large drawing's regions are being built exits in time with
    nothing left behind: the job is cancelled and the rebuild, on a private clone, ends with
    the process."""
    # 1,600 squares: the most a drawing takes under its 4,096-region bound in steps of 128
    # strokes, and still a rebuild of seconds.
    document, level = mcp_analysis_cases._heavy_level(case, drawings=1, strokes=1600)
    began = time.monotonic()
    job = mcp_analysis_cases._submit(case, document, level, check="regions")["job_id"]
    submitted = time.monotonic() - began
    mcp_analysis_cases._wait_started(case, job)
    started = time.monotonic() - began
    time.sleep(0.3)
    status = case.success("job.status", {"job_id": job})
    case.assertFalse(status["terminal"], (submitted, started, status["status"]))
    # The rebuild of this drawing runs about 1.2 s: the input ends in the middle of it.
    case.assertEqual(status["status"], "running", (submitted, started))
    starts = _process_starts(case.worker)
    elapsed, code = close_and_time(case, case.worker)
    case.assertEqual(code, 0)
    case.assertLess(elapsed, DEADLINE + SLACK)
    case.assertEqual(_left_registrations(starts), [], "a process left its OpenMP registration")
    case.assertEqual(_claims(case.workspace), [])
    case.assertEqual(list(case.workspace.glob("renders/*")), [])
