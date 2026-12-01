"""Turn the refusal of an area a platform's worker build lacks into a visible skip.

A worker lists the areas its build does not have yet in automation.capabilities
(unavailable_areas) and names the area in details.unavailable_area of each refusal. A case that
meets such a refusal is skipped with the area as its reason. A refusal that names an area the
worker does not declare is a product fault and fails the case; a refusal without the detail is
left to the case.
"""

from __future__ import annotations

import os
import unittest
from collections.abc import Callable, Iterable
from pathlib import Path
from typing import TYPE_CHECKING, Any

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DETAIL = "unavailable_area"
# Publication into output roots, an area a build may declare it lacks (automation_error.cpp);
# every platform builds it now.
OUTPUT_ROOTS = "output_roots"


def refused_area(response: dict[str, Any]) -> str | None:
    """The area a refusal names, or None for an answer that names none."""
    error = response.get("error")
    if not isinstance(error, dict):
        return None
    details = error.get("details")
    area = details.get(DETAIL) if isinstance(details, dict) else None
    return area if isinstance(area, str) else None


def skip_declared_refusal(response: dict[str, Any], declared: Callable[[], Iterable[str]]) -> None:
    """Skip the running case when the answer refuses an area the worker declares it lacks.

    Args:
        response: One answer of the worker.
        declared: Reads the worker's unavailable_areas; called only for a refusal naming an area.

    Raises:
        unittest.SkipTest: The area is declared unavailable by the worker.
        AssertionError: The refusal names an area the worker does not declare.
    """
    area = refused_area(response)
    if area is None:
        return
    known = sorted(declared())
    if area not in known:
        raise AssertionError(
            f"A call was refused for the area {area!r}, which the worker does not declare "
            f"unavailable (it declares {known}): {response}"
        )
    raise unittest.SkipTest(skip_reason(area))


def skip_preflight_of_declared_area(case: NativeAcceptance, planned: dict[str, Any]) -> None:
    """Skip the running case when a preflight stops at an area the worker declares it lacks.

    A preflight answers instead of refusing: its first failing check names the area (such as
    output_roots), and every later check is unreached. Nothing a case goes on to
    check about the later ones can hold there.

    Args:
        case: The running case.
        planned: The preflight's result.

    Raises:
        unittest.SkipTest: The first failing check names an area the worker declares.
        AssertionError: It names an area the worker does not declare.
    """
    first = planned.get("first_failure")
    for check in planned.get("checks", []):
        area = check.get("unavailable_area")
        if check.get("name") != first or not isinstance(area, str):
            continue
        declared = case.success("automation.capabilities", {}).get("unavailable_areas", [])
        if area not in declared:
            raise AssertionError(
                f"A preflight stopped at the area {area!r}, which the worker does not declare "
                f"unavailable (it declares {sorted(declared)}): {planned}"
            )
        raise unittest.SkipTest(skip_reason(area))


def skip_unbuilt_area(case: NativeAcceptance, area: str) -> None:
    """Skip the running case when the worker declares `area` unavailable.

    For a case that checks what the area does on its own (the start-up sweep of the resource
    store) without calling a tool that would refuse for it.

    Raises:
        unittest.SkipTest: The worker lists `area` under unavailable_areas.
    """
    declared = case.success("automation.capabilities", {}).get("unavailable_areas", [])
    if area in declared:
        raise unittest.SkipTest(skip_reason(area))


def skip_reason(area: str) -> str:
    """The reason a case refused for a declared area is skipped with."""
    return f"{area} is not built for this platform (declared by the worker)"


def refused_before_held(
    case: NativeAcceptance, area: str, method: str, params: dict[str, Any], untouched: Path
) -> None:
    """Meet the refusal of an area the worker lacks before a case holds a call of it mid-way.

    A case that runs such a call on a thread, sends it without reading the answer or overlaps
    it with others never sees its refusal where Worker.call turns it into a skip, and goes on
    to wait for files the refused call never makes. So when the worker declares `area`
    unavailable, the call is made once in the foreground first: it must be refused naming
    that area (the case is then skipped for it, as any refusal of a declared area is) and
    leave `untouched` as it was. An answer contradicts the declaration and fails the case.
    When the area is built, nothing is called.

    Args:
        case: The running case; its worker is the one the held call goes to.
        area: The area the call needs, as automation.capabilities names it.
        method: The tool the case holds.
        params: The exact request the case holds.
        untouched: The folder the call would write into (the output root).
    """
    declared = case.success("automation.capabilities", {}).get("unavailable_areas", [])
    if area not in declared:
        return
    before = sorted(os.listdir(untouched))
    try:
        response = case.worker.call(method, params)
    except unittest.SkipTest as skipped:
        if str(skipped) != skip_reason(area):
            raise AssertionError(f"{method} was refused for another area: {skipped}") from None
        after = sorted(os.listdir(untouched))
        if after != before:
            raise AssertionError(f"the refused {method} changed {untouched}: {after}") from None
        raise
    raise AssertionError(
        f"{method} was answered although the worker declares {area} unavailable: {response}"
    )
