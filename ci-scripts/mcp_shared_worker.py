"""One worker that opted-in acceptance cases of a test process take in turn.

Starting a worker costs about a second (two through the SDK client, which also starts the
adapter), and most cases spend most of their time on it. A case marked
`@acceptance_case(shared_worker=True)` instead leases the process's shared worker, with its own
subfolders of the worker's workspace and input root. The mark is a claim that the case works on
documents it opens itself and touches no worker-wide state; this module does not trust it:

- A case's operation identifiers must not repeat those of an earlier case on the same worker
  (the journal would replay or refuse them), and a repeat fails the case.
- When a case ends, every document it left open is discarded through `scene.discard` and
  reported on stderr; a document that cannot be discarded, a job that is still active, or a
  process the worker started and did not end is a leak and fails the case.
- A case that failed, or a worker that leaked, is never leased again: the worker is closed and
  the next case starts a fresh one in a fresh workspace.
- The worker is also replaced after a bounded number of cases, operation identifiers and jobs,
  so the limits of one worker (receipts, retained jobs, open documents) never decide a case.
"""

from __future__ import annotations

import time
from pathlib import Path
from typing import TYPE_CHECKING, Any

import mcp_processes
from mcp_worker import Worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

MAX_CASES = 24
MAX_OPERATIONS = 600
MAX_JOBS = 14
MAX_SAVES = 64
PROCESS_GRACE_SECONDS = 3.0


class LeakedState(AssertionError):
    """A case left state behind that the next case on the same worker would inherit."""


def processes_under(worker: Worker) -> set[int]:
    """The process ids of the started process and everything it started."""
    return set(worker.descendants())


def open_documents(worker: Worker) -> list[str]:
    """The identifiers of the documents the worker holds open."""
    result = worker.call("automation.list_documents", {})["result"]
    return [row["document_id"] for row in result["documents"]]


def active_jobs(worker: Worker) -> list[str]:
    """The identifiers of the jobs that have not ended."""
    result = worker.call("job.list", {"state": "active"})["result"]
    return [row["job_id"] for row in result["jobs"]]


def release_ended_jobs(worker: Worker, prefix: str) -> list[str]:
    """Release the jobs that have ended, so the next case counts only its own and has the lane.

    Returns why a job could not be released; an executable without job.discard releases none.
    """
    if not worker.knows("job.discard"):
        return []
    listed = worker.call("job.list", {"state": "terminal", "limit": 64})["result"]["jobs"]
    problems = []
    for index, row in enumerate(listed):
        params = {"job_id": row["job_id"], "operation_id": f"{prefix}-job-{index}"}
        response = worker.call("job.discard", params)
        if "error" in response:
            problems.append(f"job {row['job_id']}: job.discard failed: {response['error']}")
    return problems


def total_jobs(worker: Worker) -> int:
    """How many jobs the worker retains, ended or not."""
    return worker.call("job.list", {"limit": 1})["result"]["total"]


def discard(worker: Worker, document: str, operation_id: str) -> str | None:
    """Discard one document; return why it could not be, or None."""
    summary = worker.call("scene.summary", {"document_id": document})
    if "result" not in summary:
        return f"{document}: scene.summary failed: {summary['error']['message']}"
    params = {
        "document_id": document,
        "expected_revision": summary["result"]["revision"],
        "operation_id": operation_id,
    }
    response = worker.call("scene.discard", params)
    if "result" not in response:
        return f"{document}: scene.discard failed: {response['error']['message']}"
    return None


def settle(worker: Worker, baseline: set[int]) -> list[int]:
    """The processes started since the baseline that are still running after a short grace."""
    deadline = time.monotonic() + PROCESS_GRACE_SECONDS
    while True:
        extra = sorted(processes_under(worker) - baseline)
        if not extra or time.monotonic() > deadline:
            return extra
        time.sleep(0.05)


def still_running(pids: list[int]) -> list[str]:
    """A leak note for each process, naming its parent and what it runs, so a report says
    which helper it is."""
    if not pids:
        return []
    rows = {row.pid: row for row in mcp_processes.table()}
    notes = []
    for pid in pids:
        row = rows.get(pid)
        seen = f"under {row.parent}: {row.command[:240]}" if row else "(ended)"
        notes.append(f"process {pid} still running {seen}")
    return notes


