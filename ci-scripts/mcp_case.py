"""Mark the functions of the case modules that the acceptance suite runs.

`mcp_acceptance.py` adds every marked function of the `mcp_*_cases.py` modules beside it to
`NativeAcceptance` as `test_<name>`, so a new case needs no registration elsewhere.
"""

from __future__ import annotations

from collections.abc import Callable
from types import FunctionType
from typing import Any, TypeVar, overload

Case = TypeVar("Case", bound=FunctionType)
MARK = "acceptance_mark"


@overload
def acceptance_case(function: Case, /) -> Case: ...


@overload
def acceptance_case(
    *, name: str = "", worker_only: str = "", shared_worker: bool = False, timed: str = ""
) -> Callable[[Case], Case]: ...


def acceptance_case(
    function: FunctionType | None = None,
    /,
    *,
    name: str = "",
    worker_only: str = "",
    shared_worker: bool = False,
    timed: str = "",
) -> Any:
    """Mark a function taking the acceptance fixture as a case of the suite.

    Args:
        function: The case, when the decorator is used without arguments.
        name: The test name after `test_`, when it differs from the function's name.
        worker_only: Why no MCP client can express the case; through the SDK client it is
            then skipped with this reason.
        shared_worker: Opt in to the worker that eligible cases of one test process take in
            turn instead of starting their own (see `mcp_shared_worker.py`). Only for a case
            that works on documents it opens itself and touches no worker-wide state: not
            startup, shutdown, grants, limits, retention, journals, faults or crashes.
        timed: Why the case's bound is on the clock (a start within seconds of another start, a
            page within its seconds): the break checks run it with the machine to itself,
            because another worker or build beside it can fail the bound before anything is
            broken.
    """

    def mark(case: FunctionType) -> FunctionType:
        details = {"name": name or case.__name__, "worker_only": worker_only}
        setattr(case, MARK, details | {"shared_worker": shared_worker, "timed": timed})
        return case

    return mark if function is None else mark(function)
