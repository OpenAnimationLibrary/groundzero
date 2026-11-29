"""Qualify what only shows on a busy machine: the exit of many workers while every core spins."""

from __future__ import annotations

from typing import TYPE_CHECKING

from mcp_case import acceptance_case
from mcp_cpu_load import cpu_load
from mcp_scene_access_cases import DEADLINE, SLACK, call, close_and_time
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

CLOSES = 30


def _exit_bound(worker: Worker, through_sdk: bool) -> float:
    """Seconds a worker may take to exit once its input ends.

    The native worker ends itself within its 3 s deadline plus a second of scheduling slack. Through
    the SDK client the exit also covers the client, the adapter and its supervisor, which is the
    bound the harness gives such a process on close.
    """
    return worker.exit_deadline if through_sdk else DEADLINE + SLACK


@acceptance_case
def workers_exit_in_time_while_every_core_is_busy(case: NativeAcceptance) -> None:
    """W7CL-42, M3: thirty workers, each started, answered once and closed while one process per
    core spins, all exit with code 0 inside the exit bound. A late exit names the worker and the
    seconds it took, to show whether the bound is simply too short for a busy machine."""
    late: list[str] = []
    with cpu_load():
        for number in range(CLOSES):
            root = case.directory / f"busy-{number}"
            (root / "workspace").mkdir(parents=True)
            (root / "inputs").mkdir()
            worker = Worker(case.executable, root / "workspace", root / "inputs", root / "log")
            case.addCleanup(worker.close)
            call(case, worker, "project.list", {"limit": 1})
            bound = _exit_bound(worker, case.through_sdk)
            elapsed, code = close_and_time(case, worker)
            if code != 0 or elapsed >= bound:
                late.append(f"worker {number}: exit {code} after {elapsed:.1f} s (bound {bound} s)")
    case.assertEqual(late, [])