class SharedWorkers:
    """The shared worker of one test process, started on first lease and replaced when worn."""

    def __init__(self, label: str = "shared") -> None:
        self.label = label
        self.worker: Worker | None = None
        self.generation = 0
        self.cases = 0
        self.leased = 0
        self.swept: dict[str, int] = {}
        self.retirements: list[str] = []
        self.operation_owner: dict[str, str] = {}
        self.operations = 0
        self.saves = 0
        self.baseline: set[int] = set()
        self.root = Path()
        self.current = ""
        self.retire_reason = ""

    def lease(self, case: NativeAcceptance) -> None:
        """Give the case the shared worker and its own workspace and input folders."""
        reason = self.worn() if self.worker is not None else ""
        if reason:
            self.retirements.append(reason)
            self.close()
        if self.worker is None:
            try:
                self.start(case)
            except BaseException:
                self.retirements.append("the new worker did not answer its first call")
                self.close()
                raise
        assert self.worker is not None
        self.current = case._testMethodName
        self.cases += 1
        self.leased += 1
        name = f"case-{self.cases:03d}"
        case.workspace = self.root / "workspace" / name
        case.inputs = self.root / "inputs" / name
        case.workspace.mkdir()
        case.inputs.mkdir()
        case.worker = self.worker
        case.operations = self.operations

    def worn(self) -> str:
        """Why the worker should be replaced, or an empty string while it can serve more."""
        assert self.worker is not None
        if self.retire_reason:
            return self.retire_reason
        if self.worker.process.poll() is not None:
            return "the worker process ended"
        if self.worker.out_of_step:
            return self.worker.out_of_step
        if self.cases >= MAX_CASES:
            return f"{self.cases} cases served"
        if self.saves >= MAX_SAVES:
            return f"{self.saves} saves made"
        if len(self.operation_owner) >= MAX_OPERATIONS:
            return f"{len(self.operation_owner)} operation identifiers used"
        jobs = total_jobs(self.worker)
        return f"{jobs} jobs retained" if jobs >= MAX_JOBS else ""

    def start(self, case: NativeAcceptance) -> None:
        """Start a worker over fresh workspace and input roots."""
        self.generation += 1
        self.root = case.output / f"{self.label}-{self.generation:03d}"
        (self.root / "workspace").mkdir(parents=True)
        (self.root / "inputs").mkdir()
        log = self.root / "worker.stderr.log"
        worker = Worker(case.executable, self.root / "workspace", self.root / "inputs", log)
        self.worker = worker
        self.cases = 0
        self.operation_owner = {}
        self.saves = 0
        self.retire_reason = ""
        self.guard_operations(worker)
        self.baseline = processes_under(worker)
        self.baseline = self.baseline | self.settled_start(worker)

    def settled_start(self, worker: Worker) -> set[int]:
        """The processes of a worker that has answered once, so helpers it starts are known."""
        worker.call("automation.list_documents", {})
        return processes_under(worker)

    def guard_operations(self, worker: Worker) -> None:
        """Fail a call whose operation identifier an earlier case already used on this worker."""
        inner = worker.call

        def call(method: str, params: dict[str, Any]) -> dict[str, Any]:
            operation = params.get("operation_id") if isinstance(params, dict) else None
            if isinstance(operation, str):
                owner = self.operation_owner.setdefault(operation, self.current)
                if owner != self.current:
                    raise LeakedState(
                        f"{self.current} used operation_id {operation!r}, which "
                        f"{owner} already used on the shared worker; give the case unique "
                        "identifiers (case.write_params does) or drop its shared_worker mark"
                    )
            self.saves += method == "scene.save_copy"
            return inner(method, params)

        setattr(worker, "call", call)

    def release(self, case: NativeAcceptance) -> None:
        """Take the worker back from a case; raise LeakedState if it left anything behind."""
        worker = self.worker
        assert worker is not None
        self.operations = max(self.operations, case.operations)
        if case.failed:
            self.retire_reason = f"{self.current} failed"
        try:
            problems = self.sweep(worker)
        except BaseException:
            self.retire_reason = f"{self.current} could not be swept"
            raise
        if problems:
            self.retire_reason = f"{self.current} leaked state"
            raise LeakedState(f"{self.current} left state on the shared worker: {problems}")

    def sweep(self, worker: Worker) -> list[str]:
        """Discard the case's documents and report everything else it left running."""
        problems = []
        documents = open_documents(worker)
        for index, document in enumerate(documents):
            failure = discard(worker, document, f"sweep-{self.generation}-{self.cases}-{index}")
            if failure:
                problems.append(failure)
        if documents:
            self.swept[self.current] = len(documents)
        prefix = f"sweep-{self.generation}-{self.cases}"
        problems += release_ended_jobs(worker, prefix)
        problems += [f"document {item} still open" for item in open_documents(worker)]
        problems += [f"job {item} still active" for item in active_jobs(worker)]
        problems += still_running(settle(worker, self.baseline))
        return problems

    def close(self) -> None:
        """End the worker; its exit must be clean, as for any case's own worker."""
        worker, self.worker = self.worker, None
        if worker is not None:
            worker.close()
