"""Prove that the shared worker notices what a case leaves behind instead of passing it on.

Each case drives a private pool (`SharedWorkers`) with stand-ins for the cases that take turns,
and checks what the next one is given. The cases do not use the process's shared worker.
"""

from __future__ import annotations

from types import SimpleNamespace
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_png import write_fixture
from mcp_shared_worker import LeakedState, SharedWorkers, active_jobs, open_documents

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

SCENE: dict[str, Any] = {
    "name": "Leak",
    "width_px": 32,
    "height_px": 32,
    "width_in": 32 / 120,
    "height_in": 32 / 120,
    "frame_rate": 24,
}


def _pool(case: NativeAcceptance) -> SharedWorkers:
    pool = SharedWorkers(label=case._testMethodName)
    case.addCleanup(pool.close)
    return pool


def _stand_in(case: NativeAcceptance, name: str, *, failed: bool = False) -> Any:
    return SimpleNamespace(
        _testMethodName=name,
        output=case.directory,
        executable=case.executable,
        failed=failed,
        operations=0,
    )


def _create(taker: Any, operation_id: str) -> dict[str, Any]:
    return taker.worker.call("scene.create", {**SCENE, "operation_id": operation_id})


@acceptance_case
def shared_worker_discards_a_document_a_case_left_open_and_says_so(case: NativeAcceptance) -> None:
    """A document left open is reported and discarded, so the next case starts without it."""
    pool = _pool(case)
    first = _stand_in(case, "leaves_a_document")
    pool.lease(first)
    created = _create(first, "leak-document")
    case.assertIn("result", created, created)
    case.assertEqual(len(open_documents(first.worker)), 1)
    pool.release(first)
    case.assertEqual(pool.swept, {"leaves_a_document": 1})
    second = _stand_in(case, "arrives_next")
    pool.lease(second)
    case.assertIs(second.worker, first.worker, "the clean worker should have been reused")
    case.assertEqual(open_documents(second.worker), [])
    pool.release(second)
    case.assertEqual((pool.generation, pool.leased), (1, 2))


@acceptance_case
def shared_worker_fails_a_case_that_leaves_a_job_running(case: NativeAcceptance) -> None:
    """A job still active when a case ends is a leak: the case fails and the worker is replaced."""
    pool = _pool(case)
    pool.lease(case)
    case.fixture = case.inputs / "quadrants.png"
    write_fixture(case.fixture)
    document, _level, _column = case.populated_scene()
    case.mutate(
        "render.submit", document, start_frame=0, end_frame=119, step=1, width=256, height=256
    )
    case.assertTrue(active_jobs(case.worker), "the render finished before the case ended")
    victim = case.worker
    with case.assertRaises(LeakedState) as raised:
        pool.release(case)
    case.assertIn("still active", str(raised.exception))
    successor = _stand_in(case, "arrives_next")
    pool.lease(successor)
    case.assertIsNot(successor.worker, victim, "a worker that leaked must not be leased again")
    case.assertEqual(active_jobs(successor.worker), [])
    case.assertEqual(pool.retirements, [f"{case._testMethodName} leaked state"])
    pool.release(successor)


@acceptance_case
def shared_worker_refuses_an_operation_id_another_case_used(case: NativeAcceptance) -> None:
    """The journal would replay or refuse a repeated identifier, so a repeat fails the case."""
    pool = _pool(case)
    first = _stand_in(case, "uses_an_identifier")
    pool.lease(first)
    case.assertIn("result", _create(first, "same-id"))
    pool.release(first)
    second = _stand_in(case, "uses_it_again")
    pool.lease(second)
    with case.assertRaises(LeakedState) as raised:
        _create(second, "same-id")
    case.assertIn("uses_an_identifier", str(raised.exception))
    case.assertIn("result", _create(second, "another-id"))
    pool.release(second)


@acceptance_case
def shared_worker_is_replaced_after_a_case_that_failed(case: NativeAcceptance) -> None:
    """A failed case may have left anything, so the worker it used serves no further case."""
    pool = _pool(case)
    failing = _stand_in(case, "fails", failed=True)
    pool.lease(failing)
    victim = failing.worker
    pool.release(failing)
    next_case = _stand_in(case, "arrives_next")
    pool.lease(next_case)
    case.assertIsNot(next_case.worker, victim)
    case.assertEqual(pool.retirements, ["fails failed"])
    case.assertEqual(pool.generation, 2)
    pool.release(next_case)
