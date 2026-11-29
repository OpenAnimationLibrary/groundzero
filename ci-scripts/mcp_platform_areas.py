"""Turn the refusal of an area a platform's worker build lacks into a visible skip.

A worker lists the areas its build does not have yet in automation.capabilities
(unavailable_areas) and names the area in details.unavailable_area of each refusal. A case that
meets such a refusal is skipped with the area as its reason. A refusal that names an area the
worker does not declare is a product fault and fails the case; a refusal without the detail is
left to the case.
"""

from __future__ import annotations

import unittest
from collections.abc import Callable, Iterable
from typing import Any

DETAIL = "unavailable_area"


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
    raise unittest.SkipTest(f"{area} is not built for this platform (declared by the worker)")
